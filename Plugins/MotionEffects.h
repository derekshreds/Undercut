#pragma once

#include "Builtins.h"

namespace studio::devices
{
enum class MotionEffectKind { chorus, flanger, crusher };
std::unique_ptr<juce::AudioProcessor> makeMotionEffect(MotionEffectKind);
}
