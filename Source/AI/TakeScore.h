#pragma once
#include "../Model/Session.h"
namespace studio::lyria
{
struct TakeScore
{
    juce::String text, name;
    double bpm = 0;
};
juce::Result takeScore(const Session &, int track, int clip, const juce::String &takeId, TakeScore &);
} // namespace studio::lyria
