#include "../Plugins/Builtins.h"
#include "PressDetectorChecks.h"
#include "../Source/Engine/Engine.h"
#include "../Source/Engine/MidiTakeCompare.h"
#include "../Source/Engine/PresetInterchange.h"
#include "../Source/Model/DeviceComparison.h"
#include "../Source/Model/EffectComparisonArchive.h"
#include "../Source/Model/KeyedDuck.h"
#include "../Source/Model/ProjectTransfer.h"
#include <cmath>
#include <filesystem>
#include <juce_audio_formats/juce_audio_formats.h>
#include <juce_cryptography/juce_cryptography.h>
#include <stdexcept>

namespace studio
{
namespace
{
using namespace juce;
constexpr int rate = 48000, frames = rate * 2;
void insist(bool condition, const String &why)
{
    if (!condition)
        throw std::runtime_error(("Sidechain: " + why).toStdString());
}
void valid(const String &issue)
{
    insist(issue.isEmpty(), issue);
}
void valid(const Result &result)
{
    insist(result.wasOk(), result.getErrorMessage());
}

struct Calibration
{
    File dir = File(String::fromUTF8(std::filesystem::temp_directory_path().u8string().c_str()))
                   .getChildFile("UndercutKey-" + Uuid().toString());
    Calibration()
    {
        valid(createLayout(dir));
    }
    ~Calibration()
    {
        dir.deleteRecursively();
    }
    void wave(const String &name, bool key)
    {
        AudioBuffer<float> samples(2, frames);
        for (int i = 0; i < frames; ++i)
        {
            const float value = key ? (i >= rate / 4 && i < rate ? .85f : 0.f)
                                    : .015f * float(std::sin(MathConstants<double>::twoPi * 500 * i / rate));
            samples.setSample(0, i, value);
            samples.setSample(1, i, key ? 0.f : value * .8f);
        }
        auto file = dir.getChildFile("Sources/Audio/" + name + ".wav");
        auto writer = openWavForTest(file);
        insist(writer && writer->writeFromAudioSampleBuffer(samples, 0, frames), "calibration write");
    }
    static std::unique_ptr<AudioFormatWriter> openWavForTest(const File &f)
    {
        std::unique_ptr<OutputStream> out = f.createOutputStream();
        return WavAudioFormat().createWriterFor(
            out, AudioFormatWriterOptions().withBitsPerSample(24).withSampleRate(rate).withNumChannels(2));
    }
    Session session(const String &id)
    {
        Session s;
        s.folder = dir;
        s.name = "Sidechain recall";
        s.bars = 1;
        s.bpm = 120;
        s.master = 1;
        s.renderBits = 32;
        for (const auto &name : {"Carrier", "Trigger"})
        {
            auto track = makeTrack("audio", name, (int)s.tracks.size());
            track.gain = 1;
            Clip c;
            c.file = String("Sources/Audio/") + name + ".wav";
            c.length = 4;
            track.clips.push_back(c);
            s.tracks.push_back(std::move(track));
        }
        s.tracks[1].mute = true;
        s.tracks[1].gain = 0;
        s.tracks[0].inserts.push_back({id, {}, false});
        s.tracks[0].inserts.front().sidechainTrackId = s.tracks[1].id;
        return s;
    }
};

AudioBuffer<float> bounce(Engine &e, const Session &s, int stem)
{
    auto file = s.folder.getNonexistentChildFile("Result", ".wav");
    valid(e.exportAudio(s, file, stem));
    WavAudioFormat fmt;
    std::unique_ptr<AudioFormatReader> read(fmt.createReaderFor(file.createInputStream().release(), true));
    insist(read && read->lengthInSamples == frames && read->numChannels == 2, "output length");
    AudioBuffer<float> buf(2, frames);
    insist(read->read(&buf, 0, frames, 0, true, true), "reading render");
    return buf;
}
float difference(const AudioBuffer<float> &a, const AudioBuffer<float> &b)
{
    float peak = 0;
    for (int c = 0; c < 2; ++c)
        for (int i = 0; i < frames; ++i)
            peak = std::max(peak, std::abs(a.getSample(c, i) - b.getSample(c, i)));
    return peak;
}
void press(Engine &engine, Calibration &fixture, const String &id)
{
    auto s = fixture.session(id);
    valid(engine.setSession(s));
    insist(engine.acceptsSidechain(0, 0), "processor's second input bus is missing");
    auto editor = engine.createEditor(0, 0);
    insist(bool(editor), "Press editor unavailable");
    for (auto *p : editor->processor.getParameters())
    {
        const auto name = p->getName(64);
        float val = -1;
        if (name == "Threshold")
            val = 36.f / 60; // -24 dB
        if (name == "Ratio")
            val = 1;
        if (name == "Attack" || name == "Release" || name == "Knee" || name == "Key high-pass")
            val = 0;
        if (val >= 0)
            p->setValueNotifyingHost(val);
    }
    editor->processor.editorBeingDeleted(editor.get());
    editor.reset();
    engine.capturePluginState(s);
    valid(saveSession(s));
    Session saved;
    valid(loadSession(sessionFile(s), saved));
    insist(saved.tracks[0].inserts[0].sidechainTrackId == saved.tracks[1].id, "key changed during save/reopen");
    auto keyed = bounce(engine, saved, -1);
    auto iso = bounce(engine, saved, 0);
    insist(difference(keyed, iso) < 1.e-6f, "stem contains key audio or omitted sidechain processing");
    auto &fx = saved.tracks[0].inserts[0];
    const auto routed = fx;
    fx.sidechainTrackId.clear();
    auto plain = bounce(engine, saved, 0);
    const float inKey = keyed.getRMSLevel(0, rate / 2, 4800) / plain.getRMSLevel(0, rate / 2, 4800);
    insist(inKey < .15f && inKey > .02f,
           "external key did not produce expected gain reduction: " + String(inKey));
    insist(std::abs(keyed.getRMSLevel(0, rate + rate / 2, 4800) / plain.getRMSLevel(0, rate + rate / 2, 4800) -
                    1) < .001f,
           "release failed to recover");
    fx = routed;
    // Key is read before its edits, mute and pan; track order does not change the route.
    saved.tracks[1].pan = 1;
    saved.tracks[1].solo = true;
    saved.tracks[1].inserts = {{"limiter", {}, false}};
    std::swap(saved.tracks[0], saved.tracks[1]);
    auto swapped = bounce(engine, saved, 1);
    insist(difference(swapped, iso) < 1.e-6f, "stem key changed with routing order or solo/mute");
    saved.tracks[0].solo = false;
    saved.tracks[1].inserts = {{"limiter", {}, false}};
    saved.tracks[1].postFx = {routed};
    auto delayed = bounce(engine, saved, 1);
    insist(difference(delayed, iso) < 1.e-5f, "key and delayed main input are misaligned");
    saved.tracks[1].postFx.clear();
    saved.masterPostFx = {routed};
    auto master = bounce(engine, saved, -1);
    insist(difference(master, iso) < 1.e-5f, "master post key misaligned");
    insist(difference(bounce(engine, saved, 1), plain) < 1.e-5f, "stem should omit master sidechain");
    saved.masterPostFx[0].sidechainTrackId = "unresolvable-track-id";
    auto bad = saved.folder.getChildFile("missing-key.wav");
    insist(engine.exportAudio(saved, bad).isNotEmpty() && !bad.existsAsFile(),
           "unresolved routing silently rendered");
    saved.masterPostFx[0] = routed;
    disconnectSidechains(saved, saved.tracks[0].id);
    insist(saved.masterPostFx.front().sidechainTrackId.isEmpty(),
           "removing the key track leaves a stale route");
}
void prism()
{
    auto p = createBuiltin("multiband");
    auto layout = p->getBusesLayout();
    layout.inputBuses.set(1, AudioChannelSet::stereo());
    insist(p->setBusesLayout(layout), "Prism key layout rejected");
    auto set = [&](String id, float value)
    {
        for (auto *item : p->getParameters())
            if (auto *param = dynamic_cast<RangedAudioParameter *>(item);
                param && param->getParameterID() == id)
            {
                param->setValueNotifyingHost(param->convertTo0to1(value));
                return;
            }
        insist(false, "Prism missing " + id);
    };
    for (int i = 1; i <= 4; ++i)
        set("b" + String(i) + ".ratio", i == 1 ? 20.f : 1.f);
    set("b1.threshold", -35);
    set("b1.attack", .2f);
    set("b1.release", 150.f);
    auto render = [&](bool external)
    {
        set("b1.externalKey", external ? 1.f : 0.f);
        p->setRateAndBufferSizeDetails(rate, 127);
        p->prepareToPlay(rate, 127);
        AudioBuffer<float> buf(4, 127);
        MidiBuffer midi;
        std::array<double, 2> energy{};
        auto output = AudioBuffer<float>(1, frames);
        for (int start = 0; start < frames; start += 127)
        {
            int n = std::min(127, frames - start);
            AudioBuffer<float> block(buf.getArrayOfWritePointers(), 4, n);
            for (int i = 0; i < n; ++i)
            {
                double x = MathConstants<double>::twoPi * (start + i) / rate;
                auto main = (float)(.007 * (std::sin(x * 60) + std::sin(x * 6000)));
                for (int c = 0; c < 2; ++c)
                {
                    block.setSample(c, i, main);
                    block.setSample(c + 2, i, (float)(.8 * std::sin(x * 60)));
                }
            }
            p->processBlock(block, midi);
            output.copyFrom(0, start, block, 0, 0, n);
        }
        const int freq[]{60, 6000};
        for (int k = 0; k < 2; ++k)
        {
            double re = 0, im = 0;
            for (int i = rate; i < frames; ++i)
            {
                double angle = MathConstants<double>::twoPi * freq[k] * i / rate;
                re += output.getSample(0, i) * std::cos(angle);
                im += output.getSample(0, i) * std::sin(angle);
            }
            energy[k] = std::hypot(re, im) * 2. / rate;
        }
        p->releaseResources();
        return energy;
    };
    auto self = render(false), key = render(true);
    insist(key[0] < self[0] * .25 && std::abs(key[1] / self[1] - 1) < .01,
           "Prism per-band external key isolation");
}

void pulseDucking(Engine &engine, Calibration &fixture, const String &id)
{
    auto session = fixture.session(id);
    auto processor = createBuiltin("pulse-duck");
    int keyedProgram = 0;
    while (keyedProgram < processor->getNumPrograms() && processor->getProgramName(keyedProgram) != "Kick Room")
        ++keyedProgram;
    insist(keyedProgram < processor->getNumPrograms(), "Pulse Duck has no Kick Room preset");
    processor->setCurrentProgram(keyedProgram);
    MemoryBlock preset;
    valid(presets::capture(*processor, "pulse-duck", preset));
    valid(engine.setSession(session));
    insist(engine.acceptsSidechain(0, 0), "Pulse Duck's sidechain is missing");
    valid(engine.applyPreset(0, 0, id, preset));
    engine.capturePluginState(session);
    const auto keyed = bounce(engine, session, 0), mix = bounce(engine, session, -1);
    insist(difference(keyed, mix) < 1.e-6f, "Pulse Duck omitted the key from the stem or added key audio to the mix");
    session.tracks[0].inserts[0].sidechainTrackId.clear();
    const auto unkeyed = bounce(engine, session, 0);
    for (int channel = 0; channel < 2; ++channel)
    {
        const auto gain = [&](int start, int length) {
            return keyed.getRMSLevel(channel, start, length) / unkeyed.getRMSLevel(channel, start, length);
        };
        const auto dip = gain(rate / 4 + 160, 720);
        insist(dip > .28f && dip < .35f, "Pulse Duck did not apply its linked 10 dB curve to each channel");
        insist(std::abs(gain(rate / 2, 1400) - 1.f) < .001f,
               "A held key kept retriggering instead of letting the signal recover");
    }
}
void keyedKickRoom(Engine& engine, Calibration& fixture)
{
    auto song = fixture.session("eq");
    auto& target = song.tracks[0];
    target.inserts.front().sidechainTrackId.clear();
    const auto previous = target.inserts.front().instanceId;
    auto& key = song.tracks[1];
    int slot = -1;
    insist(keyedDuck::insertKickRoom(song, 0, target.id, slot).failed() &&
           keyedDuck::insertKickRoom(song, 0, "missing", slot).failed() && slot == -1 && target.inserts.size() == 1,
           "A stale or self-key could create a partial Kick Room insert");
    valid(keyedDuck::insertKickRoom(song, 0, key.id, slot));
    insist(slot == 1 && target.inserts[0].instanceId == previous && target.inserts[1].sidechainTrackId == key.id,
           "The preset command did not keep the existing rack and set the dry key");
    valid(saveSession(song));
    Session restored;
    valid(loadSession(sessionFile(song), restored));
    valid(engine.setSession(restored));
    auto editor = engine.createEditor(0, slot);
    insist(editor && engine.acceptsSidechain(0, slot), "Could not recall the added Kick Room insert and its key");
    const auto read = [&](const String& id) {
        for (auto* parameter : editor->processor.getParameters())
            if (const auto* param = dynamic_cast<RangedAudioParameter*>(parameter); param && param->getParameterID() == id)
                return param->convertFrom0to1(param->getValue());
        return -1.f;
    };
    insist(read("duckBelowHz") == 145.f && read("mode") == 1.f && std::abs(read("depth") - 6.8f) < .001f,
           "Kick Room did not restore its sidechain preset and band limit");
    editor->processor.editorBeingDeleted(editor.get());
    editor.reset();
    const auto keyed = bounce(engine, restored, 0);
    restored.tracks.front().inserts[size_t(slot)].bypass = true;
    const auto dry = bounce(engine, restored, 0);
    insist(difference(keyed, dry) > .0005f && difference(keyed, bounce(engine, song, 0)) == 0.f,
           "Recalled Kick Room did not shape the key or changed its keyed render");
}

void effectSettingsComparison(Engine& engine, Calibration& fixture)
{
    auto song = fixture.session("compressor");
    song.loopStart = .5;
    song.loopEnd = 2.;
    auto& slot = song.tracks[0].inserts.front();
    slot.state = factorySound::patch("compressor", "", {{"threshold", -38}, {"ratio", 6}, {"mix", 100}}).state;
    slot.midiBindings.push_back({"threshold", "Threshold", 0, 1, 11});
    valid(deviceComparison::store(slot));
    const auto saved = slot.settingsA;
    slot.state = factorySound::patch("compressor", "", {{"threshold", -9}, {"ratio", 1.4f}, {"mix", 100}}).state;
    const auto active = slot.state;
    auto swapped = slot;
    valid(deviceComparison::swap(swapped));
    insist(swapped.state == saved && swapped.settingsA == active && swapped.instanceId == slot.instanceId &&
           swapped.sidechainTrackId == slot.sidechainTrackId && swapped.midiBindings.front().cc == 11,
           "Settings swap lost the current state or other device wiring");
    valid(deviceComparison::swap(swapped));
    insist(swapped.state == active && swapped.settingsA == saved, "A second swap did not recover the prior settings");
    valid(saveSession(song));
    insist(int(JSON::parse(sessionFile(song))["version"]) == 21, "Saved effect settings did not select session version 21");
    const auto transfer = song.folder.getParentDirectory().getNonexistentChildFile("Undercut effect settings transfer", "");
    valid(transfer.createDirectory());
    const ScopeGuard cleanup{[&] { transfer.deleteRecursively(); }};
    const auto package = transfer.getChildFile("Effect settings.undercutpack");
    const auto folder = transfer.getChildFile("Restored effect settings");
    File manifest;
    valid(projectTransfer::pack(song, {}, package, false));
    valid(projectTransfer::unpack(package, folder, manifest));
    Session portable;
    valid(loadSession(manifest, portable));
    const auto& recalled = portable.tracks[0].inserts.front();
    insist(recalled.settingsA == saved && recalled.state == active && recalled.instanceId == slot.instanceId &&
           recalled.sidechainTrackId == slot.sidechainTrackId && recalled.midiBindings.front().cc == 11,
           "Working transfer lost the effect snapshot or its wiring");
    DeviceSettingsPair stem, mix;
    valid(prepareDeviceSettingsPair(portable, 0, 0, false, stem));
    valid(prepareDeviceSettingsPair(portable, 0, 0, true, mix));
    insist(stem.renderTrack == 0 && mix.renderTrack == -1 &&
           stem.stored.tracks[0].inserts.front().state == saved &&
           stem.current.tracks[0].inserts.front().state == active &&
           portable.tracks[0].inserts.front().state == active &&
           stem.stored.loopStart == song.loopStart && stem.current.loopEnd == song.loopEnd &&
           stem.stored.renderBits == 32 && stem.current.exportTailSeconds == 0.,
           "The loop comparison changed the live session or used a different range");
    const auto a = folder.getChildFile("A.wav"), b = folder.getChildFile("B.wav");
    valid(engine.exportAudio(stem.stored, a, stem.renderTrack, true));
    valid(engine.exportAudio(stem.current, b, stem.renderTrack, true));
    WavAudioFormat format;
    std::unique_ptr<AudioFormatReader> ra(format.createReaderFor(a.createInputStream().release(), true));
    std::unique_ptr<AudioFormatReader> rb(format.createReaderFor(b.createInputStream().release(), true));
    insist(ra && rb && ra->lengthInSamples == 36000 && rb->lengthInSamples == 36000 && SHA256(a) != SHA256(b),
           "Stored and current settings did not produce different aligned loop renders");
    ra.reset();
    rb.reset();
    const auto hash = [](const String& state) {
        return SHA256(state.toRawUTF8(), state.getNumBytesAsUTF8()).toHexString();
    };
    effectComparisonArchive::Entry listening;
    listening.title = "Carrier / Press";
    listening.trackId = portable.tracks.front().id;
    listening.instanceId = recalled.instanceId;
    listening.context = "track";
    listening.version = 2;
    listening.deviceIdentifier = recalled.identifier;
    listening.classId = recalled.classId;
    listening.beats = {.5, 2.};
    listening.seconds = {.125, .625};
    listening.rate = rate;
    listening.settingsSha256 = {hash(saved), hash(active)};
    listening.settings = {saved, active};
    listening.prints = {a, b};
    effectComparisonArchive::Entry receipt, reopened;
    valid(effectComparisonArchive::save(folder, listening, receipt));
    insist(effectComparisonArchive::library(folder).size() == 1 &&
           receipt.printSha256[0] == SHA256(a).toHexString() && receipt.printSha256[1] == SHA256(b).toHexString(),
           "Saving a comparison did not collect both original renders");
    auto legacy = listening;
    legacy.version = 1;
    legacy.title = "Audio-only effect comparison";
    legacy.deviceIdentifier.clear();
    legacy.settings = {};
    effectComparisonArchive::Entry oldReceipt;
    valid(effectComparisonArchive::save(folder, legacy, oldReceipt));
    insist(a.deleteFile() && b.deleteFile(), "Could not release the original temporary test prints");
    const auto savedPair = transfer.getChildFile("Saved comparison Working.undercutpack");
    const auto restoredPair = transfer.getChildFile("Restored saved comparison");
    valid(projectTransfer::pack(portable, {}, savedPair, false));
    valid(projectTransfer::unpack(savedPair, restoredPair, manifest));
    const auto relative = receipt.receipt.getRelativePathFrom(folder);
    effectComparisonArchive::Entry old;
    valid(effectComparisonArchive::reopen(restoredPair,
        restoredPair.getChildFile(oldReceipt.receipt.getRelativePathFrom(folder)), old));
    insist(old.version == 1 && old.settings[0].isEmpty() && old.settings[1].isEmpty() &&
           old.seconds == legacy.seconds && old.printSha256 == oldReceipt.printSha256,
           "The older audio-only comparison did not reopen");
    valid(effectComparisonArchive::reopen(restoredPair, restoredPair.getChildFile(relative), reopened));
    insist(reopened.seconds == listening.seconds && reopened.beats == listening.beats &&
           reopened.settingsSha256 == listening.settingsSha256 && reopened.printSha256 == receipt.printSha256 &&
           reopened.context == "track" && reopened.instanceId == slot.instanceId &&
           reopened.version == 2 && reopened.settings == listening.settings,
           "Working transfer changed the saved settings comparison or its listening range");
    auto applied = recalled;
    insist(deviceComparison::applyCaptured(applied, "different-device", reopened.classId, reopened.settings[0]).failed() &&
           applied.state == active, "The archived state was applied to a different effect");
    valid(deviceComparison::applyCaptured(applied, reopened.deviceIdentifier, reopened.classId, reopened.settings[0]));
    insist(applied.state == saved && applied.settingsA == saved && applied.sidechainTrackId == recalled.sidechainTrackId &&
           applied.instanceId == recalled.instanceId && applied.midiBindings.front().cc == 11,
           "Applying captured A changed the stored slot, sidechain, identity or MIDI mapping");
    valid(deviceComparison::applyCaptured(applied, reopened.deviceIdentifier, reopened.classId, reopened.settings[1]));
    insist(applied.state == active, "Applying captured B did not restore the compared state");
    insist(reopened.settingsFiles[0].appendText("tampered") &&
           effectComparisonArchive::reopen(restoredPair, reopened.receipt, reopened).failed(),
           "A saved effect comparison accepted altered state bytes");
    insist(reopened.settingsFiles[0].replaceWithText(saved, false, false, "\n"), "Could not reset the temporary settings file");
    insist(reopened.prints[1].appendText("tampered")
           && effectComparisonArchive::reopen(restoredPair, reopened.receipt, reopened).failed(),
           "A saved effect comparison accepted altered audio");
    auto rejected = portable;
    rejected.tracks.front().inserts.front().settingsA = "9999999999.a";
    insist(saveSession(rejected).failed() && prepareDeviceSettingsPair(rejected, 0, 0, true, mix).failed(),
           "An invalid snapshot reached a saved or comparison session");
}

void previousMixComparison(Calibration& fixture)
{
    auto song = fixture.session("compressor");
    song.name = "Saved arrangement";
    song.loopStart = .5;
    song.loopEnd = 2.;
    const auto trackId = song.tracks.front().id;
    song.tracks.front().gain = .7f;
    valid(saveWorkingVersion(song, "Before groove change"));
    const auto versions = savedVersions(song);
    insist(!versions.isEmpty(), "Could not locate the saved version for comparing");
    song.name = "Current arrangement";
    song.bpm = 100.;
    song.tracks.front().gain = 1.f;
    const auto original = SHA256(versions[0]);
    VersionMixPair pair;
    valid(prepareVersionMixPair(song, versions[0], pair));
    insist(pair.beats == Range<double>(.5, 2.) && pair.current.bpm == 100. && pair.previous.bpm == 120. &&
           pair.current.tracks.front().gain == 1.f && pair.previous.tracks.front().gain == .7f &&
           pair.previous.folder == song.folder && pair.previous.tracks.front().id == trackId &&
           SHA256(versions[0]) == original && song.name == "Current arrangement",
           "Preparing the comparison changed the current or historical arrangement");
    auto wrong = song;
    wrong.manifestName = "Another session.undercut";
    insist(prepareVersionMixPair(wrong, versions[0], pair).failed(), "A version from a different manifest was accepted");
    wrong = song;
    wrong.bars = 2;
    wrong.loopEnd = 6.;
    insist(prepareVersionMixPair(wrong, versions[0], pair).failed(), "A loop outside the saved version was accepted");
}
} // namespace
void checkSidechains(const juce::File &folder)
{
    press_checks::checkDetector();
    press_checks::checkStereoLink();
    press_checks::checkKeyLowPass();
    press_checks::checkLinkedDetector();
    press_checks::checkMaxReduction();
    Calibration f;
    f.wave("Carrier", false);
    f.wave("Trigger", true);
    Engine engine;
    press(engine, f, "compressor");
    pulseDucking(engine, f, "pulse-duck");
    keyedKickRoom(engine, f);
    effectSettingsComparison(engine, f);
    previousMixComparison(f);
    prism();
    if (folder != juce::File{})
    {
        bool foundPress = false, foundPulse = false;
        for (const auto &desc : engine.scanPlugins(juce::FileSearchPath(folder.getFullPathName()), false))
            if (juce::File(desc.fileOrIdentifier).isAChildOf(folder))
            {
                if (desc.name == "Press Compressor") { press(engine, f, desc.createIdentifierString()); foundPress = true; }
                if (desc.name == "Pulse Duck") { pulseDucking(engine, f, desc.createIdentifierString()); foundPulse = true; }
            }
        insist(foundPress && foundPulse, "external VST3 sidechain test could not locate Press and Pulse Duck");
    }
}
} // namespace studio
