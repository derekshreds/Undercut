#pragma once
#include "Session.h"

namespace studio
{
juce::Result makeStillCurrent(const juce::File&, Session&, bool study = false);
}
