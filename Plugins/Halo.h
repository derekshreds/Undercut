#pragma once
#include "Builtins.h"
#include <array>

namespace studio::halo
{
enum Control
{
    preDelay,
    decay,
    size,
    diffuse,
    bass,
    air,
    lowCross,
    highCross,
    motion,
    balance,
    width,
    mix,
    ducking,
    duckRelease,
    earlyPan,
    detectorHP,
    preDelaySync,
    duckSource,
    lateWidth,
    lateOrbitDepth,
    lateOrbitPeriod,
    lateOrbitPhase,
    duckTarget,
    lateBassMono,
    earlyWidth,
    earlyTiming,
    count
};
struct ControlSpec
{
    const char *id, *label, *unit;
    float low, high, step, centre;
};
extern const std::array<ControlSpec, count> controls;
inline constexpr std::array<const char *, 13> preDelayDivisions{
    "Free", "1/32 T", "1/32", "1/32 D", "1/16 T", "1/16", "1/16 D", "1/8 T", "1/8", "1/8 D",
    "1/4 T", "1/4", "1/4 D"};
inline constexpr std::array<const char *, 2> duckSources{"Input", "External"};
inline constexpr std::array<const char *, 2> duckTargets{"All wet", "Late tail"};
inline constexpr std::array<const char *, 5> lateOrbitPeriods{"1/4", "1/2", "1 bar", "2 bars", "4 bars"};
class Processor final : public juce::AudioProcessor
{
  public:
    Processor();
    ~Processor() override;
    const juce::String getName() const override
    {
        return "Halo Reverb";
    }
    void prepareToPlay(double rate, int) override;
    void releaseResources() override
    {
    }
    void reset() override;
    void processBlock(juce::AudioBuffer<float> &, juce::MidiBuffer &) override;
    void processBlockBypassed(juce::AudioBuffer<float> &, juce::MidiBuffer &) override;
    bool isBusesLayoutSupported(const BusesLayout &) const override;
    bool acceptsMidi() const override
    {
        return false;
    }
    bool producesMidi() const override
    {
        return false;
    }
    bool isMidiEffect() const override
    {
        return false;
    }
    double getTailLengthSeconds() const override;
    int getNumPrograms() override;
    int getCurrentProgram() override
    {
        return program.load();
    }
    const juce::String getProgramName(int) override;
    void setCurrentProgram(int) override;
    void changeProgramName(int, const juce::String &) override
    {
    }
    void getStateInformation(juce::MemoryBlock &) override;
    void setStateInformation(const void *, int) override;
    bool hasEditor() const override
    {
        return true;
    }
    juce::AudioProcessorEditor *createEditor() override;
    float value(Control k) const noexcept
    {
        return raw[size_t(k)]->load(std::memory_order_relaxed);
    }
    float wetLevel(int channel) const noexcept
    {
        return meters[size_t(channel)].load(std::memory_order_relaxed);
    }
    float duckReductionDb() const noexcept
    {
        return reduction.load(std::memory_order_relaxed);
    }
    bool externalKeyAvailable() const noexcept
    {
        return keyAvailable.load(std::memory_order_relaxed);
    }
    double syncedPreDelaySeconds() const noexcept;
    juce::AudioProcessorValueTreeState state;

  private:
    void process(juce::AudioBuffer<float>&, bool bypass);
    struct Network;
    std::unique_ptr<Network> network;
    std::array<std::atomic<float> *, count> raw{};
    std::atomic<int> program{0};
    std::array<std::atomic<float>, 2> meters{{0.f, 0.f}};
    std::atomic<float> reduction{0.f};
    std::atomic<double> hostBpm{0.};
    std::atomic<bool> keyAvailable{false};
};
} // namespace studio::halo
