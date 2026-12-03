#pragma once
#include "../Model/ProductionNotes.h"
#include <juce_gui_basics/juce_gui_basics.h>

namespace studio
{
struct ProductionNotesActions
{
    // Re-selecting the same chapter switches the monitored mix at the live playhead.
    std::function<juce::Result(const productionNotes::Chapter &, bool layersOnly)> play;
    std::function<void(bool resumePreviousPlayback)> finish;
    std::function<std::optional<double>()> position;
    std::function<juce::Result(const productionNotes::Chapter &)> showControl;
    std::function<juce::Result(productionNotes::Draft &)> openDraft;
    std::function<juce::Result(productionNotes::Draft &)> saveDraft;
    std::function<juce::Result(productionNotes::Chapter &)> captureChapter;
};
class ProductionNotesWindow final : public juce::DocumentWindow
{
  public:
    ProductionNotesWindow(const Session &, productionNotes::Guide, juce::Image artwork, juce::Component &owner,
                          ProductionNotesActions);
    ~ProductionNotesWindow() override;
    void stopPreview();
    bool hasPendingEdits() const;
    void confirmPendingEdits(std::function<void()> proceed, std::function<void()> dismissed = {});
    void closeButtonPressed() override;

  private:
    class Panel;
    Panel *panel = nullptr;
    juce::Component::SafePointer<juce::AlertWindow> editDecision;
};
} // namespace studio
