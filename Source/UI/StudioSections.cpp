#include "../Model/Timeline.h"
#include "../Model/SectionMarkers.h"
#include "SongSectionsWindow.h"
#include "Studio.h"

namespace studio
{
void Studio::sectionMarkersChanged()
{
    checkpoint();
    undoStack.back().sectionMetadata = true;
    arrangement.refresh();
    if (generator)
        generator->refreshDraftCueBindings();
    if (sectionWindow)
        sectionWindow->refresh();
}
bool Studio::undoSongSections(bool redo)
{
    auto &take = redo ? redoStack : undoStack;
    auto &put = redo ? undoStack : redoStack;
    if (take.empty() || !take.back().sectionMetadata || writeArmed || writeDirty ||
        sessionFile(take.back().snapshot) != sessionFile(session))
        return false;
    HistoryEntry inverse{session, {}};
    inverse.sectionMetadata = true;
    put.push_back(std::move(inverse));
    auto &saved = take.back().snapshot;
    session.sections = std::move(saved.sections);
    session.sectionOrders = std::move(saved.sectionOrders);
    take.pop_back();
    lastEdit.sections = session.sections;
    lastEdit.sectionOrders = session.sectionOrders;
    ++editSerial;
    dirty = true;
    arrangement.refresh();
    if (generator)
        generator->refreshDraftCueBindings();
    if (sectionWindow)
        sectionWindow->refresh();
    repaint();
    notify(redo ? "Song sections restored" : "Song sections undone");
    return true;
}
void Studio::showSongSections(const juce::String &id)
{
    if (!sectionWindow)
    {
        SongSectionActions a;
        a.changed = [this] { sectionMarkersChanged(); };
        a.undo = [this](bool redo)
        {
            undo(redo);
            if (sectionWindow)
                sectionWindow->refresh();
        };
        a.revision = [this] { return editSerial; };
        a.canEdit = [this] { return !recording && !exporting; };
        a.canMoveSectionHere = [this] { return canEditLoopTimeHere(); };
        a.moveSectionHere = [this](const juce::String& id, SectionMove direction, std::function<void(juce::Result)> done)
        {
            using namespace juce;
            if (!canEditLoopTimeHere())
            {
                done(Result::fail("Stop playback and finish any active edit. Thaw frozen tracks before moving sections."));
                return;
            }
            auto snapshot = session;
            engine.capturePluginState(snapshot);
            const auto owner = projectOpenRevision, serial = editSerial;
            auto safe = Component::SafePointer<Studio>(this);
            if (!Thread::launch([safe, snapshot = std::move(snapshot), id, direction, owner, serial, done] {
                Session next;
                auto result = Result::ok();
                try { result = moveSectionHere(snapshot, id, direction, next); }
                catch (const std::exception&) { result = Result::fail("Could not prepare the section move."); }
                MessageManager::callAsync([safe, next = std::move(next), result, id, owner, serial, done]() mutable {
                    if (!safe) return;
                    auto verify = [safe, owner, serial] {
                        if (!safe || safe->projectOpenRevision != owner || safe->editSerial != serial || !safe->canEditLoopTimeHere())
                            return Result::fail("Section move canceled because the arrangement or transport changed.");
                        return Result::ok();
                    };
                    if (auto current = verify(); current.failed()) { done(current); return; }
                    if (result.failed()) { done(result); return; }
                    const auto destination = sectionMarkers::range(next, id).getStart();
                    safe->commitClipBatch(std::move(next), true, [safe, destination, done](Result installed) {
                        if (!safe) return;
                        if (installed.wasOk())
                        {
                            safe->engine.seek(destination);
                            safe->arrangement.refresh();
                            safe->arrangement.setPlayhead(destination);
                            if (safe->generator)
                            {
                                safe->generator->updateTempo(ConductorMap(safe->session).tempoAt(destination));
                                safe->generator->refreshDraftCueBindings();
                            }
                            safe->notify("Moved the selected section in this arrangement.");
                        }
                        done(installed);
                    }, true, std::move(verify));
                });
            })) done(Result::fail("Could not start preparing the section move."));
        };
        a.position = [this] { return engine.position(); };
        a.selectedTrack = [this] { return active; };
        a.seek = [this](double b)
        {
            if (!recording)
            {
                engine.seek(b);
                arrangement.setPlayhead(b);
            }
        };
        a.loop = [this](juce::Range<double> r)
        {
            if (recording || r.isEmpty())
                return;
            session.loopStart = r.getStart();
            session.loopEnd = r.getEnd();
            session.loopEnabled = true;
            commitRanges();
            engine.seek(r.getStart());
            arrangement.setPlayhead(r.getStart());
        };
        a.snapshot = [this]
        {
            Session copy = session;
            engine.capturePluginState(copy);
            return copy;
        };
        a.beginPreview = [this] { return beginClipPreview(); };
        a.renderPreview = [this](Session score, const juce::File &out, std::function<void(juce::String)> done)
        {
            std::shared_ptr<Engine> peer = engine.makeOfflinePeer();
            auto source = std::make_shared<Session>(std::move(score));
            source->renderRate = 48000;
            source->renderBits = 24;
            source->exportTailSeconds = 0;
            source->loopEnabled = false;
            peer->stageElastic(*source,
                               [peer, source, out, done = std::move(done)](juce::String issue)
                               {
                                   if (issue.isNotEmpty())
                                   {
                                       done(issue);
                                       return;
                                   }
                                   peer->exportAsync(*source, out, -1,
                                                     [peer, done](juce::String err) { done(err); });
                               });
        };
        a.openVersion = [safe = juce::Component::SafePointer<Studio>(this)](const juce::File &f)
        {
            if (safe)
                safe->requestOpen(f);
        };
        a.exportSections = [this] { exportSections(); };
        sectionWindow = std::make_unique<SongSectionsWindow>(session, *this, engine.devices(), std::move(a));
    }
    sectionWindow->refresh();
    sectionWindow->select(id);
    sectionWindow->setVisible(true);
    sectionWindow->toFront(true);
}
void Studio::publishLoopTime(bool repeat)
{
    using namespace juce;
    if (recording || exporting || startupAudioPreparing || audibleConductor) return;
    const auto revision = projectOpenRevision;
    const bool hasFrozen = std::any_of(session.tracks.begin(), session.tracks.end(), [](const auto &track) { return track.freeze.has_value(); });
    input(repeat ? "Repeat loop time in a new arrangement" : "Remove loop time in a new arrangement",
          hasFrozen ? "Name (frozen tracks thaw in the new copy)" : "Arrangement name",
          session.name.substring(0, 136) + (repeat ? " - Loop repeat" : " - Loop removed"),
          [safe = SafePointer<Studio>(this), repeat, revision](String name) {
              if (!safe || safe->projectOpenRevision != revision || safe->recording || safe->exporting ||
                  safe->startupAudioPreparing || safe->audibleConductor) return;
              auto snapshot = safe->session;
              safe->engine.capturePluginState(snapshot);
              safe->notify(juce::String::fromUTF8(u8"Preparing the new arrangement…"));
              if (!Thread::launch([safe, name, snapshot = std::move(snapshot), repeat, revision,
                                   serial = safe->editSerial] {
                    Session result;
                    Result status = Result::ok();
                    try
                    {
                        status = sectionMarkers::publishLoopVersion(snapshot,
                            repeat ? LoopTimeEdit::repeat : LoopTimeEdit::remove, name, result, {}, FrozenSectionPolicy::thawInCopy);
                    }
                    catch (const std::exception &)
                    {
                        status = Result::fail("Could not prepare the new arrangement.");
                    }
                    const auto file = status.wasOk() ? sessionFile(result) : File{};
                    MessageManager::callAsync([safe, file, revision, serial, status] {
                        if (!safe || safe->projectOpenRevision != revision) return;
                        if (status.failed()) { safe->showProblem(status.getErrorMessage()); return; }
                        safe->notify("Created " + file.getFileName());
                        if (safe->editSerial == serial && !safe->recording && !safe->exporting)
                            safe->requestOpen(file);
                    });
              })) safe->notify("Could not start preparing the new arrangement.");
          });
}

bool Studio::canEditLoopTimeHere() const
{
    return !recording && !exporting && !startupAudioPreparing && !audibleConductor && !writeDirty && !engine.playing() &&
           std::none_of(session.tracks.begin(), session.tracks.end(), [](const auto& track) { return track.freeze.has_value(); });
}

void Studio::editLoopTimeHere(LoopTimeEdit edit)
{
    using namespace juce;
    if (!canEditLoopTimeHere())
    {
        notify("Pause playback and finish any active edit. Thaw frozen tracks before editing loop time here.");
        return;
    }
    const auto loop = timeline::bounds(session, true);
    const auto destination = edit == LoopTimeEdit::repeat ? loop.getEnd() : loop.getStart();
    auto snapshot = session;
    engine.capturePluginState(snapshot);
    const auto owner = projectOpenRevision, serial = editSerial;
    auto safe = Component::SafePointer<Studio>(this);
    notify("Preparing the loop time edit...");
    if (!Thread::launch([safe, snapshot = std::move(snapshot), owner, serial, destination, edit] {
        Session next;
        auto result = Result::ok();
        try { result = arrangeLoopTimeHere(snapshot, edit, next); }
        catch (const std::exception&) { result = Result::fail("Could not prepare the loop time edit."); }
        MessageManager::callAsync([safe, next = std::move(next), result, owner, serial, destination, edit]() mutable {
            if (!safe || safe->projectOpenRevision != owner) return;
            auto verify = [safe, owner, serial] {
                return safe && safe->projectOpenRevision == owner && safe->editSerial == serial && safe->canEditLoopTimeHere()
                     ? Result::ok() : Result::fail("Loop time edit canceled because the arrangement or transport changed.");
            };
            if (auto current = verify(); current.failed()) { safe->notify(current.getErrorMessage()); return; }
            if (result.failed()) { safe->notify(result.getErrorMessage()); return; }
            safe->commitClipBatch(std::move(next), true, [safe, destination, edit](Result installed) {
                if (!safe) return;
                if (installed.failed()) { safe->notify(installed.getErrorMessage()); return; }
                safe->engine.seek(destination);
                safe->arrangement.refresh();
                safe->arrangement.setPlayhead(destination);
                if (safe->generator)
                {
                    safe->generator->updateTempo(ConductorMap(safe->session).tempoAt(destination));
                    safe->generator->refreshDraftCueBindings();
                }
                if (safe->sectionWindow) safe->sectionWindow->refresh();
                safe->notify(edit == LoopTimeEdit::repeat ? "Repeated loop time in this arrangement."
                                                         : "Removed loop time from this arrangement.");
            }, true, std::move(verify));
        });
    })) notify("Could not start preparing the loop time edit.");
}
} // namespace studio
