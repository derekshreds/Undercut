#pragma once
#include "Session.h"

namespace studio
{
juce::Result makeArcFurnace(const juce::File&, Session&, bool mastering = false);
}
