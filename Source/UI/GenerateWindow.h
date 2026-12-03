#pragma once

#include "../AI/Lyria.h"
#include <juce_audio_utils/juce_audio_utils.h>
#include <memory>

namespace studio
{
class GeneratePanel;
class GenerateWindow final : public juce::DocumentWindow
{
  public:
    enum class Destination
    {
        playhead,
        selectedClip,
        loop,
        takeLane,sampler,fitLoop,fitSection,stereoTrack,measureQuality,levelTrack,fitMatchedSection,fitSongRange,fitInstrumentPart,
        selectedAudioTrack, chromaticSampler
    };
    using Place = std::function<juce::Result(const lyria::Take &, Destination)>;
    using PlaceTakeLayers = std::function<juce::Result(std::vector<lyria::Take>, std::function<void(juce::Result)>)>;
    using PlaceExcerpt = std::function<juce::Result(const lyria::Take&, const lyria::TakeExcerpt&, const juce::String& sectionId)>;
    using PlaceTimelineExcerpt = std::function<juce::Result(const lyria::Take&, const lyria::TakeExcerpt&,
                                                             double beat, const juce::String& trackId)>;
    using CompareTimelineExcerpt = std::function<juce::Result(const lyria::Take&, const lyria::TakeExcerpt&,
        double beat, const juce::String& trackId, std::function<bool()>, std::function<void(juce::String)>)>;
    using CompareSavedPartFits = std::function<juce::Result(const juce::File&, const juce::File&, const juce::String&,
                                                            std::function<bool()>, std::function<void(juce::String)>)>;
    struct Selection
    {
        juce::String name;
        juce::File source;
        double seconds = 0;
        juce::String trackId, clipId;
        double bpm=0, takeOffset=0, clipBeats=0;
        bool canHostTake = false;
        bool canHostTimeline = false;
        bool midi = false;
    };
    using PlaceClipExcerpt = std::function<juce::Result(const lyria::Take&, const lyria::TakeExcerpt&,
                                                        const Selection&, double localBeat)>;
    using PlaceFittedClipExcerpt = std::function<juce::Result(const lyria::Take&, const lyria::TakeExcerpt&,
                                                              const Selection&, juce::Range<double> localBeats)>;
    using CompareFittedClipExcerpt = std::function<juce::Result(const lyria::Take&, const lyria::TakeExcerpt&,
        const Selection&, juce::Range<double>, std::function<bool()>, std::function<void(juce::String)>)>;
    using SelectedClip = std::function<Selection(bool useLoop)>;
    using ScoreReader = std::function<juce::String(bool useLoop)>;
    using RhythmSelection = std::function<lyria::AudioClipSelection()>;
    using PlaceSectionCues = std::function<juce::Result(const lyria::Take&, const lyria::CueWarpReview&,
                                                        const std::vector<juce::int64>&, int cue,
                                                        std::function<void(juce::String)>)>;
    using CompareSectionCues = std::function<juce::Result(const lyria::Take&, const lyria::CueWarpReview&,
                                                          const std::vector<juce::int64>&, int cue, bool mix,
                                                          std::function<bool()>, std::function<void(juce::String)>)>;
    using AuditionSectionCue = std::function<juce::Result(const lyria::Take&, const lyria::CueWarpReview&,
                                                          const std::vector<juce::int64>&, int cue,
                                                          std::function<bool()>, std::function<void(juce::String)>)>;
    using CompareCueDrafts = std::function<juce::Result(const juce::File&, const juce::File&,
                                                       const juce::String& sectionId,
                                                       std::function<bool()>, std::function<void(juce::String)>)>;
    using Compare = std::function<void(const juce::File &, const juce::File &, bool preserveRelativeLevels)>;
    using CompareSavedTakes = std::function<juce::Result(const lyria::Take&, const lyria::Take&)>;
    using OpenTakeComparison = std::function<juce::Result(const juce::File&)>;
    using CompareAlternateParent = std::function<juce::Result(const lyria::Take&)>;
    using PlaceReviewedPart = std::function<juce::Result(const lyria::Take&, const lyria::InstrumentPartTarget&,
        const lyria::TakeExcerpt&, const juce::String& destinationTrack, std::shared_ptr<const lyria::PlacedInstrumentFit>,
        std::shared_ptr<const lyria::ComparedTake>)>;
    using CompareReviewedPart = std::function<juce::Result(const lyria::Take&, const lyria::InstrumentPartTarget&,
        const lyria::TakeExcerpt&, std::function<bool()>, std::function<void(juce::String)>,
        std::optional<lyria::ReviewedInstrumentPart>, const juce::String& destinationTrack,
        std::shared_ptr<const lyria::PlacedInstrumentFit>, std::shared_ptr<const lyria::ComparedTake>, bool surroundingBars)>;
    using PlayheadReader = std::function<double()>;
    using TakeGrooveCapture = std::function<juce::Result(const lyria::Take&, const lyria::TakeExcerpt&,
                                                        const lyria::TakeGrooveGrid&)>;
    using PlaceDraftCues = std::function<juce::Result(lyria::Brief&, const lyria::DraftCuePlacement&, int& added)>;
    using BuildPadKit = std::function<juce::Result(const std::vector<lyria::Take>&)>;
    using TakeTriggerReview = std::function<juce::Result(const lyria::Take&, const lyria::TakeExcerpt&, double startBeat)>;
    using ReviewAudioVariation = std::function<juce::Result(const lyria::Take&)>;
    using PlaceAudioVariation = std::function<juce::Result(const lyria::Take&, const lyria::TakeExcerpt&,
        const lyria::AudioVariationTarget&, juce::Range<double> clipLocalBeats, std::function<void(juce::String)>)>;
    using CompareAudioVariation = std::function<juce::Result(const lyria::Take&, const lyria::TakeExcerpt&,
        const lyria::AudioVariationTarget&, juce::Range<double> clipLocalBeats,
        std::function<bool()>, std::function<void(juce::String)>)>;
    GenerateWindow(const Session &, juce::AudioDeviceManager &, Place, SelectedClip, Compare = {},
                   std::function<bool()> beginAudition = {}, ScoreReader = {}, PlaceExcerpt = {},
                   PlaceClipExcerpt = {}, PlaceFittedClipExcerpt = {}, RhythmSelection = {}, PlaceSectionCues = {},
                   CompareSectionCues = {}, PlayheadReader = {}, TakeGrooveCapture = {}, PlaceDraftCues = {},
                   AuditionSectionCue = {}, CompareCueDrafts = {}, CompareSavedTakes = {}, OpenTakeComparison = {},
                   CompareAlternateParent = {}, PlaceReviewedPart = {}, CompareReviewedPart = {}, BuildPadKit = {},
                   TakeTriggerReview = {});
    void enableLiveGeneration();
    void setTakeDragStarted(std::function<void()>);
    void setTakeLayerPlacement(PlaceTakeLayers);
    enum class AudioReferenceScope { clip, trackLoop, clipLoop };
    void setAudioReferencePreparation(std::function<void(AudioReferenceScope)>);
    bool canAttachAudioReference() const;
    void showAudioReferenceStatus(const juce::String&, bool preparing = false);
    bool attachAudioReference(lyria::AudioReference, double bpm);
    void setAudioVariationReturn(ReviewAudioVariation, PlaceAudioVariation, CompareAudioVariation);
    void setFittedClipComparison(CompareFittedClipExcerpt);
    void setTakePitchReview(TakeTriggerReview);
    void setTimelineExcerptPlacement(PlaceTimelineExcerpt, CompareTimelineExcerpt = {});
    void setSavedPartFitComparison(CompareSavedPartFits);
    void reviewAudioVariation(const lyria::Take&, lyria::AudioVariationTarget);
    static const lyria::Take* draggedTake(const juce::var&);
    bool reviewTakeScore(const juce::String& text,const juce::String& name,double bpm);
    bool revealPlacedTake(const lyria::Take&);
    void reviewPlacedInstrumentFit(lyria::PlacedInstrumentFit);
    juce::Result reviewSavedAuditionFit(const lyria::ReviewedInstrumentPart&, const juce::String& destination,
                                      std::shared_ptr<const lyria::PlacedInstrumentFit>,
                                      std::shared_ptr<const lyria::ComparedTake>);
    juce::Result retargetSavedAuditionFit(lyria::ReusablePartFit, lyria::ComparedTake, const juce::String& reason);
    void finishPlacedInstrumentFit(const std::shared_ptr<const lyria::PlacedInstrumentFit>&, const juce::Result&);
    void reviewPlacedSectionFit(const lyria::Take&, lyria::CueWarpReview);
    void reviewComparedCueDraft(const lyria::Take&, lyria::CueWarpReview, const juce::String& name,
                                const juce::String& sectionId);
    enum class ExcerptOrigin { reference, qualityReport };
    juce::Result reviewComparedTake(const lyria::Take&, const lyria::TakeExcerpt&, const lyria::ComparedTake* audited,
                                    ExcerptOrigin = ExcerptOrigin::reference);
    void stopAudition();
    void showPlacementResult(const juce::String&);
    void refreshDraftCueBindings();
    ~GenerateWindow() override;
    void closeButtonPressed() override;
    void updateTempo(double);

  private:
    GeneratePanel *panel = nullptr;
};
} // namespace studio
