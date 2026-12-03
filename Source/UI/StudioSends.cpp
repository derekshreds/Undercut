#include "Studio.h"
#include "../Model/AutomationText.h"
#include "../Model/SendThrows.h"

namespace studio
{
using namespace juce;

void Studio::openSharedSend(const StringArray& sources)
{
    if (!canMoveTracks()) { notify("Stop playback and finish the active edit before adding sends."); return; }

    constexpr sendsUI::ReturnEffect newReturns[]{sendsUI::ReturnEffect::echo, sendsUI::ReturnEffect::swungEcho,
                                                sendsUI::ReturnEffect::duckedHalo};
    constexpr int firstExisting = int(std::size(newReturns)) + 1;
    StringArray names{"New ping-pong echo", "New swung ping-pong echo", "New ducked plate"}, destinations;
    for (size_t i = 0; i < session.tracks.size(); ++i)
    {
        const auto& track = session.tracks[i];
        if (track.type != "return") continue;
        StringArray missing;
        if (sendsUI::planSharedSend(session, sources, track.id, missing).failed()) continue;
        names.add(String(i + 1) + ". " + track.name);
        destinations.add(track.id);
    }

    auto* dialog = new AlertWindow("Add shared send", "Add a feed on each selected channel that needs one.",
                                   MessageBoxIconType::NoIcon, this);
    dialog->addComboBox("return", names, "FX return");
    dialog->getComboBoxComponent("return")->setSelectedId(destinations.isEmpty() ? 1 : firstExisting, dontSendNotification);
    dialog->addComboBox("stage", {"Post-fader", "Pre-fader"}, "Tap point");
    dialog->addTextEditor("level", "-12 dB", "Initial send level");
    dialog->addButton("Add sends", 1, KeyPress(KeyPress::returnKey));
    dialog->addButton("Cancel", 0, KeyPress(KeyPress::escapeKey));
    dialog->enterModalState(true, ModalCallbackFunction::create(
        [safe = SafePointer<Studio>(this), form = SafePointer<AlertWindow>(dialog), owner = projectOpenRevision,
         serial = editSerial, sources, destinations = std::move(destinations), newReturns](int answer) {
            if (answer != 1 || !safe || !form || safe->projectOpenRevision != owner) return;
            if (!safe->canMoveTracks() || safe->editSerial != serial)
            {
                safe->notify("The project changed. Reopen Add shared send from the mixer.");
                return;
            }
            const auto level = automation::quantity(form->getTextEditorContents("level"));
            if (!level || !(level->unit.isEmpty() || level->unit.equalsIgnoreCase("dB")) ||
                level->value < -60. || level->value > 6.)
            {
                safe->showProblem("Enter a send level from -60 to +6 dB.");
                return;
            }
            const auto choice = form->getComboBoxComponent("return")->getSelectedId();
            if (choice < 1 || choice >= firstExisting + destinations.size()) return;
            const bool pre = form->getComboBoxComponent("stage")->getSelectedId() == 2;

            safe->closeEditor();
            auto before = safe->session;
            safe->engine.capturePluginState(before);
            auto next = before;
            String target;
            if (choice < firstExisting)
            {
                const auto index = sendsUI::appendReturn(next, newReturns[choice - 1]);
                if (index < 0) { safe->showProblem("Could not create the FX return."); return; }
                target = next.tracks[size_t(index)].id;
            }
            else target = destinations[choice - firstExisting];
            int count = 0;
            if (auto made = sendsUI::addSharedSend(next, sources, target, Decibels::decibelsToGain(float(level->value)), pre, count);
                made.failed()) { safe->showProblem(made.getErrorMessage()); return; }
            const auto label = sendsUI::channel(next, target)->name;
            const auto selection = safe->channelId(safe->active);
            if (auto installed = safe->installInstrumentOutputEdit(std::move(before), std::move(next), selection, true);
                installed.failed()) { safe->showProblem(installed.getErrorMessage()); return; }
            safe->notify("Added " + String(count) + (count == 1 ? " send to " : " sends to ") + label + ".");
        }), true);
}

void Studio::openSendThrow(std::vector<sendThrows::Window> windows, bool fromNotes)
{
    if (recording || exporting || startupAudioPreparing || audibleConductor) return;
    if (windows.empty()) return;
    StringArray sourceIds;
    for (const auto &window : windows) sourceIds.addIfNotAlreadyThere(window.track);

    constexpr sendsUI::ReturnEffect newReturns[]{sendsUI::ReturnEffect::echo, sendsUI::ReturnEffect::swungEcho,
        sendsUI::ReturnEffect::halo, sendsUI::ReturnEffect::duckedHalo};
    constexpr int firstExisting = int(std::size(newReturns)) + 1;
    StringArray labels{"New ping-pong echo", "New swung ping-pong echo", "New Halo room", "New ducked plate"}, returns;
    for (const auto &track : session.tracks)
    {
        if (!sendThrows::destinationSupportsThrows(track)) continue;
        const bool available = std::all_of(sourceIds.begin(), sourceIds.end(), [&](const String &id) {
            const auto *route = sendsUI::route(sendsUI::channel(session, id), track.id);
            return (!route || route->enabled) && canSendTo(session, id, track.id);
        });
        if (!available) continue;
        labels.add(track.name);
        returns.add(track.id);
    }
    auto *dialog = new AlertWindow("Write send throw", fromNotes ? "Open the track send during the selected notes."
                                        : "Set the send level inside each selected clip window.",
                                   MessageBoxIconType::NoIcon, this);
    dialog->addComboBox("return", labels, "FX return");
    dialog->addComboBox("window", {"Last sixteenth note", "Last eighth note", "Last quarter note",
                                    fromNotes ? "Entire note" : "Entire clip"}, "Window");
    dialog->addTextEditor("level", "-12 dB", "Throw level");
    dialog->addComboBox("stereo", {"Keep send balance", "Alternate left, then right", "Alternate right, then left"},
                        "Stereo");
    dialog->addTextEditor("depth", "85%", "Balance depth for alternating throws");
    dialog->getComboBoxComponent("return")->setSelectedId(returns.isEmpty() ? 1 : firstExisting, dontSendNotification);
    dialog->getComboBoxComponent("window")->setSelectedId(fromNotes ? 4 : 1, dontSendNotification);
    dialog->getComboBoxComponent("stereo")->setSelectedId(1, dontSendNotification);
    auto* stereo = dialog->getComboBoxComponent("stereo");
    auto* depth = dialog->getTextEditor("depth");
    depth->setEnabled(false);
    stereo->onChange = [stereo, depth] { depth->setEnabled(stereo->getSelectedId() > 1); };
    dialog->addButton("Write throw", 1, KeyPress(KeyPress::returnKey));
    dialog->addButton("Cancel", 0, KeyPress(KeyPress::escapeKey));
    dialog->enterModalState(true, ModalCallbackFunction::create(
        [safe = SafePointer<Studio>(this), form = SafePointer<AlertWindow>(dialog), project = projectOpenRevision,
         serial = editSerial, windows = std::move(windows), returns = std::move(returns), newReturns,
         fromNotes](int accepted) {
            if (!accepted || !safe || !form || safe->recording || safe->exporting || safe->startupAudioPreparing ||
                safe->audibleConductor || safe->projectOpenRevision != project)
                return;
            if (safe->editSerial != serial)
            {
                safe->notify("The arrangement changed. Reopen the throw for the current selection.");
                return;
            }
            const auto amount = automation::quantity(form->getTextEditorContents("level"));
            if (!amount || !(amount->unit.isEmpty() || amount->unit.equalsIgnoreCase("dB")) ||
                amount->value < -60. || amount->value > 6.)
            {
                safe->showProblem(juce::String::fromUTF8(u8"Enter a send level from −60 to +6 dB."));
                return;
            }
            const int bus = form->getComboBoxComponent("return")->getSelectedId();
            const int shape = form->getComboBoxComponent("window")->getSelectedId();
            const int stereo = form->getComboBoxComponent("stereo")->getSelectedId();
            constexpr double endings[]{.25, .5, 1., 0.};
            if (!isPositiveAndBelow(shape - 1, int(std::size(endings))) || bus < 1 || bus >= firstExisting + returns.size())
                return;
            std::optional<float> firstBalance;
            if (stereo > 1)
            {
                const auto depth = automation::quantity(form->getTextEditorContents("depth"));
                if (!depth || !(depth->unit.isEmpty() || depth->unit == "%") || depth->value < 1. || depth->value > 100.)
                {
                    safe->showProblem("Enter a balance depth from 1% to 100%.");
                    return;
                }
                firstBalance = float(depth->value * (stereo == 2 ? -.01 : .01));
            }

            auto candidate = safe->session;
            String target;
            if (bus < firstExisting)
            {
                const int index = sendsUI::appendReturn(candidate, newReturns[bus - 1]);
                if (index < 0) { safe->showProblem("Could not create the FX return."); return; }
                target = candidate.tracks[size_t(index)].id;
            }
            else target = returns[bus - firstExisting];
            bool routingChanged = false;
            if (auto result = sendThrows::write(candidate, windows, target, endings[shape - 1],
                                                Decibels::decibelsToGain(float(amount->value)), routingChanged,
                                                firstBalance);
                result.failed())
            {
                safe->showProblem(result.getErrorMessage());
                return;
            }
            if (bus < firstExisting || routingChanged)
            {
                safe->stopMidiSource();
                safe->closeEditor();
                safe->engine.capturePluginState(candidate);
                const auto issue = safe->engine.setSession(candidate, true, true);
                if (issue.isNotEmpty()) { safe->showProblem(issue); return; }
            }
            safe->session = std::move(candidate);
            safe->sync(false);
            auto *source = sendsUI::channel(safe->session, windows.front().track);
            if (source)
                safe->selectLane(int(source - safe->session.tracks.data()),
                                 firstBalance ? sendsUI::balanceLaneId(target) : sendsUI::laneId(target), true);
            safe->notify(fromNotes ? "Wrote send automation for the selected notes."
                                  : "Wrote " + String(int(windows.size())) + (windows.size() == 1 ? " clip throw" : " clip throws"));
        }), true);
}
}
