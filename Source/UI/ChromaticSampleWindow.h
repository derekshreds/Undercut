#pragma once

#include "SamplerSliceWindow.h"

namespace studio
{
class ChromaticSampleWindow final : public juce::DocumentWindow
{
  public:
    ChromaticSampleWindow(samplerConversion::Source, juce::AudioDeviceManager&, juce::Component&, SamplerSliceActions);
    ~ChromaticSampleWindow() override;
    void stopAudition();
    void closeButtonPressed() override;

  private:
    class Panel;
    Panel* panel = nullptr;
};
} // namespace studio
