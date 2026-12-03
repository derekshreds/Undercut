#pragma once

#include <juce_dsp/juce_dsp.h>
#include <juce_events/juce_events.h>
#include <future>
#include <chrono>
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <complex>
#include <cstdint>
#include <limits>
#include <memory>
#include <vector>

namespace studio::spectral
{
enum class SpectrumTap
{
    pre,
    post,
    key
};
enum class SpectrumChannel
{
    stereo,
    left,
    right,
    mid,
    side
};
struct SpectrumPeak
{
    float hz = 0, db = -120, prominenceDb = 0;
};

struct SpectrumFrame
{
    static constexpr int size = 8192, maxSize = 32768;
    int numSamples = 0, mainChannels = 0, keyChannels = 0, latencySamples = 0;
    double rate = 0;
    std::int64_t sourceStart = 0;
    std::uint64_t epoch = 0;
    // left/right retain the original public post-programme channel names.
    std::vector<float> preLeft, preRight, left, right, keyLeft, keyRight;
};

namespace analysisDetail
{
// One audio-thread writer and one editor-thread reader. Detector/display work
// stays on the editor thread. Storage is allocated only when a consumer opens.
class SpectrumCapture final : private juce::Timer
{
    static constexpr int maximumDelay = (1 << 18) + 10240; // Largest combined FIR and frequency-stage delay.
    static constexpr int maxPost = SpectrumFrame::maxSize + SpectrumFrame::maxSize / 4;
    static constexpr int maxPre = maxPost + maximumDelay;
    static constexpr unsigned full = 4;
    struct Metadata
    {
        int samples = 0, main = 0, key = 0, delay = 0;
        double rate = 0;
        std::int64_t start = 0;
        std::uint64_t epoch = 0;
    };
    struct Storage
    {
        std::unique_ptr<float[]> history{new float[4 * maxPre + 2 * maxPost]};
        std::unique_ptr<float[]> snapshots{new float[3 * 6 * SpectrumFrame::maxSize]};
        std::array<Metadata, 3> info{};
        unsigned writing = 0, reading = 2;
        std::atomic<unsigned> middle{1};
        int window = 0, main = 0, key = 0, delay = 0;
        double rate = 0;
        std::int64_t clock = 0;
        std::uint64_t epoch = 0;
        Storage()
        {
            // Fault in the bounded buffers on the control thread, before publication.
            auto touch = [](volatile float *data, size_t length) {
                for (size_t i = 0; i < length; i += 1024)
                    data[i] = 0.f;
            };
            touch(history.get(), 4 * maxPre + 2 * maxPost);
            touch(snapshots.get(), 3 * 6 * SpectrumFrame::maxSize);
        }
        float *plane(int p) noexcept
        {
            return history.get() + (p < 4 ? p * maxPre : 4 * maxPre + (p - 4) * maxPost);
        }
        float *capture(unsigned slot, int p) noexcept
        {
            return snapshots.get() + (slot * 6 + unsigned(p)) * SpectrumFrame::maxSize;
        }
    };
    std::unique_ptr<Storage> owner;
    std::atomic<Storage *> published{nullptr}, hazard{nullptr}, readerHazard{nullptr};
    std::atomic<std::uint64_t> epoch{1};
    Storage *current = nullptr; // Audio-thread-only token for the matching post tap.
    static void write(float *ring, int capacity, std::int64_t at, const float *x, int count) noexcept
    {
        const int skip = std::max(0, count - capacity);
        at += skip;
        x += skip;
        count -= skip;
        const int pos = int(at % capacity), first = std::min(count, capacity - pos);
        std::copy_n(x, first, ring + pos);
        if (count > first)
            std::copy_n(x + first, count - first, ring);
    }
    static void read(const float *ring, int capacity, std::int64_t at, float *out, int count) noexcept
    {
        const int pos = int(at % capacity), first = std::min(count, capacity - pos);
        std::copy_n(ring + pos, first, out);
        if (count > first)
            std::copy_n(ring, count - first, out + first);
    }

  public:
    static_assert(std::atomic<unsigned>::is_always_lock_free && std::atomic<Storage *>::is_always_lock_free &&
                  std::atomic<std::uint64_t>::is_always_lock_free);

    ~SpectrumCapture() override { stopTimer(); }
    // Control-thread entry. A closing editor sees at most one in-flight writer.
    // If it is still using the retired allocation, reclaim it on a later UI tick.
    void enable(bool on)
    {
        if (on)
        {
            if (published.load(std::memory_order_relaxed))
                return;
            stopTimer();
            if (!owner)
                owner = std::make_unique<Storage>();
            reset();
            published.store(owner.get(), std::memory_order_seq_cst);
            return;
        }
        if (published.exchange(nullptr, std::memory_order_seq_cst))
            reset();
        collectRetired();
    }
    size_t retainedBytes() const noexcept
    {
        return owner
                   ? sizeof(Storage) + (4 * maxPre + 2 * maxPost + 3 * 6 * SpectrumFrame::maxSize) * sizeof(float)
                   : 0;
    }

  private:
    void collectRetired()
    {
        if (owner && (hazard.load(std::memory_order_seq_cst) == owner.get() ||
                      readerHazard.load(std::memory_order_seq_cst) == owner.get()))
        {
            if (!isTimerRunning())
                startTimer(20);
            return;
        }
        owner.reset();
        stopTimer();
    }
    void timerCallback() override
    {
        if (!published.load(std::memory_order_relaxed))
            collectRetired();
        else
            stopTimer();
    }

  public:
    void reset() noexcept { epoch.fetch_add(1, std::memory_order_relaxed); }
    bool begin(const float *left, const float *right, const float *keyL, const float *keyR, int n, double rate,
               int latency) noexcept
    {
        current = published.load(std::memory_order_acquire);
        if (!current)
            return false;
        hazard.store(current, std::memory_order_seq_cst);
        if (published.load(std::memory_order_seq_cst) != current || latency < 0 || latency > maximumDelay ||
            !(rate > 0) || n <= 0)
        {
            current = nullptr;
            hazard.store(nullptr, std::memory_order_seq_cst);
            return false;
        }
        auto &s = *current;
        const auto version = epoch.load(std::memory_order_relaxed);
        const int channels = right ? 2 : 1, keys = keyL ? (keyR ? 2 : 1) : 0;
        if (s.epoch != version || s.rate != rate || s.main != channels || s.key != keys || s.delay != latency)
        {
            s.epoch = epoch.fetch_add(1, std::memory_order_acq_rel) + 1;
            s.rate = rate;
            s.window = rate >= 144000  ? SpectrumFrame::maxSize
                       : rate >= 72000 ? 2 * SpectrumFrame::size
                                       : SpectrumFrame::size;
            s.main = channels;
            s.key = keys;
            s.delay = latency;
            s.clock = 0;
        }
        const int cap = s.delay + s.window + s.window / 4;
        write(s.plane(0), cap, s.clock, left, n);
        if (right)
            write(s.plane(1), cap, s.clock, right, n);
        if (keyL)
            write(s.plane(2), cap, s.clock, keyL, n);
        if (keyR && keyL)
            write(s.plane(3), cap, s.clock, keyR, n);
        return true;
    }
    void end(const float *left, const float *right, int n) noexcept
    {
        auto &s = *current;
        current = nullptr;
        const int hop = s.window / 4, postCap = s.window + hop, preCap = s.delay + postCap;
        write(s.plane(4), postCap, s.clock, left, n);
        if (right)
            write(s.plane(5), postCap, s.clock, right, n);
        const auto previous = s.clock;
        s.clock += n;
        const auto latest = s.clock - s.clock % hop;
        // Assemble the next four-hop analysis window incrementally. At k
        // samples into its last hop, four times k source samples are already
        // available. A small callback therefore copies 4*n samples per plane,
        // including the callback which publishes the finished slot.
        // A very large offline block can skip obsolete complete windows.
        auto at = std::max(previous, latest - hop);
        while (at < s.clock)
        {
            const auto hopStart = at - at % hop, frameEnd = hopStart + hop;
            const auto until = std::min(s.clock, frameEnd);
            if (frameEnd >= s.delay + s.window)
            {
                const int offset = int(at - hopStart) * 4, part = int(until - at) * 4;
                const auto postStart = frameEnd - s.window, sourceStart = postStart - s.delay;
                const auto slot = s.writing;
                read(s.plane(0), preCap, sourceStart + offset, s.capture(slot, 0) + offset, part);
                if (s.main == 2)
                    read(s.plane(1), preCap, sourceStart + offset, s.capture(slot, 1) + offset, part);
                read(s.plane(4), postCap, postStart + offset, s.capture(slot, 2) + offset, part);
                if (s.main == 2)
                    read(s.plane(5), postCap, postStart + offset, s.capture(slot, 3) + offset, part);
                if (s.key)
                    read(s.plane(2), preCap, sourceStart + offset, s.capture(slot, 4) + offset, part);
                if (s.key == 2)
                    read(s.plane(3), preCap, sourceStart + offset, s.capture(slot, 5) + offset, part);
                if (until == frameEnd)
                {
                    s.info[slot] = {s.window, s.main, s.key, s.delay, s.rate, sourceStart, s.epoch};
                    s.writing = s.middle.exchange(slot | full, std::memory_order_acq_rel) & 3;
                }
            }
            at = until;
        }
        hazard.store(nullptr, std::memory_order_seq_cst);
    }
    bool take(SpectrumFrame &frame)
    {
        auto *s = published.load(std::memory_order_acquire);
        if (!s)
            return false;
        readerHazard.store(s, std::memory_order_seq_cst);
        struct ReleaseRead
        {
            std::atomic<Storage *> &hazard;
            ~ReleaseRead() { hazard.store(nullptr, std::memory_order_seq_cst); }
        } release{readerHazard};
        if (published.load(std::memory_order_seq_cst) != s || !(s->middle.load(std::memory_order_acquire) & full))
            return false;
        const auto index = s->reading = s->middle.exchange(s->reading, std::memory_order_acq_rel) & 3;
        const auto &m = s->info[index];
        if (m.epoch != epoch.load(std::memory_order_acquire))
            return false;
        frame.numSamples = m.samples;
        frame.rate = m.rate;
        frame.sourceStart = m.start;
        frame.epoch = m.epoch;
        frame.mainChannels = m.main;
        frame.keyChannels = m.key;
        frame.latencySamples = m.delay;
        auto copy = [&](auto &out, int p) {
            auto *head = s->capture(index, p);
            out.assign(head, head + m.samples);
        };
        copy(frame.preLeft, 0);
        copy(frame.preRight, m.main == 2 ? 1 : 0);
        copy(frame.left, 2);
        copy(frame.right, m.main == 2 ? 3 : 2);
        if (m.key)
        {
            copy(frame.keyLeft, 4);
            copy(frame.keyRight, m.key == 2 ? 5 : 4);
        }
        else
        {
            frame.keyLeft.clear();
            frame.keyRight.clear();
        }
        return published.load(std::memory_order_acquire) == s && m.epoch == epoch.load(std::memory_order_acquire);
    }
};
} // namespace analysisDetail

// GUI-thread analyser. A Blackman-Harris window suppresses sidelobes and
// fourfold zero-padding samples its main lobe closely for peak interpolation.
class SpectralAnalyser
{
    using C = std::complex<float>;
    static constexpr int padding = 4;
    static constexpr float floorDb = -120.f;
    struct Trace
    {
        bool valid = false;
        std::vector<float> display, measured;
        std::vector<SpectrumPeak> maxima;
    };
    std::array<Trace, 3> traces;
    std::unique_ptr<juce::dsp::FFT> fft;
    std::vector<C> work, out;
    std::vector<float> window;
    double rate = 0, sumWindow = 1;
    int n = 0, transformSize = 0;
    std::int64_t lastStart = 0;
    std::uint64_t generation = 0;
    SpectrumChannel lastChannel = SpectrumChannel::stereo;
    static size_t ix(SpectrumTap t) { return size_t(t); }
    struct Plan
    {
        std::unique_ptr<juce::dsp::FFT> fft;
        std::vector<C> work, out;
        std::vector<float> window;
        double sum = 0;
    };
    int preparing = 0;
    bool asyncMode = false;
    std::future<Plan> pending;
    static Plan makePlan(int size)
    {
        Plan p;
        const int total = size * padding;
        p.fft = std::make_unique<juce::dsp::FFT>(juce::roundToInt(std::log2(total)));
        p.work.resize(size_t(total));
        p.out.resize(size_t(total));
        p.window.resize(size_t(size));
        for (int i = 0; i < size; ++i)
        {
            const double a = juce::MathConstants<double>::twoPi * i / size;
            const double w = .35875 - .48829 * std::cos(a) + .14128 * std::cos(2 * a) - .01168 * std::cos(3 * a);
            p.window[size_t(i)] = float(w);
            p.sum += w;
        }
        return p;
    }
    void configure(int size)
    {
        auto p = preparing == size && pending.valid() ? pending.get() : makePlan(size);
        n = size;
        transformSize = size * padding;
        fft = std::move(p.fft);
        work = std::move(p.work);
        out = std::move(p.out);
        window = std::move(p.window);
        sumWindow = p.sum;
        for (auto &t : traces)
        {
            t.display.assign(size_t(transformSize / 2 + 1), floorDb);
            t.measured.resize(t.display.size());
            t.maxima.reserve(64);
        }
    }
    void findPeaks(Trace &trace) const
    {
        const auto &instant = trace.measured;
        auto &peaks = trace.maxima;
        peaks.clear();
        const int end = std::min(transformSize / 2 - 1, int(std::floor(20000. * transformSize / rate)));
        const int start = std::max(2 * padding, int(std::floor(20. * transformSize / rate)));
        if (end <= start)
            return;
        const float top = *std::max_element(instant.begin() + start, instant.begin() + end + 1);
        const float threshold = std::max(-90.f, top - 76.f);
        for (int k = start; k <= end; ++k)
        {
            const float y = instant[size_t(k)], a = instant[size_t(k - 1)], b = instant[size_t(k + 1)];
            if (y < threshold || !(y > a && y >= b))
                continue;
            // Estimate the local background outside the window main lobe. The
            // upper median is robust to neighbouring tonal peaks and isolated dips.
            std::array<float, 32> background{};
            int count = 0;
            for (int side : {-1, 1})
                for (int j = 0; j < 16; ++j)
                {
                    const int at = k + side * (5 + j) * padding;
                    if (at > 0 && at < transformSize / 2)
                        background[size_t(count++)] = instant[size_t(at)];
                }
            if (count < 4)
                continue;
            auto mid = background.begin() + count * 2 / 3;
            std::nth_element(background.begin(), mid, background.begin() + count);
            const float prominence = y - *mid;
            if (prominence < 13.f)
                continue;
            const float curvature = a - 2 * y + b;
            if (!(curvature < -.0001f))
                continue;
            const float delta = std::clamp(.5f * (a - b) / curvature, -.5f, .5f);
            const float hz = float((k + double(delta)) * rate / transformSize), db = y - .25f * (a - b) * delta;
            if (hz >= 20.f && hz <= 20000.f)
                peaks.push_back({hz, db, prominence});
        }
        std::sort(peaks.begin(), peaks.end(), [](const auto &a, const auto &b) { return a.db > b.db; });
        if (peaks.size() > 64)
            peaks.resize(64);
    }
    void analyse(Trace &trace, const std::vector<float> &l, const std::vector<float> &r, SpectrumChannel channel,
                 float decay, bool replace)
    {
        trace.valid = l.size() >= size_t(n) && r.size() >= size_t(n);
        if (!trace.valid)
        {
            trace.maxima.clear();
            return;
        }
        double dcL = 0, dcR = 0;
        bool constant = true;
        for (int i = 0; i < n; ++i)
        {
            const float x = l[size_t(i)], y = r[size_t(i)];
            dcL += std::isfinite(x) ? x : 0;
            dcR += std::isfinite(y) ? y : 0;
            constant = constant && x == l.front() && y == r.front();
        }
        if (constant)
        {
            std::fill(trace.measured.begin(), trace.measured.end(), floorDb);
            for (auto &d : trace.display)
                d = replace ? floorDb : floorDb + decay * (d - floorDb);
            trace.maxima.clear();
            return;
        }
        dcL /= n;
        dcR /= n;
        for (int i = 0; i < n; ++i)
        {
            const auto a = l[size_t(i)], b = r[size_t(i)];
            const auto w = window[size_t(i)];
            work[size_t(i)] =
                C(float((std::isfinite(a) ? a : 0.f) - dcL) * w, float((std::isfinite(b) ? b : 0.f) - dcR) * w);
        }
        std::fill(work.begin() + n, work.end(), C{});
        fft->perform(work.data(), out.data(), false);
        const double mul = 2. / sumWindow;
        for (int i = 0; i <= transformSize / 2; ++i)
        {
            const auto p = out[size_t(i)], q = std::conj(out[size_t(i == 0 ? 0 : transformSize - i)]);
            const auto left = .5f * (p + q), right = C(0, -.5f) * (p - q);
            double power = 0;
            switch (channel)
            {
            case SpectrumChannel::left:
                power = std::norm(left);
                break;
            case SpectrumChannel::right:
                power = std::norm(right);
                break;
            case SpectrumChannel::mid:
                power = std::norm(.5f * (left + right));
                break;
            case SpectrumChannel::side:
                power = std::norm(.5f * (left - right));
                break;
            case SpectrumChannel::stereo:
                power = .5 * (std::norm(left) + std::norm(right));
                break;
            }
            const double scale = (i == 0 || i == transformSize / 2) ? mul * .5 : mul;
            const float db = float(10. * std::log10(std::max(1.e-12, power * scale * scale)));
            trace.measured[size_t(i)] = db;
            auto &shown = trace.display[size_t(i)];
            shown = replace || db >= shown ? db : db + decay * (shown - db);
        }
        findPeaks(trace);
    }

  public:
    // Optional UI-thread prewarm while the first complete capture is filling.
    // A client that opts in never blocks an update waiting for the FFT plan.
    void prepare(double sampleRate)
    {
        if (!std::isfinite(sampleRate) || sampleRate <= 0.)
            return;
        asyncMode = true;
        prepareSize(sampleRate >= 144000  ? SpectrumFrame::maxSize
                    : sampleRate >= 72000 ? 2 * SpectrumFrame::size
                                          : SpectrumFrame::size);
    }

  private:
    void prepareSize(int size)
    {
        if (n == size || (pending.valid() && preparing == size))
            return;
        if (pending.valid() && pending.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
            return;
        preparing = size;
        pending = std::async(std::launch::async, [size] { return makePlan(size); });
    }

  public:
    bool update(const SpectrumFrame &f, SpectrumChannel channel = SpectrumChannel::stereo)
    {
        if (f.numSamples < SpectrumFrame::size || f.numSamples > SpectrumFrame::maxSize ||
            (f.numSamples & (f.numSamples - 1)) != 0 || !std::isfinite(f.rate) || f.rate <= 0 ||
            f.mainChannels < 1)
        {
            for (auto &t : traces)
            {
                t.valid = false;
                t.maxima.clear();
            }
            return false;
        }
        const bool replace = f.epoch != generation || f.sourceStart <= lastStart || rate != f.rate ||
                             n != f.numSamples || channel != lastChannel;
        if (n != f.numSamples)
        {
            if (asyncMode)
            {
                prepareSize(f.numSamples);
                if (!pending.valid() || preparing != f.numSamples ||
                    pending.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
                {
                    for (auto &t : traces)
                    {
                        t.valid = false;
                        t.maxima.clear();
                    }
                    return false;
                }
            }
            configure(f.numSamples);
        }
        rate = f.rate;
        const float decay = replace ? 0.f : float(std::exp(-double(f.sourceStart - lastStart) / (.18 * rate)));
        analyse(traces[0], f.preLeft, f.preRight, channel, decay, replace);
        analyse(traces[1], f.left, f.right, channel, decay, replace);
        if (f.keyChannels)
            analyse(traces[2], f.keyLeft, f.keyRight, channel, decay, replace || !traces[2].valid);
        else
        {
            traces[2].valid = false;
            traces[2].maxima.clear();
        }
        generation = f.epoch;
        lastStart = f.sourceStart;
        lastChannel = channel;
        return true;
    }
    bool available(SpectrumTap tap) const noexcept { return traces[ix(tap)].valid; }
    const std::vector<SpectrumPeak> &peaks(SpectrumTap tap) const noexcept { return traces[ix(tap)].maxima; }
    float level(SpectrumTap tap, double lowHz, double highHz) const noexcept
    {
        return readLevel(tap, lowHz, highHz, false);
    }
    float measuredLevel(SpectrumTap tap, double lowHz, double highHz) const noexcept
    {
        return readLevel(tap, lowHz, highHz, true);
    }

  private:
    float readLevel(SpectrumTap tap, double lowHz, double highHz, bool raw) const noexcept
    {
        const auto &trace = traces[ix(tap)];
        if (!trace.valid || !(lowHz >= 0.) || !(highHz >= lowHz) || lowHz > rate * .5)
            return floorDb;
        const auto &data = raw ? trace.measured : trace.display;
        const auto lo = std::clamp(lowHz * transformSize / rate, 0., double(transformSize / 2));
        const auto hi = std::clamp(highHz * transformSize / rate, lo, double(transformSize / 2));
        auto value = [&](double bin) {
            const auto i = size_t(bin), j = std::min(i + 1, data.size() - 1);
            return data[i] + float(bin - i) * (data[j] - data[i]);
        };
        if (hi - lo < 1.)
            return value((lo + hi) * .5);
        float best = std::max(value(lo), value(hi));
        for (int b = int(std::ceil(lo)); b <= int(std::floor(hi)); ++b)
            best = std::max(best, data[size_t(b)]);
        return best;
    }
};
} // namespace studio::spectral
