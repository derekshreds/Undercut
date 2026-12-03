#pragma once
#include "../Model/SectionEdit.h"
#include "../Model/SectionMarkers.h"
#include <functional>
#include <juce_audio_devices/juce_audio_devices.h>
#include <juce_gui_basics/juce_gui_basics.h>
#include <memory>

namespace studio
{
struct SongSectionActions
{
    std::function<void()> changed, exportSections;
    std::function<void(bool)> undo;
    std::function<void(double)> seek;
    std::function<void(juce::Range<double>)> loop;
    std::function<bool()> canEdit, beginPreview;
    std::function<bool()> canMoveSectionHere;
    std::function<void(const juce::String&, SectionMove, std::function<void(juce::Result)>)> moveSectionHere;
    std::function<double()> position;
    std::function<std::uint64_t()> revision;
    std::function<int()> selectedTrack;
    std::function<Session()> snapshot;
    std::function<void(Session, const juce::File &, std::function<void(juce::String)>)> renderPreview;
    std::function<void(const juce::File &)> openVersion;
};
class SongSectionsWindow final : public juce::DocumentWindow
{
  public:
    SongSectionsWindow(Session &, juce::Component &owner, juce::AudioDeviceManager &, SongSectionActions);
    ~SongSectionsWindow() override;
    void refresh();
    void select(const juce::String &sectionId);
    void stopPreview();
    void closeButtonPressed() override;

  private:
    class Panel;
    Panel *panel = nullptr;
};
} // namespace studio
