#include "StemImport.h"

#include "Conductor.h"
#include "PublishFile.h"
#include "StemManifest.h"
#include "WaveExtent.h"
#include <array>
#include <cmath>
#include <juce_audio_formats/juce_audio_formats.h>
#include <optional>

namespace studio::stemImport
{
struct Print
{
    juce::String name, path;
    projectRecovery::FileState source;
    std::optional<stemManifest::AudioIdentity> identity;
};
namespace
{
using namespace juce;
using projectRecovery::FileState;

constexpr auto cancelledMessage = "Stem set import canceled.";

bool number(const var& value)
{
    return (value.isInt() || value.isInt64() || value.isDouble()) && std::isfinite(double(value));
}

double numberOrInvalid(const var& value)
{
    return number(value) ? double(value) : -1.;
}

String displayName(const var& value, const String& fallback)
{
    const auto name = value.toString().replaceCharacters("\r\n\t", "   ").trim().substring(0, 160);
    return name.isNotEmpty() ? name : fallback;
}

Result copyPrint(const FileState& source, const File& destination, const projectMedia::Cancel& cancel,
                 const std::function<void(int64)>& progress)
{
    if (!source.matchesDisk())
        return Result::fail("The stem set changed while reading " + source.file.getFileName() + ".");
    FileInputStream input(source.file);
    FileOutputStream output(destination);
    if (!input.openedOk() || !output.openedOk())
        return Result::fail("Could not collect " + source.file.getFileName() + ".");

    std::array<char, 65536> bytes;
    int64 done = 0;
    while (done < source.bytes)
    {
        if (cancel && cancel()) return Result::fail(cancelledMessage);
        const auto count = input.read(bytes.data(), int(std::min<int64>(source.bytes - done, bytes.size())));
        if (count <= 0 || !output.write(bytes.data(), size_t(count)))
            return Result::fail("Could not collect " + source.file.getFileName() + ".");
        done += count;
        if (progress) progress(done);
    }
    output.flush();
    if (output.getStatus().failed() || !source.matchesDisk())
        return Result::fail("Could not finish collecting " + source.file.getFileName() + ".");
    return Result::ok();
}
}

Prepared::~Prepared()
{
    if (staging != File{}) staging.deleteRecursively();
}

Result Prepared::publish()
{
    if (staging == File{} || !publishNewFile(staging, destination))
        return Result::fail("Could not publish the collected stem set. Import it again.");
    staging = destination;
    return Result::ok();
}

Result inspectExternal(const Array<File>& files, ExternalReview& output, const projectMedia::Cancel& cancel)
{
    if (files.size() < 2) return Result::fail("Choose at least two WAV files exported from the same start.");
    ExternalReview review;
    WavAudioFormat wav;
    for (const auto& source : files)
    {
        if (cancel && cancel()) return Result::fail(cancelledMessage);
        const auto stamp = FileState::capture(source);
        if (!source.hasFileExtension("wav") || !stamp.present() ||
            std::any_of(review.files.begin(), review.files.end(), [&](const auto& existing) {
                return existing.file == source;
            }))
            return Result::fail("Choose separate, readable WAV files for the stem set.");
        if (auto complete = waveExtent::verify(source); complete.failed()) return complete;
        std::unique_ptr<AudioFormatReader> reader(wav.createReaderFor(source.createInputStream().release(), true));
        if (!reader || !stamp.matchesDisk() || reader->numChannels < 1 || reader->numChannels > 2 ||
            !std::isfinite(reader->sampleRate) || reader->sampleRate <= 0. || reader->lengthInSamples <= 0)
            return Result::fail("Could not read a mono or stereo WAV from " + source.getFileName() + ".");
        if (review.frames && (reader->lengthInSamples != review.frames || reader->sampleRate != review.sampleRate))
            return Result::fail(source.getFileName() + " has a different sample rate or frame count. "
                                "Export the stems from the same start and end at one sample rate.");
        review.frames = reader->lengthInSamples;
        review.sampleRate = reader->sampleRate;
        review.files.push_back(stamp);
    }
    output = std::move(review);
    return Result::ok();
}

Result prepareExternal(Session session, const ExternalReview& review, int reference, const String& groupName,
                       double beat, Prepared& output, const projectMedia::Cancel& cancel,
                       const projectMedia::Progress& progress)
{
    if (review.files.size() < 2 || review.frames <= 0 || !std::isfinite(review.sampleRate) || review.sampleRate <= 0. ||
        reference < -1 || reference >= int(review.files.size()))
        return Result::fail("Review the common WAV timing before importing the stems.");
    std::vector<Print> prints;
    for (int i = 0; i < int(review.files.size()); ++i)
    {
        if (i == reference) continue;
        const auto& file = review.files[size_t(i)];
        const auto name = displayName(file.file.getFileNameWithoutExtension(), "Stem");
        const auto path = String(i + 1) + " - " + File::createLegalFileName(name).substring(0, 96).trim() + ".wav";
        prints.push_back({name, path, file});
    }
    const auto stems = int(prints.size());
    if (reference >= 0)
    {
        const auto& file = review.files[size_t(reference)];
        prints.push_back({displayName(file.file.getFileNameWithoutExtension(), "Reference mix") + " (reference)",
                          "Reference mix.wav", file});
    }
    return output.collect(std::move(session), prints, stems, nullptr, displayName(groupName, "Aligned WAV stems"),
                          true, beat, double(review.frames) / review.sampleRate, cancel, progress);
}

Result prepare(Session session, const File& manifest, double beat, Prepared& output,
               const projectMedia::Cancel& cancel, const projectMedia::Progress& progress)
{
    const auto stamp = FileState::capture(manifest);
    if (!manifest.getFileName().equalsIgnoreCase("Stems.json") || !stamp.present() || stamp.bytes > 4 * 1024 * 1024)
        return Result::fail("Choose the Stems.json track map from an exported Undercut stem set.");
    const auto document = JSON::parse(manifest);
    bool hasIdentities = false;
    if (!stemManifest::readVersion(document, hasIdentities))
        return Result::fail("The stem set has an unsupported audio checksum version.");
    const auto kind = document.getProperty("stemSet", {}).toString();
    const bool master = kind == "master-feeds";
    const auto list = document.getProperty("tracks", {});
    const auto* rows = list.getArray();
    const auto sampleRate = numberOrInvalid(document.getProperty("sampleRate", {}));
    const auto bits = numberOrInvalid(document.getProperty("bitDepth", {}));
    const auto start = numberOrInvalid(document.getProperty("rangeStartSeconds", {}));
    const auto end = numberOrInvalid(document.getProperty("rangeEndSeconds", {}));
    const auto tail = numberOrInvalid(document.getProperty("tailSeconds", {}));
    if ((!master && kind != "channels") || !rows || rows->isEmpty() || !stamp.matchesDisk() ||
        (sampleRate != 44100. && sampleRate != 48000. && sampleRate != 88200. && sampleRate != 96000.) ||
        (bits != 16. && bits != 24. && bits != 32.) || start < 0. || end <= start || tail < 0. || tail > 120. ||
        end * sampleRate >= 1.e15 || (end - start + tail) * sampleRate > 0xffffffffU)
        return Result::fail("The stem set track map has an invalid range or WAV format.");
    // Both edges round to the producer's native frame clock before the tail is added.
    const auto expectedFrames = std::llround(end * sampleRate) - std::llround(start * sampleRate) + std::llround(tail * sampleRate);
    int64 alignedFrames = 0;
    StringArray paths;
    std::vector<Print> prints;
    WavAudioFormat wav;
    const auto add = [&](const String& path, const var& label, const var& identityDocument) -> Result {
        if (paths.contains(path, true) || !path.endsWithIgnoreCase(".wav"))
            return Result::fail("The track map contains a repeated or invalid WAV path.");
        File source;
        if (auto resolved = projectMedia::resolvePath(manifest.getParentDirectory(), path, source); resolved.failed()) return resolved;
        const auto current = FileState::capture(source);
        if (!current.present()) return Result::fail("The stem set is missing " + path + ".");
        std::optional<stemManifest::AudioIdentity> identity;
        if (hasIdentities)
        {
            stemManifest::AudioIdentity original;
            if (!stemManifest::readIdentity(identityDocument, original))
                return Result::fail("The stem set is missing a valid audio checksum for " + path + ".");
            identity = std::move(original);
        }
        if (auto complete = waveExtent::verify(source); complete.failed()) return complete;
        std::unique_ptr<AudioFormatReader> reader(wav.createReaderFor(source.createInputStream().release(), true));
        if (!reader || !current.matchesDisk() || reader->numChannels != 2 || reader->sampleRate != sampleRate ||
            reader->bitsPerSample != unsigned(bits) || reader->usesFloatingPointData != (bits == 32.) ||
            reader->lengthInSamples <= 0 || std::abs(reader->lengthInSamples - expectedFrames) > 2 ||
            (alignedFrames && reader->lengthInSamples != alignedFrames))
            return Result::fail("The WAV format or frame count does not match the stem set for " + path + ".");
        if (identity && identity->bytes != current.bytes)
            return Result::fail("The stem's size does not match its audio checksum record: " + path);
        alignedFrames = reader->lengthInSamples;
        paths.add(path);
        prints.push_back({displayName(label, source.getFileNameWithoutExtension()), path, current, std::move(identity)});
        return Result::ok();
    };
    for (const auto& row : *rows)
    {
        if (cancel && cancel()) return Result::fail(cancelledMessage);
        const auto path = row.getProperty("file", {}).toString();
        if (path.containsChar('/')) return Result::fail("A stem WAV must be beside Stems.json.");
        if (auto checked = add(path, row.getProperty("name", {}), row); checked.failed()) return checked;
    }
    if (master)
    {
        if (document.getProperty("preMasterReference", {}).toString() != "Reference/Pre-master.wav")
            return Result::fail("The master-input set is missing its pre-master reference entry.");
        if (auto ref = add("Reference/Pre-master.wav", "Pre-master reference", document["referenceAudio"]); ref.failed()) return ref;
    }

    const auto project = displayName(document.getProperty("project", {}), manifest.getParentDirectory().getFileName());
    auto imported = output.collect(std::move(session), prints, rows->size(), &stamp, project + " stems", master, beat,
                                   double(alignedFrames) / sampleRate, cancel, progress);
    if (imported.wasOk()) output.masterInputs = master;
    return imported;
}

Result Prepared::collect(Session session, const std::vector<Print>& prints, int stems, const FileState* map,
                         const String& groupName, bool audible, double beat, double sourceSeconds,
                         const projectMedia::Cancel& cancel, const projectMedia::Progress& progress)
{
    if (!std::isfinite(beat) || beat < 0.) return Result::fail("Choose a valid placement position.");
    const ConductorMap clock(session);
    const auto clipEnd = clock.beatAfterSeconds(beat, sourceSeconds);
    if (!std::isfinite(clipEnd) || clipEnd <= beat || clipEnd > clock.barStart(maxProjectBars))
        return Result::fail("The stem set exceeds the supported project length at the playhead.");
    if (auto layout = createLayout(session.folder); layout.failed()) return layout;
    File audio;
    if (auto resolved = projectMedia::resolvePath(session.folder, "Sources/Audio", audio); resolved.failed()) return resolved;
    destination = audio.getNonexistentChildFile("Imported stem set", {});
    staging = audio.getChildFile(".pending-stem-import-" + Uuid().toString());
    if (auto made = staging.createDirectory(); made.failed()) return made;

    int64 totalBytes = map ? map->bytes : 0;
    for (const auto& print : prints) totalBytes += print.source.bytes;
    int64 collected = 0;
    const auto copy = [&](const FileState& file, const String& path) -> Result {
        const auto target = staging.getChildFile(path);
        if (auto made = target.getParentDirectory().createDirectory(); made.failed()) return made;
        int64 lastUpdate = -1;
        auto done = [&](int64 bytes) {
            if (progress && (lastUpdate < 0 || bytes == file.bytes || bytes - lastUpdate >= 1024 * 1024))
            {
                progress("Collecting " + path, collected + bytes, totalBytes);
                lastUpdate = bytes;
            }
        };
        if (auto copied = copyPrint(file, target, cancel, done); copied.failed()) return copied;
        collected += file.bytes;
        return Result::ok();
    };
    for (const auto& print : prints)
    {
        if (auto copied = copy(print.source, print.path); copied.failed()) return copied;
        if (!print.identity) continue;
        stemManifest::AudioIdentity staged;
        if (auto checked = stemManifest::fingerprint(staging.getChildFile(print.path), staged, cancel); checked.failed())
            return cancel && cancel() ? Result::fail(cancelledMessage) : checked;
        if (staged.bytes != print.identity->bytes || staged.checksum != print.identity->checksum)
            return Result::fail("Stem audio does not match its original checksum: " + print.path);
    }
    if (map)
        if (auto copied = copy(*map, "Stems.json"); copied.failed()) return copied;
    if (cancel && cancel()) return Result::fail(cancelledMessage);

    const auto group = int(session.tracks.size());
    session.tracks.push_back(makeTrack("group", groupName, group));
    const auto groupId = session.tracks.back().id;
    for (size_t i = 0; i < prints.size(); ++i)
    {
        const auto& print = prints[i];
        auto track = makeTrack("audio", print.name, int(session.tracks.size()));
        track.gain = 1.f;
        track.mute = !audible || i == size_t(stems);
        if (i < size_t(stems)) track.outputId = groupId;
        auto& clip = track.clips.emplace_back();
        clip.file = destination.getChildFile(print.path).getRelativePathFrom(session.folder).replaceCharacter('\\', '/');
        clip.name = print.name;
        clip.beat = beat;
        clip.length = clipEnd - beat;
        clip.timeLocked = true;
        session.tracks.push_back(std::move(track));
    }
    session.bars = jmax(session.bars, clock.barsForEnd(clipEnd));
    arrangement = std::move(session);
    firstTrack = group + 1;
    stemCount = stems;
    referenceTrack = prints.size() > size_t(stems) ? firstTrack + stems : -1;
    return Result::ok();
}
} // namespace studio::stemImport
