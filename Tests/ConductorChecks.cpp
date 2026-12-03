#include "../Source/Model/Conductor.h"
#include "../Source/Model/Timeline.h"
#include "../Source/Model/MidiFiles.h"
#include "../Source/AI/ScoreGuide.h"
#include "../Source/AI/Lyria.h"
#include <juce_audio_basics/juce_audio_basics.h>
#include <filesystem>
#include <stdexcept>

namespace studio
{
namespace
{
using namespace juce;
void expect(bool value, const String &what)
{
    if (!value)
        throw std::runtime_error(("Conductor: " + what).toStdString());
}
void ok(Result r)
{
    expect(r.wasOk(), r.getErrorMessage());
}
void near(double value, double wanted, double margin, String what)
{
    expect(std::abs(value - wanted) <= margin,
           what + " measured " + String(value, 12) + " expected " + String(wanted, 12));
}
struct Sandbox
{
    File folder = File(String::fromUTF8(std::filesystem::temp_directory_path().u8string().c_str()))
                      .getChildFile("Undercut-clock-" + Uuid().toString());
    Sandbox()
    {
        ok(createLayout(folder));
    }
    ~Sandbox()
    {
        folder.deleteRecursively();
    }
};
Session score(File folder)
{
    Session s;
    s.folder = folder;
    s.name = "Moving clock";
    s.bpm = 90;
    s.bars = 9;
    s.tempos = {{0, 90, true}, {8, 150, false}, {12, 72, true}, {19.5, 96, false}, {27, 108, false}};
    s.meters = {{1, 7, 8, 1.}, {3, 3, 4}, {5, 5, 8}};
    auto t = makeTrack("midi", "Pulse", 0);
    Clip c;
    c.beat = 0;
    c.length = 28;
    c.name = "Part";
    for (int i = 0; i < 112; ++i)
        c.notes.push_back({60 + (i % 9), i * .25, .145, .7f, 2, .42f});
    t.clips.push_back(c);
    s.tracks.push_back(t);
    return s;
}
// Analytic references assembled independently of ConductorMap's segment/prefix implementation.
double seconds(double b)
{
    constexpr double first = 60. / 7.5;
    const double t8 = first * std::log(150. / 90.);
    if (b < 0)
        return 60. * b / 90.;
    if (b <= 8)
        return first * std::log((90. + 7.5 * b) / 90.);
    if (b <= 12)
        return t8 + (b - 8) * .4;
    const double t12 = t8 + 1.6, step = 24. / 7.5;
    if (b <= 19.5)
        return t12 + (60. / step) * std::log((72. + step * (b - 12)) / 72.);
    const double t19 = t12 + (60. / step) * std::log(96. / 72.);
    if (b <= 27)
        return t19 + (b - 19.5) * .625;
    return t19 + 7.5 * .625 + (b - 27) * 60. / 108.;
}
void clockChecks(const Session &s)
{
    ConductorMap map(s);
    for (int i = -96; i < 3072; ++i)
    {
        const double b = i / 96., t = seconds(b);
        near(map.beatToSeconds(b), t, 9.e-14, "Forward clock");
        near(map.secondsToBeat(t), b, 5.e-13, "Inverse clock");
        for (double rate : {44100., 48000., 96000., 192000.})
        {
            const auto frame = map.beatToFrame(b, rate);
            near(double(frame), t * rate, .50000001, "Sample map");
            near(map.beatToSeconds(map.frameToBeat(frame, rate)), frame / rate, 8.e-14, "Frame roundtrip");
        }
    }
    const double bars[]{0, 1, 4.5, 8, 11, 14, 16.5, 19, 21.5, 24};
    for (int i = 0; i < 10; ++i)
    {
        near(map.barStart(i), bars[i], 0, "Meter prefix");
        expect(map.barAt(bars[i]) == i && map.barsForEnd(bars[i]) == std::max(1, i), "Bar boundary indexing");
        if (i > 0)
            expect(map.barAt(bars[i] - 1.e-7) == i - 1, "Early bar rollover");
    }
    near(map.barLengthAt(.5), 1, 0, "Pickup length");
    expect(timeline::musicalPosition(2.25, map) == "2.3.240", "Denominator-beat clock");
    expect(timeline::parseMusicalPosition("2.3.240", map) == 2.25 &&
               !timeline::parseMusicalPosition("1.2.0", map) &&
               !timeline::parseMusicalPosition("2.8.000", map),
           "Numeric meter position");
    auto grid = s;
    grid.snapGrid = 4;
    near(timeline::snap(grid, 3., false, map), 4.5, 0, "Whole-bar snap");
    grid.snapGrid = 2;
    near(timeline::snap(grid, 3.9, false, map), 4.5, 0, "Partial final grid snap");
    expect(map.isRampingAt(7.5) && !map.isRampingAt(8) && std::isinf(map.nextTempoBeat(27)),
           "Transition boundaries");
    auto tiny = s;
    tiny.tempos = {{0, 90, true}, {1000, 90.000000001, false}};
    ConductorMap slow(tiny);
    near(slow.secondsToBeat(slow.beatToSeconds(585)), 585, 1.e-10, "Near-flat ramp inverse");
    auto reversed = s;
    std::swap(reversed.tempos[1], reversed.tempos[2]);
    expect(validateConductor(reversed).failed(), "Unsorted tempo accepted");
}
MidiFile readMidi(const File &f)
{
    FileInputStream input(f);
    MidiFile file;
    expect(input.openedOk() && file.readFrom(input, false), "MIDI decode");
    return file;
}
void saveMidi(const File &f, const MidiMessageSequence &seq, int ppq, bool smpte = false)
{
    MidiFile file;
    if (smpte)
        file.setSmpteTimeFormat(25, 40);
    else
        file.setTicksPerQuarterNote(ppq);
    file.addTrack(seq);
    auto o = f.createOutputStream();
    expect(o && file.writeTo(*o, 0), "MIDI fixture write");
}
void sourceDurations(Session s)
{
    auto dir = s.folder.getChildFile("Sources/Generations/measured-take");
    ok(dir.createDirectory());
    auto wav = dir.getChildFile("source.wav");
    constexpr int frames = 96000;
    AudioBuffer<float> audio(1, frames);
    audio.clear();
    std::unique_ptr<OutputStream> stream = wav.createOutputStream();
    auto writer = WavAudioFormat().createWriterFor(
        stream, AudioFormatWriterOptions().withSampleRate(48000).withNumChannels(1).withBitsPerSample(24));
    expect(writer && writer->writeFromAudioSampleBuffer(audio, 0, frames), "Audio reference write failed");
    writer.reset();
    const ConductorMap clock(s);
    ok(importAudio(s, wav, -1, 3.5));
    auto &imported = s.tracks.back().clips.front();
    near(clock.secondsBetween(imported.beat, imported.beat + imported.length), 2., 1.e-12,
         "Imported source natural duration on ramp");
    lyria::Take take;
    take.audio = wav;
    take.duration = 2.;
    take.directory = dir;
    take.brief.title = "Local timing fixture";
    int result = -1;
    const auto target = int(s.tracks.size()) - 1;
    imported.beat = 12.4;
    imported.length = 8;
    imported.timeLocked = true;
    const auto id = imported.id;
    ok(lyria::place(s, take, 0, target, 0, result));
    const auto &replaced = s.tracks[size_t(result)].clips[0];
    expect(replaced.id == id && replaced.timeLocked, "Replacement lost clip identity or time lock");
    near(clock.secondsBetween(replaced.beat, replaced.beat + replaced.length), 2., 1.e-12,
         "Generated replacement used the transport tempo instead of its destination");
    ok(lyria::place(s, take, 5., -1, -1, result, 1.25));
    near(s.tracks[size_t(result)].clips[0].length, 1.25, 0, "Loop-trimmed generated take");
}

// Integrate only standard FF 51 steps, deliberately ignoring Undercut's optional exact-map text.
void interchange(Session s)
{
    const ConductorMap clock(s);
    for (auto range : {Range<double>{0, 28}, Range<double>{2.25, 18.875}})
    {
        auto path = s.folder.getNonexistentChildFile("Score", ".mid");
        ok(exportMidi(s, 0, path, range));
        auto file = readMidi(path);
        int ppq = file.getTimeFormat(), stepCount = 0, noteCount = 0;
        double elapsed = 0, lastTick = 0, us = 500000, worst = 0;
        for (auto *ev : *file.getTrack(0))
        {
            const auto &m = ev->message;
            const double tick = m.getTimeStamp();
            elapsed += (tick - lastTick) * us / (1.e6 * ppq);
            lastTick = tick;
            const double wanted = seconds(range.getStart() + tick / ppq) - seconds(range.getStart());
            worst = std::max(worst, std::abs(elapsed - wanted));
            if (m.isTempoMetaEvent())
            {
                us = m.getTempoSecondsPerQuarterNote() * 1.e6;
                ++stepCount;
            }
            if (m.isNoteOn())
                ++noteCount;
        }
        expect(stepCount > 20 && noteCount > 40 && worst < .00020,
               "Portable tempo integration error " + String(worst * 1000, 6) + " ms");
        Session imported;
        imported.folder = s.folder;
        ok(importMidiProject(imported, path));
        ConductorMap restored(imported);
        for (int i = 0; i <= 1000; ++i)
        {
            const auto b = range.getLength() * i / 1000.;
            near(restored.beatToSeconds(b), seconds(range.getStart() + b) - seconds(range.getStart()), 1.e-10,
                 "Exact ramp recovery");
        }
        expect(imported.tracks.size() == 1 && !imported.tracks.front().clips.front().notes.empty() &&
                   restored.isRampingAt(0),
               "Lost mapped performance");
        if (range.getStart() > 0)
            near(restored.barStart(1), 4.5 - range.getStart(), 1.e-12, "Cropped first partial measure");
        MidiMessageSequence changed;
        bool replaced = false;
        for (const auto *ev : *file.getTrack(0))
        {
            auto m = ev->message;
            if (!replaced && m.isTempoMetaEvent())
            {
                auto edit = MidiMessage::tempoMetaEvent(750000);
                edit.setTimeStamp(m.getTimeStamp());
                m = edit;
                replaced = true;
            }
            changed.addEvent(m);
        }
        auto edited = s.folder.getNonexistentChildFile("Edited clock", ".mid");
        saveMidi(edited, changed, ppq);
        Session other;
        other.folder = s.folder;
        ok(importMidiConductor(other, edited));
        ConductorMap changedMap(other);
        expect(changedMap.tempoAt(0) == 80. && !changedMap.isRampingAt(0),
               "Stale native curve overrode external FF 51 edit");
    }
    MidiMessageSequence sec;
    auto tempo = MidiMessage::tempoMetaEvent(1000000);
    sec.addEvent(tempo, 0);
    sec.addEvent(MidiMessage::tempoMetaEvent(500000), 1000);
    sec.addEvent(MidiMessage::timeSignatureMetaEvent(7, 8), 1750);
    sec.addEvent(MidiMessage::noteOn(3, 66, .8f), 1250);
    sec.addEvent(MidiMessage::noteOff(3, 66, .4f), 1900);
    auto smpte = s.folder.getChildFile("Timecode.mid");
    saveMidi(smpte, sec, 0, true);
    Session byClock;
    byClock.folder = s.folder;
    ok(importMidiProject(byClock, smpte));
    ConductorMap sc(byClock);
    const auto &n = byClock.tracks.front().clips.front().notes.front();
    near(sc.beatToSeconds(n.beat), 1.25, 1.e-12, "SMPTE onset");
    near(sc.beatToSeconds(n.beat + n.length), 1.9, 1.e-12, "SMPTE release");
    near(sc.beatToSeconds(sc.barStart(1)), 1.75, 1.e-12, "Off-bar SMPTE meter");
    Session fixed = s;
    fixed.tracks.clear();
    ok(importMidi(fixed, smpte, 4.));
    const auto &note = fixed.tracks.front().clips.front().notes.front();
    near(clock.secondsBetween(4, 4 + note.beat), 1.25, 1.e-12, "SMPTE placement against destination ramp");
}
} // namespace
void checkConductor()
{
    Sandbox temp;
    auto s = score(temp.folder);
    clockChecks(s);
    ok(saveSession(s));
    Session reopened;
    ok(loadSession(sessionFile(s), reopened));
    clockChecks(reopened);
    interchange(s);
    sourceDurations(s);
    auto guide = lyria::scoreGuide(s, 0, 0, false);
    expect(guide.contains("ramp 90 to 150 BPM") && guide.contains("7/8 at beat 1") &&
               guide.contains("3/4 at beat 8"),
           "MIDI score guide omitted conductor facts: " + guide);
    auto locked = makeTrack("audio", "Voiceover", 1);
    Clip c;
    c.beat = 3;
    c.length = 8;
    c.timeLocked = true;
    locked.clips.push_back(c);
    s.tracks.push_back(locked);
    const ConductorMap original(s);
    s.bpm = 108;
    s.tempos.clear();
    s.meters.clear();
    reprojectTimeLockedClips(s, original);
    auto &projected = s.tracks.back().clips.front();
    ConductorMap next(s);
    near(next.beatToSeconds(projected.beat), original.beatToSeconds(3), 2.e-14, "Absolute audio start");
    near(next.secondsBetween(projected.beat, projected.beat + projected.length),
         original.secondsBetween(3, 11), 2.e-14, "Absolute audio window");
    near(s.tracks[0].clips[0].beat, 0., 0., "Score-anchored region moved");
}
} // namespace studio
