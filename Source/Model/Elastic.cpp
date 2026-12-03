#include "Elastic.h"
#include "ClipGain.h"
#include <algorithm>
#include <cmath>
#include <limits>

namespace studio::elastic
{
namespace
{
using juce::Result;
constexpr double maxSourceSeconds = 1.e7;
constexpr double minimumLength = std::numeric_limits<double>::min();
constexpr double minTempoRatio = minimumTempo / maximumTempo;
constexpr double maxTempoRatio = maximumTempo / minimumTempo;
bool close(double a, double b)
{
    return std::abs(a - b) <=
           1.e-9 + 16 * std::numeric_limits<double>::epsilon() * std::max(std::abs(a), std::abs(b));
}
bool finiteRange(double x, double lo, double hi)
{
    return std::isfinite(x) && x >= lo && x <= hi;
}
bool numeric(const juce::var &value)
{
    return value.isDouble() || value.isInt64() || value.isInt();
}
template <typename Value>
size_t segment(const std::vector<ElasticMarker> &marks, double x, Value value) noexcept
{
    const auto i = std::upper_bound(marks.begin(), marks.end(), x,
                                    [value](double v, const ElasticMarker &m) { return v < value(m); });
    return static_cast<size_t>(std::clamp<ptrdiff_t>(i - marks.begin() - 1, 0, marks.size() - 2));
}
// Normalised integral of 1/BPM for a linear BPM ramp. Continue its *tangent* outside the span
// so extrapolation is monotone even when the extended virtual tempo would have crossed zero.
double sourceFraction(double x, double ratio) noexcept
{
    if (ratio == 1.)
        return x;
    const double delta = ratio - 1., logRatio = std::log1p(delta);
    if (x < 0.)
        return x * delta / logRatio;
    if (x > 1.)
        return 1. + (x - 1.) * delta / (ratio * logRatio);
    return std::log1p(x * delta) / logRatio;
}
double beatFraction(double x, double ratio) noexcept
{
    if (ratio == 1.)
        return x;
    const double delta = ratio - 1., logRatio = std::log1p(delta);
    if (x < 0.)
        return x * logRatio / delta;
    if (x > 1.)
        return 1. + (x - 1.) * ratio * logRatio / delta;
    return std::expm1(x * logRatio) / delta;
}
Result validMarks(const std::vector<ElasticMarker> &marks)
{
    if (marks.size() < 2 || marks.size() > maxMarkers)
        return Result::fail("An audio warp needs between two and 65536 anchors.");
    for (size_t i = 0; i < marks.size(); ++i)
    {
        const auto &m = marks[i];
        if (!finiteRange(m.beat, 0., maxProjectQuarterNotes) ||
            !finiteRange(m.sourceSeconds, 0., maxSourceSeconds) ||
            !finiteRange(m.tempoRatioToNext, minTempoRatio * (1. - 1.e-12), maxTempoRatio * (1. + 1.e-12)) ||
            (i && (m.beat <= marks[i - 1].beat || m.sourceSeconds <= marks[i - 1].sourceSeconds)))
            return Result::fail(
                "Warp anchors must have finite, strictly increasing beat and source positions.");
    }
    return Result::ok();
}
Result audioWindow(const Clip &c)
{
    if (c.file.isEmpty() || !finiteRange(c.beat, 0., maxProjectQuarterNotes) ||
        !finiteRange(c.length, minimumLength, maxProjectQuarterNotes) || !(c.beat + c.length > c.beat) ||
        c.beat + c.length > maxProjectQuarterNotes || !finiteRange(c.offset, 0., maxSourceSeconds))
        return Result::fail("Choose an audio clip with a valid source and time range.");
    return Result::ok();
}
Result commit(Clip &destination, Clip &&pending)
{
    if (auto r = validate(pending); r.failed())
        return r;
    destination = std::move(pending);
    return Result::ok();
}
Result captureMap(Clip &c, const ConductorMap &map)
{
    if (auto r = audioWindow(c); r.failed())
        return r;
    auto &e = c.elastic;
    e.markers.clear();
    e.viewStart = 0;
    const auto end = c.beat + c.length;
    for (double at = c.beat; at < end;)
    {
        if (e.markers.size() >= maxMarkers - 1)
            return Result::fail("This clip spans more tempo events than a warp map can hold.");
        const double next = std::min(end, map.nextTempoBeat(at));
        if (!(next > at))
            return Result::fail("Invalid tempo segment.");
        const double ratio = map.isRampingAt(at) ? map.tempoBefore(next) / map.tempoAt(at) : 1.;
        e.markers.push_back({at - c.beat, c.offset + map.secondsBetween(c.beat, at), ratio});
        at = next;
    }
    e.markers.push_back({c.length, c.offset + map.secondsBetween(c.beat, end)});
    return validMarks(e.markers);
}
// Add a breakpoint on the existing curve, splitting its tempo ramp without changing the curve.
size_t splitSegment(ElasticSettings &e, double at)
{
    auto &ms = e.markers;
    auto i = std::lower_bound(ms.begin(), ms.end(), at, [](const auto &m, double b) { return m.beat < b; });
    if (i != ms.end() && close(i->beat, at))
        return static_cast<size_t>(i - ms.begin());
    if (i != ms.begin() && close(std::prev(i)->beat, at))
        return static_cast<size_t>(i - ms.begin() - 1);
    const auto index = static_cast<size_t>(i - ms.begin());
    const auto src = mapSourceAt(e, at);
    const double ratio = ms[index - 1].tempoRatioToNext;
    const double phase = (at - ms[index - 1].beat) / (ms[index].beat - ms[index - 1].beat);
    const double splitRatio = 1. + (ratio - 1.) * phase;
    ms[index - 1].tempoRatioToNext = splitRatio;
    ms.insert(i, {at, src, ratio / splitRatio});
    return index;
}
Result fit(Clip &c, double beats, const ConductorMap &map, bool uniformSourceTempo)
{
    if (!finiteRange(beats, minimumLength, maxProjectQuarterNotes))
        return Result::fail("Enter a positive target clip length in quarter notes.");
    Clip edit = c;
    if (auto r = enable(edit, map); r.failed())
        return r;
    auto &e = edit.elastic;
    const double begin = e.viewStart, end = begin + edit.length;
    auto first = splitSegment(e, begin);
    auto last = splitSegment(e, end);
    const double scale = beats / edit.length;
    const double change = beats - edit.length;
    if (uniformSourceTempo)
    {
        // Declaring the recording's original BPM makes its source seconds a uniform musical grid.
        // Retain authored landmarks, so the editor and automation of later edits retain their positions.
        const double sourceBegin = e.markers[first].sourceSeconds;
        const double duration = e.markers[last].sourceSeconds - sourceBegin;
        for (size_t i = first; i < last; ++i)
        {
            auto &m = e.markers[i];
            m.beat = begin + beats * (m.sourceSeconds - sourceBegin) / duration;
            m.tempoRatioToNext = 1.;
        }
    }
    else
        for (size_t i = first + 1; i < last; ++i)
            e.markers[i].beat = begin + (e.markers[i].beat - begin) * scale;
    for (size_t i = last; i < e.markers.size(); ++i)
        e.markers[i].beat += change;
    edit.length = beats;
    return commit(c, std::move(edit));
}
} // namespace

bool hasSettings(const Clip &c) noexcept
{
    const auto &e = c.elastic;
    return e.enabled || e.pitchSemitones != 0. || e.viewStart != 0. || !e.markers.empty();
}
double mapSourceAt(const ElasticSettings &e, double beat) noexcept
{
    if (e.markers.size() < 2)
        return 0.;
    const auto i = segment(e.markers, beat, [](auto &m) { return m.beat; });
    const auto &a = e.markers[i], &b = e.markers[i + 1];
    if (beat == a.beat)
        return a.sourceSeconds;
    if (beat == b.beat)
        return b.sourceSeconds;
    return a.sourceSeconds + (b.sourceSeconds - a.sourceSeconds) *
                                 sourceFraction((beat - a.beat) / (b.beat - a.beat), a.tempoRatioToNext);
}
double mapBeatAt(const ElasticSettings &e, double sec) noexcept
{
    if (e.markers.size() < 2)
        return 0.;
    const auto i = segment(e.markers, sec, [](auto &m) { return m.sourceSeconds; });
    const auto &a = e.markers[i], &b = e.markers[i + 1];
    if (sec == a.sourceSeconds)
        return a.beat;
    if (sec == b.sourceSeconds)
        return b.beat;
    return a.beat +
           (b.beat - a.beat) * beatFraction((sec - a.sourceSeconds) / (b.sourceSeconds - a.sourceSeconds),
                                            a.tempoRatioToNext);
}
double sourceAt(const Clip &c, double localBeat, const ConductorMap &map) noexcept
{
    if (c.elastic.enabled)
        return mapSourceAt(c.elastic, c.elastic.viewStart + localBeat);
    return c.offset + map.secondsBetween(c.beat, c.beat + localBeat);
}
double localBeatAt(const Clip &c, double seconds, const ConductorMap &map) noexcept
{
    if (c.elastic.enabled)
        return mapBeatAt(c.elastic, seconds) - c.elastic.viewStart;
    return map.beatAfterSeconds(c.beat, seconds - c.offset) - c.beat;
}
double segmentRatio(const Clip &c, double start, double end, const ConductorMap &map) noexcept
{
    if (!(end > start))
        return 1.;
    if (!c.elastic.enabled || c.elastic.markers.size() < 2)
        return map.isRampingAt(c.beat + start) ? map.tempoBefore(c.beat + end) / map.tempoAt(c.beat + start) : 1.;
    const auto &e = c.elastic;
    const auto i = segment(e.markers, e.viewStart + (start + end) * .5, [](auto &m) { return m.beat; });
    const auto &a = e.markers[i], &b = e.markers[i + 1];
    const double slope = (a.tempoRatioToNext - 1.) / (b.beat - a.beat);
    auto relativeBpm = [&](double local)
    { return 1. + slope * std::clamp(e.viewStart + local - a.beat, 0., b.beat - a.beat); };
    return relativeBpm(end) / relativeBpm(start);
}

Result validate(const Clip &c)
{
    if (!hasSettings(c))
        return Result::ok();
    if (auto r = audioWindow(c); r.failed())
        return r;
    const auto &e = c.elastic;
    if (!finiteRange(e.pitchSemitones, -maxPitchSemitones, maxPitchSemitones) ||
        !finiteRange(e.viewStart, 0., maxProjectQuarterNotes))
        return Result::fail("Invalid elastic pitch or clip origin.");
    if (e.enabled && c.timeLocked)
        return Result::fail("A tempo-warped clip cannot also be locked to elapsed time.");
    if (e.enabled)
    {
        if (auto r = validMarks(e.markers); r.failed())
            return r;
        if ((!close(e.viewStart, e.markers.front().beat) && e.viewStart < e.markers.front().beat) ||
            (!close(e.viewStart + c.length, e.markers.back().beat) &&
             e.viewStart + c.length > e.markers.back().beat) ||
            !close(c.offset, mapSourceAt(e, e.viewStart)))
            return Result::fail(
                "The visible audio crop falls outside its warp map or has a mismatched source offset.");
    }
    else if (e.viewStart != 0. || !e.markers.empty())
        return Result::fail("An inactive warp cannot contain a material map.");
    return Result::ok();
}
Result enable(Clip &c, const ConductorMap &map)
{
    if (c.elastic.enabled)
        return validate(c);
    Clip edit = c;
    if (auto r = captureMap(edit, map); r.failed())
        return r;
    edit.elastic.enabled = true;
    edit.timeLocked = false;
    return commit(c, std::move(edit));
}
Result disable(Clip &c, const ConductorMap &map)
{
    if (!c.elastic.enabled)
        return Result::ok();
    if (auto r = validate(c); r.failed())
        return r;
    Clip edit = c;
    const double duration = sourceAt(c, c.length, map) - c.offset;
    edit.length = map.beatAfterSeconds(c.beat, duration) - c.beat;
    if (auto r = audioWindow(edit); r.failed())
        return r;
    edit.elastic = {};
    edit.elastic.pitchSemitones = c.elastic.pitchSemitones;
    return commit(c, std::move(edit));
}
Result setPitch(Clip &c, double pitch)
{
    if (!finiteRange(pitch, -maxPitchSemitones, maxPitchSemitones))
        return Result::fail("Clip pitch must be between -24 and +24 semitones.");
    Clip edit = c;
    edit.elastic.pitchSemitones = pitch;
    if (!edit.elastic.enabled && pitch == 0.)
        edit.elastic = {};
    return commit(c, std::move(edit));
}
Result setPitch(Clip &c, double pitch, const ConductorMap &)
{
    return setPitch(c, pitch);
}
Result fitBeats(Clip &c, double beats, const ConductorMap &map)
{
    return fit(c, beats, map, false);
}
Result fitBpm(Clip &c, double bpm, const ConductorMap &map)
{
    if (!finiteRange(bpm, minimumTempo, maximumTempo))
        return Result::fail("Enter the recording's original tempo, between 4 and 999 BPM.");
    return fit(c, (sourceAt(c, c.length, map) - c.offset) * bpm / 60., map, true);
}
Result setMarkers(Clip &c, std::vector<ElasticMarker> marks)
{
    if (!c.elastic.enabled)
        return Result::fail("Enable tempo warp to edit its anchors.");
    if (auto r = validMarks(marks); r.failed())
        return r;
    Clip edit = c;
    edit.elastic.markers = std::move(marks);
    edit.offset = mapSourceAt(edit.elastic, edit.elastic.viewStart);
    return commit(c, std::move(edit));
}
Result replaceVisibleMarkers(Clip &c, std::vector<ElasticMarker> marks, const ConductorMap &map)
{
    if (auto r = validMarks(marks); r.failed())
        return r;
    Clip edit = c;
    if (auto r = enable(edit, map); r.failed())
        return r;
    auto &e = edit.elastic;
    const double begin = e.viewStart, end = begin + edit.length;
    const auto first = splitSegment(e, begin), last = splitSegment(e, end);
    if (!close(marks.front().beat, 0.) ||
        !finiteRange(marks.back().beat, minimumLength, maxProjectQuarterNotes) ||
        !close(marks.front().sourceSeconds, e.markers[first].sourceSeconds) ||
        !close(marks.back().sourceSeconds, e.markers[last].sourceSeconds))
        return Result::fail("The proposed warp must preserve both visible source endpoints.");
    const double newLength = marks.back().beat, change = newLength - edit.length;
    for (auto &m : marks)
        m.beat += begin;
    marks.front().beat = e.markers[first].beat;
    marks.front().sourceSeconds = e.markers[first].sourceSeconds;
    edit.length = newLength;
    for (size_t n = last; n < e.markers.size(); ++n)
        e.markers[n].beat += change;
    marks.back() = e.markers[last]; // The right-hand hidden segment retains its original curve.
    auto i = e.markers.erase(e.markers.begin() + first, e.markers.begin() + last + 1);
    e.markers.insert(i, marks.begin(), marks.end());
    return commit(c, std::move(edit));
}
Result insertMarker(Clip &c, double local, double seconds)
{
    if (!c.elastic.enabled || !finiteRange(local, 0., c.length) ||
        !finiteRange(seconds, 0., maxSourceSeconds))
        return Result::fail("Choose a valid warp and source position.");
    if (auto r = validate(c); r.failed())
        return r;
    Clip edit = c;
    const auto oldCount = edit.elastic.markers.size();
    auto i = splitSegment(edit.elastic, edit.elastic.viewStart + local);
    if (oldCount == edit.elastic.markers.size())
        return Result::fail("A warp anchor already exists at this beat.");
    edit.elastic.markers[i].sourceSeconds = seconds;
    edit.offset = mapSourceAt(edit.elastic, edit.elastic.viewStart);
    return commit(c, std::move(edit));
}
Result moveMarker(Clip &c, int index, double local, double seconds)
{
    if (!c.elastic.enabled || index <= 0 || (size_t)index + 1 >= c.elastic.markers.size() ||
        !finiteRange(local, 0., c.length))
        return Result::fail("Only inner warp anchors can move.");
    auto marks = c.elastic.markers;
    marks[(size_t)index].beat = c.elastic.viewStart + local;
    marks[(size_t)index].sourceSeconds = seconds;
    return setMarkers(c, std::move(marks));
}
Result removeMarker(Clip &c, int index)
{
    if (!c.elastic.enabled || index <= 0 || (size_t)index + 1 >= c.elastic.markers.size())
        return Result::fail("Only inner warp anchors can be removed.");
    auto marks = c.elastic.markers;
    // The outer endpoint tempo ratio is the product of the two adjacent ramp ratios.
    // Independently edited adjacent ramps may not form one physically valid ramp.
    const auto combined = marks[(size_t)index - 1].tempoRatioToNext * marks[(size_t)index].tempoRatioToNext;
    marks[(size_t)index - 1].tempoRatioToNext =
        finiteRange(combined, minTempoRatio, maxTempoRatio) ? combined : 1.;
    marks.erase(marks.begin() + index);
    return setMarkers(c, std::move(marks));
}
Result trimLeft(Clip &c, double delta, const ConductorMap &map)
{
    if (!std::isfinite(delta))
        return Result::fail("Invalid audio trim position.");
    Clip edit = c;
    if(delta!=0.)
    {
        if(edit.gain.fadeIn.timeline || edit.gain.fadeOut.timeline)edit.gain.viewStart+=delta;
        if(edit.gain.sourceAnchor<0. && edit.takes.empty() && !edit.elastic.enabled && edit.elastic.pitchSemitones==0.)
            edit.gain.sourceAnchor=c.offset;
        if(auto r=clipGain::validate(edit);r.failed())return r;
    }
    edit.offset = sourceAt(c, delta, map);
    edit.beat += delta;
    edit.length -= delta;
    if (edit.elastic.enabled)
        edit.elastic.viewStart += delta;
    if (auto r = audioWindow(edit); r.failed())
        return r;
    return commit(c, std::move(edit));
}
Result slipSource(Clip &c, double delta, const ConductorMap &map, juce::Range<double> media)
{
    if (!std::isfinite(delta))
        return Result::fail("Enter a finite source shift in milliseconds.");
    if (auto r = audioWindow(c); r.failed())
        return r;
    if (auto r = validate(c); r.failed())
        return r;
    if (delta == 0.)
        return Result::ok();
    Clip edit = c;
    const auto start = c.offset + delta;
    if (!std::isfinite(start) || media.isEmpty() || start >= media.getEnd() ||
        (start < media.getStart() && !close(start, media.getStart())))
        return Result::fail("The slipped clip would start outside available audio.");
    edit.offset = std::max(start, media.getStart());
    if (edit.elastic.enabled)
    {
        auto &e = edit.elastic;
        const double first = e.markers.front().beat;
        const double lastStart = e.markers.back().beat - edit.length;
        const double at = mapBeatAt(e, edit.offset);
        if ((at < first && !close(at, first)) || (at > lastStart && !close(at, lastStart)))
            return Result::fail("The slipped clip would extend beyond its warp anchors.");
        e.viewStart = std::clamp(at, first, std::max(first, lastStart));
        edit.offset = mapSourceAt(e, e.viewStart);
    }
    const auto end = sourceAt(edit, edit.length, map);
    if (end > media.getEnd() && !close(end, media.getEnd()))
        return Result::fail("The slipped clip would end after available audio.");
    return commit(c, std::move(edit));
}
juce::var encode(const Clip &c)
{
    using namespace juce;
    auto data = std::make_unique<DynamicObject>();
    data->setProperty("warp", c.elastic.enabled);
    data->setProperty("pitchSemitones", c.elastic.pitchSemitones);
    data->setProperty("viewStart", c.elastic.viewStart);
    Array<var> rows;
    for (const auto &m : c.elastic.markers)
    {
        auto row = std::make_unique<DynamicObject>();
        row->setProperty("beat", m.beat);
        row->setProperty("sourceSeconds", m.sourceSeconds);
        if (m.tempoRatioToNext != 1.)
            row->setProperty("tempoRatioToNext", m.tempoRatioToNext);
        rows.add(var(row.release()));
    }
    data->setProperty("markers", rows);
    return var(data.release());
}
Result decode(const juce::var &data, Clip &c)
{
    if (!data.isObject() || !data["warp"].isBool() || !numeric(data["pitchSemitones"]) ||
        !numeric(data["viewStart"]) || !data["markers"].isArray() ||
        (size_t)data["markers"].size() > maxMarkers)
        return Result::fail("Invalid elastic audio settings.");
    Clip edit = c;
    auto &e = edit.elastic;
    e.enabled = bool(data["warp"]);
    e.pitchSemitones = double(data["pitchSemitones"]);
    e.viewStart = double(data["viewStart"]);
    e.markers.clear();
    for (const auto &m : *data["markers"].getArray())
    {
        const auto ratio = m.getProperty("tempoRatioToNext", 1.);
        if (!m.isObject() || !numeric(m["beat"]) || !numeric(m["sourceSeconds"]) || !numeric(ratio))
            return Result::fail("Invalid warp anchor.");
        e.markers.push_back({double(m["beat"]), double(m["sourceSeconds"]), double(ratio)});
    }
    return commit(c, std::move(edit));
}
} // namespace studio::elastic
