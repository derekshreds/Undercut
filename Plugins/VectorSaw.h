#pragma once

#include "OscillatorTables.h"
#include <cstdint>

namespace studio::vectorSaw
{
// Limit sideband expansion when the two saw edges move across the cycle.
inline constexpr double edgeMotionHz = 16.;
inline constexpr float maxDegrees = 180.f;
inline constexpr double degreesPerCycle = 720.; // Each copy moves by half the spacing.

struct Split
{
    std::uint32_t offset = 0;
    float correction = 0.f;
    float mix = 0.f;
};

inline float sineAt(const oscillators::Wavetables& waves, std::uint32_t position) noexcept
{
    constexpr unsigned shift = 32 - oscillators::Wavetables::bits;
    constexpr auto mask = (1u << shift) - 1u;
    const auto index = position >> shift;
    const auto fraction = float(position & mask) * (1.f / float(1u << shift));
    return waves.sine[index] + fraction * (waves.sine[index + 1] - waves.sine[index]);
}

inline Split prepare(const oscillators::Wavetables& waves, float degrees) noexcept
{
    if (degrees == 0.f) return {};
    const auto offset = std::uint32_t(double(degrees) * (4294967296. / degreesPerCycle));
    // The symmetric pair scales each harmonic by cos(h * angle). Restore only the first.
    constexpr float firstHarmonic = -2.f / juce::MathConstants<float>::pi;
    const auto correction = firstHarmonic * (1.f - sineAt(waves, offset + 0x40000000u));
    // The moving pair uses a tighter harmonic cap. Blend it in at the detent to avoid a band jump.
    return {offset, correction, std::min(1.f, degrees / 3.f)};
}

template <typename Read>
float apply(const oscillators::Wavetables& waves, std::uint32_t position, const Split& split,
            const oscillators::Wavetables::Band& originalBand, const oscillators::Wavetables::Band& movingBand,
            Read read) noexcept
{
    if (split.mix == 0.f) return read(position, originalBand);
    const auto splitSaw = .5f * (read(position + split.offset, movingBand) + read(position - split.offset, movingBand))
        + split.correction * sineAt(waves, position);
    if (split.mix == 1.f) return splitSaw;
    const auto dry = read(position, originalBand);
    return dry + split.mix * (splitSaw - dry);
}
} // namespace studio::vectorSaw
