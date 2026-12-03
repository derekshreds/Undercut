#include "ChannelRack.h"
#include "Automation.h"
#include "Freeze.h"
#include "InstrumentOutputs.h"
#include "ChannelRackCodec.h"
#include "DeviceSlots.h"
#include "MidiBindings.h"
#include "PublishFile.h"
#include <juce_cryptography/juce_cryptography.h>
#include <iterator>
#include <map>
#include <set>

namespace studio::channelRack
{
using namespace juce;
namespace
{
constexpr int64 maxFileBytes = 128LL * 1024 * 1024;
bool validAddress(const Session &s, int t) { return t == -1 || isPositiveAndBelow(t, int(s.tracks.size())); }
Result effectsToBypass(const Session& session, const StringArray& channels, EffectStage stage,
                       std::vector<automation::Address>& out)
{
    if (channels.isEmpty()) return Result::fail("Select a mixer channel with effects.");
    std::set<int> tracks;
    for (const auto& id : channels)
    {
        if (id.isEmpty())
        {
            tracks.insert(-1);
            continue;
        }
        const auto track = std::find_if(session.tracks.begin(), session.tracks.end(), [&](const auto& current) {
            return current.id == id;
        });
        if (track == session.tracks.end()) return Result::fail("A selected mixer channel is unavailable.");
        if (track->freeze) return Result::fail("Thaw the selected frozen channels before bypassing their effects.");
        tracks.insert(int(track - session.tracks.begin()));
    }
    for (const auto track : tracks)
    {
        const auto* channel = track < 0 ? nullptr : &session.tracks[size_t(track)];
        const auto collect = [&](const std::vector<PluginSlot>& chain, bool post) {
            for (int i = 0; i < int(chain.size()); ++i)
                if (!chain[size_t(i)].bypass && chain[size_t(i)].identifier.isNotEmpty())
                    out.push_back({track, post ? postSlot(i) : i});
        };
        if (stage != EffectStage::postFx) collect(channel ? channel->inserts : session.masterInserts, false);
        if (stage != EffectStage::inserts) collect(channel ? channel->postFx : session.masterPostFx, true);
    }
    return Result::ok();
}
bool validString(const String &value, int limit)
{
    return value.isNotEmpty() && value.length() <= limit && !value.containsAnyOf("\r\n\t");
}
bool validState(const String &state)
{
    if (state.isEmpty())
        return true;
    auto dot = state.indexOfChar('.');
    if (dot < 1 || dot > 9)
        return false;
    auto count = state.substring(0, dot);
    if (!count.containsOnly("0123456789"))
        return false;
    auto size = count.getLargeIntValue();
    return size <= 64LL * 1024 * 1024 && state.length() - dot - 1 == (8 * size + 5) / 6 &&
           state.substring(dot + 1).containsOnly(
               ".ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+");
}
bool numeric(const var &v, double lo, double hi)
{
    double d = double(v);
    return (v.isDouble() || v.isInt() || v.isInt64()) && std::isfinite(d) && d >= lo && d <= hi;
}
bool safeDir(const File &root)
{
    return root != File{} && root.isDirectory() && !root.isSymbolicLink() &&
           !root.getChildFile("Presets").isSymbolicLink() &&
           !root.getChildFile("Presets/Channel racks").isSymbolicLink();
}
File rackDir(const File &project) { return project.getChildFile("Presets/Channel racks"); }
template <class Fn> void slots(const Preset &p, Fn &&visit)
{
    if (p.instrument)
        visit(*p.instrument);
    for (const auto &slot : p.inserts)
        visit(slot);
    for (const auto &slot : p.postFx)
        visit(slot);
}
Result validate(const Preset &p)
{
    if (!validString(p.name, 160) || !validString(p.sourceName, 512) ||
        !StringArray{"midi", "audio", "group", "return", "instrumentOutput", "master"}.contains(p.sourceType) ||
        (p.instrument && p.sourceType != "midi") || p.inserts.size() + p.postFx.size() > 512 ||
        p.lanes.size() > 4096)
        return Result::fail("Invalid channel rack header or unsupported rack size.");
    std::set<String> ids, laneIds, targets;
    std::set<std::pair<int, int>> inputs;
    bool bad = false;
    slots(p,
          [&](const PluginSlot &slot)
          {
              if (!validString(slot.identifier, 4096) || !validString(slot.instanceId, 256) ||
                  !ids.insert(slot.instanceId).second || !validState(slot.state) ||
                  (slot.classId.isNotEmpty() && !validVstClassId(slot.classId)))
                  bad = true;
              std::set<String> bound;
              for (const auto &binding : slot.midiBindings)
              {
                  const String id = binding.parameterId.isNotEmpty()
                                        ? binding.parameterId
                                        : String(binding.parameterIndex) + "/" + binding.parameterName;
                  if (binding.channel < 1 || binding.channel > 16 || binding.cc < 0 || binding.cc >= 120 ||
                      (binding.parameterId.isEmpty() &&
                       (binding.parameterIndex < 0 || binding.parameterName.isEmpty())) ||
                      !bound.insert(id).second || !inputs.emplace(binding.channel, binding.cc).second)
                      bad = true;
              }
          });
    size_t totalPoints = 0;
    for (const auto &l : p.lanes)
    {
        const String target =
            l.instanceId + "/" +
            (l.parameterId.isEmpty() ? String(l.parameterIndex) + "/" + l.parameterName : l.parameterId);
        if (!ids.count(l.instanceId) || !validString(l.id, 256) || !laneIds.insert(l.id).second ||
            (l.parameterId.isEmpty() && l.parameterIndex < 0) || !targets.insert(target).second ||
            !std::isfinite(l.initialValue) || l.initialValue < 0 || l.initialValue > 1)
            bad = true;
        totalPoints += l.points.size();
        double last = -1;
        for (const auto &pt : l.points)
        {
            if (!std::isfinite(pt.beat) || pt.beat <= last || pt.beat < 0 || pt.beat > maxProjectQuarterNotes ||
                !std::isfinite(pt.value) || pt.value < 0 || pt.value > 1 || !std::isfinite(pt.handle1) ||
                pt.handle1 < -4 || pt.handle1 > 4 || !std::isfinite(pt.handle2) || pt.handle2 < -4 ||
                pt.handle2 > 4 || !std::isfinite(pt.incomingValue) || (pt.incomingValue != -1.f && (pt.incomingValue < 0 || pt.incomingValue > 1)))
                bad = true;
            last = pt.beat;
        }
    }
    return bad || totalPoints > 1000000
               ? Result::fail(
                     "Invalid device state, automation address or controller mapping in the channel rack.")
               : Result::ok();
}
String hash(const var &body)
{
    auto text = JSON::toString(body, true, 17);
    return SHA256(text.toRawUTF8(), text.getNumBytesAsUTF8()).toHexString();
}
var encode(const Preset &p)
{
    DynamicObject::Ptr body = new DynamicObject;
    body->setProperty("name", p.name);
    body->setProperty("sourceName", p.sourceName);
    body->setProperty("sourceType", p.sourceType);
    if (p.instrument)
        body->setProperty("instrument", codec::device(*p.instrument));
    auto list = [&](const char *key, const std::vector<PluginSlot> &chain)
    {
        Array<var> a;
        for (const auto &slot : chain)
            a.add(codec::device(slot));
        body->setProperty(key, a);
    };
    list("inserts", p.inserts);
    list("postFx", p.postFx);
    Array<var> a;
    for (const auto &l : p.lanes)
        a.add(codec::lane(l));
    body->setProperty("automation", a);
    var data(body.get());
    DynamicObject::Ptr envelope = new DynamicObject;
    envelope->setProperty("format", "Undercut channel rack");
    envelope->setProperty("version", 1);
    envelope->setProperty("rack", data);
    envelope->setProperty("sha256", hash(data));
    return var(envelope.get());
}
} // namespace
bool canBypassEffects(const Session& session, const StringArray& channels, EffectStage stage)
{
    std::vector<automation::Address> effects;
    return effectsToBypass(session, channels, stage, effects).wasOk() && !effects.empty();
}

Result bypassEffects(Session& session, const StringArray& channels, EffectStage stage, int& changed)
{
    changed = 0;
    std::vector<automation::Address> effects;
    if (auto result = effectsToBypass(session, channels, stage, effects); result.failed()) return result;
    for (const auto address : effects) automation::device(session, address)->bypass = true;
    changed = int(effects.size());
    return Result::ok();
}

Result capture(const Session &s, int index, const String &title, Preset &out)
{
    if (!validAddress(s, index))
        return Result::fail("Select a channel or Master.");
    Preset p;
    p.name = title.trim();
    const Track *track = index >= 0 ? &s.tracks[size_t(index)] : nullptr;
    p.sourceName = track ? track->name : String("Master");
    p.sourceType = track ? track->type : String("master");
    if (track && track->type == "midi")
    {
        auto instrument = track->instrumentPlugin;
        if (instrument.identifier.isEmpty())
            instrument.identifier = track->instrument;
        if (instrument.identifier.isNotEmpty())
            p.instrument = std::move(instrument);
    }
    p.inserts = track ? track->inserts : s.masterInserts;
    p.postFx = track ? track->postFx : s.masterPostFx;
    std::set<String> ids;
    slots(p, [&](const auto &d) { ids.insert(d.instanceId); });
    for (const auto &lane : track ? track->parameterLanes : s.masterParameterLanes)
        if (ids.count(lane.instanceId))
            p.lanes.push_back(lane);
    if (auto r = validate(p); r.failed())
        return r;
    out = std::move(p);
    return Result::ok();
}
Result apply(Session &current, int index, const Preset &p, Scope scope, Applied &report)
{
    if (auto r = validate(p); r.failed())
        return r;
    if (!validAddress(current, index))
        return Result::fail("The destination channel is unavailable.");
    if (index >= 0 && current.tracks[size_t(index)].freeze)
        return Result::fail("Thaw this channel before applying a rack.");
    if (scope == Scope::full && p.instrument && (index < 0 || current.tracks[size_t(index)].type != "midi"))
        return Result::fail("This rack contains an instrument. Choose Apply effects only for this channel.");
    if(scope==Scope::full && p.instrument && index>=0)
        if(auto r=instrumentOutputs::checkReplacement(current,current.tracks[size_t(index)].id,*p.instrument);r.failed())return r;
    Session next = current;
    Applied result;
    auto *track = index >= 0 ? &next.tracks[size_t(index)] : nullptr;
    auto &pre = track ? track->inserts : next.masterInserts;
    auto &post = track ? track->postFx : next.masterPostFx;
    auto &lanes = track ? track->parameterLanes : next.masterParameterLanes;
    const bool instrument = scope == Scope::full && p.instrument.has_value();
    // Preserve automation of an instrument left in place by an effects-only or audio-channel rack.
    std::set<String> removed;
    for (const auto &d : pre)
        removed.insert(d.instanceId);
    for (const auto &d : post)
        removed.insert(d.instanceId);
    if (instrument)
        removed.insert(track->instrumentPlugin.instanceId);
    lanes.erase(
        std::remove_if(lanes.begin(), lanes.end(), [&](const auto &l) { return removed.count(l.instanceId); }),
        lanes.end());
    pre.clear();
    post.clear();
    if (instrument)
        track->instrumentPlugin = {};
    std::set<std::pair<int, int>> occupied;
    midiMap::devices(next,
                     [&](int, int, const PluginSlot &d)
                     {
                         for (const auto &b : d.midiBindings)
                             occupied.emplace(b.channel, b.cc);
                     });
    std::map<String, String> mapping;
    auto remap = [&](PluginSlot device)
    {
        const auto fresh = Uuid().toString();
        mapping.emplace(device.instanceId, fresh);
        device.instanceId = fresh;
        if (device.sidechainTrackId.isNotEmpty() && !canSidechainFrom(next, index, device.sidechainTrackId))
        {
            device.sidechainTrackId = {};
            ++result.disconnectedKeys;
        }
        device.midiBindings.erase(std::remove_if(device.midiBindings.begin(), device.midiBindings.end(),
                                                 [&](const MidiBinding &b)
                                                 {
                                                     if (occupied.emplace(b.channel, b.cc).second)
                                                         return false;
                                                     ++result.skippedMidiBindings;
                                                     return true;
                                                 }),
                                  device.midiBindings.end());
        ++result.devices;
        return device;
    };
    if (instrument)
    {
        track->instrumentPlugin = remap(*p.instrument);
        track->instrument = track->instrumentPlugin.identifier;
    }
    for (const auto &d : p.inserts)
        pre.push_back(remap(d));
    for (const auto &d : p.postFx)
        post.push_back(remap(d));
    for (auto lane : p.lanes)
        if (auto it = mapping.find(lane.instanceId); it != mapping.end())
        {
            lane.instanceId = it->second;
            lane.id = Uuid().toString();
            lanes.push_back(std::move(lane));
            ++result.lanes;
        }
    std::vector<int> renderOrder;
    if (auto r = channelRenderOrder(next, renderOrder); r.failed())
        return r;
    if (auto r = midiMap::validate(next); r.failed())
        return r;
    current = std::move(next);
    report = result;
    return Result::ok();
}
Result copyEffect(Session& session, int sourceTrack, int sourceSlot, int destinationTrack, bool post, int& copiedSlot)
{
    const auto* source = automation::device(session, {sourceTrack, sourceSlot});
    if (sourceSlot == -1 || !source || source->identifier.isEmpty() ||
        (sourceTrack >= 0 && freeze::ownsSlot(session.tracks[size_t(sourceTrack)], sourceSlot)))
        return Result::fail("Choose an editable effect to copy.");
    if (!validAddress(session, destinationTrack))
        return Result::fail("The destination channel is no longer available.");
    if (!canSidechainFrom(session, destinationTrack, source->sidechainTrackId))
        return Result::fail("This destination cannot use the effect's sidechain. Choose another channel or change the key input.");

    auto effect = *source;
    effect.instanceId = Uuid().toString();
    effect.midiBindings.clear(); // Live hardware controls keep their existing owner.
    std::vector<ParameterLane> copied;
    for (const auto& lane : automation::lanes(session, sourceTrack))
        if (lane.instanceId == source->instanceId)
        {
            copied.push_back(lane);
            copied.back().id = Uuid().toString();
            copied.back().instanceId = effect.instanceId;
        }
    auto* track = destinationTrack < 0 ? nullptr : &session.tracks[size_t(destinationTrack)];
    auto& chain = track ? (post ? track->postFx : track->inserts) : (post ? session.masterPostFx : session.masterInserts);
    auto& lanes = automation::lanes(session, destinationTrack);
    lanes.reserve(lanes.size() + copied.size());
    const auto index = int(chain.size());
    chain.push_back(std::move(effect));
    lanes.insert(lanes.end(), std::make_move_iterator(copied.begin()), std::make_move_iterator(copied.end()));
    copiedSlot = post ? postSlot(index) : index;
    return Result::ok();
}

Result copyEffects(Session& session, int sourceTrack, int destinationTrack)
{
    if (!validAddress(session, sourceTrack) || !validAddress(session, destinationTrack) || sourceTrack == destinationTrack)
        return Result::fail("Choose two different channels to copy effects.");
    const auto* source = sourceTrack < 0 ? nullptr : &session.tracks[size_t(sourceTrack)];
    if ((source && source->freeze) || (destinationTrack >= 0 && session.tracks[size_t(destinationTrack)].freeze))
        return Result::fail("Thaw the source and destination channels before copying their effects.");
    const auto& inserts = source ? source->inserts : session.masterInserts;
    const auto& postFx = source ? source->postFx : session.masterPostFx;
    if (inserts.empty() && postFx.empty()) return Result::fail("The source channel has no effects to copy.");

    auto next = session;
    int copiedSlot = -1;
    for (int i = 0; i < int(inserts.size()); ++i)
        if (auto copied = copyEffect(next, sourceTrack, i, destinationTrack, false, copiedSlot); copied.failed())
            return copied;
    for (int i = 0; i < int(postFx.size()); ++i)
        if (auto copied = copyEffect(next, sourceTrack, postSlot(i), destinationTrack, true, copiedSlot); copied.failed())
            return copied;

    session = std::move(next);
    return Result::ok();
}
Array<File> library(const File &project)
{
    Array<File> out;
    if (!safeDir(project))
        return out;
    for (auto file : rackDir(project).findChildFiles(File::findFiles, false, "*.undercutrack"))
        if (!file.isSymbolicLink())
            out.add(file);
    out.sort();
    return out;
}
Result store(const File &project, const Preset &p, File &published)
{
    bool unresolved=false;
    slots(p,[&](const PluginSlot& item){unresolved|=item.samplerState && item.state.isEmpty();});
    if(unresolved)return Result::fail("Restore the missing Meridian sources before saving this channel rack.");
    if (auto r = validate(p); r.failed())
        return r;
    if (!safeDir(project))
        return Result::fail("Select a project with an ordinary preset directory.");
    auto folder = rackDir(project);
    if (auto r = folder.createDirectory(); r.failed())
        return r;
    auto name = File::createLegalFileName(p.name).trim().substring(0, 92);
    // The prefix keeps user titles such as COM1 portable on Windows.
    auto file = folder.getNonexistentChildFile("Rack - " + name, ".undercutrack", true);
    TemporaryFile temp(file);
    auto data = JSON::toString(encode(p), false, 17);
    if (data.getNumBytesAsUTF8() > size_t(maxFileBytes))
        return Result::fail("The rack exceeds the supported preset size.");
    if (!temp.getFile().replaceWithText(data, false, false, "\n") || !safeDir(project) ||
        !publishNewFile(temp.getFile(), file))
        return Result::fail("Could not publish a new channel rack. Existing presets are preserved.");
    published = file;
    return Result::ok();
}
Result read(const File &f, Preset &out)
{
    if (!f.existsAsFile() || f.isSymbolicLink() || f.getSize() <= 0 || f.getSize() > maxFileBytes ||
        !f.hasFileExtension("undercutrack"))
        return Result::fail("Select a readable .undercutrack preset.");
    auto doc = JSON::parse(f);
    auto body = doc["rack"];
    if (doc["format"].toString() != "Undercut channel rack" || !doc["version"].isInt() ||
        int(doc["version"]) != 1 || !body.isObject() || doc["sha256"].toString() != hash(body))
        return Result::fail("Invalid channel rack format or checksum.");
    Preset p;
    p.name = body["name"].toString();
    p.sourceName = body["sourceName"].toString();
    p.sourceType = body["sourceType"].toString();
    auto device = [&](const var &item, PluginSlot &d)
    {
        if (!item.isObject() || item.hasProperty("samplerMedia") || !item["identifier"].isString() || !item["state"].isString() ||
            !item["instanceId"].isString() || !item["bypass"].isBool() ||
            (!item["midiBindings"].isVoid() && !item["midiBindings"].isArray()))
            return false;
        d = codec::device(item);
        return true;
    };
    if (body.hasProperty("instrument"))
    {
        p.instrument.emplace();
        if (!device(body["instrument"], *p.instrument))
            return Result::fail("Invalid rack instrument.");
    }
    auto chain = [&](const var &source, std::vector<PluginSlot> &dest)
    {
        auto *a = source.getArray();
        if (!a || a->size() > 512)
            return false;
        for (const auto &item : *a)
        {
            PluginSlot d;
            if (!device(item, d))
                return false;
            dest.push_back(std::move(d));
        }
        return true;
    };
    if (!chain(body["inserts"], p.inserts) || !chain(body["postFx"], p.postFx))
        return Result::fail("Invalid rack effect chain.");
    auto *automation = body["automation"].getArray();
    if (!automation || automation->size() > 4096)
        return Result::fail("Invalid rack automation.");
    for (const auto &l : *automation)
    {
        if (!l.isObject() || !l["id"].isString() || !l["instanceId"].isString() || !l["enabled"].isBool() ||
            !numeric(l["initialValue"], 0, 1) || !l["points"].isArray())
            return Result::fail("Invalid rack parameter lane.");
        double previous = -1;
        auto *points = l["points"].getArray();
        if (points->size() > 1000000)
            return Result::fail("Too many automation points.");
        for (const auto &v : *points)
        {
            auto curve = v["curve"].toString();
            if (!numeric(v["beat"], 0, maxProjectQuarterNotes) || double(v["beat"]) <= previous ||
                !numeric(v["value"], 0, 1) ||
                (curve.isNotEmpty() && curve != "linear" && curve != "hold" && curve != "bezier") ||
                (v.hasProperty("arrival") && !numeric(v["arrival"], 0, 1)) ||
                (v.hasProperty("handle1") && !numeric(v["handle1"], -4, 4)) ||
                (v.hasProperty("handle2") && !numeric(v["handle2"], -4, 4)))
                return Result::fail("Invalid rack automation point.");
            previous = double(v["beat"]);
        }
        auto count = p.lanes.size();
        codec::lane(l, p.lanes);
        if (count + 1 != p.lanes.size())
            return Result::fail("Invalid rack automation address.");
    }
    if (auto r = validate(p); r.failed())
        return r;
    out = std::move(p);
    return Result::ok();
}
} // namespace studio::channelRack
