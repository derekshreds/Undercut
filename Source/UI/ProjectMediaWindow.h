#pragma once
#include "../Engine/Engine.h"
#include <functional>
#include <juce_gui_basics/juce_gui_basics.h>
#include <memory>

namespace studio
{
struct ProjectMediaActions
{
    // Evaluated on the message thread. Change the revision whenever the open project or its assets change.
    std::function<std::uint64_t()> revision;
    std::function<std::vector<ProjectDevice>()> devices;
    std::function<void()> scanDevices, retryDevices, createSnapshot, createArchive, restoreArchive;
    std::function<void(const juce::String &instanceId)> chooseDevice;
    std::function<bool()> beginAudition;
    std::function<void()> repaired;
    std::function<void(const juce::File &manifest)> openRecovered;
};
class ProjectMediaWindow final : public juce::DocumentWindow
{
  public:
    ProjectMediaWindow(Session &, juce::Component &owner, juce::AudioDeviceManager &, ProjectMediaActions);
    ~ProjectMediaWindow() override;
    void refresh();
    // Invalidate immediately before replacing the session or editing its media references.
    void projectChanged();
    void stopAudition();
    void closeButtonPressed() override;

  private:
    class Panel;
    Panel *panel = nullptr;
};
} // namespace studio
