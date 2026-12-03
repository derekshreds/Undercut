#include "ElasticCommands.h"
#include "Model/AutomationText.h"
#include "Model/BeatMapping.h"
#include "Model/Conductor.h"
#include "Model/Elastic.h"
#include "Model/PublishFile.h"
#include <iostream>

namespace studio
{
int runElasticCommand(const juce::StringArray &args)
{
    using namespace juce;
    auto arg = [&](const String &key) {
        const int i = args.indexOf(key);
        return i >= 0 && i + 1 < args.size() && !args[i + 1].startsWith("--") ? args[i + 1] : String{};
    };
    auto file = [&](const char *k) {
        auto v = arg(k);
        return v.isEmpty() ? File{} : File::getCurrentWorkingDirectory().getChildFile(v);
    };
    auto fail = [](const String &msg) {
        std::cerr << msg << '\n';
        return 1;
    };
    const bool describe = args.contains("--describe-warp");
    Session s;
    if (auto r = loadSession(file(describe ? "--describe-warp" : "--warp-clip"), s); r.failed())
        return fail(r.getErrorMessage());
    auto index = [&](const char *k, int fallback) {
        if (!args.contains(k))
            return fallback;
        const auto n = arg(k);
        return n.isNotEmpty() && n.length() <= 8 && n.containsOnly("0123456789") ? n.getIntValue() - 1 : -1;
    };
    const int ti = index("--track", -1), ci = index("--clip", 0);
    if (!isPositiveAndBelow(ti, int(s.tracks.size())) || s.tracks[size_t(ti)].type != "audio" ||
        !isPositiveAndBelow(ci, int(s.tracks[size_t(ti)].clips.size())))
        return fail("Choose an audio track and clip (numbers start at one).");
    auto &c = s.tracks[size_t(ti)].clips[size_t(ci)];
    const auto out = file("--output");
    const ConductorMap map(s);
    if (out == File{} || out.exists())
        return fail("Choose a new output path.");
    if (describe && !out.hasFileExtension("json"))
        return fail("Choose a new JSON report.");
    if (!describe && (!out.hasFileExtension("undercut") || out.getParentDirectory() != s.folder))
        return fail("Save the new mix alongside the source session.");
    String fingerprint;
    if (describe || args.contains("--markers"))
        if (auto r = beatmap::portableFingerprint(s, ti, ci, fingerprint); r.failed())
            return fail(r.getErrorMessage());
    if (auto r = out.getParentDirectory().createDirectory(); r.failed())
        return fail(r.getErrorMessage());
    TemporaryFile temp(out);
    if (describe)
    {
        Clip visible = c;
        if (auto r = elastic::enable(visible, map); r.failed())
            return fail(r.getErrorMessage());
        std::vector<double> positions{0.};
        for (const auto &marker : visible.elastic.markers)
        {
            const double b = marker.beat - visible.elastic.viewStart;
            if (b > 1.e-8 && b < c.length - 1.e-8)
                positions.push_back(b);
        }
        positions.push_back(c.length);
        Array<var> markers;
        for (size_t i = 0; i < positions.size(); ++i)
        {
            DynamicObject::Ptr m = new DynamicObject;
            const auto b = positions[i];
            m->setProperty("beat", b);
            m->setProperty("sourceSeconds", elastic::sourceAt(visible, b, map));
            m->setProperty("tempoRatioToNext", i + 1 < positions.size()
                                                   ? elastic::segmentRatio(visible, b, positions[i + 1], map)
                                                   : 1.);
            m->setProperty("projectSeconds", map.beatToSeconds(c.beat + b));
            markers.add(var(m.get()));
        }
        DynamicObject::Ptr root = new DynamicObject;
        root->setProperty("format", "Undercut audio warp");
        root->setProperty("version", 1);
        root->setProperty("contentStamp", fingerprint);
        root->setProperty("trackId", s.tracks[size_t(ti)].id);
        root->setProperty("clipId", c.id);
        root->setProperty("enabled", c.elastic.enabled);
        root->setProperty("pitchSemitones", c.elastic.pitchSemitones);
        root->setProperty("startBeat", c.beat);
        root->setProperty("durationBeats", c.length);
        root->setProperty("markers", var(markers));
        if (!temp.getFile().replaceWithText(JSON::toString(var(root.get()), false, 17) + "\n"))
            return fail("Could not write the warp report.");
    }
    else
    {
        const bool fit = args.contains("--beats"), bpm = args.contains("--source-bpm"),
                   custom = args.contains("--markers"), on = args.contains("--follow"),
                   off = args.contains("--unwarp");
        if (int(fit) + int(bpm) + int(custom) + int(on) + int(off) > 1 ||
            (!(fit || bpm || custom || on || off) && !args.contains("--transpose")))
            return fail("Choose one timing edit or specify --transpose in semitones.");
        Result edit = Result::ok();
        if (fit || bpm)
        {
            auto q = automation::quantity(arg(fit ? "--beats" : "--source-bpm"));
            if (!q || q->unit.isNotEmpty())
                return fail("Enter a numeric beat count or source BPM.");
            edit = fit ? elastic::fitBeats(c, q->value, map) : elastic::fitBpm(c, q->value, map);
        }
        else if (on)
            edit = elastic::enable(c, map);
        else if (off)
            edit = elastic::disable(c, map);
        else if (custom)
        {
            auto path = file("--markers");
            if (!path.existsAsFile() || path.getSize() > 32 * 1024 * 1024)
                return fail("Select a saved warp JSON report.");
            auto meta = JSON::parse(path);
            if (meta["format"].toString() != "Undercut audio warp" || int(meta["version"]) != 1 ||
                !meta["markers"].isArray() || meta["clipId"].toString() != c.id ||
                meta["trackId"].toString() != s.tracks[size_t(ti)].id ||
                meta["contentStamp"].toString() != fingerprint)
                return fail("The report belongs to a different region, source or tempo map.");
            const auto *items = meta["markers"].getArray();
            if (size_t(items->size()) > elastic::maxMarkers)
                return fail("Too many warp markers.");
            auto numeric = [](const var &n) { return n.isInt() || n.isInt64() || n.isDouble(); };
            std::vector<ElasticMarker> rebuilt;
            for (const auto &m : *items)
            {
                if (!m.isObject() || !numeric(m["beat"]) || !numeric(m["sourceSeconds"]) ||
                    (m.hasProperty("tempoRatioToNext") && !numeric(m["tempoRatioToNext"])))
                    return fail("Invalid warp coordinates.");
                rebuilt.push_back({double(m["beat"]), double(m["sourceSeconds"]),
                                   double(m.getProperty("tempoRatioToNext", 1.))});
            }
            edit = elastic::replaceVisibleMarkers(c, std::move(rebuilt), map);
        }
        if (edit.failed())
            return fail(edit.getErrorMessage());
        if (args.contains("--transpose"))
        {
            auto q = automation::quantity(arg("--transpose"));
            if (!q || q->unit.isNotEmpty())
                return fail("Enter a numeric pitch in semitones.");
            if (auto r = elastic::setPitch(c, q->value, map); r.failed())
                return fail(r.getErrorMessage());
        }
        s.bars = std::max(s.bars, map.barsForEnd(c.beat + c.length));
        s.manifestName = temp.getFile().getFileName();
        if (auto r = saveSession(s); r.failed())
            return fail(r.getErrorMessage());
    }
    if (!publishNewFile(temp.getFile(), out))
        return fail("Could not publish the new file.");
    std::cout << out.getFullPathName() << '\n';
    return 0;
}
} // namespace studio
