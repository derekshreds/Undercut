#include "Studio.h"
#include "../Model/Conductor.h"
#include "../AI/TakeScore.h"
#include "../Model/MidiComp.h"
#include "../Model/MidiCycle.h"
#include "../Model/MidiTakeFiles.h"
#include "../Engine/MidiTakeCompare.h"
#include "../Engine/Render.h"
#include "../Model/Timeline.h"

namespace studio
{
using namespace juce;
namespace
{
std::pair<int, int> locateMidi(const Session &s, const String &track, const String &clip)
{
    for (int t = 0; t < int(s.tracks.size()); ++t)
        if (s.tracks[size_t(t)].id == track && s.tracks[size_t(t)].type == "midi")
            for (int c = 0; c < int(s.tracks[size_t(t)].clips.size()); ++c)
                if (s.tracks[size_t(t)].clips[size_t(c)].id == clip)
                    return {t, c};
    return {-1, -1};
}
} // namespace
void Studio::printVectorArpeggioClip(const String& trackId, const String& clipId)
{
    if (recording || exporting || startupAudioPreparing || audibleConductor)
    {
        notify("Finish the active recording, export or audio preparation before printing an arpeggio.");
        return;
    }
    auto snapshot = session;
    engine.capturePluginState(snapshot);
    const auto project = sessionFile(snapshot);
    const auto revision = projectOpenRevision, edit = editSerial;
    notify(juce::String::fromUTF8(u8"Printing Vector arpeggio…"));
    if (!Thread::launch([safe = SafePointer<Studio>(this), snapshot = std::move(snapshot),
                         trackId, clipId, project, revision, edit]
        {
            Track printed;
            const auto result = printVectorArpeggio(snapshot, trackId, clipId, printed);
            MessageManager::callAsync([safe, trackId, clipId, project, revision, edit,
                                       result, printed = std::move(printed)]() mutable
            {
                if (!safe || safe->projectOpenRevision != revision || sessionFile(safe->session) != project)
                    return;
                if (safe->editSerial != edit)
                {
                    safe->notify("The arrangement changed while the arpeggio was printing.");
                    return;
                }
                if (result.failed())
                {
                    safe->showProblem(result.getErrorMessage());
                    return;
                }
                const auto [source, clip] = locateMidi(safe->session, trackId, clipId);
                if (source < 0 || clip < 0) return;
                auto next = safe->session;
                const auto index = source + 1;
                next.tracks.insert(next.tracks.begin() + index, std::move(printed));
                safe->commitClipBatch(std::move(next), false, [safe, index](Result committed)
                {
                    if (!safe) return;
                    if (committed.failed())
                    {
                        safe->showProblem(committed.getErrorMessage());
                        return;
                    }
                    safe->arrangement.refresh();
                    safe->arrangement.selectTrack(index);
                    safe->select(index);
                    safe->arrangement.editMidi();
                    safe->notify("Arpeggio notes printed on a new muted track.");
                });
            });
        }))
        notify("Could not start the arpeggio print.");
}

Result Studio::auditionMidiSource(const String &id, const String &clipId, const String &takeId, double cursor)
{
    const auto [t, c] = locateMidi(session, id, clipId);
    if (recording || exporting || t < 0 || session.tracks[size_t(t)].freeze)
        return Result::fail("Choose a live MIDI take to audition.");
    if (!engine.devices().getCurrentAudioDevice())
        return Result::fail("Choose an output device in audio settings.");
    Session draft = session;
    auto &clip = draft.tracks[size_t(t)].clips[size_t(c)];
    const auto &folder = clip.midiComp;
    auto take =
        std::find_if(folder.takes.begin(), folder.takes.end(), [&](const auto &v) { return v.id == takeId; });
    if (take == folder.takes.end())
        return Result::fail("This MIDI take is unavailable.");
    draft.loopStart = clip.beat + std::max(0., take->start - folder.viewStart);
    draft.loopEnd = clip.beat + std::min(clip.length, take->start + take->length - folder.viewStart);
    if (draft.loopEnd <= draft.loopStart)
        return Result::fail("The performance is outside this clip view.");
    const auto name = take->name;
    if (auto r = midiComp::selectWhole(clip, takeId); r.failed())
        return r;
    stopMidiSource();
    if (!beginClipPreview())
        return Result::fail("Finish recording or exporting before auditioning.");
    const double before = engine.position();
    if (!engine.updateMidiTrack(draft, id))
        return Result::fail("The instrument track changed before preview.");
    previewMidiTrack = id;
    previewMidiBeat = before;
    draft.loopEnabled = true;
    engine.setRanges(draft);
    engine.seek(cursor >= draft.loopStart && cursor < draft.loopEnd ? cursor : draft.loopStart);
    engine.play();
    notify("Auditioning " + name);
    return Result::ok();
}
void Studio::stopMidiSource()
{
    if (previewMidiTrack.isEmpty())
        return;
    const String id = previewMidiTrack;
    previewMidiTrack.clear();
    engine.stop();
    engine.updateMidiTrack(session, id);
    engine.setRanges(session);
    engine.seek(previewMidiBeat);
    notify("MIDI comp restored");
}
void Studio::importMidiSource(const String &trackId, const String &clipId)
{
    auto [t, c] = locateMidi(session, trackId, clipId);
    if (recording || exporting || t < 0 || session.tracks[size_t(t)].freeze)
        return;
    stopMidiSource();
    chooser = std::make_unique<FileChooser>("Add a MIDI performance as a take",
                                            session.folder.getChildFile("Sources/MIDI"), "*.mid;*.midi");
    const auto project = sessionFile(session);
    chooser->launchAsync(
        FileBrowserComponent::openMode | FileBrowserComponent::canSelectFiles,
        [safe = SafePointer<Studio>(this), trackId, clipId, project](const FileChooser &picker)
        {
            if (!safe || sessionFile(safe->session) != project || !picker.getResult().existsAsFile())
                return;
            const auto [tr, ci] = locateMidi(safe->session, trackId, clipId);
            if (tr < 0)
                return;
            const auto beat = safe->session.tracks[size_t(tr)].clips[size_t(ci)].beat;
            auto snapshot = std::make_shared<Session>(safe->session);
            const auto file = picker.getResult();
            Thread::launch(
                [safe, trackId, clipId, project, beat, snapshot, file]
                {
                    auto takes = std::make_shared<std::vector<MidiTake>>();
                    auto issue = collectMidiTakeFile(*snapshot, file, beat, *takes);
                    MessageManager::callAsync(
                        [safe, trackId, clipId, project, beat, snapshot, takes, issue]
                        {
                            if (!safe || sessionFile(safe->session) != project)
                                return;
                            if (issue.failed())
                            {
                                safe->showProblem(issue.getErrorMessage());
                                return;
                            }
                            auto apply = [safe, trackId, clipId, project, beat, snapshot, takes](int i)
                            {
                                if (!safe || safe->recording || safe->exporting ||
                                    sessionFile(safe->session) != project || i < 1 ||
                                    i > int(takes->size()) + 1)
                                    return;
                                const auto [tr, ci] = locateMidi(safe->session, trackId, clipId);
                                if (tr < 0 || safe->session.tracks[size_t(tr)].freeze)
                                    return;
                                auto &target = safe->session.tracks[size_t(tr)].clips[size_t(ci)];
                                if (takes->front().ticksPerQuarter == 0 &&
                                    (target.beat != beat || snapshot->bpm != safe->session.bpm ||
                                     JSON::toString(conductorSettings(*snapshot)) !=
                                         JSON::toString(conductorSettings(safe->session))))
                                {
                                    safe->notify("The recording clock changed. Add the MIDI file again.");
                                    return;
                                }
                                Clip edit = target;
                                String added;
                                for (int n = 0; n < int(takes->size()); ++n)
                                    if (i == n + 1 || i == int(takes->size()) + 1)
                                    {
                                        if (auto r = midiComp::addTake(edit, (*takes)[size_t(n)], &added);
                                            r.failed())
                                        {
                                            safe->showProblem(r.getErrorMessage());
                                            return;
                                        }
                                    }
                                safe->stopMidiSource();
                                target = std::move(edit);
                                safe->arrangement.onMidiPerformanceChange(trackId);
                                safe->arrangement.editMidiTakes(tr, ci, added);
                                safe->notify("Added MIDI performance to take lanes");
                            };
                            if (takes->size() == 1)
                            {
                                apply(1);
                                return;
                            }
                            PopupMenu menu;
                            menu.addSectionHeader("Performance to add");
                            for (int i = 0; i < int(takes->size()); ++i)
                                menu.addItem(1 + i, String((*takes)[size_t(i)].sourceTrack + 1) + "   " +
                                                        (*takes)[size_t(i)].name);
                            menu.addSeparator();
                            menu.addItem(int(takes->size()) + 1, "Add each performance as a separate take");
                            menu.showMenuAsync(PopupMenu::Options().withTargetComponent(&safe->arrangement),
                                               std::move(apply));
                        });
                });
        });
}
void Studio::guideMidiSource(const String &tr, const String &ci, const String &id)
{
    if (recording || exporting)
        return;
    auto [t, c] = locateMidi(session, tr, ci);
    if (t < 0)
        return;
    lyria::TakeScore draft;
    if (auto r = lyria::takeScore(session, t, c, id, draft); r.failed())
    {
        showProblem(r.getErrorMessage());
        return;
    }
    stopMidiSource();
    openGenerator();
    if (generator && !generator->reviewTakeScore(draft.text, draft.name, draft.bpm))
        notify("Finish the open score review before choosing a different take.");
}
void Studio::exportMidiSource(const String &tr, const String &ci, const String &id)
{
    auto [t, c] = locateMidi(session, tr, ci);
    if (t < 0)
        return;
    const auto &takes = session.tracks[size_t(t)].clips[size_t(c)].midiComp.takes;
    auto item = std::find_if(takes.begin(), takes.end(), [&](const auto &a) { return a.id == id; });
    if (item == takes.end())
        return;
    const auto target = session.folder.getChildFile("Stems").getNonexistentChildFile(
        File::createLegalFileName(item->name), ".mid");
    const auto project = sessionFile(session);
    chooser = std::make_unique<FileChooser>("Export complete MIDI take", target, "*.mid");
    chooser->launchAsync(FileBrowserComponent::saveMode | FileBrowserComponent::canSelectFiles,
                         [safe = SafePointer<Studio>(this), project, tr, ci, id](const FileChooser &f)
                         {
                             if (!safe || sessionFile(safe->session) != project || f.getResult() == File{})
                                 return;
                             auto [row, col] = locateMidi(safe->session, tr, ci);
                             if (row < 0)
                                 return;
                             const auto target = f.getResult().withFileExtension(".mid");
                             if (auto r = exportMidiTake(safe->session, row, col, id, target); r.failed())
                                 safe->showProblem(r.getErrorMessage());
                             else
                                 safe->notify("Exported " + target.getFileName());
                         });
}
void Studio::compareMidiSources(const String &tr, const String &ci, const String &a, const String &b)
{
    if (recording || exporting)
        return;
    auto [t, c] = locateMidi(session, tr, ci);
    if (t < 0)
        return;
    stopMidiSource();
    engine.capturePluginState(session);
    MidiTakePair pair;
    if (auto r = prepareMidiTakePair(session, t, c, a, b, pair); r.failed())
    {
        showProblem(r.getErrorMessage());
        return;
    }
    const auto project = sessionFile(session);
    auto destination =
        session.folder.getChildFile("Comparisons/MIDI performances")
            .getNonexistentChildFile(
                File::createLegalFileName(pair.firstName + " and " + pair.secondName).substring(0, 70), "");
    exporting = true;
    notify(juce::String::fromUTF8(u8"Printing MIDI takes for comparison…"));
    auto safe = SafePointer<Studio>(this);
    printMidiTakePairAsync(
        engine, std::move(pair), destination, [safe] { return safe != nullptr; },
        [safe, destination, project](Result result)
        {
            if (!safe)
                return;
            safe->exporting = false;
            if (result.failed())
            {
                safe->showProblem(result.getErrorMessage());
                return;
            }
            if (sessionFile(safe->session) != project)
                return;
            safe->openReference(destination.getChildFile("A.wav"), destination.getChildFile("B.wav"));
            safe->notify("Printed MIDI performances in " + destination.getFileName());
        });
}
void Studio::invalidateMidiCompAudition()
{
    ++midiCompEditRevision;
    if (midiCompRender) midiCompRender->store(false, std::memory_order_relaxed);
    midiCompRender.reset();
    midiCompBaseline.reset();
}

void Studio::compareMidiComp(const String& track, const String& clip, const String& take, Range<double> beats,
                            AudioCompContext context)
{
    if (recording || exporting || startupAudioPreparing || audibleConductor || writeDirty)
    {
        notify("Finish the active recording, export or edit before comparing a MIDI range.");
        return;
    }
    stopMidiSource();
    auto snapshot = session;
    engine.capturePluginState(snapshot);
    auto pair = std::make_shared<MidiCompPair>();
    if (auto result = prepareMidiCompPair(snapshot, track, clip, take, beats, context, *pair); result.failed())
    {
        showProblem(result.getErrorMessage());
        return;
    }
    auto safe = SafePointer<Studio>(this);
    const auto revision = projectOpenRevision, serial = editSerial, edit = midiCompEditRevision;
    const auto project = sessionFile(session);
    auto alive = [safe, revision, project] {
        return safe && safe->projectOpenRevision == revision && sessionFile(safe->session) == project;
    };
    if (midiCompRender) midiCompRender->store(false, std::memory_order_relaxed);
    midiCompRender = std::make_shared<std::atomic<bool>>(true);
    const auto request = midiCompRender;
    notify(String::fromUTF8("Preparing the MIDI comparison. You can keep working…"));
    renderMidiCompPairAsync(engine.makeOfflinePeer(), pair, midiCompBaseline, request, alive,
        [safe, alive, pair, serial, edit, request](Result result, std::shared_ptr<MidiCompAudition> files) {
            if (!alive() || safe->midiCompRender != request) return;
            safe->midiCompRender.reset();
            auto live = safe->session;
            safe->engine.capturePluginState(live);
            if (safe->editSerial != serial || safe->midiCompEditRevision != edit ||
                safe->recording || safe->writeDirty || !sameCueMixRouting(pair->first, live))
            {
                safe->notify("The arrangement changed. Compare the MIDI range again.");
                return;
            }
            if (result.failed()) { safe->showProblem(result.getErrorMessage()); return; }
            safe->midiCompBaseline = files->baseline->inputDigest.isNotEmpty() ? files->baseline : nullptr;
            const auto a = files->current(), b = files->draft();
            const std::array stamps{ComparisonFileStamp::capture(a), ComparisonFileStamp::capture(b)};
            ReferenceWindow::ReviewDraft adopt = [safe, alive, stamps, pair, serial, edit](
                int side, std::function<bool()> current, std::function<void(String)> done) -> Result {
                if (!alive() || side != 1 || !current() || safe->editSerial != serial || safe->midiCompEditRevision != edit)
                    return Result::fail("The arrangement changed. Compare the MIDI range again.");
                if (safe->recording || safe->exporting || safe->startupAudioPreparing || safe->audibleConductor ||
                    safe->writeDirty || safe->engine.playing())
                    return Result::fail("Pause the arrangement and finish the current edit before applying B.");
                if (!std::all_of(stamps.begin(), stamps.end(), std::mem_fn(&ComparisonFileStamp::matchesDisk)))
                    return Result::fail("A comparison print changed. Compare the MIDI range again.");
                auto next = safe->session;
                safe->engine.capturePluginState(next);
                if (auto applied = applyMidiCompPair(next, *pair); applied.failed()) return applied;
                if (!safe->engine.updateMidiTrack(next, pair->trackId))
                    return Result::fail("The live instrument changed. Compare the MIDI range again.");
                safe->session = std::move(next);
                safe->checkpoint(pair->trackId);
                safe->arrangement.refresh();
                safe->notify("Applied B to the MIDI comp. Undo restores the earlier phrase.");
                done({});
                return Result::ok();
            };
            ReferenceWindow::TakeReview options;
            options.labels = {"Current MIDI comp", pair->takeName};
            safe->openReference(a, b, files, false, std::move(adopt), ReferenceWindow::CueReview::audioComp,
                                std::move(options));
            safe->notify(files->reusedCurrent ? "Reused the current comp in A. B is the newly printed alternate."
                                             : "A is the current MIDI comp. B is the selected take in this range.");
        });
}
void Studio::compareAudioComp(const String &track, const String &clip, const String &take, Range<double> beats,
                             AudioCompContext context)
{
    if (recording || exporting || startupAudioPreparing || audibleConductor)
    {
        notify("Finish the current recording, export or audio preparation before comparing takes.");
        return;
    }
    stopMidiSource();
    auto snapshot = session;
    engine.capturePluginState(snapshot);
    auto pair = std::make_shared<AudioCompPair>();
    if (auto r = prepareAudioCompPair(snapshot, track, clip, take, beats, context, *pair); r.failed())
    {
        showProblem(r.getErrorMessage());
        return;
    }
    const auto project = sessionFile(session);
    const auto revision = projectOpenRevision, serial = editSerial;
    const auto scope = context == AudioCompContext::track ? "Track" : "Mix";
    const auto destination = session.folder.getChildFile("Comparisons/Audio comp").getNonexistentChildFile(
        File::createLegalFileName(String(scope) + " - " + pair->takeName).substring(0, 70), "");
    std::shared_ptr<Engine> peer = engine.makeOfflinePeer();
    exporting = true;
    notify("Printing current comp and " + pair->takeName + juce::String::fromUTF8(u8"…"));
    auto safe = SafePointer<Studio>(this);
    printAudioCompPairAsync(
        *peer, pair, destination, [safe] { return safe != nullptr; },
        [safe, peer, pair, destination, project, revision, serial](Result result)
        {
            if (!safe)
                return;
            safe->exporting = false;
            if (sessionFile(safe->session) != project || safe->projectOpenRevision != revision)
                return;
            if (result.failed())
            {
                safe->showProblem(result.getErrorMessage());
                return;
            }
            const auto a = destination.getChildFile("A.wav"), b = destination.getChildFile("B.wav");
            const auto prints = std::array{ComparisonFileStamp::capture(a), ComparisonFileStamp::capture(b)};
            ReferenceWindow::ReviewDraft adopt = [safe, pair, prints, project, revision, serial](
                int side, std::function<bool()> current, std::function<void(String)> done) {
                if (!safe || side != 1 || !current() || safe->projectOpenRevision != revision ||
                    sessionFile(safe->session) != project || safe->editSerial != serial)
                    return Result::fail("The arrangement changed. Compare the take range again.");
                if (safe->recording || safe->exporting || safe->startupAudioPreparing || safe->audibleConductor ||
                    safe->writeDirty || safe->engine.playing())
                    return Result::fail("Pause the arrangement and finish the current edit before applying B.");
                if (!std::all_of(prints.begin(), prints.end(), std::mem_fn(&ComparisonFileStamp::matchesDisk)))
                    return Result::fail("A comparison print changed. Compare the take range again.");
                auto next = safe->session;
                safe->engine.capturePluginState(next);
                bool changed = false;
                if (auto applied = applyAudioCompPair(next, *pair, changed); applied.failed())
                    return applied;
                if (!changed)
                {
                    done({});
                    return Result::ok();
                }
                const bool prepareWarp = safe->hasElasticAudio(next);
                safe->commitClipBatch(std::move(next), prepareWarp, [safe, done](Result installed) {
                    if (!safe) return;
                    if (installed.wasOk())
                    {
                        safe->arrangement.refresh();
                        safe->notify("Applied B to the compared comp range. Undo restores the earlier edit.");
                    }
                    done(installed.getErrorMessage());
                });
                return Result::ok();
            };
            ReferenceWindow::TakeReview options;
            options.labels = {"Current comp", pair->takeName};
            safe->openReference(a, b, pair, false, std::move(adopt), ReferenceWindow::CueReview::audioComp,
                                std::move(options));
            safe->notify("Compare ready. A is the current comp and B is the selected take.");
        });
}
void Studio::finishMidiPasses()
{
    auto project = sessionFile(session);
    auto id = recordTrackId;
    const auto revision=projectOpenRevision;
    engine.finishMidiCycleRecordingAsync(
        [safe = SafePointer<Studio>(this), project, id, revision](Result result, MidiCycleCapture capture)
        {
            if (!safe)
                return;
            if (result.failed())
            {
                safe->showProblem(result.getErrorMessage());
                return;
            }
            if (sessionFile(safe->session) != project || safe->projectOpenRevision!=revision)
                return;
            if (capture.midiFile == File{} && capture.frames == 0)
            {
                if (!safe->recording) safe->notify("Count-in canceled before recording.");
                return;
            }
            safe->completedMidi.push_back(
                {project, revision, id, std::make_shared<MidiCycleCapture>(std::move(capture))});
            if (!safe->recording && !safe->exporting)
                safe->collectFinishedMidiPasses();
        });
}
void Studio::collectFinishedMidiPasses()
{
    if (completedMidi.empty() || recording || exporting || previewMidiTrack.isNotEmpty())
        return;
    auto item = std::move(completedMidi.front());
    completedMidi.pop_front();
    if (sessionFile(session) != item.project || projectOpenRevision!=item.revision)
        return;
    auto t = std::find_if(session.tracks.begin(), session.tracks.end(),
                          [&](const auto &v) { return v.id == item.track; });
    if (t == session.tracks.end() || t->freeze)
    {
        notify("The MIDI recording is available in Sources/Recordings.");
        return;
    }
    int track = int(t - session.tracks.begin());
    attachMidiCycle(track, *item.capture, active == track && !engine.playing());
}
void Studio::attachMidiCycle(int track, const MidiCycleCapture &capture, bool show)
{
    int clip = -1;
    bool changed = false;
    if (auto r = placeMidiCycle(session, track, capture, clip, &changed); r.failed())
    {
        showProblem(r.getErrorMessage());
        return;
    }
    const auto &t = session.tracks[size_t(track)];
    if (changed)
        arrangement.onMidiPerformanceChange(t.id);
    if (show)
    {
        select(track);
        arrangement.selectTrack(track);
        arrangement.editMidiTakes(track, clip);
    }
    if(!changed){notify("Opened the existing MIDI take folder.");return;}
    notify(capture.warning.isNotEmpty()
               ? capture.warning
               : "Kept " + String(int(capture.takes.size())) + " MIDI passes and the original recording");
}
void Studio::recoverMidiPasses(bool chooseRange)
{
    const auto *channel = selected();
    if (!channel || channel->type != "midi" || channel->freeze)
        return;
    const auto id = channel->id;
    const auto project = sessionFile(session);
    chooser = std::make_unique<FileChooser>(
        "Recover a MIDI cycle recording", session.folder.getChildFile("Sources/Recordings"), "*.mid;*.json");
    chooser->launchAsync(
        FileBrowserComponent::openMode | FileBrowserComponent::canSelectFiles,
        [safe = SafePointer<Studio>(this), id, project, chooseRange](const FileChooser &fc)
        {
            if (!safe || sessionFile(safe->session) != project || !fc.getResult().existsAsFile() ||
                safe->recording || safe->exporting)
                return;
            auto read = [safe, id, project, file = fc.getResult()](int first, int last)
            {
                if (!safe)
                    return;
                safe->notify("Reading MIDI recording...");
                Thread::launch(
                    [safe, id, project, file, first, last]
                    {
                        auto capture = std::make_shared<MidiCycleCapture>();
                        auto r = readMidiCycle(file, *capture, first, last);
                        MessageManager::callAsync(
                            [safe, id, project, capture, r]
                            {
                                if (!safe || sessionFile(safe->session) != project || safe->recording ||
                                    safe->exporting)
                                    return;
                                if (r.failed())
                                {
                                    safe->showProblem(r.getErrorMessage());
                                    return;
                                }
                                auto &tracks = safe->session.tracks;
                                auto t = std::find_if(tracks.begin(), tracks.end(),
                                                      [&](const auto &v) { return v.id == id; });
                                if (t != tracks.end() && !t->freeze)
                                    safe->attachMidiCycle(int(t - tracks.begin()), *capture);
                            });
                    });
            };
            if (!chooseRange)
            {
                read(1, 0);
                return;
            }
            safe->input("Recover MIDI passes", "Pass number or range, for example 2-5", "1",
                        [safe, read](String text)
                        {
                            if (!safe)
                                return;
                            auto parts = StringArray::fromTokens(text, "-", "");
                            parts.trim();
                            if (parts.isEmpty() || parts.size() > 2 ||
                                std::any_of(parts.begin(), parts.end(),
                                            [](const String &part)
                                            {
                                                return part.isEmpty() || part.length() > 7 ||
                                                       !part.containsOnly("0123456789");
                                            }))
                            {
                                safe->showProblem("Enter a pass number or an increasing range.");
                                return;
                            }
                            int first = parts[0].getIntValue(), last = parts[parts.size() - 1].getIntValue();
                            if (first < 1 || last < first)
                            {
                                safe->showProblem("Choose a positive, increasing pass range.");
                                return;
                            }
                            read(first, last);
                        });
        });
}
} // namespace studio
