#include "Comp.h"
#include "Conductor.h"
#include "Elastic.h"
#include <algorithm>
#include <cmath>
#include <limits>
#include <map>
#include <set>

namespace studio::comp
{
namespace
{
using juce::Result;
using juce::String;
constexpr auto infinity = std::numeric_limits<double>::infinity();
constexpr double timeLimit = 1.e7; // Matches the session media offset limit.
bool isTime(double time)
{
    return std::isfinite(time) && std::abs(time) <= timeLimit;
}
bool isTempo(double bpm)
{
    return std::isfinite(bpm) && bpm > 0;
}
bool relativeMedia(const String &path)
{
    if (path.isEmpty() || path.startsWithChar('/') || path.startsWithChar('~') || path.containsChar('\\') ||
        (path.length() >= 2 && path[1] == ':'))
        return false;
    const auto parts = juce::StringArray::fromTokens(path, "/", "");
    return !parts.contains("..");
}
double stackAt(const Clip &clip, double beat, double bpm)
{
    if (clip.elastic.enabled) return elastic::mapSourceAt(clip.elastic, clip.elastic.viewStart + beat);
    return clip.offset + beat * 60. / bpm;
}
double beatAt(const Clip &clip, double time, double bpm)
{
    if (clip.elastic.enabled) return elastic::mapBeatAt(clip.elastic, time) - clip.elastic.viewStart;
    return (time - clip.offset) * bpm / 60.;
}
double nominalEnd(const AudioTake &take)
{
    return take.length < 0 ? infinity : take.start + take.length;
}
bool isTempo(const ConductorMap &)
{
    return true;
}
double stackAt(const Clip &clip, double localBeat, const ConductorMap &map)
{
    if (clip.elastic.enabled) return elastic::sourceAt(clip, localBeat, map);
    if (map.isConstantTempo()) return stackAt(clip, localBeat, map.tempoAt(0.));
    return clip.offset + map.beatToSeconds(clip.beat + localBeat) - map.beatToSeconds(clip.beat);
}
double beatAt(const Clip &clip, double stackTime, const ConductorMap &map)
{
    if (clip.elastic.enabled) return elastic::localBeatAt(clip, stackTime, map);
    if (map.isConstantTempo())
        return beatAt(clip, stackTime, map.tempoAt(0.));
    return map.secondsToBeat(map.beatToSeconds(clip.beat) + stackTime - clip.offset) - clip.beat;
}
auto findTake(const Clip &clip, const String &id)
{
    return std::find_if(clip.takes.begin(), clip.takes.end(), [&](const auto &t) { return t.id == id; });
}
const String &chosen(const Clip &clip, double time)
{
    const auto i = std::upper_bound(clip.compRanges.begin(), clip.compRanges.end(), time,
                                    [](double value, const auto &range) { return value < range.start; });
    if (i != clip.compRanges.begin() && time < std::prev(i)->end)
        return std::prev(i)->takeId;
    return clip.takes.front().id;
}

struct Span
{
    int take;
    double start, end;
};
std::vector<Span> spans(const Clip &clip, double start, double end, const std::vector<double> &ends)
{
    std::vector<Span> result;
    if (clip.takes.empty() || !(start < end))
        return result;
    std::map<String, int> indices;
    std::vector<double> boundaries{start, end};
    auto boundary = [&](double time)
    {
        if (start < time && time < end)
            boundaries.push_back(time);
    };
    for (size_t i = 0; i < clip.takes.size(); ++i)
    {
        indices.emplace(clip.takes[i].id, static_cast<int>(i));
        boundary(clip.takes[i].start);
        boundary(ends[i]);
    }
    for (const auto &r : clip.compRanges)
    {
        boundary(r.start);
        boundary(r.end);
    }
    std::sort(boundaries.begin(), boundaries.end());
    boundaries.erase(std::unique(boundaries.begin(), boundaries.end()), boundaries.end());
    for (size_t i = 1; i < boundaries.size(); ++i)
    {
        const auto first = boundaries[i - 1], last = boundaries[i];
        auto match = indices.find(chosen(clip, first));
        int take = -1;
        if (match != indices.end() && clip.takes[(size_t)match->second].start <= first &&
            first < ends[(size_t)match->second])
            take = match->second;
        if (!result.empty() && result.back().take == take)
            result.back().end = last;
        else
            result.push_back({take, first, last});
    }
    return result;
}
} // namespace

juce::Result validate(const Clip &clip)
{
    if (clip.id.isEmpty() || !isTime(clip.compOrigin) || !std::isfinite(clip.crossfadeMs) ||
        clip.crossfadeMs < 0 || clip.crossfadeMs > 100)
        return Result::fail("The clip has invalid take settings.");
    if (clip.file.isNotEmpty() && !relativeMedia(clip.file))
        return Result::fail("An audio clip references a file outside this project.");
    std::set<String> ids;
    for (const auto &t : clip.takes)
    {
        if (t.id.isEmpty() || !ids.insert(t.id).second || !relativeMedia(t.file) || !isTime(t.start) ||
            !isTime(t.offset) || t.offset < 0 || !isTime(t.length) || (t.length != -1 && t.length <= 0))
            return Result::fail("An audio take has an invalid ID, source path or duration.");
    }
    if (!clip.takes.empty() && clip.file != clip.takes.front().file)
        return Result::fail("The original take does not match its clip source.");
    double previousEnd = -infinity;
    for (const auto &r : clip.compRanges)
    {
        if (ids.count(r.takeId) == 0 || !isTime(r.start) || !isTime(r.end) || !(r.start < r.end) ||
            r.start < previousEnd)
            return Result::fail("The audio comp contains an overlapping range or an unknown take.");
        previousEnd = r.end;
    }
    return Result::ok();
}

template <class Clock>
static const AudioTake *activeTakeImpl(const Clip &clip, double localBeat, const Clock &bpm)
{
    if (clip.takes.empty() || !isTempo(bpm) || !(localBeat >= 0 && localBeat < clip.length))
        return nullptr;
    const double time = stackAt(clip, localBeat, bpm);
    auto take = findTake(clip, chosen(clip, time));
    return take != clip.takes.end() && take->start <= time && time < nominalEnd(*take) ? &*take : nullptr;
}

template <class Clock> static std::vector<VisibleRange> visibleRangesImpl(const Clip &clip, const Clock &bpm)
{
    std::vector<VisibleRange> visible;
    if (!isTempo(bpm))
        return visible;
    std::vector<double> ends;
    for (const auto &take : clip.takes)
        ends.push_back(nominalEnd(take));
    for (const auto &span : spans(clip, clip.offset, stackAt(clip, clip.length, bpm), ends))
        visible.push_back({span.take < 0 ? String{} : clip.takes[(size_t)span.take].id,
                           beatAt(clip, span.start, bpm), beatAt(clip, span.end, bpm)});
    return visible;
}

template <class Clock>
static Result addTakeImpl(Clip &clip, const String &name, const String &relativeFile, double localStartBeat,
                          double sourceOffsetSeconds, double durationSeconds, const Clock &bpm,
                          String *addedId)
{
    const auto file = relativeFile.replaceCharacter('\\', '/');
    if (!isTempo(bpm) || !relativeMedia(file) || !isTime(sourceOffsetSeconds) || sourceOffsetSeconds < 0 ||
        !isTime(durationSeconds) || (durationSeconds != -1 && durationSeconds <= 0) ||
        !isTime(stackAt(clip, localStartBeat, bpm)))
        return Result::fail("The take needs a project-relative media file and a valid time range.");
    if (clip.takes.empty())
    {
        clip.compOrigin = clip.gain.sourceAnchor >= 0. ? clip.gain.sourceAnchor : clip.offset;
        if (clip.file.isNotEmpty())
        {
            auto &original = clip.takes.emplace_back();
            original.file = clip.file;
            original.name = clip.name.isNotEmpty() ? clip.name : "Original";
        }
        else
            clip.file = file;
    }
    auto &take = clip.takes.emplace_back();
    take.name = name.isNotEmpty() ? name : "Take " + String((int)clip.takes.size());
    take.file = file;
    take.start = stackAt(clip, localStartBeat, bpm);
    take.offset = sourceOffsetSeconds;
    take.length = durationSeconds;
    if (addedId)
        *addedId = take.id;
    return Result::ok();
}

template <class Clock>
static Result selectRangeImpl(Clip &clip, const String &takeId, double localStartBeat, double localEndBeat,
                              const Clock &bpm)
{
    const auto take = findTake(clip, takeId);
    if (take == clip.takes.end() || !isTempo(bpm) || !std::isfinite(localStartBeat) ||
        !std::isfinite(localEndBeat))
        return Result::fail("Select an available take and a time range.");
    // A visible boundary may have made a seconds -> beats -> seconds roundtrip through a GUI edit.
    auto existingTime = [&](double seconds)
    {
        for (const auto &r : clip.compRanges)
        {
            if (std::abs(seconds - r.start) < 1.e-10)
                return r.start;
            if (std::abs(seconds - r.end) < 1.e-10)
                return r.end;
        }
        return seconds;
    };
    const double first =
        std::max(take->start, existingTime(stackAt(clip, std::max(0., localStartBeat), bpm)));
    const double last =
        std::min(nominalEnd(*take), existingTime(stackAt(clip, std::min(clip.length, localEndBeat), bpm)));
    if (!(first < last))
        return Result::fail("The selected take has no audio in that range.");
    std::vector<CompRange> edited;
    for (const auto &r : clip.compRanges)
    {
        if (r.end <= first || r.start >= last)
            edited.push_back(r);
        else
        {
            if (r.start < first)
                edited.push_back({r.takeId, r.start, first});
            if (r.end > last)
                edited.push_back({r.takeId, last, r.end});
        }
    }
    if (take != clip.takes.begin())
        edited.push_back({takeId, first, last});
    std::sort(edited.begin(), edited.end(), [](auto &a, auto &b) { return a.start < b.start; });
    clip.compRanges.clear();
    for (auto &r : edited)
        if (!clip.compRanges.empty() && clip.compRanges.back().takeId == r.takeId &&
            clip.compRanges.back().end == r.start)
            clip.compRanges.back().end = r.end;
        else
            clip.compRanges.push_back(std::move(r));
    return Result::ok();
}

template <class Clock> static Result selectWholeImpl(Clip &clip, const String &takeId, const Clock &bpm)
{
    return selectRangeImpl(clip, takeId, 0, clip.length, bpm);
}
template <class Clock>
static Result moveBoundaryImpl(Clip &clip, double oldLocalBeat, double newLocalBeat, const Clock &bpm)
{
    const auto visible = visibleRangesImpl(clip, bpm);
    for (size_t i = 1; i < visible.size(); ++i)
    {
        const auto &left = visible[i - 1];
        const auto &right = visible[i];
        if (std::abs(right.startBeat - oldLocalBeat) > 1.e-8)
            continue;
        if (newLocalBeat == oldLocalBeat)
            return Result::ok();
        const double boundary = right.startBeat;
        const double target = std::clamp(newLocalBeat, left.startBeat, right.endBeat);
        return target < boundary ? selectRangeImpl(clip, right.takeId, target, boundary, bpm)
                                 : selectRangeImpl(clip, left.takeId, boundary, target, bpm);
    }
    return Result::fail("The take splice no longer exists.");
}

const AudioTake *activeTake(const Clip &c, double localBeat, double clock)
{
    return activeTakeImpl(c, localBeat, clock);
}
const AudioTake *activeTake(const Clip &c, double localBeat, const ConductorMap &clock)
{
    return activeTakeImpl(c, localBeat, clock);
}
std::vector<VisibleRange> visibleRanges(const Clip &c, double clock)
{
    return visibleRangesImpl(c, clock);
}
std::vector<VisibleRange> visibleRanges(const Clip &c, const ConductorMap &clock)
{
    return visibleRangesImpl(c, clock);
}
Result addTake(Clip &c, const String &name, const String &file, double localBeat, double offset,
               double length, double clock, String *id)
{
    return addTakeImpl(c, name, file, localBeat, offset, length, clock, id);
}
Result addTake(Clip &c, const String &name, const String &file, double localBeat, double offset,
               double length, const ConductorMap &clock, String *id)
{
    return addTakeImpl(c, name, file, localBeat, offset, length, clock, id);
}
Result selectRange(Clip &c, const String &id, double first, double last, double clock)
{
    return selectRangeImpl(c, id, first, last, clock);
}
Result selectRange(Clip &c, const String &id, double first, double last, const ConductorMap &clock)
{
    return selectRangeImpl(c, id, first, last, clock);
}
Result selectWhole(Clip &c, const String &id, double clock)
{
    return selectWholeImpl(c, id, clock);
}
Result selectWhole(Clip &c, const String &id, const ConductorMap &clock)
{
    return selectWholeImpl(c, id, clock);
}
Result moveBoundary(Clip &c, double from, double to, double clock)
{
    return moveBoundaryImpl(c, from, to, clock);
}
Result moveBoundary(Clip &c, double from, double to, const ConductorMap &clock)
{
    return moveBoundaryImpl(c, from, to, clock);
}

std::vector<AudioSlice> audioSlices(const Clip &clip, const std::vector<double> &fileEnds)
{
    std::vector<AudioSlice> slices;
    if (clip.takes.empty() || fileEnds.size() != clip.takes.size())
        return slices;
    std::vector<double> ends;
    double start = infinity, end = -infinity;
    for (size_t i = 0; i < clip.takes.size(); ++i)
    {
        const auto &take = clip.takes[i];
        ends.push_back(std::min(fileEnds[i], nominalEnd(take)));
        start = std::min(start, take.start);
        end = std::max(end, ends.back());
    }
    for (const auto &span : spans(clip, start, end, ends))
        if (span.take >= 0)
            slices.push_back({(size_t)span.take, span.start, span.end, {}, {}});

    const double width = std::clamp(clip.crossfadeMs, 0., 100.) * .001;
    if (width == 0 || slices.empty())
        return slices;
    // Reserve at most half of each natural segment on either side of a splice. This keeps
    // tightly edited regions from acquiring three simultaneously active sources.
    const auto natural = slices;
    const auto hasGap = [](double left, double right) {
        // The recorded extent and the comp selection are computed and saved independently.
        const auto roundoff = 4. * std::numeric_limits<double>::epsilon() * std::max(std::abs(left), std::abs(right));
        return right - left > std::max(1.e-10, roundoff);
    };
    for (size_t i = 0; i < slices.size(); ++i)
    {
        const auto &old = natural[i];
        const double oldHalf = (old.end - old.start) * .5;
        if (i == 0 || hasGap(natural[i - 1].end, old.start))
        {
            if (clip.takes[old.take].length >= 0 || i > 0)
                slices[i].fadeIn = {old.start, old.start + std::min(width, oldHalf)};
        }
        if (i + 1 == slices.size() || hasGap(old.end, natural[i + 1].start))
        {
            if (clip.takes[old.take].length >= 0 || i + 1 < slices.size())
                slices[i].fadeOut = {old.end - std::min(width, oldHalf), old.end};
            continue;
        }
        const auto &next = natural[i + 1];
        const double cut = old.end, nextHalf = (next.end - next.start) * .5;
        const double leftCap = std::clamp(cut - clip.takes[next.take].start, 0., oldHalf);
        const double rightCap = std::min(nextHalf, ends[old.take] - cut);
        double left = std::min(width * .5, leftCap);
        const double right = std::min(width - left, rightCap);
        left = std::min(width - right, leftCap);
        if (left + right > 1.e-12)
        {
            const juce::Range<double> blend(cut - left, cut + right);
            slices[i].end = blend.getEnd();
            slices[i + 1].start = blend.getStart();
            slices[i].fadeOut = slices[i + 1].fadeIn = blend;
        }
        else
        {
            // Contiguous takes without physical handles must pass through silence; crossing
            // a loop-record file boundary here would pull audio from a different performance.
            slices[i].fadeOut = {cut - std::min(width, oldHalf), cut};
            slices[i + 1].fadeIn = {next.start, next.start + std::min(width, nextHalf)};
        }
    }
    return slices;
}
} // namespace studio::comp
