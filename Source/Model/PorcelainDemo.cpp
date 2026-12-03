#include "PorcelainDemo.h"
#include "LanternDemo.h"
#include "ElasticDemo.h"
#include "MidiFiles.h"
#include "PublishFile.h"
#include "Builtins.h"
#include "ParametricEQ.h"
#include <StudioArtwork.h>
#include <juce_audio_formats/juce_audio_formats.h>
#include <array>
#include <cmath>
#include <complex>

namespace studio
{
namespace
{
using namespace juce;
constexpr double rate = 48000., bpm = 92., quartersPerBar = 3.;
constexpr int bars = 12;
constexpr double seconds(double beat)
{
    return beat * 60. / bpm;
}
struct Strike
{
    double eighth;
    int pitch;
    float touch;
};
using Figure = std::array<Strike, 3>;
const std::array<Figure, bars> score{{{{{0., 69, .85f}, {3.5, 76, .49f}, {5., 71, .43f}}},
                                      {{{.5, 72, .71f}, {2.5, 67, .51f}, {4., 64, .62f}}},
                                      {{{0., 65, .78f}, {2.5, 72, .59f}, {4., 76, .47f}}},
                                      {{{.5, 67, .61f}, {3., 71, .79f}, {5., 74, .55f}}},
                                      {{{0., 69, .90f}, {1.5, 72, .47f}, {3.5, 76, .73f}}},
                                      {{{.5, 74, .65f}, {2., 71, .52f}, {4.5, 67, .76f}}},
                                      {{{0., 65, .82f}, {2.5, 69, .61f}, {4., 72, .64f}}},
                                      {{{.5, 67, .79f}, {3., 74, .68f}, {5., 71, .44f}}},
                                      {{{0., 69, .79f}, {3., 76, .56f}, {4.5, 72, .45f}}},
                                      {{{.5, 67, .61f}, {2.5, 71, .66f}, {4., 74, .47f}}},
                                      {{{0., 65, .74f}, {2.5, 72, .51f}, {4., 64, .64f}}},
                                      {{{0., 69, .72f}, {2., 64, .47f}, {4., 69, .42f}}}}};
constexpr std::array<double, bars> roomHz{1640, 1640, 1935, 1935, 2085, 2085, 0, 0, 1640, 1935, 2085, 0};
constexpr double rimHz = 1760.;
constexpr std::array<int, bars> roots{45, 43, 41, 43, 45, 43, 41, 43, 45, 43, 41, 45};
constexpr std::array<std::array<int, 4>, 4> chords{
    {{57, 60, 64, 71}, {55, 59, 62, 69}, {53, 57, 60, 64}, {55, 59, 62, 67}}};

void partial(AudioBuffer<float> &dest, int start, double hz, double duration, double decay, double attack,
             double level, double pan, double phase = 0.)
{
    const int count = jmin(dest.getNumSamples() - start, roundToInt(duration * rate));
    if (count <= 0)
        return;
    const auto step = std::polar(std::exp(-1. / (rate * decay)), MathConstants<double>::twoPi * hz / rate);
    auto oscillator = std::polar(level, phase);
    const double rise = std::exp(-1. / (attack * rate));
    double onset = 1.;
    auto *l = dest.getWritePointer(0, start);
    auto *r = dest.getWritePointer(1, start);
    const auto left = std::sqrt(.5 * (1. - pan)), right = std::sqrt(.5 * (1. + pan));
    for (int i = 0; i < count; ++i)
    {
        const auto end = std::min(1., double(count - i) / 384.);
        const auto x = oscillator.imag() * (1. - onset) * end;
        l[i] += float(x * left);
        r[i] += float(x * right);
        oscillator *= step;
        onset *= rise;
    }
}
Result writeWave(const File &file, const AudioBuffer<float> &signal)
{
    if (file.exists())
        return Result::fail("A source already exists at " + file.getFullPathName());
    TemporaryFile pending(file);
    std::unique_ptr<OutputStream> stream = pending.getFile().createOutputStream();
    auto writer = WavAudioFormat().createWriterFor(
        stream, AudioFormatWriterOptions().withSampleRate(rate).withNumChannels(2).withBitsPerSample(24));
    if (!writer || !writer->writeFromAudioSampleBuffer(signal, 0, signal.getNumSamples()))
        return Result::fail("Could not write " + file.getFileName());
    writer.reset();
    return publishNewFile(pending.getFile(), file) ? Result::ok()
                                                   : Result::fail("Could not publish " + file.getFileName());
}
PluginSlot sound(const String &id, const String &name)
{
    PluginSlot s;
    s.identifier = id;
    if (auto p = createBuiltin(id))
        for (int i = 0; i < p->getNumPrograms(); ++i)
            if (p->getProgramName(i) == name)
            {
                p->setCurrentProgram(i);
                MemoryBlock state;
                p->getStateInformation(state);
                s.state = state.toBase64Encoding();
                break;
            }
    return s;
}
void splitAudio(Track &t, const String &file)
{
    for (int section = 0; section < 3; ++section)
    {
        Clip c;
        c.name = section == 0 ? "Hairline" : section == 1 ? "Glaze" : "Afterimage";
        c.file = file;
        c.beat = section * 12.;
        c.length = 12.;
        c.offset = seconds(c.beat);
        t.clips.push_back(std::move(c));
    }
}
Result patch(Track &track, bool selective, bool external = false)
{
    spectral::Processor eq;
    auto set = [&](const String &id, float value) {
        auto *p = eq.parameters.getParameter(id);
        if (p)
            p->setValueNotifyingHost(p->convertTo0to1(value));
        return p != nullptr;
    };
    constexpr int index = 8;
    auto field = [&](const char *name, float v) { return set(spectral::parameterID(index, name), v); };
    if (!set("frequencyProcessing", selective ? 1.f : 0.f) || !field("spectral", selective ? 1.f : 0.f) ||
        !field("selectivity", 96.f) || !field("relative", 0) || !field("key", external ? 1.f : 0.f) ||
        !field("dynamic", 1) || !field("enabled", 1) || !field("hz", 1830) || !field("q", .82f) ||
        !field("range", -11.f) || !field("threshold", -33.f) || !field("attack", 6.f) ||
        !field("release", 145.f))
        return Result::fail("The frequency dynamics controls for Porcelain Room are unavailable.");
    auto view = eq.editorView();
    view.selected = index;
    view.range = 3;
    view.traces = 3;
    view.dynamics = true;
    eq.rememberEditorView(view);
    MemoryBlock data;
    eq.getStateInformation(data);
    if (track.inserts.empty())
    {
        PluginSlot s;
        s.identifier = "spectral-eq";
        track.inserts.push_back(std::move(s));
    }
    track.inserts[0].state = data.toBase64Encoding();
    if (track.parameterLanes.empty())
    {
        auto *p = eq.parameters.getParameter(spectral::parameterID(index, "range"));
        ParameterLane lane;
        lane.instanceId = track.inserts[0].instanceId;
        lane.deviceName = eq.getName();
        lane.parameterName = p->getName(128);
        lane.parameterId = p->getParameterID();
        lane.parameterIndex = p->getParameterIndex();
        lane.initialValue = p->convertTo0to1(-11);
        for (auto v : std::array<Point, 5>{{{0, -11}, {12, -11}, {17, -14}, {25.5, -9}, {36, -9}}})
            lane.points.push_back({v.beat, p->convertTo0to1(v.value)});
        track.parameterLanes.push_back(std::move(lane));
        auto *density = eq.parameters.getParameter(spectral::parameterID(index, "selectivity"));
        ParameterLane width;
        width.instanceId = track.inserts[0].instanceId;
        width.deviceName = eq.getName();
        width.parameterName = density->getName(128);
        width.parameterId = density->getParameterID();
        width.parameterIndex = density->getParameterIndex();
        width.initialValue = density->convertTo0to1(96.f);
        for (auto v : std::array<Point, 5>{{{0, 96}, {12, 96}, {19.5, 66}, {24, 96}, {36, 96}}})
            width.points.push_back({v.beat, density->convertTo0to1(v.value)});
        track.parameterLanes.push_back(std::move(width));
    }
    return Result::ok();
}
} // namespace
Result makePorcelainDemo(const File &dir, Session &destination, bool elasticEdition,bool lanternEdition)
{
    if (dir.exists() && (!dir.isDirectory() || dir.getNumberOfChildFiles(File::findFilesAndDirectories) > 0))
        return Result::fail("Choose an empty project folder for Porcelain Room.");
    Session s;
    s.name = "Porcelain Room";
    s.folder = dir;
    s.bpm = bpm;
    s.initialNumerator = 6;
    s.initialDenominator = 8;
    s.bars = bars;
    s.songStart = 0;
    s.songEnd = bars * quartersPerBar;
    s.loopStart = 12;
    s.loopEnd = 24;
    s.exportTailSeconds = 1.8;
    s.master = .92f;
    if (auto r = createLayout(dir); r.failed())
        return r;
    const auto ref = dir.getChildFile("Sources/References");
    if (auto r = ref.createDirectory(); r.failed())
        return r;
    s.artwork = "Artwork/Porcelain Room.jpg";
    const auto artwork = dir.getChildFile(s.artwork);
    if (auto r = artwork.getParentDirectory().createDirectory(); r.failed())
        return r;
    if (!artwork.replaceWithData(StudioArtwork::PorcelainRoom_jpg, StudioArtwork::PorcelainRoom_jpgSize))
        return Result::fail("Could not collect the album artwork.");
    auto keys = makeTrack("audio", "Porcelain mallets", 0);
    keys.colour = Colour(0xff6adcc4);
    keys.gain = .92f;
    keys.rowHeight = 88;
    auto felt = makeTrack("midi", "Felt underlay", 1);
    felt.colour = Colour(0xffbd9ddc);
    felt.gain = .30f;
    felt.instrument = "vector";
    felt.instrumentPlugin = sound("vector", "Keys / Split Current");
    auto bass = makeTrack("midi", "Dusk bass", 2);
    bass.colour = Colour(0xffeead81);
    bass.gain = .47f;
    bass.instrument = "vector";
    bass.instrumentPlugin = sound("vector", "Bass / Velvet Current");
    auto brush = makeTrack("audio", "Brushwork", 3);
    brush.gain = .64f;
    brush.colour = Colour(0xff88aeeb);
    if (felt.instrumentPlugin.state.isEmpty() || bass.instrumentPlugin.state.isEmpty())
        return Result::fail("Missing Vector performance patches.");
    const int n = roundToInt(seconds(s.songEnd) * rate);
    AudioBuffer<float> clean(2, n), ring(2, n), kit(2, n);
    clean.clear();
    ring.clear();
    kit.clear();
    Array<var> ledger;
    Track notation = makeTrack("midi", "Porcelain performance", 0);
    Clip notes;
    notes.name = "Porcelain score";
    notes.length = s.songEnd;
    juce::Random noise(0x6a8493);
    for (int bar = 0; bar < bars; ++bar)
    {
        const double start = bar * quartersPerBar;
        const String section = bar < 4 ? "Hairline" : bar < 8 ? "Glaze" : "Afterimage";
        for (auto strike : score[size_t(bar)])
        {
            const double beat = start + strike.eighth * .5, onset = seconds(beat),
                         hz = MidiMessage::getMidiNoteInHertz(strike.pitch);
            const int first = roundToInt(onset * rate);
            notes.notes.push_back({strike.pitch, beat, .67, strike.touch});
            const double pan = .45 * std::sin(strike.pitch * .65 + bar * .32), v = double(strike.touch);
            partial(clean, first, hz, 2.6, .51, .0031, .26 * v, pan);
            partial(clean, first, hz * 2.013, 1.2, .24, .0024, .078 * v * v, pan + .11, .4);
            partial(clean, first, hz * 3.17, .8, .145, .0018, .040 * v * v, pan - .14, .74);
            partial(clean, first, rimHz, 1.65, .52, .004, .036 * v, .53, .35);
            const double ringing = roomHz[size_t(bar)];
            if (ringing > 0)
                partial(ring, first, ringing, 1.9, .63, .009, .27 * v * (strike.eighth < 1. ? 1. : .74), -.34,
                        .48);
            DynamicObject::Ptr e = new DynamicObject;
            e->setProperty("frame", first);
            e->setProperty("midi", strike.pitch);
            e->setProperty("ringHz", ringing);
            e->setProperty("rimHz", rimHz);
            ledger.add(var(e.get()));
        }
        if (bar > 0)
        {
            Clip pad;
            pad.beat = start;
            pad.length = 3.;
            pad.name = section;
            for (int pitch : chords[size_t(bar % 4)])
                pad.notes.push_back({pitch, .05, 2.72, .38f});
            felt.clips.push_back(std::move(pad));
        }
        Clip low;
        low.beat = start;
        low.length = 3.;
        low.name = section;
        low.notes.push_back({roots[size_t(bar)], 0., 1.25, .67f});
        if (bar % 3 != 0)
            low.notes.push_back({roots[size_t(bar)] + 7, 1.8, .86, .48f});
        bass.clips.push_back(std::move(low));
        for (int eighth = 0; eighth < 6; ++eighth)
        {
            const int first = roundToInt(seconds(start + eighth * .5 + (eighth % 2 ? .016 : 0.)) * rate);
            if (eighth == 0 || (eighth == 3 && bar % 2))
                partial(kit, first, 52, .38, .074, .002, .33, 0);
            const int count = std::min(n - first, 6500);
            float prev = 0.f;
            for (int i = 0; i < count; ++i)
            {
                const float next = noise.nextFloat() * 2.f - 1.f;
                const float level = eighth == 3 ? .126f : (eighth % 2 ? .032f : .054f);
                const float x = level * (next - prev) * std::exp(-float(i) / (eighth == 3 ? 960.f : 350.f));
                kit.addSample(0, first + i, x * (eighth % 2 ? .65f : .89f));
                kit.addSample(1, first + i, x * .82f);
                prev = next;
            }
        }
    }
    if (auto r = writeWave(ref.getChildFile("Mallets - clean.wav"), clean); r.failed())
        return r;
    if (auto r = writeWave(ref.getChildFile("Enclosure ring.wav"), ring); r.failed())
        return r;
    for (int c = 0; c < 2; ++c)
        clean.addFrom(c, 0, ring, c, 0, n);
    const String take = "Sources/Recordings/Porcelain mallets - room take.wav",
                 brushes = "Sources/Audio/Brushwork.wav";
    if (auto r = writeWave(dir.getChildFile(take), clean); r.failed())
        return r;
    if (auto r = writeWave(dir.getChildFile(brushes), kit); r.failed())
        return r;
    if (!ref.getChildFile("Strike log.json").replaceWithText(JSON::toString(var(ledger))))
        return Result::fail("Could not save the performance log.");
    splitAudio(keys, take);
    splitAudio(brush, brushes);
    if (auto r = patch(keys, true); r.failed())
        return r;
    auto room = makeTrack("return", "Tiled chamber", 4);
    room.colour = Colour(0xff72bdc6);
    room.gain = .45f;
    room.inserts.push_back(sound("reverb", "Studio chamber"));
    if (room.inserts.front().state.isEmpty())
        return Result::fail("Missing chamber preset.");
    keys.sends.push_back({room.id, .17f, false, true});
    felt.sends.push_back({room.id, .11f, false, true});
    s.tracks = {std::move(keys), std::move(felt), std::move(bass), std::move(brush), std::move(room)};
    auto limiter = createBuiltin("limiter");
    if (!limiter)
        return Result::fail("Missing master limiter.");
    for (auto *item : limiter->getParameters())
        if (auto *parameter = dynamic_cast<RangedAudioParameter *>(item))
        {
            if (parameter->getParameterID() == "truePeak")
                parameter->setValueNotifyingHost(1.f);
            if (parameter->getParameterID() == "drive")
                parameter->setValueNotifyingHost(parameter->convertTo0to1(6.f));
        }
    PluginSlot master;
    master.identifier = "limiter";
    MemoryBlock mastering;
    limiter->getStateInformation(mastering);
    master.state = mastering.toBase64Encoding();
    s.masterPostFx.push_back(std::move(master));
    notation.clips.push_back(std::move(notes));
    Session scoreSession = s;
    scoreSession.tracks = {std::move(notation)};
    auto midi = dir.getChildFile("Sources/MIDI");
    if (auto r = exportMidi(scoreSession, 0, midi.getChildFile("Porcelain performance.mid")); r.failed())
        return r;
    for (int i : {1, 2})
        if (auto r = exportMidi(s, i, midi.getChildFile(s.tracks[size_t(i)].name + ".mid")); r.failed())
            return r;
    if(lanternEdition)
    {
        if(auto r=makeLanternEdit(s,scoreSession.tracks[0].clips[0]);r.failed())return r;
        destination=std::move(s);return Result::ok();
    }
    if(elasticEdition)
    {
        if(auto r=makeElasticEdit(s,scoreSession.tracks.front());r.failed())return r;
        destination=std::move(s);return Result::ok();
    }
    Session other = s;
    other.manifestName = "Broadband comparison.undercut";
    if (auto r = patch(other.tracks[0], false); r.failed())
        return r;
    if (auto r = saveSession(other); r.failed())
        return r;
    other = s;
    other.manifestName = "External ring key.undercut";
    auto guide = makeTrack("audio", "Enclosure key", 5);
    guide.colour = Colour(0xffeca67b);
    guide.gain = 0;
    splitAudio(guide, "Sources/References/Enclosure ring.wav");
    other.tracks[0].inserts[0].sidechainTrackId = guide.id;
    other.tracks.push_back(std::move(guide));
    if (auto r = patch(other.tracks[0], true, true); r.failed())
        return r;
    if (auto r = saveSession(other); r.failed())
        return r;
    other = s;
    other.manifestName = "Unprocessed room.undercut";
    other.tracks[0].inserts[0].bypass = true;
    if (auto r = saveSession(other); r.failed())
        return r;
    other.manifestName = "Clean reference.undercut";
    for (auto &clip : other.tracks[0].clips)
        clip.file = "Sources/References/Mallets - clean.wav";
    if (auto r = saveSession(other); r.failed())
        return r;
    if (auto r = saveSession(s); r.failed())
        return r;
    destination = std::move(s);
    return Result::ok();
}
} // namespace studio
