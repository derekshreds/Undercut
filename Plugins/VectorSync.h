#pragma once

#include "VectorDrift.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <complex>
#include <cstdint>
#include <vector>
#include <juce_dsp/juce_dsp.h>

namespace studio::vectorSync
{
// One master cycle of a saw reset to phase zero at the master wrap. The DC
// term is omitted. Every table includes only the explicitly retained partials.
class TableBank
{
  public:
    static constexpr int pitchRange = 36;
    struct Pitch { int low, high; float blend; };
    struct Band { int dark, bright; float blend; };

    static const TableBank& get()
    {
        static const TableBank table;
        return table;
    }
    static Pitch pitch(float semitones) noexcept
    {
        const auto position = std::clamp(semitones * stepsPerSemitone, 0.f, float(pitchCount - 1));
        const int low = std::min(int(position), pitchCount - 2);
        return {low, low + 1, position - float(low)};
    }
    Band band(double cycles) const noexcept
    {
        const auto allowed = .46 / cycles;
        const int count = int(std::clamp(allowed, 0., double(limits.back())));
        const int high = bandForCount[size_t(count)];
        const int low = std::max(0, high - 1);
        const int next = std::min(high + 1, int(limits.size()) - 1);
        const int span = next == high ? limits[size_t(high)] - limits[size_t(low)]
                                      : limits[size_t(next)] - limits[size_t(high)];
        return {low, high, float(std::clamp((allowed - limits[size_t(high)]) / span, 0., 1.))};
    }
    float sample(Pitch p, Band b, std::uint32_t phase) const noexcept
    {
        constexpr unsigned shift = 32 - tableBits;
        constexpr std::uint32_t mask = (1u << shift) - 1;
        const unsigned i = phase >> shift;
        const float fraction = float(phase & mask) * (1.f / float(1u << shift));
        auto read = [&](int pitchIndex, int bandIndex)
        {
            const auto& wavetable = tables[size_t(pitchIndex) * limits.size() + size_t(bandIndex)];
            return wavetable[i] + fraction * (wavetable[i + 1] - wavetable[i]);
        };
        auto bandSample = [&](int pitchIndex)
        {
            const auto dark = read(pitchIndex, b.dark);
            return dark + b.blend * (read(pitchIndex, b.bright) - dark);
        };
        const auto low = bandSample(p.low);
        return p.blend == 0.f ? low : low + p.blend * (bandSample(p.high) - low);
    }

  private:
    static constexpr int tableBits = 11, tableSize = 1 << tableBits;
    static constexpr int stepsPerSemitone = 2, pitchCount = pitchRange * stepsPerSemitone + 1;
    static constexpr std::array<int, 29> limits{
        0, 1, 2, 3, 4, 5, 6, 7, 8, 10, 12, 14, 16, 20, 24, 28, 32, 40, 48, 64, 80, 96, 112,
        128, 160, 192, 256, 384, 511};
    using Cycle = std::array<float, tableSize + 1>;
    std::vector<Cycle> tables;
    std::array<unsigned char, size_t(limits.back() + 1)> bandForCount{};

    TableBank() : tables(size_t(pitchCount) * limits.size())
    {
        juce::dsp::FFT inverse(tableBits);
        std::array<std::complex<float>, tableSize> input{}, output;
        constexpr auto tau = juce::MathConstants<double>::twoPi;
        for (size_t b = 0; b < limits.size(); ++b)
        {
            const int next = b + 1 < limits.size() ? limits[b + 1] : limits.back() + 1;
            for (int k = limits[b]; k < next; ++k)
                bandForCount[size_t(k)] = static_cast<unsigned char>(b);
        }
        for (int p = 0; p < pitchCount; ++p)
        {
            input.fill({});
            const auto ratio = std::exp2(double(p) / (12. * stepsPerSemitone));
            const int interiorWraps = int(std::ceil(ratio)) - 1;
            for (size_t b = 1; b < limits.size(); ++b)
            {
                for (int k = limits[b - 1] + 1; k <= limits[b]; ++k)
                {
                    // Its derivative is a constant ramp slope plus steps at the
                    // slave wraps and the master reset. Only the steps contribute
                    // at nonzero harmonics. Divide their coefficient by i*2*pi*k.
                    double real = -2. * (ratio - interiorWraps), imag = 0.;
                    for (int wrap = 1; wrap <= interiorWraps; ++wrap)
                    {
                        const auto phase = tau * k * wrap / ratio;
                        real -= 2. * std::cos(phase);
                        imag += 2. * std::sin(phase);
                    }
                    const auto scale = double(tableSize) / (tau * k);
                    input[size_t(k)] = {float(imag * scale), float(-real * scale)};
                    input[size_t(tableSize - k)] = std::conj(input[size_t(k)]);
                }
                inverse.perform(input.data(), output.data(), true);
                auto& cycle = tables[size_t(p) * limits.size() + b];
                for (size_t i = 0; i < output.size(); ++i) cycle[i] = output[i].real();
                cycle.back() = cycle.front();
            }
        }
    }
};

struct Lane
{
    std::uint32_t phase = 0, step = 0;
    TableBank::Band harmonics{};
    void tune(const TableBank& table, double frequency, double rate) noexcept
    {
        const auto cycles = frequency / rate;
        step = cycles > 0. && cycles < .46 ? std::uint32_t(std::llround(4294967296. * cycles)) : 0;
        if (step) harmonics = table.band(cycles);
    }
    float next(const TableBank& table, TableBank::Pitch pitch, double drift) noexcept
    {
        const auto position = phase;
        phase += vectorDrift::advanceStep(step, drift);
        return table.sample(pitch, harmonics, position);
    }
};
}
