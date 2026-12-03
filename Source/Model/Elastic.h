#pragma once
#include "Session.h"

namespace studio::elastic
{
constexpr double maxPitchSemitones = 24.;
constexpr std::size_t maxMarkers = 65536;
bool hasSettings(const Clip &) noexcept;
juce::Result validate(const Clip &);

// Continuous, invertible coordinates. The outer tangent is used outside the authored range.
double mapSourceAt(const ElasticSettings &, double materialBeat) noexcept;
double mapBeatAt(const ElasticSettings &, double sourceSeconds) noexcept;
double sourceAt(const Clip &, double localBeat, const ConductorMap &) noexcept;
double localBeatAt(const Clip &, double sourceSeconds, const ConductorMap &) noexcept;
// End/start virtual BPM ratio on a subinterval contained in one warp segment (or raw tempo span).
double segmentRatio(const Clip &, double localStart, double localEnd, const ConductorMap &) noexcept;

juce::Result enable(Clip &, const ConductorMap &);
juce::Result disable(Clip &, const ConductorMap &);
juce::Result setPitch(Clip &, double semitones);
juce::Result setPitch(Clip &, double semitones, const ConductorMap &);
juce::Result fitBeats(Clip &, double targetQuarterNotes, const ConductorMap &);
juce::Result fitBpm(Clip &, double originalSourceBpm, const ConductorMap &);

// setMarkers uses material coordinates. The other edit calls take clip-local beats.
juce::Result setMarkers(Clip &, std::vector<ElasticMarker>);
juce::Result replaceVisibleMarkers(Clip &, std::vector<ElasticMarker> localMarkers, const ConductorMap &);
juce::Result insertMarker(Clip &, double localBeat, double sourceSeconds);
juce::Result moveMarker(Clip &, int index, double localBeat, double sourceSeconds);
juce::Result removeMarker(Clip &, int index);

// Advances the project head and the source head together. Negative values reveal earlier material.
juce::Result trimLeft(Clip &, double deltaBeats, const ConductorMap &);
// Moves the source window under the clip. Positive seconds read later in the source.
juce::Result slipSource(Clip &, double sourceDeltaSeconds, const ConductorMap &,
                       juce::Range<double> availableSource);
juce::var encode(const Clip &);
juce::Result decode(const juce::var &, Clip &);
} // namespace studio::elastic
