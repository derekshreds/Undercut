#pragma once
#include "Session.h"

namespace studio::pressure
{
enum class Bank
{
    phaseBass,
    sawBass,
    drums
};
juce::Result resonatorRoom(const juce::File &destination, double seconds);
juce::Result instrument(const juce::File &project, Bank, PluginSlot &);
} // namespace studio::pressure
