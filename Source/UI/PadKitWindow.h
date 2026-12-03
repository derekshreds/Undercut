#pragma once

#include "SamplerSliceWindow.h"

namespace studio
{
class PadKitWindow final : public juce::DocumentWindow
{
  public:
    PadKitWindow(std::vector<samplerConversion::Source>, juce::AudioDeviceManager&, juce::Component&, SamplerSliceActions);
    ~PadKitWindow() override;
    void stopAudition();
    void closeButtonPressed() override;

  private:
    class Panel;
    Panel* panel = nullptr;
};
} // namespace studio
