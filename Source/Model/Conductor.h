#pragma once
#include "Session.h"
#include "ConductorClock.h"
namespace studio
{
juce::Result validateConductor(const Session &);
juce::var conductorSettings(const Session &);
juce::Result readConductorSettings(const juce::var &, Session &);
void reprojectTimeLockedClips(Session &, const ConductorMap &oldMap);
} // namespace studio
