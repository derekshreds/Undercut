#pragma once
#include "SpectralMonitor.h"
#include "SpectralTypes.h"

#include <juce_audio_processors/juce_audio_processors.h>
#include "SpectralAnalyser.h"
#include <array>
#include <atomic>
#include <memory>

namespace studio
{
std::unique_ptr<juce::AudioProcessor> createParametricEQ();

namespace spectral
{
juce::String parameterID(int band, const char* control);
juce::StringArray shapeNames();
juce::StringArray placementNames();
Band defaultBand(int band);
float responseDb(const Band& band, double frequency, double sampleRate) noexcept;
// Direct transfer on each axis of a stereo pair, measured in L/R or M/S basis.
std::array<float, 2> stereoResponseDb(const std::array<Band, bandCount>&, double frequency, double sampleRate, bool midSide, bool linearPhase=false) noexcept;

// Editor preview of the finite, windowed FIR around the sub-bass region.
std::array<float, 2> linearCurveDb(const std::array<Band, bandCount>&, double frequency, double sampleRate,
                                   bool midSide, int latencySamples, int taps) noexcept;

struct EditorView
{
    int range = 4, channel = 1, traces = 2, selected = 3, width = 960, height = 600;
    bool dynamics = false;
};

class Processor final : public juce::AudioProcessor, private juce::AudioProcessorValueTreeState::Listener, private juce::AsyncUpdater
{
public:
    Processor();
    ~Processor() override;
    void prepareToPlay(double sampleRate, int maxBlock) override;
    void releaseResources() override {}
    void reset() override;
    void processBlock(juce::AudioBuffer<float>&, juce::MidiBuffer&) override;
    void processBlockBypassed(juce::AudioBuffer<float>&, juce::MidiBuffer&) override;
    bool linearPhaseEnabled() const noexcept;
    bool frequencyProcessingEnabled() const noexcept;
    int frequencyLatencySamples() const noexcept;
    void requestMotionBand(int) noexcept;
    bool readMotionFrame(SpectralMotionFrame&) const noexcept;
    int linearPhaseTaps() const noexcept;
    size_t linearActiveBytes() const noexcept;
    int linearPhaseHop() const noexcept;
    int linearAutomationHop() const noexcept;
    unsigned lateLinearKernels() const noexcept;
    bool isBusesLayoutSupported(const BusesLayout&) const override;
    const juce::String getName() const override { return "Spectral EQ"; }
    bool acceptsMidi() const override { return false; }
    bool producesMidi() const override { return false; }
    bool isMidiEffect() const override { return false; }
    double getTailLengthSeconds() const override;
    int getNumPrograms() override;
    int programFocus() const noexcept;
    std::vector<float> factoryValues(int programIndex) const;
    int getCurrentProgram() override { return program.load(std::memory_order_relaxed); }
    void setCurrentProgram(int) override;
    const juce::String getProgramName(int) override;
    void changeProgramName(int, const juce::String&) override {}
    bool hasEditor() const override { return true; }
    juce::AudioProcessorEditor* createEditor() override;
    void getStateInformation(juce::MemoryBlock&) override;
    void setStateInformation(const void*, int) override;

    Band band(int index) const noexcept;
    float trimDb() const noexcept;
    float gainMotion(int band) const noexcept;
    float detectorDb(int band) const noexcept;
    int externalChannels() const noexcept;
    double currentRate() const noexcept;
    void setMonitor(MonitorMode mode,int band=0) noexcept;
    MonitorMode monitorMode() const noexcept;
    int monitorBand() const noexcept;
    void enableAnalyser(bool);
    void releaseAnalyser();
    bool takeSpectrum(SpectrumFrame&);

    EditorView editorView() const;
    void rememberEditorView(EditorView);
    unsigned viewRestoreCount() const noexcept { return restoredViews.load(std::memory_order_acquire); }

    juce::AudioProcessorValueTreeState parameters;

private:
    void parameterChanged(const juce::String&,float) override;
    void handleAsyncUpdate() override;
    void publishPhaseMode();
    void processAudio(juce::AudioBuffer<float>&,bool bypass);
    struct Impl;
    std::unique_ptr<Impl> impl;
    std::atomic<int> program { 0 };
    mutable juce::CriticalSection viewLock;
    EditorView savedView;
    std::atomic<unsigned> restoredViews { 0 };
};
}
}
