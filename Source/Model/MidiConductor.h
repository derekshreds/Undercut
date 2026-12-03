#pragma once
#include "Conductor.h"
#include <juce_audio_basics/juce_audio_basics.h>
namespace studio::midiClock
{
juce::Result read(const juce::MidiFile &, Session &destination, bool requireEvents);
int resolutionFor(const Session &, double startBeat, double endBeat, int base, int cap);
void write(juce::MidiMessageSequence &, const Session &, std::int64_t first, std::int64_t last,
           int ticksPerQuarter);
double secondsPerSmpteTick(short division) noexcept;
} // namespace studio::midiClock
