#pragma once
#include "../Model/Session.h"
#include <juce_audio_devices/juce_audio_devices.h>
#include <juce_gui_basics/juce_gui_basics.h>

namespace studio
{
class WarpPanel;
class WarpWindow final : public juce::DocumentWindow
{
  public:
    using Render = std::function<void(const Clip &, const juce::File &, std::function<void(juce::String)>)>;
    using Apply = std::function<juce::Result(const Clip &original, const Clip &edited)>;
    using AsyncApply = std::function<void(const Clip &, const Clip &, std::function<void(juce::Result)>)>;
    using Begin = std::function<bool()>;
    WarpWindow(const Session &, int track, int clip, juce::AudioDeviceManager &, Render, Apply, Begin = {});
    ~WarpWindow() override;
    bool setDraftClip(const Clip &);
    void setApplyAsync(AsyncApply, std::function<void()> onCancelApply = {});
    void setQuantizeAction(std::function<void()>);
    void stopPreview();
    void closeButtonPressed() override;

  private:
    WarpPanel *panel = nullptr;
};
} // namespace studio
