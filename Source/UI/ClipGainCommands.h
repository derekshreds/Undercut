#pragma once
#include "../Model/Session.h"
#include <functional>

namespace studio
{
// A preview changes the audible graph. A commit publishes the whole batch as one edit.
// A cancellation restores the current authored settings, including both sides of a linked fade.
enum class ClipGainPhase
{
    preview,
    commit,
    cancel
};
struct ClipGainEdit
{
    juce::String clipId;
    ClipGain before, after;
};
using ClipGainEditCallback =
    std::function<juce::Result(const juce::String &, const std::vector<ClipGainEdit> &, ClipGainPhase)>;
using ClipGainCrossfadeCallback = std::function<juce::Result(const juce::String &, const juce::String &,
                                                             const juce::String &, double, FadeLaw, bool)>;
using ClipGainSourceRender = std::function<void(const juce::String &, const juce::String &, const juce::File &,
                                                std::function<void(juce::String)>)>;
} // namespace studio
