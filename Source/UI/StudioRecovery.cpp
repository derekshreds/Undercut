#include "Studio.h"
#include "../Model/PublishFile.h"
#include "../Model/ProjectRecovery.h"

namespace studio
{
using namespace juce;

struct Studio::Recovery
{
    projectRecovery::FileState baseline, snapshot;
    String writtenDigest;
    double nextWrite = 0.;
    std::optional<std::uint64_t> discardEdit;
    bool waiting = false, needsDecision = false, offer = false, stopped = false;
};

void Studio::beginRecovery()
{
    recovery.reset();
    if (preview) return;
    const auto file = sessionFile(session);
    auto state = std::make_shared<Recovery>();
    state->baseline = projectRecovery::FileState::capture(file);
    if (!state->baseline.present()) return;
    state->snapshot = projectRecovery::FileState::capture(projectRecovery::snapshotFile(file));
    state->offer = state->needsDecision = state->snapshot.present();
    state->nextWrite = Time::getMillisecondCounterHiRes() + 10000.;
    recovery = std::move(state);
}

bool Studio::canReviewRecovery() const
{
    return recovery && recovery->needsDecision && !recovery->waiting && !dirty && !editor && !recording && !exporting && !startupAudioPreparing;
}

void Studio::reviewRecovery()
{
    if (!canReviewRecovery()) return;
    auto state = recovery;
    state->offer = false;
    state->waiting = true;
    const auto owner = projectOpenRevision, edit = editSerial;
    const auto safe = SafePointer<Studio>(this);
    const auto from = state->baseline, snapshot = state->snapshot;
    if (!Thread::launch([safe, state, owner, edit, from, snapshot] {
        auto restored = std::make_shared<Session>();
        auto checked = Result::ok();
        try { checked = projectRecovery::load(from, snapshot, *restored); }
        catch (const std::exception&) { checked = Result::fail("Could not read the recovery snapshot."); }
        MessageManager::callAsync([safe, state, owner, edit, snapshot, restored, checked] {
            state->waiting = false;
            if (!safe || safe->recovery != state || safe->projectOpenRevision != owner || safe->editSerial != edit || !safe->canReviewRecovery()) return;
            state->waiting = true;
            const auto message = checked.wasOk() ? "Undercut saved a recovery snapshot at " + snapshot.modified.formatted("%x %X") +
                ". Recover them into the open project, then use Save to keep them." : checked.getErrorMessage();
            auto* dialog = new AlertWindow("Recover unsaved edits", message, MessageBoxIconType::QuestionIcon, safe.getComponent());
            if (checked.wasOk()) dialog->addButton("Recover edits", 1, KeyPress(KeyPress::returnKey));
            dialog->addButton("Discard recovery", 2);
            dialog->addButton("Later", 0, KeyPress(KeyPress::escapeKey));
            dialog->enterModalState(true, ModalCallbackFunction::create(
                [safe, state, owner, edit, snapshot, restored, checked](int choice) {
                    state->waiting = false;
                    if (!safe || safe->recovery != state || safe->projectOpenRevision != owner || safe->editSerial != edit || !safe->canReviewRecovery()) return;
                    if (choice == 2)
                    {
                        if (!projectRecovery::remove(state->baseline, snapshot))
                        {
                            safe->showProblem("The recovery snapshot could not be removed. Reopen the project to check again.");
                            return;
                        }
                        state->snapshot = projectRecovery::FileState::capture(snapshot.file);
                        state->needsDecision = false;
                        safe->notify("Recovery snapshot discarded.");
                    }
                    else if (choice == 1 && checked.wasOk())
                    {
                        if (!state->baseline.matchesDisk() || !snapshot.matchesDisk())
                        {
                            safe->showProblem("The project changed while reviewing recovery. Reopen it to check again.");
                            return;
                        }
                        safe->resetSession(std::move(*restored), [safe, snapshot] {
                            if (!safe || !safe->recovery) return;
                            safe->recovery->offer = safe->recovery->needsDecision = false;
                            safe->recovery->snapshot = snapshot;
                            ++safe->editSerial;
                            safe->dirty = true;
                            safe->notify("Unsaved edits recovered. Save to keep them.");
                        });
                    }
                }), true);
        });
    }))
    {
        state->waiting = false;
        notify("Could not start checking the recovery snapshot.");
    }
}

void Studio::markRecoveryDiscard()
{
    if (recovery) recovery->discardEdit = editSerial;
}

void Studio::retireRecovery(bool afterSave)
{
    if (!recovery || !recovery->snapshot.present()) return;
    if (!afterSave && (recovery->needsDecision || recovery->discardEdit != editSerial)) return;
    projectRecovery::remove(recovery->baseline, recovery->snapshot);
}

void Studio::serviceRecovery()
{
    const auto state = recovery;
    if (!state || state->stopped || state->waiting || recording || exporting || startupAudioPreparing) return;
    if (state->offer && isShowing() && getCurrentlyModalComponent() == nullptr)
    {
        reviewRecovery();
        return;
    }
    const auto playing = engine.playing();
    if (state->needsDecision || (!dirty && (!editor || playing))) return;
    const auto now = Time::getMillisecondCounterHiRes();
    if (now < state->nextWrite) return;
    state->nextWrite = now + 10000.;
    auto working = session;
    // Hosted plug-ins may allocate or block while serializing. Keep automatic
    // playback snapshots on the arrangement and the already captured device state.
    if (!playing) engine.capturePluginState(working);
    if (!dirty && pluginStates(working) == editorBaseline) return;
    working.conductorView = arrangement.conductorVisible() ? 1 : 0;
    const auto baseline = state->baseline, previous = state->snapshot;
    const auto written = state->writtenDigest;
    const auto temporary = std::make_shared<StagingFile>(previous.file);
    const auto safe = SafePointer<Studio>(this);
    state->waiting = true;
    if (!Thread::launch([safe, state, baseline, previous, written, temporary, working = std::move(working)] {
        auto checked = Result::ok();
        String digest;
        try
        {
            digest = sessionSnapshotDigest(working);
            if (digest != written) checked = projectRecovery::stage(working, baseline, temporary->getFile());
        }
        catch (const std::exception&) { checked = Result::fail("Could not prepare an automatic recovery snapshot."); }
        MessageManager::callAsync([safe, state, baseline, previous, written, temporary, digest, checked]() mutable {
            state->waiting = false;
            if (!safe || safe->recovery != state || checked.failed() || digest == written)
            {
                if (safe && safe->recovery == state && checked.failed()) safe->notify(checked.getErrorMessage());
                return;
            }
            checked = projectRecovery::publish(baseline, previous, temporary->getFile());
            if (checked.failed())
            {
                state->stopped = !baseline.matchesDisk() || !previous.matchesDisk();
                safe->notify(checked.getErrorMessage());
                return;
            }
            state->snapshot = projectRecovery::FileState::capture(previous.file);
            state->writtenDigest = digest;
        });
    }))
    {
        state->waiting = false;
        notify("Could not start an automatic recovery snapshot.");
    }
}
}
