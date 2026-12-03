#include "SectionEdit.h"
#include "ClipBatch.h"
#include "Conductor.h"
#include "Elastic.h"
#include "MidiComp.h"
#include "MidiExpression.h"
#include "PartFit.h"
#include "SectionAutomation.h"
#include "SectionMarkers.h"
#include "Timeline.h"
#include <algorithm>
#include <cmath>
#include <map>
#include <optional>
#include <set>

namespace studio
{
namespace
{
using namespace juce;
using Span = sectionAutomation::Span;
using Bounds = Range<double>;
double destinationEnd(const Span &s) { return s.destinationStart + (s.sourceEnd - s.sourceStart); }
bool closeBeat(double a, double b)
{
    return std::abs(a - b) <=
           1.e-11 + 8 * std::numeric_limits<double>::epsilon() * std::max(std::abs(a), std::abs(b));
}
struct Playlist
{
    std::vector<Span> runs;
    std::vector<SongSection> markers;
    double end = 0;
    bool keepGroupIds = false;
    bool rebindFits = false;
    std::optional<double> repeatSourceOut;
};
Result plan(const Session &source, const std::vector<String> &order, double sourceEnd, Playlist &list)
{
    if (order.empty())
        return Result::fail("Choose at least one section.");
    if (order.size() > sectionMarkers::maxSections)
        return Result::fail("This version would exceed the project's section-marker limit.");
    std::map<String, size_t> lookup;
    for (size_t i = 0; i < source.sections.size(); ++i)
        lookup.emplace(source.sections[i].id, i);
    std::set<String> used;
    for (const auto &id : order)
    {
        auto found = lookup.find(id);
        if (found == lookup.end())
            return Result::fail("The running order refers to a section that is no longer in this project.");
        const size_t index = found->second;
        const auto &original = source.sections[index];
        double last = index + 1 < source.sections.size() ? source.sections[index + 1].beat : sourceEnd;
        auto marker = original;
        if (!used.insert(id).second)
            marker.id = Uuid().toString();
        marker.beat = list.end;
        list.markers.push_back(std::move(marker));
        if (!list.runs.empty() && list.runs.back().sourceEnd == original.beat)
            list.runs.back().sourceEnd = last;
        else
            list.runs.push_back({original.beat, last, list.end});
        list.end = destinationEnd(list.runs.back());
        if (!std::isfinite(list.end) || list.end > maxProjectQuarterNotes || !(list.end > list.markers.back().beat))
            return Result::fail("The requested order exceeds the supported musical timeline.");
    }
    return Result::ok();
}

void tempoMap(const Session &source, const ConductorMap &clock, const Playlist &list, Session &result)
{
    result.tempos.clear();
    result.bpm = clock.tempoAt(list.runs.front().sourceStart);
    double leftBpm = result.bpm;
    for (const auto &span : list.runs)
    {
        const double bpm = clock.tempoAt(span.sourceStart);
        const bool ramp = clock.isRampingAt(span.sourceStart);
        const bool arrives = !result.tempos.empty() && result.tempos.back().rampToNext;
        if (ramp || arrives || leftBpm != bpm)
            result.tempos.push_back({span.destinationStart, bpm, ramp, arrives && leftBpm != bpm ? leftBpm : 0.});
        auto p = std::upper_bound(source.tempos.begin(), source.tempos.end(), span.sourceStart,
                                  [](double b, const auto &t) { return b < t.beat; });
        for (; p != source.tempos.end() && p->beat < span.sourceEnd; ++p)
        {
            auto moved = *p;
            moved.beat = span.destinationStart + (p->beat - span.sourceStart);
            result.tempos.push_back(moved);
        }
        leftBpm = clock.tempoBefore(span.sourceEnd);
    }
    if (!result.tempos.empty() && result.tempos.back().rampToNext)
    {
        const double right = clock.tempoAt(list.runs.back().sourceEnd);
        result.tempos.push_back({list.end, right, false, leftBpm == right ? 0. : leftBpm});
    }
}
Result meterMap(const ConductorMap &clock, const Playlist &list, Session &result)
{
    result.meters.clear();
    double previousLength = 0.;
    MeterEvent prior;
    int bars = 0;
    for (const auto &span : list.runs)
        for (double at = span.sourceStart; at < span.sourceEnd;)
        {
            if (bars >= maxProjectBars)
                return Result::fail("The requested order exceeds the project's bar limit.");
            int bar = clock.barAt(at);
            double next = clock.barStart(bar + 1);
            if (!(next > at))
                next = clock.barStart(bar + 2);
            const double stop = std::min(next, span.sourceEnd);
            if (!(stop > at))
                return Result::fail("A source measure has no representable duration.");
            const auto meter = clock.meterAt(at);
            if (!bars)
            {
                result.initialNumerator = meter.numerator;
                result.initialDenominator = meter.denominator;
            }
            else
            {
                const bool partial = !closeBeat(previousLength, 4. * prior.numerator / prior.denominator);
                if (partial || meter.numerator != prior.numerator || meter.denominator != prior.denominator)
                    result.meters.push_back(
                        {bars, meter.numerator, meter.denominator, partial ? previousLength : 0.});
            }
            previousLength = stop - at;
            prior = meter;
            at = stop;
            ++bars;
        }
    if (!closeBeat(previousLength, 4. * prior.numerator / prior.denominator))
    {
        if (bars >= maxProjectBars)
            return Result::fail("The final partial measure exceeds the conductor's bar limit.");
        result.meters.push_back({bars, prior.numerator, prior.denominator, previousLength});
    }
    result.bars = bars;
    return validateConductor(result);
}
struct Regions
{
    std::vector<const Clip *> sorted;
    std::vector<double> endThrough;
    explicit Regions(const Track &t)
    {
        for (const auto &c : t.clips)
            sorted.push_back(&c);
        std::stable_sort(sorted.begin(), sorted.end(), [](auto a, auto b) { return a->beat < b->beat; });
        double last = 0;
        for (const auto *c : sorted)
        {
            last = std::max(last, c->beat + c->length);
            endThrough.push_back(last);
        }
    }
};
Result slice(const Clip &original, bool midi, double first, double last, const ConductorMap &clock, Clip &result)
{
    if (first == 0 && last == original.length)
    {
        result = original;
        return Result::ok();
    }
    if (midi)
        return midiComp::slice(original, first, last, result);
    result = original;
    if (first > 0)
        if (auto r = elastic::trimLeft(result, first, clock); r.failed())
            return r;
    result.length = last - first;
    return elastic::validate(result);
}
void pairFades(std::vector<Clip> &clips, size_t first, std::set<String> &used)
{
    struct Pair
    {
        bool incoming = false, outgoing = false;
        String replacement;
    };
    std::map<String, Pair> pairs;
    for (size_t i = first; i < clips.size(); ++i)
    {
        const auto &g = clips[i].gain;
        if (g.fadeIn.pairId.isNotEmpty())
            pairs[g.fadeIn.pairId].incoming = true;
        if (g.fadeOut.pairId.isNotEmpty())
            pairs[g.fadeOut.pairId].outgoing = true;
    }
    for (auto &[id, p] : pairs)
        if (p.incoming && p.outgoing)
            p.replacement = used.insert(id).second ? id : Uuid().toString();
    for (size_t i = first; i < clips.size(); ++i)
        for (auto *f : {&clips[i].gain.fadeIn, &clips[i].gain.fadeOut})
            if (f->pairId.isNotEmpty())
                f->pairId = pairs.at(f->pairId).replacement;
}
using ControlKey = std::tuple<MidiControlType, int, int>;
ControlKey key(const MidiControl &c) { return {c.type, c.channel, c.number}; }
bool protocol(const MidiControl &c)
{
    return c.type == MidiControlType::cc &&
           (c.number == 6 || c.number == 38 || (c.number >= 96 && c.number <= 101));
}
struct Controls
{
    std::map<ControlKey, int> simple;
    std::vector<std::pair<ControlKey, int>> protocolState;
    explicit Controls(const std::vector<MidiControl> &values)
    {
        for (const auto &c : values)
            if (protocol(c))
                protocolState.emplace_back(key(c), c.value);
            else
                simple[key(c)] = c.value;
    }
    int value(const ControlKey &k) const
    {
        auto i = simple.find(k);
        return i == simple.end() ? defaultMidiValue(std::get<0>(k), std::get<2>(k)) : i->second;
    }
};
Result boundaryPerformance(const Track &source, const MidiTimeline &original, const Span &span,
                           const std::vector<const Clip *> &overlaps, size_t first, bool spliceAfter, Track &target)
{
    const auto length = span.sourceEnd - span.sourceStart;
    Clip correction;
    correction.beat = span.destinationStart;
    correction.length = length;
    correction.name = "Section expression";
    if (span.sourceStart > 0.)
    {
        // A pedal/controller may live in a different overlapping region from its notes. Compare the
        // original track's compiled state with the copied regions, retaining their editable source takes.
        std::vector<Clip> published;
        std::vector<double> probes{span.sourceStart};
        for (size_t k = first; k < target.clips.size(); ++k)
        {
            const auto &c = target.clips[k];
            Clip p;
            p.beat = c.beat - span.destinationStart;
            p.length = c.length;
            p.notes = c.notes;
            p.controls = c.controls;
            published.push_back(std::move(p));
        }
        for (const auto *c : overlaps)
            if (c->beat < span.sourceStart && !c->controls.empty() && c->beat + c->length < span.sourceEnd)
                probes.push_back(c->beat + c->length);
        MidiTimeline local;
        local.build(published);
        std::set<ControlKey> repair;
        for (double at : probes)
        {
            const double delta = std::min(1.e-8, (span.sourceEnd - at) * .5);
            Controls old(original.controlsBefore(at + delta, false)),
                now(local.controlsBefore((at - span.sourceStart) + delta, false));
            if (old.protocolState != now.protocolState)
                return Result::fail(
                    "The cut in " + source.name +
                    " separates overlapping MIDI parameter selectors. Move it to a common phrase boundary.");
            auto inspect = [&](const auto &state)
            {
                for (const auto &[k, value] : state)
                    if (old.value(k) != now.value(k))
                        repair.insert(k);
            };
            inspect(old.simple);
            inspect(now.simple);
        }
        Controls head(original.controlsBefore(span.sourceStart, false));
        for (const auto &k : repair)
        {
            const auto [type, ch, no] = k;
            if (type == MidiControlType::cc && (no == 64 || no == 66))
                return Result::fail("The cut in " + source.name +
                                    " separates overlapping pedal owners. Move it to a common phrase boundary.");
            correction.controls.push_back({type, ch, no, head.value(k), 0.});
        }
        if (!repair.empty())
        {
            const auto &events = original.events();
            auto e = std::lower_bound(events.begin(), events.end(), span.sourceStart,
                                      [](const auto &event, double at) { return event.beat < at; });
            for (; e != events.end() && e->beat < span.sourceEnd; ++e)
                if (auto c = readMidiControl(e->message, e->beat - span.sourceStart); c && repair.count(key(*c)))
                    correction.controls.push_back(*c);
        }
        struct HeadNote
        {
            size_t clip, note;
            bool matched = false;
        };
        std::vector<HeadNote> heads;
        for (size_t i = first; i < target.clips.size(); ++i)
            if (target.clips[i].beat == span.destinationStart)
                for (size_t j = 0; j < target.clips[i].notes.size(); ++j)
                    if (target.clips[i].notes[j].beat == 0.)
                        heads.push_back({i, j});
        std::set<size_t> changed;
        for (const auto &n : original.notesInRange(span.sourceStart, span.sourceEnd))
        {
            if (n.beat != 0.)
                continue;
            auto match = [&](const HeadNote &h)
            {
                const auto &at = target.clips[h.clip].notes[h.note];
                return !h.matched && at.pitch == n.pitch && at.channel == n.channel && at.velocity == n.velocity &&
                       at.releaseVelocity == n.releaseVelocity && at.pedalCarry == n.pedalCarry;
            };
            auto h = std::find_if(
                heads.begin(), heads.end(), [&](const auto &v)
                { return match(v) && target.clips[v.clip].notes[v.note].sostenutoCapture == n.sostenutoCapture; });
            if (h == heads.end())
                h = std::find_if(heads.begin(), heads.end(), match);
            if (h == heads.end())
            {
                if (n.pedalCarry)
                    correction.notes.push_back(n);
                continue;
            }
            h->matched = true;
            auto &note = target.clips[h->clip].notes[h->note];
            if (note.sostenutoCapture != n.sostenutoCapture)
            {
                note.sostenutoCapture = n.sostenutoCapture;
                changed.insert(h->clip);
            }
        }
        // A different region may also have released a pedal or sent all-sound-off. Drop only
        // synthetic held voices whose source track no longer had them when this section began.
        for (auto i = heads.rbegin(); i != heads.rend(); ++i)
            if (!i->matched)
            {
                auto &clip = target.clips[i->clip];
                if (clip.notes[i->note].pedalCarry)
                {
                    clip.notes.erase(clip.notes.begin() + std::ptrdiff_t(i->note));
                    changed.insert(i->clip);
                }
            }
        for (auto index : changed)
            if (!target.clips[index].midiComp.takes.empty())
                if (auto r = midiComp::commitEdits(target.clips[index], "Section entry"); r.failed())
                    return r;
    }
    if (spliceAfter)
    {
        // Handing an already-down pedal to a different source passage must release the previous
        // passage's latched voices before the new source's own chase is played on this same beat.
        for (auto c : original.controlsBefore(span.sourceEnd, true))
            if (c.type == MidiControlType::cc && (c.number == 64 || c.number == 66))
            {
                c.beat = length;
                correction.controls.push_back(c);
            }
    }
    if (!correction.controls.empty() || !correction.notes.empty())
        target.clips.push_back(std::move(correction));
    return Result::ok();
}
using GroupCopies = std::vector<std::map<String, String>>;
Result placeTrack(const Track &original, const ConductorMap &clock, const Playlist &list, Track &target,
                  GroupCopies &groupCopies)
{
    Regions index(original);
    std::set<String> ids, fadeIds;
    target.clips.clear();
    const bool expression =
        original.type == "midi" && std::any_of(original.clips.begin(), original.clips.end(),
                                               [](const auto &clip) { return !clip.controls.empty(); });
    MidiTimeline performance;
    if (expression)
        performance.build(original.clips);
    for (const auto &span : list.runs)
    {
        auto &groups = groupCopies[size_t(&span - list.runs.data())];
        auto first = std::upper_bound(index.endThrough.begin(), index.endThrough.end(), span.sourceStart);
        size_t before = target.clips.size();
        // Clip insertion order breaks ties in MIDI ownership and audio summing. Preserve the source track's
        // relative order even when a preceding clip is already sounding at the head of this passage.
        std::vector<const Clip *> overlaps;
        for (size_t i = size_t(first - index.endThrough.begin());
             i < index.sorted.size() && index.sorted[i]->beat < span.sourceEnd; ++i)
            if (index.sorted[i]->beat + index.sorted[i]->length > span.sourceStart)
                overlaps.push_back(index.sorted[i]);
        std::sort(overlaps.begin(), overlaps.end());
        for (auto *c : overlaps)
        {
            const double a = std::max(span.sourceStart, c->beat), b = std::min(span.sourceEnd, c->beat + c->length);
            if (!(b > a))
                continue;
            Clip next;
            const double begin = a == c->beat ? 0. : a - c->beat,
                         end = b == c->beat + c->length ? c->length : b - c->beat;
            if (auto r = slice(*c, original.type == "midi", begin, end, clock, next); r.failed())
                return r;
            next.beat = span.destinationStart + (a - span.sourceStart);
            next.id = ids.insert(c->id).second ? c->id : Uuid().toString();
            if (list.rebindFits) partFit::rebindPlacement(next);
            if (c->clipGroupId.isNotEmpty())
            {
                const bool copiedLoop = list.repeatSourceOut && &span != &list.runs.front() && a < *list.repeatSourceOut;
                if (list.repeatSourceOut && !copiedLoop)
                    next.clipGroupId = c->clipGroupId;
                else
                {
                    auto &copy = groups[c->clipGroupId];
                    if (copy.isEmpty()) copy = Uuid().toString();
                    next.clipGroupId = copy;
                }
            }
            target.clips.push_back(std::move(next));
        }
        if (original.type == "audio")
            pairFades(target.clips, before, fadeIds);
        if (expression)
            if (auto r = boundaryPerformance(original, performance, span, overlaps, before,
                                             &span != &list.runs.back(), target);
                r.failed())
                return r;
    }
    return Result::ok();
}
struct MappedRange
{
    Bounds destination;
    bool complete = false;
};
std::vector<MappedRange> mapped(const Playlist &list, Bounds source)
{
    std::vector<MappedRange> pieces;
    for (auto &s : list.runs)
    {
        const auto cut = source.getIntersectionWith({s.sourceStart, s.sourceEnd});
        if (cut.isEmpty())
            continue;
        Bounds r{s.destinationStart + (cut.getStart() - s.sourceStart),
                 s.destinationStart + (cut.getEnd() - s.sourceStart)};
        pieces.push_back({r, cut == source});
    }
    return pieces;
}
void ranges(const Session &source, const ConductorMap &clock, const Playlist &list, Session &edited)
{
    const auto song = mapped(list, timeline::bounds(source, false, clock));
    edited.songStart = song.empty() ? 0. : song.front().destination.getStart();
    const auto songEnd = song.empty() ? list.end : song.back().destination.getEnd();
    edited.songEnd = (source.songEnd < 0 && closeBeat(songEnd, list.end)) || song.empty() ? -1. : songEnd;
    const auto loopBounds = timeline::bounds(source, true, clock);
    if (source.loopStart == 0 && (source.loopEnd < 0 || closeBeat(source.loopEnd, clock.barStart(source.bars))))
    {
        edited.loopStart = 0;
        edited.loopEnd = source.loopEnd < 0 ? -1. : list.end;
        return;
    }
    const auto parts = mapped(list, loopBounds);
    Bounds best;
    for (const auto &piece : parts)
    {
        if (piece.complete)
        {
            best = piece.destination;
            break;
        }
        if (piece.destination.getLength() > best.getLength())
            best = piece.destination;
    }
    if (best.isEmpty())
    {
        edited.loopEnabled = false;
        edited.loopStart = 0;
        edited.loopEnd = -1;
    }
    else
    {
        edited.loopStart = best.getStart();
        edited.loopEnd = source.loopEnd < 0 && closeBeat(best.getEnd(), list.end) ? -1. : best.getEnd();
    }
}

Result applyPlaylist(const Session &source, const ConductorMap &clock, Playlist list, Session &output,
                     FrozenSectionPolicy policy)
{
    const bool frozen = std::any_of(source.tracks.begin(), source.tracks.end(), [](const auto &track) { return track.freeze.has_value(); });
    if (policy == FrozenSectionPolicy::requireThawed && frozen)
        return Result::fail("Thaw the frozen tracks before editing time, or choose to thaw only the new version.");
    auto next = source;
    next.sections = std::move(list.markers);
    next.sectionOrders.clear();
    if (policy == FrozenSectionPolicy::thawInCopy)
        for (auto &track : next.tracks) track.freeze.reset();
    tempoMap(source, clock, list, next);
    if (auto r = meterMap(clock, list, next); r.failed()) return r;
    if (!closeBeat(ConductorMap(next).barStart(next.bars), list.end))
        return Result::fail("This edit cannot preserve the source measure lengths.");
    GroupCopies groupCopies(list.runs.size());
    if (list.keepGroupIds)
    {
        // Bind each existing identity to its first surviving group in source order across all tracks.
        std::set<String> retained;
        for (size_t run = 0; run < list.runs.size(); ++run)
        {
            const auto& span = list.runs[run];
            std::map<String, size_t> count;
            for (const auto& track : source.tracks)
                for (const auto& clip : track.clips)
                    if (clip.clipGroupId.isNotEmpty() && clip.beat < span.sourceEnd && clip.beat + clip.length > span.sourceStart)
                        ++count[clip.clipGroupId];
            for (const auto& [id, members] : count)
                if (members > 1 && retained.insert(id).second) groupCopies[run].emplace(id, id);
        }
    }
    for (size_t i = 0; i < next.tracks.size(); ++i)
        if (auto r = placeTrack(source.tracks[i], clock, list, next.tracks[i], groupCopies); r.failed()) return r;
    clipBatch::pruneSingletonGroups(next);
    if (auto r = sectionAutomation::splice(source, list.runs, next); r.failed()) return r;
    ranges(source, clock, list, next);
    if (auto r = sectionMarkers::validate(next); r.failed()) return r;
    output = std::move(next);
    return Result::ok();
}
} // namespace
juce::Result arrangeSections(const Session &source, const std::vector<juce::String> &order, Session &output,
                             FrozenSectionPolicy policy)
{
    using juce::Result;
    if (auto r = validateConductor(source); r.failed())
        return r;
    if (auto r = sectionMarkers::validate(source); r.failed())
        return r;
    const bool frozen =
        std::any_of(source.tracks.begin(), source.tracks.end(), [](const auto &t) { return t.freeze.has_value(); });
    const bool identity = !source.sections.empty() && source.sections.size() == order.size() &&
                          std::equal(source.sections.begin(), source.sections.end(), order.begin(),
                                     [](const auto &mark, const auto &id) { return mark.id == id; });
    if (&source == &output)
    {
        if (identity && (!frozen || policy == FrozenSectionPolicy::requireThawed))
            return Result::ok();
        return Result::fail("Choose a separate output arrangement to preserve the original.");
    }
    if (identity)
    {
        output = source;
        if (policy == FrozenSectionPolicy::thawInCopy)
            for (auto &track : output.tracks)
                track.freeze.reset();
        return Result::ok();
    }
    const ConductorMap clock(source);
    Playlist list;
    if (auto r = plan(source, order, clock.barStart(source.bars), list); r.failed())
        return r;
    return applyPlaylist(source, clock, std::move(list), output, policy);
}

juce::Result moveSectionHere(const Session& source, const juce::String& id, SectionMove direction, Session& output)
{
    using juce::Result;
    if (&source == &output) return Result::fail("Prepare the section move before applying it to the project.");
    if (auto result = validateConductor(source); result.failed()) return result;
    if (auto result = sectionMarkers::validate(source); result.failed()) return result;
    const auto found = std::find_if(source.sections.begin(), source.sections.end(), [&](const auto& mark) { return mark.id == id; });
    if (found == source.sections.end()) return Result::fail("Select a named section to move.");
    const auto index = int(found - source.sections.begin());
    const auto target = index + (direction == SectionMove::earlier ? -1 : 1);
    if (!juce::isPositiveAndBelow(target, int(source.sections.size())))
        return Result::fail("There is no neighboring section on that side.");

    const ConductorMap clock(source);
    const auto end = clock.barStart(source.bars);
    const auto beyond = [&](double beat) { return beat > end && !closeBeat(beat, end); };
    const auto pointsBeyond = [&](const auto& points) {
        return std::any_of(points.begin(), points.end(), [&](const auto& p) { return beyond(p.beat); });
    };
    const auto laneBeyond = [&](const auto& lane) { return pointsBeyond(lane.points); };
    if (pointsBeyond(source.tempos) || std::any_of(source.meters.begin(), source.meters.end(), [&](const auto& meter) {
            return meter.bar > source.bars;
        }) || std::any_of(source.masterParameterLanes.begin(), source.masterParameterLanes.end(), laneBeyond) ||
        std::any_of(source.tracks.begin(), source.tracks.end(), [&](const auto& track) {
            return pointsBeyond(track.automation) || pointsBeyond(track.panAutomation) ||
                   std::any_of(track.clips.begin(), track.clips.end(), [&](const auto& clip) { return beyond(clip.beat + clip.length); }) ||
                   std::any_of(track.parameterLanes.begin(), track.parameterLanes.end(), laneBeyond) ||
                   std::any_of(track.sends.begin(), track.sends.end(), [&](const auto& send) {
                       return pointsBeyond(send.automation) || pointsBeyond(send.balanceAutomation);
                   });
        })) return Result::fail("Extend the arrangement to include all clips and automation before moving a section.");

    std::vector<juce::String> order;
    for (const auto& mark : source.sections) order.push_back(mark.id);
    std::swap(order[size_t(index)], order[size_t(target)]);
    Playlist list;
    list.keepGroupIds = true;
    list.rebindFits = true;
    if (auto result = plan(source, order, end, list); result.failed()) return result;
    Session next;
    if (auto result = applyPlaylist(source, clock, list, next, FrozenSectionPolicy::requireThawed); result.failed()) return result;

    // Follow a locator range when its contents still occupy one continuous span. A range
    // split by the swap keeps its original time positions and length.
    const auto carryLocators = [&](bool loop, double oldStart, double oldEnd, double& start, double& limit) {
        const auto pieces = mapped(list, timeline::bounds(source, loop, clock));
        const auto separated = std::adjacent_find(pieces.begin(), pieces.end(), [](auto a, auto b) {
            return !closeBeat(a.destination.getEnd(), b.destination.getStart());
        });
        if (pieces.empty() || separated != pieces.end())
        {
            start = oldStart;
            limit = oldEnd;
            return;
        }
        start = pieces.front().destination.getStart();
        limit = pieces.back().destination.getEnd();
        if (oldEnd < 0. && closeBeat(limit, list.end)) limit = -1.;
    };
    carryLocators(false, source.songStart, source.songEnd, next.songStart, next.songEnd);
    carryLocators(true, source.loopStart, source.loopEnd, next.loopStart, next.loopEnd);
    next.loopEnabled = source.loopEnabled;
    next.sectionOrders = source.sectionOrders;
    if (auto result = sectionMarkers::validate(next); result.failed()) return result;
    output = std::move(next);
    return Result::ok();
}

namespace
{
juce::Result arrangeLoopTimeImpl(const Session &source, LoopTimeEdit edit, Session &output, FrozenSectionPolicy policy,
                                bool currentProject)
{
    if (&source == &output) return Result::fail("Choose a separate output arrangement to preserve the original.");
    if (auto status = validateConductor(source); status.failed()) return status;
    if (auto status = sectionMarkers::validate(source); status.failed()) return status;
    const ConductorMap clock(source);
    const auto end = clock.barStart(source.bars);
    const auto loop = timeline::bounds(source, true, clock);
    const auto in = loop.getStart(), out = loop.getEnd();
    if (edit == LoopTimeEdit::remove && closeBeat(loop.getLength(), end))
        return Result::fail("Set a loop that leaves some time in the arrangement.");

    Playlist list;
    list.keepGroupIds = currentProject && edit == LoopTimeEdit::remove;
    if (currentProject && edit == LoopTimeEdit::repeat) list.repeatSourceOut = out;
    std::set<String> seen;
    auto append = [&](double first, double last, const String &boundary) {
        if (!(last > first)) return;
        list.runs.push_back({first, last, list.end});
        const auto marker = std::lower_bound(source.sections.begin(), source.sections.end(), first,
                                            [](const auto &s, double beat) { return s.beat < beat; });
        if (!currentProject && (marker == source.sections.end() || marker->beat != first))
        {
            SongSection jump;
            jump.name = boundary;
            jump.beat = list.end;
            list.markers.push_back(std::move(jump));
        }
        for (auto it = marker; it != source.sections.end() && it->beat < last; ++it)
        {
            auto copy = *it;
            copy.beat = list.end + (it->beat - first);
            if (!seen.insert(it->id).second) copy.id = Uuid().toString();
            list.markers.push_back(std::move(copy));
        }
        list.end += last - first;
    };
    if (edit == LoopTimeEdit::repeat)
    {
        append(0., out, "Start");
        append(in, end, "Loop repeat");
    }
    else
    {
        append(0., in, "Start");
        append(out, end, "After removed loop");
        if (currentProject && in == 0. && !source.sections.empty() &&
            (list.markers.empty() || list.markers.front().beat > 0.))
        {
            // When Out is inside a section, its surviving tail still owns the new start of the song.
            const auto afterOut = std::upper_bound(source.sections.begin(), source.sections.end(), out,
                                                   [](double beat, const auto& section) { return beat < section.beat; });
            auto remaining = *std::prev(afterOut);
            remaining.beat = 0.;
            list.markers.insert(list.markers.begin(), std::move(remaining));
        }
    }
    if (list.runs.empty() || list.markers.size() > sectionMarkers::maxSections || list.end > maxProjectQuarterNotes)
        return Result::fail("This loop edit exceeds the project's section or time limit.");

    Session next;
    if (auto status = applyPlaylist(source, clock, std::move(list), next, policy); status.failed()) return status;
    if (edit == LoopTimeEdit::repeat)
    {
        next.loopStart = out;
        next.loopEnd = out + loop.getLength();
        next.loopEnabled = true;
    }
    else
    {
        next.loopStart = 0.;
        next.loopEnd = -1.;
        next.loopEnabled = false;
    }
    if (currentProject)
    {
        next.sectionOrders = source.sectionOrders;
        if (edit == LoopTimeEdit::remove)
        {
            std::set<String> surviving;
            for (const auto& marker : next.sections) surviving.insert(marker.id);
            for (auto& order : next.sectionOrders)
                order.sections.erase(std::remove_if(order.sections.begin(), order.sections.end(), [&](const auto& id) {
                    return surviving.count(id) == 0;
                }), order.sections.end());
            next.sectionOrders.erase(std::remove_if(next.sectionOrders.begin(), next.sectionOrders.end(), [](const auto& order) {
                return order.sections.empty();
            }), next.sectionOrders.end());
        }
        if (auto status = sectionMarkers::validate(next); status.failed()) return status;
    }
    output = std::move(next);
    return Result::ok();
}
}

juce::Result arrangeLoopTime(const Session &source, LoopTimeEdit edit, Session &output, FrozenSectionPolicy policy)
{
    return arrangeLoopTimeImpl(source, edit, output, policy, false);
}

juce::Result arrangeLoopTimeHere(const Session& source, LoopTimeEdit edit, Session& output)
{
    return arrangeLoopTimeImpl(source, edit, output, FrozenSectionPolicy::requireThawed, true);
}
} // namespace studio
