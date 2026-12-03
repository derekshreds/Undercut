#pragma once
#include "../Engine/Engine.h"
#include "Theme.h"

namespace studio
{
class ControlRoom final : public juce::DocumentWindow
{
  public:
    ControlRoom(Engine &, juce::Component &owner, std::function<void()> changed);
    void visibilityChanged() override;
    void closeButtonPressed() override
    {
        setVisible(false);
    }
};
juce::String monitorName(MonitorMode);
juce::String monitorBandName(MonitorBand);
void showMonitorOptions(juce::Component &, Engine &, std::function<void()> changed,
                        bool includeInput = true);
} // namespace studio
