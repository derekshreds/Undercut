#pragma once
#include "Session.h"

// Shared canonical manifest encodings for freeze provenance; never embed a freeze in its own input.
namespace studio::freeze::detail
{
juce::var clips(const Track &);
juce::var device(const PluginSlot &, const Track &);
juce::var curve(const std::vector<Point> &);
} // namespace studio::freeze::detail
