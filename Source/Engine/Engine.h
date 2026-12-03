#pragma once

#include "../Model/Session.h"
#include "LoudnessMeter.h"
#include "StereoMonitor.h"
#include "AudioCapture.h"
#include "AudioPerformance.h"
#include "../Model/MidiCycle.h"
#include "LatencyReport.h"
#include <array>
#include <atomic>
#include <bitset>
#include <optional>
#include <juce_audio_devices/juce_audio_devices.h>
#include <juce_audio_processors/juce_audio_processors.h>

namespace studio {
class StemBatch;
namespace automation { struct CurvePreview; }
namespace masterDelivery { struct Settings; struct Receipt; struct Variant; struct BatchReceipt; }
struct InstrumentBusInfo {
    int index=0;
    juce::String name;
    int channels=0;
    bool active=false;
};
struct MixerControlPreview
{
    int channel = -1;
    juce::String trackId;
    float value = 0.f;
};
struct ParameterInfo {
    juce::String id, name, label;
    int index = -1;
    float value = 0;
    juce::String groupName;
    bool discrete=false;
};
enum class AutomationWriteMode { read, touch, latch };
enum class AudioInputMonitorMode { off, automatic, input };
struct TouchedParameter {
    int track = -2, slot = -1;
    ParameterInfo parameter;
    double beat = 0;
    bool gestureStart = false, gestureEnd = false;
    bool rolling = false, passEnd = false;
    bool hardware=false;
};

struct AudioPerformanceReading
{
    audioPerformance::Timing timing;
    juce::String deviceName, driverName;
    double sampleRate = 0.;
    int bufferFrames = 0, inputChannels = 0, outputChannels = 0;
    int inputLatencyFrames = 0, outputLatencyFrames = 0, driverXRuns = -1;
    juce::var report() const;
};

enum class DeviceAvailability { native, available, missing, mismatch, ambiguous, failed };
struct ProjectDevice
{
    juce::String trackId, instanceId, identifier, name, manufacturer, classId, location, detail;
    int track=-1,slot=-1;
    DeviceAvailability availability=DeviceAvailability::missing;
    bool baked=false,bypassed=false,loaded=false;
    bool blocksRender()const noexcept {return !baked && !bypassed && availability!=DeviceAvailability::available && availability!=DeviceAvailability::native;}
};

class Engine final {
public:
    Engine();
    explicit Engine(bool loadSavedPluginCatalog);
    ~Engine();
    std::unique_ptr<Engine> makeOfflinePeer() const;
    Engine(const Engine&) = delete;
    Engine& operator=(const Engine&) = delete;

    juce::String startDevice(bool useSavedSettings = true);
    juce::AudioDeviceManager& devices();
    AudioPerformanceReading audioPerformanceReading() const;
    void setAudioPerformanceCapture(bool active);
    void resetAudioPerformanceCapture();
    // Fresh loads verify source bytes. A structural edit in the open project
    // can reuse mapped media that already backs the audible graph.
    juce::String setSession(const Session&, bool reuseLoadedElastic = false,bool keepCurrentOnError=false);
    // Message-thread edit. Validate the complete batch before swapping; retain media and devices.
    juce::Result previewClipGains(const Session&,const juce::String& trackId,const std::vector<std::pair<juce::String,ClipGain>>& changes);
    juce::Result updateClipGains(const Session&, const juce::String& trackId, const std::vector<juce::String>& clipIds);
    juce::Result updateClipGain(const Session&, const juce::String& trackId, const juce::String& clipId);
    // Message-thread edit of one MIDI track. Rebuild if the topology or device rate changed.
    bool updateMidiTrack(const Session&,const juce::String& trackId);
    void capturePluginState(Session&);
    void setMix(const Session&);
    bool restoreMix(const Session&);
    bool restoreEffectBypass(const Session&);
    bool restoreEffectRack(const Session& before, const Session& after);
    juce::String installEffectRack(const Session& before, const Session& after, const juce::String& requiredEffect);
    void previewMixerControls(const std::vector<MixerControlPreview>&, bool pan);
    void previewSendControls(const juce::String& source, const juce::String& target, float gain, float balance);
    void refreshLatency();
    int processingLatencySamples() const;
    LatencySnapshot latencyReport() const;
    juce::Result renderLatencyReport(const Session&, LatencySnapshot&);
    void setRanges(const Session&);
    void previewRange(bool loop, juce::Range<double>);
    // Keep current audio live until the prepared track is ready. Both callbacks
    // run on the message thread. A false guard leaves the audible edit intact.
    void setElasticClipAsync(const Session&, const juce::String& trackId, const juce::String& clipId,
                             std::function<void(juce::String)> done, std::function<bool()> stillCurrent = {});
    void stageElastic(const Session&, std::function<void(juce::String)> done, const juce::File& cacheDirectory = {},
                      std::shared_ptr<const std::atomic<bool>> requestActive = {});
    void cancelElasticUpdate();
    juce::Result freezeTrack(const Session&,const juce::String& trackId,int insertCount,double rate,double tailSeconds,
                             TrackFreeze&,const std::function<bool()>& cancel={});
    void freezeTrackAsync(Session,juce::String trackId,int insertCount,double rate,double tailSeconds,
                          std::function<void(juce::Result,TrackFreeze)> done);
    void cancelFreeze();
    float freezeProgress() const noexcept;
    juce::Result installFreeze(const Session& committed,const juce::String& trackId);
    bool setConductor(const Session&, bool includeTrackAutomation = false);
    void setParameterLanes(const Session&);
    void previewAutomation(const Session&, const automation::CurvePreview*);
    std::vector<ParameterInfo> parameters(int track, int slot) const;
    std::vector<InstrumentBusInfo> instrumentOutputs(int track) const;
    juce::Result setInstrumentParameter(int track,const ParameterInfo&,float normalized);
    juce::String parameterText(int track, int slot, const juce::String& paramId, float normalized, int index=-1, const juce::String& name={}) const;
    juce::Result parameterValueForText(int track,int slot,const juce::String& id,int index,const juce::String& name,
                                       const juce::String& text,float& normalized) const;
    void watchParameters(int track, int slot);
    void clearParameterWatch();
    void setAutomationWriteMode(AutomationWriteMode);
    void endParameterWritePass();
    std::vector<TouchedParameter> drainParameterTouches();

    struct ControllerInput {int channel=0,cc=-1,value=0;};
    void beginControllerLearn();
    void cancelControllerLearn();
    std::optional<ControllerInput> learnedController() const;
    juce::Result assignController(Session&,int track,int slot,const ParameterInfo&,int channel,int cc);
    bool removeController(Session&,int track,int slot,const ParameterInfo&);
    std::uint64_t controllerRevision() const;
    double watchedPosition() const;

    // Stopped piano-roll preview. Tokens protect a newer drag from a stale mouse-up.
    std::uint64_t beginNoteAudition(const juce::String& trackId,int pitch,int channel=1,float velocity=.8f);
    void refreshNoteAuditionTails();
    void endNoteAudition(std::uint64_t token);
    void play();
    void stop();
    void seek(double beat);
    struct Playhead
    {
        double beat = 0.;
        std::uint64_t relocation = 0;
        bool playing = false;
    };
    Playhead playhead() const;
    bool playing() const;
    double position() const;
    void setLoop(bool enabled);
    void setMetronome(bool enabled);
    void setMonitorMode(MonitorMode) noexcept;
    MonitorMode monitorMode() const noexcept;
    void setMonitorBand(MonitorBand) noexcept;
    MonitorBand monitorBand() const noexcept;
    bool hasAudioInput() const noexcept;
    bool setAudioInputMonitorMode(AudioInputMonitorMode) noexcept;
    AudioInputMonitorMode audioInputMonitorMode() const noexcept;
    void setMonitorDim(bool) noexcept;
    bool monitorDim() const noexcept;
    StereoFieldReading monitorField() const noexcept;
    void addMonitorSource(juce::AudioIODeviceCallback*);
    void removeMonitorSource(juce::AudioIODeviceCallback*);
    float level(int trackIndex, int channel = 0) const;

    LoudnessMeter::Reading masterLoudness() const noexcept;
    void resetMasterLoudness() noexcept;
    float maximumMasterTruePeak() const noexcept;

    struct MasterSamples {
        static constexpr int fftOrder = 12;
        static constexpr int size = 1 << fftOrder;
        std::array<float, size> mono {};
        double sampleRate = 48000.;
    };
    // Single UI reader. Returns the latest complete post-master frame, once.
    bool readMasterSamples(MasterSamples&) noexcept;

    juce::Array<juce::PluginDescription> scanPlugins(const juce::FileSearchPath& extra = {}, bool includeDefaults = true);
    juce::Array<juce::PluginDescription> knownPlugins() const;
    std::vector<ProjectDevice> projectDevices(const Session&) const;
    juce::String retryProjectDevices(Session&);
    juce::Result rebindProjectDevice(Session&,const juce::String& instanceId,const juce::PluginDescription&);
    // Both control and editor lookups accept an insert index, postSlot(index), or -1 for the instrument.
    // Track -1 selects the master bus.
    juce::Result capturePreset(int track,int slot,const juce::String& deviceId,juce::MemoryBlock& fileData);
    juce::Result applyPreset(int track,int slot,const juce::String& deviceId,const juce::MemoryBlock& fileData);
    bool acceptsSidechain(int track, int slot) const;
    bool builtinControls(int track, int slot, std::array<float, 8>& values) const;
    // The window must release its editor before replacing the session graph.
    std::unique_ptr<juce::AudioProcessorEditor> createEditor(int trackIndex, int slotIndex);

    juce::String exportAudio(const Session&, const juce::File& destination, int trackIndex = -1, bool useLoopRange = false, bool masterFeed = false);
    void exportAsync(Session, juce::File destination, int trackIndex, std::function<void(juce::String)> onDone,
                     bool useLoopRange = false, bool masterFeed = false,
                     std::shared_ptr<const std::atomic<bool>> requestActive = {});
    juce::String exportDelivery(Session, const juce::File&, bool loop, const masterDelivery::Settings&,
                                masterDelivery::Receipt&);
    void exportDeliveryAsync(Session, const juce::File&, bool loop, const masterDelivery::Settings&,
                             std::function<void(juce::String, const masterDelivery::Receipt&)>);
    juce::String exportMasterVariants(Session, const juce::File &, bool loop,
                                      const std::vector<masterDelivery::Variant> &, masterDelivery::BatchReceipt &);
    void exportMasterVariantsAsync(Session, const juce::File &, bool loop, std::vector<masterDelivery::Variant>,
                                    std::function<void(juce::String, const masterDelivery::BatchReceipt &)>);
    juce::String exportMasterComparison(Session, const juce::File& newDirectory, bool loop);
    void exportMasterComparisonAsync(Session, const juce::File& newDirectory, bool loop,
                                     std::function<void(juce::String)>);
    juce::String exportMasterFeeds(const Session&, StemBatch&, bool useLoopRange);
    void exportStemAsync(Session, std::shared_ptr<StemBatch>, int index, bool useLoopRange, std::function<void(juce::String)>);
    juce::String beginMidiRecording(bool countIn = false);
    juce::String beginMidiCycleRecording(const Session&,const juce::String& trackId,const juce::File& midiFile,
                                        bool countIn = false);
    bool recordCountInActive() const;
    juce::Result finishMidiCycleRecording(MidiCycleCapture&);
    void finishMidiCycleRecordingAsync(std::function<void(juce::Result,MidiCycleCapture)> done);
    std::int64_t midiCyclePass() const;
    MidiPerformance endMidiPerformance();
    void sendMidiInput(const juce::MidiMessage&);
    std::bitset<128> liveMidiKeys(int channel = 0) const;
    std::vector<Note> endMidiRecording();
    juce::String beginRecording(const juce::File& wav, RecordingOptions options = {});
    juce::String beginAudioCaptures(std::vector<AudioCaptureTarget>, RecordingOptions options = {});
    AudioCapture finishAudioCapture();
    std::vector<RecordedAudioTake> finishAudioCaptures();
    AudioCapture recordingProgress() const;
    bool audioPunchComplete() const;
    double endRecording();
    juce::String recordingError() const;

private:
    juce::Result applyClipGains(const Session&,const juce::String&,const std::vector<juce::String>&,
                               const std::vector<std::pair<juce::String,ClipGain>>* changes);
    using ExportFinish = std::function<juce::String(const juce::File&, const std::atomic<bool>&)>;
    void startExport(Session, juce::File, int, std::function<void(juce::String)>, bool loop, bool masterFeed,
                     std::shared_ptr<StemBatch> simultaneous, ExportFinish = {}, juce::File preMaster = {},
                     std::shared_ptr<const std::atomic<bool>> requestActive = {});
    juce::String installSession(const Session&,bool reuse,bool keepCurrentOnError,const juce::String& requiredInstance={});
    struct Impl;
    std::unique_ptr<Impl> impl;
};
}
