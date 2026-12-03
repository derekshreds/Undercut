#include "ClipBatch.h"
#include "AutomationCurve.h"
#include "ClipGain.h"
#include "ClipGainMath.h"
#include "Elastic.h"
#include "MidiComp.h"
#include "MidiExpression.h"
#include "MidiNoteSelection.h"
#include "NoteQuantize.h"
#include "PartFit.h"
#include <array>
#include <cmath>
#include <map>

namespace studio::clipBatch
{
using namespace juce;

bool editable(const Track &track)
{
    return !track.freeze && (track.type == "audio" || track.type == "midi");
}

Selection groupMembers(const Session &session, const String &groupId)
{
    Selection result;
    if (groupId.isEmpty()) return result;
    for (const auto &track : session.tracks)
        for (const auto &clip : track.clips)
            if (clip.clipGroupId == groupId) result.insert({track.id, clip.id});
    return result;
}

namespace
{
constexpr double cutEdge = .001;
constexpr double boundaryTolerance = 1.e-10;
struct PairCount { size_t total = 0, selected = 0; };
using Pairs = std::map<String, PairCount>;

Pairs findPairs(const Track &track, const Selection &selection)
{
    Pairs pairs;
    for (const auto &clip : track.clips)
        for (const auto *fade : {&clip.gain.fadeIn, &clip.gain.fadeOut})
            if (fade->pairId.isNotEmpty())
            {
                auto &count = pairs[fade->pairId];
                ++count.total;
                count.selected += selection.count({track.id, clip.id});
            }
    return pairs;
}

struct Located
{
    size_t track, clip;
};

Result locate(const Session &session, const Selection &selection, std::vector<Located> &located, bool layoutOnly = false)
{
    for (size_t ti = 0; ti < session.tracks.size(); ++ti)
    {
        const auto &track = session.tracks[ti];
        if (!editable(track) && !(layoutOnly && (track.type == "audio" || track.type == "midi"))) continue;
        for (size_t ci = 0; ci < track.clips.size(); ++ci)
            if (selection.count({track.id, track.clips[ci].id})) located.push_back({ti, ci});
    }
    if (located.empty() || located.size() != selection.size())
        return Result::fail("A selected clip is missing or on a frozen track.");
    return Result::ok();
}

Pairs groupCounts(const Session &session, const Selection &selection)
{
    Pairs groups;
    for (const auto &track : session.tracks)
        for (const auto &clip : track.clips)
            if (clip.clipGroupId.isNotEmpty())
            {
                auto &count = groups[clip.clipGroupId];
                ++count.total;
                count.selected += selection.count({track.id, clip.id});
            }
    return groups;
}

void unlinkSeparated(Track &track, const Selection &selection)
{
    const auto pairs = findPairs(track, selection);
    for (auto &clip : track.clips)
        for (auto *fade : {&clip.gain.fadeIn, &clip.gain.fadeOut})
            if (auto pair = pairs.find(fade->pairId); pair != pairs.end() && pair->second.selected > 0 &&
                pair->second.selected < pair->second.total)
                fade->pairId.clear();
}

bool fits(double start, double end, const ConductorMap &map)
{
    return std::isfinite(start) && std::isfinite(end) && start >= 0. && end > start && end <= map.barStart(maxProjectBars);
}

Result splitClip(const Clip& clip, bool audio, double offset, const ConductorMap& map, Clip& left, Clip& right)
{
    if (audio) return clipGain::split(clip, offset, map, left, right);
    if (auto cut = midiComp::slice(clip, 0., offset, left); cut.failed()) return cut;
    if (auto cut = midiComp::slice(clip, offset, clip.length, right); cut.failed()) return cut;
    left.clipGroupId = right.clipGroupId = clip.clipGroupId;
    right.id = Uuid().toString();
    return Result::ok();
}

enum LoopPart { beforeLoop, insideLoop, afterLoop };
LoopPart loopPart(Range<double> extent, Range<double> loop)
{
    if (extent.getEnd() <= loop.getStart() + boundaryTolerance) return beforeLoop;
    if (extent.getStart() >= loop.getEnd() - boundaryTolerance) return afterLoop;
    return insideLoop;
}

void isolateFadeLinks(Track& track, const std::set<String>& affected, Range<double> loop, const ConductorMap& map)
{
    struct Link { unsigned directions = 0, parts = 0; };
    std::map<String, Link> links;
    for (auto& clip : track.clips)
        for (bool in : {false, true})
        {
            auto& fade = in ? clip.gain.fadeIn : clip.gain.fadeOut;
            if (affected.count(fade.pairId) == 0) continue;
            const auto audible = Range<double>(0., clip.length).getIntersectionWith(clipGain::fadeRange(clip, in, map));
            if (audible.isEmpty()) { fade.pairId.clear(); continue; }
            const auto span = audible + clip.beat;
            auto& link = links[fade.pairId];
            link.directions |= in ? 1u : 2u;
            if (span.getStart() < loop.getStart() - boundaryTolerance) link.parts |= 1u;
            if (loopPart(span, loop) == insideLoop) link.parts |= 2u;
            if (span.getEnd() > loop.getEnd() + boundaryTolerance) link.parts |= 4u;
        }
    for (auto& clip : track.clips)
        for (auto* fade : {&clip.gain.fadeIn, &clip.gain.fadeOut})
            if (const auto found = links.find(fade->pairId); found != links.end())
            {
                const auto& link = found->second;
                if (link.directions != 3u || (link.parts & (link.parts - 1u)) != 0)
                    fade->pairId.clear();
            }
}

using FadeIDs = std::map<std::pair<String, String>, String>;
void newFadeIDs(Clip &clip, const String &from, FadeIDs &ids)
{
    for (auto *fade : {&clip.gain.fadeIn, &clip.gain.fadeOut})
        if (fade->pairId.isNotEmpty())
        {
            auto &id = ids[{from, fade->pairId}];
            if (id.isEmpty()) id = Uuid().toString();
            fade->pairId = id;
        }
}

using Points = std::vector<Point>;
using LaneKind = Clipboard::LaneKind;
using Windows = std::vector<Range<double>>;

float faderSeed(const Track &track)
{
    return track.automation.empty() ? track.gain : track.automation.front().value;
}

Result captureAutomation(const Session &session, const std::vector<Located> &selection, Clipboard &copy,
                         std::optional<Range<double>> completeRange)
{
    std::map<size_t, Windows> perTrack;
    for (const auto location : selection)
    {
        if (completeRange)
        {
            perTrack.try_emplace(location.track, Windows{*completeRange});
            continue;
        }
        const auto &clip = session.tracks[location.track].clips[location.clip];
        perTrack[location.track].emplace_back(clip.beat, clip.beat + clip.length);
    }

    size_t total = 0;
    for (auto &[index, spans] : perTrack)
    {
        const auto &track = session.tracks[index];
        std::sort(spans.begin(), spans.end(), [](auto left, auto right) { return left.getStart() < right.getStart(); });
        Windows windows;
        for (const auto range : spans)
            if (!windows.empty() && range.getStart() <= windows.back().getEnd())
                windows.back() = windows.back().getUnionWith(range);
            else
                windows.push_back(range);
        auto add = [&](LaneKind kind, const Points &points, float initial, Interpolation shape, float limit,
                       String target = {}, const ParameterLane *parameter = nullptr) -> Result {
            if (points.empty()) return Result::ok();
            Clipboard::Lane lane{kind, track.id, std::move(target), {}, {}, {}, -1, false, {}};
            if (parameter)
            {
                lane.instance = parameter->instanceId;
                lane.parameter = parameter->parameterId;
                lane.parameterName = parameter->parameterName;
                lane.parameterIndex = parameter->parameterIndex;
                lane.discrete = parameter->discrete;
            }
            if (auto result = sectionAutomation::captureFragments(points, initial, shape, limit, windows,
                                                                  copy.span.getStart(), lane.fragments); result.failed())
                return result;
            for (const auto &part : lane.fragments) total += part.points.size();
            if (total > 1'000'000) return Result::fail("The copied automation would have too many points.");
            copy.automation.push_back(std::move(lane));
            return Result::ok();
        };
        if (auto result = add(LaneKind::volume, track.automation, faderSeed(track), Interpolation::hold, 4.f);
            result.failed()) return result;
        if (auto result = add(LaneKind::pan, track.panAutomation, automation::panToUnit(track.pan),
                              Interpolation::linear, 1.f); result.failed()) return result;
        for (const auto &send : track.sends)
        {
            if (auto result = add(LaneKind::sendGain, send.automation, send.gain, Interpolation::linear, 2.f, send.targetId);
                result.failed()) return result;
            if (auto result = add(LaneKind::sendBalance, send.balanceAutomation, automation::panToUnit(send.balance),
                                  Interpolation::linear, 1.f, send.targetId); result.failed()) return result;
        }
        for (const auto &lane : track.parameterLanes)
            if (auto result = add(LaneKind::parameter, lane.points, lane.initialValue,
                                  lane.discrete ? Interpolation::hold : Interpolation::linear, 1.f, lane.id, &lane);
                result.failed()) return result;
    }
    return Result::ok();
}

struct DestinationCurve
{
    Points *points = nullptr;
    float initial = 0.f, limit = 1.f;
    Interpolation shape = Interpolation::linear;
};

DestinationCurve resolveCurve(Track &track, const Clipboard::Lane &copied)
{
    switch (copied.kind)
    {
    case LaneKind::volume: return {&track.automation, faderSeed(track), 4.f, Interpolation::hold};
    case LaneKind::pan: return {&track.panAutomation, automation::panToUnit(track.pan)};
    case LaneKind::sendGain:
    case LaneKind::sendBalance:
        for (auto &send : track.sends)
            if (send.targetId == copied.target)
                return copied.kind == LaneKind::sendGain ? DestinationCurve{&send.automation, send.gain, 2.f}
                    : DestinationCurve{&send.balanceAutomation, automation::panToUnit(send.balance)};
        break;
    case LaneKind::parameter:
        for (auto &lane : track.parameterLanes)
            if (lane.id == copied.target && lane.instanceId == copied.instance && lane.parameterId == copied.parameter &&
                lane.parameterIndex == copied.parameterIndex && lane.parameterName == copied.parameterName &&
                lane.discrete == copied.discrete)
                return {&lane.points, lane.initialValue, 1.f, lane.discrete ? Interpolation::hold : Interpolation::linear};
        break;
    }
    return {};
}
}

void pruneSingletonGroups(Session &session)
{
    const auto groups = groupCounts(session, {});
    for (auto &track : session.tracks)
        for (auto &clip : track.clips)
            if (auto it = groups.find(clip.clipGroupId); it != groups.end() && it->second.total < 2)
                clip.clipGroupId.clear();
}

Result setGrouped(Session &session, const Selection &selection, bool grouped, bool &changed)
{
    changed = false;
    if (selection.empty() || (grouped && selection.size() < 2))
        return Result::fail("Select at least two clips to make a group.");
    std::vector<Located> located;
    if (auto result = locate(session, selection, located, true); result.failed()) return result;
    auto in = [&](Located item) -> Clip & { return session.tracks[item.track].clips[item.clip]; };
    const auto existing = in(located.front()).clipGroupId;
    if (grouped && existing.isNotEmpty() && groupMembers(session, existing) == selection)
        return Result::ok();
    const auto id = grouped ? Uuid().toString() : String{};
    for (auto item : located)
    {
        auto &clip = in(item);
        changed = changed || clip.clipGroupId != id;
        clip.clipGroupId = id;
    }
    if (changed) pruneSingletonGroups(session);
    return Result::ok();
}

bool restoreGroups(Session &session, const Session &saved)
{
    if (session.tracks.size() != saved.tracks.size()) return false;
    for (size_t i = 0; i < saved.tracks.size(); ++i)
    {
        const auto &a = session.tracks[i], &b = saved.tracks[i];
        if (a.id != b.id || a.clips.size() != b.clips.size() ||
            !std::equal(a.clips.begin(), a.clips.end(), b.clips.begin(), [](const Clip &first, const Clip &second) {
                return first.id == second.id;
            })) return false;
    }
    for (size_t i = 0; i < saved.tracks.size(); ++i)
        for (size_t n = 0; n < saved.tracks[i].clips.size(); ++n)
            session.tracks[i].clips[n].clipGroupId = saved.tracks[i].clips[n].clipGroupId;
    return true;
}

namespace
{
Result captureClips(const Session &session, const Selection &selection, Clipboard &out, bool withAutomation,
                    std::optional<Range<double>> completeRange)
{
    std::vector<Located> located;
    if (auto result = locate(session, selection, located); result.failed()) return result;
    Clipboard next;
    const auto groups = groupCounts(session, selection);
    size_t lastTrack = session.tracks.size();
    Pairs pairs;
    for (auto item : located)
    {
        const auto &track = session.tracks[item.track];
        if (item.track != lastTrack)
        {
            lastTrack = item.track;
            pairs = findPairs(track, selection);
        }
        auto copy = track.clips[item.clip];
        if (auto group = groups.find(copy.clipGroupId); group != groups.end() &&
            (group->second.total < 2 || group->second.total != group->second.selected))
            copy.clipGroupId.clear();
        for (auto *fade : {&copy.gain.fadeIn, &copy.gain.fadeOut})
            if (auto pair = pairs.find(fade->pairId); pair != pairs.end() && pair->second.selected != pair->second.total)
                fade->pairId.clear();
        const Range<double> extent(copy.beat, copy.beat + copy.length);
        next.span = next.entries.empty() ? extent : next.span.getUnionWith(extent);
        next.warped = next.warped || elastic::hasSettings(copy);
        next.entries.push_back({track.id, track.type, std::move(copy)});
    }
    if (completeRange) next.span = *completeRange;
    if (withAutomation)
        if (auto result = captureAutomation(session, located, next, completeRange); result.failed()) return result;
    out = std::move(next);
    return Result::ok();
}
}

Result capture(const Session &session, const Selection &selection, Clipboard &out, bool withAutomation)
{
    return captureClips(session, selection, out, withAutomation, {});
}

Result captureLoop(const Session &session, const Selection &selection, Range<double> loop, const ConductorMap &map,
                   Clipboard &out, bool withAutomation)
{
    auto slices = session;
    LoopIsolation edit;
    if (auto result = isolateLoop(slices, selection, loop, map, edit); result.failed()) return result;
    return captureClips(slices, edit.inside, out, withAutomation, loop);
}

bool canPasteTo(const Clipboard &source, const Track &destination)
{
    return editable(destination) && !source.entries.empty() && source.automation.empty() &&
           std::all_of(source.entries.begin(), source.entries.end(),
                       [&](const auto &item) { return item.type == destination.type; });
}

Result paste(Session &session, const Clipboard &source, double start, const ConductorMap &map, Selection &created,
             const String &destination)
{
    const double end = start + source.span.getLength();
    if (source.entries.empty() || !fits(start, end, map))
        return Result::fail("The pasted clips need to fit inside the arrangement.");
    if (destination.isNotEmpty() && !source.automation.empty())
        return Result::fail("Paste these clips and their automation on the original tracks.");
    std::map<String, Track *> tracks;
    for (auto &track : session.tracks) tracks.emplace(track.id, &track);
    if (destination.isNotEmpty())
    {
        const auto target = tracks.find(destination);
        if (target == tracks.end() || !canPasteTo(source, *target->second))
            return Result::fail("Choose an unfrozen track that accepts all the copied clips.");
    }
    for (const auto &item : source.entries)
    {
        const auto target = tracks.find(destination.isEmpty() ? item.track : destination);
        if (target == tracks.end() || !editable(*target->second) || target->second->type != item.type)
            return Result::fail("A destination track is missing or frozen. Restore or thaw it before pasting.");
    }
    std::vector<std::pair<Points *, Points>> automationUpdates;
    for (const auto &lane : source.automation)
    {
        const auto target = tracks.find(lane.track);
        if (target == tracks.end())
            return Result::fail("An automation track is unavailable. Copy the phrase again.");
        const auto curve = resolveCurve(*target->second, lane);
        if (!curve.points)
            return Result::fail("A copied automation lane or send has changed. Copy the phrase again.");
        Points updated;
        if (auto result = sectionAutomation::overlayFragments(*curve.points, curve.initial, curve.shape, curve.limit,
                                                           lane.fragments, start, updated); result.failed())
            return result;
        automationUpdates.emplace_back(curve.points, std::move(updated));
    }
    Selection pasted;
    FadeIDs pairs;
    std::map<String, String> groups;
    for (const auto &item : source.entries)
    {
        auto copy = item.clip;
        copy.id = Uuid().toString();
        if (copy.clipGroupId.isNotEmpty())
        {
            auto &newId = groups[copy.clipGroupId];
            if (newId.isEmpty()) newId = Uuid().toString();
            copy.clipGroupId = newId;
        }
        copy.beat = start + (copy.beat - source.span.getStart());
        partFit::rebindPlacement(copy);
        newFadeIDs(copy, item.track, pairs);
        const auto &target = destination.isEmpty() ? item.track : destination;
        pasted.insert({target, copy.id});
        tracks.at(target)->clips.push_back(std::move(copy));
    }
    for (auto &[curve, points] : automationUpdates) curve->swap(points);
    session.bars = std::max(session.bars, map.barsForEnd(end));
    created = std::move(pasted);
    return Result::ok();
}

Result repeat(const Session& session, const Selection& selection, int count, bool withAutomation,
              const ConductorMap& map, Session& edited, Repetition& out)
{
    out = {};
    if (count < 1 || count > maxRepeats)
        return Result::fail("Choose 1 to " + String(maxRepeats) + " copies.");
    Clipboard phrase;
    if (auto result = capture(session, selection, phrase, withAutomation); result.failed()) return result;
    if (phrase.entries.size() > 20000u / size_t(count))
        return Result::fail("This repeat would create too many clips. Choose fewer copies.");
    const auto period = phrase.span.getLength();
    const auto first = phrase.span.getEnd();
    const auto startOf = [&](int copy) { return first + copy * period; };
    const auto end = startOf(count - 1) + period;
    if (!fits(first, end, map))
        return Result::fail("The repeats would extend past the arrangement limit.");

    std::set<String> destinations;
    for (const auto& entry : phrase.entries) destinations.insert(entry.track);
    std::map<String, Windows> occupied;
    for (const auto& track : session.tracks)
        if (destinations.count(track.id) != 0)
        {
            Windows ranges;
            for (const auto& clip : track.clips)
                if (clip.beat < end && clip.beat + clip.length > first)
                    ranges.emplace_back(clip.beat, clip.beat + clip.length);
            std::sort(ranges.begin(), ranges.end(), [](auto a, auto b) { return a.getStart() < b.getStart(); });
            auto& merged = occupied[track.id];
            for (const auto range : ranges)
                if (!merged.empty() && range.getStart() <= merged.back().getEnd())
                    merged.back() = merged.back().getUnionWith(range);
                else merged.push_back(range);
        }
    for (const auto& entry : phrase.entries)
    {
        const auto& blocked = occupied.at(entry.track);
        const auto offset = entry.clip.beat - phrase.span.getStart();
        for (int copy = 0; copy < count; ++copy)
        {
            const auto begin = startOf(copy) + offset;
            const auto finish = begin + entry.clip.length;
            const auto conflict = std::upper_bound(blocked.begin(), blocked.end(), begin + boundaryTolerance,
                [](double at, auto window) { return at < window.getEnd(); });
            if (conflict != blocked.end() && conflict->getStart() < finish - boundaryTolerance)
            {
                const auto track = std::find_if(session.tracks.begin(), session.tracks.end(), [&](const auto& channel) {
                    return channel.id == entry.track;
                });
                return Result::fail("The repeats would overlap an existing clip on " + track->name + ".");
            }
        }
    }

    size_t points = 0;
    for (const auto& lane : phrase.automation)
        for (const auto& fragment : lane.fragments) points += fragment.points.size();
    if (points > 1'000'000u / size_t(count))
        return Result::fail("This repeat would create too many automation points. Choose fewer copies.");

    auto working = session;
    auto lanes = std::move(phrase.automation);
    phrase.automation.clear();
    Repetition result;
    result.prepareWarp = phrase.warped;
    result.includeAutomation = !lanes.empty();
    for (int copy = 0; copy < count; ++copy)
    {
        Selection created;
        if (auto pasted = paste(working, phrase, startOf(copy), map, created); pasted.failed()) return pasted;
        result.copies.merge(created);
    }

    std::map<String, Track*> tracks;
    for (auto& track : working.tracks) tracks.emplace(track.id, &track);
    for (const auto& lane : lanes)
    {
        const auto curve = resolveCurve(*tracks.at(lane.track), lane);
        if (!curve.points) return Result::fail("A destination automation lane is unavailable.");
        std::vector<sectionAutomation::Fragment> fragments;
        fragments.reserve(lane.fragments.size() * size_t(count));
        for (int copy = 0; copy < count; ++copy)
        {
            const auto offset = copy * period;
            for (auto fragment : lane.fragments)
            {
                const auto begin = fragment.relativeBeats.getStart() + offset;
                const auto finish = fragment.relativeBeats.getEnd() == period ? (copy + 1) * period
                                                                           : fragment.relativeBeats.getEnd() + offset;
                fragment.relativeBeats = {begin, finish};
                for (auto& point : fragment.points) point.beat += offset;
                fragment.points.front().beat = begin;
                fragment.points.back().beat = finish;
                fragments.push_back(std::move(fragment));
            }
        }
        if (auto overlay = sectionAutomation::overlayFragments(*curve.points, curve.initial, curve.shape, curve.limit,
                                                               fragments, first, *curve.points); overlay.failed())
            return overlay;
    }
    edited = std::move(working);
    out = std::move(result);
    return Result::ok();
}

Result moveToTrack(Session &session, const Selection &selection, const String &destination, Selection &moved,
                   bool &prepareWarp)
{
    const auto target = std::find_if(session.tracks.begin(), session.tracks.end(),
                                     [&](const Track &track) { return track.id == destination; });
    if (target == session.tracks.end() || !editable(*target))
        return Result::fail("Choose an unfrozen destination track.");
    std::vector<Located> located;
    if (auto validation = locate(session, selection, located); validation.failed()) return validation;
    const auto position = size_t(target - session.tracks.begin());
    if (std::any_of(located.begin(), located.end(), [&](auto item) {
            return session.tracks[item.track].type != target->type;
        })) return Result::fail("The destination track must accept all selected clips.");
    if (std::all_of(located.begin(), located.end(), [&](auto item) { return item.track == position; }))
        return Result::fail("The clips are already on this track.");
    std::set<String> identifiers;
    for (const auto &clip : target->clips) identifiers.insert(clip.id);
    for (auto item : located)
        if (item.track != position && !identifiers.insert(session.tracks[item.track].clips[item.clip].id).second)
            return Result::fail("Two clips have the same identity on this destination. Paste a copy to give it a new identity.");

    Selection result;
    FadeIDs pairs;
    size_t last = session.tracks.size();
    bool warped = false;
    for (const auto &item : located)
    {
        auto &source = session.tracks[item.track];
        auto &clip = source.clips[item.clip];
        result.insert({destination, clip.id});
        if (item.track == position) continue;
        if (last != item.track)
        {
            unlinkSeparated(source, selection);
            last = item.track;
        }
        newFadeIDs(clip, source.id, pairs);
        warped = warped || clip.elastic.enabled;
        target->clips.push_back(std::move(clip));
    }
    for (auto item = located.rbegin(); item != located.rend(); ++item)
        if (item->track != position)
        {
            auto &clips = session.tracks[item->track].clips;
            clips.erase(clips.begin() + item->clip);
        }
    moved = std::move(result);
    prepareWarp = warped;
    return Result::ok();
}

namespace
{
template<class Position>
Result moveLocated(Session& session, const Selection& selection, const std::vector<Located>& located,
                   const ConductorMap& map, Position position)
{
    double end = 0.;
    for (auto item : located)
    {
        const auto &clip = session.tracks[item.track].clips[item.clip];
        const auto start = position(clip.beat);
        if (!fits(start, start + clip.length, map))
            return Result::fail("The moved clips need to fit inside the arrangement.");
        end = std::max(end, start + clip.length);
    }
    size_t lastTrack = session.tracks.size();
    for (auto item : located)
    {
        auto &track = session.tracks[item.track];
        if (lastTrack != item.track)
        {
            lastTrack = item.track;
            unlinkSeparated(track, selection);
        }
        auto& clip = track.clips[item.clip];
        clip.beat = position(clip.beat);
        partFit::rebindPlacement(clip);
    }
    session.bars = std::max(session.bars, map.barsForEnd(end));
    return Result::ok();
}
}

Result move(Session &session, const Selection &selection, double delta, const ConductorMap &map)
{
    std::vector<Located> located;
    if (auto result = locate(session, selection, located); result.failed()) return result;
    return moveLocated(session, selection, located, map, [delta](double beat) { return beat + delta; });
}

Result moveWithAutomation(Session& session, const Selection& selection, double start, const ConductorMap& map,
                          bool& movedAutomation)
{
    std::vector<Located> located;
    if (auto result = locate(session, selection, located); result.failed()) return result;
    Clipboard material;
    for (const auto item : located)
    {
        const auto& clip = session.tracks[item.track].clips[item.clip];
        if (!fits(clip.beat, clip.beat + clip.length, map))
            return Result::fail("A selected clip has an invalid range.");
        const Range<double> span{clip.beat, clip.beat + clip.length};
        material.span = material.span.isEmpty() ? span : material.span.getUnionWith(span);
    }
    if (!fits(start, start + material.span.getLength(), map))
        return Result::fail("The moved clips need to fit inside the arrangement.");
    const auto source = material.span.getStart();
    if (start == source)
    {
        movedAutomation = false;
        return Result::ok();
    }
    if (auto result = captureAutomation(session, located, material, {}); result.failed()) return result;

    using Fragments = std::vector<sectionAutomation::Fragment>;
    std::map<String, const Fragments*> windowsByTrack;
    for (const auto& lane : material.automation)
        windowsByTrack.try_emplace(lane.track, &lane.fragments);
    auto overlaps = [](const Fragments& windows, Range<double> span) {
        const auto first = std::upper_bound(windows.begin(), windows.end(), span.getStart() + boundaryTolerance,
                                          [](double beat, const auto& fragment) {
                                              return beat < fragment.relativeBeats.getEnd();
                                          });
        return first != windows.end() && first->relativeBeats.getStart() < span.getEnd() - boundaryTolerance;
    };
    std::map<String, Track*> tracks;
    for (auto& track : session.tracks)
    {
        tracks.emplace(track.id, &track);
        const auto windows = windowsByTrack.find(track.id);
        if (windows == windowsByTrack.end()) continue;
        for (const auto& clip : track.clips)
        {
            if (selection.count({track.id, clip.id}) != 0) continue;
            const Range<double> span{clip.beat, clip.beat + clip.length};
            if (overlaps(*windows->second, span - source) || overlaps(*windows->second, span - start))
                return Result::fail("The automation move touches an unselected clip on " + track.name +
                                    ". Select it too or choose an open destination.");
        }
    }

    std::vector<std::pair<Points*, Points>> updates;
    for (const auto& lane : material.automation)
    {
        const auto curve = resolveCurve(*tracks.at(lane.track), lane);
        if (!curve.points) return Result::fail("A track automation lane changed. Open the move again.");
        Points updated;
        if (auto result = sectionAutomation::moveFragments(*curve.points, curve.initial, curve.shape, curve.limit,
                                                           lane.fragments, source, start, lane.discrete, updated);
            result.failed()) return result;
        updates.emplace_back(curve.points, std::move(updated));
    }
    if (auto result = moveLocated(session, selection, located, map, [start, source](double beat) {
            return start + (beat - source);
        }); result.failed()) return result;
    for (auto& [curve, points] : updates) curve->swap(points);
    movedAutomation = !updates.empty();
    return Result::ok();
}

Result transposeMidi(Session& session, const Selection& selection, int semitones, bool& changed)
{
    changed = false;
    if (semitones < -127 || semitones > 127)
        return Result::fail("Enter a transposition from -127 to +127 semitones.");
    if (semitones == 0) return Result::ok();

    std::vector<Located> located;
    if (auto result = locate(session, selection, located); result.failed()) return result;
    const auto fits = [semitones](int key) {
        return key >= 0 && key <= 127 && key + semitones >= 0 && key + semitones <= 127;
    };
    const auto validEvents = [&](const auto& performance) {
        return std::all_of(performance.notes.begin(), performance.notes.end(), [&](const Note& note) {
                   return fits(note.pitch);
               }) && std::all_of(performance.controls.begin(), performance.controls.end(), [&](const MidiControl& control) {
                   return control.type != MidiControlType::polyPressure || fits(control.number);
               });
    };
    for (const auto item : located)
    {
        const auto& track = session.tracks[item.track];
        if (track.type != "midi") return Result::fail("Select only MIDI clips to transpose.");
        const auto& clip = track.clips[item.clip];
        if (!validEvents(clip) || !std::all_of(clip.midiComp.takes.begin(), clip.midiComp.takes.end(), validEvents))
            return Result::fail("A note or polyphonic pressure key in " + clip.name + " would leave the MIDI range.");
    }

    const auto transpose = [semitones](auto& performance) {
        bool shifted = !performance.notes.empty();
        for (auto& note : performance.notes) note.pitch += semitones;
        for (auto& control : performance.controls)
            if (control.type == MidiControlType::polyPressure)
            {
                control.number += semitones;
                shifted = true;
            }
        return shifted;
    };
    for (const auto item : located)
    {
        auto& clip = session.tracks[item.track].clips[item.clip];
        changed |= transpose(clip);
        // Transform the cached comp and each take together so later splices retain the new key.
        for (auto& take : clip.midiComp.takes)
            if (transpose(take))
            {
                take.edited = true;
                changed = true;
            }
    }
    return Result::ok();
}

Result transposeAudio(Session& session, const Selection& selection, double semitones, bool& changed)
{
    changed = false;
    if (!std::isfinite(semitones) || std::abs(semitones) > 2. * elastic::maxPitchSemitones)
        return Result::fail("Enter a pitch change between -48 and +48 semitones.");
    if (semitones == 0.) return Result::ok();

    std::vector<Located> located;
    if (auto result = locate(session, selection, located); result.failed()) return result;
    std::vector<std::pair<Clip*, Clip>> updates;
    updates.reserve(located.size());
    for (const auto item : located)
    {
        auto& track = session.tracks[item.track];
        auto& original = track.clips[item.clip];
        if (track.type != "audio" || original.file.isEmpty())
            return Result::fail("Select only audio clips to transpose.");
        const auto pitch = original.elastic.pitchSemitones + semitones;
        if (!std::isfinite(pitch) || std::abs(pitch) > elastic::maxPitchSemitones)
            return Result::fail("The resulting pitch must stay between -24 and +24 semitones on every selected clip.");
        if (pitch == original.elastic.pitchSemitones) continue;
        auto updated = original;
        if (auto result = elastic::setPitch(updated, pitch); result.failed()) return result;
        partFit::rebindPlacement(updated);
        updates.emplace_back(&original, std::move(updated));
    }

    for (auto& [original, updated] : updates) *original = std::move(updated);
    changed = !updates.empty();
    return Result::ok();
}

Result slipAudioSources(Session& session, const Selection& selection, double seconds, const ConductorMap& map,
                       const AudioSourceBounds& sourceBounds, bool& changed, bool& prepareWarp)
{
    changed = false;
    prepareWarp = false;
    if (!std::isfinite(seconds)) return Result::fail("Enter a finite source shift in milliseconds.");
    if (seconds == 0.) return Result::ok();
    if (!sourceBounds) return Result::fail("The collected audio sources are unavailable.");

    std::vector<Located> located;
    if (auto result = locate(session, selection, located); result.failed()) return result;
    std::vector<std::pair<Clip*, Clip>> updates;
    updates.reserve(located.size());
    bool warped = false;
    for (const auto item : located)
    {
        auto& track = session.tracks[item.track];
        auto& original = track.clips[item.clip];
        if (track.type != "audio" || original.file.isEmpty())
            return Result::fail("Select only audio clips to slip their source windows.");
        const auto name = original.name.isNotEmpty() ? original.name : original.file.fromLastOccurrenceOf("/", false, false);
        Range<double> bounds;
        if (auto result = sourceBounds(original, bounds); result.failed())
            return Result::fail(name + ". " + result.getErrorMessage());
        auto updated = original;
        if (auto result = elastic::slipSource(updated, seconds, map, bounds); result.failed())
            return Result::fail(name + ". " + result.getErrorMessage());
        if (updated.offset == original.offset && updated.elastic.viewStart == original.elastic.viewStart) continue;
        warped |= elastic::hasSettings(updated);
        updates.emplace_back(&original, std::move(updated));
    }
    for (auto& [original, updated] : updates) *original = std::move(updated);
    changed = !updates.empty();
    prepareWarp = warped;
    return Result::ok();
}

Result quantizeMidi(Session& session, const Selection& selection, double strength, bool& changed)
{
    changed = false;
    if (!std::isfinite(strength) || strength <= 0. || strength > 1.)
        return Result::fail("Choose a quantize strength above 0% and up to 100%.");
    if (session.snapGrid <= 0.) return Result::fail("Set Snap to a grid before quantizing.");

    std::vector<Located> located;
    if (auto result = locate(session, selection, located); result.failed()) return result;
    std::vector<std::pair<Clip*, Clip>> updates;
    for (const auto item : located)
    {
        auto& track = session.tracks[item.track];
        if (track.type != "midi") return Result::fail("Select only MIDI clips to quantize.");
        auto& original = track.clips[item.clip];
        if (original.notes.empty()) continue;
        auto clip = original;
        std::vector<midiEdit::LinkedPressure> linked;
        if (std::any_of(clip.controls.begin(), clip.controls.end(), [](const auto& event) {
                return event.type == MidiControlType::polyPressure;
            }))
        {
            std::set<int> notes;
            for (int i = 0; i < int(clip.notes.size()); ++i) notes.emplace_hint(notes.end(), i);
            linked = midiEdit::pressureFor(clip, notes);
        }
        if (!midi::quantize(session, clip, {}, strength)) continue;
        midiEdit::followNotes(clip, linked);
        if (auto result = midiComp::commitEdits(clip, "Quantized comp"); result.failed()) return result;
        updates.emplace_back(&original, std::move(clip));
    }

    for (auto& [original, updated] : updates) *original = std::move(updated);
    changed = !updates.empty();
    return Result::ok();
}

Result crossfadeAdjacentAudio(Session& session, const Selection& selection, double width, FadeLaw law,
                              int& joined, bool& prepareWarp)
{
    joined = 0;
    prepareWarp = false;
    if (!(width > 0.) || !std::isfinite(width) || width > maxProjectQuarterNotes)
        return Result::fail("Enter a positive crossfade duration in beats.");
    std::vector<Located> located;
    if (auto result = locate(session, selection, located); result.failed()) return result;
    for (auto address : located)
        if (session.tracks[address.track].type != "audio" ||
            session.tracks[address.track].clips[address.clip].file.isEmpty())
            return Result::fail("Select adjacent audio clips to crossfade.");

    const ConductorMap map(session);
    struct Join { size_t track, outgoing, incoming; };
    std::vector<Join> joins;
    size_t previous = session.tracks.size();
    for (const auto& address : located)
    {
        if (address.track == previous) continue;
        previous = address.track;
        const auto& track = session.tracks[previous];
        std::vector<size_t> order;
        for (size_t i = 0; i < track.clips.size(); ++i) order.push_back(i);
        std::stable_sort(order.begin(), order.end(), [&](size_t a, size_t b) { return track.clips[a].beat < track.clips[b].beat; });
        for (size_t i = 1; i < order.size(); ++i)
        {
            const auto& a = track.clips[order[i - 1]];
            const auto& b = track.clips[order[i]];
            if (!selection.count({track.id, a.id}) || !selection.count({track.id, b.id})) continue;
            const auto end = a.beat + a.length;
            if (b.beat > end && map.beatToFrame(b.beat, session.renderRate) != map.beatToFrame(end, session.renderRate)) continue;
            if (!(a.beat < b.beat) || !(end < b.beat + b.length))
                return Result::fail("A selected overlap on " + track.name + " has no clear outgoing and incoming clip.");
            joins.push_back({previous, order[i - 1], order[i]});
        }
    }
    if (joins.empty()) return Result::fail("Select clips that touch or overlap on the same track.");

    auto pending = session;
    bool warped = false;
    for (const auto& join : joins)
    {
        auto& track = pending.tracks[join.track];
        const auto& a = track.clips[join.outgoing];
        const auto& b = track.clips[join.incoming];
        if (a.gain.bypassed || b.gain.bypassed)
            return Result::fail("Enable clip gain before crossfading on " + track.name + ".");
        const auto& oldOut = a.gain.fadeOut.pairId;
        const auto& oldIn = b.gain.fadeIn.pairId;
        if (oldOut != oldIn || (oldOut.isNotEmpty() && findPairs(track, selection).at(oldOut).total != 2))
            return Result::fail("A clip edge on " + track.name + " already belongs to another crossfade.");
        warped |= elastic::hasSettings(a) || elastic::hasSettings(b);
        if (auto result = clipGain::crossfade(pending, int(join.track), int(join.outgoing), int(join.incoming), width, law);
            result.failed()) return Result::fail(track.name + " / " + result.getErrorMessage());
        const auto fade = clipGain::fadeRange(a, false, map) + a.beat;
        for (size_t i = 0; i < track.clips.size(); ++i)
        {
            if (i == join.outgoing || i == join.incoming) continue;
            const auto& clip = track.clips[i];
            if (std::min(fade.getEnd(), clip.beat + clip.length) - std::max(fade.getStart(), clip.beat) > boundaryTolerance)
                return Result::fail("A third clip overlaps the crossfade on " + track.name + ".");
        }
    }
    session = std::move(pending);
    joined = int(joins.size());
    prepareWarp = warped;
    return Result::ok();
}

Result joinMidi(Session& session, const Selection& selection, Selection& joined)
{
    std::vector<Located> located;
    if (auto result = locate(session, selection, located); result.failed()) return result;
    std::map<size_t, std::vector<size_t>> perTrack;
    for (auto item : located)
    {
        if (session.tracks[item.track].type != "midi") return Result::fail("Select only MIDI clips to join.");
        perTrack[item.track].push_back(item.clip);
    }

    std::map<size_t, std::vector<Clip>> prepared;
    Selection after;
    for (const auto& [channel, indices] : perTrack)
    {
        const auto& track = session.tracks[channel];
        if (indices.size() == 1)
        {
            after.insert({track.id, track.clips[indices.front()].id});
            continue;
        }

        std::vector<Clip> consecutive;
        std::vector<Range<double>> windows;
        consecutive.reserve(indices.size());
        windows.reserve(indices.size());
        const auto group = track.clips[indices.front()].clipGroupId;
        for (auto index : indices)
        {
            const auto& clip = track.clips[index];
            if (clip.clipGroupId != group) return Result::fail("Ungroup the clips before joining across clip groups.");
            consecutive.push_back(clip);
            windows.emplace_back(clip.beat, clip.beat + clip.length);
        }
        std::sort(windows.begin(), windows.end(), [](auto a, auto b) { return a.getStart() < b.getStart(); });
        if (std::adjacent_find(windows.begin(), windows.end(), [](auto a, auto b) { return a.intersects(b); }) != windows.end())
            return Result::fail("Join MIDI clips that do not overlap on the same track.");
        const Range<double> span(windows.front().getStart(), windows.back().getEnd());
        for (const auto& clip : track.clips)
            if (span.intersects({clip.beat, clip.beat + clip.length}) && selection.count({track.id, clip.id}) == 0)
                return Result::fail("Select every MIDI clip inside the join range on " + track.name + ".");

        Clip combined;
        if (auto result = midiComp::join(consecutive, combined); result.failed()) return result;
        after.insert({track.id, combined.id});
        auto& clips = prepared[channel];
        clips.reserve(track.clips.size() - indices.size() + 1);
        size_t index = 0;
        for (size_t i = 0; i < track.clips.size(); ++i)
        {
            if (index < indices.size() && i == indices[index])
            {
                if (index == 0) clips.push_back(std::move(combined));
                ++index;
            }
            else clips.push_back(track.clips[i]);
        }

        MidiTimeline before, joinedTimeline;
        before.build(track.clips);
        joinedTimeline.build(clips);
        const auto sameEvent = [](const auto& a, const auto& b) {
            const auto bytes = a.message.getRawDataSize();
            const auto* data = a.message.getRawData();
            return std::abs(a.beat - b.beat) <= boundaryTolerance && bytes == b.message.getRawDataSize() &&
                   std::equal(data, data + bytes, b.message.getRawData());
        };
        if (!std::equal(before.events().begin(), before.events().end(), joinedTimeline.events().begin(),
                        joinedTimeline.events().end(), sameEvent))
            return Result::fail("The MIDI expression at a clip edge would change. Keep these clips separate.");
    }

    if (prepared.empty()) return Result::fail("Select at least two MIDI clips on a track.");
    for (auto& [channel, clips] : prepared) session.tracks[channel].clips.swap(clips);
    pruneSingletonGroups(session);
    joined = std::move(after);
    return Result::ok();
}

Result split(Session &session, const Selection &selection, double beat, const ConductorMap &map, Split &out)
{
    if (!std::isfinite(beat) || beat < 0. || beat > map.barStart(maxProjectBars))
        return Result::fail("Choose a split point inside the arrangement.");
    std::vector<Located> located;
    if (auto result = locate(session, selection, located); result.failed()) return result;
    const auto counts = groupCounts(session, selection);
    struct Piece { Located from; Clip left, right; };
    std::vector<Piece> pieces;
    std::map<String, String> rightGroup;
    Split result;
    for (auto addressed : located)
    {
        const auto &track = session.tracks[addressed.track];
        const auto &clip = track.clips[addressed.clip];
        const auto offset = beat - clip.beat;
        if (offset <= cutEdge)
        {
            result.right.insert({track.id, clip.id});
            continue;
        }
        if (offset >= clip.length - cutEdge) continue;

        Piece piece{addressed, {}, {}};
        if (auto cut = splitClip(clip, track.type == "audio", offset, map, piece.left, piece.right); cut.failed()) return cut;
        result.prepareWarp = result.prepareWarp || (track.type == "audio" && clip.elastic.enabled);
        if (auto group = counts.find(clip.clipGroupId); group != counts.end() && group->second.total > 1 &&
            group->second.total == group->second.selected && rightGroup.count(clip.clipGroupId) == 0)
            rightGroup.emplace(clip.clipGroupId, Uuid().toString());
        const Address right{track.id, piece.right.id};
        result.splitClips.emplace(Address{track.id, clip.id}, right);
        result.right.insert(right);
        pieces.push_back(std::move(piece));
    }
    if (pieces.empty()) return Result::fail("Choose a position inside a selected clip.");

    // Insert each right half beside its source so overlapping voices and fades keep their order.
    for (auto it = pieces.rbegin(); it != pieces.rend(); ++it)
    {
        auto &clips = session.tracks[it->from.track].clips;
        clips[it->from.clip] = std::move(it->left);
        clips.insert(clips.begin() + it->from.clip + 1, std::move(it->right));
    }
    for (auto &track : session.tracks)
        for (auto &clip : track.clips)
            if (auto copy = rightGroup.find(clip.clipGroupId); copy != rightGroup.end() &&
                result.right.count({track.id, clip.id}) != 0)
                clip.clipGroupId = copy->second;
    pruneSingletonGroups(session);
    out = std::move(result);
    return Result::ok();
}

Result isolateLoop(Session& session, const Selection& selection, Range<double> loop, const ConductorMap& map,
                   LoopIsolation& out)
{
    if (!fits(loop.getStart(), loop.getEnd(), map)) return Result::fail("Choose a valid loop range.");
    std::vector<Located> located;
    if (auto result = locate(session, selection, located); result.failed()) return result;
    const auto groupTotals = groupCounts(session, selection);
    struct Piece { Clip clip; LoopPart part; };
    struct Plan { Located location; std::vector<Piece> pieces; };
    struct Group { std::array<int, 3> counts{}; std::array<String, 3> ids; };
    std::map<String, Group> groups;
    std::map<size_t, std::set<String>> fadeLinks;
    std::vector<Plan> plans;
    plans.reserve(located.size());
    LoopIsolation result;

    for (const auto address : located)
    {
        const auto& track = session.tracks[address.track];
        const auto& original = track.clips[address.clip];
        auto& plan = plans.emplace_back(Plan{address, {}});
        Clip remaining = original;
        const auto append = [&](Clip piece) {
            const auto part = loopPart({piece.beat, piece.beat + piece.length}, loop);
            if (part == insideLoop)
            {
                const Address member{track.id, piece.id};
                result.inside.insert(member);
                result.isolatedClips.emplace(Address{track.id, original.id}, member);
            }
            if (piece.clipGroupId.isNotEmpty()) ++groups[piece.clipGroupId].counts[part];
            plan.pieces.push_back({std::move(piece), part});
        };
        for (const auto boundary : {loop.getStart(), loop.getEnd()})
        {
            const auto offset = boundary - remaining.beat;
            const auto tail = remaining.length - offset;
            if (offset <= boundaryTolerance || tail <= boundaryTolerance) continue;
            if (offset <= cutEdge || tail <= cutEdge)
                return Result::fail("A loop boundary is too close to a clip edge.");
            Clip left, right;
            if (auto cut = splitClip(remaining, track.type == "audio", offset, map, left, right); cut.failed()) return cut;
            append(std::move(left));
            remaining = std::move(right);
        }
        append(std::move(remaining));
        if (plan.pieces.size() == 1) continue;
        result.changed = true;
        result.prepareWarp |= track.type == "audio" && elastic::hasSettings(original);
        for (const auto* fade : {&original.gain.fadeIn, &original.gain.fadeOut})
            if (fade->pairId.isNotEmpty()) fadeLinks[address.track].insert(fade->pairId);
    }
    if (result.inside.empty()) return Result::fail("No selected clips overlap the loop.");

    for (auto& [id, group] : groups)
    {
        group.ids.fill(id);
        if (group.counts[insideLoop] == 0) continue;
        const auto totals = groupTotals.at(id);
        if (totals.total != totals.selected)
            return Result::fail("Select every clip in the affected group before isolating the loop.");
        if (group.counts[beforeLoop] == 0 && group.counts[afterLoop] == 0) continue;
        result.changed = true;
        bool available = true;
        for (size_t part = 0; part < group.counts.size(); ++part)
        {
            if (group.counts[part] < 2) { group.ids[part].clear(); continue; }
            if (!available) group.ids[part] = Uuid().toString();
            available = false;
        }
    }

    if (result.changed)
    {
        for (auto plan = plans.rbegin(); plan != plans.rend(); ++plan)
        {
            auto& clips = session.tracks[plan->location.track].clips;
            auto slot = clips.begin() + plan->location.clip;
            for (auto& piece : plan->pieces)
                if (const auto group = groups.find(piece.clip.clipGroupId); group != groups.end())
                    piece.clip.clipGroupId = group->second.ids[piece.part];
            *slot = std::move(plan->pieces.front().clip);
            for (auto part = plan->pieces.begin() + 1; part != plan->pieces.end(); ++part)
                slot = clips.insert(slot + 1, std::move(part->clip));
        }
        for (const auto& [track, links] : fadeLinks)
            isolateFadeLinks(session.tracks[track], links, loop, map);
    }
    out = std::move(result);
    return Result::ok();
}

Result trim(Session &session, const Selection &selection, double beat, TrimEdge edge,
            const ConductorMap &map, bool &prepareWarp)
{
    if (!std::isfinite(beat) || beat < 0. || beat > map.barStart(maxProjectBars))
        return Result::fail("Choose a trim point inside the arrangement.");
    std::vector<Located> located;
    if (auto result = locate(session, selection, located); result.failed()) return result;

    struct Trimmed { Located from; Clip clip; };
    std::vector<Trimmed> trimmed;
    std::map<size_t, std::set<String>> detachedFades;
    bool warped = false;
    const bool trimStart = edge == TrimEdge::start;
    for (auto address : located)
    {
        const auto &track = session.tracks[address.track];
        const auto &clip = track.clips[address.clip];
        const auto cut = beat - clip.beat;
        if (cut <= cutEdge || cut >= clip.length - cutEdge) continue;

        Trimmed edit{address, {}};
        if (track.type == "midi")
        {
            const auto first = trimStart ? cut : 0.;
            const auto last = trimStart ? clip.length : cut;
            if (auto result = midiComp::slice(clip, first, last, edit.clip); result.failed()) return result;
        }
        else
        {
            edit.clip = clip;
            if (trimStart)
            {
                if (auto result = elastic::trimLeft(edit.clip, cut, map); result.failed()) return result;
            }
            else
            {
                edit.clip.length = cut;
                if (auto result = elastic::validate(edit.clip); result.failed()) return result;
            }
            warped |= elastic::hasSettings(edit.clip);
            const auto fadeCut = clip.gain.viewStart + cut;
            const Range<double> removed = trimStart ? Range<double>{clip.gain.viewStart, fadeCut}
                : Range<double>{fadeCut, clip.gain.viewStart + clip.length};
            for (const auto* fade : {&clip.gain.fadeIn, &clip.gain.fadeOut})
                if (fade->pairId.isNotEmpty() && removed.intersects({fade->start, fade->end}))
                    detachedFades[address.track].insert(fade->pairId);
        }
        edit.clip.id = clip.id;
        edit.clip.clipGroupId = clip.clipGroupId;
        trimmed.push_back(std::move(edit));
    }
    if (trimmed.empty()) return Result::fail("Put the playhead inside a selected clip.");

    for (auto& edit : trimmed)
        session.tracks[edit.from.track].clips[edit.from.clip] = std::move(edit.clip);
    for (const auto& [track, links] : detachedFades)
        for (auto& clip : session.tracks[track].clips)
            for (auto* fade : {&clip.gain.fadeIn, &clip.gain.fadeOut})
                if (links.count(fade->pairId) != 0)
                    fade->pairId.clear();
    prepareWarp = warped;
    return Result::ok();
}

Result adjustAudioGain(Session& session, const Selection& selection, double decibels, bool& changed)
{
    changed = false;
    if (!std::isfinite(decibels)) return Result::fail("Enter a finite clip gain adjustment in dB.");
    std::vector<Located> located;
    if (auto found = locate(session, selection, located); found.failed()) return found;
    std::vector<float> trims;
    trims.reserve(located.size());
    for (const auto address : located)
    {
        const auto& track = session.tracks[address.track];
        const auto& clip = track.clips[address.clip];
        if (track.type != "audio" || clip.file.isEmpty() || !clip.midiComp.takes.empty())
            return Result::fail("Select audio clips with collected sources.");
        const double next = clip.gain.trimDb + decibels;
        if (next < clipGain::minDb || next > clipGain::maxDb || !std::isfinite(next))
            return Result::fail("The adjustment must keep every selected clip between -96 and +24 dB.");
        trims.push_back(float(next));
    }
    for (size_t i = 0; i < located.size(); ++i)
    {
        const auto address = located[i];
        auto& trim = session.tracks[address.track].clips[address.clip].gain.trimDb;
        changed |= trim != trims[i];
        trim = trims[i];
    }
    return Result::ok();
}

Result erase(Session &session, const Selection &selection)
{
    std::vector<Located> located;
    if (auto result = locate(session, selection, located); result.failed()) return result;
    size_t lastTrack = session.tracks.size();
    for (auto item = located.rbegin(); item != located.rend(); ++item)
    {
        auto &track = session.tracks[item->track];
        if (lastTrack != item->track)
        {
            lastTrack = item->track;
            unlinkSeparated(track, selection);
        }
        track.clips.erase(track.clips.begin() + item->clip);
    }
    pruneSingletonGroups(session);
    return Result::ok();
}
}
