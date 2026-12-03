#include "../Source/Engine/Engine.h"
#include "../Source/Model/MidiCycle.h"
#include "../Source/Model/MidiComp.h"
#include "../Source/Model/MidiExpression.h"
#include "../Source/Model/Conductor.h"
#include <filesystem>
#include <iostream>
#include <juce_audio_formats/juce_audio_formats.h>
#include <juce_cryptography/juce_cryptography.h>
#include <stdexcept>

namespace studio
{
void withGeneratedAudioOutput(Engine&,
                              const std::function<void(const std::function<juce::AudioBuffer<float>()>&)>&);
namespace
{
using namespace juce;
void cycleRequire(bool result, const String& why)
{
    if (!result)
        throw std::runtime_error(("MIDI cycle: " + why).toStdString());
}
void cycleOk(Result r) { cycleRequire(r.wasOk(), r.getErrorMessage()); }
struct CycleArea
{
    File dir = File(String::fromUTF8(std::filesystem::temp_directory_path().u8string().c_str()))
                   .getChildFile("Undercut-midi-cycle-" + Uuid().toString());
    CycleArea() { cycleOk(createLayout(dir)); }
    ~CycleArea() { dir.deleteRecursively(); }
};
} // namespace
void checkMidiCycle()
{
    CycleArea area;
    Session s;
    s.folder = area.dir;
    s.bpm = 120;
    s.bars = 2;
    s.loopEnabled = true;
    s.loopStart = 1;
    s.loopEnd = 2;
    auto track = makeTrack("midi", "Recorded keys", 0);
    track.armed = true;
    s.tracks = {track};
    auto raw = area.dir.getChildFile("Sources/Recordings/Passes.mid");
    MidiCycleCapture capture;
    {
        MidiCycleRecorder recorder(s, track.id, raw);
        cycleOk(recorder.reserveFiles());
        recorder.setClock(48000, 36000, 24000, 48000, 1.5, 1., 2.);
        cycleOk(recorder.openJournal());
        MidiBuffer block;
        block.addEvent(MidiMessage::noteOn(3, 63, .7f), 0);
        block.addEvent(MidiMessage::noteOn(4, 72, (uint8)72), 100);
        block.addEvent(MidiMessage::controllerEvent(4, 66, 127), 200);
        block.addEvent(MidiMessage::noteOff(4, 72, (uint8)56), 900);
        block.addEvent(MidiMessage::pitchWheel(3, 11234), 11999);
        block.addEvent(MidiMessage::controllerEvent(4, 66, 0), 24035);
        block.addEvent(MidiMessage::noteOff(3, 63, (uint8)33), 18000);
        recorder.push(block, 61000);
        cycleOk(recorder.finish(capture));
    }
    cycleRequire(capture.takes.size() == 4, "partial, complete, silent and final passes");
    cycleRequire(!capture.takes[0].notes.empty() && !capture.takes[1].notes.empty(), "held note crosses loop");
    cycleRequire(capture.takes[2].notes.empty(), "empty pass retained");
    MidiCycleCapture reopened;
    cycleOk(readMidiCycle(raw, reopened));
    cycleRequire(reopened.takes.size() == capture.takes.size(), "receipt restore");
    int selected = -1;
    cycleOk(placeMidiCycle(s, 0, capture, selected));
    cycleRequire(selected >= 0, "placed take folder");
    const int total = int(s.tracks[0].clips.size());
    cycleOk(placeMidiCycle(s, 0, reopened, selected));
    cycleRequire(int(s.tracks[0].clips.size()) == total, "recovery is idempotent");
    {
        // Real device/collector callbacks; a short, ramped off-grid loop crosses
        // inside 256-frame callbacks while the musician's note and pedal are held.
        auto live = s;
        live.tracks[0].clips.clear();
        live.bpm = 117;
        live.tempos = {{0, 117, true}, {2.4, 166, false}};
        live.loopStart = .311;
        live.loopEnd = .3487;
        live.meters = {{1, 7, 8}};
        live.tracks[0].instrument = "synth";
        live.tracks[0].armed = true;
        ConductorMap m(live);
        const auto lin = m.beatToFrame(live.loopStart, 48000), lout = m.beatToFrame(live.loopEnd, 48000);
        Engine engine;
        cycleRequire(engine.setSession(live).isEmpty(), "load generated callback session");
        MidiCycleCapture real;
        withGeneratedAudioOutput(
            engine,
            [&](const auto& pull)
            {
                engine.seek(.334);
                const auto before = m.beatToFrame(.334, 48000);
                auto file = area.dir.getChildFile("Sources/Recordings/Actual device.mid");
                cycleRequire(engine.beginMidiCycleRecording(live, track.id, file).isEmpty(),
                             "arm actual callback cycle");
                for (auto event :
                     {MidiMessage::controllerEvent(5, 101, 0), MidiMessage::controllerEvent(5, 100, 0),
                      MidiMessage::controllerEvent(5, 6, 12), MidiMessage::controllerEvent(5, 64, 127),
                      MidiMessage::pitchWheel(5, 9347), MidiMessage::channelPressureChange(5, 72),
                      MidiMessage::noteOn(5, 67, (uint8)111), MidiMessage::aftertouchChange(5, 67, 58)})
                    engine.sendMidiInput(event);
                pull();
                AudioBuffer<float> sound;
                for (int j = 0; j < 15; ++j)
                    sound = pull();
                cycleRequire(sound.getMagnitude(0, sound.getNumSamples()) > 1.e-4f,
                             "loop wrap killed a live held note");
                engine.sendMidiInput(MidiMessage::noteOff(5, 67, (uint8)92));
                pull();
                for (int j = 0; j < 8; ++j)
                    pull();
                engine.sendMidiInput(MidiMessage::controllerEvent(5, 64, 0));
                pull();
                for (int j = 0; j < 9; ++j)
                    pull();
                const int blocks = 35;
                cycleRequire(engine.midiCyclePass() == 1 + (before - lin + blocks * 256) / (lout - lin),
                             "live pass number");
                cycleRequire(engine.position() >= live.loopStart - 1.e-5 && engine.position() < live.loopEnd,
                             "MIDI cycle transport wraps");
                cycleOk(engine.finishMidiCycleRecording(real));
                cycleRequire(real.frames == blocks * 256 && real.startFrame == before && real.loopIn == lin &&
                                 real.loopOut == lout,
                             "captured real sample clock");
                cycleRequire(engine.midiCyclePass() == 0 && !engine.playing(), "cycle stopped");
                // Legacy continuous capture remains unwrapped even with loop playback enabled.
                engine.seek(.334);
                cycleRequire(engine.beginMidiRecording().isEmpty(), "begin continuous capture");
                engine.sendMidiInput(MidiMessage::noteOn(2, 42, (uint8)90));
                pull();
                for (int j = 0; j < 9; ++j)
                    pull();
                engine.sendMidiInput(MidiMessage::noteOff(2, 42, (uint8)45));
                pull();
                cycleRequire(engine.position() > live.loopEnd, "continuous recording still passes Loop Out");
                auto linear = engine.endMidiPerformance();
                cycleRequire(linear.notes.size() == 1 && linear.notes[0].channel == 2,
                             "continuous capture compatibility");
            });
        bool carried = false, pressure = false, bend = false, release = false, silent = false;
        for (const auto& pass : real.takes)
        {
            for (const auto& n : pass.notes)
            {
                carried |= n.pedalCarry;
                release |= n.channel == 5 && std::abs(n.releaseVelocity - 92 / 127.f) < 1.e-6;
            }
            for (const auto& m : pass.controls)
            {
                pressure |= m.type == MidiControlType::polyPressure && m.value == 58;
                bend |= m.type == MidiControlType::pitchBend && m.value == 9347;
            }
            if (pass.notes.empty())
                silent = true;
        }
        cycleRequire(carried && pressure && bend && release && silent,
                     "expressive per-pass chase, pedal carry, release and silence");
        MidiCycleCapture subset;
        cycleOk(readMidiCycle(real.receipt, subset, 2, 3));
        cycleRequire(subset.takes.size() == 2 && subset.takes[0].sourcePass == 2 &&
                         subset.totalPasses == int(real.takes.size()),
                     "bounded recovery selection");
        MidiFile imported;
        auto file = real.midiFile.createInputStream();
        cycleRequire(file && imported.readFrom(*file) && imported.getNumTracks() == 1, "portable original SMF");
        bool foundOff = false, foundRpn = false, foundTempo = false;
        for (auto* e : *imported.getTrack(0))
        {
            const auto& m = e->message;
            foundOff |= m.isNoteOff() && m.getChannel() == 5 && m.getVelocity() == 92;
            foundRpn |= m.isController() && m.getControllerNumber() == 6 && m.getControllerValue() == 12;
            foundTempo |= m.isTempoMetaEvent();
        }
        cycleRequire(foundOff && foundRpn && foundTempo,
                     "SMF preserves channel event bytes, release velocity and clock");
        std::cout << "MIDI callback capture: " << real.takes.size() << " passes over " << real.frames
                  << " frames, including pedal-latched and silent coverage.\n";
    }
    {
        // Overlaps retain their unselected source, cropped tails and an exact working revision.
        auto overlaps = s;
        auto& clips = overlaps.tracks[0].clips;
        clips.clear();
        Clip left;
        left.beat = .5;
        left.length = .88;
        left.notes = {{45, .05, .75, .7f}};
        Clip right;
        right.beat = 1.7;
        right.length = .85;
        right.notes = {{55, .04, .71, .65f}};
        clips = {left, right};
        int result = -1;
        bool changed = false;
        cycleOk(placeMidiCycle(overlaps, 0, reopened, result, &changed));
        cycleRequire(changed && result >= 0 && clips.size() == 3 && std::abs(clips[0].length - .5) < 1.e-9 &&
                         std::abs(clips[1].beat - 2.) < 1.e-9,
                     "outer regions survive consolidation");
        cycleRequire(!clips[size_t(result)].midiComp.takes.front().notes.empty(),
                     "underlying overlap preserved in original take");
        cycleOk(placeMidiCycle(overlaps, 0, reopened, result, &changed));
        cycleRequire(!changed && clips.size() == 3, "idempotent placement status");
        cycleOk(saveSession(overlaps));
        Session loaded;
        cycleOk(loadSession(area.dir.getChildFile(overlaps.manifestName), loaded));
        cycleRequire(loaded.tracks[0].clips[size_t(result)].midiComp.takes.size() ==
                         clips[size_t(result)].midiComp.takes.size(),
                     "saved folder reopening");
    }
    {
        // Destroy a recorder without finishing. A torn trailing packet cannot
        // erase the already flushed silence/event frame count.
        auto f = area.dir.getChildFile("Sources/Recordings/Interrupted.mid");
        {
            MidiCycleRecorder recorder(s, track.id, f);
            cycleOk(recorder.reserveFiles());
            recorder.setClock(48000, 24000, 24000, 48000, 1, 1, 2);
            cycleOk(recorder.openJournal());
            MidiBuffer one;
            one.addEvent(MidiMessage::noteOn(4, 61, (uint8)100), 21);
            recorder.push(one, 1900);
            MidiCycleCapture busy;
            cycleRequire(readMidiCycle(f, busy).failed(), "active journal cannot be recovered concurrently");
        }
        {
            auto append = f.withFileExtension(".midcycle.data").createOutputStream();
            cycleRequire(bool(append), "open partial checkpoint");
            append->write("partial", 7);
        }
        MidiCycleCapture recovered;
        cycleOk(readMidiCycle(midiCycleReceipt(f), recovered));
        cycleRequire(recovered.recovered && recovered.frames == 1900 && recovered.takes.size() == 1 &&
                         !recovered.takes[0].notes.empty() && f.existsAsFile(),
                     "interrupted capture recovery");
        MidiCycleCapture twice;
        cycleOk(readMidiCycle(f, twice));
        cycleRequire(twice.takes[0].id == recovered.takes[0].id, "recovered pass identity is stable");
        auto backup = f.withFileExtension(".backup");
        cycleRequire(f.moveFileTo(backup), "hold original test SMF");
        cycleOk(readMidiCycle(f, twice));
        cycleRequire(SHA256(f) == SHA256(backup), "regeneration is exact");
        {
            auto append = f.createOutputStream();
            append->writeByte('x');
        }
        cycleRequire(readMidiCycle(f, twice).failed(), "tampered SMF rejected");
    }
    {
        // Stop at the declared limit without allocating thousands of events or
        // manufacturing an extra pass at an exact end boundary.
        auto veryShort = s;
        veryShort.loopStart = 0.;
        veryShort.loopEnd = 1. / 24000.;
        MidiCycleRecorder recorder(veryShort, track.id,
                                   area.dir.getChildFile("Sources/Recordings/Pass limit.mid"));
        cycleOk(recorder.reserveFiles());
        recorder.setClock(48000, 0, 0, 1, 0, 0, 1. / 24000.);
        cycleOk(recorder.openJournal());
        MidiBuffer none;
        recorder.push(none, 5000);
        cycleRequire(recorder.problem().isNotEmpty(), "pass limit surfaced");
        MidiCycleCapture bounded;
        cycleOk(recorder.finish(bounded));
        cycleRequire(bounded.frames == MidiCycleRecorder::maxPasses &&
                         bounded.takes.size() == MidiCycleRecorder::maxPasses && bounded.warning.isNotEmpty(),
                     "bounded silent pass materialization");
    }

    {
        auto f = area.dir.getChildFile("Sources/Recordings/Queued.mid"),
             g = area.dir.getChildFile("Sources/Recordings/On shutdown.mid");
        {
            Engine engine;
            auto midi = s;
            midi.tracks.front().clips.clear();
            cycleRequire(engine.setSession(midi).isEmpty(), "load drain fixture");
            withGeneratedAudioOutput(
                engine,
                [&](const auto& pull)
                {
                    cycleRequire(engine.beginMidiCycleRecording(midi, track.id, f).isEmpty(),
                                 "arm queued finish");
                    pull();
                    pull();
                    engine.finishMidiCycleRecordingAsync({});
                    cycleRequire(!engine.playing() && engine.midiCyclePass() == 0,
                                 "async stop detaches capture immediately");
                    cycleRequire(engine.beginMidiCycleRecording(midi, track.id, g).isEmpty(),
                                 "new capture while prior finalizes");
                    pull();
                    pull();
                    pull(); // Leave the new recorder active when the engine closes.
                });
        }
        MidiCycleCapture queued, active;
        cycleOk(readMidiCycle(f, queued));
        cycleOk(readMidiCycle(g, active));
        cycleRequire(queued.frames == 512 && active.frames == 768 && !queued.recovered && !active.recovered,
                     "engine shutdown drains queued and still-active captures without pumping messages");
    }
    {
        auto file = area.dir.getChildFile("Sources/Recordings/Latched on stop.mid");
        MidiCycleCapture archived;
        {
            MidiCycleRecorder recorder(s, track.id, file);
            cycleOk(recorder.reserveFiles());
            recorder.setClock(48000, 24000, 24000, 48000, 1, 1, 2);
            cycleOk(recorder.openJournal());
            MidiBuffer b;
            b.addEvent(MidiMessage::noteOn(4, 67, (uint8)87), 1);
            b.addEvent(MidiMessage::controllerEvent(4, 66, 127), 7);
            b.addEvent(MidiMessage::noteOff(4, 67, (uint8)49), 27);
            recorder.push(b, 6000);
            cycleOk(recorder.finish(archived));
        }
        MidiFile smf;
        auto input = file.createInputStream();
        cycleRequire(input && smf.readFrom(*input), "open latched SMF");
        input.reset();
        bool transmitted = false, terminal = false;
        for (auto* e : *smf.getTrack(0))
        {
            auto& m = e->message;
            if (m.getChannel() == 4 && m.isController() && m.getControllerNumber() == 66)
            {
                transmitted |= m.getControllerValue() == 127 && m.getTimeStamp() < 100.;
                terminal |= m.getControllerValue() == 0 && m.getTimeStamp() == .25 * smf.getTimeFormat();
            }
        }
        auto metadata = JSON::parse(archived.receipt);
        cycleRequire(transmitted && terminal && int(metadata["events"]) == 3 &&
                         bool(metadata["closeSostenutoAtEnd"]),
                     "SMF releases latched sostenuto at Stop while preserving three raw events");
        for (const auto& ctrl : archived.takes.front().controls)
            cycleRequire(ctrl.type != MidiControlType::cc || ctrl.number != 66 || ctrl.value != 0,
                         "terminal SMF cleanup must stay outside the performed take");
        const auto digest = SHA256(file);
        cycleRequire(file.deleteFile(), "remove generated test SMF");
        MidiCycleCapture restored;
        cycleOk(readMidiCycle(archived.receipt, restored));
        cycleRequire(SHA256(file) == digest, "regenerated SMF preserves sostenuto cleanup");
    }
    {
        // Both clips contribute notes in the punch. The first clip owns filter
        // and pedal values while the second note is released beneath its pedal.
        auto previous = s;
        previous.renderBits = 32;
        previous.master = 1;
        auto& t = previous.tracks.front();
        t.clips.clear();
        t.instrument = "synth";
        t.gain = 1;
        t.armed = false;
        Clip owner;
        owner.beat = .5;
        owner.length = 1.1;
        owner.notes = {{56, .58, .41, .8f}, {64, .88, .13, .6f}};
        owner.controls = {{MidiControlType::cc, 1, 74, 11, .1}, {MidiControlType::cc, 1, 64, 127, .60}};
        Clip second;
        second.beat = 1.17;
        second.length = 1.23;
        second.notes = {{71, .12, .16, .81f}, {67, .59, .13, .7f}};
        t.clips = {owner, second};
        Engine engine;
        auto render = [&](const Session& model, const String& name)
        {
            auto file = area.dir.getChildFile("Mixdowns/" + name + ".wav");
            auto error = engine.exportAudio(model, file);
            cycleRequire(error.isEmpty(), error);
            WavAudioFormat format;
            std::unique_ptr<AudioFormatReader> reader(
                format.createReaderFor(file.createInputStream().release(), true));
            cycleRequire(reader && reader->usesFloatingPointData, "overlap reference render");
            AudioBuffer<float> data(2, int(reader->lengthInSamples));
            cycleRequire(reader->read(&data, 0, data.getNumSamples(), 0, true, true),
                         "decode overlap reference");
            return data;
        };
        const auto before = render(previous, "Previous overlapping MIDI");
        auto recovered = previous;
        int folderIndex = -1;
        cycleOk(placeMidiCycle(recovered, 0, reopened, folderIndex));
        auto& baseline = recovered.tracks[0].clips[size_t(folderIndex)];
        cycleOk(midiComp::selectWhole(baseline, baseline.midiComp.takes.front().id));
        auto has = [&](int cc, int value)
        {
            for (auto& m : baseline.controls)
                if (m.type == MidiControlType::cc && m.channel == 1 && m.number == cc && m.value == value &&
                    std::abs(m.beat - .6) < 1.e-8)
                    return true;
            return false;
        };
        cycleRequire(has(74, 64) && has(64, 0),
                     "prior take retains the scheduler's internal clip-end filter and pedal resets");
        recovered.manifestName = "Original selected.undercut";
        cycleOk(saveSession(recovered));
        Session loaded;
        cycleOk(loadSession(area.dir.getChildFile(recovered.manifestName), loaded));
        const auto after = render(loaded, "Reopened prior overlapping MIDI");
        double worst = 0;
        for (int ch = 0; ch < 2; ++ch)
            for (int i = 0; i < before.getNumSamples(); ++i)
                worst = std::max(worst, std::abs(double(before.getSample(ch, i)) - after.getSample(ch, i)));
        cycleRequire(worst < 1.e-7,
                     "prior overlap waveform differs from the original after save/open: " + String(worst, 9));
    }
}
} // namespace studio
