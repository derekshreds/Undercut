#include "FreezeCommands.h"
#include "Engine/Engine.h"
#include "Model/FreezeHistory.h"
#include "Model/PublishFile.h"
#include "Model/AutomationText.h"
#include <iostream>

namespace studio
{
using namespace juce;
namespace
{
constexpr const char *verbs[]{"--freeze-track",   "--thaw-track",       "--freeze-status",
                              "--restore-freeze", "--add-freeze-print", "--recover-freeze-source"};
}
bool isFreezeCommand(const StringArray &args)
{
    for (auto *verb : verbs)
        if (args.contains(verb))
            return true;
    return false;
}
int runFreezeCommand(const StringArray &args)
{
    auto arg = [&](const String &key)
    {
        auto i = args.indexOf(key);
        return i >= 0 && i + 1 < args.size() && !args[i + 1].startsWith("--") ? args[i + 1] : String{};
    };
    auto file = [&](const String &key)
    {
        auto value = arg(key);
        return value.isEmpty() ? File{} : File::getCurrentWorkingDirectory().getChildFile(value);
    };
    auto fail = [](const String &msg)
    {
        std::cerr << msg << '\n';
        return 1;
    };
    String verb;
    for (auto *choice : verbs)
        if (args.contains(choice))
        {
            if (verb.isNotEmpty())
                return fail("Choose one freeze operation.");
            verb = choice;
        }
    Session s;
    if (auto r = loadSession(file(verb), s); r.failed())
        return fail(r.getErrorMessage());
    const auto out = file("--output");
    if (out == File{} || out.exists())
        return fail("Choose a new output path.");
    if (verb == "--freeze-status")
    {
        if (!out.hasFileExtension("json"))
            return fail("Choose a new JSON report.");
        if (auto made = out.getParentDirectory().createDirectory(); made.failed())
            return fail(made.getErrorMessage());
        Array<var> tracks;
        for (int i = 0; i < int(s.tracks.size()); ++i)
        {
            auto &t = s.tracks[size_t(i)];
            DynamicObject::Ptr row = new DynamicObject;
            row->setProperty("id", t.id);
            row->setProperty("name", t.name);
            row->setProperty("frozen", bool(t.freeze));
            if (t.freeze)
            {
                row->setProperty("print", freeze::encode(*t.freeze));
                row->setProperty("authoredSourceChanged", freeze::isStale(s, i));
                auto valid = freeze::verifyMedia(s.folder, *t.freeze);
                auto source = freeze::checkSources(s.folder, *t.freeze);
                row->setProperty("printValid", valid.wasOk());
                row->setProperty("originalMediaMatch", source.wasOk());
                if (valid.failed())
                    row->setProperty("printProblem", valid.getErrorMessage());
                if (source.failed())
                    row->setProperty("sourceProblem", source.getErrorMessage());
            }
            Array<var> versions;
            for (const auto &print : freeze::history(s.folder, t.id))
            {
                DynamicObject::Ptr f = new DynamicObject;
                f->setProperty("id", print.state.id);
                f->setProperty("stage", print.stage);
                f->setProperty("created", print.created);
                f->setProperty("print", print.state.mainFile);
                versions.add(var(f.get()));
            }
            row->setProperty("history", var(versions));
            tracks.add(var(row.get()));
        }
        DynamicObject::Ptr report = new DynamicObject;
        report->setProperty("version", 1);
        report->setProperty("tracks", var(tracks));
        TemporaryFile pending(out);
        if (!pending.getFile().replaceWithText(JSON::toString(var(report.get()), false, 17)) ||
            !publishNewFile(pending.getFile(), out))
            return fail("Could not write the report.");
    }
    else
    {
        if (!out.hasFileExtension("undercut") || out.getParentDirectory() != s.folder)
            return fail("Choose a new .undercut file beside the source session.");
        const auto value = arg("--track");
        if (value.isEmpty() || value.length() > 8 || !value.containsOnly("0123456789"))
            return fail("Specify an audio or instrument track number.");
        const int i = value.getIntValue() - 1;
        if (!isPositiveAndBelow(i, int(s.tracks.size())) ||
            (s.tracks[size_t(i)].type != "audio" && s.tracks[size_t(i)].type != "midi"))
            return fail("Choose a valid audio or instrument track.");
        auto &t = s.tracks[size_t(i)];
        if (verb == "--freeze-track")
        {
            auto depth = args.contains("--through") ? arg("--through") : String("all");
            int count = depth == "source" ? 0
                        : depth == "all"  ? int(t.inserts.size())
                        : depth.length() <= 8 && depth.isNotEmpty() && depth.containsOnly("0123456789")
                            ? depth.getIntValue()
                            : -1;
            if (count < 0 || count > int(t.inserts.size()))
                return fail("Use --through source, all, or a pre-fader insert number.");
            double tail = s.freezeTailSeconds < 0 ? std::max(3., s.exportTailSeconds) : s.freezeTailSeconds;
            double rate = s.renderRate;
            for (auto option : {"--tail-seconds", "--rate"})
                if (args.contains(option))
                {
                    auto val = automation::quantity(arg(option));
                    if (!val || val->unit.isNotEmpty())
                        return fail("Enter a finite numeric freeze setting.");
                    if (String(option) == "--rate")
                        rate = val->value;
                    else
                        tail = val->value;
                }
            Engine engine;
            if (args.contains("--vst-folder"))
            {
                auto folder = file("--vst-folder");
                if (!folder.isDirectory())
                    return fail("Select a VST3 directory.");
                engine.scanPlugins(FileSearchPath(folder.getFullPathName()), false);
            }
            TrackFreeze print;
            if (auto r = engine.freezeTrack(s, t.id, count, rate, tail, print); r.failed())
                return fail(r.getErrorMessage());
            t.freeze = std::move(print);
            t.armed = false;
        }
        else if (verb == "--thaw-track")
        {
            if (!t.freeze)
                return fail("This track is already live.");
            if (auto r = freeze::thaw(s, i); r.failed())
                return fail(r.getErrorMessage());
        }
        else
        {
            const auto id = args.contains("--print") ? arg("--print") : (t.freeze ? t.freeze->id : String{});
            auto prints = freeze::history(s.folder, t.id);
            const auto it =
                std::find_if(prints.begin(), prints.end(), [&](const auto &f) { return f.state.id == id; });
            if (it == prints.end())
                return fail("Choose a retained --print ID for this track.");
            if (verb == "--recover-freeze-source")
            {
                if (auto r = freeze::recoverSourceMix(s.folder, *it, out); r.failed())
                    return fail(r.getErrorMessage());
                std::cout << out.getFullPathName() << '\n';
                return 0;
            }
            if (verb == "--add-freeze-print")
            {
                int added = -1;
                if (auto r = freeze::addMutedPrint(s, *it, added); r.failed())
                    return fail(r.getErrorMessage());
            }
            else
            {
                if (auto r = freeze::verifyMedia(s.folder, it->state); r.failed())
                    return fail(r.getErrorMessage());
                t.freeze = it->state;
                t.armed = false;
                if (auto r = freeze::validate(t); r.failed())
                    return fail(r.getErrorMessage());
            }
        }
        TemporaryFile pending(out);
        s.manifestName = pending.getFile().getFileName();
        if (auto r = saveSession(s); r.failed())
            return fail(r.getErrorMessage());
        if (!publishNewFile(pending.getFile(), out))
            return fail("Could not publish the new mix version.");
    }
    std::cout << out.getFullPathName() << '\n';
    return 0;
}
} // namespace studio
