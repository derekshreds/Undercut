#include "ChromaticDemo.h"
#include "FactorySound.h"
#include "Conductor.h"
#include "MidiFiles.h"
#include "PublishFile.h"
#include "Builtins.h"
#include <StudioArtwork.h>
#include <juce_audio_formats/juce_audio_formats.h>
#include <array>
#include <cmath>

namespace studio
{
namespace
{
using namespace juce;
constexpr int rate = 48000;
using factorySound::patch;
using factorySound::lane;
struct Harmony
{
    int root;
    std::array<int, 4> chord;
};
constexpr Harmony changes[]{{35, {59, 62, 66, 73}}, {31, {55, 59, 62, 69}}, {38, {57, 61, 66, 69}},
                            {33, {57, 61, 64, 71}}, {35, {54, 59, 62, 69}}, {40, {55, 59, 62, 66}},
                            {31, {55, 59, 66, 71}}, {33, {57, 62, 64, 71}}, {35, {59, 62, 66, 73}},
                            {31, {55, 59, 62, 69}}, {38, {57, 61, 66, 69}}, {35, {54, 59, 62, 69}}};
Result writeKit(const File &file, const ConductorMap &clock)
{
    const int count = roundToInt(clock.beatToSeconds(48) * rate);
    AudioBuffer<float> out(2, count);
    out.clear();
    Random noise(130038);
    for (int bar = 0; bar < 12; ++bar)
        for (int k = 0; k < 16; ++k)
        {
            const bool kick = k == 0 || k == 10 || (bar % 4 == 3 && k == 13);
            const bool snare = k == 4 || k == 12;
            const bool hat = k % 2 == 0 || ((bar + k) % 7 == 0);
            if (!kick && !snare && !hat)
                continue;
            const auto beat = 4. * bar + k * .25 + (k % 2 ? .028 : 0.);
            int first = roundToInt(clock.beatToSeconds(beat) * rate);
            const int n = jmin(count - first, kick ? 13500 : snare ? 9600 : 5100);
            double phase = 0;
            float prev = 0, tone = 0;
            for (int i = 0; i < n; ++i)
            {
                const double sec = double(i) / rate;
                float v = noise.nextFloat() * 2 - 1;
                tone += .17f * (v - tone);
                const float hiss = v - prev;
                prev = v;
                phase += MathConstants<double>::twoPi * (48. + 84. * std::exp(-sec / .024)) / rate;
                const float body =
                    kick
                        ? float(.46 * (1. - std::exp(-sec / .0012)) * std::exp(-sec / .073) * std::sin(phase))
                        : 0.f;
                float rim = snare ? float(.23 * tone * std::exp(-sec / .060) +
                                          .084 * std::sin(2 * MathConstants<double>::pi * 191. * sec) *
                                              std::exp(-sec / .029))
                                  : 0;
                const auto hatGain = (k % 4 == 2 ? .046f : .025f) * (k % 2 ? .7f : 1.f);
                float tick =
                    hat ? float(hatGain * hiss * std::exp(-sec / ((bar % 4 == 2 && k == 14) ? .060 : .017)))
                        : 0;
                const float fade = std::min(1.f, (n - i) / 128.f);
                out.addSample(0, first + i, fade * (body + rim + tick * (k % 4 ? .65f : .93f)));
                out.addSample(1, first + i, fade * (body + .91f * rim + tick * (k % 4 ? 1.f : .63f)));
            }
        }
    TemporaryFile staged(file);
    std::unique_ptr<OutputStream> stream = staged.getFile().createOutputStream();
    auto w = WavAudioFormat().createWriterFor(
        stream, AudioFormatWriterOptions().withSampleRate(rate).withNumChannels(2).withBitsPerSample(24));
    if (!w || !w->writeFromAudioSampleBuffer(out, 0, count))
        return Result::fail("Could not collect the electronic drum performance.");
    w.reset();
    return publishNewFile(staged.getFile(), file) ? Result::ok()
                                                  : Result::fail("Could not publish drum source.");
}
void note(Clip &c, int pitch, double beat, double length, float velocity, int channel = 1)
{
    c.notes.push_back({pitch, beat, length, velocity, channel, .28f});
}
// Collect the original performances as audio, with their note source retained in Sources/MIDI.
Result fieldSource(const File &file, const ConductorMap &clock, const Track &part, bool bass)
{
    const int frames = roundToInt(rate * clock.beatToSeconds(48));
    AudioBuffer<float> signal(bass ? 2 : 1, frames);
    signal.clear();
    for (const auto &clip : part.clips)
        for (const auto &note : clip.notes)
        {
            if (!bass && note.beat < 1.4)
                continue;
            const double at = clip.beat + note.beat;
            const int first = roundToInt(rate * clock.beatToSeconds(at));
            const double held = clock.beatToSeconds(at + note.length) - clock.beatToSeconds(at);
            const double tail = bass ? .13 : .7,
                         frequency = MidiMessage::getMidiNoteInHertz(note.pitch + (bass ? 0 : 12));
            const int n = jmin(frames - first, roundToInt(rate * (held + tail)));
            for (int i = 0; i < n; ++i)
            {
                const double t = double(i) / rate, ph = MathConstants<double>::twoPi * frequency * t;
                const double envelope =
                    (1. - std::exp(-t / (bass ? .004 : .002))) * std::exp(-t / (bass ? .8 : .22)) *
                    std::exp(-std::max(0., t - held) / (bass ? .024 : .12)) * jmin(1., double(n - i) / 96.);
                const double harmonic =
                    bass ? (.84 * std::sin(ph) + .16 * std::sin(2 * ph))
                         : (.65 * std::sin(ph) + .24 * std::sin(2.006 * ph) + .11 * std::sin(3.97 * ph));
                const float sample = float((bass ? .69 : .48) * note.velocity * envelope * harmonic);
                signal.addSample(0, first + i, sample);
                if (bass)
                    signal.addSample(1, first + i, at >= 16 && at < 32 ? -sample : sample);
            }
        }
    TemporaryFile stage(file);
    std::unique_ptr<OutputStream> out = stage.getFile().createOutputStream();
    auto writer = WavAudioFormat().createWriterFor(out, AudioFormatWriterOptions()
                                                            .withSampleRate(rate)
                                                            .withNumChannels(signal.getNumChannels())
                                                            .withBitsPerSample(24));
    if (!writer || !writer->writeFromAudioSampleBuffer(signal, 0, frames))
        return Result::fail("Could not collect " + file.getFileName());
    writer.reset();
    return publishNewFile(stage.getFile(), file) ? Result::ok()
                                                 : Result::fail("Could not publish " + file.getFileName());
}
Result makePlatformEdit(Session &s)
{
    const ConductorMap clock(s);
    const String bassFile = "Sources/Recordings/Split rail bass.wav",
                 bellFile = "Sources/Recordings/Platform bell.wav";
    if (auto r = fieldSource(s.folder.getChildFile(bassFile), clock, s.tracks[2], true); r.failed())
        return r;
    if (auto r = fieldSource(s.folder.getChildFile(bellFile), clock, s.tracks[0], false); r.failed())
        return r;
    auto collected = [&](Track &track, const String &file)
    {
        for (int i = 0; i < 3; ++i)
        {
            Clip c;
            c.name = i == 0 ? "Platform" : i == 1 ? "Passing lights" : "Last train";
            c.file = file;
            c.beat = i * 16.;
            c.length = 16.;
            c.offset = clock.beatToSeconds(c.beat);
            track.clips.push_back(std::move(c));
        }
    };
    auto bass = makeTrack("audio", "Split rail bass", 2);
    bass.gain = .74f;
    bass.colour = Colour(0xffefa578);
    collected(bass, bassFile);
    bass.inserts = {patch("parallax", "Repair / Recover left bass")};
    auto bell = makeTrack("audio", "Platform bell", 6);
    bell.colour = Colour(0xff75d6c4);
    bell.gain = .43f;
    collected(bell, bellFile);
    bell.inserts = {patch("parallax", "Mono / Wide upper air", {{"outputDb", 0}})};
    if (bass.inserts[0].state.isEmpty() || bell.inserts[0].state.isEmpty())
        return Result::fail("Missing Parallax factory program.");
    if (!lane(bell, bell.inserts[0], "band3Generate", {{0, 20}, {16, 68}, {31, 83}, {42, 23}, {48, 36}}))
        return Result::fail("Missing bell image automation.");
    s.name = "Chromatic Transit - Platform edit";
    s.tracks[2] = std::move(bass);
    s.tracks.push_back(std::move(bell));
    Session alternate = s;
    alternate.tracks[2].inserts[0].bypass = true;
    alternate.tracks.back().inserts[0].bypass = true;
    if (auto r = saveSessionSnapshot(alternate, s.folder.getChildFile("Original stereo.undercut"));
        r.failed())
        return r;
    alternate = s;
    auto &width = alternate.tracks[2].inserts[0];
    auto slot = patch("parallax", "Repair / Recover left bass", {{"band1Recover", 0}});
    if (slot.state.isEmpty())
        return Result::fail("Missing side recovery control.");
    width.state = slot.state;
    return saveSessionSnapshot(alternate, s.folder.getChildFile("Narrowed bass.undercut"));
}
} // namespace
Result makeChromaticDemo(const File &folder, Session &destination, bool platform)
{
    if (folder.exists() &&
        (!folder.isDirectory() || folder.getNumberOfChildFiles(File::findFilesAndDirectories)))
        return Result::fail("Choose a new project folder for Chromatic Transit.");
    Session s;
    s.folder = folder;
    s.name = "Chromatic Transit";
    s.bpm = 116;
    s.bars = 12;
    s.tempos = {{16, 116, true}, {32, 125, false}, {40, 125, true}, {48, 108, false}};
    s.songEnd = 48;
    s.loopStart = 16;
    s.loopEnd = 32;
    s.exportTailSeconds = 3.5;
    s.freezeTailSeconds = 3.5;
    s.master = .90f;
    if (auto r = createLayout(folder); r.failed())
        return r;
    s.artwork = "Artwork/Chromatic Transit.jpg";
    auto artwork = folder.getChildFile(s.artwork);
    if (auto r = artwork.getParentDirectory().createDirectory(); r.failed())
        return r;
    if (!artwork.replaceWithData(StudioArtwork::ChromaticTransit_jpg,
                                 StudioArtwork::ChromaticTransit_jpgSize))
        return Result::fail("Could not collect the cover.");
    const ConductorMap clock(s);
    auto keys = makeTrack("midi", "Dichroic keys", 0), pad = makeTrack("midi", "Violet canopy", 1),
         bass = makeTrack("midi", "Copper line", 2);
    auto kit = makeTrack("audio", "Platform drums", 3), bus = makeTrack("group", "Glass bus", 4),
         room = makeTrack("return", "Station room", 5);
    keys.colour = Colour(0xff61dfc6);
    pad.colour = Colour(0xffb6a0ee);
    bass.colour = Colour(0xffeba376);
    kit.colour = Colour(0xff81b9e4);
    bus.colour = Colour(0xffd49bc6);
    room.colour = Colour(0xff70b9c7);
    keys.gain = .64f;
    pad.gain = .26f;
    pad.pan = .13f;
    bass.gain = .61f;
    kit.gain = .70f;
    bus.gain = .94f;
    room.gain = .31f;
    keys.instrument = pad.instrument = bass.instrument = "vector";
    keys.instrumentPlugin = patch("vector", "Atlas / Chromatic keys");
    pad.instrumentPlugin = patch("vector", "Atlas / Arc light");
    bass.instrumentPlugin = patch("vector", "Atlas / Copper pulse");
    for (auto *t : {&keys, &pad, &bass})
        if (t->instrumentPlugin.state.isEmpty())
            return Result::fail("Missing Vector Atlas program.");
    const String drum = "Sources/Recordings/Platform drums.wav";
    if (auto r = writeKit(folder.getChildFile(drum), clock); r.failed())
        return r;
    for (int bar = 0; bar < 12; ++bar)
    {
        const auto &h = changes[bar];
        const auto &pitches = h.chord;
        Clip k, p, b;
        k.beat = p.beat = b.beat = 4. * bar;
        k.length = p.length = b.length = 4.;
        k.name = p.name = b.name = bar < 4 ? "Departure" : bar < 8 ? "Refraction" : "Night line";
        double shift = (bar % 2) * .025;
        for (int i = 0; i < 4; ++i)
            note(k, pitches[size_t(i)], .015 * i, bar % 3 == 1 ? .76 : 1.38, .60f + i * .043f);
        note(k, pitches[2] + 12, 1.66 + shift, .26, .64f);
        note(k, pitches[1] + 12, 2.24, .54, .75f);
        if (bar % 3 != 0)
            note(k, pitches[3], 3.46, .40, .59f);
        for (int i = 0; i < 3; ++i)
            note(p, pitches[size_t(i)] + (i == 2 ? 12 : 0), .10 + .012 * i, 3.68, .53f);
        note(b, h.root, 0, .68, .83f);
        note(b, h.root + 12, .78, .20, .46f);
        note(b, h.root, 1.50 + shift, .42, .71f);
        note(b, h.root + 7, 2.44, .42, .69f);
        note(b, bar % 2 ? h.root + 10 : h.root, 3.22, .54, .72f);
        keys.clips.push_back(std::move(k));
        pad.clips.push_back(std::move(p));
        bass.clips.push_back(std::move(b));
    }
    for (int i = 0; i < 3; ++i)
    {
        Clip c;
        c.name = i == 0 ? "Departure" : i == 1 ? "Refraction" : "Night line";
        c.file = drum;
        c.beat = i * 16;
        c.length = 16;
        c.offset = clock.beatToSeconds(c.beat);
        kit.clips.push_back(std::move(c));
    }
    keys.inserts = {
        patch("spectral-eq", "",
              {{"phaseMode", 1}, {"band3_hz", 370}, {"band3_gain", -2.4f}, {"band7_gain", 1.35f}}),
        patch("compressor", "", {{"threshold", -27}, {"ratio", 3.2f}, {"attack", 9}, {"release", 145}}),
        patch("eq", "", {{"mid", 1.4f}, {"midHz", 1750}})};
    keys.inserts[1].sidechainTrackId = kit.id;
    keys.postFx = {patch("eq", "", {{"bass", -1.25f}})};
    pad.inserts = {patch("spectral-eq", "Lead pocket / External key")};
    pad.inserts[0].sidechainTrackId = keys.id;
    room.inserts = {patch("reverb", "Studio chamber")};
    for (auto *t : {&keys, &pad, &room})
        for (auto *chain : {&t->inserts, &t->postFx})
            for (auto &fx : *chain)
                if (fx.state.isEmpty())
                    return Result::fail("Could not configure " + t->name + " / " + fx.identifier);
    keys.outputId = pad.outputId = bus.id;
    keys.sends.push_back(
        {room.id, .13f, false, true, {{0, .09f}, {15, .09f}, {17, .23f}, {32, .12f}, {46, .31f}}});
    pad.sends.push_back({room.id, .12f, true, true});
    keys.automation = {{0, .91f}, {15.5, .83f}, {20, .98f}, {34, .89f}, {48, .77f}};
    if (!lane(
            keys, keys.instrumentPlugin, "morphX",
            {{0, 0}, {8, 85, Interpolation::bezier, .16f, .91f}, {16, 100}, {27, 12}, {36, 83}, {48, 20}}) ||
        !lane(keys, keys.instrumentPlugin, "morphY",
              {{0, 5}, {12, 21}, {21, 95, Interpolation::bezier, .17f, .88f}, {32, 70}, {42, 12}, {48, 0}}) ||
        !lane(keys, keys.inserts[0], "band3_gain", {{0, -2.4f}, {16, -1.6f}, {31, -3.1f}, {47, -2.4f}}) ||
        !lane(keys, keys.inserts[2], "mid", {{0, 1.4f}, {19, 1.4f}, {26, -.6f}, {36, 1.1f}}) ||
        !lane(pad, pad.instrumentPlugin, "morphY", {{0, 25}, {15, 82}, {29, 44}, {43, 100}, {48, 68}}) ||
        !lane(bass, bass.instrumentPlugin, "morphX", {{0, 10}, {16, 15}, {22, 74}, {32, 34}, {42, 11}}))
        return Result::fail("Missing a Chromatic Transit automation target.");
    s.tracks = {std::move(keys), std::move(pad), std::move(bass),
                std::move(kit),  std::move(bus), std::move(room)};
    s.masterPostFx = {patch("limiter", "", {{"truePeak", 1}, {"drive", 5.5f}})};
    auto midi = folder.getChildFile("Sources/MIDI");
    for (int i = 0; i < 3; ++i)
        if (auto r = exportMidi(s, i, midi.getChildFile(s.tracks[size_t(i)].name + ".mid")); r.failed())
            return r;
    if (auto r = exportMidiConductor(s, midi.getChildFile("Transit conductor.mid")); r.failed())
        return r;
    if (platform)
        if (auto r = makePlatformEdit(s); r.failed())
            return r;
    if (auto r = saveSession(s); r.failed())
        return r;
    destination = std::move(s);
    return Result::ok();
}
} // namespace studio
