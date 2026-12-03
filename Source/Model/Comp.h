#pragma once
#include "Session.h"

namespace studio
{
class ConductorMap;
}
namespace studio::comp
{
struct VisibleRange
{
    juce::String takeId;
    double startBeat = 0, endBeat = 0;
};

const AudioTake *activeTake(const Clip &, double localBeat, double bpm);
std::vector<VisibleRange> visibleRanges(const Clip &, double bpm);
juce::Result addTake(Clip &, const juce::String &name, const juce::String &relativeFile,
                     double localStartBeat, double sourceOffsetSeconds, double durationSeconds, double bpm,
                     juce::String *addedId = nullptr);
juce::Result selectRange(Clip &, const juce::String &takeId, double localStartBeat, double localEndBeat,
                         double bpm);
juce::Result selectWhole(Clip &, const juce::String &takeId, double bpm);
juce::Result moveBoundary(Clip &, double oldLocalBeat, double newLocalBeat, double bpm);
const AudioTake *activeTake(const Clip &, double localBeat, const ConductorMap &map);
std::vector<VisibleRange> visibleRanges(const Clip &, const ConductorMap &map);
juce::Result addTake(Clip &, const juce::String &name, const juce::String &relativeFile,
                     double localStartBeat, double sourceOffsetSeconds, double durationSeconds,
                     const ConductorMap &map, juce::String *addedId = nullptr);
juce::Result selectRange(Clip &, const juce::String &takeId, double localStartBeat, double localEndBeat,
                         const ConductorMap &map);
juce::Result selectWhole(Clip &, const juce::String &takeId, const ConductorMap &map);
juce::Result moveBoundary(Clip &, double oldLocalBeat, double newLocalBeat, const ConductorMap &map);
juce::Result validate(const Clip &);

struct AudioSlice
{
    size_t take = 0;
    double start = 0, end = 0;
    juce::Range<double> fadeIn, fadeOut;
};
// File ends are expressed in stack seconds, resolved from the actual media headers.
std::vector<AudioSlice> audioSlices(const Clip &, const std::vector<double> &fileEnds);
} // namespace studio::comp
