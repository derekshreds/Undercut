#include "Studio.h"
#include "../Engine/MidiTakeCompare.h"
#include <juce_audio_formats/juce_audio_formats.h>

namespace studio
{
using namespace juce;
namespace
{
String versionLabel(const File& file)
{
    const auto stem = file.getFileNameWithoutExtension();
    const auto suffix = stem.fromLastOccurrenceOf(" ", false, false);
    const bool hasUuid = suffix.length() == 32 && suffix.containsOnly("0123456789abcdef");
    return hasUuid ? stem.upToLastOccurrenceOf(" ", false, false) : stem;
}
}

void Studio::versionMenu()
{
    const auto history = savedVersions(session);
    if (history.isEmpty()) return;
    const auto projectRevision = projectOpenRevision;
    PopupMenu menu, comparisons;
    constexpr int compareFirst = 1000, openFile = 100, compareFile = 200;
    const int count = jmin(history.size(), 20);
    for (int i = 0; i < count; ++i)
        comparisons.addItem(compareFirst + i, versionLabel(history[i]));
    comparisons.addSeparator();
    comparisons.addItem(compareFile, juce::String::fromUTF8(u8"Browse all versions…"));
    menu.addSubMenu("Compare current loop", comparisons);
    menu.addSeparator();
    menu.addSectionHeader("Open an earlier save as a separate mix");
    for (int i = 0; i < count; ++i)
        menu.addItem(i + 1, versionLabel(history[i]));
    menu.addSeparator();
    menu.addItem(openFile, juce::String::fromUTF8(u8"Browse all versions…"));
    auto safe = SafePointer<Studio>(this);
    auto choose = [safe, projectRevision](const File& file, bool comparison) {
        if (!safe || safe->projectOpenRevision != projectRevision || !file.existsAsFile()) return;
        if (comparison) { safe->compareProjectVersion(file); return; }
        safe->confirmChanges([safe, projectRevision, file] {
            if (!safe || safe->projectOpenRevision != projectRevision) return;
            Session result;
            if (auto status = restoreVersionAsCopy(safe->session, file, result); status.failed())
                safe->showProblem(status.getErrorMessage());
            else
                safe->resetSession(std::move(result));
        });
    };
    menu.showMenuAsync(PopupMenu::Options().withTargetComponent(&project),
        [safe, count, history, choose, projectRevision](int choice) {
            if (!safe || safe->projectOpenRevision != projectRevision || choice == 0) return;
            if (choice == openFile || choice == compareFile)
            {
                const bool compare = choice == compareFile;
                safe->chooser = std::make_unique<FileChooser>(
                    compare ? "Compare the loop with a saved version" : "Open an earlier save as a separate mix",
                    versionDirectory(safe->session), "*.undercutversion");
                safe->chooser->launchAsync(FileBrowserComponent::openMode | FileBrowserComponent::canSelectFiles,
                    [choose, compare](const FileChooser& file) { choose(file.getResult(), compare); });
            }
            else if (isPositiveAndBelow(choice - compareFirst, count))
                choose(history[choice - compareFirst], true);
            else if (isPositiveAndBelow(choice - 1, count))
                choose(history[choice - 1], false);
        });
}

void Studio::compareProjectVersion(const File& file)
{
    if (recording || exporting || startupAudioPreparing || audibleConductor || writeDirty)
    {
        notify("Finish the active recording, export or edit before comparing a version.");
        return;
    }
    auto snapshot = session;
    engine.capturePluginState(snapshot);
    const auto projectRevision = projectOpenRevision, serial = editSerial, request = ++versionComparisonRevision;
    const auto loopStart = session.loopStart, loopEnd = session.loopEnd;
    const auto folder = session.folder;
    const auto label = versionLabel(file);
    auto safe = SafePointer<Studio>(this);
    auto alive = [safe, projectRevision, request] {
        return safe && safe->projectOpenRevision == projectRevision && safe->versionComparisonRevision == request;
    };
    auto matches = [safe, alive, serial, loopStart, loopEnd] {
        return alive() && safe->editSerial == serial && !safe->recording && !safe->exporting &&
               !safe->startupAudioPreparing && !safe->audibleConductor && !safe->writeDirty &&
               safe->session.loopStart == loopStart && safe->session.loopEnd == loopEnd;
    };
    notify(juce::String::fromUTF8(u8"Reading the saved version for a loop comparison…"));
    if (!Thread::launch([safe, alive, matches, snapshot = std::move(snapshot), file, folder, label, projectRevision]() mutable {
        VersionMixPair pair;
        const auto prepared = prepareVersionMixPair(snapshot, file, pair);
        MessageManager::callAsync([safe, alive, matches, prepared, pair = std::move(pair), folder, label, projectRevision]() mutable {
            if (!alive()) return;
            if (!matches()) { safe->notify("The arrangement changed. Start a new version comparison."); return; }
            if (prepared.failed()) { safe->showProblem(prepared.getErrorMessage()); return; }
            auto captured = std::make_shared<const Session>(pair.previous);
            safe->notify(juce::String::fromUTF8(u8"Printing the same beats from the current and saved mixes…"));
            renderVersionMixPairAsync(safe->engine.makeOfflinePeer(), std::move(pair), alive,
                [safe, alive, matches, captured, folder, label, projectRevision](Result printed, std::shared_ptr<CueAuditionFiles> files) {
                    if (!alive()) return;
                    if (!matches()) { safe->notify("The arrangement changed. Start a new version comparison."); return; }
                    if (printed.failed()) { safe->showProblem(printed.getErrorMessage()); return; }
                    ReferenceWindow::TakeReview options;
                    options.labels = {"Current mix", "Saved mix - " + label};
                    WavAudioFormat format;
                    const std::array<File, 2> sources{files->current(), files->draft()};
                    for (size_t side = 0; side < sources.size(); ++side)
                    {
                        auto stream = sources[side].createInputStream();
                        auto reader = std::unique_ptr<AudioFormatReader>(
                            stream ? format.createReaderFor(stream.release(), true) : nullptr);
                        if (!reader || reader->lengthInSamples <= 0)
                        {
                            safe->showProblem("Could not read both version renders.");
                            return;
                        }
                        options.windows[side] = Range<int64>{0, reader->lengthInSamples};
                    }
                    ReferenceWindow::ReviewDraft reopen = [safe, captured, folder, projectRevision](
                        int side, std::function<bool()> current, std::function<void(String)> failed) -> Result {
                        if (!safe || side != 1 || safe->projectOpenRevision != projectRevision ||
                            safe->session.folder != folder || safe->recording || safe->exporting)
                            return Result::fail("The comparison project is closed or busy.");
                        MessageManager::callAsync([safe, captured, folder, projectRevision,
                                                   current = std::move(current), failed = std::move(failed)] {
                            if (!safe || !current()) return;
                            safe->confirmChanges([safe, captured, folder, projectRevision, current, failed] {
                                if (!safe || !current() || safe->projectOpenRevision != projectRevision ||
                                    safe->session.folder != folder) return;
                                auto mix = *captured;
                                auto file = folder.getNonexistentChildFile(
                                    sessionFile(safe->session).getFileNameWithoutExtension() + " restored", ".undercut");
                                mix.manifestName = file.getFileName();
                                if (auto saved = saveSessionSnapshot(mix, file); saved.failed())
                                    failed(saved.getErrorMessage());
                                else
                                    safe->resetSession(std::move(mix));
                            }, [failed] { failed("Opening the saved mix was canceled."); });
                        });
                        return Result::ok();
                    };
                    safe->openReference(files->current(), files->draft(), files, false, std::move(reopen),
                                        ReferenceWindow::CueReview::version, std::move(options));
                    safe->notify("A is the current mix. B is the saved mix.");
                });
        });
    }))
        showProblem("Could not start reading the saved version.");
}
}
