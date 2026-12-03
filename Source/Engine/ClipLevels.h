#pragma once
#include "RenderAnalysis.h"
#include "../Model/Session.h"
#include "../../Plugins/RiderKernel.h"

namespace studio::clipLevels
{
enum class Method
{
    loudness,
    truePeak,
    ride
};
struct Options
{
    Method method = Method::loudness;
    double target = -20, ceiling = -1;
    rider::Settings ride;
    juce::String referenceTrack, referenceClip;
};
struct ResultData
{
    juce::File folder;
    RenderReport before, after;
    double effectiveTarget = -20;
    std::optional<double> referenceTarget;
    ClipGain proposed;
    int ridePoints = 0;
    bool peakConstrained = false, trimConstrained = false;
};
using Cancel = std::function<bool()>;
// Neutral stereo channel, real comp/elastic processing, no inserts or fader.
Session timing(const Session&);
juce::Result print(const Session &, const Clip &, const juce::File &newWave, const Cancel & = {});
juce::Result print(const Session &, std::vector<Clip>, juce::Range<double>, const juce::File &newWave,
                   const Cancel & = {}, int wavBits = 32);
juce::Result printReversed(const Session &, const Clip &, const juce::File &newWave, const Cancel & = {});
juce::Result plan(const Session &, int track, int clip, const Options &, const juce::File &newFolder,
                  ResultData &, const Cancel & = {});
juce::Result restore(const Session &, int track, int clip, const juce::File &receipt, ClipGain &,
                     const Cancel & = {});
juce::String recipe(const Session &,
                    const Clip &); // editable content and timeline, independent of project directory
} // namespace studio::clipLevels
