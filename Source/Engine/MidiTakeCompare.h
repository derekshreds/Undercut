#pragma once
#include "../AI/Lyria.h"
#include "../Model/Session.h"
#include <atomic>
#include <functional>
namespace studio
{
class Engine;
struct DeviceSettingsPair
{
    Session stored, current;
    int renderTrack = -1;
};
juce::Result prepareDeviceSettingsPair(const Session&, int track, int slot, bool mix, DeviceSettingsPair&);
struct VersionMixPair
{
    Session current, previous;
    juce::Range<double> beats;
};
juce::Result prepareVersionMixPair(const Session&, const juce::File& revision, VersionMixPair&);
struct MidiTakePair
{
    Session first, second;
    int track = -1;
    double from = 0, to = 0;
    juce::String trackId, clipId, firstId, secondId, firstName, secondName;
};
juce::Result prepareMidiTakePair(const Session &, int track, int clip, const juce::String &a,
                                 const juce::String &b, MidiTakePair &);
juce::Result printMidiTakePair(Engine &, const MidiTakePair &, const juce::File &newFolder);
void printMidiTakePairAsync(Engine &, MidiTakePair, const juce::File &newFolder,
                            std::function<bool()> ownerAlive, std::function<void(juce::Result)>);

enum class AudioCompContext { track, mix };
struct MidiCompPair
{
    Session first, second;
    int renderTrack = -1;
    juce::Range<double> beats;
    juce::String trackId, clipId, takeName;
};
juce::Result prepareMidiCompPair(const Session&, const juce::String& trackId, const juce::String& clipId,
                               const juce::String& takeId, juce::Range<double> clipBeats, AudioCompContext, MidiCompPair&);
juce::Result applyMidiCompPair(Session&, const MidiCompPair&);
struct ComparisonFileStamp
{
    juce::File file;
    juce::int64 bytes = 0;
    juce::Time modified;
    juce::uint64 fileId = 0;
    static ComparisonFileStamp capture(const juce::File&);
    bool matchesDisk() const;
};
struct AudioCompPair
{
    Session first, second;
    int renderTrack = -1;
    juce::Range<double> beats;
    juce::String trackId, clipId, takeId, takeName, takeFile;
    std::vector<ComparisonFileStamp> sources;
    AudioCompContext context = AudioCompContext::track;
    bool sourcesMatch() const;
};
juce::Result prepareAudioCompPair(const Session &, const juce::String &trackId, const juce::String &clipId,
                                  const juce::String &takeId, juce::Range<double> clipBeats, AudioCompContext,
                                  AudioCompPair &, std::optional<juce::Range<double>> surroundingBeats = {});
juce::Result printAudioCompPair(Engine &, const AudioCompPair &, const juce::File &newFolder);
void printAudioCompPairAsync(Engine &, std::shared_ptr<const AudioCompPair>, const juce::File &newFolder,
                              std::function<bool()> ownerAlive, std::function<void(juce::Result)>);
juce::Result applyAudioCompPair(Session&, const AudioCompPair&, bool& changed);

struct CueWarpPair
{
    Session first, second;
    int renderTrack = -1;
    juce::Range<double> beats;
    juce::String previousFit, cueId, cueName, currentSource;
    int currentPitchSemitones = 0;
    float currentTrimDb = 0.f;
    AudioCompContext context = AudioCompContext::track;
    lyria::CueWarpFit candidate;
};
juce::Result prepareCueWarpPair(const Session &, const lyria::Take &, const lyria::CueWarpReview &,
                                const std::vector<juce::int64> &boundaries, int cue, AudioCompContext, CueWarpPair &);
juce::Result printCueWarpPair(Engine &, const CueWarpPair &, const juce::File &newFolder);
void printCueWarpPairAsync(Engine &, CueWarpPair, const juce::File &newFolder,
                            std::function<bool()> ownerAlive, std::function<void(juce::Result)>);

struct CueMixAudition
{
    using Record = ComparisonFileStamp;
    Session current, draft;
    std::vector<std::pair<juce::File, lyria::ExcerptSource>> sources;
    std::vector<Record> records;
    juce::String currentLabel, draftLabel, scopeName;
    std::array<juce::String, 2> draftRecordSHA256;
    std::optional<lyria::CueReplacementChoice> replacement;
    bool replacementDrafts = false;
    int pitchSemitones = 0;
    float clipTrimDb = 0.f;
};
juce::Result prepareTakeMixAudition(const Session& current, Session draft, juce::Range<double>,
                                    const juce::String& takeName, CueMixAudition&);
juce::Result prepareCueMixAudition(const Session &, const lyria::Take &, const lyria::CueWarpReview &,
                                  const std::vector<juce::int64> &boundaries, int cue, CueMixAudition &,
                                  std::vector<lyria::CueWarpFit>* placements = nullptr);
juce::Result prepareSelectedCueMixAudition(const Session &, const lyria::Take &, const lyria::CueWarpReview &,
                                          const std::vector<juce::int64> &boundaries, int cue, CueMixAudition &,
                                          std::vector<lyria::CueWarpFit>* placements = nullptr);
juce::Result checkInstrumentPartTrack(const Session&, juce::Range<double>, const juce::String& destinationTrack,
                                     int& trackIndex);
juce::Result fitInstrumentPart(Session&, const lyria::Take&, juce::Range<double>, const lyria::TakeExcerpt&,
                              const juce::String& destinationTrack, int& resultTrack);
juce::Result prepareInstrumentPartMixAudition(const Session&, const lyria::Take&, const lyria::InstrumentPartTarget&,
                                              const lyria::TakeExcerpt&, CueMixAudition&,
                                              const lyria::ReviewedInstrumentPart* first = nullptr,
                                              const juce::String& destinationTrack = {},
                                              const lyria::PlacedInstrumentFit* placed = nullptr,
                                              const lyria::ComparedTake* candidate = nullptr,
                                              bool surroundingBars = false);
bool sameCueMixRouting(const Session& compared, const Session& current);
juce::Result prepareSavedCueDraftAudition(const Session &, const juce::File& first, const juce::File& second,
                                         CueMixAudition &);
juce::Result prepareSavedCueDraftAudition(const Session &, const juce::File& first, const juce::File& second,
                                        const juce::String& sectionId, CueMixAudition &,
                                        std::array<std::vector<lyria::CueWarpFit>, 2>* placements = nullptr);
struct SavedCueDraftScope { juce::String sectionId, name; }; // Empty section ID compares the entire fit.
juce::Result savedCueDraftScopes(const Session &, const juce::File& first, const juce::File& second,
                                std::vector<SavedCueDraftScope> &);

class CueAuditionFiles final
{
public:
    explicit CueAuditionFiles(int semitones = 0, float trimDb = 0.f);
    CueAuditionFiles(const juce::String& first, const juce::String& second);
    ~CueAuditionFiles();
    juce::Result begin();
    juce::File current() const { return folder.getChildFile(currentName); }
    juce::File draft() const { return folder.getChildFile(draftName); }

private:
    juce::File folder;
    juce::String currentName = "Current mix.wav", draftName;
    JUCE_DECLARE_NON_COPYABLE(CueAuditionFiles)
};
void renderCueMixAuditionAsync(std::shared_ptr<Engine>, CueMixAudition, std::function<bool()> ownerAlive,
                               std::function<void(juce::Result, std::shared_ptr<CueAuditionFiles>)>,
                               bool transientElastic = false);
void renderDeviceSettingsPairAsync(std::shared_ptr<Engine>, DeviceSettingsPair, juce::String effectName,
                                   std::function<bool()> ownerAlive,
                                   std::function<void(juce::Result, std::shared_ptr<CueAuditionFiles>)>);
void renderVersionMixPairAsync(std::shared_ptr<Engine>, VersionMixPair, std::function<bool()> ownerAlive,
                               std::function<void(juce::Result, std::shared_ptr<CueAuditionFiles>)>);
struct MidiCompBaseline
{
    std::shared_ptr<CueAuditionFiles> files;
    juce::String inputDigest, wavDigest;
};
struct MidiCompAudition
{
    std::shared_ptr<const MidiCompBaseline> baseline;
    std::shared_ptr<CueAuditionFiles> alternate;
    bool reusedCurrent = false;
    juce::File current() const { return baseline->files->current(); }
    juce::File draft() const { return alternate->draft(); }
};
void renderMidiCompPairAsync(std::shared_ptr<Engine>, std::shared_ptr<const MidiCompPair>,
                            std::shared_ptr<const MidiCompBaseline>, std::shared_ptr<const std::atomic<bool>>,
                            std::function<bool()> ownerAlive,
                            std::function<void(juce::Result, std::shared_ptr<MidiCompAudition>)>);

struct SavedCueComparison
{
    juce::File receipt;
    juce::String trackId, clipId, cueName, currentSource, draftSource;
    juce::Range<double> beats;
    juce::Time saved;
    AudioCompContext context = AudioCompContext::track;
    int currentPitchSemitones = 0, draftPitchSemitones = 0;
    float currentTrimDb = 0.f, draftTrimDb = 0.f;
};
std::vector<SavedCueComparison> savedCueComparisons(const juce::File &project, const juce::String &trackId,
                                                    const juce::String &clipId, const juce::String &source);
juce::Result reopenCueComparison(const juce::File &project, const juce::File &receipt,
                                 juce::File &current, juce::File &draft);
} // namespace studio
