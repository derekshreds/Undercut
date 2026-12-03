#include "../Model/FactoryProjects.h"
#include "Studio.h"
#include "../Model/ClipGain.h"
#include "../Model/Comp.h"
#include "WarpWindow.h"
#include "BeatMapWindow.h"
#include "PitchMidiWindow.h"
#include "../Model/BeatMapping.h"
#include "../Model/Conductor.h"
#include "../Model/Elastic.h"
#include "../Model/Timeline.h"
#include "../Model/Groove.h"
#include "../Model/ProjectMedia.h"
#include "../Model/PartFitAuditionArchive.h"
#include "../Engine/MidiTakeCompare.h"
#include "../Engine/ClipLevels.h"
#include "../AI/StableAudio.h"

namespace studio
{
struct SavedPartPair
{
    std::array<juce::String, 2> names;
    std::array<ComparisonFileStamp, 2> files;
};

namespace
{
using namespace juce;
struct ClipAddress
{
    int track, clip;
};
struct CueFitReceipts
{
    std::vector<File> files;
    bool keep = false;
    ~CueFitReceipts()
    {
        if (keep) return;
        for (const auto& file : files)
        {
            if (!file.deleteFile()) continue;
            const auto parent = file.getParentDirectory();
            if (parent.findChildFiles(File::findFilesAndDirectories, false).isEmpty()) parent.deleteFile();
        }
    }
    Result publish(const std::vector<lyria::CueWarpFit>& fits)
    {
        files.reserve(fits.size());
        for (const auto& fit : fits)
        {
            if (auto r = lyria::publishCueWarpFit(fit); r.failed()) return r;
            if (!fit.reuseReceipt) files.push_back(fit.receipt);
        }
        return Result::ok();
    }
};
struct AuditionedCueFit
{
    static AuditionedCueFit capture(const Session& original, const Session& heard, std::vector<lyria::CueWarpFit> fits)
    {
        AuditionedCueFit edit;
        edit.track = fits.front().track;
        edit.replaced = fits.front().clip;
        edit.bars = heard.bars;
        const auto& channel = heard.tracks[size_t(edit.track)];
        edit.trackId = channel.id;
        if (edit.replaced >= 0)
            edit.clips.push_back(channel.clips[size_t(edit.replaced)]);
        else if (edit.track == int(original.tracks.size()))
            edit.newTrack = channel;
        else
            edit.clips.assign(channel.clips.end() - fits.size(), channel.clips.end());
        edit.placements = std::move(fits);
        return edit;
    }

    Result apply(Session& session, int& clip) const
    {
        if (newTrack)
        {
            if (track != int(session.tracks.size())) return Result::fail("The destination track changed.");
            clip = 0;
            session.tracks.push_back(*newTrack);
        }
        else
        {
            if (!isPositiveAndBelow(track, int(session.tracks.size())) || session.tracks[size_t(track)].id != trackId)
                return Result::fail("The destination track changed.");
            auto& destination = session.tracks[size_t(track)].clips;
            if (replaced >= 0)
            {
                if (!isPositiveAndBelow(replaced, int(destination.size())) ||
                    destination[size_t(replaced)].id != clips.front().id)
                    return Result::fail("The placed section fit changed.");
                clip = replaced;
                destination[size_t(clip)] = clips.front();
            }
            else
            {
                clip = int(destination.size());
                destination.insert(destination.end(), clips.begin(), clips.end());
            }
        }
        session.bars = jmax(session.bars, bars);
        return Result::ok();
    }

    int track = -1, replaced = -1;
    String trackId;
    int bars = 1;
    std::optional<Track> newTrack;
    std::vector<Clip> clips;
    std::vector<lyria::CueWarpFit> placements;
};
struct VariationScratch
{
    File wav = File::getSpecialLocation(File::tempDirectory)
        .getChildFile("Undercut audio variation " + Uuid().toString() + ".wav");
    File floating = wav.getSiblingFile(wav.getFileNameWithoutExtension() + " instrument.wav");
    ~VariationScratch() { wav.deleteFile(); floating.deleteFile(); }
};
Session instrumentReferencePrint(const Session& source, int channel, const String& clipId, Range<double> span,
                                 double rate)
{
    auto print = clipLevels::timing(source);
    auto instrument = source.tracks[size_t(channel)];
    if (clipId.isNotEmpty())
        instrument.clips.erase(std::remove_if(instrument.clips.begin(), instrument.clips.end(), [&](const auto& clip) {
            return clip.id != clipId;
        }), instrument.clips.end());
    const auto id = instrument.id;
    const auto device = instrument.instrumentPlugin.instanceId;
    instrument.parameterLanes.erase(std::remove_if(instrument.parameterLanes.begin(), instrument.parameterLanes.end(),
        [&](const auto& lane) { return lane.instanceId != device; }), instrument.parameterLanes.end());
    print.tracks = {std::move(instrument)};
    for (const auto& track : source.tracks)
        if (track.type == "instrumentOutput" && track.instrumentSourceId == id)
        {
            print.tracks.push_back(track);
            print.tracks.back().parameterLanes.clear();
        }
    for (auto& track : print.tracks)
    {
        track.gain = 1.f;
        track.pan = 0.f;
        track.mute = track.solo = track.armed = false;
        track.outputId.clear();
        track.automation.clear();
        track.panAutomation.clear();
        track.inserts.clear();
        track.postFx.clear();
        track.sends.clear();
        track.instrumentPlugin.sidechainTrackId.clear();
    }
    print.master = 1.f;
    print.songStart = span.getStart();
    print.songEnd = span.getEnd();
    print.renderRate = rate;
    print.renderBits = 32;
    print.exportTailSeconds = 0.;
    return print;
}

Result encodeInstrumentReference(const VariationScratch& files, const std::atomic<bool>& active, float& gain)
{
    WavAudioFormat format;
    auto input = files.floating.createInputStream();
    std::unique_ptr<AudioFormatReader> reader(input ? format.createReaderFor(input.release(), true) : nullptr);
    if (!reader || reader->numChannels != 2 || reader->lengthInSamples <= 0)
        return Result::fail("Could not read the instrument reference print.");
    AudioBuffer<float> samples(2, 8192);
    float peak = 0.f;
    for (int64 frame = 0; frame < reader->lengthInSamples;)
    {
        if (!active.load()) return Result::fail("Instrument reference preparation canceled.");
        const auto count = int(std::min<int64>(samples.getNumSamples(), reader->lengthInSamples - frame));
        if (!reader->read(&samples, 0, count, frame, true, true))
            return Result::fail("Could not scan the instrument reference levels.");
        for (int channel = 0; channel < 2; ++channel)
        {
            const auto* data = samples.getReadPointer(channel);
            for (int i = 0; i < count; ++i)
            {
                if (!std::isfinite(data[i])) return Result::fail("The instrument reference contains invalid audio.");
                peak = std::max(peak, std::abs(data[i]));
            }
        }
        frame += count;
    }
    if (peak > .999f) gain = .999f / peak;

    std::unique_ptr<OutputStream> output = files.wav.createOutputStream();
    auto writer = format.createWriterFor(output, AudioFormatWriterOptions()
        .withSampleRate(reader->sampleRate).withNumChannels(2).withBitsPerSample(16));
    if (!writer) return Result::fail("Could not open the collected WAV format.");
    for (int64 frame = 0; frame < reader->lengthInSamples;)
    {
        if (!active.load()) return Result::fail("Instrument reference preparation canceled.");
        const auto count = int(std::min<int64>(samples.getNumSamples(), reader->lengthInSamples - frame));
        if (!reader->read(&samples, 0, count, frame, true, true))
            return Result::fail("Could not read the instrument print.");
        if (gain < 1.f) samples.applyGain(0, count, gain);
        if (!writer->writeFromAudioSampleBuffer(samples, 0, count))
            return Result::fail("Could not encode the instrument reference.");
        frame += count;
    }
    return writer->flush() ? Result::ok() : Result::fail("Could not finish the instrument reference.");
}
struct FittedTakeMixPreparation
{
    CueMixAudition mix;
    std::shared_ptr<const lyria::StagedFittedComp> trial;
    std::optional<Track> layer;
    std::optional<Range<double>> listeningRange;
    int bars = 0;
};

Result prepareFittedCompMix(const Session& baseline, const lyria::FittedCompPlan& plan, Range<double> original,
                            FittedTakeMixPreparation& result, std::optional<Range<double>> audition = {})
{
    const auto audible = audition.value_or(original);
    if (auto status = lyria::stageFittedComp(plan, result.trial); status.failed()) return status;
    Session draft;
    lyria::ExcerptLane lane;
    if (auto status = lyria::prepareStagedFittedCompScene(baseline, *result.trial, draft, lane); status.failed()) return status;
    AudioCompPair comp;
    if (auto status = prepareAudioCompPair(draft, plan.trackId, plan.clipId, lane.laneId, plan.beats,
                                           AudioCompContext::mix, comp, audible); status.failed()) return status;
    if (plan.beats != Range<double>(0., original.getLength()))
    {
        const auto edit = plan.beats + original.getStart();
        const ConductorMap clock(baseline);
        const auto start = jmax(audible.getStart(), edit.getStart() - clock.barLengthAt(edit.getStart()));
        const auto end = jmin(audible.getEnd(), edit.getEnd() + clock.barLengthAt(edit.getEnd()));
        const auto originFrame = clock.beatToFrame(audible.getStart(), baseline.renderRate);
        const auto fromOrigin = [&](double beat) {
            return double(clock.beatToFrame(beat, baseline.renderRate) - originFrame) / baseline.renderRate;
        };
        result.listeningRange = Range<double>{fromOrigin(start), fromOrigin(end)};
    }
    return prepareTakeMixAudition(baseline, std::move(comp.second), audible, plan.take.brief.title, result.mix);
}

std::optional<ClipAddress> locateAudio(const Session&, const String&, const String&);

Result prepareVariationMix(const Session& baseline, const lyria::Take& take, const lyria::TakeExcerpt& excerpt,
                           const lyria::AudioVariationTarget& target, Range<double> localBeats,
                           FittedTakeMixPreparation& result)
{
    Session draft;
    if (target.origin.canReturnToComp())
    {
        lyria::FittedCompPlan plan;
        if (auto status = lyria::planAudioVariationComp(baseline, take, excerpt, target, localBeats, plan); status.failed())
            return status;
        const auto address = locateAudio(baseline, plan.trackId, plan.clipId);
        if (!address) return Result::fail("The original clip is unavailable.");
        const auto& clip = baseline.tracks[size_t(address->track)].clips[size_t(address->clip)];
        const Range<double> original{clip.beat, clip.beat + clip.length};
        const auto reference = target.origin.beats;
        if (reference == original) return prepareFittedCompMix(baseline, plan, original, result);
        const ConductorMap clock(baseline);
        const Range<double> audible{jmax(original.getStart(), reference.getStart() - clock.barLengthAt(reference.getStart())),
                                   jmin(original.getEnd(), reference.getEnd() + clock.barLengthAt(reference.getEnd()))};
        return prepareFittedCompMix(baseline, plan, original, result, audible);
    }
    else
    {
        draft = baseline;
        int track = -1;
        if (auto status = lyria::fitAudioVariationLayer(draft, take, excerpt, target, track); status.failed())
            return status;
        result.layer = draft.tracks[size_t(track)];
        result.bars = draft.bars;
    }
    return prepareTakeMixAudition(baseline, std::move(draft), target.origin.beats, take.brief.title, result.mix);
}

Result applyAuditionedFittedTake(Session& next, const FittedTakeMixPreparation& prepared, int& track, int& clip)
{
    if (const auto& trial = prepared.trial)
    {
        lyria::FittedCompMedia published;
        if (auto result = lyria::publishFittedComp(*trial, published); result.failed()) return result;
        const auto& plan = trial->plan();
        lyria::ExcerptLane lane;
        if (auto result = lyria::attachFittedComp(next, plan, published, lane); result.failed()) return result;
        track = lane.track;
        clip = lane.clip;
        auto& placed = next.tracks[size_t(track)].clips[size_t(clip)];
        return comp::selectRange(placed, lane.laneId, plan.beats.getStart(), plan.beats.getEnd(), ConductorMap(next));
    }
    if (!prepared.layer) return Result::fail("The reviewed fit is unavailable.");
    track = int(next.tracks.size());
    clip = 0;
    next.tracks.push_back(*prepared.layer);
    next.bars = jmax(next.bars, prepared.bars);
    return Result::ok();
}
std::optional<ClipAddress> locateAudio(const Session &s, const String &track, const String &clip)
{
    for (size_t t = 0; t < s.tracks.size(); ++t)
        if (s.tracks[t].id == track && s.tracks[t].type == "audio")
            for (size_t c = 0; c < s.tracks[t].clips.size(); ++c)
                if (s.tracks[t].clips[c].id == clip)
                    return ClipAddress{int(t), int(c)};
    return {};
}
std::vector<std::uint64_t> sourceStamps(const Session &s, int track)
{
    std::vector<std::uint64_t> stamps;
    stamps.reserve(s.tracks[size_t(track)].clips.size());
    for (const auto &c : s.tracks[size_t(track)].clips)
        stamps.push_back(beatmap::sourceFingerprint(s, c));
    return stamps;
}
void timingFrom(Clip &to, const Clip &from)
{
    to.elastic = from.elastic;
    to.timeLocked = from.timeLocked;
    to.offset = from.offset;
    to.compOrigin = from.compOrigin;
    to.gain.viewStart=from.gain.viewStart;to.gain.sourceAnchor=from.gain.sourceAnchor;
    to.beat = from.beat;
    to.length = from.length;
}
void conductorFrom(Session &to, const Session &from)
{
    const ConductorMap previous(to);
    to.bpm = from.bpm;
    to.tempos = from.tempos;
    to.meters = from.meters;
    to.initialNumerator = from.initialNumerator;
    to.initialDenominator = from.initialDenominator;
    to.bars = from.bars;
    reprojectTimeLockedClips(to, previous);
}
} // namespace
bool Studio::hasElasticAudio(const Session &s) const
{
    for (const auto &t : s.tracks)
        for (const auto &c : t.clips)
            if (c.elastic.enabled || c.elastic.pitchSemitones != 0.)
                return true;
    return false;
}
void Studio::resetSession(Session next, std::function<void()> opened, bool allowUnavailableMedia)
{
    if (hasPendingProductionNotes())
    {
        confirmProductionNotes([safe = SafePointer<Studio>(this), owner = projectOpenRevision, next = std::move(next),
                                opened = std::move(opened), allowUnavailableMedia]() mutable {
            if (safe && safe->projectOpenRevision == owner && !safe->recording && !safe->exporting)
                safe->resetSession(std::move(next), std::move(opened), allowUnavailableMedia);
        });
        return;
    }
    invalidateMidiCompAudition();
    const auto revision = ++projectOpenRevision;
    if (!hasElasticAudio(next))
    {
        finishSessionReset(std::move(next));
        if (opened)
            opened();
        return;
    }
    const auto expected = editSerial;
    auto candidate = std::make_shared<Session>(std::move(next));
    notify("Preparing audio for " + candidate->name + juce::String::fromUTF8(u8"…"));
    engine.stageElastic(*candidate, [safe = SafePointer<Studio>(this), candidate, revision, expected, allowUnavailableMedia,
                                     opened = std::move(opened)](String issue) mutable {
        if (!safe || safe->projectOpenRevision != revision)
            return;
        if (safe->editSerial != expected || safe->recording || safe->exporting || safe->hasPendingProductionNotes())
        {
            safe->notify("Current project changed before the new audio was ready.");
            return;
        }
        if (issue.isNotEmpty() && (!allowUnavailableMedia || issue == "Elastic preparation canceled."))
        {
            safe->notify(issue);
            return;
        }
        safe->finishSessionReset(std::move(*candidate));
        if (opened)
            opened();
    });
}
void Studio::showFactoryView(int id)
{
    if (id == int(Example::umbraArranger))
    {
        arrangement.fitSong();
        showSongSections();
        return;
    }
    if (id == int(Example::umbraCircuit)) { arrangement.fitSong(); return; }
    if(id==int(Example::lanternEdit) && !session.tracks.empty() && session.tracks[0].clips.size()>1)
    {arrangement.selectTrack(0);select(0);arrangement.editClipGain(0,1);return;}
    if(id==int(Example::nightTakes) || id==int(Example::nightRelay))
    {
        for(int i=0;i<int(session.tracks.size());++i)for(int c=0;c<int(session.tracks[size_t(i)].clips.size());++c)
            if(!session.tracks[size_t(i)].clips[size_t(c)].midiComp.takes.empty())
            {arrangement.selectTrack(i);select(i);arrangement.editMidiTakes(i,c);return;}
        return;
    }
    if(id==int(Example::platformEdit))
    {
        for(int i=0;i<int(session.tracks.size());++i)
            if(!session.tracks[size_t(i)].inserts.empty() && session.tracks[size_t(i)].inserts[0].identifier=="parallax")
            {arrangement.selectTrack(i);select(i);openEditor(i,0);break;}
        return;
    }
    if(id==int(Example::chromaticTransit) && !session.tracks.empty())
    {
        arrangement.selectTrack(0);select(0);
        if(!session.tracks[0].freeze)openEditor(0,-1);
        return;
    }

    if (id == 18)
    {
        for (int t = 0; t < int(session.tracks.size()); ++t)
            for (int i = int(session.tracks[size_t(t)].clips.size()) > 1 ? 1 : 0;
                 i < int(session.tracks[size_t(t)].clips.size()); ++i)
                if (session.tracks[size_t(t)].clips[size_t(i)].elastic.enabled)
                {
                    arrangement.selectTrack(t);
                    select(t);
                    arrangement.setConductorVisible(true);
                    openWarpEditor(t, i);
                    return;
                }
    }
    else if (id == 15)
        arrangement.setConductorVisible(true);
    else if (id == 16 || id == 17)
    {
        for (int t = 0; t < int(session.tracks.size()); ++t)
        {
            const auto &inserts = session.tracks[size_t(t)].inserts;
            for (int i = 0; i < int(inserts.size()); ++i)
                if (inserts[size_t(i)].identifier == "spectral-eq" &&
                    (id == 17 || inserts[size_t(i)].sidechainTrackId.isNotEmpty()))
                {
                    arrangement.selectTrack(t);
                    select(t);
                    openEditor(i);
                    return;
                }
        }
    }
    else if (id == 14 && !session.tracks.empty())
    {
        arrangement.selectTrack(0);
        select(0);
        arrangement.editMidi();
    }
    else if (id == 13)
        for (int i = 0; i < int(session.tracks.size()); ++i)
            for (int j = 0; j < int(session.tracks[size_t(i)].clips.size()); ++j)
                if (session.tracks[size_t(i)].clips[size_t(j)].takes.size() > 1)
                {
                    arrangement.editTakes(i, j);
                    return;
                }
}
void Studio::draftAudioVariation(GenerateWindow::AudioReferenceScope scope, const String& trackId, const String& clipId)
{
    using Scope = GenerateWindow::AudioReferenceScope;
    const bool useLoop = scope == Scope::trackLoop;
    if (recording || exporting || startupAudioPreparing || audibleConductor || writeDirty)
    {
        notify("Finish the current audio or automation edit before preparing a reference.");
        return;
    }
    int channel = arrangement.selectedTrack(), item = arrangement.selectedClipIndex();
    if (trackId.isNotEmpty())
    {
        const auto owner = std::find_if(session.tracks.begin(), session.tracks.end(),
                                        [&](const auto& track) { return track.id == trackId; });
        if (owner == session.tracks.end()) { notify("The source track is no longer available."); return; }
        const auto clip = std::find_if(owner->clips.begin(), owner->clips.end(),
                                       [&](const auto& source) { return source.id == clipId; });
        if (clip == owner->clips.end()) { notify("The source clip is no longer available."); return; }
        channel = int(owner - session.tracks.begin());
        item = int(clip - owner->clips.begin());
    }
    if (!isPositiveAndBelow(channel, int(session.tracks.size())))
    {
        notify("Select an audio or instrument track first.");
        return;
    }
    const auto& track = session.tracks[size_t(channel)];
    const bool instrument = track.type == "midi";
    if ((track.type != "audio" && !instrument) || track.freeze)
    {
        notify("Select an unfrozen audio or instrument track first.");
        return;
    }
    if (instrument && track.instrument.isEmpty() && track.instrumentPlugin.identifier.isEmpty())
    {
        notify("Load an instrument before preparing a reference from MIDI.");
        return;
    }

    const ConductorMap clock(session);
    Range<double> span;
    String label;
    std::vector<Clip> clips;
    if (useLoop)
    {
        span = timeline::bounds(session, true, clock);
        label = track.name + " loop";
        for (const auto& clip : track.clips)
            if (span.intersects({clip.beat, clip.beat + clip.length})) clips.push_back(clip);
    }
    else if (isPositiveAndBelow(item, int(track.clips.size())))
    {
        const auto& clip = track.clips[size_t(item)];
        span = {clip.beat, clip.beat + clip.length};
        label = clip.name;
        if (scope == Scope::clipLoop)
        {
            span = span.getIntersectionWith(timeline::bounds(session, true, clock));
            if (span.isEmpty()) { notify("Set the loop inside the selected clip's range."); return; }
            label += " loop";
        }
        clips.push_back(clip);
    }
    if (clips.empty())
    {
        notify(useLoop ? "The selected track has no clips in this loop." : "Select an audio or MIDI clip first.");
        return;
    }
    constexpr double renderRate = 44100.;
    constexpr auto maxFrames = int64(stableAudio::maxRequestBytes - stableAudio::referenceBodyHeadroom) / 4;
    const auto frames = clock.beatToFrame(span.getEnd(), renderRate) - clock.beatToFrame(span.getStart(), renderRate);
    if (frames < int64(stableAudio::minReferenceSeconds * renderRate) || frames > maxFrames)
    {
        notify("Choose " + String(stableAudio::minReferenceSeconds, 0) + " to " + String(int(maxFrames / renderRate)) +
               " seconds of audio. Set Loop In and Out to choose a longer or shorter passage.");
        return;
    }

    StringArray paths;
    for (const auto& clip : clips)
    {
        if (clip.file.isNotEmpty()) paths.addIfNotAlreadyThere(clip.file);
        for (const auto& take : clip.takes)
            if (take.file.isNotEmpty()) paths.addIfNotAlreadyThere(take.file);
    }
    std::vector<ComparisonFileStamp> sources;
    for (const auto& path : paths)
    {
        File file;
        if (projectMedia::resolvePath(session.folder, path, file).wasOk() && file.existsAsFile())
            sources.push_back(ComparisonFileStamp::capture(file));
    }

    openGenerator();
    if (!generator->canAttachAudioReference())
    {
        generator->showAudioReferenceStatus("Finish the active generation before attaching an audio reference.");
        return;
    }
    if (variationRenderActive) variationRenderActive->store(false);
    auto active = std::make_shared<std::atomic<bool>>(true);
    variationRenderActive = active;
    const auto revision = ++variationRenderRevision;
    const auto owner = projectOpenRevision, serial = editSerial;
    auto snapshot = instrument ? session : clipLevels::timing(session);
    if (instrument) engine.capturePluginState(snapshot);
    else snapshot.tracks = {track};
    const auto sourceTrack = track.id;
    const auto sourceClip = useLoop ? String{} : clips.front().id;
    const auto instrumentState = instrument ? snapshot.tracks[size_t(channel)].instrumentPlugin.state : String{};
    std::shared_ptr<Engine> peer;
    if (instrument) peer = engine.makeOfflinePeer();
    auto scratch = std::make_shared<VariationScratch>();
    const auto bpm = clock.tempoAt(span.getStart());
    generator->showAudioReferenceStatus("Rendering the reference locally before track effects...", true);
    const auto safe = SafePointer<Studio>(this);
    auto current = [safe, revision, owner, active] {
        return safe && safe->projectOpenRevision == owner && safe->variationRenderRevision == revision && active->load();
    };
    auto deliver = [safe, current, serial, bpm, label, scratch, channel, sourceTrack,
                    instrument, instrumentState, sources = std::move(sources)](
                        Result result, lyria::AudioReferenceOrigin origin, float gain = 1.f) {
        if (!current()) return;
        safe->variationRenderActive.reset();
        if (!safe->generator) return;
        if (!safe->generator->isVisible() || !safe->generator->canAttachAudioReference())
        {
            safe->generator->showAudioReferenceStatus({});
            return;
        }
        if (result.failed()) { safe->generator->showAudioReferenceStatus(result.getErrorMessage()); return; }
        if (safe->editSerial != serial ||
            !std::all_of(sources.begin(), sources.end(), std::mem_fn(&ComparisonFileStamp::matchesDisk)))
        {
            safe->generator->showAudioReferenceStatus("The arrangement or source changed. Prepare the reference again.");
            return;
        }
        if (instrument)
        {
            auto observed = safe->session;
            safe->engine.capturePluginState(observed);
            if (!isPositiveAndBelow(channel, int(observed.tracks.size())) || observed.tracks[size_t(channel)].id != sourceTrack ||
                observed.tracks[size_t(channel)].instrumentPlugin.state != instrumentState)
            {
                safe->generator->showAudioReferenceStatus("The instrument changed. Prepare the reference again.");
                return;
            }
        }
        lyria::AudioReference reference;
        if (auto collected = lyria::collectAudioReference(safe->session.folder, scratch->wav, reference); collected.failed())
        {
            safe->generator->showAudioReferenceStatus(collected.getErrorMessage());
            return;
        }
        reference.label = label.replaceCharacters("\r\n\t", "   ").trim().substring(0, 120);
        reference.origin = std::move(origin);
        if (safe->generator->attachAudioReference(std::move(reference), bpm) && gain < 1.f)
            safe->generator->showAudioReferenceStatus("Adjusted the reference by " +
                String(Decibels::gainToDecibels(gain), 1) + " dB for WAV headroom. Audition the collected reference.");
    };
    if (!Thread::launch([snapshot = std::move(snapshot), clips = std::move(clips), span, sourceTrack, sourceClip,
                         channel, scratch, active, peer, current, deliver]() mutable {
        lyria::AudioReferenceOrigin origin;
        auto result = Result::ok();
        Session print;
        try
        {
            const auto cancelled = [active] { return !active->load(); };
            result = lyria::captureAudioReferenceOrigin(snapshot, sourceTrack, sourceClip, span, origin, cancelled);
            if (result.wasOk())
            {
                if (peer)
                    print = instrumentReferencePrint(snapshot, channel, sourceClip, span, renderRate);
                else
                {
                    snapshot.renderRate = renderRate;
                    result = clipLevels::print(snapshot, std::move(clips), span, scratch->wav, cancelled, 16);
                }
            }
        }
        catch (const std::exception&) { result = Result::fail("Could not render the audio reference."); }
        MessageManager::callAsync([result, scratch, active, peer, current, deliver,
                                   origin = std::move(origin), print = std::move(print)]() mutable {
            if (!current()) return;
            if (result.failed() || !peer)
            {
                deliver(result, std::move(origin));
                return;
            }
            peer->exportAsync(std::move(print), scratch->floating, -1,
                [peer, current, active, scratch, deliver, origin = std::move(origin)](String issue) {
                    if (!current()) return;
                    if (issue.isNotEmpty()) { deliver(Result::fail(issue), origin); return; }
                    if (!Thread::launch([active, scratch, deliver, origin] {
                        float gain = 1.f;
                        auto result = Result::ok();
                        try { result = encodeInstrumentReference(*scratch, *active, gain); }
                        catch (const std::exception&) { result = Result::fail("Could not encode the collected instrument WAV."); }
                        MessageManager::callAsync([deliver, origin, result, gain] { deliver(result, origin, gain); });
                    })) deliver(Result::fail("Could not start encoding the local instrument WAV."), origin);
                }, false, false, active);
        });
    }))
    {
        variationRenderActive.reset();
        generator->showAudioReferenceStatus("Could not start the local audio render.");
    }
}

Result Studio::validateVariationTarget(const lyria::AudioVariationTarget& target, int& track, int& clip)
{
    if (target.origin.kind != lyria::AudioReferenceOriginKind::instrument)
        return lyria::validateAudioVariationTarget(session, target, track, clip);
    auto observed = session;
    engine.capturePluginState(observed);
    return lyria::validateAudioVariationTarget(observed, target, track, clip);
}

Result Studio::openAudioVariationReturn(const lyria::Take& take)
{
    if (recording || exporting || startupAudioPreparing || audibleConductor || writeDirty)
        return Result::fail("Finish the active audio or automation edit before reviewing the variation.");
    auto safe = SafePointer<Studio>(this);
    const auto owner = projectOpenRevision, revision = ++variationReviewRevision;
    auto snapshot = session;
    if (take.brief.audioReference && take.brief.audioReference->origin &&
        take.brief.audioReference->origin->kind == lyria::AudioReferenceOriginKind::instrument)
        engine.capturePluginState(snapshot);
    if (!Thread::launch([safe, owner, revision, snapshot = std::move(snapshot), take] {
        lyria::AudioVariationTarget target;
        auto result = Result::ok();
        try { result = lyria::resolveAudioVariationTarget(snapshot, take, target); }
        catch (const std::exception&) { result = Result::fail("Could not check the variation and its original source."); }
        MessageManager::callAsync([safe, owner, revision, take, target = std::move(target), result]() mutable {
            if (!safe || safe->projectOpenRevision != owner || safe->variationReviewRevision != revision ||
                !safe->generator || !safe->generator->isVisible()) return;
            if (result.failed()) { safe->generator->showPlacementResult(result.getErrorMessage()); return; }
            if (auto current = safe->validateVariationTarget(target, target.track, target.clip);
                current.failed())
            {
                safe->generator->showPlacementResult(current.getErrorMessage());
                return;
            }
            safe->generator->reviewAudioVariation(take, std::move(target));
        });
    })) return Result::fail("Could not start checking the original arrangement.");
    return Result::ok();
}

Result Studio::placeAudioVariation(const lyria::Take& take, const lyria::TakeExcerpt& excerpt,
                                   const lyria::AudioVariationTarget& target, Range<double> localBeats,
                                   std::function<void(String)> done)
{
    if (recording || exporting || startupAudioPreparing || audibleConductor || writeDirty)
        return Result::fail("Finish the active audio or automation edit before placing the variation.");
    const auto safe = SafePointer<Studio>(this);
    const auto owner = projectOpenRevision;
    auto verify = [safe, owner, target] {
        if (!safe || safe->projectOpenRevision != owner)
            return Result::fail("Open the original project to place the variation.");
        int track = -1, clip = -1;
        return safe->validateVariationTarget(target, track, clip);
    };
    if (target.origin.canReturnToComp())
    {
        lyria::FittedCompPlan plan;
        if (auto result = lyria::planAudioVariationComp(session, take, excerpt, target, localBeats, plan); result.failed())
            return result;
        return queueFittedCompLane(std::move(plan), std::move(done), std::move(verify));
    }

    auto next = session;
    if (target.origin.kind == lyria::AudioReferenceOriginKind::instrument)
        engine.capturePluginState(next);
    int track = -1;
    if (auto result = lyria::fitAudioVariationLayer(next, take, excerpt, target, track); result.failed())
        return result;
    commitClipBatch(std::move(next), true, [safe, done = std::move(done), track](Result result) {
        if (!safe) return;
        if (result.wasOk())
        {
            safe->arrangement.refresh();
            safe->revealGeneratedClip(track, 0);
        }
        const auto message = result.wasOk() ? String("Variation fitted on a new track at the original range.")
                                            : result.getErrorMessage();
        safe->notify(message);
        if (done) done(message);
    }, false, std::move(verify));
    return Result::ok();
}

Result Studio::compareAudioVariation(const lyria::Take& take, const lyria::TakeExcerpt& excerpt,
                                     const lyria::AudioVariationTarget& target, Range<double> localBeats,
                                     std::function<bool()> current,
                                     std::function<void(String)> done)
{
    return compareFittedTakeMix(take, excerpt, localBeats, target, {}, {}, std::move(current), std::move(done));
}

Result Studio::compareFittedTakeMix(const lyria::Take& take, const lyria::TakeExcerpt& excerpt,
                                  Range<double> localBeats, std::optional<lyria::AudioVariationTarget> target,
                                  const String& trackId, const String& clipId,
                                  std::function<bool()> current, std::function<void(String)> done)
{
    if (recording || exporting || startupAudioPreparing || audibleConductor || writeDirty)
        return Result::fail("Finish the active audio or automation edit before comparing the fit.");
    auto baseline = std::make_shared<Session>(session);
    engine.capturePluginState(*baseline);
    auto safe = SafePointer<Studio>(this);
    const auto owner = projectOpenRevision, edit = editSerial;
    auto alive = [safe, owner, current = std::move(current)] {
        return safe && safe->projectOpenRevision == owner && current && current();
    };
    notify("Preparing the fitted take comparison...");
    if (!Thread::launch([safe, baseline, take, excerpt, target, trackId, clipId, localBeats, alive, edit, done] {
        auto prepared = std::make_shared<FittedTakeMixPreparation>();
        auto result = Result::ok();
        try
        {
            if (target) result = prepareVariationMix(*baseline, take, excerpt, *target, localBeats, *prepared);
            else if (const auto address = locateAudio(*baseline, trackId, clipId))
            {
                const auto& clip = baseline->tracks[size_t(address->track)].clips[size_t(address->clip)];
                lyria::FittedCompPlan plan;
                result = lyria::planFittedComp(*baseline, take, excerpt, trackId, clipId, localBeats, plan);
                if (result.wasOk()) result = prepareFittedCompMix(*baseline, plan, {clip.beat, clip.beat + clip.length}, *prepared);
            }
            else result = Result::fail("The destination audio clip is unavailable.");
        }
        catch (const std::exception&) { result = Result::fail("Could not prepare the fitted take for comparison."); }
        MessageManager::callAsync([safe, baseline, target, alive, edit, done, prepared, result] {
            if (!alive()) return;
            if (result.failed()) { done(result.getErrorMessage()); return; }
            auto verify = [safe, alive, baseline, target, edit, trial = prepared->trial, records = prepared->mix.records] {
                if (!alive() || safe->editSerial != edit || safe->recording || safe->exporting ||
                    safe->startupAudioPreparing || safe->audibleConductor || safe->writeDirty)
                    return Result::fail("The review or arrangement changed. Compare the fit again.");
                if ((trial && !trial->filesMatch()) ||
                    !std::all_of(records.begin(), records.end(), std::mem_fn(&ComparisonFileStamp::matchesDisk)))
                    return Result::fail("A source used in the mix changed. Compare the fit again.");
                auto live = safe->session;
                safe->engine.capturePluginState(live);
                if (target)
                {
                    int track = -1, clip = -1;
                    if (auto bound = lyria::validateAudioVariationTarget(live, *target, track, clip); bound.failed()) return bound;
                }
                return sameCueMixRouting(*baseline, live) ? Result::ok()
                    : Result::fail("The mix changed. Compare the fit again.");
            };
            if (auto bound = verify(); bound.failed()) { done(bound.getErrorMessage()); return; }
            const std::array labels{prepared->mix.currentLabel, prepared->mix.draftLabel};
            safe->notify("Printing the original mix and fitted take...");
            renderCueMixAuditionAsync(safe->engine.makeOfflinePeer(), std::move(prepared->mix), alive,
                [safe, alive, verify, done, prepared, labels](Result rendered, std::shared_ptr<CueAuditionFiles> files) {
                    if (!alive()) return;
                    if (rendered.failed()) { done(rendered.getErrorMessage()); return; }
                    if (auto bound = verify(); bound.failed()) { done(bound.getErrorMessage()); return; }
                    const std::array prints{ComparisonFileStamp::capture(files->current()),
                                            ComparisonFileStamp::capture(files->draft())};
                    ReferenceWindow::ReviewDraft accept = [safe, verify, prints, prepared](
                        int side, std::function<bool()> reviewing, std::function<void(String)> complete) {
                        if (!safe || side != 1 || !reviewing || !reviewing())
                            return Result::fail("Choose B in the current comparison.");
                        auto commitCheck = [safe, reviewing, verify, prints] {
                            if (!safe || !reviewing()) return Result::fail("The comparison was closed.");
                            if (safe->engine.playing()) return Result::fail("Pause the arrangement before applying B.");
                            if (!std::all_of(prints.begin(), prints.end(), std::mem_fn(&ComparisonFileStamp::matchesDisk)))
                                return Result::fail("A comparison print changed. Compare the fit again.");
                            return verify();
                        };
                        if (auto bound = commitCheck(); bound.failed()) return bound;
                        const bool asLane = bool(prepared->trial);
                        auto install = [safe, asLane, complete, commitCheck](Session next, int track, int clip, Result ready) {
                            if (!safe) return;
                            if (ready.failed()) { complete(ready.getErrorMessage()); return; }
                            if (auto bound = commitCheck(); bound.failed()) { complete(bound.getErrorMessage()); return; }
                            safe->commitClipBatch(std::move(next), true, [safe, track, clip, asLane, complete](Result installed) {
                                if (!safe) return;
                                if (installed.wasOk())
                                {
                                    safe->arrangement.refresh();
                                    safe->revealGeneratedClip(track, clip);
                                    safe->notify(asLane ? "Used B in the original comp." : "Placed the layer heard in B.");
                                }
                                complete(installed.getErrorMessage());
                            }, false, commitCheck);
                        };
                        if (!Thread::launch([next = safe->session, prepared, install]() mutable {
                            int track = -1, clip = -1;
                            auto status = Result::ok();
                            try { status = applyAuditionedFittedTake(next, *prepared, track, clip); }
                            catch (const std::exception&) { status = Result::fail("Could not prepare the selected fit."); }
                            MessageManager::callAsync([next = std::move(next), status, track, clip, install]() mutable {
                                install(std::move(next), track, clip, status);
                            });
                        })) return Result::fail("Could not start applying the selected fit.");
                        return Result::ok();
                    };
                    ReferenceWindow::TakeReview options;
                    options.labels = labels;
                    options.savedRange = prepared->listeningRange;
                    options.readySummary = prepared->trial
                        ? "A is the current comp. B uses the take in the reviewed clip range."
                        : "A is the current mix. B adds the fitted layer.";
                    safe->openReference(files->current(), files->draft(), files, true, std::move(accept),
                        prepared->trial ? ReferenceWindow::CueReview::audioComp : ReferenceWindow::CueReview::instrumentPart,
                        std::move(options));
                    done({});
                }, true);
        });
    })) return Result::fail("Could not start the local fitted take comparison.");
    return Result::ok();
}

Result Studio::compareTimelineExcerpt(const lyria::Take& take, const lyria::TakeExcerpt& excerpt, double beat,
                                      const String& destination, std::function<bool()> current, std::function<void(String)> done)
{
    return compareTimelineExcerpt(take, excerpt, beat, destination, std::move(current), std::move(done), {});
}

Result Studio::compareTimelineExcerpt(const lyria::Take& take, const lyria::TakeExcerpt& excerpt, double beat,
                                      const String& destination, std::function<bool()> current, std::function<void(String)> done,
                                      std::function<Result()> referenceInputs)
{
    if (recording || exporting || startupAudioPreparing || audibleConductor || writeDirty)
        return Result::fail("Finish the active audio or automation edit before comparing the excerpt.");
    auto baseline = std::make_shared<Session>(session);
    engine.capturePluginState(*baseline);
    const auto safe = SafePointer<Studio>(this);
    const auto owner = projectOpenRevision, serial = editSerial;
    const auto relocation = engine.playhead().relocation;
    auto alive = [safe, owner, current = std::move(current)] {
        return safe && safe->projectOpenRevision == owner && current && current();
    };
    struct Prepared
    {
        CueMixAudition mix;
        int track = -1, bars = 1;
        std::optional<Track> newTrack;
        Clip excerpt;
        String trackName;
    };
    if (!Thread::launch([safe, baseline, take, excerpt, beat, destination, alive, owner, serial, relocation, done, referenceInputs] {
        auto prepared = std::make_shared<Prepared>();
        auto result = Result::ok();
        try
        {
            auto draft = *baseline;
            result = lyria::placeExcerptAtPlayhead(draft, take, excerpt, beat, prepared->track, destination);
            if (result.wasOk())
            {
                const auto& track = draft.tracks[size_t(prepared->track)];
                const auto& clip = track.clips.back();
                prepared->trackName = track.name;
                prepared->bars = draft.bars;
                prepared->excerpt = clip;
                if (destination.isEmpty()) prepared->newTrack = track;
                const ConductorMap map(draft);
                const auto end = clip.beat + clip.length;
                const Range<double> context{
                    jmax(0., clip.beat - map.barLengthAt(clip.beat)),
                    jmin(map.barStart(draft.bars), end + map.barLengthAt(std::nextafter(end, clip.beat)))};
                auto dry = *baseline;
                dry.bars = draft.bars;
                result = prepareTakeMixAudition(dry, std::move(draft), context, take.brief.title, prepared->mix);
                if (result.wasOk())
                    prepared->mix.records.push_back(ComparisonFileStamp::capture(take.directory.getChildFile("take.json")));
            }
        }
        catch (const std::exception&) { result = Result::fail("Could not prepare the excerpt comparison."); }
        MessageManager::callAsync([safe, baseline, beat, destination, alive, owner, serial, relocation, done, prepared, result, referenceInputs] {
            if (!alive()) return;
            if (result.failed()) { done(result.getErrorMessage()); return; }
            auto verify = [safe, baseline, alive, owner, serial, beat, relocation, referenceInputs, records = prepared->mix.records] {
                // A source comparison hands off its own Reference window to the rendered mix.
                if (!safe || safe->projectOpenRevision != owner || (!referenceInputs && !alive()) ||
                    safe->editSerial != serial || safe->recording || safe->exporting ||
                    safe->startupAudioPreparing || safe->audibleConductor || safe->writeDirty)
                    return Result::fail("The review or arrangement changed. Compare the excerpt again.");
                if (referenceInputs)
                {
                    if (auto bound = referenceInputs(); bound.failed()) return bound;
                    const auto cursor = safe->engine.playhead();
                    if (cursor.relocation != relocation && (cursor.playing || std::abs(cursor.beat - beat) > 1.e-9))
                        return Result::fail("The playhead changed. Compare the excerpt again at the current position.");
                }
                if (!std::all_of(records.begin(), records.end(), std::mem_fn(&ComparisonFileStamp::matchesDisk)))
                    return Result::fail("A source used in the comparison changed. Compare the excerpt again.");
                auto live = safe->session;
                safe->engine.capturePluginState(live);
                return sameCueMixRouting(*baseline, live) ? Result::ok()
                    : Result::fail("The mix changed. Compare the excerpt again.");
            };
            if (auto ready = verify(); ready.failed()) { done(ready.getErrorMessage()); return; }
            const std::array labels{prepared->mix.currentLabel, prepared->mix.draftLabel};
            renderCueMixAuditionAsync(safe->engine.makeOfflinePeer(), std::move(prepared->mix), alive,
                [safe, alive, verify, done, prepared, destination, labels, referenceInputs](Result rendered, std::shared_ptr<CueAuditionFiles> files) {
                    if (!alive()) return;
                    if (rendered.failed()) { done(rendered.getErrorMessage()); return; }
                    if (auto ready = verify(); ready.failed()) { done(ready.getErrorMessage()); return; }
                    const std::array prints{ComparisonFileStamp::capture(files->current()), ComparisonFileStamp::capture(files->draft())};
                    ReferenceWindow::ReviewDraft adopt = [safe, verify, prepared, destination, prints](
                        int side, std::function<bool()> referenceOpen, std::function<void(String)> complete) {
                        if (!safe || side != 1) return Result::fail("Choose B to place the compared excerpt.");
                        const auto existingTrack = !prepared->newTrack.has_value();
                        auto commitCheck = [safe, referenceOpen, verify, prints, existingTrack] {
                            if (!safe || !referenceOpen()) return Result::fail("The comparison was closed.");
                            if (!existingTrack && safe->engine.playing())
                                return Result::fail("Pause the arrangement before placing the excerpt on a new track.");
                            if (!std::all_of(prints.begin(), prints.end(), std::mem_fn(&ComparisonFileStamp::matchesDisk)))
                                return Result::fail("A comparison print changed. Compare the excerpt again.");
                            return verify();
                        };
                        if (auto ready = commitCheck(); ready.failed()) return ready;
                        auto next = safe->session;
                        const int track = prepared->track;
                        if (prepared->newTrack) next.tracks.push_back(*prepared->newTrack);
                        else
                        {
                            if (!isPositiveAndBelow(track, int(next.tracks.size())) || next.tracks[size_t(track)].id != destination)
                                return Result::fail("The destination track changed. Compare the excerpt again.");
                            next.tracks[size_t(track)].clips.push_back(prepared->excerpt);
                        }
                        const int clip = int(next.tracks[size_t(track)].clips.size()) - 1;
                        next.bars = jmax(next.bars, prepared->bars);
                        safe->commitClipBatch(std::move(next), false, [safe, track, clip, complete](Result placed) {
                            if (!safe) return;
                            if (placed.wasOk())
                            {
                                safe->arrangement.refresh();
                                safe->revealGeneratedClip(track, clip);
                                safe->notify("Placed the excerpt heard in B.");
                            }
                            complete(placed.getErrorMessage());
                        }, false, std::move(commitCheck), existingTrack);
                        return Result::ok();
                    };
                    ReferenceWindow::TakeReview options;
                    options.labels = labels;
                    if (destination.isNotEmpty()) options.partDestination = prepared->trackName;
                    options.readySummary = prepared->newTrack
                        ? "A is the current mix. B adds the excerpt on a new track."
                        : "A is the current mix. B adds the excerpt on " + prepared->trackName + ".";
                    auto resume = referenceInputs && safe->referenceWindow
                        ? safe->referenceWindow->captureTakeComparisonForReturn() : std::function<void()>{};
                    safe->openReference(files->current(), files->draft(), files, true, std::move(adopt),
                                        ReferenceWindow::CueReview::timelineExcerpt, std::move(options));
                    if (resume)
                        safe->referenceWindow->setTakeComparisonReturn([referenceInputs, resume = std::move(resume)] {
                            if (auto bound = referenceInputs(); bound.failed()) return bound;
                            resume();
                            return Result::ok();
                        });
                    done({});
                }, true);
        });
    })) return Result::fail("Could not start the excerpt comparison.");
    return Result::ok();
}

Result Studio::queueFittedCompLane(lyria::FittedCompPlan plan, std::function<void(String)> done,
                                 std::function<Result()> verify)
{
    auto safe = SafePointer<Studio>(this);
    const auto owner = projectOpenRevision;
    auto report = [safe, done = std::move(done)](const String& status) {
        if (!safe) return;
        safe->notify(status);
        if (done) done(status);
        else if (safe->generator) safe->generator->showPlacementResult(status);
    };
    if (!Thread::launch([safe, plan = std::move(plan), owner, report, verify] {
        lyria::FittedCompMedia media;
        auto result = Result::ok();
        try { result = lyria::prepareFittedComp(plan, media); }
        catch (const std::exception&) { result = Result::fail("Could not process the fitted take."); }
        MessageManager::callAsync([safe, plan, media, result, owner, report, verify] {
            if (!safe || safe->projectOpenRevision != owner) return;
            if (result.failed()) { report(result.getErrorMessage()); return; }
            if (safe->recording || safe->exporting || safe->audibleConductor ||
                safe->startupAudioPreparing || safe->writeDirty)
            {
                report("Fitted audio saved. Reopen the fit when the project is ready.");
                return;
            }
            if (verify)
                if (auto bound = verify(); bound.failed()) { report(bound.getErrorMessage()); return; }
            auto candidate = safe->session;
            lyria::ExcerptLane lane;
            if (auto placed = lyria::attachFittedComp(candidate, plan, media, lane); placed.failed())
            {
                report(placed.getErrorMessage());
                return;
            }
            if (!lane.added)
            {
                safe->arrangement.editTakes(lane.track, lane.clip, lane.laneId);
                report("Opened the existing fitted excerpt lane.");
                return;
            }
            auto clipWithLane = candidate.tracks[size_t(lane.track)].clips[size_t(lane.clip)];
            const auto edit = safe->editSerial;
            auto current = [safe, owner, edit, verify] {
                return safe && safe->projectOpenRevision == owner && safe->editSerial == edit &&
                    !safe->recording && !safe->exporting && !safe->audibleConductor &&
                    !safe->startupAudioPreparing && !safe->writeDirty && (!verify || verify().wasOk());
            };
            safe->engine.setElasticClipAsync(candidate, plan.trackId, plan.clipId,
                [safe, lane, report, clipWithLane = std::move(clipWithLane), owner](String issue) mutable {
                    if (!safe || safe->projectOpenRevision != owner) return;
                    // The engine ran the final guard before swapping the graph on this message thread.
                    if (issue.isNotEmpty())
                    {
                        report(issue.containsIgnoreCase("cancel")
                            ? String("The fitted audio is saved. Reopen the fit on the current clip.") : issue);
                        return;
                    }
                    safe->session.tracks[size_t(lane.track)].clips[size_t(lane.clip)] = std::move(clipWithLane);
                    safe->checkpoint();
                    safe->arrangement.refresh();
                    safe->arrangement.editTakes(lane.track, lane.clip, lane.laneId);
                    report("Fitted take ready. Select its range to hear it in the comp.");
                }, current);
        });
    })) return Result::fail("Could not start the fitted take worker.");
    return Result::ok();
}

Result Studio::openTakeGrooveCapture(const lyria::Take& take, const lyria::TakeExcerpt& excerpt,
                                     const lyria::TakeGrooveGrid& grid)
{
    if (recording || exporting || audibleConductor || startupAudioPreparing)
        return Result::fail("Finish the current recording, export or timing edit before reviewing the groove.");
    Session draft;
    if (auto result = lyria::prepareTakeGrooveReference(session, take, excerpt, grid, draft); result.failed()) return result;
    auto reference = std::make_shared<const Session>(std::move(draft));
    if (warpWindow) warpWindow->stopPreview();
    beatMapWindow.reset();
    auto safe = SafePointer<Studio>(this);
    const auto owner = projectOpenRevision;
    std::shared_ptr<Engine> peer = engine.makeOfflinePeer();
    BeatMapWindow::Render render = [reference, peer](const File& destination, std::function<void(String)> done) {
        peer->exportAsync(*reference, destination, 0, [peer, done = std::move(done)](String issue) { done(issue); });
    };
    BeatMapWindow::Capture capture = [safe, owner, reference](const beatmap::Analysis& review, int firstBar, int bars,
                                                               const String& name) {
        if (!safe || safe->projectOpenRevision != owner || safe->recording || safe->exporting || safe->audibleConductor)
            return Result::fail("Return to the original project before saving the groove.");
        GrooveTemplate pattern;
        if (auto result = lyria::captureTakeGroove(safe->session, *reference, review, firstBar, bars, name, pattern);
            result.failed()) return result;
        const auto count = safe->session.grooves.size();
        const auto id = groove::addToPool(safe->session, std::move(pattern));
        if (safe->session.grooves.size() != count) safe->checkpoint();
        const auto saved = std::find_if(safe->session.grooves.begin(), safe->session.grooves.end(),
                                         [&](const auto& item) { return item.id == id; });
        if (saved != safe->session.grooves.end()) safe->notify("Saved " + saved->name + " to Groove");
        return Result::ok();
    };
    beatMapWindow = std::make_unique<BeatMapWindow>(*reference, 0, 0, engine.devices(), std::move(render),
        BeatMapWindow::Apply{}, [safe] { return safe && safe->beginClipPreview(); }, BeatMapWindow::Quantize{}, std::move(capture));
    beatMapWindow->setVisible(true);
    beatMapWindow->toFront(true);
    return Result::ok();
}

Result Studio::openTakeTriggerReview(const lyria::Take& take, const lyria::TakeExcerpt& excerpt, double startBeat)
{
    if (recording || exporting || audibleConductor || startupAudioPreparing)
        return Result::fail("Finish the active recording, export or timing edit before reviewing hits.");

    Session draft;
    if (auto result = lyria::prepareTakeTriggerReference(session, take, excerpt, startBeat, draft); result.failed())
        return result;

    auto reference = std::make_shared<const Session>(std::move(draft));
    if (warpWindow) warpWindow->stopPreview();
    beatMapWindow.reset();
    auto safe = SafePointer<Studio>(this);
    std::shared_ptr<Engine> peer = engine.makeOfflinePeer();
    BeatMapWindow::Render render = [reference, peer](const File& destination, std::function<void(String)> done) {
        peer->exportAsync(*reference, destination, 0, [peer, done = std::move(done)](String issue) { done(issue); });
    };
    beatMapWindow = std::make_unique<BeatMapWindow>(*reference, 0, 0, engine.devices(), std::move(render),
        BeatMapWindow::Apply{}, [safe] { return safe && safe->beginClipPreview(); },
        BeatMapWindow::Quantize{}, BeatMapWindow::Capture{}, midiTriggerTarget(reference));
    beatMapWindow->toFront(true);
    return Result::ok();
}

Result Studio::openTakePitchReview(const lyria::Take& take, const lyria::TakeExcerpt& excerpt, double startBeat)
{
    if (recording || exporting || audibleConductor || startupAudioPreparing || writeDirty)
        return Result::fail("Finish the current audio or automation edit before reviewing pitches.");
    Session draft;
    if (auto result = lyria::prepareTakeTriggerReference(session, take, excerpt, startBeat, draft); result.failed())
        return result;
    auto reference = std::make_shared<const Session>(std::move(draft));
    showPitchedMidi(*reference, 0, 0, reference);
    return Result::ok();
}

void Studio::revealPlacedGeneratedTake(const String& trackId, const String& clipId, const String& laneId)
{
    const auto address = locateAudio(session, trackId, clipId);
    if (!address) return;
    const auto original = session.tracks[size_t(address->track)].clips[size_t(address->clip)];
    const auto relative = laneId.isEmpty() ? original.file : lyria::placedTakeLaneSourcePath(original, laneId);
    if (relative.isEmpty()) { notify("The selected source is no longer available."); return; }
    const auto owner = projectOpenRevision, requested = ++placedTakeRevealRevision;
    if (!Thread::launch([safe = SafePointer<Studio>(this), project = session.folder, original, trackId, laneId, relative, owner, requested] {
        lyria::Take take;
        std::vector<ComparisonFileStamp> stamps;
        auto result = Result::ok();
        try
        {
            File media;
            result = projectMedia::resolvePath(project, relative, media);
            if (result.wasOk())
            {
                stamps.push_back(ComparisonFileStamp::capture(media));
                if (media.getFileName() == "Fitted.wav")
                    stamps.push_back(ComparisonFileStamp::capture(media.getSiblingFile("Fit.json")));
                result = laneId.isEmpty() ? lyria::readPlacedTakeSource(project, original, take)
                                          : lyria::readPlacedTakeLaneSource(project, original, laneId, take);
                if (result.wasOk())
                {
                    if (take.audio != media) stamps.push_back(ComparisonFileStamp::capture(take.audio));
                    stamps.push_back(ComparisonFileStamp::capture(take.directory.getChildFile("take.json")));
                }
            }
        }
        catch (const std::exception&) { result = Result::fail("Could not read the saved generation source."); }
        MessageManager::callAsync([safe, owner, requested, trackId, clipId = original.id, laneId, relative,
                                   take = std::move(take), stamps = std::move(stamps), result] {
            if (!safe || safe->projectOpenRevision != owner || safe->placedTakeRevealRevision != requested) return;
            const auto address = locateAudio(safe->session, trackId, clipId);
            if (!address) return;
            const auto& live = safe->session.tracks[size_t(address->track)].clips[size_t(address->clip)];
            const auto path = laneId.isEmpty() ? live.file : lyria::placedTakeLaneSourcePath(live, laneId);
            if (path != relative)
            {
                safe->notify("The selected source changed. Choose Reveal source again.");
                return;
            }
            if (result.failed()) { safe->showProblem(result.getErrorMessage()); return; }
            if (!std::all_of(stamps.begin(), stamps.end(), std::mem_fn(&ComparisonFileStamp::matchesDisk)))
            {
                safe->notify("The collected source changed. Choose Reveal source again.");
                return;
            }
            safe->openGenerator();
            if (!safe->generator->revealPlacedTake(take))
                safe->showProblem("The exact source take is no longer available in this library.");
        });
    })) notify("Could not start the source lookup.");
    else notify(juce::String::fromUTF8(u8"Finding the saved generation source…"));
}

void Studio::reviewPlacedInstrumentFit(const String& trackId, const String& clipId)
{
    if (recording || exporting || startupAudioPreparing || audibleConductor || writeDirty)
    {
        notify("Finish the current recording, export or edit before reviewing the fit.");
        return;
    }
    const auto owner = projectOpenRevision, request = ++placedTakeRevealRevision;
    if (!Thread::launch([safe = SafePointer<Studio>(this), snapshot = session, trackId, clipId, owner, request] {
        lyria::PlacedInstrumentFit fit;
        auto result = Result::ok();
        try { result = lyria::reopenPlacedInstrumentFit(snapshot, trackId, clipId, fit); }
        catch (const std::exception&) { result = Result::fail("Could not read the placed instrument fit."); }
        MessageManager::callAsync([safe, owner, request, result, fit = std::move(fit)]() mutable {
            if (!safe || safe->projectOpenRevision != owner || safe->placedTakeRevealRevision != request) return;
            if (result.failed()) { safe->showProblem(result.getErrorMessage()); return; }
            int track = -1, clip = -1;
            if (auto valid = lyria::validatePlacedInstrumentFit(safe->session, fit, track, clip); valid.failed())
            {
                safe->showProblem(valid.getErrorMessage());
                return;
            }
            safe->openGenerator();
            safe->generator->reviewPlacedInstrumentFit(std::move(fit));
        });
    })) notify("Could not start the fit review.");
    else notify("Checking the original source and placed fit...");
}

void Studio::reviewGeneratedCueFit(const String& trackId, const String& clipId)
{
    if (recording || exporting || audibleConductor || startupAudioPreparing)
    {
        notify("Finish the current recording, export or audio preparation before reviewing the section fit.");
        return;
    }
    const auto owner = projectOpenRevision, edit = editSerial;
    if (!Thread::launch([safe = SafePointer<Studio>(this), snapshot = session, trackId, clipId, owner, edit] {
        lyria::Take take;
        lyria::CueWarpReview review;
        auto result = Result::ok();
        try { result = lyria::reopenSectionCues(snapshot, trackId, clipId, take, review); }
        catch (const std::exception&) { result = Result::fail("Could not read the saved section fit."); }
        MessageManager::callAsync([safe, owner, edit, take = std::move(take), review = std::move(review), result]() mutable {
            if (!safe || safe->projectOpenRevision != owner) return;
            if (safe->editSerial != edit || safe->recording || safe->exporting || safe->audibleConductor)
            {
                safe->notify("The project changed. Reopen the placed clip's saved section fit.");
                return;
            }
            if (result.failed()) { safe->showProblem(result.getErrorMessage()); return; }
            safe->openGenerator();
            safe->generator->reviewPlacedSectionFit(take, std::move(review));
        });
    })) notify("Could not start the saved section review.");
    else notify(juce::String::fromUTF8(u8"Reading the saved section fit…"));
}

Result Studio::compareGeneratedCues(const lyria::Take& take, const lyria::CueWarpReview& review,
                                    const std::vector<int64>& boundaries, int cue, bool mix,
                                    std::function<bool()> visible, std::function<void(String)> done)
{
    if (recording || exporting || audibleConductor || startupAudioPreparing)
        return Result::fail("Finish the current recording, export or audio preparation before comparing the draft.");
    Session snapshot = session;
    engine.capturePluginState(snapshot);
    CueWarpPair pair;
    const auto context = mix ? AudioCompContext::mix : AudioCompContext::track;
    if (auto r = prepareCueWarpPair(snapshot, take, review, boundaries, cue, context, pair); r.failed()) return r;
    const auto& original = snapshot.tracks[size_t(pair.candidate.track)].clips[size_t(pair.candidate.clip)];
    const auto originalStamp = beatmap::sourceFingerprint(snapshot, original);
    const auto originalGain = original.gain;
    const auto trackId = pair.candidate.record["trackId"].toString(), clipId = original.id;

    const auto name = pair.cueName.isEmpty() ? "Entire fit" : pair.cueName;
    const auto label = File::createLegalFileName(String(mix ? "Mix - " : "Track - ") + name).substring(0, 70);
    const auto destination = session.folder.getChildFile("Comparisons/Cue fits").getNonexistentChildFile(label, "");
    const auto owner = projectOpenRevision, serial = editSerial;
    const bool alternate = review.alternateSourceSHA256.isNotEmpty();
    const auto aSettings = lyria::cuePitchText(pair.currentPitchSemitones) + ", " + lyria::cueTrimText(pair.currentTrimDb);
    const auto bSettings = lyria::cuePitchText(review.pitchSemitones) + ", " + lyria::cueTrimText(review.clipTrimDb);
    const auto songStart = session.songStart, songEnd = session.songEnd;
    auto safe = SafePointer<Studio>(this);
    auto alive = [safe, owner, visible = std::move(visible)] {
        return safe && safe->projectOpenRevision == owner && (!visible || visible());
    };
    std::shared_ptr<Engine> peer = engine.makeOfflinePeer();
    notify(juce::String::fromUTF8(u8"Printing current and draft cue fits…"));
    printCueWarpPairAsync(*peer, std::move(pair), destination, alive,
        [safe, peer, destination, alive, done = std::move(done), serial, songStart, songEnd,
         trackId, clipId, originalStamp, originalGain, alternate, mix, aSettings, bSettings](Result result) {
            // Keep a separately captured mix snapshot from an earlier edit out of the active review.
            if (!alive()) return;
            const auto address = locateAudio(safe->session, trackId, clipId);
            const auto* current = address ? &safe->session.tracks[size_t(address->track)].clips[size_t(address->clip)] : nullptr;
            String message;
            if (result.failed()) message = result.getErrorMessage();
            else if (safe->editSerial != serial || safe->recording || safe->audibleConductor ||
                     safe->session.songStart != songStart || safe->session.songEnd != songEnd || !current ||
                     current->gain != originalGain || beatmap::sourceFingerprint(safe->session, *current) != originalStamp)
                message = "The arrangement changed. Compare again to hear its current fit and draft.";
            else
            {
                safe->openReference(destination.getChildFile("A.wav"), destination.getChildFile("B.wav"), {}, mix);
                message = "A is the current fit (" + aSettings + "). B is the " +
                    (alternate ? "alternate" : "draft") + " (" + bSettings + "). " +
                    (alternate ? "Apply take to switch." : "Refit clip to apply.");
            }
            safe->notify(message);
            if (done) done(message);
        });
    return Result::ok();
}

Result Studio::auditionGeneratedCue(const lyria::Take& take, const lyria::CueWarpReview& review,
                                    const std::vector<int64>& boundaries, int cue,
                                    std::function<bool()> visible, std::function<void(String)> done)
{
    if (recording || exporting || audibleConductor || startupAudioPreparing || writeDirty)
        return Result::fail("Finish the current recording, export or edit before auditioning the cue.");
    auto snapshot = session;
    engine.capturePluginState(snapshot);

    auto safe = SafePointer<Studio>(this);
    const auto owner = projectOpenRevision, serial = editSerial;
    const auto songStart = session.songStart, songEnd = session.songEnd;
    const auto baseline = review.revision ? review.revision->receipt : File{};
    const auto baselineTime = baseline.getLastModificationTime();
    const auto baselineId = baseline.getFileIdentifier();
    const auto baselineSize = baseline.getSize();
    auto alive = [safe, owner, visible = std::move(visible)] {
        return safe && safe->projectOpenRevision == owner && (!visible || visible());
    };
    auto changed = [safe, serial, songStart, songEnd, baseline, baselineTime, baselineId, baselineSize] {
        return safe->editSerial != serial || safe->recording || safe->exporting || safe->audibleConductor ||
               safe->startupAudioPreparing || safe->writeDirty ||
               safe->session.songStart != songStart || safe->session.songEnd != songEnd ||
               (baseline != File{} && (!baseline.existsAsFile() || baseline.getSize() != baselineSize ||
                                        baseline.getLastModificationTime() != baselineTime ||
                                        baseline.getFileIdentifier() != baselineId));
    };
    auto finish = [safe, done = std::move(done)](const String& message) {
        safe->notify(message);
        if (done) done(message);
    };
    const bool addToTrack = cue >= 0 && review.cueTargetTrackId.isNotEmpty();
    const bool replaceCue = review.replaceSingleCue;
    const bool separate = cue < 0 && review.separateClips;
    if (!Thread::launch([safe, owner, snapshot = std::move(snapshot), take, review, boundaries, cue, addToTrack, replaceCue, separate,
                         alive, changed, finish]() mutable {
        CueMixAudition pair;
        std::vector<lyria::CueWarpFit> placements;
        auto result = Result::ok();
        try
        {
            auto* edit = !review.revision || (cue >= 0 && replaceCue) ? &placements : nullptr;
            result = cue >= 0 ? prepareSelectedCueMixAudition(snapshot, take, review, boundaries, cue, pair, edit)
                              : prepareCueMixAudition(snapshot, take, review, boundaries, cue, pair, edit);
        }
        catch (const std::exception&) { result = Result::fail("Could not read the reviewed cue for audition."); }
        MessageManager::callAsync([safe, owner, alive, changed, finish, pair = std::move(pair), placements = std::move(placements),
                                   result, cue, addToTrack, replaceCue, separate]() mutable {
            if (!alive()) return;
            if (changed()) { finish("The arrangement changed. Audition again for the current mix."); return; }
            if (result.failed()) { finish(result.getErrorMessage()); return; }
            const auto settings = lyria::cuePitchText(pair.pitchSemitones) + " and " + lyria::cueTrimText(pair.clipTrimDb);
            auto message = String(replaceCue ? "A is the current mix. B replaces this cue on its track at "
                : cue >= 0 ? (addToTrack ? "A is the current mix. B adds this cue to the selected track at "
                                                               : "A is the current mix. B adds this cue on a new track at ")
                                                 : separate ? "A is the current mix. B adds the separate section clips at "
                                                            : "A is the current mix. B is the full reviewed fit at ") + settings + ".";
            ReferenceWindow::ReviewDraft handoff;
            auto kind = ReferenceWindow::CueReview::savedDrafts;
            std::function<bool()> validMix;
            if (pair.replacement || !placements.empty())
            {
                validMix = [safe, owner, changed, compared = std::make_shared<const Session>(pair.current),
                            records = pair.records] {
                    if (!safe || safe->projectOpenRevision != owner || changed() ||
                        !std::all_of(records.begin(), records.end(), std::mem_fn(&ComparisonFileStamp::matchesDisk))) return false;
                    auto current = safe->session;
                    safe->engine.capturePluginState(current);
                    return sameCueMixRouting(*compared, current);
                };
            }
            const auto unchanged = pair.replacement && !placements.empty() && placements.front().reuseReceipt &&
                                   placements.front().receipt == pair.replacement->review.revision->receipt;
            if (pair.replacement)
            {
                kind = ReferenceWindow::CueReview::replacement;
                message += unchanged ? " B already matches the placed cue. Choose Review replacement to edit it."
                                     : " Choose Update cue from B to apply it, or Review replacement to keep editing.";
                handoff = [safe, choice = std::move(*pair.replacement), validMix](
                    int side, std::function<bool()> current, std::function<void(String)> failed) {
                        if (!safe || side != 1) return Result::fail("Choose the comparison's replacement in B.");
                        return safe->reviewCueReplacement(choice, validMix, std::move(current), std::move(failed));
                    };
            }
            std::shared_ptr<AuditionedCueFit> placement;
            if (!placements.empty() && !unchanged)
            {
                placement = std::make_shared<AuditionedCueFit>(
                    AuditionedCueFit::capture(pair.current, pair.draft, std::move(placements)));
                if (!pair.replacement)
                {
                    kind = ReferenceWindow::CueReview::sectionPlacement;
                    message += " Choose Place fit from B to use this audition.";
                }
            }
            renderCueMixAuditionAsync(safe->engine.makeOfflinePeer(), std::move(pair), alive,
                [safe, alive, changed, finish, message, kind, handoff = std::move(handoff),
                 placement = std::move(placement), validMix = std::move(validMix)](
                    Result printed, std::shared_ptr<CueAuditionFiles> files) mutable {
                    if (!alive()) return;
                    if (changed()) { finish("The arrangement changed. Audition again for the current mix."); return; }
                    if (printed.failed()) { finish(printed.getErrorMessage()); return; }
                    ReferenceWindow::TakeReview options;
                    const bool replacement = kind == ReferenceWindow::CueReview::replacement;
                    if (replacement) options.readySummary = message;
                    if (placement)
                    {
                        if (!validMix()) { finish("The mix changed. Audition the current section fit again."); return; }
                        const std::array prints{ComparisonFileStamp::capture(files->current()), ComparisonFileStamp::capture(files->draft())};
                        ReferenceWindow::PlaceTake apply = [safe, placement, validMix, prints, replacement, finish](
                            int side, Range<double>, std::function<bool()> current, std::function<void(Result)> done) {
                            if (!safe || side != 1) return Result::fail("Choose the auditioned section fit in B.");
                            auto verify = [safe, current, validMix, prints] {
                                if (!safe || !current()) return Result::fail("The comparison was closed.");
                                if (safe->engine.playing()) return Result::fail("Pause the arrangement before applying the fit.");
                                if (!validMix() ||
                                    !std::all_of(prints.begin(), prints.end(), std::mem_fn(&ComparisonFileStamp::matchesDisk)))
                                    return Result::fail("The mix or a comparison file changed. Audition the current section fit again.");
                                return Result::ok();
                            };
                            if (auto result = verify(); result.failed()) return result;
                            auto next = safe->session;
                            const auto track = placement->track;
                            int clip = -1;
                            if (auto status = placement->apply(next, clip); status.failed()) return status;
                            auto receipts = std::make_shared<CueFitReceipts>();
                            safe->commitClipBatch(std::move(next), true,
                                [safe, receipts, track, clip, done, replacement, finish](Result installed) {
                                if (installed.wasOk())
                                {
                                    receipts->keep = true;
                                    if (safe)
                                    {
                                        safe->arrangement.refresh();
                                        safe->revealGeneratedClip(track, clip);
                                        if (replacement) finish("Updated the cue from B. Reopen the cue to make another revision.");
                                        else safe->notify("Placed the section fit heard in B.");
                                    }
                                }
                                done(installed);
                            }, false, [verify, placement, receipts] {
                                if (auto status = verify(); status.failed()) return status;
                                return receipts->publish(placement->placements);
                            });
                            return Result::ok();
                        };
                        if (replacement) options.place = std::move(apply);
                        else
                            handoff = [apply = std::move(apply)](int side, std::function<bool()> current,
                                                                 std::function<void(String)> done) {
                                return apply(side, {}, std::move(current),
                                             [done = std::move(done)](Result result) { done(result.getErrorMessage()); });
                            };
                    }
                    safe->openReference(files->current(), files->draft(), files, true, std::move(handoff), kind, std::move(options));
                    finish(message);
                });
        });
    })) return Result::fail("Could not start the cue audition.");
    notify(cue >= 0 ? juce::String::fromUTF8(u8"Preparing this cue in the mix…") : juce::String::fromUTF8(u8"Preparing a full-fit preview…"));
    return Result::ok();
}

Result Studio::reviewCueReplacement(const lyria::CueReplacementChoice& choice, std::function<bool()> validMix,
                                    std::function<bool()> current, std::function<void(String)> failed)
{
    if (!validMix()) return Result::fail("The mix or saved cue changed. Compare again to review the current replacement.");
    const auto safe = SafePointer<Studio>(this);
    if (!Thread::launch([safe, choice, snapshot = session, validMix = std::move(validMix),
                         current = std::move(current), failed = std::move(failed)] {
        lyria::Take take;
        lyria::CueWarpReview review;
        auto result = Result::ok();
        try { result = lyria::reopenCueReplacementChoice(snapshot, choice, take, review); }
        catch (const std::exception&) { result = Result::fail("Could not reopen the compared replacement."); }
        MessageManager::callAsync([safe, validMix, current, failed, result,
                                   take = std::move(take), review = std::move(review)]() mutable {
            if (!safe || !current()) return;
            if (result.failed()) { failed(result.getErrorMessage()); return; }
            const auto currentAudio = [](const File& file, const lyria::ExcerptSource& source) {
                return file.getSize() == source.bytes && file.getLastModificationTime() == source.modified &&
                       file.getFileIdentifier() == source.fileId;
            };
            if (!validMix() || !currentAudio(take.audio, review.source) ||
                !currentAudio(review.revision->audio, review.revision->source))
            {
                failed("The mix or saved cue changed. Compare again to review the current replacement.");
                return;
            }
            if (safe->referenceWindow) safe->referenceWindow->closeButtonPressed();
            safe->openGenerator();
            safe->generator->reviewPlacedSectionFit(take, std::move(review));
            safe->notify("Review the alternate heard in B. Choose Replace this cue to apply.");
        });
    })) return Result::fail("Could not start reopening the compared replacement.");
    return Result::ok();
}

Result Studio::compareSavedGeneratedTakes(const lyria::Take& first, const lyria::Take& second)
{
    if (first.audio == second.audio) return Result::fail("Choose two different saved takes.");
    return prepareTakeComparison([first, second](const Session& storage, auto& choices, auto&, auto&) {
        if (auto r = lyria::captureComparedTake(storage, first, choices[0]); r.failed()) return r;
        return lyria::captureComparedTake(storage, second, choices[1]);
    });
}

Result Studio::compareGeneratedAlternateToParent(const lyria::Take& alternate)
{
    return prepareTakeComparison([alternate](const Session& storage, auto& choices, auto&, auto& windows) {
        std::array<Range<int64>, 2> parentAndAlternate;
        if (auto r = lyria::captureAlternateParentComparison(storage, alternate, choices, parentAndAlternate); r.failed())
            return r;
        for (size_t i = 0; i < choices.size(); ++i)
        {
            windows[i] = parentAndAlternate[i];
            const auto duration = double(parentAndAlternate[i].getLength()) / choices[i].source.sampleRate;
            choices[i].label = String(i == 0 ? "Parent " : "Alternate ") + reference::timeText(duration) +
                               " / " + choices[i].label;
        }
        return Result::ok();
    });
}

Result Studio::openSavedGeneratedTakeComparison(const File& file)
{
    const auto folder = session.folder;
    if (partFitAuditionArchive::isReceiptPath(file.getRelativePathFrom(folder).replaceCharacter('\\', '/')))
    {
        if (recording || exporting || startupAudioPreparing)
            return Result::fail("Finish the current recording, export or audio preparation before opening this audition.");
        const auto project = projectOpenRevision, ticket = ++savedTakeCompareRevision;
        const auto safe = SafePointer<Studio>(this);
        if (!Thread::launch([safe, folder, file, project, ticket] {
            auto entry = std::make_shared<partFitAuditionArchive::Entry>();
            auto result = Result::ok();
            try { result = partFitAuditionArchive::reopen(folder, file, *entry); }
            catch (const std::exception&) { result = Result::fail("Could not read the saved fit audition."); }
            MessageManager::callAsync([safe, project, ticket, entry, result] {
                if (!safe || safe->projectOpenRevision != project || safe->savedTakeCompareRevision != ticket ||
                    !safe->generator || !safe->generator->isShowing()) return;
                if (result.failed() || !entry->sides[0].matchesDisk() || !entry->sides[1].matchesDisk())
                {
                    safe->generator->showPlacementResult(result.failed() ? result.getErrorMessage()
                        : "A saved fit audition side changed before playback.");
                    return;
                }
                ReferenceWindow::TakeReview options;
                options.labels = {entry->sides[0].label, entry->sides[1].label};
                options.savedRange = entry->seconds;
                options.readySummary = "Saved fit audition on " + entry->destination + ".";
                options.reviewSides = std::array{!entry->sides[0].recipe.isVoid(), !entry->sides[1].recipe.isVoid()};
                ReferenceWindow::ReviewDraft resume = [safe, project, entry](int side, std::function<bool()> current,
                                                                            std::function<void(String)> done) {
                    if (!safe || safe->projectOpenRevision != project || !isPositiveAndBelow(side, int(entry->sides.size())))
                        return Result::fail("The audition's project is no longer open.");
                    if (safe->recording || safe->exporting || safe->startupAudioPreparing || safe->audibleConductor || safe->writeDirty)
                        return Result::fail("Finish the active recording, export or edit before reopening the saved fit.");
                    const auto saved = entry->sides[size_t(side)];
                    if (saved.recipe.isVoid()) return Result::fail("This side has no saved fit.");
                    const auto serial = safe->editSerial;
                    if (!Thread::launch([safe, project, serial, saved, evenNow = std::move(current), done = std::move(done),
                                         snapshot = safe->session]() mutable {
                        lyria::RestoredPartFitRecipe restored;
                        String retargetReason;
                        std::shared_ptr<const lyria::PlacedInstrumentFit> placement;
                        std::shared_ptr<const lyria::ComparedTake> alternate;
                        auto result = Result::ok();
                        try
                        {
                            result = lyria::restorePartFitRecipe(snapshot, saved.recipe, restored);
                            if (result.wasOk()) retargetReason = restored.timingIssue;
                            if (result.wasOk() && restored.exactTarget && saved.placed)
                            {
                                const auto& target = *saved.placed;
                                auto fitted = std::make_shared<lyria::PlacedInstrumentFit>();
                                auto original = lyria::reopenPlacedInstrumentFit(snapshot, target.trackId, target.clipId, *fitted);
                                if (original.failed() || restored.destinationTrack != target.trackId ||
                                    fitted->portableFitSHA256 != target.fingerprint)
                                    retargetReason = "The placed clip changed or is unavailable since this audition.";
                                else if (restored.source.take.audio != fitted->source.audio)
                                {
                                    auto proof = std::make_shared<lyria::ComparedTake>();
                                    original = lyria::capturePlacedInstrumentAlternate(snapshot, *fitted, restored.source.take, *proof);
                                    if (original.wasOk()) alternate = std::move(proof);
                                    else retargetReason = original.getErrorMessage();
                                }
                                if (retargetReason.isEmpty()) placement = std::move(fitted);
                            }
                        }
                        catch (const std::exception&) { result = Result::fail("Could not restore the saved fit settings."); }
                        MessageManager::callAsync([safe, project, serial, evenNow, done, result, restored = std::move(restored),
                                                   retargetReason, placement = std::move(placement), alternate = std::move(alternate)]() mutable {
                            if (!safe || !evenNow() || safe->projectOpenRevision != project) return;
                            if (result.failed()) { done(result.getErrorMessage()); return; }
                            if (safe->editSerial != serial || safe->recording || safe->exporting || safe->startupAudioPreparing ||
                                safe->audibleConductor || safe->writeDirty || !restored.identity.filesMatch() ||
                                (alternate && !alternate->filesMatch()))
                            {
                                done("The project or take changed while opening the fit. Review the saved side again.");
                                return;
                            }
                            if (placement)
                            {
                                int track = -1, clip = -1;
                                if (auto checked = lyria::validatePlacedInstrumentFit(safe->session, *placement, track, clip); checked.failed())
                                {
                                    done(checked.getErrorMessage());
                                    return;
                                }
                            }
                            safe->openGenerator();
                            if (retargetReason.isNotEmpty() || !restored.exactTarget)
                            {
                                auto choice = safe->generator->retargetSavedAuditionFit(std::move(restored.source),
                                                                                       std::move(restored.identity), retargetReason);
                                done(choice.wasOk() ? String("Choose a new range in Generate.") : choice.getErrorMessage());
                                return;
                            }
                            const lyria::ReviewedInstrumentPart fit{std::move(restored.source.take), *restored.exactTarget,
                                                                    std::move(restored.source.excerpt)};
                            done(safe->generator->reviewSavedAuditionFit(fit, restored.destinationTrack, placement, alternate).getErrorMessage());
                        });
                    })) return Result::fail("Could not start restoring the saved fit.");
                    return Result::ok();
                };
                safe->openReference(entry->sides[0].file, entry->sides[1].file, entry, true, std::move(resume),
                                    ReferenceWindow::CueReview::savedFitAudition, std::move(options));
            });
        })) return Result::fail("Could not start opening the saved fit audition.");
        return Result::ok();
    }
    return prepareTakeComparison([file](const Session& storage, auto& choices, auto& savedRange, auto& windows) {
        Range<double> range;
        if (auto r = lyria::reopenTakeComparison(storage, file, choices, range, windows); r.failed()) return r;
        for (size_t i = 0; i < choices.size(); ++i)
            if (const auto& window = windows[i])
                choices[i].label = reference::timeText(double(window->getLength()) / choices[i].source.sampleRate) +
                                   " / " + choices[i].label;
        savedRange = range;
        return Result::ok();
    });
}

Result Studio::prepareTakeComparison(TakePairReader read)
{
    if (recording || exporting || startupAudioPreparing)
        return Result::fail("Finish the current recording, export or audio preparation before comparing takes.");
    const auto project = projectOpenRevision;
    const auto ticket = ++savedTakeCompareRevision;
    Session storage;
    storage.folder = session.folder;
    const auto safe = SafePointer<Studio>(this);
    if (!Thread::launch([safe, project, ticket, storage = std::move(storage), read = std::move(read)] {
        auto choices = std::make_shared<std::array<lyria::ComparedTake, 2>>();
        std::optional<Range<double>> savedRange;
        reference::FrameWindows windows;
        auto result = Result::ok();
        try
        {
            result = read(storage, *choices, savedRange, windows);
        }
        catch (const std::exception&) { result = Result::fail("Could not read the compared takes."); }
        MessageManager::callAsync([safe, project, ticket, choices, result, savedRange, windows] {
            if (!safe || safe->projectOpenRevision != project || safe->savedTakeCompareRevision != ticket ||
                !safe->generator || !safe->generator->isShowing()) return;
            if (result.failed() || safe->recording || safe->exporting || safe->startupAudioPreparing ||
                !(*choices)[0].filesMatch() || !(*choices)[1].filesMatch())
            {
                safe->generator->showPlacementResult(result.failed() ? result.getErrorMessage()
                    : "The takes or project changed. Open Take actions and compare again.");
                return;
            }
            ReferenceWindow::ReviewTake handoff = [safe, project, choices, windows](int side, Range<double> seconds,
                                                    std::function<bool()> current, std::function<void(String)> failed) {
                if (!safe || safe->projectOpenRevision != project || !isPositiveAndBelow(side, int(choices->size())))
                    return Result::fail("This comparison is no longer available.");
                if (!(*choices)[0].filesMatch() || !(*choices)[1].filesMatch())
                    return Result::fail("The compared take files changed. Compare the takes again.");
                return safe->reviewComparedTake((*choices)[size_t(side)], seconds, std::move(current), std::move(failed),
                                                windows[size_t(side)]);
            };
            auto save = [safe, project, choices, windows](Range<double> seconds, std::function<void(String)> done) {
                if (!safe || safe->projectOpenRevision != project)
                    return Result::fail("This comparison is no longer in the current project.");
                Session folderOnly;
                folderOnly.folder = safe->session.folder;
                if (!Thread::launch([safe, project, choices, windows, seconds, done = std::move(done),
                                     folderOnly = std::move(folderOnly)] {
                    String issue;
                    try
                    {
                        lyria::TakeComparisonBookmark bookmark;
                        if (auto r = lyria::saveTakeComparison(folderOnly, *choices, seconds, windows, bookmark); r.failed())
                            issue = r.getErrorMessage();
                    }
                    catch (const std::exception&) { issue = "Could not save the take comparison."; }
                    MessageManager::callAsync([safe, project, done, issue] {
                        if (safe && safe->projectOpenRevision == project) done(issue);
                    });
                })) return Result::fail("Could not start saving the take comparison.");
                return Result::ok();
            };
            ReferenceWindow::TakeReview options;
            options.open = std::move(handoff);
            const auto placement = [safe, project, choices, windows](ComparedTakeDestination destination, String trackId = {},
                                                                     bool inMix = false)
                -> ReferenceWindow::PlaceTake {
                return [safe, project, choices, windows, destination, trackId = std::move(trackId), inMix](int side, Range<double> seconds,
                    std::function<bool()> current, std::function<void(Result)> done) {
                    if (!isPositiveAndBelow(side, int(choices->size())))
                        return Result::fail("This comparison is no longer available.");
                    const auto check = [safe, project, choices] {
                        if (!safe || safe->projectOpenRevision != project)
                            return Result::fail("This comparison is no longer available.");
                        if (!(*choices)[0].filesMatch() || !(*choices)[1].filesMatch())
                            return Result::fail("The compared take files changed. Compare the takes again.");
                        return Result::ok();
                    };
                    if (auto checked = check(); checked.failed()) return checked;
                    return safe->placeComparedTake((*choices)[size_t(side)], seconds, std::move(current), std::move(done),
                                                    windows[size_t(side)], destination, trackId, inMix ? std::function<Result()>(check) : nullptr);
                };
            };
            options.place = placement(ComparedTakeDestination::newTrack);
            options.attach = placement(ComparedTakeDestination::clipTake);
            options.labels = {(*choices)[0].label, (*choices)[1].label};
            options.saveComparison = std::move(save);
            options.savedRange = savedRange;
            options.windows = windows;
            safe->openReference((*choices)[0].audio, (*choices)[1].audio, choices, false, {},
                                ReferenceWindow::CueReview::savedDrafts, std::move(options));
            safe->referenceWindow->setTakeTrackChoices([safe, project, placement](bool inMix) {
                std::vector<ReferenceWindow::TakeTrack> tracks;
                if (!safe || safe->projectOpenRevision != project) return tracks;
                if (inMix) tracks.push_back({"New audio track", placement(ComparedTakeDestination::newTrack, {}, true)});
                for (size_t i = 0; i < safe->session.tracks.size(); ++i)
                {
                    const auto& track = safe->session.tracks[i];
                    if (track.type != "audio" || track.freeze) continue;
                    tracks.push_back({String(int(i) + 1) + juce::String::fromUTF8(u8" · ") + track.name,
                                      placement(ComparedTakeDestination::existingTrack, track.id, inMix)});
                }
                return tracks;
            });
        });
    })) return Result::fail("Could not start the take comparison.");
    generator->showPlacementResult(juce::String::fromUTF8(u8"Preparing the saved takes for level-matched comparison…"));
    return Result::ok();
}

Result Studio::reviewComparedTake(const lyria::ComparedTake& choice, Range<double> seconds,
                                 std::function<bool()> current, std::function<void(String)> complete,
                                 std::optional<Range<int64>> window, GenerateWindow::ExcerptOrigin origin)
{
    if (recording || exporting || startupAudioPreparing || audibleConductor || writeDirty)
        return Result::fail("Finish the current recording, export or edit before reviewing the take.");
    const auto safe = SafePointer<Studio>(this);
    const auto project = projectOpenRevision, serial = editSerial;
    const auto destination = std::make_pair(arrangement.selectedTrack(), arrangement.selectedClipIndex());
    const auto loop = timeline::bounds(session, true);
    Session storage;
    storage.folder = session.folder;
    if (!Thread::launch([safe, project, serial, destination, loop, storage = std::move(storage), choice, seconds, window,
                         current = std::move(current), complete = std::move(complete), origin] {
        lyria::Take take;
        lyria::TakeExcerpt excerpt;
        auto result = Result::ok();
        try
        {
            result = window ? lyria::reopenComparedTakeWindow(storage, choice, *window, seconds, take, excerpt)
                            : lyria::reopenComparedTake(storage, choice, seconds, take, excerpt);
        }
        catch (const std::exception&) { result = Result::fail("Could not reopen the compared take."); }
        MessageManager::callAsync([safe, project, serial, destination, loop, choice, current, complete, result, origin,
                                   take = std::move(take), excerpt]() mutable {
            if (!safe || !current()) return;
            if (result.failed())
            {
                complete(origin == GenerateWindow::ExcerptOrigin::qualityReport
                             ? "The measured take or its receipt changed. Analyze the original take again."
                             : result.getErrorMessage());
                return;
            }
            if (safe->projectOpenRevision != project || safe->editSerial != serial || safe->recording ||
                safe->exporting || safe->startupAudioPreparing || safe->audibleConductor || safe->writeDirty ||
                std::make_pair(safe->arrangement.selectedTrack(), safe->arrangement.selectedClipIndex()) != destination ||
                timeline::bounds(safe->session, true) != loop)
            {
                complete("The destination changed. Review the excerpt again at the current destination.");
                return;
            }
            if (!choice.filesMatch()) { complete("The saved take changed. Reopen it from the take library."); return; }
            safe->openGenerator();
            if (auto opened = safe->generator->reviewComparedTake(take, excerpt, &choice, origin); opened.failed())
            {
                complete(opened.getErrorMessage());
                return;
            }
            if (origin == GenerateWindow::ExcerptOrigin::qualityReport)
                complete({});
            else if (safe->referenceWindow)
                safe->referenceWindow->closeButtonPressed();
        });
    })) return Result::fail("Could not start the take review.");
    return Result::ok();
}

Result Studio::placeComparedTake(const lyria::ComparedTake& choice, Range<double> seconds,
                                std::function<bool()> current, std::function<void(Result)> done,
                                std::optional<Range<int64>> window, ComparedTakeDestination destination, const String& trackId,
                                std::function<Result()> previewInputs)
{
    const auto origin = engine.playhead();
    const bool canRoll = destination == ComparedTakeDestination::existingTrack || bool(previewInputs);
    if (recording || exporting || startupAudioPreparing || audibleConductor || writeDirty || (!canRoll && origin.playing))
        return Result::fail("Pause the arrangement and finish the current edit before placing the excerpt.");
    const auto safe = SafePointer<Studio>(this);
    const auto project = projectOpenRevision, serial = editSerial;
    const auto selectedDestination = [safe]() -> std::optional<std::pair<String, String>> {
        const int channel = safe->arrangement.selectedTrack(), region = safe->arrangement.selectedClipIndex();
        if (!isPositiveAndBelow(channel, int(safe->session.tracks.size()))) return {};
        const auto& track = safe->session.tracks[size_t(channel)];
        if (track.type != "audio" || !isPositiveAndBelow(region, int(track.clips.size()))) return {};
        return std::make_pair(track.id, track.clips[size_t(region)].id);
    };
    const auto target = destination == ComparedTakeDestination::clipTake ? selectedDestination() : std::nullopt;
    if (destination == ComparedTakeDestination::clipTake && !target)
        return Result::fail("Select an audio clip in the arrangement to add this excerpt as a take.");
    const auto existingTrack = destination == ComparedTakeDestination::existingTrack ? trackId : String{};
    if (destination == ComparedTakeDestination::existingTrack && existingTrack.isEmpty())
        return Result::fail("Choose an available audio track for this excerpt.");
    Session storage;
    storage.folder = session.folder;
    if (!Thread::launch([safe, project, serial, origin, canRoll, selectedDestination, target, existingTrack,
                         storage = std::move(storage), choice, seconds, window,
                         current = std::move(current), done = std::move(done), previewInputs = std::move(previewInputs)] {
        lyria::Take take;
        lyria::TakeExcerpt excerpt;
        auto result = Result::ok();
        try
        {
            result = window ? lyria::reopenComparedTakeWindow(storage, choice, *window, seconds, take, excerpt)
                            : lyria::reopenComparedTake(storage, choice, seconds, take, excerpt);
        }
        catch (const std::exception&) { result = Result::fail("Could not reopen the compared take."); }
        MessageManager::callAsync([safe, project, serial, origin, canRoll, selectedDestination, target, existingTrack, choice, current, done, result,
                                   take = std::move(take), excerpt, previewInputs]() mutable {
            if (!safe || !current()) return;
            if (result.failed()) { done(result); return; }
            const auto cursor = safe->engine.playhead();
            if (safe->projectOpenRevision != project || safe->editSerial != serial || safe->recording ||
                safe->exporting || safe->startupAudioPreparing || safe->audibleConductor || safe->writeDirty ||
                cursor.relocation != origin.relocation ||
                (!canRoll && (cursor.playing || std::abs(cursor.beat - origin.beat) > 1.e-9)))
            {
                done(Result::fail("The arrangement or playhead changed. Choose Place again at the current position."));
                return;
            }
            if (target && selectedDestination() != target)
            {
                done(Result::fail("The selected clip changed. Choose Add again with the intended clip selected."));
                return;
            }
            if (!choice.filesMatch()) { done(Result::fail("The compared files changed. Compare the takes again.")); return; }
            if (previewInputs)
            {
                if (auto bound = previewInputs(); bound.failed()) { done(bound); return; }
                auto started = safe->compareTimelineExcerpt(take, excerpt, origin.beat, existingTrack, current,
                    [done](String issue) { done(issue.isEmpty() ? Result::ok() : Result::fail(issue)); }, std::move(previewInputs));
                if (started.failed()) done(started);
                return;
            }
            auto next = safe->session;
            int track = -1;
            lyria::ExcerptLane lane;
            const auto placed = target ? lyria::attachExcerptAsTake(next, take, excerpt, target->first, target->second,
                                                origin.beat, lane, lyria::ExcerptLaneAnchor::playhead)
                                       : lyria::placeExcerptAtPlayhead(next, take, excerpt, origin.beat, track, existingTrack);
            if (placed.failed())
            {
                done(placed);
                return;
            }
            auto installed = [safe, track, lane, existingTrack, done](Result committed) {
                if (!safe) return;
                if (committed.wasOk())
                {
                    safe->arrangement.refresh();
                    if (lane.clip >= 0)
                    {
                        safe->arrangement.editTakes(lane.track, lane.clip, lane.laneId);
                        safe->notify(lane.added ? "Excerpt added. Select its range to hear it in the comp."
                                               : "Opened the existing excerpt lane.");
                    }
                    else if (existingTrack.isNotEmpty())
                    {
                        const auto& channel = safe->session.tracks[size_t(track)];
                        safe->revealGeneratedClip(track, int(channel.clips.size()) - 1);
                        safe->notify("Placed the Reference excerpt on " + channel.name + ".");
                    }
                    else
                    {
                        safe->arrangement.selectTrack(track);
                        safe->select(track);
                        safe->notify("Placed the Reference excerpt at the arrangement playhead.");
                    }
                }
                done(committed);
            };
            if (target && !lane.added) installed(Result::ok());
            else safe->commitClipBatch(std::move(next), false, std::move(installed), false, {}, existingTrack.isNotEmpty());
        });
    })) return Result::fail("Could not start placing the Reference excerpt.");
    return Result::ok();
}

Result Studio::compareSavedCueDrafts(const File& first, const File& second, const String& sectionId,
                                    std::function<bool()> visible,
                                    std::function<void(String)> done)
{
    if (recording || exporting || audibleConductor || startupAudioPreparing || writeDirty)
        return Result::fail("Finish the current recording, export or edit before comparing cue drafts.");
    auto snapshot = session;
    engine.capturePluginState(snapshot);
    const auto owner = projectOpenRevision, serial = editSerial;
    const auto songStart = session.songStart, songEnd = session.songEnd;
    auto safe = SafePointer<Studio>(this);
    auto alive = [safe, owner, visible = std::move(visible)] {
        return safe && safe->projectOpenRevision == owner && (!visible || visible());
    };
    auto changed = [safe, serial, songStart, songEnd] {
        return safe->editSerial != serial || safe->recording || safe->exporting || safe->audibleConductor ||
               safe->startupAudioPreparing || safe->writeDirty ||
               safe->session.songStart != songStart || safe->session.songEnd != songEnd;
    };
    auto finish = [safe, done = std::move(done)](const String& message) {
        safe->notify(message);
        if (done) done(message);
    };
    if (!Thread::launch([safe, owner, first, second, sectionId, snapshot = std::move(snapshot), alive, changed, finish]() mutable {
        CueMixAudition pair;
        std::array<std::vector<lyria::CueWarpFit>, 2> fits;
        auto result = Result::ok();
        try { result = prepareSavedCueDraftAudition(snapshot, first, second, sectionId, pair, &fits); }
        catch (const std::exception&) { result = Result::fail("Could not read the two saved cue drafts."); }
        MessageManager::callAsync([safe, owner, first, second, sectionId, alive, changed, finish,
                                   pair = std::move(pair), snapshot = std::move(snapshot), fits = std::move(fits), result]() mutable {
            if (!alive()) return;
            if (changed()) { finish("The arrangement changed. Compare again to use the current mix."); return; }
            if (result.failed()) { finish(result.getErrorMessage()); return; }
            const auto message = "A is " + pair.currentLabel + ". B is " + pair.draftLabel + ". Apply the side you want to keep.";
            auto placements = std::make_shared<const std::array<AuditionedCueFit, 2>>(std::array{
                AuditionedCueFit::capture(snapshot, pair.current, std::move(fits[0])),
                AuditionedCueFit::capture(snapshot, pair.draft, std::move(fits[1]))});
            const auto compared = std::make_shared<const Session>(std::move(snapshot));
            const auto validMix = [safe, owner, compared, changed] {
                if (!safe || safe->projectOpenRevision != owner || changed()) return false;
                auto mix = safe->session;
                safe->engine.capturePluginState(mix);
                return sameCueMixRouting(*compared, mix);
            };
            const auto review = [safe, owner, drafts = std::array<File, 2>{first, second},
                                 digests = pair.draftRecordSHA256, sectionId,
                                 replacement = pair.replacementDrafts, validMix](
                                    int side, std::function<bool()> current, std::function<void(String)> failed) {
                if (!safe || safe->projectOpenRevision != owner || !isPositiveAndBelow(side, int(drafts.size())))
                    return Result::fail("The compared cue draft is no longer available in this project.");
                if (replacement && !validMix())
                    return Result::fail("The mix changed. Compare again to review the current replacement drafts.");
                return safe->reviewComparedCueDraft(drafts[size_t(side)], digests[size_t(side)], sectionId,
                                                    std::move(current), std::move(failed));
            };
            auto stamps = pair.records;
            for (const auto& [file, source] : pair.sources)
                stamps.push_back({file, source.bytes, source.modified, source.fileId});
            const auto filesStillMatch = [stamps = std::move(stamps)] {
                return std::all_of(stamps.begin(), stamps.end(), std::mem_fn(&ComparisonFileStamp::matchesDisk));
            };
            const auto labels = std::array{pair.currentLabel, pair.draftLabel};
            safe->notify(pair.scopeName.isEmpty() ? juce::String::fromUTF8(u8"Printing both cue drafts at the project’s levels…")
                : juce::String::fromUTF8(u8"Printing “") + pair.scopeName + juce::String::fromUTF8(u8"” from both cue drafts…"));
            renderCueMixAuditionAsync(safe->engine.makeOfflinePeer(), std::move(pair), alive,
                [safe, alive, finish, message, review, labels, placements, validMix, filesStillMatch](
                    Result printed, std::shared_ptr<CueAuditionFiles> files) {
                    if (!alive()) return;
                    if (printed.failed()) { finish(printed.getErrorMessage()); return; }
                    if (!validMix() || !filesStillMatch())
                    {
                        finish("The mix, draft or source changed. Compare the saved drafts again.");
                        return;
                    }
                    const auto prints = std::array{ComparisonFileStamp::capture(files->current()),
                                                   ComparisonFileStamp::capture(files->draft())};
                    ReferenceWindow::TakeReview options;
                    options.labels = labels;
                    options.readySummary = message;
                    options.place = [safe, placements, validMix, filesStillMatch, prints](
                        int side, Range<double>, std::function<bool()> current, std::function<void(Result)> done) {
                        if (!safe || !isPositiveAndBelow(side, int(placements->size())))
                            return Result::fail("Choose a side of the saved cue comparison.");
                        const auto verify = [safe, current = std::move(current), validMix, filesStillMatch, prints] {
                            if (!safe || !current || !current()) return Result::fail("The comparison is no longer open.");
                            if (safe->engine.playing()) return Result::fail("Pause the arrangement before applying a saved draft.");
                            if (!validMix() || !filesStillMatch() ||
                                !std::all_of(prints.begin(), prints.end(), std::mem_fn(&ComparisonFileStamp::matchesDisk)))
                                return Result::fail("The mix, draft, source or comparison file changed. Compare the saved drafts again.");
                            return Result::ok();
                        };
                        if (auto status = verify(); status.failed()) return status;
                        auto next = safe->session;
                        const auto& edit = (*placements)[size_t(side)];
                        int clip = -1;
                        if (auto status = edit.apply(next, clip); status.failed()) return status;
                        const auto track = edit.track;
                        auto receipts = std::make_shared<CueFitReceipts>();
                        safe->commitClipBatch(std::move(next), true, [safe, receipts, track, clip, done](Result installed) {
                            if (installed.wasOk())
                            {
                                receipts->keep = true;
                                if (safe)
                                {
                                    safe->arrangement.refresh();
                                    safe->revealGeneratedClip(track, clip);
                                    safe->notify("Applied the saved cue draft heard in Reference.");
                                }
                            }
                            if (done) done(installed);
                        }, false, [verify, placements, side, receipts] {
                            if (auto status = verify(); status.failed()) return status;
                            return receipts->publish((*placements)[size_t(side)].placements);
                        });
                        return Result::ok();
                    };
                    safe->openReference(files->current(), files->draft(), files, true, review,
                                        ReferenceWindow::CueReview::savedCuePlacement, std::move(options));
                    finish(message);
                });
        });
    })) return Result::fail("Could not start the cue draft comparison.");
    return Result::ok();
}

Result Studio::reviewComparedCueDraft(const File& file, const String& recordSHA256, const String& sectionId,
                                      std::function<bool()> current, std::function<void(String)> failed)
{
    if (recording || exporting || audibleConductor || startupAudioPreparing || writeDirty)
        return Result::fail("Finish the current recording, export or edit before opening the compared draft.");
    const auto safe = SafePointer<Studio>(this);
    const auto owner = projectOpenRevision, serial = editSerial;
    const auto songStart = session.songStart, songEnd = session.songEnd;
    const auto bytes = file.getSize();
    const auto stamp = file.getLastModificationTime();
    const auto id = file.getFileIdentifier();
    if (!Thread::launch([safe, owner, serial, songStart, songEnd, snapshot = session, file, recordSHA256, sectionId,
                         bytes, stamp, id, current = std::move(current), failed = std::move(failed)] {
        lyria::Take take;
        lyria::CueWarpReview review;
        lyria::CueDraft saved;
        auto result = Result::ok();
        try { result = lyria::reopenComparedCueDraft(snapshot, file, recordSHA256, sectionId, take, review, saved); }
        catch (const std::exception&) { result = Result::fail("Could not reopen the compared cue draft."); }
        MessageManager::callAsync([safe, owner, serial, songStart, songEnd, file, bytes, stamp, id, sectionId,
                                   take = std::move(take), review = std::move(review), name = std::move(saved.name),
                                   current, failed, result]() mutable {
            if (!safe || safe->projectOpenRevision != owner || !current || !current()) return;
            if (safe->editSerial != serial || safe->recording || safe->exporting || safe->audibleConductor ||
                safe->startupAudioPreparing || safe->writeDirty ||
                safe->session.songStart != songStart || safe->session.songEnd != songEnd)
            {
                failed("The arrangement changed. Review the compared draft again.");
                return;
            }
            if (result.failed()) { failed(result.getErrorMessage()); return; }
            if (file.getSize() != bytes || file.getLastModificationTime() != stamp || file.getFileIdentifier() != id ||
                review.audio.getSize() != review.source.bytes ||
                review.audio.getLastModificationTime() != review.source.modified ||
                review.audio.getFileIdentifier() != review.source.fileId)
            {
                failed("The saved draft or its source changed. Compare again.");
                return;
            }
            if (safe->referenceWindow) safe->referenceWindow->closeButtonPressed();
            safe->openGenerator();
            safe->generator->reviewComparedCueDraft(take, std::move(review), name, sectionId);
        });
    })) return Result::fail("Could not start reopening the compared draft.");
    return Result::ok();
}

Result Studio::placeSectionClips(const lyria::Take& take, const lyria::CueWarpReview& review,
                                 const std::vector<int64>& boundaries, std::function<void(String)> done)
{
    const SafePointer<Studio> safe(this);
    const auto owner = projectOpenRevision;
    const auto serial = editSerial;
    const auto revision = ++warpEditRevision;
    const auto songStart = session.songStart, songEnd = session.songEnd;
    const auto stillCurrent = [safe, owner, serial, revision, songStart, songEnd] {
        return safe && safe->projectOpenRevision == owner && safe->editSerial == serial &&
               safe->warpEditRevision == revision && !safe->recording && !safe->exporting &&
               !safe->audibleConductor && !safe->startupAudioPreparing && !safe->writeDirty &&
               safe->session.songStart == songStart && safe->session.songEnd == songEnd;
    };
    const auto show = [safe, owner, done = std::move(done)](String status) {
        if (!safe || safe->projectOpenRevision != owner) return;
        safe->notify(status);
        if (done) done(std::move(status));
    };
    if (!Thread::launch([safe, next = session, take, review, boundaries, stillCurrent, show]() mutable {
        std::vector<lyria::CueWarpFit> fits;
        auto planned = Result::ok();
        try
        {
            planned = lyria::fitSectionClips(next, take, review, boundaries, fits);
            if (planned.wasOk()) planned = lyria::fingerprintCueWarpFits(fits);
        }
        catch (const std::exception&) { planned = Result::fail("Could not prepare the reviewed section clips."); }
        MessageManager::callAsync([safe, next = std::move(next), fits = std::move(fits), planned, stillCurrent, show]() mutable {
            if (!safe) return;
            if (!stillCurrent()) { show("The arrangement changed. Reopen the section review."); return; }
            if (planned.failed()) { show(planned.getErrorMessage()); return; }
            const int track = fits.front().track;
            const auto count = int(fits.size());
            auto published = std::make_shared<CueFitReceipts>();
            safe->commitClipBatch(std::move(next), true, [safe, track, count, published, show](Result result) {
                if (result.failed()) { show(result.getErrorMessage()); return; }
                published->keep = true;
                if (!safe) return;
                safe->arrangement.refresh();
                safe->arrangement.revealClip(track, int(safe->session.tracks[size_t(track)].clips.size()) - count);
                safe->select(track);
                show("Placed " + String(count) + " editable section clips on " + safe->session.tracks[size_t(track)].name + ".");
            }, false, [stillCurrent, fits = std::move(fits), published] {
                if (!stillCurrent()) return Result::fail("The arrangement changed. Reopen the section review.");
                return published->publish(fits);
            });
        });
    })) return Result::fail("Could not start preparing the section clips.");
    notify("Preparing the reviewed section clips...");
    return Result::ok();
}

Result Studio::fitGeneratedCues(const lyria::Take& take, const lyria::CueWarpReview& review,
                                const std::vector<int64>& boundaries, int selectedCue, std::function<void(String)> done)
{
    if (recording || exporting || audibleConductor || startupAudioPreparing || writeDirty)
        return Result::fail("Finish the current recording, export or audio preparation before fitting sections.");
    if (selectedCue < 0 && review.separateClips)
        return placeSectionClips(take, review, boundaries, std::move(done));
    auto proposal = std::make_shared<Session>(session);
    lyria::CueWarpFit fit;
    const auto planned = selectedCue >= 0 ? lyria::fitSectionCue(*proposal, take, review, boundaries, selectedCue, fit)
                                         : lyria::fitSectionCues(*proposal, take, review, boundaries, fit);
    if (planned.failed()) return planned;
    const auto owner = projectOpenRevision;
    const auto revision = ++warpEditRevision;
    const auto serial = editSerial;
    std::optional<Clip> original;
    const auto fittedTrack = fit.record["trackId"].toString(), fittedClip = fit.record["clipId"].toString();
    const auto trackId = review.revision ? review.revision->trackId : fittedTrack;
    const auto clipId = review.revision ? review.revision->clipId : fittedClip;
    if (review.revision)
    {
        const auto address = locateAudio(session, trackId, clipId);
        if (!address) return Result::fail("The original section-fit clip is unavailable.");
        original = session.tracks[size_t(address->track)].clips[size_t(address->clip)];
    }
    const auto originalStamp = original ? beatmap::sourceFingerprint(session, *original) : 0;
    const auto baseline = review.revision ? review.revision->receipt : File{};
    const auto baselineTime = baseline.getLastModificationTime();
    const auto baselineId = baseline.getFileIdentifier();
    const auto baselineSize = baseline.getSize();
    const auto destination = fit.appendToTrack ? session.tracks[size_t(fit.track)].name : String{};
    const bool replaceCue = review.replaceSingleCue;
    const auto placed = replaceCue ? String("Replaced the selected cue on its original track.") :
        selectedCue >= 0 ? juce::String::fromUTF8(u8"Placed “") + fit.record["cueRanges"][0]["name"].toString() + juce::String::fromUTF8(u8"” ") +
        (fit.appendToTrack ? juce::String::fromUTF8(u8"on “") + destination + juce::String::fromUTF8(u8"”.") : String("on a new editable audio track."))
        : String("Fitted the reviewed sections on one editable audio clip.");
    auto safe = SafePointer<Studio>(this);
    auto show = [safe, owner, done = std::move(done)](const String& message) {
        if (!safe || safe->projectOpenRevision != owner) return;
        safe->notify(message);
        if (done) done(message);
    };
    auto current = [safe, owner, revision, serial, proposal, original, originalStamp, trackId, clipId,
                    baseline, baselineTime, baselineId, baselineSize,
                    target = fit.appendToTrack ? fittedTrack : String{}, fitTrack = fit.track] {
        if (!safe || safe->projectOpenRevision != owner || safe->warpEditRevision != revision ||
            safe->editSerial != serial || safe->recording || safe->exporting || safe->audibleConductor ||
            safe->startupAudioPreparing || safe->writeDirty ||
            safe->session.songStart != proposal->songStart || safe->session.songEnd != proposal->songEnd) return false;
        if (target.isNotEmpty())
        {
            if (!isPositiveAndBelow(fitTrack, int(safe->session.tracks.size()))) return false;
            const auto& live = safe->session.tracks[size_t(fitTrack)];
            if (live.id != target || live.type != "audio" || live.freeze) return false;
        }
        if (!original) return true;
        const auto address = locateAudio(safe->session, trackId, clipId);
        if (!address || safe->session.tracks[size_t(address->track)].freeze || !baseline.existsAsFile() ||
            baseline.getLastModificationTime() != baselineTime || baseline.getFileIdentifier() != baselineId ||
            baseline.getSize() != baselineSize) return false;
        const auto& live = safe->session.tracks[size_t(address->track)].clips[size_t(address->clip)];
        return live.gain == original->gain && beatmap::sourceFingerprint(safe->session, live) == originalStamp;
    };
    if (!Thread::launch([safe, proposal, fit = std::move(fit), current, show, fittedTrack, fittedClip, placed, replaceCue]() mutable {
        auto verified = Result::ok();
        try { verified = lyria::fingerprintCueWarpFit(fit); }
        catch (const std::exception&) { verified = Result::fail("Could not read the original take for the section fit."); }
        MessageManager::callAsync([safe, proposal, fit = std::move(fit), current, show, verified, fittedTrack, fittedClip, placed, replaceCue]() mutable {
            if (!safe) return;
            if (!current()) { show("The project changed. Reopen the section review to fit the current timing."); return; }
            if (verified.failed()) { show(verified.getErrorMessage()); return; }
            if (fit.clip >= 0 || fit.appendToTrack)
            {
                struct Publication { Result result = Result::ok(); bool created = false; };
                auto receipt = std::make_shared<Publication>();
                auto canCommit = [current, fit, receipt] {
                    if (!current()) return false;
                    receipt->result = lyria::publishCueWarpFit(fit);
                    receipt->created = receipt->result.wasOk() && !fit.reuseReceipt;
                    return receipt->result.wasOk();
                };
                safe->engine.setElasticClipAsync(*proposal, fittedTrack, fittedClip,
                    [safe, proposal, fit, show, receipt, placed, replaceCue](String issue) mutable {
                        if (issue.isNotEmpty() || !safe)
                        {
                            if (receipt->created) fit.receipt.deleteFile();
                            show(receipt->result.failed() ? receipt->result.getErrorMessage() : issue);
                            return;
                        }
                        if (fit.appendToTrack)
                        {
                            auto& prepared = proposal->tracks[size_t(fit.track)].clips.back();
                            safe->session.tracks[size_t(fit.track)].clips.push_back(std::move(prepared));
                            safe->engine.setRanges(safe->session);
                            safe->checkpoint();
                            safe->arrangement.refresh();
                            safe->arrangement.selectTrack(fit.track);
                            safe->select(fit.track);
                            safe->syncTimelineControls();
                            show(placed);
                            return;
                        }
                        auto& prepared = proposal->tracks[size_t(fit.track)].clips[size_t(fit.clip)];
                        auto& live = safe->session.tracks[size_t(fit.track)].clips[size_t(fit.clip)];
                        live.file = std::move(prepared.file);
                        live.offset = prepared.offset;
                        live.elastic = std::move(prepared.elastic);
                        live.gain.trimDb = prepared.gain.trimDb;
                        if (replaceCue)
                        {
                            live.gain.fadeIn = prepared.gain.fadeIn;
                            live.gain.fadeOut = prepared.gain.fadeOut;
                        }
                        safe->checkpoint();
                        safe->arrangement.refresh();
                        show(replaceCue ? placed : fit.previousSource ? "Applied the alternate to this clip. Reopen its saved review to switch again."
                                                : "Refitted this clip. Reopen its saved review to make another revision.");
                    }, std::move(canCommit));
                return;
            }
            safe->engine.stageElastic(*proposal, [safe, proposal, fit = std::move(fit), current, show, placed](String error) mutable {
                if (!safe) return;
                if (!current()) { show("The project changed. Reopen the section review to fit the current timing."); return; }
                if (error.isNotEmpty()) { show(error); return; }
                if (auto r = lyria::publishCueWarpFit(fit); r.failed()) { show(r.getErrorMessage()); return; }

                auto next = safe->session;
                safe->engine.capturePluginState(next);
                next.tracks.push_back(std::move(proposal->tracks[size_t(fit.track)]));
                safe->closeEditor();
                if (auto issue = safe->engine.setSession(next, true, true); issue.isNotEmpty())
                {
                    fit.receipt.deleteFile();
                    show(issue);
                    return;
                }
                safe->session = std::move(next);
                safe->checkpoint();
                safe->arrangement.refresh();
                safe->arrangement.selectTrack(fit.track);
                safe->select(fit.track);
                safe->syncTimelineControls();
                show(placed);
            });
        });
    })) return Result::fail("Could not start the section-fit worker.");
    notify(selectedCue >= 0 ? juce::String::fromUTF8(u8"Preparing the selected cue…") : juce::String::fromUTF8(u8"Preparing the section warp…"));
    return Result::ok();
}

Result Studio::placeReviewedInstrumentPart(const lyria::Take& take, const lyria::InstrumentPartTarget& reviewed,
                                            const lyria::TakeExcerpt& excerpt, const String& destinationTrack,
                                            std::shared_ptr<const lyria::PlacedInstrumentFit> revision,
                                            std::shared_ptr<const lyria::ComparedTake> candidate)
{
    if (recording || exporting || startupAudioPreparing || audibleConductor || writeDirty)
        return Result::fail("Finish the current recording, export or edit before placing the part.");
    auto next = session;
    int track = -1, clip = -1;
    if (revision)
    {
        if (auto r = lyria::revisePlacedInstrumentFit(next, *revision, take, excerpt, track, clip, candidate.get());
            r.failed()) return r;
    }
    else
    {
        Range<double> span;
        if (auto r = lyria::instrumentPartBounds(session, take.brief, span, &reviewed); r.failed()) return r;
        if (auto r = fitInstrumentPart(next, take, span, excerpt, destinationTrack, track); r.failed()) return r;
        clip = int(next.tracks[size_t(track)].clips.size()) - 1;
        if (auto r = lyria::retainPlacedInstrumentFit(next, take, excerpt, next.tracks[size_t(track)].clips[size_t(clip)]);
            r.failed()) return r;
    }
    const ComparisonFileStamp source{take.audio, excerpt.source.bytes, excerpt.source.modified, excerpt.source.fileId};
    const auto safe = SafePointer<Studio>(this);
    commitClipBatch(std::move(next), true, [safe, track, clip, revision](Result placed) {
        if (!safe) return;
        if (placed.wasOk())
        {
            safe->arrangement.refresh();
            safe->revealGeneratedClip(track, clip);
        }
        const auto message = placed.wasOk() ? String(revision ? "Updated the fitted clip on " : "Fitted the reviewed part on ") +
                                                    safe->session.tracks[size_t(track)].name + "."
                                             : placed.getErrorMessage();
        safe->notify(message);
        if (safe->generator)
        {
            if (revision) safe->generator->finishPlacedInstrumentFit(revision, placed);
            else safe->generator->showPlacementResult(message);
        }
    }, false, [safe, source, revision, candidate] {
        if (!safe || safe->audibleConductor || safe->startupAudioPreparing || safe->writeDirty)
            return Result::fail("The arrangement started another edit. Review the part again when it finishes.");
        if (!source.matchesDisk() || (candidate && !candidate->filesMatch()))
            return Result::fail("The saved take or its audio changed. Review the part again.");
        int track = -1, clip = -1;
        return revision ? lyria::validatePlacedInstrumentFit(safe->session, *revision, track, clip) : Result::ok();
    });
    return Result::ok();
}

Result Studio::compareSavedPartFits(const File& a, const File& b, const String& destination,
                                    std::function<bool()> current, std::function<void(String)> done)
{
    if (a == b) return Result::fail("Choose a different saved fit for each side.");
    if (recording || exporting || audibleConductor || startupAudioPreparing || writeDirty)
        return Result::fail("Finish the active audio or automation edit before comparing saved fits.");
    auto saved = std::make_shared<SavedPartPair>();
    saved->files = {ComparisonFileStamp::capture(a), ComparisonFileStamp::capture(b)};
    const auto safe = SafePointer<Studio>(this);
    const auto owner = projectOpenRevision, serial = editSerial;
    if (!Thread::launch([safe, snapshot = session, owner, serial, saved, destination, current, done] {
        std::array<lyria::ReviewedInstrumentPart, 2> parts;
        auto result = Result::ok();
        try
        {
            for (size_t i = 0; i < parts.size(); ++i)
            {
                lyria::PartFitDraft draft;
                String recordedTrack;
                const auto& file = saved->files[i].file;
                result = lyria::readPartFitDraft(snapshot.folder, file, draft);
                if (result.failed()) break;
                result = lyria::openPartFitDraft(snapshot, file, parts[i], recordedTrack);
                if (result.failed()) break;
                saved->names[i] = draft.name;
            }
        }
        catch (const std::exception&) { result = Result::fail("Could not reopen the saved part fits."); }
        MessageManager::callAsync([safe, owner, serial, saved, destination, current, done, parts = std::move(parts), result]() mutable {
            if (!safe || safe->projectOpenRevision != owner || (current && !current())) return;
            if (result.failed()) { done(result.getErrorMessage()); return; }
            if (safe->editSerial != serial ||
                !std::all_of(saved->files.begin(), saved->files.end(), std::mem_fn(&ComparisonFileStamp::matchesDisk)))
            {
                done("A saved fit or the arrangement changed while opening. Choose Compare again.");
                return;
            }
            const auto& second = parts[1];
            auto started = safe->compareReviewedInstrumentPart(second.take, second.target, second.excerpt, current, done,
                                                              std::move(parts[0]), destination, {}, {}, saved);
            if (started.failed()) done(started.getErrorMessage());
        });
    })) return Result::fail("Could not start opening the saved fits.");
    return Result::ok();
}

Result Studio::compareReviewedInstrumentPart(const lyria::Take& take, const lyria::InstrumentPartTarget& reviewed,
                                              const lyria::TakeExcerpt& excerpt, std::function<bool()> visible,
                                              std::function<void(String)> complete,
                                              std::optional<lyria::ReviewedInstrumentPart> first,
                                              const String& destinationTrack,
                                              std::shared_ptr<const lyria::PlacedInstrumentFit> revision,
                                              std::shared_ptr<const lyria::ComparedTake> candidate,
                                              std::shared_ptr<const SavedPartPair> saved, bool surroundingBars)
{
    if (recording || exporting || audibleConductor || startupAudioPreparing || writeDirty)
        return Result::fail("Finish the current recording, export or edit before comparing the instrument part.");
    auto snapshot = session;
    engine.capturePluginState(snapshot);
    const auto safe = SafePointer<Studio>(this);
    const auto owner = projectOpenRevision, serial = editSerial;
    const auto folder = session.folder;
    auto alive = [safe, owner, folder, visible = std::move(visible)] {
        return safe && safe->projectOpenRevision == owner && safe->session.folder == folder && (!visible || visible());
    };
    notify("Preparing the reviewed instrument part in the mix...");
    if (!Thread::launch([safe, snapshot = std::move(snapshot), take, reviewed, excerpt, destinationTrack, revision,
                         candidate, serial, alive, complete, saved, surroundingBars,
                         first = std::move(first)]() mutable {
        CueMixAudition pair;
        auto prepared = Result::ok();
        try { prepared = prepareInstrumentPartMixAudition(snapshot, take, reviewed, excerpt, pair,
                                                          first ? &*first : nullptr, destinationTrack, revision.get(), candidate.get(),
                                                          surroundingBars); }
        catch (const std::exception&) { prepared = Result::fail("Could not prepare the original take for comparison."); }
        if (prepared.wasOk() && saved)
        {
            pair.currentLabel = saved->names[0];
            pair.draftLabel = saved->names[1];
            pair.records.insert(pair.records.end(), saved->files.begin(), saved->files.end());
        }
        MessageManager::callAsync([safe, take, reviewed, excerpt, destinationTrack, revision, candidate, serial, alive,
                                   complete, prepared, pair = std::move(pair),
                                   baseline = std::make_shared<const Session>(std::move(snapshot)),
                                   first = std::move(first)]() mutable {
            if (!alive()) return;
            if (prepared.failed()) { complete(prepared.getErrorMessage()); return; }
            const bool alternates = first.has_value();
            const auto trackId = revision ? revision->trackId : destinationTrack;
            const bool existing = trackId.isNotEmpty();
            const auto destination = std::find_if(pair.draft.tracks.begin(), pair.draft.tracks.end(), [&](const auto& t) {
                return t.id == trackId;
            });
            if (existing && destination == pair.draft.tracks.end()) { complete("The target track is unavailable."); return; }
            const auto track = existing ? int(destination - pair.draft.tracks.begin()) : int(pair.draft.tracks.size()) - 1;
            const auto fixedClip = revision ? locateAudio(pair.draft, trackId, revision->clipId) : std::optional<ClipAddress>{};
            if (revision && !fixedClip) { complete("The fitted clip is unavailable."); return; }
            const std::array<std::shared_ptr<const Track>, 2> added{
                alternates ? std::make_shared<const Track>(pair.current.tracks[size_t(track)]) : nullptr,
                std::make_shared<const Track>(pair.draft.tracks[size_t(track)])};
            const auto fits = std::make_shared<const std::array<lyria::ReviewedInstrumentPart, 2>>(
                std::array{first.value_or(lyria::ReviewedInstrumentPart{}), lyria::ReviewedInstrumentPart{take, reviewed, excerpt}});
            const auto bars = jmax(pair.current.bars, pair.draft.bars);
            const std::array labels{pair.currentLabel, pair.draftLabel};
            std::vector<ComparisonFileStamp> sources = pair.records;
            for (const auto& [file, source] : pair.sources)
                sources.push_back({file, source.bytes, source.modified, source.fileId});
            auto validateMix = [safe, alive, serial, take, reviewed, destinationTrack, revision, candidate, baseline,
                                sources = std::move(sources), first = std::move(first)]() -> Result {
                if (!alive() || safe->editSerial != serial || safe->recording || safe->exporting ||
                    safe->audibleConductor || safe->startupAudioPreparing || safe->writeDirty)
                    return Result::fail("The source range or arrangement changed. Compare the part again.");
                if (!std::all_of(sources.begin(), sources.end(), std::mem_fn(&ComparisonFileStamp::matchesDisk)))
                    return Result::fail("A source used in the comparison changed. Compare the part again.");
                if (candidate && !candidate->filesMatch())
                    return Result::fail("The saved alternate changed. Choose it again.");
                Range<double> span;
                if (revision)
                {
                    int track = -1, clip = -1;
                    if (auto r = lyria::validatePlacedInstrumentFit(safe->session, *revision, track, clip); r.failed()) return r;
                    span = revision->destination;
                }
                else
                {
                    if (auto r = lyria::instrumentPartBounds(safe->session, take.brief, span, &reviewed); r.failed()) return r;
                    if (destinationTrack.isNotEmpty())
                    {
                        int track = -1;
                        if (auto r = checkInstrumentPartTrack(safe->session, span, destinationTrack, track); r.failed()) return r;
                    }
                }
                if (first)
                {
                    Range<double> firstSpan;
                    if (auto r = lyria::instrumentPartBounds(safe->session, first->take.brief, firstSpan, &first->target); r.failed())
                        return r;
                    if (firstSpan != span) return Result::fail("The two part targets changed. Compare their ranges again.");
                }
                auto live = safe->session;
                safe->engine.capturePluginState(live);
                if (!sameCueMixRouting(*baseline, live))
                    return Result::fail("The mix changed. Compare the part again.");
                return Result::ok();
            };
            if (auto r = validateMix(); r.failed()) { complete(r.getErrorMessage()); return; }
            safe->notify(revision ? "Printing the placed and revised clip in the mix..." :
                         alternates ? "Printing both reviewed parts in the mix..." : "Printing the current mix and reviewed part...");
            renderCueMixAuditionAsync(safe->engine.makeOfflinePeer(), std::move(pair), alive,
                [safe, alive, validateMix, complete, added, fits, bars, labels, alternates, existing, track, baseline,
                 revision, fixedClip](Result result, std::shared_ptr<CueAuditionFiles> files) {
                    if (!alive()) return;
                    if (result.failed()) { complete(result.getErrorMessage()); return; }
                    if (auto r = validateMix(); r.failed()) { complete(r.getErrorMessage()); return; }
                    const std::array prints{ComparisonFileStamp::capture(files->current()),
                                            ComparisonFileStamp::capture(files->draft())};
                    ReferenceWindow::ReviewDraft adopt = [safe, validateMix, added, fits, bars, prints, existing, track, revision, fixedClip](
                        int side, std::function<bool()> current, std::function<void(String)> done) {
                        auto verify = [safe, current, validateMix, prints]() -> Result {
                            if (!safe || !current()) return Result::fail("The comparison was closed.");
                            if (safe->engine.playing()) return Result::fail("Pause the arrangement before placing the part.");
                            if (!std::all_of(prints.begin(), prints.end(), std::mem_fn(&ComparisonFileStamp::matchesDisk)))
                                return Result::fail("A comparison print changed. Compare the part again.");
                            return validateMix();
                        };
                        if (!isPositiveAndBelow(side, int(added.size())) || !added[size_t(side)])
                            return Result::fail("Choose a side that contains a reviewed instrument part.");
                        if (auto r = verify(); r.failed()) return r;
                        auto next = safe->session;
                        const auto& rendered = *added[size_t(side)];
                        int clip = -1;
                        if (existing)
                        {
                            if (!isPositiveAndBelow(track, int(next.tracks.size())) || next.tracks[size_t(track)].id != rendered.id)
                                return Result::fail("The destination track changed. Compare the part again.");
                            auto& clips = next.tracks[size_t(track)].clips;
                            if (fixedClip)
                            {
                                clip = fixedClip->clip;
                                if (!isPositiveAndBelow(clip, int(clips.size())) || clips[size_t(clip)].id != revision->clipId)
                                    return Result::fail("The fitted clip changed. Review it again.");
                                auto& live = clips[size_t(clip)];
                                const auto& heard = rendered.clips[size_t(clip)];
                                live.file = heard.file;
                                live.offset = heard.offset;
                                live.elastic = heard.elastic;
                                live.gain = heard.gain;
                                live.partFit = heard.partFit;
                            }
                            else clips.push_back(rendered.clips.back());
                        }
                        else next.tracks.push_back(rendered);
                        if (!revision)
                        {
                            clip = int(next.tracks[size_t(track)].clips.size()) - 1;
                            const auto& fit = (*fits)[size_t(side)];
                            if (auto r = lyria::retainPlacedInstrumentFit(next, fit.take, fit.excerpt,
                                                next.tracks[size_t(track)].clips[size_t(clip)]); r.failed()) return r;
                        }
                        next.bars = jmax(next.bars, bars);
                        safe->commitClipBatch(std::move(next), true, [safe, track, clip, side, done, revision](Result placed) {
                            if (!safe) return;
                            if (placed.wasOk())
                            {
                                safe->arrangement.refresh();
                                safe->revealGeneratedClip(track, clip);
                                safe->notify(String(revision ? "Updated the fitted clip from B." :
                                                    side == 0 ? "Placed the part heard in A." : "Placed the part heard in B.") +
                                             " Undo restores the earlier arrangement.");
                                if (revision && safe->generator) safe->generator->finishPlacedInstrumentFit(revision, placed);
                            }
                            done(placed.getErrorMessage());
                        }, false, std::move(verify));
                        return Result::ok();
                    };
                    ReferenceWindow::TakeReview options;
                    options.labels = labels;
                    if (existing) options.partDestination = added[1]->name;
                    const auto route = existing ? " on " + options.partDestination : String{};
                    options.readySummary = revision ? "A is the placed fit. B auditions its replacement" + route + "." :
                        (alternates ? "A and B use their own reviewed fit settings" : "A is the current mix. B adds the reviewed part") + route + ".";
                    const auto project = safe->projectOpenRevision;
                    const auto folder = safe->session.folder;
                    options.saveComparison = [safe, project, folder, files, prints, labels, baseline, fits, alternates, revision,
                        destination = added[1]->name, destinationId = existing ? added[1]->id : String{}](
                        Range<double> range, std::function<void(String)> done) -> Result {
                        if (!safe || safe->projectOpenRevision != project || safe->session.folder != folder)
                            return Result::fail("The comparison project is closed.");
                        partFitAuditionArchive::Entry snapshot;
                        snapshot.destination = destination;
                        snapshot.seconds = range;
                        snapshot.sides[0] = {files->current(), labels[0], {}};
                        snapshot.sides[1] = {files->draft(), labels[1], {}};
                        if (!Thread::launch([folder, snapshot = std::move(snapshot), files, prints, baseline, fits, alternates, revision,
                                             destinationId, done = std::move(done)]() mutable {
                            auto result = Result::ok();
                            try
                            {
                                if (!std::all_of(prints.begin(), prints.end(), std::mem_fn(&ComparisonFileStamp::matchesDisk)))
                                    result = Result::fail("A comparison print changed. Compare again before saving.");
                                else
                                {
                                    for (size_t side = 0; side < snapshot.sides.size() && result.wasOk(); ++side)
                                    {
                                        if (side == 0 && !alternates && !revision) continue;
                                        auto& print = snapshot.sides[side];
                                        auto fit = side == 0 && revision ? revision->reviewed : (*fits)[side];
                                        if (revision)
                                        {
                                            print.placed = partFitAuditionArchive::PlacedFit{revision->trackId, revision->clipId,
                                                                                        revision->portableFitSHA256};
                                            if (!fit.excerpt.clipTrimDb) fit.excerpt.clipTrimDb = revision->reviewed.excerpt.clipTrimDb;
                                        }
                                        result = lyria::capturePartFitRecipe(*baseline, fit, destinationId, print.recipe);
                                    }
                                    if (result.wasOk()) result = partFitAuditionArchive::save(folder, std::move(snapshot));
                                }
                            }
                            catch (const std::exception&) { result = Result::fail("Could not save the fit audition."); }
                            MessageManager::callAsync([done, result] { if (done) done(result.getErrorMessage()); });
                        })) return Result::fail("Could not start saving the fit audition.");
                        return Result::ok();
                    };
                    safe->openReference(files->current(), files->draft(), files, true, std::move(adopt),
                                        revision ? ReferenceWindow::CueReview::partRevision :
                                        alternates ? ReferenceWindow::CueReview::partAlternates
                                                   : ReferenceWindow::CueReview::instrumentPart, std::move(options));
                    complete({});
                });
        });
    })) return Result::fail("Could not start the instrument part comparison.");
    return Result::ok();
}

Result Studio::fitGeneratedTake(const lyria::Take& take, Range<double> span, const lyria::TakeExcerpt* excerpt)
{
    if (recording || exporting)
        return Result::fail("Finish the current recording or export first.");
    engine.capturePluginState(session);
    auto proposal = std::make_shared<Session>(session);
    int index = -1;
    const auto fitted = excerpt ? lyria::fitExcerpt(*proposal, take, span, *excerpt, index)
                                : lyria::fitToSection(*proposal, take, span, index);
    if (fitted.failed())
        return fitted;
    const auto owner = sessionFile(session);
    const auto savedEdit = editSerial;
    const auto revision = ++warpEditRevision;
    const bool partial = excerpt != nullptr;
    notify(partial ? juce::String::fromUTF8(u8"Preparing fitted excerpt…") : juce::String::fromUTF8(u8"Preparing fitted take…"));
    engine.stageElastic(*proposal, [safe = SafePointer<Studio>(this), owner, savedEdit, revision, proposal,
                                    index, partial](String error) {
        if (!safe || revision != safe->warpEditRevision)
            return;
        if (error.isNotEmpty() || safe->recording || safe->exporting || sessionFile(safe->session) != owner ||
            safe->editSerial != savedEdit)
        {
            auto status =
                error.isEmpty() ? String("The project changed before the fitted take was ready.") : error;
            safe->notify(status);
            if (safe->generator)
                safe->generator->showPlacementResult(status);
            return;
        }
        safe->closeEditor();
        safe->engine.capturePluginState(safe->session);
        safe->session.tracks.push_back(std::move(proposal->tracks[size_t(index)]));
        safe->session.bars = jmax(safe->session.bars, proposal->bars);
        const auto issue = safe->engine.setSession(safe->session);
        safe->checkpoint();
        safe->arrangement.refresh();
        safe->revealGeneratedClip(index, 0);
        safe->syncTimelineControls();
        const auto success = partial ? "Fitted the excerpt on a new track. The original take is retained."
                                     : "Fitted the complete saved take on a new track.";
        auto status = issue.isEmpty() ? String(success) : issue;
        safe->notify(status);
        if (safe->generator)
            safe->generator->showPlacementResult(status);
    });
    return Result::ok();
}
bool Studio::beginClipPreview()
{
    stopMidiSource();
    stopFileAudition();
    if (warpWindow) warpWindow->stopPreview();
    if (beatMapWindow) beatMapWindow->stopPreview();
    if (pitchMidiWindow) pitchMidiWindow->stopPreview();
    if (recording || exporting)
        return false;
    arrangement.stopTakeAudition();
    if (referenceWindow)
        referenceWindow->stopAudition();
    if (generator)
        generator->stopAudition();
    engine.stop();
    return true;
}
void Studio::openWarpEditor(int track, int clip, const Clip *proposal)
{
    if (recording || exporting || !isPositiveAndBelow(track, int(session.tracks.size())))
        return;
    const auto &t = session.tracks[size_t(track)];
    if(t.freeze){notify("Thaw the track to edit its audio.");return;}
    if (t.type != "audio" || !isPositiveAndBelow(clip, int(t.clips.size())))
        return;
    if (beatMapWindow)
        beatMapWindow->stopPreview();
    warpWindow.reset();
    const auto saved = std::make_shared<const Session>(session);
    const auto safe = SafePointer<Studio>(this);
    std::shared_ptr<Engine> peer = engine.makeOfflinePeer();
    WarpWindow::Render render = [saved, peer](const Clip &c, const File &destination,
                                              std::function<void(String)> done) {
        auto s = std::make_shared<Session>(*saved);
        auto t = makeTrack("audio", "Warp audition", 0);
        t.gain = 1;
        t.clips = {c};
        s->tracks = {std::move(t)};
        s->master = 1;
        s->masterInserts.clear();
        s->masterPostFx.clear();
        s->masterParameterLanes.clear();
        s->renderRate = 48000;
        s->renderBits = 32;
        s->exportTailSeconds = 0;
        s->songStart = c.beat;
        s->songEnd = c.beat + c.length;
        s->bars = jmax(s->bars, ConductorMap(*s).barsForEnd(s->songEnd));
        peer->stageElastic(*s, [peer, s, destination, done = std::move(done)](String issue) mutable {
            if (issue.isNotEmpty())
            {
                done(issue);
                return;
            }
            peer->exportAsync(std::move(*s), destination, 0,
                              [peer, done = std::move(done)](String result) { done(result); });
        });
    };
    warpWindow = std::make_unique<WarpWindow>(session, track, clip, engine.devices(), std::move(render),
                                              WarpWindow::Apply{},
                                              [safe] { return safe && safe->beginClipPreview(); });
    const auto ticket = std::make_shared<std::uint64_t>(0);
    warpWindow->setApplyAsync(
        [safe, saved, track, clip, ticket, stamp = beatmap::sourceFingerprint(*saved, t.clips[size_t(clip)])](
            const Clip &, const Clip &edit, std::function<void(Result)> done) {
            if (!safe)
            {
                done(Result::fail("The project is closed."));
                return;
            }
            *ticket = ++safe->warpEditRevision;
            safe->applyWarpEdit(*saved, track, clip, stamp, edit, std::move(done));
        },
        [safe, ticket] {
            if (safe && *ticket && safe->warpEditRevision == *ticket)
            {
                ++safe->warpEditRevision;
                safe->engine.cancelElasticUpdate();
            }
        });
    warpWindow->setQuantizeAction(
        [safe, owner = sessionFile(session), tid = t.id, cid = t.clips[size_t(clip)].id] {
            MessageManager::callAsync([safe, owner, tid, cid] {
                if (!safe || safe->recording || safe->exporting || sessionFile(safe->session) != owner)
                    return;
                if (auto a = locateAudio(safe->session, tid, cid))
                {
                    if (safe->warpWindow)
                        safe->warpWindow->closeButtonPressed();
                    safe->openBeatMapper(TimingDesk::quantize, a->track, a->clip);
                }
            });
        });
    if (proposal && !warpWindow->setDraftClip(*proposal))
    {
        warpWindow.reset();
        showProblem("The proposed warp cannot be applied to this clip.");
        return;
    }
    warpWindow->setVisible(true);
    warpWindow->toFront(true);
}

void Studio::applyWarpEdit(const Session &opened, int track, int ci, std::uint64_t expected,
                           const Clip &edited, std::function<void(Result)> done)
{
    const auto &original = opened.tracks[size_t(track)].clips[size_t(ci)];
    const auto tid = opened.tracks[size_t(track)].id, cid = original.id;
    auto a = locateAudio(session, tid, cid);
    if (audibleConductor)
    {
        done(Result::fail("The tempo map is changing. Review the warp when the new tempo is ready."));
        return;
    }
    if (recording || exporting || !a || sessionFile(opened) != sessionFile(session) ||
        original.timeLocked != session.tracks[size_t(a->track)].clips[size_t(a->clip)].timeLocked ||
        expected !=
            beatmap::sourceFingerprint(session, session.tracks[size_t(a->track)].clips[size_t(a->clip)]))
    {
        done(Result::fail("The clip or tempo map changed while editing. Reopen its warp editor."));
        return;
    }
    if (edited.id != original.id || !std::isfinite(edited.beat) || edited.beat < 0 ||
        !std::isfinite(edited.length) || edited.length <= 0 ||
        edited.beat + edited.length > ConductorMap(session).barStart(maxProjectBars))
    {
        done(Result::fail("The edited region falls outside the project timeline."));
        return;
    }
    if (auto r = elastic::validate(edited); r.failed())
    {
        done(r);
        return;
    }
    Session candidate = session;
    timingFrom(candidate.tracks[size_t(a->track)].clips[size_t(a->clip)], edited);
    candidate.bars = jmax(candidate.bars, ConductorMap(candidate).barsForEnd(edited.beat + edited.length));
    const bool movedAnchor=(original.gain.fadeIn.pairId.isNotEmpty()||original.gain.fadeOut.pairId.isNotEmpty()) &&
        std::abs((edited.beat-edited.gain.viewStart)-(original.beat-original.gain.viewStart))>1.e-9;
    if(movedAnchor)clipGain::detachPairs(candidate.tracks[size_t(a->track)],a->clip);
    const auto stamps = sourceStamps(session, a->track);
    const auto revision = warpEditRevision;
    const auto safe = SafePointer<Studio>(this);
    const auto owner = sessionFile(session);
    auto guard = [safe, owner, tid, cid, stamps, revision] {
        if (!safe || safe->warpEditRevision != revision || safe->recording || safe->exporting ||
            sessionFile(safe->session) != owner)
            return false;
        auto address = locateAudio(safe->session, tid, cid);
        return address && sourceStamps(safe->session, address->track) == stamps;
    };
    notify(juce::String::fromUTF8(u8"Preparing edited audio…"));
    engine.setElasticClipAsync(
        candidate, tid, cid,
        [safe, tid, cid, edited, movedAnchor, revision, done = std::move(done)](String issue) {
            if (!safe || revision != safe->warpEditRevision)
            {
                done(Result::fail("Warp edit canceled."));
                return;
            }
            auto address = locateAudio(safe->session, tid, cid);
            if (issue.isNotEmpty() || !address)
            {
                safe->notify(issue.isEmpty() ? "Warp edit canceled." : issue);
                done(Result::fail(issue.isEmpty() ? "The clip was removed." : issue));
                return;
            }
            auto &clip = safe->session.tracks[size_t(address->track)].clips[size_t(address->clip)];
            if(movedAnchor)clipGain::detachPairs(safe->session.tracks[size_t(address->track)],address->clip);
            timingFrom(clip, edited);
            safe->session.bars =
                jmax(safe->session.bars, ConductorMap(safe->session).barsForEnd(clip.beat + clip.length));
            safe->engine.setRanges(safe->session);
            safe->checkpoint();
            safe->arrangement.refresh();
            safe->syncTimelineControls();
            safe->notify("Applied audio timing to " + clip.name);
            done(Result::ok());
        },
        std::move(guard));
}

void Studio::stageConductorEdit(const Session &previous)
{
    if (!audibleConductor)
        audibleConductor = previous;
    const auto revision = ++conductorRevision;
    const auto safe = SafePointer<Studio>(this);
    checkpoint();
    undoStack.back().conductorEdit = true;
    arrangement.refresh();
    syncTimelineControls();
    notify(juce::String::fromUTF8(u8"Preparing tempo-mapped audio…"));
    engine.stageElastic(session, [safe, revision](String error) {
        if (!safe || revision != safe->conductorRevision || !safe->audibleConductor)
            return;
        auto original = std::move(*safe->audibleConductor);
        safe->audibleConductor.reset();
        if (error.containsIgnoreCase("cancel"))
            return;
        if (error.isEmpty() && safe->engine.setConductor(safe->session))
        {
            safe->notify("Tempo map applied");
            return;
        }
        conductorFrom(safe->session, original);
        if (!safe->engine.setConductor(safe->session))
            safe->engine.setSession(safe->session);
        safe->checkpoint();
        safe->syncTimelineControls();
        safe->arrangement.refresh();
        safe->showProblem(error.isNotEmpty() ? error : "The tempo edit could not be prepared.");
    });
}
} // namespace studio
