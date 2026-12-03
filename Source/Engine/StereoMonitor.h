#pragma once

#include "MonitorBands.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>

namespace juce
{
class AudioDeviceManager;
class AudioIODeviceCallback;
} // namespace juce

namespace studio
{
enum class MonitorMode
{
    stereo,
    mono,
    mid = mono,
    side,
    left,
    right,
    swap
};

struct StereoFieldReading
{
    bool valid = false;
    float correlation = 0, sideFraction = 0;
    float midDb = -120, sideDb = -120, leftDb = -120, rightDb = -120;
    bool correlationValid = false;
};

// A studio device manager routes preview players through the same speaker path as the
// main transport. Independent device managers retain JUCE's normal callback lifecycle.
void attachMonitorSource(juce::AudioDeviceManager&, juce::AudioIODeviceCallback*);
void detachMonitorSource(juce::AudioDeviceManager&, juce::AudioIODeviceCallback*);

class StereoMonitor
{
  public:
    static constexpr float dimDb = -18.f;
    void setMode(MonitorMode value) noexcept { selected.store(value, std::memory_order_relaxed); }
    MonitorMode mode() const noexcept { return selected.load(std::memory_order_relaxed); }
    void setDim(bool value) noexcept { dim.store(value, std::memory_order_relaxed); }
    bool isDim() const noexcept { return dim.load(std::memory_order_relaxed); }
    void setBand(MonitorBand value) noexcept { bands.set(value); }
    MonitorBand band() const noexcept { return bands.get(); }

    void prepare(double sampleRate, bool monoOutput = false) noexcept
    {
        const auto sr = std::isfinite(sampleRate) && sampleRate > 0 ? sampleRate : 48000.;
        bands.prepare(sr);
        rampLength = std::max(1, int(std::lround(.01 * sr)));
        bucketSize = std::max(1, int(std::lround(.02 * sr)));
        current = target = matrix(mode(), isDim(), monoOutput);
        remaining = 0;
        clearField();
    }

    void clearField() noexcept
    {
        buckets = {};
        accumulating = {};
        bucketPosition = bucketIndex = filled = 0;
        publish({});
    }

    // The field measures the undimmed stereo programme arriving at the speaker matrix.
    // M=(L+R)/2 and S=(L-R)/2. Stereo Side is (S,-S); a single speaker receives S.
    void process(float* left, float* right, int frames, bool monoOutput = false) noexcept
    {
        if (!left || !right || frames <= 0)
            return;
        measure(left, right, frames);
        bands.process(left, right, frames);
        const auto desired = matrix(mode(), isDim(), monoOutput);
        if (target != desired)
        {
            target = desired;
            remaining = rampLength;
            for (size_t i = 0; i < step.size(); ++i)
                step[i] = (target[i] - current[i]) / rampLength;
        }
        const int moving = std::min(remaining, frames);
        for (int n = 0; n < moving; ++n)
        {
            if (--remaining == 0)
                current = target;
            else
                for (size_t i = 0; i < step.size(); ++i)
                    current[i] += step[i];
            apply(current, left[n], right[n]);
        }
        if (current == identity)
            return; // Includes IEEE signed zero on the default path.
        for (int n = moving; n < frames; ++n)
            apply(current, left[n], right[n]);
    }

    StereoFieldReading field() const noexcept
    {
        for (int attempt = 0; attempt < 3; ++attempt)
        {
            const auto before = sequence.load(std::memory_order_acquire);
            if (before & 1u)
                continue;
            const auto bits = flags.load(std::memory_order_relaxed);
            StereoFieldReading result{(bits & 1u) != 0,
                                      values[0].load(std::memory_order_relaxed),
                                      values[1].load(std::memory_order_relaxed),
                                      values[2].load(std::memory_order_relaxed),
                                      values[3].load(std::memory_order_relaxed),
                                      values[4].load(std::memory_order_relaxed),
                                      values[5].load(std::memory_order_relaxed),
                                      (bits & 2u) != 0};
            std::atomic_thread_fence(std::memory_order_acquire);
            if (sequence.load(std::memory_order_relaxed) == before)
                return result;
        }
        return {};
    }

    StereoMonitor() noexcept { publish({}); }

  private:
    using Matrix = std::array<float, 4>;
    static constexpr Matrix identity{1, 0, 0, 1};
    static Matrix matrix(MonitorMode which, bool quieter, bool monoOutput) noexcept
    {
        Matrix m = identity;
        switch (which)
        {
        case MonitorMode::mono:
            m = {.5f, .5f, .5f, .5f};
            break;
        case MonitorMode::side:
            m = {.5f, -.5f, monoOutput ? .5f : -.5f, monoOutput ? -.5f : .5f};
            break;
        case MonitorMode::left:
            m = {1, 0, 1, 0};
            break;
        case MonitorMode::right:
            m = {0, 1, 0, 1};
            break;
        case MonitorMode::swap:
            m = {0, 1, 1, 0};
            break;
        case MonitorMode::stereo:
            break;
        }
        if (quieter)
            for (auto& v : m)
                v *= .12589254117941673f; // -18 dB
        return m;
    }
    static void apply(const Matrix& m, float& l, float& r) noexcept
    {
        const float a = l, b = r;
        l = m[0] * a + m[1] * b;
        r = m[2] * a + m[3] * b;
    }
    struct Energy
    {
        double left = 0, right = 0, product = 0;
    };
    void measure(const float* l, const float* r, int n) noexcept
    {
        while (n > 0)
        {
            const int count = std::min(n, bucketSize - bucketPosition);
            Energy sums;
            for (int i = 0; i < count; ++i)
            {
                const double a = l[i], b = r[i];
                sums.left += a * a;
                sums.right += b * b;
                sums.product += a * b;
            }
            if (std::isfinite(sums.left) && std::isfinite(sums.right) && std::isfinite(sums.product))
            {
                accumulating.left += sums.left;
                accumulating.right += sums.right;
                accumulating.product += sums.product;
            }
            bucketPosition += count;
            if (bucketPosition == bucketSize)
            {
                buckets[size_t(bucketIndex)] = accumulating;
                bucketIndex = (bucketIndex + 1) % int(buckets.size());
                filled = std::min(filled + 1, int(buckets.size()));
                bucketPosition = 0;
                accumulating = {};
                publishWindow();
            }
            l += count;
            r += count;
            n -= count;
        }
    }
    void publishWindow() noexcept
    {
        Energy total;
        for (const auto& e : buckets)
        {
            total.left += e.left;
            total.right += e.right;
            total.product += e.product;
        }
        const auto scale = 1. / (double(filled) * bucketSize);
        const double ll = total.left * scale, rr = total.right * scale, lr = total.product * scale;
        const double mid = std::max(0., .25 * (ll + rr + 2. * lr));
        const double side = std::max(0., .25 * (ll + rr - 2. * lr));
        constexpr double floorPower = 1.e-12;
        auto dB = [](double p) { return float(10. * std::log10(std::max(1.e-12, p))); };
        StereoFieldReading meter;
        meter.valid = ll + rr > floorPower;
        meter.correlationValid = ll > floorPower && rr > floorPower;
        if (meter.correlationValid)
            meter.correlation = float(std::clamp(lr / std::sqrt(ll * rr), -1., 1.));
        if (meter.valid)
            meter.sideFraction = float(std::clamp(side / (mid + side), 0., 1.));
        meter.midDb = dB(mid);
        meter.sideDb = dB(side);
        meter.leftDb = dB(ll);
        meter.rightDb = dB(rr);
        publish(meter);
    }
    void publish(const StereoFieldReading& r) noexcept
    {
        sequence.fetch_add(1, std::memory_order_acq_rel);
        flags.store(unsigned(r.valid) | (unsigned(r.correlationValid) << 1u), std::memory_order_relaxed);
        const std::array<float, 6> src{r.correlation, r.sideFraction, r.midDb, r.sideDb, r.leftDb, r.rightDb};
        for (size_t i = 0; i < src.size(); ++i)
            values[i].store(src[i], std::memory_order_relaxed);
        sequence.fetch_add(1, std::memory_order_release);
    }
    Matrix current = identity, target = identity, step{};
    MonitorBands bands;
    std::array<Energy, 10> buckets{};
    Energy accumulating;
    int remaining = 0, rampLength = 480, bucketSize = 960, bucketIndex = 0, bucketPosition = 0, filled = 0;
    std::atomic<MonitorMode> selected{MonitorMode::stereo};
    std::atomic<bool> dim{false};
    std::array<std::atomic<float>, 6> values{};
    std::atomic<unsigned> flags{0}, sequence{0};
};
} // namespace studio
