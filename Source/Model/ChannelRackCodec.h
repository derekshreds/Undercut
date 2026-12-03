#pragma once
#include "Session.h"
namespace studio::channelRack::codec
{
juce::var device(const PluginSlot &);
PluginSlot device(const juce::var &);
juce::var lane(const ParameterLane &);
void lane(const juce::var &, std::vector<ParameterLane> &);
} // namespace studio::channelRack::codec
