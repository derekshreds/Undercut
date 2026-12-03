// Generate a small original performance through Undercut's actual MIDI collector,
// device callback, cycle recorder, take placement and immutable recovery API.
#include "Builtins.h"
#include "Source/Engine/Engine.h"
#include "Source/Model/Conductor.h"
#include "Source/Model/MidiFiles.h"
#include <algorithm>
#include <filesystem>
#include <iostream>

namespace studio
{
void withGeneratedAudioOutput(Engine&,
                              const std::function<void(const std::function<juce::AudioBuffer<float>()>&)>&);
}
namespace
{
using namespace studio;
using namespace juce;
using Frame = std::int64_t;
void check(bool good, const String& why)
{
    if (!good)
        throw std::runtime_error(why.toStdString());
}
void ok(Result r) { check(r.wasOk(), r.getErrorMessage()); }
void ok(const String& why) { check(why.isEmpty(), why); }
Note note(int pitch, double at, double length, float velocity = 0.75f, int ch = 1)
{
    Note n;
    n.pitch = pitch;
    n.beat = at;
    n.length = length;
    n.velocity = velocity;
    n.channel = ch;
    return n;
}
Clip phrase(const String& name, double beat, double length, std::initializer_list<Note> notes)
{
    Clip c;
    c.name = name;
    c.beat = beat;
    c.length = length;
    c.notes = notes;
    return c;
}
} // namespace
int main(int argc, char** argv)
{
    ScopedJuceInitialiser_GUI init;
    try
    {
        check(argc == 2, "NightRelay /new/project/folder");
        auto dir = File::getCurrentWorkingDirectory().getChildFile(argv[1]);
        check(!dir.exists(), "Choose a new fixture directory");
        ok(createLayout(dir));
        Session s;
        s.folder = dir;
        s.name = "Night Relay";
        s.bpm = 110;
        s.bars = 5;
        s.loopStart = 4;
        s.loopEnd = 11;
        s.loopEnabled = true;
        s.tempos = {{4, 110, true}, {11, 126, false}, {14, 116, false}};
        s.meters = {{2, 3, 4}, {4, 4, 4}};
        s.songEnd = 18;
        s.master = .85f;
        s.exportTailSeconds = .7;
        s.renderBits = 24;
        auto keys = makeTrack("midi", "Relay keys", 0), bass = makeTrack("midi", "Night carrier", 1);
        keys.instrument = "vector";
        keys.instrumentPlugin.identifier = "vector";
        keys.armed = true;
        keys.gain = .65f;
        if (auto voice = createBuiltin("vector"))
        {
            voice->setCurrentProgram(1);
            MemoryBlock state;
            voice->getStateInformation(state);
            keys.instrumentPlugin.state = state.toBase64Encoding();
        }
        bass.instrument = "synth";
        bass.gain = .32f;
        bass.pan = -.11f;
        keys.clips.push_back(
            phrase("Call sign", 0, 3.75,
                   {note(62, .12, .72), note(69, .95, .37), note(65, 1.49, .78), note(72, 2.76, .72)}));
        keys.clips.push_back(phrase("Relay takes", 4, 7,
                                    {note(62, .12, .67), note(69, 1.88, .67), note(65, 3.47, .34),
                                     note(72, 5., .92), note(67, 6.11, .57)}));
        keys.clips.push_back(
            phrase("Last light", 11, 7,
                   {note(70, .12, 1.2), note(67, 1.55, .66), note(65, 2.28, .8), note(62, 3.5, 2.45)}));
        Clip low;
        low.name = "Night pulse";
        low.beat = 0;
        low.length = 18;
        for (int i = 0; i < 35; ++i)
        {
            const double q = i * .5;
            int root = q < 4 ? 38 : q < 8 ? 43 : q < 11 ? 41 : q < 14 ? 34 : 38;
            low.notes.push_back(note(root + (i % 7 == 6 ? 7 : 0), q, .22 + (i % 4 == 0 ? .16 : 0),
                                     float(i % 2 == 0 ? .7 : .44)));
        }
        bass.clips = {low};
        s.tracks = {keys, bass};
        s.manifestName = "Before recording.undercut";
        ok(saveSession(s));
        const auto raw = dir.getChildFile("Sources/Recordings/Night Relay - original performance.mid");
        Engine engine;
        ok(engine.setSession(s));
        const ConductorMap map(s);
        const double startBeat = 6.125;
        const Frame first = map.beatToFrame(startBeat, 48000), in = map.beatToFrame(4, 48000),
                    out = map.beatToFrame(11, 48000), period = out - in;
        const Frame head = out - first;
        const double introductory = 11 - startBeat;
        auto elapsed = [&](double q) -> Frame
        {
            if (q < introductory)
                return map.beatToFrame(startBeat + q, 48000) - first;
            const double rel = q - introductory;
            auto pass = Frame(std::floor(rel / 7.));
            return head + pass * period + map.beatToFrame(4 + rel - 7 * pass, 48000) - in;
        };
        struct E
        {
            Frame at;
            MidiMessage message;
        };
        std::vector<E> stream;
        auto add = [&](double q, MidiMessage m) { stream.push_back({elapsed(q), m}); };
        auto play = [&](int ch, int pitch, double q, double len, int velocity, int release)
        {
            add(q, MidiMessage::noteOn(ch, pitch, uint8(velocity)));
            add(q + len, MidiMessage::noteOff(ch, pitch, uint8(release)));
        };
        add(0, MidiMessage::controllerEvent(2, 101, 0));
        add(.01, MidiMessage::controllerEvent(2, 100, 0));
        add(.02, MidiMessage::controllerEvent(2, 6, 4));
        add(.03, MidiMessage::controllerEvent(2, 1, 15));
        play(2, 65, .1, .77, 92, 37);
        play(2, 67, 1.28, .84, 87, 32);
        play(3, 72, 2.46, .71, 101, 48);
        add(3.46, MidiMessage::controllerEvent(2, 64, 127));
        play(2, 69, 3.72, 1.34, 107, 84);
        add(4.03, MidiMessage::pitchWheel(2, 9182));
        add(introductory + .26, MidiMessage::controllerEvent(2, 64, 0));
        add(introductory + .28, MidiMessage::pitchWheel(2, 8192));
        const std::array<int, 8> firstLine{62, 69, 72, 70, 67, 65, 69, 67},
            lastLine{65, 69, 74, 72, 70, 67, 65, 62};
        const std::array<double, 8> q{.38, 1.11, 1.91, 2.78, 3.63, 4.61, 5.53, 6.27};
        for (int pass = 0; pass < 2; ++pass)
            for (int i = 0; i < 8; ++i)
            {
                int ch = i % 3 == 2 ? 3 : 2, pitch = (pass ? lastLine : firstLine)[size_t(i)];
                double at = introductory + 7 * pass + q[size_t(i)] + (pass && i % 2 ? .08 : 0);
                play(ch, pitch, at, i % 3 == 0 ? .68 : .47, 82 + (3 * i + 5 * pass) % 30, 33 + 5 * i);
                if (i == 2 || i == 5)
                {
                    add(at + .12, MidiMessage::aftertouchChange(ch, pitch, 42 + i * 6));
                    add(at + .19, MidiMessage::channelPressureChange(ch, 38 + i * 8));
                }
                if (i == 3)
                {
                    add(at + .08, MidiMessage::pitchWheel(ch, 10012));
                    add(at + .36, MidiMessage::pitchWheel(ch, 8192));
                }
                add(at + .04, MidiMessage::controllerEvent(ch, 74, 47 + pass * 10 + 4 * i));
                add(at + .06, MidiMessage::controllerEvent(ch, 1, 20 + pass * 9 + 5 * i));
            }
        const auto last = introductory + 14.;
        play(3, 74, last + .11, .76, 111, 53);
        play(2, 69, last + 1.12, .79, 92, 41);
        add(last + 1.29, MidiMessage::pitchWheel(2, 9444));
        add(last + 1.84, MidiMessage::pitchWheel(2, 8192));
        std::stable_sort(stream.begin(), stream.end(), [](auto& a, auto& b) { return a.at < b.at; });
        MidiCycleCapture take;
        size_t sent = 0;
        Frame deviceFrames = 0;
        withGeneratedAudioOutput(engine,
                                 [&](const auto& pull)
                                 {
                                     engine.seek(startBeat);
                                     ok(engine.beginMidiCycleRecording(s, keys.id, raw));
                                     while (deviceFrames < elapsed(last + 2.3))
                                     {
                                         while (sent < stream.size() && stream[sent].at < deviceFrames + 256)
                                             engine.sendMidiInput(stream[sent++].message);
                                         pull();
                                         deviceFrames += 256;
                                     }
                                     ok(engine.finishMidiCycleRecording(take));
                                 });
        check(take.takes.size() == 4 && sent == stream.size() && take.frames == deviceFrames,
              "real generated callback capture did not match its clock");
        int clip = -1;
        bool changed = false;
        ok(placeMidiCycle(s, 0, take, clip, &changed));
        check(changed, "place generated take");
        s.loopEnabled = false;
        s.manifestName = "Session.undercut";
        ok(saveSession(s));
        MidiCycleCapture recovered;
        ok(readMidiCycle(midiCycleReceipt(raw), recovered));
        Session again;
        ok(loadSession(dir.getChildFile("Before recording.undercut"), again));
        ok(placeMidiCycle(again, 0, recovered, clip));
        again.loopEnabled = false;
        again.manifestName = "Recovered passes.undercut";
        ok(saveSession(again));
        const auto& live = s.tracks[0].clips[size_t(clip)];
        check(live.midiComp.takes.size() == 5 &&
                  again.tracks[0].clips[size_t(clip)].notes.size() == live.notes.size(),
              "recover actual expressive folder");
        ok(engine.exportAudio(s, dir.getChildFile("Mixdowns/Night Relay.wav")));
        ok(exportMidi(s, 0, dir.getChildFile("Sources/MIDI/Night Relay - edited performance.mid")));
        auto version = s;
        ok(placeMidiCycle(version, 0, recovered, clip, &changed));
        check(!changed, "duplicate recovery changed the source folder");
        std::cout << "Night Relay / " << sent << " played channel messages / " << deviceFrames << " frames / "
                  << take.takes.size() << " passes / loop 4..11 quarters, start " << take.startBeat
                  << " / 48 kHz, 256 frames.\n";
        for (const auto& p : take.takes)
            std::cout << p.name << ": start " << p.start << " length " << p.length << ", " << p.notes.size()
                      << " notes, " << p.controls.size() << " expressive events.\n";
        return 0;
    }
    catch (const std::exception& e)
    {
        std::cerr << e.what() << "\n";
        return 1;
    }
}
