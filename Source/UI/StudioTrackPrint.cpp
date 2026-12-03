#include "Studio.h"
#include "../Engine/TrackPrint.h"
#include "../Model/AutomationText.h"

namespace studio
{
using namespace juce;

void Studio::setupTrackPrint()
{
    arrangement.onPrintChannel = [this](const String &track, const String &clip) { openTrackPrint(track, clip); };
}

void Studio::openTrackPrint(const String &trackId, const String &clipId)
{
    if (recording || exporting || startupAudioPreparing || audibleConductor || clipPrintCancel)
    {
        notify("Finish the active audio job before printing a channel.");
        return;
    }
    const auto track = std::find_if(session.tracks.begin(), session.tracks.end(),
                                   [&](const Track &item) { return item.id == trackId; });
    if (track == session.tracks.end() || !trackPrint::canPrint(*track)) return;
    auto *dialog = new AlertWindow("Print " + track->name + " to audio",
        "Print this channel's output after its fader and effects. Undercut adds a muted audio track for the print.",
        MessageBoxIconType::NoIcon, this);
    StringArray ranges;
    if (clipId.isNotEmpty()) ranges.add("Selected clip range");
    ranges.add("Project loop");
    dialog->addComboBox("range", ranges, "Range");
    dialog->getComboBoxComponent("range")->setSelectedId(1, dontSendNotification);
    dialog->addTextEditor("tail", String(session.exportTailSeconds, 2) + " s", "Tail");
    dialog->addButton("Print audio", 1, KeyPress(KeyPress::returnKey));
    dialog->addButton("Cancel", 0, KeyPress(KeyPress::escapeKey));
    dialog->enterModalState(true, ModalCallbackFunction::create(
        [safe = SafePointer<Studio>(this), form = SafePointer<AlertWindow>(dialog), trackId, clipId,
         owner = projectOpenRevision, serial = editSerial](int accepted) {
            if (!accepted || !safe || !form || safe->projectOpenRevision != owner) return;
            if (safe->editSerial != serial || safe->recording || safe->exporting || safe->startupAudioPreparing ||
                safe->audibleConductor || safe->clipPrintCancel)
            {
                safe->notify("The arrangement changed. Open the channel print again.");
                return;
            }
            const auto amount = automation::quantity(form->getTextEditorContents("tail"));
            if (!amount || !(amount->unit.isEmpty() || amount->unit.equalsIgnoreCase("s")))
            {
                safe->showProblem("Enter the tail length in seconds.");
                return;
            }
            const auto useClip = clipId.isNotEmpty() && form->getComboBoxComponent("range")->getSelectedId() == 1;
            auto job = std::make_shared<trackPrint::Job>();
            if (auto ready = job->begin(safe->session, trackId, useClip ? clipId : String{}, amount->value); ready.failed())
            {
                safe->showProblem(ready.getErrorMessage());
                return;
            }
            safe->runTrackPrint(std::move(job));
        }), true);
}

void Studio::printLoopMixToTrack()
{
    if (recording || exporting || startupAudioPreparing || audibleConductor || clipPrintCancel || writeDirty)
    {
        notify("Finish the active audio or automation edit before printing the loop mix.");
        return;
    }
    auto job = std::make_shared<trackPrint::Job>();
    if (auto ready = job->beginLoopMix(session); ready.failed())
    {
        showProblem(ready.getErrorMessage());
        return;
    }
    runTrackPrint(std::move(job));
}

void Studio::runTrackPrint(std::shared_ptr<trackPrint::Job> job)
{
    const auto owner = projectOpenRevision, serial = editSerial;
    const bool mix = job->isLoopMix();
    auto snapshot = session;
    engine.capturePluginState(snapshot);
    exporting = true;
    notify(mix ? "Printing the pre-master loop mix..." : String::fromUTF8(u8"Printing the channel to audio…"));
    engine.exportAsync(job->renderSession(std::move(snapshot)), job->pendingAudio(), job->sourceIndex(),
        [safe = SafePointer<Studio>(this), job, owner, serial, mix](String issue) {
            if (!safe || safe->projectOpenRevision != owner) return;
            safe->exporting = false;
            if (issue.isNotEmpty()) { safe->showProblem(issue); return; }
            if (safe->editSerial != serial || safe->recording || (mix && safe->writeDirty))
            {
                safe->notify("The arrangement changed before the audio print finished.");
                return;
            }
            auto current = safe->session;
            safe->engine.capturePluginState(current);
            Session next;
            int audio = -1;
            if (auto published = job->publish(current, next, audio); published.failed())
            {
                safe->showProblem(published.getErrorMessage());
                return;
            }
            safe->stopMidiSource();
            safe->closeEditor();
            issue = safe->engine.setSession(next, true, true);
            if (issue.isNotEmpty()) { safe->showProblem(issue); return; }
            job->keep();
            safe->session = std::move(next);
            safe->sync(false);
            if (mix)
                safe->revealGeneratedClip(audio, 0);
            else
            {
                safe->arrangement.selectTrack(audio);
                safe->select(audio);
            }
            safe->notify(mix ? "Added a muted pre-master loop print." : "Added a muted audio print beside the source channel.");
        }, false, mix);
}
}
