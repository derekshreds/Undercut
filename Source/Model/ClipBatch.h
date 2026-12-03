#pragma once
#include "Conductor.h"
#include "SectionAutomation.h"
#include <functional>
#include <map>
#include <set>
#include <tuple>

namespace studio::clipBatch
{
struct Address
{
    juce::String track, clip;
    bool operator<(const Address &other) const noexcept { return std::tie(track, clip) < std::tie(other.track, other.clip); }
    bool operator==(const Address &other) const noexcept { return track == other.track && clip == other.clip; }
};
using Selection = std::set<Address>;

enum class Print { consolidate, reverse };
enum class TrimEdge { start, end };
using PrintComplete = std::function<void(juce::Result, Selection)>;

struct Clipboard
{
    struct Entry { juce::String track, type; Clip clip; };
    enum class LaneKind { volume, pan, sendGain, sendBalance, parameter };
    struct Lane
    {
        LaneKind kind;
        juce::String track, target, instance, parameter, parameterName;
        int parameterIndex = -1;
        bool discrete = false;
        std::vector<sectionAutomation::Fragment> fragments;
    };
    std::vector<Entry> entries;
    std::vector<Lane> automation;
    juce::Range<double> span;
    bool warped = false;
};

struct Split
{
    Selection right;
    std::map<Address, Address> splitClips;
    bool prepareWarp = false;
};

struct LoopIsolation
{
    Selection inside;
    std::map<Address, Address> isolatedClips;
    bool prepareWarp = false, changed = false;
};

inline constexpr int maxRepeats = 128;
struct Repetition
{
    Selection copies;
    bool prepareWarp = false, includeAutomation = false;
};

bool editable(const Track &);
Selection groupMembers(const Session &, const juce::String &groupId);
juce::Result setGrouped(Session &, const Selection &, bool group, bool &changed);
void pruneSingletonGroups(Session &);
bool restoreGroups(Session &, const Session &saved);
juce::Result capture(const Session &, const Selection &, Clipboard &, bool withAutomation = false);
juce::Result captureLoop(const Session &, const Selection &, juce::Range<double>, const ConductorMap &,
                         Clipboard &, bool withAutomation = false);
bool canPasteTo(const Clipboard &, const Track &);
juce::Result paste(Session &, const Clipboard &, double start, const ConductorMap &, Selection &created,
                   const juce::String &destination = {});
juce::Result repeat(const Session&, const Selection&, int copies, bool withAutomation, const ConductorMap&,
                    Session& edited, Repetition&);
juce::Result move(Session &, const Selection &, double delta, const ConductorMap &);
juce::Result moveWithAutomation(Session&, const Selection&, double start, const ConductorMap&, bool& movedAutomation);
juce::Result moveToTrack(Session &, const Selection &, const juce::String &destination, Selection &moved,
                         bool &prepareWarp);
juce::Result transposeMidi(Session &, const Selection &, int semitones, bool &changed);
juce::Result transposeAudio(Session &, const Selection &, double semitones, bool &changed);
using AudioSourceBounds = std::function<juce::Result(const Clip&, juce::Range<double>&)>;
juce::Result slipAudioSources(Session&, const Selection&, double seconds, const ConductorMap&,
                             const AudioSourceBounds&, bool& changed, bool& prepareWarp);
juce::Result quantizeMidi(Session &, const Selection &, double strength, bool &changed);
juce::Result adjustAudioGain(Session&, const Selection&, double decibels, bool& changed);
juce::Result crossfadeAdjacentAudio(Session&, const Selection&, double widthBeats, FadeLaw, int& joined, bool& prepareWarp);
juce::Result joinMidi(Session&, const Selection&, Selection& joined);
juce::Result split(Session &, const Selection &, double beat, const ConductorMap &, Split &);
juce::Result isolateLoop(Session &, const Selection &, juce::Range<double>, const ConductorMap &, LoopIsolation &);
juce::Result trim(Session &, const Selection &, double beat, TrimEdge, const ConductorMap &, bool &prepareWarp);
juce::Result erase(Session &, const Selection &);
}
