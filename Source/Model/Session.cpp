#include "Conductor.h"
#include "Groove.h"
#include "Session.h"
#include "InstrumentOutputs.h"
#include "SamplerStateFiles.h"
#include "SectionMarkers.h"
#include "SectionAutomation.h"
#include "AutomationCurve.h"
#include "ChannelRackCodec.h"
#include "Comp.h"
#include "Elastic.h"
#include "ClipGain.h"
#include "DeviceSlots.h"
#include "DeviceComparison.h"
#include "Freeze.h"
#include "FreezeContent.h"
#include "MidiExpression.h"
#include "MidiComp.h"
#include "MidiBindings.h"
#include "Builtins.h"
#include "PublishFile.h"
#include "ProjectMedia.h"
#include "ProjectRecovery.h"
#include <cmath>
#include <map>
#include <queue>
#include <set>
#include <juce_audio_formats/juce_audio_formats.h>
#include <juce_cryptography/juce_cryptography.h>

namespace studio
{
using namespace juce;
namespace
{
using V = var;
V object()
{
    return V(new DynamicObject());
}
void put(V &v, const Identifier &key, V value)
{
    v.getDynamicObject()->setProperty(key, std::move(value));
}
V get(const V &v, const Identifier &key, V fallback = {})
{
    return v.getProperty(key, fallback);
}
double number(const V &v, const Identifier &key, double fallback, double low, double high)
{
    const auto field = get(v, key, fallback);
    const auto value = static_cast<double>(field);
    return std::isfinite(value) ? jlimit(low, high, value) : fallback;
}
template <class Collection, class Fn> V list(const Collection &c, Fn fn)
{
    Array<V> values;
    for (auto &item : c)
        values.add(fn(item));
    return V(values);
}
template <class Fn> void each(const V &value, Fn fn)
{
    if (auto *values = value.getArray())
        for (const auto &item : *values)
            if (item.isObject())
                fn(item);
}
V slot(const PluginSlot &s)
{
    V v = object();
    put(v, "identifier", s.identifier);
    if(s.samplerState && s.state.isEmpty())put(v,"samplerMedia",samplerFiles::encodeRef(*s.samplerState));
    else put(v, "state", s.state);
    put(v, "bypass", s.bypass);
    put(v, "instanceId", s.instanceId);
    if(s.classId.isNotEmpty())put(v,"vst3ClassId",s.classId);
    if(s.deviceName.isNotEmpty())put(v,"deviceName",s.deviceName);
    if(s.manufacturer.isNotEmpty())put(v,"manufacturer",s.manufacturer);
    if(s.preferredIdentifier.isNotEmpty())put(v,"preferredInstallation",s.preferredIdentifier);
    if (s.settingsA.isNotEmpty()) put(v, "settingsA", s.settingsA);
    if (s.sidechainTrackId.isNotEmpty())
        put(v, "sidechainTrackId", s.sidechainTrackId);
    if (!s.midiBindings.empty())
        put(v, "midiBindings",
            list(s.midiBindings,
                 [](const MidiBinding &b)
                 {
                     auto item = object();
                     put(item, "parameterId", b.parameterId);
                     put(item, "parameterName", b.parameterName);
                     put(item, "parameterIndex", b.parameterIndex);
                     put(item, "channel", b.channel);
                     put(item, "cc", b.cc);
                     return item;
                 }));
    return v;
}
PluginSlot readSlot(const V &v)
{
    PluginSlot s{get(v, "identifier").toString(), get(v, "state").toString(),
                 static_cast<bool>(get(v, "bypass", false))};
    if(v.hasProperty("samplerMedia"))
    {
        if ((s.identifier!="meridian" && s.identifier!="builtin:meridian") || s.state.isNotEmpty() ||
            samplerFiles::decodeRef(v["samplerMedia"],s.samplerState).failed())
            s.samplerState=std::make_shared<SamplerStateRef>(); // Rejected before publishing the parsed Session.
    }
    s.sidechainTrackId = get(v, "sidechainTrackId").toString();
    s.classId=get(v,"vst3ClassId").toString().toUpperCase();
    s.deviceName=get(v,"deviceName").toString();
    s.manufacturer=get(v,"manufacturer").toString();
    s.preferredIdentifier=get(v,"preferredInstallation").toString();
    if (v.hasProperty("settingsA"))
        s.settingsA = v["settingsA"].isString() ? v["settingsA"].toString() : "invalid";
    auto id = get(v, "instanceId").toString();
    if (id.isNotEmpty())
        s.instanceId = id;
    each(get(v, "midiBindings"),
         [&](const V &item)
         {
             s.midiBindings.push_back({get(item, "parameterId").toString(),
                                       get(item, "parameterName").toString(),
                                       (int)get(item, "parameterIndex", -1), (int)get(item, "channel", 0),
                                       (int)get(item, "cc", -1)});
         });
    return s;
}
String legacyCompactPatch(const String &id)
{
    auto old = [](const char *name)
    {
        auto p = createBuiltin(name);
        MemoryBlock bytes;
        p->setCurrentProgram(0);
        for (auto *c : p->getParameters())
            if (auto *parameter = dynamic_cast<RangedAudioParameter *>(c);
                parameter && parameter->getParameterID() == "bandlimit")
                parameter->setValueNotifyingHost(0);
        p->getStateInformation(bytes);
        return bytes.toBase64Encoding();
    };
    if (id == "synth")
    {
        static const auto ember = old("synth");
        return ember;
    }
    if (id == "pad")
    {
        static const auto drift = old("pad");
        return drift;
    }
    return {};
}
V encodePoint(const Point& p)
{
    auto v=object();
    put(v,"beat",p.beat);put(v,"value",p.value);
    if(p.incomingValue>=0.f)put(v,"arrival",p.incomingValue);
    if(p.interpolation==Interpolation::hold)put(v,"curve","hold");
    if(p.interpolation==Interpolation::bezier)
    {
        put(v,"curve","bezier");put(v,"handle1",p.handle1);put(v,"handle2",p.handle2);
    }
    return v;
}
Point readPoint(const V& v,float fallback,float maximum)
{
    Point p{number(v,"beat",0,0,maxProjectQuarterNotes),float(number(v,"value",fallback,0,maximum))};
    if(v.hasProperty("arrival"))
    {
        const auto field=get(v,"arrival");
        const bool numeric=field.isInt() || field.isInt64() || field.isDouble();
        const double x=double(field);
        p.incomingValue=numeric && std::isfinite(x) && x>=0. && x<=maximum
                            ? float(x) : std::numeric_limits<float>::quiet_NaN();
    }
    const auto shape=get(v,"curve").toString();
    if(shape=="hold")p.interpolation=Interpolation::hold;
    if(shape=="bezier")
    {
        p.interpolation=Interpolation::bezier;
        p.handle1=float(number(v,"handle1",1./3.,-4,4));p.handle2=float(number(v,"handle2",2./3.,-4,4));
    }
    return p;
}
V encodeLane(const ParameterLane &lane)
{
    auto v = object();
    put(v, "id", lane.id);
    put(v, "instanceId", lane.instanceId);
    put(v, "parameterId", lane.parameterId);
    put(v, "parameterName", lane.parameterName);
    put(v, "deviceName", lane.deviceName);
    put(v, "parameterIndex", lane.parameterIndex);
    put(v, "initialValue", lane.initialValue);
    if(lane.discrete)put(v,"discrete",true);
    put(v, "enabled", lane.enabled);
    put(v, "points",
        list(lane.points, encodePoint));
    return v;
}
void readLanes(const V &data, std::vector<ParameterLane> &result)
{
    each(data,
         [&](const V &v)
         {
             ParameterLane lane;
             lane.discrete=get(v,"discrete",false);
             auto id = get(v, "id").toString();
             if (id.isNotEmpty())
                 lane.id = id;
             lane.instanceId = get(v, "instanceId").toString();
             lane.parameterId = get(v, "parameterId").toString();
             lane.parameterName = get(v, "parameterName").toString();
             lane.deviceName = get(v, "deviceName").toString();
             lane.parameterIndex = (int)number(v, "parameterIndex", -1, -1, 1000000);
             lane.initialValue = (float)number(v, "initialValue", 0, 0, 1);
             lane.enabled = (bool)get(v, "enabled", true);
             if (lane.instanceId.isEmpty() || (lane.parameterId.isEmpty() && lane.parameterIndex < 0))
                 return;
             each(get(v, "points"),
                  [&](const V &p)
                  {
                      lane.points.push_back(readPoint(p,0.f,1.f));
                  });
             std::stable_sort(lane.points.begin(), lane.points.end(),
                              [](auto l, auto r) { return l.beat < r.beat; });
             lane.points.erase(std::unique(lane.points.begin(), lane.points.end(),
                                           [](auto l, auto r) { return l.beat == r.beat; }),
                               lane.points.end());
             result.push_back(std::move(lane));
         });
}
V encodeClipContent(const Clip &c, bool includeTakes)
{
    V v = object();
    put(v, "id", c.id);
    put(v, "name", c.name);
    put(v, "file", c.file);
    put(v, "beat", c.beat);
    put(v, "length", c.length);
    put(v, "offset", c.offset);
    if(c.timeLocked)put(v,"timeLocked",true);
    if (includeTakes && !c.midiComp.takes.empty())
        put(v, "midiComp", midiComp::encode(c));
    if (elastic::hasSettings(c)) put(v, "elastic", elastic::encode(c));
    if (clipGain::hasSettings(c.gain)) put(v,"gainStage",clipGain::encode(c.gain));
    if (!c.takes.empty())
    {
        put(v, "takes",
            list(c.takes,
                 [](const AudioTake &t)
                 {
                     auto item = object();
                     put(item, "id", t.id);
                     put(item, "name", t.name);
                     put(item, "file", t.file);
                     put(item, "start", t.start);
                     put(item, "offset", t.offset);
                     put(item, "length", t.length);
                     return item;
                 }));
        put(v, "compRanges",
            list(c.compRanges,
                 [](const CompRange &r)
                 {
                     auto item = object();
                     put(item, "takeId", r.takeId);
                     put(item, "start", r.start);
                     put(item, "end", r.end);
                     return item;
                 }));
        put(v, "crossfadeMs", c.crossfadeMs);
        put(v, "compOrigin", c.compOrigin);
    }
    put(v, "notes",
        list(c.notes,
             [](const Note &n)
             {
                 auto o = object();
                 put(o, "pitch", n.pitch);
                 put(o, "beat", n.beat);
                 put(o, "length", n.length);
                 put(o, "velocity", n.velocity);
                 if (n.channel != 1)
                     put(o, "channel", n.channel);
                 if (n.releaseVelocity != 0)
                     put(o, "releaseVelocity", n.releaseVelocity);
                 if (n.pedalCarry)
                     put(o, "pedalCarry", true);
                 if (n.soundingLimit >= 0)
                     put(o, "soundingLimit", n.soundingLimit);
                 if (n.sostenutoCapture)
                     put(o, "sostenutoCapture", true);
                 return o;
             }));
    if (c.midiTicksPerQuarter > 0)
        put(v, "midiTicksPerQuarter", c.midiTicksPerQuarter);
    if (!c.controls.empty())
        put(v, "midiControls",
            list(c.controls,
                 [](const MidiControl &m)
                 {
                     auto o = object();
                     static const char *const types[]{"cc", "pitchBend", "channelPressure", "polyPressure"};
                     put(o, "type", types[(int)m.type]);
                     put(o, "channel", m.channel);
                     put(o, "number", m.number);
                     put(o, "value", m.value);
                     if (m.restoreSostenuto)
                         put(o, "restoreSostenuto", true);
                     put(o, "beat", m.beat);
                     return o;
                 }));
    return v;
}

V encodeClip(const Clip &c)
{
    auto row = encodeClipContent(c, true);
    if (c.clipGroupId.isNotEmpty()) put(row, "clipGroupId", c.clipGroupId);
    if (c.partFit)
    {
        const auto& fit = *c.partFit;
        auto review = object();
        put(review, "version", 1);
        put(review, "clipId", fit.clipId);
        put(review, "source", fit.source);
        put(review, "requestId", fit.requestId);
        put(review, "audioSHA256", fit.audioSHA256);
        put(review, "firstFrame", fit.frames.getStart());
        put(review, "endFrame", fit.frames.getEnd());
        put(review, "sourceFrames", fit.sourceFrames);
        put(review, "sourceBytes", fit.sourceBytes);
        put(review, "sampleRate", fit.sampleRate);
        put(review, "channels", fit.channels);
        put(review, "firstBeat", fit.destination.getStart());
        put(review, "endBeat", fit.destination.getEnd());
        put(review, "pitchSemitones", fit.pitchSemitones);
        put(review, "anchors", list(fit.anchors, [](const auto& anchor) {
            auto item = object();
            put(item, "frame", anchor.sourceFrame);
            put(item, "beat", anchor.projectBeat);
            return item;
        }));
        put(row, "partFit", review);
    }
    return row;
}

PartFitMetadata decodePartFit(const V& review)
{
    const auto integer = [](const V& field) { return field.isInt() || field.isInt64(); };
    const auto numeric = [&](const V& field) { return integer(field) || field.isDouble(); };
    if (!review.isObject() || !review["version"].isInt() || int(review["version"]) != 1) return {};
    for (const auto* key : {"clipId", "source", "requestId", "audioSHA256"})
        if (!review[key].isString()) return {};
    for (const auto* key : {"firstFrame", "endFrame", "sourceFrames", "sourceBytes", "channels"})
        if (!integer(review[key])) return {};
    for (const auto* key : {"firstBeat", "endBeat", "sampleRate", "pitchSemitones"})
        if (!numeric(review[key]) || !std::isfinite(double(review[key]))) return {};
    const auto first = int64(review["firstFrame"]), last = int64(review["endFrame"]);
    const auto start = double(review["firstBeat"]), end = double(review["endBeat"]);
    const auto* list = review["anchors"].getArray();
    if (first < 0 || last <= first || start < 0. || end <= start || !list || size_t(list->size()) > maxPartFitAnchors)
        return {};
    PartFitMetadata fit;
    fit.clipId = review["clipId"].toString();
    fit.source = review["source"].toString();
    fit.requestId = review["requestId"].toString();
    fit.audioSHA256 = review["audioSHA256"].toString();
    fit.frames = {first, last};
    fit.sourceFrames = int64(review["sourceFrames"]);
    fit.sourceBytes = int64(review["sourceBytes"]);
    fit.sampleRate = double(review["sampleRate"]);
    fit.pitchSemitones = double(review["pitchSemitones"]);
    fit.channels = int(review["channels"]);
    fit.destination = {start, end};
    for (const auto& item : *list)
    {
        if (!item.isObject() || !integer(item["frame"]) || !numeric(item["beat"]) ||
            !std::isfinite(double(item["beat"]))) return {};
        fit.anchors.push_back({int64(item["frame"]), double(item["beat"])});
    }
    return fit;
}

Result readTakeStack(const V &record, Clip &clip)
{
    auto numeric = [](const V &field) { return field.isDouble() || field.isInt() || field.isInt64(); };
    auto objects = [](const V &field)
    {
        const auto *items = field.getArray();
        return field.isVoid() || (items && std::all_of(items->begin(), items->end(),
                                                       [](const V &item) { return item.isObject(); }));
    };
    const auto takes = get(record, "takes"), ranges = get(record, "compRanges");
    const auto crossfade = get(record, "crossfadeMs", 5.), anchor = get(record, "compOrigin", 0.);
    if (!objects(takes) || !objects(ranges) || !numeric(crossfade) || !numeric(anchor))
        return Result::fail("The clip has invalid take stack data.");
    clip.crossfadeMs = (double)crossfade;
    clip.compOrigin = (double)anchor;
    if (auto *items = takes.getArray())
        for (const auto &item : *items)
        {
            const auto id = get(item, "id"), file = get(item, "file");
            const auto start = get(item, "start", 0.), offset = get(item, "offset", 0.),
                       length = get(item, "length", -1.);
            if (!id.isString() || !file.isString() || !numeric(start) || !numeric(offset) || !numeric(length))
                return Result::fail("An audio take is missing its source or time information.");
            clip.takes.push_back({id.toString(), get(item, "name").toString(),
                                  file.toString().replaceCharacter('\\', '/'), (double)start, (double)offset,
                                  (double)length});
        }
    if (auto *items = ranges.getArray())
        for (const auto &item : *items)
        {
            const auto id = get(item, "takeId"), start = get(item, "start"), end = get(item, "end");
            if (!id.isString() || !numeric(start) || !numeric(end))
                return Result::fail("A take splice is missing its source or interval.");
            clip.compRanges.push_back({id.toString(), (double)start, (double)end});
        }
    return Result::ok();
}

Result validateClips(const Session &session)
{
    bool invalidIdentity=false;
    visitDeviceSlots(session,[&](int,int,const PluginSlot& slot,const String& id){
        if((slot.classId.isNotEmpty() && (!validVstClassId(slot.classId) || !id.startsWith("VST3-"))) ||
           (slot.preferredIdentifier.isNotEmpty() && (!id.startsWith("VST3-") || !slot.preferredIdentifier.startsWith("VST3-"))))
            invalidIdentity=true;
    });
    if(invalidIdentity)return Result::fail("The project contains an invalid VST3 device identity.");
    for (const auto &track : session.tracks)
    {
        std::set<String> ids;
        if (auto valid = freeze::validate(track); valid.failed()) return valid;
        for (const auto &clip : track.clips)
        {
            if (!ids.insert(clip.id).second)
                return Result::fail("Two clips on the same track have the same ID.");
            for (const auto &note : clip.notes)
                if (note.channel < 1 || note.channel > 16 || !std::isfinite(note.releaseVelocity) ||
                    note.releaseVelocity < 0 || note.releaseVelocity > 1 ||
                    (note.soundingLimit != -1. &&
                     (!std::isfinite(note.soundingLimit) || note.soundingLimit <= note.beat ||
                      note.soundingLimit > maxProjectQuarterNotes)) ||
                    ((note.pedalCarry || note.sostenutoCapture || note.soundingLimit >= 0) &&
                     track.type != "midi"))
                    return Result::fail(
                        "The MIDI clip contains an invalid note channel or release velocity.");
            for (const auto &m : clip.controls)
                if (!validMidiControl(m))
                    return Result::fail("The MIDI clip contains an invalid expression event.");
            if (!clip.midiComp.takes.empty() && track.type != "midi")
                return Result::fail("Only MIDI clips can store a MIDI take folder.");
            if (auto valid = midiComp::validate(clip); valid.failed())
                return valid;
            if (auto valid = comp::validate(clip); valid.failed())
                return valid;
            if(auto r=clipGain::validate(clip);r.failed())return r;
            if(clipGain::hasSettings(clip.gain) && track.type!="audio")return Result::fail("Clip gain requires an audio track.");
            if (elastic::hasSettings(clip))
            {
                if (track.type != "audio") return Result::fail("Only audio clips can store elastic settings.");
                if (auto valid = elastic::validate(clip); valid.failed()) return valid;
            }
        }
    }
    return Result::ok();
}
V encodeTrack(const Track &t)
{
    V v = object();
    put(v, "name", t.name);
    put(v, "id", t.id);
    put(v, "type", t.type);
    if(t.type=="instrumentOutput"){put(v,"instrumentSourceId",t.instrumentSourceId);put(v,"instrumentBus",t.instrumentBus);}
    if (!t.audioInput.automatic()) put(v, "audioInputChannels", encodeAudioInputRoute(t.audioInput));
    if (t.freeze) put(v, "freeze", freeze::encode(*t.freeze));
    if (t.outputId.isNotEmpty())
        put(v, "outputId", t.outputId);
    put(v, "instrument", t.instrument);
    put(v, "colour", t.colour.toString());
    put(v, "rowHeight", t.rowHeight);
    put(v, "waveformScale", t.waveformScale);
    if (t.type == "group" && t.groupInputsFolded) put(v, "groupInputsFolded", true);
    put(v, "gain", t.gain);
    put(v, "pan", t.pan);
    put(v, "mute", t.mute);
    put(v, "solo", t.solo);
    put(v, "armed", t.armed);
    put(v, "clips", list(t.clips, encodeClip));
    put(v, "inserts", list(t.inserts, slot));
    put(v, "postFx", list(t.postFx, slot));
    put(v, "instrumentPlugin", slot(t.instrumentPlugin));
    put(v, "parameterLanes", list(t.parameterLanes, encodeLane));
    if (!t.sends.empty())
        put(v, "sends",
            list(t.sends,
                 [](const Send &send)
                 {
                     auto item = object();
                     put(item, "targetId", send.targetId);
                     put(item, "gain", send.gain);
                     put(item, "preFader", send.preFader);
                     put(item, "enabled", send.enabled);
                     if (!send.automation.empty())
                         put(item, "automation",
                             list(send.automation, encodePoint));
                     if (send.balance != 0.f)
                         put(item, "balance", send.balance);
                     if (!send.balanceAutomation.empty())
                         put(item, "balanceAutomation", list(send.balanceAutomation, encodePoint));
                     return item;
                 }));
    put(v, "automation",
        list(t.automation, encodePoint));
    if (!t.panAutomation.empty())
        put(v, "panAutomation", list(t.panAutomation, encodePoint));
    return v;
}
enum class NewRoute
{
    none,
    send,
    sidechain,
    output
};
bool summingBus(const Track &t)
{
    return t.type == "return" || t.type == "group";
}
// Summing buses are rendered after their inputs. A return used as an external key must also precede
// the keyed channel. Regular dry sidechain taps are already available in the source pass.
Result routing(const Session &s, std::vector<int> &result, const String &extraSource = {},
               const String &extraTarget = {}, NewRoute proposed = NewRoute::none, const StringArray* batch = nullptr)
{
    if(auto valid=instrumentOutputs::validate(s);valid.failed())return valid;
    const auto n = s.tracks.size();
    std::map<String, int> indices;
    std::vector<std::set<int>> edges(n);
    std::vector<int> parents(n);
    for (size_t i = 0; i < n; ++i)
        if (s.tracks[i].id.isEmpty() || !indices.emplace(s.tracks[i].id, (int)i).second)
            return Result::fail("Mixer channel IDs must be unique.");
    auto edge = [&](int source, int target)
    {
        if (edges[(size_t)source].insert(target).second)
            ++parents[(size_t)target];
    };
    for (size_t i = 0; i < n; ++i)
    {
        const auto &t = s.tracks[i];
        const bool replaceOutput = proposed == NewRoute::output && (batch ? batch->contains(t.id) : t.id == extraSource);
        const auto &output = replaceOutput ? extraTarget : t.outputId;
        if (output.isNotEmpty())
        {
            auto dest = indices.find(output);
            if (dest == indices.end() || s.tracks[(size_t)dest->second].type != "group")
                return Result::fail("Primary output from '" + t.name + "' targets a missing group.");
            edge((int)i, dest->second);
        }
        std::set<String> targets;
        for (const auto &send : t.sends)
        {
            auto it = indices.find(send.targetId);
            if (it == indices.end() || s.tracks[(size_t)it->second].type != "return")
                return Result::fail("Send from '" + t.name + "' targets a missing FX return.");
            if (!targets.insert(send.targetId).second)
                return Result::fail("Duplicate send from '" + t.name + "' to the same FX return.");
            edge((int)i, it->second);
        }
        for (const auto *chain : {&t.inserts, &t.postFx})
            for (const auto &fx : *chain)
            {
                if (chain == &t.inserts && t.freeze && freeze::ownsSlot(t, int(&fx - chain->data())))
                    continue;
                if (auto it = indices.find(fx.sidechainTrackId); it != indices.end())
                {
                    if (summingBus(s.tracks[(size_t)it->second]) && it->second != (int)i)
                        edge(it->second, (int)i);
                }
            }
    }
    if (proposed == NewRoute::output && !batch && indices.find(extraSource) == indices.end())
        return Result::fail("Select a mixer channel.");
    if (proposed == NewRoute::send || proposed == NewRoute::sidechain)
    {
        auto from = indices.find(extraSource), to = indices.find(extraTarget);
        if (from == indices.end() || to == indices.end())
            return Result::fail("Select a valid mixer route.");
        if (proposed == NewRoute::send)
        {
            if (s.tracks[(size_t)to->second].type != "return")
                return Result::fail("A send requires an FX return.");
            edge(from->second, to->second);
        }
        else if (summingBus(s.tracks[(size_t)from->second]) && from->second != to->second)
            edge(from->second, to->second);
    }
    std::priority_queue<int, std::vector<int>, std::greater<int>> ready;
    std::vector<int> order;
    order.reserve(n);
    for (size_t i = 0; i < n; ++i)
        if (parents[i] == 0)
            ready.push((int)i);
    while (!ready.empty())
    {
        int i = ready.top();
        ready.pop();
        order.push_back(i);
        for (int dest : edges[(size_t)i])
            if (--parents[(size_t)dest] == 0)
                ready.push(dest);
    }
    if (order.size() != n)
        return Result::fail("This mixer route creates an audio feedback cycle.");
    result = std::move(order);
    return Result::ok();
}
} // namespace
namespace channelRack::codec
{
juce::var device(const PluginSlot& value) { return slot(value); }
PluginSlot device(const juce::var& value) { return readSlot(value); }
juce::var lane(const ParameterLane& value) { return encodeLane(value); }
void lane(const juce::var& value, std::vector<ParameterLane>& result)
{
    readLanes(juce::var(juce::Array<juce::var>{value}), result);
}
} // namespace channelRack::codec

var freeze::detail::clips(const Track& track)
{
    return list(track.clips,
                [&](const Clip &c)
                {
                    auto v =
                        encodeClipContent(c, false); // Only the selected performance reaches the instrument.
                    v.getDynamicObject()->removeProperty("name");
                    if (auto *takes = v["takes"].getArray())
                        for (auto &t : *takes)
                            t.getDynamicObject()->removeProperty("name");
                    return v;
                });
}
var freeze::detail::curve(const std::vector<Point>& points) { return list(points, encodePoint); }
var freeze::detail::device(const PluginSlot& p, const Track& track)
{
    auto v = slot(p);
    // Installation and discovery metadata do not change the authored processing being frozen.
    for(auto key:{"vst3ClassId","deviceName","manufacturer","preferredInstallation"})v.getDynamicObject()->removeProperty(key);
    Array<var> lanes;
    for (const auto& lane : track.parameterLanes)
        if (lane.instanceId == p.instanceId)
        {
            auto row = encodeLane(lane);
            for (auto key : {"name", "id", "parameterName", "deviceName"})
                row.getDynamicObject()->removeProperty(key);
            lanes.add(row);
        }
    put(v, "lanes", lanes);
    return v;
}
Track makeTrack(const String &type, const String &name, int index)
{
    constexpr uint32 colours[] = {0xffff936c, 0xff45debd, 0xffab93ff, 0xffffbe61, 0xff74acff, 0xffe781ae};
    Track t;
    t.name = name;
    t.type = type;
    t.colour = Colour(colours[static_cast<size_t>(jmax(0, index)) % 6]);
    if (type == "midi")
        t.instrument = "synth";
    if (type == "return" || type == "group" || type == "instrumentOutput")
        t.gain = 1.f;
    return t;
}
Result channelRenderOrder(const Session &s, std::vector<int> &order)
{
    return routing(s, order);
}
std::vector<int> masterFeedTracks(const Session &s)
{
    std::vector<int> result;
    for (size_t i = 0; i < s.tracks.size(); ++i)
        if (s.tracks[i].outputId.isEmpty())
            result.push_back((int)i);
    return result;
}
bool canRouteOutputTo(const Session &s, const String &source, const String &target)
{
    std::vector<int> order;
    return !source.isEmpty() && routing(s, order, source, target, NewRoute::output).wasOk();
}

namespace
{
bool validOutputSelection(const Session& s, const StringArray& ids)
{
    if (ids.size() < 2) return false;
    std::set<String> unique;
    for (const auto& id : ids)
        if (id.isEmpty() || !unique.insert(id).second ||
            std::none_of(s.tracks.begin(), s.tracks.end(), [&](const auto& track) { return track.id == id; }))
            return false;
    return true;
}
}

Result validateOutputBatch(const Session& s, const StringArray& sources, const String& destination)
{
    if (!validOutputSelection(s, sources)) return Result::fail("Choose two or more available mixer channels.");
    std::vector<int> order;
    return routing(s, order, {}, destination, NewRoute::output, &sources);
}

Result routeOutputBatch(Session& s, const StringArray& sources, const String& destination)
{
    if (auto valid = validateOutputBatch(s, sources, destination); valid.failed()) return valid;
    for (auto& track : s.tracks)
        if (sources.contains(track.id)) track.outputId = destination;
    return Result::ok();
}

std::optional<String> commonOutput(const Session& s, const StringArray& sources)
{
    if (!validOutputSelection(s, sources)) return {};
    std::optional<String> output;
    for (const auto& track : s.tracks)
        if (sources.contains(track.id))
        {
            if (output && *output != track.outputId) return {};
            output = track.outputId;
        }
    return output;
}

Result groupOutputBatch(Session& s, const StringArray& sources, const String& name, int& group)
{
    const auto downstream = commonOutput(s, sources);
    if (!downstream) return Result::fail("Select channels that share the same output to insert a group bus.");
    const auto label = name.trim();
    if (label.isEmpty()) return Result::fail("Give the group bus a name.");
    std::vector<int> order;
    if (auto valid = channelRenderOrder(s, order); valid.failed()) return valid;
    const auto index = int(s.tracks.size());
    auto bus = makeTrack("group", label, index);
    bus.outputId = *downstream;
    const auto id = bus.id;
    s.tracks.push_back(std::move(bus));
    for (auto& track : s.tracks)
        if (sources.contains(track.id)) track.outputId = id;
    group = index;
    return Result::ok();
}

bool canSendTo(const Session &s, const String &source, const String &target)
{
    std::vector<int> order;
    return source.isNotEmpty() && target.isNotEmpty() && routing(s, order, source, target, NewRoute::send).wasOk();
}
bool canSidechainFrom(const Session &s, int track, const String &source)
{
    if (source.isEmpty())
        return true;
    if (track == -1)
        return std::any_of(s.tracks.begin(), s.tracks.end(), [&](const auto &t) { return t.id == source; });
    std::vector<int> order;
    return isPositiveAndBelow(track, (int)s.tracks.size()) &&
           routing(s, order, source, s.tracks[(size_t)track].id, NewRoute::sidechain).wasOk();
}
void disconnectSidechains(Session &s, const String &removedTrack)
{
    String parent;
    auto removed =
        std::find_if(s.tracks.begin(), s.tracks.end(), [&](const auto &t) { return t.id == removedTrack; });
    if (removed != s.tracks.end() && removed->type == "group" && removed->outputId != removedTrack &&
        std::any_of(s.tracks.begin(), s.tracks.end(),
                    [&](const auto &t) { return t.id == removed->outputId && t.type == "group"; }))
        parent = removed->outputId;
    const auto clear = [&](auto &slots, size_t first = 0)
    {
        for (size_t i=std::min(first,slots.size());i<slots.size();++i)
        {
            auto& fx=slots[i];
            if (fx.sidechainTrackId == removedTrack)
                fx.sidechainTrackId.clear();
        }
    };
    for (auto &track : s.tracks)
    {
        if (track.outputId == removedTrack)
            track.outputId = parent;
        // The original baked device keeps its route for thaw, undo and relinking. Its frozen audio
        // continues to work when the external key channel is temporarily unavailable.
        clear(track.inserts,track.freeze ? track.freeze->insertIds.size() : 0);
        clear(track.postFx);
        track.sends.erase(std::remove_if(track.sends.begin(), track.sends.end(),
                                         [&](const auto &send) { return send.targetId == removedTrack; }),
                          track.sends.end());
    }
    clear(s.masterInserts);
    clear(s.masterPostFx);
}
Result createLayout(const File &directory)
{
    for (auto path : {"Sources/Audio", "Sources/MIDI", "Sources/Recordings", "Sources/Generations/Requests",
                      "Mixdowns", "Stems"})
        if (auto result = directory.getChildFile(path).createDirectory(); result.failed())
            return result;
    return Result::ok();
}
File sessionFile(const Session &s)
{
    return s.folder.getChildFile(s.manifestName);
}
File versionDirectory(const Session &s)
{
    return s.folder.getChildFile("Versions").getChildFile(s.manifestName + " saves");
}
Array<File> savedVersions(const Session &s)
{
    auto files = versionDirectory(s).findChildFiles(File::findFiles, false, "*.undercutversion");
    std::sort(files.begin(), files.end(),
              [](const File &a, const File &b) { return a.getFileName() > b.getFileName(); });
    return files;
}
namespace
{
bool validSettingsA(const Session& session, int version = 21)
{
    bool valid = true;
    visitDeviceSlots(session, [&](int, int slot, const PluginSlot& effect, const String& id) {
        if (effect.settingsA.isNotEmpty())
            valid = valid && version >= 21 && slot != -1 && id.isNotEmpty() && deviceComparison::validState(effect.settingsA);
    });
    return valid;
}
Result validateForSave(const Session &session)
{
    if (!validSettingsA(session)) return Result::fail("Invalid saved effect settings A.");
    for (const auto& track : session.tracks)
        if (!track.audioInput.valid() || (!track.audioInput.automatic() && track.type != "audio"))
            return Result::fail("Invalid recording input assignment.");
    if(!sectionAutomation::validIncoming(session))return Result::fail("Invalid automation splice endpoint.");
    if (!sectionAutomation::validPanAutomation(session)) return Result::fail("Invalid pan automation.");
    if (!sectionAutomation::validSendBalance(session)) return Result::fail("Invalid send balance automation.");
    if(!std::isfinite(session.freezeTailSeconds) || (session.freezeTailSeconds!= -1 && (session.freezeTailSeconds<0 || session.freezeTailSeconds>120)))
        return Result::fail("Choose an automatic freeze tail or 0 to 120 seconds.");
    if(session.bars<1 || session.bars>maxProjectBars)return Result::fail("The arrangement exceeds the supported bar count.");
    if(auto valid=validateConductor(session);valid.failed())return valid;
    if(auto valid=sectionMarkers::validate(session);valid.failed())return valid;
    if(auto valid=midiMap::validate(session);valid.failed())return valid;
    if (auto valid = validateClips(session); valid.failed())
        return valid;
    std::vector<int> order;
    return channelRenderOrder(session, order);
}
V encodeSession(const Session &s)
{
    auto v = object();
    put(v, "format", "Undercut Session");
    put(v, "artwork", s.artwork);
    const bool hasElastic = std::any_of(s.tracks.begin(), s.tracks.end(), [](const Track& t)
    {
        return std::any_of(t.clips.begin(), t.clips.end(), elastic::hasSettings);
    });
    const bool frozen = std::any_of(s.tracks.begin(), s.tracks.end(),
                                    [](const Track& t) { return t.freeze.has_value(); });
    const bool needsExactMidi = std::any_of(
        s.tracks.begin(), s.tracks.end(),
        [](const Track &t)
        {
            if (t.type != "midi") return false;
            return std::any_of(
                t.clips.begin(), t.clips.end(),
                [](const Clip &c)
                {
                    return c.length < .001 || !c.midiComp.takes.empty() ||
                           std::any_of(
                               c.notes.begin(), c.notes.end(), [](const Note &n)
                               { return n.length < .001 || n.pedalCarry || n.soundingLimit >= 0. || n.sostenutoCapture; }) ||
                           std::any_of(c.controls.begin(), c.controls.end(),
                                       [](const MidiControl &m) { return m.restoreSostenuto; });
                });
        });
    const bool hasGain=std::any_of(s.tracks.begin(),s.tracks.end(),[](const Track& t){
        return std::any_of(t.clips.begin(),t.clips.end(),[](const Clip& c){return clipGain::hasSettings(c.gain);});
    });
    bool deviceIdentity=false;
    visitDeviceSlots(s,[&](int,int,const PluginSlot& p,const String&){deviceIdentity|=p.classId.isNotEmpty() || p.deviceName.isNotEmpty() || p.manufacturer.isNotEmpty() || p.preferredIdentifier.isNotEmpty();});
    const bool sectionFeatures = !s.sections.empty() || sectionAutomation::usesIncoming(s) ||
        std::any_of(s.tempos.begin(),s.tempos.end(),[](const TempoEvent& p){return p.incomingBpm > 0.;});
    sectionMarkers::encode(v,s);
    bool externalSampler=false;
    visitDeviceSlots(s,[&](int,int,const PluginSlot& p,const String&){externalSampler|=p.samplerState!=nullptr && p.state.isEmpty();});
    const bool auxAudio=std::any_of(s.tracks.begin(),s.tracks.end(),[](const auto& t){return t.type=="instrumentOutput" || (t.freeze && !t.freeze->outputs.empty());});
    const bool inputRoutes = std::any_of(s.tracks.begin(), s.tracks.end(), [](const auto& t) { return !t.audioInput.automatic(); });
    const bool automatedPan = std::any_of(s.tracks.begin(), s.tracks.end(), [](const Track& t) { return !t.panAutomation.empty(); });
    const bool sendBalance = std::any_of(s.tracks.begin(), s.tracks.end(), [](const Track& t) {
        return std::any_of(t.sends.begin(), t.sends.end(), [](const Send& a) {
            return a.balance != 0.f || !a.balanceAutomation.empty();
        });
    });
    bool deviceComparison = false;
    visitDeviceSlots(s, [&](int, int, const PluginSlot& slot, const String&) { deviceComparison |= slot.settingsA.isNotEmpty(); });
    put(v, "version", deviceComparison ? 21 : sendBalance ? 20 : automatedPan ? 19 : inputRoutes ? 18 : auxAudio ? 17 : externalSampler ? 16 : sectionFeatures ? 15 : deviceIdentity ? 14 : hasGain ? 13 : needsExactMidi ? 12 : frozen ? 11 : (hasElastic ? 10 : 9));
    put(v, "cycleMidiTakes", s.cycleMidiTakes);
    if(s.conductorView>=0)put(v,"conductorVisible",s.conductorView!=0);
    if(!s.tempos.empty() || !s.meters.empty() || s.initialNumerator!=4 || s.initialDenominator!=4)put(v,"conductor",conductorSettings(s));
    put(v, "name", s.name);
    put(v, "bpm", s.bpm);
    put(v, "bars", s.bars);
    put(v, "measureMixdown", s.measureMixdown);
    put(v, "exportTailSeconds", s.exportTailSeconds);
    if(s.freezeTailSeconds>=0)put(v,"freezeTailSeconds",s.freezeTailSeconds);
    put(v, "renderRate", s.renderRate);
    put(v, "renderBits", s.renderBits);
    put(v, "songStart", s.songStart);
    put(v, "songEnd", s.songEnd);
    put(v, "loopStart", s.loopStart);
    put(v, "loopEnd", s.loopEnd);
    put(v, "snapGrid", s.snapGrid);
    put(v, "tripletGrid", s.tripletGrid);
    put(v, "loopEnabled", s.loopEnabled);
    put(v, "timeInSeconds", s.timeInSeconds);
    put(v, "cycleAudioTakes", s.cycleAudioTakes);
    put(v, "compensateRecording", s.compensateRecording);
    if (s.recordCountIn) put(v, "recordCountIn", true);
    put(v, "extraRecordingOffset", s.extraRecordingOffset);
    put(v, "master", s.master);
    if(!s.grooves.empty())put(v,"grooves",list(s.grooves,groove::encode));
    put(v, "tracks", list(s.tracks, encodeTrack));
    put(v, "masterInserts", list(s.masterInserts, slot));
    put(v, "masterPostFx", list(s.masterPostFx, slot));
    put(v, "masterParameterLanes", list(s.masterParameterLanes, encodeLane));
    return v;
}
File newRevision(const Session &session, const String &name)
{
    auto stamp = Time::getCurrentTime().toISO8601(true).replaceCharacters(":.", "--");
    auto title = File::createLegalFileName(name).trim().substring(0, 70);
    if (title.isNotEmpty()) stamp += " " + title;
    return versionDirectory(session).getChildFile(stamp + " " + Uuid().toString() + ".undercutversion");
}
} // namespace

String sessionSnapshotDigest(const Session& session)
{
    const auto text = JSON::toString(encodeSession(session), true, 17);
    return SHA256(text.toRawUTF8(), text.getNumBytesAsUTF8()).toHexString();
}

namespace
{
Result writeManifest(const Session& s,const File& target,const File& mediaRoot, const String& recoveryBaseline = {})
{
    bool sampleMedia=false;
    visitDeviceSlots(s,[&](int,int,const PluginSlot&,const String& id){sampleMedia|=id=="meridian" || id=="builtin:meridian";});
    auto write = [&](const Session& model) {
        auto document = encodeSession(model);
        if (recoveryBaseline.isEmpty())
            return target.replaceWithText(JSON::toString(document), false, false, "\n")
                ? Result::ok() : Result::fail("Could not write the project manifest.");
        put(document, "recoveryBaselineSHA256", recoveryBaseline);
        FileOutputStream output(target);
        const auto complete = output.openedOk() && output.writeText(JSON::toString(document, true, 17), false, false, "\n");
        output.flush();
        return complete && output.getStatus().wasOk() ? Result::ok() : Result::fail("Could not write the recovery snapshot.");
    };
    if(!sampleMedia)return write(s);
    Session disk=s;
    if(mediaRoot!=File{}){if(auto r=samplerFiles::collect(disk,mediaRoot);r.failed())return r;}
    else samplerFiles::inlineAvailable(disk);
    return write(disk);
}
}

namespace projectRecovery
{
FileState FileState::capture(const File& file)
{
    if (file == File{}) return {};
    if (file.isSymbolicLink() || file.isDirectory()) return {file, -2, {}, 0};
    if (!file.existsAsFile()) return {file, -1, {}, 0};
    return {file, file.getSize(), file.getLastModificationTime(), file.getFileIdentifier()};
}

bool FileState::matchesDisk() const
{
    const auto current = capture(file);
    return bytes == current.bytes && modified == current.modified && identity == current.identity;
}

File snapshotFile(const File& baseline)
{
    if (baseline == File{}) return {};
    const auto name = baseline.getFileName();
    const auto id = SHA256(name.toRawUTF8(), name.getNumBytesAsUTF8()).toHexString();
    return baseline.getSiblingFile(".undercut-recovery-" + id.substring(0, 32) + ".undercutrecovery");
}

namespace
{
String baselineDigest(const FileState& baseline)
{
    if (!baseline.present() || !baseline.matchesDisk()) return {};
    auto input = baseline.file.createInputStream();
    if (!input || !input->openedOk()) return {};
    const auto sha = SHA256(*input).toHexString();
    return input->getStatus().wasOk() && input->getPosition() == baseline.bytes && baseline.matchesDisk() ? sha : String{};
}
}

Result stage(const Session& session, const FileState& baseline, const File& temporary)
{
    if (sessionFile(session) != baseline.file || temporary.getParentDirectory() != session.folder ||
        temporary == snapshotFile(baseline.file) || temporary.exists() || temporary.isSymbolicLink())
        return Result::fail("Could not prepare this project's recovery snapshot.");
    const auto sha = baselineDigest(baseline);
    if (sha.isEmpty()) return Result::fail("The saved project changed. Save before writing a new recovery snapshot.");
    if (auto valid = validateForSave(session); valid.failed()) return valid;
    return writeManifest(session, temporary, session.folder, sha);
}

Result publish(const FileState& baseline, const FileState& previous, const File& temporary)
{
    InterProcessLock lock("Undercut-project-" + String::toHexString(baseline.file.getFullPathName().hashCode64()));
    if (!lock.enter(0)) return Result::fail("Another process is saving this project.");
    ScopeGuard unlock{[&] { lock.exit(); }};
    if (!baseline.matchesDisk() || !previous.matchesDisk() || previous.bytes < -1 ||
        previous.file != snapshotFile(baseline.file) || temporary == baseline.file || temporary == previous.file ||
        temporary.getParentDirectory() != baseline.file.getParentDirectory() || !FileState::capture(temporary).present())
        return Result::fail("The saved project or recovery snapshot changed on disk.");
    return temporary.replaceFileIn(previous.file) ? Result::ok() : Result::fail("Could not publish the recovery snapshot.");
}

Result load(const FileState& baseline, const FileState& snapshot, Session& output)
{
    if (snapshot.file != snapshotFile(baseline.file) || !snapshot.present() || !snapshot.matchesDisk())
        return Result::fail("The recovery snapshot changed. Reopen the project to check again.");
    const auto sha = baselineDigest(baseline);
    if (sha.isEmpty() || get(JSON::parse(snapshot.file), "recoveryBaselineSHA256").toString() != sha)
        return Result::fail("The recovery snapshot belongs to a different saved revision.");
    Session restored;
    if (auto result = loadSession(snapshot.file, restored); result.failed()) return result;
    if (!baseline.matchesDisk() || !snapshot.matchesDisk()) return Result::fail("The project changed while opening recovery.");
    restored.manifestName = baseline.file.getFileName();
    output = std::move(restored);
    return Result::ok();
}

bool remove(const FileState& baseline, const FileState& snapshot)
{
    if (snapshot.file != snapshotFile(baseline.file) || !snapshot.present()) return false;
    InterProcessLock lock("Undercut-project-" + String::toHexString(baseline.file.getFullPathName().hashCode64()));
    if (!lock.enter(0)) return false;
    ScopeGuard unlock{[&] { lock.exit(); }};
    return snapshot.matchesDisk() && snapshot.file.deleteFile();
}
}

Result saveSessionSnapshot(const Session &s, const File &file,const File& collectedMediaRoot)
{
    if (auto valid = validateForSave(s); valid.failed())
        return valid;
    if (auto result = file.getParentDirectory().createDirectory(); result.failed())
        return result;
    TemporaryFile staged(file);
    auto root=collectedMediaRoot;
    if(root==File{} && file.isAChildOf(s.folder))root=s.folder;
    if(auto r=writeManifest(s,staged.getFile(),root);r.failed())return r;
    if (!publishNewFile(staged.getFile(), file))
        return Result::fail("Could not preserve the working session before editing.");
    return Result::ok();
}
Result saveWorkingVersion(const Session &s, const String &name)
{
    return saveSessionSnapshot(s,newRevision(s,name));
}
Result saveSession(const Session &s)
{
    if (auto valid = validateForSave(s); valid.failed())
        return valid;
    if (auto result = createLayout(s.folder); result.failed())
        return result;
    const auto target = sessionFile(s);
    TemporaryFile tmp(target);
    if(auto r=writeManifest(s,tmp.getFile(),s.folder);r.failed())return r;
    static CriticalSection inProcessSaves;
    const ScopedLock localLock(inProcessSaves);
    InterProcessLock saveLock("Undercut-project-" + String::toHexString(target.getFullPathName().hashCode64()));
    if (!saveLock.enter(300))
        return Result::fail("Another process is saving this project.");
    ScopeGuard unlock{[&] { saveLock.exit(); }};
    if (target.existsAsFile())
    {
        if (tmp.getFile().hasIdenticalContentTo(target))
            return Result::ok();
        auto versions = versionDirectory(s);
        if (auto r = versions.createDirectory(); r.failed())
            return r;
        auto revision = newRevision(s, {});
        TemporaryFile staged(revision);
        if (!target.copyFileTo(staged.getFile()) || !publishNewFile(staged.getFile(), revision))
            return Result::fail(
                "Could not preserve the previous save. The existing project is still in place.");
    }
    if (!tmp.overwriteTargetFileWithTemporary())
        return Result::fail("Could not save the project in " + s.folder.getFullPathName());
    return Result::ok();
}
Result loadSession(const File &file, Session &destination,bool hydrateSamplerMedia)
{
    return loadSessionDocument(JSON::parse(file), file, destination, hydrateSamplerMedia);
}
Result loadSessionDocument(const var& v, const File& file, Session& destination, bool hydrateSamplerMedia)
{
    auto format = get(v, "format").toString();
    const int version = static_cast<int>(get(v, "version"));
    if (format != "Undercut Session" ||
        (version < 1 || version > 21) || !get(v, "tracks").isArray())
        return Result::fail("Select a supported Undercut session file (version 1 through 21).");
    Session s;
    s.folder = file.getParentDirectory();
    s.manifestName = file.getFileName();
    bool corruptGroove=false;std::set<String> grooveIds;
    each(get(v,"grooves"),[&](const V& item){
        GrooveTemplate g;
        if(groove::decode(item,g).failed() || !grooveIds.insert(g.id).second)corruptGroove=true;
        else s.grooves.push_back(std::move(g));
    });
    if(corruptGroove)return Result::fail("The project contains an invalid groove pattern.");
    s.name = get(v, "name", "Untitled").toString();
    s.artwork = get(v, "artwork").toString().replaceCharacter('\\', '/');
    if (s.artwork.isNotEmpty() &&
        (File::isAbsolutePath(s.artwork) || StringArray::fromTokens(s.artwork, "/", "").contains("..")))
        return Result::fail("This project has artwork outside its folder.");
    if(version<9)s.bpm=number(v,"bpm",108,30.,300.);
    else
    {
        const auto value=get(v,"bpm",108.);
        s.bpm=static_cast<double>(value);
        if((!value.isInt() && !value.isInt64() && !value.isDouble()) || !std::isfinite(s.bpm) || s.bpm<minimumTempo || s.bpm>maximumTempo)
            return Result::fail("Invalid initial project tempo.");
    }
    if(!get(v,"conductor").isVoid())if(auto r=readConductorSettings(get(v,"conductor"),s);r.failed())return r;
    s.bars = static_cast<int>(number(v, "bars", 8, 1, 65536));
    s.master = static_cast<float>(number(v, "master", 0.85, 0, 4));
    s.measureMixdown = get(v, "measureMixdown", false);
    s.exportTailSeconds = number(v, "exportTailSeconds", 0, 0, 120);
    if(v.hasProperty("freezeTailSeconds"))
    {
        const auto tail=v["freezeTailSeconds"];
        if(!(tail.isDouble()||tail.isInt()||tail.isInt64()) || !std::isfinite(double(tail)) || double(tail)<0 || double(tail)>120)
            return Result::fail("Invalid freeze tail.");
        s.freezeTailSeconds=double(tail);
    }
    const int rate = (int)number(v, "renderRate", 48000, 1, 384000);
    s.renderRate = rate == 44100 || rate == 88200 || rate == 96000 ? rate : 48000;
    const int bits = (int)number(v, "renderBits", 24, 1, 64);
    s.renderBits = bits == 16 || bits == 32 ? bits : 24;
    const double limit = ConductorMap(s).barStart(s.bars);
    s.songStart = number(v, "songStart", 0, 0, limit - 1. / 960.);
    s.loopStart = number(v, "loopStart", 0, 0, limit - 1. / 960.);
    s.songEnd = number(v, "songEnd", -1, -1, limit);
    s.loopEnd = number(v, "loopEnd", -1, -1, limit);
    if (s.songEnd >= 0)
        s.songEnd = jmax(s.songStart + 1. / 960., s.songEnd);
    if (s.loopEnd >= 0)
        s.loopEnd = jmax(s.loopStart + 1. / 960., s.loopEnd);
    s.snapGrid = number(v, "snapGrid", .25, 0, 4);
    if (s.snapGrid > 0)
        s.snapGrid = jmax(1. / 64., s.snapGrid);
    s.tripletGrid = get(v, "tripletGrid", false);
    s.loopEnabled = get(v, "loopEnabled", false);
    s.timeInSeconds = get(v, "timeInSeconds", false);
    if(v.getDynamicObject()->hasProperty("conductorVisible"))s.conductorView=bool(v["conductorVisible"])?1:0;
    s.cycleAudioTakes = get(v, "cycleAudioTakes", version >= 7);
    if (v.getDynamicObject()->hasProperty("cycleMidiTakes") && !v["cycleMidiTakes"].isBool())
        return Result::fail("Invalid MIDI loop recording preference.");
    s.cycleMidiTakes = bool(get(v, "cycleMidiTakes", version >= 12));
    s.compensateRecording = get(v, "compensateRecording", version >= 7);
    if (v.hasProperty("recordCountIn") && !v["recordCountIn"].isBool())
        return Result::fail("Invalid recording count-in preference.");
    s.recordCountIn = bool(get(v, "recordCountIn", false));
    s.extraRecordingOffset = int(number(v, "extraRecordingOffset", 0, -65536, 65536));
    bool invalidPath = false;
    auto takeStatus = Result::ok();
    each(get(v, "masterInserts"), [&](const V &a) { s.masterInserts.push_back(readSlot(a)); });
    each(get(v, "masterPostFx"), [&](const V &a) { s.masterPostFx.push_back(readSlot(a)); });
    readLanes(get(v, "masterParameterLanes"), s.masterParameterLanes);
    each(get(v, "tracks"),
         [&](const V &a)
         {
             auto t = makeTrack(get(a, "type", "audio").toString(), get(a, "name", "Track").toString(),
                                (int)s.tracks.size());
             t.id = get(a, "id", t.id).toString();
             if(t.type=="instrumentOutput" || a.hasProperty("instrumentSourceId") || a.hasProperty("instrumentBus"))
             {
                 const auto bus=get(a,"instrumentBus"), source=get(a,"instrumentSourceId");
                 if(version<17 || t.type!="instrumentOutput" || !a["id"].isString() || a["id"].toString().isEmpty() || !source.isString() || source.toString().isEmpty() ||
                    !(bus.isInt() || bus.isInt64()) || int64(bus)<=0 || int64(bus)>instrumentOutputs::maxBusIndex ||
                    !a["clips"].isArray() || !a["clips"].getArray()->isEmpty())
                     takeStatus=Result::fail("Invalid instrument-output source, bus number or clip content.");
                 else {t.instrumentSourceId=source.toString();t.instrumentBus=int(bus);}
             }
             t.outputId = get(a,"outputId").toString();
             if (a.hasProperty("audioInputChannels"))
             {
                 const auto route = decodeAudioInputRoute(a["audioInputChannels"]);
                 if (version < 18 || t.type != "audio" || !route)
                     takeStatus = Result::fail("Invalid recording input assignment.");
                 else
                     t.audioInput = *route;
             }
             t.instrument = get(a, "instrument", t.instrument).toString();
             t.colour = Colour::fromString(get(a, "colour", t.colour.toString()).toString());
             t.gain = static_cast<float>(number(a, "gain", 0.8, 0, 4));
             t.pan = static_cast<float>(number(a, "pan", 0, -1, 1));
             t.rowHeight = (int)number(a, "rowHeight", 0, 0, 560);
             t.waveformScale = (float)number(a, "waveformScale", 1, .125, 32);
             t.groupInputsFolded = t.type == "group" && a["groupInputsFolded"].isBool() && bool(a["groupInputsFolded"]);
             t.mute = get(a, "mute", false);
             t.solo = get(a, "solo", false);
             t.armed = get(a, "armed", false);
             t.instrumentPlugin = readSlot(get(a, "instrumentPlugin"));
             if (version < 4 && t.type == "midi" && t.instrumentPlugin.state.isEmpty())
             {
                 auto id =
                     t.instrumentPlugin.identifier.isEmpty() ? t.instrument : t.instrumentPlugin.identifier;
                 if (id.startsWith("builtin:"))
                     id = id.substring(8);
                 t.instrumentPlugin.state = legacyCompactPatch(id);
             }
             readLanes(get(a, "parameterLanes"), t.parameterLanes);
             each(get(a, "sends"),
                  [&](const V &e)
                  {
                      Send send{get(e, "targetId").toString(),
                                (float)number(e, "gain", .5, 0, 2),
                                (bool)get(e, "preFader", false),
                                (bool)get(e, "enabled", true),
                                {}};
                      each(get(e, "automation"),
                           [&](const V &p)
                           {
                               send.automation.push_back(readPoint(p,0.f,2.f));
                           });
                      std::stable_sort(send.automation.begin(), send.automation.end(),
                                       [](const auto &x, const auto &y) { return x.beat < y.beat; });
                      if (e.hasProperty("balance") || e.hasProperty("balanceAutomation"))
                      {
                          const auto curve = get(e, "balanceAutomation");
                          if (version < 20 || (!curve.isVoid() && !curve.isArray()))
                              takeStatus = Result::fail("Send balance requires a version 20 session.");
                          send.balance = float(number(e, "balance", 0., -1., 1.));
                          each(curve, [&](const V& p) {
                              send.balanceAutomation.push_back(readPoint(p, automation::panToUnit(send.balance), 1.f));
                          });
                          std::stable_sort(send.balanceAutomation.begin(), send.balanceAutomation.end(),
                                           [](const auto& x, const auto& y) { return x.beat < y.beat; });
                      }
                      t.sends.push_back(std::move(send));
                  });
             each(get(a, "inserts"), [&](const V &e) { t.inserts.push_back(readSlot(e)); });
             each(get(a, "postFx"), [&](const V &e) { t.postFx.push_back(readSlot(e)); });
             each(get(a, "automation"),
                  [&](const V &e)
                  {
                      t.automation.push_back(readPoint(e,1.f,4.f));
                  });
             std::stable_sort(t.automation.begin(), t.automation.end(),
                              [](auto l, auto r) { return l.beat < r.beat; });
             if (a.hasProperty("panAutomation"))
             {
                 const auto curve = get(a, "panAutomation");
                 if (version < 19 || !curve.isArray())
                     takeStatus = Result::fail("Pan automation requires a version 19 curve.");
                 else
                     each(curve, [&](const V& p) {
                         t.panAutomation.push_back(readPoint(p, automation::panToUnit(t.pan), 1.f));
                     });
                 std::stable_sort(t.panAutomation.begin(), t.panAutomation.end(),
                                  [](const auto& l, const auto& r) { return l.beat < r.beat; });
             }
             each(get(a, "clips"),
                  [&](const V &e)
                  {
                      Clip c;
                      c.id = get(e, "id", c.id).toString();
                      if (e["clipGroupId"].isString()) c.clipGroupId = e["clipGroupId"].toString();
                      c.name = get(e, "name", "Clip").toString();
                      c.file = get(e, "file").toString().replaceCharacter('\\', '/');
                      if (e.hasProperty("partFit")) c.partFit = decodePartFit(e["partFit"]);
                      if (c.file.isNotEmpty() && (File::isAbsolutePath(c.file) ||
                                                  StringArray::fromTokens(c.file, "/", "").contains("..")))
                          invalidPath = true;
                      c.beat = number(e, "beat", 0, 0, maxProjectQuarterNotes);
                      // A punch at the very end of an elastic clip can leave a sub-tick tail.
                      const bool hasElastic = e.getDynamicObject()->hasProperty("elastic");
                      const bool hasMidiComp = e.getDynamicObject()->hasProperty("midiComp");
                      const bool hasGain=e.getDynamicObject()->hasProperty("gainStage");
                      const bool exactDuration = hasElastic || hasMidiComp || hasGain || (version >= 12 && t.type == "midi");
                      c.length = number(e, "length", 4, exactDuration ? 0. : .001, maxProjectQuarterNotes);
                      c.offset = number(e, "offset", 0, 0, 1e7);
                      c.timeLocked=t.type=="audio" && bool(get(e,"timeLocked",false));
                      if (takeStatus.wasOk())
                          takeStatus = readTakeStack(e, c);
                      if (takeStatus.wasOk() && hasElastic)
                      {
                          auto numeric = [](const V& n) { return n.isDouble() || n.isInt64() || n.isInt(); };
                          if (version < 10 || t.type != "audio" || !numeric(e["beat"]) || !numeric(e["length"]) ||
                              !numeric(e["offset"]) || c.beat != double(e["beat"]) || c.length != double(e["length"]) ||
                              c.offset != double(e["offset"]) ||
                              (e.getDynamicObject()->hasProperty("timeLocked") && !e["timeLocked"].isBool()))
                              takeStatus = Result::fail("Invalid elastic clip header.");
                          else
                              takeStatus = elastic::decode(e["elastic"], c);
                      }
                      each(get(e, "notes"),
                           [&](const V &n)
                           {
                               c.notes.push_back(
                                   {static_cast<int>(number(n, "pitch", 60, 0, 127)),
                                    number(n, "beat", 0, 0, maxProjectQuarterNotes),
                                    number(n, "length", 1, version >= 12 ? 0. : .001, maxProjectQuarterNotes),
                                    static_cast<float>(number(n, "velocity", 0.8, 0, 1)),
                                    (int)get(n, "channel", 1), (float)get(n, "releaseVelocity", 0.),
                                    (bool)get(n, "pedalCarry", false), (double)get(n, "soundingLimit", -1.),
                                    (bool)get(n, "sostenutoCapture", false)});
                               if ((n.getDynamicObject()->hasProperty("sostenutoCapture") &&
                                    (version < 12 || !n["sostenutoCapture"].isBool())) ||
                                   (n.getDynamicObject()->hasProperty("pedalCarry") &&
                                    (version < 12 || !n["pedalCarry"].isBool())) ||
                                   (n.getDynamicObject()->hasProperty("soundingLimit") &&
                                    (version < 12 ||
                                     !(n["soundingLimit"].isDouble() || n["soundingLimit"].isInt() ||
                                       n["soundingLimit"].isInt64()))))
                                   takeStatus = Result::fail("Invalid MIDI note splice metadata.");
                           });
                      c.midiTicksPerQuarter = (int)number(e, "midiTicksPerQuarter", 0, 0, 32767);
                      each(get(e, "midiControls"),
                           [&](const V &data)
                           {
                               const auto type = get(data, "type").toString();
                               MidiControl control;
                               if (type == "cc")
                                   control.type = MidiControlType::cc;
                               else if (type == "pitchBend")
                                   control.type = MidiControlType::pitchBend;
                               else if (type == "channelPressure")
                                   control.type = MidiControlType::channelPressure;
                               else if (type == "polyPressure")
                                   control.type = MidiControlType::polyPressure;
                               else
                               {
                                   takeStatus = Result::fail("Unknown MIDI expression event.");
                                   return;
                               }
                               control.channel = (int)get(data, "channel", 1);
                               control.number = (int)get(data, "number", 0);
                               control.value = (int)get(data, "value", -1);
                               control.beat = (double)get(data, "beat", 0.);
                               control.restoreSostenuto = bool(get(data, "restoreSostenuto", false));
                               if (data.getDynamicObject()->hasProperty("restoreSostenuto") &&
                                   (version < 12 || !data["restoreSostenuto"].isBool()))
                                   takeStatus = Result::fail("Invalid MIDI latch metadata.");
                               c.controls.push_back(control);
                           });
                      if(takeStatus.wasOk() && hasGain)
                      {
                          auto numeric=[](const V& n){return n.isDouble()||n.isInt()||n.isInt64();};
                          if(version<13 || t.type!="audio" || !numeric(e["beat"]) || !numeric(e["length"]) || !numeric(e["offset"]) ||
                             c.beat!=double(e["beat"]) || c.length!=double(e["length"]) || c.offset!=double(e["offset"]) || !(c.length>0.))
                              takeStatus=Result::fail("Invalid source-gain clip header.");
                          else takeStatus=clipGain::decode(e["gainStage"],c);
                      }
                      if (takeStatus.wasOk() && hasMidiComp)
                          takeStatus =
                              (version < 12 || t.type != "midi")
                                  ? Result::fail("MIDI take folders require a version 12 MIDI track.")
                                  : midiComp::decode(e["midiComp"], c);
                      t.clips.push_back(std::move(c));
                  });
             if (takeStatus.wasOk() && a.getDynamicObject()->hasProperty("freeze"))
                 takeStatus = version < 11 ? Result::fail("Frozen tracks require session version 11.")
                                           : freeze::decode(a["freeze"], t);
             s.tracks.push_back(std::move(t));
         });
    if (takeStatus.failed())
        return takeStatus;
    if(version<17 && std::any_of(s.tracks.begin(),s.tracks.end(),[](const auto& t){return t.freeze && !t.freeze->outputs.empty();}))
        return Result::fail("Frozen auxiliary outputs require session version 17.");
    if (invalidPath)
        return Result::fail("This session has an audio source outside its project folder.");
    if(auto valid=midiMap::validate(s);valid.failed())return valid;
    if (auto valid = validateClips(s); valid.failed())
        return valid;
    if (version < 5)
    {
        // Earlier mixers resolved duplicate sidechain IDs to the first matching track. Keep that
        // association while assigning individually addressable channels for future sends.
        std::set<String> used;
        for (auto &t : s.tracks)
            if (t.id.isEmpty() || !used.insert(t.id).second)
            {
                t.id = Uuid().toString();
                used.insert(t.id);
            }
    }
    std::vector<int> order;
    if (auto valid = channelRenderOrder(s, order); valid.failed())
        return valid;
    if (auto valid = sectionMarkers::decode(v,s); valid.failed()) return valid;
    if(!sectionAutomation::validIncoming(s) || (version<15 && sectionAutomation::usesIncoming(s)))
        return Result::fail("Invalid automation splice endpoint or session version.");
    if (!sectionAutomation::validPanAutomation(s)) return Result::fail("Invalid pan automation.");
    if (!sectionAutomation::validSendBalance(s)) return Result::fail("Invalid send balance automation.");
    if (!validSettingsA(s, version)) return Result::fail("Invalid saved effect settings A.");
    bool badSampleReference=false;
    visitDeviceSlots(s,[&](int,int,const PluginSlot& p,const String&){badSampleReference|=p.samplerState && p.samplerState->bytes==0;});
    if(badSampleReference)return Result::fail("Invalid Meridian media index.");
    if(hydrateSamplerMedia)
    {
        auto root=s.folder;
        if(file.hasFileExtension("undercutversion") && root.getParentDirectory().getFileName()=="Versions")
            root=root.getParentDirectory().getParentDirectory();
        samplerFiles::hydrate(s,root);
    }
    destination = std::move(s);
    return Result::ok();
}
Result loadProjectVersion(const Session& current, const File& revision, Session& output)
{
    if (revision.getParentDirectory() != versionDirectory(current) || !revision.hasFileExtension("undercutversion"))
        return Result::fail("Select a version of this session.");
    File resolved;
    const auto relative = revision.getRelativePathFrom(current.folder).replaceCharacter(File::getSeparatorChar(), '/');
    if (auto safe = projectMedia::resolvePath(current.folder, relative, resolved); safe.failed()) return safe;
    if (resolved != revision || !resolved.existsAsFile())
        return Result::fail("The saved version is unavailable.");
    const auto bytes = revision.getSize();
    const auto modified = revision.getLastModificationTime();
    const auto identity = revision.getFileIdentifier();
    Session previous;
    if (auto r = loadSession(revision, previous); r.failed())
        return r;
    if (revision.getSize() != bytes || revision.getLastModificationTime() != modified ||
        revision.getFileIdentifier() != identity)
        return Result::fail("The version changed while being read. Open it again.");
    previous.folder = current.folder;
    output = std::move(previous);
    return Result::ok();
}
Result restoreVersionAsCopy(const Session &current, const File &revision, Session &restored)
{
    Session previous;
    if (auto result = loadProjectVersion(current, revision, previous); result.failed()) return result;
    previous.manifestName =
        current.folder
            .getNonexistentChildFile(sessionFile(current).getFileNameWithoutExtension() + " restored",
                                     ".undercut")
            .getFileName();
    // Saving a version as a new mix never rolls back the open manifest or its collected media.
    auto target = sessionFile(previous);
    TemporaryFile staging(target);
    if (!revision.copyFileTo(staging.getFile()) || !publishNewFile(staging.getFile(), target))
        return Result::fail("Could not create a new copy of this version.");
    restored = std::move(previous);
    return Result::ok();
}
Result audioImportDuration(const File& source, double& seconds)
{
    AudioFormatManager formats;
    formats.registerBasicFormats();
    std::unique_ptr<AudioFormatReader> reader(formats.createReaderFor(source));
    if (!reader || !std::isfinite(reader->sampleRate) || reader->sampleRate <= 0 || reader->lengthInSamples <= 0)
        return Result::fail("Cannot read audio from " + source.getFileName());
    seconds = double(reader->lengthInSamples) / reader->sampleRate;
    return Result::ok();
}

namespace
{
Result importAudioFile(Session &s, const File &source, int index, double beat, AudioDropImport* drop)
{
    const auto bytes = drop ? source.getSize() : 0;
    const auto modified = drop ? source.getLastModificationTime() : Time{};
    const auto identity = drop ? source.getFileIdentifier() : 0;
    const auto unchanged = [&] {
        return !drop || (source.getSize() == bytes && source.getLastModificationTime() == modified &&
                         source.getFileIdentifier() == identity);
    };
    double duration = 0.;
    if (auto measured = audioImportDuration(source, duration); measured.failed()) return measured;
    if(!std::isfinite(beat))return Result::fail("Choose a finite audio clip position.");
    const ConductorMap clock(s);
    const double at = std::max(0., beat);
    const double nativeEnd = clock.beatAfterSeconds(at, duration);
    const double length = nativeEnd - at;
    const double end = drop ? at + length : nativeEnd;
    if (end > clock.barStart(maxProjectBars) || (drop && (!std::isfinite(end) || length <= 0.)))
        return Result::fail("The audio exceeds the supported project length.");
    const bool onAudioTrack = isPositiveAndBelow(index, int(s.tracks.size())) && s.tracks[size_t(index)].type == "audio";
    if (drop && index != -1)
    {
        if (!onAudioTrack || s.tracks[size_t(index)].freeze)
            return Result::fail("Choose an editable audio track or the time ruler.");
        if (std::any_of(s.tracks[size_t(index)].clips.begin(), s.tracks[size_t(index)].clips.end(),
                        [&](const auto& existing) { return existing.beat < end && at < existing.beat + existing.length; }))
            return Result::fail("Choose a gap large enough for the audio file.");
    }
    if (!unchanged()) return Result::fail("The audio file changed. Drag it again.");
    if (auto r = createLayout(s.folder); r.failed())
        return r;
    auto dir = s.folder.getChildFile("Sources/Audio");
    auto target = source.isAChildOf(dir) ? source
                                         : dir.getNonexistentChildFile(source.getFileNameWithoutExtension(),
                                                                       source.getFileExtension());
    if (target != source)
    {
        TemporaryFile temp(target);
        if (!source.copyFileTo(temp.getFile()))
            return Result::fail("Could not copy " + source.getFileName() + " into the project.");
        if (!unchanged()) return Result::fail("The audio file changed while being collected. Drag it again.");
        if (!publishNewFile(temp.getFile(),target))
            return Result::fail("Could not copy " + source.getFileName() + " into the project.");
    }
    if (!onAudioTrack)
    {
        index = (int)s.tracks.size();
        s.tracks.push_back(makeTrack("audio", source.getFileNameWithoutExtension(), index));
    }
    Clip c;
    c.name = source.getFileNameWithoutExtension();
    c.file = target.getRelativePathFrom(s.folder).replaceCharacter('\\', '/');
    c.beat = at;
    c.length = length;
    s.bars = jmax(s.bars, clock.barsForEnd(c.beat+c.length));
    auto& clips = s.tracks[size_t(index)].clips;
    clips.push_back(std::move(c));
    if (drop) *drop = {index, int(clips.size()) - 1, target != source ? target : File{}};
    return Result::ok();
}
}

Result importAudio(Session &s, const File &source, int index, double beat)
{
    return importAudioFile(s, source, index, beat, nullptr);
}

Result importDroppedAudio(Session& session, const File& source, int index, double beat, AudioDropImport& drop)
{
    return importAudioFile(session, source, index, beat, &drop);
}
Result discardAudioDropCollections(const std::vector<AudioDropImport>& placed)
{
    bool removed = true;
    for (const auto& item : placed)
        if (item.collected != File{} && !item.collected.deleteFile())
            removed = false;
    return removed ? Result::ok() : Result::fail("Could not remove the newly collected audio copies.");
}
Result importDroppedAudioBatch(Session& session, const Array<File>& sources, double beat,
                               std::vector<AudioDropImport>& output)
{
    if (sources.isEmpty() || !std::isfinite(beat) || beat < 0.)
        return Result::fail("Choose audio files and a valid placement position.");
    const ConductorMap clock(session);
    const auto limit = clock.barStart(maxProjectBars);
    for (const auto& source : sources)
    {
        double duration = 0.;
        if (auto measured = audioImportDuration(source, duration); measured.failed()) return measured;
        const auto length = clock.beatAfterSeconds(beat, duration) - beat;
        if (!std::isfinite(length) || length <= 0. || beat + length > limit)
            return Result::fail(source.getFileName() + " exceeds the supported project length.");
    }

    auto next = session;
    std::vector<AudioDropImport> placed;
    placed.reserve(size_t(sources.size()));
    for (const auto& source : sources)
    {
        AudioDropImport clip;
        if (auto result = importDroppedAudio(next, source, -1, beat, clip); result.failed())
        {
            if (auto rollback = discardAudioDropCollections(placed); rollback.failed())
                return Result::fail(result.getErrorMessage() + " " + rollback.getErrorMessage());
            return result;
        }
        placed.push_back(std::move(clip));
    }
    session = std::move(next);
    output = std::move(placed);
    return Result::ok();
}
} // namespace studio
