#pragma once
#include "../Model/AudioInputRoute.h"
#include <juce_core/juce_core.h>
#include <cstdint>
#include <vector>

namespace studio
{
struct CapturePass
{
    std::int64_t fileStart = 0, length = 0, loopOffset = 0, number = 1;
};

struct AudioCapture
{
    std::int64_t frames = 0, startFrame = 0, loopIn = 0, loopOut = 0;
    int compensation = 0;
    double sampleRate = 0, samplesPerBeat = 0;
    bool cycle = false;
    bool punch = false; // A single bounded recording uses the same take geometry as one loop pass.

    // Selection belongs to the current import. The sidecar always describes the entire recording.
    std::int64_t firstPass = 1, lastPass = 0;
    double startBeat = -1.,
           loopStartBeat = -1.; // Musical anchors from the recording clock; -1 in v1 receipts.
    AudioInputRoute audioInput;
    std::optional<std::int64_t> alignedFrames; // Shared readable span after a batch interruption.
    static constexpr std::int64_t maxPassesPerImport = 4096;
    std::int64_t passCount() const noexcept;
    std::int64_t selectedCount() const noexcept;
    std::vector<CapturePass> passes() const;
    std::int64_t usableFrames() const noexcept
    {
        return std::max<std::int64_t>(0, frames - compensation);
    }
    std::int64_t currentPass() const noexcept
    {
        return cycle && !punch && loopOut > loopIn ? 1 + (startFrame - loopIn + frames) / (loopOut - loopIn) : 1;
    }
};

struct RecordingOptions
{
    bool cycle = false, compensateLatency = false;
    int extraOffsetSamples = 0;
    AudioInputRoute audioInput; // Uses the single-file recording entry point.
    bool punch = false; // Uses the loop locators without looping playback.
    bool countIn = false; // One bar of metronome before a stopped recording.
};

struct AudioCaptureTarget
{
    juce::String trackId;
    juce::File file;
    AudioInputRoute audioInput;
};

struct RecordedAudioTake
{
    juce::String trackId;
    juce::File file;
    AudioCapture capture;
};

juce::File captureReceipt(const juce::File &wav);
juce::Result writeCaptureReceipt(const juce::File &wav, const AudioCapture &, bool finished);
juce::Result readCaptureReceipt(const juce::File &wav, AudioCapture &);
} // namespace studio
