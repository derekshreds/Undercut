#pragma once
#include "../Engine/RenderAnalysis.h"
#include "Arrangement.h"
#include "../Model/FreezeHistory.h"
#include "../Model/StemImport.h"
#include "AutomationPunch.h"
#include "BeatMapWindow.h"
#include "ChannelOutput.h"
#include "DeviceWindow.h"
#include "GenerateWindow.h"
#include "Mixer.h"
#include "SendEditor.h"
#include "Rack.h"
#include "ReferenceWindow.h"
#include "SessionOverview.h"
#include "TransportClock.h"
#include "ProductionGuideButton.h"
#include <deque>
#include <juce_audio_utils/juce_audio_utils.h>
#include <map>

namespace studio
{
enum class Example;
struct MidiFileImport;
struct SamplerSliceActions;
struct MidiCompBaseline;
struct SavedPartPair;
struct ComparisonFileStamp;
enum class LoopTimeEdit;
namespace samplerConversion {struct Source;}
namespace effectComparisonArchive {struct Entry;}
namespace trackPrint {class Job;}
class Studio final : public juce::Component, public juce::FileDragAndDropTarget, private juce::Timer
{
  public:
    explicit Studio(const juce::File &initialFile = {}, const juce::File &previewDirectory = {});
    ~Studio() override;
    void paint(juce::Graphics &) override;
    void resized() override;
    void paintOverChildren(juce::Graphics &) override;
    bool keyPressed(const juce::KeyPress &) override;
    bool isInterestedInFileDrag(const juce::StringArray &) override;
    void fileDragEnter(const juce::StringArray&, int x, int y) override;
    void fileDragMove(const juce::StringArray&, int x, int y) override;
    void fileDragExit(const juce::StringArray&) override;
    void filesDropped(const juce::StringArray &, int, int) override;
    void requestQuit();
    void requestOpen(const juce::File &);

  private:
    void timerCallback() override;
    struct Recovery;
    std::shared_ptr<Recovery> recovery;
    void beginRecovery();
    void serviceRecovery();
    bool canReviewRecovery() const;
    void reviewRecovery();
    void retireRecovery(bool afterSave);
    void markRecoveryDiscard();
    void sync(bool topology = true);
    void checkpoint();
    void checkpointMix();
    void commitClipBatch(Session, bool prepareWarp, std::function<void(juce::Result)>,
                         bool includeTrackAutomation = false, std::function<juce::Result()> verify = {});
    void commitClipBatch(Session, bool prepareWarp, std::function<void(juce::Result)>,
                         bool includeTrackAutomation, std::function<juce::Result()> verify, bool preservePlayback);
    void printClips(clipBatch::Print, clipBatch::Selection, clipBatch::PrintComplete);
    void setupTrackPrint();
    void openTrackPrint(const juce::String &trackId, const juce::String &clipId);
    void printLoopMixToTrack();
    void runTrackPrint(std::shared_ptr<trackPrint::Job>);
    std::shared_ptr<std::atomic<bool>> clipPrintCancel;
    void checkpoint(const juce::String& midiTrackId);
    void undo(bool redo = false);
    void select(int);
    void notify(const juce::String &);
    void showProblem(const juce::String &);
    void projectMenu();
    void browseExamples();
    void openFactoryExample(Example);
    std::unique_ptr<class ExampleBrowser> exampleBrowser;
    void versionMenu();
    void compareProjectVersion(const juce::File&);
    void channelRackMenu();
    void showSongSections(const juce::String& sectionId = {});
    void publishLoopTime(bool repeat);
    bool canEditLoopTimeHere() const;
    void editLoopTimeHere(LoopTimeEdit);
    void sectionMarkersChanged();
    bool undoSongSections(bool redo);
    void exportSections();
    void exportArrangementMidi(bool loopRange);
    std::unique_ptr<class SongSectionsWindow> sectionWindow;
    void showSampler(samplerConversion::Source, bool chromatic = false);
    SamplerSliceActions samplerBuildActions(std::function<void()> dismiss, juce::String finished);
    juce::Result showPadKit(std::vector<samplerConversion::Source>);
    void padKitFromClips();
    juce::Result padKitFromTakes(const std::vector<lyria::Take>&);
    void sliceSelection(bool chromatic = false);
    juce::Result sliceTake(const lyria::Take&, bool chromatic = false);
    std::unique_ptr<class SamplerSliceWindow> samplerWindow;
    std::unique_ptr<class ChromaticSampleWindow> chromaticSampleWindow;
    std::unique_ptr<class PadKitWindow> padKitWindow;
    void showProductionNotes();
    std::unique_ptr<class ProductionNotesWindow> productionNotesWindow;
    void setupInstrumentOutputs();
    void showInstrumentOutputs(int track);
    void replaceTrackInstrument(const juce::String& trackId, PluginSlot);
    void removeTrackWithOutputs(const juce::String& trackId);
    void duplicateTrack(const juce::String& trackId, bool includePerformance);
    bool canMoveTracks() const;
    void groupMixerOutputs(const juce::StringArray& sources);
    void routeMixerOutputs(const juce::StringArray& sources, const juce::String& destination,
                           std::optional<juce::String> groupName = {});
    void moveTrack(const juce::String& trackId, const juce::String& beforeId);
    bool canEditInstrumentOutputs() const;
    juce::Result installInstrumentOutputEdit(Session before, Session next,
                                              const juce::String& selectId, bool strict = true);
    std::unique_ptr<class InstrumentOutputsWindow> instrumentOutputsWindow;
    void showProjectMedia();
    void revealGeneratedClip(int trackIndex, int clipIndex);
    juce::Result placeTakeLayers(std::vector<lyria::Take>, std::function<void(juce::Result)>);
    void renameProject();
    void saveProjectAs();
    void saveProjectCopy(const juce::String& name, const juce::File& folder);
    void exportPortableProject();
    void restorePortableProject();
    void unpackPortableProject(const juce::File& archive, const juce::File& parent);
    void restoreReviewedPortableProject(const juce::File& archive, const juce::File& parent, const ComparisonFileStamp&,
                                        bool allowUnavailableMedia);
    std::unique_ptr<class ProjectMediaWindow> mediaWindow;
    void settingsMenu();
    void freezeAction(int track,int prefix,FreezeAction);
    void nextFreeze();
    void freezeFeedback();
    void stopFreezing();
    bool bakedDevice(int track,int slot) const;
    void installTrackState(Session,int,bool);
    void keepFreezePrint(const freeze::Print&);
    void openFreezeHistory(const juce::String&);
    juce::String freezeInProgress;
    int printingInsertCount=0;
    std::deque<std::pair<juce::String,int>> freezeQueue;
    std::uint64_t freezeGeneration=0,freezeHistoryRevision=0;
    std::unique_ptr<class FreezeHistoryWindow> freezeHistoryWindow;
    void showLatencyDesk();
    void showAudioPerformance();
    void openControlRoom();
    void updateMonitorButton();
    void stopFileAudition();
    void setupClipLevels();
    void openClipLevels(const juce::String&,const juce::String&);
    juce::Result changeClipGain(const juce::String&,const std::vector<ClipGainEdit>&,ClipGainPhase);
    juce::Result crossfadeClips(const juce::String&,const juce::String&,const juce::String&,double,FadeLaw,bool);
    bool undoClipGain(bool);
    std::unique_ptr<class ClipLevelsWindow> levelWindow;
    std::unique_ptr<juce::ThreadPool> gainSourceWorkers;
    std::shared_ptr<std::atomic<bool>> gainSourceCancel;
    juce::Result placeLevelTake(const lyria::Take&);
    juce::Result placeStereoTake(const lyria::Take&);
    friend void checkSpatialTake();
    void exportMenu();
    void exportDelivery(bool loop);
    struct DeliveryAuditionContext;
    void showDeliveryTargets(bool loop, const masterDelivery::Settings&,
                             std::shared_ptr<DeliveryAuditionContext> = {}, std::function<bool()> = {},
                             std::function<void(juce::String)> = {});
    void auditionDelivery(bool loop, const masterDelivery::Settings&, std::shared_ptr<DeliveryAuditionContext>,
                          std::function<bool()>, std::function<void(juce::String)>);
    bool deliveryAuditionCurrent(const DeliveryAuditionContext&) const;
    void exportMasterVariants(bool loop);
    void compareMastering(bool loop);
    void analyseFile(const juce::File &file = {}, AnalysisLayoutHint hint = AnalysisLayoutHint::declared,
                     std::optional<lyria::Take> originalTake = {});
    void trackMenu();
    void chooseAudioInput(int track);
    void returnMenu();
    void addReturn(sendsUI::ReturnEffect);
    void newGroup(juce::String sourceId = {});
    void editGroupInputs(int, juce::Rectangle<int>);
    void openSends(int sourceIndex);
    void openSharedSend(const juce::StringArray& sources);
    void openSendThrow(std::vector<sendThrows::Window>, bool fromNotes);
    void updateSendWindow();
    enum class DevicePicker
    {
        instrument,
        insert,
        post
    };
    void effectMenu(DevicePicker);
    void checkpointDeviceEdit(const juce::String& error);
    void slotMenu(int);
    void addCopyEffectMenu(juce::PopupMenu&, int track, int slot);
    void copyEffectTo(const juce::String& source, const juce::String& instance, const juce::String& destination, bool post);
    void addCopyChannelEffectsMenu(juce::PopupMenu&, int track);
    void copyChannelEffectsTo(const juce::String& source, const juce::String& destination);
    void addBypassChannelEffectsMenu(juce::PopupMenu&, int track);
    void editRackDevice(int, std::optional<Rack::DropLocation>);
    void sidechainMenu(int);
    void sidechainMenu(int track, int slot, juce::Component& anchor);
    enum class DeviceSettingsAction { store, swap, compareChannel, compareMix, clear };
    void deviceSettingsAction(int slot, DeviceSettingsAction);
    void effectComparisonMenu();
    juce::Result installEffectSettings(Session next);
    juce::Result applyEffectComparison(const effectComparisonArchive::Entry&, int side);
    void bypass(int slot);
    enum class MixerMode
    {
        hidden,
        docked,
        expanded
    };
    void setMixerMode(MixerMode);
    void openGenerator();
    void draftAudioVariation(GenerateWindow::AudioReferenceScope, const juce::String& trackId = {}, const juce::String& clipId = {});
    std::uint64_t variationRenderRevision = 0;
    std::shared_ptr<std::atomic<bool>> variationRenderActive;
    std::uint64_t variationReviewRevision = 0;
    juce::Result openAudioVariationReturn(const lyria::Take&);
    juce::Result validateVariationTarget(const lyria::AudioVariationTarget&, int& track, int& clip);
    juce::Result placeAudioVariation(const lyria::Take&, const lyria::TakeExcerpt&, const lyria::AudioVariationTarget&,
                                    juce::Range<double> clipLocalBeats, std::function<void(juce::String)> done);
    juce::Result compareAudioVariation(const lyria::Take&, const lyria::TakeExcerpt&, const lyria::AudioVariationTarget&,
                                      juce::Range<double> clipLocalBeats, std::function<bool()> current,
                                      std::function<void(juce::String)> done);
    juce::Result compareFittedTakeMix(const lyria::Take&, const lyria::TakeExcerpt&, juce::Range<double> clipLocalBeats,
                                    std::optional<lyria::AudioVariationTarget>, const juce::String& trackId,
                                    const juce::String& clipId, std::function<bool()>, std::function<void(juce::String)>);
    juce::Result compareTimelineExcerpt(const lyria::Take&, const lyria::TakeExcerpt&, double beat,
                                       const juce::String& destination, std::function<bool()> current,
                                       std::function<void(juce::String)> done);
    juce::Result compareTimelineExcerpt(const lyria::Take&, const lyria::TakeExcerpt&, double beat,
                                       const juce::String& destination, std::function<bool()> current,
                                       std::function<void(juce::String)> done, std::function<juce::Result()> referenceInputs);
    juce::Result queueFittedCompLane(lyria::FittedCompPlan,
                                    std::function<void(juce::String)> done = {}, std::function<juce::Result()> verify = {});
    void importConductorFile(bool newProject);
    void exportConductorFile(bool loop);
    enum class TimingDesk { map, quantize, capture, triggers };
    void openBeatMapper(TimingDesk = TimingDesk::map, int track = -1, int clip = -1);
    juce::Result openTakeGrooveCapture(const lyria::Take&, const lyria::TakeExcerpt&, const lyria::TakeGrooveGrid&);
    juce::Result openTakeTriggerReview(const lyria::Take&, const lyria::TakeExcerpt&, double startBeat);
    juce::Result openTakePitchReview(const lyria::Take&, const lyria::TakeExcerpt&, double startBeat);
    void openPitchedMidi();
    void showPitchedMidi(const Session&, int track, int clip, std::shared_ptr<const Session> takeReference = {});
    BeatMapWindow::TriggerTarget midiTriggerTarget(std::shared_ptr<const Session> takeReference = {});
    void openWarpEditor(int track,int clip,const Clip* proposal=nullptr);
    bool beginClipPreview();
    juce::Result fitGeneratedTake(const lyria::Take&, juce::Range<double>, const lyria::TakeExcerpt* = nullptr);
    juce::Result placeReviewedInstrumentPart(const lyria::Take&, const lyria::InstrumentPartTarget&,
        const lyria::TakeExcerpt&, const juce::String& destinationTrack, std::shared_ptr<const lyria::PlacedInstrumentFit>,
        std::shared_ptr<const lyria::ComparedTake>);
    juce::Result compareReviewedInstrumentPart(const lyria::Take&, const lyria::InstrumentPartTarget&,
        const lyria::TakeExcerpt&, std::function<bool()>, std::function<void(juce::String)>,
        std::optional<lyria::ReviewedInstrumentPart>, const juce::String& destinationTrack,
        std::shared_ptr<const lyria::PlacedInstrumentFit>, std::shared_ptr<const lyria::ComparedTake>,
        std::shared_ptr<const SavedPartPair> saved = {}, bool surroundingBars = false);
    juce::Result compareSavedPartFits(const juce::File&, const juce::File&, const juce::String& destinationTrack,
                                    std::function<bool()>, std::function<void(juce::String)>);
    juce::Result fitGeneratedCues(const lyria::Take&, const lyria::CueWarpReview&, const std::vector<juce::int64>&,
                                  int selectedCue, std::function<void(juce::String)>);
    juce::Result placeSectionClips(const lyria::Take&, const lyria::CueWarpReview&, const std::vector<juce::int64>&,
                                  std::function<void(juce::String)>);
    juce::Result compareGeneratedCues(const lyria::Take&, const lyria::CueWarpReview&, const std::vector<juce::int64>&,
                                      int cue, bool mix, std::function<bool()>, std::function<void(juce::String)>);
    juce::Result auditionGeneratedCue(const lyria::Take&, const lyria::CueWarpReview&, const std::vector<juce::int64>&,
                                      int cue, std::function<bool()>, std::function<void(juce::String)>);
    juce::Result compareSavedCueDrafts(const juce::File&, const juce::File&,
                                      const juce::String& sectionId, std::function<bool()>, std::function<void(juce::String)>);
    juce::Result reviewComparedCueDraft(const juce::File&, const juce::String& recordSHA256,
                                        const juce::String& sectionId, std::function<bool()>,
                                        std::function<void(juce::String)>);
    juce::Result reviewCueReplacement(const lyria::CueReplacementChoice&, std::function<bool()> validMix,
                                      std::function<bool()> current, std::function<void(juce::String)> failed);
    juce::Result compareSavedGeneratedTakes(const lyria::Take&, const lyria::Take&);
    juce::Result compareGeneratedAlternateToParent(const lyria::Take&);
    juce::Result openSavedGeneratedTakeComparison(const juce::File&);
    using TakePairReader = std::function<juce::Result(const Session&, std::array<lyria::ComparedTake, 2>&,
                                                      std::optional<juce::Range<double>>&, reference::FrameWindows&)>;
    juce::Result prepareTakeComparison(TakePairReader);
    juce::Result reviewComparedTake(const lyria::ComparedTake&, juce::Range<double>, std::function<bool()>,
                                   std::function<void(juce::String)>, std::optional<juce::Range<juce::int64>> = {},
                                   GenerateWindow::ExcerptOrigin = GenerateWindow::ExcerptOrigin::reference);
    enum class ComparedTakeDestination { newTrack, existingTrack, clipTake };
    juce::Result placeComparedTake(const lyria::ComparedTake&, juce::Range<double>, std::function<bool()>,
                                  std::function<void(juce::Result)>, std::optional<juce::Range<juce::int64>>,
                                  ComparedTakeDestination, const juce::String& trackId,
                                  std::function<juce::Result()> previewInputs = {});
    std::uint64_t savedTakeCompareRevision = 0;
    void reviewGeneratedCueFit(const juce::String& trackId, const juce::String& clipId);
    void revealPlacedGeneratedTake(const juce::String& trackId, const juce::String& clipId, const juce::String& laneId = {});
    void reviewPlacedInstrumentFit(const juce::String& trackId, const juce::String& clipId);
    std::uint64_t placedTakeRevealRevision = 0;
    void applyWarpEdit(const Session& snapshot,int track,int clip,std::uint64_t stamp,const Clip& draft,std::function<void(juce::Result)>);
    void stageConductorEdit(const Session& previous);
    std::uint64_t warpEditRevision=0,conductorRevision=0;
    std::optional<Session> audibleConductor;
    std::unique_ptr<class WarpWindow> warpWindow;
    std::unique_ptr<class BeatMapWindow> beatMapWindow;
    std::unique_ptr<class PitchMidiWindow> pitchMidiWindow;
    void openReference(const juce::File &a = {}, const juce::File &b = {}, std::shared_ptr<void> temporary = {},
                       bool preserveRelativeLevels = false, ReferenceWindow::ReviewDraft = {},
                       ReferenceWindow::CueReview = ReferenceWindow::CueReview::savedDrafts,
                       ReferenceWindow::TakeReview = {});
    void loadArtwork();
    void chooseArtwork();
    void openEditor(int);
    void openEditor(int track, int slot);
    void settings();
    void scan(const juce::File &custom = {});
    void browse(bool midi = false);
    void browseStemSet();
    void browseAlignedStems();
    void reviewAlignedStems(const juce::Array<juce::File>&);
    void importStemSet(const juce::File&);
    using StemImportWork = std::function<juce::Result(Session, stemImport::Prepared&,
                                    const projectMedia::Cancel&, const projectMedia::Progress&)>;
    void beginStemImport(StemImportWork, bool external, bool compare);
    void compareImportedStems(const stemImport::Prepared&);
    void importFiles(const juce::Array<juce::File> &);
    void importExternalAudioDrop(const juce::Array<juce::File>&, juce::Point<int> arrangementPoint);
    void importExternalMidiDrop(const juce::Array<juce::File>&, juce::Point<int> arrangementPoint);
    void commitMidiFileDrop(std::vector<MidiFileImport>, const juce::String& track, std::optional<int> part);
    void createProject();
    void openProject();
    bool save();
    void load(const juce::File &, std::function<void()> opened = {}, bool allowUnavailableMedia = false);
    bool offerFrozenSibling(const Session& original, std::function<void()> openLive = {});
    void openFrozenSiblingCopy(const Session& original, const Session& reviewed);
    void resetSession(Session, std::function<void()> opened = {}, bool allowUnavailableMedia = false);
    void finishSessionReset(Session);
    void showFactoryView(int id);
    bool hasElasticAudio(const Session&) const;
    std::uint64_t projectOpenRevision=0,editSerial=0,versionComparisonRevision=0;
    bool startupAudioPreparing=false;
    bool hasPendingProductionNotes() const;
    void confirmProductionNotes(std::function<void()>, std::function<void()> dismissed = {});
    void confirmChanges(std::function<void()>, std::function<void()> dismissed = {});
    void transport();
    void stop();
    void record(bool punch = false);
    void recordMenu();
    juce::Result auditionMidiSource(const juce::String&,const juce::String&,const juce::String&,double);
    void stopMidiSource();
    void guideMidiSource(const juce::String&,const juce::String&,const juce::String&);
    void exportMidiSource(const juce::String&,const juce::String&,const juce::String&);
    void importMidiSource(const juce::String&,const juce::String&);
    void printVectorArpeggioClip(const juce::String& trackId, const juce::String& clipId);
    void compareMidiSources(const juce::String&,const juce::String&,const juce::String&,const juce::String&);
    void compareMidiComp(const juce::String& trackId, const juce::String& clipId, const juce::String& takeId,
                         juce::Range<double> clipBeats, AudioCompContext);
    void invalidateMidiCompAudition();
    std::uint64_t midiCompEditRevision = 0;
    std::shared_ptr<std::atomic<bool>> midiCompRender;
    std::shared_ptr<const MidiCompBaseline> midiCompBaseline;
    void compareAudioComp(const juce::String& trackId, const juce::String& clipId, const juce::String& takeId,
                          juce::Range<double> clipBeats, AudioCompContext);
    void attachMidiCycle(int,const struct MidiCycleCapture&,bool show=true);
    void finishMidiPasses();
    void collectFinishedMidiPasses();
    struct CompletedMidi {juce::File project;std::uint64_t revision;juce::String track;std::shared_ptr<MidiCycleCapture> capture;};
    std::deque<CompletedMidi> completedMidi;
    void recoverMidiPasses(bool chooseRange=false);
    juce::String previewMidiTrack;
    double previewMidiBeat=0;
    bool recordingMidiCycle=false;
    void recoverLoopRecording(bool selectPasses);
    void pickRecordedPasses(int track,const juce::File&,AudioCapture);
    bool attachCycle(int track,const juce::File&,const AudioCapture&);
    void placeRecordedAudio(const std::vector<RecordedAudioTake>&);
    void exportSession(bool stems, bool useLoopRange = false, bool masterFeeds = false, bool premaster = false);
    void exportNext();
    void exportNotes(bool useLoopRange = false);
    void input(const juce::String &, const juce::String &, const juce::String &,
               std::function<void(juce::String)>);
    void closeEditor();
    void browseParameters(int track, int slot);
    void chooseAutomationTarget();
    void selectLane(int track, const juce::String &id, bool reveal);
    void refreshLane();
    ParameterLane *bindParameter(int track, int slot, const ParameterInfo &info, double beat, bool seedPoint);
    void captureTouches();
    void finishWritePass();
    void commitWritePass();
    void updateWriteMode();
    void controllerBar(bool populate);
    void pickControllerTarget(int);
    void pollControllerLearn();
    friend void checkMidiHotStudio();
    friend void checkMidiLearn(const juce::File&);
    friend void checkExactPoints(const juce::File&);
    friend void checkWriteModes(const juce::File&);
    void updateEditorBar();
    void devicePresets();
    static juce::StringArray pluginStates(const Session &);
    void removeDeviceLanes(const juce::String &instanceId);
    juce::String channelId(int track) const;
    void remember();
    void chooseLength();
    void syncTimelineControls();
    void commitConductor();
    void restoreConductorView();
    void refreshConductorReadout(double beat);
    void editNamedRange(bool loopRange);
    void snapMenu();
    void rangeMenu();
    void viewMenu();
    void findTrack();
    bool loopSelection();
    void commitRanges();
    Track *selected();
    std::vector<PluginSlot> &effectChain(bool afterFader);
    std::vector<PluginSlot> &effectChain(Session&, bool afterFader);
    void commitDeviceEdit(bool effectBypass = false);
    juce::File projectsFolder() const;
    Session session, lastEdit;
    ConductorMap conductorMap{session};
    Engine engine;
    Arrangement arrangement{session};
    Mixer mixer{session, engine};
    SessionOverview overview{session};
    Rack rack{session, engine};
    ui::Button project{"Project", ui::Icon::folder}, devices{"", ui::Icon::settings},
        saveButton{"Save", ui::Icon::save}, exportButton{"Export", ui::Icon::exportFile};
    ui::Button play{"", ui::Icon::play}, stopButton{"", ui::Icon::stop}, recordButton{"", ui::Icon::record},
        rewind{"", ui::Icon::rewind}, click{"", ui::Icon::metronome}, loop{"", ui::Icon::loop};
    ui::Button add{"Add track", ui::Icon::add}, automation{"Automation", ui::Icon::autoLine},
        piano{"Piano roll", ui::Icon::piano}, zoomIn{"", ui::Icon::add}, zoomOut{"", ui::Icon::minus};
    ui::Button console{"Mix", ui::Icon::mixer}, arrangeTab{"Arrange", ui::Icon::arrange},
        length{"", ui::Icon::none};
    ui::Button importButton{"Import", ui::Icon::importFile}, expandMixer{"", ui::Icon::expand},
        foldMixer{"", ui::Icon::collapse};
    ui::Button generateButton{"Generate", ui::Icon::wave};
    ui::Button referenceButton{"Compare", ui::Icon::headphones};
    RenderAnalysisJob analysisJob;
    std::unique_ptr<class RenderReportWindow> analysisWindow;
    std::unique_ptr<juce::DocumentWindow> latencyWindow, controlRoomWindow, audioPerformanceWindow;
    ui::Button monitorButton{"Monitors",ui::Icon::speaker};

    std::unique_ptr<SendWindow> sendWindow;
    ChannelOutput channelOutput{session};
    std::unique_ptr<juce::Component> groupInputEditor;
    std::unique_ptr<juce::CallOutBox> groupInputCallout;
    ui::Button sendsButton{"Sends",ui::Icon::arrow}, createReturnButton{"Add bus",ui::Icon::add};
    std::unique_ptr<ReferenceWindow> referenceWindow;
    std::uint64_t deviceComparisonRevision = 0;
    std::unique_ptr<GenerateWindow> generator;
    ui::Button snapButton{"Snap 1/16"}, viewButton{"View", ui::Icon::settings};
    ui::Button meter{"4/4"};
    TransportClock positionClock;
    ProductionGuideButton guideCover;
    juce::Image projectArt;
    juce::Label tempo;
    juce::TooltipWindow tips{this, 600};
    std::unique_ptr<juce::FileChooser> chooser;
    std::unique_ptr<DeviceWindow> editor;
    std::unique_ptr<juce::DocumentWindow> parameterPicker;
    struct TouchGesture
    {
        double startBeat=0,lastBeat=-1,lastChangeMs=0;
        float startValue=0;
        bool down=false,rolling=false,latched=false;
        juce::String lane;
        automation::Punch punch;
    };
    AutomationWriteMode writeMode=AutomationWriteMode::touch;
    std::optional<Session> writeUndoStart;
    juce::StringArray writtenLaneIds;
    std::map<juce::String, TouchGesture> gestures;
    std::map<juce::String, juce::String> selectedLanes;
    juce::String watchedTrack, watchedDevice, touchedName;
    std::vector<ParameterInfo> controllerParams;
    int selectedControllerParam=-1;
    juce::String controllerNotice;
    bool learningController=false;
    std::uint64_t lastControllerRevision=0;
    bool learnArmed = false, writeArmed = false, writeDirty = false, previousRun = false;
    double lastTouchMs = 0;
    juce::Component::SafePointer<juce::DialogWindow> settingsWindow;
    juce::File lastFile, recordFile, exportDir;
    juce::String status, recordTrackId;
    juce::StringArray editorBaseline;
    int active = 0, exportIndex = 0;
    MixerMode mixerMode = MixerMode::docked;
    bool dirty = false, automating = false, recording = false, recordingMidi = false, exporting = false,
         stemExport = false, exportLoopRange = false, preview = false;
    Session exportSnapshot;
    std::shared_ptr<class StemBatch> exportBatch;
    bool exportBeforeMaster = false;
    enum class LiveHistory : unsigned char { none, arrangement, arrangementAndAutomation, mixer, effectBypass, effectRack };
    struct HistoryEntry
    {
        Session snapshot;
        juce::String midiTrackId;
        bool conductorEdit = false;
        juce::String gainTrack;
        std::vector<juce::String> gainClips;
        bool gainGeometry = false, sectionMetadata = false, clipGroupsOnly = false, trackOrderOnly = false, groupFoldOnly = false;
        LiveHistory liveHistory = LiveHistory::none;
    };
    std::deque<HistoryEntry> undoStack, redoStack;
    juce::Rectangle<int> clockArea, transportArea, titleArea, mixerHeading, footer, rackBounds, artArea,
        controlsArea, timelinePanel, consolePanel;
    std::int64_t displayedCapturePass=0;
    double displayedPosition = -1.;
    bool displayedPlaying = false, displayedRecording = false, displayedCountIn = false;
    AudioInputMonitorMode displayedAudioInputMonitor = AudioInputMonitorMode::off;
    juce::StringArray externalAudioDrag;
    double externalAudioDragDuration = 0.;
};
} // namespace studio
