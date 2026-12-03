#pragma once

#include <array>
#include <cmath>
#include <cstdint>
#include <juce_audio_basics/juce_audio_basics.h>

namespace studio::vectorDrift
{
inline constexpr float maximumCents = 20.f;

inline uint32_t advanceStep(uint32_t step, double ratio) noexcept
{
    // Even at maximum drift, Vector's 0.48 sample-rate harmonic budget stays below Nyquist.
    return ratio == 1. ? step : uint32_t(step * ratio + .5);
}

class Voice
{
  public:
    void start(uint32_t seed, double rate, float cents) noexcept
    {
        random = seed ? seed : 1;
        length = int(rate * (.6 + .22 * knot()));
        inverseLength = 1. / length;
        position = int((.5 + .499 * knot()) * length);
        incoming = knot();
        outgoing = knot();
        depth.reset(rate, .018);
        depth.setCurrentAndTargetValue(cents);
    }

    const std::array<double, 16>* prepare(float cents, int frames, bool audible,
                                         std::array<double, 16>& ratios) noexcept
    {
        depth.setTargetValue(cents);
        if (!audible || (cents == 0.f && !depth.isSmoothing()))
        {
            depth.skip(frames);
            advance(frames);
            return nullptr;
        }
        for (int i = 0; i < frames; ++i)
        {
            const double t = position * inverseLength;
            const double trajectory = incoming + (outgoing - incoming) * t * t * (3. - 2. * t);
            const double octave = depth.getNextValue() * trajectory / 1200.;
            ratios[size_t(i)] = std::exp2(octave);
            advance(1);
        }
        return &ratios;
    }

  private:
    double knot() noexcept
    {
        random ^= random << 13;
        random ^= random >> 17;
        random ^= random << 5;
        return double(random >> 8) * (2. / 16777215.) - 1.;
    }
    void advance(int frames) noexcept
    {
        position += frames;
        if (position >= length)
        {
            // Preparation clamps to at least 1 kHz, so a render span crosses at most one knot.
            position -= length;
            incoming = outgoing;
            outgoing = knot();
        }
    }

    juce::SmoothedValue<float> depth;
    uint32_t random = 1;
    int length = 1, position = 0;
    double inverseLength = 1., incoming = 0., outgoing = 0.;
};
} // namespace studio::vectorDrift
