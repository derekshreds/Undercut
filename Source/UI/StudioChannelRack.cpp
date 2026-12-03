#include "../Model/InstrumentOutputs.h"
#include "../Model/Automation.h"
#include "../Model/ChannelRack.h"
#include "InstrumentStripLabels.h"
#include "Studio.h"

namespace studio
{
using namespace juce;
void Studio::addCopyEffectMenu(PopupMenu& menu, int track, int slot)
{
    const auto* effect = automation::device(session, {track, slot});
    if (!effect || bakedDevice(track, slot)) return;
    auto copy = [safe = SafePointer<Studio>(this), project = projectOpenRevision, owner = channelId(track),
                 instance = effect->instanceId](const String& destination, bool post) {
        if (safe && safe->projectOpenRevision == project) safe->copyEffectTo(owner, instance, destination, post);
    };
    PopupMenu channels;
    auto addChannel = [&](const String& label, const String& id) {
        PopupMenu stages;
        stages.addItem("Inserts (before fader)", [copy, id] { copy(id, false); });
        stages.addItem("Post FX (after fader)", [copy, id] { copy(id, true); });
        channels.addSubMenu(label, stages);
    };
    addChannel("Master", {});
    for (size_t i = 0; i < session.tracks.size(); ++i)
    {
        const auto& target = session.tracks[i];
        addChannel(String(i + 1) + ". " + target.name + (int(i) == track ? " (current)" : ""), target.id);
    }
    menu.addSubMenu("Copy effect to", channels);
}

void Studio::copyEffectTo(const String& source, const String& instance, const String& destination, bool post)
{
    if (!canEditInstrumentOutputs() || audibleConductor || writeDirty || clipPrintCancel || freezeInProgress.isNotEmpty())
    {
        notify("Finish the active audio or automation edit before copying effects.");
        return;
    }
    const auto at = automation::locate(session, source, instance);
    const int target = destination.isEmpty() ? -1 : instrumentStrip::index(session, destination);
    if (!at || bakedDevice(at->track, at->slot) || (destination.isNotEmpty() && target < 0))
    {
        notify("The source effect or destination channel is unavailable.");
        return;
    }
    const auto devices = engine.projectDevices(session);
    if (std::none_of(devices.begin(), devices.end(), [&](const auto& device) {
            return device.instanceId == instance && device.track == at->track && device.slot == at->slot && device.loaded;
        }))
    {
        notify("The source effect could not be loaded for copying.");
        return;
    }
    stopMidiSource();
    closeEditor();
    auto before = session;
    engine.capturePluginState(before);
    auto next = before;
    int slot = -1;
    if (auto result = channelRack::copyEffect(next, at->track, at->slot, target, post, slot); result.failed())
    {
        notify(result.getErrorMessage());
        return;
    }
    if (auto error = engine.installEffectRack(before, next, {}); error.isNotEmpty())
    {
        notify(error);
        return;
    }
    lastEdit = std::move(before);
    session = std::move(next);
    if (target >= 0) arrangement.selectTrack(target);
    active = target;
    sync(false);
    undoStack.back().liveHistory = LiveHistory::effectRack;
    rack.showEffect(slot);
    notify("Copied effect to " + (target < 0 ? String("Master") : session.tracks[size_t(target)].name) +
           (post ? " Post FX." : " Inserts."));
}

void Studio::addCopyChannelEffectsMenu(PopupMenu& menu, int track)
{
    const auto* source = track < 0 ? nullptr : &session.tracks[size_t(track)];
    const auto& inserts = source ? source->inserts : session.masterInserts;
    const auto& postFx = source ? source->postFx : session.masterPostFx;
    if ((source && source->freeze) || (inserts.empty() && postFx.empty())) return;

    auto copy = [safe = SafePointer<Studio>(this), project = projectOpenRevision, owner = channelId(track)](const String& destination) {
        if (safe && safe->projectOpenRevision == project) safe->copyChannelEffectsTo(owner, destination);
    };
    PopupMenu destinations;
    if (source) destinations.addItem("Master", [copy] { copy({}); });
    for (size_t i = 0; i < session.tracks.size(); ++i)
        if (int(i) != track)
        {
            const auto& target = session.tracks[i];
            destinations.addItem(String(i + 1) + ". " + target.name, !target.freeze, false,
                                 [copy, id = target.id] { copy(id); });
        }
    if (destinations.getNumItems() > 0) menu.addSubMenu("Copy channel effects to", destinations);
}

void Studio::copyChannelEffectsTo(const String& source, const String& destination)
{
    if (!canEditInstrumentOutputs() || audibleConductor || writeDirty || clipPrintCancel || freezeInProgress.isNotEmpty())
    {
        notify("Finish the active audio or automation edit before copying channel effects.");
        return;
    }
    const auto from = instrumentStrip::index(session, source), to = instrumentStrip::index(session, destination);
    if ((source.isNotEmpty() && from < 0) || (destination.isNotEmpty() && to < 0))
    {
        notify("The source or destination channel is unavailable.");
        return;
    }
    const auto devices = engine.projectDevices(session);
    const auto unavailable = std::find_if(devices.begin(), devices.end(), [&](const auto& device) {
        return device.track == from && device.slot != -1 && !device.loaded;
    });
    if (unavailable != devices.end())
    {
        notify("Load " + unavailable->name + " before copying the source channel's effects.");
        return;
    }
    stopMidiSource();
    closeEditor();
    auto before = session;
    engine.capturePluginState(before);
    auto next = before;
    if (auto result = channelRack::copyEffects(next, from, to); result.failed())
    {
        notify(result.getErrorMessage());
        return;
    }
    if (auto error = engine.installEffectRack(before, next, {}); error.isNotEmpty())
    {
        notify(error);
        return;
    }
    lastEdit = std::move(before);
    session = std::move(next);
    if (to >= 0) arrangement.selectTrack(to);
    active = to;
    sync(false);
    undoStack.back().liveHistory = LiveHistory::effectRack;
    notify("Copied channel effects to " + (to < 0 ? String("Master") : session.tracks[size_t(to)].name) + ".");
}

void Studio::addBypassChannelEffectsMenu(PopupMenu& menu, int track)
{
    using channelRack::EffectStage;
    const bool master = track < 0;
    const auto channels = master ? StringArray{String{}} : mixer.selectedChannelIds();
    const auto apply = [safe = SafePointer<Studio>(this), revision = projectOpenRevision, master, channels](EffectStage stage) {
        if (!safe || safe->projectOpenRevision != revision ||
            (master ? safe->active != -1 : safe->mixer.selectedChannelIds() != channels)) return;
        if (!safe->canEditInstrumentOutputs() || safe->audibleConductor || safe->writeDirty || safe->clipPrintCancel ||
            safe->freezeInProgress.isNotEmpty())
        {
            safe->notify("Finish the active audio or automation edit before bypassing channel effects.");
            return;
        }
        auto before = safe->session;
        safe->engine.capturePluginState(before);
        auto candidate = before;
        int changed = 0;
        if (auto result = channelRack::bypassEffects(candidate, channels, stage, changed); result.failed())
        {
            safe->notify(result.getErrorMessage());
            return;
        }
        if (changed == 0) return;
        safe->stopMidiSource();
        safe->closeEditor();
        const bool updatedInPlace = safe->engine.restoreEffectBypass(candidate);
        if (const auto error = updatedInPlace ? String{} : safe->engine.setSession(candidate, true, true); error.isNotEmpty())
        {
            safe->notify(error);
            return;
        }
        safe->lastEdit = std::move(before);
        safe->session = std::move(candidate);
        safe->sync(false);
        if (updatedInPlace) safe->undoStack.back().liveHistory = LiveHistory::effectBypass;
        safe->notify("Bypassed " + String(changed) + (changed == 1 ? " effect." : " effects."));
    };
    PopupMenu stages;
    const auto add = [&](const String& name, EffectStage stage) {
        stages.addItem(name, channelRack::canBypassEffects(session, channels, stage), false, [apply, stage] { apply(stage); });
    };
    add("Inserts and Post FX", EffectStage::both);
    add("Inserts only", EffectStage::inserts);
    add("Post FX only", EffectStage::postFx);
    const auto label = master ? "Bypass master effects" :
                       channels.size() > 1 ? "Bypass selected channel effects" : "Bypass channel effects";
    menu.addSubMenu(label, stages, channelRack::canBypassEffects(session, channels, EffectStage::both));
}

void Studio::channelRackMenu()
{
    if (recording || exporting || session.folder == File{})
        return;
    auto *target = selected();
    const String owner = target ? target->id : String{};
    const String label = target ? target->name : String("Master");
    const bool editable = !target || !target->freeze;
    const auto revision = projectOpenRevision;
    const auto folder = session.folder;
    auto safe = SafePointer<Studio>(this);
    auto current = [safe, revision, folder, owner]() -> Studio *
    {
        if (!safe || safe->projectOpenRevision != revision || safe->session.folder != folder ||
            safe->recording || safe->exporting)
            return nullptr;
        auto *t = safe->selected();
        if ((t ? t->id : String{}) != owner)
            return nullptr;
        return safe.getComponent();
    };
    auto files = channelRack::library(folder);
    PopupMenu menu, complete, effects;
    menu.addSectionHeader(label + " / Channel rack");
    addCopyChannelEffectsMenu(menu, active);
    menu.addItem(1, juce::String::fromUTF8(u8"Save current channel rack…"));
    menu.addItem(2, juce::String::fromUTF8(u8"Import .undercutrack into project…"));
    for (int i = 0; i < files.size(); ++i)
    {
        auto title = files[i].getFileNameWithoutExtension();
        if (title.startsWith("Rack - "))
            title = title.substring(7);
        complete.addItem(100 + 2 * i, title);
        effects.addItem(101 + 2 * i, title);
    }
    if (!files.isEmpty())
    {
        menu.addSeparator();
        menu.addSubMenu("Apply channel rack", complete, editable);
        menu.addSubMenu("Apply effects only", effects, editable);
    }
    menu.showMenuAsync(
        PopupMenu::Options().withTargetComponent(&project),
        [current, files, folder, label](int choice)
        {
            auto *s = current();
            if (!s || !choice)
                return;
            if (choice == 1)
            {
                s->input("Save channel rack", "Preset name", label,
                         [current, folder](String name)
                         {
                             auto *studio = current();
                             if (!studio)
                                 return;
                             studio->engine.capturePluginState(studio->session);
                             channelRack::Preset snapshot;
                             auto result =
                                 channelRack::capture(studio->session, studio->active, name, snapshot);
                             File file;
                             if (result.wasOk())
                                 result = channelRack::store(folder, snapshot, file);
                             if (result.failed())
                                 studio->showProblem(result.getErrorMessage());
                             else
                                 studio->notify("Saved " + file.getFileName() + " in Presets/Channel racks");
                         });
                return;
            }
            if (choice == 2)
            {
                s->chooser = std::make_unique<FileChooser>("Import a channel rack into this project", folder,
                                                           "*.undercutrack");
                s->chooser->launchAsync(FileBrowserComponent::openMode | FileBrowserComponent::canSelectFiles,
                                        [current, folder](const FileChooser &picker)
                                        {
                                            auto *studio = current();
                                            if (!studio || picker.getResult() == File{})
                                                return;
                                            channelRack::Preset rack;
                                            auto result = channelRack::read(picker.getResult(), rack);
                                            File published;
                                            if (result.wasOk())
                                                result = channelRack::store(folder, rack, published);
                                            if (result.failed())
                                                studio->showProblem(result.getErrorMessage());
                                            else
                                            {
                                                studio->notify("Imported " + published.getFileName());
                                                studio->channelRackMenu();
                                            }
                                        });
                return;
            }
            const int fileIndex = (choice - 100) / 2;
            if (choice < 100 || !isPositiveAndBelow(fileIndex, files.size()))
                return;
            channelRack::Preset preset;
            if (auto r = channelRack::read(files[fileIndex], preset); r.failed())
            {
                s->showProblem(r.getErrorMessage());
                return;
            }
            s->closeEditor();
            s->engine.capturePluginState(s->session);
            Session next = s->session;
            channelRack::Applied installed;
            if (auto r = channelRack::apply(
                    next, s->active, preset,
                    (choice & 1) ? channelRack::Scope::effects : channelRack::Scope::full, installed);
                r.failed())
            {
                s->showProblem(r.getErrorMessage());
                return;
            }
            // Save the complete prior edit, including unsaved plug-in tweaks, before swapping chains.
            if (auto r = saveWorkingVersion(s->session, "Before channel rack"); r.failed())
            {
                s->showProblem(r.getErrorMessage());
                return;
            }
            const auto owner=s->channelId(s->active);
            if(s->active>=0 && !(choice&1) && preset.instrument && !instrumentOutputs::children(s->session,owner).empty())
            {
                if(auto r=s->installInstrumentOutputEdit(s->session,std::move(next),owner,true);r.failed())
                {
                    s->showProblem(r.getErrorMessage()+" The original instrument and output strips remain active. Open Instrument outputs to change their routing.");
                    return;
                }
            }
            else
            {
                s->lastEdit=s->session;
                s->session=std::move(next);
                s->sync();
            }
            auto message = "Applied " + preset.name + " to " + label + " / " + String(installed.devices) +
                           " devices, " + String(installed.lanes) + " automation lanes";
            if (installed.skippedMidiBindings)
                message += " / " + String(installed.skippedMidiBindings) + " occupied MIDI mappings skipped";
            if (installed.disconnectedKeys)
                message += " / " + String(installed.disconnectedKeys) + " unavailable key inputs disconnected";
            s->notify(message);
        });
}
} // namespace studio
