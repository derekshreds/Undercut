#include "../Plugins/Builtins.h"
#include "../Source/Engine/Engine.h"
#include "../Source/Engine/Render.h"
#include "../Source/Engine/FreezeRender.h"
#include "../Source/Model/FreezeHistory.h"
#include "../Source/Model/Freeze.h"
#include <algorithm>
#include <cmath>
#include <filesystem>
#include <iostream>
#include <stdexcept>
#if JUCE_MAC
#include <CoreFoundation/CoreFoundation.h>
#elif JUCE_WINDOWS
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace studio
{
namespace
{
using namespace juce;
using Audio = AudioBuffer<float>;
constexpr int rate = 48000;
void insist(bool ok, const String& message)
{
    if (!ok)
        throw std::runtime_error(("Freeze: " + message).toStdString());
}
void ok(Result r) { insist(r.wasOk(), r.getErrorMessage()); }
void ok(const String& issue) { insist(issue.isEmpty(), issue); }
struct Area
{
    File dir = File(String::fromUTF8(std::filesystem::temp_directory_path().u8string().c_str()))
                   .getChildFile("undercut-freeze-" + Uuid().toString());
    Area() { ok(createLayout(dir)); }
    ~Area() { dir.deleteRecursively(); }
    void wave(const String& name, int role)
    {
        auto w = openWav(dir.getChildFile(name), rate, 2, 32);
        insist(bool(w), "create original WAV");
        Audio block(2, 128);
        for (int start = 0; start < rate * 2; start += 128)
        {
            const int n = std::min(128, rate * 2 - start);
            for (int i = 0; i < n; ++i)
            {
                const double s = (start + i) / double(rate);
                const double x = role == 1
                                     ? ((s > .24 && s < .95) || (s > 1.31 && s < 1.61) ? .9 : .002)
                                     : (.31 + .09 * std::sin(s * 11.)) *
                                           std::sin(MathConstants<double>::twoPi * (role ? 817. : 411.) * s);
                block.setSample(0, i, float(x));
                block.setSample(1, i, float(.7 * x));
            }
            insist(w->writeFromAudioSampleBuffer(block, 0, n), "write fixture");
        }
    }
};
PluginSlot device(const String& id, std::initializer_list<std::pair<String, float>> values = {})
{
    PluginSlot slot;
    slot.identifier = id;
    auto p = createBuiltin(id);
    insist(bool(p), "native device " + id);
    for (const auto& [field, value] : values)
    {
        bool found = false;
        for (auto* param : p->getParameters())
            if (auto* ranged = dynamic_cast<RangedAudioParameter*>(param);
                ranged && ranged->getParameterID() == field)
            {
                ranged->setValueNotifyingHost(ranged->convertTo0to1(value));
                found = true;
                break;
            }
        insist(found, "missing parameter " + field);
    }
    MemoryBlock state;
    p->getStateInformation(state);
    slot.state = state.toBase64Encoding();
    return slot;
}
Audio wav(const File& f)
{
    AudioFormatManager fm;
    fm.registerBasicFormats();
    std::unique_ptr<AudioFormatReader> reader(fm.createReaderFor(f));
    insist(reader && reader->numChannels == 2 && reader->usesFloatingPointData &&
               reader->lengthInSamples < 2000000,
           "read finite stereo float WAV " + f.getFullPathName());
    Audio a(2, int(reader->lengthInSamples));
    insist(reader->read(&a, 0, a.getNumSamples(), 0, true, true), "decode");
    return a;
}
double delta(const Audio& a, const Audio& b, int offset = 0)
{
    insist(offset >= 0 && offset + b.getNumSamples() <= a.getNumSamples(), "comparison length");
    double error = 0;
    for (int c = 0; c < 2; ++c)
        for (int i = 0; i < b.getNumSamples(); ++i)
            error = std::max(error, std::abs(double(a.getSample(c, offset + i)) - b.getSample(c, i)));
    return error;
}
Audio bounce(Engine& engine, const Session& s, const String& name, int stem = -1, bool loop = false)
{
    auto f = s.folder.getChildFile(name + ".wav");
    ok(engine.exportAudio(s, f, stem, loop));
    return wav(f);
}
struct Graph
{
    AudioFormatManager fm;
    AudioPluginFormatManager plugins;
    KnownPluginList known;
    std::unique_ptr<RenderGraph> g;
    Graph(const Session& s, int hz = rate)
    {
        fm.registerBasicFormats();
        g = std::make_unique<RenderGraph>(s, fm, plugins, known, hz, 256, false);
        ok(g->errors);
    }
};
#if JUCE_MAC || JUCE_WINDOWS
void until(const std::function<bool()>& ready)
{
    const auto end = juce::Time::getMillisecondCounterHiRes() + 30000.;
    while (!ready() && juce::Time::getMillisecondCounterHiRes() < end)
    {
#if JUCE_MAC
        CFRunLoopRunInMode(kCFRunLoopDefaultMode, .004, true);
#elif JUCE_WINDOWS
        MSG msg;
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE))
        {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        juce::Thread::sleep(1);
#endif
    }
    insist(ready(), "asynchronous freeze timed out");
}
#endif

} // namespace
void checkFreezeRendering()
{
    Area area;
    Session s;
    s.folder = area.dir;
    s.bpm = 120;
    s.bars = 1;
    s.renderBits = 32;
    s.master = 1;
    for (int i = 0; i < 3; ++i)
    {
        auto t = makeTrack("audio", String("Part ") + String(i + 1), i);
        t.gain = .65f;
        Clip c;
        c.file = "Sources/Audio/part" + String(i) + ".wav";
        c.length = 4;
        c.name = t.name;
        area.wave(c.file, i);
        t.clips.push_back(c);
        s.tracks.push_back(t);
    }
    auto group = makeTrack("group", "Music", 3), pre = makeTrack("return", "Pre send", 4),
         post = makeTrack("return", "Post send", 5);
    group.gain = .84f;
    pre.gain = .72f;
    pre.inserts = {device("reverb")};
    post.gain = .55f;
    s.tracks.push_back(group);
    s.tracks.push_back(pre);
    s.tracks.push_back(post);
    auto& source = s.tracks[0];
    s.tracks[1].mute = true;
    source.outputId = group.id;
    source.sends.push_back({pre.id, .18f, true, true, {{0, .1f}, {3., .34f}}});
    source.sends.push_back({post.id, .22f, false, true, {}});
    auto compressor = device("compressor");
    compressor.sidechainTrackId = s.tracks[1].id;
    source.inserts = {compressor,
                      device("spectral-eq", {{"phaseMode", 1.f},
                                             {"output", -6.f},
                                             {"band3_enabled", 1.f},
                                             {"band3_shape", 2.f},
                                             {"band3_hz", 460.f},
                                             {"band3_gain", 7.f}}),
                      device("eq")};
    source.postFx = {device("eq")};
    source.automation = {{0, .78f}, {1.2, .41f}, {3.2, .91f}};
    auto duck = device("compressor");
    duck.sidechainTrackId = source.id;
    s.tracks[2].inserts = {duck};
    ParameterLane movement;
    movement.instanceId = source.inserts[1].instanceId;
    movement.parameterId = "output";
    movement.parameterName = "Output trim";
    movement.initialValue = .5f;
    movement.points = {{0, .49f}, {1.57, .65f}, {3.1, .38f}};
    source.parameterLanes.push_back(movement);
    Engine engine;
    auto baseline = bounce(engine, s, "original");
    Graph active(s);
    const int preLatency = active.g->latencyReport()->channels[0].preFader;
    insist(preLatency > 1000 && active.g->processor(0, 0) && active.g->processor(0, 1), "active PDC fixture");
    // Neither an export selection nor the loop limits the printed source coverage.
    s.songStart = .81;
    s.songEnd = 2.63;
    s.loopStart = 1.11;
    s.loopEnd = 2.47;
    TrackFreeze both;
    ok(engine.freezeTrack(s, source.id, 2, rate, .3, both));
    insist(both.startFrame == 0 && both.frames == 110400 && both.mainFile != both.keyFile,
           "full extent and distinct aligned taps");
    const auto main = wav(area.dir.getChildFile(both.mainFile)), key = wav(area.dir.getChildFile(both.keyFile));
    const auto dry = wav(area.dir.getChildFile(source.clips[0].file));
    insist(main.getNumSamples() == both.frames && key.getNumSamples() == both.frames,
           "aligned tail file lengths");
    insist(delta(key, dry, 0) < 1.e-7 && delta(main, dry, 0) > .02, "dry key remains pre-effect and pre-fader");
    s.songStart = 0;
    s.songEnd = 4;
    source.freeze = both;
    TrackFreeze decoded;
    ok(freeze::decode(freeze::encode(both), decoded));
    insist(decoded.mainLatencyFrames == preLatency && decoded.keyLatencyFrames == 0 &&
               decoded.mainLeadSha256.length() == 64,
           "clock and lead-in provenance round-trip");
    File leadFile;
    ok(freeze::resolveLead(s.folder, both, false, leadFile));
    auto leadIn = wav(leadFile);
    insist(leadIn.getNumSamples() == preLatency && leadIn.getMagnitude(0, preLatency) > 1.e-7f,
           "real negative-time FIR response retained");
    auto badLead = both;
    badLead.mainLeadSha256 = String::repeatedString("0", 64);
    insist(freeze::verifyMedia(s.folder, badLead).failed(), "lead-in checksum is mandatory");
    {
        auto bare = s;
        bare.tracks.resize(1);
        auto& clipTrack = bare.tracks.front();
        clipTrack.inserts.resize(2);
        clipTrack.postFx.clear();
        clipTrack.outputId.clear();
        clipTrack.sends.clear();
        Graph plain(bare);
        insist(plain.g->latency() == 0, "unprocessed printed leaf drops its baked delay");
    }
    Graph frozen(s);
    insist(!frozen.g->processor(0, 0) && !frozen.g->processor(0, 1) && frozen.g->processor(0, 2) &&
               frozen.g->processor(0, postSlot(0)),
           "prefix suspended; suffix remains instantiated");
    insist(frozen.g->latencyReport()->channels[0].preFader == preLatency,
           "stateful live processors retain the source clock");
    {
        auto liveScore = s;
        liveScore.tracks[0].freeze.reset();
        Graph control(liveScore), changed(liveScore);
        Audio gold(2, 256), sample(2, 256);
        auto* suffix = changed.g->processor(0, 2);
        auto* other = changed.g->processor(2, 0);
        double worst = 0.;
        for (int i = 0; i < 240; ++i)
        {
            if (i == 103)
            {
                std::shared_ptr<const freezeRender::Playback> media;
                ok(freezeRender::open(s.folder, both, false, media));
                String issue;
                auto install = changed.g->prepareFreezeInstall(s, 0, media, issue);
                ok(issue);
                insist(bool(install), "in-place installation prepared");
                install();
                insist(changed.g->processor(0, 2) == suffix && changed.g->processor(2, 0) == other &&
                           !changed.g->processor(0, 1),
                       "live suffix and unrelated original instances retained");
            }
            control.g->render(gold, i * 256, 256, true, nullptr, i == 0);
            changed.g->render(sample, i * 256, 256, true, nullptr, i == 0);
            if (i >= 103)
                worst = std::max(worst, delta(gold, sample));
        }
        insist(worst < .0002, "rolling PDC handoff residual " + String(worst, 9));
        auto align = changed.g->prepareLatencyRefresh(true, true);
        align();
        insist(changed.g->latency() == frozen.g->latency(), "stopped graph releases printed alignment");
    }
    auto printed = bounce(engine, s, "frozen");
    const auto error = delta(baseline, printed);
    insist(error < 1.e-7, "modulated return, key, sends and suffix null: " + String(error, 9));
    auto loop = bounce(engine, s, "loop", 0, true);
    auto isolated = bounce(engine, s, "isolated", 0);
    insist(delta(isolated, loop, 26640) < .0002, "isolated stem and range alignment");
    source.gain = .31;
    source.pan = -.44;
    source.sends.front().gain = .67;
    auto moved = bounce(engine, s, "mixer-change");
    source.freeze.reset();
    auto liveMoved = bounce(engine, s, "live-mixer-change");
    insist(delta(moved, liveMoved) < .0002, "live downstream mixer after freeze");
    source.freeze = both;
    {
        auto keyed = s;
        keyed.tracks[0].freeze.reset();
        auto keyBus = makeTrack("group", "Detector sum", 6);
        keyBus.mute = true;
        keyed.tracks[1].mute = false;
        keyed.tracks[1].outputId = keyBus.id;
        keyed.tracks[1].inserts = {device("spectral-eq", {{"phaseMode", 1.f}})};
        keyed.tracks[0].solo = true;
        keyed.tracks[0].inserts.front().sidechainTrackId = keyBus.id;
        keyed.tracks.push_back(keyBus);
        auto beforeKey = bounce(engine, keyed, "late-key-live");
        Graph keyGraph(keyed);
        insist(keyGraph.g->latencyReport()->channels[0].preFader >= 2 * preLatency,
               "group sidechain contributes real upstream latency");
        TrackFreeze keyedPrint;
        ok(engine.freezeTrack(keyed, keyed.tracks[0].id, 2, rate, .125, keyedPrint));
        keyed.tracks[0].freeze = keyedPrint;
        auto afterKey = bounce(engine, keyed, "late-key-frozen");
        insist(delta(beforeKey, afterKey) < .0002, "dependent group key plus prefix lookahead remain aligned");
    }
    // A source-only render has a single immutable asset. Raw files can be unavailable on frozen playback.
    Session m;
    m.folder = area.dir;
    m.bars = 1;
    m.bpm = 120;
    m.renderBits = 32;
    m.master = 1;
    m.exportTailSeconds = .4;
    auto synth = makeTrack("midi", "Synth", 0);
    synth.instrument = "synth";
    synth.gain = .7f;
    Clip note;
    note.length = 4;
    note.notes = {{60, 0., .9, .9f}, {67, 2.7, 1.3, .75f}};
    synth.clips.push_back(note);
    m.tracks.push_back(synth);
    auto natural = bounce(engine, m, "instrument-original");
    TrackFreeze instrument;
    ok(engine.freezeTrack(m, synth.id, 0, rate, .4, instrument));
    insist(instrument.keyFile == instrument.mainFile, "source-only file alias");
    m.tracks[0].freeze = instrument;
    m.tracks[0].instrumentPlugin.identifier = "VST3-UninstalledFixture-NoSuchClass";
    Graph noInstrument(m);
    insist(noInstrument.g->processor(0, -1) == nullptr, "frozen instrument was not instantiated");
    auto held = bounce(engine, m, "instrument-frozen");
    insist(delta(natural, held) < .0001 && held.getMagnitude(0, rate * 2, 4000) > .0001f,
           "frozen instrument release plus portability");
    Audio window(2, 83);
    noInstrument.g->reset();
    noInstrument.g->render(window, 32017, 83, true, nullptr, true);
    auto seek = Audio(2, 83);
    for (int c = 0; c < 2; ++c)
        seek.copyFrom(c, 0, held, c, 32017, 83);
    insist(delta(seek, window) < 1.e-6, "direct seek");
    noInstrument.g->restartLoop();
    noInstrument.g->render(window, 32017, 83, true, nullptr, true, true);
    insist(delta(seek, window) < 1.e-6, "repeatable loop playback");
    auto otherRate = m;
    otherRate.renderRate = 96000;
    auto converted = bounce(engine, otherRate, "rate-96k");
    insist(converted.getNumSamples() == 2 * held.getNumSamples() &&
               converted.getMagnitude(0, converted.getNumSamples()) > .01f,
           "sample-rate conversion");
    auto invalid = m;
    invalid.tracks[0].freeze->mainSha256 = String::repeatedString("0", 64);
    auto bad = engine.exportAudio(invalid, area.dir.getChildFile("corrupt.wav"));
    insist(bad.isNotEmpty(), "tampered freeze must not silently fall back to source");
    m.tracks[0].postFx.push_back(device("eq"));
    ok(engine.setSession(m));
    auto previous = engine.createEditor(0, postSlot(0));
    insist(bool(previous), "retained post editor");
    auto* retainedProcessor = previous->getAudioProcessor();
    retainedProcessor->editorBeingDeleted(previous.get());
    previous.reset();
    auto unavailable = m;
    unavailable.tracks[0].freeze.reset();
    const auto rejected = engine.setSession(unavailable, true, true);
    auto stillLive = engine.createEditor(0, postSlot(0));
    insist(rejected.isNotEmpty(), "safe thaw must reject unavailable source instrument");
    insist(bool(stillLive), "live suffix must remain openable");
    insist(stillLive->getAudioProcessor() == retainedProcessor,
           "failed thaw must retain the same live suffix processor");
    insist(!engine.createEditor(0, -1), "failed thaw keeps the missing instrument suspended");
    retainedProcessor->editorBeingDeleted(stillLive.get());
    stillLive.reset();
    {
        auto fx = s;
        fx.tracks.resize(1);
        auto& t = fx.tracks.front();
        t.freeze.reset();
        t.outputId.clear();
        t.sends.clear();
        t.inserts = {device("reverb")};
        t.postFx.clear();
        t.parameterLanes.clear();
        t.automation.clear();
        t.gain = 1;
        t.pan = 0;
        fx.exportTailSeconds = .5;
        fx.songStart = 0;
        fx.songEnd = 4.;
        auto room = bounce(engine, fx, "room-live");
        TrackFreeze release;
        ok(engine.freezeTrack(fx, t.id, 1, rate, .5, release));
        t.freeze = release;
        auto cached = bounce(engine, fx, "room-frozen");
        insist(cached.getMagnitude(0, 2 * rate, rate / 3) > .0001f && delta(room, cached) < .0002,
               "true baked reverb tail");
        fx.loopStart = .5;
        fx.loopEnd = 1.8;
        auto middle = bounce(engine, fx, "room-midcut", 0, true);
        const int edge = int(std::llround((fx.loopEnd - fx.loopStart) * 24000));
        insist(middle.getMagnitude(0, edge + 100, 500) < 1.e-8f,
               "interior crop suppresses following printed music");
        fx.exportTailSeconds = .75;
        auto extended = bounce(engine, fx, "room-extended");
        insist(extended.getMagnitude(0, int(release.frames) + 2, 1000) < 1.e-8f,
               "a short print contributes silence beyond its available tail");
    }
    TrackFreeze untouched;
    untouched.id = "existing";
    ok(freeze::verifyMedia(area.dir, instrument));
    insist(engine.freezeTrack(s, source.id, 2, rate, .2, untouched, [] { return true; }).failed() &&
               untouched.id == "existing",
           "cancel leaves caller state intact");
    {
        auto freezeDirectory = area.dir.getChildFile("Sources/Freezes");
        const int before = freezeDirectory.getNumberOfChildFiles(File::findDirectories);
        int partial = 0;
        auto interrupted = engine.freezeTrack(
            s, source.id, 2, rate, .3, untouched,
            [&]
            {
                for (const auto& f : freezeDirectory.findChildFiles(File::findDirectories, false))
                    if (f.getFileName().contains("-preparing-"))
                        return ++partial > 7;
                return false;
            });
        insist(interrupted.failed() && partial > 7 && untouched.id == "existing" &&
                   freezeDirectory.getNumberOfChildFiles(File::findDirectories) == before,
               "cancel cleans partially written pair");
    }
    {
        auto liveScore = s;
        liveScore.tracks[0].freeze.reset();
        ok(engine.setSession(liveScore));
        engine.play();
        const auto originalPosition = engine.position();
        ok(engine.installFreeze(s, source.id));
        insist(engine.playing() && std::abs(engine.position() - originalPosition) < 1.e-12 &&
                   engine.processingLatencySamples() >= preLatency,
               "engine hot activation keeps the cursor and playing state");
        engine.stop();
        insist(engine.processingLatencySamples() == frozen.g->latency(), "transport stop releases freeze PDC");
    }
#if JUCE_MAC || JUCE_WINDOWS
    {
        auto live = m;
        live.tracks[0] = synth;
        bool completed = false;
        juce::String issue;
        TrackFreeze written;
        engine.freezeTrackAsync(live, synth.id, 0, rate, .2,
                                [&](juce::Result r, TrackFreeze f)
                                {
                                    issue = r.getErrorMessage();
                                    written = std::move(f);
                                    completed = true;
                                });
        until([&] { return completed; });
        ok(issue);
        ok(freeze::verifyMedia(live.folder, written));
        insist(engine.freezeProgress() < 0 &&
                   live.folder.getChildFile(written.mainFile).getSiblingFile("Freeze.json").existsAsFile(),
               "async progress, immutable audio and receipt");
        completed = false;
        engine.freezeTrackAsync(live, synth.id, 0, rate, 1.,
                                [&](juce::Result r, TrackFreeze)
                                {
                                    issue = r.getErrorMessage();
                                    completed = true;
                                });
        engine.cancelFreeze();
        until([&] { return completed; });
        insist(issue.containsIgnoreCase("cancel"), "async cancellation");
    }
#endif
    insist(engine.freezeTrack(s, group.id, 0, rate, 0, untouched).failed(), "group freeze is excluded");
    std::cout << "Selective freeze full mix residual " << error << ", verified captured prefix latency " << preLatency
              << " frames; program and dry key aligned.\n";
}
} // namespace studio
