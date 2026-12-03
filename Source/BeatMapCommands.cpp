#include "BeatMapCommands.h"
#include "Model/BeatMapping.h"
#include "Model/AudioQuantize.h"
#include "Model/AutomationText.h"
#include "Model/Conductor.h"
#include "Model/Groove.h"
#include "Model/PublishFile.h"
#include <iostream>
namespace studio
{
namespace
{
using namespace juce;
String originName(beatmap::Origin origin)
{
    switch (origin)
    {
    case beatmap::Origin::boundary:
        return "boundary";
    case beatmap::Origin::detected:
        return "detected";
    case beatmap::Origin::manual:
        return "manual";
    case beatmap::Origin::inferred:
        return "inferred";
    }
    return {};
}
var review(const Session &s, const beatmap::Analysis &a, const String &portable)
{
    auto doc = std::make_unique<DynamicObject>();
    doc->setProperty("format", "Undercut beat map review");
    doc->setProperty("version", 1);
    doc->setProperty("contentStamp", portable);
    doc->setProperty("trackId", a.trackId);
    doc->setProperty("clipId", a.clipId);
    doc->setProperty("sourceStamp", String::toHexString(int64(a.sourceStamp)));
    doc->setProperty("name", a.name);
    doc->setProperty("step", a.step);
    doc->setProperty("startBeat", a.beats.getStart());
    doc->setProperty("endBeat", a.beats.getEnd());
    doc->setProperty("durationSeconds", a.duration);
    doc->setProperty("sourceStartBeat", a.sourceBeats.getStart());
    doc->setProperty("sourceEndBeat", a.sourceBeats.getEnd());
    doc->setProperty("intervals", a.intervals);
    if(a.projectGrid)doc->setProperty("projectGrid",true);
    doc->setProperty("estimatedIntervals", a.estimatedIntervals);
    doc->setProperty("missing", a.missing);
    doc->setProperty("extra", a.extra);
    Array<var> marks, hits;
    for (const auto &m : a.markers)
    {
        auto v = std::make_unique<DynamicObject>();
        v->setProperty("beat", m.beat);
        v->setProperty("seconds", m.seconds);
        v->setProperty("confidence", m.confidence);
        v->setProperty("origin", originName(m.origin));
        v->setProperty("enabled", m.enabled);
        marks.add(var(v.release()));
    }
    for (const auto &c : a.candidates)
    {
        auto v = std::make_unique<DynamicObject>();
        v->setProperty("seconds", c.seconds);
        v->setProperty("strength", c.strength);
        hits.add(var(v.release()));
    }
    doc->setProperty("markers", marks);
    doc->setProperty("candidates", hits);
    beatmap::Fit fit;
    const auto r = beatmap::preview(s, a, fit);
    doc->setProperty("fitAvailable", r.wasOk());
    if (r.wasOk())
    {
        doc->setProperty("used", fit.used);
        doc->setProperty("meanBpm", fit.meanBpm);
        doc->setProperty("downstreamShiftSeconds", fit.downstreamShiftSeconds);
        doc->setProperty("originalRmsMs", fit.originalRmsMs);
        doc->setProperty("originalMaxMs", fit.originalMaxMs);
        doc->setProperty("fittedRmsMs", fit.rmsMs);
        doc->setProperty("fittedMaxMs", fit.maxMs);
    }
    else
        doc->setProperty("fitMessage", r.getErrorMessage());
    return var(doc.release());
}
} // namespace
int runBeatMapCommand(const juce::StringArray &args)
{
    using namespace juce;
    auto arg = [&](const String &key) {
        const auto i = args.indexOf(key);
        return i >= 0 && i + 1 < args.size() && !args[i + 1].startsWith("--") ? args[i + 1] : String{};
    };
    auto file = [&](const String &key) {
        auto name = arg(key);
        return name.isEmpty() ? File{} : File::getCurrentWorkingDirectory().getChildFile(name);
    };
    auto fail = [](String why) {
        std::cerr << why.toStdString() << '\n';
        return 1;
    };
    const bool applying = args.contains("--apply-beat-map"), quantizing=args.contains("--quantize-audio");
    const bool readingReview=applying || (quantizing && args.contains("--review"));
    Session s;
    const auto source = file(quantizing?"--quantize-audio":applying ? "--apply-beat-map" : "--analyze-beats");
    if (auto r = loadSession(source, s); r.failed())
        return fail(r.getErrorMessage());
    const auto out = file("--output");
    if (out == File{} || out.exists())
        return fail("Choose a new output path.");
    int track = -1, clip = -1, count = 0;
    bool estimate = false;
    double step = 1.;
    var draft;
    if ((applying||quantizing) && (!out.hasFileExtension("undercut") || out.getParentDirectory()!=s.folder))
        return fail("Choose a new .undercut mix in the source project folder.");
    std::optional<GrooveTemplate> feel;
    if(quantizing && args.contains("--groove"))
    {
        const auto key=arg("--groove");
        for(const auto& g:s.grooves)if(g.name==key || g.id==key){feel=g;break;}
        if(!feel){GrooveTemplate g;if(auto r=groove::load(file("--groove"),g);r.failed())return fail(r.getErrorMessage());feel=std::move(g);}
    }
    if (readingReview)
    {
        const auto path = file("--review");
        if (!path.existsAsFile() || path.getSize() > 32 * 1024 * 1024)
            return fail("Choose a beat map review JSON.");
        draft = JSON::parse(path);
        if (draft["format"].toString() != "Undercut beat map review" || int(draft["version"]) != 1 ||
            !draft["markers"].isArray())
            return fail("Invalid beat map review.");
        for (int t = 0; t < int(s.tracks.size()); ++t)
            if (s.tracks[size_t(t)].id == draft["trackId"].toString())
            {
                track = t;
                const auto &clips = s.tracks[size_t(t)].clips;
                for (int i = 0; i < int(clips.size()); ++i)
                    if (clips[size_t(i)].id == draft["clipId"].toString())
                        clip = i;
            }
        step = double(draft["step"]);
        count = int(draft.getProperty("intervals", 0));
    }
    else
    {
        if (!quantizing && !out.hasFileExtension("json"))
            return fail("Choose a new .json file for the beat map review.");
        auto index = [&](const String &name) {
            auto n = arg(name);
            return !n.isEmpty() && n.containsOnly("0123456789") ? n.getIntValue() - 1 : -1;
        };
        track = index("--track");
        clip = args.contains("--clip") ? index("--clip") : 0;
        if (args.contains("--step"))
            step = arg("--step").getDoubleValue();
        if(feel)step=feel->step;
        if (args.contains("--count"))
        {
            const auto requested = arg("--count");
            estimate = requested == "estimate";
            if (!estimate)
            {
                if (requested.isEmpty() || !requested.containsOnly("0123456789") || requested.length() > 5)
                    return fail("Use --count estimate or an interval count between 2 and 32768.");
                count = requested.getIntValue();
                if (count < 2 || count > 32768)
                    return fail("Choose between 2 and 32768 intervals.");
            }
        }
    }
    if (!isPositiveAndBelow(track, int(s.tracks.size())) ||
        !isPositiveAndBelow(clip, int(s.tracks[size_t(track)].clips.size())))
        return fail("Choose a valid source track and clip.");
    beatmap::Analysis a;
    if (auto r = beatmap::analyse(s, track, clip, step, count, a,{},readingReview?bool(draft.getProperty("projectGrid",false)):quantizing||args.contains("--project-grid")); r.failed())
        return fail(r.getErrorMessage());
    if (estimate)
    {
        if (a.estimatedIntervals < 2)
            return fail("No reliable automatic count. Omit --count to review the source span, or enter a "
                        "measured count.");
        if (auto r = beatmap::setBeatCount(s, a, a.estimatedIntervals); r.failed())
            return fail(r.getErrorMessage());
    }
    if (auto r = out.getParentDirectory().createDirectory(); r.failed())
        return fail(r.getErrorMessage());
    String portable;
    if (auto r = beatmap::portableFingerprint(s, track, clip, portable); r.failed())
        return fail(r.getErrorMessage());
    TemporaryFile staging(out);
    if (readingReview)
    {
        const bool same = draft.getDynamicObject()->hasProperty("contentStamp")
                              ? draft["contentStamp"].toString() == portable
                              : draft["sourceStamp"].toString() == String::toHexString(int64(a.sourceStamp));
        if (!same || draft["markers"].getArray()->size() != int(a.markers.size()))
            return fail("The source or conductor changed since this review.");
        for (int i = 0; i < int(a.markers.size()); ++i)
        {
            const auto &m = draft["markers"][i];
            auto &original = a.markers[size_t(i)];
            if (!m.isObject() || !(m["beat"].isDouble() || m["beat"].isInt() || m["beat"].isInt64()) ||
                !(m["seconds"].isDouble() || m["seconds"].isInt() || m["seconds"].isInt64()) ||
                !m["enabled"].isBool())
                return fail("Invalid beat marker coordinates.");
            const double b = m["beat"], sec = m["seconds"];
            const bool enabled = m["enabled"];
            if (original.origin == beatmap::Origin::boundary)
            {
                if (!enabled || std::abs(b - original.beat) > 1.e-9 ||
                    std::abs(sec - original.seconds) > 1.e-9)
                    return fail("The boundary anchors must stay fixed.");
            }
            else
            {
                if (!std::isfinite(b) || !std::isfinite(sec) || sec < 0 || sec > a.duration ||
                    b < a.beats.getStart() || b > a.beats.getEnd())
                    return fail("Marker lies outside the analyzed clip.");
                if (std::abs(b - original.beat) > 1.e-10 || std::abs(sec - original.seconds) > 1.e-10)
                    original.origin = beatmap::Origin::manual;
                original.beat = b;
                original.seconds = sec;
                original.enabled = enabled;
            }
        }
    }
    if(applying||quantizing)
    {
        if(quantizing)
        {
            const auto q=automation::quantity(args.contains("--strength")?arg("--strength"):String("100"));
            if(!q || q->unit.isNotEmpty() || q->value<0 || q->value>100)return fail("Choose a timing strength from 0 to 100.");
            audioquant::Proposal result;
            if(auto r=audioquant::propose(s,a,q->value*.01,feel?&*feel:nullptr,result);r.failed())return fail(r.getErrorMessage());
            s.tracks[size_t(track)].clips[size_t(clip)]=std::move(result.clip);
            const auto& changed=s.tracks[size_t(track)].clips[size_t(clip)];
            s.bars=std::max(s.bars,ConductorMap(s).barsForEnd(changed.beat+changed.length));
        }
        else if (auto r = beatmap::apply(s, a); r.failed())
            return fail(r.getErrorMessage());
        s.manifestName = staging.getFile().getFileName();
        if (auto r = saveSession(s); r.failed())
            return fail(r.getErrorMessage());
    }
    else if (!staging.getFile().replaceWithText(JSON::toString(review(s, a, portable), false, 17) + "\n"))
        return fail("Could not write the beat map review.");
    if (!publishNewFile(staging.getFile(), out))
        return fail("Output path is no longer available.");
    std::cout << out.getFullPathName().toStdString() << '\n';
    return 0;
}
} // namespace studio
