#pragma once
#include <juce_core/juce_core.h>
namespace studio
{
bool isSectionCommand(const juce::StringArray&);
int runSectionCommand(const juce::StringArray&);
}
