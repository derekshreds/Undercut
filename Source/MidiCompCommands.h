#pragma once
#include <juce_core/juce_core.h>
namespace studio
{
bool isMidiCompCommand(const juce::StringArray &);
int runMidiCompCommand(const juce::StringArray &);
} // namespace studio
