#pragma once

#include "Session.h"
#include <optional>

namespace studio
{
juce::Result importMidi(Session &, const juce::File &source, double startBeat);
struct MidiFileImport
{
    juce::File source;
    juce::MemoryBlock bytes;
    std::vector<Track> parts;
};
struct MidiFilePlacement
{
    int track = -1, clip = -1;
    juce::File collected;
    juce::String collectedSHA256;
};
juce::Result prepareMidiFileImport(const Session&, const juce::File&, double beat, MidiFileImport&);
juce::Result placeMidiFileImport(Session&, MidiFileImport&&, const juce::String& destination,
                                 std::optional<int> part, MidiFilePlacement&);
juce::Result discardMidiFileImports(const std::vector<MidiFilePlacement>&);
juce::Result importMidiConductor(Session &,
                                 const juce::File &); // Replace the project map, keeping performances.
juce::Result makeMidiProject(const juce::File &midi, const juce::File &newFolder, Session &);
juce::Result importMidiProject(Session &,
                               const juce::File &); // Read performance and file conductor from beat zero.
juce::Result exportMidiConductor(const Session &, const juce::File &,
                                 std::optional<juce::Range<double>> range = {});
juce::Result exportMidi(const Session &, int trackIndex, const juce::File &destination,
                        std::optional<juce::Range<double>> range = {});
juce::Result exportMidiArrangement(const Session &, const juce::File &newFile,
                                   std::optional<juce::Range<double>> range = {});
} // namespace studio
