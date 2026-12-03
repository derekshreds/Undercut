#pragma once
#include "Session.h"
namespace studio
{
juce::Result makeAftertouchClub(const juce::File &project, Session &destination, bool hookOnly = false,
                                bool baixoDub = false);
}
