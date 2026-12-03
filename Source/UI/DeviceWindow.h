#pragma once
#include "Theme.h"
#include <juce_audio_processors/juce_audio_processors.h>

namespace studio
{
class DeviceWindow final : public juce::DocumentWindow
{
  public:
    struct Actions
    {
        std::function<void()> close, learn, write, browse, presets;
        std::function<void(bool)> latch;
        std::function<void(int)> selectMidiTarget;
        std::function<void()> learnCC, unmap;
        juce::String keySource;
        std::function<void(juce::Component&)> chooseKey;
    };
    DeviceWindow(const juce::String &, std::unique_ptr<juce::AudioProcessorEditor>, Actions);
    ~DeviceWindow() override;
    void closeButtonPressed() override;
    void setAutomationState(bool learning, bool writing, bool latch, const juce::String &parameter);

    void setControllerTargets(const juce::StringArray &, const juce::Array<int> &ids);
    void setControllerState(int targetIndex, bool learning, bool mapped, const juce::String &status);

  private:
    class Frame;
    Frame *frame = nullptr;
    std::function<void()> closeAction;
};
} // namespace studio
