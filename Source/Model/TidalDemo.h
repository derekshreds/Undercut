#pragma once
#include "Session.h"

namespace studio
{
juce::Result makeTidalDemo(const juce::File &, Session &, bool leadPocket = false);
}
