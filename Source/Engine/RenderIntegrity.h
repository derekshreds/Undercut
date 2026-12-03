#pragma once

#include <juce_audio_basics/juce_audio_basics.h>
#include <algorithm>
#include <cmath>

namespace studio::renderIntegrity
{
inline bool hasFiniteSamples(const juce::AudioBuffer<float>& audio, int first, int count) noexcept
{
    for (int channel = 0; channel < audio.getNumChannels(); ++channel)
    {
        const auto* samples = audio.getReadPointer(channel, first);
        if (std::any_of(samples, samples + count, [](float sample) { return !std::isfinite(sample); }))
            return false;
    }
    return true;
}
}
