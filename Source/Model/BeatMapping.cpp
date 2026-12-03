#include "BeatMapping.h"
#include "Conductor.h"
#include "Elastic.h"
#include "Comp.h"
#include "ClipGain.h"
#include "ProjectMedia.h"
#include "../AI/Lyria.h"
#include "../Engine/Render.h"
#include <juce_cryptography/juce_cryptography.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <limits>
#include <set>

namespace studio::beatmap
{
namespace
{
using namespace juce;
constexpr double analysisRate = 24000.;
constexpr double timeEpsilon = 1.e-8;

std::uint64_t stamp(const Session &s, const Clip &c, bool *readContents=nullptr,
                    const std::function<bool()> &cancel = {})
{
    // Capture only facts used by the analysis. Unrelated mixer and track edits do not stale it.
    std::uint64_t h = 14695981039346656037ull;
    auto bytes = [&](const void *p, size_t n)
    {
        auto *v = static_cast<const unsigned char *>(p);
        for (size_t i = 0; i < n; ++i)
        {
            h ^= v[i];
            h *= 1099511628211ull;
        }
    };
    auto text = [&](const String &value)
    {
        const auto n = value.getNumBytesAsUTF8();
        bytes(&n, sizeof(n));
        bytes(value.toRawUTF8(), n);
    };
    auto number = [&](auto value) { bytes(&value, sizeof(value)); };
    text(c.id);
    text(c.file);
    number(c.beat);
    number(c.length);
    number(c.offset);
    number(c.compOrigin);
    number(c.crossfadeMs);
    // Preserve the fingerprints of unwarped reviews written by older releases.
    if(elastic::hasSettings(c))text(JSON::toString(elastic::encode(c),true,17));
    number(s.bpm);
    text(JSON::toString(conductorSettings(s), true, 17));
    for (const auto &n : c.notes)
    {
        number(n.beat);
        number(n.length);
        number(n.pitch);
        number(n.channel);
        number(n.velocity);
        number(n.releaseVelocity);
    }
    for (const auto &m : c.controls)
    {
        number(m.beat);
        number(m.type);
        number(m.channel);
        number(m.number);
        number(m.value);
    }
    std::set<String> files;
    if (c.file.isNotEmpty() && c.notes.empty())
        files.insert(c.file);
    for (const auto &t : c.takes)
    {
        text(t.id);
        text(t.file);
        number(t.start);
        number(t.offset);
        number(t.length);
        files.insert(t.file);
    }
    for (const auto &r : c.compRanges)
    {
        text(r.takeId);
        number(r.start);
        number(r.end);
    }
    for (const auto &f : files)
    {
        auto absolute = s.folder.getChildFile(f);
        number(absolute.getSize());
        if(readContents)
        {
            FileInputStream input(absolute);
            if(!input.openedOk()){*readContents=false;return 0;}
            std::array<char,32768> buffer;int count;
            while((count=input.read(buffer.data(),int(buffer.size())))>0)
            {
                if (cancel && cancel()) {*readContents=false;return 0;}
                bytes(buffer.data(),size_t(count));
            }
            if(input.getStatus().failed() || input.getPosition()!=absolute.getSize()){*readContents=false;return 0;}
        }
        else number(absolute.getLastModificationTime().toMilliseconds());
    }
    return h;
}
const Track *findSource(const Session &s, const Analysis &a, const Clip *&clip)
{
    if (s.folder != a.folder || s.manifestName != a.manifest)
        return nullptr;
    for (const auto &t : s.tracks)
        if (t.id == a.trackId)
            for (const auto &c : t.clips)
                if (c.id == a.clipId)
                {
                    clip = &c;
                    return &t;
                }
    return nullptr;
}
Result midiCandidates(const Clip &clip, const ConductorMap &map, Analysis &a,
                      const std::function<bool()> &cancel)
{
    size_t count = 0;
    for (const auto &n : clip.notes)
    {
        if ((count++ % 4096) == 0 && cancel && cancel())
            return Result::fail("Beat analysis canceled.");
        if (n.velocity > 0 && n.beat >= 0 && n.beat < clip.length && n.length > 0)
            a.candidates.push_back(
                {map.secondsBetween(clip.beat, clip.beat + n.beat), std::clamp(n.velocity, 0.f, 1.f)});
    }
    std::stable_sort(a.candidates.begin(), a.candidates.end(),
                     [](auto x, auto y) { return x.seconds < y.seconds; });
    std::vector<Candidate> attacks;
    for (const auto &note : a.candidates)
    {
        if (!attacks.empty() && note.seconds - attacks.back().seconds <= .024)
            attacks.back().strength = std::min(1.f, std::max(attacks.back().strength, note.strength) + .035f);
        else
            attacks.push_back(note);
    }
    a.candidates = std::move(attacks);
    return Result::ok();
}
struct Feature
{
    double time = 0;
    float level = 0, high = 0, flux = 0;
};
template <class Read>
Result detectAttacks(int64 first, int64 last, double rate, Read&& read, std::vector<Candidate>& output,
                     const std::function<bool()>& cancel, double preroll)
{
    std::vector<Candidate> candidates;
    const int hop = roundToInt(rate * .005), block = hop * 16;
    const auto readFrom = std::max<int64>(0, first - std::llround(preroll * rate));
    AudioBuffer<float> buffer(2, block);
    std::array<Feature, 4> history{};
    std::array<float, 32> noise{};
    std::array<float, 12> recentLevel{}, recentEdge{};
    std::array<float, 2> prior{};
    int filled = 0, index = 0;
    std::uint64_t windows = 0;
    auto record = [&](const Feature &f)
    {
        if (f.time < 0. || f.flux < 2.25f || f.level < .00016f)
            return;
        auto distribution = noise;
        auto median = distribution.begin() + 16;
        std::nth_element(distribution.begin(), median, distribution.end());
        if (f.flux < 2.25f + *median * 2.f)
            return;
        const float strength = f.level * float(1. - std::exp(-f.flux / 12.));
        if (!candidates.empty() && f.time - candidates.back().seconds < .035)
        {
            if (strength > candidates.back().strength)
                candidates.back() = {f.time, strength};
        }
        else
            candidates.push_back({f.time, strength});
    };
    for (auto cursor = readFrom; cursor < last;)
    {
        if (cancel && cancel())
            return Result::fail("Beat analysis canceled.");
        const int n = (int)std::min<std::int64_t>(block, last - cursor);
        AudioBuffer<float> part(buffer.getArrayOfWritePointers(), 2, n);
        if (!read(part, cursor, n)) return Result::fail("Could not read the source attack window.");
        for (int j = 0; j < n; j += hop)
        {
            const int count = std::min(hop, n - j);
            float peak = 0;
            double energy = 0, edgeEnergy = 0;
            for (int ch = 0; ch < 2; ++ch)
            {
                auto *x = part.getReadPointer(ch, j);
                for (int i = 0; i < count; ++i)
                {
                    peak = std::max(peak, std::abs(x[i]));
                    energy += x[i] * x[i];
                    const float d = x[i] - prior[(size_t)ch];
                    edgeEnergy += d * d;
                    prior[(size_t)ch] = x[i];
                }
            }
            Feature f;
            f.level = (float)std::sqrt(energy / (2 * count));
            f.high = (float)std::sqrt(edgeEnergy / (2 * count));
            const auto &prev = history[(size_t)((index + 3) % 4)];
            const auto &earlier = history[(size_t)((index + 2) % 4)];
            auto rise = [](float now, float was)
            { return std::max(0.f, 20.f * std::log10((now + .0001f) / (was + .0001f))); };
            f.flux = rise(f.level, .72f * prev.level + .28f * earlier.level) +
                     .55f * rise(f.high, .72f * prev.high + .28f * earlier.high);
            // A bass note can oscillate several dB between adjacent 5 ms windows. A new
            // attack should exceed the recent band envelope in energy or in its bright edge.
            if (f.level <= 1.19f * *std::max_element(recentLevel.begin(), recentLevel.end()) &&
                f.high <= 1.35f * *std::max_element(recentEdge.begin(), recentEdge.end()))
                f.flux = 0;
            recentLevel[windows % recentLevel.size()] = f.level;
            recentEdge[windows % recentEdge.size()] = f.high;
            int onset = 0;
            const float threshold =
                std::max(.00016f, std::min(peak * .75f, std::max(peak * .065f, prev.level * 2.f)));
            while (onset + 1 < count && std::max(std::abs(part.getSample(0, j + onset)),
                                                 std::abs(part.getSample(1, j + onset))) < threshold)
                ++onset;
            f.time = (cursor - first + j + onset) / rate;
            if (filled && prev.flux >= earlier.flux && prev.flux > f.flux)
                record(prev);
            noise[(size_t)(windows++ % noise.size())] = f.flux;
            history[(size_t)index] = f;
            index = (index + 1) % 4;
            filled = std::min(4, filled + 1);
        }
        cursor += n;
    }
    const auto &final = history[(size_t)((index + 3) % 4)];
    if (filled && final.flux > history[(size_t)((index + 2) % 4)].flux)
        record(final);
    if (!candidates.empty())
    {
        std::vector<float> levels;
        for (auto pulse : candidates)
            levels.push_back(pulse.strength);
        auto reference = levels.begin() + (levels.size() - 1) * 4 / 5;
        std::nth_element(levels.begin(), reference, levels.end());
        for (auto &pulse : candidates)
            pulse.strength = std::clamp(std::sqrt(pulse.strength / std::max(*reference, 1.e-9f)), .025f, 1.f);
    }
    output = std::move(candidates);
    return Result::ok();
}

Result audioAttacks(const Session &raw, const ConductorMap &map, Range<double> beats,
                    std::vector<Candidate> &output, const std::function<bool()> &cancel, double preroll = 0.)
{
    AudioFormatManager files;
    files.registerBasicFormats();
    AudioPluginFormatManager plugins;
    KnownPluginList known;
    // Use the DAW's dry source path to preserve trims, comp takes and mixed sample rates.
    constexpr int block = int(analysisRate * .005) * 16;
    RenderGraph graph(raw, files, plugins, known, analysisRate, block, true);
    if (graph.errors.isNotEmpty()) return Result::fail(graph.errors);
    return detectAttacks(map.beatToFrame(beats.getStart(), analysisRate), map.beatToFrame(beats.getEnd(), analysisRate),
                         analysisRate, [&](auto& buffer, int64 start, int count) {
                             graph.render(buffer, start, count, true);
                             return true;
                         }, output, cancel, preroll);
}

Result audioCandidates(const Session &session, const Clip &clip, const ConductorMap &map, Analysis &a,
                       const std::function<bool()> &cancel)
{
    Session raw;
    raw.folder = session.folder;
    raw.bpm = session.bpm;
    raw.bars = session.bars;
    raw.tempos = session.tempos;
    raw.meters = session.meters;
    raw.initialNumerator = session.initialNumerator;
    raw.initialDenominator = session.initialDenominator;
    raw.master = 1;
    auto t = makeTrack("audio", "Reference", 0);
    t.gain = 1;
    t.clips = {clip};
    raw.tracks = {std::move(t)};
    return audioAttacks(raw, map, a.sourceBeats, a.candidates, cancel);
}

Result observeTriggerSource(const Session& session, const Clip& clip, String& identity)
{
    MemoryOutputStream evidence;
    evidence.writeInt64(int64(stamp(session, clip)));
    evidence.writeBool(clip.timeLocked);
    evidence.writeString(JSON::toString(clipGain::encode(clip.gain), true, 17));
    StringArray paths;
    if (clip.file.isNotEmpty()) paths.add(clip.file);
    for (const auto& take : clip.takes) paths.addIfNotAlreadyThere(take.file);
    if (paths.isEmpty()) return Result::fail("The reviewed clip has no original audio.");
    for (const auto& path : paths)
    {
        File file;
        if (auto result = projectMedia::resolvePath(session.folder, path, file); result.failed()) return result;
        if (!file.existsAsFile()) return Result::fail("A reviewed audio source is missing.");
        evidence.writeString(path);
        evidence.writeInt64(file.getSize());
        evidence.writeInt64(file.getLastModificationTime().toMilliseconds());
        evidence.writeInt64(int64(file.getFileIdentifier()));
    }
    identity = SHA256(evidence.getData(), evidence.getDataSize()).toHexString();
    return Result::ok();
}

Result validateTriggerReference(const Session& session, const Analysis& review, const Clip*& source)
{
    if (!review.audioReference || review.triggerSourceStamp.isEmpty())
        return Result::fail("Open a MIDI trigger review for an audio clip.");
    if (auto match = validateReference(session, review, source); match.failed()) return match;
    const Range<double> span{source->beat, source->beat + source->length};
    const auto seconds = ConductorMap(session).secondsBetween(span.getStart(), span.getEnd());
    String identity;
    if (auto observed = observeTriggerSource(session, *source, identity); observed.failed()) return observed;
    if (identity != review.triggerSourceStamp || review.sourceBeats != span ||
        !std::isfinite(review.duration) || review.duration <= 0. || std::abs(review.duration - seconds) > timeEpsilon)
        return Result::fail("The source audio, clip or timing changed. Open the trigger review again.");
    return Result::ok();
}

Result triggerCandidates(const Session& session, const Clip& clip, const ConductorMap& clock, Analysis& review,
                          const std::function<bool()>& cancel)
{
    if (clip.file.isEmpty() || !clip.takes.empty() || elastic::hasSettings(clip) || clipGain::hasSettings(clip.gain))
        return audioCandidates(session, clip, clock, review, cancel);
    File file;
    if (auto result = projectMedia::resolvePath(session.folder, clip.file, file); result.failed()) return result;
    AudioFormatManager formats;
    formats.registerBasicFormats();
    std::unique_ptr<AudioFormatReader> reader(formats.createReaderFor(file));
    if (!reader || reader->numChannels < 1 || reader->numChannels > 2 ||
        !(reader->sampleRate >= 4000. && reader->sampleRate <= 768000.))
        return audioCandidates(session, clip, clock, review, cancel);
    // Native preroll prevents a trimmed, already-sounding take from creating a fictitious onset at In.
    const auto first = int64(std::floor(clip.offset * reader->sampleRate));
    const auto last = std::min(reader->lengthInSamples,
        int64(std::ceil((clip.offset + review.duration) * reader->sampleRate)));
    if (last <= first) return Result::ok();
    if (auto result = analyseSourceAttacks(*reader, {first, last}, review.candidates, cancel); result.failed()) return result;
    const auto delta = double(first) / reader->sampleRate - clip.offset;
    for (auto& hit : review.candidates) hit.seconds += delta;
    auto& hits = review.candidates;
    hits.erase(std::remove_if(hits.begin(), hits.end(), [&](const auto& hit) {
        return hit.seconds < 0. || hit.seconds >= review.duration;
    }), hits.end());
    return Result::ok();
}

int estimateIntervals(const Analysis &a)
{
    // Report a suggestion only when strong independent attacks describe nearly the full
    // span and agree on one pulse period. Half/double-time interpretation stays explicit.
    std::vector<double> strong, gaps;
    for (const auto &pulse : a.candidates)
        if (pulse.strength >= .5f)
            strong.push_back(pulse.seconds);
    if (strong.size() < 5 || strong.size() > 40000)
        return 0;
    for (size_t i = 1; i < strong.size(); ++i)
        gaps.push_back(strong[i] - strong[i - 1]);
    auto middle = gaps.begin() + std::ptrdiff_t(gaps.size() / 2);
    std::nth_element(gaps.begin(), middle, gaps.end());
    if (*middle <= 0)
        return 0;
    const double approximate = a.duration / *middle;
    if (approximate < 3.5 || approximate > 32768.5)
        return 0;
    const int middleCount = (int)std::llround(approximate);
    int plausible = 0;
    // Small rubato and one omitted attack can place the median on the other side of
    // an integer count. Test the neighbouring counts against observed phase and coverage.
    for (int count = std::max(4, middleCount - 2); count <= std::min(32768, middleCount + 2); ++count)
    {
        if (strong.size() < .78 * count || strong.size() > 1.12 * count)
            continue;
        const double period = a.duration / count;
        if (strong.front() > .15 * period || std::abs(a.duration - strong.back() - period) > .35 * period)
            continue;
        std::set<int> slots;
        for (double seconds : strong)
        {
            const int slot = (int)std::llround(seconds / period);
            if (slot >= 0 && slot < count && std::abs(seconds - slot * period) <= .24 * period)
                slots.insert(slot);
        }
        if (slots.size() < .83 * count || slots.size() < .86 * strong.size())
            continue;
        if (plausible)
            return 0;
        plausible = count;
    }
    return plausible;
}

Result align(Analysis &a, const ConductorMap &map, const std::function<bool()> &cancel)
{
    struct Option
    {
        double time = 0, cost = 0, path = 0;
        int candidate = -1, prior = -1;
    };
    std::vector<std::vector<Option>> layers;
    layers.reserve(a.markers.size());
    auto expected = [&](size_t i)
    {
        return a.intervals ? a.duration * i / a.intervals
                           : map.secondsBetween(a.beats.getStart(), a.markers[i].beat);
    };
    for (size_t i = 0; i < a.markers.size(); ++i)
    {
        if ((i % 128) == 0 && cancel && cancel())
            return Result::fail("Beat analysis canceled.");
        const double target = expected(i);
        const bool edge = i == 0 || i + 1 == a.markers.size();
        auto &options = layers.emplace_back();
        options.push_back({target, edge ? 0. : 1.25, 0, -1, -1});
        const double local = i > 0 ? target - expected(i - 1) : expected(1);
        if (!edge)
        {
            const auto left =
                std::lower_bound(a.candidates.begin(), a.candidates.end(), target - local * 1.65,
                                 [](const auto &pulse, double t) { return pulse.seconds < t; });
            for (auto it = left; it != a.candidates.end() && it->seconds <= target + local * 1.65; ++it)
            {
                const auto dt = (it->seconds - target) / local;
                options.push_back({it->seconds, .37 * dt * dt + .66 * (1. - it->strength), 0,
                                   int(it - a.candidates.begin()), -1});
            }
            if (options.size() > 17)
            {
                std::partial_sort(options.begin() + 1, options.begin() + 17, options.end(),
                                  [](auto x, auto y) { return x.cost < y.cost; });
                options.resize(17);
            }
        }
        if (i == 0)
            continue;
        const auto &before = layers[i - 1];
        for (auto &op : options)
        {
            op.path = std::numeric_limits<double>::infinity();
            for (size_t k = 0; k < before.size(); ++k)
            {
                const double interval = op.time - before[k].time;
                if (interval <= timeEpsilon || !std::isfinite(before[k].path))
                    continue;
                const double ratio = interval / local;
                const double cost = before[k].path + op.cost + 1.15 * std::abs(std::log2(ratio));
                if (cost < op.path)
                {
                    op.path = cost;
                    op.prior = (int)k;
                }
            }
        }
    }
    std::set<int> used;
    int chosen = 0;
    for (size_t i = layers.size(); i-- > 0;)
    {
        auto &mark = a.markers[i];
        auto op = layers[i][(size_t)chosen];
        chosen = std::max(0, op.prior);
        if (mark.origin == Origin::boundary)
            continue;
        if (op.candidate < 0)
        {
            ++a.missing;
            continue;
        }
        mark.candidate = op.candidate;
        mark.seconds = op.time;
        const double period = expected(i) - expected(i - 1);
        double ambiguity = 1.;
        for (const auto &other : layers[i])
            if (other.candidate >= 0 && other.candidate != op.candidate &&
                std::abs(other.time - op.time) < .5 * period)
                ambiguity =
                    std::min(ambiguity, .55 + .45 * std::min(1., std::abs(other.cost - op.cost) / .3));
        mark.confidence = float(a.candidates[(size_t)op.candidate].strength * ambiguity *
                                std::exp(-.4 * std::abs(op.time - expected(i)) / period));
        mark.origin = Origin::detected;
        mark.enabled = true;
        used.insert(op.candidate);
    }
    // Missing grid positions remain visible at the interpolated time, but are not silently
    // treated as measured transients. The user may promote one by entering a tap.
    size_t left = 0;
    for (size_t right = 1; right < a.markers.size(); ++right)
        if (a.markers[right].enabled)
        {
            const auto lo = a.markers[left], hi = a.markers[right];
            for (size_t j = left + 1; j < right; ++j)
                a.markers[j].seconds = lo.seconds + (hi.seconds - lo.seconds) *
                                                        (a.markers[j].beat - lo.beat) / (hi.beat - lo.beat);
            left = right;
        }
    for (size_t i = 0; i < a.candidates.size(); ++i)
        if (!used.count((int)i) && a.candidates[i].seconds > .025 &&
            a.candidates[i].seconds < a.duration - .025)
            ++a.extra;
    return Result::ok();
}
Result grid(Analysis &a, const ConductorMap &map, int intervals, const std::function<bool()> &cancel)
{
    if (intervals != 0 && (intervals < 2 || intervals > 32768))
        return Result::fail("Enter 2 to 32,768 pulse intervals.");
    if (!std::isfinite(a.step) || a.step <= 0 || !(a.duration > 0) ||
        (!intervals && a.sourceBeats.getLength() / a.step > 32768.))
        return Result::fail("Use a positive interval and at most 32,768 pulses.");
    const auto begin = a.sourceBeats.getStart();
    const double end = intervals ? begin + a.step * intervals : a.sourceBeats.getEnd();
    if (intervals)
    {
        const double average = 60. * (end - begin) / a.duration;
        if (average < minimumTempo - 1.e-9 || average > maximumTempo + 1.e-9)
            return Result::fail(
                "This pulse count would place the average tempo outside the supported range.");
    }
    if (!std::isfinite(end) || end > map.barStart(maxProjectBars))
        return Result::fail("The proposed span exceeds the project length limit.");
    a.intervals = intervals;
    a.beats = {begin, end};
    a.markers.clear();
    a.extra = a.missing = 0;
    a.markers.push_back({begin, 0., 1, Origin::boundary, true, -1});
    if(a.projectGrid && !intervals)
    {
        for(int bar=map.barAt(begin);map.barStart(bar)<end-1.e-9;++bar)
        {
            const double first=map.barStart(bar),last=std::min(end,map.barStart(bar+1));
            if(last<=first)break;
            for(int i=std::max(0,int(std::ceil((begin-first)/a.step)));first+i*a.step<last-1.e-9;++i)
            {
                const double beat=first+i*a.step;
                if(beat<=begin+1.e-9)continue;
                if(a.markers.size()>=32768)return Result::fail("Choose a larger pulse interval for this part.");
                a.markers.push_back({beat,map.secondsBetween(begin,beat),0,Origin::inferred,false,-1});
            }
        }
    }
    else
    for (int i = 1; intervals ? i < intervals : i * a.step < a.sourceBeats.getLength() - 1.e-9; ++i)
    {
        const auto beat = begin + i * a.step;
        const auto at = intervals ? a.duration * i / intervals : map.secondsBetween(begin, beat);
        a.markers.push_back({beat, at, 0, Origin::inferred, false, -1});
    }
    a.markers.push_back({end, a.duration, 1, Origin::boundary, true, -1});
    if (a.markers.size() < 3)
        return Result::fail("Choose a shorter pulse interval or specify the number of intervals.");
    return align(a, map, cancel);
}
} // namespace

Result portableFingerprint(const Session& s,int track,int clip,String& result, const std::function<bool()> &cancel)
{
    if(!isPositiveAndBelow(track,int(s.tracks.size())) || !isPositiveAndBelow(clip,int(s.tracks[size_t(track)].clips.size())))
        return Result::fail("Select a valid reference clip.");
    bool ok=true;const auto h=stamp(s,s.tracks[size_t(track)].clips[size_t(clip)],&ok,cancel);
    if(!ok)return Result::fail("Cannot read all sources for the portable beat review.");
    result=String::toHexString(int64(h));return Result::ok();
}
Result analyseAudioAttacks(const Session &dry, Range<double> beats, std::vector<Candidate> &output,
                           const std::function<bool()> &cancel)
{
    if (cancel && cancel()) return Result::fail("Beat analysis canceled.");
    if (auto result = validateConductor(dry); result.failed()) return result;
    const ConductorMap map(dry);
    if (beats.isEmpty() || !std::isfinite(beats.getStart()) || !std::isfinite(beats.getEnd()) ||
        beats.getStart() < 0. || beats.getEnd() > map.barStart(dry.bars))
        return Result::fail("Choose a valid audio analysis range.");
    // Let the detector hear existing sustain before a loop edge so it does not report the crop as a hit.
    return audioAttacks(dry, map, beats, output, cancel, .18);
}
Result analyseSourceAttacks(AudioFormatReader& reader, Range<int64> frames, std::vector<Candidate>& output,
                            const std::function<bool()>& cancel)
{
    if (!(reader.sampleRate >= 4000. && reader.sampleRate <= 768000.) || reader.numChannels < 1 ||
        reader.numChannels > 2 || frames.getStart() < 0 || frames.getEnd() > reader.lengthInSamples || frames.isEmpty())
        return Result::fail("Choose a valid mono or stereo attack window.");
    return detectAttacks(frames.getStart(), frames.getEnd(), reader.sampleRate,
                         [&](AudioBuffer<float>& part, int64 start, int count) {
                             if (!reader.read(&part, 0, count, start, true, reader.numChannels > 1)) return false;
                             if (reader.usesFloatingPointData)
                                 for (unsigned channel = 0; channel < reader.numChannels; ++channel)
                                 {
                                     auto* samples = part.getWritePointer(int(channel));
                                     for (int i = 0; i < count; ++i)
                                         samples[i] = std::isfinite(samples[i]) ? std::clamp(samples[i], -64.f, 64.f) : 0.f;
                                 }
                             if (reader.numChannels == 1) part.copyFrom(1, 0, part, 0, 0, count);
                             return true;
                         }, output, cancel, .18);
}

Result analyseTriggers(const Session& session, int track, int item, Analysis& output,
                       const std::function<bool()>& cancel)
{
    if (cancel && cancel()) return Result::fail("Trigger review canceled.");
    if (!isPositiveAndBelow(track, int(session.tracks.size())))
        return Result::fail("Select an audio clip to review its attacks.");
    const auto& channel = session.tracks[size_t(track)];
    if (channel.type != "audio" || !isPositiveAndBelow(item, int(channel.clips.size())))
        return Result::fail("Select an audio clip to review its attacks.");
    if (auto result = validateConductor(session); result.failed()) return result;
    const auto& clip = channel.clips[size_t(item)];
    if (auto result = comp::validate(clip); result.failed()) return result;
    const ConductorMap clock(session);
    const auto end = clip.beat + clip.length;
    if (!std::isfinite(clip.beat) || !std::isfinite(end) || clip.beat < 0. || end <= clip.beat ||
        end > clock.barStart(maxProjectBars) || !std::isfinite(clip.offset) || clip.offset < 0. || clip.offset > 1.e7)
        return Result::fail("Select an audio clip with a valid source and project range.");
    Analysis review;
    review.audioReference = true;
    review.name = clip.name;
    review.folder = session.folder;
    review.manifest = session.manifestName;
    review.trackId = channel.id;
    review.clipId = clip.id;
    review.beats = review.sourceBeats = {clip.beat, end};
    review.duration = clock.secondsBetween(clip.beat, end);
    review.sourceStamp = stamp(session, clip);
    if (auto result = observeTriggerSource(session, clip, review.triggerSourceStamp); result.failed()) return result;
    if (auto result = triggerCandidates(session, clip, clock, review, cancel); result.failed()) return result;
    if (review.candidates.size() > 32768)
        return Result::fail("Choose a smaller source range with at most 32,768 attacks.");
    for (size_t i = 0; i < review.candidates.size(); ++i)
    {
        const auto& attack = review.candidates[i];
        if (attack.seconds >= 0. && attack.seconds < review.duration)
            review.markers.push_back({clock.beatAfterSeconds(clip.beat, attack.seconds), attack.seconds,
                                      attack.strength, Origin::detected, true, int(i)});
    }
    const Clip* unchanged = nullptr;
    if (auto result = validateTriggerReference(session, review, unchanged); result.failed()) return result;
    if (cancel && cancel()) return Result::fail("Trigger review canceled.");
    output = std::move(review);
    return Result::ok();
}

Result addTriggerMarker(const Session& session, Analysis& review, double seconds, int& inserted)
{
    const Clip* source = nullptr;
    if (auto result = validateTriggerReference(session, review, source); result.failed()) return result;
    if (!std::isfinite(seconds) || seconds < 0. || seconds >= review.duration)
        return Result::fail("Choose a trigger time inside the reviewed audio.");
    if (review.markers.size() >= 32768) return Result::fail("This review has reached its trigger limit.");
    auto at = std::lower_bound(review.markers.begin(), review.markers.end(), seconds,
                               [](const auto& marker, double when) { return marker.seconds < when; });
    if ((at != review.markers.end() && at->seconds - seconds <= timeEpsilon) ||
        (at != review.markers.begin() && seconds - std::prev(at)->seconds <= timeEpsilon))
        return Result::fail("A trigger already exists at this time.");
    const auto beat = ConductorMap(session).beatAfterSeconds(source->beat, seconds);
    const auto index = int(at - review.markers.begin());
    review.markers.insert(at, {beat, seconds, 1.f, Origin::manual, true, -1});
    inserted = index;
    return Result::ok();
}

Result setTriggerMarker(const Session& session, Analysis& review, int index, double seconds)
{
    const Clip* source = nullptr;
    if (auto result = validateTriggerReference(session, review, source); result.failed()) return result;
    if (!isPositiveAndBelow(index, int(review.markers.size())) || !std::isfinite(seconds) ||
        seconds < 0. || seconds >= review.duration)
        return Result::fail("Choose a trigger time inside the reviewed audio.");
    if ((index > 0 && seconds <= review.markers[size_t(index - 1)].seconds + timeEpsilon) ||
        (index + 1 < int(review.markers.size()) && seconds >= review.markers[size_t(index + 1)].seconds - timeEpsilon))
        return Result::fail("A trigger must stay between its neighboring attacks.");
    auto& marker = review.markers[size_t(index)];
    if (marker.seconds == seconds) return Result::ok();
    marker.seconds = seconds;
    marker.beat = ConductorMap(session).beatAfterSeconds(source->beat, seconds);
    marker.origin = Origin::manual;
    return Result::ok();
}

namespace
{
Result insertTriggerNotes(Session& current, const Session& reference, const Analysis& review,
                          const TriggerOptions& options, TriggerPlacement& output,
                          const std::function<bool()>& cancel)
{
    if (cancel && cancel()) return Result::fail("Trigger creation canceled.");
    const Clip* source = nullptr;
    if (auto result = validateTriggerReference(reference, review, source); result.failed()) return result;
    if (!isPositiveAndBelow(options.midiNote, 128) || !std::isfinite(options.gateMilliseconds) ||
        options.gateMilliseconds <= 0.)
        return Result::fail("Choose a valid MIDI note and a positive gate duration.");
    auto destination = std::find_if(current.tracks.begin(), current.tracks.end(), [&](const auto& track) {
        return track.id == options.trackId && track.type == "midi" && !track.freeze;
    });
    if (destination == current.tracks.end()) return Result::fail("Choose an available MIDI instrument track.");
    const auto span = review.sourceBeats;
    if (std::any_of(destination->clips.begin(), destination->clips.end(), [&](const auto& clip) {
            return span.intersects({clip.beat, clip.beat + clip.length});
        }))
        return Result::fail("The MIDI trigger phrase overlaps a clip on " + destination->name + ".");
    std::vector<Candidate> chosen;
    for (const auto& marker : review.markers)
    {
        if (!marker.enabled) continue;
        if (cancel && cancel()) return Result::fail("Trigger creation canceled.");
        if (!std::isfinite(marker.seconds) || marker.seconds < 0. || marker.seconds >= review.duration ||
            (marker.origin != Origin::detected && marker.origin != Origin::manual) ||
            (!chosen.empty() && marker.seconds <= chosen.back().seconds + timeEpsilon) || chosen.size() >= 32768)
            return Result::fail("A reviewed trigger is out of order or outside the original audio.");
        float strength = 100.f / 127.f;
        if (isPositiveAndBelow(marker.candidate, int(review.candidates.size())))
        {
            const auto& measured = review.candidates[size_t(marker.candidate)];
            if (!std::isfinite(measured.strength) || (marker.origin == Origin::detected && measured.seconds != marker.seconds))
                return Result::fail("A detected trigger no longer matches its reviewed attack.");
            strength = measured.strength;
        }
        else if (marker.origin == Origin::detected || marker.candidate != -1)
            return Result::fail("A trigger's original attack is unavailable.");
        chosen.push_back({marker.seconds, strength});
    }
    if (chosen.empty()) return Result::fail("Enable or add at least one trigger before inserting MIDI.");
    Clip clip;
    clip.name = options.name.trim().substring(0, 96);
    if (clip.name.isEmpty()) clip.name = "Audio triggers";
    clip.beat = span.getStart();
    clip.length = span.getLength();
    const ConductorMap clock(current);
    clip.notes.reserve(chosen.size());
    double previousEnd = 0.;
    for (size_t i = 0; i < chosen.size(); ++i)
    {
        const auto& attack = chosen[i];
        const auto next = i + 1 < chosen.size() ? chosen[i + 1].seconds : review.duration;
        const auto end = std::min(next, attack.seconds + options.gateMilliseconds / 1000.);
        const auto startBeat = clock.beatAfterSeconds(clip.beat, attack.seconds) - clip.beat;
        const auto endBeat = std::min(clip.length, clock.beatAfterSeconds(clip.beat, end) - clip.beat);
        if (startBeat < previousEnd || endBeat <= startBeat)
            return Result::fail("The reviewed timing needs more space for each MIDI trigger.");
        const auto velocity = float(jlimit(1, 127, roundToInt(127.f * std::clamp(attack.strength, 0.f, 1.f)))) / 127.f;
        const auto absoluteStart = clip.beat + startBeat, absoluteEnd = clip.beat + endBeat;
        auto length = std::min(endBeat - startBeat, absoluteEnd - absoluteStart);
        // MIDI playback sorts absolute events. Leave room for rounding on save/reopen before a repeated On.
        if (i + 1 < chosen.size() && end == next)
        {
            const auto roundTripMargin = 8. * std::numeric_limits<double>::epsilon() * std::max(1., absoluteEnd);
            length -= std::min(roundTripMargin, length * .5);
        }
        if (startBeat + length > endBeat || absoluteStart + length > absoluteEnd)
            length = std::nextafter(length, 0.);
        if (!(length > 0.) || absoluteStart + length <= absoluteStart)
            return Result::fail("The reviewed timing needs more space for each MIDI trigger.");
        clip.notes.push_back({options.midiNote, startBeat, length, velocity});
        previousEnd = startBeat + length;
    }
    if (cancel && cancel()) return Result::fail("Trigger creation canceled.");
    if (auto result = validateTriggerReference(reference, review, source); result.failed()) return result;
    const auto track = int(destination - current.tracks.begin());
    const auto item = int(destination->clips.size());
    destination->clips.push_back(std::move(clip));
    current.bars = std::max(current.bars, clock.barsForEnd(span.getEnd()));
    output = {track, item};
    return Result::ok();
}
} // namespace

Result insertReviewedTriggers(Session& session, const Analysis& review, const TriggerOptions& options,
                              TriggerPlacement& output, const std::function<bool()>& cancel)
{
    return insertTriggerNotes(session, session, review, options, output, cancel);
}

Result insertReviewedTakeTriggers(Session& current, const Session& reference, const Analysis& review,
                                  const TriggerOptions& options, TriggerPlacement& output,
                                  const std::function<bool()>& cancel)
{
    if (cancel && cancel()) return Result::fail("Trigger creation canceled.");
    if (current.folder != reference.folder || current.manifestName != reference.manifestName || current.bpm != reference.bpm ||
        JSON::toString(conductorSettings(current), true, 17) != JSON::toString(conductorSettings(reference), true, 17))
        return Result::fail("The project or conductor changed. Open the original take review again.");
    if (reference.tracks.size() != 1 || reference.tracks.front().clips.size() != 1)
        return Result::fail("Open a saved take to review its triggers.");
    const auto& clip = reference.tracks.front().clips.front();
    lyria::Take original;
    if (auto result = lyria::readPlacedTakeSource(current.folder, clip, original); result.failed()) return result;
    if (original.audio != current.folder.getChildFile(clip.file) || !clip.takes.empty() ||
        elastic::hasSettings(clip) || clipGain::hasSettings(clip.gain))
        return Result::fail("The trigger review must still use its original collected take.");
    return insertTriggerNotes(current, reference, review, options, output, cancel);
}

Result analyse(const Session &s, int track, int clip, double step, Analysis &result,
               const std::function<bool()> &cancel)
{
    return analyse(s, track, clip, step, 0, result, cancel);
}
Result analyse(const Session &s, int track, int clip, double step, int intervals, Analysis &result,
               const std::function<bool()> &cancel,bool projectGrid)
{
    if (!isPositiveAndBelow(track, (int)s.tracks.size()) ||
        !isPositiveAndBelow(clip, (int)s.tracks[(size_t)track].clips.size()))
        return Result::fail("Select an audio or MIDI clip.");
    if (cancel && cancel())
        return Result::fail("Beat analysis canceled.");
    if (auto r = validateConductor(s); r.failed())
        return r;
    const auto &t = s.tracks[(size_t)track];
    const auto &c = t.clips[(size_t)clip];
    if ((t.type != "midi" && t.type != "audio") || !(c.length > 0) || !std::isfinite(c.length) ||
        !std::isfinite(c.beat) || c.beat < 0 || !std::isfinite(step) || step <= 0 ||
        (intervals != 0 && (intervals < 2 || intervals > 32768)) || (!intervals && c.length / step > 32768.))
        return Result::fail(
            "Choose a positive pulse interval and a clip with at most 32,768 pulse intervals.");
    if (t.type == "audio")
        if (auto r = comp::validate(c); r.failed())
            return r;
    ConductorMap map(s);
    if (c.beat + c.length > map.barStart(maxProjectBars))
        return Result::fail("The reference extends beyond the project length limit.");
    Analysis a;
    a.audioReference = t.type == "audio";a.projectGrid=projectGrid;
    a.name = c.name;
    a.folder = s.folder;
    a.manifest = s.manifestName;
    a.trackId = t.id;
    a.clipId = c.id;
    a.step = step;
    a.sourceBeats = {c.beat, c.beat + c.length};
    a.duration = map.secondsBetween(c.beat, c.beat + c.length);
    a.sourceStamp = stamp(s, c);
    auto scan = t.type == "midi" ? midiCandidates(c, map, a, cancel) : audioCandidates(s, c, map, a, cancel);
    if (scan.failed())
        return scan;
    a.estimatedIntervals = estimateIntervals(a);
    if (auto r = grid(a, map, intervals, cancel); r.failed())
        return r;
    result = std::move(a);
    return Result::ok();
}
Result setBeatCount(const Session &s, Analysis &a, int intervals, const std::function<bool()> &cancel)
{
    const Clip *source = nullptr;
    const auto *track = findSource(s, a, source);
    if (!source || !track || (track->type == "audio") != a.audioReference ||
        stamp(s, *source) != a.sourceStamp)
        return Result::fail("The reference clip or conductor has changed. Analyze it again.");
    if (cancel && cancel())
        return Result::fail("Beat analysis canceled.");
    auto next = a;
    const ConductorMap map(s);
    if (auto r = grid(next, map, intervals, cancel); r.failed())
        return r;
    a = std::move(next);
    return Result::ok();
}
Result setMarker(Analysis &a, int index, double seconds)
{
    if (!isPositiveAndBelow(index, (int)a.markers.size()))
        return Result::fail("Select a pulse.");
    return setMarker(a, index, seconds, a.markers[(size_t)index].beat);
}
Result setMarker(Analysis &a, int index, double seconds, double beat)
{
    if (index <= 0 || index + 1 >= (int)a.markers.size() || !std::isfinite(seconds) || !std::isfinite(beat) ||
        seconds <= 0 || seconds >= a.duration || beat <= a.markers[(size_t)index - 1].beat ||
        beat >= a.markers[(size_t)index + 1].beat)
        return Result::fail("An interior tap must stay between adjacent beat positions and inside the clip.");
    for (int i = index - 1; i >= 0; --i)
        if (a.markers[(size_t)i].enabled)
        {
            if (seconds <= a.markers[(size_t)i].seconds + timeEpsilon)
                return Result::fail("This tap crosses the preceding pulse.");
            break;
        }
    for (size_t i = (size_t)index + 1; i < a.markers.size(); ++i)
        if (a.markers[i].enabled)
        {
            if (seconds >= a.markers[i].seconds - timeEpsilon)
                return Result::fail("This tap crosses the following pulse.");
            break;
        }
    auto &m = a.markers[(size_t)index];
    m.beat = beat;
    m.seconds = seconds;
    m.confidence = 1;
    m.origin = Origin::manual;
    m.enabled = true;
    m.candidate = -1;
    return Result::ok();
}

std::uint64_t sourceFingerprint(const Session& s,const Clip& c){return stamp(s,c);}
Result validateReference(const Session& s,const Analysis& a,const Clip*& c)
{
    const auto* source=findSource(s,a,c);
    if (!source || (source->type=="audio")!=a.audioReference || !c || stamp(s,*c)!=a.sourceStamp)
        return Result::fail("The reference clip or conductor has changed. Analyze it again.");
    return Result::ok();
}
Result preview(const Session &s, const Analysis &a, Fit &result)
{
    const Clip* c=nullptr;
    if(auto checked=validateReference(s,a,c);checked.failed())return checked;
    if (a.markers.size() < 3 || !a.markers.front().enabled || !a.markers.back().enabled ||
        a.markers.front().origin != Origin::boundary || a.markers.back().origin != Origin::boundary ||
        a.sourceBeats != Range<double>(c->beat, c->beat + c->length) || a.beats.getStart() != c->beat ||
        a.intervals < 0 || a.intervals == 1 || a.intervals > 32768 || !std::isfinite(a.step) || a.step <= 0 ||
        a.beats.getEnd() != (a.intervals ? c->beat + a.intervals * a.step : c->beat + c->length) ||
        a.markers.front().beat != c->beat || a.markers.back().beat != a.beats.getEnd() ||
        a.markers.front().seconds != 0 || a.markers.back().seconds != a.duration)
        return Result::fail("Keep the reference clip boundaries fixed.");
    const ConductorMap previous(s);
    const double begin = c->beat, end = a.beats.getEnd();
    if (!std::isfinite(a.duration) || end > previous.barStart(maxProjectBars) ||
        std::abs(previous.secondsBetween(begin, a.sourceBeats.getEnd()) - a.duration) > 1.e-8)
        return Result::fail("The reference duration has changed.");
    std::vector<Marker> anchors;
    for (const auto &m : a.markers)
        if (m.enabled)
        {
            if (!std::isfinite(m.beat) || !std::isfinite(m.seconds) ||
                (!anchors.empty() &&
                 (m.beat <= anchors.back().beat || m.seconds <= anchors.back().seconds + timeEpsilon)))
                return Result::fail("The enabled beat markers and tap times must be strictly increasing.");
            anchors.push_back(m);
        }
    if (!a.intervals && anchors.size() < 3)
        return Result::fail("Enable a detected pulse or enter a tap before fitting the clock.");
    Fit fit;
    fit.bpm = s.bpm;
    for (auto t : s.tempos)
        if (t.beat < begin)
            fit.tempos.push_back(t);
    for (size_t i = 1; i < anchors.size(); ++i)
    {
        const auto &l = anchors[i - 1];
        const auto &r = anchors[i];
        double beat = l.beat, dt = r.seconds - l.seconds;
        // A single point supplies both ends of adjacent tempo segments. Preserve a ramp
        // arriving at the in-point with a short flat guard, then solve the remaining
        // interval exactly. No incoming ramp is extended or rewritten.
        if (i == 1 && begin > 0 && previous.isRampingAt(std::nextafter(begin, 0.)))
        {
            const double before = previous.tempoBefore(begin);
            const double guard = std::min({1. / 960., (r.beat - l.beat) * .05, dt * before / 60. * .05});
            fit.tempos.push_back({begin, before, false});
            beat += guard;
            dt -= guard * 60. / before;
        }
        const double raw = 60. * (r.beat - beat) / dt;
        const double tempo = std::clamp(raw, minimumTempo, maximumTempo);
        if (!std::isfinite(raw) || std::abs(raw - tempo) > 1.e-9)
            return Result::fail("The selected pulses would exceed the supported tempo range.");
        if (beat == 0)
            fit.bpm = tempo;
        fit.tempos.push_back({beat, tempo, false});
    }
    fit.tempos.push_back({end, previous.tempoAt(end), previous.isRampingAt(end)});
    for (const auto &t : s.tempos)
        if (t.beat > end)
            fit.tempos.push_back(t);
    Session timing;
    timing.bpm = fit.bpm;
    timing.tempos = fit.tempos;
    timing.initialNumerator = s.initialNumerator;
    timing.initialDenominator = s.initialDenominator;
    timing.meters = s.meters;
    if (auto r = validateConductor(timing); r.failed())
        return r;
    const ConductorMap next(timing);
    for (size_t i = 1; i + 1 < anchors.size(); ++i)
    {
        const auto &m = anchors[i];
        const double old = 1000. * (previous.secondsBetween(begin, m.beat) - m.seconds),
                     now = 1000. * (next.secondsBetween(begin, m.beat) - m.seconds);
        fit.originalRmsMs += old * old;
        fit.originalMaxMs = std::max(fit.originalMaxMs, std::abs(old));
        fit.rmsMs += now * now;
        fit.maxMs = std::max(fit.maxMs, std::abs(now));
        ++fit.used;
    }
    if (fit.used)
    {
        fit.originalRmsMs = std::sqrt(fit.originalRmsMs / fit.used);
        fit.rmsMs = std::sqrt(fit.rmsMs / fit.used);
    }
    fit.meanBpm = 60. * (end - begin) / a.duration;
    fit.downstreamShiftSeconds = next.beatToSeconds(end) - previous.beatToSeconds(end);
    if (a.intervals)
    {
        const double latest = next.beatToSeconds(next.barStart(maxProjectBars));
        for (const auto &track : s.tracks)
            if (track.type == "audio")
                for (const auto &clip : track.clips)
                    if (clip.timeLocked && previous.beatToSeconds(clip.beat + clip.length) > latest + 1.e-9)
                        return Result::fail("This count would move a locked clip beyond the project limit.");
    }
    result = std::move(fit);
    return Result::ok();
}
Result apply(Session &s, const Analysis &analysis)
{
    Fit fit;
    if (auto r = preview(s, analysis, fit); r.failed())
        return r;
    const ConductorMap old(s);
    s.bpm = fit.bpm;
    s.tempos = std::move(fit.tempos);
    const ConductorMap next(s);
    for (auto &t : s.tracks)
        if (t.id == analysis.trackId && t.type == "midi")
            for (auto &clip : t.clips)
                if (clip.id == analysis.clipId)
                {
                    auto remap = [&](double local)
                    { return next.secondsToBeat(old.beatToSeconds(clip.beat + local)) - clip.beat; };
                    for (auto &n : clip.notes)
                    {
                        const double start = remap(n.beat), end = remap(n.beat + n.length);
                        n.beat = std::max(0., start);
                        n.length = std::max(1.e-12, end - n.beat);
                    }
                    for (auto &v : clip.controls)
                        v.beat = std::max(0., remap(v.beat));
                }
    reprojectTimeLockedClips(s, old);
    if (analysis.intervals)
    {
        for (auto &track : s.tracks)
            if (track.id == analysis.trackId)
                for (auto &clip : track.clips)
                    if (clip.id == analysis.clipId)
                    {
                        clip.beat = analysis.beats.getStart();
                        clip.length = analysis.beats.getLength();
                    }
        s.bars = std::max(s.bars, next.barsForEnd(analysis.beats.getEnd()));
    }
    return Result::ok();
}
} // namespace studio::beatmap
