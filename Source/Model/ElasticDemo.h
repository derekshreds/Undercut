#pragma once
#include "Session.h"

namespace studio
{
// The original score and its collected audio/MIDI are already in the project directory.
juce::Result makeElasticEdit(Session &, const Track &originalNotation);
} // namespace studio
