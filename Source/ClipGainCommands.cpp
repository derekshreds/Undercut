#include "ClipGainCommands.h"
#include "Engine/ClipConsolidation.h"
#include "Engine/ClipLevels.h"
#include "Engine/ElasticAudio.h"
#include "Model/ClipGain.h"
#include "Model/Conductor.h"
#include "Model/Elastic.h"
#include "Model/AutomationText.h"
#include "Model/PublishFile.h"
#include <iostream>
namespace studio
{
namespace
{
using namespace juce;
constexpr const char *commands[]{"--edit-clip-gain",      "--crossfade-clips",    "--match-clip-levels",
                                 "--restore-clip-levels", "--describe-clip-gain", "--print-clip", "--reverse-clip",
                                 "--slip-audio"};
int index(const String &value)
{
    return value.length() > 0 && value.length() < 9 && value.containsOnly("0123456789")
               ? value.getIntValue() - 1
               : -1;
}
std::optional<FadeLaw> law(const String &word)
{
    if (word.isEmpty() || word == "linear")
        return FadeLaw::linear;
    if (word == "power")
        return FadeLaw::equalPower;
    if (word == "smooth")
        return FadeLaw::smooth;
    return {};
}
} // namespace
bool isClipGainCommand(const StringArray &args)
{
    for (auto *v : commands)
        if (args.contains(v))
            return true;
    return false;
}
int runClipGainCommand(const StringArray &args)
{
    String verb;
    auto fail = [](const String &issue)
    {
        std::cerr << issue << '\n';
        return 1;
    };
    auto val = [&](const String &flag)
    {
        auto i = args.indexOf(flag);
        return i >= 0 && i + 1 < args.size() && !args[i + 1].startsWith("--") ? args[i + 1] : String{};
    };
    auto file = [&](const String &flag)
    { return val(flag).isEmpty() ? File{} : File::getCurrentWorkingDirectory().getChildFile(val(flag)); };
    auto number = [&](const String &flag) -> std::optional<double>
    {
        auto q = automation::quantity(val(flag));
        return q && q->unit.isEmpty() ? std::optional<double>(q->value) : std::nullopt;
    };
    for (auto *v : commands)
        if (args.contains(v))
        {
            if (verb.isNotEmpty())
                return fail("Choose one clip-level operation.");
            verb = v;
        }
    Session s;
    if (auto r = loadSession(file(verb), s); r.failed())
        return fail(r.getErrorMessage());
    const int t = index(val("--track")), i = index(val("--clip"));
    const auto dest = file("--output");
    if (dest == File{} || dest.exists())
        return fail("Choose a new output file.");
    if (!isPositiveAndBelow(t, int(s.tracks.size())) || s.tracks[size_t(t)].type != "audio" ||
        !isPositiveAndBelow(i, int(s.tracks[size_t(t)].clips.size())))
        return fail("Choose an audio track and clip number.");
    auto &track = s.tracks[size_t(t)];
    auto &clip = track.clips[size_t(i)];
    const ConductorMap clock(s);
    if (verb == "--describe-clip-gain")
    {
        if (!dest.hasFileExtension("json"))
            return fail("Choose a JSON output file.");
        DynamicObject::Ptr d = new DynamicObject;
        d->setProperty("version", 1);
        d->setProperty("trackId", track.id);
        d->setProperty("clipId", clip.id);
        d->setProperty("startBeat", clip.beat);
        d->setProperty("length", clip.length);
        d->setProperty("gainStage", clipGain::encode(clip.gain));
        for (bool ride : {false, true})
        {
            Array<var> list;
            const auto &nodes = ride ? clip.gain.rideNodes : clip.gain.nodes;
            for (int n = 0; n < int(nodes.size()); ++n)
            {
                DynamicObject::Ptr p = new DynamicObject;
                p->setProperty("beat", clipGain::nodeBeat(clip, n, clock, ride));
                p->setProperty("sourceSeconds", nodes[size_t(n)].sourceSeconds);
                p->setProperty("db", nodes[size_t(n)].db);
                p->setProperty("mute", nodes[size_t(n)].muted);
                list.add(var(p.get()));
            }
            d->setProperty(ride ? "ride" : "manual", var(list));
        }
        if (auto r = dest.getParentDirectory().createDirectory(); r.failed())
            return fail(r.getErrorMessage());
        TemporaryFile part(dest);
        if (!part.getFile().replaceWithText(JSON::toString(var(d.get()), false, 17)) ||
            !publishNewFile(part.getFile(), dest))
            return fail("Could not write clip gain report.");
    }
    else if (verb == "--print-clip")
    {
        if (!dest.hasFileExtension("wav"))
            return fail("Choose a new WAV output.");
        if (args.contains("--dry"))
            clip.gain.bypassed = true;
        if (auto r = clipLevels::print(s, clip, dest); r.failed())
            return fail(r.getErrorMessage());
    }
    else
    {
        if (track.freeze || !dest.hasFileExtension("undercut") || dest.getParentDirectory() != s.folder)
            return fail("Choose a live audio clip and a new sibling .undercut manifest.");
        if (verb == "--reverse-clip")
        {
            clipConsolidation::Batch batch(clipBatch::Print::reverse);
            if (auto r = batch.prepare(s, {{track.id, clip.id}}); r.failed()) return fail(r.getErrorMessage());
            clipBatch::Selection placed;
            Session edits;
            if (auto r = batch.publish(s, edits, placed); r.failed()) return fail(r.getErrorMessage());
            if (auto r = saveSessionSnapshot(edits, dest); r.failed()) return fail(r.getErrorMessage());
            batch.keep();
            std::cout << dest.getFullPathName() << '\n';
            return 0;
        }
        if (verb == "--slip-audio")
        {
            const auto delta = number("--ms");
            if (!delta || *delta == 0.)
                return fail("Enter a nonzero source shift in --ms.");
            Range<double> bounds;
            if (auto r = elasticAudio::sourceBounds(s, clip, bounds); r.failed())
                return fail(r.getErrorMessage());
            if (auto r = elastic::slipSource(clip, *delta * .001, clock, bounds); r.failed())
                return fail(r.getErrorMessage());
        }
        else if (verb == "--crossfade-clips")
        {
            auto duration = number("--beats");
            auto shape = law(val("--law"));
            const int next = index(val("--incoming"));
            if (!duration || !shape)
                return fail("Set a positive --beats duration and choose linear, power or smooth.");
            if (auto r =
                    clipGain::crossfade(s, t, i, next, *duration, *shape, args.contains("--move-incoming"));
                r.failed())
                return fail(r.getErrorMessage());
        }
        else if (verb == "--restore-clip-levels")
        {
            ClipGain restored;
            if (auto r = clipLevels::restore(s, t, i, file("--receipt"), restored); r.failed())
                return fail(r.getErrorMessage());
            clip.gain = std::move(restored);
        }
        else if (verb == "--match-clip-levels")
        {
            clipLevels::Options o;
            const auto mode = val("--method");
            if (mode == "peak")
                o.method = clipLevels::Method::truePeak;
            else if (mode == "ride")
                o.method = clipLevels::Method::ride;
            else if (mode != "loudness" && mode.isNotEmpty())
                return fail("Choose loudness, peak or ride.");
            auto input = [&](const char *flag, double &x)
            {
                if (!args.contains(flag))
                    return true;
                auto v = number(flag);
                if (!v)
                    return false;
                x = *v;
                return true;
            };
            if (!input("--target-lufs", o.target) || !input("--ceiling", o.ceiling) ||
                !input("--boost", o.ride.boost) || !input("--cut", o.ride.cut) ||
                !input("--response-ms", o.ride.speedMs) || !input("--gate-lufs", o.ride.gate) ||
                !input("--hold-ms", o.ride.holdMs) || !input("--amount", o.ride.depth))
                return fail("Provide finite numeric level settings.");
            if (args.contains("--reference-track") || args.contains("--reference-clip"))
            {
                const auto tr = index(val("--reference-track")), ci = index(val("--reference-clip"));
                if (!isPositiveAndBelow(tr, int(s.tracks.size())) ||
                    !isPositiveAndBelow(ci, int(s.tracks[size_t(tr)].clips.size())))
                    return fail("Choose a reference track and clip.");
                o.referenceTrack = s.tracks[size_t(tr)].id;
                o.referenceClip = s.tracks[size_t(tr)].clips[size_t(ci)].id;
            }
            const auto root = s.folder.getChildFile("Comparisons/Clip levels");
            auto folder =
                args.contains("--preview-folder")
                    ? file("--preview-folder")
                    : root.getNonexistentChildFile(File::createLegalFileName(clip.name) + " levels", "");
            if (folder.getParentDirectory() != root)
                return fail("Choose a new preview directory under Comparisons/Clip levels.");
            clipLevels::ResultData d;
            if (auto r = clipLevels::plan(s, t, i, o, folder, d); r.failed())
                return fail(r.getErrorMessage());
            clip.gain = d.proposed;
            std::cout << folder.getChildFile("Levels.json").getFullPathName() << '\n';
        }
        else
        {
            bool edit = false;
            if (args.contains("--unlink"))
            {
                clipGain::detachPairs(track, i);
                edit = true;
            }
            if (args.contains("--trim-db"))
            {
                auto v = number("--trim-db");
                if (!v)
                    return fail("Provide clip trim in dB.");
                if (auto r = clipGain::setTrim(clip, float(*v)); r.failed())
                    return fail(r.getErrorMessage());
                edit = true;
            }
            for (auto flag : {"--mute", "--invert", "--bypass"})
                if (args.contains(flag))
                {
                    const auto v = val(flag);
                    if (v != "on" && v != "off")
                        return fail("Use on or off for clip switches.");
                    const bool on = v == "on";
                    auto r = String(flag) == "--mute"     ? clipGain::setMuted(clip, on)
                             : String(flag) == "--invert" ? clipGain::setPolarity(clip, on)
                                                          : clipGain::setBypassed(clip, on);
                    if (r.failed())
                        return fail(r.getErrorMessage());
                    edit = true;
                }
            if (args.contains("--node-beat"))
            {
                auto b = number("--node-beat"), db = number("--db");
                const bool silent = args.contains("--silent-node");
                if (!b || (!db && !silent))
                    return fail("Give a clip-local --node-beat and --db value or --silent-node.");
                auto curve = val("--curve");
                if (curve.isNotEmpty() && curve != "linear" && curve != "hold" && curve != "smooth")
                    return fail("Choose a linear, hold or smooth curve.");
                auto shape = curve == "hold"     ? GainInterpolation::hold
                             : curve == "smooth" ? GainInterpolation::smooth
                                                 : GainInterpolation::linearDb;
                if (auto r = clipGain::setNode(clip, -1, *b, float(db.value_or(0)), shape, silent, clock,
                                               args.contains("--ride-lane"));
                    r.failed())
                    return fail(r.getErrorMessage());
                edit = true;
            }
            for (auto flag : {"--fade-in", "--fade-out"})
                if (args.contains(flag))
                {
                    auto duration = number(flag);
                    auto shape = law(val("--law"));
                    bool in = String(flag) == "--fade-in";
                    if (!duration || *duration < 0 || *duration > clip.length || !shape)
                        return fail("Set a fade duration in quarter beats and a valid law.");
                    if ((in ? clip.gain.fadeIn : clip.gain.fadeOut).pairId.isNotEmpty())
                        return fail("Unlink the paired crossfade before editing one edge.");
                    auto r = *duration == 0 ? clipGain::clearFade(clip, in)
                                            : clipGain::setFade(clip, in, in ? 0. : clip.length - *duration,
                                                                in ? *duration : clip.length, *shape, clock);
                    if (r.failed())
                        return fail(r.getErrorMessage());
                    edit = true;
                }
            if (!edit)
                return fail("Choose a gain, node, fade or clip switch edit.");
        }
        if (auto r = saveSessionSnapshot(s, dest); r.failed())
            return fail(r.getErrorMessage());
    }
    std::cout << dest.getFullPathName() << '\n';
    return 0;
}
} // namespace studio
