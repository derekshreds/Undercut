#pragma once

#include <juce_core/juce_core.h>

namespace studio::lyria
{
enum class GenerationProvider { lyria, stableAudio, localAudio };

juce::String recalledKey(GenerationProvider provider = GenerationProvider::lyria);
juce::Result rememberKey(const juce::String& key, GenerationProvider provider = GenerationProvider::lyria);
juce::Result forgetKey(GenerationProvider provider = GenerationProvider::lyria);
}
