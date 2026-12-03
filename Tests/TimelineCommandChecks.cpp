#include "../Source/Model/AutomationCurve.h"
#include "../Source/Model/ClipBatch.h"
#include "../Source/Model/ClipGain.h"
#include "../Source/Model/Comp.h"
#include "../Source/Model/Elastic.h"
#include "../Source/Model/MidiComp.h"
#include "../Source/Model/MidiFiles.h"
#include "../Source/Model/NoteQuantize.h"
#include "../Source/UI/Studio.h"
#include "../Source/UI/TimelineRuler.h"
#include <array>
#include <filesystem>
#include <limits>
#include <stdexcept>

namespace studio
{
void checkBatchCrossfade()
{
    using namespace juce;
    const auto require = [](bool ok, const char* message) { if (!ok) throw std::runtime_error(message); };
    const auto make = [](const String& name, double start) {
        Clip clip;
        clip.name = name;
        clip.file = "Sources/Audio/Overlap.wav";
        clip.beat = start;
        clip.length = 2.;
        return clip;
    };
    Session session;
    session.bars = 4;
    auto drums = makeTrack("audio", "Drums", 0);
    auto bass = makeTrack("audio", "Bass", 1);
    auto a = make("Drums A", 1.), b = make("Drums B", 2.75), c = make("Drums C", 4.5);
    const auto first = make("Bass A", 1.), second = make("Bass B", 2.875);
    drums.automation = {{0., .65f}, {8., .87f}};
    b.gain.trimDb = -3.f;
    drums.clips = {c, a, b}; // Clip storage order differs from arrangement order.
    bass.clips = {first, second};
    session.tracks = {drums, bass};
    const clipBatch::Selection selection{{drums.id, a.id}, {drums.id, b.id}, {drums.id, c.id},
                                        {bass.id, first.id}, {bass.id, second.id}};
    const auto before = sessionSnapshotDigest(session);
    int joins = 0;
    bool warped = false;
    require(clipBatch::crossfadeAdjacentAudio(session, selection, .1875, FadeLaw::linear, joins, warped).failed() &&
                joins == 0 && sessionSnapshotDigest(session) == before,
            "Short source handles on a later track allowed an earlier crossfade to commit.");
    auto crowded = session;
    crowded.tracks.front().clips.push_back(make("Unselected layer", 0.9));
    const auto crowdedBefore = sessionSnapshotDigest(crowded);
    require(clipBatch::crossfadeAdjacentAudio(crowded, selection, .09375, FadeLaw::linear, joins, warped).failed() &&
                joins == 0 && sessionSnapshotDigest(crowded) == crowdedBefore,
            "The batch crossfaded through a third sounding clip.");
    require(clipBatch::crossfadeAdjacentAudio(session, selection, .09375, FadeLaw::linear, joins, warped).wasOk() &&
                joins == 3 && !warped, "The batch did not crossfade three selected joins.");
    const auto& clips = session.tracks.front().clips;
    require(clips[1].gain.fadeOut.pairId.isNotEmpty() && clips[1].gain.fadeOut.pairId == clips[2].gain.fadeIn.pairId &&
                clips[2].gain.fadeOut.pairId.isNotEmpty() && clips[2].gain.fadeOut.pairId == clips[0].gain.fadeIn.pairId &&
                clips[2].gain.fadeOut.pairId != clips[2].gain.fadeIn.pairId && clips[2].gain.trimDb == -3.f &&
                session.tracks.front().automation == drums.automation,
            "Crossfade order, independent pair identities, clip trim or channel automation changed.");
    const auto fade = clipGain::fadeRange(clips[1], false, ConductorMap(session));
    require(fade.getLength() == .09375 && clips[1].beat == a.beat && clips[2].beat == b.beat,
            "The crossfade moved an overlapped clip or changed the entered duration.");
    const clipBatch::Selection subset{{drums.id, a.id}, {drums.id, b.id}};
    const auto retained = clips[2].gain.fadeOut.pairId;
    require(clipBatch::crossfadeAdjacentAudio(session, subset, .0625, FadeLaw::smooth, joins, warped).wasOk() &&
                joins == 1 && session.tracks.front().clips[2].gain.fadeOut.pairId == retained,
            "Recrossfading a selected join detached an unselected join at the other edge.");
}

void checkBatchClipGain()
{
    const auto require = [](bool ok, const char* why) {
        if (!ok) throw std::runtime_error(why);
    };
    Session session;
    auto drums = makeTrack("audio", "Drums", 0), bass = makeTrack("audio", "Bass", 1);
    Clip hit;
    hit.file = "Sources/Audio/Hit.wav";
    hit.gain.trimDb = -7.5f;
    hit.gain.fadeOut = {1., 1.5, FadeLaw::equalPower, true, {}};
    hit.gain.inverted = true;
    Clip reply = hit;
    reply.id = juce::Uuid().toString();
    reply.beat = 2.25;
    reply.gain.trimDb = 22.f;
    Clip unrelated = hit;
    unrelated.id = juce::Uuid().toString();
    drums.clips = {hit, unrelated};
    bass.clips = {reply};
    bass.automation = {{0., .54f}, {4., .7f}};
    session.tracks = {drums, bass};
    const clipBatch::Selection selection{{drums.id, hit.id}, {bass.id, reply.id}};
    const auto before = sessionSnapshotDigest(session);
    bool changed = false;
    require(clipBatch::adjustAudioGain(session, selection, 3., changed).failed() && !changed &&
                sessionSnapshotDigest(session) == before, "An out-of-range clip applied part of its gain batch.");
    require(clipBatch::adjustAudioGain(session, selection, 0., changed).wasOk() && !changed &&
                sessionSnapshotDigest(session) == before, "A zero adjustment changed the arrangement.");
    require(clipBatch::adjustAudioGain(session, selection, -2.75, changed).wasOk() && changed,
            "The relative gain batch did not adjust either clip.");
    hit.gain.trimDb = -10.25f;
    reply.gain.trimDb = 19.25f;
    require(session.tracks[0].clips[0].gain == hit.gain && session.tracks[1].clips[0].gain == reply.gain &&
                session.tracks[0].clips[1].gain == unrelated.gain && session.tracks[1].automation == bass.automation &&
                session.tracks[1].clips[0].id == reply.id && session.tracks[1].clips[0].beat == reply.beat,
            "Relative trim changed the fader automation, clip placement, fades, or an unselected clip.");
}

void checkBatchAudioTranspose()
{
    using namespace juce;
    const auto require = [](bool ok, const char* why) { if (!ok) throw std::runtime_error(why); };
    Session session;
    session.bpm = 120.;
    auto drums = makeTrack("audio", "Drums", 0), bass = makeTrack("audio", "Bass", 1);
    Clip hit;
    hit.file = "Sources/Audio/Hit.wav";
    hit.timeLocked = true;
    Clip reply;
    reply.file = "Sources/Audio/Bass.wav";
    reply.beat = 2.25;
    require(elastic::enable(reply, ConductorMap(session)).wasOk() && elastic::setPitch(reply, -1.25).wasOk(),
            "Could not prepare the test warp and its existing pitch.");
    require(clipGain::setTrim(reply, -5.f).wasOk(), "Could not set the test clip level.");
    drums.clips = {hit};
    bass.clips = {reply};
    bass.automation = {{0., .54f}, {4., .7f}};
    session.tracks = {drums, bass};
    const clipBatch::Selection selection{{drums.id, hit.id}, {bass.id, reply.id}};
    const auto before = sessionSnapshotDigest(session);
    bool changed = false;
    require(clipBatch::transposeAudio(session, selection, -24., changed).failed() && !changed &&
                sessionSnapshotDigest(session) == before, "An invalid second clip changed part of the pitch batch.");
    require(clipBatch::transposeAudio(session, selection, std::numeric_limits<double>::infinity(), changed).failed() &&
                !changed && sessionSnapshotDigest(session) == before, "An infinite pitch reached the model.");
    require(clipBatch::transposeAudio(session, selection, 0., changed).wasOk() && !changed &&
                sessionSnapshotDigest(session) == before, "A zero pitch change edited the session.");
    auto expected = session;
    require(elastic::setPitch(expected.tracks[0].clips[0], 2.5).wasOk() &&
                elastic::setPitch(expected.tracks[1].clips[0], 1.25).wasOk(), "Could not prepare individual pitch edits.");
    require(clipBatch::transposeAudio(session, selection, 2.5, changed).wasOk() && changed &&
                sessionSnapshotDigest(session) == sessionSnapshotDigest(expected),
            "Relative audio transposition changed more than the clip pitches.");
}

void checkBatchAudioSlip()
{
    using namespace juce;
    const auto require = [](bool ok, const char* why) { if (!ok) throw std::runtime_error(why); };
    Session session;
    session.bpm = 120.;
    ConductorMap clock(session);
    auto drums = makeTrack("audio", "Drums", 0), bass = makeTrack("audio", "Bass", 1);
    Clip hit;
    hit.file = "Sources/Audio/Hit.wav";
    hit.name = "Hit";
    hit.length = 2.;
    hit.offset = .125;
    hit.timeLocked = true;
    Clip reply;
    reply.file = "Sources/Audio/Bass.wav";
    reply.name = "Warped reply";
    reply.beat = 2.;
    reply.length = 3.;
    require(elastic::enable(reply, clock).wasOk() &&
                elastic::setMarkers(reply, {{0., 0., 1.}, {1.125, .46, 1.}, {3., 1.5, 1.}}).wasOk() &&
                elastic::trimLeft(reply, .25, clock).wasOk() && elastic::setPitch(reply, -1.25).wasOk(),
            "Could not prepare the test warp and its source handles.");
    reply.length = 2.;
    drums.clips = {hit};
    bass.clips = {reply};
    bass.automation = {{0., .54f}, {4., .7f}};
    session.tracks = {drums, bass};
    const clipBatch::Selection selection{{drums.id, hit.id}, {bass.id, reply.id}};
    const auto before = sessionSnapshotDigest(session);
    const auto bounds = [](const Clip&, Range<double>& out) { out = {0., 3.}; return Result::ok(); };
    bool changed = true, warped = true;
    require(clipBatch::slipAudioSources(session, selection, .5, clock, bounds, changed, warped).failed() &&
                !changed && !warped && sessionSnapshotDigest(session) == before,
            "A second clip without warp handles edited part of the slip batch.");
    const auto unavailable = [&](const Clip& clip, Range<double>& out) {
        return clip.id == reply.id ? Result::fail("Source missing") : bounds(clip, out);
    };
    require(clipBatch::slipAudioSources(session, selection, .0375, clock, unavailable, changed, warped).failed() &&
                !changed && !warped && sessionSnapshotDigest(session) == before,
            "Unavailable source audio left a partial slip batch.");
    require(clipBatch::slipAudioSources(session, selection, 0., clock, {}, changed, warped).wasOk() &&
                !changed && !warped && sessionSnapshotDigest(session) == before, "A zero shift edited the arrangement.");
    auto expected = session;
    require(elastic::slipSource(expected.tracks[0].clips[0], .0375, clock, {0., 3.}).wasOk() &&
                elastic::slipSource(expected.tracks[1].clips[0], .0375, clock, {0., 3.}).wasOk(),
            "Could not prepare the individually slipped source windows.");
    require(clipBatch::slipAudioSources(session, selection, .0375, clock, bounds, changed, warped).wasOk() &&
                changed && warped && sessionSnapshotDigest(session) == sessionSnapshotDigest(expected),
            "The batch failed to slip each window or changed timing outside the sources.");
}

void checkRepeatClips()
{
    using namespace juce;
    const auto require = [](bool ok, const char* why) { if (!ok) throw std::runtime_error(why); };
    Session song;
    song.bars = 2;
    song.snapGrid = .5;
    song.loopStart = .375;
    song.loopEnd = 2.125;
    const ConductorMap clock(song);
    auto audio = makeTrack("audio", "Kick and sub", 0);
    auto synth = makeTrack("midi", "Bass saw", 1);
    Clip bed;
    bed.name = "Bed";
    bed.file = "Sources/Audio/Bed.wav";
    bed.beat = 1.125;
    bed.length = 2.3125;
    bed.offset = .125;
    bed.clipGroupId = Uuid().toString();
    String alternative;
    require(comp::addTake(bed, "Bass take", "Sources/Audio/Alt.wav", .125, .05, 2.5, clock, &alternative).wasOk() &&
            comp::selectRange(bed, alternative, .625, 1.375, clock).wasOk(), "Could not build the audio comp fixture.");
    audio.clips = {bed};
    audio.pan = .12f;
    audio.panAutomation = {{0., .3f}, {1.125, .12f, Interpolation::bezier, .11f, .89f}, {3.4375, .9f},
                           {7.5, .22f, Interpolation::bezier, .22f, .8f}, {12., .43f}};

    Clip phrase;
    phrase.beat = 1.5625;
    phrase.length = .9375;
    phrase.notes = {{43, 0., .3, .8f}};
    phrase.clipGroupId = bed.clipGroupId;
    MidiTake different;
    different.length = phrase.length;
    different.notes = {{46, .375, .25, .87f}};
    String midiAlternative;
    require(midiComp::addTake(phrase, different, &midiAlternative).wasOk() &&
            midiComp::selectRange(phrase, midiAlternative, .375, .8125).wasOk(), "Could not build the MIDI comp fixture.");
    Clip gap;
    gap.name = "Unselected answer between repetitions";
    gap.beat = 5.125;
    gap.length = .125;
    synth.clips = {phrase, gap};
    synth.panAutomation = {{0., .4f}, {1.5625, .22f}, {2., .8f, Interpolation::hold}, {2.5, .5f}, {9., .77f}};
    song.tracks = {audio, synth};
    const clipBatch::Selection selection{{audio.id, bed.id}, {synth.id, phrase.id}};
    const auto original = sessionSnapshotDigest(song);

    auto occupied = song;
    Clip conflict;
    conflict.beat = 6.5625;
    conflict.length = .125;
    occupied.tracks[1].clips.push_back(conflict);
    auto edited = song;
    clipBatch::Repetition repetition;
    const auto refused = clipBatch::repeat(occupied, selection, 3, true, clock, edited, repetition);
    require(refused.failed() && refused.getErrorMessage().contains("existing clip on Bass saw") &&
            repetition.copies.empty() && sessionSnapshotDigest(edited) == original,
            "A later collision allowed part of the repetition to commit.");
    require(clipBatch::repeat(song, selection, 0, true, clock, edited, repetition).failed() &&
            sessionSnapshotDigest(edited) == original, "A zero repeat count left a partial edit.");

    constexpr double period = 2.3125;
    require(clipBatch::repeat(song, selection, 3, true, clock, edited, repetition).wasOk() &&
            repetition.copies.size() == 6 && repetition.includeAutomation && !repetition.prepareWarp &&
            edited.bars == 3 && edited.loopStart == song.loopStart && edited.loopEnd == song.loopEnd,
            "The phrase did not repeat exactly or changed the loop.");
    require(edited.tracks[0].clips.size() == 4 && edited.tracks[1].clips.size() == 5 &&
            edited.tracks[1].clips[1].id == gap.id, "A clip in a true gap was moved or dropped.");
    std::set<String> groups{bed.clipGroupId};
    for (int copy = 1; copy <= 3; ++copy)
    {
        const auto& added = edited.tracks[0].clips[size_t(copy)];
        const auto& notes = edited.tracks[1].clips[size_t(copy + 1)];
        const double offset = copy * period;
        require(added.beat == bed.beat + offset && notes.beat == phrase.beat + offset &&
                added.id != bed.id && notes.id != phrase.id && added.clipGroupId == notes.clipGroupId &&
                groups.insert(added.clipGroupId).second && midiComp::sameVisiblePerformance(notes, phrase) &&
                JSON::toString(midiComp::encode(notes), true) == JSON::toString(midiComp::encode(phrase), true),
                "A repeat rounded the onset or lost its independent group or MIDI comp.");
        require(added.takes.size() == bed.takes.size() && added.takes.back().id == alternative &&
                added.compRanges.size() == 1 && added.compRanges.front().takeId == alternative &&
                added.compRanges.front().start == bed.compRanges.front().start &&
                added.compRanges.front().end == bed.compRanges.front().end,
                "A repeat changed the chosen audio take or source-time comp range.");
        for (const auto b : {.0, .13, .43, .8125})
        {
            require(std::abs(automation::panAt(edited.tracks[0], bed.beat + b + offset) -
                             automation::panAt(audio, bed.beat + b)) < 2.e-6 &&
                    std::abs(automation::panAt(edited.tracks[1], phrase.beat + b + offset) -
                             automation::panAt(synth, phrase.beat + b)) < 2.e-6,
                    "The repeated automation drifted away from the phrase.");
        }
    }
    require(std::abs(automation::panAt(edited.tracks[1], gap.beat) - automation::panAt(synth, gap.beat)) < 2.e-6 &&
            std::abs(automation::panAt(edited.tracks[0], 10.5) - automation::panAt(audio, 10.5)) < 2.e-6 &&
            sessionSnapshotDigest(song) == original, "Automation in a gap, outside the last repeat, or in the source was changed.");
    require(clipBatch::repeat(song, selection, 1, false, clock, edited, repetition).wasOk() && !repetition.includeAutomation &&
            edited.tracks[0].panAutomation == audio.panAutomation && edited.tracks[1].panAutomation == synth.panAutomation,
            "Clips only overwrote the written automation.");

    Session decimal;
    auto track = makeTrack("audio", "Decimal timing", 0);
    Clip pulse;
    pulse.beat = .1337;
    pulse.length = .493735;
    track.clips = {pulse};
    track.panAutomation = {{0., .6f}, {.32, .21f}, {1.2, .8f}};
    decimal.tracks = {track};
    require(clipBatch::repeat(decimal, {{track.id, pulse.id}}, clipBatch::maxRepeats, true, ConductorMap(decimal),
                              edited, repetition).wasOk() && repetition.copies.size() == size_t(clipBatch::maxRepeats),
            "Adjacent copies at decimal positions collided through rounding.");
}

void checkMidiBatchQuantize()
{
    using namespace juce;
    const auto require = [](bool ok, const char* why) {
        if (!ok) throw std::runtime_error(why);
    };
    const auto near = [](double a, double b) { return std::abs(a - b) < 1.e-9; };
    Session session;
    session.bars = 3;
    session.snapGrid = .5;
    session.tripletGrid = true;
    auto drums = makeTrack("midi", "Drum accents", 0);
    drums.automation = {{0., .54f}, {4., .7f}};
    Clip beat;
    beat.beat = .125;
    beat.length = 2.;
    beat.notes = {{45, .125, .5, .79f, 2, .58f}};
    beat.controls = {{MidiControlType::polyPressure, 2, 45, 100, .2}, {MidiControlType::cc, 2, 1, 22, .3}};
    drums.clips = {beat};
    auto bass = makeTrack("midi", "Bass reply", 1);
    Clip phrase;
    phrase.beat = 4.125;
    phrase.length = 3.;
    phrase.notes = {{31, .49, .4, .83f, 3, .25f}};
    require(midiComp::create(phrase).wasOk(), "Could not create the quantize take fixture.");
    auto alternate = phrase.midiComp.takes.front();
    alternate.id = Uuid().toString();
    alternate.notes.front().pitch = 33;
    require(midiComp::addTake(phrase, alternate).wasOk(), "Could not add an independent quantize take.");
    bass.clips = {phrase};
    auto guide = makeTrack("audio", "Audio guide", 2);
    Clip unselected;
    guide.clips = {unselected};
    session.tracks = {drums, bass, guide};
    const clipBatch::Selection selected{{drums.id, beat.id}, {bass.id, phrase.id}};
    auto mixed = selected;
    mixed.insert({guide.id, unselected.id});
    const auto before = sessionSnapshotDigest(session);
    bool changed = false;
    require(clipBatch::quantizeMidi(session, mixed, .5, changed).failed() && !changed &&
            sessionSnapshotDigest(session) == before, "A mixed selection partially committed MIDI quantize.");
    require(clipBatch::quantizeMidi(session, selected, 1.01, changed).failed() && !changed &&
            sessionSnapshotDigest(session) == before, "An invalid quantize strength edited the project.");
    require(clipBatch::quantizeMidi(session, selected, .5, changed).wasOk() && changed,
            "The quantize did not move the selected performances.");
    const auto& movedBeat = session.tracks[0].clips.front();
    const auto& movedPhrase = session.tracks[1].clips.front();
    require(movedBeat.id == beat.id && movedBeat.beat == beat.beat && movedBeat.length == beat.length &&
            near(movedBeat.notes.front().beat, 1. / 6.) && movedBeat.notes.front().velocity == .79f &&
            movedBeat.notes.front().releaseVelocity == .58f && movedBeat.notes.front().length == .5 &&
            near(movedBeat.controls.front().beat, .2 + 1. / 24.) && movedBeat.controls.back().beat == .3 &&
            session.tracks[0].automation == drums.automation && session.tracks[2].clips.front().id == unselected.id,
            "Quantize altered clip timing, pressure offsets, expression, or unselected audio.");
    require(movedPhrase.id == phrase.id && midiComp::validate(movedPhrase).wasOk() &&
            movedPhrase.midiComp.takes.size() == 3 && movedPhrase.midiComp.takes[0].notes.front().beat == .49 &&
            movedPhrase.midiComp.takes[1].notes.front().pitch == 33 && movedPhrase.midiComp.takes[1].id == alternate.id &&
            movedPhrase.midiComp.takes.back().name == "Quantized comp" && movedPhrase.notes.front().beat != .49,
            "Quantize destroyed the original MIDI takes or failed to publish their edited comp.");
}

static void checkLoopIsolation()
{
    using namespace juce;
    const auto require = [](bool ok, const char* why) {
        if (!ok) throw std::runtime_error(why);
    };
    Session song;
    song.folder = File(String::fromUTF8(std::filesystem::temp_directory_path().u8string().c_str()))
        .getChildFile("Undercut-loop-isolation-" + Uuid().toString());
    ScopeGuard clean{[&] { song.folder.deleteRecursively(); }};
    song.bars = 4;
    song.bpm = 120.;
    song.tempos = {{0., 120., true}, {8., 156., false}};
    song.snapGrid = 1.;
    song.loopStart = 2.375;
    song.loopEnd = 5.625;
    const Range<double> loop(song.loopStart, song.loopEnd);
    require(createLayout(song.folder).wasOk(), "Could not prepare the loop isolation fixture.");
    auto audio = makeTrack("audio", "Bass", 0);
    audio.rowHeight = 80;
    audio.automation = {{0., .65f}, {8., .87f}};
    Clip bass;
    bass.name = "Bass comp";
    bass.file = "Sources/Audio/Bass.wav";
    bass.length = 8.;
    bass.gain.trimDb = -6.f;
    bass.clipGroupId = Uuid().toString();
    const auto source = song.folder.getChildFile(bass.file);
    {
        std::unique_ptr<OutputStream> out = source.createOutputStream();
        auto writer = WavAudioFormat().createWriterFor(out,
            AudioFormatWriterOptions().withSampleRate(8000).withNumChannels(1).withBitsPerSample(16));
        AudioBuffer<float> signal(1, 48000);
        signal.clear();
        require(writer && writer->writeFromAudioSampleBuffer(signal, 0, signal.getNumSamples()),
                "Could not write the synthetic source for loop isolation.");
    }
    const ConductorMap clock(song);
    String alternate;
    require(comp::addTake(bass, "Alternate bass", bass.file, .1, 0., 5., clock, &alternate).wasOk() &&
                comp::selectRange(bass, alternate, 1., 3., clock).wasOk(), "Could not prepare the bass comp.");
    Clip incoming;
    incoming.name = "Continuation";
    incoming.file = bass.file;
    incoming.beat = 4.75;
    incoming.length = 4.5;
    audio.clips = {bass, incoming};
    auto midi = makeTrack("midi", "Answer", 1);
    midi.panAutomation = {{0., .3f}, {8., .72f}};
    Clip phrase;
    phrase.length = 8.;
    phrase.clipGroupId = bass.clipGroupId;
    phrase.notes = {{43, 1., 6., .8f, 2, .43f}, {57, 4., 1., .7f, 2, .35f}};
    phrase.controls = {{MidiControlType::pitchBend, 2, 0, 11456, 1.125},
                       {MidiControlType::cc, 2, 64, 127, 1.25},
                       {MidiControlType::cc, 2, 1, 71, loop.getEnd()},
                       {MidiControlType::cc, 2, 64, 0, 7.5}};
    midi.clips.push_back(phrase);
    song.tracks = {audio, midi};
    require(clipGain::crossfade(song, 0, 0, 1, 2., FadeLaw::equalPower, false).wasOk(),
            "Could not prepare the overlapping audio fade.");
    const auto before = song.tracks[0].clips;
    const auto pair = before[0].gain.fadeOut.pairId;
    const clipBatch::Selection group{{audio.id, bass.id}, {midi.id, phrase.id}};
    clipBatch::LoopIsolation edit;
    auto refused = song;
    require(clipBatch::isolateLoop(refused, {{audio.id, bass.id}}, loop, clock, edit).failed() &&
                sessionSnapshotDigest(refused) == sessionSnapshotDigest(song),
            "A partial group changed the arrangement during a rejected isolation.");
    refused.tracks[1].freeze.emplace();
    const auto frozen = sessionSnapshotDigest(refused);
    require(clipBatch::isolateLoop(refused, group, loop, clock, edit).failed() &&
                sessionSnapshotDigest(refused) == frozen, "A locked member left a partial isolation.");
    clipBatch::Clipboard excerpts;
    const auto sourceIdentity = sessionSnapshotDigest(song);
    Clip directMidi;
    require(clipBatch::captureLoop(song, group, loop, clock, excerpts).wasOk() &&
                excerpts.span == loop && excerpts.entries.size() == 2 && excerpts.automation.empty() &&
                excerpts.entries[0].clip.beat == loop.getStart() &&
                excerpts.entries[0].clip.length == loop.getLength() &&
                excerpts.entries[0].clip.takes.size() == before[0].takes.size() &&
                excerpts.entries[0].clip.gain.fadeOut.pairId.isEmpty() &&
                midiComp::slice(phrase, loop.getStart(), loop.getEnd(), directMidi).wasOk() &&
                midiComp::sameVisiblePerformance(excerpts.entries[1].clip, directMidi) &&
                sessionSnapshotDigest(song) == sourceIdentity,
            "Loop copy lost the exact comp or MIDI excerpt, or changed the source arrangement.");
    require(clipBatch::captureLoop(song, {{audio.id, bass.id}}, loop, clock, excerpts, true).failed() &&
                excerpts.span == loop && excerpts.entries.size() == 2 && excerpts.automation.empty(),
            "Rejecting a partial clip group replaced the existing clipboard.");
    auto complete = song;
    require(clipBatch::isolateLoop(complete, group, {2.375, 7.875}, clock, edit).wasOk() &&
                complete.tracks[0].clips[1].gain.fadeOut.pairId == pair &&
                complete.tracks[0].clips.back().gain.fadeIn.pairId == pair,
            "An internal crossfade lost its pair link.");
    auto warped = song;
    auto& material = warped.tracks[0].clips[0];
    require(elastic::enable(material, clock).wasOk() && elastic::setPitch(material, -3., clock).wasOk(),
            "Could not prepare the pitched and warped fixture.");
    const auto reference = material;
    require(clipBatch::captureLoop(warped, group, loop, clock, excerpts).wasOk() && excerpts.warped &&
                excerpts.entries[0].clip.elastic.pitchSemitones == -3. &&
                excerpts.entries[0].clip.elastic.viewStart == loop.getStart(),
            "Loop copy lost warped audio preparation or the original pitch and source window.");
    require(clipBatch::isolateLoop(warped, group, loop, clock, edit).wasOk() && edit.prepareWarp &&
                warped.tracks[0].clips[1].elastic.pitchSemitones == -3. &&
                warped.tracks[0].clips[1].elastic.viewStart == loop.getStart() &&
                std::abs(elastic::sourceAt(warped.tracks[0].clips[1], loop.getLength() * .5, clock) -
                         elastic::sourceAt(reference, loop.getStart() + loop.getLength() * .5, clock)) < 1.e-10,
            "Warped isolation changed the source map, pitch, or preparation flag.");

    require(saveSession(song).wasOk(), "Could not save the loop isolation project.");
    Studio studio(sessionFile(song), song.folder.getChildFile("Preview support"));
    studio.setVisible(true);
    studio.setSize(1290, 770);
    Arrangement* arrangement = nullptr;
    Button* save = nullptr;
    for (auto* child : studio.getChildren())
    {
        if (auto* a = dynamic_cast<Arrangement*>(child)) arrangement = a;
        if (auto* b = dynamic_cast<Button*>(child); b && b->getButtonText() == "Save") save = b;
    }
    require(arrangement && save && save->onClick, "Could not open the loop isolation controls.");
    arrangement->setConductorVisible(false);
    arrangement->fitSong();
    auto* canvas = arrangement->getChildComponent(0);
    TimelineRuler* ruler = nullptr;
    for (auto* child : canvas->getChildren())
        if (auto* r = dynamic_cast<TimelineRuler*>(child)) ruler = r;
    require(ruler, "Could not locate the loop ruler.");
    const juce::Point<float> where(float(ruler->getX() + 1.2 * arrangement->pixelsPerBeat()),
                                   float(ruler->getBottom() + 20));
    const auto time = Time::getCurrentTime();
    const MouseEvent click(Desktop::getInstance().getMainMouseSource(), where, ModifierKeys::leftButtonModifier,
                           1, 0, 0, 0, 0, canvas, canvas, time, where, time, 1, false);
    canvas->mouseDown(click);
    canvas->mouseUp(click);
    require(arrangement->selectedClipSpan() == Range<double>(0., 8.), "Could not select the linked phrase.");
    const auto isolate = KeyPress('K', ModifierKeys::commandModifier | ModifierKeys::altModifier, 0);
    require(canvas->keyPressed(isolate) && arrangement->selectedClipSpan() == loop,
            "The loop command did not focus only the isolated passage.");
    save->onClick();
    Session reopened;
    require(loadSession(sessionFile(song), reopened).wasOk() && !reopened.loopEnabled &&
                timeline::bounds(reopened, true) == loop && reopened.tracks[0].clips.size() == 4 &&
                reopened.tracks[1].clips.size() == 3 && reopened.tracks[0].automation == audio.automation &&
                reopened.tracks[1].panAutomation == midi.panAutomation,
            "Isolation changed the loop, conductor, track automation or expected source geometry.");
    const auto& a = reopened.tracks[0].clips;
    const auto& m = reopened.tracks[1].clips;
    require(a[0].beat == 0. && a[0].id == bass.id && a[3].id == incoming.id && a[3].beat == incoming.beat &&
                m[0].id == phrase.id && a[0].clipGroupId == bass.clipGroupId,
            "Isolation replaced original clip IDs or moved unselected audio.");
    for (size_t i = 0; i < 3; ++i)
    {
        const auto first = std::array{0., loop.getStart(), loop.getEnd()}[i];
        const auto last = std::array{loop.getStart(), loop.getEnd(), 8.}[i];
        require(a[i].beat == first && m[i].beat == first && a[i].length == last - first &&
                    m[i].length == last - first && a[i].clipGroupId.isNotEmpty() &&
                    a[i].clipGroupId == m[i].clipGroupId && a[i].gain.fadeOut.pairId.isEmpty() &&
                    a[i].takes.size() == before[0].takes.size() && a[i].compRanges.size() == before[0].compRanges.size() &&
                    std::abs(clipGain::gainAt(a[i], (last - first) * .5, clock) -
                             clipGain::gainAt(before[0], (last + first) * .5, clock)) < 1.e-10,
                "A piece lost exact boundaries, group membership, comp or fade gain.");
    }
    require(a[0].clipGroupId != a[1].clipGroupId && a[1].clipGroupId != a[2].clipGroupId &&
                a[0].clipGroupId != a[2].clipGroupId && a[3].gain.fadeIn.pairId.isEmpty(),
            "The isolated group remained linked to a tail or left an unmatched fade pair.");
    const auto containsControl = [](const Clip& clip, MidiControlType type, int number, int value) {
        return std::any_of(clip.controls.begin(), clip.controls.end(), [&](const auto& c) {
            return c.beat == 0. && c.channel == 2 && c.type == type && c.number == number && c.value == value;
        });
    };
    require(containsControl(m[1], MidiControlType::pitchBend, 0, 11456) &&
                containsControl(m[1], MidiControlType::cc, 64, 127) &&
                !containsControl(m[1], MidiControlType::cc, 1, 71) &&
                containsControl(m[2], MidiControlType::cc, 1, 71),
            "An isolated MIDI boundary lost chased controls or moved a boundary event into the wrong piece.");
    Clip expectedMidi;
    require(midiComp::slice(phrase, loop.getStart(), loop.getEnd(), expectedMidi).wasOk() &&
                midiComp::sameVisiblePerformance(m[1], expectedMidi),
            "The isolated MIDI phrase differs from a direct projection of its original note and expression events.");
    require(canvas->keyPressed(isolate) && arrangement->selectedClipSpan() == loop,
            "Isolating the already bounded phrase changed its selection.");
    studio.keyPressed(KeyPress('Z', ModifierKeys::commandModifier, 0));
    save->onClick();
    require(loadSession(sessionFile(song), reopened).wasOk() && reopened.tracks[0].clips.size() == 2 &&
                reopened.tracks[1].clips.size() == 1 && reopened.tracks[0].clips[0].gain.fadeOut.pairId == pair &&
                reopened.tracks[0].clips[0].clipGroupId == bass.clipGroupId && reopened.tracks[0].clips[0].length == 8.,
            "One Undo did not restore both tracks, the original group and the crossfade.");
}

void checkMidiJoin(const juce::File& root)
{
    using namespace juce;
    const auto require = [](bool ok, const String& detail) {
        if (!ok) throw std::runtime_error(detail.toStdString());
    };
    Session score;
    score.folder = root.getChildFile("Join MIDI fixture");
    score.bars = 2;
    score.renderBits = 32;
    score.bpm = 125.;
    score.tempos = {{0., 125., true}, {8., 132., false}};
    auto bass = makeTrack("midi", "Bass reply", 0);
    bass.rowHeight = 80;
    bass.automation = {{0., .59f}, {2.625, .42f, Interpolation::bezier, .22f, .74f}, {8., .8f}};
    bass.panAutomation = {{.25, .32f}, {6., .74f}};
    Clip up;
    up.name = "Question";
    up.beat = 1.125;
    up.length = 2.;
    up.notes = {{43, .25, .523, .8f, 4, .47f}, {41, 1.25, .5, .7f, 4, .56f}};
    up.controls = {{MidiControlType::cc, 4, 64, 127, .375}, {MidiControlType::pitchBend, 4, 0, 10496, .625},
                   {MidiControlType::polyPressure, 4, 43, 90, .6875}};
    Clip down;
    down.name = "Answer";
    down.beat = 3.125;
    down.length = 4.;
    down.notes = {{43, .75, .5, .63f, 4, .34f}, {46, 1.5, .75, .72f, 4, .42f}};
    require(midiComp::create(down).wasOk(), "Could not create the answer comp.");
    MidiTake alternate;
    alternate.name = "Swing answer";
    alternate.length = 4.;
    alternate.sourcePass = 3;
    alternate.notes = {{50, 1.625, .22, .88f, 4, .61f}};
    alternate.controls = {{MidiControlType::channelPressure, 4, 0, 77, 1.625}};
    const auto priorId = alternate.id;
    require(midiComp::addTake(down, alternate).wasOk() && midiComp::selectRange(down, priorId, 1.5, 2.5).wasOk(),
            "Could not select the alternate MIDI answer.");
    Clip answer;
    require(midiComp::slice(down, .5, 3.25, answer).wasOk(), "Could not trim the answer to an offset take window.");
    bass.clips = {up, answer};
    score.tracks = {bass};
    require(saveSession(score).wasOk(), "Could not save the MIDI join fixture.");
    const clipBatch::Selection selection{{bass.id, up.id}, {bass.id, answer.id}};
    clipBatch::Selection created;
    auto refused = score;
    auto intervening = up;
    intervening.id = Uuid().toString();
    intervening.beat = 3.25;
    intervening.length = .125;
    refused.tracks.front().clips.push_back(intervening);
    auto before = sessionSnapshotDigest(refused);
    require(clipBatch::joinMidi(refused, selection, created).failed() && created.empty() && sessionSnapshotDigest(refused) == before,
            "A join skipped an unselected clip inside the range.");
    refused = score;
    refused.tracks.front().clips.back().beat = 2.9;
    before = sessionSnapshotDigest(refused);
    require(clipBatch::joinMidi(refused, selection, created).failed() && created.empty() && sessionSnapshotDigest(refused) == before,
            "An overlapping join replaced part of the original selection.");
    auto batch = score;
    auto doubles = bass;
    doubles.id = Uuid().toString();
    doubles.name = "Echo notes";
    batch.tracks.push_back(doubles);
    auto paired = selection;
    paired.insert({doubles.id, up.id});
    paired.insert({doubles.id, answer.id});
    const auto multi = clipBatch::joinMidi(batch, paired, created);
    require(multi.wasOk(), "The mixed-tempo MIDI join was refused. " + multi.getErrorMessage());
    require(created.size() == 2 && batch.tracks[0].clips.size() == 1 && batch.tracks[1].clips.size() == 1,
            "The model did not join the two instrument tracks atomically.");

    Studio studio(sessionFile(score), score.folder.getChildFile("Isolated support"));
    studio.setVisible(true);
    studio.setSize(1260, 760);
    Arrangement* arranger = nullptr;
    Button* save = nullptr;
    for (auto* child : studio.getChildren())
    {
        if (auto* view = dynamic_cast<Arrangement*>(child)) arranger = view;
        if (auto* button = dynamic_cast<Button*>(child); button && button->getButtonText() == "Save") save = button;
    }
    require(arranger && save && save->onClick, "The native arrangement or Save control is unavailable.");
    save->onClick();
    Session audibleReference;
    require(loadSession(sessionFile(score), audibleReference).wasOk(), "Could not capture the loaded synth settings.");
    arranger->setConductorVisible(false);
    arranger->fitSong();
    auto* canvas = arranger->getChildComponent(0);
    TimelineRuler* ruler = nullptr;
    for (auto* child : canvas->getChildren())
        if (auto* candidate = dynamic_cast<TimelineRuler*>(child)) ruler = candidate;
    require(ruler, "The timeline ruler is unavailable.");
    auto selectClip = [&](double beat, int modifiers) {
        const juce::Point<float> where(float(ruler->getX() + beat * arranger->pixelsPerBeat()), float(ruler->getBottom() + 18));
        const auto time = Time::getCurrentTime();
        const MouseEvent click(Desktop::getInstance().getMainMouseSource(), where,
            ModifierKeys(ModifierKeys::leftButtonModifier | modifiers), 1, 0, 0, 0, 0, canvas, canvas, time, where, time, 1, false);
        canvas->mouseDown(click);
        canvas->mouseUp(click);
    };
    selectClip(1.5, 0);
    selectClip(4., ModifierKeys::shiftModifier);
    const auto span = Range<double>(up.beat, answer.beat + answer.length);
    require(arranger->selectedClipSpan() == span && canvas->keyPressed(KeyPress('J', ModifierKeys::commandModifier, 0)),
            "Cmd/Ctrl+J did not reach the selected MIDI clips in the native arrangement.");
    save->onClick();
    Session recalled;
    require(loadSession(sessionFile(score), recalled).wasOk() && recalled.tracks.front().clips.size() == 1 &&
            recalled.tracks.front().automation == bass.automation && recalled.tracks.front().panAutomation == bass.panAutomation,
            "The joined clip or track automation did not survive reopening.");
    const auto& joined = recalled.tracks.front().clips.front();
    require(joined.beat == span.getStart() && joined.length == span.getLength() && joined.id != up.id && joined.id != answer.id &&
            midiComp::validate(joined).wasOk() && joined.midiComp.takes.size() == 4,
            "The joined clip lost its editable range, provenance or take lanes.");
    const auto lane = std::find_if(joined.midiComp.takes.begin(), joined.midiComp.takes.end(), [](const auto& take) {
        return take.sourcePass == 3;
    });
    require(lane != joined.midiComp.takes.end() && lane->id != priorId && lane->notes[0].releaseVelocity == .61f &&
            std::abs(joined.beat + lane->start - joined.midiComp.viewStart - answer.beat + answer.midiComp.viewStart) < 1.e-9,
            "The trimmed original take lost its position, independent identity, or expression.");
    auto relisten = joined;
    require(midiComp::selectWhole(relisten, lane->id).wasOk() && midiComp::validate(relisten).wasOk() &&
        std::any_of(relisten.notes.begin(), relisten.notes.end(), [](const auto& note) {
            return note.pitch == 50 && note.releaseVelocity == .61f;
        }), "The retained alternate could not be selected and replayed in the joined clip.");
    Engine offline(false);
    const auto originalPrint = score.folder.getChildFile("Original audible MIDI.wav");
    const auto joinedPrint = score.folder.getChildFile("Joined audible MIDI.wav");
    const auto originalError = offline.exportAudio(audibleReference, originalPrint);
    const auto joinedError = offline.exportAudio(recalled, joinedPrint);
    require(originalError.isEmpty() && joinedError.isEmpty(), "Could not render the MIDI join. " + originalError + joinedError);
    require(originalPrint.hasIdenticalContentTo(joinedPrint), "Joining changed the audible MIDI performance.");
    studio.keyPressed(KeyPress('Z', ModifierKeys::commandModifier, 0));
    save->onClick();
    require(loadSession(sessionFile(score), recalled).wasOk() && recalled.tracks.front().clips.size() == 2 &&
            recalled.tracks.front().clips.front().id == up.id && recalled.tracks.front().clips.back().id == answer.id &&
            midiComp::sameVisiblePerformance(recalled.tracks.front().clips.back(), answer) &&
            recalled.tracks.front().clips.back().midiComp.takes[1].id == priorId && recalled.tracks[0].automation == bass.automation,
            "One Undo did not restore the original clips, comp and track automation.");
}

static void checkLoopCopy()
{
    using namespace juce;
    const auto require = [](bool ok, const char* why) {
        if (!ok) throw std::runtime_error(why);
    };
    Session song;
    song.folder = File(String::fromUTF8(std::filesystem::temp_directory_path().u8string().c_str()))
        .getChildFile("Undercut-loop-copy-" + Uuid().toString());
    ScopeGuard clean{[&] { song.folder.deleteRecursively(); }};
    song.bars = 4;
    song.snapGrid = 1.;
    song.loopStart = 2.375;
    song.loopEnd = 6.625;
    const Range<double> loop(song.loopStart, song.loopEnd);
    require(createLayout(song.folder).wasOk(), "Could not prepare the loop clipboard project.");
    auto bass = makeTrack("audio", "Bass pickup", 0);
    bass.rowHeight = 76;
    bass.panAutomation = {{0., .2f}, {loop.getStart(), .31f, Interpolation::bezier, .21f, .67f},
                          {4.625, .79f, Interpolation::hold}, {loop.getEnd(), .42f},
                          {8., .85f, Interpolation::bezier, .18f, .78f}, {15., .1f}};
    Clip audio;
    audio.name = "Pickup";
    audio.file = "Sources/Audio/Pickup.wav";
    audio.beat = 3.125;
    audio.length = 1.;
    audio.clipGroupId = Uuid().toString();
    {
        std::unique_ptr<OutputStream> output = song.folder.getChildFile(audio.file).createOutputStream();
        auto writer = WavAudioFormat().createWriterFor(output,
            AudioFormatWriterOptions().withSampleRate(8000).withNumChannels(1).withBitsPerSample(16));
        AudioBuffer<float> signal(1, 8000);
        signal.clear();
        require(writer && writer->writeFromAudioSampleBuffer(signal, 0, signal.getNumSamples()),
                "Could not save the synthetic pickup source.");
    }
    bass.clips.push_back(audio);
    auto midi = makeTrack("midi", "Reply", 1);
    Clip reply;
    reply.name = "Reply";
    reply.beat = 5.375;
    reply.length = .5;
    reply.clipGroupId = audio.clipGroupId;
    reply.notes = {{43, 0., .5, .85f, 2, .33f}};
    midi.clips.push_back(reply);
    auto outside = makeTrack("midi", "Unselected", 2);
    outside.panAutomation = {{0., .34f}, {6., .68f}, {10., .32f}};
    song.tracks = {bass, midi, outside};
    require(saveSession(song).wasOk(), "Could not save the loop clipboard project.");

    clipBatch::Clipboard proof;
    const clipBatch::Selection pair{{bass.id, audio.id}, {midi.id, reply.id}};
    require(clipBatch::captureLoop(song, pair, loop, ConductorMap(song), proof, true).wasOk() &&
                proof.span == loop && proof.entries.size() == 2 && proof.automation.size() == 1 &&
                proof.automation.front().fragments.size() == 1 &&
                proof.automation.front().fragments.front().relativeBeats == Range<double>(0., loop.getLength()),
            "The clipboard did not keep silent edges and a continuous track automation range.");

    Studio studio(sessionFile(song), song.folder.getChildFile("Preview support"));
    studio.setVisible(true);
    studio.setSize(1290, 770);
    Arrangement *arrangement = nullptr;
    Button *save = nullptr;
    for (auto* child : studio.getChildren())
    {
        if (auto* a = dynamic_cast<Arrangement*>(child)) arrangement = a;
        if (auto* b = dynamic_cast<Button*>(child); b && b->getButtonText() == "Save") save = b;
    }
    require(arrangement && save && save->onClick, "Could not open the real loop clipboard controls.");
    arrangement->setConductorVisible(false);
    arrangement->fitSong();
    auto* canvas = arrangement->getChildComponent(0);
    TimelineRuler* ruler = nullptr;
    for (auto* child : canvas->getChildren())
        if (auto* r = dynamic_cast<TimelineRuler*>(child)) ruler = r;
    require(ruler, "Could not locate this loop ruler.");
    const auto selectSource = [&] {
        const juce::Point<float> where(float(ruler->getX() + 3.5 * arrangement->pixelsPerBeat()),
                                       float(ruler->getBottom() + 20));
        const auto time = Time::getCurrentTime();
        const MouseEvent click(Desktop::getInstance().getMainMouseSource(), where, ModifierKeys::leftButtonModifier,
                               1, 0, 0, 0, 0, canvas, canvas, time, where, time, 1, false);
        canvas->mouseDown(click);
        canvas->mouseUp(click);
        require(arrangement->selectedClipSpan() == Range<double>(audio.beat, reply.beat + reply.length),
                "Could not select the source phrase across audio and MIDI tracks.");
    };
    constexpr int copyMods = ModifierKeys::commandModifier | ModifierKeys::altModifier;
    constexpr double at = 9.;
    Session reopened;
    for (bool withAutomation : {false, true})
    {
        selectSource();
        const auto mods = copyMods | (withAutomation ? ModifierKeys::shiftModifier : 0);
        require(canvas->keyPressed(KeyPress('C', mods, 0)), "The arranger did not receive the loop copy command.");
        save->onClick();
        require(loadSession(sessionFile(song), reopened).wasOk() && reopened.tracks[0].clips.size() == 1 &&
                    reopened.tracks[0].clips[0].id == audio.id && reopened.tracks[1].clips.size() == 1 &&
                    reopened.tracks[1].clips[0].id == reply.id && reopened.tracks[0].panAutomation == bass.panAutomation &&
                    timeline::bounds(reopened, true) == loop && !reopened.loopEnabled,
                "Copy edited the sources or the loop.");
        arrangement->setPlayhead(at);
        require(canvas->keyPressed(KeyPress('V', ModifierKeys::commandModifier, 0)),
                "Ordinary Paste did not accept the loop clipboard.");
        save->onClick();
        require(loadSession(sessionFile(song), reopened).wasOk() && reopened.tracks[0].clips.size() == 2 &&
                    reopened.tracks[1].clips.size() == 2 && reopened.tracks[2].clips.empty(),
                "Paste did not target only the copied audio and MIDI tracks.");
        const auto& insertedAudio = reopened.tracks[0].clips.back();
        const auto& insertedMidi = reopened.tracks[1].clips.back();
        require(insertedAudio.beat == at + audio.beat - loop.getStart() && insertedAudio.length == audio.length &&
                    insertedAudio.id != audio.id && insertedMidi.beat == at + reply.beat - loop.getStart() &&
                    insertedMidi.id != reply.id && insertedAudio.clipGroupId.isNotEmpty() &&
                    insertedAudio.clipGroupId != audio.clipGroupId && insertedMidi.clipGroupId == insertedAudio.clipGroupId &&
                    midiComp::sameVisiblePerformance(insertedMidi, reply),
                "Paste collapsed silence or lost the new group or MIDI performance.");
        require(reopened.tracks[2].panAutomation == outside.panAutomation, "Paste changed an unselected track.");
        if (withAutomation)
        {
            const auto& target = reopened.tracks[0];
            const auto samePan = [&](double destination, double original) {
                return std::abs(automation::panAt(target, destination) - automation::panAt(bass, original)) < 2.e-6;
            };
            require(samePan(8.95, 8.95) && samePan(9., 2.375) && samePan(9.4, 2.775) && samePan(11.25, 4.625) &&
                        samePan(13.1, 6.475) && samePan(13.25, 13.25) && samePan(13.35, 13.35),
                    "The loop clipboard dropped automation during silence or altered either outside boundary.");
        }
        else require(reopened.tracks[0].panAutomation == bass.panAutomation, "Clips-only copy included automation.");
        studio.keyPressed(KeyPress('Z', ModifierKeys::commandModifier, 0));
        save->onClick();
        require(loadSession(sessionFile(song), reopened).wasOk() && reopened.tracks[0].clips.size() == 1 &&
                    reopened.tracks[1].clips.size() == 1 && reopened.tracks[0].panAutomation == bass.panAutomation,
                "One Undo did not restore both tracks and their automation.");
    }
}

static void checkExternalAudioDrop()
{
    using namespace juce;
    const auto require = [](bool ok, const char* why) {
        if (!ok) throw std::runtime_error(why);
    };
    const auto folder = File(String::fromUTF8(std::filesystem::temp_directory_path().u8string().c_str()))
        .getChildFile("Undercut-audio-drop-" + Uuid().toString());
    ScopeGuard clean{[&] { folder.deleteRecursively(); }};
    Session original;
    original.folder = folder.getChildFile("Project");
    original.bpm = 120.;
    original.bars = 4;
    original.snapGrid = .25;
    original.tempos = {{0., 120., true}, {8., 165., false}};
    auto audio = makeTrack("audio", "Samples", 0);
    audio.rowHeight = 86;
    Clip reserved;
    reserved.beat = 4.5;
    reserved.length = 1.;
    reserved.file = "Sources/Audio/Reserved.wav";
    audio.clips.push_back(reserved);
    auto midi = makeTrack("midi", "Selected instrument", 1);
    midi.rowHeight = 72;
    original.tracks = {audio, midi};
    require(createLayout(original.folder).wasOk(), "Could not prepare the audio drop fixture.");
    const auto source = folder.getChildFile("Finder percussion.wav");
    constexpr int rate = 44100, frames = 22223;
    const auto writeAudio = [&](const File& file, int sampleRate, int samples, int cycle)
    {
        std::unique_ptr<OutputStream> out = file.createOutputStream();
        auto writer = WavAudioFormat().createWriterFor(out,
            AudioFormatWriterOptions().withSampleRate(sampleRate).withNumChannels(1).withBitsPerSample(24));
        AudioBuffer<float> pcm(1, samples);
        for (int i = 0; i < samples; ++i) pcm.setSample(0, i, float(i % cycle - cycle / 2) / 128.);
        require(writer && writer->writeFromAudioSampleBuffer(pcm, 0, samples), "Could not write the external audio fixture.");
    };
    writeAudio(source, rate, frames, 131);
    require(source.copyFileTo(original.folder.getChildFile(reserved.file)) && saveSession(original).wasOk(),
            "Could not save the synthetic drop project.");
    const auto media = original.folder.getChildFile("Sources/Audio");
    const auto collected = [&] { return media.findChildFiles(File::findFiles, false).size(); };
    auto frozen = original;
    frozen.tracks[0].freeze.emplace();
    AudioDropImport refused;
    require(importDroppedAudio(frozen, source, 0, 1., refused).failed() && refused.collected == File{} &&
                frozen.tracks.front().clips.size() == 1 && collected() == 1,
            "A frozen audio drop changed the clip list or collected media.");

    Studio studio(sessionFile(original), folder.getChildFile("Preview support"));
    studio.setVisible(true);
    studio.setSize(1290, 770);
    Arrangement* arrangement = nullptr;
    Button* save = nullptr;
    SessionOverview* overview = nullptr;
    for (auto* child : studio.getChildren())
    {
        if (auto* a = dynamic_cast<Arrangement*>(child)) arrangement = a;
        if (auto* b = dynamic_cast<Button*>(child); b && b->getButtonText() == "Save") save = b;
        if (auto* o = dynamic_cast<SessionOverview*>(child)) overview = o;
    }
    require(arrangement && save && save->onClick && overview && overview->onSeek,
            "The normal Studio drop surface is incomplete.");
    arrangement->setConductorVisible(false);
    arrangement->fitSong();
    arrangement->selectTrack(1);
    overview->onSeek(1.125);
    auto& canvas = *arrangement->getChildComponent(0);
    TimelineRuler* ruler = nullptr;
    ScrollBar* horizontal = nullptr;
    for (auto* child : canvas.getChildren())
    {
        if (auto* r = dynamic_cast<TimelineRuler*>(child)) ruler = r;
        if (auto* b = dynamic_cast<ScrollBar*>(child); b && !b->isVertical()) horizontal = b;
    }
    require(ruler && horizontal, "Could not locate the audio drop ruler.");
    auto at = [&](double beat, int y) {
        return juce::Point<int>{roundToInt(ruler->getX() + beat * arrangement->pixelsPerBeat() -
                                          horizontal->getCurrentRangeStart()), y};
    };
    const int audioY = ruler->getBottom() + 20;
    const StringArray names{source.getFullPathName()};
    FileDragAndDropTarget& target = studio;
    const auto send = [&](double beat, int y) {
        const auto point = studio.getLocalPoint(&canvas, at(beat, y));
        target.filesDropped(names, point.x, point.y);
    };
    const auto point = studio.getLocalPoint(&canvas, at(2.34, audioY));
    const auto pixel = at(2.5, audioY + 18);
    const auto pixelAt = [&] { return canvas.createComponentSnapshot(canvas.getLocalBounds()).getPixelAt(pixel.x, pixel.y); };
    const auto before = pixelAt();
    target.fileDragEnter(names, point.x, point.y);
    require(pixelAt() != before, "The external audio drag did not paint its valid landing preview.");
    target.fileDragExit(names);
    require(pixelAt() == before && collected() == 1, "Leaving the drag left a preview or collected a file.");

    send(2.34, audioY + audio.rowHeight);
    send(4.58, audioY);
    save->onClick();
    Session reopened;
    require(loadSession(sessionFile(original), reopened).wasOk() &&
                reopened.tracks.size() == 2 && reopened.tracks.front().clips.size() == 1 && collected() == 1,
            "A MIDI lane or occupied audio range accepted the file.");

    send(2.34, audioY);
    save->onClick();
    require(loadSession(sessionFile(original), reopened).wasOk() && reopened.tracks.size() == 2 &&
                reopened.tracks.front().clips.size() == 2 && arrangement->selectedTrack() == 0 && collected() == 2,
            "The real Studio file drop did not land on the hovered audio track.");
    auto checkClip = [&](const Clip& clip, double expect, const File& file, double seconds) {
        const ConductorMap clock(reopened);
        require(clip.beat == expect && std::abs(clock.secondsBetween(clip.beat, clip.beat + clip.length) -
                                                seconds) < 1.e-10 &&
                    reopened.folder.getChildFile(clip.file).hasIdenticalContentTo(file),
                "Drop placement drifted to the playhead or changed the native file duration or bytes.");
    };
    checkClip(reopened.tracks.front().clips.back(), 2.25, source, double(frames) / rate);
    send(7.6, ruler->getY() + 10);
    save->onClick();
    require(loadSession(sessionFile(original), reopened).wasOk() && reopened.tracks.size() == 3 &&
                reopened.tracks.back().clips.size() == 1 && collected() == 3,
            "A single audio file on the ruler did not create its own audio track.");
    checkClip(reopened.tracks.back().clips.front(), 7.5, source, double(frames) / rate);
    studio.keyPressed(KeyPress('Z', ModifierKeys::commandModifier, 0));
    save->onClick();
    require(loadSession(sessionFile(original), reopened).wasOk() && reopened.tracks.size() == 2 &&
                reopened.tracks.front().clips.size() == 2,
            "One Undo did not remove the new track while preserving the previous drop.");
    studio.keyPressed(KeyPress('Z', ModifierKeys::commandModifier, 0));
    save->onClick();
    require(loadSession(sessionFile(original), reopened).wasOk() && reopened.tracks.front().clips.size() == 1 &&
                reopened.tracks.front().clips.front().id == reserved.id && source.existsAsFile(),
            "One Undo did not remove the lane drop while retaining the original clip and source.");

    const auto second = folder.getChildFile("Finder shaker.wav");
    constexpr int secondRate = 48000, secondFrames = 36005;
    writeAudio(second, secondRate, secondFrames, 101);
    const auto corrupt = folder.getChildFile("Unreadable stem.wav");
    require(corrupt.replaceWithText("This is not a wave file."), "Could not prepare the rejected stem.");
    const auto stagingCount = collected();
    auto detached = original;
    std::vector<AudioDropImport> staged;
    const auto borrowed = original.folder.getChildFile(reserved.file);
    Array<File> stagedSources{second, borrowed};
    require(importDroppedAudioBatch(detached, stagedSources, 2.25, staged).wasOk() && staged.size() == 2 &&
                staged[0].collected.existsAsFile() && staged[1].collected == File{} && collected() == stagingCount + 1,
            "Batch staging did not record exactly the newly collected copies.");
    require(discardAudioDropCollections(staged).wasOk() && !staged[0].collected.existsAsFile() &&
                borrowed.existsAsFile() && collected() == stagingCount,
            "Drop rollback left newly collected bytes or removed borrowed project media.");

    overview->onSeek(1.125);
    const auto batchPoint = studio.getLocalPoint(&canvas, at(4.58, audioY));
    const StringArray batch{second.getFullPathName(), source.getFullPathName()};
    target.filesDropped({second.getFullPathName(), corrupt.getFullPathName()}, batchPoint.x, batchPoint.y);
    save->onClick();
    require(loadSession(sessionFile(original), reopened).wasOk() && reopened.tracks.size() == 2 &&
                reopened.tracks.front().clips.size() == 1 && collected() == stagingCount,
            "An unreadable stem left a partially imported batch or new project media.");

    const auto hidden = folder.getChildFile("Temporarily detached.wav");
    require(borrowed.moveFileTo(hidden), "Could not detach the synthetic project source for commit failure.");
    target.filesDropped(batch, batchPoint.x, batchPoint.y);
    require(hidden.moveFileTo(borrowed), "Could not restore the synthetic project source.");
    save->onClick();
    require(loadSession(sessionFile(original), reopened).wasOk() && reopened.tracks.size() == 2 &&
                reopened.tracks.front().clips.front().id == reserved.id && collected() == stagingCount,
            "A rejected audio graph replacement left an imported stem or modified the arrangement.");

    const ConductorMap clock(original);
    const auto shortEnd = clock.beatAfterSeconds(4.5, double(frames) / rate);
    const auto longEnd = clock.beatAfterSeconds(4.5, double(secondFrames) / secondRate);
    const auto batchPixel = at((shortEnd + longEnd) * .5, audioY + 18);
    const auto currentBatchPixel = [&] {
        return canvas.createComponentSnapshot(canvas.getLocalBounds()).getPixelAt(batchPixel.x, batchPixel.y);
    };
    const auto beforeBatchPreview = currentBatchPixel();
    target.fileDragEnter(batch, batchPoint.x, batchPoint.y);
    require(currentBatchPixel() != beforeBatchPreview && collected() == stagingCount,
            "The batch preview did not extend to the longest stem before collecting media.");
    target.fileDragExit(batch);
    require(currentBatchPixel() == beforeBatchPreview, "Leaving a batch drag left its preview behind.");

    target.filesDropped(batch, batchPoint.x, batchPoint.y);
    save->onClick();
    require(loadSession(sessionFile(original), reopened).wasOk() && reopened.tracks.size() == 4 &&
                reopened.tracks.front().clips.size() == 1 && reopened.tracks.front().clips.front().id == reserved.id &&
                reopened.tracks[2].name == second.getFileNameWithoutExtension() &&
                reopened.tracks[3].name == source.getFileNameWithoutExtension() &&
                reopened.tracks[2].clips.size() == 1 && reopened.tracks[3].clips.size() == 1 &&
                arrangement->selectedTrack() == 2 && collected() == stagingCount + 2,
            "An all-audio arrangement drop did not create aligned tracks in input order.");
    checkClip(reopened.tracks[2].clips.front(), 4.5, second, double(secondFrames) / secondRate);
    checkClip(reopened.tracks[3].clips.front(), 4.5, source, double(frames) / rate);
    studio.keyPressed(KeyPress('Z', ModifierKeys::commandModifier, 0));
    save->onClick();
    require(loadSession(sessionFile(original), reopened).wasOk() && reopened.tracks.size() == 2 &&
                reopened.tracks.front().clips.size() == 1 && reopened.tracks.front().clips.front().id == reserved.id,
            "One Undo did not remove all aligned tracks and preserve the original lane.");

    overview->onSeek(1.125);
    target.filesDropped(batch, 0, 0);
    save->onClick();
    require(loadSession(sessionFile(original), reopened).wasOk() && reopened.tracks.size() == 4 &&
                reopened.tracks[2].clips.size() == 1 && reopened.tracks[3].clips.size() == 1 &&
                std::abs(reopened.tracks[2].clips.front().beat - 1.125) < 1.e-4 &&
                reopened.tracks[3].clips.front().beat == reopened.tracks[2].clips.front().beat,
            "An off-arrangement multi-file drop stopped using the playhead-based import path.");
}

void checkTimelineCommands()
{
    using namespace juce;
    auto require = [](bool ok, const char *msg)
    {
        if (!ok)
            throw std::runtime_error(msg);
    };
    const auto root = File(String::fromUTF8(std::filesystem::temp_directory_path().u8string().c_str()))
                          .getChildFile("Undercut-timeline-" + Uuid().toString());
    ScopeGuard clean{[&] { root.deleteRecursively(); }};
    Session s;
    s.folder = root;
    s.bars = 4;
    s.bpm = 120;
    s.songStart = 1;
    s.songEnd = 12;
    s.loopStart = 2;
    s.loopEnd = 4;
    s.loopEnabled = true;
    s.snapGrid = .5;
    s.tripletGrid = true;
    auto t = makeTrack("midi", "Keys", 0);
    t.rowHeight = 236;
    t.waveformScale = 4;
    t.automation = {{0., .26f, Interpolation::bezier, .15f, .84f}, {4., .78f}, {12., .42f}};
    Clip c;
    c.name = "Boundary notes";
    c.length = 12;
    c.notes = {{60, 0, 4, .75f}, {64, 2.5, 2, .8f}, {67, 4., 3, .9f}};
    t.clips.push_back(c);
    s.tracks.push_back(t);
    auto other = makeTrack("midi", "Reply", 1);
    other.rowHeight = 58;
    other.panAutomation = {{2.5, .21f}, {5., .81f}, {12., .56f}};
    Clip reply;
    reply.beat = 2.5;
    reply.notes = {{43, 0, 2, .8f}};
    other.clips.push_back(reply);
    s.tracks.push_back(other);
    require(saveSession(s).wasOk(), "Could not create timeline project");
    require(std::abs(timeline::step(s) - 1. / 3.) < 1.e-9 && timeline::snap(s, .34) == 1. / 3.,
            "Triplet snap interval differs");
    require(timeline::elapsed(1.5, 120) == "00:00.750" && timeline::elapsed(7200, 120) == "1:00:00.000",
            "Elapsed readout conversion lost precision");
    Studio ui(sessionFile(s), root);
    ui.setVisible(true);
    ui.setSize(1300, 780);
    TransportClock *clock = nullptr;
    Button *save = nullptr;
    Arrangement *arrangement = nullptr;
    for (auto *child : ui.getChildren())
    {
        if (auto *p = dynamic_cast<TransportClock *>(child))
            clock = p;
        if (auto *b = dynamic_cast<Button *>(child); b && b->getButtonText() == "Save")
            save = b;
        if (auto *a = dynamic_cast<Arrangement *>(child)) arrangement = a;
    }
    require(clock && save && clock->onClick && save->onClick, "Transport clock lacks an interactive control");
    require(ui.getComponentAt(clock->getBounds().getCentre()) == clock, "Transport readout is covered");
    clock->onClick();
    require(clock->getTitle().contains("elapsed"), "Click did not switch to time");
    save->onClick();
    Session reopened;
    require(loadSession(sessionFile(s), reopened).wasOk() && reopened.timeInSeconds && reopened.loopEnabled &&
                reopened.tracks[0].rowHeight == 236 && reopened.tracks[0].waveformScale == 4 &&
                timeline::bounds(reopened, true) == Range<double>(2., 4.) &&
                timeline::bounds(reopened, false) == Range<double>(1., 12.),
            "Project lost ranges, track height, waveform magnification or clock selection");
    clock->onClick();
    require(clock->getTitle().contains("bars"), "Click did not restore bars and beats");
    require(arrangement, "Could not locate the arrangement editor");
    auto *canvas = arrangement->getChildComponent(0);
    TimelineRuler *ruler = nullptr;
    ScrollBar *horizontal = nullptr;
    for (auto *child : canvas->getChildren())
    {
        if (auto *r = dynamic_cast<TimelineRuler *>(child)) ruler = r;
        if (auto *bar = dynamic_cast<ScrollBar *>(child); bar && !bar->isVertical()) horizontal = bar;
    }
    require(ruler && horizontal, "Could not locate the active arranger rulers");
    arrangement->fitSong();
    auto clickClip = [&](double beat, int y, int mods)
    {
        const auto position = juce::Point<float>(float(ruler->getX() + beat * arrangement->pixelsPerBeat() -
                                                       horizontal->getCurrentRangeStart()), float(y));
        const auto time = Time::getCurrentTime();
        const MouseEvent mouse(Desktop::getInstance().getMainMouseSource(), position,
                               ModifierKeys(mods | ModifierKeys::leftButtonModifier), 1, 0, 0, 0, 0,
                               canvas, canvas, time, position, time, 1, false);
        canvas->mouseDown(mouse);
        canvas->mouseUp(mouse);
    };
    clickClip(2., ruler->getBottom() + 16, 0);
    clickClip(3., ruler->getBottom() + 236 + 16, ModifierKeys::shiftModifier);
    require(arrangement->selectedClipSpan() == Range<double>(0., 12.), "Studio did not select the phrase across MIDI tracks");
    require(canvas->keyPressed(KeyPress('G', ModifierKeys::commandModifier, 0)), "Studio did not group the phrase");
    save->onClick();
    require(loadSession(sessionFile(s), reopened).wasOk(), "Could not reopen the grouped project");
    const auto groupId = reopened.tracks[0].clips[0].clipGroupId;
    require(groupId.isNotEmpty() && reopened.tracks[1].clips[0].clipGroupId == groupId,
            "A group spanning two channels did not survive reopen");
    ui.keyPressed(KeyPress('Z', ModifierKeys::commandModifier, 0));
    save->onClick();
    require(loadSession(sessionFile(s), reopened).wasOk() && reopened.tracks[0].clips[0].clipGroupId.isEmpty(),
            "Undo did not remove the group");
    ui.keyPressed(KeyPress('Z', ModifierKeys::commandModifier | ModifierKeys::shiftModifier, 0));
    save->onClick();
    require(loadSession(sessionFile(s), reopened).wasOk() && reopened.tracks[0].clips[0].clipGroupId == groupId,
            "Redo did not restore the group's identity");
    require(canvas->keyPressed(KeyPress(KeyPress::rightKey)), "Studio did not nudge the selected phrase");
    save->onClick();
    require(loadSession(sessionFile(s), reopened).wasOk() &&
                std::abs(reopened.tracks[0].clips[0].beat - 1. / 6.) < 1.e-9 &&
                std::abs(reopened.tracks[1].clips[0].beat - 8. / 3.) < 1.e-9 &&
                reopened.tracks[0].clips[0].clipGroupId == groupId &&
                reopened.tracks[0].automation == t.automation && reopened.tracks[1].panAutomation == other.panAutomation,
            "Nudge did not save the off-grid move as a shared beat offset");
    ui.keyPressed(KeyPress('Z', ModifierKeys::commandModifier, 0));
    save->onClick();
    require(loadSession(sessionFile(s), reopened).wasOk() && reopened.tracks[0].clips[0].beat == 0. &&
                reopened.tracks[1].clips[0].beat == 2.5 && reopened.tracks[0].clips[0].clipGroupId == groupId,
            "A single undo did not restore both nudge positions");
    arrangement->setPlayhead(3.125);
    require(canvas->keyPressed(KeyPress('[', ModifierKeys::commandModifier, 0)),
            "Studio did not trim the selected starts to the playhead");
    save->onClick();
    require(loadSession(sessionFile(s), reopened).wasOk() && reopened.tracks[0].clips.size() == 1 &&
                reopened.tracks[1].clips.size() == 1 && reopened.tracks[0].clips[0].beat == 3.125 &&
                reopened.tracks[1].clips[0].beat == 3.125 && reopened.tracks[0].clips[0].length == 8.875 &&
                reopened.tracks[1].clips[0].length == 3.375 && reopened.tracks[0].clips[0].id == c.id &&
                reopened.tracks[1].clips[0].id == reply.id && reopened.tracks[0].clips[0].clipGroupId == groupId,
            "Studio rounded the trim, split clips, or changed their IDs");
    arrangement->setPlayhead(5.625);
    require(canvas->keyPressed(KeyPress(']', ModifierKeys::commandModifier, 0)),
            "Studio did not trim the selected ends to the playhead");
    save->onClick();
    require(loadSession(sessionFile(s), reopened).wasOk() && reopened.tracks[0].clips[0].length == 2.5 &&
                reopened.tracks[1].clips[0].length == 2.5 &&
                reopened.tracks[0].automation == t.automation && reopened.tracks[1].panAutomation == other.panAutomation,
            "End trim changed track automation or missed the exact playhead");
    ui.keyPressed(KeyPress('Z', ModifierKeys::commandModifier, 0));
    save->onClick();
    require(loadSession(sessionFile(s), reopened).wasOk() && reopened.tracks[0].clips[0].length == 8.875 &&
                reopened.tracks[1].clips[0].length == 3.375, "One undo did not restore both ends");
    ui.keyPressed(KeyPress('Z', ModifierKeys::commandModifier, 0));
    save->onClick();
    require(loadSession(sessionFile(s), reopened).wasOk() && reopened.tracks[0].clips[0].beat == 0. &&
                reopened.tracks[1].clips[0].beat == 2.5, "One undo did not restore both starts");
    require(canvas->keyPressed(KeyPress('D', ModifierKeys::commandModifier, 0)), "Studio did not duplicate the phrase");
    save->onClick();
    require(loadSession(sessionFile(s), reopened).wasOk() && reopened.tracks[0].clips.size() == 2 &&
                reopened.tracks[1].clips.size() == 2 && reopened.tracks[0].clips.back().beat == 12. &&
                reopened.tracks[1].clips.back().beat == 14.5 && reopened.tracks[0].clips.back().clipGroupId != groupId &&
                reopened.tracks[0].clips.back().clipGroupId == reopened.tracks[1].clips.back().clipGroupId &&
                reopened.tracks[0].automation == t.automation && reopened.tracks[1].panAutomation == other.panAutomation,
            "Studio did not write the complete duplicate and its separate group");
    ui.keyPressed(KeyPress('Z', ModifierKeys::commandModifier, 0));
    save->onClick();
    require(loadSession(sessionFile(s), reopened).wasOk() && reopened.tracks[0].clips.size() == 1 &&
                reopened.tracks[1].clips.size() == 1 && reopened.bars == 4, "A single undo did not restore the original arrangement");
    ui.keyPressed(KeyPress('Z', ModifierKeys::commandModifier | ModifierKeys::shiftModifier, 0));
    save->onClick();
    require(loadSession(sessionFile(s), reopened).wasOk() && reopened.tracks[0].clips.size() == 2 &&
                reopened.tracks[1].clips.size() == 2, "A single redo did not restore the complete phrase");
    arrangement->fitSong();
    canvas->keyPressed(KeyPress(KeyPress::escapeKey));
    clickClip(2., ruler->getBottom() + 16, 0);
    require(canvas->keyPressed(KeyPress('C', ModifierKeys::commandModifier | ModifierKeys::shiftModifier, 0)),
            "Studio did not copy clips and their automation");
    arrangement->setPlayhead(8.);
    require(canvas->keyPressed(KeyPress('V', ModifierKeys::commandModifier, 0)),
            "Ordinary paste did not use the automation clipboard");
    save->onClick();
    require(loadSession(sessionFile(s), reopened).wasOk() && reopened.tracks[0].clips.size() == 3 &&
                reopened.tracks[1].clips.size() == 3 && reopened.tracks[0].clips.back().beat == 8. &&
                reopened.tracks[1].clips.back().beat == 10.5 &&
                std::any_of(reopened.tracks[0].automation.begin(), reopened.tracks[0].automation.end(),
                            [](const Point &p) { return p.beat == 12. && p.value == .78f; }) &&
                std::any_of(reopened.tracks[1].panAutomation.begin(), reopened.tracks[1].panAutomation.end(),
                            [](const Point &p) { return p.beat == 10.5 && p.value == .21f; }),
            "The saved multitrack phrase lost its fader and pan automation");
    ui.keyPressed(KeyPress('Z', ModifierKeys::commandModifier, 0));
    save->onClick();
    require(loadSession(sessionFile(s), reopened).wasOk() && reopened.tracks[0].clips.size() == 2 &&
                reopened.tracks[1].clips.size() == 2 && reopened.tracks[0].automation == t.automation &&
                reopened.tracks[1].panAutomation == other.panAutomation,
            "A single undo did not restore both clips and automation");
    arrangement->fitSong();
    canvas->keyPressed(KeyPress(KeyPress::escapeKey));
    clickClip(2., ruler->getBottom() + 16, 0);
    arrangement->setPlayhead(4.);
    require(canvas->keyPressed(KeyPress('K', ModifierKeys::commandModifier, 0)), "Studio did not split the saved group");
    save->onClick();
    require(loadSession(sessionFile(s), reopened).wasOk() && reopened.tracks[0].clips.size() == 3 &&
                reopened.tracks[1].clips.size() == 3 && reopened.tracks[0].clips[1].beat == 4. &&
                reopened.tracks[1].clips[1].beat == 4. && reopened.tracks[0].clips[1].clipGroupId.isNotEmpty() &&
                reopened.tracks[0].clips[1].clipGroupId == reopened.tracks[1].clips[1].clipGroupId &&
                reopened.tracks[0].clips[1].clipGroupId != groupId, "Studio did not save a separately grouped right phrase");
    ui.keyPressed(KeyPress('Z', ModifierKeys::commandModifier, 0));
    save->onClick();
    require(loadSession(sessionFile(s), reopened).wasOk() && reopened.tracks[0].clips.size() == 2 &&
                reopened.tracks[1].clips.size() == 2 && reopened.tracks[0].clips[0].clipGroupId == groupId,
            "One undo did not restore the pre-split phrase");
    auto file = root.getChildFile("Stems/Keys loop.mid");
    require(exportMidi(s, 0, file, timeline::bounds(s, true)).wasOk(), "Could not export loop MIDI");
    auto stream = file.createInputStream();
    MidiFile midi;
    require(stream && midi.readFrom(*stream, false), "Loop MIDI unreadable");
    const auto *events = midi.getTrack(0);
    int count = 0;
    double end = -1;
    for (const auto *e : *events)
    {
        const auto &msg = e->message;
        if (msg.isNoteOn())
        {
            if (msg.getNoteNumber() == 60)
                require(msg.getTimeStamp() == 0, "Held note was not chased at loop start");
            else
                require(msg.getNoteNumber() == 64 && msg.getTimeStamp() == 480,
                        "MIDI note escaped range or was not rebased");
            ++count;
        }
        if (msg.isNoteOff())
            require(msg.getTimeStamp() == 1920, "MIDI release was not clipped to loop end");
        if (msg.isEndOfTrackMetaEvent())
            end = msg.getTimeStamp();
    }
    require(count == 2 && end == 1920, "MIDI selection duration or boundary count incorrect");
    checkExternalAudioDrop();
    checkLoopIsolation();
    checkLoopCopy();
    checkMidiJoin(root);
    checkMidiBatchQuantize();
    checkBatchClipGain();
    checkBatchAudioTranspose();
    checkBatchAudioSlip();
    checkRepeatClips();
    checkBatchCrossfade();
}
} // namespace studio
