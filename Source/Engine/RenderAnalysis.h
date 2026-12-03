#pragma once

#include "LoudnessMeter.h"
#include "StereoCompatibility.h"
#include <optional>
#include <juce_audio_formats/juce_audio_formats.h>
#include <functional>
#include <memory>

namespace studio
{
// Overrides apply only to surround PCM WAV files without speaker positions.
// Values describe physical planes in their decoded, zero-based channel order.
enum class AnalysisLayoutHint
{
    declared,
    fiveLRCLsRs,        // L, R, C, Ls, Rs
    sixLRCLfeLsRs,      // L, R, C, LFE, Ls, Rs
    eightLRCLfeBLBRSlSr // L, R, C, LFE, back L, back R, side L, side R
};

// Returns 5, 6 or 8 when a caller can supply the corresponding documented
// order. Returns zero for declared/invalid layouts, other formats and counts.
int unlabelledPcmChannels(const juce::File &);

struct RenderChannel
{
    juce::String name, abbreviation;
    float samplePeakDbFS = LoudnessMeter::unavailable, truePeakDbTP = LoudnessMeter::unavailable;
};
struct RenderPeakPassage
{
    juce::int64 startFrame = 0, endFrame = 0, peakEighthFrame = 0;
    int channel = 0;
    float dbtp = LoudnessMeter::unavailable;
};
struct RenderPeakReview
{
    static constexpr float ceilingDbtp = -1.f;
    juce::int64 passages = 0, fullScaleSamples = 0;
    std::vector<RenderPeakPassage> hotspots;
};
struct RenderPcmRailRun
{
    juce::int64 startFrame = 0, endFrame = 0;
    int channel = 0, polarity = 0;
};
struct RenderPcmRailReview
{
    static constexpr int minimumRunFrames = 3;
    int validBits = 0;
    juce::int64 runs = 0, longestFrames = 0;
    std::vector<RenderPcmRailRun> hotspots;
};
struct RenderReport
{
    juce::File file;
    juce::String format, layoutName;
    std::vector<RenderChannel> channelMeasurements;
    double sampleRate = 0, duration = 0;
    int channels = 0, bitsPerSample = 0;
    juce::int64 frames = 0, fileBytes = 0, modifiedMillis = 0;
    bool floatingPoint = false;
    std::array<float, 2> samplePeakDbFS{LoudnessMeter::unavailable, LoudnessMeter::unavailable};
    std::array<float, 2> truePeakDbTP{LoudnessMeter::unavailable, LoudnessMeter::unavailable};
    LoudnessMeter::Reading loudness;
    std::optional<stereo::Report> stereoImage;
    RenderPeakReview peakReview;
    std::optional<RenderPcmRailReview> pcmRailReview;

    juce::String summary() const;
    juce::String pcmRailSummary() const;
    juce::var stereoMeasurement() const;
};

using AnalysisCancel = std::function<bool()>;
using AnalysisProgress = std::function<void(double)>;
juce::Result analyseRender(const juce::File &, RenderReport &, const AnalysisCancel & = {},
                           const AnalysisProgress & = {}, AnalysisLayoutHint = AnalysisLayoutHint::declared);

class RenderAnalysisJob final : private juce::Thread
{
  public:
    using Completion = std::function<void(juce::Result, RenderReport)>;
    using Preflight = std::function<void()>;
    RenderAnalysisJob();
    ~RenderAnalysisJob() override;
    // Start and cancel from the message thread. Completion is delivered there
    // too; destruction suppresses a callback that is still in the message queue.
    // The optional preflight runs on the analysis worker before decoding.
    bool start(const juce::File &, Completion, AnalysisLayoutHint = AnalysisLayoutHint::declared, Preflight = {});
    void cancel();
    bool busy() const
    {
        return isThreadRunning();
    }
    double progress() const
    {
        return fraction.load(std::memory_order_relaxed);
    }

  private:
    void run() override;
    std::atomic<float> fraction{0};
    std::shared_ptr<std::atomic<unsigned>> generation;
    unsigned ticket = 0;
    juce::File source;
    AnalysisLayoutHint layoutHint = AnalysisLayoutHint::declared;
    Completion completion;
    Preflight preflight;
};

namespace analysisDetail
{
// Common decoded-file pass. Reference playback can measure the presented mono
// signal in both speakers; a file report always honours its native channel count.
juce::Result measure(const juce::File &, juce::AudioFormatReader &, juce::int64 frames, bool monoToBothSpeakers,
                     LoudnessMeter &, RenderReport &, const AnalysisCancel &, const AnalysisProgress &,
                     AnalysisLayoutHint = AnalysisLayoutHint::declared);
} // namespace analysisDetail
} // namespace studio
