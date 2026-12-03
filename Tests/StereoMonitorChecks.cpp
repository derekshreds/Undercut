#include "../Source/Engine/Engine.h"
#include "../Source/Engine/Render.h"
#include "../Source/Engine/ReferenceAudition.h"
#include "../Source/UI/ReferenceWindow.h"
#include "MonitorBandChecks.h"
#include <cmath>
#include <cstring>
#include <filesystem>
#include <iostream>
#include <stdexcept>

namespace studio
{
void withGeneratedAudioOutput(Engine&,
                              const std::function<void(const std::function<juce::AudioBuffer<float>()>&)>&);
namespace
{
using namespace juce;
constexpr float dimGain = .12589254117941673f;
void require(bool value, const String& why)
{
    if (!value)
        throw std::runtime_error(("Control room: " + why).toStdString());
}
void closeTo(float actual, float expected, const String& label, float tolerance = .000002f)
{
    require(std::abs(actual - expected) < tolerance,
            label + " expected " + String(expected, 7) + " measured " + String(actual, 7));
}
void ok(const String& issue) { require(issue.isEmpty(), issue); }
void ok(Result result) { require(result.wasOk(), result.getErrorMessage()); }

void matrixAndEnergy()
{
    StereoMonitor monitor;
    require(monitor.mode() == MonitorMode::stereo && !monitor.isDim() && !monitor.field().valid,
            "new engine defaults");
    constexpr std::array<MonitorMode, 6> modes{MonitorMode::stereo, MonitorMode::mono,  MonitorMode::side,
                                               MonitorMode::left,   MonitorMode::right, MonitorMode::swap};
    constexpr std::array<std::array<float, 2>, 6> output{
        {{.75f, -.25f}, {.25f, .25f}, {.5f, -.5f}, {.75f, .75f}, {-.25f, -.25f}, {-.25f, .75f}}};
    for (size_t m = 0; m < modes.size(); ++m)
        for (bool dim : {false, true})
            for (bool mono : {false, true})
            {
                monitor.setMode(modes[m]);
                monitor.setDim(dim);
                monitor.prepare(48000, mono);
                float left = .75f, right = -.25f;
                monitor.process(&left, &right, 1, mono);
                const float level = dim ? dimGain : 1.f;
                closeTo(left, level * output[m][0], "speaker L");
                closeTo(right, level * (mono && modes[m] == MonitorMode::side ? .5f : output[m][1]),
                        "speaker R");
            }
    float l[5] = {-0.f, 1e-16f, .13f, -.75f, .999f}, r[5] = {.2f, -0.f, -1e-16f, 1.3f, .16f}, originalL[5],
          originalR[5];
    std::memcpy(originalL, l, sizeof(l));
    std::memcpy(originalR, r, sizeof(r));
    monitor.setMode(MonitorMode::stereo);
    monitor.setDim(false);
    monitor.prepare(48000);
    monitor.process(l, r, 5);
    require(!std::memcmp(l, originalL, sizeof(l)) && !std::memcmp(r, originalR, sizeof(r)),
            "default stereo bit transparency");

    // Check interruption of a transition and invariance to host block boundaries.
    auto render = [](int block)
    {
        StereoMonitor test;
        test.prepare(48000);
        AudioBuffer<float> b(2, 1800);
        for (int i = 0; i < 1800; ++i)
        {
            b.setSample(0, i, .72f);
            b.setSample(1, i, -.33f);
        }
        for (int at = 0; at < 1800;)
        {
            if (at == 111)
                test.setMode(MonitorMode::swap);
            if (at == 273)
                test.setDim(true);
            if (at == 819)
                test.setMode(MonitorMode::left);
            int next = 1800;
            for (int boundary : {111, 273, 819})
                if (boundary > at)
                {
                    next = boundary;
                    break;
                }
            int n = std::min(block, next - at);
            test.process(b.getWritePointer(0, at), b.getWritePointer(1, at), n);
            at += n;
        }
        return b;
    };
    auto a = render(1), b = render(127);
    for (int c = 0; c < 2; ++c)
        for (int i = 1; i < a.getNumSamples(); ++i)
        {
            require(a.getSample(c, i) == b.getSample(c, i), "transition block independence");
            require(std::abs(a.getSample(c, i) - a.getSample(c, i - 1)) < .0023f, "10 ms slew bound");
        }
    closeTo(a.getSample(0, 1799), .72f * dimGain, "interrupted ramp settles");

    const auto field = [&](int pattern)
    {
        monitor.setMode(MonitorMode::mono);
        monitor.setDim(true);
        monitor.prepare(48000);
        std::array<float, 257> left{}, right{};
        for (int at = 0; at < 12000;)
        {
            const int n = std::min(257, 12000 - at);
            for (int i = 0; i < n; ++i)
            {
                left[i] = ((at + i) % 2) ? .25f : -.25f;
                right[i] = pattern == 0   ? left[i]
                           : pattern == 1 ? -left[i]
                           : pattern == 2 ? 0.f
                                          : ((at + i) % 4 < 2 ? .25f : -.25f);
            }
            monitor.process(left.data(), right.data(), n);
            at += n;
        }
        return monitor.field();
    };
    auto same = field(0), opposite = field(1), single = field(2), independent = field(3);
    require(same.valid && same.correlationValid, "valid field indication");
    closeTo(same.correlation, 1, "mono correlation");
    closeTo(same.sideFraction, 0, "mono side share");
    closeTo(same.leftDb, -12.04120f, "channel RMS", .001f);
    closeTo(same.midDb, same.leftDb, "mid RMS");
    closeTo(opposite.correlation, -1, "inverse correlation");
    closeTo(opposite.sideFraction, 1, "inverse side share");
    closeTo(opposite.midDb, -120, "canceled mid RMS");
    closeTo(opposite.sideDb, same.leftDb, "difference RMS");
    require(single.valid && !single.correlationValid, "one silent channel has indeterminate correlation");
    closeTo(single.sideFraction, .5f, "one-channel side share");
    closeTo(independent.correlation, 0, "orthogonal channels");
    closeTo(independent.sideFraction, .5f, "orthogonal side share");
    for (int q = 0; q < 20; ++q)
    {
        std::array<float, 960> x{}, y{};
        monitor.process(x.data(), y.data(), 960);
    }
    require(!monitor.field().valid && !monitor.field().correlationValid, "silence clears finite window");
}

struct TestFolder
{
    File root = File(String::fromUTF8(std::filesystem::temp_directory_path().u8string().c_str()))
                    .getChildFile("Undercut-monitor-" + Uuid().toString());
    TestFolder() { ok(createLayout(root)); }
    ~TestFolder() { root.deleteRecursively(); }
};
struct Audition final : AudioIODeviceCallback
{
    float left = .12f, right = .32f;
    int started = 0, stopped = 0, frames = 0;
    void audioDeviceAboutToStart(AudioIODevice*) override { ++started; }
    void audioDeviceStopped() override { ++stopped; }
    void audioDeviceIOCallbackWithContext(const float* const*, int, float* const* out, int channels, int n,
                                          const AudioIODeviceCallbackContext&) override
    {
        if (channels != 2)
            return;
        std::fill_n(out[0], n, left);
        std::fill_n(out[1], n, right);
        frames += n;
    }
};
AudioBuffer<float> read(const File& path)
{
    AudioFormatManager fm;
    fm.registerBasicFormats();
    std::unique_ptr<AudioFormatReader> r(fm.createReaderFor(path));
    require(r && r->lengthInSamples < 500000, "read generated stereo file");
    AudioBuffer<float> out(2, int(r->lengthInSamples));
    require(r->read(&out, 0, out.getNumSamples(), 0, true, true), "decode file");
    return out;
}
void deviceAndPrints()
{
    TestFolder folder;
    Session s;
    s.folder = folder.root;
    s.name = "Monitor test";
    s.renderBits = 32;
    s.renderRate = 48000;
    s.bpm = 120;
    s.bars = 1;
    s.master = 1;
    s.songEnd = 2;
    s.loopStart = .29;
    s.loopEnd = 1.37;
    auto t = makeTrack("audio", "Unbalanced stereo", 0);
    t.gain = 1;
    Clip c;
    c.name = t.name;
    c.file = "Sources/Audio/monitor-fixture.wav";
    c.length = 2.;
    auto writer = openWav(folder.root.getChildFile(c.file), 48000, 2, 32);
    AudioBuffer<float> source(2, 48000);
    std::fill_n(source.getWritePointer(0), 48000, .4f);
    std::fill_n(source.getWritePointer(1), 48000, -.2f);
    require(writer && writer->writeFromAudioSampleBuffer(source, 0, 48000), "generate fixture");
    writer.reset();
    t.clips = {c};
    s.tracks = {t};
    Engine engine;
    ok(engine.setSession(s));
    withGeneratedAudioOutput(
        engine,
        [&](const auto& pull)
        {
            auto setup = engine.devices().getAudioDeviceSetup();
            setup.inputDeviceName = setup.outputDeviceName;
            setup.useDefaultInputChannels = false;
            setup.inputChannels.setRange(0, 2, true);
            ok(engine.devices().setAudioDeviceSetup(setup, true));
            Audition preview;
            struct Detach
            {
                Engine& engine;
                Audition& preview;
                ~Detach() { engine.removeMonitorSource(&preview); }
            } detach{engine, preview};
            engine.addMonitorSource(&preview);
            engine.addMonitorSource(&preview);
            require(preview.started == 1, "single prepare on registration");
            const auto capture = folder.root.getChildFile("Sources/Audio/raw-input.wav");
            engine.setMonitorMode(MonitorMode::side);
            engine.setMonitorDim(true);
            engine.setMonitorBand(MonitorBand::bassBody);
            ok(engine.beginRecording(capture));
            for (int i = 0; i < 4; ++i)
                pull();
            const auto recorded = engine.finishAudioCapture();
            require(recorded.frames == 1024, "raw take length");
            engine.stop();
            auto input = read(capture);
            require(input.getNumSamples() == 1024, "raw file extent");
            for (int ch = 0; ch < 2; ++ch)
                for (int i = 0; i < 1024; ++i)
                {
                    const float expected = float((i * (ch ? 11 : 7) + 34) % 493 - 246) / 512.f;
                    closeTo(input.getSample(ch, i), expected, "raw input isolation", 2.e-7f);
                }

            // A stopped session can still audition an external track through the same matrix.
            engine.setMonitorBand(MonitorBand::full);
            for (int i = 0; i < 6; ++i) pull();
            auto audition = pull();
            closeTo(audition.getSample(0, 170), -.1f * dimGain, "stopped audition L");
            closeTo(audition.getSample(1, 170), .1f * dimGain, "stopped audition R");
            engine.setMonitorBand(MonitorBand::sub);
            for (int i = 0; i < 20; ++i) pull();
            require(pull().getMagnitude(0, 256) < .0002f && engine.monitorField().valid,
                    "The shared listening band did not filter the hardware without changing its program meter");
            engine.setMonitorBand(MonitorBand::full);
            engine.setMonitorMode(MonitorMode::swap);
            engine.setMonitorDim(false);
            engine.seek(.5);
            engine.play();
            for (int i = 0; i < 6; ++i)
                pull();
            auto combined = pull();
            closeTo(combined.getSample(0, 123), .12f, "combined post-matrix L");
            closeTo(combined.getSample(1, 123), .52f, "combined post-matrix R");
            engine.removeMonitorSource(&preview);
            int seen = preview.frames;
            auto only = pull();
            require(preview.frames == seen && preview.stopped >= 1, "unregistered source must cease");
            closeTo(only.getSample(0, 75), -.2f, "source removed");
            engine.stop();
            engine.setMonitorMode(MonitorMode::side);
            engine.setMonitorDim(true);
            for (int i = 0; i < 4; ++i)
                pull();
            engine.seek(0);
            engine.setMetronome(false);
            engine.play();
            auto off = pull();
            engine.stop();
            engine.seek(0);
            engine.setMetronome(true);
            engine.play();
            auto on = pull();
            engine.stop();
            // The centred click cancels in side-only monitoring.
            for (int i = 0; i < on.getNumSamples(); ++i)
                for (int ch = 0; ch < 2; ++ch)
                    closeTo(off.getSample(ch, i), on.getSample(ch, i), "click passes through monitor");
            const auto field = engine.monitorField();
            require(field.valid, "live field published");
            engine.setMonitorMode(MonitorMode::stereo);
            engine.setMonitorDim(false);
            for (int i = 0; i < 3; ++i)
                pull();
            engine.seek(0);
            engine.play();
            auto click = pull();
            engine.stop();
            float difference = 0;
            for (int i = 0; i < click.getNumSamples(); ++i)
                difference = std::max(difference, std::abs(click.getSample(0, i) - .4f));
            require(difference > .05f, "audible positive-control metronome click");
            engine.setMonitorMode(MonitorMode::side);
            engine.setMonitorDim(true);
            engine.setMonitorBand(MonitorBand::smallSpeaker);
        });

    // Encoded file checks use the same Engine that still has Side and Dim selected.
    auto mix = folder.root.getChildFile("Mixdowns/mix.wav"), stem = folder.root.getChildFile("Stems/stem.wav");
    auto loop = folder.root.getChildFile("Mixdowns/loop.wav");
    ok(engine.exportAudio(s, mix));
    ok(engine.exportAudio(s, stem, 0));
    ok(engine.exportAudio(s, loop, -1, true));
    TrackFreeze freeze;
    ok(engine.freezeTrack(s, t.id, 0, 48000, 0, freeze));
    for (const auto& file : {mix, stem, loop, folder.root.getChildFile(freeze.mainFile)})
    {
        auto data = read(file);
        require(data.getNumSamples() > 24000, "usable encoded output");
        closeTo(data.getSample(0, 1500), .4f, "encoded program L", 1.e-7f);
        closeTo(data.getSample(1, 1500), -.2f, "encoded program R", 1.e-7f);
    }
    ok(engine.setSession(s, true));
    require(engine.monitorMode() == MonitorMode::side && engine.monitorDim() && engine.monitorBand() == MonitorBand::smallSpeaker,
            "monitor persists through project edit");
    auto peer = engine.makeOfflinePeer();
    require(peer->monitorMode() == MonitorMode::stereo && !peer->monitorDim() && peer->monitorBand() == MonitorBand::full,
            "independent engine defaults");
}
void referencePath()
{
    TestFolder folder;
    auto a = folder.root.getChildFile("a.wav"), b = folder.root.getChildFile("b.wav");
    AudioBuffer<float> data(2, 48000);
    for (int i = 0; i < 48000; ++i)
    {
        data.setSample(0, i, float(.27 * std::sin(juce::MathConstants<double>::twoPi * 311. * i / 48000)));
        data.setSample(1, i, float(.11 * std::cos(juce::MathConstants<double>::twoPi * 997. * i / 48000)));
    }
    for (auto& file : {a, b})
    {
        auto w = openWav(file, 48000, 2, 32);
        require(w && w->writeFromAudioSampleBuffer(data, 0, 48000), "reference fixture");
        data.applyGain(.5f);
    }
    reference::Pair pair;
    ok(reference::analyse(a, b, pair));
    String issue;
    auto oracle = reference::Player::open(pair, 48000, {0, 1, 0, false}, 0, -12, issue);
    require(bool(oracle), issue);
    auto player = reference::Player::open(pair, 48000, {0, 1, 0, false}, 0, -12, issue);
    require(bool(player), issue);
    const auto deadline = Time::getMillisecondCounterHiRes() + 5000.;
    while (!(player->buffered() && oracle->buffered()) && Time::getMillisecondCounterHiRes() < deadline)
        Thread::sleep(1);
    require(player->buffered() && oracle->buffered(), "real A/B reader prebuffer");
    struct Deck : AudioIODeviceCallback
    {
        reference::Player& player;
        explicit Deck(reference::Player& p) : player(p) {}
        void audioDeviceAboutToStart(AudioIODevice*) override {}
        void audioDeviceStopped() override {}
        void audioDeviceIOCallbackWithContext(const float* const*, int, float* const* out, int channels,
                                              int count, const AudioIODeviceCallbackContext&) override
        {
            player.render(out[0], channels > 1 ? out[1] : nullptr, count);
        }
    } deck(*player);
    Engine speakers;
    speakers.setMonitorMode(MonitorMode::swap);
    speakers.setMonitorDim(true);
    {
        ReferenceWindow window(speakers);
        window.setContentComponentSize(650, 395);
        auto& panel = *window.getContentComponent();
        Button* speaker = nullptr;
        for (auto* child : panel.getChildren())
            if (child->getTitle() == "Reference playback speaker mode")
                speaker = dynamic_cast<Button*>(child);
        require(speaker && speaker->getButtonText() == String::fromUTF8("Swap L/R · Dim") &&
                    panel.getComponentAt(speaker->getBounds().getCentre()) == speaker,
                "reference speaker mode did not reflect the shared output at compact size");
        speakers.setMonitorMode(MonitorMode::mono);
        const auto until = Time::getMillisecondCounterHiRes() + 500.;
        while (!speaker->getButtonText().startsWith("Mono") && Time::getMillisecondCounterHiRes() < until)
        {
            Thread::sleep(5);
            Timer::callPendingTimersSynchronously();
        }
        require(speaker->getButtonText().startsWith("Mono"), "reference speaker mode did not follow Control Room");
        speakers.setMonitorBand(MonitorBand::bassBody);
        Timer::callPendingTimersSynchronously();
        const auto bandLabelDeadline = Time::getMillisecondCounterHiRes() + 500.;
        while (!speaker->getButtonText().contains("Bass body") &&
               Time::getMillisecondCounterHiRes() < bandLabelDeadline)
        {
            Thread::sleep(5);
            Timer::callPendingTimersSynchronously();
        }
        require(speaker->getButtonText().contains("Bass body") && speaker->getButtonText().startsWith("Mono"),
                "The shared band did not appear alongside the Reference speaker selection");
        speakers.setMonitorBand(MonitorBand::full);
    }
    speakers.setMonitorMode(MonitorMode::swap);
    withGeneratedAudioOutput(
        speakers,
        [&](const auto& pull)
        {
            attachMonitorSource(speakers.devices(), &deck);
            struct Detach
            {
                Engine& engine;
                Deck& deck;
                ~Detach() { detachMonitorSource(engine.devices(), &deck); }
            } detach{speakers, deck};
            AudioBuffer<float> straight(2, 256);
            float peak = 0;
            for (int block = 0; block < 8; ++block)
            {
                if (block == 3)
                {
                    player->select(1);
                    oracle->select(1);
                }
                auto monitored = pull();
                oracle->render(straight.getWritePointer(0), straight.getWritePointer(1), 256);
                for (int i = 0; i < 256; ++i)
                {
                    closeTo(monitored.getSample(0, i), dimGain * straight.getSample(1, i), "real reference L");
                    closeTo(monitored.getSample(1, i), dimGain * straight.getSample(0, i), "real reference R");
                }
                peak = std::max(peak, monitored.getMagnitude(0, 256));
            }
            require(peak > .001f && speakers.monitorField().valid, "reference without a loaded timeline");
            speakers.setMonitorBand(MonitorBand::sub);
            for (int block = 0; block < 22; ++block) pull();
            auto filtered = pull();
            require(filtered.getMagnitude(0, 256) < peak * .15f && filtered.getMagnitude(0, 256) > .0000001f &&
                    speakers.monitorField().valid, "Reference audio did not use the same hardware listening band");
            closeTo(speakers.maximumMasterTruePeak(), 0, "reference bypasses program measurement");
        });
}

} // namespace
void checkStereoMonitor()
{
    testing::checkMonitorBandFilters();
    matrixAndEnergy();
    deviceAndPrints();
    referencePath();
}
} // namespace studio
