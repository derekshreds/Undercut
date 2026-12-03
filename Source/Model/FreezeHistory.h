#pragma once
#include "Freeze.h"

namespace studio::freeze
{
struct Print
{
    TrackFreeze state;
    juce::String trackId, trackName, stage, created, sessionSha256;
};
juce::Result writeReceipt(const juce::File &stagingFolder, const Session &, int trackIndex,
                          const TrackFreeze &);
juce::Result readReceipt(const juce::File &project, const juce::File &receipt, Print &);
std::vector<Print> history(const juce::File &project, const juce::String &trackId);
juce::Result recoverSourceMix(const juce::File &project, const Print &, const juce::File &newManifest);
juce::Result addMutedPrint(Session &, const Print &, int &added);
juce::Result readFrozenSibling(const Session& live, Session& frozen, const Cancel& = {});
} // namespace studio::freeze
