#pragma once

#include <juce_core/juce_core.h>
#include <algorithm>
#include <array>
#include <cmath>

namespace studio::metering
{
namespace detail
{
constexpr int phases = 8;
template <int taps> struct Interpolator
{
    std::array<std::array<float, taps>, phases> phase{};
    Interpolator()
    {
        // Windowed cardinal sinc reconstruction. Each fractional phase has
        // unity DC gain. Phase zero is the unaltered PCM sample.
        constexpr int radius = taps / 2;
        for (int p = 0; p < phases; ++p)
        {
            double sum = 0;
            for (int i = 0; i < taps; ++i)
            {
                const double x = i - (radius - 1) - double(p) / phases;
                const double window = .42 + .5 * std::cos(juce::MathConstants<double>::pi * x / radius) +
                                      .08 * std::cos(juce::MathConstants<double>::twoPi * x / radius);
                const double h = p == 0 ? double(i == radius - 1)
                                        : window * std::sin(juce::MathConstants<double>::pi * x) /
                                              (juce::MathConstants<double>::pi * x);
                phase[size_t(p)][size_t(i)] = float(h);
                sum += h;
            }
            for (auto &h : phase[size_t(p)])
                h /= float(sum);
        }
    }
};

template <int taps> struct History
{
    std::array<float, taps * 2> data{};
    // Mirroring permits a contiguous FIR window even when the writer wraps.
    const float *push(float value, int pos)
    {
        data[size_t(pos)] = data[size_t(pos + taps)] = value;
        return data.data() + pos + 1;
    }
};

} // namespace detail
//
// Floating-point 8x, 48-tap windowed-sinc reconstruction per channel. The
// peak is a linear amplitude and may exceed 1.0. Call flush() at end of file
// to measure interpolated peaks adjacent to the final sample. No allocation
// or locking occurs while pushing audio.
//
class TruePeak8x final
{
  public:
    static constexpr int taps = 48;
    void reset() noexcept
    {
        history = {};
        held = {};
        pos = 0;
        lastChannels = 2;
    }

    std::array<float, 2> pushFrame(const std::array<float, 2> &frame, int channels) noexcept
    {
        std::array<float, 2> values{};
        lastChannels = std::clamp(channels, 1, 2);
        for (int ch = 0; ch < lastChannels; ++ch)
        {
            const auto *x = history[size_t(ch)].push(frame[size_t(ch)], pos);
            float estimate = std::abs(frame[size_t(ch)]);
            for (int p = 1; p < detail::phases; ++p)
            {
                const auto &coeff = filter.phase[size_t(p)];
                float y = 0;
                for (int i = 0; i < taps; ++i)
                    y += coeff[size_t(i)] * x[i];
                estimate = std::max(estimate, std::abs(y));
            }
            values[size_t(ch)] = estimate;
            held[size_t(ch)] = std::max(held[size_t(ch)], estimate);
        }
        if (++pos == taps)
            pos = 0;
        return values;
    }

    void push(const float *left, const float *right, int frames) noexcept
    {
        if (!left)
            return;
        for (int i = 0; i < frames; ++i)
            pushFrame({left[i], right ? right[i] : 0.f}, right ? 2 : 1);
    }

    void flush() noexcept
    {
        for (int i = 0; i < taps; ++i)
            pushFrame({0.f, 0.f}, lastChannels);
    }

    std::array<float, 2> maximum() const noexcept { return held; }

  private:
    detail::Interpolator<taps> filter;
    std::array<detail::History<taps>, 2> history;
    std::array<float, 2> held{};
    int pos = 0, lastChannels = 2;
};
} // namespace studio::metering
