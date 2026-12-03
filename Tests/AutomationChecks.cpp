#include "../Source/Engine/Engine.h"
#include "../Plugins/Processor.h"
#include <cmath>
#include <filesystem>
#include <juce_audio_formats/juce_audio_formats.h>
#include <stdexcept>

namespace studio
{
namespace
{
using namespace juce;
constexpr int rate = 48000, samplesPerBeat = 12000;
constexpr float neutral = .6f; // Contour's output trim spans -18 to +12 dB: 0.6 represents unity.

void expect(bool ok, const String &message)
{
    if (!ok)
        throw std::runtime_error(("Parameter automation: " + message).toStdString());
}
void expectOk(const Result &result) { expect(result.wasOk(), result.getErrorMessage()); }
void expectOk(const String &error) { expect(error.isEmpty(), error); }
void near(float actual, float expected, const String &what, float tolerance = .0002f)
{
    expect(std::abs(actual - expected) < tolerance,
           what + " (expected " + String(expected, 5) + ", got " + String(actual, 5) + ")");
}
struct TemporaryProject
{
    File folder = File(String::fromUTF8(std::filesystem::temp_directory_path().u8string().c_str()))
                      .getChildFile("UndercutAutomation-" + Uuid().toString());
    TemporaryProject() { expectOk(createLayout(folder)); }
    ~TemporaryProject() { folder.deleteRecursively(); }
};

ParameterInfo named(Engine &engine, int track, int slot, const String &name)
{
    for (const auto &p : engine.parameters(track, slot))
        if (p.name == name)
            return p;
    throw std::runtime_error(("Automation parameter unavailable: " + name).toStdString());
}
ParameterLane makeLane(const PluginSlot &slot, const ParameterInfo &p, std::vector<Point> points)
{
    ParameterLane lane;
    lane.instanceId = slot.instanceId;
    lane.parameterId = p.id;
    lane.parameterIndex = p.index;
    lane.parameterName = p.name;
    lane.deviceName = "Contour EQ";
    lane.initialValue = p.value;
    lane.points = std::move(points);
    return lane;
}

void checkMigration(const File &folder)
{
    for (int version : {1, 2})
    {
        auto json = JSON::parse(R"({"name":"Earlier project","masterInserts":[{"identifier":"eq"}],
                         "tracks":[{"name":"Keys","type":"midi","instrument":"synth","inserts":[{"identifier":"eq"}]}]})");
        auto *root = json.getDynamicObject();
        root->setProperty("format", "Undercut Session");
        root->setProperty("version", version);
        if (version == 2)
        {
            auto effects = JSON::parse(R"([{"identifier":"eq","bypass":true}])");
            root->setProperty("masterPostFx", effects);
            root->getProperty("tracks").getArray()->getReference(0).getDynamicObject()->setProperty("postFx",
                                                                                                    effects);
        }
        const auto file = folder.getChildFile("Legacy-" + String(version) + ".undercut");
        expect(file.replaceWithText(JSON::toString(json)), "Could not write legacy fixture");
        Session migrated;
        expectOk(loadSession(file, migrated));
        expect(migrated.tracks.size() == 1 && migrated.tracks[0].inserts.size() == 1 &&
                   migrated.masterInserts.size() == 1,
               "Earlier signal chain changed during migration");
        const auto &channel = migrated.tracks[0];
        expect(channel.parameterLanes.empty() && migrated.masterParameterLanes.empty(),
               "Legacy project acquired an automation lane");
        expect(channel.postFx.size() == (version == 2 ? 1u : 0u) &&
                   migrated.masterPostFx.size() == channel.postFx.size(),
               "Incorrect earlier post-fader stage");
        StringArray ids;
        for (const auto &id : {channel.instrumentPlugin.instanceId, channel.inserts[0].instanceId,
                               migrated.masterInserts[0].instanceId})
            ids.add(id);
        if (version == 2)
        {
            expect(channel.postFx[0].bypass && migrated.masterPostFx[0].bypass, "Lost post-fader bypass state");
            ids.add(channel.postFx[0].instanceId);
            ids.add(migrated.masterPostFx[0].instanceId);
        }
        const int count = ids.size();
        ids.removeEmptyStrings();
        ids.removeDuplicates(false);
        expect(ids.size() == count, "Legacy device instances did not receive distinct IDs");
        expectOk(saveSession(migrated));
        expect((int)JSON::parse(file).getProperty("version", 0) >= 3, "Saving did not upgrade the manifest");
        Session reopened;
        expectOk(loadSession(file, reopened));
        expect(reopened.tracks[0].inserts[0].instanceId == channel.inserts[0].instanceId &&
                   reopened.tracks[0].instrumentPlugin.instanceId == channel.instrumentPlugin.instanceId &&
                   reopened.masterInserts[0].instanceId == migrated.masterInserts[0].instanceId,
               "Migrated IDs changed on reopening");
    }
}

void writeCalibration(const File &file)
{
    std::unique_ptr<OutputStream> stream = file.createOutputStream();
    const auto options = AudioFormatWriterOptions().withSampleRate(rate).withNumChannels(1).withBitsPerSample(24);
    auto writer = stream ? WavAudioFormat().createWriterFor(stream, options) : nullptr;
    AudioBuffer<float> audio(1, rate);
    std::fill_n(audio.getWritePointer(0), rate, .25f);
    expect(writer && writer->writeFromAudioSampleBuffer(audio, 0, rate), "Could not write calibration audio");
}
void checkBounce(Engine &engine, const Session &s, int stem, bool external)
{
    const auto file = s.folder.getChildFile(stem < 0 ? "Mixdowns/Test.wav" : "Stems/Test.wav");
    expectOk(engine.exportAudio(s, file, stem));
    WavAudioFormat format;
    std::unique_ptr<AudioFormatReader> reader(format.createReaderFor(file.createInputStream().release(), true));
    expect(reader && reader->lengthInSamples == rate && reader->numChannels == 2, "Incomplete bounce");
    AudioBuffer<float> audio(2, rate);
    expect(reader->read(&audio, 0, rate, 0, true, true), "Cannot decode bounce");
    const float masterDb = stem < 0 ? -6.f : 0.f;
    auto checkSample = [&](int frame, float db)
    {
        for (int ch = 0; ch < 2; ++ch)
            near(audio.getSample(ch, frame), .25f * Decibels::decibelsToGain(db + masterDb),
                 stem < 0 ? "Master automation bounce" : "Isolated stem automation bounce", .001f);
    };
    checkSample(80, 0.f);
    checkSample(6000, -3.f);
    if (!external)
    {
        checkSample(12005, -3.f);
        checkSample(12006, -9.f);
    }
    checkSample(36000, -6.f);
}

void checkDevice(Engine &engine, const File &folder, const String &identifier, bool external)
{
    Session s;
    s.folder = folder;
    s.bars = 1;
    s.bpm = 240.;
    s.master = 1.f;
    Track track = makeTrack("audio", "Calibration", 0);
    track.gain = 1.f;
    Clip source;
    source.name = "DC";
    source.file = "Sources/Audio/DC.wav";
    source.length = 4.;
    track.clips.push_back(source);
    track.inserts.push_back({identifier});
    track.inserts.push_back({identifier});
    s.tracks.push_back(track);
    s.masterPostFx.push_back({"eq"});
    expectOk(engine.setSession(s));
    const auto trim = named(engine, 0, 0, "Output");
    expect(trim.id.isNotEmpty() && trim.index >= 0 && (external || trim.id == "trim"), "Missing stable output ID");
    const auto display = engine.parameterText(0, 0, trim.id, .3f);
    expect(display.containsIgnoreCase("dB"), "Output automation is missing physical units");
    near(display.getFloatValue(), -9.f, "Incorrect physical parameter formatting");
    auto &channel = s.tracks.front();
    channel.parameterLanes.push_back(
        makeLane(channel.inserts.front(), trim,
                 {{.5, .5f}, {12005. / samplesPerBeat, .5f}, {12006. / samplesPerBeat, .3f}, {2, .4f}}));
    const auto master = named(engine, -1, postSlot(0), "Output");
    s.masterParameterLanes.push_back(makeLane(s.masterPostFx.front(), master, {{0., .4f}}));
    engine.setParameterLanes(s);
    {
        auto editor = engine.createEditor(0, 0);
        expect(editor != nullptr, "Hosted editor did not open");
        auto &processor = editor->processor;
        const ScopeGuard closing{[&] { processor.editorBeingDeleted(editor.get()); }};
        auto *parameter = processor.getParameters()[trim.index];
        auto *identity = dynamic_cast<HostedAudioProcessorParameter *>(parameter);
        expect(identity && identity->getParameterID() == trim.id,
               "Discovery differs from the processor's actual parameter ID");
        engine.watchParameters(0, 0);
        parameter->beginChangeGesture();
        parameter->setValueNotifyingHost(.41f);
        engine.seek(1.5);
        near(parameter->getValue(), .41f, "Read interrupted an editor gesture");
        parameter->endChangeGesture();
        auto events = engine.drainParameterTouches();
        expect(events.size() == 3 && events.front().gestureStart && !events[1].gestureStart &&
                   !events[1].gestureEnd && events[1].parameter.id == trim.id && events[1].track == 0 &&
                   events[1].slot == 0 && events.back().gestureEnd,
               "Editor gesture markers or stable parameter identity were lost");
        near(events[1].parameter.value, .41f, "Manual gesture value");
        expect(std::abs(events.back().beat - 1.5) < .00001, "Touch timestamp did not follow the transport");
        engine.seek(.25);
        near(parameter->getValue(), .55f, "Stopped seek did not interpolate from the initial value", .002f);
        expect(engine.drainParameterTouches().empty(), "Read automation was recorded as a user gesture");
        near(named(engine, 0, 1, "Output").value, neutral, "Duplicate device was automated");
        auto &lane = channel.parameterLanes[0];
        lane.enabled = false;
        engine.setParameterLanes(s);
        parameter->setValueNotifyingHost(.5f);
        engine.seek(3.);
        near(parameter->getValue(), .5f, "Disabled lane still owned its parameter");
        lane.enabled = true;
        const String stable = lane.parameterId;
        lane.parameterId = "removed-parameter";
        engine.setParameterLanes(s);
        engine.seek(3.);
        near(parameter->getValue(), .5f, "Missing stable ID incorrectly rebound by matching index");
        lane.parameterId = {};
        lane.parameterName = "Another control";
        engine.setParameterLanes(s);
        near(parameter->getValue(), .5f, "Legacy index rebound without the original name");
        lane.parameterName = trim.name;
        engine.setParameterLanes(s);
        near(parameter->getValue(), .4f, "Legacy index and name failed to bind");
        lane.parameterId = stable;
        engine.setParameterLanes(s);
        engine.clearParameterWatch();
    }
    // Same processor type appears twice. Moving only the automated instance from Inserts to Post FX
    // must keep its envelope and state, even though the other copy now occupies its previous index.
    engine.capturePluginState(s);
    channel.postFx.push_back(std::move(channel.inserts.front()));
    channel.inserts.erase(channel.inserts.begin());
    expectOk(saveSession(s));
    Session reopened;
    expectOk(loadSession(sessionFile(s), reopened));
    const auto &moved = reopened.tracks.at(0);
    expect(moved.parameterLanes.size() == 1 && reopened.masterParameterLanes.size() == 1 &&
               moved.postFx.size() == 1,
           "Missing saved automation stage");
    const auto &lane = moved.parameterLanes[0];
    const auto &original = channel.parameterLanes[0];
    expect(lane.id == original.id && lane.instanceId == moved.postFx[0].instanceId &&
               lane.instanceId != moved.inserts[0].instanceId && lane.parameterId == trim.id &&
               lane.parameterName == trim.name && lane.parameterIndex == trim.index &&
               lane.deviceName == original.deviceName && lane.initialValue == original.initialValue &&
               lane.enabled && lane.points.size() == original.points.size() &&
               reopened.masterParameterLanes[0].instanceId == reopened.masterPostFx[0].instanceId,
           "Automation identity or curve changed during serialization");
    expectOk(engine.setSession(reopened));
    engine.seek(3.);
    near(named(engine, 0, postSlot(0), "Output").value, .4f, "Moved device lost its automation");
    near(named(engine, 0, 0, "Output").value, neutral, "Old slot inherited a moved envelope");
    checkBounce(engine, reopened, -1, external);
    checkBounce(engine, reopened, 0, external);
}
} // namespace

void checkContourSweep()
{
    auto processor = devices::makeToneEffect(devices::Kind::eq);
    auto& contour = static_cast<devices::Processor&>(*processor);
    const auto set = [&](const char* name, float value) {
        auto* parameter = contour.state.getParameter(name);
        expect(parameter != nullptr, "Missing Contour shelf parameter");
        parameter->setValueNotifyingHost(parameter->convertTo0to1(value));
    };
    constexpr int edit = 12000, frames = 18720;
    AudioBuffer<float> tone(2, frames);
    for (int i = 0; i < frames; ++i)
    {
        const auto phase = MathConstants<double>::twoPi * 41.2034446141 * i / rate;
        for (int c = 0; c < 2; ++c)
            tone.setSample(c, i, float(.14 * std::sin(phase)));
    }
    set("bass", 15.f);
    set("bassHz", 420.f);
    contour.prepareToPlay(rate, edit);
    MidiBuffer midi;
    AudioBuffer<float> before(tone.getArrayOfWritePointers(), 2, 0, edit);
    contour.processBlock(before, midi);
    near(before.getMagnitude(edit / 2, edit / 2), .787f, "Contour high shelf cutoff changed its steady bass", .006f);
    set("bassHz", 36.f);
    AudioBuffer<float> after(tone.getArrayOfWritePointers(), 2, edit, frames - edit);
    contour.processBlock(after, midi);
    const auto sweep = after.getMagnitude(0, after.getNumSamples());
    expect(sweep > .75f && sweep < .94f, "Contour's low shelf sweep added a bass transient outside the program range");
    near(tone.getMagnitude(17280, 1440), .276f, "Contour low shelf failed to settle at its new cutoff", .007f);
}

void checkAutomation(const juce::File &vstFolder)
{
    checkContourSweep();
    TemporaryProject project;
    checkMigration(project.folder);
    writeCalibration(project.folder.getChildFile("Sources/Audio/DC.wav"));
    Engine engine;
    checkDevice(engine, project.folder, "eq", false);
    if (vstFolder == juce::File{})
        return;
    const auto bundles = vstFolder.findChildFiles(juce::File::findFilesAndDirectories, true, "Contour EQ.vst3");
    expect(!bundles.isEmpty(), "External Contour EQ not present in the supplied suite");
    const auto found =
        engine.scanPlugins(juce::FileSearchPath(bundles[0].getParentDirectory().getFullPathName()), false);
    for (const auto &plugin : found)
        if (plugin.name == "Contour EQ" && juce::File(plugin.fileOrIdentifier).isAChildOf(vstFolder))
        {
            checkDevice(engine, project.folder, plugin.createIdentifierString(), true);
            return;
        }
    throw std::runtime_error("Parameter automation: supplied external Contour EQ did not register");
}
} // namespace studio
