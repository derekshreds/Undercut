#include "MidiCompCommands.h"
#include "AI/TakeScore.h"
#include "Engine/Engine.h"
#include "Engine/MidiTakeCompare.h"
#include "Model/MidiComp.h"
#include "Model/MidiCycle.h"
#include "Model/MidiTakeFiles.h"
#include "Model/PublishFile.h"
#include "Model/AutomationText.h"
#include <iostream>

namespace studio
{
using namespace juce;
namespace
{
constexpr const char *verbs[]{"--midi-take-guide",   "--describe-midi-takes", "--add-midi-take",
                              "--swipe-midi-take",   "--export-midi-take",    "--compare-midi-takes",
                              "--recover-midi-cycle"};
int ordinal(const String &text)
{
    return text.isNotEmpty() && text.length() < 9 && text.containsOnly("0123456789") ? text.getIntValue() : 0;
}
const MidiTake *lookup(const Clip &c, const String &token)
{
    for (const auto &t : c.midiComp.takes)
        if (t.id == token)
            return &t;
    const int n = ordinal(token) - 1;
    return isPositiveAndBelow(n, int(c.midiComp.takes.size())) ? &c.midiComp.takes[size_t(n)] : nullptr;
}
Result describe(const Session &s, int t, int ci, const File &dest)
{
    if (!dest.hasFileExtension("json"))
        return Result::fail("Choose a new JSON report.");
    if (auto r = dest.getParentDirectory().createDirectory(); r.failed())
        return r;
    const auto &track = s.tracks[size_t(t)];
    const auto &clip = track.clips[size_t(ci)];
    DynamicObject::Ptr report = new DynamicObject;
    report->setProperty("version", 1);
    report->setProperty("track", track.name);
    report->setProperty("trackId", track.id);
    report->setProperty("clip", clip.name);
    report->setProperty("clipId", clip.id);
    report->setProperty("clipBeat", clip.beat);
    report->setProperty("length", clip.length);
    report->setProperty("viewStart", clip.midiComp.viewStart);
    report->setProperty("compiledNotes", int(clip.notes.size()));
    report->setProperty("compiledControllers", int(clip.controls.size()));
    Array<var> takes, ranges;
    for (const auto &source : clip.midiComp.takes)
    {
        DynamicObject::Ptr row = new DynamicObject;
        row->setProperty("id", source.id);
        row->setProperty("name", source.name);
        row->setProperty("start", source.start);
        row->setProperty("length", source.length);
        row->setProperty("file", source.file);
        row->setProperty("sourceTrack", source.sourceTrack >= 0 ? source.sourceTrack + 1 : 0);
        row->setProperty("sourcePass", source.sourcePass);
        row->setProperty("notes", int(source.notes.size()));
        row->setProperty("controls", int(source.controls.size()));
        row->setProperty("edited", source.edited);
        takes.add(var(row.get()));
    }
    for (const auto &span : midiComp::visibleRanges(clip))
    {
        DynamicObject::Ptr row = new DynamicObject;
        row->setProperty("take", span.takeId);
        row->setProperty("start", span.start);
        row->setProperty("end", span.end);
        ranges.add(var(row.get()));
    }
    report->setProperty("takes", var(takes));
    report->setProperty("ranges", var(ranges));
    TemporaryFile temp(dest);
    if (!temp.getFile().replaceWithText(JSON::toString(var(report.get()), false, 16)) ||
        !publishNewFile(temp.getFile(), dest))
        return Result::fail("Could not publish the take report.");
    return Result::ok();
}
} // namespace
bool isMidiCompCommand(const StringArray &args)
{
    for (auto *v : verbs)
        if (args.contains(v))
            return true;
    return false;
}
int runMidiCompCommand(const StringArray &args)
{
    String verb;
    auto fail = [](const String &text)
    {
        std::cerr << text << '\n';
        return 1;
    };
    auto value = [&](const String &k)
    {
        int i = args.indexOf(k);
        return i >= 0 && i + 1 < args.size() && !args[i + 1].startsWith("--") ? args[i + 1] : String{};
    };
    auto path = [&](const String &k)
    { return value(k).isEmpty() ? File{} : File::getCurrentWorkingDirectory().getChildFile(value(k)); };
    auto beats = [&](const String &k) -> std::optional<double>
    {
        auto v = automation::quantity(value(k));
        if (!v || v->unit.isNotEmpty() || v->value < 0)
            return {};
        return v->value;
    };
    for (auto *v : verbs)
        if (args.contains(v))
        {
            if (verb.isNotEmpty())
                return fail("Choose one MIDI take operation.");
            verb = v;
        }
    Session s;
    if (auto r = loadSession(path(verb), s); r.failed())
        return fail(r.getErrorMessage());
    const File out = path("--output");
    if (out == File{} || out.exists())
        return fail("Choose a new output location.");
    const int tr = ordinal(value("--track")) - 1, ci = ordinal(value("--clip")) - 1;
    if (!isPositiveAndBelow(tr, int(s.tracks.size())) || s.tracks[size_t(tr)].type != "midi")
        return fail("Choose an instrument track.");
    auto &track = s.tracks[size_t(tr)];
    const bool recover = verb == "--recover-midi-cycle", add = verb == "--add-midi-take",
               swipe = verb == "--swipe-midi-take";
    if ((recover || add || swipe) &&
        (track.freeze || out.getParentDirectory() != s.folder || !out.hasFileExtension("undercut")))
        return fail("Choose a live track and a new sibling .undercut manifest.");
    if (recover)
    {
        MidiCycleCapture capture;
        int selected = -1;
        const int first = args.contains("--first-pass") ? ordinal(value("--first-pass")) : 1;
        const int last = args.contains("--last-pass") ? ordinal(value("--last-pass")) : 0;
        if (first < 1 || (args.contains("--last-pass") && last < first))
            return fail("Choose an increasing range of pass numbers.");
        if (auto r = readMidiCycle(path("--source"), capture, first, last); r.failed())
            return fail(r.getErrorMessage());
        if (auto r = placeMidiCycle(s, tr, capture, selected); r.failed())
            return fail(r.getErrorMessage());
    }
    else
    {
        if (!isPositiveAndBelow(ci, int(track.clips.size())))
            return fail("Choose a MIDI clip number.");
        auto &c = track.clips[size_t(ci)];
        if (verb == "--describe-midi-takes")
        {
            if (auto r = describe(s, tr, ci, out); r.failed())
                return fail(r.getErrorMessage());
        }
        else if (add)
        {
            auto at = args.contains("--at") ? beats("--at") : std::optional<double>{0.};
            if (!at || *at >= c.length)
                return fail("Choose a starting beat inside the clip.");
            std::vector<MidiTake> choices;
            if (auto r = collectMidiTakeFile(s, path("--source"), c.beat + *at, choices); r.failed())
                return fail(r.getErrorMessage());
            const auto requested = value("--source-track");
            if (requested.isEmpty() && choices.size() != 1)
                return fail("Use --source-track with the file track number, or all.");
            int count = 0;
            for (auto &take : choices)
                if (requested.isEmpty() || requested == "all" || ordinal(requested) == take.sourceTrack + 1)
                {
                    take.start = *at;
                    if (value("--name").isNotEmpty())
                        take.name = value("--name");
                    if (auto r = midiComp::addTake(c, std::move(take)); r.failed())
                        return fail(r.getErrorMessage());
                    ++count;
                }
            if (!count)
                return fail("That MIDI file track contains no supported performance.");
        }
        else if (verb == "--compare-midi-takes")
        {
            const auto *a = lookup(c, value("--take-a"));
            const auto *b = lookup(c, value("--take-b"));
            if (!a || !b)
                return fail("Choose --take-a and --take-b by number or ID.");
            MidiTakePair pair;
            if (auto r = prepareMidiTakePair(s, tr, ci, a->id, b->id, pair); r.failed())
                return fail(r.getErrorMessage());
            Engine engine;
            if (args.contains("--vst-folder"))
            {
                auto dir = path("--vst-folder");
                if (!dir.isDirectory())
                    return fail("Choose a VST3 folder.");
                engine.scanPlugins(FileSearchPath(dir.getFullPathName()), false);
            }
            if (auto r = printMidiTakePair(engine, pair, out); r.failed())
                return fail(r.getErrorMessage());
        }
        else
        {
            const auto *take = lookup(c, value("--take"));
            if (!take)
                return fail("Choose a stored take by number or ID.");
            if (verb == "--midi-take-guide")
            {
                if (!out.hasFileExtension("txt"))
                    return fail("Choose a new text file for the take guide.");
                lyria::TakeScore guide;
                if (auto r = lyria::takeScore(s, tr, ci, take->id, guide); r.failed())
                    return fail(r.getErrorMessage());
                if (auto r = out.getParentDirectory().createDirectory(); r.failed())
                    return fail(r.getErrorMessage());
                TemporaryFile temp(out);
                if (!temp.getFile().replaceWithText(guide.text, false, false, "\n") ||
                    !publishNewFile(temp.getFile(), out))
                    return fail("Could not publish the take guide.");
            }
            else if (verb == "--export-midi-take")
            {
                if (!out.hasFileExtension("mid;midi"))
                    return fail("Choose a new MIDI file.");
                if (auto r = exportMidiTake(s, tr, ci, take->id, out); r.failed())
                    return fail(r.getErrorMessage());
            }
            else
            {
                const String id = take->id;
                auto from = args.contains("--from") ? beats("--from") : std::optional<double>{0.};
                auto to = args.contains("--to") ? beats("--to") : std::optional<double>{c.length};
                if (!from || !to || *from >= *to || *to > c.length)
                    return fail("Enter an increasing clip-local beat range.");
                if (auto r = midiComp::selectRange(c, id, *from, *to); r.failed())
                    return fail(r.getErrorMessage());
            }
        }
    }
    if (recover || add || swipe)
        if (auto r = saveSessionSnapshot(s, out); r.failed())
            return fail(r.getErrorMessage());
    std::cout << out.getFullPathName() << '\n';
    return 0;
}
} // namespace studio
