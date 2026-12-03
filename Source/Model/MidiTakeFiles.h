#pragma once
#include "Session.h"

namespace studio
{
// Each option represents one original SMF track and retains its file index.
juce::Result collectMidiTakeFile(const Session &, const juce::File &source, double clipBeat,
                                 std::vector<MidiTake> &performances);
juce::Result exportMidiTake(const Session &, int track, int clip, const juce::String &takeId,
                            const juce::File &destination);
} // namespace studio
