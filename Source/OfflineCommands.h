#pragma once
#include <juce_core/juce_core.h>

namespace studio
{
bool isOfflineCommand(const juce::StringArray &);
int runOfflineCommand(const juce::StringArray &);
} // namespace studio
