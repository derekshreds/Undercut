#include "../Plugins/Builtins.h"
#include "../Source/Engine/Render.h"
#include "../Source/Model/AutomationCurve.h"
#include "../Source/Model/SendThrows.h"
#include "../Source/UI/SendTargets.h"
#include <filesystem>
#include <stdexcept>

namespace studio
{
namespace
{
using namespace juce;
constexpr int rate = 48000, block = 127, frames = 4800;
using Buffer = AudioBuffer<float>;
void expect(bool ok, const String &message)
{
    if (!ok)
        throw std::runtime_error(("Mixer sends: " + message).toStdString());
}
struct Folder
{
    File file = File(String::fromUTF8(std::filesystem::temp_directory_path().u8string().c_str()))
                    .getChildFile("UndercutSends-" + Uuid().toString());
    Folder() { expect(createLayout(file).wasOk(), "Could not create test project"); }
    ~Folder() { file.deleteRecursively(); }
};
float signal(int source, int ch, int frame)
{
    if (frame == 821 || frame == 1773)
        return source == 0 ? (ch ? -.28f : .36f) : (ch ? .23f : -.17f);
    return (float)((source ? .07 : .11) * std::sin((frame + ch * 23) * (source ? .028 : .052)));
}
void sourceFile(const File &file, int source)
{
    Buffer b(2, frames);
    for (int ch = 0; ch < 2; ++ch)
        for (int i = 0; i < frames; ++i)
            b.setSample(ch, i, signal(source, ch, i));
    auto w = openWav(file, rate, 2, 32);
    expect(w && w->writeFromAudioSampleBuffer(b, 0, frames), "Cannot write source");
}
Track sourceTrack(const String &name, int i)
{
    auto t = makeTrack("audio", name, i);
    t.gain = 1;
    Clip c;
    c.name = name;
    c.file = "Sources/Audio/" + name + ".wav";
    c.length = 4.;
    t.clips.push_back(c);
    return t;
}
PluginSlot effect(const String &id, std::initializer_list<std::pair<const char *, float>> edits = {})
{
    PluginSlot fx;
    fx.identifier = id;
    auto p = createBuiltin(id);
    for (auto [parameter, value] : edits)
    {
        RangedAudioParameter *found = nullptr;
        for (auto *x : p->getParameters())
            if (auto *par = dynamic_cast<RangedAudioParameter *>(x); par && par->getParameterID() == parameter)
            {
                found = par;
                break;
            }
        expect(found != nullptr, "Test effect parameter missing");
        found->setValueNotifyingHost(found->convertTo0to1(value));
    }
    MemoryBlock data;
    p->getStateInformation(data);
    fx.state = data.toBase64Encoding();
    return fx;
}
Buffer render(const Session &s, int stem = -1, int quantum = block)
{
    AudioFormatManager files;
    files.registerBasicFormats();
    AudioPluginFormatManager plugins;
    KnownPluginList known;
    RenderGraph graph(s, files, plugins, known, rate, quantum, true, stem);
    expect(graph.errors.isEmpty(), graph.errors);
    const int lag = graph.latency();
    Buffer result(2, frames), buf(2, quantum);
    result.clear();
    for (int first = 0; first < frames + lag; first += quantum)
    {
        int n = std::min(quantum, frames + lag - first);
        Buffer v(buf.getArrayOfWritePointers(), 2, n);
        graph.render(v, first, n, true, nullptr, first == 0);
        int skip = std::max(0, lag - first);
        if (skip < n)
            for (int c = 0; c < 2; ++c)
                result.copyFrom(c, std::max(first - lag, 0), v, c, skip, n - skip);
    }
    return result;
}
void near(float a, float b, const String &message)
{
    expect(std::abs(a - b) < .000012f, message + " expected " + String(b, 7) + ", got " + String(a, 7));
}

Session project(const File &folder)
{
    Session s;
    s.folder = folder;
    s.bpm = 240;
    s.bars = 1;
    s.master = .71f;
    auto a = sourceTrack("A", 1), b = sourceTrack("B", 3);
    auto first = makeTrack("return", "Plate", 2), second = makeTrack("return", "Echo", 0);
    a.gain = .5f;
    a.pan = .25f;
    a.automation = {{0, .8f}};
    a.inserts = {effect("eq", {{"trim", -6.f}})};
    a.postFx = {effect("eq", {{"trim", 3.f}})};
    b.gain = 0.f;
    first.gain = .75f;
    first.pan = -.2f;
    first.inserts = {effect("eq", {{"trim", 2.f}})};
    first.postFx = {effect("eq", {{"trim", -3.f}})};
    second.gain = .65f;
    a.sends.push_back({first.id, .5f, false, true});
    b.sends.push_back({first.id, .2f, true, true});
    first.sends.push_back({second.id, .33f, true, true});
    s.tracks = {second, a, first, b};
    return s;
}
void mixLaw(Session s, bool aDry, bool aFeed, bool bFeed, bool plate, bool echo, int stem = -1)
{
    const auto out = render(s, stem);
    const float preA = Decibels::decibelsToGain(-6.f), postA = Decibels::decibelsToGain(3.f),
                preR = Decibels::decibelsToGain(2.f), postR = Decibels::decibelsToGain(-3.f);
    for (int c = 0; c < 2; ++c)
        for (int i = 0; i < frames; i += 11)
        {
            const float a = signal(0, c, i) * preA * .5f * (c == 0 ? .75f : 1.f) * .8f * postA;
            const float incoming = (aFeed ? .5f * a : 0.f) + (bFeed ? .2f * signal(1, c, i) : 0.f);
            const float wet = incoming * preR * .75f * (c == 0 ? 1.f : .8f) * postR,
                        cascade = incoming * preR * .33f * .65f;
            near(out.getSample(c, i),
                 ((aDry ? a : 0.f) + (plate ? wet : 0.f) + (echo ? cascade : 0.f)) * (stem < 0 ? s.master : 1.f),
                 "Dry/return mix");
        }
}
void routingChecks(Session s)
{
    mixLaw(s, true, true, true, true, true);
    s.tracks[1].solo = true;
    mixLaw(s, true, true, false, true, true);
    s.tracks[1].solo = false;
    s.tracks[2].solo = true;
    mixLaw(s, false, true, true, true, true);
    s.tracks[2].solo = false;
    s.tracks[0].solo = true;
    mixLaw(s, false, true, true, false, true);
    s.tracks[0].solo = false;
    s.tracks[3].mute = true;
    mixLaw(s, true, true, false, true, true);
    s.tracks[3].mute = false;
    s.tracks[2].mute = true;
    mixLaw(s, true, false, false, false, false);
    s.tracks[2].mute = false;
    s.tracks[1].mute = true;
    s.tracks[0].solo = true;
    mixLaw(s, true, false, false, false, false, 1);
    mixLaw(s, false, false, true, true, false, 2);
    mixLaw(s, false, false, true, false, true, 0);
    s.tracks[1].mute = false;
    s.tracks[2].sends[0].enabled = false;
    mixLaw(s, false, false, false, false, false, 0);
    std::vector<int> order;
    expect(channelRenderOrder(s, order).wasOk() && order.size() == 4, "Missing valid render order");
    expect(!canSendTo(s, s.tracks[0].id, s.tracks[2].id) && !canSendTo(s, s.tracks[0].id, s.tracks[0].id),
           "Allowed return feedback");
    expect(!canSendTo(s, s.tracks[2].id, s.tracks[1].id) && canSendTo(s, s.tracks[1].id, s.tracks[0].id),
           "Invalid send destination eligibility");
    expect(!canSidechainFrom(s, 1, s.tracks[0].id), "Allowed feedback through a return sidechain");
    expect(saveSession(s).wasOk(), "Could not save routing");
    Session reopened;
    expect(loadSession(sessionFile(s), reopened).wasOk(), "Could not reopen routing");
    expect(reopened.tracks[0].type == "return" && reopened.tracks[3].sends[0].targetId == reopened.tracks[2].id &&
               reopened.tracks[3].sends[0].preFader && !reopened.tracks[2].sends[0].enabled,
           "Lost a persisted send setting");
    near(reopened.tracks[3].sends[0].gain, .2f, "Saved send gain");
    auto cycle = reopened;
    cycle.tracks[0].sends.push_back({cycle.tracks[2].id, 1, true, true});
    expect(channelRenderOrder(cycle, order).failed() && saveSession(cycle).failed(), "Saved a feedback cycle");
    disconnectSidechains(reopened, reopened.tracks[2].id);
    reopened.tracks.erase(reopened.tracks.begin() + 2);
    expect(reopened.tracks[1].sends.empty() && reopened.tracks[2].sends.empty() &&
               channelRenderOrder(reopened, order).wasOk(),
           "Deleted return left dangling sends");
}
void compensation(const File &folder)
{
    Session s;
    s.folder = folder;
    s.bpm = 240;
    s.bars = 1;
    s.master = 1;
    auto a = sourceTrack("A", 0);
    a.gain = 0;
    a.postFx = {effect("limiter")};
    auto b = sourceTrack("B", 1);
    b.inserts = {effect("limiter")};
    auto r = makeTrack("return", "Reverb", 2), r2 = makeTrack("return", "Space", 3);
    r.inserts = {effect("limiter")};
    a.sends = {{r.id, .5f, true, true}};
    b.sends = {{r.id, .75f, false, true}};
    r.sends = {{r2.id, .6f, false, true}};
    s.tracks = {r2, b, r, a};
    s.masterPostFx = {effect("limiter")};
    auto mix = render(s), wet = render(s, 2, 193), cascade = render(s, 0, 61), dry = render(s, 1);
    for (int c = 0; c < 2; ++c)
        for (int i = 0; i < frames; ++i)
        {
            const float x = signal(0, c, i) * .5f + signal(1, c, i) * .75f;
            if (std::abs(wet.getSample(c, i) - x) > .000012f ||
                std::abs(cascade.getSample(c, i) - x * .6f) > .000012f ||
                std::abs(mix.getSample(c, i) - signal(1, c, i) - x * 1.6f) > .000018f ||
                std::abs(dry.getSample(c, i) - signal(1, c, i)) > .000012f)
                throw std::runtime_error("Mixer sends: return PDC did not align pre/post contributors, cascades "
                                         "and isolated stems at frame " +
                                         std::to_string(i));
        }
    AudioFormatManager f;
    f.registerBasicFormats();
    AudioPluginFormatManager p;
    KnownPluginList known;
    RenderGraph graph(s, f, p, known, rate, block, false);
    auto *device = graph.processor(2, 0);
    expect(device != nullptr, "Return FX editor address missing");
    const int old = graph.latency(), delay = device->getLatencySamples();
    device->setLatencySamples(delay + 79);
    expect(graph.latencyNeedsRefresh(), "Live latency change was not detected");
    auto update = graph.prepareLatencyRefresh();
    update();
    expect(graph.latency() == old + 79 && graph.processor(2, 0) == device && !graph.latencyNeedsRefresh(),
           "Live return PDC refresh replaced the plug-in or retained stale delay");
}
void returnKey(const File &folder)
{
    Session s;
    s.folder = folder;
    s.master = 1;
    s.bpm = 240;
    s.bars = 1;
    auto vocal = sourceTrack("A", 0), drums = sourceTrack("B", 1), key = makeTrack("return", "Key bus", 2);
    vocal.inserts = {effect("compressor", {{"threshold", -42}, {"ratio", 16}, {"attack", .1f}, {"release", 80}})};
    vocal.inserts[0].sidechainTrackId = key.id;
    drums.gain = 0;
    drums.sends = {{key.id, 1, true, true}};
    key.gain = 0;
    s.tracks = {vocal, drums, key};
    auto wet = render(s, 0);
    s.tracks[0].solo = true;
    auto solo = render(s);
    for (int i = 0; i < frames; i += 11)
        near(solo.getSample(0, i), wet.getSample(0, i), "Solo silenced an upstream FX return key");
    s.tracks[0].solo = false;
    s.tracks[0].inserts[0].sidechainTrackId = drums.id;
    auto direct = render(s, 0);
    s.tracks[0].inserts.clear();
    auto unkeyed = render(s, 0);
    expect(wet.getRMSLevel(0, 600, 3000) < .65f * unkeyed.getRMSLevel(0, 600, 3000),
           "Return sidechain did not duck the selected stem");
    for (int i = 0; i < frames; i += 13)
        near(wet.getSample(0, i), direct.getSample(0, i), "Return key dependency");
}
void sendBalance(const File& folder)
{
    Session s;
    s.folder = folder;
    s.bpm = 240.;
    s.bars = 1;
    s.master = 1.f;
    auto source = sourceTrack("A", 0), slower = sourceTrack("B", 1);
    auto echo = makeTrack("return", "Balance throw", 2), room = makeTrack("return", "Dry room", 3);
    source.gain = .8f;
    source.pan = -.25f;
    slower.inserts = {effect("limiter"), effect("limiter")};
    source.sends = {{echo.id, .7f, true, true}, {room.id, .2f, false, true}};
    slower.sends = {{echo.id, .33f, false, true}};
    s.tracks = {source, slower, echo, room};
    const auto dry = render(s, 0), roomBefore = render(s, 3);
    auto& first = s.tracks[0].sends.front();
    first.balance = -.4f;
    const auto fixed = render(s, 2);
    for (int ch = 0; ch < 2; ++ch)
        for (int i = 0; i < frames; ++i)
            near(fixed.getSample(ch, i),
                 signal(0, ch, i) * .7f * (ch == 0 ? 1.f : .6f) + signal(1, ch, i) * .33f,
                 "Static send balance changed the other feed or used the wrong side");

    const auto at = [](int frame) { return double(frame) / (rate / 4.); };
    first.balanceAutomation = {{0., 0.f, Interpolation::hold},
                               {at(821), 1.f, Interpolation::linear},
                               {at(1773), .5f}};
    for (bool pre : {true, false})
    {
        first.preFader = pre;
        const auto moving = render(s, 2, 127), partitioned = render(s, 2, 61);
        const auto unchanged = render(s, 0), otherSend = render(s, 3);
        for (int ch = 0; ch < 2; ++ch)
            for (int i = 0; i < frames; ++i)
            {
                const float normalized = i < 821 ? 0.f : i < 1773
                    ? 1.f - .5f * float(i - 821) / float(1773 - 821) : .5f;
                const float pan = automation::panFromUnit(normalized);
                const float gain = 1.f - std::max(0.f, ch == 0 ? pan : -pan);
                const float signalA = pre ? signal(0, ch, i) : dry.getSample(ch, i);
                near(moving.getSample(ch, i), signalA * .7f * gain + signal(1, ch, i) * .33f,
                     "Automated send balance did not follow the compensated return clock");
                near(partitioned.getSample(ch, i), moving.getSample(ch, i), "Send balance moved with callback size");
                expect(dry.getSample(ch, i) == unchanged.getSample(ch, i) &&
                       roomBefore.getSample(ch, i) == otherSend.getSample(ch, i),
                       "Changing send balance affected the source or the other return");
            }
    }
    expect(saveSession(s).wasOk() && int(JSON::parse(sessionFile(s))["version"]) == 20,
           "Session did not retain the send balance schema");
    Session recalled;
    expect(loadSession(sessionFile(s), recalled).wasOk(), "Could not reopen send balance");
    const auto& restored = recalled.tracks[0].sends.front();
    expect(restored.balance == first.balance && restored.balanceAutomation.size() == first.balanceAutomation.size() &&
           recalled.tracks[0].sends.back().balanceAutomation.empty(),
           "Send balance or its independent envelope changed on recall");
    const auto before = render(s, 2), after = render(recalled, 2);
    for (int ch = 0; ch < 2; ++ch)
        for (int i = 0; i < frames; ++i)
            expect(before.getSample(ch, i) == after.getSample(ch, i), "Recalled balance changed return samples");
}
void sendAutomation(const File &folder)
{
    Session s;
    s.folder = folder;
    s.bpm = 240;
    s.bars = 1;
    s.master = 1;
    auto source = sourceTrack("A", 0), slow = sourceTrack("B", 1), ret = makeTrack("return", "Throw", 2);
    source.gain = 0;
    source.postFx = {effect("limiter")};
    slow.inserts = {effect("limiter"), effect("limiter")};
    source.sends = {{ret.id,
                     0,
                     true,
                     true,
                     {{777. / 12000, 0}, {801. / 12000, 1.4f}, {1679. / 12000, 1.4f}, {1701. / 12000, 0}}}};
    slow.sends = {{ret.id, .1f, false, true, {}}};
    ret.inserts = {effect("limiter")};
    s.tracks = {ret, source, slow};
    auto level = [](int i)
    {
        if (i < 777 || i > 1700)
            return 0.f;
        if (i < 801)
            return 1.4f * (i - 777) / 24.f;
        if (i <= 1679)
            return 1.4f;
        return 1.4f * (1701 - i) / 22.f;
    };
    auto wet = render(s, 0, 173);
    for (int c = 0; c < 2; ++c)
        for (int i = 0; i < frames; ++i)
        {
            const auto expected = signal(0, c, i) * level(i) + .1f * signal(1, c, i);
            if (std::abs(wet.getSample(c, i) - expected) > .000013f)
                throw std::runtime_error("Send envelope failed to follow compensated content at frame " +
                                         std::to_string(i));
        }
    expect(saveSession(s).wasOk(), "Could not save the throw");
    Session reopened;
    expect(loadSession(sessionFile(s), reopened).wasOk(), "Could not reopen the throw");
    const auto &saved = reopened.tracks[1].sends[0];
    expect(saved.targetId == ret.id && saved.gain == 0 && saved.automation.size() == 4 &&
               saved.automation[2].value == 1.4f,
           "Lost an automated send on recall");
    auto cropped = reopened;
    cropped.songStart = 810. / 12000;
    cropped.songEnd = 1805. / 12000;
    Engine engine;
    auto file = folder.getChildFile("Stems/Just the throw.wav");
    expect(engine.exportAudio(cropped, file, 0).isEmpty(), "Could not export the cropped wet stem");
    WavAudioFormat wf;
    std::unique_ptr<AudioFormatReader> reader(wf.createReaderFor(file.createInputStream().release(), true));
    expect(reader && reader->lengthInSamples == 995, "Wrong cropped return length");
    Buffer samples(2, 995);
    reader->read(&samples, 0, 995, 0, true, true);
    for (int c = 0; c < 2; ++c)
        for (int i = 0; i < 995; i += 3)
            near(samples.getSample(c, i), wet.getSample(c, 810 + i),
                 "Cropped send throw differed from full render");
    // Change the envelope and pre/post tap without replacing the running return or its editor.
    AudioFormatManager formats;
    formats.registerBasicFormats();
    AudioPluginFormatManager plugins;
    KnownPluginList known;
    RenderGraph graph(s, formats, plugins, known, rate, block, false, 0);
    auto *original = graph.processor(0, 0);
    s.tracks[1].sends[0].preFader = false;
    s.tracks[1].sends[0].automation = {{0, .9f}};
    graph.mixSettings(s);
    graph.reset();
    Buffer b(2, block);
    const int first = 900, latency = graph.latency();
    int checked = 0;
    for (int k = 0; k <= latency + block; k += block)
    {
        graph.render(b, first + k, block, true, nullptr, k == 0);
        for (int j = 0; j < block; ++j)
            if (k + j >= latency)
            {
                int index = first + k + j - latency;
                near(b.getSample(0, j), .1f * signal(1, 0, index), "Post-fader send from silent track");
                ++checked;
            }
    }
    expect(checked > 0 && graph.processor(0, 0) == original, "Editing send automation replaced its return device");
}

void trackPanAutomation(const File& folder)
{
    Session session;
    session.folder = folder;
    session.bpm = 240.;
    session.bars = 1;
    session.master = 1.f;
    session.renderBits = 32;
    auto source = sourceTrack("A", 0);
    auto pre = makeTrack("return", "Before pan", 1), post = makeTrack("return", "After pan", 2);
    pre.gain = post.gain = 1.f;
    source.gain = .75f;
    source.pan = -.6f;
    source.automation = {{0., .8f}};
    source.inserts = {effect("limiter")};
    source.postFx = {effect("eq", {{"trim", -3.f}})};
    source.sends = {{pre.id, .4f, true}, {post.id, .55f, false}};
    source.panAutomation = {{.06, .9f, Interpolation::hold}, {.11, .2f, Interpolation::bezier, 0.f, 1.f},
                            {.2, .72f, Interpolation::linear, 1.f / 3.f, 2.f / 3.f, .64f}, {.34, .09f}};
    session.tracks = {source, pre, post};
    const auto signalTrack = render(session, 0), early = render(session, 1), late = render(session, 2, 193);
    const auto otherPartition = render(session, 2, 241);
    const auto expected = [](double beat)
    {
        if (beat < .06) return .2 + .7 * beat / .06;
        if (beat < .11) return .9;
        if (beat < .2)
        {
            const auto t = (beat - .11) / .09;
            return .2 + .44 * t * t * (3. - 2. * t);
        }
        return beat < .34 ? .72 + (.09 - .72) * (beat - .2) / .14 : .09;
    };
    const auto postGain = Decibels::decibelsToGain(-3.f);
    for (int i = 0; i < frames; ++i)
    {
        const auto beat = i / 12000.;
        const auto pan = float(2. * expected(beat) - 1.);
        near(automation::panAt(source, beat), pan, "shared Pan readout disagrees with the envelope");
        for (int channel = 0; channel < 2; ++channel)
        {
            const auto balance = std::min(1.f, channel == 0 ? 1.f - pan : 1.f + pan);
            const auto input = signal(0, channel, i);
            const auto predicted = input * .75f * .8f * postGain * balance;
            near(signalTrack.getSample(channel, i), predicted, "compensated Pan fader");
            near(early.getSample(channel, i), input * .4f, "pre-fader send included Pan");
            near(late.getSample(channel, i), predicted * .55f, "post-fader send lost Pan");
            near(otherPartition.getSample(channel, i), late.getSample(channel, i), "Pan changed with block partition");
        }
    }
    session.tempos = {{0., 240., true}, {.45, 179., false}};
    const ConductorMap tempo(session);
    const auto mapped = render(session, 0);
    for (int i = 0; i < frames; ++i)
    {
        const auto beat = tempo.frameToBeat(i, rate);
        // The event belongs to the nearest frame, while panAt is a continuous beat readout.
        if (std::abs(beat - .11) < .0003 || std::abs(beat - .2) < .0003) continue;
        const auto pan = float(2. * expected(beat) - 1.);
        for (int channel = 0; channel < 2; ++channel)
            expect(std::abs(mapped.getSample(channel, i) - signal(0, channel, i) * .75f * .8f * postGain *
                                std::min(1.f, channel == 0 ? 1.f - pan : 1.f + pan)) < .00009f,
                   "Pan did not follow mapped conductor time");
    }

    AudioFormatManager formats;
    formats.registerBasicFormats();
    AudioPluginFormatManager plugins;
    KnownPluginList known;
    RenderGraph graph(session, formats, plugins, known, rate, block, false, 0);
    auto* const existingEffect = graph.processor(0, 0);
    session.tracks[0].panAutomation = {{0., 1.f}};
    auto install = graph.prepareMixSettings(session);
    install();
    graph.reset();
    Buffer current(2, block);
    const auto delay = graph.latency();
    for (int i = 0; i <= delay + block; i += block)
        graph.render(current, i, block, true, nullptr, i == 0);
    expect(existingEffect && graph.processor(0, 0) == existingEffect &&
               current.getMagnitude(0, 0, block) == 0.f && current.getMagnitude(1, 0, block) > .02f,
           "live Pan edit replaced its insert or failed to change the current graph");

    session.tempos.clear();
    session.songEnd = .16;
    session.exportTailSeconds = .19;
    session.tracks = {source};
    session.tracks[0].sends.clear();
    session.tracks[0].inserts = {effect("echo", {{"sync", 0.f}, {"timeMs", 45.f}, {"mix", 53.f}, {"feedback", 16.f}})};
    session.tracks[0].postFx.clear();
    auto centered = session;
    centered.tracks[0].pan = 0.f;
    centered.tracks[0].panAutomation.clear();
    Engine engine(false);
    auto bounce = [&](const Session& model, const String& label)
    {
        const auto file = folder.getChildFile("Stems").getChildFile(label + ".wav");
        expect(engine.exportAudio(model, file, 0).isEmpty(), "Could not print Pan test tail");
        std::unique_ptr<AudioFormatReader> reader(WavAudioFormat().createReaderFor(file.createInputStream().release(), true));
        expect(reader && reader->usesFloatingPointData, "Missing 32-bit Pan test bounce");
        Buffer audio(2, int(reader->lengthInSamples));
        expect(reader->read(&audio, 0, audio.getNumSamples(), 0, true, true), "Could not read Pan test bounce");
        return audio;
    };
    const auto dry = bounce(centered, "Pan tail centered"), printed = bounce(session, "Pan tail held");
    const int edge = roundToInt(session.songEnd * 12000.);
    expect(dry.getMagnitude(0, edge, dry.getNumSamples() - edge) > .01f, "Pan tail fixture was silent");
    for (int channel = 0; channel < 2; ++channel)
        for (int i = 0; i < dry.getNumSamples(); ++i)
        {
            const auto pan = float(2. * expected(std::min(session.songEnd, i / 12000.)) - 1.);
            near(printed.getSample(channel, i),
                 dry.getSample(channel, i) * std::min(1.f, channel == 0 ? 1.f - pan : 1.f + pan),
                 "printed Pan did not hold its value through the effect tail");
        }
}

void livePhaseChange(const File &folder)
{
    Session s;
    s.folder = folder;
    s.bpm = 240;
    s.bars = 1;
    s.master = 1;
    s.renderBits = 32;
    auto a = sourceTrack("A", 1), r = makeTrack("return", "Linear-phase return", 0);
    a.gain = 0;
    r.inserts = {{"spectral-eq"}};
    a.sends = {{r.id, 1, true, true}};
    s.tracks = {r, a};
    Engine e;
    expect(e.setSession(s).isEmpty(), "Cannot prepare the Spectral return");
    expect(e.processingLatencySamples() == 0, "Minimum-phase return unexpectedly delayed the mix");
    auto editor = e.createEditor(0, 0);
    expect(editor != nullptr, "Cannot open Spectral return");
    auto &proc = editor->processor;
    const juce::ScopeGuard close{[&] { proc.editorBeingDeleted(editor.get()); }};
    juce::AudioProcessorParameter *choice = nullptr;
    for (auto *p : proc.getParameters())
        if (auto *id = dynamic_cast<juce::HostedAudioProcessorParameter *>(p);
            id && id->getParameterID() == "phaseMode")
            choice = p;
    expect(choice != nullptr, "Spectral phase-mode parameter is missing");
    choice->setValueNotifyingHost(1.f);
    e.refreshLatency();
    const int latency = proc.getLatencySamples();
    expect(latency > 0 && e.processingLatencySamples() == latency,
           "Engine did not adopt Spectral's live linear-phase latency");
    e.capturePluginState(s);
    for (int stem : {-1, 0})
    {
        auto file = folder.getChildFile(stem < 0 ? "Mixdowns/Linear return.wav" : "Stems/Linear return.wav");
        expect(e.exportAudio(s, file, stem).isEmpty(), "Failed linear-phase return bounce");
        juce::WavAudioFormat format;
        std::unique_ptr<juce::AudioFormatReader> reader(
            format.createReaderFor(file.createInputStream().release(), true));
        expect(reader && reader->lengthInSamples == rate,
               "Linear-phase stem/mix is not aligned with project bounds");
        Buffer out(2, frames);
        reader->read(&out, 0, frames, 0, true, true);
        for (int ch = 0; ch < 2; ++ch)
            for (int sample : {821, 822, 1773, 1774, 2261})
                near(out.getSample(ch, sample), signal(0, ch, sample),
                     "Restored linear-phase PDC changed return timing");
    }
    choice->setValueNotifyingHost(0.f);
    e.refreshLatency();
    expect(e.processingLatencySamples() == 0 && proc.getLatencySamples() == 0,
           "Engine retained latency after returning to minimum phase");
    expect(editor->processor.getActiveEditor() == editor.get(), "PDC refresh replaced the live device editor");
}

void clipThrows(const File &folder)
{
    Session s;
    s.folder = folder;
    s.bpm = 240.;
    s.bars = 1;
    auto a = sourceTrack("A", 0), b = sourceTrack("B", 1);
    auto bus = makeTrack("return", "Ping-pong", 2);
    bus.inserts = {effect("echo", {{"sync", 0}, {"timeMs", 5}, {"mix", 100}, {"width", 100},
                                  {"pingPong", 1}, {"feedback", 50}, {"ducking", 0}})};
    const String target = bus.id;
    const std::vector<sendThrows::Window> windows{{a.id, {.08, .17}}, {a.id, {.14, .23}}, {b.id, {.31, .38}}};
    s.tracks = {a, b, bus};
    bool added = false;
    expect(sendThrows::write(s, windows, target, .08, 1.f, added).wasOk() && added,
           "Could not write a ping-pong throw from both sources");
    for (int index = 0; index < 2; ++index)
    {
        const auto &route = s.tracks[size_t(index)].sends.at(0);
        expect(route.enabled && !route.preFader && route.gain == 0.f && route.targetId == target,
               "New throw route is hot outside its envelopes or tapped the wrong point");
        expect(route.automation.front().beat == 0. && route.automation.front().value == 0.f &&
                   route.automation.back().value == 0.f, "Throw failed to return to the original level");
    }
    const auto wet = render(s, 2), otherQuantum = render(s, 2, 256);
    for (int ch = 0; ch < 2; ++ch)
        for (int i = 0; i < frames; ++i)
            near(wet.getSample(ch, i), otherQuantum.getSample(ch, i), "Throw differs by render block partition");
    expect(wet.getMagnitude(0, 0, 1000) == 0.f && wet.getMagnitude(1, 0, 1000) == 0.f &&
               wet.getMagnitude(0, 1500, 1000) > .02f && wet.getMagnitude(1, 1500, 1000) > .01f,
           "Throw leaked before the selected hit or failed to alternate into both channels");
    expect(saveSession(s).wasOk(), "Could not save the throw");
    Session saved;
    expect(loadSession(sessionFile(s), saved).wasOk() && saved.tracks[1].sends[0].automation == s.tracks[1].sends[0].automation,
           "Reload changed a written throw");
    const auto recall = render(saved, 2);
    for (int ch = 0; ch < 2; ++ch)
        for (int i = 0; i < frames; ++i)
            near(wet.getSample(ch, i), recall.getSample(ch, i), "Reload changed throw PCM");

    auto &route = saved.tracks[0].sends[0];
    route.preFader = true;
    route.gain = .4f;
    route.automation = {{0., .17f, Interpolation::bezier, -.73f, 1.7f},
                        {.42, .73f, Interpolation::bezier, 1.4f, -.23f, .51f},
                        {.8, .32f, Interpolation::hold}};
    const auto prior = route.automation;
    auto at = [](const std::vector<Point> &points, double beat) {
        const auto next = std::upper_bound(points.begin(), points.end(), beat,
                                           [](double b, const Point &p) { return b < p.beat; });
        const auto &left = *(next - 1);
        if (next == points.end()) return left.value;
        return automation::value(left, automation::arrival(*next), (beat - left.beat) / (next->beat - left.beat));
    };
    saved.tracks[1].sends[0].enabled = false;
    expect(sendThrows::write(saved, windows, target, 0., .9f, added).failed() && route.automation == prior,
           "A disabled route left a partial multitrack throw");
    const std::vector<sendThrows::Window> one(windows.begin(), windows.begin() + 2);
    expect(sendThrows::write(saved, one, target, 0., .9f, added).wasOk() && !added && route.preFader && route.gain == .4f,
           "Existing route settings changed on an envelope edit");
    for (int i = 0; i <= 1000; ++i)
    {
        const auto beat = i * .001;
        if (beat < .08 || beat >= .23) near(at(route.automation, beat), at(prior, beat), "Changed a curve outside the throw");
        if (beat > .1 && beat < .21) near(at(route.automation, beat), .9f, "Overlapping throws did not merge");
    }

    route.balance = -.2f;
    route.balanceAutomation = {{0., .27f, Interpolation::bezier, .2f, .76f},
                               {.39, .71f, Interpolation::hold, 0.f, 1.f, .52f},
                               {.7, .3f}};
    const auto balanceBefore = route.balanceAutomation;
    const auto levelBefore = route.automation;
    const auto id = saved.tracks.front().id;
    const std::vector<sendThrows::Window> alternating{{id, {.3, .37}}, {id, {.08, .17}},
                                                       {id, {.14, .23}}};
    auto invalid = alternating;
    invalid.push_back({saved.tracks[1].id, {.24, .29}});
    expect(sendThrows::write(saved, invalid, target, 0., .67f, added, -.8f).failed() &&
           route.automation == levelBefore && route.balanceAutomation == balanceBefore,
           "An invalid source committed part of an alternating throw");
    expect(sendThrows::write(saved, alternating, target, 0., .67f, added, -.8f).wasOk() &&
           !added && route.preFader && route.balance == -.2f, "Alternating throw failed on an existing send");
    for (int i = 0; i < 1000; ++i)
    {
        const auto beat = i * .001;
        if (beat < .08 || (beat >= .23 && beat < .3) || beat >= .37)
            near(at(route.balanceAutomation, beat), at(balanceBefore, beat), "Stereo throw edited balance outside its clips");
        if (beat > .102 && beat < .21)
            near(at(route.balanceAutomation, beat), .1f, "Merged early throw did not stay on the left");
        if (beat > .319 && beat < .351)
            near(at(route.balanceAutomation, beat), .9f, "Later throw did not alternate right");
    }
    expect(sendThrows::write(saved, alternating, target, 0., .67f, added, .8f).wasOk(),
           "Right-first throw could not replace the earlier pattern");
    near(at(route.balanceAutomation, .14), .9f, "Right-first throw started on the wrong side");
    near(at(route.balanceAutomation, .33), .1f, "Right-first throw did not answer left");
    expect(saveSession(saved).wasOk() && loadSession(sessionFile(saved), s).wasOk(),
           "Alternating throw could not be saved and reopened");
    near(at(s.tracks[0].sends.front().balanceAutomation, .33), .1f, "Portable session lost the stereo throw");
}

void sharedSends(const File& folder)
{
    Session session;
    session.folder = folder;
    session.bpm = 240.;
    session.bars = 1;
    session.master = 1.f;
    auto a = sourceTrack("A", 0), b = sourceTrack("B", 1);
    auto room = makeTrack("return", "Shared room", 2), far = makeTrack("return", "Downstream space", 3);
    a.gain = b.gain = 0.f;
    a.sends.push_back({room.id, .31f, true, true, {{0., .25f}}});
    room.sends.push_back({far.id, .1f, false, true});
    const auto sourceA = a.id, sourceB = b.id, target = room.id, downstream = far.id;
    session.tracks = {a, b, room, far};
    const auto before = sessionSnapshotDigest(session);
    int added = -1;
    expect(sendsUI::addSharedSend(session, {sourceB, downstream}, target, .5f, true, added).failed() &&
               sessionSnapshotDigest(session) == before && added == -1,
           "A rejected shared route created a partial send or feedback");
    expect(sendsUI::addSharedSend(session, {sourceB, sourceB}, target, .5f, true, added).failed() &&
               sessionSnapshotDigest(session) == before, "A repeated source created a shared send");
    expect(sendsUI::addSharedSend(session, {sourceA, sourceB}, target, .5f, true, added).wasOk() && added == 1,
           "A shared send did not fill the missing route");
    const auto& earlier = session.tracks[0].sends.front();
    expect(session.tracks[0].sends.size() == 1 && earlier.gain == .31f && earlier.automation == a.sends.front().automation &&
               session.tracks[1].sends.front().preFader, "A shared send replaced the earlier tap, automation or gain");
    const auto rendered = render(session, 2);
    for (int c = 0; c < 2; ++c)
        for (int frame = 0; frame < frames; frame += 13)
            near(rendered.getSample(c, frame), signal(0, c, frame) * .25f + signal(1, c, frame) * .5f,
                 "Shared return sum and pre-fader tap");
}

} // namespace
void checkSends()
{
    Folder root;
    sourceFile(root.file.getChildFile("Sources/Audio/A.wav"), 0);
    sourceFile(root.file.getChildFile("Sources/Audio/B.wav"), 1);
    routingChecks(project(root.file));
    compensation(root.file);
    returnKey(root.file);
    sendAutomation(root.file);
    sendBalance(root.file);
    trackPanAutomation(root.file);
    clipThrows(root.file);
    sharedSends(root.file);
    livePhaseChange(root.file);
}
} // namespace studio
