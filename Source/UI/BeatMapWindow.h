#pragma once
#include "../Model/BeatMapping.h"
#include <juce_audio_devices/juce_audio_devices.h>
#include <juce_gui_basics/juce_gui_basics.h>
#include <optional>

namespace studio
{
class BeatMapPanel;
class BeatMapWindow final : public juce::DocumentWindow
{
  public:
    using Render = std::function<void(const juce::File &, std::function<void(juce::String)>)>;
    using Apply = std::function<juce::Result(const beatmap::Analysis &)>;
    using Quantize = std::function<juce::Result(const beatmap::Analysis&,const Clip&)>;
    using Capture = std::function<juce::Result(const beatmap::Analysis &, int firstBar, int bars, const juce::String &)>;
    using Begin = std::function<bool()>;
    struct TriggerTarget
    {
        juce::StringArray trackIds, trackNames;
        int selectedTrack = 0;
        std::function<juce::Result(const beatmap::Analysis&, const beatmap::TriggerOptions&)> create;
    };
    BeatMapWindow(const Session &, int track, int clip, juce::AudioDeviceManager &, Render, Apply, Begin = {},
                  Quantize = {}, Capture = {}, std::optional<TriggerTarget> = {});
    ~BeatMapWindow() override;
    void stopPreview();
    void closeButtonPressed() override;

  private:
    BeatMapPanel *panel = nullptr;
};
} // namespace studio
