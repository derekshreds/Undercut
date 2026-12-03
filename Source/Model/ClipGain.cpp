#include "ClipGain.h"
#include "Comp.h"
#include "Elastic.h"
#include <juce_audio_formats/juce_audio_formats.h>
#include <cmath>
#include <map>

namespace studio::clipGain
{
using namespace juce;
namespace
{
constexpr double maxSeconds = 1.e7;
bool bounded(double x, double lo, double hi)
{
    return std::isfinite(x) && x >= lo && x <= hi;
}
bool validLaw(FadeLaw law)
{
    return law == FadeLaw::linear || law == FadeLaw::equalPower || law == FadeLaw::smooth;
}
bool validCurve(GainInterpolation c)
{
    return c == GainInterpolation::linearDb || c == GainInterpolation::hold || c == GainInterpolation::smooth;
}
bool active(const ClipFade &f) noexcept
{
    return f.end > f.start;
}
bool validFade(const ClipFade &f)
{
    // A replacement can inherit the visible tail of a source fade whose start preceded the crop.
    const auto lo = f.timeline ? -maxProjectQuarterNotes : -maxSeconds,
               hi = f.timeline ? maxProjectQuarterNotes : maxSeconds;
    if (!bounded(f.start, lo, hi) || !bounded(f.end, lo, hi) || !validLaw(f.law) || f.end < f.start)
        return false;
    if (!active(f))
        return f.start == 0. && f.end == 0. && !f.timeline && f.pairId.isEmpty();
    return f.pairId.isEmpty() ||
           (f.timeline && f.pairId.length() == 32 && f.pairId.containsOnly("0123456789abcdef"));
}
bool validNodes(const std::vector<ClipGainNode> &points)
{
    double last = -1.;
    for (const auto &p : points)
    {
        // Derived boundary controls mathematically retain the last portion of a ramp to true zero.
        const auto floor = p.boundary ? -6500. : double(minDb);
        if (!bounded(p.sourceSeconds, 0, maxSeconds) || p.sourceSeconds <= last ||
            !bounded(p.db, floor, maxDb) || !validCurve(p.curve) || !bounded(p.incomingDb, floor, maxDb) ||
            !bounded(p.shapeStart, 0, 1) || !bounded(p.shapeEnd, 0, 1) || !(p.shapeStart < p.shapeEnd))
            return false;
        last = p.sourceSeconds;
    }
    return true;
}
double spanCoordinate(double start, double value, double end)
{
    return std::clamp((value - start) / (end - start), 0., 1.);
}
size_t atOrInsert(std::vector<ClipGainNode> &points, double time)
{
    auto iter = std::lower_bound(points.begin(), points.end(), time,
                                 [](const auto &n, double t) { return n.sourceSeconds < t; });
    const auto idx = size_t(iter - points.begin());
    if (iter != points.end() && iter->sourceSeconds == time)
        return idx;
    ClipGainNode cut;
    cut.sourceSeconds = time;
    cut.boundary = true;
    if (points.empty())
    {
        points.push_back(cut);
        return 0;
    }
    if (iter == points.begin())
    {
        cut.db = iter->hasIncoming ? iter->incomingDb : iter->db;
        cut.muted = iter->hasIncoming ? iter->incomingMuted : iter->muted;
        cut.curve = GainInterpolation::hold;
        points.insert(iter, cut);
        return idx;
    }
    if (iter == points.end())
    {
        cut.db = points.back().db;
        cut.muted = points.back().muted;
        points.back().curve = GainInterpolation::hold;
        points.push_back(cut);
        return idx;
    }
    auto &a = points[idx - 1];
    const auto &b = *iter;
    const auto at = spanCoordinate(a.sourceSeconds, time, b.sourceSeconds);
    const auto magnitude = laneAt(points, time);
    cut.muted = magnitude == 0.;
    cut.db = cut.muted ? 0. : std::min(double(maxDb), 20. * std::log10(magnitude));
    cut.curve = a.curve;
    cut.shapeEnd = a.shapeEnd;
    cut.shapeStart = a.shapeStart + (a.shapeEnd - a.shapeStart) * at;
    a.shapeEnd = cut.shapeStart;
    cut.amplitude = a.amplitude || a.muted || (b.hasIncoming ? b.incomingMuted : b.muted);
    a.amplitude = cut.amplitude;
    points.insert(iter, cut);
    return idx;
}
Result invalid()
{
    return Result::fail("Invalid clip gain, curve, fade or material anchor.");
}
bool audio(const Clip &c)
{
    return c.file.isNotEmpty() && c.midiComp.takes.empty();
}
Result editable(const Clip &c)
{
    return audio(c) ? Result::ok() : Result::fail("Choose a sourced audio clip.");
}
std::vector<ClipGainNode> &lane(ClipGain &g, bool ride)
{
    return ride ? g.rideNodes : g.nodes;
}
const std::vector<ClipGainNode> &lane(const ClipGain &g, bool ride)
{
    return ride ? g.rideNodes : g.nodes;
}
std::vector<Range<double>> material(const File &folder, const Clip &c)
{
    AudioFormatManager formats;
    formats.registerBasicFormats();
    std::map<String, double> lengths;
    auto seconds = [&](const String &path)
    {
        auto known = lengths.find(path);
        if (known != lengths.end())
            return known->second;
        auto file = folder.getChildFile(path);
        std::unique_ptr<AudioFormatReader> r(formats.createReaderFor(file));
        const double len = r && r->sampleRate > 0 ? double(r->lengthInSamples) / r->sampleRate : 0.;
        return lengths[path] = len;
    };
    std::vector<Range<double>> spans;
    if (c.takes.empty())
    {
        const auto length = seconds(c.file);
        if (length > 0.)
            spans.emplace_back(0., length);
        return spans;
    }
    std::vector<double> ends;
    for (const auto &t : c.takes)
        ends.push_back(t.start + std::max(0., seconds(t.file) - t.offset));
    for (const auto &s : comp::audioSlices(c, ends))
    {
        if (!spans.empty() && spans.back().getEnd() >= s.start - 1.e-9)
            spans.back().setEnd(std::max(s.end, spans.back().getEnd()));
        else
            spans.emplace_back(s.start, s.end);
    }
    return spans;
}
double handleBeat(const File &folder, const Clip &c, const ConductorMap &map, bool before)
{
    const double local = before ? 0. : c.length, at = elastic::sourceAt(c, local, map);
    for (auto span : material(folder, c))
    {
        if (at < span.getStart() - 1.e-9 || at > span.getEnd() + 1.e-9)
            continue;
        double seconds = before ? span.getStart() : span.getEnd();
        if (c.elastic.enabled && !c.elastic.markers.empty())
            seconds = std::clamp(seconds, c.elastic.markers.front().sourceSeconds,
                                 c.elastic.markers.back().sourceSeconds);
        double result = c.beat + elastic::localBeatAt(c, seconds, map);
        return before ? std::clamp(result, 0., c.beat) : std::max(result, c.beat + c.length);
    }
    return c.beat + local;
}
ClipFade linked(const Clip &c, double a, double b, FadeLaw law, const String &id)
{
    return {c.gain.viewStart + (a - c.beat), c.gain.viewStart + (b - c.beat), law, true, id};
}
bool covered(std::vector<Range<double>> spans, double a, double b)
{
    std::sort(spans.begin(), spans.end(), [](auto x, auto y) { return x.getStart() < y.getStart(); });
    double cursor = a;
    for (const auto &s : spans)
        if (s.getStart() <= cursor + 1.e-10)
            cursor = std::max(cursor, s.getEnd());
    return cursor >= b - 1.e-10;
}
var object()
{
    return var(new DynamicObject());
}
void put(var &v, Identifier k, var field)
{
    v.getDynamicObject()->setProperty(k, std::move(field));
}
bool numeric(const var &v)
{
    return v.isInt() || v.isInt64() || v.isDouble();
}
bool integer(const var &v)
{
    return v.isInt() || v.isInt64();
}
var encodeFade(const ClipFade &f)
{
    auto o = object();
    put(o, "start", f.start);
    put(o, "end", f.end);
    put(o, "law", int(f.law));
    put(o, "timeline", f.timeline);
    if (f.pairId.isNotEmpty())
        put(o, "pairId", f.pairId);
    return o;
}
bool decodeFade(const var &v, ClipFade &f)
{
    if (!v.isObject() || !numeric(v["start"]) || !numeric(v["end"]) || !integer(v["law"]) ||
        int64(v["law"]) < 0 || int64(v["law"]) > 2 || !v["timeline"].isBool() ||
        !v.getProperty("pairId", "").isString())
        return false;
    f = {double(v["start"]), double(v["end"]), FadeLaw(int(v["law"])), bool(v["timeline"]),
         v.getProperty("pairId", "").toString()};
    return validFade(f);
}
var encodeLane(const std::vector<ClipGainNode> &nodes)
{
    Array<var> rows;
    for (const auto &n : nodes)
    {
        auto o = object();
        put(o, "sourceSeconds", n.sourceSeconds);
        put(o, "db", n.db);
        put(o, "curve", int(n.curve));
        if (n.muted)
            put(o, "muted", true);
        if (n.hasIncoming)
        {
            put(o, "incomingDb", n.incomingDb);
            if (n.incomingMuted)
                put(o, "incomingMuted", true);
        }
        if (n.shapeStart != 0.)
            put(o, "shapeStart", n.shapeStart);
        if (n.shapeEnd != 1.)
            put(o, "shapeEnd", n.shapeEnd);
        if (n.amplitude)
            put(o, "amplitude", true);
        if (n.boundary)
            put(o, "boundary", true);
        rows.add(o);
    }
    return rows;
}
bool decodeLane(const var &data, std::vector<ClipGainNode> &nodes)
{
    if (!data.isArray())
        return false;
    for (const auto &row : *data.getArray())
    {
        if (!row.isObject() || !numeric(row["sourceSeconds"]) || !numeric(row["db"]) ||
            !integer(row["curve"]) || int64(row["curve"]) < 0 || int64(row["curve"]) > 2)
            return false;
        for (auto key : {"muted", "incomingMuted", "amplitude", "boundary"})
            if (!row.getProperty(key, false).isBool())
                return false;
        for (auto key : {"incomingDb", "shapeStart", "shapeEnd"})
            if (!numeric(row.getProperty(key, 0.)))
                return false;
        ClipGainNode n;
        n.sourceSeconds = double(row["sourceSeconds"]);
        n.db = double(row["db"]);
        n.curve = GainInterpolation(int(row["curve"]));
        n.muted = bool(row.getProperty("muted", false));
        n.hasIncoming = row.getDynamicObject()->hasProperty("incomingDb");
        n.incomingDb = double(row.getProperty("incomingDb", 0.));
        n.incomingMuted = bool(row.getProperty("incomingMuted", false));
        n.shapeStart = double(row.getProperty("shapeStart", 0.));
        n.shapeEnd = double(row.getProperty("shapeEnd", 1.));
        n.amplitude = bool(row.getProperty("amplitude", false));
        n.boundary = bool(row.getProperty("boundary", false));
        if (n.incomingMuted && !n.hasIncoming)
            return false;
        nodes.push_back(n);
    }
    return validNodes(nodes);
}
} // namespace

bool hasSettings(const ClipGain &g) noexcept
{
    return g.trimDb != 0 || g.inverted || g.muted || g.bypassed || g.viewStart != 0 || g.sourceAnchor != -1 ||
           !g.nodes.empty() || !g.rideNodes.empty() || active(g.fadeIn) || active(g.fadeOut);
}
bool isIdentity(const ClipGain &g) noexcept
{
    return g.bypassed || (g.trimDb == 0 && !g.inverted && !g.muted && g.nodes.empty() &&
                          g.rideNodes.empty() && !active(g.fadeIn) && !active(g.fadeOut));
}
double fadeAt(const ClipFade &f, bool fadeIn, double seconds, double beat) noexcept
{
    if (!active(f))
        return 1.;
    return fadeLaw(f.law, ((f.timeline ? beat : seconds) - f.start) / (f.end - f.start), fadeIn);
}
double rideAt(const ClipGain &g, double seconds) noexcept
{
    return laneAt(g.rideNodes, seconds);
}
double gainAt(const ClipGain &g, double seconds, double beat) noexcept
{
    if (g.bypassed)
        return 1.;
    if (g.muted)
        return 0.;
    return (g.inverted ? -1. : 1.) * level(g.trimDb) * laneAt(g.nodes, seconds) * rideAt(g, seconds) *
           fadeAt(g.fadeIn, true, seconds, beat) * fadeAt(g.fadeOut, false, seconds, beat);
}
double gainAt(const Clip &c, double local, const ConductorMap &map) noexcept
{
    return gainAt(c.gain, elastic::sourceAt(c, local, map), c.gain.viewStart + local);
}
double nodeBeat(const Clip &c, int i, const ConductorMap &map, bool ride) noexcept
{
    auto &nodes = lane(c.gain, ride);
    return isPositiveAndBelow(i, int(nodes.size()))
               ? elastic::localBeatAt(c, nodes[size_t(i)].sourceSeconds, map)
               : 0.;
}
Range<double> fadeRange(const Clip &c, bool fadeIn, const ConductorMap &map) noexcept
{
    const auto &f = fadeIn ? c.gain.fadeIn : c.gain.fadeOut;
    if (!active(f))
        return {};
    return f.timeline
               ? Range<double>(f.start - c.gain.viewStart, f.end - c.gain.viewStart)
               : Range<double>(elastic::localBeatAt(c, f.start, map), elastic::localBeatAt(c, f.end, map));
}
Result validate(const ClipGain &v)
{
    if (!bounded(v.trimDb, minDb, maxDb) ||
        !bounded(v.viewStart, -maxProjectQuarterNotes, maxProjectQuarterNotes) ||
        !(v.sourceAnchor == -1. || bounded(v.sourceAnchor, 0., maxSeconds)) || !validFade(v.fadeIn) ||
        !validFade(v.fadeOut) || !validNodes(v.nodes) || !validNodes(v.rideNodes))
        return invalid();
    return Result::ok();
}
Result validate(const Clip &c)
{
    if (auto r = validate(c.gain); r.failed())
        return r;
    if (hasSettings(c.gain) && !audio(c))
        return Result::fail("Clip gain requires an audio source.");
    return Result::ok();
}
Result setTrim(Clip &c, float db)
{
    if (auto r = editable(c); r.failed())
        return r;
    if (!bounded(db, minDb, maxDb))
        return Result::fail("Clip trim must be between -96 and +24 dB.");
    c.gain.trimDb = db;
    return Result::ok();
}
Result setPolarity(Clip &c, bool b)
{
    if (auto r = editable(c); r.failed())
        return r;
    c.gain.inverted = b;
    return Result::ok();
}
Result setMuted(Clip &c, bool b)
{
    if (auto r = editable(c); r.failed())
        return r;
    c.gain.muted = b;
    return Result::ok();
}
Result setBypassed(Clip &c, bool b)
{
    if (auto r = editable(c); r.failed())
        return r;
    c.gain.bypassed = b;
    return Result::ok();
}
Result setNode(Clip &c, int index, double local, float db, GainInterpolation curve, bool muted,
               const ConductorMap &map, bool ride)
{
    if (auto r = editable(c); r.failed())
        return r;
    if (!bounded(local, 0., c.length) || !bounded(db, minDb, maxDb) || !validCurve(curve))
        return invalid();
    auto &nodes = lane(c.gain, ride);
    const auto seconds = elastic::sourceAt(c, local, map);
    if (!bounded(seconds, 0., maxSeconds) || index < -1 || index >= int(nodes.size()))
        return invalid();
    if (index < 0)
    {
        auto it = std::lower_bound(nodes.begin(), nodes.end(), seconds,
                                   [](const auto &n, double x) { return n.sourceSeconds < x; });
        if (it != nodes.end() && it->sourceSeconds == seconds)
            return Result::fail("A gain point already exists at this source position.");
        nodes.insert(it, {seconds, db, curve, muted});
    }
    else
    {
        const auto i = size_t(index);
        if ((i && nodes[i - 1].sourceSeconds >= seconds) ||
            (i + 1 < nodes.size() && nodes[i + 1].sourceSeconds <= seconds))
            return Result::fail("Keep gain points in source order.");
        auto &n = nodes[i];
        n.sourceSeconds = seconds;
        n.db = db;
        n.muted = muted;
        if (n.curve != curve)
        {
            n.shapeStart = 0.;
            n.shapeEnd = 1.;
            n.amplitude = false;
        }
        n.curve = curve;
    }
    return Result::ok();
}
Result removeNode(Clip &c, int index, bool ride)
{
    if (auto r = editable(c); r.failed())
        return r;
    auto &nodes = lane(c.gain, ride);
    if (!isPositiveAndBelow(index, int(nodes.size())))
        return invalid();
    nodes.erase(nodes.begin() + index);
    return Result::ok();
}
Result setFade(Clip &c, bool fadeIn, double first, double last, FadeLaw law, const ConductorMap &map)
{
    if (auto r = editable(c); r.failed())
        return r;
    if (!bounded(first, 0, c.length) || !bounded(last, 0, c.length) || last < first || !validLaw(law))
        return invalid();
    if (first == last)
        return clearFade(c, fadeIn);
    ClipFade f{elastic::sourceAt(c, first, map), elastic::sourceAt(c, last, map), law, false, {}};
    if (!validFade(f))
        return invalid();
    (fadeIn ? c.gain.fadeIn : c.gain.fadeOut) = std::move(f);
    return Result::ok();
}
Result clearFade(Clip &c, bool fadeIn)
{
    if (auto r = editable(c); r.failed())
        return r;
    (fadeIn ? c.gain.fadeIn : c.gain.fadeOut) = {};
    return Result::ok();
}
Result replaceVisibleRide(Clip &c, std::vector<ClipGainNode> replacement, const ConductorMap &map)
{
    if (auto r = editable(c); r.failed())
        return r;
    if (!validNodes(replacement))
        return invalid();
    const auto start = elastic::sourceAt(c, 0., map), end = elastic::sourceAt(c, c.length, map);
    if (!bounded(start, 0, maxSeconds) || !bounded(end, 0, maxSeconds) || !(end > start) ||
        (!replacement.empty() &&
         (replacement.front().sourceSeconds < start || replacement.back().sourceSeconds > end)))
        return Result::fail("Ride points must lie inside the current source window.");
    if (replacement.empty() && c.gain.rideNodes.empty())
        return Result::ok();
    auto edited = c.gain.rideNodes;
    const auto a = atOrInsert(edited, start), b = atOrInsert(edited, end);
    atOrInsert(replacement, start);
    atOrInsert(replacement, end);
    auto right = edited[b];
    const auto &original = edited[a];
    replacement.front().hasIncoming = true;
    replacement.front().incomingDb = original.hasIncoming ? original.incomingDb : original.db;
    replacement.front().incomingMuted = original.hasIncoming ? original.incomingMuted : original.muted;
    replacement.front().boundary = true;
    const auto &incoming = replacement.back();
    right.hasIncoming = true;
    right.incomingDb = incoming.hasIncoming ? incoming.incomingDb : incoming.db;
    right.incomingMuted = incoming.hasIncoming ? incoming.incomingMuted : incoming.muted;
    right.boundary = true;
    replacement.back() = right;
    auto it = edited.erase(edited.begin() + a, edited.begin() + b + 1);
    edited.insert(it, replacement.begin(), replacement.end());
    if (!validNodes(edited))
        return invalid();
    c.gain.rideNodes = std::move(edited);
    return Result::ok();
}
void detachPairs(Clip &c)
{
    c.gain.fadeIn.pairId.clear();
    c.gain.fadeOut.pairId.clear();
}
void detachPairs(Track &t, int i)
{
    if (!isPositiveAndBelow(i, int(t.clips.size())))
        return;
    const auto a = t.clips[size_t(i)].gain.fadeIn.pairId, b = t.clips[size_t(i)].gain.fadeOut.pairId;
    for (auto &c : t.clips)
        for (auto *f : {&c.gain.fadeIn, &c.gain.fadeOut})
            if (f->pairId.isNotEmpty() && (f->pairId == a || f->pairId == b))
                f->pairId.clear();
}

Result transferForSourceReplacement(const Clip& old, Clip& replacement, const ConductorMap& map)
{
    auto gain = old.gain;
    gain.sourceAnchor = -1.;
    const double shortening = map.secondsBetween(replacement.beat + replacement.length, old.beat + old.length);
    for (auto* fade : {&gain.fadeIn, &gain.fadeOut})
    {
        if (!active(*fade)) continue;
        if (fade->pairId.isNotEmpty() && fade->end - gain.viewStart > replacement.length + 1.e-9)
            return Result::fail("This take is too short for the linked crossfade. Choose a longer take or add it as a take lane.");
        if (fade->timeline) continue;
        const auto endingShift = fade == &gain.fadeOut ? shortening : 0.;
        fade->start -= old.offset + endingShift;
        fade->end -= old.offset + endingShift;
    }
    if (old.offset > 0.)
        for (auto* lane : {&gain.nodes, &gain.rideNodes})
            if (!lane->empty())
            {
                const auto boundary = atOrInsert(*lane, old.offset);
                lane->erase(lane->begin(), lane->begin() + static_cast<std::ptrdiff_t>(boundary));
                for (auto& node : *lane) node.sourceSeconds -= old.offset;
            }
    if (auto result = validate(gain); result.failed()) return result;
    replacement.gain = std::move(gain);
    return Result::ok();
}
Result transferForFittedSourceReplacement(const Clip& old, Clip& replacement, const ConductorMap& map)
{
    auto gain = old.gain;
    const auto first = elastic::sourceAt(old, 0., map), last = elastic::sourceAt(old, old.length, map);
    const auto newFirst = elastic::sourceAt(replacement, 0., map), newLast = elastic::sourceAt(replacement, replacement.length, map);
    if (!(last > first) || !(newLast > newFirst)) return invalid();
    const auto remap = [&](double seconds) {
        if (seconds == first) return newFirst;
        if (seconds == last) return newLast;
        return elastic::sourceAt(replacement, elastic::localBeatAt(old, seconds, map), map);
    };

    gain.sourceAnchor = -1.;
    for (auto* points : {&gain.nodes, &gain.rideNodes})
    {
        if (points->empty()) continue;
        // Keep the curve value where the old take was cropped. Edits outside the visible fit
        // still belong to the old source and stay available in its Undo state.
        if (points->front().sourceSeconds < first)
        {
            const auto begin = atOrInsert(*points, first);
            points->erase(points->begin(), points->begin() + static_cast<std::ptrdiff_t>(begin));
        }
        if (points->back().sourceSeconds > last)
        {
            const auto end = atOrInsert(*points, last);
            points->erase(points->begin() + static_cast<std::ptrdiff_t>(end + 1), points->end());
        }
        for (auto& point : *points) point.sourceSeconds = remap(point.sourceSeconds);
    }
    for (auto* fade : {&gain.fadeIn, &gain.fadeOut})
        if (active(*fade) && !fade->timeline)
        {
            fade->start = remap(fade->start);
            fade->end = remap(fade->end);
        }
    if (auto result = validate(gain); result.failed()) return result;
    replacement.gain = std::move(gain);
    return Result::ok();
}

Result split(const Clip &c, double cut, const ConductorMap &map, Clip &left, Clip &right)
{
    if (!audio(c) || !std::isfinite(cut) || cut <= 0 || cut >= c.length || &left == &right)
        return Result::fail("Choose a point inside an audio clip.");
    Clip l = c, r = c;
    if (auto result = elastic::trimLeft(r, cut, map); result.failed())
        return result;
    l.length = cut;
    r.id = Uuid().toString();
    left = std::move(l);
    right = std::move(r);
    return Result::ok();
}
Result setPairRange(Track &t, const String &id, double begin, double end, FadeLaw law)
{
    if (t.freeze || id.isEmpty() || !bounded(begin, 0., maxProjectQuarterNotes) ||
        !bounded(end, 0., maxProjectQuarterNotes) || !(end > begin) || !validLaw(law))
        return invalid();
    std::vector<Range<double>> in, out;
    for (const auto &c : t.clips)
    {
        if (c.gain.fadeIn.pairId == id)
            in.emplace_back(c.beat, c.beat + c.length);
        if (c.gain.fadeOut.pairId == id)
            out.emplace_back(c.beat, c.beat + c.length);
    }
    if (!covered(in, begin, end) || !covered(out, begin, end))
        return Result::fail("The paired fade must fit both sides of the overlap.");
    for(const auto& c:t.clips)
        if((c.gain.fadeIn.pairId==id || c.gain.fadeOut.pairId==id) && !validFade(linked(c,begin,end,law,id)))
            return invalid();
    for (auto &c : t.clips)
        for (auto *f : {&c.gain.fadeIn, &c.gain.fadeOut})
            if (f->pairId == id)
                *f = linked(c, begin, end, law, id);
    return Result::ok();
}
Result crossfade(Session &s, int track, int outgoing, int incoming, double width, FadeLaw law,
                 bool moveIncoming)
{
    if (!isPositiveAndBelow(track, int(s.tracks.size())) || !bounded(width, 0., maxProjectQuarterNotes) ||
        width == 0 || !validLaw(law))
        return invalid();
    auto &t = s.tracks[size_t(track)];
    if (t.type != "audio" || t.freeze || outgoing == incoming ||
        !isPositiveAndBelow(outgoing, int(t.clips.size())) ||
        !isPositiveAndBelow(incoming, int(t.clips.size())))
        return Result::fail("Choose two editable audio regions on the same track.");
    Clip a = t.clips[size_t(outgoing)], b = t.clips[size_t(incoming)];
    if (!audio(a) || !audio(b) || a.beat > b.beat)
        return Result::fail("Choose the outgoing region first.");
    const ConductorMap map(s);
    const auto endA = a.beat + a.length, endB = b.beat + b.length;
    if (b.beat > endA && map.beatToFrame(b.beat, s.renderRate) != map.beatToFrame(endA, s.renderRate))
        return Result::fail("The audio regions must touch or overlap.");
    const auto middle = (b.beat + std::min(endA, endB)) * .5;
    double low = b.beat, high = std::min(endA, endB) - width;
    if (low > high)
    {
        low = std::max(a.beat, handleBeat(s.folder, b, map, true));
        high = std::min(endB, handleBeat(s.folder, a, map, false)) - width;
    }
    const auto oldOut = a.gain.fadeOut.pairId, oldIn = b.gain.fadeIn.pairId;
    String movedPair;
    double begin;
    if (low <= high)
        begin = std::clamp(middle - width * .5, low, high);
    else if (moveIncoming && width <= a.length && width <= b.length)
    {
        begin = endA - width;
        b.beat = begin;
        movedPair = b.gain.fadeOut.pairId;
        detachPairs(b);
    }
    else
        return Result::fail("The source handles are too short. Use a shorter fade or explicitly move the "
                            "incoming region earlier.");
    const double end = begin + width;
    if (begin < b.beat)
        if (auto r = elastic::trimLeft(b, begin - b.beat, map); r.failed())
            return r;
    if (end > endA)
        a.length = end - a.beat;
    if (auto r = elastic::validate(a); r.failed())
        return r;
    if (auto r = elastic::validate(b); r.failed())
        return r;
    const auto id = Uuid().toString();
    a.gain.fadeOut = linked(a, begin, end, law, id);
    b.gain.fadeIn = linked(b, begin, end, law, id);
    if (auto r = validate(a); r.failed())
        return r;
    if (auto r = validate(b); r.failed())
        return r;
    t.clips[size_t(outgoing)] = std::move(a);
    t.clips[size_t(incoming)] = std::move(b);
    for (auto &member : t.clips)
        for (auto *f : {&member.gain.fadeIn, &member.gain.fadeOut})
            if (f->pairId.isNotEmpty() &&
                (f->pairId == oldOut || f->pairId == oldIn || f->pairId == movedPair))
                f->pairId.clear();
    return Result::ok();
}
var encode(const ClipGain &g)
{
    auto v = object();
    put(v, "trimDb", g.trimDb);
    put(v, "inverted", g.inverted);
    put(v, "muted", g.muted);
    put(v, "bypassed", g.bypassed);
    put(v, "viewStart", g.viewStart);
    if (g.sourceAnchor >= 0)
        put(v, "sourceAnchor", g.sourceAnchor);
    if (!g.nodes.empty())
        put(v, "nodes", encodeLane(g.nodes));
    if (!g.rideNodes.empty())
        put(v, "rideNodes", encodeLane(g.rideNodes));
    if (active(g.fadeIn))
        put(v, "fadeIn", encodeFade(g.fadeIn));
    if (active(g.fadeOut))
        put(v, "fadeOut", encodeFade(g.fadeOut));
    return v;
}
Result decode(const var &data, Clip &c)
{
    if (!data.isObject() || !numeric(data["trimDb"]) || !numeric(data["viewStart"]) ||
        !numeric(data.getProperty("sourceAnchor", -1.)) || !data["muted"].isBool() ||
        !data["inverted"].isBool() || !data["bypassed"].isBool())
        return invalid();
    ClipGain next;
    if(!bounded(double(data["trimDb"]),minDb,maxDb))return invalid();
    next.trimDb = float(data["trimDb"]);
    next.viewStart = double(data["viewStart"]);
    next.sourceAnchor = double(data.getProperty("sourceAnchor", -1.));
    next.muted = bool(data["muted"]);
    next.inverted = bool(data["inverted"]);
    next.bypassed = bool(data["bypassed"]);
    auto *o = data.getDynamicObject();
    if (o->hasProperty("nodes") && !decodeLane(data["nodes"], next.nodes))
        return invalid();
    if (o->hasProperty("rideNodes") && !decodeLane(data["rideNodes"], next.rideNodes))
        return invalid();
    if (o->hasProperty("fadeIn") && !decodeFade(data["fadeIn"], next.fadeIn))
        return invalid();
    if (o->hasProperty("fadeOut") && !decodeFade(data["fadeOut"], next.fadeOut))
        return invalid();
    auto old = std::move(c.gain);
    c.gain = std::move(next);
    if (auto r = validate(c); r.failed())
    {
        c.gain = std::move(old);
        return r;
    }
    return Result::ok();
}
} // namespace studio::clipGain
