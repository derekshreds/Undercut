#pragma once

#include <juce_audio_processors/juce_audio_processors.h>

namespace studio::devices
{
std::unique_ptr<juce::AudioProcessor> makeAlloySaturator();
}
