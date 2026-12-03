#include "../Source/Model/BeatMapping.h"
#include "../Source/Model/Conductor.h"
#include "../Source/Model/MidiFiles.h"
#include "../Source/Model/MidiExpression.h"
#include "../Source/Engine/Render.h"
#include <array>
#include <cmath>
#include <filesystem>
#include <stdexcept>

namespace studio
{
namespace
{
using namespace juce;
void check(bool ok, const String &reason)
{
    if (!ok)
        throw std::runtime_error(("Beat mapping: " + reason).toStdString());
}
void expect(Result r)
{
    check(r.wasOk(), r.getErrorMessage());
}
MemoryBlock bytes(const File &f)
{
    MemoryBlock b;
    check(f.loadFileAsData(b), "Cannot read fixture recording");
    return b;
}
constexpr double hz = 48000, firstBeat = 4, lastBeat = 20, leadIn = .125;
constexpr int missing = 7;
using Beats = std::array<double, 17>;
struct Example
{
    Session s;
    Beats performed{};
};
Example fixture(const File &folder, double performedBpm = 0, double initialTempo = 120)
{
    Example ex;
    auto &s = ex.s;
    s.folder = folder;
    s.name = "Window Seat - source performance";
    s.bpm = 112;
    s.bars = 8;
    s.master = .84f;
    // The selected passage starts and ends inside an existing ramp, a more demanding splice
    // than fitting an isolated four-beat loop on an otherwise constant clock.
    s.tempos = {{0, 112, true}, {24, 136, false}, {28, 110, false}};
    if (performedBpm > 0)
    {
        s.bpm = initialTempo;
        s.bars = 12;
        s.tempos = {{36, initialTempo, true}, {44, 142, false}};
        s.name = "Window Seat - counted performance";
    }
    const ConductorMap map(s);
    const int driftMs[] = {0, 22, 58, 83, 105, 122, 96, 70, 48, 19, -28, -71, -95, -78, -42, -15, 0};
    for (int i = 0; i <= 16; ++i)
        ex.performed[(size_t)i] =
            (performedBpm > 0 ? i * 60. / performedBpm : map.secondsBetween(firstBeat, firstBeat + i)) +
            .001 * driftMs[i];
    const auto f = folder.getChildFile("Sources/Recordings/Window Seat - mallet and brush.wav");
    AudioBuffer<float> audio(2, (int)std::ceil((leadIn + ex.performed.back() + .2) * hz));
    audio.clear();
    Clip score;
    score.beat = firstBeat;
    score.length = performedBpm > 0 ? map.beatAfterSeconds(firstBeat, ex.performed.back()) - firstBeat : 16.;
    score.name = "Mallet performance";
    constexpr int pitches[]{62, 65, 69, 72, 70, 69, 65, 62, 67, 70, 74, 72, 69, 65, 64, 62};
    Random noise(718393);
    auto play = [&](double seconds, int pitch, bool brush, int count)
    {
        const int start = (int)std::llround((leadIn + seconds) * hz);
        const int duration = (int)(hz * (brush ? .055 : .215));
        const double fundamental = MidiMessage::getMidiNoteInHertz(pitch);
        const double pan = brush ? .63 : (count % 2 ? .19 : -.22);
        double prior = 0;
        for (int i = 0; i < duration && start + i < audio.getNumSamples(); ++i)
        {
            const double t = i / hz;
            const double random = noise.nextDouble() * 2. - 1.;
            const double attack = .32 * (random - prior * .72) * std::exp(-t * 560.);
            const double wood = (std::sin(MathConstants<double>::twoPi * fundamental * t) +
                                 .34 * std::sin(MathConstants<double>::twoPi * fundamental * 2.76 * t)) *
                                std::exp(-t * 30.);
            const double kick =
                (count % 4) == 0
                    ? std::sin(MathConstants<double>::twoPi * (53. * t + 1.1 * (1. - std::exp(-t * 48.)))) *
                          std::exp(-t * 28.)
                    : 0;
            const double v =
                (brush ? .045 * ((random - prior) * .7 + std::sin(t * 26000) * .15) * std::exp(-t * 100.)
                       : .34 * (wood + kick * .6 + attack)) *
                (1. - std::exp(-t * 5300.));
            audio.addSample(0, start + i, (float)(v * (1. - pan * .3)));
            audio.addSample(1, start + i, (float)(v * (1. + pan * .3)));
            prior = random;
        }
        const auto q = map.beatAfterSeconds(firstBeat, seconds) - firstBeat;
        score.notes.push_back(
            {brush ? 42 : pitch, q, brush ? .08 : .29f, brush ? .21f : .84f, brush ? 10 : 3});
        if (!brush && count % 4 == 0)
            score.notes.push_back({pitch + 7, q + .012, .24f, .58f, 3});
    };
    for (int beat = 0; beat < 16; ++beat)
    {
        if (beat != missing)
            play(ex.performed[(size_t)beat], pitches[beat], false, beat);
        if (beat % 2 == 0 || beat == 11)
            play(ex.performed[(size_t)beat] +
                     .57 * (ex.performed[(size_t)beat + 1] - ex.performed[(size_t)beat]),
                 42, true, beat);
    }
    score.controls = {{MidiControlType::pitchBend, 3, 0, 9300, 2.15}, {MidiControlType::cc, 3, 1, 84, 9.75}};
    auto writer = openWav(f, hz, 2, 24);
    check(writer && writer->writeFromAudioSampleBuffer(audio, 0, audio.getNumSamples()) && writer->flush(),
          "Cannot collect the stereo reference");
    writer.reset();
    auto rhythm = makeTrack("audio", "Window Seat", 0);
    rhythm.gain = .88f;
    Clip c;
    c.name = "Window Seat - mallet and brush";
    c.file = f.getRelativePathFrom(folder).replaceCharacter('\\', '/');
    c.offset = leadIn;
    c.beat = firstBeat;
    c.length = score.length;
    rhythm.clips = {c};
    auto midi = makeTrack("midi", "Mallet notes", 1);
    midi.instrument = "synth";
    midi.mute = true;
    midi.clips = {score};
    auto locked = makeTrack("audio", "Wall-time cue", 2);
    locked.mute = true;
    c.id = Uuid().toString();
    c.beat = 8.125;
    c.length = 3.375;
    c.timeLocked = true;
    c.name = "Locked cue";
    locked.clips = {c};
    s.tracks = {rhythm, midi, locked};
    return ex;
}

void checkTriggerPhrase(const Session& original)
{
    beatmap::Analysis review;
    expect(beatmap::analyseTriggers(original, 0, 0, review));
    const ConductorMap clock(original);
    const auto source = original.folder.getChildFile(original.tracks.front().clips.front().file);
    const auto retained = bytes(source);
    check(review.markers.size() >= 18 && review.markers.size() == review.candidates.size() &&
              review.sourceBeats == Range<double>(firstBeat, lastBeat) &&
              std::all_of(review.markers.begin(), review.markers.end(), [](const auto& row) {
                  return row.enabled && row.origin == beatmap::Origin::detected;
              }),
          "Trigger review lost actual attacks or introduced synthetic grid rows.");
    const auto firstAccent = review.candidates[size_t(review.markers.front().candidate)].strength;
    expect(beatmap::setTriggerMarker(original, review, 0, 0.));
    check(review.candidates[size_t(review.markers.front().candidate)].strength == firstAccent &&
              review.markers.front().seconds == 0. &&
              beatmap::setTriggerMarker(original, review, 0, review.markers[1].seconds).failed(),
          "Moving the first attack crossed a neighbor or lost its original accent.");
    int manual = -1;
    expect(beatmap::addTriggerMarker(original, review, review.markers[1].seconds * .02, manual));
    check(manual == 1 && review.markers[1].origin == beatmap::Origin::manual &&
              beatmap::addTriggerMarker(original, review, review.markers[1].seconds, manual).failed(),
          "A manual trigger was duplicated or lost its exact position.");
    expect(beatmap::addTriggerMarker(original, review, review.duration - .002, manual));
    const auto last = int(review.markers.size()) - 1;
    check(manual == last &&
              beatmap::setTriggerMarker(original, review, last, review.duration).failed(),
          "A manually added final trigger could escape the original end.");
    review.markers[4].enabled = false;
    auto current = original;
    auto destination = makeTrack("midi", "Meridian target", int(current.tracks.size()));
    destination.instrument = "meridian";
    current.tracks.push_back(destination);
    beatmap::TriggerOptions options{destination.id, "Reviewed mallet triggers", 43, 180.};
    beatmap::TriggerPlacement placement;
    auto changed = current;
    changed.tracks.front().clips.front().gain.trimDb -= 3.f;
    auto forged = review;
    forged.markers[3].seconds += .001;
    auto overlapping = current;
    overlapping.tracks.back().clips.push_back(original.tracks[1].clips.front());
    auto wrongTarget = options;
    wrongTarget.trackId = original.tracks.front().id;
    check(beatmap::insertReviewedTriggers(changed, review, options, placement).failed() &&
              beatmap::insertReviewedTriggers(current, forged, options, placement).failed() &&
              beatmap::insertReviewedTriggers(overlapping, review, options, placement).failed() &&
              beatmap::insertReviewedTriggers(current, review, wrongTarget, placement).failed() &&
              beatmap::insertReviewedTriggers(current, review, options, placement, [] { return true; }).failed() &&
              current.tracks.back().clips.empty() && placement.track == -1,
          "Stale, forged, overlapping, canceled or non-MIDI destination partially edited the arrangement.");
    int work = 0;
    beatmap::Analysis untouched;
    untouched.name = "Unchanged";
    check(beatmap::analyseTriggers(current, 0, 0, untouched, [&] { return ++work >= 3; }).failed() &&
              untouched.name == "Unchanged", "Canceled detection published an incomplete trigger review.");
    expect(beatmap::insertReviewedTriggers(current, review, options, placement));
    const auto& phrase = current.tracks[size_t(placement.track)].clips[size_t(placement.clip)];
    check(placement.track == int(current.tracks.size()) - 1 && placement.clip == 0 &&
              phrase.beat == firstBeat && phrase.length == lastBeat - firstBeat &&
              phrase.name == options.name && phrase.file.isEmpty() && phrase.notes.size() + 1 == review.markers.size() &&
              current.tracks[0].clips.front().id == original.tracks[0].clips.front().id && bytes(source) == retained,
          "Trigger placement replaced source audio or added an incorrect MIDI region.");
    size_t n = 0;
    for (const auto& marker : review.markers)
    {
        if (!marker.enabled) continue;
        const auto& note = phrase.notes[n];
        const auto on = clock.secondsBetween(phrase.beat, phrase.beat + note.beat);
        const auto off = clock.secondsBetween(phrase.beat, phrase.beat + note.beat + note.length);
        const auto maximum = n + 1 < phrase.notes.size()
            ? clock.secondsBetween(phrase.beat, phrase.beat + phrase.notes[n + 1].beat) : review.duration;
        const auto strength = marker.candidate < 0 ? 100.f / 127.f : review.candidates[size_t(marker.candidate)].strength;
        const auto velocity = float(jlimit(1, 127, roundToInt(strength * 127.f))) / 127.f;
        check(note.pitch == options.midiNote && note.length > 0. && note.velocity == velocity &&
                  std::abs(on - marker.seconds) < 1.e-9 && std::abs(off - std::min(maximum, on + .18)) < 1.e-9 &&
                  (n + 1 == phrase.notes.size() || note.beat + note.length <= phrase.notes[n + 1].beat),
              "MIDI triggers changed the attack timing, accent or gate during a tempo ramp.");
        ++n;
    }
}

void checkPreciseTriggerGates(const Session& original)
{
    Session project;
    project.folder = original.folder;
    project.bpm = 120.;
    auto reference = original.tracks.front();
    reference.clips.front().beat = .1;
    reference.clips.front().length = .5;
    auto destination = makeTrack("midi", "Trigger pad", 1);
    project.tracks = {std::move(reference), destination};

    beatmap::Analysis review;
    expect(beatmap::analyseTriggers(project, 0, 0, review));
    for (auto& hit : review.markers) hit.enabled = false;
    int inserted = -1;
    expect(beatmap::addTriggerMarker(project, review, .0018, inserted));
    expect(beatmap::addTriggerMarker(project, review, .0671, inserted));
    beatmap::TriggerOptions options{destination.id, "Exact trigger gates", 36, 90.};
    beatmap::TriggerPlacement placement;
    auto sustained = project;
    expect(beatmap::insertReviewedTriggers(sustained, review, options, placement));
    const auto checkOrder = [](const Session& song)
    {
        MidiTimeline playback;
        playback.build(song.tracks.back().clips);
        const auto& events = playback.events();
        check(events.size() == 4 && events[1].message.isNoteOff() && events[2].message.isNoteOn() &&
                  events[1].beat <= events[2].beat,
              "A repeated trigger at a fractional clip position played before the previous note-off.");
    };
    checkOrder(sustained);
    const auto repeatedFile = project.folder.getChildFile("Repeated trigger gates.undercut");
    expect(saveSessionSnapshot(sustained, repeatedFile));
    Session repeated;
    expect(loadSession(repeatedFile, repeated));
    checkOrder(repeated);

    options.gateMilliseconds = .1;
    expect(beatmap::insertReviewedTriggers(project, review, options, placement));
    const auto& phrase = project.tracks.back().clips.front();
    Clip shortClip;
    shortClip.beat = 1.;
    shortClip.length = phrase.notes.front().length;
    shortClip.notes = {phrase.notes.front()};
    shortClip.notes.front().beat = 0.;
    const auto reviewedGate = phrase.notes.front().length;
    project.tracks.back().clips.push_back(shortClip);
    const auto file = project.folder.getChildFile("Exact trigger gates.undercut");
    expect(saveSessionSnapshot(project, file));
    Session reopened;
    expect(loadSession(file, reopened));
    const auto& clips = reopened.tracks.back().clips;
    check(clips.size() == 2 && reviewedGate > 0. && reviewedGate < .001 &&
              std::abs(clips.front().notes.front().length - reviewedGate) < 1.e-15 &&
              std::abs(clips.back().length - shortClip.length) < 1.e-15,
          "A short MIDI trigger or clip changed duration after save and reopen.");
}

void run(const File &folder, bool publishEvidence)
{
    expect(createLayout(folder));
    auto ex = fixture(folder);
    const auto &s = ex.s;
    const auto source = folder.getChildFile(s.tracks[0].clips[0].file);
    const auto originalBytes = bytes(source);
    checkTriggerPhrase(s);
    checkPreciseTriggerGates(s);
    const ConductorMap old(s);
    for (int track : {0, 1})
    {
        beatmap::Analysis a;
        expect(beatmap::analyse(s, track, 0, 1., a));
        check(a.markers.size() == 17 && a.candidates.size() >= 16 && a.extra >= 4,
              "Detected/extracted pulse inventory is incomplete");
        check(a.markers[(size_t)missing].origin == beatmap::Origin::inferred &&
                  !a.markers[(size_t)missing].enabled,
              "The omitted mallet pulse was fabricated");
        int matched = 0;
        for (size_t i = 1; i + 1 < a.markers.size(); ++i)
            if ((int)i != missing)
            {
                const auto &m = a.markers[i];
                check(m.origin == beatmap::Origin::detected && m.enabled,
                      "Lost performed pulse " + String((int)i));
                check(m.confidence >= 0 && m.confidence <= 1, "Invalid relative confidence");
                check(std::abs(m.seconds - ex.performed[i]) < (track ? 1.e-8 : .012),
                      "Transient assigned to the wrong performed pulse " + String((int)i));
                ++matched;
            }
        check(matched == 14, "Unexpected number of scored pulse matches");
        const auto oldSeconds = a.markers[(size_t)missing].seconds;
        check(beatmap::setMarker(a, missing, a.duration + 1.).failed() &&
                  a.markers[(size_t)missing].seconds == oldSeconds,
              "Invalid tap changed the selected pulse");
        expect(beatmap::setMarker(a, missing, ex.performed[(size_t)missing]));
        beatmap::Fit fit;
        expect(beatmap::preview(s, a, fit));
        check(fit.used == 15 && fit.originalRmsMs > 45. && fit.rmsMs < 1.e-6 && fit.maxMs < 1.e-6,
              "Fitted clock does not map its pulse measurements accurately");
        auto edited = s;
        const auto oldNotes = edited.tracks[1].clips[0].notes;
        const auto controls = edited.tracks[1].clips[0].controls;
        expect(beatmap::apply(edited, a));
        const ConductorMap fitted(edited);
        double truth = 0, truthMax = 0;
        for (int i = 1; i < 16; ++i)
        {
            const double err =
                1000. * (fitted.secondsBetween(firstBeat, firstBeat + i) - ex.performed[(size_t)i]);
            truth += err * err;
            truthMax = std::max(truthMax, std::abs(err));
        }
        truth = std::sqrt(truth / 15.);
        check(truthMax < (track ? 1.e-6 : 12.), "Rendered clock differs from fixture timing");
        for (double q : {0., 1., 3.99, 20., 20.01, 22., 26., 30.})
            check(std::abs(fitted.tempoAt(q) - old.tempoAt(q)) < 1.e-8 &&
                      std::abs(fitted.beatToSeconds(q) - old.beatToSeconds(q)) < 1.e-8,
                  "Fitting changed the enclosing ramp or downstream wall clock");
        for (int edge : {0, 1})
        {
            auto &a0 = s.tracks[2].clips[0];
            auto &a1 = edited.tracks[2].clips[0];
            check(std::abs(old.beatToSeconds(a0.beat + edge * a0.length) -
                           fitted.beatToSeconds(a1.beat + edge * a1.length)) < 1.e-9,
                  "Time-locked cue moved");
        }
        if (track == 1)
        {
            const auto &midi = edited.tracks[1].clips[0];
            for (size_t i = 0; i < oldNotes.size(); ++i)
            {
                const auto &was = oldNotes[i];
                const auto &is = midi.notes[i];
                check(was.pitch == is.pitch && was.channel == is.channel && was.velocity == is.velocity &&
                          std::abs(old.beatToSeconds(firstBeat + was.beat) -
                                   fitted.beatToSeconds(firstBeat + is.beat)) < 1.e-9 &&
                          std::abs(old.beatToSeconds(firstBeat + was.beat + was.length) -
                                   fitted.beatToSeconds(firstBeat + is.beat + is.length)) < 1.e-9,
                      "Reference MIDI notes changed physical timing");
            }
            for (size_t i = 0; i < controls.size(); ++i)
                check(std::abs(old.beatToSeconds(firstBeat + controls[i].beat) -
                               fitted.beatToSeconds(firstBeat + midi.controls[i].beat)) < 1.e-9,
                      "Reference expression timing changed");
        }
        auto stale = s;
        stale.tracks[(size_t)track].clips[0].offset += .1;
        check(beatmap::apply(stale, a).failed() && stale.tempos.size() == s.tempos.size(),
              "A stale analysis changed the project clock");
        if (publishEvidence)
        {
            const String type = track ? "MIDI" : "Audio";
            String report = "project_beat,origin,confidence,measured_seconds,ground_truth_seconds,prior_"
                            "clock_error_ms,fitted_clock_error_vs_truth_ms\n";
            for (size_t i = 0; i < a.markers.size(); ++i)
            {
                const auto &m = a.markers[i];
                const String sourceType = m.origin == beatmap::Origin::boundary   ? "boundary"
                                          : m.origin == beatmap::Origin::manual   ? "manual"
                                          : m.origin == beatmap::Origin::inferred ? "inferred"
                                                                                  : "detected";
                report += String(m.beat, 4) + "," + sourceType + "," + String(m.confidence, 5) + "," +
                          String(m.seconds, 9) + "," + String(ex.performed[i], 9) + "," +
                          String(1000. * (old.secondsBetween(firstBeat, m.beat) - ex.performed[i]), 6) + "," +
                          String(1000. * (fitted.secondsBetween(firstBeat, m.beat) - ex.performed[i]), 6) +
                          "\n";
            }
            check(folder.getChildFile(type + " pulse residuals.csv").replaceWithText(report),
                  "Cannot write evidence");
            String summary = type + " source: " + String(matched) + " measured interior pulses, " +
                             String(a.missing) + " missing, " + String(a.extra) +
                             " extra candidates; one explicit tap at beat 11. Original vs measured RMS " +
                             String(fit.originalRmsMs, 4) + " ms; fitted vs measured " +
                             String(fit.rmsMs, 7) + " ms; fitted vs independent source timestamps RMS " +
                             String(truth, 4) + " ms, max " + String(truthMax, 4) + " ms.\n";
            check(folder.getChildFile(type + " timing.txt").replaceWithText(summary),
                  "Cannot write evidence summary");
            edited.name = "Window Seat - " + type + " fit";
            edited.manifestName = edited.name + ".undercut";
            expect(saveSession(edited));
        }
        auto empty = a;
        for (size_t i = 1; i + 1 < empty.markers.size(); ++i)
            empty.markers[i].enabled = false;
        check(beatmap::preview(s, empty, fit).failed(), "An empty interior fit was applied");
    }
    check(bytes(source) == originalBytes, "Beat mapping wrote to the reference recording");
    beatmap::Analysis untouched;
    untouched.name = "Unchanged";
    int checks = 0;
    check(beatmap::analyse(s, 0, 0, 1., untouched, [&] { return ++checks >= 3; }).failed() &&
              untouched.name == "Unchanged",
          "Cancellation published a partial analysis");
    // A steady bass tone contains many waveform peaks but no interior beat attacks.
    auto ambiguous = s;
    auto &held = ambiguous.tracks[0].clips[0];
    held.beat = 0;
    held.length = 4;
    held.offset = 0;
    held.file = "Sources/Audio/Held tone.wav";
    const auto toneFile = folder.getChildFile(held.file);
    {
        auto writer = openWav(toneFile, hz, 2, 24);
        AudioBuffer<float> tone(2, (int)hz * 3);
        for (int i = 0; i < tone.getNumSamples(); ++i)
            for (int ch = 0; ch < 2; ++ch)
                tone.setSample(ch, i, float(.35 * std::sin(2 * MathConstants<double>::pi * 41 * i / hz)));
        check(writer && writer->writeFromAudioSampleBuffer(tone, 0, tone.getNumSamples()),
              "Cannot create ambiguous-tone fixture");
    }
    beatmap::Analysis heldMap;
    expect(beatmap::analyse(ambiguous, 0, 0, 1., heldMap));
    beatmap::Fit manual;
    check(heldMap.missing == 3 && heldMap.estimatedIntervals == 0 &&
              beatmap::preview(ambiguous, heldMap, manual).failed(),
          "Sustained waveform peaks were misidentified as measured beats");
    expect(beatmap::setMarker(heldMap, 1, .54));
    expect(beatmap::preview(ambiguous, heldMap, manual));
    if (publishEvidence)
    {
        expect(saveSession(s));
        toneFile.deleteFile();
    }
}
void counted(const File &folder, bool publish)
{
    constexpr double actual = 94.;
    constexpr int count = 16;
    for (double originalTempo : {120., 80.})
    {
        const auto dir = folder.getChildFile(originalTempo == 120 ? "Four bars - import at 120"
                                                                  : "Four bars - import at 80");
        expect(createLayout(dir));
        auto example = fixture(dir, actual, originalTempo);
        auto source = std::move(example.s);
        auto cue = makeTrack("midi", "Downstream score cue", 3);
        Clip outside;
        outside.beat = 31.;
        outside.length = 2;
        outside.notes = {{62, .375, .3, .7f}};
        cue.clips = {outside};
        source.tracks.push_back(cue);
        const auto &original = source.tracks[0].clips[0];
        auto origin = source.folder.getChildFile(original.file);
        const auto originalBytes = bytes(origin);
        const double sourceLength = original.length, duration = example.performed.back(),
                     end = firstBeat + count;
        const ConductorMap old(source);
        if (publish)
            expect(saveSession(source));
        for (int track : {0, 1})
        {
            auto s = source;
            const String label = track ? "MIDI" : "Audio";
            s.manifestName = label + " counted fit.undercut";
            expect(saveSession(s)); // Normal revision history and restore-as-copy act as durable undo.
            beatmap::Analysis a;
            expect(beatmap::analyse(s, track, 0, 1., a));
            const auto unchanged = a.beats;
            check(a.intervals == 0 && std::abs(unchanged.getLength() - sourceLength) < 1.e-12,
                  "Fixed span changed implicitly");
            check(!beatmap::setBeatCount(s, a, 1) && !beatmap::setBeatCount(s, a, 32769) &&
                      a.beats == unchanged,
                  "Invalid count edited the current analysis");
            expect(beatmap::setBeatCount(s, a, count));
            check(a.intervals == count && a.sourceBeats == unchanged &&
                      std::abs(a.beats.getLength() - count) < 1.e-12 && a.markers.size() == count + 1 &&
                      std::abs(a.duration - duration) < 1.e-9,
                  "Counted mode changed the wall range or lost the original span");
            String estimateDetail =
                "Count estimate " + String(a.estimatedIntervals) + " on " + label + "; strong attacks";
            for (auto pulse : a.candidates)
                estimateDetail += " " + String(pulse.seconds, 3) + "/" + String(pulse.strength, 2);
            check(a.estimatedIntervals == count, estimateDetail);
            beatmap::Analysis rebuilt;
            expect(beatmap::analyse(s, track, 0, 1., count, rebuilt));
            check(rebuilt.markers.size() == a.markers.size() && rebuilt.missing == a.missing &&
                      rebuilt.extra == a.extra,
                  "Direct counted analysis and reinterpretation differ");
            auto reset = a;
            expect(beatmap::setBeatCount(s, reset, 0));
            check(reset.beats == unchanged && reset.intervals == 0,
                  "Restoring fixed-span mode retained the counted end");
            auto cancelled = a;
            check(beatmap::setBeatCount(s, cancelled, 12, [] { return true; }).failed() &&
                      cancelled.intervals == count && cancelled.beats == a.beats,
                  "Canceled count change leaked a partial grid");
            int detected = 0;
            for (size_t i = 1; i + 1 < a.markers.size(); ++i)
            {
                auto &m = a.markers[i];
                if (int(i) == missing)
                {
                    check(!m.enabled, "Missing physical attack fabricated from beat count");
                    continue;
                }
                check(m.enabled && std::abs(m.seconds - example.performed[i]) < (track ? 1.e-8 : .012),
                      "Counted grid missed the performed beat " + String((int)i));
                ++detected;
            }
            expect(beatmap::setMarker(a, missing, example.performed[missing]));
            beatmap::Fit fit;
            expect(beatmap::preview(s, a, fit));
            const double shift = duration - old.secondsBetween(firstBeat, end);
            check(std::abs(fit.meanBpm - actual) < 1.e-9 &&
                      std::abs(fit.downstreamShiftSeconds - shift) < 1.e-8,
                  "Counted preview has an incorrect average or downstream shift");
            auto manual = a;
            for (size_t i = 1; i + 1 < manual.markers.size(); ++i)
                manual.markers[i].enabled = false;
            beatmap::Fit uniform;
            expect(beatmap::preview(s, manual, uniform));
            check(uniform.used == 0 && std::abs(uniform.meanBpm - actual) < 1.e-9,
                  "Explicit count could not fit a pulse-less reference");
            expect(beatmap::apply(s, a));
            ConductorMap fitted(s);
            auto &clip = s.tracks[(size_t)track].clips[0];
            check(clip.beat == firstBeat && clip.length == count &&
                      std::abs(fitted.secondsBetween(clip.beat, clip.beat + clip.length) - duration) <
                          1.e-9 &&
                      std::abs(fitted.beatToSeconds(clip.beat) - old.beatToSeconds(firstBeat)) < 1.e-9,
                  "Reference source start/end moved");
            check(s.tracks.back().clips[0].beat == outside.beat &&
                      s.tracks.back().clips[0].notes[0].beat == outside.notes[0].beat,
                  "Ordinary downstream performance unexpectedly moved on the grid");
            for (double q : {0., 3., end, 28., 33., 37., 42., 48.})
            {
                const double offset = q < firstBeat ? 0. : shift;
                check(std::abs(fitted.beatToSeconds(q) - old.beatToSeconds(q) - offset) < 1.e-8 &&
                          std::abs(fitted.tempoAt(q) - old.tempoAt(q)) < 1.e-8,
                      "The conductor did not resume at the new score endpoint");
            }
            const auto &lock0 = source.tracks[2].clips[0];
            const auto &lock1 = s.tracks[2].clips[0];
            check(std::abs(old.beatToSeconds(lock0.beat) - fitted.beatToSeconds(lock1.beat)) < 1.e-9 &&
                      std::abs(old.beatToSeconds(lock0.beat + lock0.length) -
                               fitted.beatToSeconds(lock1.beat + lock1.length)) < 1.e-9,
                  "Counted fit moved a time-locked cue");
            if (!track)
            {
                AudioFormatManager formats;
                formats.registerBasicFormats();
                AudioPluginFormatManager processors;
                KnownPluginList known;
                constexpr int block = 311;
                RenderGraph before(source, formats, processors, known, hz, block, true, 0),
                    after(s, formats, processors, known, hz, block, true, 0);
                check(before.errors.isEmpty() && after.errors.isEmpty(),
                      "Cannot compare raw reference renders");
                const auto first = old.beatToFrame(firstBeat, hz),
                           last = old.beatToFrame(firstBeat + sourceLength, hz);
                AudioBuffer<float> a(2, block), b(2, block);
                for (auto position = first; position < last; position += block)
                {
                    int n = (int)std::min<std::int64_t>(block, last - position);
                    AudioBuffer<float> av(a.getArrayOfWritePointers(), 2, n),
                        bv(b.getArrayOfWritePointers(), 2, n);
                    before.render(av, position, n, true);
                    after.render(bv, position, n, true);
                    for (int channel = 0; channel < 2; ++channel)
                        check(std::memcmp(av.getReadPointer(channel), bv.getReadPointer(channel),
                                          sizeof(float) * (size_t)n) == 0,
                              "The counted recording failed to null against its original source rendering");
                }
            }
            if (track)
            {
                const auto &reference = source.tracks[1].clips[0];
                for (size_t i = 0; i < clip.notes.size(); ++i)
                {
                    const auto &orig = reference.notes[i];
                    const auto &note = clip.notes[i];
                    check(note.channel == orig.channel && note.pitch == orig.pitch &&
                              std::abs(old.beatToSeconds(firstBeat + orig.beat) -
                                       fitted.beatToSeconds(firstBeat + note.beat)) < 1.e-9 &&
                              std::abs(old.beatToSeconds(firstBeat + orig.beat + orig.length) -
                                       fitted.beatToSeconds(firstBeat + note.beat + note.length)) < 1.e-9,
                          "Counted MIDI changed physical note timing");
                }
                for (size_t i = 0; i < clip.controls.size(); ++i)
                    check(std::abs(old.beatToSeconds(firstBeat + reference.controls[i].beat) -
                                   fitted.beatToSeconds(firstBeat + clip.controls[i].beat)) < 1.e-9 &&
                              clip.controls[i].value == reference.controls[i].value,
                          "Counted MIDI changed expression performance");
            }
            expect(saveSession(s));
            Session reopened;
            expect(loadSession(sessionFile(s), reopened));
            check(reopened.tracks[(size_t)track].clips[0].length == count &&
                      std::abs(ConductorMap(reopened).secondsBetween(firstBeat, end) - duration) < 1.e-8,
                  "Counted fit was not recoverable after reopen");
            const auto versions = savedVersions(s);
            check(!versions.isEmpty(), "No undo version of previous project");
            Session undo;
            expect(restoreVersionAsCopy(s, versions.getFirst(), undo));
            check(std::abs(undo.tracks[(size_t)track].clips[0].length - sourceLength) < 1.e-9 &&
                      undo.bpm == source.bpm &&
                      std::abs(ConductorMap(undo).beatToSeconds(end) - old.beatToSeconds(end)) < 1.e-8,
                  "Restore lost the old count/clock");
            const auto smf = dir.getChildFile("Sources/MIDI/" + label + " counted passage.mid");
            if (track)
                expect(exportMidi(s, track, smf, Range<double>(firstBeat, end)));
            else
                expect(exportMidiConductor(s, smf, Range<double>(firstBeat, end)));
            Session back;
            back.folder = dir.getChildFile("MIDI reimport " + label);
            expect(createLayout(back.folder));
            expect(importMidiProject(back, smf));
            const ConductorMap midiClock(back);
            check(std::abs(midiClock.beatToSeconds(count) - duration) < 1.e-7,
                  "SMF restored the former span duration");
            if (track)
            {
                auto &notes = back.tracks[0].clips[0].notes;
                check(notes.size() == clip.notes.size(), "Counted SMF lost notes");
                double error = 0;
                const auto &originalClip = source.tracks[1].clips[0];
                for (const auto &n : notes)
                {
                    double nearest = std::numeric_limits<double>::infinity(), release = nearest;
                    for (const auto &ref : originalClip.notes)
                        if (ref.pitch == n.pitch && ref.channel == n.channel)
                        {
                            const double offset =
                                std::abs(midiClock.beatToSeconds(n.beat) -
                                         old.secondsBetween(firstBeat, firstBeat + ref.beat));
                            if (offset < nearest)
                            {
                                nearest = offset;
                                release = std::abs(
                                    midiClock.beatToSeconds(n.beat + n.length) -
                                    old.secondsBetween(firstBeat, firstBeat + ref.beat + ref.length));
                            }
                        }
                    error = std::max({error, nearest, release});
                }
                for (const auto &src : originalClip.controls)
                {
                    double best = std::numeric_limits<double>::infinity();
                    for (const auto &ctl : back.tracks[0].clips[0].controls)
                        if (ctl.type == src.type && ctl.number == src.number && ctl.channel == src.channel &&
                            ctl.value == src.value)
                            best =
                                std::min(best, std::abs(midiClock.beatToSeconds(ctl.beat) -
                                                        old.secondsBetween(firstBeat, firstBeat + src.beat)));
                    error = std::max(error, best);
                }
                check(error < .0009, "Counted SMF performance no longer lines up in seconds");
            }
            check(bytes(origin) == originalBytes, "Counted fit modified the original waveform");
            if (publish)
            {
                String evidence = label + " at " + String(originalTempo, 0) + " BPM. Source " +
                                  String(sourceLength, 9) + " quarters / " + String(duration, 9) +
                                  " s. Explicit " + String(count) + " intervals; suggested " +
                                  String(a.estimatedIntervals) + "; detected " + String(detected) +
                                  " interior attacks with one supplied tap. Mean " + String(fit.meanBpm, 6) +
                                  " BPM. Downstream elapsed shift " + String(fit.downstreamShiftSeconds, 9) +
                                  " s. Enabled-anchor RMS " + String(fit.rmsMs, 7) + " ms." +
                                  String::charToString(10);
                check(dir.getChildFile(label + " counted timing.txt").replaceWithText(evidence),
                      "Cannot save counted-fit report");
            }
        }
    }
}
} // namespace
void checkBeatMapping()
{
    const auto f = File(String::fromUTF8(std::filesystem::temp_directory_path().u8string().c_str()))
                       .getChildFile("Undercut-pulse-" + Uuid().toString());
    ScopeGuard clean{[&] { f.deleteRecursively(); }};
    run(f, false);
    counted(f.getChildFile("Counted"), false);
}
void measureBeatMapping(const File &fixtureDirectory)
{
    check(!fixtureDirectory.exists() ||
              (fixtureDirectory.isDirectory() &&
               fixtureDirectory.getNumberOfChildFiles(File::findFilesAndDirectories) == 0),
          "Use a new directory for the evidence fixture");
    run(fixtureDirectory, true);
}
void measureCountedBeatMapping(const File &dir)
{
    check(!dir.exists() ||
              (dir.isDirectory() && dir.getNumberOfChildFiles(File::findFilesAndDirectories) == 0),
          "Use a new counted-fit evidence directory");
    counted(dir, true);
}
} // namespace studio
