#pragma once
#include <array>
#include <atomic>
#include <cstdint>
#include <juce_audio_formats/juce_audio_formats.h>
#include <juce_audio_processors/juce_audio_processors.h>
#include <memory>
#include <optional>
#include <vector>

namespace studio
{
class ResamplingKernel;
}
namespace studio::meridian
{
inline constexpr int padCount = 16, maxLayers = 8, firstNote = 36, maxVoices = 32;
inline constexpr size_t maxPcmBytes = 48u * 1024u * 1024u, maxStateBytes = 50u * 1024u * 1024u;
struct Sample
{
    juce::String name;
    double sampleRate = 48000.;
    juce::AudioBuffer<float> pcm;
};
// Original performance placement for a host-generated contiguous slice. Ordinary pad imports omit it.
struct SliceClock
{
    std::int64_t bufferFirstFrame = 0;
    double sourceStartSeconds = 0, noteStartSeconds = 0, noteEndSeconds = 0;
    int originalStart = 0, originalEnd = 0;
};
struct SustainLoop
{
    int startFrame = 0, endFrame = 0, crossfadeFrames = 0;
};
struct Layer
{
    std::shared_ptr<const Sample> sample;
    int velocityLow = 1, velocityHigh = 127, startFrame = 0, endFrame = -1;
    std::optional<SliceClock> clock;
    std::shared_ptr<const ResamplingKernel> preparedRateKernel; // Derived only, never serialized.
    std::optional<SustainLoop> loop;
};
struct Pad
{
    juce::String name;
    std::vector<Layer> layers;
};
struct Kit
{
    juce::String name;
    std::array<Pad, padCount> pads;
};
struct PadSettings
{
    float gain = 0, pan = 0, tune = 0, attack = 0, decay = 250, sustain = 100, release = 55, velocity = 75;
    bool gate = false, reverse = false;
    int choke = 0, output = 0;
};
struct Factory
{
    Kit kit;
    std::array<PadSettings, padCount> settings;
    float masterGain = -3.f;
};
const std::vector<Factory> &factoryKits();
juce::String padID(int zeroBased, const juce::String &field);
juce::Result validateState(const void *, size_t);
struct PadMeter
{
    float peak = 0;
    int layer = -1;
    double sourceFrame = -1.;
};

class Processor final : public juce::AudioProcessor
{
  public:
    Processor();
    ~Processor() override;
    const juce::String getName() const override { return "Meridian"; }
    bool acceptsMidi() const override { return true; }
    bool producesMidi() const override { return false; }
    bool isMidiEffect() const override { return false; }
    double getTailLengthSeconds() const override;
    void prepareToPlay(double, int) override;
    void releaseResources() override;
    void reset() override;
    bool isBusesLayoutSupported(const BusesLayout &) const override;
    void processBlock(juce::AudioBuffer<float> &, juce::MidiBuffer &) override;
    bool hasEditor() const override { return true; }
    juce::AudioProcessorEditor *createEditor() override;
    int getNumPrograms() override;
    int getCurrentProgram() override;
    void setCurrentProgram(int) override;
    const juce::String getProgramName(int) override;
    void changeProgramName(int, const juce::String &) override {}
    void getStateInformation(juce::MemoryBlock &) override;
    void setStateInformation(const void *, int) override;
    std::shared_ptr<const Kit> snapshot() const;
    std::uint64_t revision() const noexcept;
    juce::Result setKit(Kit);
    juce::Result replaceLayer(int pad, int layer, Layer); // -1 appends a layer.
    juce::Result replaceLayers(int pad, std::vector<Layer>, std::uint64_t expectedRevision);
    juce::Result removeLayer(int pad, int layer);
    juce::Result namePad(int pad, juce::String);
    static juce::Result readSample(const juce::File &, std::shared_ptr<const Sample> &);
    void setPadSettings(int, const PadSettings &);
    void audition(int pad, bool down, float velocity = .8f) noexcept;
    void auditionNote(int note, bool down, float velocity = .8f) noexcept;
    PadMeter meter(int pad) const noexcept;
    float outputPeak(int channel) const noexcept;
    bool wantsAudition() const noexcept;
    int activeVoices() const noexcept;
    void setUiSelection(int pad, int layer) noexcept;
    int uiPad() const noexcept;
    int uiLayer() const noexcept;
    juce::AudioProcessorValueTreeState state;

  private:
    struct Impl;
    std::unique_ptr<Impl> impl;
};
std::unique_ptr<juce::AudioProcessorEditor> makeEditor(Processor &);
} // namespace studio::meridian
