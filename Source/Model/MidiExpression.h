#pragma once
#include "Session.h"
#include <juce_audio_basics/juce_audio_basics.h>
#include <optional>
#include <array>

namespace studio
{
class ConductorMap;
bool validMidiControl(const MidiControl &);
std::optional<MidiControl> readMidiControl(const juce::MidiMessage &, double beat);
juce::MidiMessage midiMessage(const MidiControl &);
int defaultMidiValue(MidiControlType, int number);
void splitMidiControls(const Clip &original, double cut, Clip &left, Clip &right);

// The MIDI scheduler is compiled on the control thread. Playback and SMF export use the
// same controller ownership, pedal-aware note chase and half-open region boundaries.
class MidiTimeline
{
  public:
    struct Event
    {
        double beat;
        juce::MidiMessage message;
        int order;
        size_t serial = 0;
    };
    void build(const std::vector<Clip> &, const ConductorMap* playbackClock = nullptr,
               std::optional<double> exportCutoff = {});
    // A varying playbackClock maps the compiled schedule to seconds. SMF callers
    // omit it and retain PPQ coordinates; no conductor lookup occurs in processBlock.
    void chase(juce::MidiBuffer &, std::int64_t at, double framesPerBeat) const;
    void render(juce::MidiBuffer &, std::int64_t first, int frames, double framesPerBeat,
                bool chaseFirst) const;
    void finish(juce::MidiBuffer &, std::int64_t end, double framesPerBeat) const;
    void resetControls(juce::MidiBuffer &) const;
    struct Cursor
    {
        std::int64_t frame = 0;
        double scale = 1.;
    };
    using ClockReconcile = std::function<void(const MidiTimeline &, juce::MidiBuffer &, Cursor, Cursor)>;
    ClockReconcile prepareClockReconciliation(const MidiTimeline &current, const MidiTimeline &prior) const;
    using Reconcile = std::function<void(const MidiTimeline &, juce::MidiBuffer &, std::int64_t, double)>;
    // The returned control-thread commit compares only state strictly before the
    // next sample. Events on that sample remain in the normal scheduler.
    Reconcile prepareReconciliation(const MidiTimeline &current, const MidiTimeline &prior) const;
    size_t reserveBytes(double framesPerBeat, int blockSize) const;
    // Authoring helpers for a timeline built in quarter notes (without a playback clock).
    std::vector<MidiControl> controlsBefore(double beat, bool releaseToDefaults) const;
    std::vector<Note> notesInRange(double first, double last) const;
    const std::vector<Event> &events() const noexcept
    {
        return schedule;
    }

  private:
    struct Voice
    {
        double start, end, soundingEnd;
        int channel, pitch;
        float velocity, release;
        double scoreStart; // Musical identity survives a conductor-map rebase.
        double limit = std::numeric_limits<double>::infinity();
        bool catchAtStart = false;
    };
    struct Lane
    {
        MidiControl key;
        int initial;
        std::vector<MidiControl> changes;
    };
    struct Value
    {
        double beat;
        int value;
    };
    struct ParameterNumber
    {
        int channel, number, initial;
        bool nrpn;
        std::vector<Value> changes;
    };
    std::vector<ParameterNumber> parameters;
    std::array<std::vector<Value>, 16> selections,zoneOwners;
    std::vector<Event> schedule;
    std::vector<Voice> voices;
    std::array<std::vector<juce::Range<double>>, 16> sostenuto;
    bool caughtAt(const Voice &, double beat) const;
    std::vector<size_t> voiceIndex;
    std::vector<double> maximumEnds;
    void indexVoices();
    size_t maximumSounding=0;
    std::vector<Lane> lanes;
};
} // namespace studio
