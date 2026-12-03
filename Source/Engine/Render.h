#pragma once

#include "Engine.h"
#include <map>
#include <juce_audio_formats/juce_audio_formats.h>

namespace studio {
namespace automation { struct CurvePreview; }
class AudioInputBlock;
class ConductorMap;
namespace elasticAudio { struct Snapshot; }
namespace freezeRender { struct Playback; }
using FreezePlaybackMap=std::map<juce::String,std::shared_ptr<const freezeRender::Playback>>;
class RenderGraph final {
public:
    RenderGraph(const Session&, juce::AudioFormatManager&, juce::AudioPluginFormatManager&,
                const juce::KnownPluginList&, double rate, int block, bool offline, int stem = -1,
                bool masterFeed = false, const elasticAudio::Snapshot* staged = nullptr, int freezeTapTrack = -1,
                const FreezePlaybackMap* loadedFreezes = nullptr, const Session* printPolicy = nullptr,
                std::optional<double> midiExportCutoff = {});
    ~RenderGraph();
    void prepare(double rate, int block);
    bool latencyNeedsRefresh() const;
    // The returned commit swaps preallocated PDC buffers at a render-block boundary.
    std::function<void()> prepareLatencyRefresh(bool reset=false,bool removePrintedDelay=false);
    bool hasPrintedDelay() const;
    std::function<void()> prepareMixSettings(const Session&, const automation::CurvePreview* = nullptr);
    bool matchesTopology(const Session&) const;
    std::function<bool()> prepareEffectBypass(const Session&);
    std::function<bool()> prepareEffectRack(const Session& before, const Session& after,
                                           juce::AudioPluginFormatManager&, const juce::KnownPluginList&);
    void mixSettings(const Session&);
    void previewMixerControls(const std::vector<MixerControlPreview>&, bool pan);
    void previewSendControls(const juce::String& source, const juce::String& target, float gain, float balance);
    using MidiCommit=std::function<void(std::int64_t,bool)>;
    using GainCommit=std::function<void(std::int64_t,bool)>;
    GainCommit prepareClipGains(const Session&,const juce::String& trackId,const std::vector<juce::String>& clipIds,juce::String& error,const std::vector<std::pair<juce::String,ClipGain>>* changes=nullptr);
    MidiCommit prepareMidiTrack(const Session&,const juce::String& id,double rate,int block);

    std::shared_ptr<const elasticAudio::Snapshot> loadedElastic() const;
    using AudioCommit=std::function<void(RenderGraph&)>;
    static AudioCommit buildAudioTrack(const Session&,const juce::String& trackId,double rate,const std::function<bool()>& cancel,juce::String& error);

    void captureState(Session&);
    const ProjectDevice* deviceStatus(const juce::String& trackId,int slot,const juce::String& instanceId) const;
    // Resolve descriptors and copy curves on the message thread. The returned swap only exchanges vectors.
    std::function<void()> prepareParameterLanes(const Session&, const automation::CurvePreview* = nullptr);
    std::function<void(std::int64_t, bool)> prepareAutomationPreview(const Session&, const automation::CurvePreview*);
    void chaseParameters(std::int64_t frame);
    void setGestureFlags(int track, int slot, const std::atomic<bool>* flags, int count);
    bool ownsInstance(int track,int slot,const juce::String& instanceId) const;
    void holdController(int track,int slot,int parameter,bool held);
    double parameterBeat(int track,int slot,std::int64_t frame,bool running,bool looping) const;
    static bool applyingAutomation() noexcept;
    juce::AudioProcessor* processor(int track, int slot) const;
    std::vector<InstrumentBusInfo> instrumentOutputs(int track) const;
    // The caller reserves one entry per track before querying under the callback gate.
    void noteAuditionRoutes(std::vector<int>&) const;
    int noteAuditionRoute(const juce::String& trackId) const;
    std::function<void()> prepareNoteAuditionTailRefresh(const std::vector<int>&);
    bool beginNoteAudition(const juce::String& trackId,int pitch,int channel,float velocity,std::uint64_t token);
    void endNoteAudition();
    void reset();
    void restartLoop();
    void setMidiCycleMonitor(const juce::String& trackId);
    void setRanges(const Session&);
    void setBeatRange(bool loop, juce::Range<double>);
    juce::Range<double> beatRange(bool loop) const;
    juce::Range<std::int64_t> sampleRange(bool loop) const;
    struct InputBlock
    {
        const AudioInputBlock* inputs;
        int offset;
        bool monitor;
    };
    void render(juce::AudioBuffer<float>& output, std::int64_t firstSample, int frames,
                bool running, const juce::MidiBuffer* live = nullptr, bool chase = false,
                bool loop = false, bool recording = false, InputBlock input = {});
    float level(int track, int channel) const;
    const ConductorMap& conductor() const noexcept;
    std::int64_t beatToFrame(double beat) const;
    double frameToBeat(std::int64_t frame) const;
    // Returns the new sample frame for the same musical position.
    using ConductorCommit = std::function<std::int64_t(std::int64_t, bool)>;
    ConductorCommit prepareConductor(const Session &, double rate, int block,const elasticAudio::Snapshot* staged=nullptr);
    double samplesPerBeat() const; // Initial tempo; retained for legacy capture receipts.
    std::int64_t length() const;
    int latency() const;
    FreezePlaybackMap loadedFreezes() const;
    std::function<void()> prepareFreezeInstall(const Session&,int track,std::shared_ptr<const freezeRender::Playback>,juce::String& error);
    // Offline, pre-fader capture. Both buffers are from the same instrument pass.
    void setFreezeSink(std::function<void(const juce::AudioBuffer<float>&,const juce::AudioBuffer<float>&)>);
    void setFreezeOutputSink(std::function<void(int,const juce::AudioBuffer<float>&,int)>);
    std::pair<int,int> freezeDelays() const;
    void cropFrozenSources(const Session&,double endBeat);

    LatencySnapshot latencyReport() const;
    // Installed between blocks. A full-mix graph exposes aligned primary feeds before master processing.
    // A false audible flag means silence. Audio storage is borrowed for this invocation only.
    void setMasterFeedSink(std::function<void(int, const juce::AudioBuffer<float>&, bool)>);
    // Offline stereo sum at the master input clock, before the master fader and both FX stages.
    void setPreMasterSink(std::function<void(std::int64_t, const juce::AudioBuffer<float>&)>);
    juce::String errors;

private:
    struct Data;
    std::unique_ptr<Data> d;
};

std::vector<ParameterInfo> describeParameters(juce::AudioProcessor&);
juce::AudioProcessorParameter* findParameter(juce::AudioProcessor&, const juce::String& stableId,
                                           int legacyIndex = -1, const juce::String& legacyName = {});
bool canPrintVectorArpeggio(const Track&);
// Replay the native instrument and derive its actual generated notes inside the selected clip.
juce::Result printVectorArpeggio(const Session&, const juce::String& trackId, const juce::String& clipId, Track& printed);
std::unique_ptr<juce::AudioFormatWriter> openWav(const juce::File&, double rate, int channels, int bits = 24,
    const std::unordered_map<juce::String,juce::String>& metadata = {});
}
