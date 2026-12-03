#include "../Source/Model/Freeze.h"
#include "../Source/Model/Elastic.h"
#include "../Source/Model/Comp.h"
#include <juce_audio_formats/juce_audio_formats.h>
#include <filesystem>
#include <stdexcept>

namespace studio
{
namespace
{
using namespace juce;
void check(bool yes, const String &why)
{
    if (!yes)
        throw std::runtime_error(("Freeze model: " + why).toStdString());
}
void ok(const Result &result)
{
    check(result.wasOk(), result.getErrorMessage());
}
struct Project
{
    File folder{File(String::fromUTF8(std::filesystem::temp_directory_path().u8string().c_str()))
                    .getChildFile("Undercut-freeze-model-" + Uuid().toString())};
    Project()
    {
        ok(createLayout(folder));
    }
    ~Project()
    {
        folder.deleteRecursively();
    }
};
void wave(const File &file, int frames = 480, int rate = 48000, int bits = 32, bool nonfinite = false,
          float level = .125f)
{
    ok(file.getParentDirectory().createDirectory());
    auto out = file.createOutputStream();
    check(out != nullptr && out->setPosition(0), "Cannot write fixture.");
    ok(out->truncate());
    WavAudioFormat fmt;
    AudioFormatWriterOptions opt;
    opt = opt.withSampleRate(rate).withNumChannels(2).withBitsPerSample(bits).withSampleFormat(
        bits == 32 ? AudioFormatWriterOptions::SampleFormat::floatingPoint
                   : AudioFormatWriterOptions::SampleFormat::integral);
    std::unique_ptr<OutputStream> stream = std::move(out);
    auto writer = fmt.createWriterFor(stream, opt);
    check(writer != nullptr, "No WAV writer.");
    AudioBuffer<float> data(2, frames);
    data.clear();
    for (int i = 0; i < frames; ++i)
    {
        data.setSample(0, i, level);
        data.setSample(1, i, -level);
    }
    if (nonfinite)
        data.setSample(0, frames / 2, std::numeric_limits<float>::quiet_NaN());
    check(writer->writeFromAudioSampleBuffer(data, 0, frames), "Cannot write samples.");
}
void createFiles(const File &root, TrackFreeze &f)
{
    File main, key;
    ok(freeze::resolveFile(root, f, false, main));
    ok(freeze::resolveFile(root, f, true, key));
    wave(main, int(f.frames), f.sampleRate);
    if (main != key)
        wave(key, int(f.frames), f.sampleRate, 32, false, .25f);
    ok(freeze::sealMedia(root, f));
}
Track keyed(Session &s)
{
    auto t = makeTrack("midi", "Frozen score", 1);
    auto &c = t.clips.emplace_back();
    c.notes.push_back({65, 1.2, .9, .8456f, 6});
    c.controls.push_back({MidiControlType::channelPressure, 6, 0, 70, 1.3});
    t.instrumentPlugin.identifier = "builtin:vector";
    t.instrumentPlugin.state = "original opaque instrument state";
    t.inserts.push_back({"compressor", "opaque F/X state"});
    t.inserts[0].sidechainTrackId = s.tracks[0].id;
    t.inserts.push_back({"eq", "suffix state"});
    t.postFx.push_back({"limiter", "live post state"});
    ParameterLane lane;
    lane.instanceId = t.inserts[0].instanceId;
    lane.parameterId = "threshold";
    lane.initialValue = .25f;
    lane.points = {{1, .42f}, {3, .84f}};
    t.parameterLanes.push_back(lane);
    return t;
}
void identityAndAssets()
{
    Project p;
    Session s;
    s.folder = p.folder;
    s.bpm = 103.;
    s.tracks.push_back(makeTrack("audio", "Room key", 0));
    auto &raw = s.tracks[0].clips.emplace_back();
    raw.file = "Sources/Audio/Fixture.wav";
    raw.length = 2;
    wave(p.folder.getChildFile(raw.file), 2048);
    s.tracks.push_back(keyed(s));
    const auto before = s.tracks[1];
    TrackFreeze f;
    ok(freeze::makeState(s, 1, 1, 48000, 0, 480, f));
    check(f.sources.size() == 1 && f.sources[0].file == s.tracks[0].clips[0].file &&
              f.insertIds.size() == 1 && f.instrumentId == before.instrumentPlugin.instanceId,
          "Wrong print dependency/stage.");
    createFiles(p.folder, f);
    s.tracks[1].freeze = f;
    check(freeze::ownsSlot(s.tracks[1], -1) && freeze::ownsSlot(s.tracks[1], 0) &&
              !freeze::ownsSlot(s.tracks[1], 1) && !freeze::ownsSlot(s.tracks[1], postSlot(0)),
          "Frozen boundary confusion.");
    ok(freeze::checkSources(p.folder, f));
    ok(freeze::verifyMedia(p.folder, f));
    check(!freeze::isStale(s, 1), "Fresh print marked stale.");
    auto altered = s;
    altered.master = .25f;
    auto &live = altered.tracks[1];
    live.gain = .1f;
    live.pan = .42f;
    live.panAutomation = {{0., .8f}, {2., .1f}};
    live.solo = true;
    live.armed = true;
    live.automation = {{1., .2f}};
    live.inserts[1].state = "live edit";
    live.postFx.clear();
    live.name = "Renamed";
    live.clips.front().name = "Label";
    altered.tracks[0].gain = .375f;
    altered.tracks[0].panAutomation = {{0., .2f}, {2., .9f}};
    altered.songStart = 9.;
    altered.songEnd = 13.;
    altered.renderRate = 96000;
    check(!freeze::isStale(altered, 1),
          "Export markers, live mixer, unrelated key fader, or suffix dirtied the freeze.");
    auto busMix = s;
    busMix.tracks.push_back(makeTrack("group", "Downstream print", 2));
    busMix.tracks[0].outputId = busMix.tracks[2].id;
    busMix.tracks[1].inserts[0].sidechainTrackId = busMix.tracks[2].id;
    const auto cleanBus = freeze::fingerprint(busMix, 1, 1);
    busMix.tracks[0].panAutomation = {{0., .3f}, {4., .7f}};
    const auto pannedBus = freeze::fingerprint(busMix, 1, 1);
    check(cleanBus.isNotEmpty() && pannedBus.isNotEmpty() && cleanBus != pannedBus,
          "A downstream group print ignored upstream Pan automation.");
    busMix.tracks[0].outputId.clear();
    busMix.tracks[2].type = "return";
    busMix.tracks[0].sends.push_back({busMix.tracks[2].id, .5f, true});
    const auto preFader = freeze::fingerprint(busMix, 1, 1);
    busMix.tracks[0].panAutomation.clear();
    check(preFader.isNotEmpty() && preFader == freeze::fingerprint(busMix, 1, 1),
          "A pre-fader return print included upstream Pan.");
    auto changed = [&](auto edit, const char *label)
    {
        auto next = s;
        edit(next);
        check(freeze::isStale(next, 1), label);
    };
    changed([](auto &n) { n.tracks[1].clips[0].controls[0].value = 83; }, "Edited expression not detected.");
    changed([](auto &n) { n.tracks[1].clips[0].notes[0].pitch = 71; }, "Edited notes not detected.");
    changed([](auto &n) { n.tracks[1].inserts[0].state = "new settings"; }, "Baked state edit not detected.");
    changed([](auto &n) { n.tracks[1].instrumentPlugin.state = "new patch"; },
            "Edited instrument state not detected.");
    changed([](auto &n) { n.tracks[1].parameterLanes[0].points[0].value = .53f; },
            "Hidden device automation not detected.");
    changed([](auto &n) { n.tracks[1].parameterLanes[0].enabled = false; },
            "Disabled automation not detected.");
    changed([](auto &n) { n.tempos = {{0., n.bpm, true}, {2., 86., false}}; },
            "Conductor change not detected.");
    changed([](auto &n) { n.tracks[0].clips[0].offset += .042; }, "External dry key crop edit not detected.");
    changed([](auto &n) { n.tracks[1].inserts[0].sidechainTrackId.clear(); },
            "Editing an upstream key was not detected.");
    // No live plug-in is installed or loaded by the model. The print can still be reopened and played.
    ok(saveSession(s));
    const auto manifest = sessionFile(s);
    const auto text = manifest.loadFileAsString();
    check(int(JSON::parse(text)["version"]) == 11, "Frozen session did not negotiate schema 11.");
    Session fresh;
    ok(loadSession(manifest, fresh));
    check(!freeze::isStale(fresh, 1), "Save/reopen spuriously changed the source fingerprint.");
    auto &restored = fresh.tracks[1];
    ok(freeze::validate(restored));
    ok(freeze::verifyMedia(p.folder, *restored.freeze));
    check(restored.instrumentPlugin.state == before.instrumentPlugin.state &&
              restored.clips[0].id == before.clips[0].id && restored.clips[0].controls[0].channel == 6 &&
              restored.parameterLanes.size() == 1 &&
              restored.inserts[1].instanceId == before.inserts[1].instanceId,
          "Original performance or device state lost.");
    auto renewal = f;
    check(freeze::makeState(s, 1, 99, 48000, 0, 480, renewal).failed() && renewal.id == f.id,
          "Failed refresh changed the selected immutable print.");
    check(p.folder.getChildFile(f.sources.front().file).deleteFile(), "Could not simulate offline source.");
    check(freeze::checkSources(p.folder, f).failed(), "Missing original not diagnosed.");
    ok(freeze::verifyMedia(p.folder, f));
    ok(loadSession(manifest, fresh));
    ok(freeze::thaw(fresh, 1));
    check(!fresh.tracks[1].freeze && p.folder.getChildFile(f.mainFile).existsAsFile() &&
              p.folder.getChildFile(f.keyFile).existsAsFile(),
          "Thaw deleted history.");
    ok(saveSession(fresh));
    check(int(JSON::parse(manifest)["version"]) == 9, "Thaw left an unnecessary project schema bump.");
    auto rev = savedVersions(fresh);
    check(!rev.isEmpty(), "Working frozen version was not retained.");
    Session recovered;
    ok(restoreVersionAsCopy(fresh, rev.getReference(0), recovered));
    check(recovered.tracks[1].freeze && recovered.tracks[1].freeze->id == f.id &&
              recovered.folder == p.folder,
          "Revision did not restore portable print and source.");
    ok(freeze::verifyMedia(recovered.folder, *recovered.tracks[1].freeze));
    File source, asset;
    ok(freeze::resolveFile(p.folder, f, true, asset));
    ok(freeze::resolveFile(p.folder, f, false, source));
    check(source.deleteFile(), "Could not simulate missing main asset.");
    check(freeze::verifyMedia(p.folder, f).failed(), "Missing frozen WAV accepted.");
    ok(loadSession(sessionFile(recovered), fresh));
    check(fresh.tracks[1].freeze.has_value(), "Missing media should keep project open for thaw.");
    wave(source, 480, 48000, 32, false, .5f);
    check(freeze::verifyMedia(p.folder, f).failed(),
          "Same-format different samples bypassed checksum validation.");
    auto saved = f;
    wave(source, 480, 48000, 32, true);
    check(freeze::sealMedia(p.folder, f).failed() && f.mainSha256 == saved.mainSha256,
          "Non-finite audio was blessed.");
    wave(source, 480, 48000, 24);
    check(freeze::sealMedia(p.folder, f).failed(), "Integer material was accepted as float.");
    wave(source, 480, 44100);
    check(freeze::sealMedia(p.folder, f).failed(), "Wrong sample rate accepted.");
    wave(source, 479);
    check(freeze::sealMedia(p.folder, f).failed(), "Wrong duration accepted.");
    wave(source);
    MemoryBlock full;
    check(source.loadFileAsData(full), "Cannot create truncation fixture.");
    check(source.replaceWithData(full.getData(), full.getSize() - 3), "Cannot truncate fixture.");
    check(freeze::sealMedia(p.folder, f).failed(), "Truncated PCM was accepted.");
    // Malformed manifests fail before replacing the prior session.
    for (int i = 0; i < 7; ++i)
    {
        auto doc = JSON::parse(text);
        auto t = doc["tracks"][1];
        auto d = t["freeze"];
        switch (i)
        {
        case 0:
            d.getDynamicObject()->setProperty("mainFile", "../../outside.wav");
            break;
        case 1:
            d.getDynamicObject()->setProperty("stage", "source");
            break;
        case 2:
            d.getDynamicObject()->setProperty("frames", -1);
            break;
        case 3:
            d.getDynamicObject()->setProperty("mainSha256", "bad");
            break;
        case 4:
            t["inserts"][0].getDynamicObject()->setProperty("instanceId", "different");
            break;
        case 5:
            d["sources"][0].getDynamicObject()->setProperty("file", "Sources/../elsewhere.wav");
            break;
        case 6:
            doc.getDynamicObject()->setProperty("version", 10);
            break;
        }
        auto path = p.folder.getChildFile("Invalid.undercut");
        check(path.replaceWithText(JSON::toString(doc)), "Could not write invalid fixture.");
        Session preserved;
        preserved.name = "unchanged";
        check(loadSession(path, preserved).failed() && preserved.name == "unchanged" &&
                  preserved.tracks.empty(),
              "Rejected manifest partially replaced the current project.");
    }
}
void compPortability()
{
    Project origin, relocated;
    Session s;
    s.folder = origin.folder;
    s.bpm = 120;
    auto t = makeTrack("audio", "Recovered performance", 0);
    Clip c;
    c.name = "Comp";
    c.file = "Sources/Recordings/Tracked.wav";
    c.beat = 1.;
    c.length = .02;
    const String generated = "Sources/Generations/Take-1/returned.wav";
    wave(origin.folder.getChildFile(c.file), 2400);
    wave(origin.folder.getChildFile(generated), 2400);
    const ConductorMap map(s);
    String take;
    ok(comp::addTake(c, "Returned take", generated, 0., 0., .04, map, &take));
    ok(comp::selectRange(c, take, .005, .014, map));
    ok(elastic::enable(c, map));
    ok(elastic::insertMarker(c, .007, .002));
    ok(elastic::setPitch(c, 3.));
    t.clips.push_back(c);
    s.tracks.push_back(t);
    TrackFreeze f;
    ok(freeze::makeState(s, 0, 0, 48000, 0, 2400, f));
    createFiles(origin.folder, f);
    s.tracks.front().freeze = f;
    check(f.sources.size() == 2, "Freeze lost the generated or original audio take provenance.");
    ok(saveSession(s));
    check(origin.folder.copyDirectoryTo(relocated.folder), "Could not relocate the test project.");
    Session moved;
    ok(loadSession(relocated.folder.getChildFile("Session.undercut"), moved));
    ok(freeze::checkSources(moved.folder, *moved.tracks[0].freeze));
    ok(freeze::verifyMedia(moved.folder, *moved.tracks[0].freeze));
    check(!freeze::isStale(moved, 0), "Merely moving the project dirtied its freeze.");
    auto &source = moved.tracks[0].clips[0];
    check(source.id == c.id && source.file == c.file && source.takes[1].id == take &&
              source.takes[1].file == generated && source.compRanges[0].takeId == take &&
              source.elastic.pitchSemitones == 3.,
          "Freeze lost original take-stack identity or warp.");
    source.elastic.pitchSemitones = 4.;
    check(freeze::isStale(moved, 0), "Independent transpose edit missed.");
    source.elastic.pitchSemitones = 3.;
    source.compRanges.clear();
    check(freeze::isStale(moved, 0), "Changed comp selection missed.");
    wave(moved.folder.getChildFile(generated), 2400, 48000, 32, false, .5f);
    check(freeze::checkSources(moved.folder, f).failed(),
          "Same-size replacement of a take was not detected.");
    ok(freeze::verifyMedia(moved.folder, f));
    ok(freeze::thaw(moved, 0));
    ok(saveSession(moved));
    check(int(JSON::parse(sessionFile(moved))["version"]) == 10,
          "A thawed elastic session should retain schema 10.");
}

void busAndPrefix()
{
    Project p;
    Session s;
    s.folder = p.folder;
    auto a = makeTrack("midi", "Feeder", 0);
    a.inserts.push_back({"eq", "before"});
    a.postFx.push_back({"limiter", "after"});
    auto bus = makeTrack("return", "FX return", 1);
    bus.inserts.push_back({"eq", "return insert"});
    a.sends.push_back({bus.id, .7f, true, true});
    s.tracks = {a, bus};
    auto t = keyed(s);
    t.inserts[0].sidechainTrackId = bus.id;
    s.tracks.push_back(t);
    TrackFreeze f;
    ok(freeze::makeState(s, 2, 1, 48000, 0, 480, f));
    createFiles(p.folder, f);
    s.tracks[2].freeze = f;
    auto copy = s;
    copy.tracks[0].gain = .2f;
    copy.tracks[0].postFx[0].state = "updated";
    copy.tracks[1].inserts[0].state = "updated";
    check(!freeze::isStale(copy, 2),
          "A pre-fader key send incorrectly captured fader/post or bus output state.");
    copy.tracks[0].sends[0].gain = .2f;
    check(freeze::isStale(copy, 2), "Key send gain missed.");
    copy = s;
    copy.tracks[0].inserts[0].state = "updated";
    check(freeze::isStale(copy, 2), "Key send contributor inserts missed.");
    copy = s;
    copy.tracks[0].sends[0].preFader = false;
    check(freeze::isStale(copy, 2), "Key routing placement missed.");
    TrackFreeze sourceOnly;
    ok(freeze::makeState(s, 0, 0, 96000, 0, 256, sourceOnly));
    createFiles(p.folder, sourceOnly);
    check(sourceOnly.mainFile == sourceOnly.keyFile && sourceOnly.keySha256 == sourceOnly.mainSha256,
          "Source-only print duplicated media storage.");
    check(sourceOnly.id != f.id && p.folder.getChildFile(f.mainFile).existsAsFile(),
          "New capture overwrote immutable history.");
    auto prev = s.tracks[2].freeze;
    std::swap(s.tracks[2].inserts[0], s.tracks[2].inserts[1]);
    check(!freeze::prefixMatches(s.tracks[2]) && freeze::validate(s.tracks[2]).failed(),
          "Unsafe prefix reorder accepted.");
    std::swap(s.tracks[2].inserts[0], s.tracks[2].inserts[1]);
    s.tracks[2].sends.push_back({bus.id, .5f, false, true});
    std::vector<int> order;
    ok(channelRenderOrder(s, order));
    check(freeze::thaw(s, 2).failed() && s.tracks[2].freeze->id == prev->id,
          "Failed thaw reactivated an upstream feedback cycle.");
    auto d = freeze::encode(f);
    TrackFreeze parsed;
    ok(freeze::decode(d, parsed));
    check(parsed.id == f.id, "Portable history descriptor decode failed.");
    TrackFreeze keep = f;
    check(freeze::makeState(s, 1, 0, 48000, 0, 480, keep).failed() && keep.id == f.id,
          "Return tracks should stay live.");
#if JUCE_MAC || JUCE_LINUX
    Project linked;
    auto symlink = linked.folder.getChildFile("Sources/Freezes");
    auto outside = p.folder.getChildFile("Outside");
    ok(outside.createDirectory());
    // Project creation may already have made an empty freeze root.
    if (symlink.isDirectory())
        check(symlink.deleteFile(), "Cannot prepare path fixture.");
    check(outside.createSymbolicLink(symlink, false), "Cannot construct symbolic-link fixture.");
    File untouched;
    check(freeze::resolveFile(linked.folder, f, false, untouched).failed() && untouched == File{},
          "Freeze destination escaped through a symlink.");
#endif
}
} // namespace
void checkFreezeModel()
{
    identityAndAssets();
    compPortability();
    busAndPrefix();
}
} // namespace studio
