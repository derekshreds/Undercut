#pragma once
#include "Session.h"
#include <set>
#include <optional>

namespace studio::beatmap { struct Analysis; }

namespace studio::groove
{
GrooveTemplate swing(double step, float swingPercent);
juce::Result capture(const Clip &, const std::set<int> &selected, double step, int bars,
                     const juce::String &name, GrooveTemplate &);
juce::Result capture(const Session &, const Clip &, const std::set<int> &, double step, int bars,
                     const juce::String &name, GrooveTemplate &);
struct AudioPulse
{
    double actualBeat, gridBeat;
    float strength; // -1 for a timing-only observation.
};
juce::Result reviewedAudioPulses(const Session &, const beatmap::Analysis &, std::vector<AudioPulse> &);
juce::Result captureAudio(const Session &, const std::vector<AudioPulse> &, double step, int firstBar,
                          int bars, const juce::String &name, GrooveTemplate &);
struct Change
{
    int index;
    double start, length;
    float velocity;
};
std::vector<Change> changes(const Clip &, const std::set<int> &selected, const GrooveTemplate &, float timing,
                            float dynamics);
std::vector<Change> changes(const Session &, const Clip &, const std::set<int> &, const GrooveTemplate &,
                            float timing, float dynamics);
struct PreviewCell
{
    double beat = 0, shift = 0, shiftMs = 0;
    float velocity = 0;
    bool active = false, downbeat = false;
};
struct Preview
{
    double beats = 0;
    juce::String meter;
    std::vector<PreviewCell> cells;
};
Preview preview(const Session &, double beat, const GrooveTemplate &);
std::vector<std::optional<double>> timingTargets(const ConductorMap&,const GrooveTemplate&,const std::vector<double>& beats);
bool valid(const GrooveTemplate &);
juce::var encode(const GrooveTemplate &);
juce::Result decode(const juce::var &, GrooveTemplate &);
juce::Result save(const GrooveTemplate &, const juce::File &destination);
juce::Result load(const juce::File &, GrooveTemplate &);
// Return the existing or new pattern identity. Identical file imports are idempotent.
juce::String addToPool(Session &, GrooveTemplate);
} // namespace studio::groove
