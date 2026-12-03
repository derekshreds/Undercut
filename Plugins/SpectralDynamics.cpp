#include "SpectralDynamics.h"
#include "FrequencyFft.h"
#include <atomic>
#include <cassert>
#include <vector>
#include <limits>

#include <algorithm>
#include <cmath>
#include <complex>
#include <cstring>

namespace studio::spectral
{
namespace
{
using Complex = std::complex<float>;
constexpr int quantum = 16;
constexpr float floorDb = -120.f;

int orderFor(double rate) noexcept
{
    if (rate > 100000.)
        return 13;
    if (rate > 50000.)
        return 12;
    return 11;
}

struct BandState
{
    std::vector<float> motion, weights;
    bool geometryChanged = true;
    Placement placement = Placement::stereo;
    bool measuring = false, relative = false;
    int detector = 0;
    Shape shape = Shape::bell;
    float centreBin = 0, inverseCentre = 0, q = 1, width = 0;
    float threshold = 0, range = 0, attack = 0, release = 0;
    float peakMotion = 0, peakPower = 0;
};

struct PowerSpectrum
{
    std::vector<float> power, bedDb;
    // A double accumulator keeps quiet high-frequency bins measurable beside
    // a loud low-frequency fundamental.
    std::vector<double> integral;
    void prepare(int n)
    {
        power.resize(n);
        bedDb.resize(n);
        integral.resize(n + 1);
    }
    float average(int first, int end) const noexcept
    {
        return float((integral[size_t(end)] - integral[size_t(first)]) / std::max(1, end - first));
    }
};

float region(const BandState& b, int bin) noexcept
{
    if (bin == 0)
        return b.shape == Shape::lowShelf ? 1.f : 0.f;
    const float x = b.q * (float(bin) * b.inverseCentre - b.centreBin / float(bin));
    if (b.shape == Shape::bell)
        return 1.f / (1.f + x * x);
    const float direction = x / std::sqrt(1.f + x * x);
    return .5f + (b.shape == Shape::highShelf ? .5f : -.5f) * direction;
}

struct Decibels
{
    // Linear interpolation of the binary mantissa and a separate dB gain
    // table keep expensive transcendentals outside the per-band/bin loop.
    std::array<float, 257> mantissa{};
    std::array<float, 1537> gains{}; // -72 .. +24 dB, 1/16 dB spacing
    Decibels()
    {
        for (size_t i = 0; i < mantissa.size(); ++i)
            mantissa[i] = 10.f * std::log10(1.f + float(i) / 256.f);
        for (size_t i = 0; i < gains.size(); ++i)
            gains[i] = std::pow(10.f, (-72.f + float(i) / 16.f) / 20.f);
    }
    float db(float power) const noexcept
    {
        if (!(power > 1.e-12f))
            return floorDb;
        std::uint32_t bits = 0;
        std::memcpy(&bits, &power, sizeof(bits));
        const int exponent = int(bits >> 23) - 127;
        const unsigned index = (bits >> 15) & 255u;
        const float part = float(bits & 32767u) / 32768.f;
        return float(exponent) * 3.01029995664f + mantissa[index] + part * (mantissa[index + 1] - mantissa[index]);
    }
    float gain(float dB) const noexcept
    {
        if (dB == 0.f)
            return 1.f;
        const float t = std::clamp((dB + 72.f) * 16.f, 0.f, 1536.f);
        const int i = std::min(1535, int(t));
        return gains[size_t(i)] + (t - float(i)) * (gains[size_t(i + 1)] - gains[size_t(i)]);
    }
};
} // namespace

struct SpectralDynamics::Impl
{
    double rate = 48000;
    int n = 0, hop = 0, bins = 0, delay = 0, mask = 0;
    std::int64_t clock = 0, frameEnd = 0;
    std::unique_ptr<FrequencyFft> fft;
    std::vector<Complex> input, key, overlap, work, spectrum, keySpectrum, delta, time, halves, twiddle;
    bool splitFft = false;
    std::vector<float> window;
    // 0 linked max, 1 left, 2 right, 3 mid, 4 side, 5 external linked max.
    std::array<PowerSpectrum, 6> powers;
    std::array<bool, 6> need{}, needBed{};
    std::array<BandState, bandCount> bands;
    std::array<int, bandCount> active{};
    int activeCount = 0;
    bool hasDelta = false;
    std::array<std::atomic<float>, bandCount> motion{}, level{};
    std::array<float, SpectralMotionFrame::size> readBin{};
    std::array<int, SpectralMotionFrame::size> readFirst{}, readEnd{};
    std::array<std::atomic<float>, SpectralMotionFrame::size> published{};
    std::atomic<float> publishedMax{20000};
    std::atomic<std::uint64_t> request{0}, usedRequest{0}, generation{0};
    std::uint64_t frameRequest = 0;
    Decibels levels;

    void prepare(double sr)
    {
        rate = std::isfinite(sr) && sr > 0 ? sr : 48000.;
        const int order = orderFor(rate);
        splitFft = order >= 12;
        fft = std::make_unique<FrequencyFft>(splitFft ? order - 1 : order);
        n = 1 << order;
        hop = n / 4;
        bins = n / 2 + 1;
        delay = n + hop;
        mask = 2 * n - 1;
        for (auto* v : {&input, &key, &overlap})
            v->resize(size_t(2 * n));
        for (auto* v : {&work, &spectrum, &keySpectrum, &delta, &time, &halves})
            v->resize(size_t(n));
        twiddle.resize(size_t(n / 2));
        for (int i = 0; i < n / 2; ++i)
            twiddle[size_t(i)] = std::polar(1.f, float(-6.283185307179586476925286766559 * i / n));
        window.resize(size_t(n));
        for (int i = 0; i < n; ++i)
            window[size_t(i)] = float(.5 - .5 * std::cos(6.283185307179586476925286766559 * double(i) / n));
        for (auto& p : powers)
            p.prepare(bins);
        for (auto& b : bands)
        {
            b.motion.resize(size_t(bins));
            b.weights.resize(size_t(bins));
            b.centreBin = 0;
        }
        const double maximum = std::min(20000., rate * .5);
        const double pixelRatio = std::pow(maximum / 20., 1. / (readBin.size() - 1));
        for (size_t i = 0; i < readBin.size(); ++i)
        {
            const double centre = 20. * std::pow(pixelRatio, double(i)) * double(n) / rate;
            readBin[i] = float(centre);
            readFirst[i] = std::clamp(int(std::ceil(centre / std::sqrt(pixelRatio))), 0, bins);
            readEnd[i] = std::clamp(int(std::ceil(centre * std::sqrt(pixelRatio))), 0, bins);
        }
        publishedMax.store(float(maximum), std::memory_order_relaxed);
        reset();
    }

    void reset() noexcept
    {
        clock = 0;
        frameEnd = 0;
        activeCount = 0;
        hasDelta = false;
        for (auto* v : {&input, &key, &overlap})
            std::fill(v->begin(), v->end(), Complex{});
        for (size_t i = 0; i < bands.size(); ++i)
        {
            auto& b = bands[i];
            std::fill(b.motion.begin(), b.motion.end(), 0.f);
            b.centreBin = 0; // A transport reset may interrupt a geometry-table update mid-hop.
            b.peakMotion = 0;
            motion[i].store(0.f, std::memory_order_relaxed);
            level[i].store(floorDb, std::memory_order_relaxed);
        }
        usedRequest.store(0, std::memory_order_release);
    }

    void transform(const std::vector<Complex>& ring, std::vector<Complex>& out) noexcept
    {
        const int start = int((frameEnd - n) & mask);
        for (int i = 0; i < n; ++i)
            work[size_t(i)] = ring[size_t((start + i) & mask)] * window[size_t(i)];
        fft->perform(work.data(), out.data(), false);
    }

    // Decompose large transforms into their even and odd subsequences. The
    // two exact half-size transforms run in different short device periods.
    void forwardHalf(const std::vector<Complex>& ring, int parity) noexcept
    {
        const int start = int((frameEnd - n) & mask), half = n / 2;
        for (int i = 0; i < half; ++i)
        {
            const int j = 2 * i + parity;
            work[size_t(i)] = ring[size_t((start + j) & mask)] * window[size_t(j)];
        }
        fft->perform(work.data(), halves.data() + parity * half, false);
    }

    void joinHalves(std::vector<Complex>& out) noexcept
    {
        const int half = n / 2;
        for (int i = 0; i < half; ++i)
        {
            const Complex e = halves[size_t(i)], o = twiddle[size_t(i)] * halves[size_t(i + half)];
            out[size_t(i)] = e + o;
            out[size_t(i + half)] = e - o;
        }
    }

    void inverseHalf(int parity) noexcept
    {
        const int half = n / 2;
        for (int i = 0; i < half; ++i)
        {
            const auto a = delta[size_t(i)], b = delta[size_t(i + half)];
            work[size_t(i)] = parity ? .5f * (a - b) * std::conj(twiddle[size_t(i)]) : .5f * (a + b);
        }
        fft->perform(work.data(), time.data() + parity * half, true);
    }

    void beginFrame(const SpectralDynamicsConfig& config) noexcept
    {
        frameEnd = clock;
        activeCount = 0;
        need.fill(false);
        needBed.fill(false);
        hasDelta = false;
        frameRequest = request.load(std::memory_order_relaxed);
        for (int i = 0; i < bandCount; ++i)
        {
            const auto& in = config.bands[size_t(i)];
            auto& b = bands[size_t(i)];
            b.measuring = in.enabled && in.dynamic && !isCut(in.shape);
            if (!b.measuring && std::abs(b.peakMotion) < .00001f)
            {
                b.peakMotion = 0.f;
                motion[size_t(i)].store(0.f, std::memory_order_relaxed);
                level[size_t(i)].store(floorDb, std::memory_order_relaxed);
                continue;
            }
            if (b.measuring)
            {
                const float centre = float(std::clamp(double(in.hz), 8., rate * .499) * n / rate);
                const float q = std::clamp(in.q, .1f, 32.f);
                b.geometryChanged = b.centreBin != centre || b.shape != in.shape || b.q != q;
                b.placement = in.placement;
                b.shape = in.shape;
                b.centreBin = centre;
                b.inverseCentre = 1.f / b.centreBin;
                b.q = q;
                const float spread = 1.f - std::clamp(in.selectivity * .01f, 0.f, 1.f);
                b.width = .12246205f * spread * spread;
                b.detector = in.external ? 5 : int(in.placement);
                need[size_t(b.detector)] = true;
                b.threshold = std::clamp(in.threshold, -120.f, 0.f);
                b.range = std::clamp(in.range, -36.f, 36.f);
                b.relative = config.relative[size_t(i)];
                needBed[size_t(b.detector)] |= b.relative;
                b.attack = float(-std::expm1(-1000. * hop / (rate * std::max(.1f, in.attack))));
                b.release = float(-std::expm1(-1000. * hop / (rate * std::max(.1f, in.release))));
            }
            active[size_t(activeCount++)] = i;
            b.peakMotion = 0;
            b.peakPower = 0;
        }
        if (activeCount > 0)
        {
            if (splitFft)
                forwardHalf(input, 0);
            else
                transform(input, spectrum);
        }
    }

    static void unpack(const std::vector<Complex>& packed, int k, int size, Complex& l, Complex& r) noexcept
    {
        const Complex direct = packed[size_t(k)], mirror = std::conj(packed[size_t((-k) & (size - 1))]);
        l = (direct + mirror) * .5f;
        r = (direct - mirror) * Complex(0, -.5f);
    }

    void prepareDetectors(int first, int end) noexcept
    {
        const float norm = 16.f / float(n * n); // Peak-amplitude power for a Hann-windowed, bin-centred sinusoid.
        for (int k = first; k < end; ++k)
        {
            Complex l, r;
            unpack(spectrum, k, n, l, r);
            const float scale = (k == 0 || k == n / 2) ? norm * .25f : norm;
            const float lp = std::norm(l) * scale, rp = std::norm(r) * scale;
            if (need[0])
                powers[0].power[size_t(k)] = std::max(lp, rp);
            if (need[1])
                powers[1].power[size_t(k)] = lp;
            if (need[2])
                powers[2].power[size_t(k)] = rp;
            if (need[3])
                powers[3].power[size_t(k)] = .25f * scale * std::norm(l + r);
            if (need[4])
                powers[4].power[size_t(k)] = .25f * scale * std::norm(l - r);
            if (need[5])
            {
                unpack(keySpectrum, k, n, l, r);
                powers[5].power[size_t(k)] = std::max(std::norm(l), std::norm(r)) * scale;
            }
        }
        for (size_t d = 0; d < need.size(); ++d)
        {
            if (!need[d])
                continue;
            auto& p = powers[d];
            double sum = p.integral[size_t(first)];
            for (int k = first; k < end; ++k)
                p.integral[size_t(k + 1)] = (sum += p.power[size_t(k)]);
        }
    }

    float target(BandState& b, int k) const noexcept
    {
        const auto& p = powers[size_t(b.detector)];
        const int radius = int(float(k) * b.width + .5f);
        float power = p.power[size_t(k)];
        if (radius > 0)
            power = std::max(power, p.average(std::max(0, k - radius), std::min(bins, k + radius + 1)));
        if (b.geometryChanged)
            b.weights[size_t(k)] = region(b, k);
        const float weight = b.weights[size_t(k)];
        b.peakPower = std::max(b.peakPower, power * weight * weight);
        const float db = levels.db(power);
        if (db <= b.threshold)
            return 0.f;
        float drive = std::min(1.f, (db - b.threshold) / 12.f);
        if (b.relative)
            drive *= std::clamp((db - p.bedDb[size_t(k)] - 3.f) / 12.f, 0.f, 1.f);
        return b.range * weight * drive;
    }

    void processBins(int first, int end) noexcept
    {
        // The N/4 hop gives at most 47 bins in one slice. Work across a
        // contiguous span per band so its envelope and region stay in cache.
        std::array<std::array<float, 64>, 5> axes{};
        assert(end - first <= 64);
        for (size_t i = 0; i < needBed.size(); ++i)
        {
            if (!needBed[i])
                continue;
            auto& p = powers[i];
            for (int k = first; k < end; ++k)
            {
                const int outer = std::max(9, (k + 2) / 4), guard = std::max(2, (k + 16) / 32);
                const int a = std::max(0, k - outer), b = std::max(0, k - guard);
                const int c = std::min(bins, k + guard + 1), last = std::min(bins, k + outer + 1);
                const double sum = (p.integral[size_t(b)] - p.integral[size_t(a)]) +
                                   (p.integral[size_t(last)] - p.integral[size_t(c)]);
                p.bedDb[size_t(k)] = levels.db(float(sum / std::max(1, b - a + last - c)));
            }
        }
        for (int a = 0; a < activeCount; ++a)
        {
            auto& b = bands[size_t(active[size_t(a)])];
            auto& sum = axes[size_t(b.placement)];
            for (int k = first; k < end; ++k)
            {
                const float goal = b.measuring ? target(b, k) : 0.f;
                float& current = b.motion[size_t(k)];
                current += (std::abs(goal) > std::abs(current) ? b.attack : b.release) * (goal - current);
                if (std::abs(current) < .000005f && goal == 0.f)
                    current = 0.f;
                if (std::abs(current) > std::abs(b.peakMotion))
                    b.peakMotion = current;
                sum[size_t(k - first)] += current;
            }
        }
        for (int k = first; k < end; ++k)
        {
            std::array<float, 5> axis{};
            for (size_t i = 0; i < axes.size(); ++i)
                axis[i] = axes[i][size_t(k - first)];
            // Linked stereo, then physical channels, then the orthogonal mid/side
            // projection. Bound compound boost even when 24 regions overlap.
            float lr0 = axis[0] + axis[1], lr1 = axis[0] + axis[2];
            const float maximum = std::max(0.f, std::max(lr0, lr1)) + std::max(0.f, std::max(axis[3], axis[4]));
            if (maximum > 24.f)
            {
                const float scale = 24.f / maximum;
                if (lr0 > 0)
                    lr0 *= scale;
                if (lr1 > 0)
                    lr1 *= scale;
                if (axis[3] > 0)
                    axis[3] *= scale;
                if (axis[4] > 0)
                    axis[4] *= scale;
            }
            Complex l, r;
            unpack(spectrum, k, n, l, r);
            auto dl = (levels.gain(lr0) - 1.f) * l, dr = (levels.gain(lr1) - 1.f) * r;
            if (axis[3] != 0.f || axis[4] != 0.f)
            {
                const auto m = .5f * ((l + dl) + (r + dr)) * (levels.gain(axis[3]) - 1.f);
                const auto s = .5f * ((l + dl) - (r + dr)) * (levels.gain(axis[4]) - 1.f);
                dl += m + s;
                dr += m - s;
            }
            hasDelta |= dl != Complex{} || dr != Complex{};
            const auto ir = Complex(-dr.imag(), dr.real());
            delta[size_t(k)] = dl + ir;
            if (k != 0 && k != n / 2)
                delta[size_t(n - k)] = std::conj(dl - ir);
        }
    }

    void publish() noexcept
    {
        for (int a = 0; a < activeCount; ++a)
        {
            const auto index = size_t(active[size_t(a)]);
            motion[index].store(bands[index].peakMotion, std::memory_order_relaxed);
            level[index].store(levels.db(bands[index].peakPower), std::memory_order_relaxed);
        }
        const int selected = int(frameRequest & 255u) - 1;
        if (selected < 0)
            return;
        const auto& b = bands[size_t(selected)];
        // Single producer. Atomic samples and two sequence reads allow the
        // message thread to discard an interrupted snapshot without blocking DSP.
        generation.fetch_add(1, std::memory_order_acq_rel);
        for (size_t i = 0; i < readBin.size(); ++i)
        {
            const float bin = std::clamp(readBin[i], 0.f, float(bins - 1));
            const int a = int(bin), next = std::min(a + 1, bins - 1);
            float value = 0.f;
            if (b.measuring || b.peakMotion != 0.f)
            {
                value = b.motion[size_t(a)] + (bin - a) * (b.motion[size_t(next)] - b.motion[size_t(a)]);
                // Preserve narrow partials that fall between logarithmic pixel
                // centres. The stored value represents the strongest signed
                // movement in this frequency cell, before the overlap ceiling.
                for (int k = readFirst[i]; k < readEnd[i]; ++k)
                    if (std::abs(b.motion[size_t(k)]) > std::abs(value))
                        value = b.motion[size_t(k)];
            }
            published[i].store(value, std::memory_order_relaxed);
        }
        usedRequest.store(frameRequest, std::memory_order_relaxed);
        generation.fetch_add(1, std::memory_order_release);
    }

    void runQuantum(const SpectralDynamicsConfig& config) noexcept
    {
        const int slot = int(clock & (hop - 1)) / quantum, slots = hop / quantum;
        if (slot == 0)
        {
            beginFrame(config);
            return;
        }
        if (activeCount == 0)
        {
            if (slot == slots - 1)
                publish();
            return;
        }
        // Place the three transforms in distinct windows and divide detector
        // and overlap bookkeeping into short slices. At 192 kHz all of those
        // operations together would overspend a 64-frame device period.
        const int interval = slots / 16;
        if (slot < interval)
        {
            if (splitFft && slot == interval / 2)
                forwardHalf(input, 1);
            return;
        }
        if (slot == interval)
        {
            if (splitFft)
                joinHalves(spectrum);
            if (need[5])
            {
                if (splitFft)
                    forwardHalf(key, 0);
                else
                    transform(key, keySpectrum);
            }
            return;
        }
        if (slot < 2 * interval)
        {
            if (splitFft && need[5] && slot == interval + interval / 2)
                forwardHalf(key, 1);
            return;
        }
        if (slot < 3 * interval)
        {
            if (splitFft && need[5] && slot == 2 * interval)
                joinHalves(keySpectrum);
            const int part = slot - 2 * interval;
            prepareDetectors(part * bins / interval, (part + 1) * bins / interval);
            return;
        }
        const int synthesisStart = slots - interval;
        if (slot < synthesisStart)
        {
            const int slices = synthesisStart - 3 * interval, part = slot - 3 * interval;
            processBins(part * bins / slices, (part + 1) * bins / slices);
            return;
        }
        if (hasDelta)
        {
            // Synthesize each half as soon as its inverse is complete. The two halves
            // contain alternating time samples, so their overlap writes are independent.
            // This leaves twelve sixteenths of the hop for the costliest per-bin work.
            const int phase = slot - synthesisStart;
            const int pieces = splitFft ? interval / 2 : interval;
            const int parity = phase / pieces, part = phase % pieces;
            if (part == 0)
            {
                if (splitFft)
                    inverseHalf(parity);
                else
                    fft->perform(delta.data(), time.data(), true);
            }
            const int span = splitFft ? n / 2 : n;
            const int start = int((frameEnd + hop) & mask);
            for (int i = part * span / pieces; i < (part + 1) * span / pieces; ++i)
            {
                const int sample = splitFft ? 2 * i + parity : i;
                // Four overlapping periodic Hann windows sum to 3/2 in squared amplitude.
                overlap[size_t((start + sample) & mask)] +=
                    time[size_t(parity * span + i)] * (window[size_t(sample)] * (2.f / 3.f));
            }
        }
        if (slot == slots - 1)
            publish();
    }
};

SpectralDynamics::SpectralDynamics() : impl(std::make_unique<Impl>()) {}
SpectralDynamics::~SpectralDynamics() = default;
void SpectralDynamics::prepare(double rate) { impl->prepare(rate); }
void SpectralDynamics::reset() noexcept { impl->reset(); }
int SpectralDynamics::latencyForRate(double rate) noexcept
{
    const int n = 1 << orderFor(rate);
    return n + n / 4;
}
int SpectralDynamics::latency() const noexcept { return impl->delay; }
int SpectralDynamics::fftSize() const noexcept { return impl->n; }
int SpectralDynamics::hopSize() const noexcept { return impl->hop; }

void SpectralDynamics::process(float* left, float* right, int frames, const float* keyLeft, const float* keyRight,
                               const SpectralDynamicsConfig& config, float* dryL, float* dryR, float* keyL,
                               float* keyR) noexcept
{
    auto& s = *impl;
    if (!left || s.n == 0)
        return;
    int consumed = 0;
    while (consumed < frames)
    {
        if ((s.clock & (quantum - 1)) == 0)
            s.runQuantum(config);
        const int count = std::min(frames - consumed, quantum - int(s.clock & (quantum - 1)));
        for (int j = 0; j < count; ++j)
        {
            const int i = consumed + j;
            const auto at = size_t((s.clock + j) & s.mask), prior = size_t((s.clock + j - s.delay) & s.mask);
            const float l = left[i], r = right ? right[i] : l, kl = keyLeft ? keyLeft[i] : 0.f,
                        kr = keyRight ? keyRight[i] : kl;
            const auto dry = s.input[prior], aux = s.key[prior], delta = s.overlap[at];
            s.input[at] = {l, r};
            s.key[at] = {kl, kr};
            s.overlap[at] = {};
            left[i] = config.bypass || delta.real() == 0.f ? dry.real() : dry.real() + delta.real();
            if (right)
                right[i] = config.bypass || delta.imag() == 0.f ? dry.imag() : dry.imag() + delta.imag();
            if (dryL)
                dryL[i] = dry.real();
            if (dryR)
                dryR[i] = dry.imag();
            if (keyL)
                keyL[i] = aux.real();
            if (keyR)
                keyR[i] = aux.imag();
        }
        s.clock += count;
        consumed += count;
    }
}

float SpectralDynamics::bandMotion(int b) const noexcept
{
    return b >= 0 && b < bandCount ? impl->motion[size_t(b)].load(std::memory_order_relaxed) : 0.f;
}
float SpectralDynamics::bandDetectorDb(int b) const noexcept
{
    return b >= 0 && b < bandCount ? impl->level[size_t(b)].load(std::memory_order_relaxed) : floorDb;
}
void SpectralDynamics::requestMotionBand(int band) noexcept
{
    const auto index = std::uint64_t(band >= 0 && band < bandCount ? band + 1 : 0);
    auto previous = impl->request.load(std::memory_order_relaxed);
    if ((previous & 255u) != index)
        impl->request.store(((previous & ~std::uint64_t(255)) + 256u) | index, std::memory_order_release);
}
bool SpectralDynamics::readMotionFrame(SpectralMotionFrame& frame) const noexcept
{
    const auto& s = *impl;
    const auto token = s.request.load(std::memory_order_acquire);
    const int selected = int(token & 255u) - 1;
    if (selected < 0)
        return false;
    const auto before = s.generation.load(std::memory_order_acquire);
    if ((before & 1u) || token != s.usedRequest.load(std::memory_order_acquire))
        return false;
    for (size_t i = 0; i < frame.gainDb.size(); ++i)
        frame.gainDb[i] = s.published[i].load(std::memory_order_relaxed);
    frame.band = selected;
    frame.minHz = 20.f;
    frame.maxHz = s.publishedMax.load(std::memory_order_relaxed);
    frame.sequence = before / 2;
    std::atomic_thread_fence(std::memory_order_acquire);
    return before == s.generation.load(std::memory_order_relaxed) &&
           token == s.usedRequest.load(std::memory_order_acquire) &&
           token == s.request.load(std::memory_order_acquire);
}
} // namespace studio::spectral
