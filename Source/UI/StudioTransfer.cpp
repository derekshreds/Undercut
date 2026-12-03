#include "Studio.h"
#include "ProjectMediaWindow.h"
#include "../Model/ProjectTransfer.h"
#include "../Model/FreezeHistory.h"
#include "../Model/StemImport.h"
#include "../Engine/MidiTakeCompare.h"

namespace studio
{
namespace
{
using namespace juce;
class TransferJob final : public ThreadWithProgressWindow
{
public:
    using Work = std::function<Result(const projectMedia::Cancel&,const projectMedia::Progress&)>;
    TransferJob(const String& name, Component& owner, Work next, std::function<void(Result)> done)
        : ThreadWithProgressWindow(name,true,true,-1,"Cancel",&owner),
          operation(std::move(next)), completed(std::move(done)) {}
    void run() override
    {
        outcome = operation([this]{return threadShouldExit();},[this](const String& item,int64_t done,int64_t total){
            setProgress(total > 0 ? double(done)/double(total) : -1.);
            setStatusMessage(item);
        });
    }
    void threadComplete(bool) override
    {
        completed(outcome);
        delete this;
    }
private:
    Work operation;
    std::function<void(Result)> completed;
    Result outcome = Result::fail("Transfer canceled.");
};

String portableOpeningMessage(const projectTransfer::OpeningReview& review)
{
    StringArray sections;
    const auto list = [](const StringArray& items) {
        StringArray visible;
        const int count = jmin(5, items.size());
        for (int i = 0; i < count; ++i) visible.add(items[i].substring(0, 240));
        if (items.size() > count) visible.add(String(items.size() - count) + " more");
        return visible.joinIntoString("\n");
    };
    if (!review.unavailableDevices.isEmpty())
        sections.add("Install or scan these VST3 plug-ins to hear their parts.\n\n" +
                     list(review.unavailableDevices));
    if (review.incomplete || !review.recoveryEntries.isEmpty())
        sections.add("This recovery archive lists missing or changed media." +
                     (review.recoveryEntries.isEmpty() ? String{} : "\n\n" + list(review.recoveryEntries)));
    return sections.joinIntoString("\n\n");
}
}
void Studio::renameProject()
{
    if (recording || exporting || startupAudioPreparing) return;
    input("Rename project", "Project name", session.name,
        [safe=SafePointer<Studio>(this),owner=projectOpenRevision](String name)
        {
            if (!safe || safe->projectOpenRevision != owner || safe->recording || safe->exporting ||
                safe->startupAudioPreparing || name == safe->session.name) return;
            safe->engine.capturePluginState(safe->session);
            safe->lastEdit = safe->session;
            safe->session.name = name;
            safe->checkpoint();
            safe->notify("Project renamed. Save project to keep the new title.");
        });
}

bool Studio::offerFrozenSibling(const Session& original, std::function<void()> openLive)
{
    StringArray unavailable;
    for (const auto& device : engine.projectDevices(original))
        if (device.blocksRender())
            unavailable.addIfNotAlreadyThere(device.name.isEmpty() ? device.identifier : device.name);
    if (unavailable.isEmpty()) return false;

    const auto live = std::make_shared<const Session>(original);
    const auto reviewed = std::make_shared<Session>();
    auto* job = new TransferJob("Checking for a frozen arrangement", *this,
        [live, reviewed](const auto& cancel, const auto&) { return freeze::readFrozenSibling(*live, *reviewed, cancel); },
        [safe = SafePointer<Studio>(this), owner = projectOpenRevision, serial = editSerial, live, reviewed,
         openLive = std::move(openLive), unavailable](Result result) {
            if (!safe || safe->projectOpenRevision != owner || safe->editSerial != serial ||
                safe->recording || safe->exporting || result.getErrorMessage() == "Frozen arrangement check canceled.")
                return;
            const auto frozenDevices = result.wasOk() ? safe->engine.projectDevices(*reviewed) : std::vector<ProjectDevice>{};
            if (result.failed() || std::any_of(frozenDevices.begin(), frozenDevices.end(), [](const auto& device) {
                    return device.blocksRender();
                }))
            {
                if (openLive) openLive();
                return;
            }
            auto* dialog = new AlertWindow("Open project with frozen tracks",
                "Undercut could not load " + unavailable.joinIntoString(", ").substring(0, 240) +
                " for this project. A verified frozen arrangement sits alongside the live project. "
                "Open a new editable copy with the saved audio prints.",
                MessageBoxIconType::QuestionIcon, safe.getComponent());
            dialog->addButton("Open frozen copy", 1, KeyPress(KeyPress::returnKey));
            if (openLive) dialog->addButton("Open live project", 2);
            dialog->addButton("Cancel", 0, KeyPress(KeyPress::escapeKey));
            dialog->enterModalState(true, ModalCallbackFunction::create([safe, owner, serial, live, reviewed, openLive](int choice) {
                if (!safe || safe->projectOpenRevision != owner || safe->editSerial != serial) return;
                if (choice == 1) safe->openFrozenSiblingCopy(*live, *reviewed);
                if (choice == 2 && openLive) openLive();
            }), true);
        });
    job->launchThread();
    return true;
}

void Studio::openFrozenSiblingCopy(const Session& original, const Session& reviewed)
{
    confirmChanges([safe = SafePointer<Studio>(this), owner = projectOpenRevision,
                    original, digest = sessionSnapshotDigest(reviewed), name = reviewed.name] {
        if (!safe || safe->projectOpenRevision != owner || safe->recording || safe->exporting) return;
        const auto parent = safe->projectsFolder();
        if (auto ready = parent.createDirectory(); ready.failed())
        {
            safe->showProblem(ready.getErrorMessage());
            return;
        }
        const auto title = File::createLegalFileName(name.trim()).substring(0, 100);
        const auto destination = parent.getNonexistentChildFile(
            title.isEmpty() ? String("Frozen project") : title + " - Frozen", {});
        const auto serial = safe->editSerial;
        const auto manifest = std::make_shared<File>();
        auto* job = new TransferJob("Collecting frozen project copy", *safe,
            [original, digest, destination, manifest](const auto& cancel, const auto& progress) {
                Session verified;
                if (auto result = freeze::readFrozenSibling(original, verified, cancel); result.failed()) return result;
                if (sessionSnapshotDigest(verified) != digest)
                    return Result::fail("The frozen arrangement changed. Open the project again.");
                return projectTransfer::copyProject(verified, destination, *manifest, cancel, progress);
            },
            [safe, owner, serial, manifest, destination](Result result) {
                if (!safe) return;
                if (result.failed())
                {
                    if (safe->projectOpenRevision == owner && result.getErrorMessage() != "Project copy canceled." &&
                        result.getErrorMessage() != "Frozen arrangement check canceled.")
                        safe->showProblem(result.getErrorMessage());
                    return;
                }
                if (safe->projectOpenRevision == owner && safe->editSerial == serial && !safe->recording && !safe->exporting)
                    safe->load(*manifest, [safe] { if (safe) safe->notify("Frozen project copy opened."); });
                else
                    safe->notify("Saved frozen project copy in " + destination.getFullPathName());
            });
        job->launchThread();
    });
}

void Studio::saveProjectAs()
{
    if (recording || exporting || startupAudioPreparing) return;
    const auto parent = session.folder.getParentDirectory();
    const auto suggested = parent.getNonexistentChildFile(session.folder.getFileName() + " Copy", {});
    input("Save project as", "Name for the copy", suggested.getFileName(),
        [safe=SafePointer<Studio>(this),owner=projectOpenRevision,parent](String name)
        {
            if (!safe || safe->projectOpenRevision != owner || safe->recording || safe->exporting ||
                safe->startupAudioPreparing) return;
            if (!projectMedia::portablePath(name) || name.containsChar('/') || name.startsWithChar('.') ||
                name.endsWithIgnoreCase(".undercutpack"))
            {
                safe->showProblem("Enter a project name that can also be used as a folder name.");
                return;
            }
            safe->chooser = std::make_unique<FileChooser>("Choose where to create " + name, parent);
            safe->chooser->launchAsync(FileBrowserComponent::openMode | FileBrowserComponent::canSelectDirectories,
                [safe,owner,name](const FileChooser& picker)
                {
                    if (safe && safe->projectOpenRevision == owner && picker.getResult().isDirectory())
                        safe->saveProjectCopy(name, picker.getResult().getChildFile(name));
                });
        });
}

void Studio::saveProjectCopy(const String& name, const File& folder)
{
    if (recording || exporting || startupAudioPreparing) return;
    if (hasPendingProductionNotes())
    {
        confirmProductionNotes([safe = SafePointer<Studio>(this), owner = projectOpenRevision, name, folder] {
            if (safe && safe->projectOpenRevision == owner)
                safe->saveProjectCopy(name, folder);
        });
        return;
    }
    captureTouches();
    finishWritePass();
    Session snapshot = session;
    engine.capturePluginState(snapshot);
    snapshot.conductorView = arrangement.conductorVisible() ? 1 : 0;
    snapshot.name = name;
    auto manifest = std::make_shared<File>();
    auto* job = new TransferJob("Saving project copy", *this,
        [snapshot=std::move(snapshot),folder,manifest](auto& cancel,auto& progress)
        {
            return projectTransfer::copyProject(snapshot, folder, *manifest, cancel, progress);
        },
        [safe=SafePointer<Studio>(this),owner=projectOpenRevision,serial=editSerial,folder,manifest](Result result)
        {
            if (!safe) return;
            if (result.failed())
                safe->showProblem(result.getErrorMessage());
            else if (safe->projectOpenRevision == owner && safe->editSerial == serial &&
                     !safe->recording && !safe->exporting && !safe->hasPendingProductionNotes())
                safe->load(*manifest, [safe]{ if (safe) safe->notify("Project copy opened"); });
            else
                safe->notify("Saved project copy in " + folder.getFullPathName());
        });
    job->launchThread();
}

void Studio::showProjectMedia()
{
    if (!mediaWindow)
    {
        ProjectMediaActions actions;
        actions.revision = [this]{return editSerial;};
        actions.devices = [this]{return engine.projectDevices(session);};
        actions.scanDevices = [this]{if(!recording && !exporting)scan();};
        actions.retryDevices = [this]{
            if (recording || exporting) return;
            closeEditor();
            const auto problem = engine.retryProjectDevices(session);
            checkpoint(); rack.setTrack(active); mixer.repaint();
            notify(problem.isEmpty() ? "Project devices reloaded" : problem);
        };
        actions.chooseDevice = [this](const String& instance) {
            if (recording || exporting) return;
            const auto catalog = engine.knownPlugins();
            PopupMenu choices;
            for (int i=0;i<catalog.size();++i)
                if (catalog[i].pluginFormatName == "VST3")
                    choices.addItem(i+1,catalog[i].name + juce::String::fromUTF8(u8"  ·  ") + catalog[i].fileOrIdentifier);
            if (choices.getNumItems() == 0) { notify("Scan a VST3 folder first."); return; }
            choices.showMenuAsync(PopupMenu::Options().withTargetComponent(mediaWindow.get()),
                [safe=SafePointer<Studio>(this),owner=projectOpenRevision,instance,catalog](int choice) {
                    if (!safe || safe->projectOpenRevision != owner || safe->recording || safe->exporting ||
                        !isPositiveAndBelow(choice-1,catalog.size())) return;
                    safe->closeEditor();
                    auto r = safe->engine.rebindProjectDevice(safe->session,instance,catalog[choice-1]);
                    if (r.failed()) {safe->showProblem(r.getErrorMessage());return;}
                    safe->checkpoint(); safe->rack.setTrack(safe->active); safe->mixer.repaint();
                    if (safe->mediaWindow) safe->mediaWindow->refresh();
                });
        };
        actions.createSnapshot = [this]{
            Session snap = session;
            engine.capturePluginState(snap);
            auto r = saveWorkingVersion(snap,"Before project media edits");
            if (r.failed()) showProblem(r.getErrorMessage());
            else {notify("Saved a working version");mediaWindow->refresh();}
        };
        actions.createArchive = [this]{exportPortableProject();};
        actions.restoreArchive = [this]{restorePortableProject();};
        actions.beginAudition = [this]{return beginClipPreview();};
        actions.repaired = [this]{
            if (recording || exporting) {notify("Restored media will load when the project reopens");return;}
            closeEditor(); auto issue = engine.retryProjectDevices(session);
            arrangement.refresh(); rack.setTrack(active); mixer.repaint(); loadArtwork(); repaint();
            if (issue.isNotEmpty()) notify(issue);
        };
        actions.openRecovered = [safe=SafePointer<Studio>(this)](const File& file){if(safe)safe->requestOpen(file);};
        mediaWindow = std::make_unique<ProjectMediaWindow>(session,*this,engine.devices(),std::move(actions));
    }
    mediaWindow->setVisible(true); mediaWindow->toFront(true); mediaWindow->refresh();
}
void Studio::exportPortableProject()
{
    if (recording || exporting) return;
    PopupMenu profiles;
    profiles.addItem(1,"Full project, including mixdowns and stems");
    profiles.addItem(2,"Working project, including all source takes");
    profiles.addSeparator();
    profiles.addItem(3,"Recovery copy, including available files and issue list");
    profiles.showMenuAsync(PopupMenu::Options().withTargetComponent(&project),
        [safe=SafePointer<Studio>(this),owner=projectOpenRevision](int profile){
            if (!safe || safe->projectOpenRevision!=owner || profile<1 || profile>3) return;
            auto target=safe->session.folder.getParentDirectory().getNonexistentChildFile(
                File::createLegalFileName(safe->session.name),".undercutpack");
            safe->chooser=std::make_unique<FileChooser>("Save portable project",target,"*.undercutpack");
            safe->chooser->launchAsync(FileBrowserComponent::saveMode | FileBrowserComponent::canSelectFiles,
                [safe,owner,profile](const FileChooser& fc){
                    if (!safe || safe->projectOpenRevision!=owner || safe->recording || safe->exporting || fc.getResult()==File{}) return;
                    auto dest=fc.getResult().withFileExtension("undercutpack");
                    Session snapshot=safe->session; safe->engine.capturePluginState(snapshot);
                    auto devices=safe->engine.projectDevices(snapshot);
                    auto* job=new TransferJob("Saving portable project",*safe,
                        [snapshot=std::move(snapshot),devices=std::move(devices),dest,profile](auto& c,auto& p){
                            return projectTransfer::pack(snapshot,devices,dest,profile!=2,profile==3,c,p);
                        },[safe,dest](Result r){if(safe){if(r.failed())safe->showProblem(r.getErrorMessage());else safe->notify("Saved "+dest.getFileName());}});
                    job->launchThread();
                });
        });
}
void Studio::restorePortableProject()
{
    if (recording || exporting) return;
    chooser=std::make_unique<FileChooser>("Restore portable project",session.folder.getParentDirectory(),"*.undercutpack");
    chooser->launchAsync(FileBrowserComponent::openMode|FileBrowserComponent::canSelectFiles,
        [safe=SafePointer<Studio>(this),owner=projectOpenRevision](const FileChooser& fc){
            if (!safe || safe->projectOpenRevision != owner || !fc.getResult().existsAsFile()) return;
            auto archive=fc.getResult();
            // Keep the chooser alive until its callback returns, then choose a destination parent.
            MessageManager::callAsync([safe,archive,owner]{
                if (!safe || safe->projectOpenRevision != owner) return;
                safe->chooser=std::make_unique<FileChooser>("Choose a parent folder for the restored project",archive.getParentDirectory());
                safe->chooser->launchAsync(FileBrowserComponent::openMode|FileBrowserComponent::canSelectDirectories,
                    [safe,archive,owner](const FileChooser& picker){
                        if (safe && safe->projectOpenRevision == owner && picker.getResult().isDirectory())
                            safe->unpackPortableProject(archive, picker.getResult());
                    });
            });
        });
}

void Studio::browseStemSet()
{
    if (recording || exporting) return;
    chooser = std::make_unique<FileChooser>(String::fromUTF8(u8"Choose the stem set’s Stems.json"), session.folder, "*.json");
    chooser->launchAsync(FileBrowserComponent::openMode | FileBrowserComponent::canSelectFiles,
        [safe = SafePointer<Studio>(this), owner = projectOpenRevision](const FileChooser& picker) {
            if (safe && safe->projectOpenRevision == owner && picker.getResult().existsAsFile())
                safe->importStemSet(picker.getResult());
        });
}

void Studio::importStemSet(const File& map)
{
    beginStemImport([map, beat = engine.position()](Session snapshot, stemImport::Prepared& prepared,
                         const auto& cancel, const auto& progress) {
        return stemImport::prepare(std::move(snapshot), map, beat, prepared, cancel, progress);
    }, false, false);
}

void Studio::browseAlignedStems()
{
    if (recording || exporting) return;
    chooser = std::make_unique<FileChooser>("Choose aligned WAV stems and an optional reference mix", session.folder, "*.wav");
    chooser->launchAsync(FileBrowserComponent::openMode | FileBrowserComponent::canSelectFiles |
                         FileBrowserComponent::canSelectMultipleItems,
        [safe = SafePointer<Studio>(this), owner = projectOpenRevision](const FileChooser& picker) {
            if (safe && safe->projectOpenRevision == owner && !picker.getResults().isEmpty())
                safe->reviewAlignedStems(picker.getResults());
        });
}

void Studio::reviewAlignedStems(const Array<File>& files)
{
    if (recording || exporting) return;
    const auto checked = std::make_shared<stemImport::ExternalReview>();
    auto* job = new TransferJob("Checking WAV timing", *this,
        [files, checked](const auto& cancel, const auto&) {
            return stemImport::inspectExternal(files, *checked, cancel);
        },
        [safe = SafePointer<Studio>(this), checked, owner = projectOpenRevision](Result status) {
            if (!safe || safe->projectOpenRevision != owner || safe->recording || safe->exporting) return;
            if (status.failed())
            {
                if (status.getErrorMessage() != "Stem set import canceled.") safe->showProblem(status.getErrorMessage());
                return;
            }
            StringArray references{"None"};
            for (const auto& file : checked->files) references.add(file.file.getFileName());
            const auto duration = double(checked->frames) / checked->sampleRate;
            auto description = String(int(checked->files.size())) + " WAV files / " + String(checked->sampleRate, 0) +
                " Hz / " + String(duration, 3) + " s\n\nUse files exported from the same start. "
                "A selected reference stays muted beside the stem group.";
            auto* dialog = new AlertWindow("Review aligned WAV stems", description, MessageBoxIconType::NoIcon, safe.getComponent());
            dialog->addTextEditor("name", "Aligned WAV stems", "Stem group");
            dialog->getTextEditor("name")->setInputRestrictions(100);
            dialog->addComboBox("placement", {"Playhead", "Loop In", "Song In"}, "Start at");
            dialog->addComboBox("reference", references, "Full-mix reference");
            dialog->getComboBoxComponent("placement")->setSelectedId(1, dontSendNotification);
            auto* reference = dialog->getComboBoxComponent("reference");
            reference->setSelectedId(1, dontSendNotification);
            dialog->addButton("Import stems", 1, KeyPress(KeyPress::returnKey));
            dialog->addButton("Import and compare", 2);
            dialog->addButton("Cancel", 0, KeyPress(KeyPress::escapeKey));
            auto* compareButton = dialog->getButton("Import and compare");
            compareButton->setEnabled(false);
            reference->onChange = [reference, compareButton] { compareButton->setEnabled(reference->getSelectedId() > 1); };
            dialog->enterModalState(true, ModalCallbackFunction::create(
                [safe, checked, owner, form = SafePointer<AlertWindow>(dialog)](int accepted) {
                    if (!safe || !form || !accepted || safe->projectOpenRevision != owner) return;
                    const auto reference = form->getComboBoxComponent("reference")->getSelectedId() - 2;
                    const auto name = form->getTextEditorContents("name");
                    const auto placement = form->getComboBoxComponent("placement")->getSelectedId();
                    const auto beat = placement == 1 ? safe->engine.position()
                        : timeline::bounds(safe->session, placement == 2).getStart();
                    safe->beginStemImport([checked, reference, name, beat](Session snapshot, stemImport::Prepared& prepared,
                                                      const auto& cancel, const auto& progress) {
                        return stemImport::prepareExternal(std::move(snapshot), *checked, reference, name, beat,
                                                           prepared, cancel, progress);
                    }, true, accepted == 2 && reference >= 0);
                }), true);
        });
    job->launchThread();
}

void Studio::beginStemImport(StemImportWork prepare, bool external, bool compare)
{
    if (recording || exporting || startupAudioPreparing || audibleConductor || writeDirty)
    {
        notify("Finish the current audio or automation edit before importing stems.");
        return;
    }
    auto prepared = std::make_shared<stemImport::Prepared>();
    auto* job = new TransferJob("Collecting stem set", *this,
        [prepared, snapshot = session, prepare = std::move(prepare)](auto& cancel, auto& progress) mutable {
            return prepare(std::move(snapshot), *prepared, cancel, progress);
        },
        [safe = SafePointer<Studio>(this), owner = projectOpenRevision, serial = editSerial, prepared, external, compare](Result result) {
            if (!safe || safe->projectOpenRevision != owner) return;
            if (result.failed())
            {
                if (result.getErrorMessage() != "Stem set import canceled.") safe->showProblem(result.getErrorMessage());
                return;
            }
            if (safe->editSerial != serial || safe->writeDirty || safe->startupAudioPreparing || safe->audibleConductor)
            {
                safe->notify("The arrangement changed while collecting stems. Import the set again.");
                return;
            }
            if (auto published = prepared->publish(); published.failed())
            {
                safe->showProblem(published.getErrorMessage());
                return;
            }
            safe->commitClipBatch(std::move(prepared->arrangement), false, [safe, prepared, external, compare](Result installed) {
                if (!safe) return;
                if (installed.failed()) { safe->showProblem(installed.getErrorMessage()); return; }
                prepared->keep();
                safe->arrangement.refresh();
                safe->arrangement.revealClip(prepared->firstTrack, 0);
                if (external)
                {
                    safe->notify("Imported " + String(prepared->stemCount) + " aligned WAV stems" +
                                 (prepared->referenceTrack >= 0 ? " with a muted reference mix." : "."));
                    if (compare) safe->compareImportedStems(*prepared);
                }
                else safe->notify("Imported " + String(prepared->stemCount) +
                    (prepared->masterInputs ? " aligned master-input stems and a muted pre-master reference."
                                            : " aligned channel prints. Unmute the prints you want to hear."));
            });
        });
    job->launchThread();
}

void Studio::compareImportedStems(const stemImport::Prepared& prepared)
{
    const auto& tracks = session.tracks;
    const auto group = prepared.firstTrack - 1;
    const auto reference = prepared.referenceTrack;
    if (group < 0 || reference <= group || reference != prepared.firstTrack + prepared.stemCount ||
        !isPositiveAndBelow(reference, int(tracks.size())) || tracks[size_t(reference)].clips.size() != 1)
        return;

    auto supplied = session;
    supplied.master = 1.f;
    supplied.masterInserts.clear();
    supplied.masterPostFx.clear();
    supplied.masterParameterLanes.clear();
    supplied.tracks = {tracks[size_t(reference)]};
    supplied.tracks.front().mute = false;
    const auto& clip = supplied.tracks.front().clips.front();
    const Range<double> range{clip.beat, clip.beat + clip.length};
    auto summed = supplied;
    summed.tracks.assign(tracks.begin() + group, tracks.begin() + reference);
    CueMixAudition pair;
    if (auto ready = prepareTakeMixAudition(supplied, std::move(summed), range, "Imported stems", pair); ready.failed())
    {
        showProblem(ready.getErrorMessage());
        return;
    }
    pair.currentLabel = "Reference mix";
    pair.draftLabel = "Imported stem sum";
    const auto safe = SafePointer<Studio>(this);
    const auto owner = projectOpenRevision;
    auto alive = [safe, owner, serial = editSerial] {
        return safe && safe->projectOpenRevision == owner && safe->editSerial == serial && !safe->recording && !safe->exporting;
    };
    notify("Preparing the stem sum and supplied reference...");
    renderCueMixAuditionAsync(engine.makeOfflinePeer(), std::move(pair), alive,
        [safe, alive](Result result, std::shared_ptr<CueAuditionFiles> files) {
            if (!alive()) return;
            if (result.failed()) { safe->showProblem(result.getErrorMessage()); return; }
            ReferenceWindow::TakeReview review;
            review.labels = {"Reference mix", "Imported stem sum"};
            review.readySummary = "A is the supplied WAV. B is the sum of the imported stems at unity.";
            safe->openReference(files->current(), files->draft(), files, true, {}, ReferenceWindow::CueReview::savedDrafts,
                                std::move(review));
        });
}

void Studio::unpackPortableProject(const File& archive, const File& parent)
{
    if (recording || exporting)
    {
        notify("Finish recording or exporting before opening a portable project");
        return;
    }
    const auto stamp = ComparisonFileStamp::capture(archive.isSymbolicLink() ? archive.getLinkedTarget() : archive);
    auto review = std::make_shared<projectTransfer::OpeningReview>();
    auto* job = new TransferJob("Checking portable project", *this,
        [stamp, catalog = engine.knownPlugins(), review](auto& cancel, auto& progress) {
            if (!stamp.matchesDisk()) return Result::fail("The portable project changed. Open it again.");
            auto checked = projectTransfer::reviewOpening(stamp.file, catalog, *review, cancel, progress);
            return cancel() ? Result::fail("Portable project check canceled.") : checked;
        },
        [safe = SafePointer<Studio>(this), owner = projectOpenRevision, archive, parent, stamp, review](Result checked) {
            if (!safe || safe->projectOpenRevision != owner || safe->recording || safe->exporting) return;
            if (checked.failed())
            {
                if (checked.getErrorMessage() != "Portable project check canceled.") safe->showProblem(checked.getErrorMessage());
                return;
            }
            const auto message = portableOpeningMessage(*review);
            auto proceed = [safe, owner, archive, parent, stamp, allowUnavailableMedia = review->incomplete] {
                if (safe && safe->projectOpenRevision == owner)
                    safe->restoreReviewedPortableProject(archive, parent, stamp, allowUnavailableMedia);
            };
            if (message.isEmpty()) proceed();
            else AlertWindow::showOkCancelBox(MessageBoxIconType::WarningIcon, "Review portable project", message,
                "Open editable copy", "Cancel", safe.getComponent(), ModalCallbackFunction::create(
                    [proceed = std::move(proceed)](int accepted) { if (accepted == 1) proceed(); }));
        });
    job->launchThread();
}

void Studio::restoreReviewedPortableProject(const File& archive, const File& parent, const ComparisonFileStamp& stamp,
                                           bool allowUnavailableMedia)
{
    if (!stamp.matchesDisk()) { showProblem("The portable project changed. Open it again."); return; }
    confirmChanges([safe = SafePointer<Studio>(this), owner = projectOpenRevision, archive, parent, stamp, allowUnavailableMedia]
    {
        if (!safe || safe->projectOpenRevision != owner || safe->recording || safe->exporting) return;
        auto name = File::createLegalFileName(archive.getFileNameWithoutExtension()).trim();
        if (name.isEmpty() || name == "." || name == "..")
            name = "Restored project";
        const auto dest = parent.getNonexistentChildFile(name, {});
        const auto serial = safe->editSerial;
        auto manifest = std::make_shared<File>();
        auto* job = new TransferJob("Restoring portable project", *safe,
            [stamp, dest, manifest](auto& cancel, auto& progress)
            {
                if (!stamp.matchesDisk()) return Result::fail("The portable project changed. Open it again.");
                return projectTransfer::unpack(stamp.file, dest, *manifest, cancel, progress);
            },
            [safe, owner, serial, manifest, dest, allowUnavailableMedia](Result result)
            {
                if (!safe) return;
                if (safe->projectOpenRevision != owner)
                {
                    if (result.wasOk()) safe->notify("Restored to " + dest.getFullPathName());
                    return;
                }
                if (result.failed()) { safe->showProblem(result.getErrorMessage()); return; }
                auto open = [safe, owner, manifest, allowUnavailableMedia] {
                    if (safe && safe->projectOpenRevision == owner) safe->load(*manifest, {}, allowUnavailableMedia);
                };
                if (safe->editSerial == serial && !safe->recording && !safe->exporting) open();
                else safe->confirmChanges(std::move(open));
            });
        job->launchThread();
    });
}
}
