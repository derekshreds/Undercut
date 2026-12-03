#pragma once
#include <juce_audio_formats/juce_audio_formats.h>
namespace studio::counterweight
{
// Original kit and sound-design prints, all generated locally at project creation.
juce::Result printKit(const juce::File& folder);
juce::Result printSawReturn(const juce::File& folder, const juce::String& patchState);
}
