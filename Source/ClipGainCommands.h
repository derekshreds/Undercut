#pragma once
#include <juce_core/juce_core.h>
namespace studio
{
bool isClipGainCommand(const juce::StringArray &);
int runClipGainCommand(const juce::StringArray &);
} // namespace studio
