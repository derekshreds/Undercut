#include "../Engine/PresetInterchange.h"
#include "../Model/Automation.h"
#include "../Model/PublishFile.h"
#include "Studio.h"

namespace studio
{
using namespace juce;
void Studio::devicePresets()
{
    auto address = automation::locate(session, watchedTrack, watchedDevice);
    if (!address)
        return;
    auto *device = automation::device(session, *address);
    if (!device)
        return;
    auto id = device->identifier;
    if (id.isEmpty() && address->slot == -1)
        id = session.tracks[(size_t)address->track].instrument;
    const auto name = rack.deviceName(id);
    const auto folder = File::getSpecialLocation(File::userMusicDirectory)
                            .getChildFile("Undercut/Presets")
                            .getChildFile(File::createLegalFileName(name));
    const auto owner = watchedTrack, instance = watchedDevice;
    auto safe = SafePointer<Studio>(this);
    auto load = [safe, owner, instance, id](File path)
    {
        if (!safe || path == File())
            return;
        auto a = automation::locate(safe->session, owner, instance);
        if (!a)
            return;
        MemoryBlock file;
        if (!path.existsAsFile() || path.getSize() <= 0 || (uint64)path.getSize() > presets::maxPresetBytes ||
            !path.loadFileAsData(file))
        {
            safe->showProblem("Could not read a VST3 preset of the supported size.");
            return;
        }
        const bool reopen = safe->editor && safe->watchedDevice == instance;
        safe->closeEditor();
        safe->engine.capturePluginState(safe->session);
        auto r = safe->engine.applyPreset(a->track, a->slot, id, file);
        if (r.wasOk())
        {
            safe->engine.capturePluginState(safe->session);
            safe->commitDeviceEdit();
            safe->notify("Loaded " + path.getFileNameWithoutExtension());
        }
        if (reopen)
        {
            if (a->track >= 0)
                safe->arrangement.selectTrack(a->track);
            safe->select(a->track);
            safe->openEditor(a->slot);
        }
        if (r.failed())
            safe->showProblem(r.getErrorMessage());
    };
    auto files = folder.findChildFiles(File::findFiles, false, "*.vstpreset");
    files.sort();
    PopupMenu menu;
    menu.addSectionHeader(name);
    menu.addItem(1, "Save preset...");
    menu.addItem(2, "Load preset...");
    if (!files.isEmpty())
    {
        menu.addSeparator();
        menu.addSectionHeader("My presets");
        for (int i = 0; i < files.size(); ++i)
            menu.addItem(100 + i, files[i].getFileNameWithoutExtension());
    }
    menu.showMenuAsync(
        PopupMenu::Options().withTargetComponent(editor.get()).withMousePosition(),
        [safe, owner, instance, id, name, folder, files, load](int choice)
        {
            if (!safe || !choice)
                return;
            if (isPositiveAndBelow(choice - 100, files.size()))
            {
                load(files[choice - 100]);
                return;
            }
            if (choice == 2)
            {
                safe->chooser = std::make_unique<FileChooser>("Load VST3 preset", folder, "*.vstpreset");
                safe->chooser->launchAsync(FileBrowserComponent::openMode |
                                               FileBrowserComponent::canSelectFiles,
                                           [load](const FileChooser &c) { load(c.getResult()); });
                return;
            }
            if (choice != 1)
                return;
            if (auto r = folder.createDirectory(); r.failed())
            {
                safe->showProblem(r.getErrorMessage());
                return;
            }
            safe->chooser = std::make_unique<FileChooser>(
                "Save VST3 preset", folder.getNonexistentChildFile(name, ".vstpreset"), "*.vstpreset");
            safe->chooser->launchAsync(FileBrowserComponent::saveMode | FileBrowserComponent::canSelectFiles,
                                       [safe, owner, instance, id](const FileChooser &c)
                                       {
                                           if (!safe || c.getResult() == File())
                                               return;
                                           auto a = automation::locate(safe->session, owner, instance);
                                           if (!a)
                                               return;
                                           MemoryBlock data;
                                           auto r = safe->engine.capturePreset(a->track, a->slot, id, data);
                                           if (r.failed())
                                           {
                                               safe->showProblem(r.getErrorMessage());
                                               return;
                                           }
                                           auto chosen = c.getResult().withFileExtension("vstpreset");
                                           auto target = chosen.getParentDirectory().getNonexistentChildFile(
                                               chosen.getFileNameWithoutExtension(), chosen.getFileExtension());
                                           TemporaryFile tmp(target);
                                           if (!tmp.getFile().replaceWithData(data.getData(), data.getSize()) ||
                                               !publishNewFile(tmp.getFile(), target))
                                           {
                                               safe->showProblem("Could not publish the preset as a new file.");
                                               return;
                                           }
                                           safe->notify("Saved " + target.getFullPathName());
                                       });
        });
}
} // namespace studio
