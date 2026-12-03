#include "TidalDemo.h"
#include "Conductor.h"
#include "Groove.h"
#include "MidiFiles.h"
#include "PublishFile.h"
#include "Builtins.h"
#include "ParametricEQ.h"
#include <StudioArtwork.h>
#include <juce_audio_formats/juce_audio_formats.h>
#include <array>
#include <cmath>
#include <set>

namespace studio
{
namespace
{
using namespace juce;
constexpr int sampleRate = 48000;
constexpr double textureSeconds = 5.75;
struct Chord
{
    int bass;
    std::array<int, 4> upper;
};
constexpr Chord dm{38, {53, 57, 60, 64}}, dm6{45, {53, 59, 62, 64}}, g13{43, {53, 57, 59, 64}},
    f9{41, {52, 55, 57, 60}}, bb9{34, {53, 57, 60, 62}}, c9{36, {52, 55, 59, 62}}, a7{45, {55, 57, 61, 64}};
constexpr std::array<Chord, 13> harmony{dm, dm, dm6, g13, f9, bb9, f9, c9, dm, g13, a7, bb9, dm};
struct Phrase
{
    int first, last;
    const char *name;
};
constexpr Phrase sections[]{{0, 1, "Pickup"},
                            {1, 5, "Breakwater"},
                            {5, 8, "Rising water"},
                            {8, 11, "Slipstream"},
                            {11, 13, "Still water"}};
// Lead entries use local eighth notes. Space between phrases leaves room for
// the answering arpeggio, especially in the three-beat and five-eighth sections.
struct Lead
{
    int bar;
    double at, length;
    int key;
    float velocity;
};
constexpr Lead melody[]{
    {0, 0, .76, 69, .62f},     {0, 1, .78, 72, .70f},      {1, 0, 2.35, 74, .80f},   {1, 3, .80, 69, .62f},
    {1, 4.1, 1.64, 72, .71f},  {2, .50, 1.25, 76, .78f},   {2, 2.3, .74, 74, .65f},  {2, 4., 2.30, 71, .72f},
    {3, 0, 1.70, 69, .67f},    {3, 2., .89, 71, .70f},     {3, 3.12, .70, 74, .64f}, {3, 4., 2.40, 76, .81f},
    {4, .5, 1.22, 72, .69f},   {4, 2.25, 1.15, 69, .67f},  {4, 4., 1.85, 67, .58f},  {5, 0, 2.70, 70, .75f},
    {5, 3.35, .65, 72, .63f},  {5, 4.25, 1.38, 74, .76f},  {6, 0, 2.85, 76, .77f},   {6, 4, .72, 72, .65f},
    {6, 5, .67, 69, .59f},     {7, 0, 1.53, 67, .65f},     {7, 2.5, 2.69, 71, .73f}, {8, 0, 1.65, 74, .79f},
    {8, 3.12, 1.18, 72, .67f}, {9, .5, 1.39, 71, .70f},    {9, 3., 1.42, 69, .68f},  {10, 0, .82, 67, .63f},
    {10, 1, .85, 69, .64f},    {10, 2, .75, 73, .71f},     {10, 3, 1.56, 76, .79f},  {11, 0, 2.76, 77, .81f},
    {11, 3.5, 1.37, 74, .73f}, {11, 5.25, 1.85, 69, .67f}, {12, .5, 1.27, 72, .62f}, {12, 2.15, 4.60, 74, .74f}};
PluginSlot preset(const String &id, const String &name)
{
    PluginSlot slot;
    slot.identifier = id;
    if (auto processor = createBuiltin(id))
        for (int i = 0; i < processor->getNumPrograms(); ++i)
            if (processor->getProgramName(i) == name)
            {
                processor->setCurrentProgram(i);
                MemoryBlock bytes;
                processor->getStateInformation(bytes);
                slot.state = bytes.toBase64Encoding();
                break;
            }
    return slot;
}
Track vectorTrack(const char *name, const char *program, int number, float gain, float pan, uint32 colour)
{
    auto t = makeTrack("midi", name, number);
    t.instrument = "vector";
    t.instrumentPlugin = preset("vector", program);
    t.gain = gain;
    t.pan = pan;
    t.colour = Colour(colour);
    return t;
}
void addNote(Clip &c, int key, double start, double length, float velocity, int ch = 1, float release = .3f)
{
    c.notes.push_back({key, start, length, velocity, ch, release});
}
void addLead(Clip &c, const Lead &line, double barBeat, int serial)
{
    const double start = barBeat + .5 * line.at, length = .5 * line.length;
    const int channel = 2 + serial % 3;
    addNote(c, line.key, start, length, line.velocity, channel, .25f + .1f * (serial % 4));
    for (int j = 0; j <= 12; ++j)
    {
        const double phase = j / 12., beat = start + length * phase,
                     swell = std::sin(MathConstants<double>::pi * phase);
        const auto bend =
            -.12 * std::exp(-9. * phase) + .047 * phase * std::sin(5. * MathConstants<double>::twoPi * phase);
        c.controls.push_back({MidiControlType::pitchBend, channel, 0, 8192 + roundToInt(8191 * bend), beat});
        c.controls.push_back({MidiControlType::channelPressure, channel, 0, roundToInt(10 + 66 * swell), beat});
        c.controls.push_back({MidiControlType::polyPressure, channel, line.key, roundToInt(43 * swell), beat});
        c.controls.push_back({MidiControlType::cc, channel, 74, roundToInt(19 + 73 * phase), beat});
    }
    c.controls.push_back({MidiControlType::pitchBend, channel, 0, 8192, start + length + .001});
}
void writeBar(std::array<Clip, 5> &parts, int bar, double at, double length)
{
    const auto &chord = harmony[size_t(bar)];
    for (size_t i = 0; i < std::size(melody); ++i)
        if (melody[i].bar == bar)
            addLead(parts[0], melody[i], at, int(i));
    if (bar == 0)
        return;
    for (int i = 0; i < 4; ++i)
        addNote(parts[1], chord.upper[size_t(i)], at + .023 * i, length - .16 - .031 * i, .47f + .045f * i, 1,
                .41f);
    parts[1].controls.push_back({MidiControlType::cc, 1, 1, bar >= 5 && bar <= 9 ? 39 : 16, at + .015});
    const int eighths = roundToInt(2. * length);
    // 7/8 groups 2+2+3, 5/8 groups 3+2; a single long bass anchor opens the closing cadence.
    const int middle = eighths == 5 ? 3 : eighths == 7 ? 4 : eighths / 2;
    addNote(parts[2], chord.bass, at, .5 * middle - .14, .82f);
    if (bar != 12)
        addNote(parts[2], chord.bass + (bar % 3 == 0 ? 7 : 0), at + .5 * middle, .5 * (eighths - middle) - .16,
                .69f);
    else
        addNote(parts[2], chord.bass - 12, at + 2., 1.48, .59f);
    for (int i = 0; i < eighths; ++i)
    {
        if ((i + 2 * bar) % 6 == 1 || (bar == 12 && i > 3))
            continue;
        const int degree = (i + bar) % 4;
        const bool accent = i == 0 || i == middle;
        addNote(parts[3], chord.upper[size_t(degree)] + 12, at + i * .5, accent ? .19 : .11,
                accent ? .79f : .55f);
    }
    if (bar == 3 || bar == 5 || bar == 7 || bar == 8 || bar == 9 || bar == 11)
    {
        const double entry = bar == 8 ? 0. : .5;
        for (int degree : {0, 2, 3})
            addNote(parts[4], chord.upper[size_t(degree)] + 12, at + entry, length - entry - .19,
                    .52f + .025f * degree);
    }
}
Result writeTexture(const File &destination)
{
    // Four struck-glass resonances, an independent stereo wash and short reflected strikes.
    // The file is authored in seconds, and the oscillator phases never follow project tempo.
    struct Strike
    {
        double at, hz, level, pan;
    };
    constexpr Strike strikes[]{{.018, 587.3295, .24, -.58},
                               {.62, 880., .135, .42},
                               {1.78, 698.4565, .18, .12},
                               {3.08, 523.2511, .12, -.23}};
    constexpr double ratios[]{1., 2.006, 2.72, 4.13, 5.48}, weight[]{1., .37, .18, .09, .04};
    const int count = roundToInt(textureSeconds * sampleRate);
    AudioBuffer<float> audio(2, count);
    audio.clear();
    uint32_t noise = 0x48aa927bu;
    double wind[2]{};
    for (int i = 0; i < count; ++i)
    {
        const auto t = i / double(sampleRate);
        for (int ch = 0; ch < 2; ++ch)
        {
            noise = 1664525u * noise + 1013904223u;
            const double white = double(noise) / 2147483648. - 1.;
            wind[ch] += .012 * (white - wind[ch]);
            const auto swell = std::sin(MathConstants<double>::pi * t / textureSeconds);
            double x = .20 * wind[ch] * swell * swell;
            for (const auto &hit : strikes)
                for (int reflection = 0; reflection < 2; ++reflection)
                {
                    const double age = t - hit.at - (reflection ? (ch ? .084 : .119) : 0.);
                    if (age < 0.)
                        continue;
                    double ring = 0.;
                    for (int k = 0; k < 5; ++k)
                        ring += weight[k] * std::exp(-age * (1.7 + .81 * k)) *
                                std::sin(MathConstants<double>::twoPi * hit.hz * ratios[k] *
                                         (ch ? 1.00018 : 1.) * age);
                    const auto balance = std::sqrt(.5 * (1. + (ch ? hit.pan : -hit.pan)));
                    x += hit.level * balance * (reflection ? .19 : 1.) * (1. - std::exp(-age * 170.)) * ring;
                }
            const auto fade = std::clamp((textureSeconds - t) / .28, 0., 1.);
            audio.setSample(ch, i, float(x * fade * fade));
        }
    }
    TemporaryFile staged(destination);
    std::unique_ptr<OutputStream> stream = staged.getFile().createOutputStream();
    if (!stream)
        return Result::fail("Could not create the glass recording.");
    WavAudioFormat wav;
    auto writer = wav.createWriterFor(
        stream, AudioFormatWriterOptions().withSampleRate(sampleRate).withNumChannels(2).withBitsPerSample(24));
    if (!writer || !writer->writeFromAudioSampleBuffer(audio, 0, count))
        return Result::fail("Could not write the glass recording.");
    writer.reset();
    return publishNewFile(staged.getFile(), destination)
               ? Result::ok()
               : Result::fail("Could not publish the glass recording.");
}
} // namespace

juce::Result makeTidalDemo(const juce::File &directory, Session &destination, bool leadPocket)
{
    if (directory == File{} ||
        (directory.exists() &&
         (!directory.isDirectory() || directory.getNumberOfChildFiles(File::findFilesAndDirectories) > 0)))
        return Result::fail("Choose an empty project folder for the Tidal edit.");
    Session s;
    s.folder = directory;
    s.name = leadPocket ? "Glass Current - Lead pocket" : "Glass Current - Tidal edit";
    s.bpm = 104.;
    s.bars = 13;
    s.initialNumerator = 7;
    s.initialDenominator = 8;
    s.meters = {{1, 7, 8, 1.}, {5, 3, 4, 0}, {8, 5, 8, 0}, {11, 4, 4, 0}};
    s.tempos = {{8, 116, false}, {11.5, 116, true}, {24, 144, false}, {29, 144, true}, {35.5, 84, false}};
    if (auto checked = validateConductor(s); checked.failed())
        return checked;
    const ConductorMap map(s);
    s.songEnd = map.barStart(s.bars);
    s.loopStart = map.barStart(5);
    s.loopEnd = map.barStart(8);
    s.exportTailSeconds = 3.;
    s.master = .9f;
    if (auto r = createLayout(directory); r.failed())
        return r;
    s.artwork = "Artwork/Glass Current.jpg";
    auto artwork = directory.getChildFile(s.artwork);
    if (auto r = artwork.getParentDirectory().createDirectory(); r.failed())
        return r;
    TemporaryFile art(artwork);
    if (!art.getFile().replaceWithData(StudioArtwork::GlassCurrent_jpg, StudioArtwork::GlassCurrent_jpgSize) ||
        !publishNewFile(art.getFile(), artwork))
        return Result::fail("Could not collect the Tidal edit artwork.");
    s.tracks = {vectorTrack("Reed lead", "Expression / Reed Light", 0, .70f, -.075f, 0xff55dcca),
                vectorTrack("Lantern pad", "Clock / Lantern Tide", 1, .58f, .12f, 0xffbc9df3),
                vectorTrack("Night bass", "Bass / Velvet Current", 2, .63f, 0, 0xffe7a575),
                vectorTrack("Copper pulse", "Pluck / Short Circuit", 3, .91f, -.20f, 0xff8bc5e9),
                vectorTrack("Glass relay", "Arp / Glass Relay", 4, .48f, .20f, 0xfff4c369)};
    for (const auto &t : s.tracks)
        if (t.instrumentPlugin.state.isEmpty())
            return Result::fail("Missing factory patch for " + t.name);
    for (const auto &section : sections)
    {
        const double start = map.barStart(section.first), length = map.barStart(section.last) - start;
        std::array<Clip, 5> clips;
        for (auto &c : clips)
        {
            c.name = section.name;
            c.beat = start;
            c.length = length;
        }
        for (int bar = section.first; bar < section.last; ++bar)
            writeBar(clips, bar, map.barStart(bar) - start, map.barStart(bar + 1) - map.barStart(bar));
        std::set<int> hits;
        for (int i = 0; i < int(clips[3].notes.size()); ++i)
            hits.insert(i);
        for (const auto &edit : groove::changes(s, clips[3], hits, groove::swing(.5, 58), 1.f, 0.f))
            clips[3].notes[size_t(edit.index)].beat = edit.start;
        for (size_t i = 0; i < clips.size(); ++i)
            if (!clips[i].notes.empty())
                s.tracks[i].clips.push_back(std::move(clips[i]));
    }
    Clip capture;
    capture.beat = map.barStart(4);
    capture.length = map.barStart(6) - capture.beat;
    std::set<int> selected;
    for (const auto &c : s.tracks[3].clips)
        for (auto n : c.notes)
        {
            n.beat += c.beat - capture.beat;
            if (n.beat < 0 || n.beat >= capture.length)
                continue;
            selected.insert(int(capture.notes.size()));
            capture.notes.push_back(n);
        }
    GrooveTemplate pocket;
    if (auto r = groove::capture(s, capture, selected, .5, 2, "Tidal copper", pocket); r.failed())
        return r;
    if (auto r = groove::save(pocket, directory.getChildFile("Grooves/Tidal copper.undercutgroove")); r.failed())
        return r;
    s.grooves.push_back(std::move(pocket));
    auto glass = makeTrack("audio", "Waterline glass", 5);
    glass.colour = Colour(0xff79c9d9);
    glass.gain = .52f;
    Clip field;
    field.name = "Waterline chimes";
    field.file = "Sources/Audio/Waterline chimes.wav";
    field.timeLocked = true;
    constexpr double cue = 7.65;
    field.beat = map.secondsToBeat(cue);
    field.length = map.secondsToBeat(cue + textureSeconds) - field.beat;
    if (auto r = writeTexture(directory.getChildFile(field.file)); r.failed())
        return r;
    glass.clips.push_back(field);
    s.tracks.push_back(std::move(glass));
    auto room = makeTrack("return", "Glass chamber", 6);
    room.gain = .78f;
    room.inserts.push_back(preset("reverb", "Studio chamber"));
    if (room.inserts.front().state.isEmpty())
        return Result::fail("Missing glass chamber preset.");
    s.tracks[0].sends.push_back({room.id,
                                 .14f,
                                 false,
                                 true,
                                 {{0, .14f},
                                  {13.5, .14f, Interpolation::bezier, .1f, 1.f},
                                  {14.85, .42f},
                                  {15.5, .12f},
                                  {29, .13f},
                                  {37.5, .34f}}});
    s.tracks[3].sends.push_back({room.id, .13f, false, true});
    s.tracks[5].sends.push_back({room.id, .16f, false, true});
    s.tracks[1].automation = {
        {1, .52f, Interpolation::bezier, .1f, .9f}, {8, .91f}, {24, .82f}, {32, .95f}, {39.5, .60f}};
    s.tracks.push_back(std::move(room));
    auto limiter = createBuiltin("limiter");
    if (!limiter)
        return Result::fail("Missing mastering limiter.");
    for (auto *base : limiter->getParameters())
        if (auto *p = dynamic_cast<RangedAudioParameter *>(base))
        {
            if (p->getParameterID() == "truePeak")
                p->setValueNotifyingHost(1.f);
            if (p->getParameterID() == "drive")
                p->setValueNotifyingHost(p->convertTo0to1(9.f));
        }
    PluginSlot master{"limiter"};
    MemoryBlock state;
    limiter->getStateInformation(state);
    master.state = state.toBase64Encoding();
    s.masterPostFx.push_back(std::move(master));
    if (leadPocket)
    {
        auto &pad = s.tracks[1];
        spectral::Processor eq;
        eq.setCurrentProgram(4);
        auto view = eq.editorView();
        view.selected = eq.programFocus();
        view.range = 3;
        view.traces = 7;
        view.dynamics = true;
        eq.rememberEditorView(view);
        PluginSlot duck;
        duck.identifier = "spectral-eq";
        duck.sidechainTrackId = s.tracks[0].id;
        MemoryBlock bytes;
        eq.getStateInformation(bytes);
        duck.state = bytes.toBase64Encoding();
        auto *amount = eq.parameters.getParameter(spectral::parameterID(view.selected, "range"));
        ParameterLane lane;
        lane.instanceId = duck.instanceId;
        lane.deviceName = eq.getName();
        lane.parameterId = amount->getParameterID();
        lane.parameterIndex = amount->getParameterIndex();
        lane.parameterName = amount->getName(128);
        lane.initialValue = amount->convertTo0to1(-4);
        for (const auto &point : std::array<Point, 5>{{{0, -4}, {15, -4}, {22, -6}, {31.5, -3}, {39.5, -3}}})
            lane.points.push_back({point.beat, amount->convertTo0to1(point.value)});
        pad.inserts.push_back(std::move(duck));
        pad.parameterLanes.push_back(std::move(lane));
    }
    const auto midi = directory.getChildFile("Sources/MIDI");
    for (int i = 0; i < 5; ++i)
        if (auto r = exportMidi(s, i, midi.getChildFile(s.tracks[size_t(i)].name + ".mid")); r.failed())
            return r;
    if (auto r = exportMidiConductor(s, midi.getChildFile("Tidal conductor.mid")); r.failed())
        return r;
    if (auto r = saveSession(s); r.failed())
        return r;
    destination = std::move(s);
    return Result::ok();
}
} // namespace studio
