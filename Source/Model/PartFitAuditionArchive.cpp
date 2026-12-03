#include "PartFitAuditionArchive.h"
#include "ProjectMedia.h"
#include "PublishFile.h"
#include "../AI/Lyria.h"
#include <juce_audio_formats/juce_audio_formats.h>
#include <juce_cryptography/juce_cryptography.h>
#include <algorithm>
#include <cmath>

namespace studio::partFitAuditionArchive
{
using namespace juce;
namespace
{
constexpr auto receiptName = "Comparison.json";
constexpr std::array<const char*, 2> labels{"A", "B"};

bool number(const var& value) { return value.isInt() || value.isInt64() || value.isDouble(); }
bool integer(const var& value) { return value.isInt() || value.isInt64(); }

bool validText(const String& text)
{
    return text.isNotEmpty() && text.length() <= 240 && !text.containsAnyOf("\r\n\t");
}

bool validMetadata(const Entry& entry)
{
    const auto from = entry.seconds.getStart(), to = entry.seconds.getEnd();
    return validText(entry.destination) && validText(entry.sides[0].label) && validText(entry.sides[1].label) &&
           std::isfinite(from) && std::isfinite(to) && from >= 0. && to > from;
}

bool validGeometry(const Entry& entry)
{
    return std::isfinite(entry.rate) && entry.rate > 0. && entry.frames > 0 &&
           entry.seconds.getEnd() <= double(entry.frames) / entry.rate + 1.e-9;
}

bool validPlacedFit(const PlacedFit& fit)
{
    const auto id = [](const String& text) { return projectMedia::portablePath(text) && !text.containsChar('/'); };
    return id(fit.trackId) && id(fit.clipId) && fit.fingerprint.length() == 64 &&
           fit.fingerprint.containsOnly("0123456789abcdef");
}

bool validRecipe(const Print& print)
{
    if (print.recipe.isVoid()) return !print.placed;
    lyria::PartFitDraft source;
    return lyria::describePartFitRecipe(print.recipe, source).wasOk() && (!print.placed || validPlacedFit(*print.placed));
}

Result fingerprint(Print& print)
{
    if (print.file.getSize() <= 0 || print.file.isSymbolicLink())
        return Result::fail("A fit audition side is unavailable.");
    FileInputStream input(print.file);
    if (!input.openedOk()) return Result::fail("A fit audition side is unavailable.");
    print.bytes = input.getTotalLength();
    print.modified = print.file.getLastModificationTime();
    print.fileId = print.file.getFileIdentifier();
    print.sha256 = SHA256(input, print.bytes).toHexString();
    if (input.getPosition() != print.bytes || !print.matchesDisk())
        return Result::fail("A fit audition side changed while being read.");
    return Result::ok();
}

Result inspectAudio(Entry& entry)
{
    WavAudioFormat formatReader;
    for (const auto& print : entry.sides)
    {
        auto stream = print.file.createInputStream();
        const auto reader = std::unique_ptr<AudioFormatReader>(stream ? formatReader.createReaderFor(stream.release(), true) : nullptr);
        if (!reader || reader->numChannels != 2 || reader->bitsPerSample != 32 || !reader->usesFloatingPointData)
            return Result::fail("The fit audition needs two stereo float WAV prints.");
        if (entry.rate == 0. && entry.frames == 0)
        {
            entry.rate = reader->sampleRate;
            entry.frames = reader->lengthInSamples;
        }
        if (reader->sampleRate != entry.rate || reader->lengthInSamples != entry.frames || !validGeometry(entry))
            return Result::fail("The fit audition sides or their listening range have different timing.");
    }
    return Result::ok();
}
} // namespace

bool Print::matchesDisk() const
{
    return bytes > 0 && file.existsAsFile() && !file.isSymbolicLink() && file.getSize() == bytes &&
           file.getLastModificationTime() == modified && file.getFileIdentifier() == fileId;
}

bool isReceiptPath(const String& relative)
{
    if (!projectMedia::portablePath(relative)) return false;
    const auto parts = StringArray::fromTokens(relative, "/", "");
    return parts.size() == 4 && parts[0] == "Comparisons" && parts[1] == "Part fit auditions" &&
           parts[2].length() == 32 && parts[2].containsOnly("0123456789abcdef") && parts[3] == receiptName;
}

Result describe(const File& project, const File& receipt, Entry& saved)
{
    const auto relative = receipt.getRelativePathFrom(project).replaceCharacter('\\', '/');
    File resolved;
    if (!isReceiptPath(relative) || !projectMedia::resolvePath(project, relative, resolved).wasOk() || resolved != receipt ||
        !resolved.existsAsFile() || resolved.getSize() <= 0 || resolved.getSize() > 64 * 1024)
        return Result::fail("Choose a saved fit audition from this project.");
    const auto document = JSON::parse(resolved);
    const auto a = document["inSeconds"], b = document["outSeconds"];
    const int version = int(document["version"]);
    if (document["format"].toString() != format || !document["version"].isInt() || (version != 1 && version != 2) ||
        !number(a) || !number(b) || !(double(b) > double(a)) || !number(document["sampleRate"]) ||
        !integer(document["frames"])) return Result::fail("The saved fit audition receipt is invalid.");
    Entry entry;
    entry.receipt = receipt;
    entry.destination = document["destination"].toString();
    entry.saved = Time::fromISO8601(document["savedAt"].toString());
    entry.seconds = {double(a), double(b)};
    entry.rate = double(document["sampleRate"]);
    entry.frames = int64(document["frames"]);
    for (size_t side = 0; side < labels.size(); ++side)
    {
        const auto item = document[labels[side]];
        const String stem = labels[side];
        const auto leaf = stem + ".wav";
        auto& print = entry.sides[side];
        print.label = item["label"].toString();
        print.sha256 = item["sha256"].toString();
        print.bytes = int64(item["bytes"]);
        if (item.hasProperty("fitRecipe"))
        {
            if (version != 2 || !item["fitRecipe"].isObject()) return Result::fail("Invalid saved fit audition recipe.");
            print.recipe = item["fitRecipe"];
        }
        if (item.hasProperty("placedFit"))
        {
            const auto target = item["placedFit"];
            if (!target["trackId"].isString() || !target["clipId"].isString() || !target["fingerprint"].isString())
                return Result::fail("Invalid saved placed fit identity.");
            print.placed = PlacedFit{target["trackId"].toString(), target["clipId"].toString(), target["fingerprint"].toString()};
        }
        if (item["file"].toString() != leaf || !integer(item["bytes"]) || print.bytes <= 0 ||
            print.sha256.length() != 64 || !print.sha256.containsOnly("0123456789abcdef") ||
            projectMedia::resolvePath(project, relative.upToLastOccurrenceOf("/", true, false) + leaf, print.file).failed() ||
            !validRecipe(print))
            return Result::fail("The saved fit audition does not identify both sides.");
    }
    if (entry.saved.toMilliseconds() <= 0 || !validMetadata(entry) || !validGeometry(entry) ||
        (version == 2 && entry.sides[0].recipe.isVoid() && entry.sides[1].recipe.isVoid()))
        return Result::fail("The saved fit audition has invalid timing or labels.");
    saved = std::move(entry);
    return Result::ok();
}

Result save(const File& project, Entry input)
{
    if (!validMetadata(input)) return Result::fail("Choose a valid fit audition listening range.");
    if (!std::all_of(input.sides.begin(), input.sides.end(), validRecipe))
        return Result::fail("The fit audition recipe could not be verified.");
    if (auto result = inspectAudio(input); result.failed()) return result;
    for (auto& print : input.sides)
        if (auto result = fingerprint(print); result.failed()) return result;
    for (const auto& saved : library(project))
    {
        if (saved.destination != input.destination || saved.seconds != input.seconds ||
            !std::equal(saved.sides.begin(), saved.sides.end(), input.sides.begin(), [](const Print& a, const Print& b) {
                return a.label == b.label && a.sha256 == b.sha256 && a.bytes == b.bytes && a.placed == b.placed &&
                       a.recipe["id"] == b.recipe["id"];
            })) continue;
        Entry checked;
        if (reopen(project, saved.receipt, checked).wasOk()) return Result::ok();
    }
    File folder;
    if (auto result = projectMedia::resolvePath(project, directory, folder); result.failed()) return result;
    if (auto result = folder.createDirectory(); result.failed()) return result;
    const auto id = Uuid().toString();
    const auto destination = folder.getChildFile(id);
    const auto pending = folder.getChildFile(".pending-fit-audition-" + id);
    if (pending.exists() || pending.isSymbolicLink()) return Result::fail("Could not reserve a fit audition folder.");
    if (auto result = pending.createDirectory(); result.failed()) return result;
    ScopeGuard cleanup{[&] { if (!pending.isSymbolicLink()) pending.deleteRecursively(); }};

    DynamicObject::Ptr document = new DynamicObject;
    document->setProperty("format", format);
    document->setProperty("version", input.sides[0].recipe.isVoid() && input.sides[1].recipe.isVoid() ? 1 : 2);
    document->setProperty("destination", input.destination);
    document->setProperty("savedAt", Time::getCurrentTime().toISO8601(true));
    document->setProperty("inSeconds", input.seconds.getStart());
    document->setProperty("outSeconds", input.seconds.getEnd());
    document->setProperty("sampleRate", input.rate);
    document->setProperty("frames", input.frames);
    for (size_t side = 0; side < labels.size(); ++side)
    {
        const auto& original = input.sides[side];
        const auto name = String(labels[side]) + ".wav";
        Print copy{pending.getChildFile(name), original.label, {}};
        if (!original.file.copyFileTo(copy.file) || fingerprint(copy).failed() || copy.sha256 != original.sha256 ||
            copy.bytes != original.bytes || !original.matchesDisk())
            return Result::fail("Could not copy both fit audition sides exactly.");
        DynamicObject::Ptr info = new DynamicObject;
        info->setProperty("file", name);
        info->setProperty("label", original.label);
        info->setProperty("bytes", copy.bytes);
        info->setProperty("sha256", copy.sha256);
        if (!original.recipe.isVoid()) info->setProperty("fitRecipe", original.recipe);
        if (original.placed)
        {
            DynamicObject::Ptr target = new DynamicObject;
            target->setProperty("trackId", original.placed->trackId);
            target->setProperty("clipId", original.placed->clipId);
            target->setProperty("fingerprint", original.placed->fingerprint);
            info->setProperty("placedFit", var(target.get()));
        }
        document->setProperty(labels[side], var(info.get()));
    }
    if (!pending.getChildFile(receiptName).replaceWithText(JSON::toString(var(document.get()), false, 17)) ||
        !publishNewFile(pending, destination))
        return Result::fail("Could not save the fit audition and its receipt.");
    return Result::ok();
}

Result reopen(const File& project, const File& receipt, Entry& opened)
{
    Entry entry;
    if (auto result = describe(project, receipt, entry); result.failed()) return result;
    for (auto& print : entry.sides)
    {
        const auto expected = print.sha256;
        const auto bytes = print.bytes;
        if (auto result = fingerprint(print); result.failed()) return result;
        if (print.sha256 != expected || print.bytes != bytes) return Result::fail("A saved fit audition side has changed.");
    }
    if (auto result = inspectAudio(entry); result.failed()) return result;
    if (!entry.sides[0].matchesDisk() || !entry.sides[1].matchesDisk())
        return Result::fail("A saved fit audition side changed before playback.");
    opened = std::move(entry);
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
        if (describe(project, child.getChildFile(receiptName), entry).wasOk()) entries.push_back(std::move(entry));
    }
    std::sort(entries.begin(), entries.end(), [](const Entry& a, const Entry& b) {
        if (a.saved != b.saved) return a.saved > b.saved;
        return a.receipt.getFullPathName() < b.receipt.getFullPathName();
    });
    return entries;
}
} // namespace studio::partFitAuditionArchive
