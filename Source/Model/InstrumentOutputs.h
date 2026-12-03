#pragma once
#include "Session.h"

namespace studio::instrumentOutputs
{
inline constexpr int maxBusIndex = 65535;
inline constexpr int maxAuxiliaryOutputs = 1024;
// Indices address the current mixer order; save IDs whenever holding a selection across edits.
int find(const Session &, const juce::String &sourceId, int bus) noexcept;
std::vector<int> children(const Session &, const juce::String &sourceId);
juce::Result validate(const Session &);
juce::Result add(Session &, const juce::String &sourceId, int bus, const juce::String &name, int &added);
juce::Result remove(Session &, const juce::String &sourceId, int bus);
juce::Result removeAll(Session &, const juce::String &sourceId);
// Removing an instrument channel also removes its owned strips and disconnects their live routes.
juce::Result removeTrack(Session &, const juce::String &trackId);
// Checks known built-in capacities; a live third-party candidate must also negotiate every bus before commit.
juce::Result checkReplacement(const Session &, const juce::String &sourceId, const PluginSlot &replacement);
} // namespace studio::instrumentOutputs
