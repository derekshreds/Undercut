#include "RenderAnalysis.h"
#include "RenderLayout.h"
#include <juce_events/juce_events.h>
#include "../../Plugins/TruePeak8x.h"
#include <algorithm>
#include <cmath>
#include <limits>

namespace studio
{
namespace
{
float amplitudeDb(float peak)
{
    return peak > 0.f ? 20.f * std::log10(peak) : LoudnessMeter::unavailable;
}
juce::String level(float v, const char *unit)
{
    return std::isfinite(v) ? juce::String(std::abs(v) < .005f ? 0.f : v, 2) + " " + unit
                            : juce::String::fromUTF8("—");
}
juce::String peakText(float value, const char *unit)
{
    return value == LoudnessMeter::unavailable ? juce::String::fromUTF8("−∞") + " " + unit : level(value, unit);
}

int waveCodeBits(const juce::File& file, unsigned containerBits)
{
    using namespace juce;
    FileInputStream in(file);
    char header[12];
    if (!in.openedOk() || in.read(header, 12) != 12 ||
        (std::memcmp(header, "RIFF", 4) && std::memcmp(header, "RF64", 4)) ||
        std::memcmp(header + 8, "WAVE", 4))
        return 0;
    for (char chunk[8]; in.read(chunk, 8) == 8;)
    {
        const auto bytes = int64(ByteOrder::littleEndianInt(chunk + 4));
        const auto start = in.getPosition();
        if (bytes > in.getTotalLength() - start)
            return 0;
        if (!std::memcmp(chunk, "fmt ", 4))
        {
            unsigned char format[20];
            if (bytes < 16 || in.read(format, 16) != 16 || ByteOrder::littleEndianShort(format + 14) != containerBits)
                return 0;
            const auto tag = ByteOrder::littleEndianShort(format);
            if (tag == 1)
                return int(containerBits);
            if (tag != 0xfffe || bytes < 40 || in.read(format + 16, 4) != 4 ||
                ByteOrder::littleEndianShort(format + 16) < 22)
                return 0;
            const unsigned valid = ByteOrder::littleEndianShort(format + 18);
            return valid >= 2 && valid <= containerBits ? int(valid) : 0;
        }
        if (!in.setPosition(start + bytes + (bytes & 1)))
            return 0;
    }
    return 0;
}

int pcmCodeBits(const juce::File& file, const juce::AudioFormatReader& reader)
{
    const auto bits = reader.bitsPerSample;
    if (reader.usesFloatingPointData || bits < 2 || bits > 32)
        return 0;
    const auto& decoder = reader.getFormatName();
    if (decoder.startsWithIgnoreCase("WAV"))
        return waveCodeBits(file, bits);
    return decoder.startsWithIgnoreCase("AIFF") || decoder.startsWithIgnoreCase("FLAC") ? int(bits) : 0;
}

class PcmRails
{
  public:
    explicit PcmRails(int validBits)
        : positive(int(std::int64_t(0x80000000ULL) - (std::int64_t(1) << (32 - validBits))))
    {
        review.validBits = validBits;
    }

    void push(int channel, const int* codes, int count, juce::int64 first)
    {
        auto& run = active[size_t(channel)];
        for (int i = 0; i < count; ++i)
        {
            const int rail = codes[i] == positive ? 1 : codes[i] == std::numeric_limits<int>::min() ? -1 : 0;
            if (rail != run.polarity)
            {
                close(run);
                run = {first + i, first + i, channel, rail};
            }
            if (rail != 0)
            {
                run.endFrame = first + i + 1;
                ++railSamples;
            }
        }
    }

    RenderPcmRailReview finish()
    {
        for (const auto& run : active)
            close(run);
        return std::move(review);
    }

    juce::int64 railSamples = 0;

  private:
    void close(const RenderPcmRailRun& run)
    {
        const auto length = run.endFrame - run.startFrame;
        if (run.polarity == 0 || length < RenderPcmRailReview::minimumRunFrames)
            return;
        ++review.runs;
        review.longestFrames = std::max(review.longestFrames, length);
        auto& hotspots = review.hotspots;
        const auto slot = std::lower_bound(hotspots.begin(), hotspots.end(), run,
            [](const RenderPcmRailRun& a, const RenderPcmRailRun& b) {
                const auto lengthA = a.endFrame - a.startFrame, lengthB = b.endFrame - b.startFrame;
                if (lengthA != lengthB)
                    return lengthA > lengthB;
                if (a.startFrame != b.startFrame)
                    return a.startFrame < b.startFrame;
                return a.channel < b.channel;
            });
        if (slot != hotspots.end() || hotspots.size() < 16)
        {
            hotspots.insert(slot, run);
            if (hotspots.size() > 16)
                hotspots.pop_back();
        }
    }

    const int positive;
    std::array<RenderPcmRailRun, 8> active{};
    RenderPcmRailReview review;
};

// Use the same 48-tap FIR as the playback meter. In a file report, also align the PCM
// sample with the fractional phases so the loudest moment can be traced to a location.
class FilePeaks
{
  public:
    FilePeaks(int channelCount, juce::int64 length, double rate)
        : channels(channelCount), frames(length), gap(juce::int64(std::llround(rate*.1)))
    {
    }

    void push(const float* const* input, int count)
    {
        for (int i = 0; i < count; ++i)
            pushFrame(input, i);
    }

    RenderPeakReview finish()
    {
        push(nullptr, taps);
        finishPassage();
        return std::move(review);
    }

    std::array<float, 8> maximum{};

  private:
    static constexpr int taps = metering::TruePeak8x::taps;
    static constexpr int phases = metering::detail::phases;
    static constexpr size_t retained = 16;
    const float warning = std::pow(10.f, RenderPeakReview::ceilingDbtp / 20.f);

    void pushFrame(const float* const* input, int sample)
    {
        float high = 0.f;
        int channelAtPeak = 0, phaseAtPeak = 0;
        const auto aligned = seen - taps / 2;
        for (int c = 0; c < channels; ++c)
        {
            const auto* x = history[size_t(c)].push(input ? input[c][sample] : 0.f, cursor);
            float peak = std::abs(x[taps / 2 - 1]);
            int phase = 0;
            for (int p = 1; p < phases; ++p)
            {
                const auto& coeff = filter.phase[size_t(p)];
                float y = 0.f;
                for (int j = 0; j < taps; ++j)
                    y += coeff[size_t(j)] * x[j];
                if (std::abs(y) > peak)
                {
                    peak = std::abs(y);
                    phase = p;
                }
            }
            auto& held = maximum[size_t(c)];
            held = std::max(held, peak);
            if (peak > high)
            {
                high = peak;
                channelAtPeak = c;
                phaseAtPeak = phase;
            }
        }
        if (high > warning)
        {
            auto at = juce::jlimit<juce::int64>(0, frames-1, aligned);
            if (current && at >= current->endFrame + gap)
                finishPassage();
            if (!current)
            {
                current.emplace();
                current->startFrame = at;
                currentPeak = 0.f;
            }
            current->endFrame = at + 1;
            if (high > currentPeak)
            {
                currentPeak = high;
                current->peakEighthFrame =
                    juce::jlimit<juce::int64>(0, frames*phases - 1, aligned*phases + phaseAtPeak);
                current->channel = channelAtPeak;
            }
        }
        if (++cursor == taps) cursor = 0;
        ++seen;
    }

    void finishPassage()
    {
        if (!current) return;
        current->dbtp = amplitudeDb(currentPeak);
        ++review.passages;
        auto& hotspots = review.hotspots;
        const auto slot = std::upper_bound(hotspots.begin(), hotspots.end(), current->dbtp,
            [](float dbtp, const RenderPeakPassage& other) { return dbtp > other.dbtp; });
        if (slot != hotspots.end() || hotspots.size() < retained)
        {
            hotspots.insert(slot, *current);
            if (hotspots.size() > retained)
                hotspots.pop_back();
        }
        current.reset();
    }

    int channels;
    juce::int64 frames, gap;
    metering::detail::Interpolator<taps> filter;
    std::array<metering::detail::History<taps>, 8> history;
    int cursor = 0;
    juce::int64 seen = 0;
    std::optional<RenderPeakPassage> current;
    float currentPeak = 0.f;
    RenderPeakReview review;
};
} // namespace

namespace
{
juce::String lossText(const stereo::Energy& e)
{
    const auto loss=e.foldLossDb();
    return std::isinf(loss) ? juce::String("Complete cancellation") : level(float(loss),"dB");
}
juce::var energyJson(const stereo::Energy& e)
{
    auto data=std::make_unique<juce::DynamicObject>();
    const auto loss=e.foldLossDb(),correlation=e.correlation();
    data->setProperty("frames",juce::int64(e.frames));
    data->setProperty("monoLossDb",std::isfinite(loss)?juce::var(loss):juce::var());
    data->setProperty("completeCancellation",std::isinf(loss));
    data->setProperty("correlation",std::isfinite(correlation)?juce::var(correlation):juce::var());
    return juce::var(data.release());
}
}
juce::var RenderReport::stereoMeasurement() const
{
    if(!stereoImage)return {};
    auto doc=std::make_unique<juce::DynamicObject>();
    doc->setProperty("version",1);doc->setProperty("file",file.getFileName());
    doc->setProperty("sampleRate",sampleRate);doc->setProperty("frames",frames);
    doc->setProperty("fullRange",energyJson(stereoImage->total[0]));
    doc->setProperty("bassUnder120Hz",energyJson(stereoImage->total[1]));
    doc->setProperty("windowSeconds",.1);doc->setProperty("thresholdDb",6.);doc->setProperty("minimumRmsDbFS",-60.);
    doc->setProperty("passageCount",juce::int64(stereoImage->count));
    juce::Array<juce::var> sections;
    for(const auto& p:stereoImage->passages)
    {
        auto row=energyJson(p.energy);
        auto* fields=row.getDynamicObject();fields->setProperty("bass",p.bass);
        fields->setProperty("startFrame",juce::int64(p.start));fields->setProperty("endFrame",juce::int64(p.end));sections.add(row);
    }
    doc->setProperty("passages",juce::var(sections));return juce::var(doc.release());
}

juce::String RenderReport::pcmRailSummary() const
{
    using juce::String;
    if (!pcmRailReview)
        return "PCM rail check unavailable for this encoding.";
    const auto& rails = *pcmRailReview;
    if (rails.runs == 0)
        return "PCM rail runs   0   /   3 or more same-polarity samples";
    return "PCM rail runs   " + String(rails.runs) + "   /   Longest " + String(rails.longestFrames) +
           (rails.longestFrames == 1 ? " sample" : " samples");
}

juce::String RenderReport::summary() const
{
    using namespace juce;
    const auto ms = std::llround(duration * 1000.);
    auto time = String(ms / 60000) + ":" + String((ms / 1000) % 60).paddedLeft('0', 2) + "." +
                String(ms % 1000).paddedLeft('0', 3);
    StringArray lines;
    lines.add(file.getFileName());
    auto encoding = format + "   /   " + String(sampleRate, 0) + " Hz   /   " + layoutName;
    if (bitsPerSample > 0)
        encoding += "   /   " + String(bitsPerSample) + "-bit decoded" + (floatingPoint ? " float" : "");
    lines.add(encoding);
    lines.add("Duration   " + time + "   /   " + String(frames) + " frames");
    lines.add("");
    lines.add("Integrated   " + level(loudness.integrated, "LUFS"));
    String range = "Loudness range   " + level(loudness.loudnessRange, "LU");
    if (std::isfinite(loudness.rangeLow) && std::isfinite(loudness.rangeHigh))
        range += "   /   " + level(loudness.rangeLow, "LUFS") + " to " + level(loudness.rangeHigh, "LUFS");
    lines.add(range);
    lines.add("Momentary   " + level(loudness.momentary, "LUFS") + "      Maximum   " +
              level(loudness.maximumMomentary, "LUFS"));
    lines.add("Short-term   " + level(loudness.shortTerm, "LUFS") + "      Maximum   " +
              level(loudness.maximumShortTerm, "LUFS"));
    lines.add("");
    for (const auto &channel : channelMeasurements)
        lines.add(channel.name + "   /   Sample peak " + peakText(channel.samplePeakDbFS, "dBFS") +
                  "   /   8x true peak " + peakText(channel.truePeakDbTP, "dBTP"));
    if (peakReview.passages > 0 || peakReview.fullScaleSamples > 0)
    {
        lines.add("");
        lines.add("Peak review   " + String(peakReview.passages) +
                  (peakReview.passages == 1 ? " passage above " : " passages above ") +
                  String(RenderPeakReview::ceilingDbtp, 1) + " dBTP   /   " +
                  String(peakReview.fullScaleSamples) +
                  (peakReview.fullScaleSamples == 1 ? " sample at or beyond full scale"
                                                     : " samples at or beyond full scale"));
        for (const auto& hot : peakReview.hotspots)
            lines.add(String(hot.peakEighthFrame / (8.*sampleRate), 3) + " s   /   " +
                      channelMeasurements[size_t(hot.channel)].name + "   /   " +
                      peakText(hot.dbtp, "dBTP"));
    }
    lines.add("");
    lines.add(pcmRailSummary());
    if (pcmRailReview)
        for (const auto& run : pcmRailReview->hotspots)
            lines.add(String(run.startFrame / sampleRate, 6) + " s   /   " +
                      channelMeasurements[size_t(run.channel)].name + "   /   " +
                      (run.polarity > 0 ? "Positive" : "Negative") + " PCM rail   /   Frames " +
                      String(run.startFrame) + " to " + String(run.endFrame - 1));
    if(stereoImage)
    {
        lines.add("");lines.add("Stereo to mono   /   (L + R) / 2");
        const auto& image=*stereoImage;
        lines.add("Full-range mono loss   "+lossText(image.total[0])+"      Correlation   "+level(float(image.total[0].correlation()),"").trim());
        lines.add("Bass mono loss below 120 Hz   "+lossText(image.total[1]));
        lines.add("Passages with at least 6 dB mono loss   "+String(juce::int64(image.count)));
        for(const auto& p:image.passages)
            lines.add(String(p.start/sampleRate,3)+juce::String::fromUTF8(u8"–")+String(p.end/sampleRate,3)+" s   /   "+(p.bass?"Bass":"Full range")+"   /   "+lossText(p.energy));
    }
    return lines.joinIntoString("\n");
}

juce::Result analysisDetail::measure(const juce::File &file, juce::AudioFormatReader &reader,
                                     juce::int64 frames, bool monoToBoth, LoudnessMeter &meter,
                                     RenderReport &destination, const AnalysisCancel &cancel,
                                     const AnalysisProgress &progress, AnalysisLayoutHint hint)
{
    using namespace juce;
    FileLayout layout;
    if (auto result = describeLayout(file, reader, layout, hint); result.failed())
        return result;
    if (monoToBoth && reader.numChannels > 2)
        return Result::fail("Audition requires mono or stereo sources.");
    if (!std::isfinite(reader.sampleRate) || reader.sampleRate < 4000 || reader.sampleRate > 768000 ||
        frames <= 0 || frames > reader.lengthInSamples)
        return Result::fail("The file has no supported audio stream.");
    RenderReport report;
    report.file = file;
    report.format = reader.getFormatName();
    if (file.hasFileExtension("mp3") && !report.format.containsIgnoreCase("mp3"))
        report.format = "MP3 file (" + report.format + ")";
    report.sampleRate = reader.sampleRate;
    report.channels = int(reader.numChannels);
    report.layoutName = layout.name;
    report.channelMeasurements = std::move(layout.channels);
    report.frames = frames;
    report.bitsPerSample = int(reader.bitsPerSample);
    report.floatingPoint = reader.usesFloatingPointData;
    report.duration = frames / report.sampleRate;
    const auto initialSize = file.getSize(), modified = file.getLastModificationTime().toMilliseconds();
    report.fileBytes=initialSize;report.modifiedMillis=modified;
    const auto decoder = reader.getFormatName();
    if ((decoder.startsWithIgnoreCase("wav") || decoder.startsWithIgnoreCase("aiff")) &&
        reader.bitsPerSample > 0)
    {
        const auto minimumBytesPerFrame = juce::int64(reader.numChannels) * ((reader.bitsPerSample + 7) / 8);
        if (reader.lengthInSamples > initialSize / minimumBytesPerFrame)
            return Result::fail("The PCM file ends before its declared audio frames.");
    }
    std::optional<stereo::Accumulator> image;
    if(report.channels==2)image.emplace(report.sampleRate,frames);
    AudioBuffer<float> audio(report.channels, 4096);
    const auto codeBits = pcmCodeBits(file, reader);
    std::optional<PcmRails> rails;
    std::vector<int> raw;
    std::array<int*, 8> channels{};
    if (codeBits > 0)
    {
        rails.emplace(codeBits);
        const auto block = size_t(audio.getNumSamples());
        raw.resize(size_t(report.channels) * block);
        for (int ch = 0; ch < report.channels; ++ch)
            channels[size_t(ch)] = raw.data() + size_t(ch) * block;
    }
    juce::int64 fullScaleSamples = 0;
    FilePeaks truePeak(report.channels, frames, reader.sampleRate);
    std::array<float, 8> peaks{};
    if (report.channels > 2)
    {
        if (!meter.prepareChannels(report.sampleRate, layout.order.data(), report.channels))
            return Result::fail("The program loudness meter cannot use this speaker layout.");
    }
    else
        meter.prepare(report.sampleRate);
    for (int64 pos = 0; pos < frames;)
    {
        if (cancel && cancel())
            return Result::fail("Analysis canceled.");
        const int n = int(std::min<int64>(frames - pos, audio.getNumSamples()));
        const bool read = rails ? reader.read(channels.data(), report.channels, pos, n, false)
                                : reader.read(audio.getArrayOfWritePointers(), report.channels, pos, n);
        if (!read)
            return Result::fail("Could not decode " + file.getFileName());
        for (int ch = 0; ch < report.channels; ++ch)
        {
            if (rails)
            {
                const auto* codes = channels[size_t(ch)];
                rails->push(ch, codes, n, pos);
                // JUCE's fixed-to-float scale, applied after inspecting the exact PCM code.
                FloatVectorOperations::convertFixedToFloat(audio.getWritePointer(ch), codes, 1.f / 2147483648.f, n);
            }
            const auto *samples = audio.getReadPointer(ch);
            for (int j = 0; j < n; ++j)
            {
                if (!std::isfinite(samples[j]))
                    return Result::fail("The decoded stream contains an invalid sample.");
                peaks[size_t(ch)] = std::max(peaks[size_t(ch)], std::abs(samples[j]));
                if (!rails && std::abs(samples[j]) >= 1.f)
                    ++fullScaleSamples;
            }
        }
        auto *l = audio.getReadPointer(0);
        auto *r = report.channels == 2 ? audio.getReadPointer(1) : nullptr;
        if(image)image->push(l,r,n);
        if (report.channels > 2)
            meter.pushChannels(audio.getArrayOfReadPointers(), report.channels, n);
        else
            meter.push(l, r ? r : (monoToBoth ? l : nullptr), n);
        truePeak.push(audio.getArrayOfReadPointers(), n);
        pos += n;
        if (progress)
            progress(double(pos) / frames);
    }
    // Reconstruct the FIR tail. Do not extend programme time with artificial
    // silence: IEC/EBU loudness windows are measured on decoded audio only.
    report.peakReview = truePeak.finish();
    report.peakReview.fullScaleSamples = rails ? rails->railSamples : fullScaleSamples;
    if (rails)
        report.pcmRailReview = rails->finish();
    for (int ch = 0; ch < report.channels; ++ch)
    {
        const auto peak = truePeak.maximum[size_t(ch)];
        if (!std::isfinite(peak))
            return Result::fail("The decoded stream exceeds the true-peak meter's numerical range.");
        auto &channel = report.channelMeasurements[size_t(ch)];
        channel.samplePeakDbFS = amplitudeDb(peaks[size_t(ch)]);
        channel.truePeakDbTP = amplitudeDb(peak);
        if (ch < 2)
        {
            report.samplePeakDbFS[size_t(ch)] = channel.samplePeakDbFS;
            report.truePeakDbTP[size_t(ch)] = channel.truePeakDbTP;
        }
    }
    if(image)report.stereoImage=image->finish();
    report.loudness = meter.fileReading();
    if (cancel && cancel())
        return Result::fail("Analysis canceled.");
    if (file.getSize() != initialSize || file.getLastModificationTime().toMilliseconds() != modified)
        return Result::fail("The render changed during measurement. Analyze the finished file again.");
    destination = std::move(report);
    return Result::ok();
}

int unlabelledPcmChannels(const juce::File &file)
{
    if (!file.existsAsFile())
        return 0;
    auto stream = file.createInputStream();
    if (!stream)
        return 0;
    juce::WavAudioFormat wav;
    std::unique_ptr<juce::AudioFormatReader> reader(wav.createReaderFor(stream.release(), true));
    return reader ? analysisDetail::unlabelledPcmCount(file, *reader) : 0;
}

juce::Result analyseRender(const juce::File &file, RenderReport &report, const AnalysisCancel &cancel,
                           const AnalysisProgress &progress, AnalysisLayoutHint hint)
{
    if (!file.existsAsFile())
        return juce::Result::fail("Choose a local audio render.");
    juce::AudioFormatManager formats;
    formats.registerBasicFormats();
    std::unique_ptr<juce::AudioFormatReader> reader(formats.createReaderFor(file));
    if (!reader)
        return juce::Result::fail("Cannot decode " + file.getFileName());
    auto meter = std::make_unique<LoudnessMeter>();
    return analysisDetail::measure(file, *reader, reader->lengthInSamples, false, *meter, report, cancel,
                                   progress, hint);
}

RenderAnalysisJob::RenderAnalysisJob()
    : juce::Thread("Undercut render analysis"), generation(std::make_shared<std::atomic<unsigned>>(0))
{
}
RenderAnalysisJob::~RenderAnalysisJob()
{
    generation->fetch_add(1);
    cancel();
    stopThread(-1);
}
bool RenderAnalysisJob::start(const juce::File &file, Completion done, AnalysisLayoutHint hint, Preflight prepare)
{
    if (isThreadRunning() || !done)
        return false;
    ticket = generation->fetch_add(1) + 1;
    source = file;
    layoutHint = hint;
    completion = std::move(done);
    preflight = std::move(prepare);
    fraction.store(0);
    if (startThread())
        return true;
    completion = {};
    preflight = {};
    return false;
}
void RenderAnalysisJob::cancel()
{
    signalThreadShouldExit();
}
void RenderAnalysisJob::run()
{
    if (auto prepare = std::move(preflight); prepare && !threadShouldExit())
        prepare();
    RenderReport report;
    auto result = analyseRender(
        source, report, [this] { return threadShouldExit(); },
        [this](double p) { fraction.store(float(p), std::memory_order_relaxed); }, layoutHint);
    juce::MessageManager::callAsync(
        [token = generation, id = ticket, complete = std::move(completion), result,
         report = std::move(report)]() mutable
        {
            if (token->load() == id && complete)
                complete(result, std::move(report));
        });
}
} // namespace studio
