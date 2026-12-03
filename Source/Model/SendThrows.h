#pragma once
#include "Session.h"

namespace studio::sendThrows
{
struct Window
{
    juce::String track;
    juce::Range<double> beats;
};

bool destinationSupportsThrows(const Track &);
juce::Result write(Session &, const std::vector<Window> &, const juce::String &destination,
                   double endingBeats, float gain, bool &addedRoutes, std::optional<float> firstBalance = {});
}
