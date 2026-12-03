#pragma once

#include <array>
#include <atomic>
#include <cstdint>
#include <optional>
#include <juce_audio_processors/juce_audio_processors.h>

namespace studio
{
class VectorSynth final : public juce::AudioProcessor
{
  public:
    VectorSynth();
    ~VectorSynth() override;
    const juce::String getName() const override { return "Vector Poly"; }
    bool acceptsMidi() const override { return true; }
    bool supportsMPE() const override { return true; }
    bool producesMidi() const override { return false; }
    bool isMidiEffect() const override { return false; }
    bool isBusesLayoutSupported(const BusesLayout &) const override;
    void prepareToPlay(double sampleRate, int maximumBlockSize) override;
    void releaseResources() override;
    void reset() override;
    void processBlock(juce::AudioBuffer<float> &, juce::MidiBuffer &) override;
    double getTailLengthSeconds() const override;
    bool hasEditor() const override { return true; }
    juce::AudioProcessorEditor *createEditor() override;
    int getNumPrograms() override;
    int getCurrentProgram() override;
    void setCurrentProgram(int) override;
    const juce::String getProgramName(int) override;
    void changeProgramName(int, const juce::String &) override {}
    int factoryProgramCount() const;
    int currentFactoryProgram() const noexcept { return program.load(std::memory_order_relaxed); }
    juce::String factoryProgramName(int) const;
    void selectFactoryProgram(int);
    void getStateInformation(juce::MemoryBlock &) override;
    void setStateInformation(const void *, int) override;

    float outputPeak(int channel) const noexcept;
    float liveRippleOffset() const noexcept;
    int activeVoices() const noexcept;
    float routeActivity(int slot) const noexcept;
    void showRouteActivity(bool show) noexcept;
    int lastKeyLift() const noexcept;
    static constexpr int arpPatternSteps = 8;
    int arpStep() const noexcept;
    int arpNote() const noexcept;
    float arpTempo() const noexcept;
    struct ArpEvent
    {
        std::int64_t frame;
        int pitch, channel; // MIDI channel 1–16.
        float velocity;
        bool on;
    };
    struct ArpTrace
    {
        virtual ~ArpTrace() = default;
        virtual void arpEvent(const ArpEvent&) = 0;
    };
    // Borrowed by an offline graph between calls to processBlock. MIDI I/O stays unchanged.
    void setArpTrace(ArpTrace*) noexcept;
    bool keyDown(int note) const noexcept;
    void keyboardNote(int note, bool down, float velocity = .75f) noexcept;
    void setEditorOpen(bool open) noexcept;
    enum class MonitorLayer { mix, layerA, layerB };
    // The open editor can preview the current patch without writing its parameters.
    void setEditorMonitoring(MonitorLayer, bool mono) noexcept;
    struct LayerTone
    {
      private:
        friend class VectorSynth;
        LayerTone() = default;
        std::array<float, 43> values{};
    };
    enum class LayerTonePaste { unchanged, pasted, unisonLimited };
    std::optional<LayerTone> captureLayerTone(bool layerB) const;
    LayerTonePaste pasteLayerTone(bool layerB, const LayerTone&);
    bool wantsAudition() const noexcept;
    bool programIsEdited() const noexcept;
    using MacroNames = std::array<juce::String, 4>;
    MacroNames macroNames() const;
    void setMacroName(int index, const juce::String&);
    int activeComparisonSlot() const noexcept;
    void selectComparisonSlot(int slot);
    void copyComparisonToOtherSlot();
    bool hasMorphCorner(int corner) const noexcept;
    void captureMorphCorner(int corner);
    void clearMorphCorner(int corner);
    bool recallMorphCorner(int corner);
    juce::String morphCornerName(int corner) const;
    void nameMorphCorner(int corner,const juce::String&);
    float morphedValue(const juce::String& parameterId) const;
    juce::String morphCornerSummary(int corner) const;
    juce::AudioProcessorValueTreeState state;

  private:
    struct Dsp;
    std::unique_ptr<Dsp> dsp;
    std::atomic<int> program{0};
    std::atomic<unsigned> programRevision{0};
    std::atomic<bool> editorOpen{false};
};

std::unique_ptr<juce::AudioProcessor> createVectorSynth();
std::unique_ptr<juce::AudioProcessorEditor> makeVectorEditor(VectorSynth &);
} // namespace studio
