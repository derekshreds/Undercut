#pragma once

#include "../Engine/ReferenceAudition.h"
#include <juce_audio_utils/juce_audio_utils.h>
#include <array>
#include <functional>
#include <memory>
#include <optional>
#include <vector>

namespace studio
{
class Engine;
class ReferencePanel;
class ReferenceWindow final : public juce::DocumentWindow
{
  public:
    using ReviewDraft = std::function<juce::Result(int side, std::function<bool()> current,
                                                   std::function<void(juce::String)> failed)>;
    using ReviewTake = std::function<juce::Result(int side, juce::Range<double> seconds, std::function<bool()> current,
                                                  std::function<void(juce::String)> failed)>;
    using PlaceTake = std::function<juce::Result(int side, juce::Range<double> seconds, std::function<bool()> current,
                                                 std::function<void(juce::Result)> done)>;
    struct TakeTrack
    {
        juce::String label;
        PlaceTake place;
    };
    using TakeTrackChoices = std::function<std::vector<TakeTrack>(bool inMix)>;
    struct TakeReview
    {
        ReviewTake open;
        std::array<juce::String, 2> labels;
        std::function<juce::Result(juce::Range<double>, std::function<void(juce::String)>)> saveComparison;
        std::optional<juce::Range<double>> savedRange;
        reference::FrameWindows windows;
        std::function<juce::Result(int)> applyEffect;
        PlaceTake place;
        PlaceTake attach;
        juce::String readySummary;
        juce::String partDestination;
        std::optional<std::array<bool, 2>> reviewSides;
        explicit operator bool() const { return bool(open); }
    };
    enum class CueReview { savedDrafts, replacement, version, audioComp, masterDelivery, instrumentPart, partAlternates, partRevision,
                           timelineExcerpt, savedFitAudition, sectionPlacement, savedCuePlacement };
    explicit ReferenceWindow(Engine &, std::function<bool()> beginAudition = {},
                             juce::File receiptDirectory = {}, std::function<void()> monitorChanged = {});
    ~ReferenceWindow() override;
    void setSources(const juce::File &a, const juce::File &b, std::shared_ptr<void> temporary = {},
                    bool preserveRelativeLevels = false, ReviewDraft = {}, CueReview = CueReview::savedDrafts,
                    TakeReview = {});
    void setTakeTrackChoices(TakeTrackChoices);
    std::function<void()> captureTakeComparisonForReturn();
    void setTakeComparisonReturn(std::function<juce::Result()>);
    void stopAudition();
    void closeButtonPressed() override;

  private:
    ReferencePanel *panel = nullptr;
};
} // namespace studio
