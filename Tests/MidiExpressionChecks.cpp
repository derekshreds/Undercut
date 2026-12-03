#include "../Source/Model/FactorySound.h"
#include "../Source/Engine/Engine.h"
#include "../Source/Model/MidiExpression.h"
#include "../Source/Model/MidiComp.h"
#include "../Source/Model/MidiFiles.h"
#include <juce_audio_formats/juce_audio_formats.h>
#include <climits>
#include <filesystem>
#include <stdexcept>

namespace studio
{
void withGeneratedAudioOutput(Engine&,const std::function<void(const std::function<juce::AudioBuffer<float>()>&)>&);
void withGeneratedMidiOutput(Engine &, const std::function<void(const std::function<void()> &)> &);
namespace
{
using namespace juce;
using M = MidiControlType;
void check(bool yes, const String &why)
{
    if (!yes)
        throw std::runtime_error(("MIDI expression: " + why).toStdString());
}
void ok(const Result &r)
{
    check(r.wasOk(), r.getErrorMessage());
}
struct Project
{
    File folder = File(String::fromUTF8(std::filesystem::temp_directory_path().u8string().c_str()))
                      .getChildFile("UndercutMidi-" + Uuid().toString());
    Project()
    {
        ok(createLayout(folder));
    }
    ~Project()
    {
        folder.deleteRecursively();
    }
};
bool has(const MidiBuffer &b, const MidiMessage &want, int offset = 0)
{
    for (auto meta : b)
        if (meta.samplePosition == offset && meta.numBytes == want.getRawDataSize() &&
            std::memcmp(meta.data, want.getRawData(), (size_t)meta.numBytes) == 0)
            return true;
    return false;
}
bool has(const std::vector<MidiControl> &events, const MidiControl &wanted, double tol = 1.e-8)
{
    for (const auto &c : events)
        if (c.type == wanted.type && c.number == wanted.number && c.channel == wanted.channel &&
            c.value == wanted.value && std::abs(c.beat - wanted.beat) <= tol)
            return true;
    return false;
}
Clip phrase()
{
    Clip c;
    c.name = "Performer";
    c.length = 4;
    c.notes = {{60, .25, .75, 101 / 127.f, 3, 74 / 127.f}, {64, .5, 2.5, 82 / 127.f, 11, 37 / 127.f}};
    c.controls = {{M::cc, 3, 1, 92, .125},
                  {M::cc, 3, 11, 79, .25},
                  {M::cc, 3, 64, 127, .5},
                  {M::pitchBend, 3, 0, 13053, .625},
                  {M::channelPressure, 3, 0, 85, .75},
                  {M::polyPressure, 3, 60, 63, .875},
                  {M::cc, 11, 80, 93, 1.25},
                  {M::cc, 3, 64, 0, 2.75}};
    return c;
}
void scheduling()
{
    auto c = phrase();
    MidiTimeline t;
    t.build({c});
    MidiBuffer b;
    t.render(b, 472, 77, 960, false);
    check(has(b, MidiMessage::controllerEvent(3, 64, 127), 8) &&
              has(b, MidiMessage::noteOn(11, 64, (uint8)82), 8),
          "Member-channel note or pedal lost its sample offset");
    b.clear();
    t.render(b, 953, 97, 960, false);
    check(has(b, MidiMessage::noteOff(3, 60, (uint8)74), 7), "Release velocity or channel changed");
    b.clear();
    t.chase(b, 1440, 960);
    for (auto m : {MidiMessage::pitchWheel(3, 13053), MidiMessage::aftertouchChange(3, 60, 63),
                   MidiMessage::channelPressureChange(3, 85), MidiMessage::controllerEvent(3, 11, 79),
                   MidiMessage::controllerEvent(11, 80, 93), MidiMessage::controllerEvent(3, 64, 127),
                   MidiMessage::noteOn(11, 64, (uint8)82), MidiMessage::noteOn(3, 60, (uint8)101),
                   MidiMessage::noteOff(3, 60, (uint8)74)})
        check(has(b, m), "Seek did not reconstruct held notes, pressure, bend or the pedal");
    b.clear();
    t.render(b, 3840, 3, 960, false);
    check(has(b, MidiMessage::pitchWheel(3, 8192)) && has(b, MidiMessage::controllerEvent(3, 11, 127)) &&
              has(b, MidiMessage::controllerEvent(11, 80, 0)),
          "Clip edge failed to restore channel defaults");
    Clip cover;
    cover.beat = 1;
    cover.length = 1;
    cover.controls = {{M::cc, 3, 1, 37, 0}};
    t.build({c, cover});
    b.clear();
    t.render(b, 1913, 57, 960, false);
    check(has(b, MidiMessage::controllerEvent(3, 1, 92), 7) &&
              !has(b, MidiMessage::controllerEvent(3, 1, 0), 7),
          "Leaving an overlapping clip discarded the underlying modulation");
    c.controls.insert(c.controls.begin(), {{M::cc, 3, 101, 0, 0},
                                           {M::cc, 3, 100, 0, 0},
                                           {M::cc, 3, 6, 24, 0},
                                           {M::cc, 3, 38, 32, 0},
                                           {M::cc, 3, 101, 127, .1},
                                           {M::cc, 3, 100, 127, .1}});
    t.build({c});
    b.clear();
    t.render(b, 0, 1, 960, false);
    std::vector<int> cc;
    for (auto meta : b)
        if (meta.getMessage().isController())
            cc.push_back(meta.getMessage().getControllerNumber());
    check(cc == std::vector<int>({101, 100, 6, 38}), "Same-frame RPN select/data bytes were reordered");
    b.clear();
    t.chase(b, 1200, 960);
    check(has(b, MidiMessage::controllerEvent(3, 6, 24)) && has(b, MidiMessage::controllerEvent(3, 38, 32)),
          "Seek lost bend-range configuration");
    Clip mpe;
    mpe.length = 3;
    mpe.controls = {{M::cc, 16, 101, 0, 0},
                    {M::cc, 16, 100, 6, 0},
                    {M::cc, 16, 6, 3, 0},
                    {M::cc, 16, 64, 127, .5},
                    {M::cc, 16, 64, 0, 2.5}};
    mpe.notes = {{63, .25, .75, .8f, 15}};
    MidiTimeline zone;
    zone.build({mpe});
    b.clear();
    zone.chase(b, 1440, 960);
    check(has(b, MidiMessage::noteOn(15, 63, .8f)) && has(b, MidiMessage::noteOff(15, 63)),
          "Upper-zone manager sustain did not chase a released member note");
    auto left = c, right = c;
    splitMidiControls(left, 1.5, left, right);
    check(has(right.controls, {M::pitchBend, 3, 0, 13053, 0}) && has(right.controls, {M::cc, 3, 6, 24, 0}) &&
              has(right.controls, {M::cc, 3, 64, 0, 1.25}),
          "Region split lost controller chase or shifted an event");
}
void fileRoundTrip(const File &project)
{
    Session s;
    s.folder = project;
    s.bpm = 120;
    s.bars = 1;
    auto track = makeTrack("midi", "Performance", 0);
    track.clips = {phrase()};
    s.tracks = {track};
    const auto original = s.tracks[0].clips[0];
    ok(saveSession(s));
    Session recalled;
    ok(loadSession(sessionFile(s), recalled));
    const auto &restored = recalled.tracks[0].clips[0];
    for (const auto &c : original.controls)
        check(has(restored.controls, c), "Session recall lost a MIDI event");
    check(restored.notes[0].channel == 3 && restored.notes[1].channel == 11 &&
              std::abs(restored.notes[0].releaseVelocity - 74 / 127.f) < 1.e-6,
          "Session recall lost note channel/release");
    auto mid = project.getChildFile("Full.mid");
    ok(exportMidi(s, 0, mid));
    ok(importMidi(s, mid, 7));
    check(s.tracks.size() == 2, "A multichannel SMF split into separate instruments");
    const auto &imported = s.tracks.back().clips[0];
    for (const auto &c : original.controls)
        check(has(imported.controls, c), "SMF round-trip lost controller timing or precision");
    check(imported.notes.size() == 2 && imported.notes[0].channel == 3 && imported.notes[1].channel == 11 &&
              std::abs(imported.notes[0].length - .75) < 1.e-8 &&
              std::abs(imported.notes[0].releaseVelocity - 74 / 127.f) < 1.e-6,
          "SMF baked sustain into key duration, lost channels or lost release velocity");
    auto cropped = project.getChildFile("Crop.mid");
    ok(exportMidi(s, 0, cropped, Range<double>{1.5, 2.25}));
    ok(importMidi(s, cropped, 0));
    const auto &crop = s.tracks.back().clips[0];
    check(crop.notes.size() == 2 && has(crop.controls, {M::cc, 3, 64, 127, 0}) &&
              has(crop.controls, {M::cc, 3, 64, 0, .75}) &&
              has(crop.controls, {M::pitchBend, 3, 0, 13053, 0}) &&
              has(crop.controls, {M::channelPressure, 3, 0, 85, 0}) &&
              has(crop.controls, {M::polyPressure, 3, 60, 63, 0}),
          "Cropped SMF lost its initial performance or final pedal release");
    s.tracks[0].clips[0].notes.clear();
    auto controller = project.getChildFile("Controls.mid");
    ok(exportMidi(s, 0, controller));
    ok(importMidi(s, controller, 2));
    check(s.tracks.back().clips[0].notes.empty() &&
              has(s.tracks.back().clips[0].controls, original.controls[0]),
          "An expression-only SMF track was discarded");
    auto precise = original;
    precise.midiTicksPerQuarter = 1920;
    precise.controls.push_back({M::pitchBend, 9, 0, 8193, 125. / 1920.});
    s.tracks[0].clips = {precise};
    const auto fine = project.getChildFile("Fine.mid");
    ok(exportMidi(s, 0, fine));
    ok(importMidi(s, fine, 0));
    const auto &fineClip = s.tracks.back().clips[0];
    check(fineClip.midiTicksPerQuarter == 1920 && has(fineClip.controls, precise.controls.back()),
          "High-resolution SMF round-trip moved a half-960-tick bend");
    auto json = JSON::parse(sessionFile(recalled));
    json.getDynamicObject()->setProperty("version", 7);
    auto *old = json["tracks"][0]["clips"][0].getDynamicObject();
    old->removeProperty("midiControls");
    for (auto note : *old->getProperty("notes").getArray())
    {
        note.getDynamicObject()->removeProperty("channel");
        note.getDynamicObject()->removeProperty("releaseVelocity");
    }
    auto legacy = project.getChildFile("Old.undercut");
    check(legacy.replaceWithText(JSON::toString(json)), "Cannot write migration fixture");
    ok(loadSession(legacy, s));
    check(s.tracks[0].clips[0].notes[0].channel == 1 && s.tracks[0].clips[0].notes[0].releaseVelocity == 0 &&
              s.tracks[0].clips[0].controls.empty(),
          "A legacy session acquired expression or a new MIDI channel");
}
void captureStream(const File &project)
{
    Engine engine;
    withGeneratedMidiOutput(
        engine,
        [&](const auto &advance)
        {
            Session s;
            s.folder = project;
            s.bpm = 120;
            s.bars = 1;
            auto t = makeTrack("midi", "Keyboard", 0);
            t.armed = true;
            s.tracks = {t};
            check(engine.setSession(s).isEmpty(), "Synthetic keyboard project did not load");
            engine.seek(.5);
            check(engine.beginMidiRecording().isEmpty(), "Could not start virtual controller capture");
            engine.sendMidiInput(MidiMessage::noteOn(6, 68, (uint8)97));
            engine.sendMidiInput(MidiMessage::controllerEvent(6, 1, 111));
            engine.sendMidiInput(MidiMessage::pitchWheel(6, 12345));
            advance();
            engine.sendMidiInput(MidiMessage::channelPressureChange(6, 91));
            engine.sendMidiInput(MidiMessage::aftertouchChange(6, 68, 68));
            engine.sendMidiInput(MidiMessage::controllerEvent(6, 64, 127));
            engine.sendMidiInput(MidiMessage::noteOff(6, 68, (uint8)89));
            advance();
            advance();
            auto performance = engine.endMidiPerformance();
            check(performance.notes.size() == 1 && performance.controls.size() == 5 &&
                      performance.notes[0].channel == 6 &&
                      std::abs(performance.notes[0].releaseVelocity - 89 / 127.f) < 1.e-6,
                  "Actual MIDI input capture dropped messages or channel/release");
            check(std::abs(performance.startBeat - .5) < 1.e-6 && performance.notes[0].length > 0 &&
                      performance.length > performance.notes[0].beat + performance.notes[0].length &&
                      performance.controls[0].beat < performance.controls.back().beat,
                  "Record start, length, or callback timestamps were wrong");
        });
}
AudioBuffer<float> bounce(Engine &engine, const Session &s, const File &wave)
{
    auto error = engine.exportAudio(s, wave);
    check(error.isEmpty(), error);
    WavAudioFormat f;
    std::unique_ptr<AudioFormatReader> r(f.createReaderFor(wave.createInputStream().release(), true));
    check(r && r->lengthInSamples < INT_MAX, "Couldn't read the expressive MIDI bounce");
    AudioBuffer<float> audio(2, (int)r->lengthInSamples);
    check(r->read(&audio, 0, audio.getNumSamples(), 0, true, true), "Cannot read expressive bounce samples");
    return audio;
}
void audible(Engine &e, const File &dir, const String &id)
{
    Session s;
    s.folder = dir;
    s.bars = 1;
    s.bpm = 120;
    s.master = 1;
    s.renderBits = 32;
    s.songEnd = 2;
    auto t = makeTrack("midi", "Pitch reference", 0);
    t.gain = 1;
    t.instrumentPlugin.identifier = id;
    Clip c;
    c.length = 2;
    c.notes = {{57, .125, 1.5, .87f, 5}};
    t.clips = {c};
    s.tracks = {t};
    const auto plain = bounce(e, s, dir.getChildFile("Straight.wav"));
    auto difference = [&](const auto &treated, int start, int n)
    {
        double energy = 0.;
        for (int i = start; i < start + n; ++i)
        {
            const auto sample = treated.getSample(0, i) - plain.getSample(0, i);
            energy += sample * sample;
        }
        return std::sqrt(energy / n);
    };
    check(plain.getRMSLevel(0, 7000, 2500) > .002, "Instrument produced no note on the selected channel");
    // A separate clip has only controller data. Each real processor must receive it at its
    // absolute timeline position and leave notes on unrelated channels alone.
    auto &expression = s.tracks[0].clips.emplace_back();
    expression.beat = .5;
    expression.length = 1.;
    const MidiControl changes[] = {{M::pitchBend, 5, 0, 15001, .25},
                                   {M::cc, 5, 1, 110, .25},
                                   {M::channelPressure, 5, 0, 112, .25},
                                   {M::polyPressure, 5, 57, 113, .25}};
    for (auto change : changes)
    {
        expression.controls = {change};
        auto treated = bounce(e, s, dir.getChildFile("Expression.wav"));
        check(difference(treated, 7000, 2500) < .0001 && difference(treated, 19000, 3500) > .0001,
              "Addressed expression did not reach the note in the native or VST3 instrument: " + id +
                  " type " + String((int)change.type));
    }
    expression.controls = {{M::pitchBend, 7, 0, 15001, .25}};
    auto isolated = bounce(e, s, dir.getChildFile("Other channel.wav"));
    check(difference(isolated, 19000, 3500) < .0001, "Member-channel expression affected another channel");
}
// The reference retains exactly the same authored note onsets, release velocities and output length.
// Its eligible physical keys simply stay down until their mathematically equivalent pedal release.
Clip compTransport(Engine &engine, const File &folder, const String &device)
{
    Session s;
    s.folder = folder;
    s.bpm = 120;
    s.songEnd = 4;
    s.bars = 1;
    s.renderBits = 32;
    s.master = 1;
    auto track = makeTrack("midi", "Comp transport", 0);
    track.instrument = "vector";
    track.instrumentPlugin.identifier = device;
    track.gain = 1;
    s.tracks = {track};
    auto print = [&](const Clip &c, const String &name)
    {
        s.tracks[0].clips = {c};
        return bounce(engine, s, folder.getNonexistentChildFile(name, ".wav"));
    };
    auto identical = [&](const AudioBuffer<float> &a, const AudioBuffer<float> &b, const String &label)
    {
        check(a.getNumSamples() == b.getNumSamples() && a.getNumChannels() == b.getNumChannels(),
              label + " length");
        for (int ch = 0; ch < a.getNumChannels(); ++ch)
            check(std::memcmp(a.getReadPointer(ch), b.getReadPointer(ch),
                              sizeof(float) * size_t(a.getNumSamples())) == 0,
                  label + " / " + device);
    };
    Clip comp;
    comp.length = 4;
    ok(midiComp::create(comp));
    MidiTake t;
    t.length = 4;
    t.name = "Upper zone";
    t.notes = {{69, 1.25, .30, .795f, 15, .8425f}, {76, 1.48, .25, .69f, 14, .52f}};
    t.controls = {{M::cc, 16, 101, 0, .01},   {M::cc, 16, 100, 6, .03},   {M::cc, 16, 6, 3, .05},
                  {M::cc, 16, 101, 127, .07}, {M::cc, 16, 100, 127, .09}, {M::cc, 16, 66, 127, 1.37},
                  {M::cc, 16, 66, 0, 2.1}};
    ok(midiComp::addTake(comp, t));
    ok(midiComp::selectRange(comp, t.id, 1., 3.5));
    auto reference = comp;
    reference.midiComp = {};
    reference.controls.clear();
    for (auto &n : reference.notes)
        if (n.pitch == 69)
            n.length = 2.1 - n.beat;
    auto oracle = print(reference, "Pre-held upper member");
    identical(print(comp, "Chased zone"), oracle,
              "Compiled RPN configuration did not reach the actual instrument");
    auto authored = comp;
    authored.midiComp = {};
    identical(print(authored, "Authored simultaneous RPN"), oracle,
              "Authored RPN transaction lost its wire order inside a plain clip");

    Clip handoff;
    handoff.length = 4;
    handoff.notes = {{55, 0, .5, .8f, 4, .4f}};
    handoff.controls = {{M::cc, 4, 66, 127, .1}, {M::cc, 4, 66, 0, 3.5}};
    ok(midiComp::create(handoff));
    MidiTake a;
    a.length = 4;
    a.name = "Sostenuto answer";
    a.notes = {{71, .1, .4, .72f, 4, .7f},
               {73, .7, .15, .7f, 4, .5f},
               {75, 2.2, .2, .82f, 4, .6f},
               {67, 2., .13, .65f, 5, .55f}};
    a.controls = {{M::cc, 4, 66, 127, .25}, {M::cc, 4, 66, 0, 3.5}};
    ok(midiComp::addTake(handoff, a));
    ok(midiComp::selectRange(handoff, a.id, 2., 3.5));
    Clip held;
    held.length = 4;
    held.notes = {{55, 0, 2., .8f, 4, .4f},
                  {71, 2., 1.5, .72f, 4, .7f},
                  {67, 2., .13, .65f, 5, .55f},
                  {75, 2.2, .2, .82f, 4, .6f}};
    identical(print(handoff, "Pedal hand-off"), print(held, "Equivalent held notes"),
              "CC66 up / captured On / CC66 down / Off at the splice");
    return comp;
}
void rollingCompSeek(Engine &engine, const Clip &comp, const String &external, const File &folder)
{
    withGeneratedAudioOutput(
        engine,
        [&](const std::function<AudioBuffer<float>()> &callback)
        {
            auto capture = [&](const String &id)
            {
                Session s;
                s.folder = folder;
                s.bpm = 120;
                s.master = 1;
                s.songEnd = 4;
                s.bars = 1;
                auto t = makeTrack("midi", "Upper zone", 0);
                t.instrument = "vector";
                t.instrumentPlugin.identifier = id;
                // Compare the same sound: a fresh VST3 opens on Aurora Ceiling, while a legacy
                // native slot with no authored state retains its original Classic defaults.
                if(id=="vector")t.instrumentPlugin=factorySound::patch("vector","Stack / Aurora Ceiling");
                t.gain = 1;
                t.clips = {comp};
                s.tracks = {t};
                engine.stop();
                auto issue = engine.setSession(s);
                check(issue.isEmpty(), issue);
                engine.seek(0.);
                engine.play();
                for (int n = 0; n < 5; ++n)
                    callback();
                engine.seek(1.8); // Member 15's key is physically up; manager 16 still holds it in sostenuto.
                auto head = callback();
                int block = head.getNumSamples();
                AudioBuffer<float> out(2, 48 * block);
                for (int n = 0; n < 48; ++n)
                {
                    auto part = n == 0 ? std::move(head) : callback();
                    for (int c = 0; c < 2; ++c)
                        out.copyFrom(c, n * block, part, c, 0, block);
                }
                engine.stop();
                return out;
            };
            auto native = capture("vector"), vst = capture(external);
            check(native.getMagnitude(0, native.getNumSamples()) > .01f,
                  "Rolling seek reference should chase the sustained member.");
            for (int c = 0; c < 2; ++c)
                check(std::memcmp(native.getReadPointer(c), vst.getReadPointer(c),
                                  sizeof(float) * size_t(native.getNumSamples())) == 0,
                      "Rolling VST3 seek must preserve manager configuration, pedal capture and the native "
                      "held note PCM.");
        });
}

} // namespace
void checkMidiExpression(const File &vstFolder)
{
    Project p;
    scheduling();
    fileRoundTrip(p.folder);
    captureStream(p.folder);
    Engine host;
    audible(host, p.folder, "synth");
    compTransport(host, p.folder, "vector");
    if (vstFolder == File{})
        return;
    auto found = host.scanPlugins(FileSearchPath(vstFolder.getFullPathName()), false);
    bool ember = false, vector = false;
    for (const auto &desc : found)
        if (File(desc.fileOrIdentifier).isAChildOf(vstFolder))
        {
            if (desc.name == "Ember Synth")
            {
                audible(host, p.folder, desc.createIdentifierString());
                ember = true;
            }
            if (desc.name == "Vector Poly")
            {
                auto id = desc.createIdentifierString();
                auto comp = compTransport(host, p.folder, id);
                rollingCompSeek(host, comp, id, p.folder);
                vector = true;
            }
        }
    check(ember && vector,
          "Packaged Ember Synth and Vector Poly VST3s must both be available for the hosted recording test.");
}
} // namespace studio
