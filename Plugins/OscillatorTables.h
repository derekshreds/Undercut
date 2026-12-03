#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <juce_core/juce_core.h>
namespace studio::oscillators
{
// Immutable harmonic-limited cycles, prepared during processor construction and shared across voices.
struct Wavetables
{
    static constexpr int bits = 11, size = 1 << bits;
    // Adjacent individual harmonics at the treble end avoid losing valid partials an octave early.
    // The power-of-two subset still provides the exact original response for old patches.
    static constexpr int limits[]{1,   2,   3,   4,   5,   6,   7,   8,   9,   10,  11,  12,  13,  14,
                                  15,  16,  20,  24,  28,  32,  40,  48,  56,  64,  80,  96,  112, 128,
                                  160, 192, 224, 256, 320, 384, 448, 512, 640, 768, 896, 1023};
    static constexpr int bands = sizeof(limits) / sizeof(limits[0]);
    std::array<unsigned char, size / 2> bandForCount{};
    using Cycle = std::array<float, size + 1>;
    std::array<std::array<Cycle, bands>, 3> table{};
    Cycle sine{};
    Wavetables()
    {
        constexpr auto pi = juce::MathConstants<double>::pi;
        for (int i = 0; i < size; ++i)
            sine[(size_t)i] = (float)std::sin(2. * pi * i / size);
        sine[size] = sine[0];
        for (int band = 0; band < bands; ++band)
        {
            const int top = limits[band], first = band == 0 ? 1 : limits[band - 1] + 1;
            for (int k = top; k < (band + 1 < bands ? limits[band + 1] : size / 2); ++k)
                bandForCount[(size_t)k] = (unsigned char)band;
            if (band > 0)
                for (auto &shape : table)
                    shape[(size_t)band] = shape[(size_t)band - 1];
            for (int harmonic = first; harmonic <= top; ++harmonic)
            {
                const auto saw = (float)(-2. / (pi * harmonic));
                const auto pulse = harmonic % 2 ? (float)(4. / (pi * harmonic)) : 0.f;
                const auto tri =
                    harmonic % 2 ? (float)((harmonic % 4 == 1 ? 8. : -8.) / (pi * pi * harmonic * harmonic)) : 0.f;
                for (int i = 0; i < size; ++i)
                {
                    const float partial = sine[(size_t)((i * harmonic) & (size - 1))];
                    table[0][(size_t)band][(size_t)i] += saw * partial;
                    table[1][(size_t)band][(size_t)i] += pulse * partial;
                    table[2][(size_t)band][(size_t)i] += tri * partial;
                }
            }
            for (auto &shape : table)
                shape[(size_t)band][size] = shape[(size_t)band][0];
        }
    }
    struct Band
    {
        const float *bright;
        const float *dark;
        float blend;
    };
    Band extendedBand(int shape, double limit) const noexcept
    {
        const int index = bandForCount[(size_t)juce::jlimit(0, size / 2 - 1, (int)limit)];
        const auto &bank = table[(size_t)shape];
        const int current = limits[index];
        const int width = index + 1 < bands ? limits[index + 1] - current : current - limits[index - 1];
        return {bank[(size_t)index].data(), bank[(size_t)std::max(0, index - 1)].data(),
                (float)juce::jlimit(0., 1., (limit - current) / width)};
    }
    static const Wavetables &get()
    {
        static const Wavetables waves;
        return waves;
    }
};
} // namespace studio::oscillators
