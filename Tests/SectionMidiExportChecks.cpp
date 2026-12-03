#include "../Source/Model/Conductor.h"
#include "../Source/Model/MidiComp.h"
#include "../Source/Model/MidiFiles.h"
#include <filesystem>
#include <juce_audio_basics/juce_audio_basics.h>
#include <juce_cryptography/juce_cryptography.h>
#include <stdexcept>

namespace studio
{
namespace
{
using namespace juce;
void check(bool passed, const String &why)
{
    if (!passed)
        throw std::runtime_error(("Arrangement SMF: " + why).toStdString());
}
void ok(Result r) { check(r.wasOk(), r.getErrorMessage()); }
MidiFile read(const File &source, int kind)
{
    MidiFile out;
    int seen = -1;
    FileInputStream in(source);
    check(in.openedOk() && out.readFrom(in, false, &seen) && seen == kind, "SMF type or structure");
    return out;
}
template <class Predicate> bool has(const MidiMessageSequence &track, int64 tick, Predicate test)
{
    for (auto *e : track)
        if (int64(e->message.getTimeStamp()) == tick && test(e->message))
            return true;
    return false;
}
bool marker(const MidiMessage &m, const String &text)
{
    return m.isMetaEvent() && m.getMetaEventType() == 6 && m.getTextFromTextMetaEvent() == text;
}
SongSection section(const String &name, double beat)
{
    SongSection s;
    s.name = name;
    s.beat = beat;
    return s;
}
} // namespace
void checkSectionMidiExport()
{
    const auto dir = File(String::fromUTF8(std::filesystem::temp_directory_path().u8string().c_str()))
                         .getChildFile("Undercut SMF " + Uuid().toString());
    ScopeGuard clean{[&] { dir.deleteRecursively(); }};
    ok(dir.createDirectory());
    Session s;
    s.folder = dir;
    s.bars = 4;
    s.bpm = 120;
    s.songStart = 1.;
    s.songEnd = 9.;
    s.loopStart = 2.;
    s.loopEnd = 6.;
    s.tempos = {{0, 120, true}, {4, 170, false}, {8, 96, false}};
    s.sections = {section("Before dawn", 0), section("Chorus", 4), section("Release", 8)};
    auto first = makeTrack("midi", "Copper keys", 0);
    Clip phrase;
    phrase.length = 12;
    phrase.midiTicksPerQuarter = 1024;
    phrase.notes = {
        {60, .25, 3., .8f, 2, .60f}, {67, 3. + 1. / 1024, .5, .65f, 5, .2f}, {74, 7., 3., .72f, 4, .3f}};
    phrase.controls = {{MidiControlType::pitchBend, 2, 0, 10700, .76},
                       {MidiControlType::cc, 2, 64, 127, .8},
                       {MidiControlType::channelPressure, 2, 0, 73, .9},
                       {MidiControlType::polyPressure, 2, 60, 64, 1.75},
                       {MidiControlType::cc, 2, 64, 0, 5.5}};
    first.clips.push_back(phrase);
    auto second = makeTrack("midi", String::fromUTF8("Mélodie"), 2);
    Clip shortClip;
    shortClip.length = 11;
    shortClip.midiTicksPerQuarter = 960;
    shortClip.notes = {{82, 3. + 1. / 960, .25, .93f, 12, .47f}, {77, 9., .5, .84f, 12}};
    second.clips.push_back(shortClip);
    second.mute = true;
    auto empty = makeTrack("midi", "Spare instrument", 3);
    s.tracks = {first, makeTrack("audio", "Print", 1), second, empty, makeTrack("return", "Delay", 4)};
    const auto full = dir.getChildFile("Full.mid");
    ok(exportMidiArrangement(s, full));
    auto smf = read(full, 1);
    const int ppq = smf.getTimeFormat();
    check(ppq > 0 && ppq % 1024 == 0 && ppq % 960 == 0 && smf.getNumTracks() == 4,
          "shared PPQ or instrument tracks"); // lcm 15360
    auto at = [&](double b) { return int64(std::llround(b * ppq)); };
    const auto clock = smf.getTrack(0);
    const auto keys = smf.getTrack(1);
    const auto melody = smf.getTrack(2);
    const String names[]{"Conductor", first.name, second.name, empty.name};
    for (int i = 0; i < smf.getNumTracks(); ++i)
    {
        const auto &track = *smf.getTrack(i);
        check(has(track, 0, [&](const MidiMessage &m)
                  { return m.isTrackNameEvent() && m.getTextFromTextMetaEvent() == names[i]; }),
              "track order or Unicode track name");
        check(has(track, at(8), [](const auto &m) { return m.isEndOfTrackMetaEvent(); }),
              "shared track duration");
        for (auto *e : track)
        {
            const auto &m = e->message;
            if (!i)
                check(m.isMetaEvent(), "performance leaked into conductor");
            else
                check(!m.isTempoMetaEvent() && !m.isTimeSignatureMetaEvent() &&
                          !(m.isMetaEvent() && m.getMetaEventType() == 6),
                      "conductor duplicated onto an instrument");
        }
    }
    check(has(*clock, 0, [](const auto &m) { return marker(m, "Before dawn"); }) &&
              has(*clock, at(3), [](const auto &m) { return marker(m, "Chorus"); }) &&
              has(*clock, at(7), [](const auto &m) { return marker(m, "Release"); }),
          "relative section marker placement");
    check(has(*clock, 0, [](const auto &m) { return m.isTimeSignatureMetaEvent(); }) &&
              has(*clock, 0, [](const auto &m) { return m.isTempoMetaEvent(); }),
          "active cropped meter/tempo");
    check(has(*keys, 0,
              [](const auto &m) { return m.isNoteOn() && m.getNoteNumber() == 60 && m.getChannel() == 2; }) &&
              has(*keys, 0, [](const auto &m)
                  { return m.isPitchWheel() && m.getChannel() == 2 && m.getPitchWheelValue() == 10700; }) &&
              has(*keys, 0,
                  [](const auto &m) { return m.isChannelPressure() && m.getChannelPressureValue() == 73; }) &&
              has(*keys, 0,
                  [](const auto &m) { return m.isControllerOfType(64) && m.getControllerValue() == 127; }),
          "note/bend/pressure/pedal chase at song start");
    check(has(*keys, at(2. + 1. / 1024),
              [](const auto &m) { return m.isNoteOn() && m.getNoteNumber() == 67 && m.getChannel() == 5; }) &&
              has(*melody, at(2. + 1. / 960), [](const auto &m)
                  { return m.isNoteOn() && m.getChannel() == 12 && m.getNoteNumber() == 82; }),
          "imported divisions quantized twice");
    check(has(*keys, at(2.25),
              [](const auto &m)
              {
                  return m.isNoteOff() && m.getNoteNumber() == 60 &&
                         std::abs(m.getFloatVelocity() - .6f) < .008f;
              }),
          "release velocity");
    check(has(*keys, at(8), [](const auto &m) { return m.isNoteOff() && m.getNoteNumber() == 74; }) &&
              !has(*melody, at(8), [](const auto &m) { return m.isNoteOn(); }),
          "end is exclusive and cuts held notes");
    // Integrate the emitted integer tempo messages on the common division and compare to the
    // actual conductor throughout the ramp, including positions between its tempo records.
    const ConductorMap reference(s);
    std::vector<std::pair<int64, double>> steps;
    for (auto *e : *clock)
        if (e->message.isTempoMetaEvent())
            steps.emplace_back(int64(e->message.getTimeStamp()), e->message.getTempoSecondsPerQuarterNote());
    double elapsed = 0., worst = 0.;
    size_t step = 0;
    int64 previous = 0;
    for (int64 tick = 0; tick <= at(8); ++tick)
    {
        while (step + 1 < steps.size() && steps[step + 1].first <= tick)
        {
            elapsed += double(steps[step + 1].first - previous) * steps[step].second / ppq;
            previous = steps[++step].first;
        }
        const double emitted = elapsed + double(tick - previous) * steps[step].second / ppq;
        worst = std::max(worst, std::abs(emitted - (reference.beatToSeconds(1. + double(tick) / ppq) -
                                                    reference.beatToSeconds(1.))));
    }
    check(steps.size() > 12 && worst < .0002,
          "Common clock tempo timing error " + String(worst * 1000., 6) + " ms");
    auto compSession = s;
    auto &comp = compSession.tracks[0].clips.front();
    comp.midiTicksPerQuarter = 960;
    ok(midiComp::create(comp));
    MidiTake finer;
    finer.name = "Fine keys";
    finer.length = comp.length;
    finer.ticksPerQuarter = 1920;
    finer.notes = {{66, 2. + 1. / 1920, .5, .8f, 2}};
    auto id = finer.id;
    ok(midiComp::addTake(comp, std::move(finer)));
    ok(midiComp::selectWhole(comp, id));
    auto compFile = dir.getChildFile("Comp.mid");
    ok(exportMidiArrangement(compSession, compFile));
    auto compSmf = read(compFile, 1);
    const int div = compSmf.getTimeFormat();
    check(div % 1920 == 0 && has(*compSmf.getTrack(1), div + div / 1920,
                                 [](const auto &m) { return m.isNoteOn() && m.getNoteNumber() == 66; }),
          "selected comp take grid lost");
    auto compTrackPath = dir.getChildFile("Comp track.mid");
    ok(exportMidi(compSession, 0, compTrackPath));
    auto compTrack = read(compTrackPath, 0);
    const int trackDivision = compTrack.getTimeFormat();
    check(trackDivision % 1920 == 0 && has(*compTrack.getTrack(0), 2 * trackDivision + trackDivision / 1920,
                                          [](const auto &m) { return m.isNoteOn() && m.getNoteNumber() == 66; }),
          "individual track export lost the selected comp take grid");
    auto croppedTrackPath = dir.getChildFile("Cropped comp track.mid");
    ok(exportMidi(compSession, 0, croppedTrackPath, Range<double>{2, 3}));
    auto croppedTrack = read(croppedTrackPath, 0);
    const int croppedDivision = croppedTrack.getTimeFormat();
    check(croppedDivision % 1920 == 0 && has(*croppedTrack.getTrack(0), croppedDivision / 1920,
                                            [](const auto &m) { return m.isNoteOn() && m.getNoteNumber() == 66; }),
          "cropped track export lost the selected comp take grid");
    const auto original = SHA256(full);
    check(exportMidiArrangement(s, full).failed() && SHA256(full) == original, "existing file overwritten");
    auto loopFile = dir.getChildFile("Loop.mid");
    ok(exportMidiArrangement(s, loopFile, Range<double>(s.loopStart, s.loopEnd)));
    auto loop = read(loopFile, 1);
    check(has(*loop.getTrack(0), 2 * loop.getTimeFormat(), [](const auto &m) { return marker(m, "Chorus"); }) &&
              has(*loop.getTrack(1), 0, [](const auto &m)
                  { return m.isAftertouch() && m.getNoteNumber() == 60 && m.getAfterTouchValue() == 64; }),
          "loop marker or poly pressure chase");
    auto one = dir.getChildFile("Keys.mid");
    ok(exportMidi(s, 0, one));
    check(read(one, 0).getNumTracks() == 1, "legacy type 0 export");
    check(exportMidiArrangement(s, dir.getChildFile("Invalid.mid"), Range<double>{1, 1}).failed() &&
              !dir.getChildFile("Invalid.mid").exists(),
          "invalid range published");

    Session moved;
    moved.bars = 2;
    auto edited = makeTrack("midi", "Triplet edit", 0);
    Clip source;
    source.beat = 1. / 6.;
    source.length = 4.;
    source.midiTicksPerQuarter = 1024;
    source.notes = {{66, 1., 127. / 1024., 103 / 127.f, 5, 57 / 127.f}};
    source.controls = {{MidiControlType::polyPressure, 5, 66, 73, 1. + 2. / 1024.}};
    edited.clips = {source};
    moved.tracks = {edited};
    auto exportPerformance = [&](int type, String suffix, std::optional<Range<double>> window = std::nullopt)
    {
        const auto path = dir.getChildFile(suffix + " " + String(type) + ".mid");
        ok(type == 0 ? exportMidi(moved, 0, path, window) : exportMidiArrangement(moved, path, window));
        return read(path, type);
    };
    for (const int type : {0, 1})
    {
        const auto placed = exportPerformance(type, "Triplet");
        const int grid = placed.getTimeFormat();
        const auto &performance = *placed.getTrack(type);
        check(grid == 3072 && has(performance, 7 * grid / 6, [](const auto &m)
                   { return m.isNoteOn() && m.getChannel() == 5 && m.getNoteNumber() == 66; }) &&
                  has(performance, 7 * grid / 6 + 6, [](const auto &m)
                   { return m.isAftertouch() && m.getAfterTouchValue() == 73; }) &&
                  has(performance, 7 * grid / 6 + 381, [](const auto &m)
                   { return m.isNoteOff() && m.getVelocity() == 57; }),
              "moving an imported phrase to a triplet shifted its attack, expression or release");
    }
    auto &stored = moved.tracks.front().clips.front();
    stored.beat = 0.;
    for (const int type : {0, 1})
    {
        const auto sliced = exportPerformance(type, "Fine cut", Range<double>{.75, 1. + 1. / 4096.});
        const int grid = sliced.getTimeFormat();
        const auto &performance = *sliced.getTrack(type);
        check(grid == 4096 && has(performance, 1024, [](const auto &m) { return m.isNoteOn(); }) &&
                  has(performance, 1025, [](const auto &m) { return m.isNoteOff(); }),
              "a note inside a fine export crop was discarded");
    }
    stored.midiTicksPerQuarter = 32749;
    const auto bounded = exportPerformance(0, "Bounded cut", Range<double>{0., 1. + 1. / (4. * 32749)});
    check(bounded.getTimeFormat() == 32749 &&
              has(*bounded.getTrack(0), 32748, [](const auto &m) { return m.isNoteOn(); }) &&
              has(*bounded.getTrack(0), 32749, [](const auto &m) { return m.isNoteOff(); }),
          "the PPQN limit discarded an in-range attack");
}
} // namespace studio
