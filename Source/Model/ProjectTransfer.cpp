#include "ProjectTransfer.h"
#include "DeviceSlots.h"
#include "Freeze.h"
#include "../Engine/ProjectDevices.h"
#include "PublishFile.h"
#include "SamplerStateFiles.h"
#include "../AI/Lyria.h"
#include "../Transfer/Package.h"
#include <juce_cryptography/juce_cryptography.h>
#include <map>
#if JUCE_MAC
#include <sys/clonefile.h>
#endif

namespace studio::projectTransfer
{
namespace
{
using namespace juce;
namespace fs = std::filesystem;
fs::path native(const File& f) { return fs::u8path(f.getFullPathName().toRawUTF8()); }
undercut::pack::Progress progressCallback(const projectMedia::Cancel& cancel, const projectMedia::Progress& progress)
{
    return [=](uint64_t done, uint64_t total, const std::string& name) {
        if (progress) progress(String::fromUTF8(name.c_str()), done, total);
        return !(cancel && cancel());
    };
}
Result failed(const std::exception& ex) { return Result::fail(String::fromUTF8(ex.what())); }

bool copyMediaFile(const File& source, const File& destination)
{
#if JUCE_MAC
    if (::clonefile(source.getFullPathName().toRawUTF8(), destination.getFullPathName().toRawUTF8(), 0) == 0)
        return true;
#endif
    return source.copyFileTo(destination);
}

// The longest project-relative path staging can add on its own: a collected Meridian sample page.
int samplerPageDepth() { return samplerFiles::pathFor(String::repeatedString("0", 64)).length(); }

struct RecoveredTake
{
    File record, rejection;
};

Result stageLegacyTakeRecord(const projectMedia::Audit& audit, projectMedia::Entry& entry, const File& stage,
                             RecoveredTake& result)
{
    if (entry.status != projectMedia::Status::changed) return Result::ok();
    projectMedia::LegacyTakeRecord candidate;
    if (auto checked = projectMedia::recoverLegacyTakeRecord(audit.project, entry, candidate); checked.failed()) return checked;
    const auto& bytes = candidate.bytes;
    if (bytes.isEmpty()) return Result::ok();

    const auto recovered = stage.getChildFile(entry.path);
    if (auto created = recovered.getParentDirectory().createDirectory(); created.failed()) return created;
    if (!recovered.replaceWithData(bytes.getData(), bytes.getSize()) || recovered.getSize() != int64_t(bytes.getSize()) ||
        SHA256(recovered).toHexString() != entry.expectedSha256)
        return Result::fail("Could not stage the verified take record: " + entry.path);

    const auto mark = recovered.getSiblingFile(lyria::takeRejectionFilename);
    const auto markPath = mark.getRelativePathFrom(stage).replaceCharacter('\\', '/');
    const auto existing = std::lower_bound(audit.entries.begin(), audit.entries.end(), markPath,
        [](const auto& row, const String& path) { return row.path < path; });
    if (candidate.previousRejected != candidate.rejected && (existing == audit.entries.end() || existing->path != markPath))
    {
        const auto state = lyria::encodeTakeRejection(recovered.getParentDirectory().getFileName(), candidate.rejected);
        if (!mark.replaceWithText(JSON::toString(state, false, 17), false, false, "\n"))
            return Result::fail("Could not preserve the take's current rejection mark: " + entry.path);
        result.rejection = mark;
    }
    entry.status = projectMedia::Status::verified;
    entry.bytes = entry.expectedBytes = int64_t(bytes.getSize());
    entry.actualSha256 = entry.expectedSha256;
    result.record = recovered;
    return Result::ok();
}
}

juce::Result reviewOpening(const File& archive, const Array<PluginDescription>& catalog, OpeningReview& output,
                           const projectMedia::Cancel& cancel, const projectMedia::Progress& progress)
{
    try
    {
        const auto package = undercut::pack::preview(native(archive), progressCallback(cancel, progress));
        OpeningReview review;
        review.incomplete = package.contents.incomplete;
        if (package.arrangement)
        {
            const auto document = JSON::parse(String::fromUTF8(package.arrangement->data(), int(package.arrangement->size())));
            const auto name = String::fromUTF8(package.contents.manifest.c_str());
            Session snapshot;
            if (auto read = loadSessionDocument(document, archive.getSiblingFile(name), snapshot, false); read.failed())
                return read;
            visitDeviceSlots(snapshot, [&](int track, int index, const PluginSlot& slot, const String& identifier) {
                if (slot.bypass || (track >= 0 && freeze::ownsSlot(snapshot.tracks[size_t(track)], index))) return;
                const auto device = projectDevices::resolve(slot, identifier, catalog).device;
                if (!device.blocksRender()) return;
                const auto channel = track < 0 ? String("Master") : snapshot.tracks[size_t(track)].name;
                const auto stage = index == -1 ? "instrument" : isPostSlot(index) ? "post-fader effect" : "insert";
                const auto location = (device.name + " / " + channel + " / " + stage).replaceCharacters("\r\n\t", "   ");
                review.unavailableDevices.addIfNotAlreadyThere(location + "\n" + device.detail);
            });
        }
        const auto transfer = JSON::parse(String::fromUTF8(package.transfer.data(), int(package.transfer.size())));
        if (const auto* entries = transfer["issues"].getArray())
            for (const auto& entry : *entries)
                if (const auto path = entry["path"].toString(); path.isNotEmpty())
                {
                    const auto status = entry["status"].toString();
                    review.recoveryEntries.addIfNotAlreadyThere(path +
                        (status == "Missing" || status == "Changed" ? " / " + status : String{}));
                }
        output = std::move(review);
        return Result::ok();
    }
    catch (const std::exception& error) { return failed(error); }
}

juce::Result pack(const Session& s, const std::vector<ProjectDevice>& devices, const File& archive,
                  bool includeExports, bool allowMissing,
                  const projectMedia::Cancel& cancel, const projectMedia::Progress& progress)
{
    try
    {
        if (!archive.hasFileExtension("undercutpack") || archive.exists() || !archive.getParentDirectory().isDirectory())
            return Result::fail("Choose a new .undercutpack file in an existing directory.");
        const auto relative = fs::weakly_canonical(native(archive)).lexically_relative(fs::canonical(native(s.folder)));
        if (!relative.empty() && *relative.begin() != "..")
            return Result::fail("Save the portable project outside its source folder.");
        if (!projectMedia::portablePath(s.manifestName) || s.manifestName.containsChar('/'))
            return Result::fail("The active arrangement needs a portable filename.");
        projectMedia::Audit audit;
        if (auto r = projectMedia::scan(s,audit,cancel,progress); r.failed()) return r;
        // Serialize the in-memory project separately. A transfer must never overwrite the producer's last save.
        auto stage = freshChild(archive.getParentDirectory(), ".undercut-transfer-");
        const auto depth = stage.getFileName().length() + 1 + jmax(s.manifestName.length(), samplerPageDepth());
        if (auto problem = pathLengthProblem(archive.getParentDirectory(), depth); problem.isNotEmpty())
            return Result::fail(problem);
        if (auto r = stage.createDirectory(); r.failed()) return r;
        ScopeGuard cleanup{[&] { stage.deleteRecursively(); }};
        const auto snapshot = stage.getChildFile(s.manifestName);
        if (auto r = saveSessionSnapshot(s, snapshot, stage); r.failed()) return r;
        // A live Meridian instance can still supply the exact bytes of an absent page.
        // Staging the snapshot first makes those bytes available to strict and recovery profiles.
        std::map<String, File> liveSamplerPages;
        for (const auto& part : stage.getChildFile("Sources/Instruments/Meridian").findChildFiles(File::findFiles, false, "*.samplepart"))
            liveSamplerPages.emplace(samplerFiles::pathFor(part.getFileNameWithoutExtension()), part);

        std::vector<undercut::pack::Input> files;
        Array<var> gaps, requirements, recoveredSamplerPages, recoveredTakeRecords;
        for (auto& e : audit.entries)
        {
            if (!includeExports && e.optional) continue;
            if (e.status == projectMedia::Status::unsafe) return Result::fail(e.path + juce::String::fromUTF8(u8" — ") + e.detail);
            if (e.path == s.manifestName) continue;
            RecoveredTake recovered;
            if (auto result = stageLegacyTakeRecord(audit, e, stage, recovered); result.failed()) return result;
            if (recovered.record != File{})
            {
                files.push_back({"Project/" + e.path.toStdString(), native(recovered.record), e.expectedSha256.toStdString()});
                if (recovered.rejection != File{})
                    files.push_back({"Project/" + recovered.rejection.getRelativePathFrom(stage).replaceCharacter('\\', '/').toStdString(),
                                     native(recovered.rejection), SHA256(recovered.rejection).toHexString().toStdString()});
                recoveredTakeRecords.add(e.path);
                continue;
            }
            const auto page = liveSamplerPages.extract(e.path);
            // Occupied paths retain their disk bytes and any conflict remains visible in the recovery receipt.
            if (e.status == projectMedia::Status::missing && !page.empty() &&
                e.expectedSha256 == page.mapped().getFileNameWithoutExtension() &&
                (e.expectedBytes < 0 || e.expectedBytes == page.mapped().getSize()))
            {
                files.push_back({"Project/" + e.path.toStdString(), native(page.mapped()), e.expectedSha256.toStdString()});
                e.actualSha256 = e.expectedSha256;
                e.bytes = e.expectedBytes = page.mapped().getSize();
                e.status = projectMedia::Status::verified;
                recoveredSamplerPages.add(e.path);
                continue;
            }
            if (e.status == projectMedia::Status::changed || e.status == projectMedia::Status::missing)
            {
                if (!allowMissing) return Result::fail(e.path + juce::String::fromUTF8(u8" — ") + e.detail);
                DynamicObject::Ptr item = new DynamicObject;
                item->setProperty("path", e.path);
                item->setProperty("status", projectMedia::statusName(e.status));
                item->setProperty("expectedSHA256", e.expectedSha256);
                item->setProperty("presentSHA256", e.actualSha256);
                gaps.add(var(item.get()));
                if (e.status == projectMedia::Status::missing) continue;
            }
            files.push_back({"Project/"+e.path.toStdString(), native(s.folder.getChildFile(e.path)), e.actualSha256.toStdString()});
        }
        files.push_back({"Project/" + s.manifestName.toStdString(), native(snapshot), {}});
        for (const auto& [path, part] : liveSamplerPages)
        {
            const auto hash = part.getFileNameWithoutExtension();
            projectMedia::Entry entry;entry.path=path;entry.role="Sampler media";entry.playback=entry.current=true;
            entry.bytes=entry.expectedBytes=part.getSize();entry.actualSha256=entry.expectedSha256=hash;entry.status=projectMedia::Status::verified;
            audit.entries.push_back(std::move(entry));
            files.push_back({"Project/"+path.toStdString(),native(part),hash.toStdString()});
        }
        const auto index = stage.getChildFile(projectMedia::indexName);
        if (auto r = projectMedia::writeIndexCopy(audit,index,includeExports); r.failed()) return r;
        files.push_back({std::string("Project/") + projectMedia::indexName, native(index), {}});
        for (const auto& device : devices)
        {
            DynamicObject::Ptr d = new DynamicObject;
            d->setProperty("track", device.track >= 0 ? s.tracks.at(size_t(device.track)).name : "Master");
            d->setProperty("stage", device.slot == -1 ? "Instrument" : isPostSlot(device.slot) ? "Post" : "Insert");
            d->setProperty("name", device.name);
            d->setProperty("format", device.availability == DeviceAvailability::native ? "Undercut" : "VST3");
            d->setProperty("manufacturer", device.manufacturer);
            d->setProperty("classId", device.classId);
            d->setProperty("frozen", device.baked);
            d->setProperty("bypassed", device.bypassed);
            requirements.add(var(d.get()));
        }
        DynamicObject::Ptr meta = new DynamicObject;
        meta->setProperty("project", s.name);
        meta->setProperty("activeArrangement", s.manifestName);
        meta->setProperty("profile", includeExports ? "full" : "working");
        meta->setProperty("issues", gaps);
        if(!recoveredSamplerPages.isEmpty())meta->setProperty("samplerPagesRecoveredFromLiveState",recoveredSamplerPages);
        if (!recoveredTakeRecords.isEmpty()) meta->setProperty("takeRecordsRecoveredFromRejection", recoveredTakeRecords);
        meta->setProperty("devices", requirements);
        const auto info = stage.getChildFile("Transfer.json");
        if (!info.replaceWithText(JSON::toString(var(meta.get())),false,false,"\n"))
            return Result::fail("Could not write the transfer manifest.");
        files.push_back({"Undercut/Transfer.json", native(info), {}});
        undercut::pack::write(native(archive),s.manifestName.toStdString(),includeExports ? "full" : "working",
                          !gaps.isEmpty(),std::move(files),progressCallback(cancel,progress));
        return Result::ok();
    }
    catch (const std::exception& ex) { return failed(ex); }
}

juce::Result unpack(const File& archive, const File& newFolder, File& manifest,
                    const projectMedia::Cancel& cancel, const projectMedia::Progress& progress)
{
    try
    {
        // The package unpacks into a hidden sibling of newFolder: ".pending-undercut-pack-" and up to 8 hex digits.
        constexpr int unpackStagingName = 31;
        int deepest = 0;
        for (const auto& member : undercut::pack::inspect(native(archive)).members)
            deepest = jmax(deepest, String::fromUTF8(member.name.c_str()).fromFirstOccurrenceOf("/", false, false).length());
        const auto depth = jmax(unpackStagingName, newFolder.getFileName().length()) + 1 + deepest;
        if (auto problem = pathLengthProblem(newFolder.getParentDirectory(), depth); problem.isNotEmpty())
            return Result::fail(problem);
        const auto data = undercut::pack::extract(native(archive),native(newFolder),progressCallback(cancel,progress));
        manifest = newFolder.getChildFile(String::fromUTF8(data.manifest.c_str()));
        return Result::ok();
    }
    catch (const std::exception& ex) { return failed(ex); }
}

juce::Result copyProject(const Session& snapshot, const File& newFolder, File& manifest,
                         const projectMedia::Cancel& cancel, const projectMedia::Progress& progress)
{
    try
    {
        const auto cancelled = [&] { return cancel && cancel(); };
        if (newFolder == File{} || newFolder.exists() || newFolder.isSymbolicLink() ||
            !newFolder.getParentDirectory().isDirectory())
            return Result::fail("Choose a new project folder in an existing location.");
        const auto sourceRoot = fs::canonical(native(snapshot.folder));
        auto parent = fs::canonical(native(newFolder.getParentDirectory()));
        for (;;)
        {
            if (fs::equivalent(parent, sourceRoot))
                return Result::fail("Choose a folder outside the open project.");
            if (parent == parent.root_path()) break;
            parent = parent.parent_path();
        }
        if (!projectMedia::portablePath(snapshot.manifestName) || snapshot.manifestName.containsChar('/'))
            return Result::fail("The open arrangement needs a portable filename.");

        projectMedia::Audit audit;
        if (auto result = projectMedia::scan(snapshot, audit, cancel, progress); result.failed()) return result;
        const auto stage = freshChild(newFolder.getParentDirectory(), ".undercut-copy-");
        int deepest = jmax(snapshot.manifestName.length(), samplerPageDepth());
        for (const auto& entry : audit.entries) deepest = jmax(deepest, entry.path.length());
        const auto depth = jmax(stage.getFileName().length(), newFolder.getFileName().length()) + 1 + deepest;
        if (auto problem = pathLengthProblem(newFolder.getParentDirectory(), depth); problem.isNotEmpty())
            return Result::fail(problem);
        if (!fs::create_directory(native(stage))) return Result::fail("Could not prepare the project copy.");
        ScopeGuard cleanup{[&] { stage.deleteRecursively(); }};
        if (auto result = createLayout(stage); result.failed()) return result;
        int64_t done = 0;
        for (auto& entry : audit.entries)
        {
            if (cancelled()) return Result::fail("Project copy canceled.");
            if (progress) progress("Copying " + entry.path, done++, int64_t(audit.entries.size()));
            if (entry.status == projectMedia::Status::unsafe)
                return Result::fail("Cannot copy " + entry.path + ". " + entry.detail);
            if (entry.path == snapshot.manifestName || entry.status == projectMedia::Status::missing) continue;
            RecoveredTake recovered;
            if (auto result = stageLegacyTakeRecord(audit, entry, stage, recovered); result.failed()) return result;
            if (recovered.record != File{}) continue;
            File source;
            if (auto result = projectMedia::resolvePath(snapshot.folder, entry.path, source); result.failed()) return result;
            const auto target = stage.getChildFile(entry.path);
            if (auto result = target.getParentDirectory().createDirectory(); result.failed()) return result;
            if (!copyMediaFile(source, target) || target.getSize() != entry.bytes ||
                SHA256(target).toHexString() != entry.actualSha256)
                return Result::fail("Could not copy and verify " + entry.path + ".");
        }

        if (cancelled()) return Result::fail("Project copy canceled.");
        if (auto result = saveSessionSnapshot(snapshot, stage.getChildFile(snapshot.manifestName), stage); result.failed())
            return result;

        // The live instrument may have collected sample pages absent from the source revision.
        for (const auto& part : stage.getChildFile("Sources/Instruments/Meridian").findChildFiles(File::findFiles, false, "*.samplepart"))
        {
            const auto hash = part.getFileNameWithoutExtension();
            const auto path = samplerFiles::pathFor(hash);
            auto entry = std::find_if(audit.entries.begin(), audit.entries.end(), [&](const auto& e) { return e.path == path; });
            if (entry == audit.entries.end())
            {
                projectMedia::Entry collected;
                collected.path = path;
                collected.expectedSha256 = hash;
                collected.expectedBytes = part.getSize();
                audit.entries.push_back(std::move(collected));
            }
            else if (entry->status == projectMedia::Status::missing &&
                     (entry->expectedSha256.isEmpty() || entry->expectedSha256 == hash))
            {
                entry->actualSha256 = hash;
                entry->bytes = part.getSize();
            }
        }
        if (auto result = projectMedia::writeIndexCopy(audit, stage.getChildFile(projectMedia::indexName)); result.failed())
            return result;
        if (cancelled()) return Result::fail("Project copy canceled.");
        if (!publishNewFile(stage, newFolder))
            return Result::fail("Could not publish the project copy. Choose an unused folder name.");
        manifest = newFolder.getChildFile(snapshot.manifestName);
        return Result::ok();
    }
    catch (const std::exception& ex) { return failed(ex); }
}

juce::Result verify(const File& archive)
{
    try { undercut::pack::verify(native(archive)); return Result::ok(); }
    catch (const std::exception& ex) { return failed(ex); }
}
}
