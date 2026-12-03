#pragma once
#include <juce_core/juce_core.h>
namespace studio
{
bool isFreezeCommand(const juce::StringArray &);
int runFreezeCommand(const juce::StringArray &);
} // namespace studio
