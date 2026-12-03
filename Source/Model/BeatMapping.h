#pragma once
#include "Session.h"
#include <cstdint>
#include <functional>

namespace juce { class AudioFormatReader; }

namespace studio::beatmap
{
enum class Origin
{
    boundary,
    detected,
    inferred,
    manual
};
struct Candidate
{
    double seconds = 0;
    float strength = 0;
};
struct Marker
{
    double beat = 0, seconds = 0; // Absolute project quarter note; elapsed seconds from clip start.
    float confidence = 0;
    Origin origin = Origin::inferred;
    bool enabled = false;
    int candidate = -1;
};
struct Analysis
{
    juce::String trackId, clipId, name;
    juce::Range<double> beats;
    double duration = 0, step = 1;
    std::vector<Candidate> candidates;
    std::vector<Marker> markers;
    int extra = 0, missing = 0;
    bool audioReference = false, projectGrid = false;
    juce::File folder;
    juce::String manifest;
    std::uint64_t sourceStamp = 0;
    juce::Range<double> sourceBeats;           // Original trimmed region; beats is the proposed score span.
    int intervals = 0, estimatedIntervals = 0; // Zero retains the source span, or means no reliable estimate.
    juce::String triggerSourceStamp;
};
struct Fit
{
    std::vector<TempoEvent> tempos;
    double bpm = 120, originalRmsMs = 0, originalMaxMs = 0, rmsMs = 0, maxMs = 0;
    int used = 0;
    double meanBpm = 0, downstreamShiftSeconds = 0;
};
struct TriggerOptions
{
    juce::String trackId, name;
    int midiNote = 36;
    double gateMilliseconds = 90.;
};
struct TriggerPlacement
{
    int track = -1, clip = -1;
};
juce::Result analyseTriggers(const Session&, int track, int clip, Analysis&,
                             const std::function<bool()>& shouldCancel = {});
juce::Result addTriggerMarker(const Session&, Analysis&, double clipRelativeSeconds, int& inserted);
juce::Result setTriggerMarker(const Session&, Analysis&, int index, double clipRelativeSeconds);
juce::Result insertReviewedTriggers(Session&, const Analysis&, const TriggerOptions&, TriggerPlacement&,
                                     const std::function<bool()>& shouldCancel = {});
juce::Result insertReviewedTakeTriggers(Session&, const Session& reference, const Analysis&, const TriggerOptions&,
                                         TriggerPlacement&, const std::function<bool()>& shouldCancel = {});

// A saved review uses source bytes instead of filesystem timestamps when reopened after relocation.
juce::Result portableFingerprint(const Session&,int track,int clip,juce::String&,
                                const std::function<bool()> &shouldCancel = {});
// Detect attacks in a dry audio arrangement over the exact window. Times are relative to its start.
juce::Result analyseAudioAttacks(const Session &dry, juce::Range<double> beats, std::vector<Candidate> &,
                                const std::function<bool()> &shouldCancel = {});
// Scan native source frames using a bounded read window and its short preroll.
juce::Result analyseSourceAttacks(juce::AudioFormatReader &, juce::Range<juce::int64> frames,
                                 std::vector<Candidate> &, const std::function<bool()> &shouldCancel = {});
// Analyse on a worker for long audio clips. Neither analyse nor preview writes project data.
juce::Result analyse(const Session &, int track, int clip, double step, Analysis &,
                     const std::function<bool()> &shouldCancel = {});
juce::Result analyse(const Session &, int track, int clip, double step, int intervals, Analysis &,
                     const std::function<bool()> &shouldCancel = {}, bool projectGrid=false);
// Reinterpret the same source attacks on a counted grid; preserve the published analysis on failure.
// Use zero to restore fixed-span analysis. A successful mode change rebuilds the editable markers.
juce::Result setBeatCount(const Session &, Analysis &, int intervals,
                          const std::function<bool()> &shouldCancel = {});
juce::Result setMarker(Analysis &, int index, double clipRelativeSeconds);
juce::Result setMarker(Analysis &, int index, double clipRelativeSeconds, double projectBeat);
std::uint64_t sourceFingerprint(const Session&,const Clip&);
juce::Result validateReference(const Session&,const Analysis&,const Clip*&);
juce::Result preview(const Session &, const Analysis &, Fit &);
juce::Result apply(Session &, const Analysis &);
} // namespace studio::beatmap
