#pragma once
#include "Session.h"

namespace studio::channelRack
{
struct Preset
{
    juce::String name, sourceName, sourceType;
    std::optional<PluginSlot> instrument;
    std::vector<PluginSlot> inserts, postFx;
    std::vector<ParameterLane> lanes;
};
enum class Scope
{
    full,
    effects
};
enum class EffectStage { inserts, postFx, both };
struct Applied
{
    int devices = 0, lanes = 0, disconnectedKeys = 0, skippedMidiBindings = 0;
};
juce::Result capture(const Session &, int track, const juce::String &name, Preset &);
juce::Result apply(Session &, int track, const Preset &, Scope, Applied &);
juce::Result copyEffect(Session&, int sourceTrack, int sourceSlot, int destinationTrack, bool post, int& copiedSlot);
juce::Result copyEffects(Session&, int sourceTrack, int destinationTrack);
bool canBypassEffects(const Session&, const juce::StringArray& channels, EffectStage);
juce::Result bypassEffects(Session&, const juce::StringArray& channels, EffectStage, int& changed);
juce::Array<juce::File> library(const juce::File &project);
juce::Result store(const juce::File &project, const Preset &, juce::File &published);
juce::Result read(const juce::File &, Preset &);
} // namespace studio::channelRack
