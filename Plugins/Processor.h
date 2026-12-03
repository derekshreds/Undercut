#pragma once

#include "Builtins.h"
#include <array>
#include <atomic>
#include <vector>

namespace studio::devices
{
enum class Kind
{
    synth,
    pad,
    eq,
    compressor,
    limiter
};

struct Parameter
{
    const char *id;
    const char *name;
    const char *unit;
    float minimum, maximum, initial, step, centre;
};

const std::vector<Parameter> &parametersFor(Kind kind);
const char *nameFor(Kind kind);
inline constexpr size_t pressMaxReductionIndex = 12;

class Processor : public juce::AudioProcessor
{
  public:
    explicit Processor(Kind kind);

    const juce::String getName() const override
    {
        return nameFor(kind);
    }
    bool acceptsMidi() const override
    {
        return isInstrument();
    }
    bool producesMidi() const override
    {
        return false;
    }
    bool isMidiEffect() const override
    {
        return false;
    }
    double getTailLengthSeconds() const override
    {
        return isInstrument() ? value(4) * 0.0012 : 0.0;
    }
    int getNumPrograms() override;
    int getCurrentProgram() override
    {
        return factoryProgram.load();
    }
    void setCurrentProgram(int) override;
    const juce::String getProgramName(int index) override;
    void changeProgramName(int, const juce::String &) override {}
    bool hasEditor() const override
    {
        return true;
    }
    juce::AudioProcessorEditor *createEditor() override;
    void getStateInformation(juce::MemoryBlock &) override;
    void setStateInformation(const void *, int) override;
    bool isBusesLayoutSupported(const BusesLayout &) const override;

    bool isInstrument() const
    {
        return kind == Kind::synth || kind == Kind::pad;
    }
    float value(size_t index) const noexcept
    {
        return raw[index]->load(std::memory_order_relaxed);
    }
    const Kind kind;
    juce::AudioProcessorValueTreeState state;
    std::atomic<float> outputPeak{0}, gainReductionDb{0};

  protected:
    void meter(const juce::AudioBuffer<float> &buffer) noexcept;

  private:
    std::atomic<int> factoryProgram{0};
    std::array<std::atomic<float> *, pressMaxReductionIndex + 1> raw{};
};

std::unique_ptr<juce::AudioProcessor> makeInstrument(Kind);
std::unique_ptr<juce::AudioProcessor> makeEffect(Kind);
std::unique_ptr<juce::AudioProcessor> makeToneEffect(Kind);
} // namespace studio::devices
