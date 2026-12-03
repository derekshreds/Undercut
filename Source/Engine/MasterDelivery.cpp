#include "MasterDelivery.h"
#include "DeliveryTruePeak.h"
#include "Render.h"
#include "../Model/PublishFile.h"
#include "../Transfer/Package.h"
#include "../../Plugins/Beacon.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <juce_cryptography/juce_cryptography.h>

namespace studio::masterDelivery
{
using namespace juce;
namespace
{
constexpr int blockSize = 4096;
constexpr double peakReserveDb = .02;

Result validate(const Settings& settings)
{
    if (!std::isfinite(settings.targetLufs) || settings.targetLufs < -70. || settings.targetLufs > 0.)
        return Result::fail("Choose a target from -70 to 0 LUFS.");
    if (!std::isfinite(settings.ceilingDbtp) || settings.ceilingDbtp < -24. || settings.ceilingDbtp > 0.)
        return Result::fail("Choose a ceiling from -24 to 0 dBTP.");
    if (settings.bits != 16 && settings.bits != 24 && settings.bits != 32)
        return Result::fail("Choose 16-bit PCM, 24-bit PCM or 32-bit float delivery.");
    if (!std::isfinite(settings.maxPeakReductionDb) || settings.maxPeakReductionDb < 0. ||
        settings.maxPeakReductionDb > 6.)
        return Result::fail("Choose a maximum peak reduction from 0 to 6 dB.");
    return Result::ok();
}

bool readDecimal(const String& input, double& value)
{
    auto text = input.trim();
    if (text.startsWithChar('-') || text.startsWithChar('+'))
        text = text.substring(1);
    if (!text.containsAnyOf("0123456789") || !text.containsOnly("0123456789.") ||
        text.indexOfChar('.') != text.lastIndexOfChar('.'))
        return false;
    value = input.trim().getDoubleValue();
    return std::isfinite(value);
}

double linear(double db) { return std::pow(10., db / 20.); }
float peak(const RenderReport& report) { return std::max(report.truePeakDbTP[0], report.truePeakDbTP[1]); }

std::unique_ptr<AudioFormatReader> openReader(const File& file)
{
    auto stream = file.createInputStream();
    return stream ? std::unique_ptr<AudioFormatReader>(WavAudioFormat().createReaderFor(stream.release(), true))
                  : nullptr;
}

double uniform(std::uint32_t& seed)
{
    seed ^= seed << 13;
    seed ^= seed >> 17;
    seed ^= seed << 5;
    return double(seed) / 4294967296.;
}

// Read fresh blocks for each pass. Scaling in double also covers very quiet float masters
// whose peak-safe gain would not fit in float even though every scaled sample does.
template<typename Consume>
Result scaled(AudioFormatReader& reader, double gain, const AnalysisCancel& cancel, Consume consume)
{
    AudioBuffer<float> audio(2, blockSize);
    for (int64 first = 0; first < reader.lengthInSamples;)
    {
        if (cancel && cancel()) return Result::fail("Master delivery canceled.");
        const int count = int(std::min<int64>(reader.lengthInSamples - first, blockSize));
        if (!reader.read(audio.getArrayOfWritePointers(), 2, first, count))
            return Result::fail("Could not read the float master.");
        for (int channel = 0; channel < 2; ++channel)
        {
            auto* samples = audio.getWritePointer(channel);
            for (int i = 0; i < count; ++i)
                samples[i] = float(samples[i] * gain);
        }
        if (!consume(audio, count)) return Result::fail("Could not write the delivery WAV.");
        first += count;
    }
    return Result::ok();
}

Result verifyTruePeak(AudioFormatReader& reader, const AnalysisCancel& cancel, float& dbtp)
{
    DeliveryTruePeak verifier;
    auto scanned = scaled(reader, 1., cancel, [&](const auto& audio, int count) {
        verifier.push(audio.getReadPointer(0), audio.getReadPointer(1), count);
        return true;
    });
    if (scanned.failed()) return scanned;
    const float measured = verifier.finish();
    if (!std::isfinite(measured)) return Result::fail("Could not verify the true peak of this WAV.");
    dbtp = measured > 0.f ? 20.f*std::log10(measured) : LoudnessMeter::unavailable;
    return Result::ok();
}
}

Result readSettings(const String& target, const String& ceiling, int bits, bool dither, Settings& out,
                    const String& maxPeakReduction)
{
    Settings settings;
    if (!readDecimal(target, settings.targetLufs) || !readDecimal(ceiling, settings.ceilingDbtp))
        return Result::fail("Enter numeric LUFS and dBTP values.");
    if (!readDecimal(maxPeakReduction, settings.maxPeakReductionDb))
        return Result::fail("Enter a numeric maximum peak reduction.");
    settings.bits = bits;
    settings.dither = dither && bits != 32;
    if (auto result = validate(settings); result.failed()) return result;
    out = settings;
    return Result::ok();
}

String Receipt::summary() const
{
    auto db = [](double value) { return String(value, 2); };
    String summary = "Target " + db(settings.targetLufs) + " LUFS   /   Ceiling " + db(settings.ceilingDbtp) + " dBTP\n";
    if (std::isfinite(inputLufs))
        summary += "Input " + db(inputLufs) + " LUFS   /   " + db(inputDbtp) + " dBTP\n";
    else
        summary += "Input below the integrated loudness gate   /   " + db(inputDbtp) + " dBTP\n";
    summary += "Applied gain " + db(gainDb) + " dB   /   " + (settings.dither ? "TPDF dither" : "Dither off") + "\n";
    if (settings.maxPeakReductionDb > 0.)
        summary += "Beacon peak reduction " + db(peakReductionDb) + " dB   /   Limit " +
                   db(settings.maxPeakReductionDb) + " dB\n";
    summary += "Delivered " + db(output.loudness.integrated) + " LUFS   /   " + db(verifiedOutputDbtp) +
               " dBTP (delivery check)";
    if (peakConstrained)
        summary += settings.maxPeakReductionDb > 0.
            ? "\nThe true-peak ceiling and peak reduction limit constrain the delivered loudness."
            : "\nTrue-peak headroom limits the gain. The master retains its dynamics.";
    else if (std::abs(output.loudness.integrated - settings.targetLufs) > .1)
        summary += "\nThe measured loudness differs from the requested target.";
    return summary;
}

namespace
{
struct Prepared
{
    std::unique_ptr<AudioFormatReader> reader;
    std::unique_ptr<LoudnessMeter> meter = std::make_unique<LoudnessMeter>();
    RenderReport original;
    float inputPeak = LoudnessMeter::unavailable;
    double referenceDb = 0.;
};

Result prepare(const File &source, double highestCeiling, Prepared &p, const AnalysisCancel &cancel)
{
    p.reader = openReader(source);
    if (!p.reader || p.reader->numChannels != 2 || p.reader->bitsPerSample != 32 || !p.reader->usesFloatingPointData)
        return Result::fail("Master delivery requires a stereo 32-bit float WAV render.");
    auto &reader = *p.reader;
    if (auto result = analysisDetail::measure(source, reader, reader.lengthInSamples, false, *p.meter,
                                              p.original, cancel, {}); result.failed())
        return result;
    float precise;
    if (auto result = verifyTruePeak(reader, cancel, precise); result.failed()) return result;
    p.inputPeak = std::max(precise, peak(p.original));
    if (!std::isfinite(p.inputPeak)) return Result::fail("The master is silent.");
    p.referenceDb = std::max(0., highestCeiling - p.inputPeak - peakReserveDb);
    if (p.referenceDb > 0.)
    {
        p.meter->prepare(reader.sampleRate);
        return scaled(reader, linear(p.referenceDb), cancel, [&](const auto& audio, int count) {
            p.meter->push(audio.getReadPointer(0), audio.getReadPointer(1), count);
            return true;
        });
    }
    return Result::ok();
}

bool sourceCurrent(const File &source, const Prepared &p)
{
    return source.getSize() == p.original.fileBytes &&
           source.getLastModificationTime().toMilliseconds() == p.original.modifiedMillis;
}

struct GainChoice
{
    double gainDb = 0.;
    float maximumLufs = LoudnessMeter::unavailable;
    bool constrained = true;
};

GainChoice chooseGain(const Prepared &p, const Settings &settings)
{
    const double limitDb = settings.ceilingDbtp - p.inputPeak - peakReserveDb;
    const auto measureAt = [&](double db) { return p.meter->integratedAtGain(float(linear(db - p.referenceDb))); };
    const auto maximumLufs = measureAt(limitDb);
    const bool constrained = maximumLufs < settings.targetLufs - .01;
    double gainDb = limitDb;
    if (!constrained)
    {
        double low = limitDb - 90., high = limitDb;
        auto error = std::abs(maximumLufs - settings.targetLufs);
        for (int i = 0; i < 24 && error > .001; ++i)
        {
            const auto candidate = (low + high) * .5;
            const auto loudness = measureAt(candidate);
            const auto difference = std::abs(loudness - settings.targetLufs);
            if (difference < error)
            {
                gainDb = candidate;
                error = difference;
            }
            if (loudness < settings.targetLufs) low = candidate;
            else high = candidate;
        }
    }
    return {gainDb, maximumLufs, constrained};
}

Result limitPeaks(AudioFormatReader &reader, const File &destination, double driveDb, double ceilingDbtp,
                  float &maximumReduction, const AnalysisCancel &cancel)
{
    auto beacon = devices::makeBeacon();
    const auto set = [&](const String &id, float value) {
        for (auto *parameter : beacon->getParameters())
            if (auto *ranged = dynamic_cast<RangedAudioParameter *>(parameter))
                if (ranged->getParameterID() == id)
                {
                    ranged->setValueNotifyingHost(ranged->convertTo0to1(value));
                    return true;
                }
        return false;
    };
    constexpr double beaconCeiling = -1.;
    // This pass follows the authored master chain. Short recovery keeps
    // successive kicks from holding the whole mix down between peaks.
    if (!set("ceiling", float(beaconCeiling)) || !set("drive", 0.f) || !set("truePeak", 1.f) ||
        !set("release", 45.f) || !set("hold", 2.f) || !set("releaseMode", 1.f) ||
        !set("sustainRecovery", 1.5f) || !set("margin", 0.f))
        return Result::fail("Could not configure Beacon for peak-limited delivery.");
    beacon->setNonRealtime(true);
    beacon->prepareToPlay(reader.sampleRate, blockSize);
    const int latency = beacon->getLatencySamples();
    // Beacon works around its factory ceiling so the same pass can serve
    // every delivery ceiling, including levels below the plug-in's knob range.
    const auto intoBeacon = linear(driveDb + beaconCeiling - ceilingDbtp);
    const auto outOfBeacon = linear(ceilingDbtp - beaconCeiling);
    auto writer = openWav(destination, reader.sampleRate, 2, 32, {});
    if (!writer) return Result::fail("Could not prepare the temporary peak-limited master.");

    AudioBuffer<float> audio(2, blockSize);
    MidiBuffer midi;
    int64 written = 0;
    for (int64 first = 0; first < reader.lengthInSamples + latency;)
    {
        if (cancel && cancel()) return Result::fail("Master delivery canceled.");
        const int count = int(std::min<int64>(reader.lengthInSamples + latency - first, blockSize));
        const int input = int(jlimit<int64>(0, count, reader.lengthInSamples - first));
        audio.setSize(2, count, false, false, true);
        audio.clear();
        if (input > 0 && !reader.read(audio.getArrayOfWritePointers(), 2, first, input))
            return Result::fail("Could not read the float master for peak limiting.");
        // Scale in double so quiet float sources can use the same gain range as the normalizer.
        for (int channel = 0; channel < 2; ++channel)
        {
            auto *samples = audio.getWritePointer(channel);
            for (int i = 0; i < input; ++i) samples[i] = float(samples[i] * intoBeacon);
        }
        beacon->processBlock(audio, midi);
        devices::BeaconMeters meters;
        if (!devices::readBeaconMeters(*beacon, meters) || !std::isfinite(meters.reductionDb))
            return Result::fail("Could not measure Beacon peak reduction.");
        maximumReduction = std::max(maximumReduction, meters.reductionDb);
        const auto skip = int(jlimit<int64>(0, count, latency - first));
        const int valid = count - skip;
        if (valid > 0)
        {
            audio.applyGain(skip, valid, float(outOfBeacon));
            if (!writer->writeFromAudioSampleBuffer(audio, skip, valid))
                return Result::fail("Could not write the temporary peak-limited master.");
            written += valid;
        }
        first += count;
    }
    if (written != reader.lengthInSamples || !writer->flush())
        return Result::fail("Could not finish the latency-compensated peak-limited master.");
    return Result::ok();
}

struct LimitedCandidate
{
    explicit LimitedCandidate(const File &destination) : audio(destination, TemporaryFile::useHiddenFile) {}
    TemporaryFile audio;
    Prepared signal;
    GainChoice choice;
    double driveDb = 0.;
    float reductionDb = 0.f;
};

Result chooseLimited(Prepared &original, const File &destination, const Settings &settings, GainChoice baseline,
                     std::unique_ptr<LimitedCandidate> &best, const AnalysisCancel &cancel)
{
    if (!baseline.constrained || settings.maxPeakReductionDb == 0.) return Result::ok();
    const auto budget = settings.maxPeakReductionDb;
    const auto deficit = settings.targetLufs - baseline.maximumLufs;
    double extra = std::min(budget, deficit + .1);
    for (int attempt = 0; attempt < 3 && extra > .001; ++attempt)
    {
        auto candidate = std::make_unique<LimitedCandidate>(destination);
        candidate->driveDb = baseline.gainDb + extra;
        if (auto result = limitPeaks(*original.reader, candidate->audio.getFile(), candidate->driveDb,
                                     settings.ceilingDbtp, candidate->reductionDb, cancel); result.failed())
            return result;
        const auto measured = double(candidate->reductionDb);
        if (measured > budget)
        {
            extra -= measured - budget + .025;
            continue;
        }
        if (auto result = prepare(candidate->audio.getFile(), settings.ceilingDbtp, candidate->signal, cancel);
            result.failed())
            return result;
        candidate->choice = chooseGain(candidate->signal, settings);
        const auto loudness = double(candidate->choice.maximumLufs);
        const auto previous = best ? double(best->choice.maximumLufs) : double(baseline.maximumLufs);
        if (loudness > previous && measured > 0.)
            best = std::move(candidate);
        if (best && !best->choice.constrained) break;
        // In a dense mix some added drive is spent on release tails. Use
        // the measured loudness response to estimate the next drive step.
        const auto efficiency = std::isfinite(deficit) && std::isfinite(loudness)
            ? jlimit(.1, 1., (loudness - baseline.maximumLufs) / extra)
            : 1.;
        const auto increase = std::min(budget - measured - .025, (settings.targetLufs - loudness + .04) / efficiency);
        if (increase <= .02) break;
        extra += increase;
    }
    return Result::ok();
}

Result writePrepared(const File &source, const File &destination, const Settings &settings,
                     const std::unordered_map<String, String> &metadata, Receipt &out, Prepared &p,
                     LoudnessMeter &outputMeter, const AnalysisCancel &cancel)
{
    const auto normal = chooseGain(p, settings);
    std::unique_ptr<LimitedCandidate> limited;
    if (auto result = destination.getParentDirectory().createDirectory(); result.failed()) return result;
    if (auto result = chooseLimited(p, destination, settings, normal, limited, cancel); result.failed()) return result;
    const auto choice = limited ? limited->choice : normal;
    if (!std::isfinite(choice.maximumLufs))
        return Result::fail("The master has no measurable integrated loudness at this ceiling. Use at least 400 ms of audio above the loudness gate.");
    auto &reader = *(limited ? limited->signal.reader : p.reader);

    TemporaryFile pending(destination);
    auto encoder = openWav(pending.getFile(), reader.sampleRate, 2, settings.bits, metadata);
    if (!encoder) return Result::fail("Could not open the delivery WAV for writing.");
    auto actualSettings = settings;
    actualSettings.dither = settings.dither && settings.bits != 32;
    std::array<std::uint32_t, 2> seeds{0x409ac7e1u, 0x8f15c36bu};
    std::array<std::array<int, blockSize>, 2> pcm;
    const auto levels = std::int64_t{1} << (settings.bits - 1);
    const auto align = std::int64_t{1} << (32 - settings.bits);
    auto encoded = scaled(reader, linear(choice.gainDb), cancel, [&](const auto& audio, int count) {
        if (settings.bits == 32) return encoder->writeFromAudioSampleBuffer(audio, 0, count);
        for (size_t channel = 0; channel < pcm.size(); ++channel)
        {
            const auto* plane = audio.getReadPointer(int(channel));
            auto& seed = seeds[channel];
            for (int i = 0; i < count; ++i)
            {
                double noise = 0.;
                if (actualSettings.dither)
                {
                    const auto first = uniform(seed);
                    noise = first - uniform(seed);
                }
                const auto quantized = std::int64_t(std::llround(double(plane[i]) * double(levels) + noise));
                pcm[channel][size_t(i)] = int(std::clamp(quantized, -levels, levels - 1) * align);
            }
        }
        const int* planes[] = {pcm[0].data(), pcm[1].data(), nullptr};
        return encoder->write(planes, count);
    });
    if (encoded.failed()) return encoded;
    if (!encoder->flush()) return Result::fail("Could not flush the delivery WAV.");
    encoder.reset();

    RenderReport output;
    float preciseOutput;
    {
        auto decoded = openReader(pending.getFile());
        if (!decoded) return Result::fail("Could not reopen the encoded WAV.");
        if (auto result = analysisDetail::measure(pending.getFile(), *decoded, decoded->lengthInSamples, false,
                                                  outputMeter, output, cancel, {}); result.failed())
            return result;
        if (auto result = verifyTruePeak(*decoded, cancel, preciseOutput); result.failed()) return result;
    }
    if (output.frames != p.original.frames || !std::isfinite(output.loudness.integrated))
        return Result::fail("The encoded delivery could not be verified.");
    const auto verifiedOutput = std::max(preciseOutput, peak(output));
    if (verifiedOutput > settings.ceilingDbtp)
        return Result::fail("The encoded master exceeded the requested true-peak ceiling.");
    if (!sourceCurrent(source, p))
        return Result::fail("The float master changed during delivery.");
    if (cancel && cancel()) return Result::fail("Master delivery canceled.");
    if (!publishNewFile(pending.getFile(), destination))
        return Result::fail("The delivery destination is no longer available as a new file.");
    output.file = destination;
    out = {actualSettings, p.original.loudness.integrated, p.inputPeak,
           choice.gainDb + (limited ? limited->driveDb : 0.), choice.constrained, std::move(output),
           verifiedOutput, limited ? limited->reductionDb : 0.f};
    return Result::ok();
}

String variantFile(const String &name) { return name.trim() + ".wav"; }
}

Result write(const File& source, const File& destination, const Settings& settings,
             const std::unordered_map<String,String>& metadata, Receipt& out, const AnalysisCancel& cancel)
{
    if (auto result = validate(settings); result.failed()) return result;
    if (destination == File{} || destination.exists() || destination.isSymbolicLink())
        return Result::fail("Choose a new file for the delivery master.");
    Prepared prepared;
    if (auto result = prepare(source, settings.ceilingDbtp, prepared, cancel); result.failed()) return result;
    auto outputMeter = std::make_unique<LoudnessMeter>();
    return writePrepared(source, destination, settings, metadata, out, prepared, *outputMeter, cancel);
}

AuditionSource::AuditionSource(std::unordered_map<String, String> cues) : metadata(std::move(cues)) {}
AuditionSource::~AuditionSource()
{
    if (directory != File{}) directory.deleteRecursively();
}
Result AuditionSource::begin()
{
    if (directory != File{}) return Result::fail("The mastering preview already has a source folder.");
    std::error_code error;
    const auto temp = std::filesystem::temp_directory_path(error);
    if (error) return Result::fail("Could not find a temporary folder for the mastering preview.");
    auto folder = File(String::fromUTF8(temp.u8string().c_str())).getChildFile("Undercut master audition " + Uuid().toString());
    if (folder.exists() || folder.isSymbolicLink())
        return Result::fail("Could not reserve a new mastering preview folder.");
    if (auto made = folder.createDirectory(); made.failed()) return made;
    directory = folder;
    return Result::ok();
}
File AuditionSource::audio() const
{
    return directory == File{} ? File{} : directory.getChildFile("Captured master.wav");
}
Result AuditionSource::seal()
{
    const auto file = audio();
    if (fingerprint.isNotEmpty() || !file.existsAsFile() || file.isSymbolicLink())
        return Result::fail("Could not register a new captured mastering source.");
    auto stream = file.createInputStream();
    if (!stream) return Result::fail("Could not read the captured mastering source.");
    fingerprint = SHA256(*stream).toHexString();
    return Result::ok();
}
bool AuditionSource::unchanged() const
{
    const auto file = audio();
    if (fingerprint.isEmpty() || !file.existsAsFile() || file.isSymbolicLink()) return false;
    auto stream = file.createInputStream();
    return stream && SHA256(*stream).toHexString() == fingerprint;
}

Audition::Audition(std::shared_ptr<AuditionSource> captured) : source(std::move(captured)) {}
Audition::~Audition()
{
    if (wav != File{}) wav.deleteFile();
}
Result Audition::encode(const Settings &settings, const AnalysisCancel &cancel)
{
    if (wav != File{} || !source || !source->unchanged())
        return Result::fail("The captured master changed. Start a new mastering audition.");
    const auto candidate = source->directory.getChildFile("Delivery " + Uuid().toString() + ".wav");
    if (auto result = write(source->audio(), candidate, settings, source->metadata, receipt, cancel); result.failed())
        return result;
    wav = candidate;
    auto stream = wav.createInputStream();
    if (!stream || !source->unchanged())
        return Result::fail("The captured master changed while checking the audition.");
    fingerprint = SHA256(*stream).toHexString();
    return Result::ok();
}
Result Audition::stageVerifiedCopy(const File &staging) const
{
    if (fingerprint.isEmpty() || !wav.existsAsFile() || wav.isSymbolicLink())
        return Result::fail("The verified audition WAV is no longer available.");
    if (staging == File{} || staging.exists() || staging.isSymbolicLink() || !wav.copyFileTo(staging))
        return Result::fail("Could not stage a new copy of the audition WAV.");
    auto stream = staging.createInputStream();
    if (!stream || SHA256(*stream).toHexString() != fingerprint)
        return Result::fail("The audition WAV changed. Render the preview again before saving it.");
    return Result::ok();
}

Result validateVariants(const std::vector<Variant> &profiles)
{
    if (profiles.empty() || profiles.size() > 8)
        return Result::fail("Choose one to eight master variants.");
    StringArray names;
    for (const auto &item : profiles)
    {
        const auto name = item.name.trim();
        const auto file = variantFile(name);
        if (name.isEmpty() || name.getNumBytesAsUTF8() > 100 || name.containsAnyOf("/\\") ||
            !undercut::pack::portablePath(file.toStdString()))
            return Result::fail("Give each master a portable filename of at most 100 UTF-8 bytes.");
        if (names.contains(file, true)) return Result::fail("Give each master a different name.");
        names.add(file);
        if (auto result = validate(item.settings); result.failed())
            return Result::fail(name + ": " + result.getErrorMessage());
    }
    return Result::ok();
}

Result readVariants(const File &file, std::vector<Variant> &out)
{
    if (!file.existsAsFile() || file.getSize() > 65536)
        return Result::fail("Choose an existing master-variant JSON file.");
    var json;
    if (auto parsed = JSON::parse(file.loadFileAsString(), json); parsed.failed()) return parsed;
    const auto *rows = json.getArray();
    if (!rows) return Result::fail("The master-variant file must contain an array of delivery settings.");
    std::vector<Variant> parsed;
    for (const auto &row : *rows)
    {
        auto number = [](const var &value) { return value.isDouble() || value.isInt() || value.isInt64(); };
        if (!row.isObject() || !row["name"].isString() || !number(row["targetLufs"]) || !number(row["ceilingDbtp"]) ||
            !row["bits"].isInt() || !row["dither"].isBool())
            return Result::fail("Each variant needs name, targetLufs, ceilingDbtp, bits and dither.");
        const bool hasReduction = row.getDynamicObject()->hasProperty("maxPeakReductionDb");
        if (hasReduction && !number(row["maxPeakReductionDb"]))
            return Result::fail("Enter a numeric maxPeakReductionDb for each variant that uses peak limiting.");
        parsed.push_back({row["name"].toString(), {double(row["targetLufs"]), double(row["ceilingDbtp"]),
                                                 int(row["bits"]), bool(row["dither"]),
                                                 hasReduction ? double(row["maxPeakReductionDb"]) : 0.}});
    }
    if (auto result = validateVariants(parsed); result.failed()) return result;
    out = std::move(parsed);
    return Result::ok();
}

String BatchReceipt::summary() const
{
    StringArray rows;
    for (const auto &master : outputs)
        rows.add(master.output.file.getFileNameWithoutExtension() + "   " + String(master.output.loudness.integrated, 2) +
                 " LUFS   /   " + String(master.verifiedOutputDbtp, 2) + " dBTP" +
                 (master.peakReductionDb > 0.f ? "   /   " + String(master.peakReductionDb, 2) + " dB peak reduction" : "") +
                 (master.peakConstrained ? "   /   gain constrained by peak ceiling" : ""));
    return rows.joinIntoString("\n");
}

Result writeVariants(const File &source, const File &destination, const std::vector<Variant> &profiles,
                     const std::unordered_map<String, String> &metadata, BatchReceipt &out, const AnalysisCancel &cancel)
{
    if (auto result = validateVariants(profiles); result.failed()) return result;
    if (destination == File{} || destination.exists() || destination.isSymbolicLink())
        return Result::fail("Choose a new folder for the master variants.");
    const auto highest = std::max_element(profiles.begin(), profiles.end(), [](const auto &a, const auto &b) {
        return a.settings.ceilingDbtp < b.settings.ceilingDbtp;
    });
    Prepared prepared;
    if (auto result = prepare(source, highest->settings.ceilingDbtp, prepared, cancel); result.failed()) return result;
    const auto staging = destination.getSiblingFile(".pending-masters-" + Uuid().toString());
    if (auto result = staging.createDirectory(); result.failed()) return result;
    bool published = false;
    const ScopeGuard cleanup{[&] { if (!published) staging.deleteRecursively(); }};

    auto meter = std::make_unique<LoudnessMeter>();
    Array<var> measured;
    BatchReceipt batch;
    for (const auto &profile : profiles)
    {
        const auto name = variantFile(profile.name);
        Receipt receipt;
        if (staging.getChildFile(name).exists() || staging.getChildFile(name).isSymbolicLink())
            return Result::fail("Two master names refer to the same file.");
        if (auto result = writePrepared(source, staging.getChildFile(name), profile.settings, metadata, receipt,
                                        prepared, *meter, cancel); result.failed())
            return Result::fail(profile.name + ": " + result.getErrorMessage());
        receipt.output.file = destination.getChildFile(name);
        DynamicObject::Ptr entry = new DynamicObject;
        entry->setProperty("file", name);
        entry->setProperty("targetLufs", receipt.settings.targetLufs);
        entry->setProperty("ceilingDbtp", receipt.settings.ceilingDbtp);
        entry->setProperty("bits", receipt.settings.bits);
        entry->setProperty("dither", receipt.settings.dither);
        entry->setProperty("gainDb", receipt.gainDb);
        if (receipt.settings.maxPeakReductionDb > 0.)
        {
            entry->setProperty("maxPeakReductionDb", receipt.settings.maxPeakReductionDb);
            entry->setProperty("peakReductionDb", double(receipt.peakReductionDb));
        }
        entry->setProperty("measuredLufs", double(receipt.output.loudness.integrated));
        entry->setProperty("verifiedDbtp", double(receipt.verifiedOutputDbtp));
        entry->setProperty("peakConstrained", receipt.peakConstrained);
        measured.add(var(entry.get()));
        batch.outputs.push_back(std::move(receipt));
    }
    DynamicObject::Ptr manifest = new DynamicObject;
    manifest->setProperty("format", "Undercut master variants");
    manifest->setProperty("version", 1);
    manifest->setProperty("sameRenderPass", true);
    manifest->setProperty("sampleRate", prepared.reader->sampleRate);
    manifest->setProperty("frames", prepared.original.frames);
    manifest->setProperty("sourceDbtp", double(prepared.inputPeak));
    if (std::isfinite(prepared.original.loudness.integrated))
        manifest->setProperty("sourceLufs", double(prepared.original.loudness.integrated));
    manifest->setProperty("masters", measured);
    if (!staging.getChildFile("Master variants.json").replaceWithText(JSON::toString(var(manifest.get()), false, 17) + "\n"))
        return Result::fail("Could not write the master-variant delivery receipt.");
    if (!sourceCurrent(source, prepared)) return Result::fail("The float master changed during delivery.");
    if (cancel && cancel()) return Result::fail("Master delivery canceled.");
    if (!publishNewFile(staging, destination)) return Result::fail("The master-variant folder is no longer available.");
    published = true;
    out = std::move(batch);
    return Result::ok();
}
}
