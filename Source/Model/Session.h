#pragma once

#include "ConductorClock.h"
#include "AudioInputRoute.h"
#include "ClipGainMath.h"
#include <juce_graphics/juce_graphics.h>
#include <optional>
#include <vector>

namespace studio
{
struct Note
{
    int pitch = 60;
    double beat = 0, length = 1;
    float velocity = 0.8f;
    int channel = 1;
    float releaseVelocity = 0;
    bool pedalCarry = false;  // Enter as a released voice latched by the incoming take's pedal.
    double soundingLimit = -1; // Optional clip-local phrase end, including for a pedal-held voice.
    bool sostenutoCapture = false; // Replay note-on immediately before a restored CC66 latch.
};

enum class MidiControlType { cc, pitchBend, channelPressure, polyPressure };
struct MidiControl
{
    MidiControlType type = MidiControlType::cc;
    int channel = 1, number = 1, value = 0;
    double beat = 0;
    bool restoreSostenuto = false; // Recapture only the voices which preceded this incoming pedal.
};
struct MidiPerformance
{
    std::vector<Note> notes;
    std::vector<MidiControl> controls;
    double length = 0;
    double startBeat = 0;
};

struct MidiTake
{
    juce::String id = juce::Uuid().toString(), name, file;
    double start = 0, length = 0; // Material quarter-beat start; events are local to this take.
    std::vector<Note> notes;
    std::vector<MidiControl> controls;
    int ticksPerQuarter = 0, sourceTrack = -1, sourcePass = 0;
    double sourceStartBeat = 0;
    bool edited = false;
};
struct MidiCompRange
{
    juce::String takeId;
    double start = 0, end = 0;
};
struct MidiComp
{
    double viewStart = 0; // Material beat visible at the head. Hidden takes and edits survive slicing.
    std::vector<MidiTake> takes;
    std::vector<MidiCompRange> ranges;
};

enum class Interpolation { linear, hold, bezier };
struct Point
{
    double beat = 0;
    float value = 1;
    Interpolation interpolation = Interpolation::linear;
    float handle1=1.f/3.f, handle2=2.f/3.f;
    float incomingValue=-1.f; // Optional left-hand limit of a splice, independent of the new value at this beat.
    bool operator==(const Point& p) const noexcept
    {
        return beat==p.beat && value==p.value && interpolation==p.interpolation &&
               handle1==p.handle1 && handle2==p.handle2 && incomingValue==p.incomingValue;
    }
};

struct AudioTake
{
    juce::String id = juce::Uuid().toString(), name, file;
    double start = 0, offset = 0, length = -1; // Stack start, file offset and available duration in seconds.
};

struct CompRange
{
    juce::String takeId;
    double start = 0, end = 0; // Half-open range in stack seconds.
};

// Both coordinates refer to the full material, including the hidden portions of a cropped clip.
struct ElasticMarker
{
    double beat = 0, sourceSeconds = 0;
    double tempoRatioToNext = 1; // One is a straight segment. A captured tempo ramp retains its BPM ratio.
};
struct ElasticSettings
{
    bool enabled = false;
    double pitchSemitones = 0, viewStart = 0;
    std::vector<ElasticMarker> markers;
};

struct ClipFade
{
    double start=0,end=0;
    FadeLaw law=FadeLaw::linear;
    bool timeline=false;
    juce::String pairId;
    bool operator==(const ClipFade& f) const noexcept{return start==f.start&&end==f.end&&law==f.law&&timeline==f.timeline&&pairId==f.pairId;}
};
struct ClipGain
{
    float trimDb=0;
    bool inverted=false,muted=false,bypassed=false;
    double viewStart=0,sourceAnchor=-1.;
    std::vector<ClipGainNode> nodes,rideNodes;
    ClipFade fadeIn,fadeOut;
    bool operator==(const ClipGain& g) const noexcept{return trimDb==g.trimDb&&inverted==g.inverted&&muted==g.muted&&bypassed==g.bypassed&&
        viewStart==g.viewStart&&sourceAnchor==g.sourceAnchor&&nodes==g.nodes&&rideNodes==g.rideNodes&&fadeIn==g.fadeIn&&fadeOut==g.fadeOut;}
    bool operator!=(const ClipGain& g) const noexcept{return !(*this==g);}
};
inline constexpr std::size_t maxPartFitAnchors = 64;
struct PartFitAnchor
{
    juce::int64 sourceFrame = 0;
    double projectBeat = 0.;
    bool operator==(const PartFitAnchor& other) const noexcept
    {
        return sourceFrame == other.sourceFrame && projectBeat == other.projectBeat;
    }
};
struct PartFitMetadata
{
    juce::String clipId, source, requestId, audioSHA256;
    juce::Range<juce::int64> frames;
    juce::int64 sourceFrames = 0, sourceBytes = 0;
    double sampleRate = 0., pitchSemitones = 0.;
    int channels = 0;
    juce::Range<double> destination;
    std::vector<PartFitAnchor> anchors;
};
struct Clip
{
    juce::String name, file;
    double beat = 0, length = 4, offset = 0;
    std::vector<Note> notes;
    std::vector<AudioTake> takes;
    std::vector<CompRange> compRanges;
    double crossfadeMs = 5;
    juce::String id = juce::Uuid().toString();
    double compOrigin = 0; // Stack time at the original sample-alignment anchor, retained across splits/trims.
    std::vector<MidiControl> controls;
    int midiTicksPerQuarter = 0; // Imported timing division, or zero for the normal native grid.
    bool timeLocked = false; // Keep the audio window at the same elapsed time across conductor edits.
    ElasticSettings elastic;
    MidiComp midiComp;
    ClipGain gain;
    juce::String clipGroupId; // Arrangement metadata. No effect on the audio or freeze source.
    std::optional<PartFitMetadata> partFit;
};

struct MidiBinding
{
    juce::String parameterId, parameterName;
    int parameterIndex=-1, channel=1, cc=1;
};
struct PluginSlot
{
    juce::String identifier, state;
    bool bypass = false;
    juce::String instanceId = juce::Uuid().toString();
    juce::String sidechainTrackId;
    std::vector<MidiBinding> midiBindings;
    // VST3 processor-class FUID, independent of installation, and optional user-selected installation.
    juce::String classId, deviceName, manufacturer, preferredIdentifier;
    std::shared_ptr<const struct SamplerStateRef> samplerState;
    juce::String settingsA; // Optional effect settings for the device comparison.
};

struct ParameterLane
{
    juce::String id = juce::Uuid().toString();
    juce::String instanceId, parameterId, parameterName, deviceName;
    int parameterIndex = -1;
    float initialValue = 0;
    bool enabled = true;
    std::vector<Point> points;
    bool discrete=false;
};

// Slot handles keep the instrument (-1) distinct from either effect stage.
constexpr bool isPostSlot(int slot) noexcept
{
    return slot <= -2;
}
constexpr int postSlot(int index) noexcept
{
    return -2 - index;
}
constexpr int postSlotIndex(int slot) noexcept
{
    return -(slot + 2);
}

struct Send
{
    juce::String targetId;
    float gain = 0.5f;
    bool preFader = false, enabled = true;
    std::vector<Point> automation; // Absolute send gain, in linear amplitude.
    float balance = 0.f;
    std::vector<Point> balanceAutomation; // Absolute stereo balance in [0, 1]. Center is .5.
};

struct FreezeSource
{
    juce::String file, sha256;
    std::int64_t bytes = 0;
};

struct FrozenOutput
{
    int bus=0;
    juce::String name,sha256,leadSha256;
    int channels=2; // Source layout. The archived mixer feed is always a stereo float WAV.
};
struct TrackFreeze
{
    juce::String id, mainFile, keyFile, mainSha256, keySha256, sourceFingerprint, instrumentId;
    int sampleRate = 0;
    std::int64_t startFrame = 0, frames = 0;
    std::vector<juce::String> insertIds; // Ordered, inclusive baked pre-fader prefix.
    std::vector<FreezeSource> sources;    // Content at creation; thaw retains the original track data.
    int mainLatencyFrames=0,keyLatencyFrames=0;
    juce::String mainLeadSha256,keyLeadSha256;
    std::vector<FrozenOutput> outputs;
};

struct Track
{
    juce::String id = juce::Uuid().toString(), name, type = "audio", instrument;
    juce::Colour colour{0xffb1adf5};
    float gain = 0.8f, pan = 0;
    int rowHeight = 0;
    float waveformScale = 1;
    bool groupInputsFolded = false; // Arrangement visibility only, independently of mixer routing.
    bool mute = false, solo = false, armed = false;
    std::vector<Clip> clips;
    std::vector<Point> automation;
    std::vector<Point> panAutomation; // Absolute stereo balance in [0, 1]. Center is .5.
    std::vector<PluginSlot> inserts, postFx;
    PluginSlot instrumentPlugin;
    std::vector<ParameterLane> parameterLanes;
    std::vector<Send> sends;
    juce::String outputId; // Empty selects Master; otherwise this is a group channel ID.
    std::optional<TrackFreeze> freeze;
    juce::String instrumentSourceId; // Stable MIDI owner, only on an instrumentOutput strip.
    int instrumentBus=0; // Physical device bus index. Bus zero plays on the owner.
    AudioInputRoute audioInput;
};

struct GrooveSlot { bool active=false; float offset=0, velocity=0; };
struct GrooveBar {int numerator=4,denominator=4;double beats=4.;};
struct GrooveTemplate
{
    juce::String id=juce::Uuid().toString(),name;
    double step=.25;
    std::vector<GrooveSlot> slots;
    bool accents=true;
    std::vector<GrooveBar> bars; // Actual captured lengths, including any pickup or shortened bar.
    int barPhase=0;
};

struct SongSection
{
    juce::String id = juce::Uuid().toString(), name;
    double beat = 0.;
    juce::Colour colour{0xff57d8bd};
};

struct SectionOrder
{
    juce::String id = juce::Uuid().toString(), name;
    std::vector<juce::String> sections; // Source section IDs, in performance order.
};

struct Session
{
    juce::String name = "Untitled";
    juce::String artwork;
    juce::String manifestName = "Session.undercut";
    juce::File folder;
    double bpm = 108;
    int initialNumerator = 4, initialDenominator = 4;
    int conductorView=-1; // Auto on open (-1), hidden (0), shown (1).
    std::vector<TempoEvent> tempos;
    std::vector<MeterEvent> meters;
    int bars = 8;
    int renderRate = 48000, renderBits = 24;
    bool measureMixdown = false;
    bool cycleAudioTakes = true, compensateRecording = true;
    bool cycleMidiTakes = true, recordCountIn = false;
    int extraRecordingOffset = 0;
    double exportTailSeconds = 0, freezeTailSeconds = -1;
    double songStart = 0, songEnd = -1, loopStart = 0, loopEnd = -1;
    double snapGrid = .25;
    bool tripletGrid = false, loopEnabled = false, timeInSeconds = false;
    float master = 0.85f;
    std::vector<Track> tracks;
    std::vector<GrooveTemplate> grooves;
    std::vector<PluginSlot> masterInserts, masterPostFx;
    std::vector<ParameterLane> masterParameterLanes;
    std::vector<SongSection> sections;
    std::vector<SectionOrder> sectionOrders;
};

juce::Result createLayout(const juce::File &directory);
// A return's input depends on all its sends. Ordinary sidechain taps are dry and do not depend on inserts.
juce::Result channelRenderOrder(const Session&, std::vector<int>&);
std::vector<int> masterFeedTracks(const Session&);
bool canRouteOutputTo(const Session&, const juce::String& sourceId, const juce::String& groupId);
juce::Result validateOutputBatch(const Session&, const juce::StringArray& sources, const juce::String& destination);
juce::Result routeOutputBatch(Session&, const juce::StringArray& sources, const juce::String& destination);
std::optional<juce::String> commonOutput(const Session&, const juce::StringArray& sources);
juce::Result groupOutputBatch(Session&, const juce::StringArray& sources, const juce::String& name, int& group);
bool canSendTo(const Session&, const juce::String& sourceId, const juce::String& returnId);
bool canSidechainFrom(const Session&, int destinationTrack, const juce::String& sourceId);
void disconnectSidechains(Session &, const juce::String &removedTrack);
juce::Result saveSession(const Session &);
juce::Result saveSessionSnapshot(const Session &, const juce::File &newFile, const juce::File& collectedMediaRoot = {});
juce::String sessionSnapshotDigest(const Session &);
juce::Result saveWorkingVersion(const Session &, const juce::String &name);
juce::Result loadSession(const juce::File &file, Session &destination, bool hydrateSamplerMedia = true);
juce::Result loadSessionDocument(const juce::var& document, const juce::File& location, Session& destination,
                                 bool hydrateSamplerMedia);
juce::File sessionFile(const Session &);
juce::File versionDirectory(const Session &);
juce::Array<juce::File> savedVersions(const Session &);
juce::Result loadProjectVersion(const Session& current, const juce::File& revision, Session& previous);
juce::Result restoreVersionAsCopy(const Session &current, const juce::File &revision, Session &restored);
Track makeTrack(const juce::String &type, const juce::String &name, int index);
juce::Result makeDemo(const juce::File &directory, Session &destination, bool grouped = false);
juce::Result importAudio(Session &, const juce::File &source, int index, double beat);
struct AudioDropImport
{
    int track = -1, clip = -1;
    juce::File collected;
};
juce::Result audioImportDuration(const juce::File& source, double& seconds);
juce::Result importDroppedAudio(Session&, const juce::File& source, int index, double beat, AudioDropImport&);
juce::Result importDroppedAudioBatch(Session&, const juce::Array<juce::File>&, double beat,
                                   std::vector<AudioDropImport>&);
juce::Result discardAudioDropCollections(const std::vector<AudioDropImport>&);
} // namespace studio
