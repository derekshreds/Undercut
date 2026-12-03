#pragma once

#include "BeatMapping.h"

namespace studio::audioquant
{
struct Proposal
{
    Clip clip;
    int used = 0;
    double beforeRmsMs = 0, afterRmsMs = 0, largestMoveMs = 0;
};
// The analysis describes audible attacks in the current clip. Compose their
// timing changes with its source map, including any existing curved segments.
juce::Result propose(const Session &, const beatmap::Analysis &, double strength, const GrooveTemplate *,
                     Proposal &);
} // namespace studio::audioquant
