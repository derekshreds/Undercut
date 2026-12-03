#pragma once
#include "RiderKernel.h"
#include <juce_audio_processors/juce_audio_processors.h>
#include <array>
#include <atomic>

namespace studio::rider
{
class Processor final : public juce::AudioProcessor
{
  public:
    Processor();
    const juce::String getName() const override
    {
        return "Tide Rider";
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
    void releaseResources() override {}
    void reset() override;
    void processBlock(juce::AudioBuffer<float> &, juce::MidiBuffer &) override;
    double getTailLengthSeconds() const override
    {
        return 0.;
    }
    int getNumPrograms() override;
    int getCurrentProgram() override
    {
        return program.load();
    }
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
    juce::AudioProcessorValueTreeState state;
    Reading meters() const noexcept;
    struct History
    {
        std::array<Reading, 200> samples{};
        int count = 0;
    };
    bool readHistory(History &) const noexcept;
    Settings settings() const noexcept;

  private:
    Kernel kernel;
    std::atomic<int> program{0}, activity{0};
    std::array<std::atomic<float> *, 10> raw{};
    std::array<std::atomic<float>, 5> published{};
    struct Bin
    {
        std::array<std::atomic<float>, 5> values{};
        std::atomic<int> flags{0};
        std::atomic<std::uint64_t> serial{0};
    };
    std::array<Bin, 200> history{};
    std::atomic<std::uint64_t> written{0}, resetAt{0};
    int intervals = 0;
    void retain(const Reading &) noexcept;
};
juce::AudioProcessorEditor *makeEditor(Processor &);
} // namespace studio::rider
