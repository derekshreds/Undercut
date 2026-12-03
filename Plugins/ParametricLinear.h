#pragma once

#include "ParametricEQ.h"
#include <juce_dsp/juce_dsp.h>
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <complex>
#include <condition_variable>
#include <mutex>
#include <thread>
#include <vector>

namespace studio::spectral
{
struct LinearSection
{
    double g = 1, k = 1, direct = 1, band = 0, low = 0;
    Placement placement = Placement::stereo;
    bool neutral() const noexcept { return direct == 1. && band == 0. && low == 0.; }
    bool operator==(const LinearSection &r) const noexcept
    {
        return g == r.g && k == r.k && direct == r.direct && band == r.band && low == r.low &&
               placement == r.placement;
    }
};
using LinearSettings = std::array<LinearSection, bandCount>;

class LinearPhaseEQ final
{
    using C = std::complex<float>;
    using Matrix = std::array<float, 4>;
    static constexpr Matrix unity{1, 0, 0, 1};
    struct Bin
    {
        float re = 0, im = 0;
    };
    struct Bank
    {
        std::array<std::vector<Bin>, 4> partitions;
        std::array<int, 4> route{-1, -1, -1, -1};
        Matrix constant = unity;
        void identity()
        {
            route.fill(-1);
            constant = unity;
        }
    };
    enum Status
    {
        free,
        request,
        building,
        ready,
        inUse
    };
    struct Job
    {
        std::atomic<int> state{free};
        std::uint64_t epoch = 0;
        std::int64_t sourceFrame = 0;
        bool mono = false, late = false;
        LinearSettings settings;
        Bank bank;
    };

    class Designer
    {
      public:
        void prepare(int order, int partOrder)
        {
            n = 1 << order;
            h = 1 << partOrder;
            radius = n / 2 - h;
            large = std::make_unique<juce::dsp::FFT>(order);
            small = std::make_unique<juce::dsp::FFT>(partOrder + 1);
            in.resize(n);
            out.resize(n);
            smallIn.resize(2 * h);
            smallOut.resize(2 * h);
            target.resize(n / 2 + 1);
            warp.resize(n / 2 + 1);
            window.resize(radius + 1);
            for (int k = 0; k < n / 2; ++k)
                warp[size_t(k)] = std::tan(juce::MathConstants<double>::pi * k / n);
            for (int j = 0; j <= radius; ++j)
            {
                const auto t = std::clamp((double(j) / radius - .75) * 4., 0., 1.);
                window[size_t(j)] = float(.5 + .5 * std::cos(juce::MathConstants<double>::pi * t));
            }
        }
        size_t storageBytes() const noexcept
        {
            return sizeof(C) * (in.capacity() + out.capacity() + smallIn.capacity() + smallOut.capacity()) +
                   sizeof(Matrix) * target.capacity() + sizeof(double) * warp.capacity() +
                   sizeof(float) * window.capacity();
        }
        void design(const LinearSettings &bands, bool mono, Bank &bank) noexcept
        {
            bank.identity();
            std::fill(target.begin(), target.end(), unity);
            bool active = false;
            for (const auto &b : bands)
            {
                if (b.neutral() ||
                    (mono && (b.placement == Placement::right || b.placement == Placement::side)))
                    continue;
                active = true;
                for (int k = 0; k <= n / 2; ++k)
                {
                    float mag = float(std::abs(b.direct));
                    if (k < n / 2)
                    {
                        const double x = warp[size_t(k)] / b.g, a = 1. - x * x, c = b.k * x;
                        const auto re = b.direct * a + b.low, im = b.direct * c + b.band * x;
                        mag = float(std::sqrt((re * re + im * im) / (a * a + c * c)));
                    }
                    auto &m = target[size_t(k)];
                    if (mono || b.placement == Placement::stereo)
                    {
                        for (auto &v : m)
                            v *= mag;
                    }
                    else if (b.placement == Placement::left)
                    {
                        m[0] *= mag;
                        m[1] *= mag;
                    }
                    else if (b.placement == Placement::right)
                    {
                        m[2] *= mag;
                        m[3] *= mag;
                    }
                    else
                    {
                        const float a = .5f * (mag + 1),
                                    c = (b.placement == Placement::mid ? .5f : -.5f) * (mag - 1);
                        const auto old = m;
                        m = {a * old[0] + c * old[2], a * old[1] + c * old[3], c * old[0] + a * old[2],
                             c * old[1] + a * old[3]};
                    }
                }
            }
            if (!active)
                return;
            for (int route = 0; route < 4; ++route)
            {
                const auto slot = size_t(route);
                const bool constant = std::all_of(target.begin(), target.end(),
                                                  [&](const auto &m) { return m[slot] == target[0][slot]; });
                if (constant)
                {
                    bank.constant[slot] = target[0][slot];
                    continue;
                }
                bank.constant[slot] = 0;
                int equal = -1;
                for (int previous = 0; previous < route; ++previous)
                    if (bank.route[size_t(previous)] >= 0 &&
                        std::all_of(target.begin(), target.end(),
                                    [&](const auto &m) { return m[slot] == m[size_t(previous)]; }))
                    {
                        equal = bank.route[size_t(previous)];
                        break;
                    }
                bank.route[slot] = equal >= 0 ? equal : route;
                if (equal >= 0)
                    continue;
                // A real, even spectrum gives a zero-phase impulse. Explicit
                // symmetry plus a tapered finite support produce one common,
                // exact group delay for every element of the stereo matrix.
                for (int k = 0; k < n; ++k)
                    in[size_t(k)] = {target[size_t(std::min(k, n - k))][slot], 0.f};
                large->perform(in.data(), out.data(), true);
                const int taps = radius * 2 + 1, parts = (taps + h - 1) / h;
                for (int part = 0; part < parts; ++part)
                {
                    std::fill(smallIn.begin(), smallIn.end(), C{});
                    for (int j = 0; j < h && part * h + j < taps; ++j)
                    {
                        const auto lag = size_t(std::abs(part * h + j - radius));
                        smallIn[size_t(j)] = {
                            .5f * (out[lag].real() + out[(n - lag) & (n - 1)].real()) * window[lag], 0.f};
                    }
                    small->perform(smallIn.data(), smallOut.data(), false);
                    auto *dst = bank.partitions[slot].data() + part * (h + 1);
                    for (int k = 0; k <= h; ++k)
                        dst[k] = {smallOut[size_t(k)].real(), smallOut[size_t(k)].imag()};
                }
            }
        }

      private:
        int n = 0, h = 0, radius = 0;
        std::unique_ptr<juce::dsp::FFT> large, small;
        std::vector<double> warp;
        std::vector<float> window;
        std::vector<Matrix> target;
        std::vector<C> in, out, smallIn, smallOut;
    };

  public:
    ~LinearPhaseEQ() { stop(); }
    void setActive(bool enabled)
    {
        {
            std::lock_guard<std::mutex> lock(mutex);
            active.store(enabled, std::memory_order_release);
        }
        wake.notify_all();
    }
    void prepare(double rate, const LinearSettings &initial, bool mono, int resolution)
    {
        stop();
        const int standardOrder = std::clamp(int(std::lround(std::log2(rate * .34))), 11, 17);
        const int extra = resolution == 2 ? 3 : resolution == 1 ? 2 : 0;
        const int order = std::min(standardOrder + extra, 17 + resolution);
        const int partOrder = std::clamp(order - 7, 6, 10);
        size = 1 << order;
        hop = 1 << partOrder;
        radius = size / 2 - hop;
        parts = (2 * radius + hop) / hop;
        control = std::max(4 * hop, (1 << standardOrder) / (resolution == 2 ? 4 : 8));
        deferredControls = std::max(0, latency() / control - 4);
        designer.prepare(order, partOrder);
        fft = std::make_unique<juce::dsp::FFT>(partOrder + 1);
        dry.resize(size);
        trimHistory.resize(size);
        output.resize(hop);
        fadeOutput.resize(hop);
        fftIn.resize(hop * 2);
        fftOut.resize(hop * 2);
        const size_t bins = size_t(parts) * size_t(hop + 1);
        for (auto &history : inputs)
            history.resize(bins);
        for (auto &channel : sums)
            channel.resize(hop + 1);
        for (auto &channel : oldSums)
            channel.resize(hop + 1);
        for (auto &job : jobs)
        {
            for (auto &buffer : job.bank.partitions)
                buffer.resize(bins);
            job.state.store(free, std::memory_order_relaxed);
        }
        current = 0;
        old = -1;
        jobs[0].bank.identity();
        designer.design(initial, mono, jobs[0].bank);
        jobs[0].settings = initial;
        jobs[0].mono = mono;
        initialWasDesigned = true;
        jobs[0].state.store(inUse, std::memory_order_relaxed);
        exit.store(false, std::memory_order_release);
        active.store(true, std::memory_order_release);
        worker = std::thread([this] { work(); });
    }

    // Owned data and vector storage; excludes platform FFT plans and thread stacks.
    size_t storageBytes() const noexcept
    {
        size_t bytes = sizeof(*this) + designer.storageBytes() + sizeof(float) * trimHistory.capacity();
        for (const auto *v : {&dry, &output, &fadeOutput, &fftIn, &fftOut})
            bytes += sizeof(C) * v->capacity();
        for (const auto *a : {&inputs, &sums, &oldSums})
            for (const auto &v : *a)
                bytes += sizeof(Bin) * v.capacity();
        for (const auto &job : jobs)
            for (const auto &v : job.bank.partitions)
                bytes += sizeof(Bin) * v.capacity();
        return bytes;
    }
    int latency() const noexcept { return size / 2; }
    int taps() const noexcept { return 2 * radius + 1; }
    int partitionHop() const noexcept { return hop; }
    int controlHop() const noexcept { return control; }
    unsigned missedDeadlines() const noexcept { return missed.load(std::memory_order_relaxed); }
    void reset(float level) noexcept
    {
        ++epoch;
        clock = 0;
        appliedAt = -1;
        head = offset = phase = fadeLeft = 0;
        historyHead = 0;
        if (old >= 0)
        {
            jobs[size_t(old)].state.store(free, std::memory_order_release);
            old = -1;
        }
        requested = false;
        missed.store(0);
        for (auto &job : jobs)
        {
            int pending = request;
            job.state.compare_exchange_strong(pending, free, std::memory_order_acq_rel);
        }
        // Logical history reset avoids clearing a maximum-resolution delay
        // line or partition history on the audio callback after a transport seek.
        initialTrim = level;
        validHistory = 0;
        std::fill(output.begin(), output.end(), C{});
    }
    void process(float *left, float *right, int count, const LinearSettings &settings,
                 juce::SmoothedValue<float> &trim, bool bypass, bool offline, float* alignedLeft=nullptr, float* alignedRight=nullptr) noexcept
    {
        if (!fft)
            return;
        for (int start = 0; start < count;)
        {
            if (phase == 0)
            {
                const auto serial = clock / control;
                savedControls[size_t(serial) % savedControls.size()] = {settings, right == nullptr};
                // Record source-time edits immediately. Design only four control
                // intervals ahead of their compensated output, so the longer FIR
                // does not require an unbounded queue of coefficient banks.
                if (serial == 0 && deferredControls > 0)
                    submit(settings, right == nullptr, 0, offline);
                if (serial >= deferredControls)
                {
                    const auto due = serial - deferredControls;
                    const auto &snapshot = savedControls[size_t(due) % savedControls.size()];
                    submit(snapshot.settings, snapshot.mono, due * control, offline);
                }
            }
            if (offset == 0)
            {
                select(clock + hop - latency(), offline);
                for (auto &values : sums)
                    std::fill(values.begin(), values.end(), Bin{});
                if (old >= 0)
                    for (auto &values : oldSums)
                        std::fill(values.begin(), values.end(), Bin{});
            }
            const int n = std::min(count - start, hop - offset);
            const int first = 1 + offset * (parts - 1) / hop;
            const int end = 1 + (offset + n) * (parts - 1) / hop;
            // All except partition zero use already-complete input spectra.
            // Distribute this work across the incoming hardware callbacks.
            const int validEnd = std::min(end, validHistory + 1);
            if (first < validEnd)
                accumulate(jobs[size_t(current)].bank, first, validEnd, sums);
            if (old >= 0 && first < validEnd)
                accumulate(jobs[size_t(old)].bank, first, validEnd, oldSums);
            for (int i = start; i < start + n; ++i)
            {
                dry[size_t(head)] = {left[i], right ? right[i] : 0.f};
                trimHistory[size_t(head)] = trim.getNextValue();
                const int delayed = (head + size - latency()) & (size - 1);
                const bool hasDry = clock + i - start >= latency();
                if(alignedLeft)
                {
                    const auto aligned=hasDry?dry[size_t(delayed)]:C{};
                    alignedLeft[i]=aligned.real();
                    if(alignedRight)alignedRight[i]=aligned.imag();
                }
                const auto y =
                    bypass ? (hasDry ? dry[size_t(delayed)] : C{})
                           : output[size_t(offset)] * (hasDry ? trimHistory[size_t(delayed)] : initialTrim);
                left[i] = y.real();
                if (right)
                    right[i] = y.imag();
                head = (head + 1) & (size - 1);
                ++offset;
            }
            start += n;
            clock += n;
            phase += n;
            if (phase == control)
                phase = 0;
            if (offset == hop)
            {
                offset = 0;
                renderHop();
            }
        }
    }

  private:
    void stop()
    {
        {
            std::lock_guard<std::mutex> lock(mutex);
            exit.store(true, std::memory_order_release);
        }
        wake.notify_all();
        if (worker.joinable())
            worker.join();
    }
    void work()
    {
        int idleMs = 1;
        while (!exit.load(std::memory_order_acquire))
        {
            bool didWork = false;
            for (auto &job : jobs)
            {
                if (exit.load(std::memory_order_acquire))
                    break;
                int expected = request;
                if (!job.state.compare_exchange_strong(expected, building, std::memory_order_acq_rel))
                    continue;
                designer.design(job.settings, job.mono, job.bank);
                job.state.store(ready, std::memory_order_release);
                wake.notify_all();
                didWork = true;
            }
            if (didWork)
                idleMs = 1;
            if (!didWork)
            {
                std::unique_lock<std::mutex> lock(mutex);
                if (active.load(std::memory_order_acquire))
                {
                    wake.wait_for(lock, std::chrono::milliseconds(idleMs));
                    idleMs = std::min(12, idleMs + 1);
                }
                else
                    wake.wait(lock, [this] {
                        return exit.load(std::memory_order_acquire) || active.load(std::memory_order_acquire) ||
                               std::any_of(jobs.begin(), jobs.end(), [](const auto &j) {
                                   return j.state.load(std::memory_order_acquire) == request;
                               });
                    });
            }
        }
    }
    void submit(const LinearSettings &settings, bool mono, std::int64_t targetFrame, bool offline) noexcept
    {
        // Empty slots are exclusively owned by the audio thread until release-
        // published. The worker never reads a renderer-owned kernel bank.
        for (auto &job : jobs)
            if (job.state.load(std::memory_order_acquire) == ready && job.epoch != epoch)
                job.state.store(free, std::memory_order_release);
        if (requested && mono == queuedMono && settings == queued)
            return;
        if (!requested && initialWasDesigned && jobs[size_t(current)].mono == mono &&
            jobs[size_t(current)].settings == settings)
        {
            queued = settings;
            queuedMono = mono;
            requested = true;
            return;
        }
        for (auto &job : jobs)
        {
            if (job.state.load(std::memory_order_acquire) != free)
                continue;
            job.settings = settings;
            job.mono = mono;
            job.sourceFrame = targetFrame;
            job.epoch = epoch;
            job.late = false;
            job.state.store(request, std::memory_order_release);
            queued = settings;
            queuedMono = mono;
            requested = true;
            if (offline)
                wake.notify_one();
            return;
        }
        // Live overload coalesces the latest edit at the following control
        // boundary; the valid previous audio path is never stalled or muted.
        missed.fetch_add(1, std::memory_order_relaxed);
    }
    void select(std::int64_t source, bool offline) noexcept
    {
        int latest = -1;
        for (size_t i = 0; i < jobs.size(); ++i)
        {
            auto &job = jobs[i];
            const int state = job.state.load(std::memory_order_acquire);
            if (state == free || state == inUse || job.epoch != epoch)
                continue;
            if (job.sourceFrame <= appliedAt)
            {
                if (state == ready)
                    job.state.store(free, std::memory_order_release);
                continue;
            }
            if (job.sourceFrame > std::max<std::int64_t>(0, source))
                continue;
            if (latest < 0 || jobs[size_t(latest)].sourceFrame < job.sourceFrame)
                latest = int(i);
        }
        if (latest < 0)
            return;
        auto &next = jobs[size_t(latest)];
        if (next.state.load(std::memory_order_acquire) != ready)
        {
            if (!offline)
            {
                if (source >= 0 && !next.late)
                {
                    next.late = true;
                    missed.fetch_add(1, std::memory_order_relaxed);
                }
                return;
            }
            // A DAW declares faster-than-real-time export. Wait only there;
            // wall-clock scheduling must never change an offline bounce.
            while (next.state.load(std::memory_order_acquire) != ready)
            {
                std::unique_lock<std::mutex> lock(mutex);
                wake.notify_one();
                wake.wait_for(lock, std::chrono::milliseconds(1));
            }
        }
        if (old >= 0)
            jobs[size_t(old)].state.store(free, std::memory_order_release);
        old = current;
        current = latest;
        initialWasDesigned = true;
        appliedAt = next.sourceFrame;
        next.state.store(inUse, std::memory_order_release);
        fadeLeft = source > 0 ? 4 * hop : 0;
        if (fadeLeft == 0)
        {
            jobs[size_t(old)].state.store(free, std::memory_order_release);
            old = -1;
        }
        for (size_t i = 0; i < jobs.size(); ++i)
            if (int(i) != current)
            {
                auto &job = jobs[i];
                if (job.state.load(std::memory_order_acquire) == ready && job.epoch == epoch &&
                    job.sourceFrame <= next.sourceFrame)
                    job.state.store(free, std::memory_order_release);
            }
    }

    void forward() noexcept
    {
        for (int j = 0; j < 2 * hop; ++j)
            fftIn[size_t(j)] =
                clock - 2 * hop + j < 0 ? C{} : dry[size_t((head + size - 2 * hop + j) & (size - 1))];
        fft->perform(fftIn.data(), fftOut.data(), false);
        auto *l = inputs[0].data() + historyHead * (hop + 1);
        auto *r = inputs[1].data() + historyHead * (hop + 1);
        for (int k = 0; k <= hop; ++k)
        {
            const auto f = fftOut[size_t(k)], neg = std::conj(fftOut[size_t(k ? 2 * hop - k : 0)]);
            const auto a = .5f * (f + neg), b = C(0, -.5f) * (f - neg);
            l[k] = {a.real(), a.imag()};
            r[k] = {b.real(), b.imag()};
        }
    }
    void accumulate(const Bank &bank, int first, int end, std::array<std::vector<Bin>, 2> &sum) noexcept
    {
        const int width = hop + 1;
        // The common four-route bank needs two products from each input spectrum.
        // Fuse the independent output rows while retaining the original accumulation
        // order within every output: all left-input partitions, then all right-input ones.
        if (bank.route[0] >= 0 && bank.route[1] >= 0 && bank.route[2] >= 0 && bank.route[3] >= 0)
        {
            auto* left = sum[0].data();
            auto* right = sum[1].data();
            for (int channel = 0; channel < 2; ++channel)
            {
                const auto* a = bank.partitions[size_t(bank.route[size_t(channel)])].data() + first * width;
                const auto* b = bank.partitions[size_t(bank.route[size_t(channel + 2)])].data() + first * width;
                int h = historyHead - first;
                if (h < 0) h += parts;
                for (int p = first; p < end; ++p)
                {
                    const auto* input = inputs[size_t(channel)].data() + h * width;
                    for (int k = 0; k < width; ++k)
                    {
                        const auto x = input[k];
                        left[k].re += x.re * a[k].re - x.im * a[k].im;
                        left[k].im += x.re * a[k].im + x.im * a[k].re;
                        right[k].re += x.re * b[k].re - x.im * b[k].im;
                        right[k].im += x.re * b[k].im + x.im * b[k].re;
                    }
                    a += width; b += width;
                    if (--h < 0) h = parts - 1;
                }
            }
            return;
        }
        for (int path = 0; path < 4; ++path)
        {
            const int index = bank.route[size_t(path)];
            if (index < 0)
                continue;
            auto *dest = sum[size_t(path / 2)].data();
            int h = historyHead - first;
            if (h < 0)
                h += parts;
            const auto *freq = bank.partitions[size_t(index)].data() + first * width;
            for (int p = first; p < end; ++p)
            {
                const auto *x = inputs[size_t(path % 2)].data() + h * width;
                for (int k = 0; k < width; ++k)
                {
                    dest[k].re += x[k].re * freq[k].re - x[k].im * freq[k].im;
                    dest[k].im += x[k].re * freq[k].im + x[k].im * freq[k].re;
                }
                freq += width;
                if (--h < 0)
                    h = parts - 1;
            }
        }
    }
    void inverse(const Bank &bank, const std::array<std::vector<Bin>, 2> &sum, std::vector<C> &result) noexcept
    {
        const bool nonzero = std::any_of(bank.route.begin(), bank.route.end(), [](int i) { return i >= 0; });
        if (nonzero)
        {
            for (int k = 0; k <= hop; ++k)
            {
                const auto l = sum[0][size_t(k)], r = sum[1][size_t(k)];
                fftIn[size_t(k)] = {l.re - r.im, l.im + r.re};
                if (k > 0 && k < hop)
                    fftIn[size_t(2 * hop - k)] = {l.re + r.im, -l.im + r.re};
            }
            fft->perform(fftIn.data(), fftOut.data(), true);
        }
        const auto &m = bank.constant;
        if (nonzero && m[0] == 0.f && m[1] == 0.f && m[2] == 0.f && m[3] == 0.f)
        {
            std::copy_n(fftOut.data() + hop, hop, result.data());
            return;
        }
        for (int j = 0; j < hop; ++j)
        {
            const auto d =
                clock - latency() + j < 0 ? C{} : dry[size_t((head + size - latency() + j) & (size - 1))];
            const C direct{m[0] * d.real() + m[1] * d.imag(), m[2] * d.real() + m[3] * d.imag()};
            result[size_t(j)] = nonzero ? fftOut[size_t(hop + j)] + direct : direct;
        }
    }
    void renderHop() noexcept
    {
        forward();
        const auto &bank = jobs[size_t(current)].bank;
        accumulate(bank, 0, 1, sums);
        inverse(bank, sums, output);
        if (old >= 0)
        {
            const auto &fading = jobs[size_t(old)].bank;
            accumulate(fading, 0, 1, oldSums);
            inverse(fading, oldSums, fadeOutput);
            for (int j = 0; j < hop; ++j)
            {
                const float t = 1.f - float(fadeLeft - 1) / float(4 * hop), f = t * t * (3.f - 2.f * t);
                output[size_t(j)] = fadeOutput[size_t(j)] + f * (output[size_t(j)] - fadeOutput[size_t(j)]);
                --fadeLeft;
            }
            if (fadeLeft == 0)
            {
                jobs[size_t(old)].state.store(free, std::memory_order_release);
                old = -1;
            }
        }
        validHistory = std::min(validHistory + 1, parts - 1);
        if (++historyHead == parts)
            historyHead = 0;
    }

    Designer designer;
    std::unique_ptr<juce::dsp::FFT> fft;
    std::array<Job, 9> jobs;
    std::array<std::vector<Bin>, 2> inputs, sums, oldSums;
    std::vector<C> dry, output, fadeOutput, fftIn, fftOut;
    std::vector<float> trimHistory;
    struct SavedControls
    {
        LinearSettings settings;
        bool mono = false;
    };
    std::array<SavedControls, 32> savedControls;
    LinearSettings queued{};
    int validHistory = 0, deferredControls = 0;
    float initialTrim = 1.f;
    std::int64_t clock = 0, appliedAt = -1;
    std::uint64_t epoch = 0;
    int size = 0, hop = 0, radius = 0, parts = 0, control = 0, head = 0, offset = 0, phase = 0, historyHead = 0,
        current = 0, old = -1, fadeLeft = 0;
    bool requested = false, queuedMono = false, initialWasDesigned = false;
    std::atomic<unsigned> missed{0};
    std::atomic<bool> exit{false}, active{false};
    std::thread worker;
    std::mutex mutex;
    std::condition_variable wake;
};
} // namespace studio::spectral
