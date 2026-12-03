#pragma once

#include <juce_audio_devices/juce_audio_devices.h>
#include <juce_gui_basics/juce_gui_basics.h>
#include <functional>
#include <vector>

namespace studio
{
class ExampleBrowser final : public juce::DocumentWindow
{
  public:
    struct Cue
    {
        juce::String name;
        double seconds = 0.;
    };
    struct Entry
    {
        juce::String name, details;
        juce::File preview;
        bool freshCopy = false;
        std::function<void()> open;
        std::vector<Cue> cues;
    };

    ExampleBrowser(std::vector<Entry>, juce::AudioDeviceManager&, std::function<bool()> beginAudition);
    ~ExampleBrowser() override;
    void stopAudition();
    void closeButtonPressed() override;

  private:
    class Panel;
    Panel* panel = nullptr;
};
} // namespace studio
