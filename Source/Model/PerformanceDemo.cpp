#include "PerformanceDemo.h"
#include "PhrasingDemo.h"
#include "MidiFiles.h"
#include "Groove.h"
#include "PublishFile.h"
#include "Builtins.h"
#include <StudioArtwork.h>
#include <algorithm>
#include <array>
#include <cmath>

namespace studio
{
namespace
{
using namespace juce;
constexpr double tempo = 112.;
struct Voicing
{
    int bass;
    std::array<int, 4> keys;
};
constexpr Voicing harmony[]{
    {38, {53, 57, 60, 64}}, {43, {53, 57, 59, 64}}, {36, {52, 55, 59, 62}}, {45, {52, 55, 59, 62}}};
struct Tone
{
    double beat, length;
    int degree, channel;
    float velocity;
};
constexpr Tone leadFigure[]{{.50, .66, 2, 2, .71f},   {1.25, .43, 3, 3, .65f}, {1.79, 1.42, 1, 2, .79f},
                            {3.50, .41, 0, 3, .62f},  {4.25, .72, 1, 2, .70f}, {5., .36, 2, 3, .72f},
                            {5.47, 1.41, 3, 2, .84f}, {7.17, .53, 2, 3, .59f}};
PluginSlot program(const String &id, const String &name)
{
    PluginSlot slot;
    slot.identifier = id;
    auto processor = createBuiltin(id);
    if (!processor)
        return slot;
    for (int i = 0; i < processor->getNumPrograms(); ++i)
        if (processor->getProgramName(i) == name)
        {
            processor->setCurrentProgram(i);
            MemoryBlock b;
            processor->getStateInformation(b);
            slot.state = b.toBase64Encoding();
            break;
        }
    return slot;
}
void note(Clip &c, int pitch, double beat, double length, float velocity, int ch = 1, float release = .25f)
{
    c.notes.push_back({pitch, beat, length, velocity, ch, release});
}
void cc(Clip &c, int ch, int number, int value, double beat)
{
    c.controls.push_back({MidiControlType::cc, ch, number, value, beat});
}
void expression(Clip &c, int pitch, double start, double duration, int ch, int phrase)
{
    // Member channels are alternated so two overlapping notes can have independent bends and pressure.
    constexpr int pieces = 12;
    for (int i = 0; i <= pieces; ++i)
    {
        const double t = double(i) / pieces, b = start + t * duration;
        const double swell = std::sin(MathConstants<double>::pi * t);
        const double scoop = -.21 * std::exp(-t * 10.);
        const double vibrato = .075 * t * std::sin((3. + phrase * .25) * MathConstants<double>::twoPi * t);
        c.controls.push_back(
            {MidiControlType::pitchBend, ch, 0, 8192 + roundToInt(8191 * (scoop + vibrato)), b});
        c.controls.push_back(
            {MidiControlType::channelPressure, ch, 0, roundToInt(8 + swell * (62 + phrase * 7)), b});
        c.controls.push_back({MidiControlType::polyPressure, ch, pitch, roundToInt(swell * 63), b});
        cc(c, ch, 74, roundToInt(23 + 83 * t), b);
        cc(c, ch, 1, roundToInt(4 + swell * (9 + phrase * 3)), b);
    }
    const auto release = start + duration + .002;
    c.controls.push_back({MidiControlType::pitchBend, ch, 0, 8192, release});
    c.controls.push_back({MidiControlType::channelPressure, ch, 0, 0, release});
    c.controls.push_back({MidiControlType::polyPressure, ch, pitch, 0, release});
}
Track instrument(const char *title, const char *patch, int index, float gain, float pan, uint32 colour)
{
    auto t = makeTrack("midi", title, index);
    t.instrument = "vector";
    t.instrumentPlugin = program("vector", patch);
    t.gain = gain;
    t.pan = pan;
    t.colour = Colour(colour);
    return t;
}
Clip phrase(String name, int section)
{
    Clip c;
    c.name = std::move(name);
    c.beat = section * 8.;
    c.length = 8.;
    return c;
}
} // namespace
Result makePerformanceDemo(const File &directory, Session &destination,bool phrasing)
{
    if (directory == File{} ||
        (directory.exists() &&
         (!directory.isDirectory() || directory.getNumberOfChildFiles(File::findFilesAndDirectories) > 0)))
        return Result::fail("Choose an empty project folder for Glass Current.");
    Session s;
    s.folder = directory;
    s.name = "Glass Current";
    s.bpm = tempo;
    s.bars = 8;
    s.exportTailSeconds = 3.;
    s.loopStart = 16;
    s.loopEnd = 24;
    s.master = .90f;
    if (auto r = createLayout(directory); r.failed())
        return r;
    s.artwork = "Artwork/Glass Current.jpg";
    const auto art = directory.getChildFile(s.artwork);
    if (auto r = art.getParentDirectory().createDirectory(); r.failed())
        return r;
    studio::StagingFile artFile(art);
    if (!artFile.getFile().replaceWithData(StudioArtwork::GlassCurrent_jpg,
                                           StudioArtwork::GlassCurrent_jpgSize) ||
        !publishNewFile(artFile.getFile(), art))
        return Result::fail("Could not collect the project artwork.");
    auto reed = instrument("Reed lead", "Expression / Reed Light", 0, .75f, -.07f, 0xff55dcca);
    auto bed = instrument("Tidal glass", "Motion / Tidal Glass", 1, .39f, .15f, 0xffbc9df3);
    auto bass = instrument("Night bass", "Bass / Velvet Current", 2, .64f, 0.f, 0xffe7a575);
    auto pulse = instrument("Copper pulse", "Pluck / Short Circuit", 3, 1.f, -.22f, 0xff8bc5e9);
    for (auto *t : {&reed, &bed, &bass, &pulse})
        if (t->instrumentPlugin.state.isEmpty())
            return Result::fail("The factory patch for " + t->name + " is unavailable.");
    const StringArray sections{"Surface", "Undertow", "Refraction", "Return"};
    for (int section = 0; section < 4; ++section)
    {
        const auto &v = harmony[section];
        auto melody = phrase(sections[section], section);
        for (size_t i = 0; i < std::size(leadFigure); ++i)
        {
            const auto &e = leadFigure[i];
            if ((section == 0 && i == 7) || (section == 3 && i == 6))
                continue;
            int degree = (e.degree + (section == 2 ? 1 : 0)) % 4;
            const int pitch = v.keys[size_t(degree)] + 12;
            const auto length = section == 3 && i == 5 ? 1.25 : e.length;
            note(melody, pitch, e.beat, length, e.velocity, e.channel, .25f + .11f * section);
            expression(melody, pitch, e.beat, length, e.channel, section);
        }
        if (section >= 1)
        {
            note(melody, v.keys[0] + 12, 5.5, 1.12, .48f, 4, .61f);
            expression(melody, v.keys[0] + 12, 5.5, 1.12, 4, 1);
        }
        auto pad = phrase(sections[section] + " chord", section);
        for (int i = 0; i < 4; ++i)
        {
            note(pad, v.keys[size_t(i)], .06 * i, 5.6 - .15 * i, .56f + .035f * i, 1, .46f);
            note(pad, v.keys[size_t(i)] + (i == 3 ? 12 : 0), 6.04 + .025 * i, 1.43 - .08 * i,
                 .44f + .032f * i, 1, .35f);
        }
        cc(pad, 1, 64, 127, .2);
        cc(pad, 1, 64, 0, 5.91);
        for (int i = 0; i < 32; ++i)
            cc(pad, 1, 1, roundToInt(10 + 45 * (.5 - .5 * std::cos(i / 31. * MathConstants<double>::twoPi))),
               .246 * i);
        auto low = phrase(sections[section] + " bass", section);
        constexpr double bassOn[]{0., 1.51, 2.76, 4., 5.50, 6.50, 7.26};
        constexpr int intervals[]{0, 0, 7, 0, 12, 7, 2};
        constexpr double bassDur[]{1.17, .69, .55, 1.13, .47, .47, .49};
        for (int i = 0; i < 7; ++i)
            note(low, v.bass + intervals[i], bassOn[i], bassDur[i], float(i % 3 == 0 ? .84 : .68));
        auto ticks = phrase(sections[section] + " pulse", section);
        for (int i = 0; i < 16; ++i)
        {
            if ((i + section) % 5 == 1 || (section == 0 && i < 4))
                continue;
            note(ticks, v.keys[size_t((i + section) % 4)] + 12, i * .5 + (i % 2 ? .035 : 0.),
                 i % 3 == 0 ? .19 : .105, i % 3 == 0 ? .75f : .57f);
        }
        reed.clips.push_back(std::move(melody));
        bed.clips.push_back(std::move(pad));
        bass.clips.push_back(std::move(low));
        pulse.clips.push_back(std::move(ticks));
    }
    const auto &pocket = pulse.clips[1];
    std::set<int> pulseNotes;
    for (int i = 0; i < int(pocket.notes.size()); ++i)
        pulseNotes.insert(i);
    GrooveTemplate captured;
    if (auto r = groove::capture(pocket, pulseNotes, .5, 1, "Copper shuffle", captured); r.failed())
        return r;
    if (auto saved = groove::save(captured, s.folder.getChildFile("Grooves/Copper shuffle.undercutgroove"));
        saved.failed())
        return saved;
    s.grooves.push_back(std::move(captured));
    auto room = makeTrack("return", "Glass chamber", 4);
    room.gain = .82f;
    room.inserts.push_back(program("reverb", "Studio chamber"));
    if (room.inserts.front().state.isEmpty())
        return Result::fail("The factory chamber preset is unavailable.");
    reed.sends.push_back({room.id,
                          .12f,
                          false,
                          true,
                          {{0, .12f},
                           {13., .12f, Interpolation::bezier, 0.f, 1.f},
                           {15., .66f, Interpolation::hold},
                           {15.75, .16f},
                           {28., .16f, Interpolation::bezier, 0.f, 1.f},
                           {31., .58f}}});
    pulse.sends.push_back({room.id, .18f, false, true});
    bed.automation = {{0, .3f, Interpolation::bezier, 0.f, 1.f},      {3., .83f},
                      {16., .83f, Interpolation::bezier, 0.f, 1.f},   {20., 1.04f},
                      {29., 1.04f, Interpolation::bezier, .25f, 1.f}, {32., .36f}};
    s.tracks = {std::move(reed), std::move(bed), std::move(bass), std::move(pulse), std::move(room)};
    PluginSlot master{"limiter"};
    auto limiter = createBuiltin("limiter");
    if (!limiter)
        return Result::fail("The mastering limiter is unavailable.");
    for (auto *base : limiter->getParameters())
        if (auto *param = dynamic_cast<RangedAudioParameter *>(base))
        {
            if (param->getParameterID() == "truePeak")
                param->setValueNotifyingHost(1.f);
            if (param->getParameterID() == "drive")
                param->setValueNotifyingHost(param->convertTo0to1(10.f));
        }
    MemoryBlock state;
    limiter->getStateInformation(state);
    master.state = state.toBase64Encoding();
    s.masterPostFx.push_back(std::move(master));
    for (int track = 0; track < 4; ++track)
    {
        auto file = s.folder.getChildFile("Sources/MIDI").getChildFile(s.tracks[size_t(track)].name + ".mid");
        if (auto r = exportMidi(s, track, file); r.failed())
            return r;
    }
    if(phrasing)if(auto r=applyPhrasingEdit(s);r.failed())return r;
    if (auto r = saveSession(s); r.failed())
        return r;
    destination = std::move(s);
    return Result::ok();
}
} // namespace studio
