#pragma once

#include "ReferenceAudition.h"

namespace studio::reference
{
struct ToneMatch
{
    static constexpr size_t bandCount = 9;
    static constexpr double minimumSeconds = 1.;
    static constexpr float widthQ = .72f;
    struct Band
    {
        float frequencyHz = 0, gainDb = 0;
    };
    std::array<Band, bandCount> bands{};
    int measuredBands = 0;
    float beforeDb = 0, estimatedAfterDb = 0, outputTrimDb = 0;
    bool hasCorrection() const noexcept;
};

// Fit stereo-linked broad bands from the same selected span in A and B.
// The estimate compares relative octave power, independent of either file's level.
juce::Result measureToneMatch(const Pair &, Section, ToneMatch &, const Cancel &cancel = {},
                              const Progress &progress = {});
juce::Result captureToneMatchPreset(const ToneMatch &, juce::MemoryBlock &);
juce::Result saveToneMatchPreset(const juce::File &, const ToneMatch &);
} // namespace studio::reference
