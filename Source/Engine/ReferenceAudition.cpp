#include "ReferenceAudition.h"
#include "RenderAnalysis.h"
#include "ResamplingKernel.h"
#include <algorithm>
#include <atomic>
#include <cmath>

namespace studio::reference
{
namespace
{
using namespace juce;
using Reader = std::unique_ptr<AudioFormatReader>;
constexpr int chunk = 1024, capacity = 32;
constexpr float peakCeilingDb = -6.f;

Reader openFile(const File &file, AudioFormatManager &formats, Source &info, String &error)
{
    if (!file.existsAsFile())
    {
        error = "Choose a local audio file.";
        return {};
    }
    Reader reader(formats.createReaderFor(file));
    if (!reader)
    {
        error = "Cannot decode " + file.getFileName();
        return {};
    }
    if (reader->numChannels < 1 || reader->numChannels > 2)
    {
        error = "Choose a mono or stereo render.";
        return {};
    }
    if (!std::isfinite(reader->sampleRate) || reader->sampleRate < 4000 || reader->sampleRate > 768000 ||
        reader->lengthInSamples <= 0)
    {
        error = "This file has no supported audio stream.";
        return {};
    }
    info = {};
    info.file = file;
    info.channels = int(reader->numChannels);
    info.sampleRate = reader->sampleRate;
    info.samples = reader->lengthInSamples;
    info.bytes = file.getSize();
    info.modified = file.getLastModificationTime().toMilliseconds();
    return reader;
}

bool unchanged(const Source &a, const Source &b)
{
    return a.bytes == b.bytes && a.modified == b.modified && a.channels == b.channels &&
           a.sampleRate == b.sampleRate && a.samples == b.samples;
}

bool restrictReader(Reader &reader, const std::optional<Range<int64>> &window)
{
    if (!window) return true;
    if (window->isEmpty() || window->getStart() < 0 || window->getEnd() > reader->lengthInSamples)
        return false;
    reader = std::make_unique<AudioSubsectionReader>(reader.release(), window->getStart(), window->getLength(), true);
    return true;
}

// The read-ahead worker uses the same centred, phase-interpolated kernel and
// first-tap convention as the render graph. Equal native rates are bit-copied.
class Stream
{
  public:
    Stream(Reader r, double target, double seconds, std::shared_ptr<const ResamplingKernel> filter)
        : file(std::move(r)), ratio(file->sampleRate / target),
          limit(std::min<int64>(file->lengthInSamples, std::llround(seconds * file->sampleRate))),
          kernel(std::move(filter))
    {
        // Both rates were validated in [4 kHz, 768 kHz], and the kernel has at
        // most 2048 taps. The cache size is independent of the programme length.
        scratch.setSize(2, int(std::ceil(chunk * ratio)) + (kernel ? kernel->length() : 0) + 3);
    }
    bool read(int64 start, int n, float *left, float *right)
    {
        if (!kernel)
        {
            if (!file->read(&scratch, 0, n, start, true, file->numChannels > 1))
                return false;
            std::copy_n(scratch.getReadPointer(0), n, left);
            std::copy_n(scratch.getReadPointer(file->numChannels > 1 ? 1 : 0), n, right);
            return true;
        }
        const int half = kernel->length() / 2;
        const auto first = jmax<int64>(0, int64(std::floor(start * ratio)) - (half - 1));
        const auto last = jmin<int64>(limit - 1, int64(std::floor((start + n - 1) * ratio)) + half);
        if (last < first)
        {
            std::fill_n(left, n, 0.f);
            std::fill_n(right, n, 0.f);
            return true;
        }
        const auto samples = int(last - first + 1);
        if (samples > scratch.getNumSamples() ||
            !file->read(&scratch, 0, samples, first, true, file->numChannels > 1))
            return false;
        for (int i = 0; i < n; ++i)
        {
            const double pos = (start + i) * ratio;
            const auto centre = int64(pos);
            const int offset = int(centre - (half - 1) - first);
            const double fraction = pos - centre;
            left[i] = kernel->read(scratch.getReadPointer(0), samples, offset, fraction);
            right[i] = file->numChannels == 1
                           ? left[i]
                           : kernel->read(scratch.getReadPointer(1), samples, offset, fraction);
        }
        return true;
    }

  private:
    Reader file;
    double ratio;
    int64 limit;
    std::shared_ptr<const ResamplingKernel> kernel;
    AudioBuffer<float> scratch;
};
} // namespace

juce::String timeText(double seconds)
{
    const auto ms = std::llround(1000. * std::max(0., std::isfinite(seconds) ? seconds : 0.));
    return juce::String(ms / 60000) + ":" + juce::String((ms / 1000) % 60).paddedLeft('0', 2) + "." +
           juce::String(ms % 1000).paddedLeft('0', 3);
}

juce::Result analyse(const juce::File &a, const juce::File &b, Pair &destination, const Cancel &cancel,
                     const Progress &progress, bool keepRelativeLevels, const FrameWindows &windows)
{
    using namespace juce;
    Pair result;
    result.keepRelativeLevels = keepRelativeLevels;
    result.windows = windows;
    AudioFormatManager formats;
    formats.registerBasicFormats();
    std::array<Reader, 2> readers;
    String error;
    readers[0] = openFile(a, formats, result.sources[0], error);
    if (!readers[0])
        return Result::fail(error);
    readers[1] = openFile(b, formats, result.sources[1], error);
    if (!readers[1])
        return Result::fail(error);
    for (size_t i = 0; i < readers.size(); ++i)
        if (!restrictReader(readers[i], windows[i]))
            return Result::fail("A saved comparison range is outside its source audio.");
    const auto duration = [](const Reader &r) { return double(r->lengthInSamples) / r->sampleRate; };
    const auto shortest = std::min(duration(readers[0]), duration(readers[1]));
    result.seconds = windows[0] || windows[1] ? std::max(duration(readers[0]), duration(readers[1])) : shortest;
    if (shortest < minimumPairSeconds(keepRelativeLevels))
        return Result::fail(keepRelativeLevels ? "Both prints need at least 50 ms of audio."
                                               : "Both renders need at least 400 ms of overlapping audio.");
    std::array<std::unique_ptr<LoudnessMeter>, 2> meters{std::make_unique<LoudnessMeter>(),
                                                         std::make_unique<LoudnessMeter>()};
    for (int index = 0; index < 2; ++index)
    {
        auto &s = result.sources[size_t(index)];
        auto &meter = *meters[size_t(index)];
        const auto frames = std::min(readers[size_t(index)]->lengthInSamples,
                                     int64(std::llround(result.seconds * s.sampleRate)));
        RenderReport report;
        const auto measured =
            analysisDetail::measure(s.file, *readers[size_t(index)], frames, true, meter, report, cancel,
                                    [&](double value)
                                    {
                                        if (progress)
                                            progress(.5 * (index + value));
                                    });
        if (measured.failed())
            return measured;
        s.integrated = report.loudness.integrated;
        s.samplePeak = std::pow(10.f, .05f * std::max(report.samplePeakDbFS[0], report.samplePeakDbFS[1]));
        s.truePeak = std::pow(10.f, .05f * std::max(report.truePeakDbTP[0], report.truePeakDbTP[1]));
        if (!keepRelativeLevels && !std::isfinite(s.integrated))
            return Result::fail(s.file.getFileName() + " has no audio above the integrated loudness gate.");
        if (s.file.getSize() != s.bytes || s.file.getLastModificationTime().toMilliseconds() != s.modified)
            return Result::fail("A source changed during analysis. Load it again.");
    }
    const float quiet = std::min(result.sources[0].integrated, result.sources[1].integrated);
    float highPeak = 0;
    for (auto &s : result.sources)
    {
        s.gain = keepRelativeLevels ? 1.f : Decibels::decibelsToGain(quiet - s.integrated);
        highPeak = std::max(highPeak, s.gain * s.truePeak);
    }
    result.commonHeadroomDb = std::min(0.f, peakCeilingDb - Decibels::gainToDecibels(highPeak));
    for (auto &s : result.sources)
        s.gain *= Decibels::decibelsToGain(result.commonHeadroomDb);
    if (keepRelativeLevels)
    {
        destination = std::move(result);
        return Result::ok();
    }
    for (int pass = 0; pass < 6; ++pass)
    {
        const float x = meters[0]->integratedAtGain(result.sources[0].gain);
        const float y = meters[1]->integratedAtGain(result.sources[1].gain);
        if (!std::isfinite(x) || !std::isfinite(y))
            return Result::fail(
                "The matched audio falls below the integrated loudness gate. Choose audible renders.");
        if (std::abs(x - y) <= .05f)
        {
            result.matchedLufs = std::min(x, y);
            destination = std::move(result);
            return Result::ok();
        }
        result.sources[x > y ? 0 : 1].gain *= Decibels::decibelsToGain(-std::abs(x - y));
    }
    return Result::fail("The program gates do not give a stable match for these renders.");
}

struct Player::Impl final : juce::Thread
{
    struct Packet
    {
        std::array<std::array<float, chunk>, 4> audio{};
        juce::int64 start = 0, in = 0, end = 0;
        int n = 0;
        bool last = false, tiled = false;
        juce::int64 positionAt(int offset) const noexcept
        {
            return tiled ? in + (start-in+offset)%(end-in) : start+offset;
        }
        unsigned epoch = 0;
    };
    Impl(const Pair &p, double sr, std::array<Reader, 2> &files, int source, float db,
         bool unscaled = false, bool exact = false)
        : juce::Thread("Undercut reference read-ahead"), pair(p), rate(sr),
          total(juce::jmax<juce::int64>(1, std::llround(sr * p.seconds))),
          fadeFrames(juce::jmax(1, juce::roundToInt(.012 * sr))), exactWindow(exact)
    {
        singleSource = !files[1];nativeLevels=singleSource || unscaled;
        pendingReaders = std::move(files);
        selected.store(source ? 1 : 0);
        blend.reset(rate, .012);
        blend.setCurrentAndTargetValue(float(selected.load()));
        difference.reset(rate, .012);
        difference.setCurrentAndTargetValue(0);
        monitor.reset(rate, .012);
        monitor.setCurrentAndTargetValue(0);
        gain.store(juce::Decibels::decibelsToGain(juce::jlimit(-60.f, 0.f, db)));
    }
    ~Impl() override
    {
        signalThreadShouldExit();
        notify();
        stopThread(-1);
    }
    void configure(Section section) noexcept
    {
        auto frame = [&](double t)
        {
            return juce::jlimit<juce::int64>(
                0, total, std::llround(juce::jlimit(0., pair.seconds, std::isfinite(t) ? t : 0.) * rate));
        };
        const auto minimum = exactWindow ? 1 : std::min<juce::int64>(total, std::max(1LL, std::llround(.05 * rate)));
        const auto first = std::min(total - minimum, frame(section.start));
        const auto last = juce::jlimit<juce::int64>(first + minimum, total, frame(section.end));
        const auto cursor = juce::jlimit(first, last - 1, frame(section.cursor));
        sequence.fetch_add(1);
        requestedIn.store(first);
        requestedEnd.store(last);
        requestedPosition.store(cursor);
        repeat.store(section.loop);
        sequence.fetch_add(1);
        notify(); // message thread only
    }
    void run() override
    {
        std::shared_ptr<const ResamplingKernel> previousKernel;
        double previousRate = 0., bound = 0.;
        for (int i = 0; i < (singleSource ? 1 : 2); ++i)
        {
            if (threadShouldExit())
                return;
            const auto &src = pair.sources[size_t(i)];
            std::shared_ptr<const ResamplingKernel> kernel;
            if (src.sampleRate != rate)
            {
                if (src.sampleRate != previousRate)
                {
                    previousKernel = std::make_shared<ResamplingKernel>(src.sampleRate, rate);
                    previousRate = src.sampleRate;
                }
                kernel = previousKernel;
            }
            bound = std::max(bound, src.samplePeak * src.gain * (kernel ? kernel->peakBound() : 1.));
            streams[size_t(i)] = std::make_unique<Stream>(std::move(pendingReaders[size_t(i)]), rate,
                                                          pair.seconds, std::move(kernel));
        }
        // Protect both sources with one gain derived from the worst possible
        // FIR overshoot. Neither source is independently limited or clipped.
        guardGain.store(nativeLevels ? 1.f : float(std::min(1., double(juce::Decibels::decibelsToGain(peakCeilingDb)) /
                                               std::max(1.e-12, bound))),
                        std::memory_order_release);
        unsigned localEpoch = 0;
        juce::int64 first = 0, end = 0, pos = 0;
        bool looping = false;
        int prefetched = 0;
        std::array<std::array<float,chunk>,2> shortLoop{};
        bool tile=false;
        while (!threadShouldExit())
        {
            auto command = sequence.load();
            if (command & 1u)
            {
                wait(1);
                continue;
            }
            if (command != localEpoch)
            {
                first = requestedIn.load();
                end = requestedEnd.load();
                pos = requestedPosition.load();
                looping = repeat.load();
                if (command != sequence.load())
                    continue;
                localEpoch = command;
                prefetched = 0;
                // Fill full packets even for a loop shorter than one hardware buffer.
                tile = singleSource && looping && end-first<chunk;
                if(tile && !streams[0]->read(first,int(end-first),shortLoop[0].data(),shortLoop[1].data()))
                {ioError.store(true);return;}
            }
            const auto write = written.load(std::memory_order_relaxed);
            if (pos >= end || write - consumed.load(std::memory_order_acquire) >= capacity)
            {
                wait(2);
                continue;
            }
            auto &out = packets[write % capacity];
            out.start = pos;
            out.in = first;
            out.end = end;
            out.n = int(std::min<juce::int64>(chunk, end - pos));
            out.epoch = localEpoch;
            out.tiled=tile;
            if(tile)
            {
                out.n=chunk;
                int filled=0,from=int(pos-first);
                while(filled<chunk)
                {
                    const int n=std::min(chunk-filled,int(end-first)-from);
                    for(int ch=0;ch<2;++ch)std::copy_n(shortLoop[ch].data()+from,n,out.audio[ch].data()+filled);
                    filled+=n;from=0;
                }
            }
            else for (int i = 0; i < (singleSource ? 1 : 2); ++i)
                if (!streams[size_t(i)]->read(pos, out.n, out.audio[size_t(2 * i)].data(),
                                              out.audio[size_t(2 * i + 1)].data()))
                {
                    ioError.store(true);
                    return;
                }
            pos=out.positionAt(out.n);
            out.last = pos >= end && !looping;
            if (looping && pos >= end)
                pos = first;
            prefetched = std::min(32768, prefetched + out.n);
            const bool ready = out.last || prefetched >= std::min(24000, juce::roundToInt(rate * .35));
            written.store(write + 1, std::memory_order_release);
            if (ready)
                bufferedEpoch.store(localEpoch, std::memory_order_release);
        }
    }
    void output(float *l, float *r, int n) noexcept
    {
        if (!l || n <= 0)
            return;
        std::fill_n(l, n, 0.f);
        if (r)
            std::fill_n(r, n, 0.f);
        const auto epoch = sequence.load();
        if ((epoch & 1u) || ioError.load())
            return;
        const bool firstOutput = readEpoch == 0;
        if (readEpoch != epoch)
        {
            readEpoch = epoch;
            offset = 0;
            rise = 0;
            residualPeak.store(-1.f, std::memory_order_relaxed);
        }
        blend.setTargetValue(float(selected.load(std::memory_order_relaxed)));
        monitor.setTargetValue(gain.load(std::memory_order_relaxed));
        const auto differenceTarget = float(differenceRequested.load(std::memory_order_relaxed));
        if (differenceTarget != difference.getTargetValue())
        {
            if (firstOutput)
                difference.setCurrentAndTargetValue(differenceTarget);
            else
                difference.setTargetValue(differenceTarget);
            residualPeak.store(-1.f, std::memory_order_relaxed);
        }
        float maximumResidual = -1.f;
        const juce::ScopeGuard publishResidual{[&]
        {
            if (maximumResidual >= 0.f)
                residualPeak.store(std::max(residualPeak.load(std::memory_order_relaxed), maximumResidual),
                                   std::memory_order_relaxed);
        }};
        int done = 0;
        while (done < n)
        {
            const auto read = consumed.load(std::memory_order_relaxed);
            if (read == written.load(std::memory_order_acquire))
            {
                rise = 0;
                return;
            }
            const auto &p = packets[read % capacity];
            if (p.epoch != epoch)
            {
                // A newer seek may land during this callback. Leave its first
                // packet for the next callback rather than discarding its audio.
                if (sequence.load() != epoch)
                    return;
                offset = 0;
                consumed.store(read + 1, std::memory_order_release);
                continue;
            }
            if (bufferedEpoch.load(std::memory_order_acquire) != epoch)
                return;
            const float guard = guardGain.load(std::memory_order_relaxed);
            const int count = std::min(n - done, p.n - offset);
            unsigned audibleA = 0, audibleB = 0;
            const auto boundaryFade =
                std::max<juce::int64>(1, std::min<juce::int64>(std::llround(.004 * rate), (p.end - p.in) / 2));
            for (int j = 0; j < count; ++j)
            {
                const int k = offset + j;
                const auto t = p.positionAt(k);
                const float amount = blend.getNextValue();
                const float edge =
                    (singleSource && p.end-p.in<=2) ? 1.f : float(std::clamp<double>(double(std::min(t - p.in, p.end - 1 - t)) / boundaryFade, 0., 1.));
                if (rise < fadeFrames)
                    ++rise;
                const float outGain = guard * monitor.getNextValue() * edge * (float(rise) / fadeFrames);
                const float a = (1 - amount) * pair.sources[0].gain, b = amount * pair.sources[1].gain;
                float x = p.audio[0][size_t(k)] * a + p.audio[2][size_t(k)] * b;
                float y = p.audio[1][size_t(k)] * a + p.audio[3][size_t(k)] * b;
                const float delta = difference.getNextValue();
                if (delta > 0.f)
                {
                    const float gainA = pair.sources[0].gain, gainB = pair.sources[1].gain;
                    const auto residual = [gainA, gainB](float sampleA, float sampleB)
                    {
                        // Factor an identical gain so identical samples null even when the
                        // compiler contracts a multiply and subtract into a fused operation.
                        if (gainA == gainB)
                            return (sampleA - sampleB) * gainA;
                        const float scaledA = sampleA * gainA, scaledB = sampleB * gainB;
                        return scaledA - scaledB;
                    };
                    const float leftDelta = residual(p.audio[0][size_t(k)], p.audio[2][size_t(k)]);
                    const float rightDelta = residual(p.audio[1][size_t(k)], p.audio[3][size_t(k)]);
                    // Half the residual has the same worst-case bound as either original.
                    // Interpolate to it without disturbing the common A/B guard or monitor gain.
                    if (delta == 1.f)
                    {
                        maximumResidual = std::max({maximumResidual, std::abs(leftDelta), std::abs(rightDelta)});
                        x = .5f * leftDelta;
                        y = .5f * rightDelta;
                    }
                    else
                    {
                        x += delta * (.5f * leftDelta - x);
                        y += delta * (.5f * rightDelta - y);
                    }
                }
                x *= outGain;
                y *= outGain;
                if (!std::isfinite(x) || !std::isfinite(y) || (!nativeLevels && (std::abs(x) > .503f || std::abs(y) > .503f)))
                {
                    // The analysed source or decoded data changed unexpectedly.
                    ioError.store(true);
                    return;
                }
                if (delta == 0.f && outGain > 0.f && std::max(std::abs(x), std::abs(y)) > 1.e-8f)
                {
                    if (amount < .001f)
                        ++audibleA;
                    if (amount > .999f)
                        ++audibleB;
                }
                l[done + j] = r ? x : .5f * (x + y);
                if (r)
                    r[done + j] = y;
            }
            listened[0].fetch_add(audibleA, std::memory_order_relaxed);
            listened[1].fetch_add(audibleB, std::memory_order_relaxed);
            offset += count;
            done += count;
            audiblePosition.store(p.positionAt(offset), std::memory_order_relaxed);
            positionEpoch.store(epoch, std::memory_order_release);
            if (offset == p.n)
            {
                const bool last = p.last;
                offset = 0;
                consumed.store(read + 1, std::memory_order_release);
                if (last)
                {
                    finishedEpoch.store(epoch, std::memory_order_release);
                    return;
                }
            }
        }
    }

    Pair pair;
    const double rate;
    const juce::int64 total;
    const int fadeFrames;
    const bool exactWindow;
    bool singleSource=false,nativeLevels=false;
    std::array<Reader, 2> pendingReaders;
    std::array<std::unique_ptr<Stream>, 2> streams;
    std::array<Packet, capacity> packets{};
    std::atomic<unsigned> written{0}, consumed{0}, sequence{0}, positionEpoch{0}, finishedEpoch{0},
        bufferedEpoch{0};
    std::array<std::atomic<juce::int64>, 2> listened{};
    std::atomic<juce::int64> requestedIn{0}, requestedEnd{0}, requestedPosition{0}, audiblePosition{0};
    std::atomic<bool> repeat{false}, ioError{false};
    std::atomic<int> selected{0};
    std::atomic<bool> differenceRequested{false};
    std::atomic<float> gain{1}, residualPeak{-1.f};
    juce::SmoothedValue<float> blend, monitor, difference;
    unsigned readEpoch = 0;
    int offset = 0, rise = 0;
    std::atomic<float> guardGain{1.f};
};

Player::Player(std::unique_ptr<Impl> p) : impl(std::move(p)) {}
Player::~Player() = default;
std::unique_ptr<Player> Player::open(const Pair &pair, double rate, Section range, int slot, float monitorDb,
                                     juce::String &error)
{
    using namespace juce;
    if (!std::isfinite(rate) || rate < 4000 || rate > 768000 || !std::isfinite(pair.seconds) ||
        pair.seconds < minimumPairSeconds(pair.keepRelativeLevels))
    {
        error = "The comparison or output sample rate is unavailable.";
        return {};
    }
    AudioFormatManager types;
    types.registerBasicFormats();
    std::array<Reader, 2> files;
    const bool windowed = pair.windows[0].has_value() || pair.windows[1].has_value();
    double longest = 0.;
    for (int i = 0; i < 2; ++i)
    {
        const auto &saved = pair.sources[size_t(i)];
        Source now;
        files[size_t(i)] = openFile(saved.file, types, now, error);
        if (!files[size_t(i)])
            return {};
        if ((!windowed && pair.seconds > now.samples / now.sampleRate + 1.e-9) ||
            static_cast<long double>(rate) * pair.seconds >=
                static_cast<long double>(std::numeric_limits<int64>::max() - 1) ||
            !unchanged(saved, now) || (!pair.keepRelativeLevels && !std::isfinite(saved.integrated)) ||
            !(saved.gain > 0 && saved.gain <= 1.000001f))
        {
            error = "A source changed. Load it again to refresh the level match.";
            return {};
        }
        if (!restrictReader(files[size_t(i)], pair.windows[size_t(i)]))
        {
            error = "A comparison range has changed. Open the pair again.";
            return {};
        }
        longest = std::max(longest, double(files[size_t(i)]->lengthInSamples) / now.sampleRate);
    }
    if (windowed && std::abs(pair.seconds - longest) > 1.e-9)
    {
        error = "The comparison length changed. Open the pair again.";
        return {};
    }
    auto p = std::make_unique<Impl>(pair, rate, files, slot, monitorDb);
    p->configure(range);
    if (!p->startThread())
    {
        error = "Could not start the reference playback worker.";
        return {};
    }
    return std::unique_ptr<Player>(new Player(std::move(p)));
}
std::unique_ptr<Player> Player::openEncoded(const Source& expected,double rate,Section range,juce::String& error)
{
    return openEncoded(expected, rate, range, error, false);
}
std::unique_ptr<Player> Player::openEncoded(const Source& expected, double rate, Section range, juce::String& error,
                                           bool exactWindow)
{
    if(!std::isfinite(rate) || rate<4000 || rate>768000){error="The output sample rate is unavailable.";return {};}
    juce::AudioFormatManager types;types.registerBasicFormats();
    std::array<Reader,2> files;
    Source actual;
    files[0]=openFile(expected.file,types,actual,error);
    if(!files[0])return {};
    if(!unchanged(expected,actual)){error="The file changed. Measure the finished audio again.";return {};}
    Pair single;single.seconds=double(actual.samples)/actual.sampleRate;single.sources[0]=actual;
    if(static_cast<long double>(rate)*single.seconds>=static_cast<long double>(std::numeric_limits<juce::int64>::max()-1))
    {error="The recording is too long to audition.";return {};}
    auto impl=std::make_unique<Impl>(single,rate,files,0,0.f,false,exactWindow);impl->configure(range);
    if(!impl->startThread()){error="Could not start the file audition worker.";return {};}
    return std::unique_ptr<Player>(new Player(std::move(impl)));
}
std::unique_ptr<Player> Player::openEncodedPair(const Source& a,const Source& b,double rate,Section range,int slot,juce::String& error)
{
    if(!std::isfinite(rate)||rate<4000.||rate>768000.){error="Choose an available output rate.";return {};}
    juce::AudioFormatManager formats;formats.registerBasicFormats();std::array<Reader,2> files;Pair pair;
    int i=0;
    for(auto* expected:{&a,&b})
    {
        auto& info=pair.sources[size_t(i)];files[size_t(i)]=openFile(expected->file,formats,info,error);
        if(!files[size_t(i)])return {};
        if(!unchanged(*expected,info)){error="A clip preview changed. Measure the clip again.";return {};}
        ++i;
    }
    if(a.samples!=b.samples||a.sampleRate!=b.sampleRate){error="These clip previews do not share a time base.";return {};}
    pair.seconds=a.samples/a.sampleRate;
    if(static_cast<long double>(rate)*pair.seconds>=static_cast<long double>(std::numeric_limits<juce::int64>::max()-1))
    {error="The clip preview is too long.";return {};}
    auto impl=std::make_unique<Impl>(pair,rate,files,slot,0.f,true);impl->configure(range);
    if(!impl->startThread()){error="Could not start clip preview.";return {};}
    return std::unique_ptr<Player>(new Player(std::move(impl)));
}
void Player::setSection(Section s) noexcept
{
    impl->configure(s);
}
void Player::select(int s) noexcept
{
    impl->selected.store(s ? 1 : 0, std::memory_order_relaxed);
}
void Player::setDifference(bool enabled) noexcept
{
    impl->differenceRequested.store(enabled && !impl->nativeLevels, std::memory_order_relaxed);
}
float Player::differencePeak() const noexcept
{
    return impl->residualPeak.load(std::memory_order_relaxed);
}
void Player::setMonitor(float db) noexcept
{
    impl->gain.store(juce::Decibels::decibelsToGain(juce::jlimit(-60.f, 0.f, db)), std::memory_order_relaxed);
}
void Player::render(float *l, float *r, int n) noexcept
{
    impl->output(l, r, n);
}
double Player::position() const noexcept
{
    const auto epoch = impl->sequence.load();
    return (impl->positionEpoch.load(std::memory_order_acquire) == epoch
                ? impl->audiblePosition.load(std::memory_order_relaxed)
                : impl->requestedPosition.load()) /
           impl->rate;
}
std::array<double, 2> Player::listenedSeconds() const noexcept
{
    return {impl->listened[0].load(std::memory_order_relaxed) / impl->rate,
            impl->listened[1].load(std::memory_order_relaxed) / impl->rate};
}
bool Player::ended() const noexcept
{
    return impl->finishedEpoch.load(std::memory_order_acquire) == impl->sequence.load();
}
bool Player::failed() const noexcept
{
    return impl->ioError.load();
}
bool Player::buffered() const noexcept
{
    return impl->bufferedEpoch.load(std::memory_order_acquire) == impl->sequence.load();
}
double Player::sampleRate() const noexcept
{
    return impl->rate;
}
float Player::conversionHeadroomDb() const noexcept
{
    return juce::Decibels::gainToDecibels(impl->guardGain.load(std::memory_order_acquire));
}
} // namespace studio::reference
