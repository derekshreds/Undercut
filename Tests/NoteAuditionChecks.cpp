#include "../Source/Engine/Render.h"
#include "Builtins.h"
#include <filesystem>
#include <stdexcept>

namespace studio
{
using namespace juce;
void withGeneratedAudioOutput(Engine &,
                              const std::function<void(const std::function<AudioBuffer<float>()> &)> &);
namespace
{
void test(bool ok, const String &reason)
{
    if (!ok)
        throw std::runtime_error(("Piano-roll audition: " + reason).toStdString());
}
float rms(const AudioBuffer<float> &a)
{
    return std::max(a.getRMSLevel(0, 0, a.getNumSamples()), a.getRMSLevel(1, 0, a.getNumSamples()));
}
} // namespace
void checkNoteAudition(const File &vstFolder)
{
    auto dir = File(String::fromUTF8(std::filesystem::temp_directory_path().u8string().c_str()))
                   .getChildFile("Undercut-piano-" + Uuid().toString());
    ScopeGuard cleanup{[&] { dir.deleteRecursively(); }};
    test(createLayout(dir).wasOk(), "Cannot create calibration session");
    auto run = [&](bool external)
    {
        Engine engine;
        String instrument = "synth";
        if (external)
        {
            instrument.clear();
            for (const auto &d : engine.scanPlugins(FileSearchPath(vstFolder.getFullPathName()), false))
                if (d.name == "Ember Synth" && File(d.fileOrIdentifier).isAChildOf(vstFolder))
                    instrument = d.createIdentifierString();
            test(instrument.isNotEmpty(), "Supplied external Ember Synth not found");
        }
        Session s;
        s.folder = dir;
        s.bpm = 120;
        s.bars = 1;
        s.master = .83f;
        s.renderBits = 32;
        auto key = makeTrack("midi", "Piano", 0), other = makeTrack("midi", "Armed hardware", 1);
        auto group = makeTrack("group", "Keys group", 2), aux = makeTrack("return", "Parallel send", 3);
        key.instrument = instrument;
        key.gain = .63f;
        key.pan = .31f;
        key.outputId = group.id;
        auto saved = [](const String &id, int program, const String &param, float physical)
        {
            auto processor = createBuiltin(id);
            processor->setCurrentProgram(program);
            if (param.isNotEmpty())
                if (auto *p = dynamic_cast<RangedAudioParameter *>(findParameter(*processor, param)))
                    p->setValueNotifyingHost(p->convertTo0to1(physical));
            MemoryBlock state;
            processor->getStateInformation(state);
            return PluginSlot{id, state.toBase64Encoding()};
        };
        key.inserts = {saved("eq", 0, "trim", -3.f)};
        key.postFx = {saved("eq", 0, "air", 2.f)};
        aux.inserts = {saved("reverb", 1, {}, 0)}; // Tight drum room, wet return.
        key.sends = {{aux.id, .39f, false, true}};
        other.instrument = "pad";
        other.gain = 1;
        other.armed = true;
        group.gain = .56f;
        group.pan = -.11f;
        aux.gain = .75f;
        aux.pan = .23f;
        s.tracks = {key, other, group, aux};
        constexpr int heldFrames = 4096, blocks = 80, length = blocks * 256;
        auto ref = s;
        ref.songEnd = length / 24000.;
        Clip note;
        note.length = 4;
        note.notes = {{62, 0, heldFrames / 24000., .82f, 6}};
        ref.tracks[0].clips = {note};
        auto f = dir.getChildFile(external ? "Stems/Hosted.wav" : "Stems/Native.wav");
        test(engine.exportAudio(ref, f).isEmpty(), "Cannot bounce actual instrument reference");
        WavAudioFormat wav;
        std::unique_ptr<AudioFormatReader> reader(wav.createReaderFor(f.createInputStream().release(), true));
        AudioBuffer<float> expected(2, length);
        test(reader && reader->lengthInSamples == length && reader->read(&expected, 0, length, 0, true, true),
             "Incomplete stereo reference");
        test(expected.getRMSLevel(0, 1024, 2048) > .001f, "Instrument generated no reference sound");
        withGeneratedAudioOutput(
            engine,
            [&](const auto &block)
            {
                test(engine.setSession(s).isEmpty(), "Cannot load selected instrument");
                test(!engine.beginNoteAudition("deleted-track-id", 62) &&
                         !engine.beginNoteAudition(group.id, 62) && !engine.beginNoteAudition(key.id, 128),
                     "Accepted an unavailable target or non-MIDI pitch");
                engine.beginControllerLearn();
                auto token = engine.beginNoteAudition(key.id, 62, 6, .82f);
                test(token != 0, "Cannot audition the unarmed instrument");
                AudioBuffer<float> live(2, length);
                for (int i = 0; i < blocks; ++i)
                {
                    if (i == heldFrames / 256)
                    {
                        // The released target and every other channel are now unarmed: release/FX tails must
                        // still render.
                        s.tracks[1].armed = false;
                        engine.setMix(s);
                        engine.endNoteAudition(token);
                    }
                    auto data = block();
                    if (i == 8)
                        test(engine.level(1) < .000001f && engine.level(0) > .001f &&
                                 engine.level(2) > .001f && engine.level(3) > .001f,
                             "Preview reached an unrelated armed instrument or missed a group/send route");
                    for (int ch = 0; ch < 2; ++ch)
                        live.copyFrom(ch, i * 256, data, ch, 0, 256);
                }
                test(engine.position() == 0 && !engine.playing() && !engine.learnedController(),
                     "Audition altered transport or MIDI Learn");
                engine.cancelControllerLearn();
                double error = 0;
                for (int ch = 0; ch < 2; ++ch)
                    for (int i = 0; i < length; ++i)
                        error = std::max(error,
                                         std::abs(double(live.getSample(ch, i)) - expected.getSample(ch, i)));
                test(error < .00004,
                     "Selected-instrument preview, mixer path or release differs from song playback: " +
                         String(error, 8));
                test(live.getRMSLevel(0, heldFrames + 128, 256) > .0005f,
                     "Unarmed audition cut the instrument release");
                auto fade = [&]
                {
                    float last = 0;
                    for (int i = 0; i < 650; ++i)
                        last = rms(block());
                    return last;
                };
                test(fade() < .0002f, "Preview did not release");
                auto first = engine.beginNoteAudition(key.id, 63, 6);
                block();
                auto next = engine.beginNoteAudition(key.id, 70, 6);
                engine.endNoteAudition(first);
                test(next && next != first && rms(block()) > .001f,
                     "A stale mouse-up canceled the newer pitch");
                engine.endNoteAudition(next);
                fade();
                // Neither order of acquisition may release the real hardware note, even when both sources
                // address exactly the same key and channel on the actual processor.
                s.tracks[0].armed = true;
                engine.setMix(s);
                for (bool hardwareFirst : {true, false})
                {
                    const auto input = [&]
                    {
                        engine.sendMidiInput(MidiMessage::noteOn(6, 62, (uint8)104));
                        for (int i = 0; i < 12; ++i)
                            block();
                    };
                    if (hardwareFirst)
                        input();
                    auto handle = engine.beginNoteAudition(key.id, 62, 6);
                    for (int i = 0; i < 12; ++i)
                        block();
                    if (!hardwareFirst)
                        input();
                    engine.endNoteAudition(handle);
                    test(fade() > .001f, "Mouse-up cut a same-channel hardware note");
                    engine.sendMidiInput(MidiMessage::noteOff(6, 62));
                    test(fade() < .0002f, "Collision left an extra voice after the hardware key released");
                }
                s.tracks[0].armed = false;
                engine.setMix(s);
                auto beforePlay = engine.beginNoteAudition(key.id, 67);
                block();
                engine.play();
                test(!engine.beginNoteAudition(key.id, 62),
                     "The stopped-only preview was accepted while rolling");
                test(fade() < .0002f, "Transport start did not release the audition note");
                engine.stop();
                auto beforeRecord = engine.beginNoteAudition(key.id, 60);
                block();
                test(beforeRecord && engine.beginMidiRecording().isEmpty(),
                     "Cannot begin MIDI recording from the audition state");
                test(!engine.beginNoteAudition(key.id, 60), "Recording accepted a preview note");
                for (int i = 0; i < 4; ++i)
                    block();
                auto capture = engine.endMidiPerformance();
                test(capture.notes.empty() && capture.controls.empty(),
                     "Preview events leaked into a MIDI recording");
                auto stale = engine.beginNoteAudition(key.id, 65);
                block();
                auto removed = s;
                removed.tracks.erase(removed.tracks.begin());
                test(engine.setSession(removed).isEmpty(), "Cannot remove auditioned track");
                engine.endNoteAudition(stale);
                test(rms(block()) < .0002f && !engine.beginNoteAudition(key.id, 65),
                     "Removing the target retained an audition voice");
                test(beforePlay != 0, "Cannot start playback transition fixture");
                engine.devices().closeAudioDevice();
                test(!engine.beginNoteAudition(other.id, 64),
                     "Offline input interruption retained a playable token");
            });
    };
    run(false);
    if (vstFolder != File{})
        run(true);
}
} // namespace studio
