#pragma once
#include "../Engine/ClipLevels.h"
#include <juce_audio_devices/juce_audio_devices.h>
#include <juce_gui_basics/juce_gui_basics.h>
namespace studio
{
class ClipLevelsWindow final : public juce::DocumentWindow
{
  public:
    ClipLevelsWindow(const Session &, int track, int clip, juce::AudioDeviceManager &, juce::Component &owner,
                     std::function<bool()> begin, std::function<juce::Result(const ClipGain &)> apply);
    void closeButtonPressed() override;
    void stopAudition();

  private:
    class Body;
    Body *panel = nullptr;
};
} // namespace studio
