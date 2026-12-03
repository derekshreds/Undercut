#pragma once
#include <juce_core/juce_core.h>
namespace studio
{
bool isProjectTransferCommand(const juce::StringArray&);
int runProjectTransferCommand(const juce::StringArray&);
}
