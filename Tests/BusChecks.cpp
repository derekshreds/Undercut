#include "../Plugins/Builtins.h"
#include "../Source/Engine/Render.h"
#include <filesystem>
#include <stdexcept>

namespace studio
{
namespace
{
using namespace juce;
constexpr int rate = 48000, samples = 3072;
using Audio = AudioBuffer<float>;
void verify(bool ok, const String &why)
{
    if (!ok)
        throw std::runtime_error(("Group buses: " + why).toStdString());
}
struct Temp
{
    File root = File(String::fromUTF8(std::filesystem::temp_directory_path().u8string().c_str()))
                    .getChildFile("UndercutGroups-" + Uuid().toString());
    Temp() { verify(createLayout(root).wasOk(), "Could not create test session"); }
    ~Temp() { root.deleteRecursively(); }
};
float sample(int src, int ch, int frame)
{
    return (float)((src ? .32 : .47) * std::sin((frame + ch * 17) * (src ? .065 : .044)) +
                   .095 * std::sin((frame - ch * 31) * .098));
}
Track track(const File &folder, int src)
{
    auto name = src ? "Bass" : "Kick";
    auto t = makeTrack("audio", name, src);
    t.gain = src ? .5f : 1.f;
    Clip c;
    c.name = name;
    c.length = 4;
    c.file = "Sources/Audio/" + String(name) + ".wav";
    t.clips = {c};
    Audio audio(2, rate);
    for (int ch = 0; ch < 2; ++ch)
        for (int i = 0; i < rate; ++i)
            audio.setSample(ch, i, sample(src, ch, i));
    auto w = openWav(folder.getChildFile(c.file), rate, 2, 32);
    verify(w && w->writeFromAudioSampleBuffer(audio, 0, rate), "Cannot create stereo source");
    return t;
}
PluginSlot device(String id, std::initializer_list<std::pair<const char *, float>> changes = {})
{
    PluginSlot f;
    f.identifier = id;
    auto p = createBuiltin(id);
    verify(p != nullptr, "Test processor unavailable");
    for (auto [name, v] : changes)
    {
        juce::RangedAudioParameter *field = nullptr;
        for (auto *x : p->getParameters())
            if (auto *param = dynamic_cast<juce::RangedAudioParameter *>(x);
                param && param->getParameterID() == name)
            {
                field = param;
                break;
            }
        verify(field != nullptr, "Test parameter unavailable");
        field->setValueNotifyingHost(field->convertTo0to1(v));
    }
    MemoryBlock state;
    p->getStateInformation(state);
    f.state = state.toBase64Encoding();
    return f;
}
// Member tracks and their group are deliberately interleaved with parent/return channels in reverse dependency
// order.
Session fixture(const File &folder)
{
    Session s;
    s.folder = folder;
    s.master = 1;
    s.bpm = 240;
    s.bars = 1;
    s.renderBits = 32;
    auto parent = makeTrack("group", "Band", 0), a = track(folder, 0), r = makeTrack("return", "Room", 2),
         child = makeTrack("group", "Rhythm", 3), b = track(folder, 1), aux = makeTrack("return", "Parallel", 5);
    a.outputId = child.id;
    b.outputId = child.id;
    child.outputId = parent.id;
    r.outputId = parent.id;
    parent.gain = .6f;
    child.gain = .7f;
    r.gain = .4f;
    aux.gain = .8f;
    a.sends = {{r.id, .25f, false, true, {}}};
    child.sends = {{aux.id, .5f, false, true, {}}};
    s.tracks = {parent, a, r, child, b, aux};
    return s;
}
Audio render(const Session &s, int stem = -1, bool feed = false, int block = 127)
{
    AudioFormatManager f;
    f.registerBasicFormats();
    AudioPluginFormatManager p;
    KnownPluginList known;
    RenderGraph g(s, f, p, known, rate, block, true, stem, feed);
    verify(g.errors.isEmpty(), g.errors);
    const int lag = g.latency();
    Audio out(2, samples), scratch(2, block);
    out.clear();
    for (int at = 0; at < samples + lag; at += block)
    {
        int n = std::min(block, samples + lag - at);
        Audio view(scratch.getArrayOfWritePointers(), 2, n);
        g.render(view, at, n, true, nullptr, at == 0);
        int skip = std::max(0, lag - at);
        if (skip < n)
            for (int ch = 0; ch < 2; ++ch)
                out.copyFrom(ch, std::max(0, at - lag), view, ch, skip, n - skip);
    }
    return out;
}
float error(const Audio &a, const Audio &b)
{
    verify(a.getNumSamples() == b.getNumSamples(), "Different stem lengths");
    float worst = 0;
    for (int ch = 0; ch < 2; ++ch)
        for (int i = 0; i < a.getNumSamples(); ++i)
            worst = std::max(worst, std::abs(a.getSample(ch, i) - b.getSample(ch, i)));
    return worst;
}
void linearMix(const Session &s, bool dryA, bool dryB, bool wet, bool parallel, bool childOn = true, int stem = -1)
{
    auto out = render(s, stem);
    for (int ch = 0; ch < 2; ++ch)
        for (int i = 0; i < samples; i += 7)
        {
            float a = sample(0, ch, i), b = .5f * sample(1, ch, i);
            const float grouped = childOn ? .7f * ((dryA ? a : 0.f) + (dryB ? b : 0.f)) : 0.f;
            const float room = wet ? .4f * .25f * a : 0.f;
            const float parent = .6f * (grouped + room);
            const float side = parallel ? .8f * .5f * grouped : 0.f;
            const float expected = stem < 0    ? (parent + side) * s.master
                                   : stem == 0 ? parent
                                   : stem == 1 ? a
                                   : stem == 2 ? room
                                   : stem == 3 ? grouped
                                   : stem == 4 ? b
                                               : side;
            if (std::abs(out.getSample(ch, i) - expected) > 1.e-5f)
                throw std::runtime_error("Group buses: unexpected dry or parallel signal at frame " +
                                         std::to_string(i) + " for print " + std::to_string(stem));
        }
}
void laws(Session s)
{
    verify(masterFeedTracks(s) == std::vector<int>{0, 5}, "Incorrect top-level feeds");
    linearMix(s, true, true, true, true);
    s.tracks[1].solo = true;
    linearMix(s, true, false, true, true);
    s.tracks[1].solo = false;
    s.tracks[3].solo = true;
    linearMix(s, true, true, false, true);
    s.tracks[3].solo = false;
    s.tracks[0].solo = true;
    linearMix(s, true, true, true, false);
    s.tracks[0].solo = false;
    s.tracks[2].solo = true;
    linearMix(s, false, false, true, false);
    s.tracks[2].solo = false;
    s.tracks[3].mute = true;
    linearMix(s, false, false, true, false, false);
    s.tracks[3].mute = false;
    s.tracks[1].mute = true;
    linearMix(s, false, true, false, true);
    linearMix(s, true, false, false, false, true, 1);
    s.tracks[1].mute = false;
    for (int i = 0; i < 6; ++i)
        linearMix(s, true, true, true, true, true, i);
}
void reconstruction(Session s)
{
    // Sum after a nonlinear bus and sidechain-driven return. Printing members independently and adding
    // them through the same limiter would not reproduce the group's gain reduction or envelope history.
    s.tracks[3].postFx = {device("limiter", {{"ceiling", -12.f}, {"drive", 5.f}})};
    s.tracks[2].postFx = {device("limiter")};
    s.tracks[5].inserts = {device("compressor", {{"threshold", -42.f}, {"ratio", 12.f}, {"attack", .1f}})};
    s.tracks[5].inserts[0].sidechainTrackId = s.tracks[2].id;
    auto graphPrint = [&](const Session &mix)
    {
        auto master = render(mix);
        Audio sum(2, samples);
        sum.clear();
        for (int feed : masterFeedTracks(mix))
        {
            auto print = render(mix, feed, true);
            for (int c = 0; c < 2; ++c)
                sum.addFrom(c, 0, print, c, 0, samples);
        }
        verify(error(sum, master) < .000002f, "Top-level feed files do not reconstruct the unity master");
    };
    graphPrint(s);
    auto unprocessed = s;
    unprocessed.tracks[3].postFx.clear();
    verify(error(render(s), render(unprocessed)) > .025f,
           "Nonlinear PDC fixture failed to exercise the group processor");
    for (int solo = 0; solo < 6; ++solo)
    {
        s.tracks[(size_t)solo].solo = true;
        graphPrint(s);
        s.tracks[(size_t)solo].mute = true;
        graphPrint(s);
        s.tracks[(size_t)solo].mute = false;
        s.tracks[(size_t)solo].solo = false;
    }
    s.tracks[1].solo = true;
    s.tracks[4].mute = true;
    s.songStart = 1.037;
    s.songEnd = 1.347;
    s.exportTailSeconds = .01;
    Engine engine;
    auto bounce = [&](int feed)
    {
        File file = s.folder.getChildFile("Stems/" + String(feed) + ".wav");
        auto e = engine.exportAudio(s, file, feed, false, feed >= 0);
        verify(e.isEmpty(), e);
        WavAudioFormat format;
        std::unique_ptr<AudioFormatReader> r(format.createReaderFor(file.createInputStream().release(), true));
        verify(r && r->usesFloatingPointData && r->lengthInSamples == 4200, "Wrong ranged feed/tail span");
        Audio a(2, (int)r->lengthInSamples);
        r->read(&a, 0, a.getNumSamples(), 0, true, true);
        return a;
    };
    auto full = bounce(-1), a = bounce(0), b = bounce(5);
    for (int c = 0; c < 2; ++c)
        a.addFrom(c, 0, b, c, 0, a.getNumSamples());
    verify(error(full, a) < .000003f, "Encoded range+tail feeds do not null against unprocessed mix");
    s.master = .12f;
    s.masterPostFx = {device("limiter", {{"ceiling", -15.f}})};
    auto independent = bounce(0);
    auto second = bounce(5);
    for (int c = 0; c < 2; ++c)
        independent.addFrom(c, 0, second, c, 0, independent.getNumSamples());
    verify(error(full, independent) < .000003f, "Master gain or master inserts leaked into feeds");
    verify(engine.exportAudio(s, s.folder.getChildFile("Stems/Invalid.wav"), 1, false, true).isNotEmpty() &&
               !s.folder.getChildFile("Stems/Invalid.wav").exists(),
           "Member accepted as an additive top-level feed");
}
void simultaneousTaps(Session s)
{
    s.tracks[3].postFx = {device("limiter", {{"ceiling", -12.f}, {"drive", 5.f}})};
    s.tracks[2].solo = true; // Only the parent feed is audible. The separate Parallel return must report silence.
    s.master = .05f;
    s.masterPostFx = {device("limiter")};
    AudioFormatManager formats;
    formats.registerBasicFormats();
    AudioPluginFormatManager plugins;
    KnownPluginList known;
    constexpr int n = 113;
    RenderGraph graph(s, formats, plugins, known, rate, n, true, -1, true);
    verify(graph.errors.isEmpty(), graph.errors);
    Audio reference(2, n), sum(2, n);
    int calls = 0;
    std::vector<bool> seen(s.tracks.size());
    graph.setMasterFeedSink(
        [&](int channel, const Audio &block, bool audible)
        {
            verify(channel == 0 || channel == 5, "Non-master feed reached the one-pass sink");
            verify(!seen[(size_t)channel], "Duplicate channel in one-pass block");
            seen[(size_t)channel] = true;
            ++calls;
            verify(audible == (channel == 0), "Muted/solo channel reported as an audible feed");
            if (audible)
                for (int c = 0; c < 2; ++c)
                    sum.addFrom(c, 0, block, c, 0, n);
        });
    for (int block = 0; block < 24; ++block)
    {
        sum.clear();
        calls = 0;
        std::fill(seen.begin(), seen.end(), false);
        graph.render(reference, block * n, n, true, nullptr, block == 0);
        verify(calls == 2 && error(sum, reference) < .0000001f,
               "Raw simultaneous tap did not reconstruct the pre-master buffer");
    }
}
void routingAndRecall(Session s)
{
    std::vector<int> order;
    verify(channelRenderOrder(s, order).wasOk(), "Correct group graph rejected");
    const auto group = s.tracks[3].id, parent = s.tracks[0].id, wet = s.tracks[2].id, parallel = s.tracks[5].id,
               a = s.tracks[1].id;
    verify(canRouteOutputTo(s, a, {}) && canRouteOutputTo(s, a, parent) && !canRouteOutputTo(s, a, wet),
           "Wrong primary destination types");
    verify(!canRouteOutputTo(s, parent, group) && !canRouteOutputTo(s, group, group), "Group feedback accepted");
    verify(!canRouteOutputTo(s, parallel, group) && !canSendTo(s, parent, wet),
           "Mixed send/output feedback accepted");
    verify(!canSidechainFrom(s, 1, parent) && !canSidechainFrom(s, 3, parallel),
           "Summing-bus sidechain feedback accepted");
    auto bad = s;
    bad.tracks[0].outputId = "missing-group";
    verify(channelRenderOrder(bad, order).failed() && saveSession(bad).failed(),
           "Missing primary destination accepted");
    bad = s;
    bad.tracks[0].outputId = group;
    verify(channelRenderOrder(bad, order).failed(), "Cyclic loaded hierarchy accepted");
    verify(saveSession(s).wasOk(), "Could not save group hierarchy");
    Session restored;
    verify(loadSession(sessionFile(s), restored).wasOk(), "Could not reopen group hierarchy");
    verify(restored.tracks[1].outputId == group && restored.tracks[2].outputId == parent &&
               restored.tracks[3].type == "group" && restored.tracks[3].outputId == parent,
           "Stable group IDs did not persist");
    std::rotate(restored.tracks.begin(), restored.tracks.begin() + 2, restored.tracks.end());
    verify(error(render(restored), render(s)) < .000002f, "Reordering tracks changed primary routing");
    disconnectSidechains(s, group);
    s.tracks.erase(s.tracks.begin() + 3);
    verify(s.tracks[1].outputId == parent && s.tracks[3].outputId == parent,
           "Deleting nested group lost the parent destination");
    disconnectSidechains(s, parent);
    s.tracks.erase(s.tracks.begin());
    verify(std::all_of(s.tracks.begin(), s.tracks.end(), [](const auto &t) { return t.outputId.isEmpty(); }),
           "Deleting top-level group left an orphan primary destination");
    auto legacy = s.folder.getChildFile("Pre-groups.undercut");
    verify(
        legacy.replaceWithText(
            R"({"format":"Undercut Session","version":5,"tracks":[{"name":"Bass","type":"audio","id":"channel-one"}]})"),
        "Legacy fixture write failed");
    verify(loadSession(legacy, restored).wasOk() && restored.tracks[0].outputId.isEmpty() &&
               masterFeedTracks(restored) == std::vector<int>{0},
           "Prior channels did not default to Master");
}
} // namespace
void checkBuses()
{
    Temp folder;
    auto s = fixture(folder.root);
    laws(s);
    reconstruction(s);
    simultaneousTaps(s);
    routingAndRecall(s);
}
} // namespace studio
