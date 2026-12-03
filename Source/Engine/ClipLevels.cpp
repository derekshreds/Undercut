#include "ClipLevels.h"
#include "Render.h"
#include "RenderIntegrity.h"
#include "ElasticAudio.h"
#include "../Model/Elastic.h"
#include "../Model/BeatMapping.h"
#include "../Model/ClipGain.h"
#include "../Model/Conductor.h"
#include "../Model/PublishFile.h"
#include <juce_cryptography/juce_cryptography.h>
#include <cmath>

namespace studio::clipLevels
{
using namespace juce;
namespace
{
bool cancelled(const Cancel &c)
{
    return c && c();
}
Result fail(String s)
{
    return Result::fail(std::move(s));
}
struct PendingDirectory
{
    File f;
    bool owned = false;
    ~PendingDirectory()
    {
        if (owned)
            f.deleteRecursively();
    }
};
float peak(const RenderReport &r)
{
    return std::max(r.truePeakDbTP[0], r.truePeakDbTP[1]);
}
var measurement(const RenderReport &r)
{
    DynamicObject::Ptr o = new DynamicObject;
    if (std::isfinite(r.loudness.integrated))
        o->setProperty("integratedLUFS", r.loudness.integrated);
    if (std::isfinite(peak(r)))
        o->setProperty("truePeakDBTP", peak(r));
    o->setProperty("frames", r.frames);
    o->setProperty("rate", r.sampleRate);
    return var(o.get());
}
const char *name(Method m)
{
    return m == Method::loudness ? "loudness" : m == Method::truePeak ? "peak" : "ride";
}
String digestAudio(const File &file, const Cancel &cancel)
{
    AudioFormatManager formats;
    formats.registerBasicFormats();
    std::unique_ptr<AudioFormatReader> reader(formats.createReaderFor(file));
    if (!reader)
        return {};
    // JUCE's WAV metadata need not be byte-identical across freshly rendered files.
    // Hash the lossless stereo PCM by streaming fixed-size chunk hashes with bounded memory.
    AudioBuffer<float> b(2, 16384);
    MemoryOutputStream chunks;
    chunks.writeInt64(reader->lengthInSamples);
    chunks.writeDouble(reader->sampleRate);
    for (int64 at = 0; at < reader->lengthInSamples;)
    {
        if (cancelled(cancel))
            return {};
        int n = int(std::min<int64>(b.getNumSamples(), reader->lengthInSamples - at));
        if (!reader->read(&b, 0, n, at, true, true))
            return {};
        for (int ch = 0; ch < 2; ++ch)
        {
            auto sum = SHA256(b.getReadPointer(ch), size_t(n) * sizeof(float)).getRawData();
            chunks.write(sum.getData(), sum.getSize());
        }
        at += n;
    }
    return SHA256(chunks.getData(), chunks.getDataSize()).toHexString();
}
Result sourceHashes(const Session &s, const Clip &c, var &hashes, const Cancel &cancel)
{
    StringArray paths;
    if (c.file.isNotEmpty())
        paths.add(c.file);
    for (const auto &t : c.takes)
        if (t.file.isNotEmpty())
            paths.addIfNotAlreadyThere(t.file);
    paths.sort(false);
    Array<var> rows;
    for (const auto &path : paths)
    {
        if (cancelled(cancel))
            return fail("Level analysis canceled.");
        auto file = s.folder.getChildFile(path);
        if (!file.existsAsFile())
            return fail("Missing source media: " + path);
        DynamicObject::Ptr row = new DynamicObject;
        row->setProperty("file", path);
        row->setProperty("bytes", file.getSize());
        row->setProperty("sha256", SHA256(file).toHexString());
        rows.add(var(row.get()));
    }
    hashes = var(rows);
    return Result::ok();
}
bool sameSamples(const File &a, const File &b, const Cancel &cancel)
{
    AudioFormatManager formats;
    formats.registerBasicFormats();
    std::unique_ptr<AudioFormatReader> x(formats.createReaderFor(a)), y(formats.createReaderFor(b));
    if (!x || !y || x->sampleRate != y->sampleRate || x->lengthInSamples != y->lengthInSamples ||
        x->numChannels != 2 || y->numChannels != 2)
        return false;
    AudioBuffer<float> left(2, 8192), right(2, 8192);
    for (int64 pos = 0; pos < x->lengthInSamples;)
    {
        if (cancelled(cancel))
            return false;
        int n = int(std::min<int64>(8192, x->lengthInSamples - pos));
        if (!x->read(&left, 0, n, pos, true, true) || !y->read(&right, 0, n, pos, true, true))
            return false;
        for (int ch = 0; ch < 2; ++ch)
            for (int i = 0; i < n; ++i)
            {
                float l = left.getSample(ch, i), r = right.getSample(ch, i);
                if (!std::isfinite(l) || !std::isfinite(r) ||
                    std::abs(l - r) > 2e-7f + 2e-6f * std::max(std::abs(l), std::abs(r)))
                    return false;
            }
        pos += n;
    }
    return true;
}
struct Sample
{
    double seconds;
    float db;
};
std::vector<ClipGainNode> simplify(const std::vector<Sample> &samples, double tolerance)
{
    std::vector<ClipGainNode> result;
    if (samples.empty())
        return result;
    // Maintain the range of slopes satisfying every intervening sample.
    // Confirm the endpoint slope before extending, giving a bounded one-pass curve fitter.
    auto append = [&](size_t i)
    { result.push_back({samples[i].seconds, samples[i].db, GainInterpolation::linearDb, false}); };
    append(0);
    size_t start = 0;
    double low = -1.e30, high = 1.e30;
    for (size_t i = 1; i < samples.size(); ++i)
    {
        const auto &a = samples[start];
        const auto &p = samples[i];
        const double dx = p.seconds - a.seconds;
        if (dx <= 0)
            continue;
        const double slope = (p.db - a.db) / dx;
        if ((slope < low || slope > high) && i > start + 1)
        {
            append(i - 1);
            start = i - 1;
            low = -1.e30;
            high = 1.e30;
            --i;
            continue;
        }
        low = std::max(low, (p.db - a.db - tolerance) / dx);
        high = std::min(high, (p.db - a.db + tolerance) / dx);
    }
    if (samples.back().seconds > result.back().sourceSeconds)
        append(samples.size() - 1);
    return result;
}
Result trace(const File &audio, Clip &c, const ConductorMap &map, rider::Settings settings, int &count,
             const Cancel &cancel)
{
    AudioFormatManager formats;
    formats.registerBasicFormats();
    std::unique_ptr<AudioFormatReader> reader(formats.createReaderFor(audio));
    if (!reader || reader->numChannels != 2)
        return fail("Could not read the clip performance.");
    settings.relative = false;
    settings.trim = 0;
    rider::Kernel kernel;
    kernel.prepare(reader->sampleRate);
    std::vector<Sample> samples;
    const auto sr = reader->sampleRate;
    const int64 origin = map.beatToFrame(c.beat, sr);
    auto store = [&](int64 f, float db)
    {
        const auto beat = f == 0 ? 0.
                          : f == reader->lengthInSamples
                              ? c.length
                              : std::clamp(map.frameToBeat(origin + f, sr) - c.beat, 0., c.length);
        const auto t = elastic::sourceAt(c, beat, map);
        if (!samples.empty() && t <= samples.back().seconds)
        {
            samples.back().db = db;
            return;
        }
        samples.push_back({t, db});
    };
    bool heard=false;
    store(0, 0);
    AudioBuffer<float> buffer(2, 8192);
    for (int64 at = 0; at < reader->lengthInSamples;)
    {
        if (cancelled(cancel))
            return fail("Level analysis canceled.");
        int n = int(std::min<int64>(buffer.getNumSamples(), reader->lengthInSamples - at));
        if (!reader->read(&buffer, 0, n, at, true, true))
            return fail("Could not decode the isolated clip.");
        const auto *l = buffer.getReadPointer(0);
        const auto *r = buffer.getReadPointer(1);
        for (int j = 0; j < n; ++j)
        {
            const float gain = kernel.process(l[j], r[j], 2, 0, 0, 0, settings);
            const auto f = at + j;
            if(kernel.completedInterval())heard|=kernel.meters().active;
            if (f > 0 && f % kernel.interval() == 0)
                store(f, float(20. * std::log10(double(gain))));
        }
        at += n;
    }
    store(reader->lengthInSamples,
          float(20. * std::log10(double(kernel.process(0, 0, 2, 0, 0, 0, settings)))));
    if(!heard)return fail("The ride detected no active program. Lower its gate or use peak matching.");
    const auto points = simplify(samples, .08);
    count = int(points.size());
    return clipGain::replaceVisibleRide(c, points, map);
}
} // namespace
String recipe(const Session &s, const Clip &c)
{
    // A moved project keeps its recipe. Only fields affecting the decoded clip belong here.
    Array<var> info{c.id,
                    c.file,
                    c.beat,
                    c.length,
                    c.offset,
                    c.compOrigin,
                    c.crossfadeMs,
                    c.timeLocked,
                    s.bpm,
                    s.renderRate,
                    conductorSettings(s),
                    elastic::encode(c),
                    clipGain::encode(c.gain)};
    for (const auto &take : c.takes)
        info.add(var(Array<var>{take.id, take.file, take.start, take.offset, take.length}));
    for (const auto &r : c.compRanges)
        info.add(var(Array<var>{r.takeId, r.start, r.end}));
    const auto text = JSON::toString(var(info), true, 12);
    return SHA256(text.toRawUTF8(), text.getNumBytesAsUTF8()).toHexString();
}
Session timing(const Session& original)
{
    Session s;
    s.name = original.name;
    s.folder = original.folder;
    s.bpm = original.bpm;
    s.renderRate = original.renderRate;
    s.bars = original.bars;
    s.initialNumerator = original.initialNumerator;
    s.initialDenominator = original.initialDenominator;
    s.tempos = original.tempos;
    s.meters = original.meters;
    return s;
}
Result print(const Session &original, const Clip &clip, const File &dest, const Cancel &cancel)
{
    return print(original, {clip}, {clip.beat, clip.beat + clip.length}, dest, cancel);
}
Result print(const Session &original, std::vector<Clip> clips, Range<double> range, const File &dest,
             const Cancel &cancel, int wavBits)
{
    if (dest == File{} || dest.exists() || dest.isSymbolicLink())
        return fail("Choose a new file for the isolated clip.");
    if (clips.empty() || range.isEmpty() || !std::isfinite(range.getStart()) || !std::isfinite(range.getEnd()) ||
        range.getStart() < 0. || range.getEnd() > ConductorMap(original).barStart(maxProjectBars))
        return fail("Choose audio inside a valid print range.");
    Session s=timing(original);
    auto tr = makeTrack("audio", "Clip print", 0);
    tr.gain = 1;
    tr.clips = std::move(clips);
    s.tracks = {std::move(tr)};
    s.master = 1;
    s.masterInserts.clear();
    s.masterPostFx.clear();
    s.masterParameterLanes.clear();
    s.songStart = range.getStart();
    s.songEnd = range.getEnd();
    s.exportTailSeconds = 0;
    s.bars = std::max(s.bars, ConductorMap(s).barsForEnd(s.songEnd));
    s.renderBits = wavBits;
    elasticAudio::Snapshot staged;
    if (auto r = elasticAudio::stage(s, cancel, &staged, s.renderRate); r.failed())
        return r;
    AudioFormatManager audio;
    audio.registerBasicFormats();
    AudioPluginFormatManager plugins;
    KnownPluginList classes;
    constexpr int nmax = 512;
    RenderGraph graph(s, audio, plugins, classes, s.renderRate, nmax, true, 0, false, &staged);
    if (graph.errors.isNotEmpty())
        return fail(graph.errors);
    auto bounds = graph.sampleRange(false);
    const auto frames = bounds.getLength();
    if (frames < 1 || frames > (0xffffffffLL - 8192) / 8)
        return fail("The clip exceeds the supported stereo WAV duration.");
    if (auto r = dest.getParentDirectory().createDirectory(); r.failed())
        return r;
    TemporaryFile tmp(dest);
    std::unique_ptr<OutputStream> stream = tmp.getFile().createOutputStream();
    auto writer = WavAudioFormat().createWriterFor(
        stream,
        AudioFormatWriterOptions().withSampleRate(s.renderRate).withNumChannels(2).withBitsPerSample(wavBits));
    if (!writer)
        return fail("Could not open the clip print.");
    AudioBuffer<float> block(2, nmax);
    for (auto f = bounds.getStart(); f < bounds.getEnd();)
    {
        if (cancelled(cancel))
            return fail("Level analysis canceled.");
        int n = int(std::min<int64>(nmax, bounds.getEnd() - f));
        AudioBuffer<float> slice(block.getArrayOfWritePointers(), 2, n);
        graph.render(slice, f, n, true, nullptr, f == bounds.getStart());
        if (!renderIntegrity::hasFiniteSamples(slice, 0, n))
            return fail("The clip print contains non-finite audio. Check the source audio.");
        if (!writer->writeFromAudioSampleBuffer(slice, 0, n))
            return fail("Could not write the clip print.");
        f += n;
    }
    if (!writer->flush())
        return fail("Could not finish the clip print.");
    writer.reset();
    return publishNewFile(tmp.getFile(), dest) ? Result::ok() : fail("Could not publish the clip print.");
}
Result printReversed(const Session &session, const Clip &clip, const File &dest, const Cancel &cancel)
{
    if (dest == File{} || dest.exists() || dest.isSymbolicLink())
        return fail("Choose a new file for the reversed audio.");
    TemporaryFile forward(dest);
    auto source = clip;
    source.gain.muted = false;
    if (auto prepared = print(session, source, forward.getFile(), cancel); prepared.failed()) return prepared;

    WavAudioFormat wav;
    auto input = forward.getFile().createInputStream();
    if (!input) return fail("Could not read the isolated clip print.");
    std::unique_ptr<AudioFormatReader> reader(wav.createReaderFor(input.release(), true));
    if (!reader || reader->numChannels != 2 || !reader->usesFloatingPointData || reader->lengthInSamples < 1)
        return fail("The isolated clip print is unavailable or incomplete.");
    TemporaryFile reversed(dest);
    std::unique_ptr<OutputStream> stream = reversed.getFile().createOutputStream();
    auto writer = wav.createWriterFor(stream, AudioFormatWriterOptions().withSampleRate(reader->sampleRate)
                                          .withNumChannels(2).withBitsPerSample(32));
    if (!writer) return fail("Could not open the reversed audio file.");
    AudioBuffer<float> block(2, 16384);
    for (int64 end = reader->lengthInSamples; end > 0;)
    {
        if (cancelled(cancel)) return fail("Reverse audio canceled.");
        const int length = int(std::min<int64>(end, block.getNumSamples()));
        end -= length;
        if (!reader->read(&block, 0, length, end, true, true)) return fail("Could not read the clip audio.");
        block.reverse(0, length);
        if (!writer->writeFromAudioSampleBuffer(block, 0, length)) return fail("Could not write the reversed audio.");
    }
    if (!writer->flush()) return fail("Could not finish reversing the clip.");
    writer.reset();
    return publishNewFile(reversed.getFile(), dest) ? Result::ok() : fail("Could not publish the reversed audio.");
}
Result plan(const Session &s, int t, int ci, const Options &o, const File &destination, ResultData &output,
            const Cancel &cancel)
{
    if (!isPositiveAndBelow(t, int(s.tracks.size())) || s.tracks[size_t(t)].type != "audio" ||
        s.tracks[size_t(t)].freeze || !isPositiveAndBelow(ci, int(s.tracks[size_t(t)].clips.size())))
        return fail("Select an editable audio clip.");
    if (!std::isfinite(o.target) || o.target < (o.method==Method::ride?-48.:-70.) || o.target > (o.method==Method::ride?-6.:0.) || !std::isfinite(o.ceiling) ||
        o.ceiling < -24 || o.ceiling > 0)
        return fail("Choose a valid loudness target and a true-peak ceiling between -24 and 0 dBTP.");
    const auto &track = s.tracks[size_t(t)];
    const auto &original = track.clips[size_t(ci)];
    const auto sourceStamp = beatmap::sourceFingerprint(s, original);
    if (o.method == Method::ride)
    {
        const auto &r = o.ride;
        auto valid = [](double n, double lo, double hi) { return std::isfinite(n) && n >= lo && n <= hi; };
        if (!valid(r.depth, 0, 100) || !valid(r.boost, 0, 24) || !valid(r.cut, 0, 30) ||
            !valid(r.speedMs, 80, 5000) || !valid(r.gate, -80, -24) || !valid(r.holdMs, 0, 4000))
            return fail("The ride settings are outside their supported ranges.");
    }
    if (original.gain.muted || original.gain.bypassed)
        return fail("Unmute the clip and enable its gain edits before matching levels.");
    const auto comparisons = s.folder.getChildFile("Comparisons"),
               levelRoot = comparisons.getChildFile("Clip levels");
    if (destination == File{} || destination.exists() || destination.getParentDirectory() != levelRoot ||
        comparisons.isSymbolicLink() || levelRoot.isSymbolicLink())
        return fail("Choose a new comparison folder inside this project's Comparisons/Clip levels.");
    if (auto r = destination.getParentDirectory().createDirectory(); r.failed())
        return r;
    PendingDirectory pending{destination.getSiblingFile(".pending-levels-" + Uuid().toString())};
    if (auto r = pending.f.createDirectory(); r.failed())
        return r;
    pending.owned = true;
    const auto before = pending.f.getChildFile("Before.wav"), after = pending.f.getChildFile("After.wav");
    ResultData data;
    Clip updated = original;
    const ConductorMap map(s);
    if (auto r = print(s, original, before, cancel); r.failed())
        return r;
    if (auto r = analyseRender(before, data.before, cancel); r.failed())
        return r;
    if (!std::isfinite(peak(data.before)))
        return fail("The selected audio is silent.");
    double targetLevel = o.target, requestedPeak = o.ceiling;
    std::optional<RenderReport> reference;
    if (o.referenceClip.isNotEmpty() || o.referenceTrack.isNotEmpty())
    {
        const Clip *source = nullptr;
        for (const auto &tr : s.tracks)
            if (tr.type == "audio" && !tr.freeze && tr.id == o.referenceTrack)
                for (const auto &cl : tr.clips)
                    if (cl.id == o.referenceClip)
                        source = &cl;
        if (!source || source == &original)
            return fail("Choose another available audio clip as a reference.");
        auto refFile = pending.f.getChildFile("Reference.wav");
        if (auto r = print(s, *source, refFile, cancel); r.failed())
            return r;
        reference.emplace();
        if (auto r = analyseRender(refFile, *reference, cancel); r.failed())
            return r;
        if (o.method == Method::truePeak)
        {
            requestedPeak = peak(*reference);
            if (!std::isfinite(requestedPeak))
                return fail("The reference clip is silent.");
        }
        else
        {
            targetLevel = reference->loudness.integrated;
            if (!std::isfinite(targetLevel))
                return fail("The reference clip has no gated integrated loudness.");
        }
    }
    if (reference)
        data.referenceTarget = o.method == Method::truePeak ? requestedPeak : targetLevel;
    data.effectiveTarget = o.method == Method::truePeak ? std::min(requestedPeak, o.ceiling) : targetLevel;
    if (o.method == Method::loudness && !std::isfinite(data.before.loudness.integrated))
        return fail("This clip has insufficient gated program for integrated loudness. Use true peak.");
    const auto adjust = [&](double d)
    {
        const double goal = updated.gain.trimDb + d;
        const auto v = std::clamp(goal, double(clipGain::minDb), double(clipGain::maxDb));
        data.trimConstrained |= std::abs(v - goal) > .00001;
        return clipGain::setTrim(updated, float(v));
    };
    std::unique_ptr<TemporaryFile> dry;
    if (o.method == Method::ride)
    {
        const auto *performance = &before;
        File plain;
        if (!updated.gain.rideNodes.empty())
        {
            if (auto r = clipGain::replaceVisibleRide(updated, {}, map); r.failed())
                return r;
            dry = std::make_unique<TemporaryFile>(pending.f.getChildFile("Unridden.wav"));
            plain = dry->getFile();
            if (auto r = print(s, updated, plain, cancel); r.failed())
                return r;
            performance = &plain;
        }
        auto settings = o.ride;
        settings.target = targetLevel;
        if (auto r = trace(*performance, updated, map, settings, data.ridePoints, cancel); r.failed())
            return r;
        dry.reset();
    }
    else
    {
        const double requested = o.method == Method::truePeak ? requestedPeak - peak(data.before)
                                                              : targetLevel - data.before.loudness.integrated;
        const double allowance = o.ceiling - peak(data.before);
        data.peakConstrained = requested > allowance + .0001;
        if (auto r = adjust(std::min(requested, allowance)); r.failed())
            return r;
    }
    auto renderAfter = [&]
    {
        if (auto r = print(s, updated, after, cancel); r.failed())
            return r;
        return analyseRender(after, data.after, cancel);
    };
    if (auto r = renderAfter(); r.failed())
        return r;
    if (peak(data.after) > o.ceiling + .0005)
    {
        data.peakConstrained = true;
        if (auto r = adjust(o.ceiling - peak(data.after) - .002); r.failed())
            return r;
        if (!after.deleteFile())
            return fail("Could not revise the staged preview.");
        if (auto r = renderAfter(); r.failed())
            return r;
        if (peak(data.after) > o.ceiling + .001)
            return fail("The minimum clip trim cannot reach the requested peak ceiling.");
    }
    if (sourceStamp != beatmap::sourceFingerprint(s, original))
        return fail("The source changed during measurement. Preview it again.");
    data.proposed = updated.gain;
    DynamicObject::Ptr doc = new DynamicObject;
    doc->setProperty("format", "Undercut clip level proposal");
    doc->setProperty("version", 1);
    doc->setProperty("trackId", track.id);
    doc->setProperty("clipId", original.id);
    doc->setProperty("method", name(o.method));
    doc->setProperty("recipe", recipe(s, original));
    doc->setProperty("targetLUFS", targetLevel);
    doc->setProperty("effectiveTarget", data.effectiveTarget);
    if (reference)
    {
        doc->setProperty("referenceTrack", o.referenceTrack);
        doc->setProperty("referenceClip", o.referenceClip);
        doc->setProperty("reference", measurement(*reference));
        doc->setProperty("referenceSHA256", SHA256(pending.f.getChildFile("Reference.wav")).toHexString());
    }
    if (o.method == Method::ride)
    {
        DynamicObject::Ptr params = new DynamicObject;
        params->setProperty("boost", o.ride.boost);
        params->setProperty("cut", o.ride.cut);
        params->setProperty("amount", o.ride.depth);
        params->setProperty("responseMs", o.ride.speedMs);
        params->setProperty("gateLUFS", o.ride.gate);
        params->setProperty("holdMs", o.ride.holdMs);
        doc->setProperty("rider", var(params.get()));
    }
    doc->setProperty("ceilingDBTP", o.ceiling);
    doc->setProperty("peakConstrained", data.peakConstrained);
    doc->setProperty("trimConstrained", data.trimConstrained);
    doc->setProperty("ridePoints", data.ridePoints);
    doc->setProperty("originalGain", clipGain::encode(original.gain));
    doc->setProperty("before", measurement(data.before));
    doc->setProperty("after", measurement(data.after));
    doc->setProperty("proposedGain", clipGain::encode(updated.gain));
    auto pcm = digestAudio(before, cancel);
    if (pcm.isEmpty() || cancelled(cancel))
        return fail("Level analysis canceled or unreadable.");
    doc->setProperty("beforePCM", pcm);
    var hashes;
    if (auto r = sourceHashes(s, original, hashes, cancel); r.failed())
        return r;
    doc->setProperty("sources", hashes);
    for (const String file : {"Before.wav", "After.wav"})
        doc->setProperty(file.startsWith("Before") ? "beforeSHA256" : "afterSHA256",
                         SHA256(pending.f.getChildFile(file)).toHexString());
    if (!pending.f.getChildFile("Levels.json").replaceWithText(JSON::toString(var(doc.get()), false, 17)) ||
        cancelled(cancel))
        return fail("Could not finish level measurements.");
    if (!publishNewFile(pending.f, destination))
        return fail("Could not publish the retained level comparison.");
    pending.owned = false;
    data.folder = destination;
    data.before.file = destination.getChildFile("Before.wav");
    data.after.file = destination.getChildFile("After.wav");
    output = std::move(data);
    return Result::ok();
}
Result restore(const Session &s, int t, int ci, const File &file, ClipGain &result, const Cancel &cancel)
{
    if (!isPositiveAndBelow(t, int(s.tracks.size())) ||
        !isPositiveAndBelow(ci, int(s.tracks[size_t(t)].clips.size())))
        return fail("Choose an audio clip.");
    auto root = s.folder.getChildFile("Comparisons/Clip levels");
    auto dir = file.getParentDirectory();
    if (!file.existsAsFile() || file.isSymbolicLink() || file.getFileName() != "Levels.json" ||
        dir.getParentDirectory() != root || dir.isSymbolicLink() || root.isSymbolicLink() ||
        root.getParentDirectory().isSymbolicLink())
        return fail("Choose a retained level receipt from this project.");
    const auto &tr = s.tracks[size_t(t)];
    const auto &c = tr.clips[size_t(ci)];
    auto doc = JSON::parse(file);
    if (tr.type != "audio" || tr.freeze || doc["format"].toString() != "Undercut clip level proposal" ||
        int(doc["version"]) != 1 || doc["clipId"].toString() != c.id || doc["trackId"].toString() != tr.id)
        return fail("The saved proposal belongs to a different clip.");
    Clip before = c;
    if (doc.hasProperty("originalGain"))
    {
        Clip original = c;
        if (auto r = clipGain::decode(doc["originalGain"], original); r.failed())
            return r;
        before.gain.trimDb = original.gain.trimDb;
        before.gain.rideNodes = original.gain.rideNodes;
    }
    if (doc["recipe"].toString() != recipe(s, before))
        return fail("The source, manual envelope, fades or clock differs from this proposal.");
    if (doc.hasProperty("referenceSHA256"))
    {
        auto ref = dir.getChildFile("Reference.wav");
        if (ref.isSymbolicLink() || !ref.existsAsFile() ||
            SHA256(ref).toHexString() != doc["referenceSHA256"].toString())
            return fail("The retained reference audio has changed.");
    }
    for (auto key : {"beforeSHA256", "afterSHA256"})
    {
        auto f = dir.getChildFile(String(key) == "beforeSHA256" ? "Before.wav" : "After.wav");
        if (!f.existsAsFile() || f.isSymbolicLink() || SHA256(f).toHexString() != doc[key].toString())
            return fail("A saved preview has changed.");
    }
    if (doc.hasProperty("sources"))
    {
        var sources;
        if (auto r = sourceHashes(s, before, sources, cancel); r.failed())
            return r;
        if (JSON::toString(sources, true) != JSON::toString(doc["sources"], true))
            return fail("The clip media has changed since measurement.");
    }
    else
    {
        TemporaryFile tmp(".wav");
        if (auto r = print(s, before, tmp.getFile(), cancel); r.failed())
            return r;
        if (digestAudio(tmp.getFile(), cancel) != doc["beforePCM"].toString())
            return fail("The clip media has changed since measurement.");
    }
    Clip draft = c;
    if (auto r = clipGain::decode(doc["proposedGain"], draft); r.failed())
        return r;
    if (auto r = clipGain::validate(draft); r.failed())
        return r;
    TemporaryFile verify(".wav");
    if (auto r = print(s, draft, verify.getFile(), cancel); r.failed())
        return r;
    if (!sameSamples(verify.getFile(), dir.getChildFile("After.wav"), cancel))
        return fail("The saved edit no longer produces its measured preview.");
    result = std::move(draft.gain);
    return Result::ok();
}
} // namespace studio::clipLevels
