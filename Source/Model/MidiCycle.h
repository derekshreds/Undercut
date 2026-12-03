#pragma once
#include "Session.h"
#include <juce_audio_basics/juce_audio_basics.h>
#include <memory>

namespace studio
{
struct MidiCycleCapture
{
    juce::File midiFile, receipt;
    juce::String id, trackId, warning;
    double sampleRate = 0, startBeat = 0, loopStartBeat = 0, loopEndBeat = 0;
    std::int64_t startFrame = 0, loopIn = 0, loopOut = 0, frames = 0;
    int totalPasses = 0;
    bool finished = false, recovered = false;
    std::vector<MidiTake> takes;
};
juce::File midiCycleReceipt(const juce::File& midiFile);
juce::Result readMidiCycle(const juce::File& midiOrReceipt, MidiCycleCapture&, int firstPass = 1,
                           int lastPass = 0);
juce::Result placeMidiCycle(Session&, int track, const MidiCycleCapture&, int& clipIndex,
                            bool* changed = nullptr);

// Single audio-thread producer. A worker checkpoints immutable event packets;
// conversion, hashing and take expansion only run after detaching the producer.
class MidiCycleRecorder
{
  public:
    static constexpr int maxEvents = 262144, maxPasses = 4096, maxSeconds = 7200;
    MidiCycleRecorder(const Session&, const juce::String& trackId, const juce::File&);
    ~MidiCycleRecorder();
    juce::Result reserveFiles();
    void setClock(double rate, std::int64_t start, std::int64_t loopIn, std::int64_t loopOut, double startBeat,
                  double loopStart, double loopEnd);
    juce::Result openJournal();
    void push(const juce::MidiBuffer&, int frames) noexcept;
    void interrupted() noexcept;
    std::int64_t currentPass() const noexcept;
    juce::String problem() const;
    juce::Result finish(MidiCycleCapture&, bool discardIfEmpty = false);

  private:
    struct Impl;
    std::unique_ptr<Impl> data;
};
} // namespace studio
