#include "MidiComp.h"
#include "MidiExpression.h"
#include <algorithm>
#include <cmath>
#include <map>
#include <set>

namespace studio::midiComp
{
using namespace juce;
namespace
{
bool time(double n)
{
    return std::isfinite(n) && n >= 0. && n <= maxProjectQuarterNotes;
}
bool near(double a, double b)
{
    return std::abs(a - b) <=
           1.e-9 + 16. * std::numeric_limits<double>::epsilon() * std::max(std::abs(a), std::abs(b));
}
bool sourcePath(const String &path)
{
    if (path.isEmpty())
        return true;
    if (path.startsWithChar('~') || path.startsWithChar('/') || path.containsAnyOf(":\\") ||
        path.contains("//"))
        return false;
    auto parts = StringArray::fromTokens(path, "/", "");
    return !parts.contains(".") && !parts.contains("..") && !path.endsWithChar('/');
}
bool validNote(const Note &n, double end)
{
    return n.pitch >= 0 && n.pitch <= 127 && n.channel >= 1 && n.channel <= 16 && time(n.beat) &&
           time(n.length) && n.length > 0 && std::isfinite(n.velocity) && n.velocity >= 0 &&
           n.velocity <= 1 && std::isfinite(n.releaseVelocity) && n.releaseVelocity >= 0 &&
           n.releaseVelocity <= 1 && (n.beat + n.length <= end || near(n.beat + n.length, end)) &&
           (n.soundingLimit == -1. ||
            (time(n.soundingLimit) &&
             (n.soundingLimit >= n.beat + n.length || near(n.soundingLimit, n.beat + n.length)) &&
             (n.soundingLimit <= end || near(n.soundingLimit, end))));
}
Result validEvents(const std::vector<Note> &notes, const std::vector<MidiControl> &controls, double end)
{
    for (const auto &n : notes)
        if (!validNote(n, end))
            return Result::fail("A MIDI take contains an invalid note or sounding range.");
    for (const auto &c : controls)
        if (!validMidiControl(c) || (c.beat > end && !near(c.beat, end)))
            return Result::fail("A MIDI take contains an invalid controller event.");
    return Result::ok();
}
Result validTake(const MidiTake &t)
{
    if (t.id.isEmpty() || !sourcePath(t.file) || !time(t.start) || !time(t.length) || t.length <= 0 ||
        !time(t.start + t.length) || !(t.start + t.length > t.start) || t.ticksPerQuarter < 0 ||
        t.ticksPerQuarter > 32767 || t.sourceTrack < -1 || t.sourcePass < 0 || !time(t.sourceStartBeat))
        return Result::fail("Invalid MIDI take source, coverage or timing division.");
    return validEvents(t.notes, t.controls, t.length);
}
const MidiTake *findTake(const MidiComp &c, const String &id)
{
    auto it = std::find_if(c.takes.begin(), c.takes.end(), [&](const auto &t) { return t.id == id; });
    return it == c.takes.end() ? nullptr : &*it;
}
Result structure(const Clip &c)
{
    auto &folder = c.midiComp;
    if (folder.takes.empty())
        return folder.ranges.empty() && folder.viewStart == 0
                   ? Result::ok()
                   : Result::fail("MIDI comp regions need a source take.");
    if (!time(folder.viewStart) || !time(c.beat) || !time(c.length) || c.length <= 0 ||
        !time(c.beat + c.length) || !time(folder.viewStart + c.length))
        return Result::fail("Invalid MIDI comp window.");
    std::map<String, const MidiTake *> ids;
    for (const auto &t : folder.takes)
    {
        if (!ids.emplace(t.id, &t).second)
            return Result::fail("Two MIDI takes have the same ID.");
        if (auto r = validTake(t); r.failed())
            return r;
    }
    double last = -1.;
    for (auto &r : folder.ranges)
    {
        auto t = ids.find(r.takeId);
        if (t == ids.end() || !time(r.start) || !time(r.end) || r.start < last || r.end <= r.start ||
            (r.start < t->second->start && !near(r.start, t->second->start)) ||
            (r.end > t->second->start + t->second->length &&
             !near(r.end, t->second->start + t->second->length)))
            return Result::fail("A MIDI phrase overlaps another phrase or lies outside its source take.");
        last = r.end;
    }
    return Result::ok();
}
bool same(const Note &a, const Note &b)
{
    return a.pitch == b.pitch && a.channel == b.channel && a.velocity == b.velocity &&
           a.releaseVelocity == b.releaseVelocity && near(a.beat, b.beat) && near(a.length, b.length) &&
           a.pedalCarry == b.pedalCarry && a.sostenutoCapture == b.sostenutoCapture &&
           near(a.soundingLimit, b.soundingLimit);
}
bool same(const MidiControl &a, const MidiControl &b)
{
    return a.type == b.type && a.channel == b.channel && a.number == b.number && a.value == b.value &&
           a.restoreSostenuto == b.restoreSostenuto && near(a.beat, b.beat);
}
template <class T> bool equal(const std::vector<T> &a, const std::vector<T> &b)
{
    return a.size() == b.size() &&
           std::equal(a.begin(), a.end(), b.begin(), [](auto &x, auto &y) { return same(x, y); });
}
std::vector<MidiCompRange> visible(const Clip &c)
{
    auto &folder = c.midiComp;
    if (folder.takes.empty() || !(c.length > 0))
        return {};
    auto &fallback = folder.takes.front();
    const double head = folder.viewStart, tail = head + c.length;
    std::vector<double> cuts{head, tail};
    auto edge = [&](double p)
    {
        if (p > head && p < tail)
            cuts.push_back(p);
    };
    edge(fallback.start);
    edge(fallback.start + fallback.length);
    for (const auto &r : folder.ranges)
    {
        edge(r.start);
        edge(r.end);
    }
    std::sort(cuts.begin(), cuts.end());
    cuts.erase(std::unique(cuts.begin(), cuts.end()), cuts.end());
    std::vector<MidiCompRange> result;
    size_t next = 0;
    for (size_t i = 1; i < cuts.size(); ++i)
    {
        double begin = cuts[i - 1], end = cuts[i];
        while (next < folder.ranges.size() && folder.ranges[next].end <= begin)
            ++next;
        const bool override = next < folder.ranges.size() && folder.ranges[next].start <= begin;
        String id = override
                        ? folder.ranges[next].takeId
                        : (begin >= fallback.start && begin < fallback.start + fallback.length ? fallback.id
                                                                                               : String{});
        if (!result.empty() && result.back().takeId == id)
            result.back().end = end - head;
        else
            result.push_back({id, begin - head, end - head});
    }
    if (!result.empty())
    {
        result.front().start = 0;
        result.back().end = c.length;
    }
    return result;
}
void choose(MidiComp &c, const String &id, double start, double end)
{
    std::vector<MidiCompRange> edited;
    for (const auto &r : c.ranges)
    {
        if (r.end <= start || r.start >= end)
            edited.push_back(r);
        else
        {
            if (r.start < start)
                edited.push_back({r.takeId, r.start, start});
            if (r.end > end)
                edited.push_back({r.takeId, end, r.end});
        }
    }
    if (id != c.takes.front().id)
        edited.push_back({id, start, end});
    std::sort(edited.begin(), edited.end(), [](const auto &a, const auto &b) { return a.start < b.start; });
    c.ranges.clear();
    for (const auto &r : edited)
        if (!c.ranges.empty() && c.ranges.back().takeId == r.takeId && c.ranges.back().end == r.start)
            c.ranges.back().end = r.end;
        else
            c.ranges.push_back(r);
}
struct Prepared
{
    MidiTimeline timeline;
    std::vector<MidiControl> controls;
    void build(double length, const std::vector<Note> &n, const std::vector<MidiControl> &cc)
    {
        Clip local;
        local.length = length;
        local.notes = n;
        local.controls = cc;
        timeline.build({local});
        controls = cc;
        std::stable_sort(controls.begin(), controls.end(), [](auto &a, auto &b) { return a.beat < b.beat; });
    }
    void append(double first, double last, double at, bool close, Clip &out) const
    {
        auto notes = timeline.notesInRange(first, last);
        for (auto n : notes)
        {
            n.beat += at;
            n.soundingLimit += at;
            out.notes.push_back(n);
        }
        auto add = [&](const std::vector<MidiControl> &events, double beat)
        {
            for (auto c : events)
            {
                c.beat = beat;
                out.controls.push_back(c);
            }
        };
        if (first > 0)
            add(timeline.controlsBefore(first, false), at);
        auto it = std::lower_bound(controls.begin(), controls.end(), first,
                                   [](auto &c, double b) { return c.beat < b; });
        for (; it != controls.end() && it->beat < last; ++it)
        {
            auto v = *it;
            if (first > 0 && v.beat == first && v.type == MidiControlType::cc && v.number == 66 &&
                v.value >= 64)
                v.restoreSostenuto = true;
            v.beat = at + (v.beat - first);
            out.controls.push_back(v);
        }
        if (close)
            add(timeline.controlsBefore(last, true), at + (last - first));
    }
};
Result flatten(Clip &c)
{
    if (auto r = structure(c); r.failed())
        return r;
    if (c.midiComp.takes.empty())
        return Result::ok();
    const auto ranges = visible(c);
    if (ranges.size() == 1 && ranges[0].takeId.isNotEmpty())
    {
        const auto &t = *findTake(c.midiComp, ranges[0].takeId);
        if (c.midiComp.viewStart == t.start && c.length == t.length)
        {
            c.notes = t.notes;
            c.controls = t.controls;
            return Result::ok();
        }
    }
    std::map<String, Prepared> prepared;
    c.notes.clear();
    c.controls.clear();
    for (const auto &r : ranges)
    {
        if (r.takeId.isEmpty())
            continue;
        const auto &t = *findTake(c.midiComp, r.takeId);
        auto [where, added] = prepared.try_emplace(t.id);
        if (added)
            where->second.build(t.length, t.notes, t.controls);
        const auto first = std::clamp(c.midiComp.viewStart + r.start - t.start, 0., t.length);
        const auto end = std::clamp(c.midiComp.viewStart + r.end - t.start, 0., t.length);
        where->second.append(first, end, r.start, r.end < c.length, c);
        if (c.notes.size() + c.controls.size() > 1048576)
            return Result::fail("This MIDI comp exceeds the expanded event limit.");
    }
    return Result::ok();
}
Result publish(Clip &target, Clip &&change)
{
    if (auto r = flatten(change); r.failed())
        return r;
    target = std::move(change);
    return Result::ok();
}
MidiTake snapshot(const Clip &source, String name)
{
    MidiTake t;
    t.name = std::move(name);
    t.start = source.midiComp.viewStart;
    t.length = source.length;
    t.notes = source.notes;
    t.controls = source.controls;
    t.ticksPerQuarter = source.midiTicksPerQuarter;
    return t;
}
Result createBase(Clip &c, String name)
{
    if (auto r = structure(c); r.failed())
        return r;
    if (!c.midiComp.takes.empty())
        return Result::ok();
    auto t = snapshot(c, name.isEmpty() ? "Original" : name);
    t.file = c.file;
    // A previously trimmed piano-roll clip can still contain hidden notes beyond its visible right edge.
    for (auto &n : t.notes)
    {
        t.length = std::max(t.length, n.beat + n.length);
        if (n.soundingLimit > 0)
            t.length = std::max(t.length, n.soundingLimit);
    }
    for (auto &m : t.controls)
        t.length = std::max(t.length, m.beat);
    if (auto r = validTake(t); r.failed())
        return r;
    c.midiComp.takes.push_back(std::move(t));
    return Result::ok();
}
bool number(const var &v)
{
    return v.isInt() || v.isInt64() || v.isDouble();
}
bool integer(const var &v)
{
    return (v.isInt() || v.isInt64()) && int64(v) >= std::numeric_limits<int>::min() &&
           int64(v) <= std::numeric_limits<int>::max();
}
var obj()
{
    return var(new DynamicObject());
}
void put(var &v, Identifier id, var item)
{
    v.getDynamicObject()->setProperty(id, std::move(item));
}
} // namespace

Result create(Clip &c, String name)
{
    Clip edited = c;
    if (auto r = commitEdits(edited); r.failed())
        return r;
    if (auto r = createBase(edited, std::move(name)); r.failed())
        return r;
    return publish(c, std::move(edited));
}
Result addTake(Clip &c, MidiTake take, String *added)
{
    Clip edited = c;
    if (auto r = commitEdits(edited); r.failed())
        return r;
    if (auto r = createBase(edited, "Original"); r.failed())
        return r;
    take.start += edited.midiComp.viewStart;
    if (auto r = validTake(take); r.failed())
        return r;
    if (findTake(edited.midiComp, take.id))
        return Result::fail("A MIDI take with this ID already exists.");
    auto id = take.id;
    edited.midiComp.takes.push_back(std::move(take));
    if (auto r = publish(c, std::move(edited)); r.failed())
        return r;
    if (added)
        *added = id;
    return Result::ok();
}
Result selectRange(Clip &c, const String &id, double start, double end)
{
    if (!std::isfinite(start) || !std::isfinite(end) || end <= start)
        return Result::fail("Select a positive MIDI phrase range.");
    const auto *t = findTake(c.midiComp, id);
    if (!t)
        return Result::fail("Select an available MIDI take.");
    const auto head = c.midiComp.viewStart;
    const double first = std::max({head, head + start, t->start}),
                 last = std::min({head + c.length, head + end, t->start + t->length});
    if (!(first < last))
        return Result::fail("The MIDI take has no recording in that range.");
    Clip edited = c;
    if (auto r = commitEdits(edited); r.failed())
        return r;
    choose(edited.midiComp, id, first, last);
    return publish(c, std::move(edited));
}
Result selectWhole(Clip &c, const String &id)
{
    return selectRange(c, id, 0, c.length);
}
bool sameVisiblePerformance(const Clip &a, const Clip &b)
{
    return equal(a.notes, b.notes) && equal(a.controls, b.controls);
}
std::vector<MidiCompRange> visibleRanges(const Clip &c)
{
    return visible(c);
}
Result moveBoundary(Clip &c, double old, double target)
{
    if (!std::isfinite(old) || !std::isfinite(target))
        return Result::fail("Invalid MIDI splice position.");
    const auto spans = visible(c);
    for (size_t i = 1; i < spans.size(); ++i)
    {
        auto &l = spans[i - 1];
        auto &r = spans[i];
        if (!near(r.start, old))
            continue;
        target = std::clamp(target, l.start, r.end);
        if (near(target, old))
            return Result::ok();
        if ((target < old ? r.takeId : l.takeId).isEmpty())
            return Result::fail("There is no recorded source to extend here.");
        return target < old ? selectRange(c, r.takeId, target, old) : selectRange(c, l.takeId, old, target);
    }
    return Result::fail("The selected MIDI splice no longer exists.");
}
Result rebuild(Clip &c)
{
    Clip edited = c;
    return publish(c, std::move(edited));
}
Result commitEdits(Clip &c, String name)
{
    if (c.midiComp.takes.empty())
        return Result::ok();
    Clip previous = c;
    if (auto r = flatten(previous); r.failed())
        return r;
    if (sameVisiblePerformance(c, previous))
        return Result::ok();
    Clip edited = c;
    auto replacement = snapshot(c, name.isNotEmpty() ? name : "Edited comp");
    for (auto &n : replacement.notes)
        if (n.soundingLimit >= 0 && n.beat + n.length > n.soundingLimit + 1.e-10)
            n.soundingLimit = -1;
    if (auto r = validTake(replacement); r.failed())
        return r;
    const auto current = visible(c);
    auto &folder = edited.midiComp;
    if (current.size() == 1)
        for (auto &t : folder.takes)
            if (t.id == current[0].takeId && t.edited && t.start == replacement.start &&
                t.length == replacement.length)
            {
                t.notes = std::move(replacement.notes);
                t.controls = std::move(replacement.controls);
                return publish(c, std::move(edited));
            }
    // Preserve a hybrid comp as a selectable complete performance before beginning a piano edit.
    if (current.size() > 1)
    {
        auto backup = snapshot(previous, "Comp before edits");
        bool exists = std::any_of(folder.takes.begin(), folder.takes.end(),
                                  [&](auto &t)
                                  {
                                      return t.start == backup.start && t.length == backup.length &&
                                             equal(t.notes, backup.notes) &&
                                             equal(t.controls, backup.controls);
                                  });
        if (!exists)
            folder.takes.push_back(std::move(backup));
    }
    replacement.edited = true;
    const auto id = replacement.id;
    folder.takes.push_back(std::move(replacement));
    choose(folder, id, folder.viewStart, folder.viewStart + c.length);
    return publish(c, std::move(edited));
}
Result slicePerformance(const Clip &c, const std::vector<Range<double>> &ranges, std::vector<Clip> &result,
                        size_t maxOutputEvents)
{
    if (!c.midiComp.takes.empty() || !time(c.length) || c.length <= 0)
        return Result::fail("Choose a plain MIDI performance to slice.");
    for (auto r : ranges)
        if (!time(r.getStart()) || !time(r.getEnd()) || r.getEnd() <= r.getStart() ||
            r.getEnd() > c.length + 1.e-9)
            return Result::fail("The MIDI slice is outside the performance.");
    if (auto r = validEvents(c.notes, c.controls, maxProjectQuarterNotes); r.failed())
        return r;
    Prepared prepared;
    prepared.build(c.length, c.notes, c.controls);
    std::vector<Clip> slices;
    slices.reserve(ranges.size());
    for (auto r : ranges)
    {
        Clip out;
        out.id = c.id;
        out.name = c.name;
        out.file = c.file;
        out.beat = c.beat + r.getStart();
        out.length = r.getLength();
        out.midiTicksPerQuarter = c.midiTicksPerQuarter;
        if (r.getStart() == 0 && r.getEnd() == c.length)
        {
            out.notes = c.notes;
            out.controls = c.controls;
        }
        else
            prepared.append(r.getStart(), r.getEnd(), 0, false, out);
        const size_t events = out.notes.size() + out.controls.size();
        if (events > maxOutputEvents)
            return Result::fail(
                "These passages exceed the MIDI take editor's expanded event limit. Select fewer passes.");
        maxOutputEvents -= events;
        slices.push_back(std::move(out));
    }
    result.swap(slices);
    return Result::ok();
}
Result slice(const Clip &c, double first, double last, Clip &out)
{
    if (!std::isfinite(first) || !std::isfinite(last) || !(last > first) || !time(c.beat + first))
        return Result::fail("Invalid MIDI crop.");
    if (c.midiComp.takes.empty())
    {
        std::vector<Clip> ranges;
        if (auto r = slicePerformance(c, {{first, last}}, ranges); r.failed())
            return r;
        out = std::move(ranges.front());
        return Result::ok();
    }
    Clip edited = c;
    if (auto r = commitEdits(edited); r.failed())
        return r;
    edited.beat += first;
    edited.length = last - first;
    edited.midiComp.viewStart += first;
    return publish(out, std::move(edited));
}
Result join(const std::vector<Clip>& consecutive, Clip& output)
{
    if (consecutive.size() < 2) return Result::fail("Select at least two MIDI clips on a track.");

    const auto first = std::min_element(consecutive.begin(), consecutive.end(),
        [](const auto& a, const auto& b) { return a.beat < b.beat; });
    Clip joined;
    joined.beat = first->beat;
    joined.length = 0.;
    joined.name = first->name.isNotEmpty() ? first->name : String("Joined MIDI");
    joined.clipGroupId = first->clipGroupId;
    for (const auto& clip : consecutive)
    {
        const auto at = clip.beat - joined.beat;
        const auto end = at + clip.length;
        joined.length = std::max(joined.length, end);
        joined.midiComp.viewStart = std::max(joined.midiComp.viewStart, clip.midiComp.viewStart - at);
        for (auto note : clip.notes)
        {
            note.length = std::min(note.length, clip.length - note.beat);
            if (note.length <= 0.) continue;
            note.beat += at;
            if (note.soundingLimit >= 0.) note.soundingLimit += at;
            joined.notes.push_back(note);
        }
    }

    MidiTimeline original;
    original.build(consecutive);
    for (const auto& event : original.events())
        if (auto control = readMidiControl(event.message, event.beat - joined.beat))
        {
            control->restoreSostenuto = event.order == 5 && control->type == MidiControlType::cc &&
                control->number == 66 && control->value >= 64;
            joined.controls.push_back(*control);
        }
    if (auto valid = validEvents(joined.notes, joined.controls, joined.length); valid.failed()) return valid;

    auto audible = snapshot(joined, "Joined performance");
    audible.edited = true;
    joined.midiComp.takes.push_back(std::move(audible));
    for (const auto& clip : consecutive)
    {
        auto sources = clip;
        if (auto valid = createBase(sources, sources.name); valid.failed()) return valid;
        const auto origin = joined.midiComp.viewStart - (clip.midiComp.viewStart - (clip.beat - joined.beat));
        for (auto& take : sources.midiComp.takes)
        {
            take.id = Uuid().toString();
            if (!clip.midiComp.takes.empty() && clip.name.isNotEmpty()) take.name = clip.name + " / " + take.name;
            take.start += origin;
            joined.midiComp.takes.push_back(std::move(take));
        }
    }
    return publish(output, std::move(joined));
}
Result validate(const Clip &c)
{
    if (c.midiComp.takes.empty())
        return structure(c);
    Clip result = c;
    if (auto st = flatten(result); st.failed())
        return st;
    if (!equal(result.notes, c.notes) || !equal(result.controls, c.controls))
        return Result::fail("The active MIDI performance does not match its compiled take selection.");
    return Result::ok();
}
var encode(const Clip &c)
{
    auto v = obj();
    put(v, "viewStart", c.midiComp.viewStart);
    Array<var> takes, ranges;
    for (const auto &t : c.midiComp.takes)
    {
        auto o = obj();
        put(o, "id", t.id);
        put(o, "name", t.name);
        put(o, "file", t.file);
        put(o, "start", t.start);
        put(o, "length", t.length);
        put(o, "ticksPerQuarter", t.ticksPerQuarter);
        put(o, "sourceTrack", t.sourceTrack);
        put(o, "sourcePass", t.sourcePass);
        put(o, "sourceStartBeat", t.sourceStartBeat);
        if (t.edited)
            put(o, "edited", true);
        Array<var> notes, controls;
        for (const auto &n : t.notes)
            notes.add(var(Array<var>{n.pitch, n.beat, n.length, n.velocity, n.channel, n.releaseVelocity,
                                     n.pedalCarry, n.soundingLimit, n.sostenutoCapture}));
        for (const auto &a : t.controls)
            controls.add(
                var(Array<var>{int(a.type), a.channel, a.number, a.value, a.beat, a.restoreSostenuto}));
        put(o, "notes", notes);
        put(o, "controls", controls);
        takes.add(o);
    }
    for (const auto &r : c.midiComp.ranges)
        ranges.add(var(Array<var>{r.takeId, r.start, r.end}));
    put(v, "takes", takes);
    put(v, "ranges", ranges);
    return v;
}
Result decode(const var &data, Clip &c)
{
    if (!data.isObject() || !number(data["viewStart"]) || !data["takes"].isArray() ||
        data["takes"].size() == 0 || !data["ranges"].isArray())
        return Result::fail("Malformed MIDI take folder.");
    MidiComp folder;
    folder.viewStart = double(data["viewStart"]);
    for (const auto &o : *data["takes"].getArray())
    {
        if (!o.isObject() || !o["id"].isString() || !o["name"].isString() || !o["file"].isString() ||
            !number(o["start"]) || !number(o["length"]) || !integer(o["ticksPerQuarter"]) ||
            !integer(o["sourceTrack"]) || !integer(o["sourcePass"]) || !number(o["sourceStartBeat"]) ||
            !o["notes"].isArray() || !o["controls"].isArray() || !o.getProperty("edited", false).isBool())
            return Result::fail("Malformed MIDI take or source provenance.");
        MidiTake t;
        t.id = o["id"].toString();
        t.name = o["name"].toString();
        t.file = o["file"].toString().replaceCharacter('\\', '/');
        t.start = double(o["start"]);
        t.length = double(o["length"]);
        t.ticksPerQuarter = int(o["ticksPerQuarter"]);
        t.sourcePass = int(o["sourcePass"]);
        t.sourceTrack = int(o["sourceTrack"]);
        t.sourceStartBeat = double(o["sourceStartBeat"]);
        t.edited = bool(o.getProperty("edited", false));
        for (const auto &row : *o["notes"].getArray())
        {
            if (!row.isArray() || (row.size() != 8 && row.size() != 9) || !integer(row[0]) ||
                !number(row[1]) || !number(row[2]) || !number(row[3]) || !integer(row[4]) ||
                !number(row[5]) || !row[6].isBool() || !number(row[7]) ||
                (row.size() == 9 && !row[8].isBool()))
                return Result::fail("Malformed source MIDI note.");
            t.notes.push_back({int(row[0]), double(row[1]), double(row[2]), float(row[3]), int(row[4]),
                               float(row[5]), bool(row[6]), double(row[7]), row.size() > 8 && bool(row[8])});
        }
        for (const auto &row : *o["controls"].getArray())
        {
            if (!row.isArray() || (row.size() != 5 && row.size() != 6) || !integer(row[0]) ||
                !integer(row[1]) || !integer(row[2]) || !integer(row[3]) || !number(row[4]) ||
                (row.size() == 6 && !row[5].isBool()))
                return Result::fail("Malformed source MIDI control.");
            auto kind = int(row[0]);
            if (kind < 0 || kind > 3)
                return Result::fail("Unknown MIDI take event type.");
            t.controls.push_back({MidiControlType(kind), int(row[1]), int(row[2]), int(row[3]),
                                  double(row[4]), row.size() > 5 && bool(row[5])});
        }
        folder.takes.push_back(std::move(t));
    }
    for (const auto &row : *data["ranges"].getArray())
    {
        if (!row.isArray() || row.size() != 3 || !row[0].isString() || !number(row[1]) || !number(row[2]))
            return Result::fail("Malformed MIDI comp phrase.");
        folder.ranges.push_back({row[0].toString(), double(row[1]), double(row[2])});
    }
    auto prior = std::move(c.midiComp);
    c.midiComp = std::move(folder);
    if (auto r = validate(c); r.failed())
    {
        c.midiComp = std::move(prior);
        return r;
    }
    return Result::ok();
}
} // namespace studio::midiComp
