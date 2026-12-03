#include "Smoke.h"
#include "../Source/Model/Session.h"
#include "../Source/Model/FactoryProjects.h"
#include "../Source/Model/MidiFiles.h"
#include "../Source/Engine/Engine.h"
#include "Builtins.h"
#include <juce_audio_formats/juce_audio_formats.h>
#include <cmath>
#include <filesystem>
#include <iostream>
#include <optional>
#include <stdexcept>

namespace studio
{
void checkLinearPhase();
void checkHalo();
void checkSends();
void checkSendUi();
void checkInstrumentOutputs();
void checkInstrumentOutputRendering(const juce::File&);
void checkBuses();
void checkComping();
void checkTakeLanes();
void checkCyclePlacement();
void checkMultiband();
void checkParametricEQ();
void checkLatencyDesk();
void checkElasticModel();
void checkFreezeModel();
void checkFreezeRendering();
void checkFreezeUi();
void checkMidiComp();
void checkMidiCycle();
void checkMidiTakeUi();
void checkKeyLift();
void checkSpatialTake();
void checkTideRider();
void checkMeridian();
void checkEchoDelay();
void checkMotionEffects();
void checkAlloySaturator();
void checkPulseDuck();
void checkCrestTransient();
void checkPendulumPan();
void checkVectorStack();
void checkVectorStackUi();
void checkProductionNotesUi();
void checkPocketDial();
void checkSamplerSlices();
void checkSamplerStateFiles();
void checkMeridianPresetRoundTrip(const juce::File&);
void checkMeridianUi();
void checkClipGain();
void checkClipGainRendering();
void checkHostedClipGainRendering(const juce::File&);
void checkClipGainUi();
void checkClipLevels();
void checkControlRoomUi();
void checkParallax();
void checkParallaxUi();
void checkStereoMonitor();
void checkStereoReport();
void checkVectorMorphUi();
void checkVectorMorph();
void checkAudioQuantize();
void checkElasticRendering();
void checkWarpUi();
void checkSpectralFrequencyUi();
void checkSpectralDynamics();
void checkFrequencyProcessing();
void checkSpectralGraph();
void checkSpectralWorkbench();
void checkSpectralMonitor(const juce::File&);
void checkSpectralAnalyser();
void checkVectorSynth();
void checkLyria();
void stableAudioChecks();
void checkMixerLayout();
void checkReferenceAudition();
void checkRenderAnalysis();
void checkMasterDelivery();
void checkResampling();
void checkProjectVersions();
void checkProjectMedia();
void checkProjectMediaUi();
void checkProjectTransfer();
void checkChannelRack();
void checkSectionDelivery();
void checkSongSectionsUi();
void checkSectionMidiExport();
void checkSectionAutomation();
void checkSectionEdits();
void checkProjectPackage();
void checkProjectDevices(const juce::File&);
void checkPresetInterchange(const juce::File&);
void checkLoudnessMeter();
void checkSidechains(const juce::File&);
void checkBeacon();
void checkInstrumentPerformance();
void checkTimelineView();
void checkRangeRendering();
void checkAudioPerformanceCapture();
void checkAudioInputMonitoring();
void checkRoutedAudioInputs();
void checkSimultaneousAudioCapture();
void checkAudioPunch();
void checkQuantize();
void checkTimelineCommands();
void checkClipAutomationCopy();
void checkAutomationUI();
void checkWriteModes(const juce::File&);
void checkMidiLearn(const juce::File&);
void checkExactPoints(const juce::File&);
void checkConductor();
void checkBeatMapping();
void checkPitchMidi();
void checkBeatMapUi();
void checkConductorUi();
void checkConductorEngine(const juce::File&);
void checkNoteAudition(const juce::File&);
void checkMidiHotEdits();
void checkAutomationCurves(const juce::File&);
void checkMidiPerformance();
void checkGroove();
void checkScoreGuide();
void checkMidiExpression(const juce::File&);
void checkAutomation(const juce::File&);
namespace
{
using namespace juce;
using Buffer = AudioBuffer<float>;

void check(bool condition, const String& message)
{
    if (!condition) throw std::runtime_error(message.toStdString());
}
void check(const Result& result) { check(result.wasOk(), result.getErrorMessage()); }
void checkAudio(const String& error) { check(error.isEmpty(), error); }

struct TestDirectory
{
    File path = File(String::fromUTF8(std::filesystem::temp_directory_path().u8string().c_str()))
                    .getChildFile("UndercutTest-" + Uuid().toString());
    TestDirectory() { check(path.createDirectory()); }
    ~TestDirectory() { path.deleteRecursively(); }
};

Buffer readStereo(const File& file, const Session& s)
{
    WavAudioFormat format;
    std::unique_ptr<AudioFormatReader> r(format.createReaderFor(file.createInputStream().release(), true));
    check(r != nullptr, "Could not open rendered WAV " + file.getFileName());
    check(r->numChannels == 2 && r->bitsPerSample == 24 && r->sampleRate == 48000, "Unexpected WAV format");
    check(r->lengthInSamples == std::llround(s.bars * 4. * 60. / s.bpm * r->sampleRate), "Unexpected mix duration");
    Buffer audio(2, int(r->lengthInSamples));
    check(r->read(&audio, 0, audio.getNumSamples(), 0, true, true), "WAV decoding failed");
    return audio;
}

Buffer render(Engine& e, const Session& s, const File& f, int track = -1)
{
    checkAudio(e.exportAudio(s, f, track));
    return readStereo(f, s);
}

double difference(const Buffer& a, const Buffer& b)
{
    check(a.getNumSamples() == b.getNumSamples() && a.getNumChannels() == b.getNumChannels(), "Render sizes differ");
    double squared = 0;
    for (int ch = 0; ch < a.getNumChannels(); ++ch)
    {
        const float* x = a.getReadPointer(ch);
        const float* y = b.getReadPointer(ch);
        for (int i = 0; i < a.getNumSamples(); ++i)
        {
            const double d = double(x[i]) - y[i];
            squared += d * d;
        }
    }
    return std::sqrt(squared / (double(a.getNumSamples()) * a.getNumChannels()));
}

// Drive the plug-in through block processing, including the note release.
Buffer exercise(AudioProcessor& p, bool playNote)
{
    constexpr int frames = 48000, size = 256;
    constexpr double rate = 48000.;
    p.setRateAndBufferSizeDetails(rate, size);
    p.prepareToPlay(rate, size);
    Buffer audio(2, frames);
    audio.clear();
    if (!playNote)
        for (int i = 0; i < frames; ++i)
        {
            float sample = float(.98 * std::sin(2. * MathConstants<double>::pi * 55. * i / rate));
            for (int c = 0; c < 2; ++c) audio.setSample(c, i, sample);
        }
    for (int i = 0; i < frames; i += size)
    {
        const auto n = jmin(size, frames - i);
        Buffer block(audio.getArrayOfWritePointers(), 2, i, n);
        MidiBuffer midi;
        if (playNote && i == 0) midi.addEvent(MidiMessage::noteOn(1, 60, .82f), 0);
        constexpr int off = 32000;
        if (playNote && i <= off && i + n > off) midi.addEvent(MidiMessage::noteOff(1, 60), off - i);
        p.processBlock(block, midi);
    }
    p.releaseResources();
    check(std::isfinite(audio.getRMSLevel(0, 0, frames)), p.getName() + " produced an invalid sample");
    return audio;
}

void pluginChecks()
{
    Buffer synth, pad;
    for (const String id : { "synth", "pad", "eq", "compressor", "limiter" })
    {
        auto processor = createBuiltin(id);
        check(processor != nullptr && processor->getParameters().size() > 0, "Missing device " + id);
        auto* first = processor->getParameters().getFirst();
        first->setValueNotifyingHost(.22f);
        auto changed = first->getValue();
        MemoryBlock state;
        processor->getStateInformation(state);
        auto restored = createBuiltin(id);
        restored->setStateInformation(state.getData(), int(state.getSize()));
        check(state.getSize() && std::abs(restored->getParameters().getFirst()->getValue() - changed) < .002f, id + " state failed to round-trip");
        if (id == "synth" || id == "pad")
        {
            auto out = exercise(*restored, true);
            check(out.getRMSLevel(0, 0, out.getNumSamples()) > .001f, id + " did not respond to MIDI");
            (id == "synth" ? synth : pad) = std::move(out);
        }
        else
        {
            auto clean = createBuiltin(id);
            if (id == "eq") clean->getParameters().getFirst()->setValueNotifyingHost(0.f);
            auto out = exercise(*clean, false);
            const auto peak = out.getMagnitude(0, out.getNumSamples());
            const auto rms = out.getRMSLevel(0, 24000, 24000);
            check(peak > .001f && rms > .005f, id + " silenced the input");
            if (id == "eq") check(rms < .40f, "Low shelf failed to attenuate a 55 Hz tone");
            if (id == "compressor") check(rms < .40f, "Compressor failed to reduce a high-level tone");
            if (id == "limiter") check(peak <= Decibels::decibelsToGain(-1.f) + .0001f, "Limiter exceeded its ceiling");
        }
    }
    check(difference(synth, pad) > .005, "Pad and synth did not produce distinct sounds");
}

void midiRoundTrip()
{
    TestDirectory temp;
    Session session;
    session.folder = temp.path.getChildFile("MIDI project");
    check(createLayout(session.folder));
    auto track = makeTrack("midi", "Keys", 0);
    Clip c;
    c.beat = 1.5;
    c.length = 3.;
    c.notes = { { 60, .25, 1.125, .8f }, { 67, 2., 2.25, .55f } };
    track.clips.push_back(c);
    session.tracks.push_back(track);
    const auto file = temp.path.getChildFile("Phrase.mid");
    check(exportMidi(session, 0, file));
    check(importMidi(session, file, 8.));
    check(session.tracks.size() == 2, "SMF import did not create an instrument track");
    const auto& phrase = session.tracks.back().clips.front();
    check(phrase.beat == 8. && phrase.notes.size() == 2, "SMF lost note count or insertion position");
    check(File::isAbsolutePath(phrase.file) == false && session.folder.getChildFile(phrase.file).isAChildOf(session.folder.getChildFile("Sources/MIDI"))
          && session.folder.getChildFile(phrase.file).existsAsFile(), "Could not find collected SMF source");
    check(phrase.notes.front().pitch == 60 && std::abs(phrase.notes.front().beat - 1.75) < .002
          && std::abs(phrase.notes.front().length - 1.125) < .002 && std::abs(phrase.notes.front().velocity - .8f) <= 1.f / 127.f,
          "SMF lost note timing, velocity or pitch");
    check(phrase.notes.back().pitch == 67 && std::abs(phrase.notes.back().length - 1.) < .002, "SMF note extended beyond its clip");
}

Session relocateAndImport(const File& temp)
{
    Session s;
    const auto first = temp.getChildFile("Original project");
    check(makeDemo(first, s));
    check(!s.tracks.empty() && !s.tracks.front().clips.empty(), "Demo has no regions");
    const auto external = temp.getChildFile("Outside source.wav");
    check(first.getChildFile(s.tracks.front().clips.front().file).copyFileTo(external), "Could not stage an external audio source");
    const int oldTrackCount = int(s.tracks.size());
    check(importAudio(s, external, -1, 4.0));
    check(int(s.tracks.size()) == oldTrackCount + 1, "Audio import did not create a track");
    const auto imported = s.tracks.back().clips.front();
    check(!File::isAbsolutePath(imported.file) && s.folder.getChildFile(imported.file).isAChildOf(first.getChildFile("Sources/Audio")), "Import did not collect the audio");
    check(imported.beat == 4. && imported.length > 1., "Incorrect imported clip placement");
    check(saveSession(s));
    const auto moved = temp.getChildFile("Moved project");
    check(first.moveFileTo(moved), "Could not move test project");
    check(external.deleteFile(), "Could not remove external test source");
    Session loaded;
    check(loadSession(moved.getChildFile(sessionFile(s).getFileName()), loaded));
    check(loaded.name == s.name && loaded.bars == s.bars && loaded.bpm == s.bpm && loaded.tracks.size() == s.tracks.size(), "Project properties failed to round-trip");
    check(loaded.tracks.back().id == s.tracks.back().id && loaded.tracks.back().clips.front().file == imported.file, "Imported region failed to round-trip");
    for (const auto& t : loaded.tracks)
        for (const auto& c : t.clips)
            if (c.file.isNotEmpty()) check(loaded.folder.getChildFile(c.file).existsAsFile(), "Source missing after project relocation");
    for (const auto& directory : { "Sources/Audio", "Sources/Recordings", "Mixdowns", "Stems" })
        check(moved.getChildFile(directory).isDirectory(), "Missing project folder " + String(directory));
    return loaded;
}

void mixChecks(Engine& engine, Session demo)
{
    checkAudio(engine.setSession(demo));
    engine.capturePluginState(demo);
    const auto mixFile = demo.folder.getChildFile("Mixdowns/Demo.wav");
    const auto mix = render(engine, demo, mixFile);
    check(mix.getRMSLevel(0, 0, mix.getNumSamples()) > .005f, "Mixdown is silent");
    check(!demo.masterInserts.empty() && demo.masterInserts.front().state.isNotEmpty(), "Master insert was not captured");
    for (int i = 0; i < int(demo.tracks.size()); ++i)
    {
        auto stem = render(engine, demo, demo.folder.getChildFile("Stems/Track " + String(i + 1) + ".wav"), i);
        check(stem.getRMSLevel(0, 0, stem.getNumSamples()) > .0001f, "Silent stem " + demo.tracks[size_t(i)].name);
        if (i == 0)
        {
            auto isolated = demo;
            auto only = demo.tracks.front();
            isolated.tracks = { only };
            isolated.masterInserts.clear();
            isolated.masterPostFx.clear();
            isolated.master = 1;
            auto comparison = render(engine, isolated, demo.folder.getChildFile("Mixdowns/Isolated.wav"));
            check(difference(stem, comparison) < .00001, "Other tracks or master processing leaked into isolated stem");
        }
    }

    // Use the same source, seeking and resampling for both bounces so every
    // output frame can be compared against the expected linear envelope.
    auto automated = demo;
    automated.tracks = { demo.tracks.front() };
    automated.tracks.front().inserts.clear();
    automated.tracks.front().postFx.clear();
    automated.tracks.front().automation.clear();
    automated.masterInserts.clear();
    automated.masterPostFx.clear();
    automated.master = 1;
    automated.bars = 1;
    const auto base = render(engine, automated, demo.folder.getChildFile("Mixdowns/Base.wav"));
    automated.tracks.front().automation = { { 0., 0.f }, { 4., 1.f } };
    auto ramp = render(engine, automated, demo.folder.getChildFile("Mixdowns/Ramp.wav"));
    for (int i = 0; i < ramp.getNumSamples(); i += 83)
    {
        const auto expected = base.getSample(0, i) * i / float(ramp.getNumSamples());
        check(std::abs(ramp.getSample(0, i) - expected) < .00005f, "Automation did not produce a linear sample ramp");
    }
    automated.tracks.front().mute = true;
    auto muted = render(engine, automated, demo.folder.getChildFile("Mixdowns/Mute.wav"));
    check(muted.getMagnitude(0, muted.getNumSamples()) < .000001f, "Muted track still audible");
}

// Exercise the same slot address used by the rack when a user opens an editor.
float editorControl(Engine& engine, int channel, int slot, const String& device,
                    const String& control, std::optional<float> newValue = {})
{
    auto editor = engine.createEditor(channel, slot);
    check(editor != nullptr, "Could not open the editor for " + device);
    auto& processor = editor->processor;
    const ScopeGuard closing { [&] { processor.editorBeingDeleted(editor.get()); } };
    check(processor.getName() == device, "Editor opened the wrong device for " + device);
    for (auto* parameter : processor.getParameters())
        if (parameter->getName(64) == control)
        {
            if (newValue.has_value())
            {
                parameter->beginChangeGesture();
                parameter->setValueNotifyingHost(*newValue);
                parameter->endChangeGesture();
            }
            return parameter->getValue();
        }
    throw std::runtime_error(("Could not find " + control + " in " + device).toStdString());
}

void postFaderChecks()
{
    TestDirectory temp;
    Session s;
    s.folder = temp.path;
    s.bpm = 240;
    s.bars = 1;
    s.master = .75f;
    check(createLayout(s.folder));

    // At 48 kHz the 1 kHz sine hits a peak on an exact sample each cycle.
    constexpr int frames = 48000;
    const auto source = s.folder.getChildFile("Sources/Audio/Calibration.wav");
    {
        Buffer tone(2, frames);
        for (int i = 0; i < frames; ++i)
        {
            const auto sample = .8f * float(std::sin(MathConstants<double>::twoPi * i / 48.));
            tone.setSample(0, i, sample);
            tone.setSample(1, i, sample);
        }
        std::unique_ptr<OutputStream> stream = source.createOutputStream();
        check(stream != nullptr, "Could not create calibration source");
        const auto options = AudioFormatWriterOptions().withSampleRate(frames).withNumChannels(2).withBitsPerSample(24);
        auto writer = WavAudioFormat().createWriterFor(stream, options);
        check(writer && writer->writeFromAudioSampleBuffer(tone, 0, frames), "Could not write calibration tone");
    }

    Clip clip;
    clip.file = "Sources/Audio/Calibration.wav";
    clip.length = 4.;
    auto track = makeTrack("audio", "Tone", 0);
    track.gain = .5f;
    track.clips.push_back(clip);
    track.postFx = { { "limiter", {}, false }, { "eq", {}, true } };
    s.tracks.push_back(std::move(track));
    s.masterPostFx = { { "limiter", {}, false } };

    Engine engine;
    checkAudio(engine.setSession(s));
    // Limiter Ceiling spans -18..0 dB. EQ Output spans -18..+12 dB.
    editorControl(engine, 0, postSlot(0), builtinName("limiter"), "Ceiling", 1.f / 3.f); // -12 dB
    editorControl(engine, 0, postSlot(1), builtinName("eq"), "Output", .4f);              // -6 dB
    editorControl(engine, -1, postSlot(0), builtinName("limiter"), "Ceiling", 0.f);      // -18 dB
    engine.capturePluginState(s);
    check(saveSession(s));
    Session reopened;
    check(loadSession(sessionFile(s), reopened));
    check(reopened.tracks.size() == 1 && reopened.tracks[0].postFx.size() == 2 && reopened.masterPostFx.size() == 1,
          "Post-fader chains were lost on reopening");
    auto& post = reopened.tracks[0].postFx;
    check(post[0].identifier == "limiter" && post[1].identifier == "eq" && !post[0].bypass && post[1].bypass
          && reopened.masterPostFx[0].identifier == "limiter", "Post-fader device order or bypass state changed");
    for (const auto* slot : { &post[0], &post[1], &reopened.masterPostFx[0] })
        check(slot->state.isNotEmpty(), "Post-fader preset state was not captured");

    checkAudio(engine.setSession(reopened));
    check(std::abs(editorControl(engine, 0, postSlot(0), builtinName("limiter"), "Ceiling") - 1.f / 3.f) < .002f
          && std::abs(editorControl(engine, 0, postSlot(1), builtinName("eq"), "Output") - .4f) < .002f
          && editorControl(engine, -1, postSlot(0), builtinName("limiter"), "Ceiling") < .002f,
          "The live editor did not restore the saved post-fader settings");

    const float channelCeiling = Decibels::decibelsToGain(-12.f), masterCeiling = Decibels::decibelsToGain(-18.f);
    const auto checkPeak = [&](const Session& settings, float expected, const String& name, int stem = -1)
    {
        auto output = render(engine, settings, s.folder.getChildFile("Mixdowns/Calibration.wav"), stem);
        for (int ch = 0; ch < 2; ++ch)
        {
            const auto peak = output.getMagnitude(ch, 0, frames);
            check(std::abs(peak - expected) < .0002f, name + " peak was " + String(peak, 5) + ", expected " + String(expected, 5));
        }
    };

    checkPeak(reopened, masterCeiling, "Master post-fader limiter");
    checkPeak(reopened, channelCeiling, "Stem with track processing and independent of master", 0);
    auto stages = reopened;
    stages.master = 1;
    stages.masterPostFx.clear();
    auto& channel = stages.tracks[0];
    checkPeak(stages, channelCeiling, "Track post-fader limiter");
    channel.postFx[0].bypass = true;
    checkPeak(stages, .4f, "Bypassed track post-fader chain");
    channel.postFx[0].bypass = false;
    channel.postFx[1].bypass = false;
    checkPeak(stages, channelCeiling * Decibels::decibelsToGain(-6.f), "Serial post-fader processors");
    std::swap(channel.postFx[0], channel.postFx[1]);
    checkPeak(stages, .4f * Decibels::decibelsToGain(-6.f), "Reversed serial post-fader processors");

    channel.inserts = { post[0] };
    channel.postFx.clear();
    checkPeak(stages, channelCeiling * channel.gain, "Track pre-fader limiter");
    auto trim = post[1];
    trim.bypass = false;
    channel.postFx = { trim };
    checkPeak(stages, channelCeiling * channel.gain * Decibels::decibelsToGain(-6.f), "Simultaneous track pre- and post-fader chains");
    channel.postFx.clear();
    channel.inserts.clear();
    channel.gain = 1;
    stages.master = .5f;
    stages.masterInserts = { post[0] };
    checkPeak(stages, channelCeiling * stages.master, "Master pre-fader limiter");
    stages.masterPostFx = { trim };
    checkPeak(stages, channelCeiling * stages.master * Decibels::decibelsToGain(-6.f), "Simultaneous master pre- and post-fader chains");
    stages.masterPostFx = stages.masterInserts;
    stages.masterInserts.clear();
    checkPeak(stages, channelCeiling, "Same limiter after master fader");
    stages.masterPostFx[0].bypass = true;
    checkPeak(stages, .4f, "Bypassed master post-fader limiter");

    // Earlier version-1 manifests contain just the original inserts array.
    auto legacy = JSON::parse(sessionFile(s));
    legacy.getDynamicObject()->removeProperty("masterPostFx");
    for (auto& item : *legacy.getProperty("tracks", {}).getArray())
        item.getDynamicObject()->removeProperty("postFx");
    auto oldFile = s.folder.getChildFile("Before post-fader support.undercut");
    check(oldFile.replaceWithText(JSON::toString(legacy)), "Could not prepare the earlier session format");
    Session older;
    check(loadSession(oldFile, older));
    check(older.masterPostFx.empty() && older.tracks.size() == 1 && older.tracks[0].postFx.empty(),
          "Legacy sessions should open with empty post-fader chains");
    checkPeak(older, .8f * .5f * .75f, "Legacy fader routing");
}

void externalChecks(Engine& engine, Session project, const File& folder)
{
    check(folder.isDirectory(), "VST3 test folder does not exist");
    const auto found = engine.scanPlugins(FileSearchPath(folder.getFullPathName()), false);
    juce::StringArray instruments, effects;
    String vstEQ,meridianId;
    for (const auto& entry : found)
    {
        if (entry.manufacturerName != "Undercut" || !File(entry.fileOrIdentifier).isAChildOf(folder)) continue;
        (entry.isInstrument ? instruments : effects).addIfNotAlreadyThere(entry.createIdentifierString());
        if (entry.name == builtinName("meridian")) meridianId=entry.createIdentifierString();
        if (entry.name == builtinName("eq")) vstEQ = entry.createIdentifierString();
    }
    check(instruments.size() == 4 && effects.size() == 16,
          "Expected to discover four VST3 instruments and sixteen VST3 effects, found " +
              String(instruments.size()) + " and " + String(effects.size()));
    project.bars = 1;
    project.tracks.clear();
    project.masterInserts.clear();
    project.masterPostFx.clear();
    for (auto& id : instruments)
    {
        auto t = makeTrack("midi", "External instrument", int(project.tracks.size()));
        t.instrumentPlugin.identifier = id;
        Clip clip; clip.name = "Chord"; clip.length = 4.;
        clip.notes = { { id==meridianId?36:58, 0., 2., .8f }, { id==meridianId?38:65, 1., 2., .8f } };
        t.clips.push_back(std::move(clip));
        project.tracks.push_back(std::move(t));
    }
    for (auto& id : effects) project.masterInserts.push_back({ id, {}, false });
    check(vstEQ.isNotEmpty(), "Could not find the standalone Contour EQ VST3");
    project.tracks.front().postFx.push_back({ vstEQ, {}, false });
    checkAudio(engine.setSession(project));
    const auto externalTrim = editorControl(engine, 0, postSlot(0), builtinName("eq"), "Output", .3f);
    engine.capturePluginState(project);
    check(project.tracks.front().postFx.front().state.isNotEmpty(), "Empty track post-fader VST3 state");
    for (const auto& t : project.tracks) check(t.instrumentPlugin.state.isNotEmpty(), "Empty instrument VST3 state");
    for (const auto& fx : project.masterInserts) check(fx.state.isNotEmpty(), "Empty effect VST3 state");
    check(saveSession(project));
    Session reopened;
    check(loadSession(sessionFile(project), reopened));
    checkAudio(engine.setSession(reopened));
    check(std::abs(editorControl(engine, 0, postSlot(0), builtinName("eq"), "Output") - externalTrim) < .003f,
          "External post-fader VST3 parameter did not survive reopening");
    const auto out = render(engine, reopened, project.folder.getChildFile("Mixdowns/VST3.wav"));
    check(out.getRMSLevel(0, 0, out.getNumSamples()) > .001f, "VST3 session rendered silence");
    for (int i = 0; i < int(reopened.tracks.size()); ++i)
    {
        auto stem = render(engine, reopened, project.folder.getChildFile("Stems/VST3 " + String(i) + ".wav"), i);
        const float level = stem.getRMSLevel(0, 0, stem.getNumSamples());
        check(level > .0001f, "VST3 instrument rendered silence");
        if (i == 0)
        {
            reopened.tracks.front().postFx.front().bypass = true;
            auto dry = render(engine, reopened, project.folder.getChildFile("Stems/VST3 post bypass.wav"), i);
            const float dryLevel = dry.getRMSLevel(0, 0, dry.getNumSamples());
            check(std::abs(level / dryLevel - Decibels::decibelsToGain(-9.f)) < .01f,
                  "External post-fader EQ did not apply its saved output trim");
        }
    }
}
}

int runSmokeTests(const juce::File& reportFile, const juce::File& vstFolder)
{
    juce::StringArray report;
    int failures = 0;
    auto group = [&](const juce::String& name, auto&& test)
    {
        std::cerr << "Checking " << name.toStdString() << std::endl;
        try { test(); report.add("PASS  " + name); }
        catch (const std::exception& err) { ++failures; report.add("FAIL  " + name + "  /  " + juce::String::fromUTF8(err.what())); }
    };
    group("Portable project archives, checksums and protected extraction", []{checkProjectPackage();});
    group("Arranger clip, conductor, take and transport transformations", []{checkSectionEdits();});
    group("Section automation jumps, cubic curves, sends and master recall", []{checkSectionAutomation();});
    group("Multitrack MIDI arrangement export, controller chase and score interchange", []{checkSectionMidiExport();});
    group("Song sections lane, running-order window and non-destructive version actions", []{checkSongSectionsUi();});
    group("Section marker persistence, MIDI interchange and continuous master exports", []{checkSectionDelivery();});
    group("Channel rack snapshots, fresh identities and automation recall", []{checkChannelRack();});
    group("Complete and working transfers, retained audio and unsaved edits", []{checkProjectTransfer();});
    group("Project media and device window actions at compact and desktop sizes", []{checkProjectMediaUi();});
    group("Project media integrity and exact recovery", []{checkProjectMedia();});
    group("Portable VST3 identity, missing instances and recall", [&]{checkProjectDevices(vstFolder);});
    group("Previous project saves and non-destructive version recovery", []{checkProjectVersions();});
    group("Factory project menu routes", [] {
        for (const auto& example : examples)
        {
            check(factoryProjectFromMenuCommand(factoryProjectMenuCommand(example.id)) == &example,
                  "An example command did not resolve to its registry entry");
            check(factoryProjectFromMenuCommand(int(example.id)) == nullptr,
                  "An example command overlapped the project menu command space");
        }
        check(factoryProjectFromMenuCommand(0) == nullptr && factoryProjectFromMenuCommand(9999) == nullptr,
              "An unrelated command could open a factory example");
    });
    group("Standard VST3 preset interchange and instance identity", [&]{checkPresetInterchange(vstFolder);});
    group("Source sample-rate conversion passband, alias rejection and fractional alignment", []{checkResampling();});
    group("Encoded-file mastering measurements and reconstructed peaks", []{checkRenderAnalysis();});
    group("Loudness-targeted master, verified ceiling, cue labels and PCM dither", []{checkMasterDelivery();});
    group("Level-matched local reference playback, blind trials and file integrity", []{checkReferenceAudition();});
    group("Stereo program loudness, gates and transport reset", []{checkLoudnessMeter();});
    group("Sidechain routing, dry-key timing, isolated stems and source recall", [&]{checkSidechains(vstFolder);});
    group("Beacon reconstructed peak limiting, latency and compatibility", []{checkBeacon();});
    group("Ember and Drift performance controls and factory recall", []{checkInstrumentPerformance();});
    group("Timeline gestures, detailed waveforms and range handles", []{checkTimelineView();});
    group("Selected note quantization, triplets and strength", []{checkQuantize();});
    group("Transport display, saved timeline settings and MIDI range export", []{checkTimelineCommands();});
    group("Copy and paste clip phrases with precise track automation", []{checkClipAutomationCopy();});
    group("Sample-accurate song and loop exports with latency and pre-roll", []{checkRangeRendering();});
    group("Armed input monitoring, capture isolation and offline isolation", []{checkAudioInputMonitoring();});
    group("Saved physical input routes, crossfades and exact mono or stereo capture", []{checkRoutedAudioInputs();});
    group("Simultaneous dry audio tracks, shared clock, loop placement and interruption", []{checkSimultaneousAudioCapture();});
    group("Audio callback deadlines, driver xruns and capture reports", []{checkAudioPerformanceCapture();});
    group("Sample-accurate multitrack audio punch with preroll, alignment and recovery", []{checkAudioPunch();});
    group("VST control binding, envelope playback, seek and persistence", [&]{checkAutomation(vstFolder);});
    group("Expressive MIDI recording, channel isolation, controller chase and SMF round trips", [&]{checkMidiExpression(vstFolder);});
    group("Editable local MIDI score guides, selection boundaries and generation briefs", []{checkScoreGuide();});
    group("Captured groove timing, swing, velocity accents, linked pressure and session recall", []{checkGroove();});
    group("Piano roll performance lanes, channel editing and expression gestures", []{checkMidiPerformance();});
    group("Curved and stepped automation in mixer, sends, VST controls and section renders", [&]{checkAutomationCurves(vstFolder);});
    group("Stopped piano-key audition, signal path and safe release", [&]{checkNoteAudition(vstFolder);});
    group("In-place MIDI edits preserve playback, unchanged voices and processors", []{checkMidiHotEdits();});
    group("Conductor lane, mixed-meter ruler, time locks and editor undo", []{checkConductorUi();});
    group("Beat mapping review, corrected markers, audition, tap and cancellation", []{checkBeatMapUi();});
    group("Original performance beat fitting, manual anchors and reference alignment", []{checkBeatMapping();});
    group("Monophonic pitched audio review and editable MIDI", []{checkPitchMidi();});
    group("Conductor clock, pickup bars, SMPTE, portable tempo steps and exact SMF recovery", []{checkConductor();});
    group("Variable tempo engine, VST host timing, capture and compensated rendering", [&]{checkConductorEngine(vstFolder);});
    group("Exact automation breakpoint time and native units for track, send and hosted controls", [&]{checkExactPoints(vstFolder);});
    group("Hardware MIDI learn, soft takeover, recall and recorded VST moves", [&]{checkMidiLearn(vstFolder);});
    group("Touch and Latch recording through a live native or hosted plug-in", [&]{checkWriteModes(vstFolder);});
    group("Learning and writing from the plug-in editor", []{checkAutomationUI();});
    group("Mixer display controls at desktop and laptop sizes", []{checkMixerLayout();});
    group("Nondestructive comp edits, source bounds, crossfades and waveform renders", []{checkComping();});
    group("Loop recording placement, partial passes and prior-edit recovery", []{checkCyclePlacement();});
    group("Take lanes, aligned import, swipe gestures, undo and recall", []{checkTakeLanes();});
    group("Group output routing, mute and solo, nonlinear processing and additive delivery", []{checkBuses();});
    group("Instrument output routing, project recall and channel lifecycle", []{checkInstrumentOutputs();});
    group("Instrument output playback, stems, sidechains, audition and freeze", [&]{checkInstrumentOutputRendering(vstFolder);});
    group("FX sends and returns, timing, solo and independent stems", []{checkSends();});
    group("Mixer send routing and return controls", []{checkSendUi();});
    group("Halo stereo reverb, calibrated decay, reflection timing and block invariance", []{checkHalo();});
    group("Prism crossover, stereo-linked dynamics and recall", []{checkMultiband();});
    group("Spectral linear-phase filtering, channel placement and compensated recall", []{checkLinearPhase();});
    group("Spectral EQ input, output and key alignment and frequency estimates", []{checkSpectralAnalyser();});
    group("Spectral EQ band, detector and latency-aligned difference audition", [&]{checkSpectralMonitor(vstFolder);});
    group("Transient and groove audio quantization, counted spans and stale review rejection", []{checkAudioQuantize();});
    group("Portable freeze receipts, source validation and retained state", []{checkFreezeModel();});
    group("Freeze render, dual taps, routing, latency and true suspension", []{checkFreezeRendering();});
    group("Expressive MIDI source takes, phrase selection and project recall", []{checkMidiComp();});
    group("Looped MIDI recording, clock, placement and recoverable passes", []{checkMidiCycle();});
    group("MIDI take editor swipes, audition, source retention and undo", []{checkMidiTakeUi();});
    group("Vector Poly key-release velocity and sustained note articulation", []{checkKeyLift();});
    group("Generated stereo track, retained rejection and single-edit undo", []{checkSpatialTake();});
    group("Clip gain material model, fades and shared crossfades", []{checkClipGain();});
    group("Pre-insert clip rendering, sidechains, hot edits and freeze", [&]{checkClipGainRendering();if(vstFolder!=juce::File())checkHostedClipGainRendering(vstFolder);});
    group("Clip gain editor gestures, nodes and exact time controls", []{checkClipGainUi();});
    group("Measured clip loudness, true peak and editable rides", []{checkClipLevels();});
    group("Pocket Dial full arrangement, source samples, expressive MIDI and learning chapters", []{checkPocketDial();});
    group("Production notes, chapter navigation, isolated listening and control recall", []{checkProductionNotesUi();});
    group("Collected sampler PCM, missing media repair and portable state", []{checkSamplerStateFiles();});
    if(vstFolder!=juce::File{}) group("Meridian standalone VST3 preset and relocated host state", [&]{checkMeridianPresetRoundTrip(vstFolder);});
    group("Sampler slicing, shared source frames, tempo mapping and exact reconstruction", []{checkSamplerSlices();});
    group("Meridian pads, waveform trim, zones and state recall in its native editor", []{checkMeridianUi();});
    group("Vector Stack nonlinear voice, phase spread and protected root", []{checkVectorStack();});
    group("Vector Stack real controls, old-state recall and audible preview", []{checkVectorStackUi();});
    group("Meridian sample playback, layers, state and note handling", []{checkMeridian();});
    group("Echo Delay rhythm, stereo feedback, ducking and recall", []{checkEchoDelay();});
    group("Orbit Chorus, Sweep Flanger and Grain Crusher DSP and recall", []{checkMotionEffects();});
    group("Alloy Saturator aliasing, phase alignment and recall", []{checkAlloySaturator();});
    group("Pulse Duck grid, keyed stereo envelope and recall", []{checkPulseDuck();});
    group("Crest Transient attack, decay, stereo linking and recall", []{checkCrestTransient();});
    group("Pendulum Pan stereo motion, mono fold and recall", []{checkPendulumPan();});
    group("Tide Rider target laws, gating, stereo tracking and state", []{checkTideRider();});
    group("Control room controls and post-master metering", []{checkControlRoomUi();});
    group("Hardware listening modes, dim and isolated exports", []{checkStereoMonitor();});
    group("Encoded stereo mono-loss measurements and time ranges", []{checkStereoReport();});
    group("Parallax multiband imaging, generation, recovery and state", []{checkParallax();});
    group("Parallax imaging editor gestures, meters and recall", []{checkParallaxUi();});
    group("Vector Poly four-corner synthesis, state roundtrip and host axes", []{checkVectorMorph();});
    group("Vector Poly XY gestures, editing and corner recall", []{checkVectorMorphUi();});
    group("Freeze controls, print waveforms and downstream editing", []{checkFreezeUi();});
    group("Elastic map inversion, source windows, non-destructive slicing and project migration", []{checkElasticModel();});
    group("Pitch-preserving elastic playback, seek, split and independent transpose", []{checkElasticRendering();});
    group("Warp editor marker gestures, audition and apply", []{checkWarpUi();});
    group("Live and offline plug-in delay, group/key alignment, compensated impulse and device inspection", []{checkLatencyDesk();});
    group("Combined frequency, FIR and minimum-phase processing, offline audition and preset migration", []{checkFrequencyProcessing();});
    group("Frequency-local dynamic gain, basis placement, reconstruction and block invariance", []{checkSpectralDynamics();});
    group("Frequency-processing controls, display, and spectral duck actions", []{checkSpectralFrequencyUi();});
    group("Spectral EQ graph creation, selection and host gestures", []{checkSpectralGraph();});
    group("24-band EQ state, monitoring controls and measured shared tones", []{checkSpectralWorkbench();});
    group("Spectral EQ response and automation", []{checkParametricEQ();});
    group("Vector Poly synthesis, presets and MIDI", []{checkVectorSynth();});
    group("Lyria request, audio decoding, take library and clip placement", []{checkLyria();});
    group("Stable Audio fixture requests, audio decoding, cancellation and project transfer", []{stableAudioChecks();});
    group("MIDI file round-trip, insertion and source collection", [] { midiRoundTrip(); });
    group("Track and master post-fader order, stems, bypass, editor routing and preset recall", [] { postFaderChecks(); });
    group("Built-in instrument playback, effect processing and preset state", [] { pluginChecks(); });
    group("Project relocation, collected audio, rendering, stem isolation and automation", [&]
    {
        TestDirectory temp;
        auto demo = relocateAndImport(temp.path);
        Engine engine;
        mixChecks(engine, demo);
        if (vstFolder != juce::File())
            group("VST3 suite discovery, instrument/effect instantiation and saved-state playback", [&] { externalChecks(engine, demo, vstFolder); });
    });
    report.add(failures == 0 ? "All requested checks passed." : juce::String(failures) + " group(s) failed.");
    auto result = report.joinIntoString("\n") + "\n";
    std::cerr << result.toStdString();
    if (reportFile != juce::File() && !reportFile.replaceWithText(result)) return 1;
    return failures == 0 ? 0 : 1;
}
}
