#pragma once
#include "Session.h"

namespace studio::midiComp
{
juce::Result create(Clip &, juce::String originalName = "Original");
// take.start comes in relative to the visible clip head. Stored take starts are in material beats.
juce::Result addTake(Clip &, MidiTake take, juce::String *addedId = nullptr);
juce::Result selectRange(Clip &, const juce::String &takeId, double localStart, double localEnd);
juce::Result selectWhole(Clip &, const juce::String &takeId);
juce::Result moveBoundary(Clip &, double oldLocalBeat, double newLocalBeat);
// Includes uncovered intervals with an empty take ID. The returned boundaries are clip-local.
std::vector<MidiCompRange> visibleRanges(const Clip &);
bool sameVisiblePerformance(const Clip &, const Clip &);
juce::Result rebuild(Clip &);
juce::Result commitEdits(Clip &, juce::String name = "Edited comp");
// Keeps complete material and the clip ID. A new split sibling or duplicate receives an ID from its caller.
juce::Result slice(const Clip &, double localStart, double localEnd, Clip &result);
juce::Result slicePerformance(const Clip &, const std::vector<juce::Range<double>> &, std::vector<Clip> &,
                              size_t maxOutputEvents = 1048576);
juce::Result join(const std::vector<Clip>& consecutive, Clip&);
juce::Result validate(const Clip &);
juce::var encode(const Clip &);
juce::Result decode(const juce::var &, Clip &);
} // namespace studio::midiComp
