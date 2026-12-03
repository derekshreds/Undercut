#include "../Source/Engine/ElasticAudio.h"
#include "../Source/Engine/Render.h"
#include "../Source/Model/Comp.h"
#include "../Source/Model/Conductor.h"
#include "../Source/Model/Elastic.h"
#include <cmath>
#include <filesystem>
#if JUCE_MAC
#include <CoreFoundation/CoreFoundation.h>
#elif JUCE_WINDOWS
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif
#include <iostream>
#include <stdexcept>

namespace studio
{
namespace
{
using Audio = juce::AudioBuffer<float>;
using Frame = std::int64_t;
void need(bool test, const juce::String& why)
{
    if (!test)
        throw std::runtime_error(("Elastic render: " + why).toStdString());
}
void ok(juce::Result r) { need(r.wasOk(), r.getErrorMessage()); }
struct Workspace
{
    juce::File path =
        juce::File(juce::String::fromUTF8(std::filesystem::temp_directory_path().u8string().c_str()))
            .getChildFile("undercut-elastic-" + juce::Uuid().toString());
    Workspace() { ok(path.createDirectory()); }
    ~Workspace() { path.deleteRecursively(); }
};
void source(const juce::File& file, int rate, int channels, int length, double hz, bool burst = false)
{
    ok(file.getParentDirectory().createDirectory());
    juce::TemporaryFile staged(file);
    auto w = openWav(staged.getFile(), rate, channels, 32);
    need(bool(w), "fixture WAV");
    Audio b(channels, 257);
    for (int at = 0; at < length;)
    {
        const int n = std::min(257, length - at);
        for (int i = 0; i < n; ++i)
        {
            const double time = (at + i) / double(rate);
            double level = .36;
            if (burst)
                level *= std::exp(-.5 * std::pow((time - .8) / .017, 2.));
            const float v = float(level * std::sin(juce::MathConstants<double>::twoPi * hz * time));
            b.setSample(0, i, v);
            if (channels == 2)
                b.setSample(1, i, -v * .7f);
        }
        need(w->writeFromAudioSampleBuffer(b, 0, n), "write source");
        at += n;
    }
    w.reset();
    need(staged.overwriteTargetFileWithTemporary(), "publish fixture");
}
Session score(const juce::File& folder)
{
    Session s;
    s.folder = folder;
    s.bars = 3;
    s.bpm = 120;
    s.master = 1;
    s.songEnd = 7;
    s.renderBits = 32;
    s.renderRate = 48000;
    auto t = makeTrack("audio", "Elastic fixture", 0);
    t.gain = 1;
    Clip c;
    c.file = "Sources/Audio/source.wav";
    c.name = "Source";
    c.beat = .25;
    c.length = 4;
    t.clips.push_back(c);
    s.tracks.push_back(t);
    return s;
}
struct Graph
{
    juce::AudioFormatManager files;
    juce::AudioPluginFormatManager plugins;
    juce::KnownPluginList known;
    std::unique_ptr<RenderGraph> graph;
    Graph(const Session& s, double rate, int stem = -1, bool offline = true,
          const elasticAudio::Snapshot* ready = nullptr)
    {
        files.registerBasicFormats();
        graph = std::make_unique<RenderGraph>(s, files, plugins, known, rate, 512, offline, stem, false, ready);
        need(graph->errors.isEmpty(), graph->errors);
    }
    Audio print(Frame first, int frames, int quantum = 257, bool loop = false)
    {
        Audio result(2, frames);
        for (int i = 0; i < frames; i += quantum)
        {
            const int n = std::min(quantum, frames - i);
            Audio view(result.getArrayOfWritePointers(), 2, i, n);
            graph->render(view, first + i, n, true, nullptr, i == 0, loop);
        }
        return result;
    }
};
double error(const Audio& a, const Audio& b, int offset = 0)
{
    need(offset >= 0 && offset + b.getNumSamples() <= a.getNumSamples(), "comparison extent");
    double worst = 0;
    for (int c = 0; c < 2; ++c)
        for (int i = 0; i < b.getNumSamples(); ++i)
            worst = std::max(worst, std::abs(double(a.getSample(c, offset + i)) - b.getSample(c, i)));
    return worst;
}
double crossings(const Audio& a, int first, int n, double rate)
{
    const auto* x = a.getReadPointer(0) + first;
    double f = 0, l = 0;
    int cycles = 0;
    for (int i = 1; i < n; ++i)
        if (x[i - 1] < 0.f && x[i] >= 0.f)
        {
            const double t = i - 1. + double(-x[i - 1]) / (x[i] - x[i - 1]);
            if (cycles++ == 0)
                f = t;
            l = t;
        }
    need(cycles > 15, "audible tone");
    return (cycles - 1) * rate / (l - f);
}
Audio decode(const juce::File& f)
{
    juce::AudioFormatManager formats;
    formats.registerBasicFormats();
    std::unique_ptr<juce::AudioFormatReader> reader(formats.createReaderFor(f));
    need(reader && reader->lengthInSamples < 1000000 && reader->usesFloatingPointData, "floating-point export");
    Audio out(2, int(reader->lengthInSamples));
    need(reader->read(&out, 0, out.getNumSamples(), 0, true, true), "read exported audio");
    return out;
}
#if JUCE_MAC || JUCE_WINDOWS
void pumpUntil(const std::function<bool()>& ready)
{
    const auto limit = juce::Time::getMillisecondCounterHiRes() + 20000.;
    while (!ready() && juce::Time::getMillisecondCounterHiRes() < limit)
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
    need(ready(), "background preparation completion");
}
#endif

} // namespace

void checkElasticRendering()
{
    Workspace work;
    auto s = score(work.path);
    auto& c = s.tracks[0].clips[0];
    auto wav = s.folder.getChildFile(c.file);
    source(wav, 44100, 2, 88200, 440.);
    ConductorMap map(s);
    auto raw = Graph(s, 48000).print(0, 110000);
    ok(elastic::enable(c, map));
    need(!elasticAudio::needsPreparation(c, map), "unity identity detection");
    auto neutral = Graph(s, 48000).print(0, 110000);
    need(error(raw, neutral) == 0., "identity must null sample-for-sample");
    need(error(raw, Graph(s, 48000).print(0, 110000, 71)) < 2.e-6, "SRC block-size invariance");
    ok(elastic::fitBeats(c, 6., map));
    elasticAudio::Asset stretched;
    ok(elasticAudio::prepare(s, map, c, stretched));
    Graph graph(s, 48000);
    auto full = graph.print(0, 160000);
    auto pitch = crossings(full, 48000, 32000, 48000);
    need(std::abs(pitch - 440.) < 1.5, "stretch changed pitch");
    ok(elastic::setPitch(c, 7., map));
    auto shifted = Graph(s, 48000).print(0, 160000);
    const double transposed = crossings(shifted, 48000, 32000, 48000);
    need(std::abs(transposed - 440. * std::exp2(7. / 12.)) < .15, "independent transpose");
    auto section = Graph(s, 48000, 0).print(38821, 29123, 37);
    need(error(shifted, section, 38821) < 1.e-7, "aligned random-access stem");
    Graph live(s, 48000, -1, false);
    auto realtime = live.print(0, 160000, 127);
    need(error(shifted, realtime) < 1.e-7, "live/offline agreement");
    live.graph->restartLoop();
    auto repeat = live.print(38821, 29123, 21, true);
    need(error(shifted, repeat, 38821) < 1.e-7, "loop restart");
    elasticAudio::Asset before;
    ok(elasticAudio::prepare(s, map, c, before));
    auto split = s;
    auto& t = split.tracks[0];
    Clip second = t.clips[0];
    const double cut = 2.371;
    t.clips[0].length = cut;
    ok(elastic::trimLeft(second, cut, map));
    second.id = juce::Uuid().toString();
    t.clips.push_back(second);
    need(error(shifted, Graph(split, 48000).print(0, 160000, 89)) < 1.e-7, "split retains stretch history");
    auto high = Graph(s, 96000).print(38000, 70000);
    need(std::abs(crossings(high, 4000, 60000, 96000) - transposed) < 1.5, "sample-rate independent pitch");
    {
        Engine engine;
        auto f = s.folder.getChildFile("elastic-full.wav"), stem = s.folder.getChildFile("elastic-stem.wav"),
             sectionFile = s.folder.getChildFile("elastic-loop.wav");
        auto problem = engine.exportAudio(s, f);
        need(problem.isEmpty(), problem);
        problem = engine.exportAudio(s, stem, 0);
        need(problem.isEmpty(), problem);
        s.loopStart = 1.134;
        s.loopEnd = 4.89;
        problem = engine.exportAudio(s, sectionFile, -1, true);
        need(problem.isEmpty(), problem);
        auto mixFile = decode(f), stemFile = decode(stem), loop = decode(sectionFile);
        need(error(mixFile, stemFile) == 0. &&
                 error(mixFile, loop, int(map.beatToFrame(s.loopStart, 48000))) == 0.,
             "actual mix/stem/loop WAV renders align");
#if JUCE_MAC || JUCE_WINDOWS
        need(engine.setSession(s).isEmpty(), "initial live graph");
        auto changed = s;
        changed.tracks[0].clips[0].elastic.pitchSemitones = -3;
        juce::String message;
        bool finished = false, guard = false;
        auto complete = [&](juce::String msg)
        {
            message = msg;
            finished = true;
        };
        engine.setElasticClipAsync(changed, s.tracks[0].id, c.id, complete,
                                   [&]
                                   {
                                       guard = true;
                                       return false;
                                   });
        pumpUntil([&] { return finished; });
        need(guard && message.isNotEmpty(), "stale editor guard");
        finished = false;
        engine.setElasticClipAsync(changed, s.tracks[0].id, c.id, complete);
        pumpUntil([&] { return finished; });
        need(message.isEmpty(), message);
        finished = false;
        engine.stageElastic(s, complete);
        engine.cancelElasticUpdate();
        pumpUntil([&] { return finished; });
        need(message.isNotEmpty(), "explicit preparation cancellation");
        finished = false;
        engine.stageElastic(s, complete);
        pumpUntil([&] { return finished; });
        need(message.isEmpty() && engine.setSession(s).isEmpty(), "staged project handoff");
#endif
    }
    // Pinned media is immutable during an unrelated mixer rebuild. Fresh
    // opening/export must still validate every source byte even when the OS
    // file identity, length and millisecond timestamp all stay unchanged.
    auto loaded = live.graph->loadedElastic();
    need(loaded->find(s, c) != nullptr, "retained graph source snapshot");
    auto canonical = s;
    auto& emitted = canonical.tracks[0].clips[0];
    emitted.file = before.file.getRelativePathFrom(s.folder).replaceCharacter('\\', '/');
    emitted.elastic = {};
    emitted.offset = 0;
    need(error(Graph(s, 96000).print(19000, 100000), Graph(canonical, 96000).print(19000, 100000)) < 2.e-6,
         "prepared rate conversion agrees with the normal high-quality playback SRC");
    const auto savedTime = wav.getLastModificationTime();
    const auto identity = wav.getFileIdentifier(), bytes = juce::uint64(wav.getSize());
    const auto changedWave = s.folder.getChildFile("Sources/Audio/replacement.wav");
    source(changedWave, 44100, 2, 88200, 550.);
    {
        juce::FileInputStream incoming(changedWave);
        juce::FileOutputStream original(wav);
        need(incoming.openedOk() && original.openedOk() && original.setPosition(0) &&
                 original.writeFromInputStream(incoming, -1) == juce::int64(bytes),
             "in-place source rewrite");
        original.flush();
    }
    wav.setLastModificationTime(savedTime);
    need(wav.getFileIdentifier() == identity && juce::uint64(wav.getSize()) == bytes &&
             wav.getLastModificationTime() == savedTime,
         "unchanged source filesystem stamps");
    need(loaded->find(s, c) != nullptr &&
             error(shifted, Graph(s, 48000, -1, false, loaded.get()).print(0, 160000)) == 0,
         "unrelated graph update reuses the verified audible source snapshot");
    elasticAudio::Asset replaced;
    ok(elasticAudio::prepare(s, map, c, replaced));
    need(replaced.file != before.file && replaced.file.existsAsFile(), "source-content invalidation");
    auto replacement = Graph(s, 48000).print(38000, 61000);
    need(std::abs(crossings(replacement, 3000, 48000, 48000) - 550. * std::exp2(7. / 12.)) < 2.,
         "updated source audible");
    auto uncached = c;
    uncached.elastic.pitchSemitones = -5;
    int polls = 0;
    elasticAudio::Asset aborted;
    need(elasticAudio::prepare(s, map, uncached, aborted, [&] { return ++polls >= 5; }).failed() &&
             aborted.file == juce::File{},
         "canceled render publication");
    // Re-open with a collected source and no prior derived media.
    Workspace moved;
    auto relocated = s;
    relocated.folder = moved.path;
    auto target = moved.path.getChildFile(c.file);
    ok(target.getParentDirectory().createDirectory());
    need(wav.copyFileTo(target), "relocate raw media");
    need(error(replacement, Graph(relocated, 48000).print(38000, 61000)) == 0, "portable cache regeneration");
    {
        auto comped = s;
        auto& clip = comped.tracks.front().clips.front();
        clip.elastic.pitchSemitones = 0;
        const juce::String alternate = "Sources/Audio/other.wav";
        source(s.folder.getChildFile(alternate), 48000, 1, 96000, 330.);
        juce::String take;
        ok(comp::addTake(clip, "Other", alternate, 0, 0, 2, map, &take));
        ok(comp::selectRange(clip, take, 2., 4.4, map));
        auto composite = Graph(comped, 48000).print(0, 160000);
        const auto start = map.beatToFrame(clip.beat, 48000);
        need(std::abs(crossings(composite, int(start + 10000), 20000, 48000) - 550.) < 2. &&
                 std::abs(crossings(composite, int(start + 65000), 24000, 48000) - 330.) < 2.,
             "source-domain comp and mixed native rates");
        auto warped = comped;
        warped.tempos = {{0, 120, true}, {5, 180, false}};
        Graph liveComp(comped, 48000, -1, false);
        auto commit = liveComp.graph->prepareConductor(warped, 48000, 512);
        need(bool(commit), "live conductor plan");
        commit(0, false);
        need(error(liveComp.print(0, 120000), Graph(warped, 48000).print(0, 120000)) < 1.e-7,
             "live conductor re-warp matches offline");
    }
    // Source-domain burst at .8 s arrives at the nonlinear conductor-mapped target.
    source(wav, 44100, 1, 88200, 440., true);
    s.tempos = {{0, 120, true}, {5, 180, false}};
    ConductorMap ramp(s);
    c.elastic.pitchSemitones = 0;
    c.elastic.markers = {{0, 0}, {2.371, .8}, {6, 2.}};
    auto hit = Graph(s, 48000).print(0, 140000);
    int strongest = 0;
    for (int i = 1; i < hit.getNumSamples(); ++i)
        if (std::abs(hit.getSample(0, i)) > std::abs(hit.getSample(0, strongest)))
            strongest = i;
    const auto expected = ramp.beatToFrame(c.beat + 2.371, 48000);
    need(std::abs(strongest - expected) < 4800, "off-grid transient anchor follows conductor");
    for (int i = 0; i < hit.getNumSamples(); ++i)
        need(hit.getSample(0, i) == hit.getSample(1, i), "mono remains centered");
    std::cout << "Elastic pitch " << pitch << " Hz; +7 semitones " << transposed
              << " Hz; warp pulse peak offset " << 1000. * (strongest - expected) / 48000
              << " ms. Split, stem, loop, seek, refresh and relocation passed.\n";
}
} // namespace studio
