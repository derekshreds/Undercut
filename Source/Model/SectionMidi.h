#pragma once
#include "Session.h"
#include <juce_audio_basics/juce_audio_basics.h>

namespace studio::sectionMidi
{
void write(juce::MidiMessageSequence&, const Session&, std::int64_t firstTick, std::int64_t endTick, int ppq);
// Import the first track's standard marker events when adopting a file's conductor.
juce::Result read(const juce::MidiFile&, Session&);
}
