#include "SamplerSlices.h"
#include "../AI/Lyria.h"
#include "../../Plugins/Meridian.h"
#include <algorithm>
#include <cmath>
#include <limits>
#include <map>
#include <juce_cryptography/juce_cryptography.h>

namespace studio::samplerSlices
{
namespace
{
using namespace juce;
using Frame = std::int64_t;
using Page = std::vector<Range<Frame>>;
Result aborted() { return Result::fail("Slice preparation canceled."); }
bool stopped(const Cancel &f) { return f && f(); }
struct Source
{
    AudioFormatManager formats;
    std::unique_ptr<AudioFormatReader> reader;
    explicit Source(const File &f)
    {
        formats.registerBasicFormats();
        reader.reset(formats.createReaderFor(f));
    }
    bool valid() const
    {
        return reader && reader->lengthInSamples > 0 &&
               (reader->numChannels == 1 || reader->numChannels == 2) && std::isfinite(reader->sampleRate) &&
               reader->sampleRate >= 8000 && reader->sampleRate <= 384000;
    }
};
class CheckedInput final : public InputStream
{
  public:
    CheckedInput(const File &f, const Cancel &c) : in(f), cancel(c) {}
    int64 getTotalLength() override { return in.getTotalLength(); }
    int64 getPosition() override { return in.getPosition(); }
    bool setPosition(int64 at) override { return in.setPosition(at); }
    bool isExhausted() override { return stop || in.isExhausted(); }
    int read(void *dest, int n) override
    {
        if (stopped(cancel))
        {
            stop = true;
            return 0;
        }
        return in.read(dest, n);
    }
    FileInputStream in;
    const Cancel &cancel;
    bool stop = false;
};
Result identify(const File &f, String &result, const Cancel &cancel)
{
    CheckedInput in(f, cancel);
    if (!in.in.openedOk() || in.getTotalLength() <= 0)
        return Result::fail("Cannot read the printed source.");
    const auto bytes = in.getTotalLength();
    BufferedInputStream blocks(in, 65536);
    auto sha = SHA256(blocks, bytes).toHexString();
    if (in.stop || stopped(cancel))
        return aborted();
    if (blocks.getPosition() != bytes || f.getSize() != bytes)
        return Result::fail("The printed source changed.");
    result = sha;
    return Result::ok();
}
struct PrintStamp
{
    explicit PrintStamp(const File& file)
        : size(file.getSize()), modified(file.getLastModificationTime()), id(file.getFileIdentifier()) {}
    bool matches(const File& file) const
    {
        return file.existsAsFile() && !file.isSymbolicLink() && file.getSize() == size &&
               file.getLastModificationTime() == modified && file.getFileIdentifier() == id;
    }
    int64 size;
    Time modified;
    uint64 id;
};
Result verifyPrinted(const File& file, const Source& source, const Plan& plan, const Cancel& cancel)
{
    if (file.isSymbolicLink() || !source.valid() || source.reader->sampleRate != plan.rate ||
        source.reader->lengthInSamples != plan.frames || int(source.reader->numChannels) != plan.channels)
        return Result::fail("The printed source or its audio format changed.");
    String hash;
    if (auto result = identify(file, hash, cancel); result.failed()) return result;
    return hash == plan.sourceSHA256 ? Result::ok() : Result::fail("The printed source changed. Review its current audio.");
}
bool insidePrinted(const Plan& plan, Range<int64> frames)
{
    return !frames.isEmpty() && frames.getStart() >= 0 && frames.getEnd() <= plan.frames;
}
Result instrumentCancelled() { return Result::fail("Instrument preparation canceled."); }

Result loadSelectedSample(const File& file, const Plan& plan, Range<int64> frames, const String& name,
                          std::shared_ptr<const meridian::Sample>& output, const Cancel& cancel)
{
    if (!insidePrinted(plan, frames))
        return Result::fail("Choose a nonempty instrument range inside the printed source.");
    const PrintStamp stamp(file);
    Source source(file);
    if (auto result = verifyPrinted(file, source, plan, cancel); result.failed()) return result;
    if (frames.getLength() > int64(meridian::maxPcmBytes / (sizeof(float) * unsigned(plan.channels))))
        return Result::fail("Select a shorter range within Meridian's 48 MiB sample limit.");
    const auto count = int(frames.getLength());
    auto sample = std::make_shared<meridian::Sample>();
    sample->name = name;
    sample->sampleRate = plan.rate;
    sample->pcm.setSize(plan.channels, count);
    for (int at = 0; at < count; at += 65536)
    {
        if (stopped(cancel)) return instrumentCancelled();
        const auto block = std::min(65536, count - at);
        if (!source.reader->read(&sample->pcm, at, block, frames.getStart() + at, true, true))
            return Result::fail("Could not read the selected source frames.");
    }
    if (!stamp.matches(file)) return Result::fail("The printed source changed while building the instrument.");
    output = std::move(sample);
    return Result::ok();
}

void setSamplerParameter(meridian::Processor& sampler, const char* id, float value)
{
    auto* parameter = sampler.state.getParameter(id);
    parameter->setValueNotifyingHost(parameter->convertTo0to1(value));
}

Result playableTrack(meridian::Processor& sampler, const String& label, Track& output)
{
    setSamplerParameter(sampler, "masterGain", 0.f);
    MemoryBlock state;
    sampler.getStateInformation(state);
    if (auto result = meridian::validateState(state.getData(), state.getSize()); result.failed()) return result;
    auto track = makeTrack("midi", label, 0);
    track.instrument = "meridian";
    track.instrumentPlugin.identifier = "meridian";
    track.instrumentPlugin.state = state.toBase64Encoding();
    track.gain = 1.f;
    output = std::move(track);
    return Result::ok();
}

String sampleDigest(const meridian::Sample& sample)
{
    MemoryOutputStream data;
    data.writeDouble(sample.sampleRate);
    data.writeInt(sample.pcm.getNumChannels());
    data.writeInt(sample.pcm.getNumSamples());
    for (int channel = 0; channel < sample.pcm.getNumChannels(); ++channel)
    {
        const auto hash = SHA256(sample.pcm.getReadPointer(channel), size_t(sample.pcm.getNumSamples()) * sizeof(float)).getRawData();
        data.write(hash.getData(), hash.getSize());
    }
    return SHA256(data.getData(), data.getDataSize()).toHexString();
}
Result validMarks(const Plan &p, const std::vector<Frame> &marks)
{
    if (p.frames < 1 || (p.channels != 1 && p.channels != 2) || !std::isfinite(p.rate) || p.rate < 8000 ||
        p.rate > 384000 || !std::isfinite(p.startBeat) || !std::isfinite(p.endBeat) || p.startBeat < 0 ||
        p.endBeat <= p.startBeat || marks.size() < 2 || marks.size() > maxSlices + 1 || marks.front() != 0 ||
        marks.back() != p.frames)
        return Result::fail("Use between 1 and 1,024 slices with both source endpoints.");
    for (size_t i = 1; i < marks.size(); ++i)
        if (marks[i] <= marks[i - 1])
            return Result::fail("Each slice must contain at least one sample frame.");
    return Result::ok();
}
Result pages(const Plan &plan, std::vector<Page> &out)
{
    if (auto r = validMarks(plan, plan.boundaries); r.failed())
        return r;
    const Frame maximum = Frame(meridian::maxPcmBytes / (4u * unsigned(plan.channels)));
    size_t count = 0;
    std::vector<Page> pages;
    for (size_t i = 1; i < plan.boundaries.size(); ++i)
    {
        const Frame end = plan.boundaries[i];
        for (Frame at = plan.boundaries[i - 1]; at < end;)
        {
            const auto last = std::min(end, at + (plan.frames <= maximum ? maximum : maximum - 2048));
            if (pages.empty() || pages.back().size() == meridian::padCount ||
                std::min(plan.frames, last + 1024) -
                        std::max<Frame>(0, pages.back().front().getStart() - 1024) >
                    maximum)
                pages.emplace_back();
            if (++count > maxSlices)
                return Result::fail("Source size and slice count require more than 1,024 pads.");
            pages.back().emplace_back(at, last);
            at = last;
        }
    }
    out = std::move(pages);
    return Result::ok();
}
bool matchesClock(const Plan &p, const ConductorMap &map)
{
    auto expected = map.beatToFrame(p.endBeat, p.rate) - map.beatToFrame(p.startBeat, p.rate);
    return expected > 0 && std::abs(expected - p.frames) <= 1;
}
struct Attack
{
    Frame at;
    double prominence;
};
Result detect(AudioFormatReader &source, std::vector<Attack> &result, const Cancel &cancel)
{
    // Compare both energy and bright edges against the recent local programme. Squaring each
    // channel before summing also catches strongly panned and opposite-polarity transients.
    const int hop = std::clamp(int(std::round(source.sampleRate * .002)), 16, 768), block = hop * 32;
    AudioBuffer<float> audio(int(source.numChannels), block);
    double recent = .00035, bright = .00012;
    std::array<float, 2> last{};
    std::vector<Attack> events;
    const auto separation = Frame(std::round(source.sampleRate * .024));
    for (Frame at = 0; at < source.lengthInSamples; at += block)
    {
        if (stopped(cancel))
            return aborted();
        int n = int(std::min<Frame>(block, source.lengthInSamples - at));
        if (!source.read(&audio, 0, n, at, true, true))
            return Result::fail("Could not read all frames from the printed source.");
        for (int offset = 0; offset < n; offset += hop)
        {
            int len = std::min(hop, n - offset), first = -1;
            double sum = 0, edge = 0, peak = 0;
            for (int j = 0; j < len; ++j)
                for (int c = 0; c < int(source.numChannels); ++c)
                {
                    float x = audio.getSample(c, offset + j);
                    if (!std::isfinite(x))
                        return Result::fail("The printed source contains non-finite PCM.");
                    double d = double(x) - last[size_t(c)];
                    last[size_t(c)] = x;
                    sum += double(x) * x;
                    edge += d * d;
                    peak = std::max(peak, std::abs(double(x)));
                    if (first < 0 && (std::abs(x) > std::max(.0004, recent * 1.45) ||
                                      std::abs(d) > std::max(.0003, bright * 2.35)))
                        first = j;
                }
            const double samples = double(len) * source.numChannels, rms = std::sqrt(sum / samples),
                         hf = std::sqrt(edge / samples);
            const double prominence =
                std::max(std::log1p(rms / (.0003 + recent)), .87 * std::log1p(hf / (.0002 + bright)));
            if (first >= 0 && peak > .001 && prominence > 1.08)
            {
                auto pos = at + offset + first;
                if (events.empty() || pos - events.back().at >= separation)
                {
                    if (events.size() >= 131072)
                        return Result::fail("This recording has too many transient candidates.");
                    events.push_back({pos, prominence});
                }
                else
                    events.back().prominence = std::max(events.back().prominence, prominence);
            }
            recent += (rms > recent ? .30 : .055) * (rms - recent);
            bright += (hf > bright ? .28 : .05) * (hf - bright);
        }
    }
    result = std::move(events);
    return Result::ok();
}
} // namespace
Result inspectPrinted(const File& file, const ConductorMap& map, double startBeat, double endBeat,
                       Plan& output, const Cancel& cancel)
{
    const PrintStamp stamp(file);
    Source source(file);
    if (!source.valid() || file.isSymbolicLink())
        return Result::fail("Choose a readable mono or stereo 8 to 384 kHz print.");
    Plan plan;
    plan.rate = source.reader->sampleRate;
    plan.channels = int(source.reader->numChannels);
    plan.frames = source.reader->lengthInSamples;
    plan.startBeat = startBeat;
    plan.endBeat = endBeat;
    if (!std::isfinite(startBeat) || !std::isfinite(endBeat) || startBeat < 0. || endBeat <= startBeat ||
        endBeat > map.barStart(maxProjectBars) || !matchesClock(plan, map))
        return Result::fail("Printed source length differs from the selected musical range.");
    if (auto result = identify(file, plan.sourceSHA256, cancel); result.failed()) return result;
    if (!stamp.matches(file)) return Result::fail("The printed source changed during preparation.");
    plan.boundaries = {0, plan.frames};
    output = std::move(plan);
    return Result::ok();
}

Result estimateChromaticPitch(const File& file, const Plan& plan, Range<int64> frames,
                              lyria::PartTuningReview& output, const Cancel& cancel)
{
    if (!insidePrinted(plan, frames)) return Result::fail("Choose a nonempty range inside the printed source.");
    const PrintStamp stamp(file);
    Source source(file);
    if (auto result = verifyPrinted(file, source, plan, cancel); result.failed()) return result;
    lyria::PartTuningReview review;
    if (auto result = lyria::reviewAudioTuning(*source.reader, frames, review, cancel); result.failed()) return result;
    if (stopped(cancel)) return Result::fail("Tuning scan canceled.");
    if (!stamp.matches(file)) return Result::fail("The printed source changed during the tuning scan.");
    output = review;
    return Result::ok();
}

Result findChromaticLoop(const File& file, const Plan& plan, Range<int64> selected, ChromaticLoop& output, const Cancel& cancel)
{
    if (!insidePrinted(plan, selected)) return Result::fail("Choose a valid source range for the sustain loop.");
    const PrintStamp stamp(file);
    Source source(file);
    if (auto result = verifyPrinted(file, source, plan, cancel); result.failed()) return result;
    const auto length = std::min(selected.getLength(), int64(std::llround(plan.rate * .88)));
    const auto inset = std::min(length / 7, int64(std::llround(plan.rate * .055)));
    const auto sustain = Range<int64>{selected.getStart() + inset, selected.getStart() + length - inset};
    lyria::PartTuningReview pitch;
    if (auto result = lyria::reviewAudioTuning(*source.reader, sustain, pitch, cancel); result.failed()) return result;
    const double period = plan.rate / pitch.frequencyHz;
    const int count = int(sustain.getLength());
    AudioBuffer<float> audio(plan.channels, count);
    if (!source.reader->read(&audio, 0, count, sustain.getStart(), true, true))
        return Result::fail("Could not read the sustain range.");

    const int desired = jlimit(3, 128, roundToInt(plan.rate * .115 / period));
    const int crossfade = jmax(4, jmin(roundToInt(.75 * period), roundToInt(.018 * plan.rate)));
    const int probe = crossfade + roundToInt(period * .5);
    const int stride = jmax(1, probe / 96);
    double best = std::numeric_limits<double>::infinity();
    int bestStart = -1, bestPeriod = 0;
    for (int cycle = jmax(3, desired - 2); cycle <= desired + 2; ++cycle)
    {
        const int nominal = roundToInt(cycle * period);
        const int margin = jmax(2, roundToInt(nominal * .012));
        const int latest = jmin(roundToInt(.39 * plan.rate), count - nominal - margin - probe);
        if (latest < 0) continue;
        for (int candidate = 0; candidate <= 14; ++candidate)
        {
            if (stopped(cancel)) return instrumentCancelled();
            const int start = latest * candidate / 14;
            for (int lag = nominal - margin; lag <= nominal + margin; ++lag)
            {
                if (lag <= crossfade * 2) continue;
                double energy = 0., residual = 0.;
                for (int ch = 0; ch < audio.getNumChannels(); ++ch)
                {
                    const auto* samples = audio.getReadPointer(ch);
                    for (int frame = 0; frame < probe; frame += stride)
                    {
                        const double a = samples[start + frame], b = samples[start + frame + lag];
                        energy += a * a + b * b;
                        residual += (a - b) * (a - b);
                    }
                }
                if (energy < probe / double(stride) * 1.e-5 || !std::isfinite(residual)) continue;
                const auto score = residual / energy + .001 * candidate / 14.;
                if (score < best) { best = score; bestStart = start; bestPeriod = lag; }
            }
        }
    }
    if (!stamp.matches(file)) return Result::fail("The printed source changed while finding the loop.");
    if (bestStart < 0 || best > .055)
        return Result::fail("No smooth sustain loop found. Select a steady part of the note.");
    const auto start = sustain.getStart() + bestStart;
    output = {{start, start + bestPeriod + crossfade}, crossfade};
    return Result::ok();
}

namespace
{
Result prepareChromaticSampler(meridian::Processor& sampler, const File& file, const Plan& plan,
                              const ChromaticSettings& settings, const String& label, const Cancel& cancel)
{
    if (!insidePrinted(plan, settings.frames))
        return Result::fail("Choose a nonempty instrument range inside the printed source.");
    if (!isPositiveAndBelow(settings.rootMidi, 128))
        return Result::fail("Choose a root MIDI note from 0 to 127.");
    if (!std::isfinite(settings.fineCents) || std::abs(settings.fineCents) > 2400.)
        return Result::fail("Choose a tuning adjustment from -2400 to +2400 cents.");
    std::optional<meridian::SustainLoop> loop;
    if (settings.loop)
    {
        const auto& choice = *settings.loop;
        if (!settings.frames.contains(choice.frames) || choice.frames.isEmpty() ||
            choice.crossfadeFrames <= 0 || choice.crossfadeFrames > (choice.frames.getLength() - 1) / 2 ||
            settings.frames.getLength() > std::numeric_limits<int>::max())
            return Result::fail("Choose a sustain loop with a short crossfade inside the sample selection.");
        loop = meridian::SustainLoop{int(choice.frames.getStart() - settings.frames.getStart()),
                                     int(choice.frames.getEnd() - settings.frames.getStart()), choice.crossfadeFrames};
    }
    std::shared_ptr<const meridian::Sample> sample;
    if (auto result = loadSelectedSample(file, plan, settings.frames, label, sample, cancel); result.failed()) return result;
    meridian::Kit kit;
    kit.name = label;
    kit.pads.front().name = label;
    kit.pads.front().layers.push_back({sample, 1, 127, 0, sample->pcm.getNumSamples()});
    kit.pads.front().layers.back().loop = loop;
    if (auto result = sampler.setKit(std::move(kit)); result.failed()) return result;
    meridian::PadSettings pad;
    pad.tune = float(std::round(settings.fineCents) / 100.);
    pad.gate = true;
    sampler.setPadSettings(0, pad);
    setSamplerParameter(sampler, "keyboardMode", 1.f);
    setSamplerParameter(sampler, "sourcePad", 0.f);
    setSamplerParameter(sampler, "rootNote", float(settings.rootMidi));
    setSamplerParameter(sampler, "masterGain", 0.f);
    return Result::ok();
}
} // namespace

Result buildChromaticTrack(const File& file, const Plan& plan, const ChromaticSettings& settings,
                           const String& name, Track& output, const Cancel& cancel)
{
    const PrintStamp stamp(file);
    auto label = name.trim().substring(0, 80);
    if (label.isEmpty()) label = "Chromatic sample";
    meridian::Processor sampler;
    if (auto prepared = prepareChromaticSampler(sampler, file, plan, settings, label, cancel); prepared.failed()) return prepared;
    Track track;
    if (auto result = playableTrack(sampler, label, track); result.failed()) return result;
    if (stopped(cancel)) return instrumentCancelled();
    if (!stamp.matches(file)) return Result::fail("The printed source changed while building the instrument.");
    output = std::move(track);
    return Result::ok();
}

Result renderChromaticNote(const File& file, const Plan& plan, const ChromaticSettings& settings, int note,
                            double rate, const File& target, const Cancel& cancel)
{
    if (!isPositiveAndBelow(note, 128) || !std::isfinite(rate) || rate < 8000. || rate > 384000.)
        return Result::fail("Choose a valid MIDI note and audio output for audition.");
    if (target == File{} || target.exists() || target.isSymbolicLink())
        return Result::fail("Could not reserve a new audition file.");
    meridian::Processor sampler;
    if (auto prepared = prepareChromaticSampler(sampler, file, plan, settings, "Chromatic audition", cancel); prepared.failed())
        return prepared;
    constexpr int block = 512;
    sampler.prepareToPlay(rate, block);
    std::unique_ptr<OutputStream> stream = target.createOutputStream();
    auto writer = WavAudioFormat().createWriterFor(stream, AudioFormatWriterOptions().withSampleRate(rate)
        .withNumChannels(2).withBitsPerSample(32).withSampleFormat(AudioFormatWriterOptions::SampleFormat::floatingPoint));
    if (!writer) return Result::fail("Could not write the audition audio.");
    const int releaseAt = roundToInt(rate * 1.35), duration = releaseAt + roundToInt(rate * .15);
    AudioBuffer<float> buffer(2, block);
    MidiBuffer midi;
    for (int start = 0; start < duration; start += block)
    {
        if (stopped(cancel)) return instrumentCancelled();
        midi.clear();
        if (start == 0) midi.addEvent(MidiMessage::noteOn(1, note, uint8(100)), 0);
        if (releaseAt >= start && releaseAt < start + block) midi.addEvent(MidiMessage::noteOff(1, note), releaseAt - start);
        buffer.clear();
        sampler.processBlock(buffer, midi);
        if (!writer->writeFromAudioSampleBuffer(buffer, 0, jmin(block, duration - start)))
            return Result::fail("Could not write the audition audio.");
    }
    return writer->flush() ? Result::ok() : Result::fail("Could not finish the audition audio.");
}

Result buildPadKitTrack(const std::vector<PadSample>& samples, const String& name, Track& output, const Cancel& cancel)
{
    static_assert(maxKitPads == meridian::padCount);
    if (samples.empty() || samples.size() > maxKitPads)
        return Result::fail("Choose between 1 and 16 pads for the kit.");
    if (stopped(cancel)) return instrumentCancelled();
    auto title = name.trim().substring(0, 80);
    if (title.isEmpty()) title = "Meridian kit";
    meridian::Kit kit;
    kit.name = title;
    std::map<String, std::shared_ptr<const meridian::Sample>> unique;
    std::vector<PrintStamp> stamps;
    stamps.reserve(samples.size());
    for (const auto& input : samples) stamps.emplace_back(input.printed);
    size_t pcmBytes = 0;
    for (size_t i = 0; i < samples.size(); ++i)
    {
        const auto& input = samples[i];
        auto label = input.name.trim().substring(0, 80);
        if (label.isEmpty()) label = "Pad " + String(int(i + 1));
        std::shared_ptr<const meridian::Sample> sample;
        if (auto result = loadSelectedSample(input.printed, input.plan, input.frames, label, sample, cancel); result.failed())
            return Result::fail("Pad " + String(int(i + 1)) + ". " + result.getErrorMessage());
        auto [asset, added] = unique.try_emplace(sampleDigest(*sample), sample);
        if (added)
        {
            pcmBytes += size_t(sample->pcm.getNumChannels()) * size_t(sample->pcm.getNumSamples()) * sizeof(float);
            if (pcmBytes > meridian::maxPcmBytes)
                return Result::fail("The selected pad samples exceed Meridian's 48 MiB kit limit. Trim or remove a pad.");
        }
        auto& pad = kit.pads[i];
        pad.name = label;
        pad.layers.push_back({asset->second, 1, 127, 0, asset->second->pcm.getNumSamples()});
    }
    meridian::Processor sampler;
    if (auto result = sampler.setKit(std::move(kit)); result.failed()) return result;
    for (int pad = 0; pad < int(samples.size()); ++pad) sampler.setPadSettings(pad, {});
    setSamplerParameter(sampler, "keyboardMode", 0.f);
    Track track;
    if (auto result = playableTrack(sampler, title, track); result.failed()) return result;
    if (stopped(cancel)) return instrumentCancelled();
    for (size_t i = 0; i < samples.size(); ++i)
        if (!stamps[i].matches(samples[i].printed)) return Result::fail("A printed pad source changed while building the kit.");
    output = std::move(track);
    return Result::ok();
}

Result analyse(const File &file, const ConductorMap &map, double startBeat, double endBeat, Options options,
               Plan &dest, const Cancel &cancel)
{
    Source source(file);
    if (!source.valid())
        return Result::fail(juce::String::fromUTF8(u8"Choose a readable stereo or mono 8–384 kHz source."));
    Plan p;
    p.rate = source.reader->sampleRate;
    p.channels = int(source.reader->numChannels);
    p.frames = source.reader->lengthInSamples;
    p.startBeat = startBeat;
    p.endBeat = endBeat;
    if (!std::isfinite(startBeat) || !std::isfinite(endBeat) || startBeat < 0 || endBeat <= startBeat ||
        !matchesClock(p, map))
        return Result::fail("Printed source length differs from the selected musical range.");
    if (!std::isfinite(options.sensitivity) || options.sensitivity < 0 || options.sensitivity > 1)
        return Result::fail("Choose a transient sensitivity from zero to one.");
    if (options.mode == Mode::even &&
        (options.divisions < 1 || options.divisions > maxSlices || options.divisions > p.frames))
        return Result::fail("Choose a supported number of even slices.");
    if (options.mode == Mode::grid && (!std::isfinite(options.gridBeats) || options.gridBeats <= 0. ||
                                       (endBeat - startBeat) / options.gridBeats > maxSlices))
        return Result::fail("Choose a grid with at most 1,024 intervals.");
    const auto stamp = file.getLastModificationTime();
    const auto id = file.getFileIdentifier();
    if (auto r = identify(file, p.sourceSHA256, cancel); r.failed())
        return r;
    std::vector<Attack> attacks;
    if (auto r = detect(*source.reader, attacks, cancel); r.failed())
        return r;
    p.boundaries.push_back(0);
    for (auto a : attacks)
        if (a.at > 0 && a.at < p.frames)
        {
            p.transients.push_back(a.at);
            if (options.mode == Mode::transients && a.prominence >= 2.68 - 1.6 * options.sensitivity)
                p.boundaries.push_back(a.at);
        }
    if (options.mode == Mode::even)
        for (int i = 1; i < options.divisions; ++i)
            p.boundaries.push_back(Frame(std::llround(double(p.frames) * i / options.divisions)));
    if (options.mode == Mode::grid)
    {
        const auto origin = map.beatToFrame(startBeat, p.rate);
        for (int i = 1; i <= maxSlices; ++i)
        {
            const double next = startBeat + options.gridBeats * i;
            if (next >= endBeat)
                break;
            const auto at = map.beatToFrame(next, p.rate) - origin;
            if (at > p.boundaries.back() && at < p.frames)
                p.boundaries.push_back(at);
        }
    }
    p.boundaries.push_back(p.frames);
    if (auto r = validMarks(p, p.boundaries); r.failed())
        return r;
    if (file.getLastModificationTime() != stamp || file.getFileIdentifier() != id)
        return Result::fail("The source changed during analysis.");
    if (stopped(cancel))
        return aborted();
    dest = std::move(p);
    return Result::ok();
}
Result setBoundaries(Plan &p, std::vector<Frame> markers)
{
    if (auto r = validMarks(p, markers); r.failed())
        return r;
    p.boundaries = std::move(markers);
    return Result::ok();
}
Result layout(const Plan &p, Layout &output)
{
    std::vector<Page> split;
    if (auto r = pages(p, split); r.failed())
        return r;
    Layout out;
    out.tracks = int(split.size());
    for (auto &page : split)
        out.pads += int(page.size());
    output = out;
    return Result::ok();
}
Result buildTracks(const File &file, const ConductorMap &map, const Plan &p, const String &name,
                   std::vector<Track> &result, const Cancel &cancel)
{
    std::vector<Page> split;
    if (auto r = pages(p, split); r.failed())
        return r;
    Source src(file);
    if (!src.valid() || src.reader->sampleRate != p.rate || src.reader->lengthInSamples != p.frames ||
        int(src.reader->numChannels) != p.channels || !matchesClock(p, map))
        return Result::fail("The printed source or its musical duration changed.");
    String hash;
    if (auto r = identify(file, hash, cancel); r.failed())
        return r;
    if (hash != p.sourceSHA256)
        return Result::fail("The printed source differs from the analyzed audio.");
    const auto stamp = file.getLastModificationTime();
    const auto id = file.getFileIdentifier();
    const auto origin = map.beatToFrame(p.startBeat, p.rate);
    auto beat = [&](Frame f)
    {
        return f == 0 ? p.startBeat : f == p.frames ? p.endBeat : map.frameToBeat(origin + f, p.rate);
    };
    auto title = name.trim().substring(0, 80);
    if (title.isEmpty())
        title = "Sliced audio";
    meridian::Processor sampler;
    meridian::PadSettings defaults;
    defaults.velocity = 0;
    defaults.attack = 0;
    defaults.sustain = 100;
    defaults.gain = 0;
    auto *master = sampler.state.getParameter("masterGain");
    master->setValueNotifyingHost(master->convertTo0to1(0));
    for (int i = 0; i < meridian::padCount; ++i)
        sampler.setPadSettings(i, defaults);
    std::vector<Track> tracks;
    int count = 0;
    for (auto &page : split)
    {
        auto sample = std::make_shared<meridian::Sample>();
        sample->name = file.getFileNameWithoutExtension().substring(0, 100);
        sample->sampleRate = p.rate;
        const auto first = page.front().getStart(), last = page.back().getEnd();
        const auto bufferFirst = std::max<Frame>(0, first - 1024), bufferLast = std::min(p.frames, last + 1024);
        int n = int(bufferLast - bufferFirst);
        sample->pcm.setSize(p.channels, n);
        for (int at = 0; at < n; at += 65536)
        {
            if (stopped(cancel))
                return aborted();
            int block = std::min(65536, n - at);
            if (!src.reader->read(&sample->pcm, at, block, bufferFirst + at, true, true))
                return Result::fail("Could not embed the full slice page.");
        }
        auto suffix = split.size() > 1 ? " / " + String(int(tracks.size() + 1)) : String{};
        auto track = makeTrack("midi", title + suffix, int(tracks.size()));
        track.instrument = "meridian";
        track.instrumentPlugin.identifier = "meridian";
        track.gain = 1;
        Clip clip;
        clip.beat = beat(first);
        clip.length = beat(last) - clip.beat;
        clip.name = title + " slices" + suffix;
        meridian::Kit kit;
        kit.name = title + suffix;
        for (int i = 0; i < int(page.size()); ++i)
        {
            const auto slice = page[size_t(i)];
            auto &pad = kit.pads[size_t(i)];
            pad.name = "Slice " + String(++count);
            pad.layers.push_back(
                {sample, 1, 127, int(slice.getStart() - bufferFirst), int(slice.getEnd() - bufferFirst)});
            const auto on = beat(slice.getStart()), off = beat(slice.getEnd());
            auto &layer = pad.layers.back();
            layer.clock = meridian::SliceClock{bufferFirst,           map.beatToSeconds(p.startBeat),
                                               map.beatToSeconds(on), map.beatToSeconds(off),
                                               layer.startFrame,      layer.endFrame};
            if (!(off > on))
                return Result::fail("Two slice positions cannot be distinguished on this conductor map.");
            clip.notes.push_back({meridian::firstNote + i, on - clip.beat, off - on, 1.f});
        }
        if (auto r = sampler.setKit(std::move(kit)); r.failed())
            return r;
        MemoryBlock state;
        sampler.getStateInformation(state);
        track.instrumentPlugin.state = state.toBase64Encoding();
        track.clips.push_back(std::move(clip));
        tracks.push_back(std::move(track));
    }
    if (stopped(cancel))
        return aborted();
    if (file.getLastModificationTime() != stamp || file.getFileIdentifier() != id)
        return Result::fail("The printed source changed while collecting slices.");
    result = std::move(tracks);
    return Result::ok();
}
} // namespace studio::samplerSlices
