#include "../Plugins/Builtins.h"
#include "../Source/Engine/ClipConsolidation.h"
#include "../Source/Engine/ElasticAudio.h"
#include "../Source/Engine/Engine.h"
#include "../Source/Engine/PresetInterchange.h"
#include "../Source/Engine/Render.h"
#include "../Source/Model/ClipGain.h"
#include "../Source/Model/ClipBatch.h"
#include "../Source/Model/Comp.h"
#include "../Source/Model/Conductor.h"
#include "../Source/Model/Elastic.h"
#include "../Source/Model/FactorySound.h"
#include <filesystem>
#include <iostream>

namespace studio
{
void withGeneratedAudioOutput(Engine &,
                              const std::function<void(const std::function<juce::AudioBuffer<float>()> &)> &);
namespace
{
using namespace juce;
using Frame = std::int64_t;
using Audio = AudioBuffer<float>;
void expect(bool test, const String &why)
{
    if (!test)
        throw std::runtime_error(("Clip gain render: " + why).toStdString());
}
void ok(Result r) { expect(r.wasOk(), r.getErrorMessage()); }
void ok(const String &text) { expect(text.isEmpty(), text); }
struct Area
{
    File dir = File(String::fromUTF8(std::filesystem::temp_directory_path().u8string().c_str()))
                   .getChildFile("Undercut-clip-level-" + Uuid().toString());
    Area() { ok(createLayout(dir)); }
    ~Area() { dir.deleteRecursively(); }
};
void media(const File &f, int sr, bool constant = false, int variant = 0)
{
    auto output = openWav(f, sr, 2, 32);
    expect(bool(output), "open fixture");
    Audio block(2, 213);
    for (int at = 0; at < 3 * sr; at += 213)
    {
        const int n = std::min(213, 3 * sr - at);
        for (int i = 0; i < n; ++i)
        {
            const double sec = double(at + i) / sr;
            const float x =
                constant
                    ? .3f
                    : float(.18 + .13 * std::sin(MathConstants<double>::twoPi * (191. + 119. * variant) * sec) +
                            .02 * std::cos(4714. * sec));
            block.setSample(0, i, x);
            block.setSample(1, i, constant ? -.12f : float(.06 - .71 * x));
        }
        expect(output->writeFromAudioSampleBuffer(block, 0, n), "fixture media write");
    }
}
struct Graph
{
    AudioFormatManager formats;
    AudioPluginFormatManager plugins;
    KnownPluginList known;
    std::unique_ptr<RenderGraph> graph;
    Graph(const Session &s, int rate, int stem = -1, bool offline = true)
    {
        formats.registerBasicFormats();
        graph = std::make_unique<RenderGraph>(s, formats, plugins, known, rate, 512, offline, stem);
        ok(graph->errors);
    }
    Audio print(Frame start, int frames, int block = 257)
    {
        Audio result(2, frames);
        for (int i = 0; i < frames; i += block)
        {
            Audio out(result.getArrayOfWritePointers(), 2, i, std::min(block, frames - i));
            graph->render(out, start + i, out.getNumSamples(), true, nullptr, i == 0);
        }
        return result;
    }
};
double difference(const Audio &a, const Audio &b, int offset = 0)
{
    expect(a.getNumSamples() >= offset + b.getNumSamples(), "comparison extent");
    double error = 0;
    for (int ch = 0; ch < 2; ++ch)
        for (int i = 0; i < b.getNumSamples(); ++i)
            error = std::max(error, std::abs(double(a.getSample(ch, offset + i)) - b.getSample(ch, i)));
    return error;
}
Audio read(const File &file)
{
    AudioFormatManager fm;
    fm.registerBasicFormats();
    std::unique_ptr<AudioFormatReader> input(fm.createReaderFor(file));
    expect(input && input->usesFloatingPointData && input->lengthInSamples < 2000000, "finite float WAV");
    Audio data(2, int(input->lengthInSamples));
    expect(input->read(&data, 0, data.getNumSamples(), 0, true, true), "decode");
    return data;
}
Session base(const File &folder)
{
    Session s;
    s.folder = folder;
    s.bpm = 120;
    s.bars = 2;
    s.master = 1;
    s.renderRate = 48000;
    s.renderBits = 32;
    s.songEnd = 4.7;
    auto t = makeTrack("audio", "First phrase", 0);
    t.gain = 1;
    Clip c;
    c.name = "Phrase";
    c.file = "Sources/Audio/First.wav";
    c.beat = .31017;
    c.length = 3.73;
    c.offset = .21917;
    t.clips.push_back(c);
    s.tracks.push_back(t);
    return s;
}
double compareScalar(Session &s, int rate)
{
    const auto &clip = s.tracks.front().clips.front();
    const ConductorMap map(s);
    auto plain = s;
    plain.tracks[0].clips[0].gain = clip.gain;
    plain.tracks[0].clips[0].gain.bypassed = true;
    const int frames = int(map.beatToFrame(clip.beat + clip.length, rate) + 32);
    auto before = Graph(plain, rate).print(0, frames), actual = Graph(s, rate).print(0, frames);
    double worst = 0;
    for (int i = 0; i < frames; ++i)
    {
        const auto gain = clipGain::gainAt(clip, map.frameToBeat(i, rate) - clip.beat, map);
        for (int ch = 0; ch < 2; ++ch)
            worst = std::max(worst, std::abs(double(actual.getSample(ch, i)) - before.getSample(ch, i) * gain));
    }
    expect(worst < .000004, "independent per-sample clip-gain law, error " + String(worst, 9));
    auto direct = Graph(s, rate, 0).print(23437, 6306, 37);
    expect(difference(actual, direct, 23437) < .000003, "random access, stem and irregular host blocks");
    return worst;
}
void authored(Clip &c, const ConductorMap &map)
{
    ok(clipGain::setTrim(c, -2.8f));
    ok(clipGain::setPolarity(c, true));
    ok(clipGain::setNode(c, -1, .083, -11, GainInterpolation::smooth, false, map));
    ok(clipGain::setNode(c, -1, 1.53, 7, GainInterpolation::hold, false, map));
    ok(clipGain::setNode(c, -1, 2.12, -3, GainInterpolation::linearDb, true, map));
    ok(clipGain::setNode(c, -1, 3.2, -1, GainInterpolation::linearDb, false, map));
    ok(clipGain::setNode(c, -1, .13, 2, GainInterpolation::linearDb, false, map, true));
    ok(clipGain::setNode(c, -1, 3.06, -4, GainInterpolation::smooth, false, map, true));
    ok(clipGain::setFade(c, true, 0, .62, FadeLaw::equalPower, map));
    ok(clipGain::setFade(c, false, 2.81, c.length, FadeLaw::smooth, map));
}
void routing(const Session &edited, const File &folder)
{
    auto actual = edited;
    auto &track = actual.tracks.front();
    Engine e;
    const auto baked = folder.getChildFile("Sources/Audio/Baked reference.wav");
    ok(e.exportAudio(actual, baked, 0));
    auto carrier = makeTrack("audio", "Keyed tone", 1);
    carrier.gain = .6f;
    Clip tone;
    tone.file = "Sources/Audio/Other.wav";
    tone.beat = 0;
    tone.length = 4.7;
    carrier.clips = {tone};
    auto compressor = createBuiltin("compressor");
    expect(bool(compressor), "compressor fixture");
    for (auto *p : compressor->getParameters())
        if (auto *ranged = dynamic_cast<RangedAudioParameter *>(p))
        {
            const auto id = ranged->getParameterID();
            if (id == "threshold")
                ranged->setValueNotifyingHost(ranged->convertTo0to1(-38.f));
            if (id == "ratio")
                ranged->setValueNotifyingHost(ranged->convertTo0to1(11.f));
        }
    MemoryBlock bytes;
    compressor->getStateInformation(bytes);
    PluginSlot keyEffect;
    keyEffect.identifier = "compressor";
    keyEffect.state = bytes.toBase64Encoding();
    keyEffect.sidechainTrackId = track.id;
    carrier.inserts = {keyEffect};
    auto pre = makeTrack("return", "Pre", 2), post = makeTrack("return", "Post", 3);
    track.sends = {{pre.id, .23f, true, true, {}}, {post.id, .32f, false, true, {}}};
    track.gain = .34f;
    track.pan = -.24f;
    track.inserts = {{"compressor"}};
    track.postFx = {{"eq"}};
    actual.tracks.push_back(carrier);
    actual.tracks.push_back(pre);
    actual.tracks.push_back(post);
    auto expected = actual;
    auto &dry = expected.tracks.front().clips;
    Clip imported;
    imported.file = baked.getRelativePathFrom(folder).replaceCharacter('\\', '/');
    imported.beat = 0;
    imported.length = 4.7;
    dry = {imported};
    const int frames = int(ConductorMap(actual).beatToFrame(4.69, 48000));
    auto reference = Graph(expected, 48000).print(0, frames), live = Graph(actual, 48000).print(0, frames);
    expect(difference(reference, live) < 3.e-6,
           "source-level processing differs from printed-key and send routing");
    auto negative = actual;
    negative.tracks[0].clips[0].gain.bypassed = true;
    expect(difference(reference, Graph(negative, 48000).print(0, frames)) > .01, "routing negative control");
    actual.tracks[0].mute = true;
    expected.tracks[0].mute = true;
    const auto keyed = Graph(actual, 48000).print(0, frames);
    expect(difference(Graph(expected, 48000).print(0, frames), keyed) < 3.e-6,
           "muted key source still feeds processed clip levels");
    actual.tracks[0].clips[0].gain.bypassed = true;
    expect(difference(Graph(actual, 48000).print(0, frames), keyed) > .002,
           "dry sidechain carries a measurable gain change");
}

} // namespace
void checkClipGainRendering()
{
    Area area;
    const auto src = area.dir.getChildFile("Sources/Audio/First.wav");
    media(src, 44100);
    media(area.dir.getChildFile("Sources/Audio/Other.wav"), 48000, false, 1);
    auto s = base(area.dir);
    s.tempos = {{0, 120, true}, {2.17, 161, false}, {3.63, 85, false}};
    const ConductorMap map(s);
    auto &clip = s.tracks[0].clips[0];
    const auto plain = Graph(s, 48000).print(0, 92000);
    clip.gain.bypassed = true;
    expect(difference(plain, Graph(s, 48000).print(0, 92000)) == 0., "legacy unity path bit identity");
    clip.gain.bypassed = false;
    authored(clip, map);
    const auto rawError = compareScalar(s, 48000);
    {
        auto sourceShape = Graph(s, 48000).print(0, 100000);
        auto parts = s;
        clipBatch::Split split;
        ok(clipBatch::split(parts, {{parts.tracks[0].id, clip.id}}, clip.beat + 1.38179, map, split));
        expect(split.right.size() == 1 && split.splitClips.size() == 1, "fractional split result");
        const auto cut = Graph(parts, 48000).print(0, 100000);
        expect(difference(sourceShape, cut) < .000003, "fractional split preserves source samples and curve");
    }
    auto comp = s;
    auto &stacked = comp.tracks[0].clips[0];
    String take;
    ok(comp::addTake(stacked, "Bridge", "Sources/Audio/Other.wav", 0, 0, 2.7, map, &take));
    ok(comp::selectRange(stacked, take, .93, 2.41, map));
    stacked.crossfadeMs = 38;
    const auto stackError = compareScalar(comp, 48000);
    routing(comp, area.dir);
    {
        auto source = comp;
        auto &first = source.tracks[0];
        first.gain = .48f;
        first.pan = -.17f;
        first.inserts = {factorySound::patch("eq", "", {{"trim", -4}, {"mid", 2}})};
        Clip overlap = first.clips[0];
        overlap.id = Uuid().toString();
        overlap.name = "Additional overlap";
        overlap.beat = 1.231;
        overlap.length = .8;
        first.clips.push_back(overlap);
        auto other = makeTrack("audio", "Aligned answer", 1);
        Clip reply = s.tracks[0].clips[0];
        reply.id = Uuid().toString();
        reply.beat = .719;
        reply.length = 2.2;
        other.pan = .18f;
        other.gain = .51f;
        other.clips = {reply};
        const clipBatch::Selection selection{{first.id, first.clips[0].id}, {first.id, overlap.id}, {other.id, reply.id}};
        source.tracks.push_back(std::move(other));
        bool grouped = false;
        ok(clipBatch::setGrouped(source, selection, true, grouped));
        expect(grouped, "create linked consolidation fixture");
        clipConsolidation::Batch batch;
        ok(batch.prepare(source, selection));
        Session rejected;
        clipBatch::Selection made;
        auto stale = source;
        stale.tracks[0].clips[0].gain.trimDb += .1f;
        expect(batch.publish(stale, rejected, made).failed() && made.empty(), "stale consolidation modified its selection");
        Session printed;
        ok(batch.publish(source, printed, made));
        auto &left = printed.tracks[0].clips[0];
        auto &right = printed.tracks[1].clips[0];
        expect(made.size() == 2 && printed.tracks[0].clips.size() == 1 && printed.tracks[1].clips.size() == 1 &&
                    left.beat == right.beat && left.length == right.length && left.clipGroupId.isNotEmpty() &&
                    left.clipGroupId == right.clipGroupId && left.takes.empty(), "consolidation did not align the grouped lanes");
        expect(printed.tracks[0].inserts[0].instanceId == source.tracks[0].inserts[0].instanceId &&
                    difference(Graph(source, 48000).print(0, 120000), Graph(printed, 48000).print(0, 120000)) < 3.e-6,
               "consolidation changed the processed audio or baked the live insert");
        auto versions = savedVersions(printed);
        expect(!versions.isEmpty(), "missing saved consolidation originals");
        Session recovered;
        ok(restoreVersionAsCopy(printed, versions[0], recovered));
        expect(recovered.tracks[0].clips.size() == 2 && !recovered.tracks[0].clips[0].takes.empty(),
               "previous save lost the comp or overlapping source");
        batch.keep();
    }
    {
        auto change = comp;
        change.tracks[0].inserts = {{"eq"}};
        auto instrument = makeTrack("midi", "Other instrument", 1);
        instrument.instrument = "synth";
        change.tracks.push_back(instrument);
        Graph rig(change, 48000, -1, false);
        auto *eq = rig.graph->processor(0, 0);
        auto *synth = rig.graph->processor(1, -1);
        expect(eq && synth, "live graph devices");
        auto &target = change.tracks[0].clips[0];
        const auto &tid = change.tracks[0].id;
        String error;
        auto bad = change;
        bad.tracks[0].clips[0].takes.back().offset = .03;
        expect(!rig.graph->prepareClipGains(bad, tid, {target.id}, error) && error.isNotEmpty(),
               "reject stale take mapping");
        ok(clipGain::setTrim(target, -5.4f));
        auto commit = rig.graph->prepareClipGains(change, tid, {target.id}, error);
        expect(bool(commit), "prepare live comp edit");
        commit(0, false);
        expect(eq == rig.graph->processor(0, 0) && synth == rig.graph->processor(1, -1),
               "gain update preserved the track rack and other instrument");
        auto from = rig.print(23004, 4096, 31);
        auto expected = Graph(change, 48000, -1, false).print(23004, 4096, 31);
        expect(difference(from, expected) == 0., "hot edited comp rack matches a fresh graph");
    }
    auto warped = comp;
    auto &stretched = warped.tracks[0].clips[0];
    ok(elastic::fitBeats(stretched, 4.91, map));
    ok(elastic::setPitch(stretched, 3, map));
    elasticAudio::Asset a, b;
    ok(elasticAudio::prepare(warped, map, stretched, a));
    const auto warpError = compareScalar(warped, 44100);
    auto different = stretched;
    ok(clipGain::setTrim(different, 3.1f));
    ok(elasticAudio::prepare(warped, map, different, b));
    expect(a.file == b.file, "gain must not alter elastic-content identity");

    {
        auto source = warped;
        auto second = makeTrack("audio", "Second reverse print", 1);
        auto other = s.tracks[0].clips[0];
        other.id = Uuid().toString();
        other.timeLocked = true;
        other.gain.muted = true;
        second.clips = {other};
        source.tracks.push_back(second);
        const clipBatch::Selection selected{{source.tracks[0].id, stretched.id}, {second.id, other.id}};
        bool changed = false;
        ok(clipBatch::setGrouped(source, selected, true, changed));
        const auto original = source.tracks[0].clips[0];
        const auto dry = area.dir.getChildFile("Forward warped comp.wav");
        ok(clipLevels::print(source, original, dry));
        auto expected = read(dry);
        expect(expected.getNumSamples() > 32768, "reverse fixture needs independent I/O blocks");
        expected.reverse(0, expected.getNumSamples());
        clipConsolidation::Batch reversal(clipBatch::Print::reverse);
        ok(reversal.prepare(source, selected));
        auto stale = source;
        stale.tracks.back().clips.front().offset += .02;
        Session reversed;
        clipBatch::Selection retained;
        expect(reversal.publish(stale, reversed, retained).failed() && retained.empty(), "stale selection published reverse audio");
        ok(reversal.publish(source, reversed, retained));
        const auto &processed = reversed.tracks[0].clips[0];
        const auto &muted = reversed.tracks[1].clips[0];
        const auto actual = read(area.dir.getChildFile(processed.file));
        expect(actual.getNumSamples() == expected.getNumSamples() && difference(expected, actual) == 0.,
               "reverse audio changed the order or value of the edited stereo frames");
        expect(retained == selected && processed.beat == original.beat && processed.length == original.length &&
                    processed.clipGroupId == original.clipGroupId && processed.takes.empty() && !processed.elastic.enabled &&
                    muted.timeLocked && muted.gain.muted && read(area.dir.getChildFile(muted.file)).getMagnitude(0, 2000) > 0.f,
               "reverse moved a clip, broke a group, muted its source print, or lost the elapsed-time lock");
        const auto printAgain = area.dir.getChildFile("Replayed reverse.wav");
        ok(clipLevels::print(reversed, processed, printAgain));
        expect(difference(expected, read(printAgain)) < 3.e-6, "reversed clip playback shifted within its original range");
        Session saved;
        const auto versions = savedVersions(reversed);
        const auto undo = versions.getFirst();
        expect(undo.getFileName().contains("Before reversal"), "reverse did not save an editable original version");
        ok(restoreVersionAsCopy(reversed, undo, saved));
        expect(saved.tracks[0].clips[0].elastic.enabled && !saved.tracks[0].clips[0].takes.empty(),
               "reverse original lost its editable source");
        reversal.keep();
    }

    auto dc = base(area.dir);
    dc.tempos.clear();
    dc.tracks[0].clips.clear();
    dc.songEnd = 4;
    const String dcName = "Sources/Audio/Constant.wav";
    media(area.dir.getChildFile(dcName), 48000, true);
    Clip first;
    first.name = "Left";
    first.file = dcName;
    first.beat = 0;
    first.length = 2;
    Clip next = first;
    next.id = Uuid().toString();
    next.name = "Right";
    next.beat = 1;
    dc.tracks[0].clips = {first, next};
    ok(clipGain::crossfade(dc, 0, 0, 1, 1., FadeLaw::linear, false));
    auto linear = Graph(dc, 48000).print(0, 72000);
    for (int i = 0; i < linear.getNumSamples(); ++i)
        expect(std::abs(linear.getSample(0, i) - .3) < .000002, "linear complementary overlapping sources");
    const auto id = dc.tracks[0].clips[0].gain.fadeOut.pairId;
    ok(clipGain::setPairRange(dc.tracks[0], id, 1, 2, FadeLaw::equalPower));
    auto equal = Graph(dc, 48000).print(0, 72000);
    expect(std::abs(equal.getSample(0, 36000) - .3 * std::sqrt(2.)) < .000002, "equal-power midpoint");
    {
        auto live = dc;
        auto &track = live.tracks[0];
        track.clips[0].gain = {};
        track.clips[1].gain = {};
        track.clips[1].beat = 0;
        track.clips[1].length = 2;
        Engine engine;
        ok(engine.setSession(live));
        withGeneratedAudioOutput(
            engine,
            [&](const auto &pull)
            {
                engine.play();
                pull();
                auto prior = pull();
                expect(std::abs(prior.getSample(0, 230) - .6f) < 2.e-6, "hot input");
                ok(clipGain::setMuted(track.clips[0], true));
                ok(clipGain::setPolarity(track.clips[1], true));
                const auto a = track.clips[0].id, b = track.clips[1].id;
                expect(engine.updateClipGains(live, track.id, {a, "missing"}).failed(), "atomic stale edit guard");
                auto rejected = pull();
                expect(rejected.getSample(0, 221) == prior.getSample(0, 221),
                       "rejected batch partially changed sound");
                ok(engine.updateClipGains(live, track.id, {a, b}));
                auto change = pull();
                float last = .6f;
                for (int i = 0; i < change.getNumSamples(); ++i)
                {
                    const float x = change.getSample(0, i);
                    expect(std::abs(x - last) < .0041f, "5 ms live edit slew");
                    last = x;
                }
                expect(std::abs(last + .3f) < .000002f && engine.playing(),
                       "simultaneous hot commit or transport");
                ok(clipGain::setMuted(track.clips[0], false));
                ok(engine.updateClipGain(live, track.id, a));
                engine.seek(.55);
                auto sought = pull();
                expect(std::abs(sought.getSample(0, 0)) < 2.e-6, "seek applies authored gain immediately");
                engine.stop();
                const auto modelBefore = track.clips[1].gain;
                auto audition = track.clips[1].gain;
                audition.bypassed = true;
                ok(engine.previewClipGains(live, track.id, {{b, audition}}));
                engine.seek(.63);
                engine.play();
                auto audible = pull();
                expect(std::abs(audible.getSample(0, 0) - .6f) < 2.e-6 && modelBefore == track.clips[1].gain,
                       "transient bypass preview kept model intact");
                ok(engine.updateClipGain(live, track.id, b));
                engine.seek(.44);
                auto restored = pull();
                expect(std::abs(restored.getSample(0, 0)) < 2.e-6, "preview restoration");
                engine.stop();
            });
    }
    Engine engine;
    auto mix = area.dir.getChildFile("Mixdowns/active.wav"), stem = area.dir.getChildFile("Stems/active.wav");
    ok(engine.exportAudio(dc, mix));
    ok(engine.exportAudio(dc, stem, 0));
    expect(difference(read(mix), read(stem)) == 0, "isolated file export");
    TrackFreeze print;
    ok(engine.freezeTrack(dc, dc.tracks[0].id, 0, 48000, 0, print));
    expect(difference(read(area.dir.getChildFile(print.keyFile)), equal) == 0,
           "freeze source contains exactly one clip gain stage");
    std::cout << "Clip gain scalar peak errors, plain " << rawError << ", comp " << stackError << ", warped comp "
              << warpError << ".\n";
}
void checkHostedClipGainRendering(const juce::File &vstFolder)
{
    if (vstFolder == juce::File{})
        return;
    Area area;
    auto s = base(area.dir);
    s.tempos = {{0, 120, true}, {2.17, 161, false}, {3.63, 85, false}};
    media(area.dir.getChildFile("Sources/Audio/First.wav"), 44100);
    media(area.dir.getChildFile("Sources/Audio/Other.wav"), 48000, false, 1);
    auto &clip = s.tracks[0].clips[0];
    ConductorMap map(s);
    String take;
    ok(comp::addTake(clip, "Bridge", "Sources/Audio/Other.wav", 0, 0, 2.7, map, &take));
    ok(comp::selectRange(clip, take, .93, 2.41, map));
    authored(clip, map);
    Engine e;
    String identifier, bundlePath;
    const auto bundles = vstFolder.findChildFiles(File::findFilesAndDirectories, true, "Press Compressor.vst3");
    expect(!bundles.isEmpty(), "Press Compressor VST3 missing from supplied suite");
    const auto scan = e.scanPlugins(FileSearchPath(bundles[0].getParentDirectory().getFullPathName()), false);
    for (const auto &device : scan)
        if (device.name == "Press Compressor" && File(device.fileOrIdentifier).isAChildOf(vstFolder))
        {
            identifier = device.createIdentifierString();
            bundlePath = device.fileOrIdentifier;
            break;
        }
    expect(identifier.isNotEmpty(), "external Press descriptor missing");
    // Bake only the level-managed source. This WAV is the alternate input for
    // both hosted paths.
    const auto baked = area.dir.getChildFile("Sources/Audio/Printed.wav");
    ok(e.exportAudio(s, baked, 0));
    auto carrier = makeTrack("audio", "Carrier", 1);
    carrier.gain = .65f;
    Clip tone;
    tone.file = "Sources/Audio/Other.wav";
    tone.length = 4.7;
    carrier.clips = {tone};
    carrier.inserts = {{identifier}};
    carrier.inserts[0].sidechainTrackId = s.tracks[0].id;
    s.tracks[0].inserts = {{identifier}};
    s.tracks[0].gain = .67f;
    s.tracks.push_back(carrier);
    ok(e.setSession(s));
    expect(e.acceptsSidechain(1, 0), "loadable external dry-key bus");
    auto native = createBuiltin("compressor");
    for (auto *p : native->getParameters())
        if (auto *ranged = dynamic_cast<RangedAudioParameter *>(p))
        {
            const auto id = ranged->getParameterID();
            if (id == "threshold")
                ranged->setValueNotifyingHost(ranged->convertTo0to1(-38.f));
            if (id == "ratio")
                ranged->setValueNotifyingHost(ranged->convertTo0to1(11.f));
        }
    MemoryBlock preset;
    ok(presets::capture(*native, "compressor", preset));
    ok(e.applyPreset(0, 0, {}, preset));
    ok(e.applyPreset(1, 0, {}, preset));
    e.capturePluginState(s);
    auto reference = s;
    Clip flat;
    flat.file = "Sources/Audio/Printed.wav";
    flat.length = 4.7;
    reference.tracks[0].clips = {flat};
    auto print = [&](const Session &session, const String &name)
    {
        const auto file = area.dir.getChildFile("Mixdowns/" + name + ".wav");
        ok(e.exportAudio(session, file));
        return read(file);
    };
    const auto actual = print(s, "Edited");
    const auto expected = print(reference, "Source print");
    const auto insertsError = difference(actual, expected);
    expect(insertsError < .000003, "hosted first insert + key differs from printed source");
    auto firstBypass = s;
    firstBypass.tracks[0].inserts[0].bypass = true;
    const auto insertDelta = difference(actual, print(firstBypass, "First bypass"));
    expect(insertDelta > .008, "first hosted insert negative control");
    s.tracks[0].mute = true;
    reference.tracks[0].mute = true;
    auto keyed = print(s, "Keyed");
    const auto keyError = difference(keyed, print(reference, "Key from source print"));
    expect(keyError < .000003, "hosted sidechain input differs");
    s.tracks[0].clips[0].gain.bypassed = true;
    const auto keyDelta = difference(keyed, print(s, "Key ignoring clip gain"));
    expect(keyDelta > .002, "real VST3 sidechain did not respond to clip gain");
    std::cout << "Hosted clip gain (" << bundlePath << ") first insert + key null " << insertsError
              << ", key-only null " << keyError << ", bypass/key negative controls " << insertDelta << " / "
              << keyDelta << ".\n";
}
} // namespace studio
