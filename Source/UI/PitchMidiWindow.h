#pragma once

#include "../Model/PitchMidi.h"
#include <juce_audio_utils/juce_audio_utils.h>

namespace studio
{
class PitchMidiPanel;
class PitchMidiWindow final : public juce::DocumentWindow
{
  public:
    using Begin = std::function<bool()>;
    using Create = std::function<juce::Result(const pitchMidi::Review&, const pitchMidi::Options&)>;
    using Preview = std::function<juce::Result(const pitchMidi::Review&, const pitchMidi::Options&, const juce::File&,
        std::shared_ptr<const std::atomic<bool>>, std::function<void(juce::String)>)>;
    PitchMidiWindow(const Session&, int track, int clip, juce::AudioDeviceManager&, juce::StringArray trackIds,
                    juce::StringArray trackNames, int selectedTrack, bool canMuteSource, Begin, Create, Preview);
    ~PitchMidiWindow() override;
    void closeButtonPressed() override;
    void stopPreview();

  private:
    PitchMidiPanel* panel = nullptr;
};
}
