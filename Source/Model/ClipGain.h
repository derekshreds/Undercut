#pragma once
#include "Session.h"
namespace studio::clipGain
{
bool hasSettings(const ClipGain &) noexcept;
bool isIdentity(const ClipGain &) noexcept;
double fadeAt(const ClipFade &, bool fadeIn, double sourceSeconds, double materialBeat) noexcept;
double rideAt(const ClipGain &, double sourceSeconds) noexcept;
double gainAt(const ClipGain &, double sourceSeconds, double materialBeat) noexcept;
double gainAt(const Clip &, double localBeat, const ConductorMap &) noexcept;
double nodeBeat(const Clip &, int index, const ConductorMap &, bool ride = false) noexcept;
juce::Range<double> fadeRange(const Clip &, bool fadeIn, const ConductorMap &) noexcept;
juce::Result setTrim(Clip &, float db);
juce::Result setMuted(Clip &, bool);
juce::Result setPolarity(Clip &, bool inverted);
juce::Result setBypassed(Clip &, bool);
juce::Result setNode(Clip &, int index, double localBeat, float db, GainInterpolation, bool muted,
                     const ConductorMap &, bool ride = false);
juce::Result removeNode(Clip &, int index, bool ride = false);
juce::Result setFade(Clip &, bool fadeIn, double localStart, double localEnd, FadeLaw, const ConductorMap &);
juce::Result clearFade(Clip &, bool fadeIn);
juce::Result replaceVisibleRide(Clip &, std::vector<ClipGainNode> sourceNodes, const ConductorMap &);
juce::Result crossfade(Session &, int trackIndex, int outgoingIndex, int incomingIndex, double durationBeats,
                       FadeLaw, bool allowMoveIncoming = false);
juce::Result setPairRange(Track &, const juce::String &pairId, double projectStart, double projectEnd,
                          FadeLaw);
void detachPairs(Clip &);
void detachPairs(Track &, int clipIndex);
juce::Result transferForSourceReplacement(const Clip &, Clip &, const ConductorMap &);
juce::Result transferForFittedSourceReplacement(const Clip &, Clip &, const ConductorMap &);
juce::Result split(const Clip &, double cutLocal, const ConductorMap &, Clip &left, Clip &right);
juce::Result validate(const ClipGain &);
juce::Result validate(const Clip &);
juce::var encode(const ClipGain &);
juce::Result decode(const juce::var &, Clip &);
} // namespace studio::clipGain
