#include "Conductor.h"
#include "Automation.h"
#include <cmath>

namespace studio::automation
{
const PluginSlot *device(const Session &s, Address a)
{
    if (a.track < -1 || a.track >= static_cast<int>(s.tracks.size()))
        return nullptr;
    const Track *t = a.track < 0 ? nullptr : &s.tracks[(size_t)a.track];
    if (a.slot == -1)
        return t && t->type == "midi" ? &t->instrumentPlugin : nullptr;
    const bool post = isPostSlot(a.slot);
    const auto &chain = t ? (post ? t->postFx : t->inserts) : (post ? s.masterPostFx : s.masterInserts);
    const int i = post ? postSlotIndex(a.slot) : a.slot;
    return juce::isPositiveAndBelow(i, (int)chain.size()) ? &chain[(size_t)i] : nullptr;
}
PluginSlot *device(Session &session, Address address)
{
    return const_cast<PluginSlot *>(device(static_cast<const Session &>(session), address));
}
std::optional<Address> locate(const Session &s, const juce::String &trackId, const juce::String &instanceId)
{
    if (instanceId.isEmpty())
        return {};
    int index = -1;
    if (trackId.isNotEmpty())
    {
        auto it =
            std::find_if(s.tracks.begin(), s.tracks.end(), [&](const auto &t) { return t.id == trackId; });
        if (it == s.tracks.end())
            return {};
        index = (int)(it - s.tracks.begin());
        if (it->type == "midi" && it->instrumentPlugin.instanceId == instanceId)
            return Address{index, -1};
    }
    const auto &pre = index < 0 ? s.masterInserts : s.tracks[(size_t)index].inserts;
    const auto &post = index < 0 ? s.masterPostFx : s.tracks[(size_t)index].postFx;
    for (int i = 0; i < (int)pre.size(); ++i)
        if (pre[(size_t)i].instanceId == instanceId)
            return Address{index, i};
    for (int i = 0; i < (int)post.size(); ++i)
        if (post[(size_t)i].instanceId == instanceId)
            return Address{index, postSlot(i)};
    return {};
}
std::vector<ParameterLane> &lanes(Session &s, int track)
{
    jassert(track == -1 || juce::isPositiveAndBelow(track, (int)s.tracks.size()));
    return track < 0 ? s.masterParameterLanes : s.tracks[(size_t)track].parameterLanes;
}
ParameterLane *findLane(Session &s, int track, const juce::String &id)
{
    if (track < -1 || track >= (int)s.tracks.size() || id.isEmpty())
        return nullptr;
    auto &all = lanes(s, track);
    auto it = std::find_if(all.begin(), all.end(), [&](const auto &l) { return l.id == id; });
    return it == all.end() ? nullptr : &*it;
}
void writePoint(ParameterLane &lane, double beat, float value, std::optional<double> from)
{
    if (!std::isfinite(beat) || !std::isfinite(value))
        return;
    beat = std::round(juce::jlimit(0., maxProjectQuarterNotes, beat) * 960.) / 960.;
    value = juce::jlimit(0.f, 1.f, value);
    auto &v = lane.points;
    auto next =
        std::lower_bound(v.begin(), v.end(), beat, [](const Point &p, double b) { return p.beat < b; });
    if (from && *from < beat)
    {
        auto begin = std::upper_bound(v.begin(), next, std::round(*from * 960.) / 960.,
                                      [](double b, const Point &p) { return b < p.beat; });
        next = v.erase(begin, next);
    }
    if (next != v.end() && std::abs(next->beat - beat) < .000001)
        next->value = value;
    else
        v.insert(next, {beat, value});
}
} // namespace studio::automation
