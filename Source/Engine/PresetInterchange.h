#pragma once

#include <juce_audio_processors/juce_audio_processors.h>

namespace studio::presets
{
// Inspect the file size before reading it. State access runs on the message thread, outside processBlock.
inline constexpr std::size_t maxPresetBytes = 64u * 1024u * 1024u;
juce::Result capture(juce::AudioProcessor &, const juce::String &builtinId, juce::MemoryBlock &vstpreset);
juce::Result apply(juce::AudioProcessor &, const juce::String &builtinId, const juce::MemoryBlock &vstpreset);
} // namespace studio::presets
