#pragma once

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>

namespace studio
{
enum class MonitorBand { full, sub, bassBody, smallSpeaker };

struct MonitorBandLimits { double low, high; };

inline constexpr std::array<MonitorBandLimits, 4> monitorBandLimits{{
    {0., 0.}, {35., 120.}, {120., 900.}, {180., 6500.}
}};

// Hardware listening filter. Keep transport audio, the monitoring meter's
// programme feed and all export paths outside this processing.
class MonitorBands final
{
public:
    void set(MonitorBand value) noexcept { wanted.store(std::clamp(int(value), 0, 3), std::memory_order_relaxed); }
    MonitorBand get() const noexcept { return MonitorBand(wanted.load(std::memory_order_relaxed)); }

    void prepare(double rate) noexcept
    {
        for (size_t i = 1; i < monitorBandLimits.size(); ++i)
        {
            auto &filter = filters[i - 1];
            filter = {};
            filter.lower = biquad(monitorBandLimits[i].low, rate, true);
            filter.upper = biquad(monitorBandLimits[i].high, rate, false);
        }
        fadeFrames = std::max(1, int(std::lround(.025 * rate)));
        target = wanted.load(std::memory_order_relaxed);
        weights = oneHot(target);
        leftToFade = 0;
    }

    void process(float *left, float *right, int frames) noexcept
    {
        const auto next = wanted.load(std::memory_order_relaxed);
        if (next != target)
        {
            target = next;
            const auto desired = oneHot(target);
            if (target != 0 && weights[size_t(target)] == 0.)
                filters[size_t(target - 1)].clear();
            for (size_t i = 0; i < steps.size(); ++i)
                steps[i] = (desired[i] - weights[i]) / fadeFrames;
            leftToFade = fadeFrames;
        }
        int n = 0;
        for (const int end = std::min(leftToFade, frames); n < end; ++n)
        {
            if (--leftToFade == 0) weights = oneHot(target);
            else
                for (size_t i = 0; i < steps.size(); ++i) weights[i] += steps[i];
            const auto l = left[n], r = right[n];
            double nextLeft = weights[0] * l, nextRight = weights[0] * r;
            for (size_t i = 1; i < weights.size(); ++i)
            {
                if (weights[i] <= 0.) continue;
                auto &filter = filters[i - 1];
                nextLeft += weights[i] * filter.process(l, 0);
                nextRight += weights[i] * filter.process(r, 1);
            }
            left[n] = float(nextLeft);
            right[n] = float(nextRight);
        }
        if (target == 0) return;
        auto &filter = filters[size_t(target - 1)];
        for (; n < frames; ++n)
        {
            left[n] = float(filter.process(left[n], 0));
            right[n] = float(filter.process(right[n], 1));
        }
    }

private:
    struct Delay { double first = 0., second = 0.; };
    struct Biquad
    {
        double b0 = 0., b1 = 0., b2 = 0., a1 = 0., a2 = 0.;
        double process(double x, Delay &state) const noexcept
        {
            const auto y = x * b0 + state.first;
            state.first = x * b1 - y * a1 + state.second;
            state.second = x * b2 - y * a2;
            return y;
        }
    };
    // Second-order Butterworth sections, bilinear biquad formulation.
    // https://www.w3.org/TR/audio-eq-cookbook/
    static Biquad biquad(double cutoff, double rate, bool highPass) noexcept
    {
        const auto x = 6.2831853071795864769 * std::min(cutoff / rate, .45);
        const auto c = std::cos(x), alpha = std::sin(x) * .7071067811865475244;
        const auto norm = 1. / (1. + alpha);
        const auto b = .5 * (highPass ? 1. + c : 1. - c) * norm;
        return {b, (highPass ? -2. : 2.) * b, b, -2. * c * norm, (1. - alpha) * norm};
    }
    struct Band
    {
        Biquad lower, upper;
        std::array<Delay, 2> highState{}, lowState{};
        void clear() noexcept { highState = {}; lowState = {}; }
        double process(float x, size_t channel) noexcept
        {
            // Leave unambiguous hardware headroom for the filter's phase response.
            return .3981071705534972 * upper.process(lower.process(x, highState[channel]), lowState[channel]); // -8 dB
        }
    };
    using Blend = std::array<double, 4>;
    static Blend oneHot(int band) noexcept
    {
        Blend mix{};
        mix[size_t(band)] = 1.;
        return mix;
    }
    std::atomic<int> wanted{0};
    std::array<Band, 3> filters;
    Blend weights = {1., 0., 0., 0.}, steps{};
    int target = 0, fadeFrames = 1200, leftToFade = 0;
};
} // namespace studio
