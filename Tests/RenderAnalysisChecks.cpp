#include "../Source/Engine/RenderAnalysis.h"
#include "../Source/Engine/CodecPreview.h"
#include "../Source/Engine/MasterDelivery.h"
#include "../Source/Engine/ReferenceAudition.h"
#include "../Source/Engine/Render.h"
#include "../Source/Model/PublishFile.h"
#include <StudioFixtureData.h>
#include <juce_cryptography/juce_cryptography.h>
#include <cmath>
#include <filesystem>
#include <limits>
#include <map>
#include <stdexcept>

namespace studio
{
namespace
{
using namespace juce;
void requireReport(bool ok, const String &message)
{
    if (!ok)
        throw std::runtime_error(("Render analysis: " + message).toStdString());
}
void nearReport(float actual, double expected, double tolerance, const String &field)
{
    requireReport(std::isfinite(actual) && std::abs(actual - expected) <= tolerance,
                  field + " read " + String(actual, 3) + ", expected " + String(expected, 3));
}

void encodedFixture(const File &f)
{
    constexpr int rate = 48000, frames = 4 * rate + 237;
    std::unique_ptr<OutputStream> stream = f.createOutputStream();
    auto writer = WavAudioFormat().createWriterFor(
        stream, AudioFormatWriterOptions().withSampleRate(rate).withNumChannels(2).withBitsPerSample(24));
    requireReport(writer != nullptr, "could not create encoded 24-bit WAV");
    AudioBuffer<float> b(2, 997);
    for (int start = 0; start < frames; start += b.getNumSamples())
    {
        const int n = std::min(b.getNumSamples(), frames - start);
        for (int j = 0; j < n; ++j)
        {
            const int i = start + j, begin = i < rate ? 0 : i < 3 * rate ? rate : 3 * rate;
            const int end = i < rate ? rate : i < 3 * rate ? 3 * rate : frames;
            const auto edge = std::min({1., (i - begin) / 320., (end - 1 - i) / 320.});
            const double t = double(i) / rate, tau = MathConstants<double>::twoPi;
            double l, r;
            if (i < rate)
            {
                l = .09 * std::sin(tau * 997 * t);
                r = .5 * l;
            }
            else if (i < 3 * rate)
            {
                // PCM samples stay below full scale, but the 12 kHz crest falls between samples.
                l = 1.12 * std::sin(MathConstants<double>::halfPi * i + MathConstants<double>::pi * .25);
                r = -.5 * l;
            }
            else
            {
                l = .16 * std::sin(tau * 997 * t);
                r = .09 * std::sin(tau * 6200 * t);
            }
            b.setSample(0, j, float(l * edge));
            b.setSample(1, j, float(r * edge));
        }
        requireReport(writer->writeFromAudioSampleBuffer(b, 0, n), "could not encode WAV fixture");
    }
}

void pcmCodeFixture(const File& file, int channels, int bits, int validBits, const std::vector<int>& samples)
{
    const bool extensible = validBits != bits;
    const int formatBytes = extensible ? 40 : 16;
    const int frameBytes = channels * bits / 8;
    const int bytes = int(samples.size()) * bits / 8;
    MemoryOutputStream out;
    out.write("RIFF", 4);
    out.writeInt(20 + formatBytes + bytes);
    out.write("WAVEfmt ", 8);
    out.writeInt(formatBytes);
    out.writeShort(extensible ? short(0xfffe) : 1);
    out.writeShort(short(channels));
    out.writeInt(48000);
    out.writeInt(48000 * frameBytes);
    out.writeShort(short(frameBytes));
    out.writeShort(short(bits));
    if (extensible)
    {
        out.writeShort(22);
        out.writeShort(short(validBits));
        out.writeInt(channels == 1 ? 4 : 3);
        constexpr unsigned char pcmTag[]{1, 0, 0, 0, 0, 0, 0x10, 0, 0x80, 0, 0, 0xaa, 0, 0x38, 0x9b, 0x71};
        out.write(pcmTag, sizeof(pcmTag));
    }
    out.write("data", 4);
    out.writeInt(bytes);
    for (const auto value : samples)
        if (bits == 16)
            out.writeShort(short(value));
        else
            out.writeInt(value);
    requireReport(file.replaceWithData(out.getData(), out.getDataSize()), "could not write exact PCM codes");
}

void pcmRailChecks(const File& folder)
{
    const auto wav = folder.getChildFile("Retained integer take.wav");
    constexpr int frameCount = 4106;
    std::vector<int> stereo(2 * frameCount);
    for (int i = 10; i < 14; ++i)
        stereo[size_t(2 * i)] = i < 12 ? 32767 : -32768;
    for (int i = 100; i < 112; ++i)
        stereo[size_t(2 * i)] = 32766;
    for (int i = 4094; i < 4099; ++i)
        stereo[size_t(2 * i)] = 32767;
    for (int i = 4100; i < frameCount; ++i)
        stereo[size_t(2 * i + 1)] = -32768;
    pcmCodeFixture(wav, 2, 16, 16, stereo);
    RenderReport r;
    MemoryBlock source, after;
    requireReport(wav.loadFileAsData(source) && analyseRender(wav, r).wasOk() &&
                  r.pcmRailReview && wav.loadFileAsData(after) && source == after,
                  "rail check could not measure the retained take without changing it");
    const auto& rails = *r.pcmRailReview;
    requireReport(rails.validBits == 16 && rails.runs == 2 && rails.longestFrames == 6 &&
                  rails.hotspots.size() == 2 && r.peakReview.fullScaleSamples == 15 &&
                  rails.hotspots[0].startFrame == 4100 && rails.hotspots[0].endFrame == frameCount &&
                  rails.hotspots[0].channel == 1 && rails.hotspots[0].polarity == -1 &&
                  rails.hotspots[1].startFrame == 4094 && rails.hotspots[1].endFrame == 4099 &&
                  rails.hotspots[1].channel == 0 && rails.hotspots[1].polarity == 1 &&
                  r.summary().contains("Negative PCM rail") && r.summary().contains("Frames 4100 to 4105"),
                  "rail runs lost polarity, ordering, exact bounds or cross-block continuity");

    const auto wide = folder.getChildFile("Thirty-two bit integer.wav");
    std::vector<int> samples(40);
    const int max = std::numeric_limits<int>::max(), min = std::numeric_limits<int>::min();
    for (int i = 2; i < 10; ++i)
        samples[size_t(i)] = max - 1;
    for (int i = 12; i < 16; ++i)
        samples[size_t(i)] = max;
    for (int i = 23; i < 28; ++i)
        samples[size_t(i)] = min;
    pcmCodeFixture(wide, 1, 32, 32, samples);
    requireReport(analyseRender(wide, r).wasOk() && r.pcmRailReview && r.pcmRailReview->validBits == 32 &&
                  r.pcmRailReview->runs == 2 && r.peakReview.fullScaleSamples == 9 &&
                  r.pcmRailReview->hotspots.back().startFrame == 12,
                  "near-rail 32-bit integer values were rounded up by the float meter");

    const auto aligned = folder.getChildFile("Twenty-four valid bits in thirty-two.wav");
    samples.assign(24, 0);
    for (int i = 1; i < 5; ++i)
        samples[size_t(i)] = 0x7ffffe00;
    for (int i = 10; i < 14; ++i)
        samples[size_t(i)] = 0x7fffff00;
    pcmCodeFixture(aligned, 1, 32, 24, samples);
    requireReport(analyseRender(aligned, r).wasOk() && r.pcmRailReview && r.pcmRailReview->validBits == 24 &&
                  r.pcmRailReview->runs == 1 && r.peakReview.fullScaleSamples == 4 &&
                  r.pcmRailReview->hotspots.front().startFrame == 10,
                  "extensible WAV valid bit depth was lost");

#if JUCE_USE_MP3AUDIOFORMAT
    const auto lossy = folder.getChildFile("Retained MP3 take.mp3");
    requireReport(lossy.replaceWithData(StudioFixtureData::shortstereotone_mp3,
                                        size_t(StudioFixtureData::shortstereotone_mp3Size)) &&
                  analyseRender(lossy, r).wasOk() && r.frames > 0 && !r.pcmRailReview &&
                  std::isfinite(r.truePeakDbTP[0]) && r.summary().contains("PCM rail check unavailable"),
                  "retained MP3 take was treated as integer PCM");
#endif
}

void compareFFmpeg(const File &wav, const RenderReport &report)
{
    // Release CI can set an explicit executable to require a live comparison.
    // Frozen FFmpeg reference values below also cover offline build environments.
    const auto configured = SystemStats::getEnvironmentVariable("UNDERCUT_TEST_FFMPEG", {});
    const auto tool = configured.isEmpty() ? String("ffmpeg") : configured;
    ChildProcess probe;
    const bool available = probe.start(StringArray{tool, "-version"}) &&
                           probe.readAllProcessOutput().containsIgnoreCase("ffmpeg version");
    if (!available)
    {
        requireReport(configured.isEmpty(), "configured FFmpeg executable unavailable");
        return;
    }
    ChildProcess run;
    requireReport(run.start(StringArray{tool, "-nostdin", "-nostats", "-hide_banner", "-loglevel", "error",
                                        "-i", wav.getFullPathName(), "-af",
                                        "ebur128=metadata=1:peak=sample+true,ametadata=mode=print:file=-", "-f",
                                        "null", "-"}),
                  "could not start FFmpeg reference analysis");
    const auto log = run.readAllProcessOutput();
    requireReport(run.waitForProcessToFinish(5000) && run.getExitCode() == 0,
                  "FFmpeg ebur128 comparison failed");
    std::map<String, double> last, highest;
    for (auto line : StringArray::fromLines(log))
    {
        line = line.trim();
        if (!line.startsWith("lavfi.r128.") || !line.containsChar('='))
            continue;
        const auto key =
            line.fromFirstOccurrenceOf("lavfi.r128.", false, false).upToFirstOccurrenceOf("=", false, false);
        const auto value = line.fromLastOccurrenceOf("=", false, false).getDoubleValue();
        last[key] = value;
        if (highest.find(key) == highest.end() || value > highest[key])
            highest[key] = value;
    }
    for (const auto key :
         {"I", "M", "S", "true_peaks_ch0", "true_peaks_ch1", "sample_peaks_ch0", "sample_peaks_ch1"})
        requireReport(last.count(key) != 0, "missing FFmpeg reference field " + String(key));
    nearReport(report.loudness.integrated, last["I"], .08, "FFmpeg integrated LUFS");
    nearReport(report.loudness.momentary, last["M"], .08, "FFmpeg end momentary");
    nearReport(report.loudness.shortTerm, last["S"], .08, "FFmpeg end short-term");
    nearReport(report.loudness.maximumMomentary, highest["M"], .08, "FFmpeg maximum momentary");
    nearReport(report.loudness.maximumShortTerm, highest["S"], .08, "FFmpeg maximum short-term");
    for (int ch = 0; ch < 2; ++ch)
    {
        nearReport(report.samplePeakDbFS[size_t(ch)], 20 * std::log10(highest["sample_peaks_ch" + String(ch)]),
                   .03, "FFmpeg sample peak channel " + String(ch));
        nearReport(report.truePeakDbTP[size_t(ch)], 20 * std::log10(highest["true_peaks_ch" + String(ch)]), .12,
                   "FFmpeg true peak channel " + String(ch));
    }
}
void surroundFixture(const File &file, const AudioChannelSet &layout, const std::vector<float> &amplitudes,
                     int lfe)
{
    constexpr int sr = 48000;
    std::unique_ptr<OutputStream> stream = file.createOutputStream();
    auto opts = AudioFormatWriterOptions().withSampleRate(sr).withChannelLayout(layout).withBitsPerSample(24);
    std::unique_ptr<AudioFormatWriter> writer;
    if (file.hasFileExtension("flac"))
        writer = FlacAudioFormat().createWriterFor(stream, opts);
    else
        writer = WavAudioFormat().createWriterFor(stream, opts);
    requireReport(writer != nullptr, "could not create surround fixture");
    AudioBuffer<float> b(int(amplitudes.size()), 613);
    for (int first = 0; first < sr; first += b.getNumSamples())
    {
        const int n = std::min(b.getNumSamples(), sr - first);
        for (int j = 0; j < n; ++j)
        {
            int frame = first + j;
            double edge = std::min({1., frame / 240., (sr - 1 - frame) / 240.});
            auto reference = float(edge * std::sin(MathConstants<double>::twoPi * 997 * frame / sr));
            auto sub =
                float(edge * std::sin(MathConstants<double>::halfPi * frame + MathConstants<double>::pi * .25));
            for (int ch = 0; ch < b.getNumChannels(); ++ch)
                b.setSample(ch, j, amplitudes[size_t(ch)] * (ch == lfe ? sub : reference));
        }
        requireReport(writer->writeFromAudioSampleBuffer(b, 0, n), "cannot write surround samples");
    }
}

// Put a conflicting/discrete RFC 9639 mask into our own known-good FLAC.
// This exercises the decoder's actual metadata override, not a guessed channel count.
void tagFlac(const File &source, const File &target, const String &value)
{
    MemoryBlock data;
    requireReport(source.loadFileAsData(data) && data.getSize() >= 42, "FLAC fixture bytes");
    const auto *bytes = static_cast<const uint8 *>(data.getData());
    MemoryOutputStream result;
    result.write(bytes, 4);
    size_t pos = 4;
    bool inserted = false;
    MemoryOutputStream comment;
    comment.writeInt(4);
    comment.write("Undercut", 4);
    comment.writeInt(1);
    const auto entry = "WAVEFORMATEXTENSIBLE_CHANNEL_MASK=" + value;
    comment.writeInt(int(entry.getNumBytesAsUTF8()));
    comment.write(entry.toRawUTF8(), entry.getNumBytesAsUTF8());
    auto add = [&](bool last)
    {
        auto n = comment.getDataSize();
        uint8 h[4]{uint8((last ? 128 : 0) | 4), uint8(n >> 16), uint8(n >> 8), uint8(n)};
        result.write(h, 4);
        result.write(comment.getData(), n);
        inserted = true;
    };
    bool last = false;
    while (!last)
    {
        requireReport(pos + 4 <= data.getSize(), "FLAC fixture metadata boundary");
        size_t length = (size_t(bytes[pos + 1]) << 16) | (size_t(bytes[pos + 2]) << 8) | bytes[pos + 3];
        requireReport(length <= data.getSize() - pos - 4, "FLAC fixture block length");
        const auto type = bytes[pos] & 127;
        last = (bytes[pos] & 128) != 0;
        if (type == 4)
            add(last);
        else
        {
            result.writeByte(uint8(type | (last && inserted ? 128 : 0)));
            result.write(bytes + pos + 1, 3 + length);
            if (last && !inserted)
                add(true);
        }
        pos += 4 + length;
    }
    result.write(bytes + pos, data.getSize() - pos);
    requireReport(target.replaceWithData(result.getData(), result.getDataSize()),
                  "could not save tagged FLAC fixture");
}

void surroundChecks(const File &folder, const File &stereo)
{
    auto write = [&](const String &name, int mask, const std::vector<float> &levels, int lfe)
    {
        auto file = folder.getChildFile(name);
        surroundFixture(file, AudioChannelSet::fromWaveChannelMask(mask), levels, lfe);
        return file;
    };
    auto measure = [&](const File &file)
    {
        RenderReport report;
        auto read = analyseRender(file, report);
        requireReport(read.wasOk(), read.getErrorMessage());
        return report;
    };
    const auto bed = write("5.1 back.wav", 0x3f, {.1f, .08f, .06f, 1.12f, .04f, .03f}, 3);
    auto report = measure(bed);
    auto noSub = measure(write("5.1 side.wav", 0x60f, {.1f, .08f, .06f, 0, .04f, .03f}, 3));
    requireReport(report.layoutName == "5.1" && report.channelMeasurements.size() == 6 &&
                      report.channelMeasurements[3].abbreviation == "LFE" &&
                      report.channelMeasurements[4].abbreviation == "Ls",
                  "5.1 names or mask");
    nearReport(report.channelMeasurements[3].truePeakDbTP, 20 * std::log10(1.12), .12, "LFE true peak");
    nearReport(report.loudness.integrated, noSub.loudness.integrated, .001, "LFE must not contribute to LUFS");
    requireReport(noSub.channelMeasurements[3].samplePeakDbFS == LoudnessMeter::unavailable, "silent LFE peak");
    reference::Pair reject;
    requireReport(reference::analyse(bed, stereo, reject).failed(),
                  "stereo reference player accepted a surround file");

    auto backOnly = measure(write("5.0 back.wav", 0x37, {0, 0, 0, .1f, 0}, -1));
    auto sideOnly = measure(write("7.1 side solo.wav", 0x63f, {0, 0, 0, 0, 0, 0, .1f, 0}, 3));
    auto rearOnly = measure(write("7.1 rear solo.wav", 0x63f, {0, 0, 0, 0, .1f, 0, 0, 0}, 3));
    auto mono = measure(write("Front calibration.wav", 0x4, {.1f}, -1));
    requireReport(backOnly.layoutName == "5.0" && rearOnly.layoutName == "7.1" &&
                      rearOnly.channelMeasurements.size() == 8 &&
                      rearOnly.channelMeasurements[4].abbreviation == "Lrs" &&
                      sideOnly.channelMeasurements[6].abbreviation == "Lss",
                  "rear and side roles swapped");
    nearReport(rearOnly.loudness.integrated, mono.loudness.integrated, .001, "rear azimuth unity weight");
    nearReport(sideOnly.loudness.integrated, mono.loudness.integrated + 10 * std::log10(1.41), .001,
               "side surround boost");
    nearReport(backOnly.loudness.integrated, sideOnly.loudness.integrated, .001,
               "five-speaker surround pair weighting");

    const auto flac = write("5.1 standard.flac", 0x3f, {.1f, .08f, .06f, 1.12f, .04f, .03f}, 3);
    auto lossless = measure(flac);
    nearReport(lossless.loudness.integrated, report.loudness.integrated, .001, "FLAC standard layout");
    nearReport(lossless.channelMeasurements[3].truePeakDbTP, report.channelMeasurements[3].truePeakDbTP, .001,
               "FLAC LFE reconstruction");
    auto custom = folder.getChildFile("5.1 mask.flac");
    tagFlac(flac, custom, "0x060F");
    nearReport(measure(custom).loudness.integrated, report.loudness.integrated, .001,
               "explicit FLAC side layout");
    auto discreteFlac = folder.getChildFile("Discrete.flac");
    tagFlac(flac, discreteFlac, "0x0003");
    requireReport(analyseRender(discreteFlac, report).failed(),
                  "partial FLAC mask silently guessed as surround");
    auto discrete = folder.getChildFile("Six discrete channels.wav");
    surroundFixture(discrete, AudioChannelSet::discreteChannels(6), {0, 0, 0, 0, .1f, 0}, -1);
    requireReport(analyseRender(discrete, report).failed(),
                  "unmapped multichannel WAV silently guessed as 5.1");
    using Hint = AnalysisLayoutHint;
    auto supplied = [&](const File &f, Hint hint)
    {
        RenderReport result;
        auto status = analyseRender(f, result, {}, {}, hint);
        requireReport(status.wasOk(), status.getErrorMessage());
        requireReport(result.layoutName.contains("explicit") && result.summary().contains(result.layoutName),
                      "report lost caller-supplied layout provenance");
        return result;
    };
    requireReport(unlabelledPcmChannels(discrete) == 6 && unlabelledPcmChannels(bed) == 0 &&
                      unlabelledPcmChannels(stereo) == 0 && unlabelledPcmChannels(discreteFlac) == 0,
                  "explicit-order eligibility disagrees with file metadata");
    auto hintedSix = supplied(discrete, Hint::sixLRCLfeLsRs);
    requireReport(hintedSix.channelMeasurements[3].abbreviation == "LFE" &&
                      hintedSix.channelMeasurements[4].abbreviation == "Ls",
                  "six-channel hint order");
    nearReport(hintedSix.loudness.integrated, backOnly.loudness.integrated, .001,
               "explicit six-channel weighting");
    requireReport(analyseRender(discrete, report, {}, {}, Hint::fiveLRCLsRs).failed(),
                  "mismatched channel-count hint accepted");
    requireReport(analyseRender(bed, report, {}, {}, Hint::sixLRCLfeLsRs).failed(),
                  "explicit hint overrode an encoded WAV mask");
    requireReport(analyseRender(discreteFlac, report, {}, {}, Hint::sixLRCLfeLsRs).failed(),
                  "explicit hint overrode a partial FLAC mask");

    const auto five = folder.getChildFile("Five unlabeled channels.wav");
    surroundFixture(five, AudioChannelSet::discreteChannels(5), {0, 0, 0, .1f, 0}, -1);
    requireReport(unlabelledPcmChannels(five) == 5 && analyseRender(five, report).failed(),
                  "five-channel default unexpectedly guessed an order");
    auto hintedFive = supplied(five, Hint::fiveLRCLsRs);
    nearReport(hintedFive.loudness.integrated, backOnly.loudness.integrated, .001,
               "explicit five-channel weighting");
    const auto eight = folder.getChildFile("Eight unlabeled channels.wav");
    surroundFixture(eight, AudioChannelSet::discreteChannels(8), {0, 0, 0, 0, .1f, 0, 0, 0}, 3);
    requireReport(unlabelledPcmChannels(eight) == 8 && analyseRender(eight, report).failed(),
                  "eight-channel default unexpectedly guessed an order");
    auto hintedEight = supplied(eight, Hint::eightLRCLfeBLBRSlSr);
    requireReport(hintedEight.channelMeasurements[4].abbreviation == "Lrs" &&
                      hintedEight.channelMeasurements[6].abbreviation == "Lss",
                  "eight-channel hint swapped side and rear");
    nearReport(hintedEight.loudness.integrated, rearOnly.loudness.integrated, .001,
               "explicit 7.1 rear weighting");
}

// The optional EBU v05 set is distributed separately. Its readme states the
// intended five-plane order; the companion six-channel file carries its own mask.
void officialCaseSix()
{
    const auto path = SystemStats::getEnvironmentVariable("UNDERCUT_EBU_TEST_SET", {});
    if (path.isEmpty())
        return;
    const File folder(path);
    const auto five = folder.getChildFile("seq-3341-6-5channels-16bit.wav");
    const auto six = folder.getChildFile("seq-3341-6-6channels-WAVEEX-16bit.wav");
    requireReport(five.existsAsFile() && six.existsAsFile(),
                  "UNDERCUT_EBU_TEST_SET is missing the official case-6 WAVs");
    requireReport(unlabelledPcmChannels(five) == 5 && unlabelledPcmChannels(six) == 0,
                  "official EBU layout provenance");
    RenderReport fiveReport, sixReport;
    requireReport(analyseRender(five, fiveReport).failed(), "unlabeled EBU fixture was silently guessed");
    auto result = analyseRender(five, fiveReport, {}, {}, AnalysisLayoutHint::fiveLRCLsRs);
    requireReport(result.wasOk(), result.getErrorMessage());
    result = analyseRender(six, sixReport);
    requireReport(result.wasOk(), result.getErrorMessage());
    nearReport(fiveReport.loudness.integrated, -23.0, .1, "official 5.0 integrated");
    nearReport(sixReport.loudness.integrated, -23.0, .1, "official 5.1 integrated");
    nearReport(fiveReport.loudness.momentary, -23.0, .1, "official 5.0 momentary");
    nearReport(fiveReport.loudness.shortTerm, -23.0, .1, "official 5.0 short-term");
    nearReport(fiveReport.loudness.integrated, sixReport.loudness.integrated, .01,
               "official case-6 speaker order equivalence");
    requireReport(fiveReport.channelMeasurements.size() == 5 && sixReport.channelMeasurements.size() == 6 &&
                      fiveReport.layoutName.contains("explicit") && sixReport.layoutName == "5.1",
                  "official report layout labeling");
}

#if JUCE_USE_OGGVORBIS
void codecPreviewChecks(const File& directory)
{
    constexpr int rate = 48000, frames = 67200;
    const auto source = directory.getChildFile("Pre-codec crest.wav");
    const auto encoded = directory.getChildFile("Verified preview.ogg");
    AudioBuffer<float> original(1, frames);
    for (int i = 0; i < frames; ++i)
    {
        const auto phase = MathConstants<double>::twoPi*i/rate;
        const auto burst = double(i%3571)/640.;
        original.setSample(0, i, float(1.082038 * (.4*std::sin(781.*phase + 6.*std::sin(3.*phase)) +
            .5*std::sin(9283.*phase)*std::exp(-burst*burst))));
    }
    {
        auto writer = openWav(source, rate, 1, 32);
        requireReport(writer && writer->writeFromAudioSampleBuffer(original, 0, frames), "codec crest fixture");
    }
    RenderReport input;
    requireReport(analyseRender(source, input).wasOk() && codecPreview::available(input),
                  "codec preview unavailable on a supported mono render");
    codecPreview::Receipt receipt;
    double progress = 0.;
    auto write = codecPreview::write(input, encoded, 128, receipt, {}, [&](double fraction) {
        requireReport(fraction >= progress && fraction <= 1., "codec preview progress went backwards");
        progress = fraction;
    });
    requireReport(write.wasOk(), write.getErrorMessage());
    requireReport(receipt.decoded.file == encoded && receipt.decoded.frames == frames &&
                  !receipt.decoded.pcmRailReview &&
                  receipt.decoded.sampleRate == rate && receipt.decoded.channels == 1 && progress == 1. &&
                  receipt.inputPeakDbtp < 0.f && receipt.decodedPeakDbtp > .08f &&
                  receipt.summary().contains("exceeds 0 dBTP"),
                  "the preview lost its source clock or missed a post-codec over");

    AudioFormatManager formats;
    formats.registerBasicFormats();
    std::unique_ptr<AudioFormatReader> reader(formats.createReaderFor(encoded));
    AudioBuffer<float> decoded(1, frames);
    requireReport(reader && reader->read(decoded.getArrayOfWritePointers(), 1, 0, frames),
                  "cannot independently read the Vorbis preview");
    const auto* a = original.getReadPointer(0);
    const auto* b = decoded.getReadPointer(0);
    int bestLag = -999;
    double strongest = 0.;
    for (int lag = -256; lag <= 256; ++lag)
    {
        double aa = 0., bb = 0., ab = 0.;
        for (int i = 384; i < 16000; ++i)
        {
            aa += double(a[i])*a[i];
            bb += double(b[i+lag])*b[i+lag];
            ab += double(a[i])*b[i+lag];
        }
        const auto correlation = ab/std::sqrt(aa*bb);
        if (correlation > strongest)
        {
            bestLag = lag;
            strongest = correlation;
        }
    }
    requireReport(bestLag == 0 && strongest > .95, "Vorbis playback is displaced relative to its source");

    reference::Pair pair;
    requireReport(reference::analyse(source, encoded, pair).wasOk(), "could not match preview and source");
    String error;
    auto deck = reference::Player::open(pair, rate, {0., pair.seconds, 0., true}, 1, 0.f, error);
    requireReport(deck != nullptr, error);
    deck->setDifference(true);
    const auto deadline = Time::getMillisecondCounterHiRes() + 3000.;
    while (!deck->buffered() && Time::getMillisecondCounterHiRes() < deadline) Thread::sleep(1);
    requireReport(deck->buffered(), "codec comparison did not buffer");
    float loudest = 0.f;
    AudioBuffer<float> audition(2, 1024);
    for (int i = 0; i < 8; ++i)
    {
        deck->render(audition.getWritePointer(0), audition.getWritePointer(1), audition.getNumSamples());
        loudest = std::max(loudest, audition.getMagnitude(0, audition.getNumSamples()));
    }
    requireReport(!deck->failed() && deck->position() > 0. && loudest > .001f && loudest < .503f,
                  "the matched codec difference failed or exceeded monitor headroom");
    deck.reset();
    reader.reset();

    MemoryBlock before, after;
    requireReport(encoded.loadFileAsData(before) && codecPreview::write(input, encoded, 128, receipt).failed() &&
                      encoded.loadFileAsData(after) && after == before, "codec preview replaced an existing file");
    const auto stale = directory.getChildFile("Stale preview.ogg");
    auto changed = input;
    ++changed.fileBytes;
    requireReport(codecPreview::write(changed, stale, 128, receipt).failed() && !stale.exists(),
                  "a stale analysis produced a preview");
    const auto cancelled = directory.getChildFile("Canceled preview.ogg");
    progress = 0.;
    requireReport(codecPreview::write(input, cancelled, 128, receipt, [&] { return progress > .12; },
                      [&](double value) { progress = value; }).failed() && !cancelled.exists() &&
                      receipt.decoded.file == encoded,
                  "canceling a partial preview published audio or replaced the previous report");

    const auto invalid = directory.getChildFile("Float over.wav");
    const auto refused = directory.getChildFile("Clipped preview.ogg");
    {
        auto writer = openWav(invalid, rate, 1, 32);
        original.setSample(0, frames/2, 1.1f);
        requireReport(writer && writer->writeFromAudioSampleBuffer(original, 0, frames), "codec overload fixture");
    }
    requireReport(analyseRender(invalid, input).wasOk() &&
                  codecPreview::write(input, refused, 128, receipt).failed() && !refused.exists(),
                  "the preview silently clamped the overscale float source");
}
#endif
} // namespace

void checkRenderAnalysis()
{
    using namespace juce;
    const auto directory = File(String::fromUTF8(std::filesystem::temp_directory_path().u8string().c_str()))
                               .getChildFile("UndercutRenderReport-" + Uuid().toString());
    requireReport(directory.createDirectory().wasOk(), "could not create fixture directory");
    const ScopeGuard cleanup{[&] { directory.deleteRecursively(); }};
    auto file = directory.getChildFile("Final encoded master.wav");
    encodedFixture(file);
    RenderReport r;
    double position = 0;
    auto result = analyseRender(file, r, {},
                                [&](double p)
                                {
                                    requireReport(p >= position && p <= 1, "invalid progress");
                                    position = p;
                                });
    requireReport(result.wasOk(), result.getErrorMessage());
    requireReport(r.file == file && r.channels == 2 && r.sampleRate == 48000 && r.bitsPerSample == 24 &&
                      r.frames == 192237 && std::abs(r.duration - 192237. / 48000) < 1.e-10 && position == 1,
                  "file metadata or tail frame count changed");
    // Frozen independent FFmpeg 8.1.3 measurements on this final PCM fixture.
    nearReport(r.loudness.integrated, 1.668, .08, "integrated");
    nearReport(r.loudness.momentary, -16.672, .08, "end momentary");
    nearReport(r.loudness.shortTerm, .542, .08, "end short-term");
    nearReport(r.loudness.maximumMomentary, 2.295, .08, "held momentary");
    nearReport(r.loudness.maximumShortTerm, .542, .08, "held short-term");
    nearReport(r.samplePeakDbFS[0], 20 * std::log10(.792), .03, "left PCM peak");
    nearReport(r.truePeakDbTP[0], 20 * std::log10(1.12), .12, "left reconstructed over");
    nearReport(r.truePeakDbTP[1], 20 * std::log10(.56), .12, "right reconstructed crest");
    requireReport(r.summary().contains("dBTP") && r.summary().contains("192237 frames") &&
                  r.pcmRailReview && r.pcmRailReview->runs == 0 && r.peakReview.fullScaleSamples == 0 &&
                  r.samplePeakDbFS[0] < 0.f && r.truePeakDbTP[0] > 0.f,
                  "report omitted units or frames");
    pcmRailChecks(directory);
    compareFFmpeg(file, r);
    surroundChecks(directory, file);
    officialCaseSix();
    reference::Pair tpMatch;
    requireReport(reference::analyse(file, file, tpMatch).wasOk(), "intersample reference measurement failed");
    requireReport(tpMatch.sources[0].truePeak > 1.f && tpMatch.sources[0].samplePeak < 1.f &&
                      tpMatch.sources[0].truePeak * tpMatch.sources[0].gain <=
                          Decibels::decibelsToGain(-6.f) + .0001f,
                  "reference headroom used PCM peak instead of reconstructed crest");
    auto missing = directory.getChildFile("absent.wav");
    requireReport(analyseRender(missing, r).failed() && r.file == file, "failure replaced the last report");
    requireReport(analyseRender(file, r, [] { return true; }).failed() && r.file == file,
                  "cancellation did not preserve the report");

    auto tail = directory.getChildFile("Final four samples.wav");
    {
        std::unique_ptr<OutputStream> out = tail.createOutputStream();
        auto writer = WavAudioFormat().createWriterFor(
            out, AudioFormatWriterOptions().withSampleRate(44100).withNumChannels(1).withBitsPerSample(24));
        AudioBuffer<float> block(1, 4);
        constexpr float samples[]{-.85f, .85f, .85f, -.85f};
        block.copyFrom(0, 0, samples, 4);
        requireReport(writer && writer->writeFromAudioSampleBuffer(block, 0, 4), "tail fixture");
    }
    requireReport(analyseRender(tail, r).wasOk() && r.frames == 4 && r.channels == 1, "short mono read");
    requireReport(r.truePeakDbTP[0] > r.samplePeakDbFS[0] + .5f &&
                      r.truePeakDbTP[1] == LoudnessMeter::unavailable &&
                      r.loudness.integrated == LoudnessMeter::unavailable,
                  "FIR tail or short-window semantics lost");

    // A fractional crest straddles a decoder block edge. Two distant hard peaks exercise
    // ranking, channel attribution and the FIR flush at the last actual PCM sample.
    const auto peaks = directory.getChildFile("Peak positions.wav");
    constexpr int rate = 48000, at = 3*4096-1, last = 24227;
    {
        auto writer = openWav(peaks, rate, 2, 32);
        AudioBuffer<float> audio(2, last+1);
        audio.clear();
        audio.setSample(0, 101, 1.22f);
        audio.setSample(1, at, .82f);
        audio.setSample(1, at+1, .82f);
        audio.setSample(0, last, -1.10f);
        requireReport(writer && writer->writeFromAudioSampleBuffer(audio, 0, last+1), "peak position fixture");
    }
    requireReport(analyseRender(peaks, r).wasOk(), "could not measure peak positions");
    const auto& findings = r.peakReview;
    requireReport(findings.passages == 3 && findings.hotspots.size() == 3 && findings.fullScaleSamples == 2 &&
                  !r.pcmRailReview && r.summary().contains("PCM rail check unavailable"),
                  "peak review changed passage or full-scale counts");
    const auto& early = findings.hotspots[0];
    const auto& endPeak = findings.hotspots[1];
    const auto& between = findings.hotspots[2];
    requireReport(early.channel == 0 && early.peakEighthFrame == 8*101 &&
                  endPeak.channel == 0 && endPeak.peakEighthFrame == 8*last &&
                  between.channel == 1 && between.peakEighthFrame == 8*at+4 &&
                  between.startFrame <= at && between.endFrame > at &&
                  r.samplePeakDbFS[1] < 0.f && between.dbtp > 0.f,
                  "the peak review lost the exact sample, fractional phase or channel");
    requireReport(r.summary().contains("samples at or beyond full scale") &&
                  r.summary().contains(String((at+.5)/rate,3) + " s"), "peak review was omitted from the saved report");

    const auto monoPeaks = directory.getChildFile("Mono peak ranking.wav");
    constexpr int groups = 18, interval = 5600;
    {
        auto writer = openWav(monoPeaks, rate, 1, 16);
        AudioBuffer<float> audio(1, groups*interval);
        audio.clear();
        for (int i = 0; i < groups; ++i)
        {
            const float value = i == groups-2 ? 1.f : i == groups-1 ? -1.f : .91f + .003f*i;
            audio.setSample(0, i*interval+500, value);
        }
        requireReport(writer && writer->writeFromAudioSampleBuffer(audio, 0, audio.getNumSamples()),
                      "mono peak ranking fixture");
    }
    requireReport(analyseRender(monoPeaks, r).wasOk() && !r.stereoImage &&
                  r.peakReview.passages == groups && r.peakReview.hotspots.size() == 16 &&
                  r.peakReview.fullScaleSamples == 2 &&
                  r.peakReview.hotspots.front().peakEighthFrame == 8*((groups-1)*interval+500),
                  "mono peak ranking, retention or asymmetric integer full scale changed");
#if JUCE_USE_OGGVORBIS
    codecPreviewChecks(directory);
#endif
}
void checkMasterDelivery()
{
    const auto directory = File(String::fromUTF8(std::filesystem::temp_directory_path().u8string().c_str()))
                               .getChildFile("UndercutMasterDelivery-" + Uuid().toString());
    requireReport(directory.createDirectory().wasOk(), "could not create master delivery directory");
    const ScopeGuard cleanup{[&] { directory.deleteRecursively(); }};
    constexpr int rate = 48000, frames = 2 * rate + 17, silentFrames = 4096;
    auto fixture = [&](const String& name, float amplitude, bool pulse)
    {
        const auto file = directory.getChildFile(name + ".wav");
        auto writer = openWav(file, rate, 2, 32);
        requireReport(writer != nullptr, "cannot create float delivery fixture");
        AudioBuffer<float> stereo(2, frames);
        stereo.clear();
        for (int i = silentFrames; i < frames; ++i)
        {
            const auto p = MathConstants<double>::twoPi * i / rate;
            stereo.setSample(0, i, amplitude * float(std::sin(p * 997.)));
            stereo.setSample(1, i, amplitude * .8f * float(std::sin(p * 1501.)));
        }
        if (pulse) stereo.setSample(0, rate, 1.2f);
        requireReport(writer->writeFromAudioSampleBuffer(stereo, 0, frames), "cannot write delivery fixture");
        return file;
    };
    auto read = [](const File& file)
    {
        auto stream = file.createInputStream();
        return std::unique_ptr<AudioFormatReader>(WavAudioFormat().createReaderFor(stream.release(), true));
    };
    const std::unordered_map<String, String> cues{{"NumCuePoints", "1"}, {"Cue0Identifier", "1"},
        {"Cue0Offset", String(silentFrames)}, {"NumCueLabels", "1"}, {"CueLabel0Identifier", "1"},
        {"CueLabel0Text", "Program"}};
    const auto source = fixture("Clean", .16f, false);
    const auto floatFile = directory.getChildFile("Float delivery.wave");
    masterDelivery::Receipt clean;
    auto result = masterDelivery::write(source, floatFile, {-18., -1., 32, true}, cues, clean);
    requireReport(result.wasOk(), result.getErrorMessage());
    nearReport(clean.output.loudness.integrated, -18., .02, "delivered loudness");
    requireReport(clean.output.floatingPoint && clean.output.frames == frames && clean.output.sampleRate == rate &&
                  !clean.peakConstrained && !clean.settings.dither, "float output did not preserve format and extent");
    {
        const auto cue = read(floatFile);
        requireReport(cue && cue->metadataValues["Cue0Offset"] == String(silentFrames) &&
                      cue->metadataValues["CueLabel0Text"] == "Program", "delivery lost WAV cue metadata");
    }

    const auto transient = fixture("Spiky", .045f, true);
    const auto peakFile = directory.getChildFile("Peak limited.wav");
    masterDelivery::Receipt capped;
    result = masterDelivery::write(transient, peakFile, {-12., -1., 24, true}, {}, capped);
    requireReport(result.wasOk(), result.getErrorMessage());
    requireReport(capped.peakConstrained && capped.gainDb < 0. && capped.inputDbtp > .5f &&
                  capped.output.truePeakDbTP[0] <= -1.f && capped.output.truePeakDbTP[0] > -1.05f &&
                  capped.output.loudness.integrated < -20.f, "ceiling did not take priority over delivery loudness");
    {
        auto original = read(transient), delivered = read(peakFile);
        AudioBuffer<float> input(2, frames), output(2, frames);
        requireReport(original && delivered && original->read(input.getArrayOfWritePointers(), 2, 0, frames) &&
                      delivered->read(output.getArrayOfWritePointers(), 2, 0, frames), "cannot decode crest comparison");
        const auto gain = std::pow(10., capped.gainDb / 20.);
        double residual = 0.;
        for (int channel = 0; channel < 2; ++channel)
            for (int i = 0; i < frames; ++i)
                residual = std::max(residual, std::abs(output.getSample(channel, i) - input.getSample(channel, i) * gain));
        requireReport(residual < 2. / 8388608., "delivery changed dynamics beyond PCM quantization and dither");
    }
    const auto limitedFile = directory.getChildFile("Beacon delivery.wav");
    const auto limitedTarget = capped.output.loudness.integrated + 2.25;
    masterDelivery::Receipt limited;
    result = masterDelivery::write(transient, limitedFile, {limitedTarget, -1., 32, false, 3.}, cues, limited);
    requireReport(result.wasOk(), result.getErrorMessage());
    requireReport(!limited.peakConstrained && limited.peakReductionDb > 1. && limited.peakReductionDb <= 3. &&
                  limited.verifiedOutputDbtp <= -1.f && limited.output.frames == frames &&
                  limited.output.sampleRate == rate, "Beacon delivery missed its reduction, ceiling or frame limit");
    nearReport(limited.output.loudness.integrated, limitedTarget, .025, "Beacon delivery loudness");
    {
        auto original = read(transient), delivered = read(limitedFile);
        AudioBuffer<float> input(2, frames), output(2, frames);
        requireReport(original && delivered && delivered->metadataValues["Cue0Offset"] == String(silentFrames) &&
                      original->read(input.getArrayOfWritePointers(), 2, 0, frames) &&
                      delivered->read(output.getArrayOfWritePointers(), 2, 0, frames),
                      "could not reopen the aligned Beacon delivery with its cue");
        const auto gain = std::pow(10., limited.gainDb / 20.);
        nearReport(output.getSample(0, silentFrames), input.getSample(0, silentFrames) * gain, 2.e-7,
                   "latency-compensated onset");
        const auto impulseReduction = 20. * std::log10(input.getSample(0, rate) * gain / output.getSample(0, rate));
        requireReport(impulseReduction > 1. && impulseReduction <= limited.peakReductionDb + .0001 &&
                      std::abs(output.getSample(0, frames - 1)) > .001f, "Beacon lost the crest or final frames");
        double unlinked = 0.;
        for (int i = silentFrames; i < frames; ++i)
            unlinked = std::max(unlinked, std::abs(double(output.getSample(0, i)) * input.getSample(1, i) -
                                                   double(output.getSample(1, i)) * input.getSample(0, i)));
        requireReport(unlinked < 1.e-7, "Beacon delivery changed the stereo balance or alignment");
    }
    masterDelivery::Receipt strict;
    result = masterDelivery::write(transient, directory.getChildFile("Strict ceiling.wav"),
                                    {-12., -22., 24, true, .8}, {}, strict);
    requireReport(result.wasOk(), result.getErrorMessage());
    requireReport(strict.peakConstrained && strict.peakReductionDb > 0.f && strict.peakReductionDb <= .8 &&
                  strict.verifiedOutputDbtp <= -22.f && strict.output.frames == frames,
                  "strict peak reduction or a delivery ceiling below Beacon's knob range was not respected");

    {
        auto captured = std::make_shared<masterDelivery::AuditionSource>(cues);
        requireReport(captured->begin().wasOk() && transient.copyFileTo(captured->audio()) && captured->seal().wasOk(),
                      "Could not capture the audition's mastering source.");
        const auto raw = captured->audio();
        const auto sourceHash = SHA256(raw);
        auto first = std::make_shared<masterDelivery::Audition>(captured);
        masterDelivery::Audition second(captured);
        result = first->encode({limitedTarget, -1., 32, false, 3.});
        requireReport(result.wasOk(), result.getErrorMessage());
        result = second.encode({limitedTarget - 2.5, -1., 24, true});
        requireReport(result.wasOk(), result.getErrorMessage());
        auto auditionReader = read(first->audio());
        auto tunedReader = read(second.audio());
        requireReport(SHA256(raw) == sourceHash && SHA256(first->audio()) != SHA256(second.audio()) &&
                      first->measurements().verifiedOutputDbtp <= -1.f && auditionReader && tunedReader &&
                      auditionReader->lengthInSamples == tunedReader->lengthInSamples &&
                      auditionReader->metadataValues["CueLabel0Text"] == "Program",
                      "Retargeting changed the captured source, its duration or its cues.");
        auditionReader.reset();
        tunedReader.reset();
        const auto saved = directory.getChildFile("Saved from audition.wav");
        const auto staged = directory.getChildFile("Pending audition copy.wav");
        requireReport(first->stageVerifiedCopy(staged).wasOk() && publishNewFile(staged, saved) &&
                      SHA256(saved) == SHA256(first->audio()), "The saved WAV differs from the auditioned render.");
        requireReport(first->stageVerifiedCopy(saved).failed() && SHA256(saved) == SHA256(first->audio()),
                      "The audition replaced an existing delivery.");
        requireReport(second.audio().appendText("Modified outside the audition"), "Could not change the temporary WAV fixture.");
        requireReport(second.stageVerifiedCopy(staged).failed(), "A changed audition WAV entered publication.");
        requireReport(raw.appendText("External source edit"), "Could not change the source fixture.");
        {
            masterDelivery::Audition rejected(captured);
            requireReport(rejected.encode({}).failed(), "Another target accepted a changed mastering source.");
        }
        captured.reset();
        first.reset();
        requireReport(raw.existsAsFile(), "The captured source vanished while a tuned audition still used it.");
    }

    // The right channel contains a finite, alternating burst. At a half-sample offset its signs
    // all add in an ideal sinc reconstruction. The lightweight meter misses much of the crest.
    const auto edgeSource = directory.getChildFile("Band edge input.wav");
    constexpr int edge = 3*4096-1, radius = 48;
    auto halfSample = [](int offset) {
        const auto x = MathConstants<double>::pi * (.5-offset);
        return std::sin(x) / x;
    };
    {
        auto writer = openWav(edgeSource, rate, 2, 32);
        requireReport(writer != nullptr, "cannot create the band-edge fixture");
        AudioBuffer<float> audio(2, frames);
        audio.clear();
        for (int i = 0; i < frames; ++i)
            audio.setSample(0, i, float(.036*std::sin(MathConstants<double>::twoPi*997.*i/rate)));
        for (int i = 1-radius; i <= radius; ++i)
            audio.setSample(1, edge+i, float(std::copysign(.36, halfSample(i))));
        requireReport(writer->writeFromAudioSampleBuffer(audio, 0, frames), "cannot write the band-edge fixture");
    }
    const auto edgeTarget = directory.getChildFile("Band edge delivery.wav");
    masterDelivery::Receipt edgeReceipt;
    result = masterDelivery::write(edgeSource, edgeTarget, {-7.,-1.,32,false}, {}, edgeReceipt);
    requireReport(result.wasOk(), result.getErrorMessage());
    {
        auto decoder = read(edgeTarget);
        AudioBuffer<float> burst(2, 2*radius);
        requireReport(decoder && decoder->read(burst.getArrayOfWritePointers(), 2, edge+1-radius, 2*radius),
                      "cannot read the verified band-edge crest");
        double idealPeak = 0.;
        for (int i = 1-radius; i <= radius; ++i)
            idealPeak += burst.getSample(1, i+radius-1)*halfSample(i);
        const auto idealDbtp = 20.*std::log10(idealPeak);
        requireReport(edgeReceipt.peakConstrained && edgeReceipt.inputDbtp > 2.45f &&
                      edgeReceipt.output.truePeakDbTP[1] < -3.f &&
                      edgeReceipt.verifiedOutputDbtp <= -1.f && idealDbtp <= -.99 && idealDbtp > -1.08,
                      "long reconstruction did not protect the band-edge crest: " + String(idealDbtp, 4));
    }

    const auto faint = fixture("Below the gate", .00001f, false);
    const auto boosted = directory.getChildFile("Boosted.wav");
    masterDelivery::Receipt below;
    result = masterDelivery::write(faint, boosted, {-20., -2., 32, false}, {}, below);
    requireReport(result.wasOk(), result.getErrorMessage());
    requireReport(!std::isfinite(below.inputLufs) && below.gainDb > 60., "boost did not remeasure the absolute gate");
    nearReport(below.output.loudness.integrated, -20., .02, "boosted loudness");

    auto pcm = [&](const String& name, bool dither)
    {
        const auto output = directory.getChildFile(name + ".wav");
        masterDelivery::Receipt ignored;
        const auto pass = masterDelivery::write(source, output, {-18., -1., 16, dither}, {}, ignored);
        requireReport(pass.wasOk(), pass.getErrorMessage());
        auto decoder = read(output);
        requireReport(decoder != nullptr, "cannot open delivery PCM");
        return decoder;
    };
    AudioBuffer<float> noise(2, silentFrames), dry(2, silentFrames), again(2, silentFrames);
    requireReport(pcm("Dither", true)->read(noise.getArrayOfWritePointers(), 2, 0, silentFrames) &&
                  pcm("Plain", false)->read(dry.getArrayOfWritePointers(), 2, 0, silentFrames) &&
                  pcm("Repeat", true)->read(again.getArrayOfWritePointers(), 2, 0, silentFrames), "cannot decode dither fixture");
    noise.applyGain(32768.f);
    again.applyGain(32768.f);
    for (int channel = 0; channel < 2; ++channel)
    {
        nearReport(noise.getRMSLevel(channel, 0, silentFrames), .5, .04, "TPDF RMS in LSB");
        requireReport(dry.getMagnitude(channel, 0, silentFrames) == 0.f &&
                      std::equal(noise.getReadPointer(channel), noise.getReadPointer(channel) + silentFrames,
                                 again.getReadPointer(channel)), "PCM rounding or deterministic dither changed");
    }
    requireReport(!std::equal(noise.getReadPointer(0), noise.getReadPointer(0) + silentFrames,
                              noise.getReadPointer(1)), "dither channels share identical noise");

    masterDelivery::Settings parsed;
    requireReport(masterDelivery::readSettings("-14.2", ".", 24, true, parsed).failed() &&
                  masterDelivery::readSettings("+1", "-1", 24, true, parsed).failed() &&
                  masterDelivery::readSettings("-14", "-1", 24, true, parsed, "6.1").failed() &&
                  masterDelivery::readSettings("-14", "-1", 24, true, parsed, "2.25").wasOk() &&
                  parsed.maxPeakReductionDb == 2.25, "incorrect mastering settings validation");
    auto cancelled = directory.getChildFile("Canceled.wav");
    requireReport(masterDelivery::write(source, cancelled, {}, {}, clean, [] { return true; }).failed() &&
                  !cancelled.exists() && clean.output.file == floatFile &&
                  masterDelivery::write(source, floatFile, {}, {}, clean).failed(), "failed delivery changed a file or receipt");

    const auto settingsFile = directory.getChildFile("Delivery variants.json");
    requireReport(settingsFile.replaceWithText(R"([
        {"name":"Float reference","targetLufs":-18,"ceilingDbtp":-1,"bits":32,"dither":true,"maxPeakReductionDb":2.5},
        {"name":"PCM print","targetLufs":-20,"ceilingDbtp":-2,"bits":16,"dither":true}
    ])"), "cannot write variant fixture");
    std::vector<masterDelivery::Variant> variants;
    result = masterDelivery::readVariants(settingsFile, variants);
    requireReport(result.wasOk() && variants.size() == 2, result.getErrorMessage());
    const auto folder = directory.getChildFile("Master variants");
    masterDelivery::BatchReceipt batch;
    result = masterDelivery::writeVariants(source, folder, variants, cues, batch);
    requireReport(result.wasOk() && batch.outputs.size() == 2, result.getErrorMessage());
    const auto receipt = JSON::parse(folder.getChildFile("Master variants.json"));
    requireReport(bool(receipt["sameRenderPass"]) && int64(receipt["frames"]) == frames &&
                  receipt["masters"].getArray() && receipt["masters"].getArray()->size() == 2,
                  "batch manifest omitted common frame bounds or individual settings");
    requireReport(double(receipt["masters"][0]["maxPeakReductionDb"]) == 2.5 &&
                  float(receipt["masters"][0]["peakReductionDb"]) == 0.f &&
                  batch.outputs[0].peakReductionDb == 0.f, "an achievable target used needless limiting");
    for (size_t index = 0; index < variants.size(); ++index)
    {
        const auto &master = batch.outputs[index];
        const auto decoded = read(master.output.file);
        requireReport(decoded && decoded->lengthInSamples == frames && decoded->sampleRate == rate &&
                      int(decoded->bitsPerSample) == variants[index].settings.bits &&
                      decoded->metadataValues["Cue0Offset"] == String(silentFrames) &&
                      master.verifiedOutputDbtp <= variants[index].settings.ceilingDbtp,
                      "batch WAV lost its format, cue, alignment or verified peak ceiling");
        nearReport(master.output.loudness.integrated, variants[index].settings.targetLufs, .02, "batch loudness");
    }
    MemoryBlock single, batched;
    requireReport(floatFile.loadFileAsData(single) && batch.outputs[0].output.file.loadFileAsData(batched) && single == batched,
                  "batch float output differs from the same single delivery");
    const auto interrupted = directory.getChildFile("Interrupted batch");
    bool firstWritten = false;
    const auto stopAfterFirst = [&] {
        for (const auto &staging : directory.findChildFiles(File::findDirectories, false, ".pending-masters-*"))
            if (staging.getChildFile("Float reference.wav").existsAsFile()) return firstWritten = true;
        return false;
    };
    requireReport(masterDelivery::writeVariants(source, interrupted, variants, cues, batch, stopAfterFirst).failed() &&
                  firstWritten && !interrupted.exists() && batch.outputs[0].output.file.getParentDirectory() == folder &&
                  directory.findChildFiles(File::findDirectories, false, ".pending-masters-*").isEmpty(),
                  "late cancellation exposed a partial master folder or changed the prior batch receipt");
    requireReport(masterDelivery::writeVariants(source, folder, variants, cues, batch).failed(),
                  "variant export replaced an existing master folder");
    variants[1].name = "Float REFERENCE";
    requireReport(masterDelivery::validateVariants(variants).failed(), "case-folded duplicate master names were accepted");
    variants[1].name = "../Escape";
    requireReport(masterDelivery::validateVariants(variants).failed(), "variant filename escaped its destination");
}
} // namespace studio
