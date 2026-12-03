#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

namespace studio
{
class Engine;

class AudioPerformanceWindow final : public juce::DocumentWindow
{
  public:
    AudioPerformanceWindow(Engine &, juce::Component &owner, std::function<juce::File()> reportDirectory);
    void visibilityChanged() override;
    void closeButtonPressed() override { setVisible(false); }
};
} // namespace studio
