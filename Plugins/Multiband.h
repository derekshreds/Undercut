#pragma once

#include <juce_audio_processors/juce_audio_processors.h>
#include <array>
#include <memory>

namespace studio
{
struct MultibandMeters
{
    std::array<float, 3> crossoversHz{};
    std::array<float, 4> reductionDb{}, outputDb{};
};

std::unique_ptr<juce::AudioProcessor> createMultiband();
bool readMultibandMeters(const juce::AudioProcessor &, MultibandMeters &) noexcept;
} // namespace studio
