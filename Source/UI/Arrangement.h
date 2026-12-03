#pragma once

#include "../Model/ClipBatch.h"
#include "FreezeControls.h"
#include "ClipGainCommands.h"

#include "../Model/Session.h"
#include "../Model/SendThrows.h"
#include <juce_gui_basics/juce_gui_basics.h>
#include <bitset>
#include <functional>
#include <cstdint>
#include <memory>
#include <optional>

namespace juce { class AudioDeviceManager; }

namespace studio
{
namespace lyria { struct Take; }
namespace automation { struct CurvePreview; }
enum class AudioCompContext;
class Arrangement final : public juce::Component
{
public:
    explicit Arrangement(Session&);
    ~Arrangement() override;
    FreezeCommand onFreeze;
    std::function<void(const juce::String& sectionId)> onManageSections;
    std::function<void()> onSectionsChanged;
    ClipGainEditCallback onClipGainEdit;
    ClipGainCrossfadeCallback onCrossfadeClips;
    std::function<void(Session, bool prepareWarp, std::function<void(juce::Result)>, bool includeTrackAutomation)>
        onCommitClipBatch;
    std::function<void(const juce::String&)> onClipBatchMessage;
    std::function<void()> onWriteSendThrow;
    std::function<void(std::vector<sendThrows::Window>)> onWriteNoteSendThrow;
    std::function<void()> onClipGroupsChanged;
    std::function<void(clipBatch::Print, clipBatch::Selection, clipBatch::PrintComplete)> onPrintClips;
    std::function<void(const juce::String& trackId,const juce::String& clipId)> onNormalizeClip;
    ClipGainSourceRender onRenderClipGainSource;
    void editClipGain(int track=-1,int clip=-1);
    void cancelClipGainPreview();
    void setFreezeProgress(int track, double proportion);

    std::function<void(const juce::String&)> onMidiPerformanceChange;
    std::function<void(const juce::String& trackId,const juce::String& clipId)> onImportMidiTake;
    std::function<void(const juce::String& trackId,const juce::String& clipId)> onPrintVectorArpeggio;
    std::function<void(const juce::String& trackId,const juce::String& clipId)> onPrintChannel;
    std::function<juce::Result(const juce::String& trackId,const juce::String& clipId,const juce::String& takeId,double absoluteBeat)> onAuditionMidiTake;
    std::function<void()> onStopMidiTakeAudition;
    std::function<bool()> isMidiTakeAuditioning;
    std::function<void(const juce::String& trackId,const juce::String& clipId,const juce::String& firstTakeId,const juce::String& secondTakeId)> onCompareMidiTakes;
    std::function<void(const juce::String& trackId, const juce::String& clipId, const juce::String& takeId,
                       juce::Range<double> clipBeats, AudioCompContext)> onCompareMidiRange;
    std::function<void(const juce::String& trackId,const juce::String& clipId,const juce::String& takeId)> onGuideMidiTake,onExportMidiTake;
    std::function<void()> onChange, onMixChange, onSelectionChange, onAddTrack, onToggleTransport;
    std::function<void(double)> onSeek, onPlayTakeComp;
    std::function<void(const juce::String& trackId, const juce::String& clipId, const juce::String& takeId,
                       juce::Range<double> clipBeats, AudioCompContext)> onCompareAudioTakes;
    std::function<void(const juce::String& trackId, const juce::String& clipId, const juce::String& takeId)> onRevealAudioTakeLane;
    std::function<bool()> canEditTakes, isTakeCompPlaying;
    std::function<juce::AudioDeviceManager*()> onBeginTakeAudition;
    std::function<std::uint64_t(const juce::String& trackId, int pitch, int channel, float velocity)> onAuditionNote;
    std::function<void(std::uint64_t)> onReleaseAudition;
    std::function<std::bitset<128>(int channel)> readLiveMidiKeys;
    std::function<void(bool redo)> onUndoRedo;
    std::function<void(bool, std::optional<juce::Range<double>>)> onRangePreview;
    std::function<void()> onRangeChange, onTrackViewChange, onSnapChange;
    std::function<void()> onGroupFoldChanged;
    std::function<void()> onChooseAutomationTarget, onParameterAutomationChange;
    std::function<void(const automation::CurvePreview*)> onAutomationPreview;
    std::function<juce::String(float)> formatAutomationValue;
    std::function<juce::Result(const ParameterLane&,const juce::String&,float&)> parseAutomationValue;

    std::function<void(int)> onInstrumentOutputs,onShowInstrumentSource;
    std::function<void(const juce::String& trackId, bool includePerformance)> onDuplicateTrack;
    std::function<void(const juce::String& trackId, const juce::String& beforeId)> onMoveTrack;
    std::function<bool()> canMoveTracks;
    std::function<void(int)> onChooseAudioInput;
    std::function<void()> onConductorChange,onMapBeats,onEditWarp,onSampleClip,onChromaticSample,onPadKitFromClips;
    std::function<bool(const Clip&)> hasSavedCueFit;
    std::function<bool(const Clip&)> hasSavedSingleCueFit;
    std::function<void(const juce::String&, const juce::String&)> onReviseCueFit;
    std::function<bool(const Clip&)> hasPlacedTakeSource;
    std::function<void(const juce::String&, const juce::String&)> onRevealPlacedTake;
    std::function<bool(const Clip&)> hasPlacedInstrumentFit;
    std::function<void(const juce::String&, const juce::String&)> onReviewPlacedInstrumentFit;
    std::function<void()> onCaptureAudioGroove;
    std::function<void()> onCreateAudioTriggers;
    std::function<void()> onCreatePitchedMidi;
    std::function<void(const juce::String&, const juce::String&)> onDraftAudioVariation;
    std::function<juce::Result(const lyria::Take&, double beat, const juce::String& trackId)> onDropGeneratedTake;
    struct FileDropLocation
    {
        double beat;
        juce::String trackId, issue;
    };
    std::optional<FileDropLocation> externalAudioDrop(juce::Point<int>, double duration, bool showPreview,
                                                        int count = 1);
    std::optional<FileDropLocation> externalMidiDrop(juce::Point<int>, bool showPreview, int count = 1);
    void clearAudioDropPreview();
    std::function<void(int,int,const Clip&,const Clip&)> onStretchClip;
    std::function<bool()> canEditConductor;
    void setConductorVisible(bool);
    bool conductorVisible() const;
    void editMeterAt(double beat);
    int selectedTrack() const;
    int selectedClipIndex() const;
    clipBatch::Address trackOrderFocus() const;
    void refreshTrackOrder(const clipBatch::Address& focus);
    juce::Range<double> selectedClipSpan() const;
    std::vector<sendThrows::Window> selectedSendThrowWindows() const;
    std::vector<std::pair<int, int>> selectedAudioClips() const;
    void selectTrack(int);
    void revealClip(int trackIndex, int clipIndex);
    void refresh();
    bool cancelRangeDrag();
    void setPlayhead(double beat);
    void refreshLiveMidiKeys();
    void setAutomationVisible(bool);
    void setAutomationTarget(int trackIndex, const juce::String& laneId);
    void editMidi();
    bool openMidiNotesInRange(int trackIndex, juce::Range<double> projectBeats);
    void editMidiTakes(int track=-1,int clip=-1,const juce::String& takeId={});
    void editTakes();
    void editTakes(int trackIndex, int clipIndex, const juce::String& selectedTakeId = {});
    void stopTakeAudition();
    void fitSong();
    void zoomToSelectedClip();
    void setPixelsPerBeat(float);
    float pixelsPerBeat() const;
    void resized() override;
    void visibilityChanged() override;

private:
    class Canvas;
    std::unique_ptr<Canvas> canvas;
};
}
