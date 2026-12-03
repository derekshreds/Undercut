#include "Studio.h"
#include "../Engine/MidiTakeCompare.h"
#include "../Model/Automation.h"
#include "../Model/DeviceComparison.h"
#include "../Model/EffectComparisonArchive.h"
#include <juce_cryptography/juce_cryptography.h>

namespace studio
{
using namespace juce;
namespace
{
String settingsDigest(const String& serialized)
{
    return SHA256(serialized.toRawUTF8(), serialized.getNumBytesAsUTF8()).toHexString();
}
ReferenceWindow::TakeReview comparisonLabels(const String& title)
{
    ReferenceWindow::TakeReview options;
    options.labels = {"Stored A - " + title, "Captured B - " + title};
    return options;
}
}

void Studio::effectComparisonMenu()
{
    auto saved = effectComparisonArchive::library(session.folder);
    PopupMenu menu;
    menu.addSectionHeader("Saved effect comparisons");
    if (saved.empty())
        menu.addItem(1, "No saved effect comparisons", false);
    for (size_t i = 0; i < saved.size(); ++i)
    {
        const auto& entry = saved[i];
        menu.addItem(int(i) + 2, entry.title + (entry.context == "mix" ? juce::String::fromUTF8(u8" / Mix · ") : juce::String::fromUTF8(u8" / Channel · ")) +
            entry.saved.formatted("%Y-%m-%d %H:%M"));
    }
    const auto project = projectOpenRevision;
    menu.showMenuAsync(PopupMenu::Options().withTargetComponent(&referenceButton),
        [safe = SafePointer<Studio>(this), saved = std::move(saved), project](int choice) {
            if (!safe || safe->projectOpenRevision != project || !isPositiveAndBelow(choice - 2, int(saved.size()))) return;
            const auto folder = safe->session.folder;
            const auto file = saved[size_t(choice - 2)].receipt;
            const auto request = ++safe->deviceComparisonRevision;
            safe->notify(juce::String::fromUTF8(u8"Checking the saved effect comparison…"));
            if (!Thread::launch([safe, folder, file, project, request] {
                auto entry = std::make_shared<effectComparisonArchive::Entry>();
                const auto result = effectComparisonArchive::reopen(folder, file, *entry);
                MessageManager::callAsync([safe, project, request, entry, result] {
                    if (!safe || safe->projectOpenRevision != project || safe->deviceComparisonRevision != request) return;
                    if (result.failed()) { safe->showProblem(result.getErrorMessage()); return; }
                    auto options = comparisonLabels(entry->title);
                    options.savedRange = entry->seconds;
                    if (entry->version == 2)
                        options.applyEffect = [safe, project, entry](int side) {
                            return safe && safe->projectOpenRevision == project
                                ? safe->applyEffectComparison(*entry, side)
                                : Result::fail("The comparison project is closed.");
                        };
                    safe->openReference(entry->prints[0], entry->prints[1], entry, false, {},
                                        ReferenceWindow::CueReview::savedDrafts, std::move(options));
                    safe->notify("Opened the saved comparison for " + entry->title);
                });
            }))
                safe->showProblem("Could not start opening the saved comparison.");
        });
}

Result Studio::installEffectSettings(Session next)
{
    const auto owner = watchedTrack, instance = watchedDevice;
    const auto bounds = editor ? editor->getBounds() : Rectangle<int>{};
    stopMidiSource();
    closeEditor();
    const auto issue = engine.setSession(next, true, true);
    if (issue.isEmpty())
    {
        lastEdit = session;
        session = std::move(next);
        sync(false);
    }
    if (auto open = automation::locate(session, owner, instance))
    {
        openEditor(open->track, open->slot);
        if (editor && !bounds.isEmpty()) editor->setBoundsConstrained(bounds);
    }
    return issue.isEmpty() ? Result::ok() : Result::fail(issue);
}

Result Studio::applyEffectComparison(const effectComparisonArchive::Entry& comparison, int side)
{
    if (recording || exporting || startupAudioPreparing || audibleConductor || writeDirty)
        return Result::fail("Finish the active recording, export or edit before applying effect settings.");
    if (comparison.version != 2 || !isPositiveAndBelow(side, int(comparison.settings.size())))
        return Result::fail("This comparison does not include captured effect settings.");
    const auto address = automation::locate(session, comparison.trackId, comparison.instanceId);
    if (!address || address->slot == -1 || bakedDevice(address->track, address->slot))
        return Result::fail("The original editable effect is unavailable.");
    const auto devices = engine.projectDevices(session);
    if (std::none_of(devices.begin(), devices.end(), [&](const ProjectDevice& device) {
            return device.track == address->track && device.slot == address->slot &&
                   device.instanceId == comparison.instanceId && device.loaded;
        }))
        return Result::fail("The original effect is unavailable.");
    engine.capturePluginState(session);
    auto next = session;
    auto* effect = automation::device(next, *address);
    const auto before = effect->state;
    if (auto result = deviceComparison::applyCaptured(*effect, comparison.deviceIdentifier, comparison.classId,
                                                      comparison.settings[size_t(side)]); result.failed())
        return result;
    if (before == effect->state) return Result::ok();
    return installEffectSettings(std::move(next));
}

void Studio::deviceSettingsAction(int slot, DeviceSettingsAction action)
{
    if (recording || exporting || startupAudioPreparing || audibleConductor || writeDirty)
    {
        notify("Finish the active recording, export or edit before changing the comparison.");
        return;
    }
    auto* effect = automation::device(session, {active, slot});
    if (!effect || slot == -1 || bakedDevice(active, slot))
        return;
    if (action != DeviceSettingsAction::clear)
    {
        const auto devices = engine.projectDevices(session);
        if (std::none_of(devices.begin(), devices.end(), [&](const ProjectDevice& device) {
                return device.track == active && device.slot == slot && device.instanceId == effect->instanceId &&
                       device.loaded;
            }))
        {
            showProblem("The selected effect is unavailable.");
            return;
        }
    }
    engine.capturePluginState(session);
    auto next = session;
    auto* candidate = automation::device(next, {active, slot});
    if (action == DeviceSettingsAction::store || action == DeviceSettingsAction::clear)
    {
        if (action == DeviceSettingsAction::clear)
            candidate->settingsA.clear();
        else if (auto result = deviceComparison::store(*candidate); result.failed())
        {
            showProblem(result.getErrorMessage());
            return;
        }
        if (effect->settingsA == candidate->settingsA) return;
        lastEdit = session;
        effect->settingsA = std::move(candidate->settingsA);
        checkpoint();
        notify(action == DeviceSettingsAction::store ? "Stored the current effect settings in A." : "Cleared settings A.");
        return;
    }
    if (action == DeviceSettingsAction::swap)
    {
        if (auto result = deviceComparison::swap(*candidate); result.failed())
        {
            showProblem(result.getErrorMessage());
            return;
        }
        if (auto result = installEffectSettings(std::move(next)); result.wasOk())
            notify("Swapped settings A and the current effect settings.");
        else
            showProblem(result.getErrorMessage());
        return;
    }

    DeviceSettingsPair pair;
    const bool mix = action == DeviceSettingsAction::compareMix;
    if (auto result = prepareDeviceSettingsPair(next, active, slot, mix, pair); result.failed())
    {
        showProblem(result.getErrorMessage());
        return;
    }
    const auto name = effect->deviceName.isNotEmpty() ? effect->deviceName : rack.deviceName(effect->identifier);
    auto metadata = std::make_shared<effectComparisonArchive::Entry>();
    const auto channel = selected() ? selected()->name : String("Master");
    metadata->title = (channel + " / " + name).substring(0, 240);
    metadata->instanceId = effect->instanceId;
    metadata->trackId = channelId(active);
    metadata->context = mix ? "mix" : "track";
    metadata->version = 2;
    metadata->deviceIdentifier = effect->identifier;
    metadata->classId = effect->classId;
    metadata->beats = {pair.current.loopStart, pair.current.loopEnd};
    metadata->rate = pair.current.renderRate;
    metadata->settingsSha256 = {settingsDigest(effect->settingsA), settingsDigest(effect->state)};
    metadata->settings = {effect->settingsA, effect->state};
    const auto project = projectOpenRevision, serial = editSerial, request = ++deviceComparisonRevision;
    const auto folder = session.folder;
    const auto loopStart = session.loopStart, loopEnd = session.loopEnd;
    auto safe = SafePointer<Studio>(this);
    auto alive = [safe, project, request] {
        return safe && safe->projectOpenRevision == project && safe->deviceComparisonRevision == request;
    };
    notify(juce::String::fromUTF8(u8"Printing settings A and the current settings over the loop…"));
    renderDeviceSettingsPairAsync(engine.makeOfflinePeer(), std::move(pair), name, alive,
        [safe, alive, serial, loopStart, loopEnd, folder, project, metadata](Result result, std::shared_ptr<CueAuditionFiles> files) {
            if (!alive()) return;
            if (result.failed()) { safe->showProblem(result.getErrorMessage()); return; }
            if (safe->editSerial != serial || safe->recording || safe->exporting || safe->audibleConductor ||
                safe->writeDirty || safe->session.loopStart != loopStart || safe->session.loopEnd != loopEnd)
            {
                safe->notify("The mix changed. Compare again to hear the current settings.");
                return;
            }
            auto options = comparisonLabels(metadata->title);
            options.applyEffect = [safe, project, metadata](int side) {
                return safe && safe->projectOpenRevision == project
                    ? safe->applyEffectComparison(*metadata, side)
                    : Result::fail("The comparison project is closed.");
            };
            options.saveComparison = [safe, project, folder, metadata, files](
                Range<double> span, std::function<void(String)> done) -> Result {
                if (!safe || safe->projectOpenRevision != project || safe->session.folder != folder)
                    return Result::fail("The comparison project is closed.");
                auto capture = *metadata;
                capture.seconds = span;
                capture.prints = {files->current(), files->draft()};
                return Thread::launch([folder, capture, files, done = std::move(done)] {
                    effectComparisonArchive::Entry saved;
                    const auto status = effectComparisonArchive::save(folder, capture, saved);
                    MessageManager::callAsync([done, status] { if (done) done(status.getErrorMessage()); });
                }) ? Result::ok() : Result::fail("Could not start saving the effect comparison.");
            };
            safe->openReference(files->current(), files->draft(), files, false, {},
                                ReferenceWindow::CueReview::savedDrafts, std::move(options));
            safe->notify("A is the stored settings. B is the state captured when you started comparing.");
        });
}
}
