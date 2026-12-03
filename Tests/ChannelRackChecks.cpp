#include "../Source/Model/ChannelRack.h"
#include <filesystem>
#include <juce_cryptography/juce_cryptography.h>
#include <stdexcept>
namespace studio
{
void checkChannelRack()
{
    using namespace juce;
    namespace rack = channelRack;
    auto expect = [](bool value, const String &why)
    {
        if (!value)
            throw std::runtime_error(("Channel racks: " + why).toStdString());
    };
    auto ok = [&](Result r) { expect(r.wasOk(), r.getErrorMessage()); };
    auto dir = File(String::fromUTF8(std::filesystem::temp_directory_path().u8string().c_str()))
                   .getChildFile("Undercut channel rack " + Uuid().toString());
    ScopeGuard cleanup{[&] { dir.deleteRecursively(); }};
    Session s;
    s.folder = dir;
    s.tracks = {makeTrack("midi", "Original keys", 0), makeTrack("midi", "Answer", 1),
                makeTrack("audio", "Drums", 2)};
    auto device = [](String id)
    {
        PluginSlot p;
        p.identifier = id;
        const std::array<unsigned char, 5> bytes{{0, 55, 0xfb, 0, 3}};
        p.state = MemoryBlock(bytes.data(), bytes.size()).toBase64Encoding();
        return p;
    };
    auto &original = s.tracks[0];
    original.instrument = "vector";
    original.instrumentPlugin = device("vector");
    original.inserts = {device("eq")};
    original.inserts[0].midiBindings.push_back({"mid", "Bell", 2, 3, 45});
    original.postFx = {device("compressor")};
    original.postFx[0].sidechainTrackId = s.tracks[2].id;
    auto lane = [](PluginSlot &device, String id)
    {
        ParameterLane l;
        l.parameterId = id;
        l.parameterName = "Control";
        l.instanceId = device.instanceId;
        l.initialValue = .34f;
        l.points = {{4, .45f, Interpolation::bezier, .2f, .66f}, {7, .72f}};
        return l;
    };
    original.parameterLanes = {lane(original.instrumentPlugin, "cutoff"), lane(original.inserts[0], "mid"),
                               lane(original.postFx[0], "ratio")};
    auto &target = s.tracks[1];
    target.instrument = "synth";
    target.instrumentPlugin = device("synth");
    target.parameterLanes = {lane(target.instrumentPlugin, "cutoff")};
    auto oldInstrument = target.instrumentPlugin.instanceId, oldLane = target.parameterLanes.front().id;
    Clip c;
    c.name = "Answer notes";
    c.notes = {{53, 0, 1, .76f}};
    target.clips.push_back(c);
    target.gain = .413f;

    {
        auto mixed = s;
        mixed.tracks.push_back(makeTrack("group", "Low group", 3));
        mixed.tracks.push_back(makeTrack("return", "Throw", 4));
        mixed.tracks[0].outputId = mixed.tracks[3].id;
        mixed.tracks[1].outputId = mixed.tracks[3].id;
        mixed.tracks[1].sends.push_back({mixed.tracks[4].id, .23f});
        mixed.tracks[0].inserts.push_back(device("echo"));
        mixed.tracks[0].inserts.back().bypass = true;
        mixed.tracks[0].inserts.front().settingsA = mixed.tracks[0].inserts.front().state;
        mixed.tracks[1].inserts = {device("halo")};
        mixed.tracks[1].postFx = {device("press")};
        mixed.tracks[3].inserts = {device("eq")};
        mixed.masterInserts = {device("beacon")};
        const auto before = mixed;
        const StringArray selected{mixed.tracks[0].id, mixed.tracks[1].id, mixed.tracks[0].id};
        const auto original = sessionSnapshotDigest(mixed);
        int bypassed = 7;
        auto damaged = selected;
        damaged.add("Missing channel");
        expect(rack::bypassEffects(mixed, damaged, rack::EffectStage::both, bypassed).failed() && bypassed == 0 &&
                   sessionSnapshotDigest(mixed) == original, "a missing track partially bypassed the rack");
        mixed.tracks[1].freeze.emplace();
        const auto frozen = sessionSnapshotDigest(mixed);
        expect(!rack::canBypassEffects(mixed, selected, rack::EffectStage::both) &&
                   rack::bypassEffects(mixed, selected, rack::EffectStage::both, bypassed).failed() && bypassed == 0 &&
                   sessionSnapshotDigest(mixed) == frozen, "a frozen selected channel left a partial bypass");
        mixed = before;
        ok(rack::bypassEffects(mixed, selected, rack::EffectStage::inserts, bypassed));
        auto expected = before;
        expected.tracks[0].inserts[0].bypass = true;
        expected.tracks[1].inserts[0].bypass = true;
        expect(bypassed == 2 && sessionSnapshotDigest(mixed) == sessionSnapshotDigest(expected),
               "insert bypass altered a device state, instrument, group, sidechain, send or automation");
        ok(rack::bypassEffects(mixed, selected, rack::EffectStage::both, bypassed));
        expected.tracks[0].postFx[0].bypass = true;
        expected.tracks[1].postFx[0].bypass = true;
        expect(bypassed == 2 && sessionSnapshotDigest(mixed) == sessionSnapshotDigest(expected) &&
                   !rack::canBypassEffects(mixed, selected, rack::EffectStage::both),
               "remaining Post FX or a monitoring-only channel changed unexpectedly");
        ok(rack::bypassEffects(mixed, selected, rack::EffectStage::both, bypassed));
        expect(bypassed == 0 && sessionSnapshotDigest(mixed) == sessionSnapshotDigest(expected), "a repeated bypass changed anything");
        ok(rack::bypassEffects(mixed, {String{}}, rack::EffectStage::both, bypassed));
        expected.masterInserts[0].bypass = true;
        expect(bypassed == 1 && sessionSnapshotDigest(mixed) == sessionSnapshotDigest(expected),
               "master bypass changed a selected channel or an instrument");
    }

    {
        auto stacked = s;
        auto& source = stacked.tracks[0];
        source.inserts.push_back(device("drive"));
        source.inserts.back().bypass = true;
        source.inserts.back().settingsA = source.inserts.back().state;
        source.postFx.push_back(device("echo"));
        auto& destination = stacked.tracks[1];
        destination.inserts = {device("chorus")};
        destination.postFx = {device("room")};
        destination.parameterLanes.push_back(lane(destination.inserts[0], "mix"));
        stacked.tracks.push_back(makeTrack("group", "Music bus", 3));
        stacked.tracks.push_back(makeTrack("return", "Ambience", 4));
        stacked.tracks[1].outputId = stacked.tracks[3].id;
        stacked.tracks[1].sends.push_back({stacked.tracks[4].id, .29f});
        const auto prior = stacked;
        ok(rack::copyEffects(stacked, 0, 1));
        const auto& changed = stacked.tracks[1];
        const auto& before = prior.tracks[1];
        const auto& from = prior.tracks[0];
        expect(changed.inserts.size() == 3 && changed.postFx.size() == 3 &&
                   changed.inserts[0].instanceId == before.inserts[0].instanceId &&
                   changed.postFx[0].instanceId == before.postFx[0].instanceId &&
                   changed.inserts[1].identifier == "eq" && changed.inserts[2].identifier == "drive" &&
                   changed.postFx[1].identifier == "compressor" && changed.postFx[2].identifier == "echo",
               "copy did not append to the two matching stages in order");
        expect(changed.inserts[1].state == from.inserts[0].state && changed.inserts[1].midiBindings.empty() &&
                   stacked.tracks[0].inserts[0].midiBindings.size() == 1 &&
                   changed.inserts[2].bypass && changed.inserts[2].settingsA == from.inserts[1].settingsA &&
                   changed.postFx[1].sidechainTrackId == from.postFx[0].sidechainTrackId,
               "copy lost bypass, opaque state, Settings A, sidechain or original controller ownership");
        expect(changed.instrumentPlugin.instanceId == oldInstrument && changed.gain == before.gain &&
                   changed.outputId == before.outputId && changed.sends[0].targetId == before.sends[0].targetId &&
                   changed.sends[0].gain == before.sends[0].gain && changed.clips[0].id == before.clips[0].id &&
                   changed.parameterLanes.size() == 4 && changed.parameterLanes[0].id == oldLane &&
                   changed.parameterLanes[1].id == before.parameterLanes[1].id &&
                   changed.parameterLanes[2].instanceId == changed.inserts[1].instanceId &&
                   changed.parameterLanes[2].id != from.parameterLanes[1].id &&
                   changed.parameterLanes[2].points == from.parameterLanes[1].points &&
                   changed.parameterLanes[3].instanceId == changed.postFx[1].instanceId &&
                   changed.parameterLanes[3].points == from.parameterLanes[2].points,
               "copy changed destination routing or left invalid device automation links");

        auto refuses = prior;
        refuses.tracks[2].type = "group";
        refuses.tracks[1].outputId = refuses.tracks[2].id;
        const auto blocked = rack::copyEffects(refuses, 0, 1);
        expect(blocked.failed() && blocked.getErrorMessage().contains("sidechain") &&
                   refuses.tracks[1].inserts.size() == 1 && refuses.tracks[1].postFx.size() == 1 &&
                   refuses.tracks[1].parameterLanes.size() == 2,
               "a sidechain rejection left a partial channel copy");
        refuses.tracks[1].freeze.emplace();
        expect(rack::copyEffects(refuses, 0, 1).failed() && refuses.tracks[1].inserts.size() == 1 &&
                   rack::copyEffects(refuses, 1, -1).failed() && refuses.masterInserts.empty(),
               "a frozen channel changed during copy");
        ok(rack::copyEffects(stacked, 0, -1));
        ok(rack::copyEffects(stacked, -1, 1));
        expect(stacked.masterInserts.size() == 2 && stacked.masterPostFx.size() == 2 &&
                   stacked.tracks[1].inserts.size() == 5 && stacked.tracks[1].postFx.size() == 5 &&
                   stacked.tracks[1].postFx.back().instanceId != stacked.masterPostFx.back().instanceId,
               "Master routing did not copy unique effect instances in both directions");
    }

    rack::Preset p;
    ok(rack::capture(s, 0, "Umbra chain", p));
    ok(createLayout(s.folder));
    File first, second;
    ok(rack::store(s.folder, p, first));
    ok(rack::store(s.folder, p, second));
    expect(first != second && rack::library(s.folder).size() == 2 && first.hasIdenticalContentTo(second),
           "no-overwrite library");
    rack::Preset restored;
    ok(rack::read(first, restored));
    expect(restored.instrument && restored.instrument->state == p.instrument->state &&
               restored.postFx[0].sidechainTrackId == s.tracks[2].id,
           "opaque bytes and sidechain");
    rack::Applied counts;
    ok(rack::apply(s, 1, restored, rack::Scope::effects, counts));
    const auto &fx = s.tracks[1];
    expect(fx.instrumentPlugin.instanceId == oldInstrument && fx.parameterLanes.front().id == oldLane &&
               fx.parameterLanes.size() == 3 && fx.inserts[0].instanceId != s.tracks[0].inserts[0].instanceId &&
               fx.postFx[0].sidechainTrackId == s.tracks[2].id && counts.skippedMidiBindings == 1 &&
               s.tracks[0].inserts[0].midiBindings.size() == 1 && fx.clips[0].id == c.id && fx.gain == .413f,
           "effects-only remapping or mixer preservation");
    ok(rack::apply(s, 1, restored, rack::Scope::full, counts));
    expect(s.tracks[1].instrument == "vector" && counts.devices == 3 && counts.lanes == 3 &&
               s.tracks[1].parameterLanes[0].instanceId == s.tracks[1].instrumentPlugin.instanceId &&
               s.tracks[1].parameterLanes[0].id != p.lanes[0].id &&
               s.tracks[1].parameterLanes[0].points[0] == p.lanes[0].points[0],
           "full rack remap and curve retention");
    expect(rack::apply(s, -1, restored, rack::Scope::full, counts).failed() && s.masterInserts.empty(),
           "instrument installed on Master");
    ok(rack::apply(s, -1, restored, rack::Scope::effects, counts));
    expect(s.masterInserts.size() == 1 && s.masterPostFx.size() == 1 && s.masterParameterLanes.size() == 2,
           "master strip");
    auto saved = s;
    ok(saveSession(s));
    Session reopened;
    ok(loadSession(sessionFile(s), reopened));
    expect(reopened.masterParameterLanes[0].instanceId == reopened.masterInserts[0].instanceId &&
               reopened.tracks[1].instrumentPlugin.instanceId == saved.tracks[1].instrumentPlugin.instanceId,
           "saved rack reopened with dangling links");
    auto damaged = restored;
    damaged.lanes[0].instanceId = "absent";
    auto owner = s.tracks[1].instrumentPlugin.instanceId;
    expect(rack::apply(s, 1, damaged, rack::Scope::full, counts).failed() &&
               s.tracks[1].instrumentPlugin.instanceId == owner,
           "invalid data changed destination");
    restored.postFx[0].sidechainTrackId = "other project";
    ok(rack::apply(s, 1, restored, rack::Scope::full, counts));
    expect(counts.disconnectedKeys == 1 && s.tracks[1].postFx[0].sidechainTrackId.isEmpty(),
           "unknown key route on transfer");
    auto bad = dir.getChildFile("Bad.undercutrack");
    auto doc = JSON::parse(first);
    doc.getDynamicObject()->setProperty("sha256", String::repeatedString("0", 64));
    expect(bad.replaceWithText(JSON::toString(doc)), "test file");
    expect(rack::read(bad, restored).failed() && restored.name == p.name,
           "corrupt preset replaced previous snapshot");
}
} // namespace studio
