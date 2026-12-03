#pragma once

#include "../Model/Session.h"
#include <functional>

namespace studio::lyria
{
inline constexpr int maxRhythmCharacters = 3500;
using AudioClipSelection = std::vector<std::pair<int, int>>;

struct RhythmSource
{
    juce::String trackId, clipId, fingerprint;
};
struct RhythmMeasurement
{
    juce::Range<double> beats;
    int firstBar = 0;
    bool loop = false;
    GrooveTemplate groove;
    std::vector<double> timingMs;
    std::vector<RhythmSource> sources;
};
struct RhythmGuide
{
    juce::String text;
    std::optional<RhythmMeasurement> measurement;
};

juce::Result captureRhythmGuide(const Session &, const AudioClipSelection &, bool useLoop, int bars,
                               RhythmGuide &, const std::function<bool()> &cancel = {});
juce::String rhythmReviewContext(const RhythmGuide &);
juce::var encodeRhythmGuide(const RhythmGuide &);
RhythmGuide decodeRhythmGuide(const juce::var &);
} // namespace studio::lyria
