#pragma once
#include <juce_audio_processors/juce_audio_processors.h>
#include <array>
#include <atomic>
#include <memory>

namespace studio::parallax
{
constexpr int bandCount = 4;
juce::String bandID(int zeroBasedBand, const juce::String &field);

struct MeterFrame
{
    std::array<float, 4> bandDb{-100, -100, -100, -100}, bandCorrelation{};
    std::array<float, 2> peakDb{-100, -100};
    float correlation = 0.f;
    std::array<float, 3> crossoversHz{140.f, 850.f, 4200.f};
};
struct ScopeFrame
{
    static constexpr int size = 192;
    std::array<float, size> left{}, right{};
    unsigned sequence = 0;
    int count = 0;
};
class Processor final : public juce::AudioProcessor
{
  public:
    Processor();
    ~Processor() override;
    const juce::String getName() const override
    {
        return "Parallax";
    }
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
    bool isBusesLayoutSupported(const BusesLayout &) const override;
    void prepareToPlay(double, int) override;
    void releaseResources() override;
    void reset() override;
    void processBlock(juce::AudioBuffer<float> &, juce::MidiBuffer &) override;
    void processBlockBypassed(juce::AudioBuffer<float> &, juce::MidiBuffer &) override;
    double getTailLengthSeconds() const override;
    int getNumPrograms() override;
    int getCurrentProgram() override;
    const juce::String getProgramName(int) override;
    void setCurrentProgram(int) override;
    void changeProgramName(int, const juce::String &) override {}
    void getStateInformation(juce::MemoryBlock &) override;
    void setStateInformation(const void *, int) override;
    bool hasEditor() const override
    {
        return true;
    }
    juce::AudioProcessorEditor *createEditor() override;
    bool programIsEdited() const noexcept;
    void getMeters(MeterFrame &) const noexcept;
    void setScopeActive(bool) noexcept;
    bool readScope(ScopeFrame &) const noexcept;
    juce::AudioProcessorValueTreeState state;

  private:
    class Impl;
    std::unique_ptr<Impl> impl;
    void process(juce::AudioBuffer<float> &, bool bypassed);
};
std::unique_ptr<juce::AudioProcessorEditor> makeEditor(Processor &);
} // namespace studio::parallax
