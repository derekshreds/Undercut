#include "BeatMapCommands.h"
#include "ClipGainCommands.h"
#include "MidiCompCommands.h"
#include "ElasticCommands.h"
#include "FreezeCommands.h"
#include "Model/AnchoredSway.h"
#include "Model/AlloyColours.h"
#include "Model/BassSafeHeat.h"
#include "Model/DuckedPlate.h"
#include "Model/FactoryProjects.h"
#include "Model/GrooveEcho.h"
#include "Model/RmsGlue.h"
#include "OfflineCommands.h"
#include "SectionCommands.h"
#include "SamplerCommands.h"
#include "ProjectTransferCommands.h"
#include "AI/ScoreGuide.h"
#include "Builtins.h"
#include "Engine/Engine.h"
#include "Engine/MasterDelivery.h"
#include "Engine/PresetInterchange.h"
#include "Engine/RenderAnalysis.h"
#include "Engine/TrackPrint.h"
#include "Model/AutomationText.h"
#include "Model/ClipBatch.h"
#include "Model/MidiArticulation.h"
#include "Model/MidiComp.h"
#include "Model/MidiFiles.h"
#include "Model/PublishFile.h"
#include "Model/StemBatch.h"
#include "Model/Timeline.h"
#include <iostream>

namespace studio
{
using namespace juce;
bool isOfflineCommand(const StringArray &arguments)
{
    return isSamplerCommand(arguments) || isSectionCommand(arguments) || isProjectTransferCommand(arguments) || isClipGainCommand(arguments) || isMidiCompCommand(arguments) || isFreezeCommand(arguments) || arguments.contains("--quantize-audio") || arguments.contains("--warp-clip") || arguments.contains("--describe-warp") || arguments.contains("--latency-report") || arguments.contains("--analyze-beats") || arguments.contains("--apply-beat-map") || arguments.contains("--import-midi") || arguments.contains("--export-conductor") || arguments.contains("--score-guide") || arguments.contains("--render-project") || arguments.contains("--analyze-audio") ||
           arguments.contains("--create-demo") || arguments.contains("--export-factory-presets") || arguments.contains("--master-variants") ||
           arguments.contains("--master-comparison") ||
           arguments.contains("--print-channel") || arguments.contains("--move-clip-to-track") ||
           arguments.contains("--articulate-midi");
}
int runOfflineCommand(const StringArray &args)
{
    auto arg = [&](const String &flag)
    {
        auto idx = args.indexOf(flag);
        return idx >= 0 && idx + 1 < args.size() && !args[idx + 1].startsWith("--") ? args[idx + 1] : String{};
    };
    auto file = [&](const String &flag)
    {
        auto value = arg(flag);
        return value.isEmpty() ? File{} : File::getCurrentWorkingDirectory().getChildFile(value);
    };
    auto failure = [](const String &error)
    {
        std::cerr << error.toStdString() << '\n';
        return 1;
    };
    const auto numbered = [](const String &text) {
        return text.isNotEmpty() && text.length() < 9 && text.containsOnly("0123456789") ? text.getIntValue() - 1 : -1;
    };
    if(isSamplerCommand(args))return runSamplerCommand(args);
    if(isSectionCommand(args))return runSectionCommand(args);
    if(isProjectTransferCommand(args))return runProjectTransferCommand(args);
    if(isClipGainCommand(args))return runClipGainCommand(args);
    if(isMidiCompCommand(args))return runMidiCompCommand(args);
    if(isFreezeCommand(args))return runFreezeCommand(args);
    if(args.contains("--warp-clip") || args.contains("--describe-warp"))return runElasticCommand(args);
    if (args.contains("--analyze-beats") || args.contains("--apply-beat-map") || args.contains("--quantize-audio"))
        return runBeatMapCommand(args);
    if (args.contains("--latency-report"))
    {
        Session s;
        if(auto result=loadSession(file("--latency-report"),s); result.failed())return failure(result.getErrorMessage());
        const auto target=file("--output");
        if (target==File{} || target.exists() || !target.hasFileExtension("json"))return failure("Choose a new JSON report path.");
        Engine engine;
        if(args.contains("--vst-folder"))
        {
            const auto folder=file("--vst-folder");
            if(!folder.isDirectory())return failure("Select a VST3 directory.");
            engine.scanPlugins(FileSearchPath(folder.getFullPathName()),false);
        }
        LatencySnapshot snapshot;
        if(auto result=engine.renderLatencyReport(s,snapshot);result.failed())return failure(result.getErrorMessage());
        if(auto written=snapshot->write(s,target);written.failed())return failure(written.getErrorMessage());
        std::cout<<target.getFullPathName()<<'\n';return 0;
    }
    if (args.contains("--import-midi"))
    {
        Session s;
        const auto dest = file("--output");
        if (auto r = makeMidiProject(file("--import-midi"), dest, s); r.failed())
            return failure(r.getErrorMessage());
        std::cout << sessionFile(s).getFullPathName().toStdString() << '\n';
        return 0;
    }
    if (args.contains("--export-conductor"))
    {
        Session s;
        if (auto r = loadSession(file("--export-conductor"), s); r.failed())
            return failure(r.getErrorMessage());
        const auto out = file("--output");
        if (out == File{} || out.exists() || !out.hasFileExtension("mid;midi"))
            return failure("Choose a new MIDI output file.");
        if (auto r = out.getParentDirectory().createDirectory(); r.failed())
            return failure(r.getErrorMessage());
        TemporaryFile tmp(out);
        if (auto r =
                exportMidiConductor(s, tmp.getFile(), timeline::bounds(s, args.contains("--loop-range")));
            r.failed())
            return failure(r.getErrorMessage());
        if (!publishNewFile(tmp.getFile(), out))
            return failure("Could not publish the MIDI conductor.");
        std::cout << out.getFullPathName().toStdString() << '\n';
        return 0;
    }
    if(args.contains("--score-guide"))
    {
        Session s;if(auto r=loadSession(file("--score-guide"),s);r.failed())return failure(r.getErrorMessage());
        const bool loop=args.contains("--loop-range");
        auto index=[&](const String& flag){const auto v=arg(flag);return v.isNotEmpty() && v.containsOnly("0123456789")?v.getIntValue()-1:-1;};
        if(loop && (args.contains("--track") || args.contains("--clip")))return failure("Choose a MIDI clip or a loop range.");
        const int track=index("--track"),clip=args.contains("--clip")?index("--clip"):0;
        if(!loop && (track<0 || clip<0))return failure("Choose --track N and optionally --clip N (one-based), or use --loop-range.");
        const auto guide=lyria::scoreGuide(s,track,clip,loop);
        if(guide.isEmpty())return failure("No MIDI notes in the selected clip or loop.");
        if(!args.contains("--output")){std::cout<<guide.toStdString()<<'\n';return 0;}
        const auto out=file("--output");
        if(out==File{} || out.exists() || !out.hasFileExtension("txt"))return failure("Choose a new .txt file for the score guide.");
        if(auto r=out.getParentDirectory().createDirectory();r.failed())return failure(r.getErrorMessage());
        TemporaryFile tmp(out);
        if(!tmp.getFile().replaceWithText(guide+"\n") || !publishNewFile(tmp.getFile(),out))return failure("Could not publish the new score guide.");
        std::cout<<out.getFullPathName().toStdString()<<'\n';return 0;
    }
    if (args.contains("--articulate-midi"))
    {
        Session s;
        if (auto loaded = loadSession(file("--articulate-midi"), s); loaded.failed()) return failure(loaded.getErrorMessage());
        const int track = numbered(arg("--track")), clip = numbered(arg("--clip"));
        if (!isPositiveAndBelow(track, int(s.tracks.size()))) return failure("Choose a one-based MIDI --track number.");
        auto &channel = s.tracks[size_t(track)];
        if (channel.type != "midi" || channel.freeze || !isPositiveAndBelow(clip, int(channel.clips.size())))
            return failure("Choose an editable MIDI clip with --clip.");
        const auto destination = file("--output");
        if (destination == File{} || destination.exists() || destination.isSymbolicLink() ||
            destination.getParentDirectory() != s.folder || !destination.hasFileExtension("undercut"))
            return failure("Choose a new sibling .undercut manifest.");
        const bool legato = args.contains("--legato");
        if (legato == args.contains("--gate")) return failure(juce::String::fromUTF8(u8"Choose --gate 1–400 or --legato."));
        const auto amount = automation::quantity(arg("--gate"));
        if (!legato && (!amount || (amount->unit.isNotEmpty() && amount->unit != "%") || amount->value < 1. || amount->value > 400.))
            return failure("Enter a gate from 1 to 400 percent.");
        auto &source = channel.clips[size_t(clip)];
        std::set<int> selection;
        for (int i = 0; i < int(source.notes.size()); ++i) selection.insert(i);
        const auto mode = legato ? midi::LengthEdit::legato : midi::LengthEdit::gate;
        if (!midi::articulate(source, selection, mode, legato ? 100. : amount->value))
            return failure("The operation left the note lengths unchanged.");
        if (auto saved = midiComp::commitEdits(source, legato ? "Legato edit" : "Gate edit"); saved.failed())
            return failure(saved.getErrorMessage());
        if (auto saved = saveSessionSnapshot(s, destination); saved.failed()) return failure(saved.getErrorMessage());
        std::cout << destination.getFullPathName() << '\n';
        return 0;
    }
    if (args.contains("--move-clip-to-track"))
    {
        Session s;
        if (auto loaded = loadSession(file("--move-clip-to-track"), s); loaded.failed()) return failure(loaded.getErrorMessage());
        const int from = numbered(arg("--track")), to = numbered(arg("--to-track")), clip = numbered(arg("--clip"));
        if (!isPositiveAndBelow(from, int(s.tracks.size())) || !isPositiveAndBelow(to, int(s.tracks.size())) ||
            !isPositiveAndBelow(clip, int(s.tracks[size_t(from)].clips.size())))
            return failure("Choose one-based --track, --clip and --to-track numbers.");
        const auto destination = file("--output");
        if (destination == File{} || destination.exists() || destination.isSymbolicLink() ||
            destination.getParentDirectory() != s.folder || !destination.hasFileExtension("undercut"))
            return failure("Choose a new sibling .undercut manifest.");
        const auto &channel = s.tracks[size_t(from)];
        const auto target = s.tracks[size_t(to)].id;
        clipBatch::Selection moved;
        bool warped = false;
        if (auto result = clipBatch::moveToTrack(s, {{channel.id, channel.clips[size_t(clip)].id}}, target, moved, warped);
            result.failed()) return failure(result.getErrorMessage());
        if (auto saved = saveSessionSnapshot(s, destination); saved.failed()) return failure(saved.getErrorMessage());
        std::cout << destination.getFullPathName() << '\n';
        return 0;
    }
    if (args.contains("--print-channel"))
    {
        Session s;
        if (auto loaded = loadSession(file("--print-channel"), s); loaded.failed()) return failure(loaded.getErrorMessage());
        const auto destination = file("--output");
        if (destination == File{} || destination.exists() || destination.isSymbolicLink() ||
            destination.getParentDirectory() != s.folder || !destination.hasFileExtension("undercut"))
            return failure("Choose a new sibling .undercut manifest.");
        const auto track = numbered(arg("--track"));
        if (!isPositiveAndBelow(track, int(s.tracks.size()))) return failure("Choose a one-based --track number.");
        const auto &channel = s.tracks[size_t(track)];
        String clip;
        if (args.contains("--clip"))
        {
            const auto item = numbered(arg("--clip"));
            if (args.contains("--loop-range") || !isPositiveAndBelow(item, int(channel.clips.size())))
                return failure("Choose a one-based --clip number or --loop-range.");
            clip = channel.clips[size_t(item)].id;
        }
        double tail = s.exportTailSeconds;
        if (args.contains("--tail-seconds"))
        {
            const auto value = automation::quantity(arg("--tail-seconds"));
            if (!value || value->unit.isNotEmpty()) return failure("Enter the tail length in seconds.");
            tail = value->value;
        }
        trackPrint::Job job;
        if (auto ready = job.begin(s, channel.id, clip, tail); ready.failed()) return failure(ready.getErrorMessage());
        Engine engine(false);
        if (args.contains("--vst-folder"))
        {
            const auto folder = file("--vst-folder");
            if (!folder.isDirectory()) return failure("Choose a VST3 folder.");
            engine.scanPlugins(FileSearchPath(folder.getFullPathName()), false);
        }
        if (auto issue = engine.exportAudio(job.renderSession(s), job.pendingAudio(), job.sourceIndex()); issue.isNotEmpty())
            return failure(issue);
        Session next;
        int added = -1;
        if (auto placed = job.publish(s, next, added); placed.failed()) return failure(placed.getErrorMessage());
        if (auto saved = saveSessionSnapshot(next, destination); saved.failed()) return failure(saved.getErrorMessage());
        job.keep();
        std::cout << destination.getFullPathName() << '\n';
        return 0;
    }
    if (args.contains("--create-demo") || args.contains("--export-factory-presets"))
    {
        const bool demo = args.contains("--create-demo");
        auto destination = file(demo ? "--create-demo" : "--export-factory-presets");
        if (destination == File{} || destination.exists())
            return failure("Choose a new directory.");
        if (auto r = destination.getParentDirectory().createDirectory(); r.failed())
            return failure(r.getErrorMessage());
        auto stage = destination.getSiblingFile(".pending-" + Uuid().toString());
        if (auto r = stage.createDirectory(); r.failed())
            return failure(r.getErrorMessage());
        ScopeGuard discard{[&]
                           {
                               if (stage.exists())
                                   stage.deleteRecursively();
                           }};
        if (demo)
        {
            Session s;
            Example selected=Example::afterHours;
            for(const auto& entry:examples)
                if(*entry.flag && args.contains(entry.flag))
                {
                    if(selected!=Example::afterHours)return failure("Choose one factory arrangement.");
                    selected=entry.id;
                }
            if(auto r=createFactoryProject(selected,stage,s);r.failed())
                return failure(r.getErrorMessage());
        }
        else
        {
            for (const auto *id :
                 {"synth", "pad", "eq", "compressor", "limiter", "multiband", "spectral-eq", "vector", "reverb", "parallax",
                  "tide-rider", "meridian", "echo", "chorus", "flanger", "crusher", "saturator", "pulse-duck", "transient", "pendulum"})
            {
                auto device = createBuiltin(id);
                if (!device)
                    return failure("Could not open a factory device.");
                auto dir = stage.getChildFile(File::createLegalFileName(device->getName()));
                if (auto r = dir.createDirectory(); r.failed())
                    return failure(r.getErrorMessage());
                for (int i = 0; i < device->getNumPrograms(); ++i)
                {
                    device->setCurrentProgram(i);
                    MemoryBlock data;
                    if (auto r = presets::capture(*device, id, data); r.failed())
                        return failure(r.getErrorMessage());
                    auto name = String(i + 1).paddedLeft('0', 2) + " " +
                                File::createLegalFileName(device->getProgramName(i).replace(" / ", " - "));
                    if (!dir.getChildFile(name + ".vstpreset").replaceWithData(data.getData(), data.getSize()))
                        return failure("Could not write the factory preset bank.");
                }
                std::vector<std::pair<String, PluginSlot>> extras;
                const StringRef builtin(id);
                if (builtin == StringRef("echo"))
                    extras.emplace_back("06 Pocket Swing.vstpreset", grooveEcho::pocketSwing(30.f));
                else if (builtin == StringRef("reverb"))
                    extras.emplace_back("09 Ducked plate.vstpreset", duckedPlate::patch());
                else if (builtin == StringRef("pendulum"))
                    extras.emplace_back("06 Anchored sway.vstpreset", anchoredSway::patch());
                else if (builtin == StringRef("compressor"))
                    extras.emplace_back("06 RMS glue.vstpreset", rmsGlue::patch());
                else if (builtin == StringRef("saturator"))
                {
                    extras.emplace_back("06 Bass-safe heat.vstpreset", bassSafeHeat::patch());
                    extras.emplace_back("07 Valve rail.vstpreset", alloyColours::valveRail());
                    extras.emplace_back("08 Rounded drums.vstpreset", alloyColours::roundedDrums());
                }
                for (const auto &[extraName, extra] : extras)
                {
                    MemoryBlock state, data;
                    if (!state.fromBase64Encoding(extra.state) || state.isEmpty())
                        return failure("Could not prepare " + extraName);
                    device->setStateInformation(state.getData(), int(state.getSize()));
                    if (auto r = presets::capture(*device, id, data); r.failed())
                        return failure(r.getErrorMessage());
                    if (!dir.getChildFile(extraName).replaceWithData(data.getData(), data.getSize()))
                        return failure("Could not write " + extraName);
                }
            }
        }
        if (!publishNewFile(stage, destination))
            return failure("The requested directory is no longer available.");
        std::cout << (demo ? destination.getChildFile("Session.undercut") : destination)
                         .getFullPathName()
                         .toStdString()
                  << '\n';
        return 0;
    }
    File audio = file("--analyze-audio"), report = file("--report");
    const bool targeted = args.contains("--target-lufs");
    const bool peakReduction = args.contains("--max-peak-reduction");
    const bool variants = args.contains("--master-variants");
    const bool comparison = args.contains("--master-comparison");
    if (comparison && (!args.contains("--render-project") || variants || targeted || args.contains("--ceiling-dbtp") ||
                       peakReduction || args.contains("--no-dither") || args.contains("--premaster") || args.contains("--stem") ||
                       args.contains("--stem-set") || args.contains("--midi-track") || args.contains("--layout") ||
                       args.contains("--report") || args.contains("--stereo-report") || args.contains("--render-bits") ||
                       args.contains("--analyze-audio")))
        return failure("Use --master-comparison with --render-project and a new output folder. Both prints are stereo float WAVs.");
    if (variants && (!args.contains("--render-project") || targeted || args.contains("--ceiling-dbtp") ||
                     peakReduction || args.contains("--no-dither") || args.contains("--premaster") || args.contains("--stem") ||
                     args.contains("--stem-set") || args.contains("--midi-track") || args.contains("--layout") ||
                     args.contains("--report") || args.contains("--stereo-report") || args.contains("--render-bits")))
        return failure("Use --master-variants with a final --render-project mixdown and a new output directory. Put the individual formats in the JSON settings.");
    if ((targeted || peakReduction || args.contains("--ceiling-dbtp") || args.contains("--no-dither")) &&
        (!targeted || !args.contains("--render-project") || args.contains("--premaster") ||
         args.contains("--stem") || args.contains("--stem-set") || args.contains("--midi-track") || args.contains("--layout")))
        return failure("Use --target-lufs with a final stereo --render-project mixdown.");
    std::optional<masterDelivery::Receipt> delivery;
    const File imageReport=file("--stereo-report");
    if(args.contains("--stereo-report") && (args.contains("--stem-set") || args.contains("--midi-track")))
        return failure("A stereo report measures a single audio file.");
    if(args.contains("--stereo-report") && (imageReport==File{} || !imageReport.hasFileExtension("json") ||
       imageReport.exists() || imageReport==report || imageReport==file("--output")))
        return failure("Choose a separate new .json file for the stereo report.");
    if (args.contains("--report") && (report == File{} || report.exists()))
        return failure("Choose a new path for the measurement report.");
    if (args.contains("--render-project"))
    {
        auto source = file("--render-project");
        Session s;
        auto loaded = loadSession(source, s);
        if (loaded.failed())
            return failure(loaded.getErrorMessage());
        if(args.contains("--render-bits"))
        {
            const auto choice=arg("--render-bits");
            if(!StringArray{"16","24","32"}.contains(choice))return failure("Choose --render-bits 16, 24 or 32.");
            s.renderBits=choice.getIntValue();
        }
        if(args.contains("--render-rate"))
        {
            const auto choice=arg("--render-rate");
            if(!StringArray{"44100","48000","88200","96000"}.contains(choice))return failure("Choose a supported sample rate.");
            s.renderRate=choice.getIntValue();
        }
        if (args.contains("--premaster"))
        {
            if (args.contains("--midi-track") || args.contains("--stem-set") || args.contains("--stem"))
                return failure("--premaster applies to a stereo mix.");
        }
        if (args.contains("--midi-track"))
        {
            const auto number = arg("--midi-track");
            const auto track = number.getIntValue() - 1;
            auto target = file("--output");
            if (args.contains("--stem") || args.contains("--report") || args.contains("--tail-seconds") ||
                args.contains("--stem-set") || number.isEmpty() || !number.containsOnly("0123456789") ||
                !isPositiveAndBelow(track, (int)s.tracks.size()) || !target.hasFileExtension("mid;midi") ||
                target.exists())
                return failure("Choose one MIDI track number and a new .mid output path.");
            if (auto result = target.getParentDirectory().createDirectory(); result.failed())
                return failure(result.getErrorMessage());
            TemporaryFile tmp(target);
            auto result =
                exportMidi(s, track, tmp.getFile(), timeline::bounds(s, args.contains("--loop-range")));
            if (result.failed())
                return failure(result.getErrorMessage());
            if (!publishNewFile(tmp.getFile(), target))
                return failure("Could not publish the MIDI file at a new path.");
            std::cout << target.getFullPathName().toStdString() << '\n';
            return 0;
        }
        if (args.contains("--tail-seconds"))
        {
            const auto value = arg("--tail-seconds");
            auto tail = value.getDoubleValue();
            if (value.isEmpty() || !value.containsOnly("0123456789.") || !value.containsAnyOf("0123456789") ||
                value.indexOfChar('.') != value.lastIndexOfChar('.') || !std::isfinite(tail) || tail < 0 ||
                tail > 120)
                return failure("--tail-seconds accepts a WAV tail from 0 to 120 seconds.");
            s.exportTailSeconds = tail;
        }
        int track = -1;
        if (args.contains("--stem"))
        {
            auto index = arg("--stem");
            if (index.isEmpty() || !index.containsOnly("0123456789") || index.getIntValue() < 1 ||
                index.getIntValue() > (int)s.tracks.size())
                return failure("Stem must be a one-based track number from this session.");
            track = index.getIntValue() - 1;
        }
        audio = file("--output");
        if (audio == File{})
            return failure("--render-project requires --output with a new file or stem-set directory.");
        if (audio.exists() || audio == report)
            return failure("Audio and measurement outputs require distinct new paths.");
        Engine e;
        if (args.contains("--vst-folder"))
        {
            auto plugins = file("--vst-folder");
            if (!plugins.isDirectory())
                return failure("Plug-in directory unavailable.");
            e.scanPlugins(FileSearchPath(plugins.getFullPathName()), false);
        }
        if (comparison)
        {
            if (auto issue = e.exportMasterComparison(std::move(s), audio, args.contains("--loop-range"));
                issue.isNotEmpty())
                return failure(issue);
            std::cout << audio.getFullPathName().toStdString() << '\n';
            return 0;
        }
        if (variants)
        {
            std::vector<masterDelivery::Variant> profiles;
            if (auto result = masterDelivery::readVariants(file("--master-variants"), profiles); result.failed())
                return failure(result.getErrorMessage());
            masterDelivery::BatchReceipt receipt;
            const auto issue = e.exportMasterVariants(std::move(s), audio, args.contains("--loop-range"), profiles, receipt);
            if (issue.isNotEmpty()) return failure(issue);
            std::cout << audio.getFullPathName().toStdString() << '\n' << receipt.summary().toStdString() << '\n';
            return 0;
        }
        if (args.contains("--stem-set"))
        {
            const auto kind = arg("--stem-set");
            if (args.contains("--stem") || report != File{} || (kind != "master-feeds" && kind != "channels"))
                return failure("Use --stem-set master-feeds or channels with a new output directory.");
            StemBatch batch;
            const bool feeds = kind == "master-feeds";
            const bool loop = args.contains("--loop-range");
            if (auto r = batch.begin(s, audio, feeds, loop); r.failed())
                return failure(r.getErrorMessage());
            if (feeds)
            {
                auto issue = e.exportMasterFeeds(s, batch, loop);
                if (issue.isNotEmpty())
                    return failure(issue);
            }
            else
                for (int i = 0; i < batch.size(); ++i)
                {
                    auto issue = e.exportAudio(s, batch.wav(i), batch.track(i), loop, feeds);
                    if (issue.isNotEmpty())
                        return failure(issue);
                }
            if (auto r = batch.publish(); r.failed())
                return failure(r.getErrorMessage());
            std::cout << audio.getFullPathName().toStdString() << '\n';
            return 0;
        }
        if (!audio.hasFileExtension("wav;wave;bwf"))
            return failure("Choose a WAV extension for the output.");
        if (auto r = audio.getParentDirectory().createDirectory(); r.failed())
            return failure(r.getErrorMessage());
        if (targeted)
        {
            masterDelivery::Settings target;
            const auto ceiling = args.contains("--ceiling-dbtp") ? arg("--ceiling-dbtp") : String("-1");
            if (auto r = masterDelivery::readSettings(arg("--target-lufs"), ceiling, s.renderBits,
                                                      !args.contains("--no-dither"), target,
                                                      peakReduction ? arg("--max-peak-reduction") : String("0")); r.failed())
                return failure(r.getErrorMessage());
            delivery.emplace();
            const auto issue = e.exportDelivery(std::move(s), audio, args.contains("--loop-range"), target, *delivery);
            if (issue.isNotEmpty()) return failure(issue);
        }
        else
        {
            TemporaryFile pendingAudio(audio);
            const auto issue = e.exportAudio(s, pendingAudio.getFile(), track, args.contains("--loop-range"),args.contains("--premaster"));
            if (issue.isNotEmpty()) return failure(issue);
            if (!publishNewFile(pendingAudio.getFile(), audio))
                return failure("The destination is no longer available as a new file.");
        }
        std::cout << audio.getFullPathName().toStdString() << '\n';
        if (!delivery && report == File{} && imageReport==File{})
            return 0;
    }
    if (!audio.existsAsFile())
        return failure("Select an audio file for measurement.");
    const auto deliverySummary = delivery ? delivery->summary() + "\n\n" : String{};
    RenderReport measurement;
    auto layout = AnalysisLayoutHint::declared;
    if (args.contains("--layout"))
    {
        const auto spec = arg("--layout");
        if (spec == "5.0")
            layout = AnalysisLayoutHint::fiveLRCLsRs;
        else if (spec == "5.1")
            layout = AnalysisLayoutHint::sixLRCLfeLsRs;
        else if (spec == "7.1")
            layout = AnalysisLayoutHint::eightLRCLfeBLBRSlSr;
        else
            return failure("Choose 5.0, 5.1 or 7.1 for an explicitly known unlabeled PCM speaker order.");
    }
    if (delivery)
        measurement = std::move(delivery->output);
    else if (auto result = analyseRender(audio, measurement, {}, {}, layout); result.failed())
        return failure(result.getErrorMessage());
    if(imageReport!=File{})
    {
        if(!measurement.stereoImage)return failure("A stereo report requires a two-channel source.");
        if(auto r=imageReport.getParentDirectory().createDirectory();r.failed())return failure(r.getErrorMessage());
        TemporaryFile out(imageReport);
        if(!out.getFile().replaceWithText(JSON::toString(measurement.stereoMeasurement(),false,15)) ||
           !publishNewFile(out.getFile(),imageReport))return failure("Could not publish stereo measurements.");
    }
    auto summary = deliverySummary + measurement.summary();
    std::cout << summary.toStdString() << '\n';
    if (report != File{})
    {
        if (auto r = report.getParentDirectory().createDirectory(); r.failed())
            return failure(r.getErrorMessage());
        TemporaryFile pending(report);
        if (!pending.getFile().replaceWithText(summary, false, false, "\n") ||
            !publishNewFile(pending.getFile(), report))
            return failure("Could not save measurement.");
    }
    return 0;
}
} // namespace studio
