#include "InstrumentOutputs.h"
#include "Builtins.h"
#include "DeviceSlots.h"
#include <algorithm>
#include <map>
#include <set>

namespace studio::instrumentOutputs
{
using namespace juce;
namespace
{
constexpr auto meridianClass = "ABCDEF019182FAEB536748734D657231";
String canonical(const String &id) { return id.startsWith("builtin:") ? id.substring(8) : id; }
const Track *lookup(const Session &s, const String &id)
{
    auto found = std::find_if(s.tracks.begin(), s.tracks.end(), [&](const Track &t) { return t.id == id; });
    return found == s.tracks.end() ? nullptr : &*found;
}
String instrument(const Track &t)
{
    return canonical(t.instrumentPlugin.identifier.isNotEmpty() ? t.instrumentPlugin.identifier : t.instrument);
}
bool unusedSlot(const PluginSlot &p)
{
    return p.identifier.isEmpty() && p.state.isEmpty() && !p.bypass && p.classId.isEmpty() &&
           p.deviceName.isEmpty() && p.manufacturer.isEmpty() && p.preferredIdentifier.isEmpty() &&
           p.sidechainTrackId.isEmpty() && p.midiBindings.empty() && !p.samplerState;
}
Result checkSource(const Track *source, int bus)
{
    if (!source || source->type != "midi" || instrument(*source).isEmpty())
        return Result::fail("Select the MIDI channel that owns this instrument output.");
    if (bus <= 0)
        return Result::fail("The main output stays on the instrument channel. Select an auxiliary bus.");
    if (bus > maxBusIndex)
        return Result::fail("The instrument output number exceeds the project format limit.");
    if (source->freeze)
    {
        const auto &printed = source->freeze->outputs;
        if (std::none_of(printed.begin(), printed.end(), [bus](const FrozenOutput &p) { return p.bus == bus; }))
            return Result::fail("Thaw the instrument to activate an output absent from its retained freeze.");
    }
    auto id = instrument(*source);
    if (id == "meridian" || source->instrumentPlugin.classId.equalsIgnoreCase(meridianClass))
        return bus <= 3 ? Result::ok() : Result::fail("Meridian has three auxiliary outputs.");
    if (builtinName(id).isNotEmpty())
        return Result::fail("The selected built-in instrument has only a main output.");
    // A missing third-party VST3 may not be available on this computer. Preserve its exact bus number;
    // negotiation against a loaded component remains the engine's responsibility.
    return Result::ok();
}
Result erase(Session &s, const std::set<String> &ids)
{
    if (ids.empty())
        return Result::ok();
    auto next = s;
    for (const auto &id : ids)
        disconnectSidechains(next, id);
    next.tracks.erase(std::remove_if(next.tracks.begin(), next.tracks.end(),
                                     [&](const auto &t) { return ids.count(t.id) != 0; }),
                      next.tracks.end());
    std::vector<int> order;
    if (auto r = channelRenderOrder(next, order); r.failed())
        return r;
    s = std::move(next);
    return Result::ok();
}
} // namespace
int find(const Session &s, const String &id, int bus) noexcept
{
    for (size_t i = 0; i < s.tracks.size(); ++i)
    {
        const auto &t = s.tracks[i];
        if (t.type == "instrumentOutput" && t.instrumentSourceId == id && t.instrumentBus == bus)
            return int(i);
    }
    return -1;
}
std::vector<int> children(const Session &s, const String &id)
{
    std::vector<int> result;
    for (size_t i = 0; i < s.tracks.size(); ++i)
        if (s.tracks[i].type == "instrumentOutput" && s.tracks[i].instrumentSourceId == id)
            result.push_back(int(i));
    return result;
}
Result validate(const Session &s)
{
    if (std::none_of(s.tracks.begin(), s.tracks.end(),
                     [](const auto &t)
                     {
                         return t.type == "instrumentOutput" || t.instrumentSourceId.isNotEmpty() ||
                                t.instrumentBus != 0;
                     }))
        return Result::ok();
    std::map<String, const Track *> owners;
    for (const auto &t : s.tracks)
        owners.emplace(t.id, &t);
    std::map<String, std::set<int>> used;
    for (const auto &t : s.tracks)
    {
        if (t.type != "instrumentOutput")
        {
            if (t.instrumentSourceId.isNotEmpty() || t.instrumentBus != 0)
                return Result::fail("Only an instrument-output strip may reference an auxiliary bus.");
            continue;
        }
        if (!t.clips.empty() || t.armed || t.freeze || t.instrument.isNotEmpty() ||
            !unusedSlot(t.instrumentPlugin))
            return Result::fail("An instrument-output strip contains audio from its source bus; clips, "
                                "instruments, recording and a separate freeze belong on the source channel.");
        auto parent = owners.find(t.instrumentSourceId);
        if (auto r = checkSource(parent == owners.end() ? nullptr : parent->second, t.instrumentBus);
            r.failed())
            return r;
        auto &buses = used[t.instrumentSourceId];
        if (!buses.insert(t.instrumentBus).second)
            return Result::fail("This instrument bus already has a mixer strip.");
        if (buses.size() > maxAuxiliaryOutputs)
            return Result::fail("The instrument exceeds the project format limit for auxiliary outputs.");
    }
    return Result::ok();
}
Result add(Session &s, const String &id, int bus, const String &label, int &added)
{
    const auto *owner = lookup(s, id);
    if (auto r = checkSource(owner, bus); r.failed())
        return r;
    if (find(s, id, bus) >= 0)
        return Result::fail("This instrument bus already has a mixer strip.");
    auto track = makeTrack("instrumentOutput",
                           label.trim().isNotEmpty() ? label.trim() : owner->name + " / Aux " + String(bus),
                           int(s.tracks.size()));
    track.instrumentSourceId = id;
    track.instrumentBus = bus;
    track.outputId = owner->outputId;
    track.colour = owner->colour;
    track.gain = 1;
    s.tracks.push_back(std::move(track));
    std::vector<int> order;
    if (auto r = channelRenderOrder(s, order); r.failed())
    {
        s.tracks.pop_back();
        return r;
    }
    added = int(s.tracks.size()) - 1;
    return Result::ok();
}
Result remove(Session &s, const String &id, int bus)
{
    const int at = find(s, id, bus);
    if (at < 0)
        return Result::fail("The instrument bus has no mixer strip.");
    return erase(s, {s.tracks[size_t(at)].id});
}
Result removeAll(Session &s, const String &id)
{
    if (!lookup(s, id))
        return Result::fail("The source channel is unavailable.");
    std::set<String> ids;
    for (int i : children(s, id))
        ids.insert(s.tracks[size_t(i)].id);
    return erase(s, ids);
}
Result removeTrack(Session &s, const String &id)
{
    if (!lookup(s, id))
        return Result::fail("The channel is unavailable.");
    std::set<String> removed{id};
    for (int i : children(s, id))
        removed.insert(s.tracks[size_t(i)].id);
    return erase(s, removed);
}
Result checkReplacement(const Session &s, const String &id, const PluginSlot &replacement)
{
    const auto *t = lookup(s, id);
    if (!t || t->type != "midi")
        return Result::fail("The instrument channel is unavailable.");
    if (std::none_of(s.tracks.begin(), s.tracks.end(), [&](const auto &aux)
                     { return aux.type == "instrumentOutput" && aux.instrumentSourceId == id; }))
        return Result::ok();
    const auto wanted = canonical(replacement.identifier), old = instrument(*t);
    if (wanted.isEmpty())
        return Result::fail("Remove the instrument-output strips before clearing their source.");
    const auto oldClass = t->instrumentPlugin.classId, nextClass = replacement.classId;
    const bool sameClass =
        validVstClassId(oldClass) && validVstClassId(nextClass) && oldClass.equalsIgnoreCase(nextClass);
    if (t->freeze && !(sameClass || (old == wanted && (oldClass.isEmpty() || nextClass.isEmpty() ||
                                                       oldClass.equalsIgnoreCase(nextClass)))))
        return Result::fail("Thaw the instrument before replacing its source.");
    const bool meridian = wanted == "meridian" || nextClass.equalsIgnoreCase(meridianClass);
    if (!meridian && builtinName(wanted).isNotEmpty())
        return Result::fail("The replacement instrument has only a main output.");
    if (meridian)
        for (const auto &ch : s.tracks)
            if (ch.type == "instrumentOutput" && ch.instrumentSourceId == id && ch.instrumentBus > 3)
                return Result::fail("The replacement Meridian instrument has only three auxiliary outputs.");
    return Result::ok();
}
} // namespace studio::instrumentOutputs
