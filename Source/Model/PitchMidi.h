#pragma once

#include "Session.h"
#include <functional>

namespace studio::pitchMidi
{
using Cancel = std::function<bool()>;

struct ReviewedNote
{
    double startSeconds = 0., endSeconds = 0.; // Elapsed time from the original clip's start.
    int pitch = 60;
    float velocity = .8f, confidence = 1.f;
    bool enabled = true;
};

struct Review
{
    juce::String trackId, clipId, name;
    juce::Range<double> beats;
    double duration = 0.;
    std::vector<ReviewedNote> notes;
    juce::File folder;
    juce::String manifest, sourceStamp;
};

struct Options
{
    juce::String trackId, name;
    bool muteOriginalClip = false;
};
struct Placement { int track = -1, clip = -1; };

// Scans the isolated audible clip at 48 kHz, including its existing comp, warp and clip gain.
// An optional new WAV retains that exact dry print on success for local review.
juce::Result analyse(const Session&, int track, int clip, Review&, const Cancel& = {}, const juce::File& previewWave = {});
juce::Result insertReviewed(Session&, const Review&, const Options&, Placement&, const Cancel& = {});
juce::Result insertReviewedTake(Session&, const Session& reference, const Review&, const Options&, Placement&, const Cancel& = {});
} // namespace studio::pitchMidi
