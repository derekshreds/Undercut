#include "EffectComparisonArchive.h"
#include "DeviceComparison.h"
#include "DeviceSlots.h"
#include "ProjectMedia.h"
#include "PublishFile.h"
#include <juce_audio_formats/juce_audio_formats.h>
#include <juce_cryptography/juce_cryptography.h>
#include <cmath>

namespace studio::effectComparisonArchive
{
using namespace juce;
namespace
{
constexpr auto format = "Undercut effect settings comparison";
constexpr auto receiptName = "Comparison.json";
constexpr std::array<const char*, 2> sides{"A", "B"};
bool isDigest(const String& value)
{
    return value.length() == 64 && value.containsOnly("0123456789abcdef");
}
String stateDigest(const String& state)
{
    return SHA256(state.toRawUTF8(), state.getNumBytesAsUTF8()).toHexString();
}
bool validSpan(Range<double> span)
{
    return std::isfinite(span.getStart()) && std::isfinite(span.getEnd()) && span.getStart() >= 0. && !span.isEmpty();
}
bool validMetadata(const Entry& entry)
{
    return entry.title.isNotEmpty() && entry.title.length() <= 240 && entry.instanceId.isNotEmpty() &&
           (entry.context == "mix" || (entry.context == "track" && entry.trackId.isNotEmpty())) &&
           (entry.version == 1 || (entry.version == 2 && entry.deviceIdentifier.isNotEmpty() &&
            (entry.classId.isEmpty() || validVstClassId(entry.classId)))) &&
           validSpan(entry.beats) && validSpan(entry.seconds) && std::isfinite(entry.rate) && entry.rate > 0. &&
           std::all_of(entry.settingsSha256.begin(), entry.settingsSha256.end(), isDigest);
}
bool readSpan(const var& document, const char* start, const char* end, Range<double>& out)
{
    const auto numeric = [](const var& value) { return value.isDouble() || value.isInt() || value.isInt64(); };
    const auto a = document[start], b = document[end];
    if (!numeric(a) || !numeric(b) || !(double(b) > double(a))) return false;
    const Range<double> span{double(a), double(b)};
    if (!validSpan(span)) return false;
    out = span;
    return true;
}
Result fingerprint(const File& file, String& output)
{
    auto input = file.createInputStream();
    if (!input || !input->openedOk() || file.isSymbolicLink())
        return Result::fail("A saved comparison render is missing or unavailable.");
    const auto bytes = file.getSize();
    const auto stamp = file.getLastModificationTime();
    const auto identity = file.getFileIdentifier();
    output = SHA256(*input, bytes).toHexString();
    if (bytes <= 0 || input->getPosition() != bytes || file.getSize() != bytes ||
        file.getLastModificationTime() != stamp || file.getFileIdentifier() != identity)
        return Result::fail("A comparison render changed while being read.");
    return Result::ok();
}
Result checkAudio(const Entry& entry)
{
    WavAudioFormat formatReader;
    std::array<int64, 2> frames{};
    for (size_t side = 0; side < sides.size(); ++side)
    {
        auto stream = entry.prints[side].createInputStream();
        const auto reader = std::unique_ptr<AudioFormatReader>(stream ? formatReader.createReaderFor(stream.release(), true) : nullptr);
        if (!reader || reader->numChannels != 2 || reader->sampleRate != entry.rate || reader->lengthInSamples <= 0)
            return Result::fail("The effect comparison's stereo render format changed.");
        frames[side] = reader->lengthInSamples;
    }
    if (frames[0] != frames[1] || entry.seconds.getEnd() > double(frames[0]) / entry.rate + 1.e-9)
        return Result::fail("The saved In/Out does not match both comparison renders.");
    return Result::ok();
}
}

Result describe(const File& project, const File& receipt, Entry& result)
{
    File folder, resolved;
    if (auto status = projectMedia::resolvePath(project, directory, folder); status.failed()) return status;
    const auto relative = receipt.getRelativePathFrom(project).replaceCharacter(File::getSeparatorChar(), '/');
    if (receipt.getFileName() != receiptName || receipt.getParentDirectory().getParentDirectory() != folder ||
        receipt.getParentDirectory().getFileName().startsWithChar('.') ||
        projectMedia::resolvePath(project, relative, resolved).failed() || resolved != receipt ||
        !receipt.existsAsFile() || receipt.getSize() > 64 * 1024)
        return Result::fail("Choose a saved effect comparison from this project.");
    const auto document = JSON::parse(receipt);
    const auto version = int(document["version"]);
    if (document["format"].toString() != format || (version != 1 && version != 2))
        return Result::fail("Unsupported effect comparison receipt.");
    Entry entry;
    entry.version = version;
    entry.receipt = receipt;
    entry.title = document["title"].toString();
    entry.trackId = document["trackId"].toString();
    entry.instanceId = document["instanceId"].toString();
    entry.context = document["context"].toString();
    entry.deviceIdentifier = document["deviceIdentifier"].toString();
    entry.classId = document["classId"].toString();
    entry.saved = Time::fromISO8601(document["savedAt"].toString());
    entry.rate = double(document["sampleRate"]);
    if (!readSpan(document, "startBeat", "endBeat", entry.beats) ||
        !readSpan(document, "inSeconds", "outSeconds", entry.seconds))
        return Result::fail("Invalid effect comparison range.");
    for (size_t side = 0; side < sides.size(); ++side)
    {
        const auto item = document[sides[side]];
        const auto stem = String(sides[side]);
        const auto name = stem + ".wav";
        const auto comparisonPath = relative.upToLastOccurrenceOf("/", true, false);
        entry.settingsSha256[side] = item["settingsSha256"].toString();
        entry.printSha256[side] = item["sha256"].toString();
        if (item["file"].toString() != name || !isDigest(entry.printSha256[side]) ||
            projectMedia::resolvePath(project, comparisonPath + name, entry.prints[side]).failed())
            return Result::fail("Invalid effect comparison render or digest.");
        if (version == 2)
        {
            const auto settingsFile = stem + ".settings";
            if (item["settingsFile"].toString() != settingsFile ||
                projectMedia::resolvePath(project, comparisonPath + settingsFile, entry.settingsFiles[side]).failed())
                return Result::fail("Invalid archived effect state path.");
        }
    }
    if (!validMetadata(entry)) return Result::fail("Invalid effect comparison metadata.");
    result = std::move(entry);
    return Result::ok();
}

Result save(const File& project, Entry input, Entry& saved)
{
    if (!validMetadata(input)) return Result::fail("Choose a valid effect comparison and listening range.");
    if (input.version == 2)
        for (size_t side = 0; side < sides.size(); ++side)
            if (!deviceComparison::validState(input.settings[side]) ||
                stateDigest(input.settings[side]) != input.settingsSha256[side])
                return Result::fail("The captured effect settings are missing or have changed.");
    if (auto status = checkAudio(input); status.failed()) return status;
    File folder;
    if (auto status = projectMedia::resolvePath(project, directory, folder); status.failed()) return status;
    if (auto status = folder.createDirectory(); status.failed()) return status;
    const auto destination = folder.getChildFile("Settings-" + Uuid().toString());
    const auto pending = folder.getChildFile(".pending-effect-comparison-" + Uuid().toString());
    if (pending.exists() || pending.isSymbolicLink()) return Result::fail("Could not reserve a new effect comparison.");
    if (auto status = pending.createDirectory(); status.failed()) return status;
    const ScopeGuard clean{[&] { pending.deleteRecursively(); }};
    DynamicObject::Ptr info = new DynamicObject;
    info->setProperty("format", format);
    info->setProperty("version", input.version);
    info->setProperty("title", input.title);
    info->setProperty("trackId", input.trackId);
    info->setProperty("instanceId", input.instanceId);
    info->setProperty("context", input.context);
    if (input.version == 2)
    {
        info->setProperty("deviceIdentifier", input.deviceIdentifier);
        if (input.classId.isNotEmpty()) info->setProperty("classId", input.classId);
    }
    info->setProperty("sampleRate", input.rate);
    info->setProperty("startBeat", input.beats.getStart());
    info->setProperty("endBeat", input.beats.getEnd());
    info->setProperty("inSeconds", input.seconds.getStart());
    info->setProperty("outSeconds", input.seconds.getEnd());
    info->setProperty("savedAt", Time::getCurrentTime().toISO8601(true));
    for (size_t side = 0; side < sides.size(); ++side)
    {
        String original, written;
        if (auto status = fingerprint(input.prints[side], original); status.failed()) return status;
        const auto name = String(sides[side]) + ".wav";
        const auto render = pending.getChildFile(name);
        if (!input.prints[side].copyFileTo(render) || fingerprint(render, written).failed() || original != written)
            return Result::fail("Could not copy the effect comparison audio exactly.");
        DynamicObject::Ptr item = new DynamicObject;
        item->setProperty("file", name);
        item->setProperty("sha256", written);
        item->setProperty("settingsSha256", input.settingsSha256[side]);
        if (input.version == 2)
        {
            const auto settingsFile = String(sides[side]) + ".settings";
            const auto stateFile = pending.getChildFile(settingsFile);
            if (!stateFile.replaceWithText(input.settings[side], false, false, "\n") ||
                fingerprint(stateFile, written).failed() || written != input.settingsSha256[side])
                return Result::fail("Could not store the captured effect settings exactly.");
            item->setProperty("settingsFile", settingsFile);
        }
        info->setProperty(sides[side], var(item.get()));
    }
    if (!pending.getChildFile(receiptName).replaceWithText(JSON::toString(var(info.get()), false, 17)) ||
        !publishNewFile(pending, destination))
        return Result::fail("Could not save both comparison renders and their receipt.");
    return describe(project, destination.getChildFile(receiptName), saved);
}

Result reopen(const File& project, const File& receipt, Entry& output)
{
    Entry checked;
    if (auto status = describe(project, receipt, checked); status.failed()) return status;
    for (size_t side = 0; side < sides.size(); ++side)
    {
        String digest;
        if (auto status = fingerprint(checked.prints[side], digest); status.failed()) return status;
        if (digest != checked.printSha256[side]) return Result::fail("A saved effect comparison render has changed.");
        if (checked.version == 2)
        {
            const auto& stateFile = checked.settingsFiles[side];
            constexpr auto maxEncodedBytes = (presets::maxPresetBytes * 8 + 5) / 6 + 10;
            if (stateFile.getSize() <= 0 || std::uint64_t(stateFile.getSize()) > maxEncodedBytes ||
                fingerprint(stateFile, digest).failed() || digest != checked.settingsSha256[side])
                return Result::fail("A saved effect setting is missing or has changed.");
            checked.settings[side] = stateFile.loadFileAsString();
            if (!deviceComparison::validState(checked.settings[side]) ||
                stateDigest(checked.settings[side]) != checked.settingsSha256[side])
                return Result::fail("A saved effect setting has changed.");
        }
    }
    if (auto status = checkAudio(checked); status.failed()) return status;
    output = std::move(checked);
    return Result::ok();
}

std::vector<Entry> library(const File& project)
{
    File folder;
    std::vector<Entry> entries;
    if (projectMedia::resolvePath(project, directory, folder).failed()) return entries;
    for (const auto& child : folder.findChildFiles(File::findDirectories | File::ignoreHiddenFiles, false))
    {
        Entry entry;
        if (describe(project, child.getChildFile(receiptName), entry).wasOk())
            entries.push_back(std::move(entry));
    }
    std::sort(entries.begin(), entries.end(), [](const Entry& a, const Entry& b) {
        if (a.saved != b.saved) return a.saved > b.saved;
        return a.receipt.getFullPathName() < b.receipt.getFullPathName();
    });
    return entries;
}
}
