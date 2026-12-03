#pragma once
#include "Theme.h"
#include "../Model/FreezeHistory.h"

namespace studio
{
class FreezeHistoryWindow final : public juce::DocumentWindow
{
  public:
    struct Actions
    {
        std::function<void(const freeze::Print &)> activate, keep, reveal, recover;
        std::function<void(const freeze::Print &, const freeze::Print &, int outputBus)> compare;
    };
    FreezeHistoryWindow(juce::String trackName, std::vector<freeze::Print>, juce::String active, Actions,
                        juce::Component &);
    void closeButtonPressed() override
    {
        setVisible(false);
    }
};
} // namespace studio
