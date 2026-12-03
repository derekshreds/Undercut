#include "MidiTakeCompare.h"
#include "Engine.h"
#include "ReferenceAudition.h"
#include "../Model/Automation.h"
#include "../Model/Comp.h"
#include "../Model/Conductor.h"
#include "../Model/DeviceComparison.h"
#include "../Model/DeviceSlots.h"
#include "../Model/Elastic.h"
#include "../Model/Freeze.h"
#include "../Model/MidiComp.h"
#include "../Model/ProjectMedia.h"
#include "../Model/PublishFile.h"
#include "../Model/Timeline.h"
#include "Builtins.h"
#include <juce_audio_formats/juce_audio_formats.h>
#include <juce_cryptography/juce_cryptography.h>
#include <filesystem>
#include <set>
#include <tuple>
namespace studio
{
using namespace juce;
namespace
{
Result comparisonRange(const Session &session, Range<double> beats, bool keepRelativeLevels = false)
{
    const ConductorMap clock(session);
    if (beats.isEmpty() || !std::isfinite(beats.getStart()) || !std::isfinite(beats.getEnd()) ||
        beats.getStart() < 0. || beats.getEnd() > clock.barStart(std::max(1, session.bars)))
        return Result::fail("The comparison range extends outside the project timeline.");
    const auto frames = clock.beatToFrame(beats.getEnd(), session.renderRate) -
                        clock.beatToFrame(beats.getStart(), session.renderRate);
    if (frames >= std::ceil(reference::minimumPairSeconds(keepRelativeLevels) * session.renderRate))
        return Result::ok();
    return Result::fail(keepRelativeLevels ? "Choose a cue at least 50 ms long to hear it in the mix."
                                           : "Choose at least 400 ms for loudness-matched comparison.");
}
void configureComparison(Session &session, Range<double> beats)
{
    // A zero tail retains full clip fades and automation instead of shortening regions at the audition out.
    session.loopStart = beats.getStart();
    session.loopEnd = beats.getEnd();
    session.renderBits = 32;
    session.exportTailSeconds = 0.;
}
void collectComparisonAudio(const Session& session, StringArray& referenced)
{
    for (const auto& channel : session.tracks)
    {
        if (const auto& print = channel.freeze)
        {
            referenced.addIfNotAlreadyThere(print->mainFile);
            referenced.addIfNotAlreadyThere(print->keyFile);
            const auto directory = print->mainFile.upToLastOccurrenceOf("/", true, false);
            if (print->mainLatencyFrames > 0)
                referenced.addIfNotAlreadyThere(directory + freeze::leadName(*print, false));
            if (print->keyLatencyFrames > 0)
                referenced.addIfNotAlreadyThere(directory + freeze::leadName(*print, true));
            for (const auto& output : print->outputs)
            {
                referenced.addIfNotAlreadyThere(directory + freeze::outputName(output.bus, false));
                if (print->keyLatencyFrames > 0)
                    referenced.addIfNotAlreadyThere(directory + freeze::outputName(output.bus, true));
            }
            continue;
        }
        if (channel.type == "audio")
            for (const auto& clip : channel.clips)
            {
                referenced.addIfNotAlreadyThere(clip.file);
                for (const auto& lane : clip.takes)
                    referenced.addIfNotAlreadyThere(lane.file);
            }
    }
}
void stampComparisonAudio(const File& folder, const StringArray& paths, std::vector<ComparisonFileStamp>& records)
{
    for (const auto& path : paths)
    {
        File audio;
        if (path.isNotEmpty() && projectMedia::resolvePath(folder, path, audio).wasOk() && audio.existsAsFile())
            records.push_back(ComparisonFileStamp::capture(audio));
    }
}
std::pair<int, int> findMidiComp(const Session& session, const String& trackId, const String& clipId)
{
    for (int i = 0; i < int(session.tracks.size()); ++i)
    {
        const auto& track = session.tracks[size_t(i)];
        if (track.id != trackId || track.type != "midi" || track.freeze) continue;
        for (int j = 0; j < int(track.clips.size()); ++j)
            if (track.clips[size_t(j)].id == clipId) return {i, j};
    }
    return {-1, -1};
}
} // namespace
Result prepareVersionMixPair(const Session& current, const File& revision, VersionMixPair& out)
{
    Session previous;
    if (auto status = loadProjectVersion(current, revision, previous); status.failed()) return status;
    const auto beats = timeline::bounds(current, true);
    if (auto range = comparisonRange(current, beats); range.failed()) return range;
    if (auto range = comparisonRange(previous, beats); range.failed())
        return Result::fail("The loop must fit the saved version and contain at least 400 ms in both mixes.");
    out = {current, std::move(previous), beats};
    return Result::ok();
}
Result prepareDeviceSettingsPair(const Session& session, int track, int slot, bool mix, DeviceSettingsPair& out)
{
    const auto* effect = automation::device(session, {track, slot});
    if (slot == -1 || !effect || effect->identifier.isEmpty() ||
        (track >= 0 && freeze::ownsSlot(session.tracks[size_t(track)], slot)))
        return Result::fail("Choose an editable effect in the rack.");
    if (effect->bypass)
        return Result::fail("Turn on the effect before comparing its settings.");
    if (!deviceComparison::validState(effect->settingsA))
        return Result::fail("Store settings in A before comparing.");
    if (!deviceComparison::validState(effect->state))
        return Result::fail("The current effect settings are unavailable.");
    if (effect->settingsA == effect->state)
        return Result::fail("The current settings already match A.");
    const auto beats = timeline::bounds(session, true);
    if (auto valid = comparisonRange(session, beats); valid.failed()) return valid;
    auto stored = session, current = session;
    automation::device(stored, {track, slot})->state = effect->settingsA;
    configureComparison(stored, beats);
    configureComparison(current, beats);
    out = {std::move(stored), std::move(current), mix ? -1 : track};
    return Result::ok();
}
Result prepareMidiTakePair(const Session &s, int tr, int ci, const String &a, const String &b,
                           MidiTakePair &output)
{
    if (!isPositiveAndBelow(tr, int(s.tracks.size())) ||
        !isPositiveAndBelow(ci, int(s.tracks[size_t(tr)].clips.size())))
        return Result::fail("Choose a MIDI clip.");
    const auto &track = s.tracks[size_t(tr)];
    const auto &clip = track.clips[size_t(ci)];
    if (track.type != "midi" || track.freeze)
        return Result::fail("Choose a live instrument track.");
    if (a == b)
        return Result::fail("Choose two different performances.");
    auto find = [&](const String &id) -> const MidiTake *
    {
        for (const auto &t : clip.midiComp.takes)
            if (t.id == id)
                return &t;
        return nullptr;
    };
    const auto *x = find(a);
    const auto *y = find(b);
    if (!x || !y)
        return Result::fail("One of the selected MIDI takes is unavailable.");
    MidiTakePair pair;
    pair.from = clip.beat + std::max({clip.midiComp.viewStart, x->start, y->start}) - clip.midiComp.viewStart;
    pair.to = clip.beat +
              std::min({clip.midiComp.viewStart + clip.length, x->start + x->length, y->start + y->length}) -
              clip.midiComp.viewStart;
    if (pair.to <= pair.from)
        return Result::fail("These takes have no common section in the visible clip.");
    pair.first = s;
    pair.second = s;
    pair.track = tr;
    pair.trackId = track.id;
    pair.clipId = clip.id;
    pair.firstId = a;
    pair.secondId = b;
    pair.firstName = x->name;
    pair.secondName = y->name;
    for (auto *copy : {&pair.first, &pair.second})
    {
        auto &c = copy->tracks[size_t(tr)].clips[size_t(ci)];
        if (auto r = midiComp::selectRange(c, copy == &pair.first ? a : b, pair.from - clip.beat,
                                           pair.to - clip.beat);
            r.failed())
            return r;
        copy->loopStart = pair.from;
        copy->loopEnd = pair.to;
        copy->renderBits = 32;
        copy->exportTailSeconds = std::max(1.5, s.exportTailSeconds);
    }
    output = std::move(pair);
    return Result::ok();
}

Result prepareMidiCompPair(const Session& session, const String& trackId, const String& clipId,
                          const String& takeId, Range<double> local, AudioCompContext context, MidiCompPair& output)
{
    const auto [row, column] = findMidiComp(session, trackId, clipId);
    if (row < 0) return Result::fail("Choose a live MIDI comp.");
    const auto& clip = session.tracks[size_t(row)].clips[size_t(column)];
    const auto& takes = clip.midiComp.takes;
    const auto take = std::find_if(takes.begin(), takes.end(), [&](const auto& candidate) { return candidate.id == takeId; });
    if (take == takes.end()) return Result::fail("The selected MIDI take is unavailable.");
    if (local.isEmpty() || !std::isfinite(local.getStart()) || !std::isfinite(local.getEnd()) ||
        local.getStart() < 0. || local.getEnd() > clip.length)
        return Result::fail("Choose a beat range inside the clip.");
    constexpr double tolerance = 1.e-10;
    if (local.getStart() + clip.midiComp.viewStart < take->start - tolerance ||
        local.getEnd() + clip.midiComp.viewStart > take->start + take->length + tolerance)
        return Result::fail("Choose a range fully covered by the selected MIDI take.");

    MidiCompPair pair;
    pair.beats = local + clip.beat;
    if (auto range = comparisonRange(session, pair.beats); range.failed()) return range;
    pair.trackId = trackId;
    pair.clipId = clipId;
    pair.takeName = take->name;
    pair.renderTrack = context == AudioCompContext::track ? row : -1;
    pair.first = session;
    configureComparison(pair.first, pair.beats);
    pair.second = pair.first;
    auto& draft = pair.second.tracks[size_t(row)].clips[size_t(column)];
    if (auto selected = midiComp::selectRange(draft, takeId, local.getStart(), local.getEnd()); selected.failed())
        return selected;
    if (midiComp::sameVisiblePerformance(clip, draft))
        return Result::fail("The chosen take and current comp play the same MIDI in this range.");
    output = std::move(pair);
    return Result::ok();
}

Result applyMidiCompPair(Session& live, const MidiCompPair& pair)
{
    if (live.folder != pair.first.folder || live.bpm != pair.first.bpm ||
        !sameCueMixRouting(pair.first, live) ||
        JSON::toString(conductorSettings(live), true, 17) != JSON::toString(conductorSettings(pair.first), true, 17))
        return Result::fail("The arrangement or mix changed. Compare the MIDI range again.");
    const auto [row, column] = findMidiComp(live, pair.trackId, pair.clipId);
    const auto [beforeRow, beforeColumn] = findMidiComp(pair.first, pair.trackId, pair.clipId);
    const auto [afterRow, afterColumn] = findMidiComp(pair.second, pair.trackId, pair.clipId);
    if (row < 0 || beforeRow < 0 || afterRow < 0)
        return Result::fail("The compared MIDI clip is no longer available.");
    auto& target = live.tracks[size_t(row)].clips[size_t(column)];
    const auto& before = pair.first.tracks[size_t(beforeRow)].clips[size_t(beforeColumn)];
    const auto& after = pair.second.tracks[size_t(afterRow)].clips[size_t(afterColumn)];
    if (target.beat != before.beat || target.length != before.length || target.file != before.file ||
        target.midiTicksPerQuarter != before.midiTicksPerQuarter || !midiComp::sameVisiblePerformance(target, before) ||
        JSON::toString(midiComp::encode(target), true, 17) != JSON::toString(midiComp::encode(before), true, 17))
        return Result::fail("The MIDI clip or takes changed. Compare the MIDI range again.");
    target.notes = after.notes;
    target.controls = after.controls;
    target.midiComp = after.midiComp;
    return Result::ok();
}

Result prepareAudioCompPair(const Session &session, const String &trackId, const String &clipId,
                            const String &takeId, Range<double> localBeats, AudioCompContext context,
                            AudioCompPair &output, std::optional<Range<double>> surroundingBeats)
{
    const auto track = std::find_if(session.tracks.begin(), session.tracks.end(),
                                    [&](const auto &value) { return value.id == trackId; });
    if (track == session.tracks.end() || track->type != "audio" || track->freeze)
        return Result::fail("Choose an unfrozen audio comp.");
    const auto clip = std::find_if(track->clips.begin(), track->clips.end(),
                                   [&](const auto &value) { return value.id == clipId; });
    if (clip == track->clips.end() || clip->takes.size() < 2)
        return Result::fail("Choose an audio clip with alternate takes.");
    const auto take = std::find_if(clip->takes.begin(), clip->takes.end(),
                                   [&](const auto &value) { return value.id == takeId; });
    if (take == clip->takes.end())
        return Result::fail("The selected take is unavailable.");
    if (!std::isfinite(localBeats.getStart()) || !std::isfinite(localBeats.getEnd()) ||
        localBeats.getStart() < 0. || localBeats.getEnd() > clip->length || localBeats.getLength() < 1. / 960.)
        return Result::fail("Choose an increasing beat range inside the clip.");

    const ConductorMap clock(session);
    AudioCompPair pair;
    pair.beats = localBeats + clip->beat;
    const auto renderedBeats = surroundingBeats.value_or(pair.beats);
    if (!renderedBeats.contains(pair.beats))
        return Result::fail("The listening range must include the compared comp edit.");
    if (auto r = comparisonRange(session, renderedBeats, surroundingBeats.has_value()); r.failed()) return r;
    File source;
    if (auto r = projectMedia::resolvePath(session.folder, take->file, source); r.failed())
        return r;
    pair.sources.push_back(ComparisonFileStamp::capture(source));
    AudioFormatManager formats;
    formats.registerBasicFormats();
    std::unique_ptr<AudioFormatReader> pcm(formats.createReaderFor(source));
    if (!pcm || pcm->lengthInSamples <= 0 || !(pcm->sampleRate > 0.))
        return Result::fail("The selected take audio could not be read.");
    const double first = elastic::sourceAt(*clip, localBeats.getStart(), clock);
    const double last = elastic::sourceAt(*clip, localBeats.getEnd(), clock);
    const double mediaLength = double(pcm->lengthInSamples) / pcm->sampleRate - take->offset;
    const double coverage = take->length < 0. ? mediaLength : std::min(take->length, mediaLength);
    constexpr double edgeTolerance = 1.e-10;
    if (first < take->start - edgeTolerance || last > take->start + coverage + edgeTolerance || last <= first)
        return Result::fail("The selected take must cover the full comparison range. Adjust the clip beats.");
    StringArray originalPaths{clip->file};
    for (const auto& item : clip->takes)
        originalPaths.addIfNotAlreadyThere(item.file);
    for (const auto& path : originalPaths)
    {
        File audio;
        if (auto resolved = projectMedia::resolvePath(session.folder, path, audio);
            resolved.wasOk() && audio != source && audio.existsAsFile())
            pair.sources.push_back(ComparisonFileStamp::capture(audio));
    }
    if (!pair.sourcesMatch())
        return Result::fail("The original comp audio changed while preparing the comparison.");

    const auto trackIndex = int(std::distance(session.tracks.begin(), track));
    const auto clipIndex = size_t(std::distance(track->clips.begin(), clip));
    pair.renderTrack = context == AudioCompContext::track ? trackIndex : -1;
    pair.trackId = trackId;
    pair.clipId = clipId;
    pair.takeId = takeId;
    pair.takeName = take->name;
    pair.takeFile = take->file;
    pair.context = context;
    pair.first = session;
    configureComparison(pair.first, renderedBeats);
    pair.second = pair.first;
    auto &candidate = pair.second.tracks[size_t(trackIndex)].clips[clipIndex];
    if (auto r = comp::selectRange(candidate, takeId, localBeats.getStart(), localBeats.getEnd(), clock); r.failed())
        return r;
    output = std::move(pair);
    return Result::ok();
}

Result applyAudioCompPair(Session& live, const AudioCompPair& pair, bool& changed)
{
    changed = false;
    if (live.folder != pair.first.folder || !sameCueMixRouting(pair.first, live) || live.bpm != pair.first.bpm ||
        JSON::toString(conductorSettings(live), true, 17) != JSON::toString(conductorSettings(pair.first), true, 17))
        return Result::fail("The arrangement or mix changed. Compare the take range again.");
    if (!pair.sourcesMatch())
        return Result::fail("The original comp audio changed. Compare the take range again.");
    const auto find = [&](auto& scene) {
        using ClipPointer = decltype(&scene.tracks.front().clips.front());
        const auto channel = std::find_if(scene.tracks.begin(), scene.tracks.end(),
                                         [&](const auto& t) { return t.id == pair.trackId; });
        if (channel == scene.tracks.end() || channel->type != "audio" || channel->freeze) return ClipPointer{};
        const auto clip = std::find_if(channel->clips.begin(), channel->clips.end(),
                                      [&](const auto& c) { return c.id == pair.clipId; });
        return clip != channel->clips.end() ? &*clip : ClipPointer{};
    };
    auto* target = find(live);
    const auto* before = find(pair.first);
    const auto* after = find(pair.second);
    const auto sameRanges = [](const auto& a, const auto& b) {
        return std::equal(a.begin(), a.end(), b.begin(), b.end(), [](const CompRange& x, const CompRange& y) {
            return std::tie(x.takeId, x.start, x.end) == std::tie(y.takeId, y.start, y.end);
        });
    };
    const auto sameTake = [](const AudioTake& a, const AudioTake& b) {
        return std::tie(a.id, a.file, a.start, a.offset, a.length) == std::tie(b.id, b.file, b.start, b.offset, b.length);
    };
    const auto sameMarker = [](const ElasticMarker& a, const ElasticMarker& b) {
        return std::tie(a.beat, a.sourceSeconds, a.tempoRatioToNext) ==
               std::tie(b.beat, b.sourceSeconds, b.tempoRatioToNext);
    };
    const auto state = [](const Clip& clip) {
        return std::tie(clip.file, clip.beat, clip.length, clip.offset, clip.compOrigin, clip.crossfadeMs, clip.timeLocked,
                        clip.elastic.enabled, clip.elastic.pitchSemitones, clip.elastic.viewStart);
    };
    if (!target || !before || !after || state(*target) != state(*before) || target->gain != before->gain ||
        !std::equal(target->takes.begin(), target->takes.end(), before->takes.begin(), before->takes.end(), sameTake) ||
        !std::equal(target->elastic.markers.begin(), target->elastic.markers.end(),
                    before->elastic.markers.begin(), before->elastic.markers.end(), sameMarker) ||
        !sameRanges(target->compRanges, before->compRanges))
        return Result::fail("The compared clip or comp changed. Compare the take range again.");
    if (!sameRanges(before->compRanges, after->compRanges))
    {
        target->compRanges = after->compRanges;
        changed = true;
    }
    return Result::ok();
}

Result prepareCueWarpPair(const Session &session, const lyria::Take &take, const lyria::CueWarpReview &review,
                           const std::vector<int64> &boundaries, int cue, AudioCompContext context, CueWarpPair &output)
{
    if (!review.revision || review.sections.empty() || cue < -1 || cue >= int(review.sections.size()))
        return Result::fail("Open the saved section fit and choose a listening range first.");
    CueWarpPair pair;
    pair.second = session;
    if (auto r = lyria::fitSectionCues(pair.second, take, review, boundaries, pair.candidate); r.failed()) return r;
    const auto &clip = session.tracks[size_t(pair.candidate.track)].clips[size_t(pair.candidate.clip)];
    pair.currentSource = clip.file;
    pair.currentPitchSemitones = int(clip.elastic.pitchSemitones);
    pair.currentTrimDb = clip.gain.trimDb;
    pair.beats = cue < 0 ? Range<double>{clip.beat, clip.beat + clip.length} : review.sections[size_t(cue)].beats;
    if (auto r = comparisonRange(session, pair.beats); r.failed()) return r;
    if (cue >= 0)
    {
        pair.cueId = review.sections[size_t(cue)].id;
        pair.cueName = review.sections[size_t(cue)].name;
    }
    pair.previousFit = review.revision->receipt.getRelativePathFrom(session.folder).replaceCharacter('\\', '/');
    pair.context = context;
    pair.renderTrack = context == AudioCompContext::track ? pair.candidate.track : -1;
    pair.first = session;
    configureComparison(pair.first, pair.beats);
    configureComparison(pair.second, pair.beats);
    output = std::move(pair);
    return Result::ok();
}

ComparisonFileStamp ComparisonFileStamp::capture(const File& file)
{
    return {file, file.getSize(), file.getLastModificationTime(), file.getFileIdentifier()};
}
bool ComparisonFileStamp::matchesDisk() const
{
    return file.existsAsFile() && !file.isSymbolicLink() && file.getSize() == bytes && file.getLastModificationTime() == modified &&
           file.getFileIdentifier() == fileId;
}
bool AudioCompPair::sourcesMatch() const
{
    return !sources.empty() &&
           std::all_of(sources.begin(), sources.end(), std::mem_fn(&ComparisonFileStamp::matchesDisk));
}

namespace
{
Result prepareCueVariant(const Session &session, const lyria::Take &take, const lyria::CueWarpReview &review,
                         const std::vector<int64> &boundaries, lyria::CueFitPurpose purpose, Range<double> beats,
                         Session &variant, std::vector<std::pair<File, lyria::ExcerptSource>>& sources, int selected = -1,
                         std::vector<lyria::CueWarpFit>* placements = nullptr)
{
    variant = session;
    if (selected < 0 && review.separateClips)
    {
        std::vector<lyria::CueWarpFit> fits;
        if (auto r = lyria::fitSectionClips(variant, take, review, boundaries, fits); r.failed()) return r;
        if (auto r = lyria::fingerprintCueWarpFits(fits); r.failed()) return r;
        sources.emplace_back(fits.front().audio, fits.front().source);
        if (placements) *placements = std::move(fits);
        configureComparison(variant, beats);
        return Result::ok();
    }
    lyria::CueWarpFit fit;
    const auto prepared = selected >= 0 ? lyria::fitSectionCue(variant, take, review, boundaries, selected, fit, purpose)
                                        : lyria::fitSectionCues(variant, take, review, boundaries, fit, purpose);
    if (prepared.failed()) return prepared;
    if (selected >= 0 || placements)
    {
        if (auto r = lyria::fingerprintCueWarpFit(fit); r.failed()) return r;
    }
    sources.emplace_back(fit.audio, fit.source);
    if (fit.previousSource)
        sources.emplace_back(fit.previousSource->audio, fit.previousSource->source);
    if (placements) placements->push_back(std::move(fit));
    configureComparison(variant, beats);
    return Result::ok();
}

Result prepareCueListeningPair(const Session &session, const lyria::Take &take, const lyria::CueWarpReview &review,
                               const std::vector<int64> &boundaries, int cue, bool selectedOnly, CueMixAudition &output,
                               std::vector<lyria::CueWarpFit>* placements)
{
    if (review.sections.empty() || cue < (selectedOnly ? 0 : -1) || cue >= int(review.sections.size()))
        return Result::fail("Choose a cue to hear in the mix.");
    const auto beats = cue >= 0 ? review.sections[size_t(cue)].beats
                                : Range<double>{review.sections.front().beats.getStart(), review.sections.back().beats.getEnd()};
    if (auto r = comparisonRange(session, beats, true); r.failed()) return r;

    CueMixAudition pair;
    if (selectedOnly && review.replaceSingleCue)
    {
        lyria::CueReplacementChoice choice;
        if (auto r = lyria::captureCueReplacementChoice(session, take, review, boundaries, choice); r.failed()) return r;
        pair.records = {ComparisonFileStamp::capture(take.directory.getChildFile("take.json")), ComparisonFileStamp::capture(review.revision->receipt)};
        pair.replacement = std::move(choice);
    }
    const auto purpose = cue < 0 || review.replaceSingleCue ? lyria::CueFitPurpose::audition : lyria::CueFitPurpose::edit;
    if (auto r = prepareCueVariant(session, take, review, boundaries, purpose, beats,
                                  pair.draft, pair.sources, selectedOnly ? cue : -1, placements); r.failed()) return r;
    if (placements)
    {
        StringArray referenced;
        collectComparisonAudio(session, referenced);
        stampComparisonAudio(session.folder, referenced, pair.records);
        const auto record = take.directory.getChildFile("take.json");
        if (record.existsAsFile()) pair.records.push_back(ComparisonFileStamp::capture(record));
    }
    pair.pitchSemitones = review.pitchSemitones;
    pair.clipTrimDb = review.clipTrimDb;
    if (selectedOnly)
    {
        pair.currentLabel = "Current mix";
        pair.draftLabel = (review.replaceSingleCue ? "Replacement - " : "New cue - ") +
                          review.sections[size_t(cue)].name.substring(0, review.replaceSingleCue ? 25 : 31) + " (" +
                          lyria::cuePitchText(pair.pitchSemitones) + ", " + lyria::cueTrimText(pair.clipTrimDb) + ")";
    }
    pair.current = session;
    configureComparison(pair.current, beats);
    output = std::move(pair);
    return Result::ok();
}
}

Result prepareCueMixAudition(const Session &session, const lyria::Take &take, const lyria::CueWarpReview &review,
                             const std::vector<int64> &boundaries, int cue, CueMixAudition &output,
                             std::vector<lyria::CueWarpFit>* placements)
{
    return prepareCueListeningPair(session, take, review, boundaries, cue, false, output, placements);
}

Result prepareSelectedCueMixAudition(const Session &session, const lyria::Take &take, const lyria::CueWarpReview &review,
                                     const std::vector<int64> &boundaries, int cue, CueMixAudition &output,
                                     std::vector<lyria::CueWarpFit>* placements)
{
    return prepareCueListeningPair(session, take, review, boundaries, cue, true, output, placements);
}

Result checkInstrumentPartTrack(const Session& session, Range<double> beats, const String& destinationTrack,
                                int& trackIndex)
{
    const auto destination = std::find_if(session.tracks.begin(), session.tracks.end(), [&](const auto& track) {
        return track.id == destinationTrack;
    });
    if (destination == session.tracks.end() || destination->type != "audio" || destination->freeze)
        return Result::fail("Choose an available audio track for the part.");
    if (std::any_of(destination->clips.begin(), destination->clips.end(), [&](const auto& clip) {
            return beats.intersects({clip.beat, clip.beat + clip.length});
        }))
        return Result::fail("The fit overlaps a clip on " + destination->name + ". Choose a clear track or add as a take.");

    trackIndex = int(destination - session.tracks.begin());
    return Result::ok();
}

Result fitInstrumentPart(Session& session, const lyria::Take& take, Range<double> beats,
                         const lyria::TakeExcerpt& excerpt, const String& destinationTrack, int& resultTrack)
{
    if (destinationTrack.isEmpty())
    {
        const bool solo = std::any_of(session.tracks.begin(), session.tracks.end(), [](const auto& track) { return track.solo; });
        if (auto result = lyria::fitExcerpt(session, take, beats, excerpt, resultTrack); result.failed()) return result;
        session.tracks[size_t(resultTrack)].solo = solo;
        return Result::ok();
    }
    int index = -1;
    if (auto r = checkInstrumentPartTrack(session, beats, destinationTrack, index); r.failed()) return r;
    int temporary = -1;
    if (auto r = lyria::fitExcerpt(session, take, beats, excerpt, temporary); r.failed()) return r;
    session.tracks[size_t(index)].clips.push_back(std::move(session.tracks.back().clips.front()));
    session.tracks.pop_back();
    resultTrack = index;
    return Result::ok();
}

Result prepareInstrumentPartMixAudition(const Session& session, const lyria::Take& take,
                                        const lyria::InstrumentPartTarget& reviewed, const lyria::TakeExcerpt& excerpt,
                                        CueMixAudition& output, const lyria::ReviewedInstrumentPart* first,
                                        const String& destinationTrack, const lyria::PlacedInstrumentFit* placed,
                                        const lyria::ComparedTake* candidate, bool surroundingBars)
{
    Range<double> beats;
    if (placed) beats = placed->destination;
    else if (auto r = lyria::instrumentPartBounds(session, take.brief, beats, &reviewed); r.failed()) return r;
    if (auto r = comparisonRange(session, beats, true); r.failed()) return r;
    CueMixAudition pair;
    pair.draft = session;
    int track = -1;
    if (placed)
    {
        if (first) return Result::fail("Compare the revision with the placed clip.");
        int clip = -1;
        if (auto r = lyria::revisePlacedInstrumentFit(pair.draft, *placed, take, excerpt, track, clip, candidate);
            r.failed()) return r;
    }
    else if (auto r = fitInstrumentPart(pair.draft, take, beats, excerpt, destinationTrack, track); r.failed()) return r;
    const auto route = placed || destinationTrack.isNotEmpty() ? " on " + pair.draft.tracks[size_t(track)].name : String{};
    pair.current = session;
    pair.currentLabel = placed ? "Placed fit / " + placed->reviewed.take.brief.title + route : "Current mix";
    if (first)
    {
        Range<double> firstBeats;
        if (auto r = lyria::instrumentPartBounds(session, first->take.brief, firstBeats, &first->target); r.failed()) return r;
        if (first->target.role != reviewed.role || firstBeats != beats)
            return Result::fail("Choose fits for the same instrument role and project beat range.");
        if (first->take.audio == take.audio && first->excerpt.frames == excerpt.frames &&
            first->excerpt.fitAnchors == excerpt.fitAnchors && first->excerpt.pitchSemitones == excerpt.pitchSemitones &&
            first->excerpt.clipTrimDb.value_or(0.f) == excerpt.clipTrimDb.value_or(0.f) &&
            first->excerpt.edgeFades.value_or(lyria::CueEdgeFades{}) == excerpt.edgeFades.value_or(lyria::CueEdgeFades{}))
            return Result::fail("Choose a different take, source range, beat alignment, pitch, level or fade for B.");
        if (auto r = fitInstrumentPart(pair.current, first->take, beats, first->excerpt, destinationTrack, track); r.failed()) return r;
        pair.currentLabel = "Mix + " + first->take.brief.title + route;
        pair.sources.emplace_back(first->take.audio, first->excerpt.source);
    }
    if (surroundingBars)
    {
        const ConductorMap clock(session);
        beats = {clock.barStart(jmax(0, clock.barAt(beats.getStart()) - 1)),
                 clock.barStart(jmin(session.bars, clock.barsForEnd(beats.getEnd()) + 1))};
    }
    configureComparison(pair.current, beats);
    configureComparison(pair.draft, beats);
    pair.draftLabel = placed ? "Reviewed fit / " + take.brief.title + route : "Mix + " + take.brief.title + route;
    pair.sources.emplace_back(take.audio, excerpt.source);

    StringArray referenced;
    collectComparisonAudio(session, referenced);
    stampComparisonAudio(session.folder, referenced, pair.records);
    const auto record = take.directory.getChildFile("take.json");
    if (record.existsAsFile()) pair.records.push_back(ComparisonFileStamp::capture(record));
    if (first)
    {
        const auto firstRecord = first->take.directory.getChildFile("take.json");
        if (firstRecord != record && firstRecord.existsAsFile())
            pair.records.push_back(ComparisonFileStamp::capture(firstRecord));
    }
    output = std::move(pair);
    return Result::ok();
}

Result prepareTakeMixAudition(const Session& current, Session draft, Range<double> range,
                              const String& takeName, CueMixAudition& output)
{
    if (current.folder != draft.folder) return Result::fail("Compare the take in its original project.");
    if (auto status = comparisonRange(current, range, true); status.failed()) return status;
    if (auto status = comparisonRange(draft, range, true); status.failed()) return status;
    CueMixAudition pair;
    StringArray referenced;
    collectComparisonAudio(current, referenced);
    collectComparisonAudio(draft, referenced);
    stampComparisonAudio(current.folder, referenced, pair.records);
    pair.current = current;
    pair.draft = std::move(draft);
    configureComparison(pair.current, range);
    configureComparison(pair.draft, range);
    pair.currentLabel = "Current mix";
    pair.draftLabel = "Mix with " + takeName;
    output = std::move(pair);
    return Result::ok();
}

bool sameCueMixRouting(const Session& compared, const Session& current)
{
    auto slot = [](const PluginSlot& a, const PluginSlot& b) {
        return a.instanceId == b.instanceId && a.identifier == b.identifier && a.classId == b.classId &&
               a.bypass == b.bypass && a.sidechainTrackId == b.sidechainTrackId && a.state == b.state;
    };
    auto chain = [&](const auto& a, const auto& b) {
        return std::equal(a.begin(), a.end(), b.begin(), b.end(), slot);
    };
    auto lanes = [](const auto& a, const auto& b) {
        return std::equal(a.begin(), a.end(), b.begin(), b.end(), [](const ParameterLane& x, const ParameterLane& y) {
            return x.instanceId == y.instanceId && x.parameterId == y.parameterId &&
                   x.parameterIndex == y.parameterIndex && x.initialValue == y.initialValue &&
                   x.enabled == y.enabled && x.discrete == y.discrete && x.points == y.points;
        });
    };
    auto send = [](const Send& a, const Send& b) {
        return a.targetId == b.targetId && a.enabled == b.enabled && a.preFader == b.preFader &&
               a.gain == b.gain && a.automation == b.automation &&
               a.balance == b.balance && a.balanceAutomation == b.balanceAutomation;
    };
    auto track = [&](const Track& a, const Track& b) {
        return a.id == b.id && a.type == b.type && a.outputId == b.outputId &&
               a.instrument == b.instrument && a.instrumentSourceId == b.instrumentSourceId &&
               a.instrumentBus == b.instrumentBus && a.mute == b.mute && a.solo == b.solo &&
               a.gain == b.gain && a.pan == b.pan && a.automation == b.automation &&
               a.panAutomation == b.panAutomation && slot(a.instrumentPlugin, b.instrumentPlugin) &&
               chain(a.inserts, b.inserts) && chain(a.postFx, b.postFx) &&
               lanes(a.parameterLanes, b.parameterLanes) &&
               std::equal(a.sends.begin(), a.sends.end(), b.sends.begin(), b.sends.end(), send);
    };
    return compared.master == current.master && compared.renderRate == current.renderRate &&
           chain(compared.masterInserts, current.masterInserts) && chain(compared.masterPostFx, current.masterPostFx) &&
           lanes(compared.masterParameterLanes, current.masterParameterLanes) &&
           std::equal(compared.tracks.begin(), compared.tracks.end(), current.tracks.begin(), current.tracks.end(), track);
}

namespace
{
struct OpenedCueDraft
{
    lyria::Take take;
    lyria::CueWarpReview review;
    lyria::CueDraft saved;
};
Result openSavedCueDraftPair(const Session &session, const File& first, const File& second,
                             OpenedCueDraft& a, OpenedCueDraft& b)
{
    if (first == second) return Result::fail("Choose two different saved cue drafts.");
    if (auto r = lyria::openCueDraft(session, first, a.take, a.review, &a.saved); r.failed())
        return Result::fail("Draft A. " + r.getErrorMessage());
    if (auto r = lyria::openCueDraft(session, second, b.take, b.review, &b.saved); r.failed())
        return Result::fail("Draft B. " + r.getErrorMessage());
    return Result::ok();
}
bool sameCue(const lyria::CueWarpSection& a, const lyria::CueWarpSection& b)
{
    return a.id == b.id && a.beats == b.beats;
}
bool sameDraftBaseline(const lyria::CueWarpOrigin& a, const lyria::CueWarpOrigin& b)
{
    return a.trackId == b.trackId && a.clipId == b.clipId && a.receipt == b.receipt && a.gain == b.gain;
}
Result checkWholeFit(const lyria::CueWarpReview& a, const lyria::CueWarpReview& b)
{
    if (a.replaceSingleCue || b.replaceSingleCue)
        return Result::fail("Choose the named cue to compare saved replacement drafts.");
    if (a.sections.size() != b.sections.size() ||
        !std::equal(a.sections.begin(), a.sections.end(), b.sections.begin(), sameCue))
        return Result::fail("Choose drafts for the same song sections.");
    if (a.revision.has_value() != b.revision.has_value() ||
        (a.revision && !sameDraftBaseline(*a.revision, *b.revision)))
        return Result::fail("Compare two first fits, or two revisions of the same placed fit.");
    return Result::ok();
}
Result checkSelectedDraftPair(const Session& session, const lyria::CueWarpReview& a, const lyria::CueWarpReview& b)
{
    if (a.replaceSingleCue || b.replaceSingleCue)
        return a.replaceSingleCue && b.replaceSingleCue && a.revision && b.revision &&
            sameDraftBaseline(*a.revision, *b.revision) ? Result::ok()
            : Result::fail("Choose two replacement drafts for the same placed cue.");
    if (a.cueOutputId != b.cueOutputId || a.cueTargetTrackId != b.cueTargetTrackId)
        return Result::fail("Choose drafts with the same Cue destination to compare one cue.");
    return lyria::checkCuePlacementDestination(session, a);
}
template <typename Predicate>
int findReviewedCue(const lyria::CueWarpReview& review, Predicate&& predicate)
{
    const auto found = std::find_if(review.sections.begin(), review.sections.end(), predicate);
    return found == review.sections.end() ? -1 : int(found - review.sections.begin());
}
}

Result savedCueDraftScopes(const Session &session, const File& first, const File& second,
                            std::vector<SavedCueDraftScope>& output)
{
    OpenedCueDraft left, right;
    if (auto r = openSavedCueDraftPair(session, first, second, left, right); r.failed()) return r;
    const auto& a = left.review;
    const auto& b = right.review;
    std::vector<SavedCueDraftScope> scopes;
    if (checkWholeFit(a, b).wasOk()) scopes.push_back({{}, "Entire fit"});
    const auto selected = checkSelectedDraftPair(session, a, b);
    if (selected.wasOk())
        for (const auto& cue : a.sections)
            if (findReviewedCue(b, [&](const auto& section) { return sameCue(cue, section); }) >= 0 &&
                comparisonRange(session, cue.beats, true).wasOk())
                scopes.push_back({cue.id, cue.name});
    if (scopes.empty())
        return selected.failed() ? selected : Result::fail("These drafts have no shared named cue long enough to compare.");
    output = std::move(scopes);
    return Result::ok();
}

Result prepareSavedCueDraftAudition(const Session &session, const File& first, const File& second, CueMixAudition &output)
{
    return prepareSavedCueDraftAudition(session, first, second, {}, output);
}

Result prepareSavedCueDraftAudition(const Session &session, const File& first, const File& second,
                                     const String& sectionId, CueMixAudition &output,
                                     std::array<std::vector<lyria::CueWarpFit>, 2>* placements)
{
    CueMixAudition pair;
    pair.records = {ComparisonFileStamp::capture(first), ComparisonFileStamp::capture(second)};
    OpenedCueDraft left, right;
    if (auto r = openSavedCueDraftPair(session, first, second, left, right); r.failed()) return r;
    const auto& a = left.review;
    const auto& b = right.review;
    for (const auto* review : {&a, &b})
        if (review->revision) pair.records.push_back(ComparisonFileStamp::capture(review->revision->receipt));
    pair.replacementDrafts = a.replaceSingleCue && b.replaceSingleCue;
    if (placements || pair.replacementDrafts)
        for (const auto* opened : {&left, &right})
        {
            const auto record = opened->take.directory.getChildFile("take.json");
            if (record.existsAsFile()) pair.records.push_back(ComparisonFileStamp::capture(record));
        }
    if (placements)
    {
        StringArray referenced;
        collectComparisonAudio(session, referenced);
        stampComparisonAudio(session.folder, referenced, pair.records);
    }

    Range<double> beats{a.sections.front().beats.getStart(), a.sections.back().beats.getEnd()};
    int cueA = -1, cueB = -1;
    if (sectionId.isEmpty())
    {
        if (auto r = checkWholeFit(a, b); r.failed()) return r;
    }
    else
    {
        if (auto r = checkSelectedDraftPair(session, a, b); r.failed()) return r;
        cueA = findReviewedCue(a, [&](const auto& section) { return section.id == sectionId; });
        if (cueA < 0) return Result::fail("Choose a named cue shared by both drafts.");
        const auto& section = a.sections[size_t(cueA)];
        cueB = findReviewedCue(b, [&](const auto& other) { return sameCue(section, other); });
        if (cueB < 0) return Result::fail("Choose a named cue shared by both drafts.");
        beats = section.beats;
        pair.scopeName = section.name;
    }
    if (auto r = comparisonRange(session, beats, true); r.failed()) return r;
    std::array<std::vector<lyria::CueWarpFit>, 2> fits;
    if (auto r = prepareCueVariant(session, left.take, a, a.boundaries, lyria::CueFitPurpose::audition, beats,
                                  pair.current, pair.sources, cueA, placements ? &fits[0] : nullptr); r.failed()) return r;
    if (auto r = prepareCueVariant(session, right.take, b, b.boundaries, lyria::CueFitPurpose::audition, beats,
                                  pair.draft, pair.sources, cueB, placements ? &fits[1] : nullptr); r.failed()) return r;
    if (!std::all_of(pair.records.begin(), pair.records.end(), std::mem_fn(&ComparisonFileStamp::matchesDisk)))
        return Result::fail("A saved cue draft or placed fit changed while preparing the comparison.");
    const auto label = [&](const OpenedCueDraft& draft) {
        const auto title = pair.scopeName.isEmpty() ? draft.saved.name.substring(0, 42)
            : pair.scopeName.substring(0, 15) + " - " + draft.saved.name.substring(0, 22);
        return title + " (" + lyria::cuePitchText(draft.review.pitchSemitones) + ", " +
               lyria::cueTrimText(draft.review.clipTrimDb) + ")";
    };
    pair.currentLabel = label(left);
    pair.draftLabel = label(right);
    pair.draftRecordSHA256 = {left.saved.recordSHA256, right.saved.recordSHA256};
    if (placements) *placements = std::move(fits);
    output = std::move(pair);
    return Result::ok();
}

CueAuditionFiles::CueAuditionFiles(int semitones, float trimDb)
    : draftName("Draft in mix (" + lyria::cuePitchText(semitones) + ", " + lyria::cueTrimText(trimDb) + ").wav")
{
}

CueAuditionFiles::CueAuditionFiles(const String& first, const String& second)
    : currentName("A - " + File::createLegalFileName(first).substring(0, 60) + ".wav"),
      draftName("B - " + File::createLegalFileName(second).substring(0, 60) + ".wav")
{
}

CueAuditionFiles::~CueAuditionFiles()
{
    if (folder != File{} && !folder.isSymbolicLink()) folder.deleteRecursively();
}

Result CueAuditionFiles::begin()
{
    if (folder != File{}) return Result::fail("The cue preview already has a temporary folder.");
    std::error_code error;
    const auto temp = std::filesystem::temp_directory_path(error);
    if (error) return Result::fail("Could not locate the system temporary folder for the cue preview.");
    const auto scratch = File(String::fromUTF8(temp.u8string().c_str())).getChildFile("Undercut cue preview " + Uuid().toString());
    if (scratch.exists() || scratch.isSymbolicLink()) return Result::fail("Could not reserve a temporary cue preview folder.");
    if (auto made = scratch.createDirectory(); made.failed()) return made;
    folder = scratch;
    return Result::ok();
}

namespace
{
struct Staged
{
    explicit Staged(File dest)
        : destination(std::move(dest)),
          folder(destination.getSiblingFile(".pending-take-comparison-" + Uuid().toString()))
    {
    }
    ~Staged()
    {
        if (owned)
            folder.deleteRecursively();
    }
    Result begin()
    {
        if (destination == File{} || destination.exists())
            return Result::fail("Choose a new comparison folder.");
        if (auto r = destination.getParentDirectory().createDirectory(); r.failed())
            return r;
        if (folder.exists())
            return Result::fail("Cannot reserve the comparison folder.");
        auto r = folder.createDirectory();
        owned = r.wasOk();
        return r;
    }
    Result finish(const MidiTakePair &pair)
    {
        DynamicObject::Ptr info = new DynamicObject;
        info->setProperty("format", "Undercut MIDI take comparison");
        info->setProperty("version", 1);
        info->setProperty("trackId", pair.trackId);
        info->setProperty("clipId", pair.clipId);
        info->setProperty("startBeat", pair.from);
        info->setProperty("endBeat", pair.to);
        info->setProperty("sampleRate", pair.first.renderRate);
        info->setProperty("releaseSeconds", pair.first.exportTailSeconds);
        return finish(pair.first, pair.second, *info, pair.firstId, pair.secondId, pair.firstName, pair.secondName);
    }
    Result finish(const AudioCompPair &pair)
    {
        if (!pair.sourcesMatch())
            return Result::fail("The original comp audio changed while printing the comparison.");
        DynamicObject::Ptr info = new DynamicObject;
        info->setProperty("format", "Undercut audio comp comparison");
        info->setProperty("version", 1);
        info->setProperty("trackId", pair.trackId);
        info->setProperty("clipId", pair.clipId);
        info->setProperty("startBeat", pair.beats.getStart());
        info->setProperty("endBeat", pair.beats.getEnd());
        info->setProperty("sampleRate", pair.first.renderRate);
        info->setProperty("context", pair.context == AudioCompContext::track ? "track" : "mix");
        info->setProperty("takeFile", pair.takeFile);
        return finish(pair.first, pair.second, *info, {}, pair.takeId, "Current comp", pair.takeName);
    }
    Result finish(const CueWarpPair &pair)
    {
        auto candidate = pair.candidate;
        candidate.record = candidate.record.clone();
        if (auto r = lyria::fingerprintCueWarpFit(candidate); r.failed()) return r;
        DynamicObject::Ptr info = new DynamicObject;
        info->setProperty("format", "Undercut section cue comparison");
        info->setProperty("version", 1);
        info->setProperty("trackId", candidate.record["trackId"]);
        info->setProperty("clipId", candidate.record["clipId"]);
        info->setProperty("startBeat", pair.beats.getStart());
        info->setProperty("endBeat", pair.beats.getEnd());
        info->setProperty("sampleRate", pair.first.renderRate);
        info->setProperty("context", pair.context == AudioCompContext::track ? "track" : "mix");
        info->setProperty("cueId", pair.cueId);
        info->setProperty("cueName", pair.cueName);
        info->setProperty("previousFit", pair.previousFit);
        info->setProperty("currentSource", pair.currentSource);
        info->setProperty("currentPitchSemitones", pair.currentPitchSemitones);
        info->setProperty("currentTrimDb", double(pair.currentTrimDb));
        info->setProperty("savedAt", Time::getCurrentTime().toISO8601(true));
        info->setProperty("draftFit", candidate.record);
        const auto draftPitch = int(candidate.record["warp"]["pitchSemitones"]);
        const auto draftTrim = float(candidate.record["clipTrimDb"]);
        return finish(pair.first, pair.second, *info, {}, {},
                      "Current fit (" + lyria::cuePitchText(pair.currentPitchSemitones) +
                          ", " + lyria::cueTrimText(pair.currentTrimDb) + ")",
                      "Draft fit (" + lyria::cuePitchText(draftPitch) + ", " + lyria::cueTrimText(draftTrim) + ")");
    }
    Result finish(const Session &first, const Session &second, DynamicObject &info, const String &firstId,
                  const String &secondId, const String &firstName, const String &secondName)
    {
        for (int i = 0; i < 2; ++i)
        {
            const String slot = i ? "B" : "A";
            const auto &version = i ? second : first;
            if (auto r = saveSessionSnapshot(version, folder.getChildFile(slot + ".undercutversion")); r.failed())
                return r;
            DynamicObject::Ptr print = new DynamicObject;
            print->setProperty("takeId", i ? secondId : firstId);
            print->setProperty("name", i ? secondName : firstName);
            print->setProperty("file", slot + ".wav");
            print->setProperty("session", slot + ".undercutversion");
            print->setProperty("sessionSha256",
                               SHA256(folder.getChildFile(slot + ".undercutversion")).toHexString());
            print->setProperty("sha256", SHA256(folder.getChildFile(slot + ".wav")).toHexString());
            info.setProperty(slot, var(print.get()));
        }
        if (!folder.getChildFile("Comparison.json")
                 .replaceWithText(JSON::toString(var(&info), false, 16)))
            return Result::fail("Could not preserve the comparison receipt.");
        if (!publishNewFile(folder, destination))
            return Result::fail("Could not publish the two takes together.");
        owned = false;
        return Result::ok();
    }
    File destination, folder;
    bool owned = false;
};
template <typename Pair>
Result printPair(Engine &engine, const Pair &pair, const File &destination, int track)
{
    Staged staged(destination);
    if (auto r = staged.begin(); r.failed())
        return r;
    for (int i = 0; i < 2; ++i)
    {
        auto error = engine.exportAudio(i ? pair.second : pair.first,
                                        staged.folder.getChildFile(i ? "B.wav" : "A.wav"), track, true);
        if (error.isNotEmpty())
            return Result::fail(error);
    }
    return staged.finish(pair);
}

using ExportCallback = std::function<void(String)>;
void exportTakeAsync(Engine &engine, const Session &session, const File &wav, int track, bool stageWarp,
                     ExportCallback done, std::shared_ptr<const std::atomic<bool>> active = {},
                     const File& cacheDirectory = {})
{
    const bool elastic = stageWarp && std::any_of(session.tracks.begin(), session.tracks.end(), [](const auto &channel)
    {
        return std::any_of(channel.clips.begin(), channel.clips.end(), [](const auto &clip)
        {
            return clip.elastic.enabled || clip.elastic.pitchSemitones != 0.;
        });
    });
    if (!elastic)
    {
        engine.exportAsync(session, wav, track, std::move(done), true, false, std::move(active));
        return;
    }
    engine.stageElastic(session, [&engine, &session, wav, track, done = std::move(done),
                                  active = std::move(active)](String issue)
    {
        if (issue.isNotEmpty())
            done(issue);
        else
        {
            Session snapshot = session;
            engine.exportAsync(std::move(snapshot), wav, track, std::move(done), true, false, active);
        }
    }, cacheDirectory);
}

template <typename Pair>
void printPairAsync(Engine &engine, std::shared_ptr<const Pair> pair, const File &dest, int track, bool stageWarp, std::function<bool()> alive,
                    std::function<void(Result)> done)
{
    auto stage = std::make_shared<Staged>(dest);
    if (auto r = stage->begin(); r.failed())
    {
        done(r);
        return;
    }
    exportTakeAsync(
        engine, pair->first, stage->folder.getChildFile("A.wav"), track, stageWarp,
        [stage, pair, &engine, track, stageWarp, alive, done](String error)
        {
            if (!alive())
                return;
            if (error.isNotEmpty())
            {
                done(Result::fail(error));
                return;
            }
            exportTakeAsync(
                engine, pair->second, stage->folder.getChildFile("B.wav"), track, stageWarp,
                [stage, pair, alive, done](String second)
                {
                    if (!alive())
                        return;
                    if (second.isNotEmpty())
                    {
                        done(Result::fail(second));
                        return;
                    }
                    if (!Thread::launch(
                            [stage, pair, done]
                            {
                                const auto result = stage->finish(*pair);
                                MessageManager::callAsync([done, result] { done(result); });
                            }))
                        done(Result::fail("Could not start the comparison archive worker."));
                });
        });
}
} // namespace
Result printMidiTakePair(Engine &engine, const MidiTakePair &pair, const File &destination)
{
    return printPair(engine, pair, destination, pair.track);
}
void printMidiTakePairAsync(Engine &engine, MidiTakePair pair, const File &dest, std::function<bool()> alive,
                            std::function<void(Result)> done)
{
    const int track = pair.track;
    printPairAsync(engine, std::make_shared<const MidiTakePair>(std::move(pair)), dest, track, false, std::move(alive), std::move(done));
}
Result printAudioCompPair(Engine &engine, const AudioCompPair &pair, const File &destination)
{
    return printPair(engine, pair, destination, pair.renderTrack);
}
void printAudioCompPairAsync(Engine &engine, std::shared_ptr<const AudioCompPair> pair, const File &dest, std::function<bool()> alive,
                             std::function<void(Result)> done)
{
    const int track = pair->renderTrack;
    printPairAsync(engine, std::move(pair), dest, track, true, std::move(alive), std::move(done));
}
Result printCueWarpPair(Engine &engine, const CueWarpPair &pair, const File &destination)
{
    return printPair(engine, pair, destination, pair.renderTrack);
}
void printCueWarpPairAsync(Engine &engine, CueWarpPair pair, const File &dest, std::function<bool()> alive,
                            std::function<void(Result)> done)
{
    const int track = pair.renderTrack;
    printPairAsync(engine, std::make_shared<const CueWarpPair>(std::move(pair)), dest, track, true, std::move(alive), std::move(done));
}

namespace
{
using ComparisonDone = std::function<void(Result, std::shared_ptr<CueAuditionFiles>)>;
void renderTemporaryPair(std::shared_ptr<Engine> peer, std::shared_ptr<const Session> first,
                         std::shared_ptr<const Session> second, int track, std::shared_ptr<CueAuditionFiles> files,
                         std::function<bool()> alive, ComparisonDone done, bool transientElastic = false)
{
    if (auto r = files->begin(); r.failed()) { done(r, {}); return; }
    const auto cache = transientElastic ? files->current().getSiblingFile("Elastic cache") : File{};
    exportTakeAsync(*peer, *first, files->current(), track, true, [peer, first, second, track, files, alive, done, cache](String issue) {
        if (!alive()) return;
        if (issue.isNotEmpty()) { done(Result::fail(issue), {}); return; }
        exportTakeAsync(*peer, *second, files->draft(), track, true, [peer, second, files, alive, done](String issue) {
            if (!alive()) return;
            done(issue.isEmpty() ? Result::ok() : Result::fail(issue), issue.isEmpty() ? files : nullptr);
        }, {}, cache);
    }, {}, cache);
}
}

void renderCueMixAuditionAsync(std::shared_ptr<Engine> peer, CueMixAudition input, std::function<bool()> alive,
                               ComparisonDone done, bool transientElastic)
{
    auto files = input.currentLabel.isEmpty()
        ? std::make_shared<CueAuditionFiles>(input.pitchSemitones, input.clipTrimDb)
        : std::make_shared<CueAuditionFiles>(input.currentLabel, input.draftLabel);
    auto pair = std::make_shared<CueMixAudition>(std::move(input));
    renderTemporaryPair(std::move(peer), {pair, &pair->current}, {pair, &pair->draft}, -1, std::move(files),
                        std::move(alive), [pair, done](Result result, std::shared_ptr<CueAuditionFiles> printed) {
            if (result.failed()) { done(result, {}); return; }
            for (const auto &[file, snapshot] : pair->sources)
                if (file.getSize() != snapshot.bytes || file.getLastModificationTime() != snapshot.modified ||
                    file.getFileIdentifier() != snapshot.fileId)
                {
                    done(Result::fail("The source audio changed while printing. Open the comparison again."), {});
                    return;
                }
            if (!std::all_of(pair->records.begin(), pair->records.end(), std::mem_fn(&ComparisonFileStamp::matchesDisk)))
            {
                done(Result::fail("A collected file changed while printing. Open the comparison again."), {});
                return;
            }
            done(Result::ok(), printed);
        }, transientElastic);
}

void renderDeviceSettingsPairAsync(std::shared_ptr<Engine> peer, DeviceSettingsPair input, String effectName,
                                   std::function<bool()> alive, ComparisonDone done)
{
    auto files = std::make_shared<CueAuditionFiles>("Stored A - " + effectName, "Current - " + effectName);
    auto pair = std::make_shared<DeviceSettingsPair>(std::move(input));
    renderTemporaryPair(std::move(peer), {pair, &pair->stored}, {pair, &pair->current}, pair->renderTrack,
                        std::move(files), std::move(alive), std::move(done));
}
void renderVersionMixPairAsync(std::shared_ptr<Engine> peer, VersionMixPair input, std::function<bool()> alive,
                              ComparisonDone done)
{
    configureComparison(input.current, input.beats);
    configureComparison(input.previous, input.beats);
    auto files = std::make_shared<CueAuditionFiles>("Current mix", "Saved mix");
    auto pair = std::make_shared<VersionMixPair>(std::move(input));
    renderTemporaryPair(std::move(peer), {pair, &pair->current}, {pair, &pair->previous}, -1,
                        std::move(files), std::move(alive), std::move(done));
}

namespace
{
String comparisonFileDigest(const File& file)
{
    const auto stamp = ComparisonFileStamp::capture(file);
    auto stream = file.createInputStream();
    if (!stream || stamp.bytes <= 0) return {};
    const auto digest = SHA256(*stream).toHexString();
    return stamp.matchesDisk() ? digest : String{};
}

String midiCompInputDigest(const MidiCompPair& pair, const std::atomic<bool>& active)
{
    const auto& session = pair.first;
    bool reusable = true;
    visitDeviceSlots(session, [&](int, int, const PluginSlot& slot, const String& id) {
        if (id.isEmpty()) return;
        // External instruments can use hardware, wall-clock randomness or files outside the project.
        // Sampler state pages and freeze media have their own collection and validation paths.
        reusable &= builtinName(id).isNotEmpty() && id != "meridian" && id != "builtin:meridian" && !slot.samplerState;
    });
    if (!reusable) return {};
    std::set<String> audio;
    for (const auto& track : session.tracks)
    {
        if (track.freeze) return {};
        if (track.type != "audio") continue;
        for (const auto& clip : track.clips)
        {
            if (clip.file.isNotEmpty()) audio.insert(clip.file);
            for (const auto& take : clip.takes)
                if (take.file.isNotEmpty()) audio.insert(take.file);
        }
    }
    MemoryOutputStream key;
    key.writeString(session.folder.getFullPathName());
    key.writeString(sessionSnapshotDigest(session));
    key.writeInt(pair.renderTrack);
    for (const auto& relative : audio)
    {
        if (!active.load(std::memory_order_relaxed)) return {};
        File file;
        if (projectMedia::resolvePath(session.folder, relative, file).failed()) return {};
        const auto digest = comparisonFileDigest(file);
        if (digest.isEmpty()) return {};
        key.writeString(relative);
        key.writeString(digest);
    }
    return SHA256(key.getData(), key.getDataSize()).toHexString();
}

using MidiCompDone = std::function<void(Result, std::shared_ptr<MidiCompAudition>)>;
struct MidiCompRenderJob : std::enable_shared_from_this<MidiCompRenderJob>
{
    std::shared_ptr<Engine> peer;
    std::shared_ptr<const MidiCompPair> pair;
    std::shared_ptr<const std::atomic<bool>> active;
    std::function<bool()> alive;
    MidiCompDone done;

    bool current() const { return active->load(std::memory_order_relaxed) && alive(); }

    void print(String key, std::shared_ptr<const MidiCompBaseline> cached)
    {
        if (!current()) return;
        auto comparison = std::make_shared<MidiCompAudition>();
        auto baseline = std::make_shared<MidiCompBaseline>();
        comparison->baseline = cached ? cached : baseline;
        comparison->alternate = std::make_shared<CueAuditionFiles>("Current MIDI comp", pair->takeName);
        comparison->reusedCurrent = bool(cached);
        if (auto r = comparison->alternate->begin(); r.failed()) { done(r, {}); return; }

        auto printB = [self = shared_from_this(), comparison, baseline, key](String issue) {
            if (!self->current()) return;
            if (issue.isNotEmpty()) { self->done(Result::fail(issue), {}); return; }
            exportTakeAsync(*self->peer, self->pair->second, comparison->draft(), self->pair->renderTrack, true,
                [self, comparison, baseline, key](String second) {
                    if (!self->current()) return;
                    if (second.isNotEmpty()) { self->done(Result::fail(second), {}); return; }
                    if (key.isEmpty()) { self->done(Result::ok(), comparison); return; }
                    if (!Thread::launch([self, comparison, baseline, key] {
                        const auto currentHash = comparisonFileDigest(comparison->current());
                        const auto inputs = midiCompInputDigest(*self->pair, *self->active);
                        const bool intact = !currentHash.isEmpty() && key == inputs &&
                            (!comparison->reusedCurrent || comparison->baseline->wavDigest == currentHash);
                        MessageManager::callAsync([self, comparison, baseline, key, currentHash, intact] {
                            if (!self->current()) return;
                            if (!intact)
                            {
                                self->done(Result::fail("The mix files changed while printing. Compare the MIDI range again."), {});
                                return;
                            }
                            if (!comparison->reusedCurrent)
                            {
                                baseline->inputDigest = key;
                                baseline->wavDigest = currentHash;
                            }
                            self->done(Result::ok(), comparison);
                        });
                    })) self->done(Result::fail("Could not check the finished MIDI comparison."), {});
                }, self->active);
        };
        if (cached) { printB({}); return; }
        baseline->files = std::make_shared<CueAuditionFiles>("Current MIDI comp", "Unused alternate");
        if (auto r = baseline->files->begin(); r.failed()) { done(r, {}); return; }
        exportTakeAsync(*peer, pair->first, comparison->current(), pair->renderTrack, true, std::move(printB), active);
    }
};
} // namespace

void renderMidiCompPairAsync(std::shared_ptr<Engine> peer, std::shared_ptr<const MidiCompPair> pair,
                            std::shared_ptr<const MidiCompBaseline> cached,
                            std::shared_ptr<const std::atomic<bool>> active, std::function<bool()> alive,
                            MidiCompDone done)
{
    auto job = std::make_shared<MidiCompRenderJob>();
    job->peer = std::move(peer);
    job->pair = std::move(pair);
    job->active = std::move(active);
    job->alive = std::move(alive);
    job->done = std::move(done);
    if (!Thread::launch([job, cached = std::move(cached)] {
        if (!job->active->load(std::memory_order_relaxed)) return;
        auto key = midiCompInputDigest(*job->pair, *job->active);
        const bool reuse = cached && !key.isEmpty() && cached->inputDigest == key &&
                           comparisonFileDigest(cached->files->current()) == cached->wavDigest;
        MessageManager::callAsync([job, key = std::move(key), baseline = reuse ? cached : nullptr] {
            job->print(key, baseline);
        });
    })) job->done(Result::fail("Could not start the MIDI comparison worker."), {});
}

namespace
{
constexpr auto cueComparisonRoot = "Comparisons/Cue fits";

bool digestText(const String &text)
{
    return text.length() == 64 && text.containsOnly("0123456789abcdef");
}

bool generationSource(const String &path)
{
    const auto parts = StringArray::fromTokens(path, "/", "");
    return projectMedia::portablePath(path) && parts.size() == 4 && parts[0] == "Sources" &&
           parts[1] == "Generations" && (parts[3] == "source.wav" || parts[3] == "source.mp3");
}

bool comparisonPitch(const var &value)
{
    if (!value.isInt() && !value.isInt64() && !value.isDouble()) return false;
    const auto pitch = double(value);
    return std::isfinite(pitch) && std::abs(pitch) <= elastic::maxPitchSemitones && pitch == std::trunc(pitch);
}

Result savedComparison(const File &project, const File &requested, SavedCueComparison &entry, var &receipt)
{
    if (project == File{} || requested == File{} || requested.getFileName() != "Comparison.json" ||
        requested.getParentDirectory().getParentDirectory() != project.getChildFile(cueComparisonRoot))
        return Result::fail("Choose a saved cue comparison in this project.");
    File actual;
    if (auto r = projectMedia::resolvePath(project, requested.getRelativePathFrom(project).replaceCharacter('\\', '/'), actual);
        r.failed()) return r;
    const auto checked = JSON::parse(actual);
    const auto from = double(checked["startBeat"]), to = double(checked["endBeat"]);
    const auto rate = int(checked["sampleRate"]);
    const auto context = checked["context"].toString();
    const auto clip = checked["clipId"].toString(), track = checked["trackId"].toString();
    const auto prior = checked["previousFit"].toString();
    const auto candidate = checked["draftFit"]["source"].toString();
    const auto currentPitch = checked.getProperty("currentPitchSemitones", 0);
    const auto draftPitch = checked["draftFit"]["warp"].getProperty("pitchSemitones", 0);
    float currentTrim = 0.f, draftTrim = 0.f;
    const auto priorFolder = lyria::cueWarpOriginalPath(clip).upToLastOccurrenceOf("/", true, false);
    const auto priorName = prior.fromLastOccurrenceOf("/", false, false);
    const bool priorReceipt = priorName == "Fit.json" || lyria::isCueWarpRevisionName(priorName);
    if (checked["format"].toString() != "Undercut section cue comparison" || int(checked["version"]) != 1 ||
        (context != "track" && context != "mix") || !std::isfinite(from) || !std::isfinite(to) ||
        from < 0. || to <= from || to > maxProjectQuarterNotes ||
        (rate != 44100 && rate != 48000 && rate != 88200 && rate != 96000) ||
        !projectMedia::portablePath(clip) || clip.containsChar('/') || track.isEmpty() ||
        !projectMedia::portablePath(prior) || !priorReceipt || prior != priorFolder + priorName ||
        !generationSource(candidate) || checked["draftFit"]["clipId"].toString() != clip ||
        !comparisonPitch(currentPitch) || !comparisonPitch(draftPitch) ||
        !lyria::readCueTrim(checked.getProperty("currentTrimDb", 0.), currentTrim) ||
        !lyria::readCueTrim(checked["draftFit"].getProperty("clipTrimDb", 0.), draftTrim))
        return Result::fail("The cue comparison receipt is invalid.");
    for (const auto* side : {"A", "B"})
        if (checked[side]["file"].toString() != String(side) + ".wav" ||
            !digestText(checked[side]["sha256"].toString()))
            return Result::fail("The comparison receipt does not identify both saved audio files.");

    auto original = checked["currentSource"].toString();
    if (original.isEmpty())
    {
        // Releases before the history browser identify A through the earlier immutable fit.
        File parent;
        if (projectMedia::resolvePath(project, prior, parent).wasOk() && parent.existsAsFile())
        {
            const auto fit = JSON::parse(parent);
            if (fit["format"].toString() == "Undercut section cue fit" && fit["clipId"].toString() == clip)
                original = fit["source"].toString();
        }
    }
    if (original.isNotEmpty() && !generationSource(original))
        return Result::fail("The comparison's current source path is invalid.");
    auto saved = Time::fromISO8601(checked["savedAt"].toString());
    if (saved.toMilliseconds() <= 0) saved = actual.getLastModificationTime();
    entry = {actual, track, clip, checked["cueName"].toString(), original, candidate, {from, to}, saved,
             context == "track" ? AudioCompContext::track : AudioCompContext::mix, int(currentPitch), int(draftPitch),
             currentTrim, draftTrim};
    receipt = checked;
    return Result::ok();
}
} // namespace

std::vector<SavedCueComparison> savedCueComparisons(const File &project, const String &trackId,
                                                    const String &clipId, const String &source)
{
    std::vector<SavedCueComparison> entries;
    File archive;
    if (projectMedia::resolvePath(project, cueComparisonRoot, archive).failed()) return entries;
    for (const auto &child : archive.findChildFiles(File::findDirectories, false))
    {
        if (child.getFileName().startsWithChar('.')) continue;
        SavedCueComparison entry;
        var receipt;
        if (savedComparison(project, child.getChildFile("Comparison.json"), entry, receipt).failed()) continue;
        if (clipId.isNotEmpty() && (entry.clipId != clipId || entry.trackId != trackId)) continue;
        if (source.isNotEmpty() && entry.currentSource != source && entry.draftSource != source) continue;
        entries.push_back(std::move(entry));
    }
    std::sort(entries.begin(), entries.end(), [](const auto &first, const auto &second) {
        if (first.saved != second.saved) return first.saved > second.saved;
        return first.receipt.getFullPathName() < second.receipt.getFullPathName();
    });
    return entries;
}

Result reopenCueComparison(const File &project, const File &manifest, File &current, File &draft)
{
    SavedCueComparison entry;
    var receipt;
    if (auto r = savedComparison(project, manifest, entry, receipt); r.failed()) return r;
    std::array<File, 2> files;
    int64 firstLength = 0;
    const auto rate = int(receipt["sampleRate"]);
    for (size_t i = 0; i < files.size(); ++i)
    {
        const auto *side = i == 0 ? "A" : "B";
        const String label(side);
        auto &file = files[i];
        const auto raw = entry.receipt.getSiblingFile(label + ".wav").getRelativePathFrom(project).replaceCharacter('\\', '/');
        if (auto r = projectMedia::resolvePath(project, raw, file); r.failed()) return r;
        FileInputStream stream(file);
        if (!stream.openedOk()) return Result::fail("Saved comparison side " + label + " is missing.");
        const auto bytes = stream.getTotalLength();
        const auto modified = file.getLastModificationTime();
        const auto id = file.getFileIdentifier();
        const auto digest = SHA256(stream, bytes).toHexString();
        if (bytes <= 0 || stream.getPosition() != bytes || digest != receipt[side]["sha256"].toString() ||
            file.getSize() != bytes || file.getLastModificationTime() != modified || file.getFileIdentifier() != id)
            return Result::fail("Saved comparison side " + label + " has changed.");
        auto input = file.createInputStream();
        if (!input) return Result::fail("Saved comparison side " + label + " could not be read.");
        std::unique_ptr<AudioFormatReader> reader(WavAudioFormat().createReaderFor(input.release(), true));
        if (!reader || reader->sampleRate != rate || reader->numChannels != 2 ||
            reader->lengthInSamples < int64(std::ceil(.4 * rate)) || (i && reader->lengthInSamples != firstLength))
            return Result::fail("The saved comparison does not contain two equally timed stereo prints.");
        firstLength = reader->lengthInSamples;
    }
    current = files[0];
    draft = files[1];
    return Result::ok();
}
} // namespace studio
