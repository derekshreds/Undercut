#pragma once

#include "../Model/Session.h"
#include "KeyStore.h"
#include "LyriaImageReferences.h"
#include "LyriaAlternateOrigin.h"
#include "RhythmGuide.h"
#include "ScoreGuide.h"
#include <array>
#include <condition_variable>
#include <functional>
#include <juce_audio_formats/juce_audio_formats.h>
#include <mutex>
#include <optional>

namespace studio::beatmap { struct Analysis; }

namespace studio::lyria
{
constexpr int maxBriefCharacters = 8000;
constexpr int maxArrangementCharacters = 8000;
constexpr int maxCueDirectionCharacters = 800;
constexpr int maxPartChordsCharacters = 220;

enum class OutputFormat { wav, mp3 };
enum class InstrumentSource { part, loop, oneShot };

struct SectionTarget
{
    juce::String id,name;
    double startBeat=0,endBeat=0,seconds=0,bpm=0;
};
enum class InstrumentRole { bass, drums, percussion, chords, lead, texture, importedAudio };
enum class InstrumentPartScope { song, loop, section };
struct PartFitClipRange
{
    juce::String trackId, clipId;
    bool operator==(const PartFitClipRange& other) const { return trackId == other.trackId && clipId == other.clipId; }
};
struct InstrumentPartTarget
{
    InstrumentRole role = InstrumentRole::bass;
    InstrumentPartScope scope = InstrumentPartScope::loop;
    SectionTarget timing;
    int bars = 0;
    double endBpm = 120.;
    bool wholeBars = false, variableTempo = false;
    std::optional<PartFitClipRange> fitClip{}; // Local clip range used for generation timing or a fitted placement.
    bool operator==(const InstrumentPartTarget& other) const;
};
enum class PartMode { major, minor, harmonicMinor, melodicMinor, dorian, phrygian, lydian, mixolydian, locrian };
struct PartHarmony
{
    int root = -1;
    PartMode mode = PartMode::major;
    juce::String chords;
    bool empty() const { return root < 0 && chords.trim().isEmpty(); }
    bool operator==(const PartHarmony& other) const
    {
        return root == other.root && mode == other.mode && chords == other.chords;
    }
};
juce::String partRootName(int);
juce::String partModeName(PartMode);
struct ArrangementCue
{
    juce::String sectionId, name, direction;
    int startMs = 0, endMs = 0;
    double startBpm = 0., endBpm = 0.;
    PartHarmony harmony;
    bool operator==(const ArrangementCue& other) const
    {
        return sectionId == other.sectionId && name == other.name && direction == other.direction &&
               startMs == other.startMs && endMs == other.endMs &&
               startBpm == other.startBpm && endBpm == other.endBpm && harmony == other.harmony;
    }
};
struct DraftCuePlacement
{
    struct Row
    {
        juce::String name, existingId;
        juce::Range<double> beats;
        bool operator==(const Row& other) const
        {
            return name == other.name && existingId == other.existingId && beats == other.beats;
        }
    };
    double anchor = 0.;
    juce::Range<double> beats;
    std::vector<Row> rows;
    juce::String conductor;
    bool addIntro = false, addEnd = false;
};
// The current editor can follow marker history independently of saved draft files.
class DraftCueBindings
{
public:
    enum class Change { unchanged, linked, detached };
    void remember(const std::vector<ArrangementCue>& before, const std::vector<ArrangementCue>& after);
    Change refresh(const Session&, std::vector<ArrangementCue>&);
private:
    using Targets = std::vector<juce::String>;
    Targets assigned;
    std::vector<Targets> choices;
    bool attached = false;
};
enum class AudioReferenceOriginKind { audio, instrument };
struct AudioReferenceOrigin
{
    juce::String trackId, clipId, sourceSHA256;
    juce::Range<double> beats;
    AudioReferenceOriginKind kind = AudioReferenceOriginKind::audio;

    bool canReturnToComp() const { return kind == AudioReferenceOriginKind::audio && clipId.isNotEmpty(); }

    bool operator==(const AudioReferenceOrigin& other) const
    {
        return trackId == other.trackId && clipId == other.clipId && sourceSHA256 == other.sourceSHA256 &&
               beats == other.beats && kind == other.kind;
    }
};
struct AudioReference
{
    juce::String relativePath, sha256;
    juce::int64 bytes = 0;
    double seconds = 0., strength = 0.5;
    juce::String label;
    std::optional<AudioReferenceOrigin> origin;

    bool operator==(const AudioReference& other) const
    {
        return relativePath == other.relativePath && sha256 == other.sha256 && bytes == other.bytes &&
               seconds == other.seconds && strength == other.strength && label == other.label && origin == other.origin;
    }
    bool operator!=(const AudioReference& other) const { return !(*this == other); }
};
struct Brief
{
    juce::String title, direction, lyrics, key;
    double bpm = 120;
    int seconds = 90;
    bool instrumental = true;
    juce::String scoreGuide;
    RhythmGuide rhythmGuide;
    HarmonyGuide harmonyGuide;
    std::optional<SectionTarget> section; // Local provenance. Explicit reviewed score text is separate.
    OutputFormat outputFormat = OutputFormat::wav;
    std::vector<ArrangementCue> arrangement;
    std::vector<ImageReference> images;
    std::optional<AlternateOrigin> alternate;
    std::optional<InstrumentPartTarget> instrumentPart;
    std::optional<PartScoreSource> partScore;
    GenerationProvider provider = GenerationProvider::lyria;
    InstrumentSource instrumentSource = InstrumentSource::part;
    std::optional<AudioReference> audioReference;
    std::optional<InstrumentRole> portablePartRole; // Fitting role loaded from take provenance, independent of request geometry.
};
inline constexpr auto draftsFolder = "Sources/Generations/Drafts";
struct Draft
{
    Brief brief;
    juce::File file;
    juce::Time created;
    bool followsProjectTempo = false;
};
juce::Result saveDraft(const juce::File& project, const Brief&, Draft&, const juce::String& credential = {},
                       bool followsProjectTempo = false);
juce::Result readDraft(const juce::File& project, const juce::File& file, Draft&);
std::vector<Draft> drafts(const juce::File& project);
juce::Result exportDraft(const juce::File& project, const juce::File& savedDraft, const juce::File& destination,
                        const juce::String& credential = {});
juce::Result importDraft(const juce::File& project, const juce::File& package, Draft&,
                        const juce::String& credential = {});

struct Take
{
    Brief brief;
    juce::File directory, audio;
    juce::String returnedText, created, requestId;
    int outputOrdinal = 1, outputCount = 1;
    double duration = 0;
    bool rejected = false, shortlisted = false;
};

inline constexpr auto portableTakeFormat = "Undercut portable take";
juce::Result exportPortableTake(const juce::File& project, const Take&, const juce::File& archive,
                                const std::function<bool()>& cancel = {});
juce::Result importPortableTake(const juce::File& project, const juce::File& archive, Take&, bool& added,
                                const std::function<bool()>& cancel = {});
juce::Result importAudioTake(const juce::File& project, const juce::File& audio, Take&, bool& added,
                             const std::function<bool()>& cancel = {});

inline constexpr auto takeShortlistFilename = "Shortlist.json";
bool isTakeShortlistPath(const juce::String& relative);
juce::Result readTakeShortlist(const juce::File& project, const juce::File&, bool& shortlisted);
juce::Result setShortlisted(const juce::File& project, Take&, bool);
inline constexpr auto takeRejectionFilename = "Rejection.json";
bool isTakeRejectionPath(const juce::String& relative);
juce::var encodeTakeRejection(const juce::String& takeId, bool rejected);
// Keep the caller's legacy inline value when this take has no rejection mark.
juce::Result readTakeRejection(const juce::File& project, const juce::File&, bool& rejected);

enum class LibraryStatus { all, available, rejected, shortlisted };
enum class LibrarySection { all, unassigned, named };
enum class CueKind { section, timed, fitted };
struct LibraryCue
{
    juce::String id, name;
    CueKind kind = CueKind::section;
};
struct LibraryEntry
{
    juce::String text;
    std::vector<LibraryCue> cues;
};
struct LibraryFilter
{
    juce::String query, sectionId;
    LibraryStatus status = LibraryStatus::all;
    LibrarySection section = LibrarySection::all;
};
struct LibraryRows
{
    std::vector<size_t> indices;
    int selected = -1;
};
std::vector<LibraryEntry> indexLibrary(const Session&, const std::vector<Take>&);
LibraryRows filterLibrary(const Session&, const std::vector<Take>&, const std::vector<LibraryEntry>&,
                          const LibraryFilter&, const juce::File& selected = {});
juce::String sectionAtPlayhead(const Session&, double beat);

struct ExcerptSource
{
    double sampleRate = 0.;
    juce::int64 frames = 0, bytes = 0;
    juce::uint64 fileId = 0;
    juce::Time modified;
    int channels = 0;
};

inline constexpr auto maxTakeFitAnchors = maxPartFitAnchors;
using TakeFitAnchor = PartFitAnchor;
inline constexpr std::array cueFadeChoicesMs{0, 5, 15, 40, 100};
struct CueEdgeFades
{
    int inMs = 0, outMs = 0;
    bool operator==(const CueEdgeFades& other) const noexcept { return inMs == other.inMs && outMs == other.outMs; }
    bool operator!=(const CueEdgeFades& other) const noexcept { return !(*this == other); }
};

struct TakeExcerpt
{
    ExcerptSource source;
    juce::Range<juce::int64> frames; // Half-open source range at the file's native rate.
    std::vector<TakeFitAnchor> fitAnchors{}; // Interior positions. Source and destination endpoints are implicit.
    double pitchSemitones = 0.; // Applied only to a reviewed fit.
    std::optional<float> clipTrimDb{}; // An explicit pre-effects level for the fitted clip.
    std::optional<CueEdgeFades> edgeFades{};
};
struct ReviewedInstrumentPart
{
    Take take;
    InstrumentPartTarget target;
    TakeExcerpt excerpt;
};
inline constexpr auto partFitDraftsFolder = "Sources/Generations/Part fit drafts";
struct PartFitDraft
{
    juce::File file;
    juce::String name, source, sourceSHA256;
    juce::Time created;
    juce::int64 sourceBytes = 0;
    juce::String takeRecordSHA256;
};
juce::Result savePartFitDraft(const Session&, const ReviewedInstrumentPart&, const juce::String& trackId,
                             const juce::String& name, PartFitDraft&);
juce::Result readPartFitDraft(const juce::File& project, const juce::File&, PartFitDraft&);
std::vector<PartFitDraft> partFitDrafts(const juce::File& project);
juce::Result openPartFitDraft(const Session&, const juce::File&, ReviewedInstrumentPart&, juce::String& trackId);
juce::Result capturePartFitRecipe(const Session&, const ReviewedInstrumentPart&, const juce::String& trackId,
                                 juce::var& recipe);
juce::Result describePartFitRecipe(const juce::var&, PartFitDraft& source);
struct ReusablePartFit
{
    Take take;
    TakeExcerpt excerpt;
    std::optional<juce::Range<double>> anchorRange;
};
juce::Result readPartFitForReuse(const Session&, const juce::File&, ReusablePartFit&);
juce::Result retargetPartFit(const Session&, const ReusablePartFit&, const InstrumentPartTarget&, bool keepAnchors,
                            ReviewedInstrumentPart&);
struct ComparedTake
{
    juce::File audio;
    juce::String requestId, audioSHA256, takeRecordSHA256, label;
    ExcerptSource source;
    juce::int64 recordBytes = 0;
    juce::Time recordModified;
    juce::uint64 recordFileId = 0;
    bool filesMatch() const;
};
struct RestoredPartFitRecipe
{
    ReusablePartFit source;
    ComparedTake identity;
    std::optional<InstrumentPartTarget> exactTarget;
    juce::String destinationTrack, timingIssue;
};
juce::Result restorePartFitRecipe(const Session&, const juce::var&, RestoredPartFitRecipe&);
struct AudioVariationTarget
{
    AudioReferenceOrigin origin;
    ComparedTake source;
    int track = -1, clip = -1;

  private:
    juce::File project;
    juce::String geometrySHA256;
    std::vector<std::pair<juce::File, ExcerptSource>> files;
    friend juce::Result resolveAudioVariationTarget(const Session&, const Take&, AudioVariationTarget&);
    friend juce::Result validateAudioVariationTarget(const Session&, const AudioVariationTarget&, int&, int&);
};
struct PlacedInstrumentFit
{
    ReviewedInstrumentPart reviewed;
    juce::String trackId, clipId;
    juce::Range<double> destination;
    ComparedTake source;
    juce::String conductor, fitSHA256, portableFitSHA256;
    bool trimBypassed = false;
};
bool isPlacedInstrumentFitCandidate(const Clip&);
juce::Result retainPlacedInstrumentFit(const Session&, const Take&, const TakeExcerpt&, Clip&);
juce::Result reopenPlacedInstrumentFit(const Session&, const juce::String& trackId,
                                      const juce::String& clipId, PlacedInstrumentFit&);
juce::Result validatePlacedInstrumentFit(const Session&, const PlacedInstrumentFit&, int& track, int& clip);
juce::Result revisePlacedInstrumentFit(Session&, const PlacedInstrumentFit&, const TakeExcerpt&, int& track, int& clip);
bool canTryPlacedInstrumentAlternate(const PlacedInstrumentFit&, const Take&);
juce::Result capturePlacedInstrumentAlternate(const Session&, const PlacedInstrumentFit&, const Take&, ComparedTake&);
juce::Result revisePlacedInstrumentFit(Session&, const PlacedInstrumentFit&, const Take& candidate, const TakeExcerpt&,
                                       int& track, int& clip, const ComparedTake* candidateProof = nullptr);
juce::Result captureComparedTake(const Session&, const Take&, ComparedTake&, Take* authenticated = nullptr);
juce::Result prepareTimelineLayer(const juce::File& project, Take&, ComparedTake&);
juce::Result reopenComparedTake(const Session&, const ComparedTake&, juce::Range<double> seconds, Take&, TakeExcerpt&);
juce::Result reopenComparedTakeWindow(const Session&, const ComparedTake&, juce::Range<juce::int64> window,
                                      juce::Range<double> seconds, Take&, TakeExcerpt&);
juce::Result captureAlternateParentComparison(const Session&, const Take& alternate, std::array<ComparedTake, 2>&,
                                               std::array<juce::Range<juce::int64>, 2>&);
juce::Result draftComparedExcerptAlternate(const Session&, const ComparedTake&, juce::Range<juce::int64> frames, Brief&);

inline constexpr auto takeComparisonFolder = "Comparisons/Generated takes";
struct TakeComparisonSource
{
    juce::String relativeAudio, requestId, audioSHA256, takeRecordSHA256;
    juce::int64 bytes = 0;
};
struct TakeComparisonBookmark
{
    juce::File file;
    juce::String title;
    juce::Time created;
    juce::Range<double> seconds;
    std::array<TakeComparisonSource, 2> sources;
};
using TakeComparisonWindows = std::array<std::optional<juce::Range<juce::int64>>, 2>;
juce::Result saveTakeComparison(const Session&, const std::array<ComparedTake, 2>&, juce::Range<double>,
                                TakeComparisonBookmark&);
juce::Result saveTakeComparison(const Session&, const std::array<ComparedTake, 2>&, juce::Range<double>,
                                const TakeComparisonWindows&, TakeComparisonBookmark&);
juce::Result readTakeComparison(const juce::File& project, const juce::File&, TakeComparisonBookmark&);
std::vector<TakeComparisonBookmark> takeComparisons(const juce::File& project);
juce::Result reopenTakeComparison(const Session&, const juce::File&, std::array<ComparedTake, 2>&,
                                  juce::Range<double>&);
juce::Result reopenTakeComparison(const Session&, const juce::File&, std::array<ComparedTake, 2>&,
                                  juce::Range<double>&, TakeComparisonWindows&);

struct TakeGrooveGrid
{
    int firstBar = 0, bars = 0;
    juce::int64 firstBarFrames = 0, maxFrames = 0;
    juce::String conductor;
};

struct CueWarpSection
{
    juce::String id, name;
    juce::Range<double> beats;
};
struct CueWarpOrigin
{
    juce::String trackId, clipId, sourceSHA256;
    juce::File receipt;
    juce::File audio;
    ExcerptSource source;
    ClipGain gain;
};
struct CueWarpReview
{
    juce::File audio;
    ExcerptSource source;
    std::vector<CueWarpSection> sections;
    std::vector<juce::int64> boundaries;
    juce::String conductor;
    bool scaledSuggestions = false;
    std::optional<CueWarpOrigin> revision;
    juce::String alternateSourceSHA256;
    int pitchSemitones = 0;
    float clipTrimDb = 0.f;
    juce::String cueOutputId; // Output of a newly placed single cue. Empty selects Master.
    juce::String cueTargetTrackId; // Existing audio track for a selected cue, when chosen.
    std::vector<CueEdgeFades> cueEdgeFades; // Follows sections. An empty vector selects Off for every cue.
    bool replaceSingleCue = false; // Review pinned to a placed one-cue clip.
    bool importedSource = false;
    int embeddedCueCount = -1; // Initial imported-audio review only. Zero uses proportional boundaries.
    bool separateClips = false;
};
struct CueReplacementChoice
{
    CueWarpReview review;
    juce::String requestId, takeRecordSHA256, fitRecordSHA256;
};
juce::Result captureCueReplacementChoice(const Session&, const Take&, const CueWarpReview&,
                                        const std::vector<juce::int64>&, CueReplacementChoice&);
juce::Result reopenCueReplacementChoice(const Session&, const CueReplacementChoice&, Take&, CueWarpReview&);
inline constexpr auto cueDraftsFolder = "Sources/Generations/Cue Drafts";
struct CueDraft
{
    juce::File file;
    juce::String name, source, sourceSHA256, baselineReceipt, recordSHA256;
    juce::Time created;
    juce::int64 sourceBytes = 0;
};
juce::Result saveCueDraft(const Session&, const Take&, const CueWarpReview&, const juce::String& name, CueDraft&);
juce::Result readCueDraft(const juce::File& project, const juce::File&, CueDraft&);
std::vector<CueDraft> cueDrafts(const juce::File& project);
juce::Result openCueDraft(const Session&, const juce::File&, Take&, CueWarpReview&, CueDraft* saved = nullptr);
juce::Result reopenComparedCueDraft(const Session&, const juce::File&, const juce::String& recordSHA256,
                                   const juce::String& sectionId, Take&, CueWarpReview&, CueDraft&);
struct CueAttackSuggestion
{
    size_t boundary = 0;
    juce::int64 originalFrame = 0, attackFrame = 0;
};
struct CueWarpFit
{
    int track = -1;
    int clip = -1;
    juce::File audio, receipt;
    ExcerptSource source;
    juce::var record;
    juce::String expectedSourceSHA256;
    std::optional<CueWarpOrigin> previousSource;
    bool reuseReceipt = false;
    bool appendToTrack = false;
};

struct ExcerptLane
{
    int track = -1, clip = -1;
    juce::String laneId;
    bool added = false;
};
enum class ExcerptLaneAnchor { clipLocal, playhead };

struct FittedCompPlan
{
    juce::File project;
    Take take;
    TakeExcerpt excerpt;
    juce::String trackId, clipId, clipSource;
    juce::Range<double> beats, stackSeconds;
    std::shared_ptr<const AudioVariationTarget> variationTarget;
};

struct FittedCompMedia
{
    juce::File file;
    juce::int64 bytes = 0;
    juce::Time modified;
    juce::uint64 id = 0;
};

class StagedFittedComp
{
  public:
    ~StagedFittedComp();
    const FittedCompPlan& plan() const { return proposal; }
    const FittedCompMedia& media() const { return audio; }
    bool filesMatch() const;

  private:
    StagedFittedComp() = default;
    FittedCompPlan proposal;
    FittedCompMedia audio;
    ExcerptSource source, receipt;
    juce::var recipe;
    juce::String key, audioSHA256, receiptSHA256;
    juce::File scratch;
    juce::uint64 scratchId = 0;

    friend juce::Result stageFittedComp(const FittedCompPlan&, std::shared_ptr<const StagedFittedComp>&,
                                        const std::function<bool()>&);
    friend juce::Result publishFittedComp(const StagedFittedComp&, FittedCompMedia&);
    JUCE_DECLARE_NON_COPYABLE(StagedFittedComp)
};

struct ProviderReceiptSpec
{
    juce::String model, endpoint, prompt, payloadSHA256;
};

struct Receipt
{
    juce::File path;
    juce::var record;

  private:
    juce::String redactionKey;
    juce::String payload;
    friend class Job;
    friend juce::Result receive(const juce::File &, const Brief &, const juce::var &, Take &, Receipt *);
    friend juce::Result beginReceipt(const juce::File &, const Brief &, Receipt &, const juce::String &);
    friend juce::Result beginProviderReceipt(const juce::File &, const Brief &, const ProviderReceiptSpec &,
                                             Receipt &, const juce::String &);
    friend juce::Result readProviderReceipt(const juce::File &, const juce::String &, const juce::String &,
                                            const juce::String &, Brief &, Receipt &, const juce::String &,
                                            const juce::String &);
    friend juce::Result rememberProviderJob(Receipt &, const juce::String &);
    friend juce::Result receiveProviderAudio(const juce::File &, const Brief &, const juce::MemoryBlock &,
                                             const juce::String &, const juce::String &, Take &, Receipt &);
    friend juce::Result finishReceipt(Receipt &, const juce::String &, const juce::String &, const Take *,
                                      const juce::String &);
};

juce::Result matchNamedSection(const Session&, const juce::String& sectionId, Brief&);
juce::Result matchedSectionBounds(const Session&,const Brief&,juce::Range<double>&);
juce::Result timedSongBounds(const Session&, const Brief&, juce::Range<double>&);
juce::Result draftSongArrangement(const Session&, Brief&);
juce::String instrumentRoleName(InstrumentRole);
std::optional<InstrumentRole> reviewedFitRole(const Brief&);
juce::Result describeInstrumentPart(const Session&, InstrumentRole, InstrumentPartScope, const juce::String& sectionId,
                                    InstrumentPartTarget&);
juce::Result describeInstrumentPartClipFit(const Session&, InstrumentRole, const PartFitClipRange&,
                                           InstrumentPartTarget&);
juce::Result refreshInstrumentPartFitTarget(const Session&, const InstrumentPartTarget&, InstrumentPartTarget&);
juce::Result draftInstrumentPart(const Session&, const InstrumentPartTarget&, Brief&);
juce::Result draftInstrumentPartArrangement(const Session&, Brief&);
juce::Result instrumentPartBounds(const Session&, const Brief&, juce::Range<double>&,
                                  const InstrumentPartTarget* reviewed = nullptr);
juce::Result validatePartScore(const Session&, const Brief&);
juce::Result previewDraftCuePlacement(const Session&, const Brief&, double startBeat, DraftCuePlacement&);
juce::Result placeDraftCues(Session&, Brief&, const DraftCuePlacement&, int& added);
juce::String arrangementCueRange(const ArrangementCue&);
juce::Result validateArrangement(const Brief&);
juce::var requestBody(const Brief &);
juce::Result requestBody(const juce::File& project, const Brief&, juce::var&);
juce::Result prepareSamplePrompt(const Brief&, juce::String&, const juce::String& credential = {});
struct RequestPreview
{
    juce::String prompt, payloadSHA256, modelName, revision, requestedFormat;
    int images = 0;
};
juce::Result previewRequest(const juce::File& project, const Brief&, const juce::String& credential, RequestPreview&);
juce::Result collectImageReference(const juce::File& project, const juce::File& source, ImageReference&);
juce::Result readImageReference(const juce::File& project, const ImageReference&, juce::MemoryBlock&);
juce::Result collectAudioReference(const juce::File& project, const juce::File& reviewedWav, AudioReference&,
                                   double strength = 0.5);
juce::Result readAudioReference(const juce::File& project, const AudioReference&, juce::MemoryBlock&);
juce::Result resolveAudioReference(const juce::File& project, const AudioReference&, juce::File&);
juce::Result decodeAudioReference(const juce::var& brief, std::optional<AudioReference>&);
juce::Result captureAudioReferenceOrigin(const Session&, const juce::String& trackId, const juce::String& clipId,
                                         juce::Range<double>, AudioReferenceOrigin&, const std::function<bool()>& cancel = {});
juce::Result resolveAudioVariationTarget(const Session&, const Take&, AudioVariationTarget&);
juce::Result validateAudioVariationTarget(const Session&, const AudioVariationTarget&, int& track, int& clip);
juce::Result fitAudioVariationLayer(Session&, const Take&, const TakeExcerpt&, const AudioVariationTarget&, int& resultTrack);
juce::Result draftSectionAlternate(const Session&, const Take&, const juce::String& sectionId, Brief&);
juce::Result readAlternateParent(const juce::File& project, const AlternateOrigin&, Take&, TakeExcerpt&);
juce::Result receive(const juce::File &project, const Brief &, const juce::var &interaction, Take &,
                     Receipt * = nullptr);
juce::Result receiveProviderAudio(const juce::File& project, const Brief&, const juce::MemoryBlock& bytes,
                                  const juce::String& mime, const juce::String& remoteId, Take&, Receipt&);
std::vector<Take> library(const juce::File &project);
bool hasPlacedTakeSource(const Clip&);
juce::Result readPlacedTakeSource(const juce::File& project, const Clip&, Take&);
juce::String placedTakeLaneSourcePath(const Clip&, const juce::String& takeId);
juce::Result readPlacedTakeLaneSource(const juce::File& project, const Clip&, const juce::String& takeId, Take&);
juce::Result setRejected(const juce::File &project, Take &, bool);
// Attach a library source at the selected region's visible start. Repeated requests reuse its aligned lane.
juce::Result attachAsTake(Session&, const Take&, int trackIndex, int clipIndex, juce::String& laneId, bool& added);
juce::Result fitToSection(Session&,const Take&,juce::Range<double>,int& resultTrack);
juce::Result inspectExcerptSource(const juce::File& project, const Take&, ExcerptSource&);
juce::Result suggestInstrumentPartRange(const juce::File& project, const Take&, const ExcerptSource&,
                                        juce::Range<juce::int64>&, const std::function<bool()>& cancel = {});
struct PartPulseReview
{
    juce::Range<juce::int64> frames;
    std::vector<juce::int64> attacks;
    double pulsesPerMinute = 0., earlyPulse = 0., latePulse = 0.;
    int detected = 0;
    bool changes = false;
};
juce::Result reviewInstrumentPartPulse(const juce::File& project, const Take&, const TakeExcerpt&, PartPulseReview&,
                                       const std::function<bool()>& cancel = {});
struct PartAnchorSuggestion
{
    std::vector<TakeFitAnchor> anchors;
    int added = 0;
    double largestMoveMs = 0.;
};
juce::Result suggestPartFitAnchors(const Session&, juce::Range<double> destination, const TakeExcerpt&,
                                   const PartPulseReview&, const GrooveTemplate&, double strength,
                                   PartAnchorSuggestion&);
std::vector<double> partFitMidiOnsets(const Session&, const PartFitClipRange&, juce::Range<double> destination);
juce::Result suggestPartFitAnchors(const Session&, juce::Range<double> destination, const TakeExcerpt&,
                                   const PartPulseReview&, const std::vector<double>& midiOnsets, double strength,
                                   PartAnchorSuggestion&);
struct PartTuningReview
{
    juce::Range<juce::int64> frames;
    double frequencyHz = 0., centsFromNearest = 0.;
    int midiNote = -1;
};
juce::Result reviewAudioTuning(juce::AudioFormatReader&, juce::Range<juce::int64>, PartTuningReview&,
                               const std::function<bool()>& cancel = {});
juce::Result reviewInstrumentPartTuning(const juce::File& project, const Take&, const TakeExcerpt&, PartTuningReview&,
                                        const std::function<bool()>& cancel = {});
juce::Range<juce::int64> cueSourceFrames(const ArrangementCue&, const ExcerptSource&);
juce::Result planTakeGrooveGrid(const Session&, double playhead, const ExcerptSource&, TakeGrooveGrid&);
juce::Result prepareTakeGrooveReference(const Session&, const Take&, const TakeExcerpt&, const TakeGrooveGrid&, Session&);
juce::Result prepareTakeTriggerReference(const Session&, const Take&, const TakeExcerpt&, double startBeat, Session&);
juce::Result captureTakeGroove(const Session& current, const Session& reference, const beatmap::Analysis&,
                              int firstBar, int bars, const juce::String& name, GrooveTemplate&);
juce::Result excerptDestination(const Session&, const juce::String& sectionId, juce::Range<double>&);
juce::Result validateTakeFitAnchors(const Session&, juce::Range<double> destination, const TakeExcerpt&);
juce::Result validateTakeFitPitch(double pitchSemitones);
juce::Result fitExcerpt(Session&, const Take&, juce::Range<double>, const TakeExcerpt&, int& resultTrack);
juce::Result placeExcerptAtPlayhead(Session&, const Take&, const TakeExcerpt&, double beat, int& resultTrack,
                                  const juce::String& destinationTrack = {});
juce::Result reviewSectionCues(const Session&, const Take&, CueWarpReview&);
juce::Result suggestCueAttacks(const juce::File& project, const CueWarpReview&, size_t cueIndex,
                               std::vector<CueAttackSuggestion>&, const std::function<bool()>& cancel = {});
juce::String cueWarpOriginalPath(const juce::String& clipId);
juce::String cueWarpSinglePath(const juce::String& clipId);
juce::String cueWarpSingleRevisionPath(const Clip&);
bool isSingleCueRevisionName(const juce::String&);
juce::String cueWarpRevisionPath(const Clip&);
bool isCueWarpRevisionName(const juce::String&);
juce::Result reopenSectionCues(const Session&, const juce::String& trackId, const juce::String& clipId,
                               Take&, CueWarpReview&);
juce::String cuePitchText(int semitones);
juce::String cueTrimText(float decibels);
bool readCueTrim(const juce::var& value, float& decibels);
bool matchesCueVariant(const CueWarpReview&, const Take&);
juce::Result reviewCueVariant(const Session&, const CueWarpReview&, const Take&, CueWarpReview&);
enum class CueFitPurpose { edit, audition };
juce::Result checkCuePlacementDestination(const Session&, const CueWarpReview&);
juce::Result fitSectionCues(Session&, const Take&, const CueWarpReview&, const std::vector<juce::int64>&,
                           CueWarpFit&, CueFitPurpose = CueFitPurpose::edit);
juce::Result fitSectionCue(Session&, const Take&, const CueWarpReview&, const std::vector<juce::int64>&,
                          int selectedCue, CueWarpFit&, CueFitPurpose = CueFitPurpose::edit);
juce::Result fitSectionClips(Session&, const Take&, const CueWarpReview&, const std::vector<juce::int64>&,
                            std::vector<CueWarpFit>&);
juce::Result fingerprintCueWarpFit(CueWarpFit&);
juce::Result fingerprintCueWarpFits(std::vector<CueWarpFit>&);
juce::Result publishCueWarpFit(const CueWarpFit&);
juce::Result attachExcerptAsTake(Session&, const Take&, const TakeExcerpt&, const juce::String& trackId,
                                 const juce::String& clipId, double anchorBeat, ExcerptLane&,
                                 ExcerptLaneAnchor = ExcerptLaneAnchor::clipLocal);
juce::Result planFittedComp(const Session&, const Take&, const TakeExcerpt&, const juce::String& trackId,
                            const juce::String& clipId, juce::Range<double> localBeats, FittedCompPlan&);
juce::Result planAudioVariationComp(const Session&, const Take&, const TakeExcerpt&, const AudioVariationTarget&, FittedCompPlan&);
juce::Result planAudioVariationComp(const Session&, const Take&, const TakeExcerpt&, const AudioVariationTarget&,
                                     juce::Range<double> clipLocalBeats, FittedCompPlan&);
juce::Result stageFittedComp(const FittedCompPlan&, std::shared_ptr<const StagedFittedComp>&,
                             const std::function<bool()>& cancelled = {});
juce::Result prepareStagedFittedCompScene(const Session& baseline, const StagedFittedComp&, Session& audition, ExcerptLane&);
juce::Result publishFittedComp(const StagedFittedComp&, FittedCompMedia&);
juce::Result prepareFittedComp(const FittedCompPlan&, FittedCompMedia&);
juce::Result attachFittedComp(Session&, const FittedCompPlan&, const FittedCompMedia&, ExcerptLane&);
juce::Result place(Session &, const Take &, double beat, int replaceTrack, int replaceClip, int &resultTrack,
                   double maximumLengthBeats = 0, int appendTrack = -1);

juce::Result beginReceipt(const juce::File &project, const Brief &, Receipt &,
                          const juce::String &apiKey = {});
juce::Result beginProviderReceipt(const juce::File& project, const Brief&, const ProviderReceiptSpec&, Receipt&,
                                  const juce::String& secret = {});
juce::Result readProviderReceipt(const juce::File& project, const juce::String& requestId, const juce::String& model,
                                 const juce::String& endpoint, Brief&, Receipt&, const juce::String& secret = {},
                                 const juce::String& conditionedEndpoint = {});
juce::Result recoverProviderTake(const juce::File& project, Receipt&, Take&, bool& found);
juce::Result rememberProviderJob(Receipt&, const juce::String& remoteId);
juce::Result finishReceipt(Receipt &, const juce::String &status, const juce::String &message,
                           const Take *take = nullptr, const juce::String &interactionId = {});
juce::String serviceError(const juce::var &payload, int httpStatus, const juce::String &apiKey);

class Job final : private juce::Thread
{
  public:
    using Completion = std::function<void(juce::Result, Take)>;
    Job();
    ~Job() override;
    bool start(const juce::File &, Brief, juce::String apiKey, Completion);
    void cancelRequest();
    bool busy() const
    {
        return isThreadRunning();
    }

  private:
    void run() override;
    juce::Result perform(Take &, Receipt &);
    juce::File folder;
    Brief brief;
    juce::String key;
    Completion complete;
    std::mutex networkMutex;
    std::condition_variable networkWake;
};
} // namespace studio::lyria
