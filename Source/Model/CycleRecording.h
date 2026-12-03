#pragma once
#include "Session.h"

namespace studio
{
struct AudioCapture;
// The active manifest is untouched. The returned index selects the updated take folder.
juce::Result placeCycleRecording(Session &, int track, const juce::File &raw, const AudioCapture &,
                                 int &clipIndex, bool checkpoint = true);
} // namespace studio
