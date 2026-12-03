#include "../Source/Model/ProjectTransfer.h"
#include "../Source/Transfer/Package.h"
#include <stdexcept>

namespace studio
{
void checkProjectTransfer()
{
    using namespace juce;
    constexpr auto retained = "Sources/Generations/Kept alternate.wav";
    const auto root = File::getSpecialLocation(File::tempDirectory).getChildFile("UndercutTransfer-" + Uuid().toString());
    const ScopeGuard cleanup{[&]{root.deleteRecursively();}};
    auto check=[](bool ok,const String& detail){if(!ok)throw std::runtime_error(detail.toStdString());};
    Session s;
    s.name="Saved mix";s.folder=root.getChildFile("Original");
    check(createLayout(s.folder).wasOk(),"Project layout");
    auto mix=s.folder.getChildFile("Mixdowns/Old bounce.wav");
    const auto spare=s.folder.getChildFile(retained);
    check(spare.replaceWithText("Unplaced original") && mix.replaceWithText("Previous print"),"Source fixture");
    check(saveSession(s).wasOk(),"Save project");
    check(saveWorkingVersion(s,"Previous arrangement").wasOk(),"Create previous revision");
    const auto guide = s.folder.getChildFile("Guides/Production notes.txt");
    check(guide.getParentDirectory().createDirectory().wasOk() && guide.replaceWithText("Keep the groove dry"),
          "Save production notes fixture");
    projectMedia::Audit audit;
    check(projectMedia::scan(s,audit).wasOk() && projectMedia::writeIndex(s,audit).wasOk(),"Pin originals");
    s.name="Unsaved edit";
    const auto clone = root.getChildFile("Editable copy");
    const auto savedText = sessionFile(s).loadFileAsString();
    File cloneManifest;
    auto copyResult = projectTransfer::copyProject(s, clone, cloneManifest);
    check(copyResult.wasOk(), copyResult.getErrorMessage());
    Session copy;
    check(loadSession(cloneManifest, copy).wasOk() && copy.folder == clone && copy.name == s.name &&
          sessionFile(s).loadFileAsString() == savedText && savedVersions(copy).size() == 1 &&
          clone.getChildFile("Guides/Production notes.txt").loadFileAsString() == "Keep the groove dry" &&
          clone.getChildFile("Mixdowns/Old bounce.wav").loadFileAsString() == "Previous print",
          "Save As failed to preserve unsaved edits, independent media, notes or revisions");
    check(clone.getChildFile(retained).replaceWithText("Changed the working copy") &&
          spare.loadFileAsString() == "Unplaced original", "Save As linked mutable source bytes");
    const auto nested = s.folder.getChildFile("Nested copy");
    check(projectTransfer::copyProject(s, clone, cloneManifest).failed() &&
          clone.getChildFile(retained).loadFileAsString() == "Changed the working copy" &&
          projectTransfer::copyProject(s, nested, cloneManifest).failed() && !nested.exists(),
          "Save As overwrote an existing project or recursively copied itself");
    const auto cancelled = root.getChildFile("Canceled copy");
    bool stop = false;
    check(projectTransfer::copyProject(s, cancelled, cloneManifest, [&]{ return stop; },
             [&](const String& item, int64_t, int64_t){ if (item.startsWith("Copying ")) stop = true; }).failed() &&
          !cancelled.exists() && root.findChildFiles(File::findDirectories, false, ".undercut-copy-*").isEmpty(),
          "The canceled Save As left a published or staged project");
    const auto archive=root.getChildFile("Working.undercutpack");
    auto result=projectTransfer::pack(s,{},archive,false);
    check(result.wasOk(),result.getErrorMessage());
    projectTransfer::OpeningReview review;
    check(projectTransfer::reviewOpening(archive, {}, review).wasOk() && !review.incomplete &&
          review.unavailableDevices.isEmpty() && review.recoveryEntries.isEmpty(), "A complete portable project raised a dependency warning");
    auto travelling = s;
    auto lead = makeTrack("midi", "Road lead", 0);
    lead.instrumentPlugin.identifier = "VST3-Travel Synth-773-21";
    lead.instrumentPlugin.deviceName = "Travel Synth";
    lead.postFx.push_back({"VST3-Bypassed Reverb-77a-29", {}, true});
    travelling.tracks.push_back(std::move(lead));
    travelling.masterPostFx.push_back({"VST3-Master Limiter-77b-31", {}});
    const auto external = root.getChildFile("External device archive.undercutpack");
    check(projectTransfer::pack(travelling, {}, external, false).wasOk(), "Pack dependency review fixture without transfer hints");
    check(projectTransfer::reviewOpening(external, {}, review).wasOk() && review.unavailableDevices.size() == 2 &&
          review.unavailableDevices[0].startsWith("Travel Synth / Road lead / instrument") &&
          review.unavailableDevices[1].startsWith("Master Limiter / Master / post-fader effect"),
          "Archive preview missed the active arrangement or included a bypassed device");
    PluginDescription scanned;
    scanned.name = "Travel Synth";
    scanned.pluginFormatName = "VST3";
    scanned.fileOrIdentifier = root.getChildFile("Travel Synth.vst3").getFullPathName();
    scanned.uniqueId = 0x21;
    check(File(scanned.fileOrIdentifier).createDirectory().wasOk() &&
          projectTransfer::reviewOpening(external, {scanned}, review).wasOk() && review.unavailableDevices.size() == 1 &&
          review.unavailableDevices[0].startsWith("Master Limiter"), "Dependency preview did not match the receiving catalog");
    File manifest;
    const auto recovered=root.getChildFile("Recovered");
    result=projectTransfer::unpack(archive,recovered,manifest);check(result.wasOk(),result.getErrorMessage());
    Session other;
    check(loadSession(manifest,other).wasOk() && other.name==s.name,"Unsaved arrangement did not travel");
    check(loadSession(sessionFile(s),other).wasOk() && other.name=="Saved mix","Original save changed");
    check(recovered.getChildFile(retained).loadFileAsString()=="Unplaced original" &&
          !recovered.getChildFile("Mixdowns/Old bounce.wav").exists(),"Working profile lost a retained take or included an optional print");
    check(spare.replaceWithText("Edited bytes"),"Change fixture");
    const auto strict=root.getChildFile("Strict.undercutpack");
    check(projectTransfer::pack(s,{},strict).failed() && !strict.exists(),"Strict transfer relabelled altered audio");
    const auto rescue=root.getChildFile("Recovery.undercutpack");
    result=projectTransfer::pack(s,{},rescue,true,true);check(result.wasOk(),result.getErrorMessage());
    auto file=std::filesystem::u8path(rescue.getFullPathName().toRawUTF8());
    check(undercut::pack::inspect(file).incomplete && undercut::pack::requirements(file).find(retained)!=std::string::npos,
          "Recovery transfer omitted the discrepancy");
    check(projectTransfer::reviewOpening(rescue, {}, review).wasOk() && review.incomplete &&
          review.recoveryEntries.contains(String(retained) + " / Changed"), "Recovery preview omitted a changed source");
    result=projectTransfer::unpack(rescue,root.getChildFile("Recovery copy"),manifest);check(result.wasOk(),result.getErrorMessage());
    check(loadSession(manifest,other).wasOk() && projectMedia::scan(other,audit).wasOk(),"Rescan recovered project");
    auto it=std::find_if(audit.entries.begin(),audit.entries.end(),[&](const auto& e){return e.path==retained;});
    check(it!=audit.entries.end() && it->status==projectMedia::Status::changed,"Original hash lost during recovery");
    check(projectTransfer::copyProject(s, root.getChildFile("Copy of changed media"), cloneManifest).wasOk() &&
          loadSession(cloneManifest, copy).wasOk() && projectMedia::scan(copy,audit).wasOk(),
          "Save As could not retain a locally changed file and its provenance");
    it=std::find_if(audit.entries.begin(),audit.entries.end(),[&](const auto& e){return e.path==retained;});
    check(it!=audit.entries.end() && it->status==projectMedia::Status::changed &&
          copy.folder.getChildFile(retained).loadFileAsString()=="Edited bytes", "Save As relabelled changed media");
}
}
