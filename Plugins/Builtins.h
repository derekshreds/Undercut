#pragma once

#include <juce_audio_processors/juce_audio_processors.h>
#include <memory>

namespace studio
{
std::unique_ptr<juce::AudioProcessor> createBuiltin (const juce::String& id);
juce::String builtinName (const juce::String& id);
}
