#pragma once

#include "../Model/Session.h"

namespace studio::trackPrint
{
bool canPrint(const Track &);

// The pending audio and its final location belong to this job until the edit is accepted.
class Job final
{
public:
    Job() = default;
    ~Job();
    juce::Result begin(const Session &, const juce::String &trackId, const juce::String &clipId, double tailSeconds);
    juce::Result beginLoopMix(const Session &);
    Session renderSession(Session) const;
    int sourceIndex() const noexcept { return index; }
    bool isLoopMix() const noexcept { return index < 0; }
    juce::File pendingAudio() const { return staging.getChildFile("Audio.wav"); }
    juce::Result publish(const Session &, Session &next, int &audioTrack);
    void keep() noexcept { retained = true; }

private:
    juce::Result prepare(const Session &, const juce::String &trackId, const juce::String &clipId,
                         double tailSeconds, bool loopMix);
    juce::String source, title;
    juce::File project, staging, destination;
    juce::Range<double> window;
    double endWithTail = 0., tail = 0.;
    std::int64_t frames = 0;
    int rate = 0, index = -1;
    bool published = false, retained = false;
    JUCE_DECLARE_NON_COPYABLE(Job)
};
}
