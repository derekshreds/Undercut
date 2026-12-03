#include "MidiExpression.h"
#include "Conductor.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <map>
#include <set>
#include <tuple>

namespace studio
{
using namespace juce;
namespace
{
using Key = std::tuple<int, MidiControlType, int>;
Key key(const MidiControl &c)
{
    return {c.channel, c.type, c.number};
}
bool persistent(const MidiControl &c)
{
    return c.type != MidiControlType::cc || c.number < 120;
}
bool protocol(int cc)
{
    return cc == 6 || cc == 38 || (cc >= 96 && cc <= 101);
}
constexpr int nullSelector = 0x3fff;
struct Mark
{
    double beat;
    size_t clip;
    int phase, value;
    bool remove;
    size_t serial = 0;
    bool restoreSostenuto = false;
};
int parameterDefault(int number, bool nrpn)
{
    if (nrpn)
        return 0;
    if (number == 0)
        return 2 << 7; // Default pitch-bend sensitivity, semitones and cents.
    if (number == 1 || number == 2)
        return 8192;
    return 0;
}
template <class F> void scope(std::vector<Mark> &changes, int initial, F emit)
{
    std::stable_sort(changes.begin(), changes.end(), [](const auto &a, const auto &b)
                     { return std::tie(a.beat, a.phase, a.serial) < std::tie(b.beat, b.phase, b.serial); });
    std::map<size_t, std::pair<size_t, int>> owners;
    size_t serial = 0;
    int current = initial;
    for (size_t i = 0; i < changes.size(); ++i)
    {
        const auto &e = changes[i];
        int value = e.value;
        if (e.phase == -1)
            owners.clear();
        else if (e.remove)
        {
            if (owners.erase(e.clip) == 0)
                continue;
            value = initial;
            size_t newest = 0;
            for (const auto &op : owners)
                if (op.second.first > newest)
                {
                    newest = op.second.first;
                    value = op.second.second;
                }
            // Adjacent regions can hand a held pedal to each other on the same frame.
            // Suppress intermediate defaults between ownership changes at exactly this time.
            if (value == current || (i + 1 < changes.size() && changes[i + 1].beat == e.beat))
                continue;
        }
        else
            owners[e.clip] = {++serial, value};
        emit(e, value);
        current = value;
    }
}
template <class F> void selector(int ch, int selected, F fn)
{
    const bool nrpn = selected > 0x3fff;
    fn(MidiMessage::controllerEvent(ch, nrpn ? 99 : 101, (selected >> 7) & 127));
    fn(MidiMessage::controllerEvent(ch, nrpn ? 98 : 100, selected & 127));
}
template <class F> void parameter(int ch, int number, bool nrpn, int value, F fn)
{
    selector(ch, number + (nrpn ? 0x4000 : 0), fn);
    fn(MidiMessage::controllerEvent(ch, 6, value >> 7));
    fn(MidiMessage::controllerEvent(ch, 38, value & 127));
}
int priority(const MidiMessage &m)
{
    if (m.isAftertouch())
        return 7; // Poly pressure is delivered after starting the addressed voice.
    if (m.isNoteOn())
        return 6;
    if (m.isNoteOff())
        return 3;
    return 2;
}
using Frame = std::int64_t;
Frame frame(double beat, double scale)
{
    return (Frame)std::llround(beat * scale);
}
template <class Events> auto atOrAfter(const Events &list, Frame first, double scale)
{
    return std::lower_bound(list.begin(), list.end(), first,
                            [&](const auto &e, Frame f) { return frame(e.beat, scale) < f; });
}
} // namespace
bool validMidiControl(const MidiControl &c)
{
    if (c.restoreSostenuto && (c.type != MidiControlType::cc || c.number != 66 || c.value < 64))
        return false;
    if (c.channel < 1 || c.channel > 16 || c.beat < 0 || !std::isfinite(c.beat))
        return false;
    if (c.type == MidiControlType::pitchBend)
        return c.value >= 0 && c.value <= 16383 && c.number == 0;
    if (c.value < 0 || c.value > 127)
        return false;
    if (c.type == MidiControlType::channelPressure)
        return c.number == 0;
    return (c.type == MidiControlType::cc || c.type == MidiControlType::polyPressure) && c.number >= 0 &&
           c.number < 128;
}
std::optional<MidiControl> readMidiControl(const MidiMessage &m, double beat)
{
    const auto ch = m.getChannel();
    if (m.isController())
        return MidiControl{MidiControlType::cc, ch, m.getControllerNumber(), m.getControllerValue(), beat};
    if (m.isPitchWheel())
        return MidiControl{MidiControlType::pitchBend, ch, 0, m.getPitchWheelValue(), beat};
    if (m.isChannelPressure())
        return MidiControl{MidiControlType::channelPressure, ch, 0, m.getChannelPressureValue(), beat};
    if (m.isAftertouch())
        return MidiControl{MidiControlType::polyPressure, ch, m.getNoteNumber(), m.getAfterTouchValue(),
                           beat};
    return {};
}
MidiMessage midiMessage(const MidiControl &c)
{
    switch (c.type)
    {
    case MidiControlType::cc:
        return MidiMessage::controllerEvent(c.channel, c.number, c.value);
    case MidiControlType::pitchBend:
        return MidiMessage::pitchWheel(c.channel, c.value);
    case MidiControlType::polyPressure:
        return MidiMessage::aftertouchChange(c.channel, c.number, c.value);
    case MidiControlType::channelPressure:
        return MidiMessage::channelPressureChange(c.channel, c.value);
    }
    return {};
}
int defaultMidiValue(MidiControlType type, int number)
{
    if (type == MidiControlType::pitchBend)
        return 8192;
    if (type != MidiControlType::cc)
        return 0;
    if (number == 7)
        return 100;
    if (number == 10 || number == 8 || number == 74)
        return 64;
    if (number == 11)
        return 127;
    if (number >= 98 && number <= 101)
        return 127;
    return 0;
}

void splitMidiControls(const Clip &original, double cut, Clip &left, Clip &right)
{
    // original may alias left. Compile both vectors before committing either one.
    std::vector<MidiControl> a, b;
    Clip local;
    local.beat = 0;
    local.controls = original.controls;
    local.length = cut + 1.;
    for (auto c : original.controls)
    {
        local.length = std::max(local.length, c.beat + 1.);
        if (c.beat < cut)
            a.push_back(c);
        else
        {
            c.beat -= cut;
            b.push_back(c);
        }
    }
    MidiTimeline timeline;
    timeline.build({local});
    MidiBuffer snapshot;
    constexpr double precision = 1000000000.;
    timeline.chase(snapshot, (Frame)std::llround(cut * precision), precision);
    std::vector<MidiControl> initial;
    for (auto info : snapshot)
        if (auto c = readMidiControl(info.getMessage(), 0))
        {
            const bool command = c->type == MidiControlType::cc && protocol(c->number);
            const bool replaced = std::any_of(b.begin(), b.end(), [&](const auto &n)
                                              { return n.beat == 0 && key(n) == key(*c); });
            if (command || !replaced)
                initial.push_back(*c);
        }
    initial.insert(initial.end(), b.begin(), b.end());
    left.controls = std::move(a);
    right.controls = std::move(initial);
}

void MidiTimeline::build(const std::vector<Clip> &clips, const ConductorMap* clock,
                         std::optional<double> exportCutoff)
{
    voices.clear();
    for (auto &periods : sostenuto)
        periods.clear();
    schedule.clear();
    lanes.clear();
    parameters.clear();
    for(auto& owners:zoneOwners)owners.clear();
    for (auto &channel : selections)
        channel.clear();
    std::array<std::vector<Mark>, 16> selectMarks;
    std::map<std::pair<int, int>, std::vector<Mark>> parameterMarks;
    size_t serial = 0;
    std::map<Key, std::vector<Mark>> marks;
    std::array<std::vector<std::pair<double, size_t>>, 16> resets;
    std::array<std::vector<double>, 16> kill;
    for (size_t i = 0; i < clips.size(); ++i)
    {
        const auto &clip = clips[i];
        if (exportCutoff && clip.beat >= *exportCutoff)
            continue;
        const auto naturalEnd = clip.beat + clip.length;
        const bool cropped = exportCutoff && naturalEnd > *exportCutoff;
        const auto end = cropped ? *exportCutoff : naturalEnd;
        std::set<Key> touched;
        for (const auto &n : clip.notes)
        {
            if (n.channel < 1 || n.channel > 16 || n.pitch < 0 || n.pitch > 127 || !(n.velocity > 0))
                continue;
            const double on = clip.beat + std::max(0., n.beat),
                         off = std::min(end, clip.beat + n.beat + n.length);
            if (!(off > on))
                continue;
            const auto vel = std::min(1.f, n.velocity), rel = std::clamp(n.releaseVelocity, 0.f, 1.f);
            const double physicalOff = n.pedalCarry ? on : off;
            const double limit =
                n.soundingLimit >= 0 ? clip.beat + n.soundingLimit : std::numeric_limits<double>::infinity();
            voices.push_back(
                {on, physicalOff, physicalOff, n.channel, n.pitch, vel, rel, on, limit, n.sostenutoCapture});
            schedule.push_back(
                {on, MidiMessage::noteOn(n.channel, n.pitch, vel), n.sostenutoCapture ? 4 : 6});
            // An outgoing comp voice must release before the old pedal lifts/new pedal presses.
            // A chased, already released voice instead needs On -> pressure -> Off under the new pedal.
            const int order = n.pedalCarry ? 8 : (std::abs(off - limit) < 1.e-9 ? 0 : 3);
            schedule.push_back({physicalOff, MidiMessage::noteOff(n.channel, n.pitch, rel), order});
        }
        auto sorted = clip.controls;
        std::stable_sort(sorted.begin(), sorted.end(),
                         [](const auto &a, const auto &b) { return a.beat < b.beat; });
        std::array<int, 16> selected;
        selected.fill(nullSelector);
        std::set<int> selectorChannels;
        std::map<std::pair<int, int>, int> data;
        for (auto c : sorted)
        {
            if (!validMidiControl(c) || c.beat > clip.length)
                continue;
            c.beat += clip.beat;
            if (cropped && c.beat >= end)
                continue;
            const size_t stamp = ++serial;
            if (c.type == MidiControlType::cc && protocol(c.number) &&
                (c.number >= 98 || (selected[(size_t)c.channel - 1] & 0x3fff) != nullSelector))
            {
                schedule.push_back({c.beat, midiMessage(c), c.beat == end ? 0 : 2, stamp});
                auto &selection = selected[(size_t)c.channel - 1];
                if (c.number >= 98)
                {
                    const bool nrpn = c.number == 98 || c.number == 99;
                    if (nrpn != (selection > 0x3fff))
                        selection = nullSelector + (nrpn ? 0x4000 : 0);
                    if (c.number == 99 || c.number == 101)
                        selection = (selection & 0x407f) | (c.value << 7);
                    else
                        selection = (selection & 0x7f80) | c.value;
                    selectorChannels.insert(c.channel);
                    selectMarks[(size_t)c.channel - 1].push_back(
                        {c.beat, i, c.beat == end ? 0 : 2, selection, false, stamp});
                }
                else if ((selection & 0x3fff) != nullSelector)
                {
                    const auto k = std::make_pair(c.channel, selection);
                    int &value = data.try_emplace(k, parameterDefault(selection & 0x3fff, selection > 0x3fff))
                                     .first->second;
                    if (c.number == 6)
                        value = (value & 127) | (c.value << 7);
                    else if (c.number == 38)
                        value = (value & 0x3f80) | c.value;
                    else
                        value = std::clamp(value + (c.number == 96 ? 1 : -1), 0, 16383);
                    parameterMarks[k].push_back({c.beat, i, c.beat == end ? 0 : 2, value, false, stamp});
                }
                continue;
            }
            if (!persistent(c))
            {
                schedule.push_back({c.beat, midiMessage(c), 2, stamp});
                if (c.number == 121)
                {
                    resets[(size_t)c.channel - 1].emplace_back(c.beat, i);
                    selected[(size_t)c.channel - 1] = nullSelector;
                    selectMarks[(size_t)c.channel - 1].push_back({c.beat, i, -1, nullSelector, false, stamp});
                }
                if (c.number == 120 || c.number == 123)
                    kill[(size_t)c.channel - 1].push_back(c.beat);
                continue;
            }
            touched.insert(key(c));
            marks[key(c)].push_back(
                {c.beat, i, c.beat == end ? 0 : 2, c.value, false, stamp, c.restoreSostenuto});
        }
        // An export cutoff releases keys and hold pedals, while a sounding note
        // keeps its last bend, timbre and MPE settings through the rendered release.
        for (const auto &k : touched)
        {
            const auto type = std::get<1>(k);
            const auto number = std::get<2>(k);
            if (!cropped || (type == MidiControlType::cc && (number == 64 || number == 66)))
                marks[k].push_back({end, i, 1, 0, true});
        }
        if (!cropped)
        {
            for (auto ch : selectorChannels)
                selectMarks[(size_t)ch - 1].push_back({end, i, 1, 0, true});
            for (const auto &p : data)
                parameterMarks[p.first].push_back({end, i, 1, 0, true});
        }
    }
    for (auto &bucket : kill)
        std::sort(bucket.begin(), bucket.end());
    for (auto &item : marks)
    {
        const auto [channel, type, number] = item.first;
        const int initial = defaultMidiValue(type, number);
        auto &lane = lanes.emplace_back();
        lane.key = {type, channel, number, initial, 0};
        lane.initial = initial;
        auto &changes = item.second;
        // A real reset-controllers message cancels all previous ownership on the channel.
        for (const auto &r : resets[(size_t)channel - 1])
            changes.push_back({r.first, r.second, -1, initial, false});
        scope(changes, initial,
              [&](const Mark &e, int value)
              {
                  auto c = lane.key;
                  c.value = value;
                  c.beat = e.beat;
                  c.restoreSostenuto = e.restoreSostenuto;
                  auto m = midiMessage(c);
                  lane.changes.push_back(c);
                  if (e.phase != -1)
                      schedule.push_back({e.beat, m,
                                          e.remove ? 1
                                                   : (e.phase == 0         ? 0
                                                      : e.restoreSostenuto ? 5
                                                                           : priority(m)),
                                          e.serial});
              });
    }
    std::set<std::pair<double, int>> restoreSelector;
    for (int channel = 1; channel <= 16; ++channel)
        scope(selectMarks[(size_t)channel - 1], nullSelector,
              [&](const Mark &e, int v)
              {
                  selections[(size_t)channel - 1].push_back({e.beat, v});
                  if (e.remove)
                      restoreSelector.emplace(e.beat, channel);
              });
    for (auto &item : parameterMarks)
    {
        const int ch = item.first.first, code = item.first.second;
        const bool nrpn = code > 0x3fff;
        const int number = code & 0x3fff, initial = parameterDefault(number, nrpn);
        parameters.push_back({ch, number, initial, nrpn, {}});
        scope(item.second, initial,
              [&](const Mark &e, int v)
              {
                  parameters.back().changes.push_back({e.beat, v});
                  if (!e.remove)
                      return;
                  parameter(ch, number, nrpn, v,
                            [&](const MidiMessage &m) { schedule.push_back({e.beat, m, 1, ++serial}); });
                  restoreSelector.emplace(e.beat, ch);
              });
    }
    for (const auto &restore : restoreSelector)
    {
        const auto time = restore.first;
        const int ch = restore.second;
        const auto &points = selections[(size_t)ch - 1];
        auto it = std::upper_bound(points.begin(), points.end(), time,
                                   [](double t, const Value &v) { return t < v.beat; });
        const int value = it == points.begin() ? nullSelector : std::prev(it)->value;
        selector(ch, value, [&](auto m) { schedule.push_back({time, m, 1, ++serial}); });
    }
    // Physical key release and sounding release differ under sustain. For an MPE zone its
    // manager pedal and the member's own pedal are ORed, including changes in zone membership.
    struct PedalChange
    {
        double beat;
        int channel, value;
        bool zone;
        bool sostenuto = false, rearm = false;
    };
    std::vector<PedalChange> changes;
    for (const auto &l : lanes)
        if (l.key.type == MidiControlType::cc && (l.key.number == 64 || l.key.number == 66))
            for (const auto &c : l.changes)
                changes.push_back(
                    {c.beat, c.channel, c.value, false, l.key.number == 66, c.restoreSostenuto});
    for (const auto &p : parameters)
        if (!p.nrpn && p.number == 6 && (p.channel == 1 || p.channel == 16))
            for (const auto &v : p.changes)
                changes.push_back({v.beat, p.channel, v.value >> 7, true});
    std::stable_sort(changes.begin(), changes.end(), [](auto a, auto b) { return a.beat < b.beat; });
    std::array<bool, 16> pedal{}, held{};
    std::array<double, 16> start{}, sostStart{};
    std::array<bool, 16> sostDown{}, sostHeld{};
    std::array<std::vector<Range<double>>, 16> holds;
    int lower = 0, upper = 0;
    for (size_t i = 0; i < changes.size();)
    {
        const double beat = changes[i].beat;
        std::array<bool, 16> liftedSost{}, rearmedSost{};
        do
        {
            auto c = changes[i++];
            if (c.zone && c.value <= 15)
            {
                auto &members = c.channel == 1 ? lower : upper;
                auto &other = c.channel == 1 ? upper : lower;
                members = c.value;
                if (members && other + members > 14)
                    other = std::max(0, 14 - members);
            }
            else if (c.sostenuto)
            {
                const auto ch = size_t(c.channel) - 1;
                if (c.value < 64)
                    liftedSost[ch] = true;
                else if (liftedSost[ch] || c.rearm)
                    rearmedSost[ch] = true;
                sostDown[ch] = c.value >= 64;
            }
            else if (!c.zone)
                pedal[(size_t)c.channel - 1] = c.value >= 64;
        } while (i < changes.size() && changes[i].beat == beat);
        for (size_t ch = 0; ch < 16; ++ch)
        {
            const int manager=ch>0 && int(ch)<=lower ? 1 : ch<15 && int(ch)>=15-upper ? 16 : 0;
            auto& owners=zoneOwners[ch];
            if(manager!=(owners.empty()?0:owners.back().value))owners.push_back({beat,manager});
            const bool sost = sostDown[ch] || (manager != 0 && sostDown[size_t(manager - 1)]);
            const bool caughtAgain = sost && sostHeld[ch] &&
                                     (rearmedSost[ch] || (manager != 0 && rearmedSost[size_t(manager - 1)]));
            if (sost != sostHeld[ch] || caughtAgain)
            {
                if (sostHeld[ch] && beat > sostStart[ch])
                    sostenuto[ch].emplace_back(sostStart[ch], beat);
                if (sost)
                    sostStart[ch] = beat;
                sostHeld[ch] = sost;
            }
            const bool isHeld = pedal[ch] || (ch > 0 && (int)ch <= lower && pedal[0]) ||
                                (ch < 15 && (int)ch >= 15 - upper && pedal[15]);
            if (isHeld == held[ch])
                continue;
            if (isHeld)
                start[ch] = beat;
            else
                holds[ch].emplace_back(start[ch], beat);
            held[ch] = isHeld;
        }
    }
    for (auto &voice : voices)
    {
        const auto &pedalHolds = holds[(size_t)voice.channel - 1];
        auto period =
            std::upper_bound(pedalHolds.begin(), pedalHolds.end(), voice.end,
                             [](double t, Range<double> interval) { return t < interval.getEnd(); });
        if (period != pedalHolds.end() && period->contains(voice.end))
            voice.soundingEnd = period->getEnd();
        if (caughtAt(voice, voice.end))
        {
            const auto &spans = sostenuto[size_t(voice.channel - 1)];
            auto it = std::upper_bound(spans.begin(), spans.end(), voice.end,
                                       [](double b, const auto &span) { return b < span.getEnd(); });
            voice.soundingEnd = std::max(voice.soundingEnd, it->getEnd());
            // A damper pressed while sostenuto still holds a released voice can extend it further.
            auto damper = std::upper_bound(pedalHolds.begin(), pedalHolds.end(), voice.soundingEnd,
                                           [](double b, const auto &r) { return b < r.getEnd(); });
            if (damper != pedalHolds.end() && damper->contains(voice.soundingEnd))
                voice.soundingEnd = damper->getEnd();
        }
        const auto &off = kill[(size_t)voice.channel - 1];
        auto next = std::upper_bound(off.begin(), off.end(), voice.start);
        if (next != off.end())
            voice.soundingEnd = std::min(voice.soundingEnd, *next);
        voice.soundingEnd = std::min(voice.soundingEnd, voice.limit);
    }
    if (clock && !clock->isConstantTempo())
    {
        auto mapTimes = [&](auto &entries)
        {
            for (auto &e : entries)
                e.beat = clock->beatToSeconds(e.beat);
        };
        for (auto &periods : sostenuto)
            for (auto &r : periods)
                r = {clock->beatToSeconds(r.getStart()), clock->beatToSeconds(r.getEnd())};
        mapTimes(schedule);
        for (auto &lane : lanes)
            mapTimes(lane.changes);
        for (auto &parameter : parameters)
            mapTimes(parameter.changes);
        for (auto &channel : selections)
            mapTimes(channel);
        for (auto &channel : zoneOwners)
            mapTimes(channel);
        for (auto &v : voices)
        {
            v.start = clock->beatToSeconds(v.start);
            v.end = clock->beatToSeconds(v.end);
            v.soundingEnd = clock->beatToSeconds(v.soundingEnd);
        }
    }
    indexVoices();
    std::stable_sort(schedule.begin(), schedule.end(), [](const auto &a, const auto &b)
                     { return std::tie(a.beat, a.order, a.serial) < std::tie(b.beat, b.order, b.serial); });
}

bool MidiTimeline::caughtAt(const Voice &v, double at) const
{
    const auto &spans = sostenuto[size_t(v.channel - 1)];
    auto i = std::upper_bound(spans.begin(), spans.end(), at,
                              [](double b, const auto &r) { return b < r.getEnd(); });
    return i != spans.end() && i->contains(at) &&
           (v.start < i->getStart() || (v.catchAtStart && v.start == i->getStart())) &&
           v.end >= i->getStart();
}

std::vector<MidiControl> MidiTimeline::controlsBefore(double beat, bool releaseToDefaults) const
{
    std::vector<MidiControl> out;
    const auto before = [&](const auto &list)
    {
        return std::lower_bound(list.begin(), list.end(), beat,
                                [](const auto &e, double b) { return e.beat < b; });
    };
    auto append = [&](const MidiMessage &m)
    {
        if (auto c = readMidiControl(m, 0.))
            out.push_back(*c);
    };
    std::array<bool, 16> changedSelector{};
    for (bool zone : {true, false})
        for (const auto &p : parameters)
        {
            if ((!p.nrpn && p.number == 6) != zone)
                continue;
            auto it = before(p.changes);
            if (it == p.changes.begin())
                continue;
            int v = std::prev(it)->value;
            if (v == p.initial)
                continue;
            parameter(p.channel, p.number, p.nrpn, releaseToDefaults ? p.initial : v, append);
            changedSelector[(size_t)p.channel - 1] = true;
        }
    for (int ch = 1; ch <= 16; ++ch)
    {
        const auto &values = selections[(size_t)ch - 1];
        auto it = before(values);
        int v = it == values.begin() ? nullSelector : std::prev(it)->value;
        if (v != nullSelector || changedSelector[(size_t)ch - 1])
            selector(ch, releaseToDefaults ? nullSelector : v, append);
    }
    for (const auto &lane : lanes)
    {
        auto it = before(lane.changes);
        if (it == lane.changes.begin() || std::prev(it)->value == lane.initial)
            continue;
        auto c = lane.key;
        c.value = releaseToDefaults ? lane.initial : std::prev(it)->value;
        c.beat = 0.;
        c.restoreSostenuto =
            !releaseToDefaults && c.type == MidiControlType::cc && c.number == 66 && c.value >= 64;
        out.push_back(c);
    }
    return out;
}

std::vector<Note> MidiTimeline::notesInRange(double first, double last) const
{
    std::vector<Note> result;
    auto visit = [&](auto &&self, size_t node, size_t begin, size_t end) -> void
    {
        if (begin >= voiceIndex.size() || maximumEnds[node] <= first ||
            voices[voiceIndex[begin]].start >= last)
            return;
        if (end - begin > 1)
        {
            const auto middle = (begin + end) / 2;
            self(self, node * 2, begin, middle);
            self(self, node * 2 + 1, middle, end);
            return;
        }
        const auto &v = voices[voiceIndex[begin]];
        const double on = std::max(first, v.start), soundingEnd = std::min(last, v.soundingEnd);
        if (!(soundingEnd > on))
            return;
        const bool latched = v.end <= on;
        double off = latched ? soundingEnd : std::min({last, v.end, v.soundingEnd});
        if (!(off > on))
            return;
        result.push_back({v.pitch, on - first, off - on, v.velocity, v.channel, v.release, latched,
                          std::min(last, v.limit) - first,
                          (v.start < first && caughtAt(v, first)) || (v.start == first && v.catchAtStart)});
    };
    if (!voiceIndex.empty())
        visit(visit, 1, 0, maximumEnds.size() / 2);
    return result;
}

// A range-maximum tree skips completed subtrees even if one very long note
// started before thousands of later notes. Only the control thread builds it.
void MidiTimeline::indexVoices()
{
    voiceIndex.resize(voices.size());
    for (size_t i = 0; i < voices.size(); ++i)
        voiceIndex[i] = i;
    std::stable_sort(voiceIndex.begin(), voiceIndex.end(),
                     [&](size_t a, size_t b) { return voices[a].start < voices[b].start; });
    size_t base = 1;
    while (base < voices.size())
        base *= 2;
    maximumEnds.assign(base * 2, 0.);
    for (size_t i = 0; i < voices.size(); ++i)
        maximumEnds[base + i] = voices[voiceIndex[i]].soundingEnd;
    for (size_t i = base; --i > 0;)
        maximumEnds[i] = std::max(maximumEnds[2 * i], maximumEnds[2 * i + 1]);
    std::vector<std::pair<double, int>> gates;
    gates.reserve(voices.size() * 2);
    for (const auto &v : voices)
    {
        gates.emplace_back(v.start, 1);
        gates.emplace_back(v.soundingEnd, -1);
    }
    std::sort(gates.begin(), gates.end());
    int held = 0, peak = 0;
    for (auto change : gates)
    {
        held += change.second;
        peak = std::max(peak, held);
    }
    maximumSounding = size_t(peak);
}

MidiTimeline::Reconcile MidiTimeline::prepareReconciliation(const MidiTimeline &old,
                                                            const MidiTimeline &pendingBase) const
{
    auto compare = prepareClockReconciliation(old, pendingBase);
    return [compare = std::move(compare)](const MidiTimeline &prior, MidiBuffer &out, Frame at, double scale) {
        compare(prior, out, {at, scale}, {at, scale});
    };
}
MidiTimeline::ClockReconcile MidiTimeline::prepareClockReconciliation(const MidiTimeline &old,
                                                                      const MidiTimeline &pendingBase) const
{
    struct Note
    {
        double start;
        int key, velocity, release;
        bool down, matched = false, latchedTarget = false, sostenuto = false;
    };
    struct Changes
    {
        std::vector<Note> before, after;
        std::array<bool, 16 * 128> retriggered{};
    };
    auto work = std::make_shared<Changes>();
    work->before.reserve(std::max(old.maximumSounding, pendingBase.maximumSounding));
    work->after.reserve(maximumSounding);
    return [this, work](const MidiTimeline &previous, MidiBuffer &out, Cursor oldTime, Cursor newTime) {
        const auto add = [&](const MidiMessage &m) { out.addEvent(m, 0); };
        auto collect = [&](const MidiTimeline &timeline, Cursor time, std::vector<Note> &result) {
            const auto at = time.frame;
            const auto scale = time.scale;
            result.clear();
            auto gather = [&](auto &&visit, size_t node, size_t left, size_t right) -> void {
                if (left >= timeline.voiceIndex.size() || frame(timeline.maximumEnds[node], scale) < at)
                    return;
                const auto &n = timeline.voices[timeline.voiceIndex[left]];
                const auto on = frame(n.start, scale);
                if (on >= at)
                    return;
                if (right - left == 1)
                    result.push_back({n.scoreStart, 128 * (n.channel - 1) + n.pitch,
                                      roundToInt(n.velocity * 127), roundToInt(n.release * 127),
                                      frame(n.end, scale) >= at, false, false,
                                      timeline.caughtAt(n, double(at) / scale)});
                else
                {
                    const auto mid = left + (right - left) / 2;
                    visit(visit, node * 2, left, mid);
                    visit(visit, node * 2 + 1, mid, right);
                }
            };
            gather(gather, 1, 0, timeline.maximumEnds.size() / 2);
            std::sort(result.begin(), result.end(), [](const Note &a, const Note &b) {
                return std::tie(a.key, a.down, a.start, a.velocity) <
                       std::tie(b.key, b.down, b.start, b.velocity);
            });
        };
        auto &before = work->before;
        auto &after = work->after;
        collect(previous, oldTime, before);
        collect(*this, newTime, after);
        work->retriggered.fill(false);
        // Retain compatible voices by onset and attack velocity. A shortened or
        // lengthened note which is still held keeps its oscillator and envelope.
        // Equal-pitch note-off has FIFO semantics and no note identity in MIDI 1.
        for (size_t bi = 0, ai = 0; bi < before.size() || ai < after.size();)
        {
            const int k =
                std::min(bi < before.size() ? before[bi].key : 2048, ai < after.size() ? after[ai].key : 2048);
            const auto b = bi, a = ai;
            while (bi < before.size() && before[bi].key == k)
                ++bi;
            while (ai < after.size() && after[ai].key == k)
                ++ai;
            auto bd = b, ad = a;
            while (bd < bi && !before[bd].down)
                ++bd;
            while (ad < ai && !after[ad].down)
                ++ad;
            auto same = [](const Note &x, const Note &y) {
                return x.start == y.start && x.velocity == y.velocity;
            };
            // The surviving old physical keys must be a suffix (release oldest first).
            size_t keep = 0;
            if (ad < ai && bd < bi)
            {
                const auto &head = after[ad];
                auto less = [](const Note &x, const Note &y) {
                    return std::tie(x.start, x.velocity) < std::tie(y.start, y.velocity);
                };
                auto left = std::lower_bound(before.begin() + std::ptrdiff_t(bd),
                                             before.begin() + std::ptrdiff_t(bi), head, less);
                if (left != before.begin() + std::ptrdiff_t(bi) && same(*left, head))
                {
                    auto right = std::upper_bound(left, before.begin() + std::ptrdiff_t(bi), head, less);
                    auto endHead = std::upper_bound(after.begin() + std::ptrdiff_t(ad),
                                                    after.begin() + std::ptrdiff_t(ai), head, less);
                    auto suffix = right - std::min(right - left, endHead - (after.begin() + std::ptrdiff_t(ad)));
                    auto count = size_t(before.begin() + std::ptrdiff_t(bi) - suffix);
                    if (count <= ai - ad && std::equal(suffix, before.begin() + std::ptrdiff_t(bi),
                                                       after.begin() + std::ptrdiff_t(ad), same))
                        keep = count;
                }
            }
            for (size_t i = 0; i < keep; ++i)
            {
                before[bi - keep + i].matched = true;
                after[ad + i].matched = true;
            }
            // Match old pedal-held voices, then keys whose physical release was moved
            // behind the cursor but whose sounding voice remains under the pedal.
            for (size_t i = b; i < bi - keep; ++i)
            {
                auto it = std::lower_bound(after.begin() + std::ptrdiff_t(a), after.begin() + std::ptrdiff_t(ad),
                                           before[i].start, [](const auto &n, double f) { return n.start < f; });
                for (; it != after.begin() + std::ptrdiff_t(ad) && it->start == before[i].start; ++it)
                    if (!it->matched && same(*it, before[i]))
                    {
                        it->matched = true;
                        before[i].latchedTarget = true;
                        if (!before[i].down)
                            before[i].matched = true;
                        break;
                    }
            }
        }

        auto value = [&](const auto &list, int fallback, Cursor time) {
            const auto it = atOrAfter(list, time.frame, time.scale);
            return it == list.begin() ? fallback : std::prev(it)->value;
        };
        struct Pedals
        {
            std::array<bool, 16> down{};
            std::array<int, 16> manager{};
        };
        auto pedals = [&](const MidiTimeline &timeline, Cursor time, int cc)
        {
            Pedals p;
            p.manager.fill(-1);
            for (const auto &lane : timeline.lanes)
                if (lane.key.type == MidiControlType::cc && lane.key.number == cc)
                    p.down[size_t(lane.key.channel - 1)] = value(lane.changes, lane.initial, time) >= 64;
            for (size_t ch = 0; ch < 16; ++ch)
                p.manager[ch] = value(timeline.zoneOwners[ch], 0, time) - 1;
            return p;
        };
        auto oldPedals = pedals(previous, oldTime, 64), newPedals = pedals(*this, newTime, 64);
        const auto oldSost = pedals(previous, oldTime, 66), newSost = pedals(*this, newTime, 66);
        auto held = [](const Pedals &p, int ch) {
            const auto m = p.manager[size_t(ch)];
            return p.down[size_t(ch)] || (m >= 0 && p.down[size_t(m)]);
        };
        std::array<bool, 16> lift{}, restore{};
        std::array<bool, 16> rearm{};
        // MIDI 1 has one sostenuto latch per channel/zone. If the selected voices change, lift
        // only that latch and its connected manager pedals, then recapture the eligible subset.
        // An unrelated channel retains both its fingers and its current envelope.
        for (const auto &n : before)
            if (!n.matched && held(oldSost, n.key / 128))
                rearm[size_t(n.key / 128)] = true;
        for (const auto &n : after)
            if (!n.matched && held(newSost, n.key / 128))
                rearm[size_t(n.key / 128)] = true;
        for (const auto &n : after)
            if (n.matched && (held(oldSost, n.key / 128) || held(newSost, n.key / 128)))
            {
                auto it = std::lower_bound(before.begin(), before.end(), n.key,
                                           [](const auto &v, int k) { return v.key < k; });
                while (it != before.end() && it->key == n.key)
                {
                    if (it->start == n.start && it->velocity == n.velocity && it->sostenuto != n.sostenuto)
                    {
                        rearm[size_t(n.key / 128)] = true;
                        break;
                    }
                    ++it;
                }
            }
        bool more;
        do
        {
            more = false;
            for (int ch = 0; ch < 16; ++ch)
                for (const auto *pedals : {&oldSost, &newSost, static_cast<const Pedals *>(&oldPedals),
                                           static_cast<const Pedals *>(&newPedals)})
                {
                    int manager = pedals->manager[size_t(ch)];
                    if (manager >= 0 && pedals->down[size_t(manager)] &&
                        rearm[size_t(manager)] != rearm[size_t(ch)])
                    {
                        rearm[size_t(ch)] = rearm[size_t(manager)] = true;
                        more = true;
                    }
                }
        } while (more);
        for (int ch = 0; ch < 16; ++ch)
            if (rearm[size_t(ch)])
            {
                if (oldSost.down[size_t(ch)])
                    add(MidiMessage::controllerEvent(ch + 1, 66, 0));
                if (oldPedals.down[size_t(ch)])
                    lift[size_t(ch)] = true;
            }
        for (auto &n : before)
            if (rearm[size_t(n.key / 128)])
                n.matched = n.latchedTarget = false;
        for (auto &n : after)
            if (rearm[size_t(n.key / 128)])
                n.matched = false;
        // A deleted latched note cannot be addressed by another Note Off. Pulse
        // just its responsible pedal(s), leaving physical keys and other zones intact.
        for (const auto &n : before)
        {
            const int ch = n.key / 128;
            if (!held(oldPedals, ch) || !held(newPedals, ch))
                continue;
            const bool lost = !n.matched && !n.latchedTarget;
            if (lost || oldPedals.manager[size_t(ch)] != newPedals.manager[size_t(ch)])
            {
                if (oldPedals.down[size_t(ch)])
                    lift[size_t(ch)] = true;
                const int manager = oldPedals.manager[size_t(ch)];
                if (manager >= 0 && oldPedals.down[size_t(manager)])
                    lift[size_t(manager)] = true;
            }
        }
        for (int ch = 0; ch < 16; ++ch)
            if (lift[size_t(ch)])
            {
                add(MidiMessage::controllerEvent(ch + 1, 64, 0));
                oldPedals.down[size_t(ch)] = false;
            }
        for (const auto &n : before)
            if (n.down && !n.matched)
                add(MidiMessage::noteOff(n.key / 128 + 1, n.key % 128, (uint8)n.release));

        auto code = [](const ParameterNumber &p) {
            return std::make_pair(p.channel, p.number + (p.nrpn ? 0x4000 : 0));
        };
        bool zonesChanged = false;
        for (bool zones : {true, false})
        {
            auto old = previous.parameters.begin(), fresh = parameters.begin();
            while (old != previous.parameters.end() || fresh != parameters.end())
            {
                const auto *a = old == previous.parameters.end() ? nullptr : &*old;
                const auto *b = fresh == parameters.end() ? nullptr : &*fresh;
                if (a && b && code(*a) != code(*b))
                {
                    if (code(*a) < code(*b))
                        b = nullptr;
                    else
                        a = nullptr;
                }
                if (a)
                    ++old;
                if (b)
                    ++fresh;
                const auto &p = b ? *b : *a;
                if ((!p.nrpn && p.number == 6) != zones)
                    continue;
                const int v = a ? value(a->changes, a->initial, oldTime) : p.initial,
                          w = b ? value(b->changes, b->initial, newTime) : p.initial;
                if (v != w || (!zones && zonesChanged && b &&
                               atOrAfter(b->changes, newTime.frame, newTime.scale) != b->changes.begin()))
                {
                    parameter(p.channel, p.number, p.nrpn, w, add);
                    restore[size_t(p.channel - 1)] = true;
                    zonesChanged |= zones;
                }
            }
        }
        for (size_t ch = 0; ch < 16; ++ch)
        {
            const int a = value(previous.selections[ch], nullSelector, oldTime),
                      b = value(selections[ch], nullSelector, newTime);
            if (a != b || restore[ch])
                selector(int(ch) + 1, b, add);
        }
        auto controls = [&](bool poly) {
            auto old = previous.lanes.begin(), fresh = lanes.begin();
            while (old != previous.lanes.end() || fresh != lanes.end())
            {
                const auto *a = old == previous.lanes.end() ? nullptr : &*old;
                const auto *b = fresh == lanes.end() ? nullptr : &*fresh;
                if (a && b && key(a->key) != key(b->key))
                {
                    if (key(a->key) < key(b->key))
                        b = nullptr;
                    else
                        a = nullptr;
                }
                if (a)
                    ++old;
                if (b)
                    ++fresh;
                const auto &lane = b ? *b : *a;
                if ((lane.key.type == MidiControlType::polyPressure) != poly ||
                    (lane.key.type == MidiControlType::cc && lane.key.number == 66 &&
                     rearm[size_t(lane.key.channel - 1)]))
                    continue;
                const int from = a ? value(a->changes, a->initial, oldTime) : lane.initial;
                const int to = b ? value(b->changes, b->initial, newTime) : lane.initial;
                const bool pedal = lane.key.type == MidiControlType::cc && lane.key.number == 64 &&
                                   lift[size_t(lane.key.channel - 1)];
                const bool retrigger =
                    poly && work->retriggered[size_t((lane.key.channel - 1) * 128 + lane.key.number)] && to != 0;
                if (from != to || pedal || retrigger)
                {
                    auto m = lane.key;
                    m.value = to;
                    add(midiMessage(m));
                }
            }
        };
        controls(false);
        for (const auto &n : after)
            if (n.sostenuto && rearm[size_t(n.key / 128)])
            {
                add(MidiMessage::noteOn(n.key / 128 + 1, n.key % 128, (uint8)n.velocity));
                work->retriggered[size_t(n.key)] = true;
            }
        for (const auto &lane : lanes)
            if (lane.key.type == MidiControlType::cc && lane.key.number == 66 &&
                rearm[size_t(lane.key.channel - 1)])
            {
                int v = value(lane.changes, lane.initial, newTime);
                if (v >= 64)
                    add(MidiMessage::controllerEvent(lane.key.channel, 66, v));
            }
        for (const auto &n : after)
        {
            const int ch = n.key / 128;
            if (n.matched && (n.down || (n.sostenuto && held(oldSost, ch) && held(newSost, ch)) ||
                              (held(oldPedals, ch) && held(newPedals, ch))))
                continue;
            if (!n.sostenuto || !rearm[size_t(ch)])
                add(MidiMessage::noteOn(ch + 1, n.key % 128, (uint8)n.velocity));
            work->retriggered[size_t(n.key)] = true;
            if (!n.down)
                add(MidiMessage::noteOff(ch + 1, n.key % 128, (uint8)n.release));
        }
        controls(true);
    };
}

void MidiTimeline::chase(MidiBuffer &out, Frame at, double scale) const
{
    auto add = [&](const MidiMessage &m) { out.addEvent(m, 0); };
    for (bool zones : {true, false})
        for (const auto &p : parameters)
        {
            const bool zone = !p.nrpn && p.number == 6;
            if (zone != zones)
                continue;
            auto it = atOrAfter(p.changes, at, scale);
            if (it != p.changes.begin())
                parameter(p.channel, p.number, p.nrpn, std::prev(it)->value, add);
        }
    for (int ch = 1; ch <= 16; ++ch)
    {
        const auto &v = selections[(size_t)ch - 1];
        auto it = atOrAfter(v, at, scale);
        if (it != v.begin())
            selector(ch, std::prev(it)->value, add);
    }
    auto emit = [&](const Lane &lane)
    {
        const auto next = atOrAfter(lane.changes, at, scale);
        if (next != lane.changes.begin())
            out.addEvent(midiMessage(*std::prev(next)), 0);
    };
    const bool hasLatch =
        std::any_of(sostenuto.begin(), sostenuto.end(), [](const auto &periods) { return !periods.empty(); });
    const auto isSostenuto = [&](const Lane &lane)
    { return hasLatch && lane.key.type == MidiControlType::cc && lane.key.number == 66; };
    for (const auto &lane : lanes)
        if (lane.key.type != MidiControlType::polyPressure && !isSostenuto(lane))
            emit(lane);
    const auto active = [&](const Voice &n)
    { return frame(n.start, scale) < at && frame(n.soundingEnd, scale) > at; };
    const double position = double(at) / scale;
    if (hasLatch)
        for (const auto &n : voices)
            if (active(n) && caughtAt(n, position))
                add(MidiMessage::noteOn(n.channel, n.pitch, n.velocity));
    for (const auto &lane : lanes)
        if (isSostenuto(lane))
            emit(lane);
    for (const auto &n : voices)
        if (active(n))
        {
            if (!hasLatch || !caughtAt(n, position))
                add(MidiMessage::noteOn(n.channel, n.pitch, n.velocity));
            if (frame(n.end, scale) < at)
                add(MidiMessage::noteOff(n.channel, n.pitch, n.release));
        }

    for (const auto &lane : lanes)
        if (lane.key.type == MidiControlType::polyPressure)
            emit(lane);
}
void MidiTimeline::render(MidiBuffer &out, Frame first, int n, double scale, bool chaseFirst) const
{
    if (chaseFirst)
        chase(out, first, scale);
    for (auto it = atOrAfter(schedule, first, scale); it != schedule.end(); ++it)
    {
        const auto offset = frame(it->beat, scale) - first;
        if (offset >= n)
            break;
        out.addEvent(it->message, (int)offset);
    }
}
void MidiTimeline::finish(MidiBuffer &out, Frame end, double scale) const
{
    auto add = [&](const MidiMessage &m) { out.addEvent(m, 0); };
    for (const auto &p : parameters)
    {
        auto it = atOrAfter(p.changes, end, scale);
        if (it != p.changes.begin() && std::prev(it)->value != p.initial)
            parameter(p.channel, p.number, p.nrpn, p.initial, add);
    }
    for (int ch = 1; ch <= 16; ++ch)
        if (!selections[(size_t)ch - 1].empty())
            selector(ch, nullSelector, add);
    for (const auto &n : voices)
        if (frame(n.start, scale) < end && frame(n.end, scale) >= end)
            out.addEvent(MidiMessage::noteOff(n.channel, n.pitch, n.release), 0);
    for (const auto &lane : lanes)
    {
        auto next = atOrAfter(lane.changes, end, scale);
        if (next != lane.changes.begin() && std::prev(next)->value != lane.initial)
            out.addEvent(midiMessage(lane.key), 0);
    }
}
size_t MidiTimeline::reserveBytes(double scale, int blockSize) const
{
    size_t maxEvents = 0, first = 0;
    for (size_t i = 0; i < schedule.size(); ++i)
    {
        while (first < i && frame(schedule[i].beat, scale) - frame(schedule[first].beat, scale) >= blockSize)
            ++first;
        maxEvents = std::max(maxEvents, i + 1 - first);
    }
    // Each 3-byte MIDI event uses 9 bytes in a JUCE MidiBuffer. Include a panic reset,
    // an outgoing note-off plus incoming on/off for a recaptured pedal-latched voice, and lane resets/restores.
    const size_t chase = 2 * (lanes.size() + parameters.size() * 4 + 32) + maximumSounding * 3 + 64;
    return 32768 + 9 * (chase + maxEvents);
}
void MidiTimeline::resetControls(MidiBuffer &out) const
{
    auto add = [&](const MidiMessage &m) { out.addEvent(m, 0); };
    for (const auto &p : parameters)
        parameter(p.channel, p.number, p.nrpn, p.initial, add);
    for (int ch = 1; ch <= 16; ++ch)
        if (!selections[(size_t)ch - 1].empty())
            selector(ch, nullSelector, add);
    for (const auto &lane : lanes)
        out.addEvent(midiMessage(lane.key), 0);
}
} // namespace studio
