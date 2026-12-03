#pragma once
#include "../Model/SamplerConversion.h"
#include <juce_audio_utils/juce_audio_utils.h>

namespace studio
{
struct SamplerSliceActions
{
    std::function<bool()> beginAudition,canCommit;
    std::function<Session()> snapshot;
    std::function<std::uint64_t()> revision;
    std::function<void(Session,int)> install;
};
class SamplerSliceWindow final:public juce::DocumentWindow
{
public:
    SamplerSliceWindow(samplerConversion::Source,juce::AudioDeviceManager&,juce::Component&,SamplerSliceActions);
    ~SamplerSliceWindow() override;
    void stopAudition();
    void closeButtonPressed() override;
private:
    class Panel;Panel* panel=nullptr;
};
}
