#pragma once
#include "Session.h"

namespace studio
{
juce::Result makeGlassKiln(const juce::File&, Session&, bool stereoStudy = false);
}
