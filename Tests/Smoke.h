#pragma once
#include <juce_core/juce_core.h>

namespace studio
{
int runSmokeTests(const juce::File& reportFile, const juce::File& vstFolder = {});
}
