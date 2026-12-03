#pragma once

#include <juce_audio_formats/juce_audio_formats.h>
#include <array>
#include <functional>
#include <memory>
#include <optional>

namespace studio::reference
{
using FrameWindows = std::array<std::optional<juce::Range<juce::int64>>, 2>;
struct Source
{
    juce::File file;
    double sampleRate = 0;
    juce::int64 samples = 0, bytes = 0, modified = 0;
    int channels = 0;
    float integrated = 0, samplePeak = 0, truePeak = 0, gain = 1;
};
struct Pair
{
    std::array<Source, 2> sources;
    double seconds = 0;
    float matchedLufs = 0, commonHeadroomDb = 0;
    bool keepRelativeLevels = false;
    FrameWindows windows;
};
using Cancel = std::function<bool()>;
using Progress = std::function<void(double)>;
juce::Result analyse(const juce::File &a, const juce::File &b, Pair &destination, const Cancel &cancel = {},
                     const Progress &progress = {}, bool keepRelativeLevels = false, const FrameWindows & = {});
inline double minimumPairSeconds(bool keepRelativeLevels) noexcept { return keepRelativeLevels ? .05 : .4; }
juce::String timeText(double seconds);

struct Section
{
    double start = 0, end = 0, cursor = 0;
    bool loop = false;
};
struct Trial
{
    bool blind = false, revealed = false, reversed = false;
    int preference = -1;
    void start(bool swap)
    {
        blind = true;
        revealed = false;
        reversed = swap;
        preference = -1;
    }
    void reset()
    {
        *this = {};
    }
    int sourceFor(int slot) const
    {
        return (blind && reversed) ? 1 - slot : slot;
    }
    bool concealed() const
    {
        return blind && !revealed;
    }
};

struct TrialDecision
{
    juce::Time chosenAt;
    Section section;
    std::array<double, 2> listenedSeconds{}; // original source order A/B
    float monitorDb = -12, conversionHeadroomDb = 0;
    double outputRate = 0;
    juce::String speakerMode = "Stereo";
    bool speakerDim = false;
    juce::String speakerBand = "Full range";
};
juce::Result saveTrialReceipt(const juce::File &destination, const Pair &, const Trial &,
                              const TrialDecision &);

// A single worker reads both programme files at a shared output-frame position.
// render() only consumes prepared source pairs and changes their blend.
class Player final
{
  public:
    static std::unique_ptr<Player> open(const Pair &, double outputRate, Section, int source, float monitorDb,
                                        juce::String &error);
    static std::unique_ptr<Player> openEncoded(const Source&,double outputRate,Section,juce::String& error);
    static std::unique_ptr<Player> openEncoded(const Source&, double outputRate, Section, juce::String& error,
                                               bool exactWindow);
    static std::unique_ptr<Player> openEncodedPair(const Source&,const Source&,double outputRate,Section,int slot,juce::String& error);
    ~Player();
    void setSection(Section) noexcept;
    void select(int source) noexcept;
    void setDifference(bool enabled) noexcept;
    // Held sample peak of matched A minus B before the difference monitor's
    // fixed attenuation, device conversion guard and monitor trim. Negative while waiting for audio.
    float differencePeak() const noexcept;
    void setMonitor(float db) noexcept;
    void render(float *left, float *right, int frames) noexcept;
    double position() const noexcept;
    std::array<double, 2> listenedSeconds() const noexcept;
    bool ended() const noexcept;
    bool failed() const noexcept;
    bool buffered() const noexcept;
    double sampleRate() const noexcept;
    float conversionHeadroomDb() const noexcept;

  private:
    struct Impl;
    explicit Player(std::unique_ptr<Impl>);
    std::unique_ptr<Impl> impl;
};
} // namespace studio::reference
