#include "../Source/Model/ChannelRack.h"
#include "../Source/Model/Freeze.h"
#include "../Source/Model/FreezeHistory.h"
#include "../Source/Model/InstrumentOutputs.h"
#include "../Source/Model/ProjectTransfer.h"
#include "../Source/Model/SectionEdit.h"
#include <juce_audio_formats/juce_audio_formats.h>
#include <filesystem>
#include <stdexcept>

namespace studio
{
namespace
{
using namespace juce;
void require(bool pass, const String &why)
{
    if (!pass)
        throw std::runtime_error(("Instrument outputs: " + why).toStdString());
}
void ok(Result r) { require(r.wasOk(), r.getErrorMessage()); }
Track *locate(Session &s, const String &id)
{
    auto t = std::find_if(s.tracks.begin(), s.tracks.end(), [&](const auto &row) { return row.id == id; });
    return t == s.tracks.end() ? nullptr : &*t;
}
void writePrint(const File &file, int rate, int frames, float level)
{
    std::unique_ptr<OutputStream> stream = file.createOutputStream();
    WavAudioFormat wav;
    const auto options = AudioFormatWriterOptions{}.withSampleRate(rate).withNumChannels(2)
        .withBitsPerSample(32).withSampleFormat(AudioFormatWriterOptions::SampleFormat::floatingPoint);
    auto writer = wav.createWriterFor(stream, options);
    require(writer != nullptr, "create float WAV fixture");
    AudioBuffer<float> audio(2, frames);
    for (int frame = 0; frame < frames; ++frame)
    {
        audio.setSample(0, frame, level);
        audio.setSample(1, frame, -level);
    }
    require(writer->writeFromAudioSampleBuffer(audio, 0, frames), "write float WAV fixture");
}
void checkPortableFreeze(const File &root, Session session, const String &ownerId, const String &auxId)
{
    session.folder = root.getChildFile("Freeze source");
    ok(createLayout(session.folder));
    auto *owner = locate(session, ownerId);
    require(owner != nullptr, "find freeze source");
    const int ownerIndex = int(owner - session.tracks.data());
    constexpr int rate = 48000, frames = 48, lead = 7;
    TrackFreeze print;
    ok(freeze::makeState(session, ownerIndex, 0, rate, 0, frames, print));
    print.mainLatencyFrames = print.keyLatencyFrames = lead;
    File main, mainLead;
    ok(freeze::resolveFile(session.folder, print, false, main));
    ok(freeze::resolveLead(session.folder, print, false, mainLead));
    ok(main.getParentDirectory().createDirectory());
    writePrint(main, rate, frames, .125f);
    writePrint(mainLead, rate, lead, .0625f);
    for (const auto &out : print.outputs)
    {
        File aux, auxLead;
        ok(freeze::resolveOutput(session.folder, print, out.bus, false, aux));
        ok(freeze::resolveOutput(session.folder, print, out.bus, true, auxLead));
        writePrint(aux, rate, frames, .125f * float(out.bus));
        writePrint(auxLead, rate, lead, .0625f * float(out.bus));
    }
    ok(freeze::sealMedia(session.folder, print));
    owner->freeze = print;
    ok(saveSession(session));
    const auto archive = root.getChildFile("Frozen auxiliaries.undercutpack");
    ok(projectTransfer::pack(session, {}, archive, false));
    File manifest;
    ok(projectTransfer::unpack(archive, root.getChildFile("Restored freeze"), manifest));
    Session restored;
    ok(loadSession(manifest, restored));
    const auto *restoredOwner = locate(restored, ownerId);
    const auto *restoredAux = locate(restored, auxId);
    require(restoredOwner && restoredOwner->freeze && restoredAux && restoredAux->instrumentSourceId == ownerId &&
                restoredOwner->freeze->outputs.size() == 2 && !freeze::isStale(restored, ownerIndex),
            "working transfer lost the frozen routing or changed source provenance");
    ok(freeze::verifyMedia(restored.folder, *restoredOwner->freeze));
    freeze::Print retained{*restoredOwner->freeze, ownerId, restoredOwner->name, "Instrument"};
    auto recovered = restored;
    int first = -1;
    ok(freeze::addMutedPrint(recovered, retained, first));
    require(first == int(restored.tracks.size()) && recovered.tracks.size() == restored.tracks.size() + 3,
            "retained multi-output freeze did not create one audio track per print");
    for (size_t i = size_t(first); i < recovered.tracks.size(); ++i)
    {
        const auto &track = recovered.tracks[i];
        const auto &main = recovered.tracks[size_t(first)].clips.front();
        require(track.type == "audio" && track.mute && track.gain == 1.f && track.clips.size() == 1 &&
                    track.clips.front().timeLocked && track.clips.front().beat == main.beat &&
                    track.clips.front().length == main.length &&
                    recovered.folder.getChildFile(track.clips.front().file).existsAsFile(),
                "retained freeze feeds are not aligned, muted audio clips");
        if (i > size_t(first))
            require(track.clips.front().file.endsWith("/" + freeze::outputName(print.outputs[i - first - 1].bus, false)),
                    "auxiliary track points to the wrong archived audio");
    }
    File missing;
    ok(freeze::resolveOutput(restored.folder, *restoredOwner->freeze, restoredAux->instrumentBus, true, missing));
    require(missing.deleteFile(), "remove restored aux lead for verification fixture");
    const auto incomplete = root.getChildFile("Missing output lead.undercutpack");
    require(freeze::verifyMedia(restored.folder, *restoredOwner->freeze).failed() &&
                projectTransfer::pack(restored, {}, incomplete, false).failed() && !incomplete.exists(),
            "strict transfer allowed a missing auxiliary lead-in");
    int rejected = -1;
    const auto before = restored.tracks.size();
    require(freeze::addMutedPrint(restored, retained, rejected).failed() && rejected == -1 &&
                restored.tracks.size() == before,
            "a damaged print partially changed the arrangement");
}
} // namespace
void checkInstrumentOutputs()
{
    using namespace juce;
    namespace buses = instrumentOutputs;
    auto temp = File(String::fromUTF8(std::filesystem::temp_directory_path().u8string().c_str()))
                    .getChildFile("Undercut instrument outputs " + Uuid().toString());
    ScopeGuard cleanup{[&] { temp.deleteRecursively(); }};
    Session s;
    s.folder = temp;
    s.bars = 4;
    auto midi = makeTrack("midi", "Sampler", 0);
    midi.instrument = "meridian";
    midi.instrumentPlugin.identifier = "meridian";
    midi.clips.push_back(Clip{});
    midi.clips[0].notes.push_back({36, 0, 1., .9f});
    auto drums = makeTrack("group", "Drums", 1), room = makeTrack("return", "Chamber", 2),
         other = makeTrack("audio", "Bed", 3), auxGroup = makeTrack("group", "Parallel", 4);
    midi.outputId = drums.id;
    other.sends.push_back({room.id, .3f, true, true, {}});
    s.tracks = {midi, drums, room, other, auxGroup};
    ok(saveSession(s));
    require(int(JSON::parse(sessionFile(s))["version"]) < 17, "unrouted project required a new format");
    int kick = -1, hat = -1;
    ok(buses::add(s, midi.id, 1, "Kick", kick));
    ok(buses::add(s, midi.id, 3, "Top", hat));
    auto kickId = s.tracks[size_t(kick)].id, hatId = s.tracks[size_t(hat)].id;
    require(kick == 5 && hat == 6 && s.tracks[size_t(kick)].outputId == drums.id &&
                s.tracks[size_t(kick)].gain == 1.f,
            "separate IDs, append order, unity and group");
    auto &k = s.tracks[size_t(kick)];
    k.outputId = auxGroup.id;
    k.pan = -.34f;
    k.gain = .61f;
    k.inserts.push_back(PluginSlot{"eq"});
    k.postFx.push_back(PluginSlot{"compressor"});
    ParameterLane lane;
    lane.instanceId = k.inserts[0].instanceId;
    lane.parameterId = "mid";
    lane.parameterName = "Mid";
    lane.points = {{1., .35f}, {7., .72f}};
    k.parameterLanes.push_back(lane);
    s.tracks[0].inserts.push_back(PluginSlot{"compressor"});
    s.tracks[0].inserts[0].sidechainTrackId = auxGroup.id;
    s.tracks[size_t(hat)].sends.push_back({room.id, .6f, false, true, {}});
    s.masterPostFx.push_back(PluginSlot{"compressor"});
    s.masterPostFx.front().sidechainTrackId = kickId;
    std::vector<int> order;
    ok(channelRenderOrder(s, order));
    require(canSidechainFrom(s, 0, kickId) && canSidechainFrom(s, kick, midi.id) &&
                canSendTo(s, hatId, room.id),
            "independent dry keys or auxiliary send");
    auto invalidIndex = 77;
    require(buses::add(s, midi.id, 1, "Duplicate", invalidIndex).failed() && invalidIndex == 77 &&
                s.tracks.size() == 7,
            "duplicate added");
    require(buses::add(s, midi.id, 0, "Main", invalidIndex).failed() &&
                buses::add(s, midi.id, 4, "Unadvertised", invalidIndex).failed() &&
                buses::add(s, other.id, 1, "Invalid", invalidIndex).failed(),
            "main, absent or non-instrument bus accepted");
    PluginSlot replace;
    replace.identifier = "vector";
    require(buses::checkReplacement(s, midi.id, replace).failed(),
            "incompatible one-output instrument replacement");
    replace.identifier = "external-fixture";
    ok(buses::checkReplacement(s, midi.id,
                               replace)); // The actual plugin layout is checked before a live commit.
    auto duplicate = s;
    auto more = duplicate.tracks[size_t(kick)];
    more.id = Uuid().toString();
    duplicate.tracks.push_back(more);
    require(channelRenderOrder(duplicate, order).failed(), "duplicate ownership accepted");
    auto bad = s;
    bad.tracks[size_t(kick)].clips.push_back(Clip{});
    require(channelRenderOrder(bad, order).failed(), "authored clip on an output");
    bad = s;
    bad.tracks[size_t(kick)].instrumentPlugin.identifier = "vector";
    require(buses::validate(bad).failed(), "nested instrument on return");
    bad = s;
    bad.tracks[size_t(kick)].armed = true;
    require(buses::validate(bad).failed(), "record-armed output");
    bad = s;
    bad.tracks[size_t(kick)].instrumentSourceId = hatId;
    require(buses::validate(bad).failed(), "auxiliary owner chained to another auxiliary");
    bad = s;
    bad.tracks[size_t(kick)].sends.push_back({room.id, .5f, false, true, {}});
    bad.tracks[size_t(kick)].inserts.front().sidechainTrackId = room.id;
    require(channelRenderOrder(bad, order).failed(), "actual return feedback via auxiliary insert accepted");

    std::swap(s.tracks[0], s.tracks[size_t(hat)]);
    ok(saveSession(s));
    auto doc = JSON::parse(sessionFile(s));
    require(int(doc["version"]) == 17, "wrong aux schema");
    Session loaded;
    ok(loadSession(sessionFile(s), loaded));
    auto *readKick = locate(loaded, kickId);
    require(readKick && readKick->instrumentSourceId == midi.id && readKick->instrumentBus == 1 &&
                readKick->pan == k.pan && readKick->gain == k.gain,
            "routing or mixer strip did not persist");
    require(readKick->inserts[0].instanceId == lane.instanceId &&
                readKick->parameterLanes.front().id == lane.id &&
                readKick->parameterLanes.front().points == lane.points,
            "automation or device instance moved");
    require(buses::children(loaded, midi.id).size() == 2 && buses::find(loaded, midi.id, 3) == 0,
            "owner lookup depended on track order");
    channelRack::Preset rack;
    ok(channelRack::capture(loaded, buses::find(loaded, midi.id, 1), "Kick strip", rack));
    File preset;
    ok(channelRack::store(temp, rack, preset));
    channelRack::Preset checked;
    ok(channelRack::read(preset, checked));
    require(checked.sourceType == "instrumentOutput" && !checked.instrument && checked.lanes.size() == 1,
            "instrument-output strip not portable as FX rack");

    auto mutableDoc = [&](const std::function<void(var &, var &)> &mutate)
    {
        auto changed = doc.clone();
        auto row = changed["tracks"].getArray()->getReference(0);
        mutate(changed, row);
        auto f = temp.getChildFile("Malformed.undercut");
        require(f.replaceWithText(JSON::toString(changed, false, 17)), "fixture write");
        Session retained;
        retained.name = "keep";
        require(loadSession(f, retained).failed() && retained.name == "keep",
                "malformed routing replaced open session");
    };
    mutableDoc([](var &d, var &) { d.getDynamicObject()->setProperty("version", 16); });
    mutableDoc([](var &, var &t) { t.getDynamicObject()->setProperty("instrumentBus", 1.25); });
    mutableDoc([](var &, var &t) { t.getDynamicObject()->setProperty("instrumentBus", buses::maxBusIndex + 1); });
    mutableDoc([](var &, var &t) { t.getDynamicObject()->setProperty("instrumentSourceId", "absent"); });
    mutableDoc([](var &, var &t) { t.getDynamicObject()->setProperty("id", ""); });
    mutableDoc([](var &, var &t) { t.getDynamicObject()->setProperty("type", "audio"); });
    if (auto *source = locate(loaded, midi.id))
    {
        SongSection a;
        a.name = "Intro";
        a.beat = 0;
        SongSection b;
        b.name = "Body";
        b.beat = 4;
        loaded.sections = {a, b};
        Session version;
        ok(arrangeSections(loaded, {b.id, a.id}, version));
        require(buses::find(version, midi.id, 1) >= 0 &&
                    locate(version, kickId)->inserts.front().instanceId == lane.instanceId,
                "section rearrange changed aux ownership or FX");
        (void)source;
    }
    auto beforeRemoval = loaded;
    checkPortableFreeze(temp, loaded, midi.id, kickId);
    ok(buses::removeTrack(loaded, midi.id));
    require(!locate(loaded, midi.id) && !locate(loaded, kickId) && !locate(loaded, hatId) &&
                !loaded.masterPostFx.front().sidechainTrackId.isNotEmpty() &&
                locate(loaded, other.id)->sends.front().targetId == room.id,
            "orphan strip, stale key or unrelated send lost on owner removal");
    ok(channelRenderOrder(loaded, order));
    require(buses::children(beforeRemoval, midi.id).size() == 2, "source snapshot changed");
    ok(buses::remove(beforeRemoval, midi.id, 1));
    require(locate(beforeRemoval, midi.id) && !locate(beforeRemoval, kickId) && locate(beforeRemoval, hatId),
            "removing one bus removed siblings");
    auto *parent = locate(beforeRemoval, midi.id);
    parent->freeze.emplace();
    parent->freeze->outputs = {{1, "Kick"}, {3, "Top"}};
    ok(buses::add(beforeRemoval, midi.id, 1, "Reactivated", invalidIndex));
    require(buses::add(beforeRemoval, midi.id, 2, "Missing print", invalidIndex).failed(),
            "unprinted frozen output activated");
    ok(buses::removeAll(beforeRemoval, midi.id));
    require(locate(beforeRemoval, midi.id)->freeze->outputs.size() == 2 &&
                buses::children(beforeRemoval, midi.id).empty(),
            "removing an active strip discarded its retained freeze metadata");
}
} // namespace studio
