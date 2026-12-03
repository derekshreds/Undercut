#include "ProjectMedia.h"
#include "EffectComparisonArchive.h"
#include "PartFitAuditionArchive.h"
#include "SamplerStateFiles.h"
#include "SamplerConversion.h"
#include "DeviceSlots.h"
#include "Comp.h"
#include "Conductor.h"
#include "FreezeHistory.h"
#include "PublishFile.h"
#include "ProductionNotes.h"
#include "StemManifest.h"
#include "../AI/LyriaImageReferences.h"
#include "../AI/LyriaAlternateOrigin.h"
#include "../AI/StableAudio.h"
#include <juce_audio_formats/juce_audio_formats.h>
#include <juce_cryptography/juce_cryptography.h>
#include <algorithm>
#include <filesystem>
#include <map>
#include <set>
#if JUCE_WINDOWS
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace studio::projectMedia
{
using namespace juce;
namespace fs = std::filesystem;
namespace
{
using I64 = std::int64_t;
constexpr I64 maxMetadata = 128 * 1024 * 1024;
constexpr size_t maxFiles = 250000;
Result fail(const String& text) { return Result::fail(text); }
bool cancelled(const Cancel& fn) { return fn && fn(); }
Result stopped() { return fail("Media operation canceled."); }
String key(const String& text)
{
#if JUCE_MAC || JUCE_IOS
    return text.convertToPrecomposedUnicode().toLowerCase();
#elif JUCE_WINDOWS
    auto* input = text.toWideCharPointer();
    const auto count = FoldStringW(MAP_PRECOMPOSED, input, -1, nullptr, 0);
    if (count > 0)
    {
        std::vector<wchar_t> output(size_t(count), L'\0');
        if (FoldStringW(MAP_PRECOMPOSED, input, -1, output.data(), count) == count)
            return String(output.data()).toLowerCase();
    }
#endif
    return text.toLowerCase();
}
String firstPart(const String& path) { return path.upToFirstOccurrenceOf("/", false, false); }
String directory(const String& path) { return path.upToLastOccurrenceOf("/", true, false); }
String leaf(const String& path) { return path.fromLastOccurrenceOf("/", false, false); }
bool optionalTree(const String& path)
{
    const auto first = firstPart(path);
    return first.equalsIgnoreCase("Mixdowns") || first.equalsIgnoreCase("Stems");
}
bool workingDoc(const String& path)
{
    return !path.containsChar('/') && path.endsWithIgnoreCase(".undercut");
}
bool validHash(const String& s)
{
    return s.length() == 64 && s.containsOnly("0123456789abcdef");
}
bool linked(const File& f)
{
#if JUCE_WINDOWS
    const auto flags = GetFileAttributesW(f.getFullPathName().toWideCharPointer());
    if (flags != INVALID_FILE_ATTRIBUTES && (flags & FILE_ATTRIBUTE_REPARSE_POINT)) return true;
#endif
    return f.isSymbolicLink();
}
fs::path native(const File& f) { return fs::u8path(f.getFullPathName().toRawUTF8()); }
bool regular(const File& f)
{
    std::error_code ec;
    return !linked(f) && fs::is_regular_file(fs::symlink_status(native(f), ec));
}
bool reserved(const String& path)
{
    const auto top = firstPart(path);
    return top.equalsIgnoreCase(indexName) || top.equalsIgnoreCase("Cache") || top.startsWithChar('.') ||
           path.endsWithIgnoreCase(".undercutpack");
}
Result resolve(const File& project, const String& relative, File& result)
{
    if (!portablePath(relative) || reserved(relative) || project == File() || !project.isDirectory() || linked(project))
        return fail("Unsafe project media path: " + relative);
    File next = project;
    auto parts = StringArray::fromTokens(relative, "/", "");
    for (int i = 0; i < parts.size(); ++i)
    {
        next = next.getChildFile(parts[i]);
        if (linked(next) || (i + 1 < parts.size() && next.exists() && !next.isDirectory()))
            return fail("A linked or conflicting path component prevents access to " + relative);
    }
    result = next;
    return Result::ok();
}
class CancellableInput final : public InputStream
{
public:
    CancellableInput(const File& f, const Cancel& fn) : input(f), cancel(fn) {}
    int64 getTotalLength() override { return input.getTotalLength(); }
    int64 getPosition() override { return input.getPosition(); }
    bool setPosition(int64 p) override { return input.setPosition(p); }
    bool isExhausted() override { return interrupted || input.isExhausted(); }
    int read(void* data, int n) override
    {
        if (cancelled(cancel)) { interrupted = true; return 0; }
        return input.read(data, n);
    }
    FileInputStream input;
    const Cancel& cancel;
    bool interrupted = false;
};
Result digest(const File& f, String& sha, I64& bytes, const Cancel& cancel)
{
    if (!regular(f)) return fail("Expected an ordinary file: " + f.getFileName());
    const auto modified = f.getLastModificationTime();
    const auto id = f.getFileIdentifier();
    CancellableInput input(f, cancel);
    if (!input.input.openedOk()) return fail("Cannot read " + f.getFileName());
    bytes = input.getTotalLength();
    BufferedInputStream buffered(input, 64 * 1024);
    auto result = SHA256(buffered, bytes).toHexString();
    if (input.interrupted || cancelled(cancel)) return stopped();
    if (bytes < 0 || buffered.getPosition() != bytes || f.getSize() != bytes ||
        !regular(f) || f.getFileIdentifier() != id || f.getLastModificationTime() != modified)
        return fail("File changed or could not be read completely: " + f.getFileName());
    sha = result;
    return Result::ok();
}
String bodyDigest(const var& body)
{
    auto data = JSON::toString(body, true);
    return SHA256(data.toRawUTF8(), data.getNumBytesAsUTF8()).toHexString();
}
String roleFor(const String& p)
{
    const auto lower = p.toLowerCase();
    if (workingDoc(p)) return "Session document";
    if (productionNotes::isGuidePath(p)) return "Production guide";
    if (lyria::isTakeShortlistPath(p)) return "Take shortlist";
    if (lyria::isTakeRejectionPath(p)) return "Take rejection";
    if (lower.endsWith(".undercutversion")) return "Session version";
    if (lower.startsWith("sources/freezes/")) return "Freeze history";
    if (lower.startsWith("sources/generations/requests/")) return "Generation request";
    if (lower.startsWith("sources/generations/images/")) return "Generation image";
    if (lower.startsWith("sources/generations/conditioning/")) return "Generation audio reference";
    if (lower.startsWith("sources/generations/fitted/")) return "Fitted generated take";
    if (lower.startsWith("sources/generations/")) return "Generated take";
    if (lower.contains(".midcycle.")) return "MIDI capture journal";
    if (lower.endsWith(".capture.json")) return "Recording receipt";
    if (lower.startsWith("comparisons/")) return "Comparison";
    if (lower.startsWith("mixdowns/")) return "Mixdown";
    if (lower.startsWith("stems/")) return "Stem export";
    if (lower.startsWith("artwork/") || lower.startsWith("sources/artwork/")) return "Artwork";
    if (lower.startsWith("sources/references/")) return "Reference";
    if (lower.endsWith(".mid") || lower.endsWith(".midi")) return "MIDI source";
    if (lower.startsWith("sources/recordings/")) return "Recording";
    if (lower.startsWith("sources/")) return "Source";
    return "Project file";
}
struct Inventory
{
    std::map<String, Entry> rows;
    std::map<String, String> spelling;
    std::set<String> conflicting;
    // Historical receipts may legitimately describe different revisions at the same path.
    std::map<String, std::set<std::pair<String, I64>>> originalClaims;
    void original(const String& path, const String& use, const String& sha, I64 size, bool current = false)
    {
        auto& e = add(path, use, current);
        if (validHash(sha) && size >= 0) originalClaims[path].emplace(sha, size);
        else if (sha.isNotEmpty()) unsafe(e, "Invalid recorded source identity.");
    }
    StringArray warnings;
    Entry& add(const String& path, const String& use = {}, bool current = false, bool playback = false,
               const String& role = {})
    {
        auto [pos, fresh] = rows.try_emplace(path);
        auto& e = pos->second;
        if (fresh) { e.path = path; e.role = roleFor(path); e.optional = optionalTree(path); }
        if (use.isNotEmpty()) { e.usedBy.addIfNotAlreadyThere(use); e.optional = false; }
        e.current |= current;
        e.playback |= playback;
        if (role.isNotEmpty()) e.role = role;
        if (!portablePath(path) || reserved(path)) unsafe(e, "The project path cannot be transferred safely.");
        return e;
    }
    void spell(const String& path)
    {
        String prefix;
        for (auto part : StringArray::fromTokens(path, "/", ""))
        {
            prefix += (prefix.isEmpty() ? "" : "/") + part;
            const auto folded = key(prefix);
            auto [pos, fresh] = spelling.emplace(folded, prefix);
            if (!fresh && pos->second != prefix) conflicting.insert(folded);
        }
    }
    bool ambiguous(const String& path) const
    {
        auto p = key(path);
        for (;;)
        {
            if (conflicting.count(p)) return true;
            if (!p.containsChar('/')) return false;
            p = p.upToLastOccurrenceOf("/", false, false);
        }
    }
    static void unsafe(Entry& e, const String& reason) { e.status = Status::unsafe; e.detail = reason; }
    void pin(Entry& e, const String& hash, I64 size = -1)
    {
        if (hash.isEmpty()) return;
        if (!validHash(hash) || (e.expectedSha256.isNotEmpty() && e.expectedSha256 != hash) ||
            (e.expectedBytes >= 0 && size >= 0 && size != e.expectedBytes))
        {
            unsafe(e, "Conflicting or invalid recorded content identities.");
            return;
        }
        e.expectedSha256 = hash;
        if (size >= 0) e.expectedBytes = size;
    }
};
Result readIndex(const File& project, Inventory& inventory, Audit& audit, const Cancel& cancel)
{
    const auto index = project.getChildFile(indexName);
    if (linked(index)) return fail("The media index is a link.");
    if (!index.exists()) return Result::ok();
    if (!regular(index) || index.getSize() > maxMetadata) return fail("Cannot read the media index.");
    I64 count;
    if (auto r = digest(index, audit.indexFingerprint, count, cancel); r.failed()) return r;
    auto json = JSON::parse(index);
    const auto records = json["entries"];
    auto* list = records.getArray();
    if (json["format"].toString() != "Undercut Media Index" || !json["version"].isInt() ||
        int(json["version"]) != 1 || !list || size_t(list->size()) > maxFiles ||
        json["entriesSha256"].toString() != bodyDigest(records)) return fail("Invalid media index or checksum.");
    std::set<String> seen;
    for (auto& item : *list)
    {
        const auto name = item["path"].toString(), sha = item["sha256"].toString();
        const auto size = item["bytes"];
        if (!item["path"].isString() || !portablePath(name) || reserved(name) ||
            !seen.insert(key(name)).second || !item["sha256"].isString() ||
            (!sha.isEmpty() && !validHash(sha)) || (!size.isInt64() && !size.isInt()) ||
            int64(size) < -1 || (sha.isEmpty() && int64(size) != -1) || !item["optional"].isBool())
            return fail("Invalid or duplicate media index entry: " + name);
        // Older Working archives indexed these sidecars before notes could be edited in Studio.
        if (productionNotes::isGuidePath(name) || lyria::isTakeRejectionPath(name)) continue;
        auto& e = inventory.add(name);
        e.optional = e.optional && bool(item["optional"]);
        inventory.pin(e, sha, int64(size));
    }
    audit.indexed = true;
    return Result::ok();
}
void freezeReferences(Inventory& all, const TrackFreeze& f, const String& use, bool active)
{
    auto print = [&](const String& path, const String& sha)
    {
        if (path.isNotEmpty()) all.pin(all.add(path, use, active, active, "Frozen audio"), sha);
    };
    print(f.mainFile, f.mainSha256);
    print(f.keyFile, f.keySha256);
    for(const auto& out:f.outputs)
    {
        print(directory(f.mainFile)+freeze::outputName(out.bus,false),out.sha256);
        if(out.leadSha256.isNotEmpty())print(directory(f.mainFile)+freeze::outputName(out.bus,true),out.leadSha256);
    }
    if (f.mainLeadSha256.isNotEmpty()) print(directory(f.mainFile) + freeze::leadName(f, false), f.mainLeadSha256);
    if (f.keyLeadSha256.isNotEmpty()) print(directory(f.keyFile) + freeze::leadName(f, true), f.keyLeadSha256);
    for (auto& src : f.sources)
        if (src.file.isNotEmpty()) all.original(src.file, use + " / original", src.sha256, src.bytes, active);
}
void references(Inventory& all, const Session& session, const String& context, bool current)
{
    visitDeviceSlots(session,[&](int track,int,const PluginSlot& slot,const String&){
        if(!slot.samplerState)return;
        int remaining=slot.samplerState->bytes;
        const auto use=context+" / "+(track>=0?session.tracks[size_t(track)].name:String("Master"))+" / Meridian";
        for(const auto& hash:slot.samplerState->parts)
        {
            const auto bytes=jmin(samplerFiles::blockBytes,remaining);
            auto& entry=all.add(samplerFiles::pathFor(hash),use,current,current,"Sampler media");
            all.pin(entry,hash,bytes); remaining-=bytes;
        }
    });
    const ConductorMap clock(session);
    if (session.artwork.isNotEmpty() && session.artwork != "builtin:after-hours") all.add(session.artwork, context + " / artwork", current, false, "Artwork");
    for (const auto& track : session.tracks)
    {
        const auto channel = context + " / " + track.name;
        if (track.freeze) freezeReferences(all, *track.freeze, channel + " / freeze", current);
        for (const auto& clip : track.clips)
        {
            auto use = channel + " / " + clip.name;
            const bool leafAudio = current && track.type == "audio" && !track.freeze;
            auto audioSource = [&](const String& path, const String& note, bool playback)
            {
                all.add(path, note, current, playback);
                if (path.startsWith("Sources/Generations/Fitted/") && leaf(path) == "Fitted.wav")
                    all.add(directory(path) + "Fit.json", note + " / fit receipt", current);
            };
            if (clip.file.isNotEmpty())
                audioSource(clip.file, use, leafAudio && clip.takes.empty());
            if (clip.file.startsWith("Sources/Generations/") && portablePath(clip.id) && !clip.id.containsChar('/'))
            {
                const auto cueFit = lyria::cueWarpOriginalPath(clip.id);
                const auto singleCue = lyria::cueWarpSinglePath(clip.id);
                if (session.folder.getChildFile(singleCue).exists())
                {
                    all.add(singleCue, use + " / selected cue fit receipt", current);
                    const auto revision = lyria::cueWarpSingleRevisionPath(clip);
                    if (session.folder.getChildFile(revision).exists())
                        all.add(revision, use + " / replacement cue receipt", current);
                }
                if (session.folder.getChildFile(cueFit).exists())
                {
                    all.add(cueFit, use + " / original cue fit receipt", current);
                    const auto revision = lyria::cueWarpRevisionPath(clip);
                    if (session.folder.getChildFile(revision).exists()) all.add(revision, use + " / cue fit revision", current);
                }
            }
            std::set<String> selected;
            if (leafAudio && !clip.takes.empty())
                for (const auto& range : comp::visibleRanges(clip, clock)) selected.insert(range.takeId);
            for (const auto& take : clip.takes)
                if (take.file.isNotEmpty()) audioSource(take.file, use + " / " + take.name, selected.count(take.id) != 0);
            for (const auto& take : clip.midiComp.takes)
                if (take.file.isNotEmpty()) all.add(take.file, use + " / " + take.name, current, false, "MIDI take source");
        }
    }
}
// Only inspect regular files. Reparse points, symlink directories, sockets and devices never enter recursion.
template<class Visitor> Result walk(const File& root, const Cancel& cancel, Visitor visit)
{
    std::vector<File> todo{root};
    size_t count = 0;
    while (!todo.empty())
    {
        if (cancelled(cancel)) return stopped();
        auto dir = todo.back(); todo.pop_back();
        if (linked(dir)) return fail("A selected directory became a link.");
        std::error_code ec;
        fs::directory_iterator it(native(dir), ec), end;
        if (ec) return fail("Cannot inspect directory " + dir.getFileName());
        while (it != end)
        {
            if (cancelled(cancel)) return stopped();
            if (++count > maxFiles) return fail("File search exceeds the supported per-folder limit.");
            File f(String::fromUTF8(it->path().u8string().c_str()));
            const bool link = linked(f);
            const auto type = it->symlink_status(ec);
            if (ec) return fail("Cannot inspect " + f.getFileName());
            const bool directory = !link && fs::is_directory(type);
            if (visit(f, directory, link || (!directory && !fs::is_regular_file(type))) && directory)
                todo.push_back(f);
            it.increment(ec);
            if (ec) return fail("Could not finish scanning " + dir.getFileName());
        }
    }
    return Result::ok();
}
bool samplerReceiptPath(const String& path, const char* receipt)
{
    return path.startsWith("Sources/Sampler/") && leaf(path) == receipt &&
           StringArray::fromTokens(path, "/", "").size() == 4;
}
bool stemReceiptPath(const String& path)
{
    return leaf(path) == "Stems.json" && (path.startsWith("Stems/") || path.startsWith("Sources/Audio/"));
}
bool receiptCandidate(const String& p)
{
    const auto n = leaf(p);
    return stemReceiptPath(p) || samplerReceiptPath(p, samplerConversion::chromaticReceiptFile) ||
           samplerReceiptPath(p, samplerConversion::kitReceiptFile) ||
           lyria::isTakeShortlistPath(p) || lyria::isTakeRejectionPath(p) || (p.startsWith("Sources/Generations/") &&
            (n == "take.json" || p.startsWith("Sources/Generations/Requests/") && n.endsWith(".json") ||
             p.startsWith(String(lyria::draftsFolder) + "/") && n.endsWith(".json") ||
             p.startsWith(String(lyria::cueDraftsFolder) + "/") && n.endsWith(".json") ||
             p.startsWith(String(lyria::partFitDraftsFolder) + "/") && n.endsWith(".json") ||
             p.startsWith("Sources/Generations/Fitted/") && n == "Fit.json" ||
             p.startsWith("Sources/Generations/Cue Fits/") &&
                (n == "Fit.json" || n == "Cue.json" || n.startsWith("Revision-") ||
                 n.startsWith("Cue-Revision-")))) ||
           (p.startsWith("Sources/Freezes/") && n == "Freeze.json") ||
           (optionalTree(p) && n == "Sections.json") ||
           n.endsWith(".capture.json") || n.endsWith(".midcycle.json") ||
           (p.startsWith("Comparisons/") && n.endsWithIgnoreCase(".json"));
}
bool advancedStableReceipt(const File& project, const String& name, const String& previousHash)
{
    const String prefix = "Sources/Generations/Requests/";
    if (!name.startsWith(prefix) || !name.endsWith(".json")) return false;
    const auto id = name.substring(prefix.length(), name.length() - 5);
    lyria::Brief brief;
    lyria::Receipt receipt;
    if (stableAudio::readReceipt(project, id, brief, receipt).failed())
        return false;
    const auto revisionHash = receipt.record["receiptRevisionSHA256"].toString();
    if (!validHash(revisionHash)) return false;
    receipt.record.getDynamicObject()->removeProperty("receiptRevisionSHA256");
    const auto canonical = JSON::toString(receipt.record, true, 17);
    if (SHA256(canonical.toRawUTF8(), canonical.getNumBytesAsUTF8()).toHexString() != revisionHash) return false;
    const auto history = receipt.record["previousReceiptHashes"];
    const auto* revisions = history.getArray();
    return revisions && revisions->size() <= 512 &&
        std::any_of(revisions->begin(), revisions->end(), [&](const auto& before) {
            return before.isString() && before.toString() == previousHash;
        });
}

bool inspectReceipt(Inventory& rows, const String& name, const File& file, const File& project)
{
    if (lyria::isTakeShortlistPath(name))
    {
        bool shortlisted = false;
        if (lyria::readTakeShortlist(project, file, shortlisted).failed()) return false;
        rows.add(directory(name) + "take.json", name + " / take");
        return true;
    }
    if (lyria::isTakeRejectionPath(name))
    {
        bool rejected = false;
        if (lyria::readTakeRejection(project, file, rejected).failed()) return false;
        rows.add(directory(name) + "take.json", name + " / take");
        return true;
    }
    if (name.startsWith(String(lyria::takeComparisonFolder) + "/"))
    {
        lyria::TakeComparisonBookmark bookmark;
        if (lyria::readTakeComparison(project, file, bookmark).failed()) return false;
        for (const auto& take : bookmark.sources)
        {
            auto& record = rows.add(directory(take.relativeAudio) + "take.json", name + " / original take");
            // Earlier rejection edits could produce two legitimate take-record revisions.
            // A media index takes precedence; without one only an agreed bookmark can pin a record.
            rows.originalClaims[record.path].emplace(take.takeRecordSHA256, -1);
            rows.pin(rows.add(take.relativeAudio, name + " / original audio"), take.audioSHA256, take.bytes);
        }
        return true;
    }
    const auto doc = JSON::parse(file);
    if (stemReceiptPath(name))
    {
        bool hasIdentities = false;
        if (!stemManifest::readVersion(doc, hasIdentities)) return false;
        if (!hasIdentities) return true;
        const auto kind = doc["stemSet"].toString();
        const auto* tracks = doc["tracks"].getArray();
        if ((kind != "master-feeds" && kind != "channels") || !tracks || tracks->isEmpty()) return false;
        StringArray files;
        const auto pinAudio = [&](const String& path, const var& record) {
            stemManifest::AudioIdentity source;
            if (!portablePath(path) || !path.endsWithIgnoreCase(".wav") || files.contains(path, true) ||
                !stemManifest::readIdentity(record, source)) return false;
            files.add(path);
            // Unreferenced exports remain optional. Imported copies are required project media.
            rows.pin(rows.add(directory(name) + path, optionalTree(name) ? String{} : name), source.checksum, source.bytes);
            return true;
        };
        for (const auto& track : *tracks)
        {
            const auto path = track["file"].toString();
            if (!track["file"].isString() || path.containsAnyOf("/\\") || !pinAudio(path, track)) return false;
        }
        return kind != "master-feeds" || (doc["preMasterReference"].toString() == "Reference/Pre-master.wav" &&
            pinAudio("Reference/Pre-master.wav", doc["referenceAudio"]));
    }
    const bool kit = samplerReceiptPath(name, samplerConversion::kitReceiptFile);
    if (kit || samplerReceiptPath(name, samplerConversion::chromaticReceiptFile))
    {
        const auto integer = [](const var& value) { return value.isInt() || value.isInt64(); };
        if (doc["format"].toString() != (kit ? samplerConversion::kitReceiptFormat : samplerConversion::chromaticReceiptFormat))
            return true;
        if (!doc["version"].isInt() || int(doc["version"]) != 1) return false;
        const auto validSelection = [&](const var& row) {
            if (!row.isObject() || !validHash(row["printSHA256"].toString()) ||
                (!row["sampleRate"].isDouble() && !integer(row["sampleRate"]))) return false;
            for (const auto* field : {"channels", "printFrames", "firstFrame", "endFrame"})
                if (!integer(row[field])) return false;
            const auto channels = int64(row["channels"]), first = int64(row["firstFrame"]), end = int64(row["endFrame"]);
            const auto rate = double(row["sampleRate"]);
            return (channels == 1 || channels == 2) && first >= 0 && end > first && end <= int64(row["printFrames"]) &&
                   rate >= 8000. && rate <= 384000.;
        };
        if (kit)
        {
            const auto* pads = doc["pads"].getArray();
            if (!pads || pads->isEmpty() || pads->size() > samplerConversion::maxKitPads) return false;
            for (int i = 0; i < pads->size(); ++i)
            {
                const auto& pad = pads->getReference(i);
                if (!validSelection(pad) || !pad["name"].isString() || !integer(pad["midiNote"]) ||
                    int64(pad["midiNote"]) != samplerConversion::firstKitNote + i) return false;
            }
        }
        else
        {
            if (!validSelection(doc) || !integer(doc["rootMidi"]) || !integer(doc["fineCents"])) return false;
            const auto root = int64(doc["rootMidi"]), cents = int64(doc["fineCents"]);
            if (root < 0 || root > 127 || cents < -2400 || cents > 2400) return false;
        }
        if (doc.hasProperty("samplerState"))
        {
            if (doc.hasProperty("inlineState")) return false;
            std::shared_ptr<const SamplerStateRef> state;
            if (samplerFiles::decodeRef(doc["samplerState"], state).failed()) return false;
            int remaining = state->bytes;
            for (const auto& hash : state->parts)
            {
                const int bytes = jmin(samplerFiles::blockBytes, remaining);
                rows.pin(rows.add(samplerFiles::pathFor(hash), name + " / Meridian state", false, false, "Sampler media"),
                         hash, bytes);
                remaining -= bytes;
            }
            return true;
        }
        const auto inlineState = doc["inlineState"].toString();
        const auto checksum = doc["stateSHA256"].toString();
        MemoryBlock bytes;
        return doc["inlineState"].isString() && inlineState.length() < 90000 && validHash(checksum) &&
               bytes.fromBase64Encoding(inlineState) && bytes.getSize() > 0 && bytes.getSize() < 64 * 1024 &&
               SHA256(bytes).toHexString() == checksum;
    }
    if (optionalTree(name) && leaf(name)=="Sections.json")
    {
        // Unreferenced prints remain optional in working packages. Their receipt still
        // pins the exact bytes used for full transfers and file recovery.
        if (doc["format"].toString()!="Undercut section prints") return true;
        const auto* sections=doc["sections"].getArray();
        if (int(doc["version"])!=1 || !sections || sections->isEmpty() || sections->size()>4096) return false;
        auto pinPrint=[&](const String& path,const String& sha)
        {
            if (path.isEmpty() || path.containsAnyOf("/\\") || !portablePath(path) || !validHash(sha)) return false;
            auto& entry=rows.add(directory(name)+path);
            entry.usedBy.addIfNotAlreadyThere(name);
            rows.pin(entry,sha);
            return true;
        };
        if (!pinPrint(doc["master"].toString(),doc["masterSHA256"].toString()))return false;
        for (const auto& section:*sections)
            if (!pinPrint(section["file"].toString(),section["sha256"].toString()))return false;
        return true;
    }
    if (!doc.isObject()) return false;
    const auto format = doc["format"].toString();
    auto sibling = [&](const String& path, const String& sha = {})
    {
        if (path.isEmpty()) return;
        auto& entry = rows.add(directory(name) + path, name);
        if (path.containsAnyOf("/\\") || !portablePath(path))
            Inventory::unsafe(entry, "Receipt contains an invalid sibling filename.");
        else rows.pin(entry, sha);
    };
    const bool generationRequest = name.startsWith("Sources/Generations/Requests/");
    const bool generatedTake = name.startsWith("Sources/Generations/") && leaf(name) == "take.json";
    const bool generationDraft = name.startsWith(String(lyria::draftsFolder) + "/") && leaf(name).endsWith(".json");
    auto pinDelivery = [&](Entry& source, const var& delivery) {
        const auto checksum = delivery["sha256"], size = delivery["bytes"];
        if (!checksum.isString() || !validHash(checksum.toString()) ||
            (!size.isInt() && !size.isInt64()) || int64(size) <= 0)
            return false;
        rows.pin(source, checksum.toString(), int64(size));
        return true;
    };
    if (generationDraft)
    {
        const auto id = doc["id"].toString();
        if (format != "Undercut generation draft" || int(doc["version"]) != 1 || !doc["brief"].isObject() ||
            !portablePath(id) || id.containsChar('/') || name != String(lyria::draftsFolder) + "/" + id + ".json")
            return false;
    }
    if (generationRequest || generatedTake || generationDraft)
    {
        std::optional<lyria::AudioReference> audioReference;
        if (lyria::decodeAudioReference(doc["brief"], audioReference).failed()) return false;
        if (audioReference)
            rows.pin(rows.add(audioReference->relativePath, name + " / audio reference"),
                     audioReference->sha256, audioReference->bytes);
        std::vector<lyria::ImageReference> references;
        if (lyria::decodeImageReferences(doc["brief"], references).failed()) return false;
        for (const auto& image : references)
            rows.pin(rows.add(lyria::imageReferencePath(image), name + " / image reference"), image.sha256, image.bytes);
        std::optional<lyria::AlternateOrigin> parent;
        if (lyria::decodeAlternateOrigin(doc["brief"], parent).failed()) return false;
        if (parent)
        {
            const auto directory = lyria::alternateParentPath(*parent);
            rows.pin(rows.add(directory + "take.json", name + " / parent take"), parent->takeRecordSHA256);
            rows.pin(rows.add(directory + parent->audioName, name + " / parent cue"), parent->sha256, parent->bytes);
        }
    }
    if (generationRequest)
    {
        std::set<String> ids;
        if (auto* list = doc["takeIds"].getArray())
            for (const auto& id : *list) ids.insert(id.toString());
        if (doc["takeId"].isString()) ids.insert(doc["takeId"].toString());
        for (const auto& id : ids)
            if (portablePath(id) && !id.containsChar('/')) rows.add("Sources/Generations/" + id + "/take.json", name);
            else return false;
        if (const auto* deliveries = doc["audioDeliveries"].getArray())
            for (const auto& delivery : *deliveries)
            {
                if (!delivery.hasProperty("sha256")) continue;
                const auto id = delivery["takeId"].toString(), mime = delivery["actualMimeType"].toString();
                if (!delivery["takeId"].isString() || !ids.count(id) || (mime != "audio/wav" && mime != "audio/mpeg"))
                    return false;
                const auto audio = "Sources/Generations/" + id + (mime == "audio/wav" ? "/source.wav" : "/source.mp3");
                if (!pinDelivery(rows.add(audio, name + " / original provider delivery"), delivery)) return false;
            }
        if (auto* list = doc["recoverableSources"].getArray())
            for (const auto& item : *list)
                if (item["sourceFile"].isString()) rows.add(item["sourceFile"].toString(), name);
    }
    else if (generatedTake)
    {
        auto audio = doc["audio"].toString();
        if (audio != "source.wav" && audio != "source.mp3") return false;
        bool rejected = bool(doc["rejected"]);
        lyria::readTakeRejection(project, file.getSiblingFile(lyria::takeRejectionFilename), rejected);
        auto& source = rows.add(directory(name) + audio, name + (rejected ? " / rejected take" : " / retained take"));
        const auto delivery = doc["audioDelivery"];
        if (format == lyria::portableTakeFormat && (int(doc["version"]) != 1 || !delivery.hasProperty("sha256")))
            return false;
        if (delivery.hasProperty("sha256") && !pinDelivery(source, delivery)) return false;
        auto id = doc["requestId"].toString();
        if (id.isNotEmpty())
        {
            if (!portablePath(id) || id.containsChar('/')) return false;
            // Local and older receive() callers can assign a request ID without submitting a request.
            const auto request = "Sources/Generations/Requests/" + id + ".json";
            if (rows.rows.count(request)) rows.add(request, name);
        }
    }
    else if (name.startsWith(String(lyria::cueDraftsFolder) + "/"))
    {
        lyria::CueDraft draft;
        if (lyria::readCueDraft(project, file, draft).failed()) return false;
        rows.add(directory(draft.source) + "take.json", name + " / source take");
        rows.original(draft.source, name + " / source audio", draft.sourceSHA256, draft.sourceBytes);
        if (draft.baselineReceipt.isNotEmpty()) rows.add(draft.baselineReceipt, name + " / placed-fit baseline");
    }
    else if (name.startsWith(String(lyria::partFitDraftsFolder) + "/"))
    {
        lyria::PartFitDraft draft;
        if (lyria::readPartFitDraft(project, file, draft).failed()) return false;
        rows.add(directory(draft.source) + "take.json", name + " / source take");
        rows.original(draft.source, name + " / original audio", draft.sourceSHA256, draft.sourceBytes);
    }
    else if (name.startsWith("Sources/Generations/Fitted/") && leaf(name) == "Fit.json")
    {
        const auto recipe = doc["recipe"];
        const auto source = recipe["source"].toString();
        const auto sourceHash = recipe["sourceSHA256"].toString(), renderedHash = doc["audioSHA256"].toString();
        const auto originalBytes = int64(recipe["sourceBytes"]), renderedBytes = int64(doc["audioBytes"]);
        const auto sourceParts = StringArray::fromTokens(source, "/", "");
        if (format != "Undercut fitted generation" || int(doc["version"]) != 1 ||
            !portablePath(source) || sourceParts.size() != 4 || sourceParts[0] != "Sources" ||
            sourceParts[1] != "Generations" || (sourceParts[3] != "source.wav" && sourceParts[3] != "source.mp3") ||
            !validHash(sourceHash) || !validHash(renderedHash) || originalBytes <= 0 || renderedBytes <= 0)
            return false;
        rows.add(directory(source) + "take.json", name + " / original take");
        rows.pin(rows.add(source, name + " / original audio"), sourceHash, originalBytes);
        rows.pin(rows.add(directory(name) + "Fitted.wav", name + " / fitted audio"), renderedHash, renderedBytes);
    }
    else if (name.startsWith("Sources/Generations/Cue Fits/"))
    {
        const auto source = doc["source"].toString(), hash = doc["sourceSHA256"].toString();
        const auto clipId = doc["clipId"].toString(), request = doc["requestId"].toString();
        const auto bytes = int64(doc["sourceBytes"]), frames = int64(doc["sourceFrames"]);
        const auto rate = double(doc["sampleRate"]);
        const auto sourceParts = StringArray::fromTokens(source, "/", "");
        const auto* cues = doc["cueRanges"].getArray();
        const auto filename = leaf(name), root = lyria::cueWarpOriginalPath(clipId);
        const bool singleRevision = lyria::isSingleCueRevisionName(filename);
        const bool isRevision = singleRevision || lyria::isCueWarpRevisionName(filename);
        const bool single = filename == "Cue.json" || singleRevision;
        float authoredTrim = 0.f;
        if (format != "Undercut section cue fit" || int(doc["version"]) != (singleRevision ? 3 : isRevision ? 2 : 1) ||
            !portablePath(source) || sourceParts.size() != 4 || sourceParts[0] != "Sources" ||
            sourceParts[1] != "Generations" || (sourceParts[3] != "source.wav" && sourceParts[3] != "source.mp3") ||
            !validHash(hash) || bytes <= 0 || frames <= 0 || !(rate >= 4000. && rate <= 768000.) ||
            !portablePath(clipId) || clipId.containsChar('/') ||
            !lyria::readCueTrim(doc.getProperty("clipTrimDb", 0.), authoredTrim) ||
            (!isRevision ? name != (single ? lyria::cueWarpSinglePath(clipId) : root)
                         : directory(name) != directory(root)) ||
            !cues || (single ? cues->size() != 1 : cues->size() < 2 || cues->size() > 4096) ||
            (singleRevision && !doc["clipGain"].isObject())) return false;
        if (isRevision)
        {
            const auto parent = doc["parentReceipt"].toString();
            const bool validParent = singleRevision ? parent == "Cue.json" || lyria::isSingleCueRevisionName(parent)
                                                    : parent == "Fit.json" || lyria::isCueWarpRevisionName(parent);
            if (!validParent || parent == filename) return false;
            rows.add(singleRevision ? lyria::cueWarpSinglePath(clipId) : root, name + " / original cue fit");
            rows.add(directory(name) + parent, name + " / previous cue fit");
        }
        int64 priorFrame = -1;
        double priorBeat = -1.;
        for (const auto& cue : *cues)
        {
            const auto start = int64(cue["firstFrame"]), end = int64(cue["endFrame"]);
            const double firstBeat = cue["startBeat"], lastBeat = cue["endBeat"];
            if (!cue.isObject() || cue["sectionId"].toString().isEmpty() || start < 0 || end <= start || end > frames ||
                !(firstBeat >= 0. && lastBeat > firstBeat && lastBeat <= maxProjectQuarterNotes) ||
                (priorFrame >= 0 && (priorFrame != start || priorBeat != firstBeat))) return false;
            priorFrame = end;
            priorBeat = lastBeat;
        }
        rows.add(directory(source) + "take.json", name + " / original take");
        rows.pin(rows.add(source, name + " / original audio"), hash, bytes);
        if (request.isNotEmpty())
        {
            if (!portablePath(request) || request.containsChar('/')) return false;
            const auto receipt = "Sources/Generations/Requests/" + request + ".json";
            if (rows.rows.count(receipt)) rows.add(receipt, name + " / original request");
        }
    }
    else if (format == "Undercut track freeze")
    {
        freeze::Print print;
        if (freeze::readReceipt(project, file, print).failed()) return false;
        freezeReferences(rows, print.state, name, false);
        if (print.sessionSha256.isNotEmpty()) sibling("Source.undercutversion", print.sessionSha256);
    }
    else if (format == "Undercut MIDI cycle")
    {
        auto midi = doc["midi"].toString();
        sibling(midi, doc["midiSha256"].toString());
        if (midi.isEmpty() || midi.containsAnyOf("/\\")) return false;
        sibling(midi.upToLastOccurrenceOf(".", false, false) + ".midcycle.data", doc["journalSha256"].toString());
    }
    else if (format == "Undercut cycle recording") sibling(doc["source"].toString());
    else if (format == "Undercut clip level proposal")
    {
        sibling("Before.wav", doc["beforeSHA256"].toString());
        sibling("After.wav", doc["afterSHA256"].toString());
        if (doc["referenceSHA256"].isString()) sibling("Reference.wav", doc["referenceSHA256"].toString());
        if (auto* items = doc["sources"].getArray())
            for (const auto& source : *items)
                if (source["file"].isString())
                    rows.original(source["file"].toString(), name, source["sha256"].toString(),
                                  int64(source.getProperty("bytes", -1)));
    }
    else if (format == partFitAuditionArchive::format || partFitAuditionArchive::isReceiptPath(name))
    {
        partFitAuditionArchive::Entry comparison;
        if (partFitAuditionArchive::describe(project, file, comparison).failed()) return false;
        for (const auto& print : comparison.sides)
        {
            rows.original(print.file.getRelativePathFrom(project).replaceCharacter('\\', '/'), name, print.sha256, print.bytes);
            if (print.recipe.isVoid()) continue;
            lyria::PartFitDraft source;
            if (lyria::describePartFitRecipe(print.recipe, source).failed()) return false;
            rows.original(source.source, name + " / fit source", source.sourceSHA256, source.sourceBytes);
            auto& take = rows.add(directory(source.source) + "take.json", name + " / fit take record");
            rows.originalClaims[take.path].emplace(source.takeRecordSHA256, -1);
        }
    }
    else if (format == "Undercut effect settings comparison")
    {
        effectComparisonArchive::Entry comparison;
        if (effectComparisonArchive::describe(project, file, comparison).failed()) return false;
        for (size_t side = 0; side < comparison.prints.size(); ++side)
        {
            sibling(comparison.prints[side].getFileName(), comparison.printSha256[side]);
            if (comparison.version == 2)
                sibling(comparison.settingsFiles[side].getFileName(), comparison.settingsSha256[side]);
        }
    }
    else if (format == "Undercut MIDI take comparison" || format == "Undercut audio comp comparison" ||
             format == "Undercut section cue comparison")
    {
        if (format == "Undercut audio comp comparison")
        {
            const auto take = doc["takeFile"].toString(), context = doc["context"].toString();
            if (int(doc["version"]) != 1 || !portablePath(take) || (context != "track" && context != "mix"))
                return false;
            rows.add(take, name + " / alternate take");
            if (take.startsWith("Sources/Generations/Fitted/") && leaf(take) == "Fitted.wav")
                rows.add(directory(take) + "Fit.json", name + " / fitted source receipt");
        }
        if (format == "Undercut section cue comparison")
        {
            const auto context = doc["context"].toString(), clipId = doc["clipId"].toString();
            const auto previous = doc["previousFit"].toString();
            const auto draft = doc["draftFit"];
            const auto source = draft["source"].toString();
            const auto hash = draft["sourceSHA256"].toString();
            const auto bytes = int64(draft["sourceBytes"]);
            if (int(doc["version"]) != 1 || (context != "track" && context != "mix") ||
                !portablePath(clipId) || clipId.containsChar('/') || !portablePath(previous) ||
                directory(previous) != directory(lyria::cueWarpOriginalPath(clipId)) ||
                !previous.endsWith(".json") || !portablePath(source) || !source.startsWith("Sources/Generations/") ||
                draft["clipId"].toString() != clipId || !validHash(hash) || bytes <= 0) return false;
            rows.add(previous, name + " / saved fit at comparison");
            rows.pin(rows.add(source, name + " / original take audio"), hash, bytes);
        }
        for (auto slot : {"A", "B"})
        {
            const auto print = doc[slot];
            sibling(print["file"].toString(), print["sha256"].toString());
            sibling(print["session"].toString(), print["sessionSha256"].toString());
        }
    }
    else if (format == "Undercut blind reference trial")
    {
        // Old listening receipts contain external absolute paths. Inventory only lexical in-project sources;
        // never open an external workstation path named in an archived decision.
        if (auto* sources = doc["sources"].getArray())
            for (const auto& source : *sources)
            {
                auto p = source["file"].toString();
                if (!File::isAbsolutePath(p)) { if (portablePath(p)) rows.add(p, name); continue; }
                File f(p);
                if (f.isAChildOf(project)) rows.add(f.getRelativePathFrom(project).replaceCharacter('\\','/'), name);
            }
    }
    return true;
}
Result guardIndex(const Audit& a)
{
    const auto f = a.project.getChildFile(indexName);
    if (linked(f) || a.indexed != f.exists() ||
        (a.indexed && (!regular(f) || f.getSize() > maxMetadata ||
                       SHA256(f).toHexString() != a.indexFingerprint)))
        return fail("The project media index changed; scan the project again.");
    return Result::ok();
}
Result copyChecked(const File& src, const File& dst, const Cancel& cancel)
{
    if (!regular(src) || dst.exists() || linked(dst)) return fail("Cannot stage this file.");
    FileInputStream in(src);
    FileOutputStream out(dst);
    if (!in.openedOk() || !out.openedOk()) return fail("Cannot open the selected source or staging file.");
    std::array<char,65536> buffer{};
    while (!in.isExhausted())
    {
        if (cancelled(cancel)) return stopped();
        const auto n = in.read(buffer.data(), int(buffer.size()));
        if (n <= 0 || !out.write(buffer.data(), size_t(n))) return fail("Incomplete file copy.");
    }
    out.flush();
    return out.getStatus();
}
} // namespace

Result resolvePath(const File& project, const String& relative, File& file)
{
    return resolve(project, relative, file);
}

Result recoverLegacyTakeRecord(const File& project, const Entry& entry, LegacyTakeRecord& output)
{
    constexpr I64 maximumTakeRecordBytes = 1024 * 1024;
    output = {};
    if (entry.expectedSha256.isEmpty() || entry.expectedSha256 == entry.actualSha256 ||
        entry.bytes <= 0 || entry.bytes > maximumTakeRecordBytes || entry.expectedBytes > maximumTakeRecordBytes ||
        !entry.path.startsWith("Sources/Generations/") || !entry.path.endsWith("/take.json") ||
        StringArray::fromTokens(entry.path, "/", "").size() != 4)
        return Result::ok();

    File source;
    if (auto located = resolve(project, entry.path, source); located.failed()) return located;
    FileInputStream input(source);
    MemoryBlock current;
    if (!input.openedOk() || input.getTotalLength() != entry.bytes ||
        input.readIntoMemoryBlock(current, entry.bytes) != entry.bytes || SHA256(current).toHexString() != entry.actualSha256)
        return fail("The take record changed while checking the original: " + entry.path);
    auto metadata = JSON::parse(String::fromUTF8(static_cast<const char*>(current.getData()), int(current.getSize())));
    const auto encode = [&metadata](const char* lineEnding) {
        MemoryOutputStream text;
        text.writeText(JSON::toString(metadata, false, 17), false, false, lineEnding);
        return text.getMemoryBlock();
    };
    if (!metadata["rejected"].isBool() || encode("\n") != current) return Result::ok();

    const bool rejected = bool(metadata["rejected"]);
    for (const bool previous : { rejected, !rejected })
    {
        metadata.getDynamicObject()->setProperty("rejected", previous);
        for (const auto* lineEnding : { "\r\n", "\n" })
        {
            auto bytes = encode(lineEnding);
            if ((entry.expectedBytes < 0 || I64(bytes.getSize()) == entry.expectedBytes) &&
                SHA256(bytes).toHexString() == entry.expectedSha256)
            {
                output = {std::move(bytes), rejected, previous};
                return Result::ok();
            }
        }
    }
    return Result::ok();
}

bool portablePath(const String& relative)
{
    if (relative.isEmpty() || relative.getNumBytesAsUTF8() > 4096 || relative.startsWithChar('/') ||
        relative.endsWithChar('/') || relative.contains("//") || relative.containsAnyOf("\\:\"<>|?*"))
        return false;
    const auto parts = StringArray::fromTokens(relative, "/", "");
    for (const auto& part : parts)
    {
        if (part == "." || part == ".." || part.isEmpty() || part.endsWithChar('.') || part.endsWithChar(' ') ||
            part.getNumBytesAsUTF8() > 255) return false;
        for (auto c : part) if (c < 32 || (c >= 127 && c <= 159)) return false;
        const auto base = part.upToFirstOccurrenceOf(".", false, false).toUpperCase().trimEnd();
        if (base == "CON" || base == "PRN" || base == "AUX" || base == "NUL" ||
            base == "CONIN$" || base == "CONOUT$" ||
            (base.length() == 4 && (base.startsWith("COM") || base.startsWith("LPT")) &&
             String::fromUTF8("0123456789¹²³").containsChar(base[3]))) return false;
    }
    return true;
}
String statusName(Status status)
{
    switch (status)
    {
        case Status::verified: return "Verified";
        case Status::unindexed: return "Unindexed";
        case Status::missing: return "Missing";
        case Status::changed: return "Changed";
        case Status::unsafe: return "Unsafe";
    }
    return {};
}
Result scan(const Session& session, Audit& result, const Cancel& cancel, const Progress& progress)
{
    const auto project = session.folder;
    if (!project.isDirectory() || linked(project)) return fail("Select an ordinary project directory.");
    Audit next;
    next.project = project;
    next.manifestName = session.manifestName;
    Inventory inv;
    if (auto r = readIndex(project, inv, next, cancel); r.failed()) return r;
    references(inv, session, session.manifestName, true);
    inv.add(session.manifestName, "Open arrangement", true);
    if (auto r = walk(project, cancel, [&](const File& f, bool dir, bool unsafe)
    {
        const auto p = f.getRelativePathFrom(project).replaceCharacter(File::getSeparatorChar(), '/');
        if (reserved(p) || f.getFileName().startsWithChar('.')) return false;
        inv.spell(p);
        if (unsafe || !portablePath(p))
            { Inventory::unsafe(inv.add(p), "Linked, special or non-portable filesystem entry."); return false; }
        if (!dir) inv.add(p);
        return true;
    }); r.failed()) return r;

    // Resolve references in snapshots and receipts even when their source file has disappeared.
    std::vector<String> documents;
    for (const auto& [name,e] : inv.rows)
        if (workingDoc(name) || name.endsWithIgnoreCase(".undercutversion") || receiptCandidate(name))
            documents.push_back(name);
    for (const auto& name : documents)
    {
        if (cancelled(cancel)) return stopped();
        auto& e = inv.rows.at(name);
        File f;
        if (e.status == Status::unsafe || inv.ambiguous(name) || resolve(project,name,f).failed() || !regular(f)) continue;
        if (f.getSize() > maxMetadata) { Inventory::unsafe(e,"Metadata exceeds the supported size."); continue; }
        if (auto r = digest(f,e.actualSha256,e.bytes,cancel); r.failed()) return r;
        if (e.expectedSha256.isNotEmpty() && e.expectedSha256 != e.actualSha256)
        {
            if (advancedStableReceipt(project, name, e.expectedSha256))
            {
                // Transfers still verify the exact bytes of the new receipt.
                e.expectedSha256 = e.actualSha256;
                e.expectedBytes = e.bytes;
            }
            else
            {
                LegacyTakeRecord recovery;
                if (auto r = recoverLegacyTakeRecord(project, e, recovery); r.failed()) return r;
                if (recovery.bytes.isEmpty()) continue;
                // The inline label does not change this receipt's media references. Leave the original
                // digest pinned so only a separate, verified output can restore the expected bytes.
            }
        }
        if (workingDoc(name) || name.endsWithIgnoreCase(".undercutversion"))
        {
            Session older;
            if (auto r = loadSession(f,older,false); r.wasOk())
            {
                older.folder = project;
                references(inv,older,name,false);
            }
            else Inventory::unsafe(e,"Unreadable session document: " + r.getErrorMessage());
        }
        else if (!inspectReceipt(inv,name,f,project)) Inventory::unsafe(e,"Unreadable project receipt.");
    }
    for (const auto& [path, claims] : inv.originalClaims)
    {
        auto& entry = inv.rows.at(path);
        if (entry.expectedSha256.isNotEmpty()) continue;
        if (claims.size() == 1) inv.pin(entry, claims.begin()->first, claims.begin()->second);
        else inv.warnings.add("Several historical source identities are recorded for " + path);
    }
    if (inv.rows.size() > maxFiles) return fail("The project exceeds the supported media entry limit.");
    for (const auto& [name,e] : inv.rows) inv.spell(name);
    for (auto& [name,e] : inv.rows)
    {
        if (cancelled(cancel)) return stopped();
        if (progress) progress(name,I64(next.entries.size()),I64(inv.rows.size()));
        if (inv.ambiguous(name)) Inventory::unsafe(e,"Conflicting case or Unicode spelling on another filesystem.");
        File file;
        if (auto r = resolve(project,name,file); r.failed()) Inventory::unsafe(e,r.getErrorMessage());
        if (e.status != Status::unsafe)
        {
            if (!file.exists()) { e.status = Status::missing; e.detail = "File is absent from the project."; }
            else if (!regular(file)) Inventory::unsafe(e,"Expected an ordinary project file.");
            else
            {
                if (e.actualSha256.isEmpty())
                {
                    if (auto r = digest(file,e.actualSha256,e.bytes,cancel); r.failed())
                    {
                        if (cancelled(cancel)) return stopped();
                        Inventory::unsafe(e,r.getErrorMessage());
                    }
                }
                if (e.status != Status::unsafe)
                {
                    if (e.expectedSha256.isNotEmpty())
                    {
                        e.status = (e.expectedSha256 == e.actualSha256 && (e.expectedBytes < 0 || e.bytes == e.expectedBytes))
                                     ? Status::verified : Status::changed;
                        if (e.status == Status::verified) e.expectedBytes = e.bytes;
                        else e.detail = "Present bytes differ from the recorded original.";
                    }
                    else if (workingDoc(name))
                    {
                        e.status = Status::verified;
                        e.detail = "Editable session document. Transfers verify this saved revision.";
                    }
                    else if (productionNotes::isGuidePath(name))
                    {
                        e.status = Status::verified;
                        e.detail = "Editable production guide. Transfers verify this saved revision.";
                    }
                    else if (lyria::isTakeShortlistPath(name))
                    {
                        e.status = Status::verified;
                        e.detail = "Editable take shortlist mark.";
                    }
                    else if (lyria::isTakeRejectionPath(name))
                    {
                        e.status = Status::verified;
                        e.detail = "Editable take rejection mark.";
                    }
                    else { e.status = Status::unindexed; e.detail = "Present file has no earlier content identity."; }
                }
            }
        }
        next.entries.push_back(std::move(e));
    }
    if (auto r = guardIndex(next); r.failed()) return r;
    if (cancelled(cancel)) return stopped();
    if (progress) progress({},I64(next.entries.size()),I64(next.entries.size()));
    next.warnings = std::move(inv.warnings);
    result = std::move(next);
    return Result::ok();
}
var encodeIndex(const Audit& audit, bool includeOptional)
{
    Array<var> records;
    for (const auto& e : audit.entries)
    {
        if (e.status == Status::unsafe || workingDoc(e.path) || productionNotes::isGuidePath(e.path) ||
            lyria::isTakeShortlistPath(e.path) || lyria::isTakeRejectionPath(e.path) ||
            (!includeOptional && e.optional)) continue;
        DynamicObject::Ptr item = new DynamicObject;
        item->setProperty("path",e.path);
        auto sha = e.expectedSha256.isNotEmpty() ? e.expectedSha256 : e.actualSha256;
        auto size = e.expectedSha256.isNotEmpty() ? e.expectedBytes : e.bytes;
        item->setProperty("sha256",sha);
        item->setProperty("bytes",int64(sha.isEmpty() ? -1 : size));
        item->setProperty("optional",e.optional);
        records.add(var(item.get()));
    }
    DynamicObject::Ptr envelope = new DynamicObject;
    envelope->setProperty("format","Undercut Media Index");
    envelope->setProperty("version",1);
    envelope->setProperty("entries",records);
    envelope->setProperty("entriesSha256",bodyDigest(records));
    return var(envelope.get());
}
Result writeIndexCopy(const Audit& audit, const File& destination, bool includeOptional)
{
    if (destination.exists() || linked(destination)) return fail("Choose a new index-copy filename.");
    for (const auto& e : audit.entries) if (e.status == Status::unsafe && (includeOptional || !e.optional))
        return fail("Resolve the unsafe media entry before writing an index: " + e.path);
    StagingFile temp(destination);
    if (!temp.getFile().replaceWithText(JSON::toString(encodeIndex(audit,includeOptional)),false,false,"\n") ||
        !publishNewFile(temp.getFile(),destination)) return fail("Could not publish the index copy.");
    return Result::ok();
}
Result writeIndex(const Session& s, const Audit& audit, const Cancel& cancel, const Progress& progress)
{
    if (s.folder != audit.project || s.manifestName != audit.manifestName) return fail("This audit belongs to another project.");
    Audit fresh;
    if (auto r = scan(s,fresh,cancel,progress); r.failed()) return r;
    if (fresh.indexFingerprint != audit.indexFingerprint || fresh.entries.size() != audit.entries.size())
        return fail("The project changed after scanning. Review it again before indexing.");
    for (size_t i=0;i<fresh.entries.size();++i)
    {
        const auto& e = fresh.entries[i];
        const auto& prior = audit.entries[i];
        if (e.status == Status::unsafe || e.path != prior.path || e.actualSha256 != prior.actualSha256 ||
            e.expectedSha256 != prior.expectedSha256 || e.status != prior.status || e.optional != prior.optional)
            return fail("Resolve or review the changed media entry: " + e.path);
    }
    const File target = s.folder.getChildFile(indexName);
    InterProcessLock lock("Undercut-media-" + String::toHexString(s.folder.getFullPathName().hashCode64()));
    if (!lock.enter(300)) return fail("Another process is updating the media index.");
    ScopeGuard unlock{[&] { lock.exit(); }};
    if (auto r = guardIndex(audit); r.failed()) return r;
    StagingFile temp(target);
    if (!temp.getFile().replaceWithText(JSON::toString(encodeIndex(fresh)),false,false,"\n"))
        return fail("Could not stage the media index.");
    if (cancelled(cancel)) return stopped();
    const bool ok = fresh.indexed ? temp.overwriteTargetFileWithTemporary() : publishNewFile(temp.getFile(),target);
    return ok ? Result::ok() : fail("Could not commit the media index.");
}
Result search(const Audit& audit, const std::vector<File>& roots, std::vector<Match>& result,
              const Cancel& cancel, const Progress& progress)
{
    std::map<String,std::vector<const Entry*>> names, hashes;
    std::set<I64> sizes;
    bool unknownSize = false;
    for (const auto& e : audit.entries)
    {
        if (e.status != Status::missing && e.status != Status::changed) continue;
        if (!portablePath(e.path) || reserved(e.path)) continue;
        names[key(leaf(e.path))].push_back(&e);
        if (e.expectedSha256.isNotEmpty())
        {
            hashes[e.expectedSha256].push_back(&e);
            if (e.expectedBytes < 0) unknownSize = true; else sizes.insert(e.expectedBytes);
        }
    }
    std::vector<Match> found;
    std::set<String> visited;
    I64 count = 0;
    auto examine = [&](const File& f) -> Result
    {
        if (!regular(f) || !visited.insert(f.getFullPathName()).second) return Result::ok();
        if (cancelled(cancel)) return stopped();
        if (progress) progress(f.getFileName(),count++,-1);
        const auto sameName = names.find(key(f.getFileName()));
        if (sameName == names.end() && !unknownSize && !sizes.count(f.getSize())) return Result::ok();
        String sha;
        I64 bytes;
        if (auto r = digest(f,sha,bytes,cancel); r.failed()) return r;
        std::set<String> exact;
        if (auto it = hashes.find(sha); it != hashes.end()) for (auto* e : it->second)
        {
            if (e->expectedBytes >= 0 && bytes != e->expectedBytes) continue;
            exact.insert(e->path);
            found.push_back({e->path,f,sha,bytes,true});
        }
        if (sameName != names.end()) for (auto* e : sameName->second)
            if (!exact.count(e->path)) found.push_back({e->path,f,sha,bytes,false});
        return Result::ok();
    };
    for (const auto& root : roots)
    {
        if (cancelled(cancel)) return stopped();
        if (linked(root) || !root.exists()) return fail("Choose an existing regular search root.");
        if (root.isDirectory())
        {
            auto inspection = Result::ok();
            if (auto r = walk(root,[&]{ return cancelled(cancel) || inspection.failed(); },
                [&](const File& f,bool dir,bool unsafe)
                {
                    if (unsafe || f.getFileName().startsWithChar('.')) return false;
                    if (!dir && inspection.wasOk()) inspection = examine(f);
                    return inspection.wasOk();
                }); r.failed()) return inspection.failed() ? inspection : r;
            if (inspection.failed()) return inspection;
        }
        else if (auto r = examine(root); r.failed()) return r;
    }
    std::sort(found.begin(),found.end(),[](const Match& a,const Match& b)
    {
        if (a.path != b.path) return a.path < b.path;
        if (a.exact != b.exact) return a.exact;
        return a.file.getFullPathName() < b.file.getFullPathName();
    });
    if (cancelled(cancel)) return stopped();
    result = std::move(found);
    return Result::ok();
}
Result restoreExact(const Audit& audit, const std::vector<Match>& chosen, StringArray& restored,
                    const Cancel& cancel, const Progress& progress)
{
    restored.clear();
    if (auto r = guardIndex(audit); r.failed()) return r;
    std::map<String,const Entry*> entries;
    for (const auto& e : audit.entries) entries[e.path] = &e;
    std::set<String> done;
    for (const auto& m : chosen)
    {
        if (cancelled(cancel)) return stopped();
        if (done.count(m.path)) continue;
        auto it = entries.find(m.path);
        if (it == entries.end() || it->second->status != Status::missing || !m.exact ||
            it->second->expectedSha256 != m.sha256 || !validHash(m.sha256))
            return fail("Only an exact recorded identity can restore a missing original.");
        File target;
        if (auto r = resolve(audit.project,m.path,target); r.failed()) return r;
        if (target.exists() || linked(target)) return fail("The original path is occupied: " + m.path);
        if (progress) progress(m.path,I64(done.size()),I64(chosen.size()));
        if (auto r = target.getParentDirectory().createDirectory(); r.failed()) return r;
        if (auto r = resolve(audit.project,m.path,target); r.failed()) return r;
        StagingFile stage(target);
        if (auto r = copyChecked(m.file,stage.getFile(),cancel); r.failed()) return r;
        I64 size; String sha;
        if (auto r = digest(stage.getFile(),sha,size,cancel); r.failed()) return r;
        if (sha != it->second->expectedSha256 || size != m.bytes ||
            (it->second->expectedBytes >= 0 && size != it->second->expectedBytes))
            return fail("The candidate differs from the recorded original: " + m.path);
        if (auto r = guardIndex(audit); r.failed()) return r;
        if (auto r = resolve(audit.project,m.path,target); r.failed()) return r;
        if (cancelled(cancel)) return stopped();
        if (!publishNewFile(stage.getFile(),target)) return fail("Could not restore into the vacant path: " + m.path);
        restored.add(m.path);
        done.insert(m.path);
    }
    return Result::ok();
}
namespace
{
bool mediaTypeOK(const File& staged, const String& oldName)
{
    const auto type = oldName.fromLastOccurrenceOf(".",false,false).toLowerCase();
    if (type == "mid" || type == "midi")
    {
        FileInputStream in(staged);
        MidiFile midi;
        return in.openedOk() && midi.readFrom(in) && midi.getNumTracks() > 0;
    }
    if (StringArray{"wav","wave","aif","aiff","aifc","caf","flac","ogg","mp3","m4a","bwf"}.contains(type))
    {
        AudioFormatManager formats;
        formats.registerBasicFormats();
        auto input = staged.createInputStream();
        std::unique_ptr<AudioFormatReader> reader(input ? formats.createReaderFor(std::move(input)) : nullptr);
        return reader && reader->numChannels && reader->sampleRate > 0 && reader->lengthInSamples > 0;
    }
    if (StringArray{"png","jpg","jpeg","gif"}.contains(type)) return ImageFileFormat::loadFrom(staged).isValid();
    return true;
}
}
Result recoverLegacy(const Session& source, const Entry& row, const File& candidate, Session& newVersion,
                     const Cancel& cancel, const Progress& progress)
{
    if (row.status != Status::missing || row.expectedSha256.isNotEmpty() || !row.current)
        return fail("Choose a missing current reference without a recorded original identity.");
    Audit now;
    if (auto r = scan(source,now,cancel,progress); r.failed()) return r;
    const auto match = std::find_if(now.entries.begin(),now.entries.end(),[&](const auto& e){return e.path == row.path;});
    if (match == now.entries.end() || match->status != Status::missing || match->expectedSha256.isNotEmpty() ||
        !match->current || !regular(candidate) || candidate.getSize() <= 0)
        return fail("The unresolved media reference or selected candidate has changed.");
    const auto id = Uuid().toString();
    const auto filename = File::createLegalFileName(candidate.getFileName());
    const auto relative = "Sources/Recovered/" + id + "/" + filename;
    File target;
    if (filename.isEmpty() || !portablePath(relative)) return fail("Choose a candidate with a portable filename.");
    if (auto r = resolve(source.folder,relative,target); r.failed()) return r;
    auto edited = source;
    bool replaced = false;
    auto remap = [&](String& p) { if (p == row.path) { p = relative; replaced = true; } };
    remap(edited.artwork);
    for (auto& track : edited.tracks)
        for (auto& clip : track.clips)
        {
            remap(clip.file);
            for (auto& take : clip.takes) remap(take.file);
            for (auto& take : clip.midiComp.takes) remap(take.file);
        }
    if (!replaced) return fail("This historical record has no editable reference in the current arrangement.");
    edited.manifestName = "Recovered " + id + ".undercut";
    const auto manifest = source.folder.getChildFile(edited.manifestName);
    if (auto r = target.getParentDirectory().createDirectory(); r.failed()) return r;
    if (auto r = resolve(source.folder,relative,target); r.failed()) return r;
    StagingFile staged(target);
    if (auto r = copyChecked(candidate,staged.getFile(),cancel); r.failed()) return r;
    I64 copiedSize, originalSize;
    String copiedHash, originalHash;
    if (auto r = digest(staged.getFile(),copiedHash,copiedSize,cancel); r.failed()) return r;
    if (auto r = digest(candidate,originalHash,originalSize,cancel); r.failed()) return r;
    if (copiedHash != originalHash || copiedSize != originalSize || !mediaTypeOK(staged.getFile(),row.path))
        return fail("The selected file changed or cannot be decoded for this reference.");
    StagingFile stagedManifest(manifest);
    if (auto r = saveSessionSnapshot(edited,stagedManifest.getFile()); r.failed()) return r;
    File vacant;
    if (auto r = guardIndex(now); r.failed()) return r;
    if (auto r = resolve(source.folder,row.path,vacant); r.failed()) return r;
    if (vacant.exists() || linked(vacant)) return fail("The original path is occupied.");
    if (auto r = resolve(source.folder,relative,target); r.failed()) return r;
    if (cancelled(cancel)) return stopped();
    if (!publishNewFile(staged.getFile(),target)) return fail("Could not publish a new collected source.");
    if (!publishNewFile(stagedManifest.getFile(),manifest))
        return fail("Collected the source at " + relative + " but could not publish the recovered session.");
    newVersion = std::move(edited);
    return Result::ok();
}
} // namespace studio::projectMedia
