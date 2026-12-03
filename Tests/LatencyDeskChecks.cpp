#include "../Plugins/Builtins.h"
#include "../Plugins/ParametricEQ.h"
#include "../Source/Engine/PresetInterchange.h"
#include "../Source/Engine/Engine.h"
#include "../Source/Engine/Render.h"
#include "../Source/UI/LatencyDesk.h"
#include <filesystem>
#include <stdexcept>

namespace studio
{
namespace
{
using namespace juce;
void expect(bool value, const String &why)
{
    if (!value)
        throw std::runtime_error(("Delay compensation: " + why).toStdString());
}
void valid(const Result &r)
{
    expect(r.wasOk(), r.getErrorMessage());
}
PluginSlot plugin(const String &name)
{
    PluginSlot s;
    s.identifier = name;
    return s;
}
int delayAt(int rate)
{
    auto limiter = createBuiltin("limiter");
    limiter->setRateAndBufferSizeDetails(rate, 512);
    limiter->prepareToPlay(rate, 512);
    return limiter->getLatencySamples();
}
template <class T> T *find(Component &c, const String &name)
{
    if (auto *x = dynamic_cast<T *>(&c); x && (x->getName() == name || x->getTitle() == name))
        return x;
    for (auto *child : c.getChildren())
        if (auto *x = find<T>(*child, name))
            return x;
    return nullptr;
}
} // namespace
void checkLatencyDesk()
{
    const auto root = File(String::fromUTF8(std::filesystem::temp_directory_path().u8string().c_str()))
                          .getChildFile("UndercutDelay-" + Uuid().toString());
    ScopeGuard cleanup{[&] { root.deleteRecursively(); }};
    valid(createLayout(root));
    Session s;
    s.folder = root;
    s.bpm = 120;
    s.bars = 1;
    s.songEnd = 1;
    s.master = 1;
    s.renderRate = 48000;
    auto mic = makeTrack("audio", "Close mic", 0), bus = makeTrack("group", "Keys bus", 1),
         dry = makeTrack("audio", "Dry", 2), key = makeTrack("audio", "Keyed", 3),
         space = makeTrack("return", "Space", 4);
    mic.postFx.push_back(plugin("limiter"));
    bus.postFx.push_back(plugin("limiter"));
    mic.outputId = bus.id;
    mic.sends.push_back({space.id, .16f, true, true});
    key.inserts.push_back(plugin("spectral-eq"));
    key.inserts[0].sidechainTrackId = bus.id;
    s.masterPostFx.push_back(plugin("limiter"));
    AudioBuffer<float> pulse(2, 24000);
    pulse.clear();
    pulse.setSample(0, 1200, .04f);
    pulse.setSample(1, 1200, .04f);
    auto writer = openWav(root.getChildFile("Sources/Audio/Pulse.wav"), 48000, 2, 24);
    expect(writer && writer->writeFromAudioSampleBuffer(pulse, 0, pulse.getNumSamples()),
           "Cannot save impulse");
    writer.reset();
    Clip c;
    c.file = "Sources/Audio/Pulse.wav";
    c.length = 1;
    dry.clips.push_back(c);
    dry.gain = 1;
    s.tracks = {mic, bus, dry, key, space};
    Engine e;
    expect(e.setSession(s).isEmpty(), "Graph setup failed");
    auto before = e.latencyReport();
    expect(before && before->channels.size() == 6, "Missing master or a channel");
    const auto d = delayAt(int(before->rate));
    expect(d > 0 && before->total == 3 * d && d * 3 == e.processingLatencySamples(), "Nested path delay");
    auto &m = before->channels[0];
    auto &b = before->channels[1];
    auto &k = before->channels[3];
    auto &master = before->channels.back();
    expect(m.preFader == 0 && m.output == d && m.outputId == bus.id && m.devices[0].slot == postSlot(0),
           "Insert/post location");
    expect(m.sends.size() == 1 && m.sends[0].preWait == d && m.sends[0].postWait == 0, "Send timing");
    expect(b.input == d && b.output == 2 * d && before->channels[2].outputWait == 2 * d, "Bus alignment");
    expect(k.devices.size() == 1 && k.devices[0].inputWait == d && k.devices[0].keyWait == 0 &&
               k.devices[0].keyId == bus.id,
           "Detector alignment");
    expect(master.id.isEmpty() && master.input == 2 * d && master.output == 3 * d,
           "Master input and post FX");
    String openedTrack, openedInstance;
    LatencyDesk desk(e, s, [&](const String &t, const String &id) {
        openedTrack = t;
        openedInstance = id;
    });
    auto *list = find<ListBox>(desk, "Channel alignment");
    auto *button = find<Button>(desk, "Open device");
    expect(list && button && list->getModel()->getNumRows() == 6, "Delay desk controls");
    list->selectRow(0);
    button->onClick();
    expect(openedTrack == mic.id && openedInstance == mic.postFx[0].instanceId, "Desk opened wrong effect");
    auto *save = find<Button>(desk, "Save delay report");
    expect(save && save->isEnabled(), "Save report control");
    save->onClick();
    save->onClick();
    expect(root.getChildFile("Reports").getNumberOfChildFiles(File::findFiles, "*.json") == 2,
           "Report overwrote a prior snapshot");
    const auto wave = root.getChildFile("delay-check.wav");
    expect(e.exportAudio(s, wave).isEmpty(), "Cannot export compensated impulse");
    WavAudioFormat wav;
    std::unique_ptr<AudioFormatReader> reader(wav.createReaderFor(wave.createInputStream().release(), true));
    expect(reader && reader->lengthInSamples == 24000, "Export duration includes unintended PDC");
    AudioBuffer<float> result(2, 24000);
    expect(reader->read(&result, 0, 24000, 0, true, true), "Impulse decode");
    int peak = 0;
    for (int i = 1; i < 24000; ++i)
        if (std::abs(result.getSample(0, i)) > std::abs(result.getSample(0, peak)))
            peak = i;
    expect(peak == 1200 && result.getSample(0, peak) > .001f, "Compensated print moved the impulse");
    spectral::Processor frequency;
    frequency.parameters.getParameter("frequencyProcessing")->setValueNotifyingHost(1.f);
    MemoryBlock preset;
    valid(presets::capture(frequency, "spectral-eq", preset));
    valid(e.applyPreset(3, 0, "spectral-eq", preset));
    e.refreshLatency();
    auto armed = e.latencyReport();
    expect(armed != before && armed->channels[3].devices[0].processing > 0 && armed->total > before->total,
           "Live spectral mode did not publish the new compensated key/processor path");
    expect(armed->channels[3].devices[0].inputWait == d && before->channels[3].devices[0].processing == 0,
           "Prior snapshot changed after live mode switch");
    e.capturePluginState(s);
    s.tracks[3].inserts[0].bypass = true;
    expect(e.setSession(s).isEmpty(), "Bypass graph rebuild");
    auto updated = e.latencyReport();
    expect(updated && updated != before && updated->channels[3].devices[0].bypass &&
               updated->channels[3].devices[0].inputWait == 0,
           "Bypassed effect retained a detector alignment delay");
    expect(before->channels[3].devices[0].inputWait == d, "Previous report mutated");
    s.renderRate = 96000;
    LatencySnapshot offline;
    valid(e.renderLatencyReport(s, offline));
    expect(offline && offline->rate == 96000 && offline->total == 3 * delayAt(96000),
           "Offline rate or delay");
    const auto json = offline->toJson(s);
    expect(int(json["mixLatencySamples"]) == offline->total, "Exported report mismatch");
}
} // namespace studio
