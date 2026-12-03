#include "../Source/Engine/Render.h"
#include "../Source/Model/Conductor.h"
#include "../Source/Model/Comp.h"
#include "../Source/Model/CycleRecording.h"
#include "../Source/Model/MidiExpression.h"
#include "../Source/Model/AutomationCurve.h"
#include "../Source/Model/StemBatch.h"
#include <climits>
#include <filesystem>
#include <stdexcept>

namespace studio
{
using namespace juce;
void withGeneratedAudioOutput(Engine &,
                              const std::function<void(const std::function<AudioBuffer<float>()> &)> &);
namespace
{
using Frame = std::int64_t;
constexpr double rate = 48000.;
void require(bool ok, const String &what)
{
    if (!ok)
        throw std::runtime_error(("Conductor audio: " + what).toStdString());
}
void ok(const String &error)
{
    require(error.isEmpty(), error);
}
void ok(Result result)
{
    require(result.wasOk(), result.getErrorMessage());
}
double ramp(double q, double bpm, double slope)
{
    return 60. / slope * std::log1p(q * slope / bpm);
}
double seconds(double q)
{
    if (q < 2.5)
        return ramp(q, 120, 36);
    double s = ramp(2.5, 120, 36);
    if (q < 4)
        return s + (q - 2.5) * 60. / 210;
    s += 1.5 * 60. / 210;
    if (q < 6)
        return s + (q - 4) * 60. / 90;
    s += 2 * 60. / 90;
    if (q < 8)
        return s + ramp(q - 6, 90, 30);
    return s + ramp(2, 90, 30) + (q - 8) * 60. / 150;
}
double score(double time)
{
    if (time < seconds(2.5))
        return 120. / 36 * std::expm1(time * 36. / 60);
    if (time < seconds(4))
        return 2.5 + (time - seconds(2.5)) * 210. / 60;
    if (time < seconds(6))
        return 4 + (time - seconds(4)) * 90. / 60;
    if (time < seconds(8))
        return 6 + 90. / 30 * std::expm1((time - seconds(6)) * 30. / 60);
    return 8 + (time - seconds(8)) * 150. / 60;
}
Frame frame(double q, double hz = rate)
{
    return std::llround(seconds(q) * hz);
}
Session session(const File &path)
{
    Session s;
    s.folder = path;
    s.bars = 3;
    s.bpm = 120;
    s.initialNumerator = 5;
    s.initialDenominator = 8;
    s.tempos = {{0, 120, true}, {2.5, 210, false}, {4, 90, false}, {6, 90, true}, {8, 150, false}};
    s.meters = {{1, 7, 8}, {2, 3, 4}};
    s.renderBits = 32;
    s.master = 1;
    s.loopStart = 1.75;
    s.loopEnd = 6.125;
    return s;
}
float signal(int ch, int i)
{
    return (ch == 0 ? .1875f : .125f) + (i % (ch == 0 ? 47 : 37)) / 1024.f;
}
void media(const File &f)
{
    AudioBuffer<float> a(2, (int)rate * 5);
    for (int ch = 0; ch < 2; ++ch)
        for (int i = 0; i < a.getNumSamples(); ++i)
            a.setSample(ch, i, signal(ch, i));
    auto writer = openWav(f, rate, 2, 24);
    require(writer && writer->writeFromAudioSampleBuffer(a, 0, a.getNumSamples()), "Cannot create index WAV");
}
AudioBuffer<float> bounced(Engine &e, const Session &s, int track, bool loop, const String &name)
{
    auto f = s.folder.getChildFile("Mixdowns").getChildFile(name + ".wav");
    ok(e.exportAudio(s, f, track, loop));
    WavAudioFormat wav;
    std::unique_ptr<AudioFormatReader> r(wav.createReaderFor(f.createInputStream().release(), true));
    require(r && r->lengthInSamples < INT_MAX, "Could not read bounce");
    AudioBuffer<float> out(2, (int)r->lengthInSamples);
    require(r->read(&out, 0, out.getNumSamples(), 0, true, true), "Short bounce read");
    return out;
}
void rawAudio(const File &folder)
{
    auto s = session(folder);
    auto t = makeTrack("audio", "Index-calibrated audio", 0);
    t.gain = 1;
    Clip c;
    c.file = "Sources/Audio/Index.wav";
    c.beat = .375;
    c.length = 8.;
    c.offset = 23 / rate;
    t.clips = {c};
    s.tracks = {t};
    Engine e;
    const auto full = bounced(e, s, -1, false, "Mapped song");
    require(full.getNumSamples() == frame(9), "Song duration ignored bar-level meter changes");
    const auto begin = frame(c.beat), end = frame(c.beat + c.length);
    for (int ch = 0; ch < 2; ++ch)
        for (int i = 0; i < full.getNumSamples(); ++i)
        {
            const float want = i >= begin && i < end ? signal(ch, i - (int)begin + 23) : 0.f;
            require(full.getSample(ch, i) == want, "A source clip changed speed, onset, offset or endpoint");
        }
    const auto crop = bounced(e, s, 0, true, "Mapped stem");
    require(crop.getNumSamples() == frame(s.loopEnd) - frame(s.loopStart), "Mapped section stem duration");
    for (int ch = 0; ch < 2; ++ch)
        for (int i = 0; i < crop.getNumSamples(); ++i)
            require(crop.getSample(ch, i) == full.getSample(ch, i + (int)frame(s.loopStart)),
                    "Section stem did not null against the song");
    StemBatch batch;
    ok(batch.begin(s, folder.getChildFile("Stems/Conductor feeds"), true, true));
    ok(e.exportMasterFeeds(s, batch, true));
    for (const auto file : {batch.wav(0), batch.reference()})
    {
        WavAudioFormat wav;
        std::unique_ptr<AudioFormatReader> reader(
            wav.createReaderFor(file.createInputStream().release(), true));
        require(reader && reader->lengthInSamples == crop.getNumSamples(),
                "Master-feed set did not share the section clock");
        AudioBuffer<float> feed(2, crop.getNumSamples());
        require(reader->read(&feed, 0, feed.getNumSamples(), 0, true, true),
                "Cannot read mapped simultaneous feed");
        for (int ch = 0; ch < 2; ++ch)
            for (int i = 0; i < feed.getNumSamples(); ++i)
                require(feed.getSample(ch, i) == crop.getSample(ch, i),
                        "Feed or premaster reference changed section alignment");
    }
    ok(batch.publish());
    const std::vector<Point> curve{
        {0, .25f, Interpolation::bezier, 0, 1}, {4, 1.f, Interpolation::hold}, {6, .42f}, {8, .85f}};
    s.tracks[0].automation = curve;
    auto fader = bounced(e, s, 0, false, "Fader");
    auto ret = makeTrack("return", "Aux", 1);
    ret.gain = 1;
    s.tracks[0].automation.clear();
    s.tracks[0].gain = 0;
    s.tracks[0].sends = {{ret.id, 0.f, true, true, curve}};
    s.tracks.push_back(ret);
    auto send = bounced(e, s, 1, false, "Send");
    for (int i = (int)begin; i < end; ++i)
    {
        const double q = score(i / rate);
        const float gain = i < frame(4)   ? float(.25 + .75 * std::pow(q / 4., 2) * (3. - 2. * q / 4.))
                           : i < frame(6) ? 1.f
                           : i < frame(8) ? float(.42 + .43 * (q - 6) / 2.)
                                          : .85f;
        for (int ch = 0; ch < 2; ++ch)
        {
            const double want = full.getSample(ch, i) * gain;
            require(std::abs(fader.getSample(ch, i) - want) < 3.e-6 &&
                        std::abs(send.getSample(ch, i) - want) < 3.e-6,
                    "Fader/send interpolation diverged from its score-space curve");
        }
    }
    s.renderRate = 96000;
    auto high = bounced(e, s, 1, true, "96k section");
    require(high.getNumSamples() == frame(s.loopEnd, 96000) - frame(s.loopStart, 96000),
            "96 kHz section mapped using the wrong clock");
}
void compWindow(const File &folder)
{
    auto s = session(folder);
    ConductorMap map(s);
    auto t = makeTrack("audio", "Comp", 0);
    t.gain = 1;
    Clip c;
    c.file = "Sources/Audio/Index.wav";
    c.name = "Original";
    c.beat = .375;
    c.length = 8;
    c.offset = 11 / rate;
    c.crossfadeMs = 0;
    String take;
    ok(comp::addTake(c, "Later source", c.file, 0, 503 / rate, 4., map, &take));
    ok(comp::selectRange(c, take, 2.125, 5.625, map));
    const auto visible = comp::visibleRanges(c, map);
    require(visible.size() == 3 && std::abs(visible[1].startBeat - 2.125) < 1.e-10 &&
                std::abs(visible[1].endBeat - 5.625) < 1.e-10,
            "Comp lanes do not convert accurately between score beats and source seconds");
    t.clips = {c};
    s.tracks = {t};
    Engine e;
    const auto output = bounced(e, s, -1, false, "Mapped comp");
    const int begin = (int)frame(c.beat), first = (int)frame(2.5), end = (int)frame(6.);
    for (int i = begin; i < frame(c.beat + c.length); ++i)
        for (int channel = 0; channel < 2; ++channel)
            require(output.getSample(channel, i) ==
                        signal(channel, (i - begin) + (i >= first && i < end ? 503 : 11)),
                    "Mapped comp selection switched at the wrong source sample");
}
void hotRegions(const File &folder)
{
    auto s = session(folder);
    auto t = makeTrack("audio", "Wall lock", 0);
    t.gain = 1;
    t.inserts = {{"eq"}};
    Clip c;
    c.file = "Sources/Audio/Index.wav";
    c.beat = .375;
    c.length = 6.875;
    c.timeLocked = true;
    String alt;
    const ConductorMap old(s);
    ok(comp::addTake(c, "Offset", c.file, 0, 787 / rate, 4, old, &alt));
    c.crossfadeMs = 0;
    t.clips = {c};
    s.tracks = {t};
    AudioFormatManager audio;
    audio.registerBasicFormats();
    AudioPluginFormatManager plugins;
    KnownPluginList known;
    RenderGraph g(s, audio, plugins, known, rate, 139, false);
    auto *device = g.processor(0, 0);
    auto changed = s;
    changed.bpm = 200;
    changed.tempos.clear();
    reprojectTimeLockedClips(changed, old);
    auto &n = changed.tracks[0].clips[0];
    n.offset = 15. / rate;
    ok(comp::selectRange(n, alt, 1, 2.5, ConductorMap(changed)));
    const auto commit = g.prepareConductor(changed, rate, 139);
    require(bool(commit), "Hot conductor plan unavailable");
    commit(0,false);
    require(g.processor(0, 0) == device, "Hot clock change recreated the existing effect");
    RenderGraph rebuilt(changed, audio, plugins, known, rate, 139, false);
    for (Frame first = 0; first < frame(7.25) + 128; first += 139)
    {
        AudioBuffer<float> hot(2, 139), fresh(2, 139);
        g.render(hot, first, 139, true);
        rebuilt.render(fresh, first, 139, true);
        for (int ch = 0; ch < 2; ++ch)
            for (int i = 0; i < 139; ++i)
                require(hot.getSample(ch, i) == fresh.getSample(ch, i),
                        "Hot clock commit lost a reprojected region, offset or comp slice");
    }
}
void automatedDevice(Engine &e, const File &folder, const String &id)
{
    auto s = session(folder);
    auto t = makeTrack("audio", "Compensated EQ", 0);
    t.gain = 1;
    Clip c;
    c.file = "Sources/Audio/Index.wav";
    c.beat = 0;
    c.length = 9;
    t.clips = {c};
    t.inserts = {{"limiter"}};
    t.postFx = {{id}};
    s.tracks = {t};
    ok(e.setSession(s));
    ParameterInfo trim;
    for (const auto &p : e.parameters(0, postSlot(0)))
        if (p.name == "Output")
            trim = p;
    require(trim.index >= 0 && e.processingLatencySamples() > 0,
            "Actual post-fader automation or lookahead unavailable");
    ParameterLane lane;
    lane.parameterName = trim.name;
    lane.parameterId = trim.id;
    lane.parameterIndex = trim.index;
    lane.instanceId = t.postFx[0].instanceId;
    lane.initialValue = .6f;
    lane.points = {{0, .6f, Interpolation::bezier, 0, 1}, {4, .8f, Interpolation::hold}, {6, .25f}, {8, .6f}};
    s.tracks[0].parameterLanes = {lane};
    auto full = bounced(e, s, 0, false, "Mapped EQ full");
    for (int i = 128; i < full.getNumSamples(); i += 32)
    {
        auto q = score(i / rate);
        const float n = i < frame(4)   ? float(.6 + .2 * std::pow(q / 4., 2) * (3. - 2. * q / 4.))
                        : i < frame(6) ? .8f
                        : i < frame(8) ? float(.25 + .35 * (q - 6) / 2.)
                                       : .6f;
        const float gain = Decibels::decibelsToGain(std::round((-18.f + 30.f * n) * 10.f) / 10.f);
        require(std::abs(full.getSample(0, i) - signal(0, i) * gain) < .0015f,
                "Compensated plug-in automation did not follow musical beats at " + String(i));
    }
    auto crop = bounced(e, s, 0, true, "Mapped EQ crop");
    for (int i = 0; i < crop.getNumSamples(); ++i)
        for (int ch = 0; ch < 2; ++ch)
            require(crop.getSample(ch, i) == full.getSample(ch, i + (int)frame(s.loopStart)),
                    "Section render lost plug-in automation or delay history");
}
void scheduler(const File &folder)
{
    auto s = session(folder);
    ConductorMap map(s);
    Clip c;
    c.beat = .25;
    c.length = 7;
    c.notes = {{69, 1., 3., .75f, 9}};
    c.controls = {{MidiControlType::pitchBend, 9, 0, 12987, 2.25}};
    MidiTimeline seq;
    seq.build({c}, &map);
    MidiBuffer buffer;
    seq.render(buffer, frame(1.25) - 91, 128, rate, false);
    String observed;
    for (auto meta : buffer)
        observed += " " + meta.getMessage().getDescription() + "@" + String(meta.samplePosition);
    require(buffer.getNumEvents() == 1 && (*buffer.begin()).samplePosition == 91 &&
                (*buffer.begin()).getMessage().isNoteOn(),
            "Mapped note offset is incorrect, received" + observed + "; mapped beat 1.25 frame=" +
                String(map.beatToFrame(1.25, rate)) + " expected=" + String(frame(1.25)));
    buffer.clear();
    seq.chase(buffer, frame(3.1), rate);
    bool held = false, bend = false;
    for (auto event : buffer)
    {
        held |= event.getMessage().isNoteOn();
        bend |= event.getMessage().isPitchWheel() && event.getMessage().getPitchWheelValue() == 12987;
    }
    require(held && bend, "Seeking into a ramp lost held MIDI state");
    Clip edited = c;
    edited.notes.clear();
    MidiTimeline next;
    next.build({edited}, &map);
    auto reconcile = next.prepareReconciliation(seq, seq);
    buffer.clear();
    reconcile(seq, buffer, frame(3.1), rate);
    require(buffer.getNumEvents() == 1 && (*buffer.begin()).getMessage().isNoteOff(),
            "Hot-edit reconciliation used a constant musical cursor");
}
void device(const File &folder, const String &fx, AudioPluginFormatManager &plugins,
            const KnownPluginList &known)
{
    auto s = session(folder);
    auto t = makeTrack("audio", "Host position", 0);
    t.gain = 1;
    t.inserts = {{fx}};
    s.tracks = {t};
    AudioFormatManager audio;
    audio.registerBasicFormats();
    RenderGraph graph(s, audio, plugins, known, rate, 251, false);
    ok(graph.errors);
    auto *p = graph.processor(0, 0);
    require(p != nullptr, "Processor unavailable");
    auto head = [&](Frame first, int n)
    {
        AudioBuffer<float> sound(2, n);
        graph.render(sound, first, n, true);
        auto pos = p->getPlayHead()->getPosition();
        require(pos.hasValue(), "No plug-in playhead");
        return *pos;
    };
    for (auto boundary : {2.5, 4., 6., 8.})
    {
        auto at = frame(boundary);
        auto pos = head(at - 9, 10);
        const double bpm = boundary == 2.5 ? 210. : boundary == 8 ? 150. : 90.;
        require(pos.getTimeInSamples().orFallback(-1) == at &&
                    std::abs(pos.getPpqPosition().orFallback(-1) - boundary) < .00005 &&
                    std::abs(pos.getBpm().orFallback(-1) - bpm) < .0002,
                "Wrong host boundary " + String(boundary) + " sample " +
                    String(pos.getTimeInSamples().orFallback(-1)) + " expected " + String(at) + " PPQ " +
                    String(pos.getPpqPosition().orFallback(-1), 8) + " BPM " +
                    String(pos.getBpm().orFallback(-1), 8));
        const auto sig = pos.getTimeSignature();
        require(sig && sig->numerator == (boundary < 6 ? 7 : 3) &&
                    sig->denominator == (boundary < 6 ? 8 : 4) &&
                    pos.getPpqPositionOfLastBarStart().orFallback(-1) == (boundary < 6 ? 2.5 : 6.),
                "Plug-in meter/bar origin differs from the score");
    }
    const auto at = frame(1.11);
    auto ramped = head(at, 251);
    auto pos = ramped.getTimeInSamples().orFallback(-1);
    require(pos >= at + 251 - 32 &&
                std::abs(ramped.getBpm().orFallback(-1) - (120 + 36 * score(pos / rate))) < 1.e-7,
            "Ramped plug-in playhead was frozen at the start of a large block");
}
void liveClock(const File &folder)
{
    auto s = session(folder);
    auto keys = makeTrack("midi", "Held keys", 0);
    keys.instrument = "synth";
    keys.armed = true;
    s.tracks = {keys};
    Engine e;
    withGeneratedAudioOutput(
        e,
        [&](const auto &block)
        {
            ok(e.setSession(s));
            e.setMetronome(true);
            e.play();
            const int blocks = (int)((frame(9) + 255) / 256);
            AudioBuffer<float> click(2, blocks * 256);
            for (int i = 0; i < blocks; ++i)
            {
                auto out = block();
                click.copyFrom(0, i * 256, out, 0, 0, 256);
                const auto current = std::min<Frame>((i + 1) * 256, frame(9));
                require(std::abs(e.position() - score(current / rate)) < 1.e-9,
                        "Live transport position drifted under the map");
            }
            const std::vector<double> pulses{0, .5, 1, 1.5, 2, 2.5, 3, 3.5, 4, 4.5, 5, 5.5, 6, 7, 8};
            for (const auto q : pulses)
            {
                const int sample = (int)frame(q);
                const bool accent = q == 0 || q == 2.5 || q == 6;
                const int i = 11;
                const double sec = i / rate;
                const auto want =
                    float((accent ? .23 : .16) * (1 - std::exp(-sec * 2000)) * std::exp(-sec * 170) *
                          std::sin(sec * MathConstants<double>::twoPi * (accent ? 1536. : 960.)));
                require(std::abs(click.getSample(0, sample + i) - want) < 1.e-6,
                        "Metronome pulse or downbeat accent missed its mapped sample");
            }
            require(!e.playing(), "Playback ran beyond the mapped song duration");
            e.setMetronome(false);
            auto edited = s;
            edited.tempos = {{0, 120, true}, {3, 180, false}};
            edited.initialNumerator = 3;
            edited.initialDenominator = 4;
            edited.meters = {{1, 5, 8}};
            auto *prior = e.devices().getCurrentAudioDevice();
            e.seek(2.125);
            double cursor = e.position();
            require(e.setConductor(edited) && e.devices().getCurrentAudioDevice() == prior &&
                        std::abs(e.position() - cursor) < .00005,
                    "Applying a conductor edit lost the existing transport position");
            require(e.setConductor(s), "Could not restore map");
            const auto loopFrame = frame(3.9);
            constexpr int width = 188;
            s.loopEnabled = true;
            s.loopStart = 3.9;
            s.loopEnd = score((loopFrame + width) / rate);
            e.setRanges(s);
            e.seek(0);
            e.play();
            for (int i = 0; i < 3; ++i)
            {
                block();
                require(std::abs(e.position() - score((loopFrame + ((i + 1) * 256) % width) / rate)) < .00005,
                        "Sub-block loop wrapped on a constant-tempo clock");
            }
            e.stop();
            s.loopEnabled = false;
            e.setRanges(s);
            e.seek(2.37);
            ok(e.beginMidiRecording());
            require(!e.setConductor(edited), "A recording clock was replaced in flight");
            e.sendMidiInput(MidiMessage::noteOn(3, 64, (uint8)100));
            block();
            block();
            e.sendMidiInput(MidiMessage::noteOff(3, 64, (uint8)50));
            block();
            auto midi = e.endMidiPerformance();
            const auto start = frame(2.37);
            require(midi.notes.size() == 1 && std::abs(midi.startBeat - score(start / rate)) < 1.e-9 &&
                        std::abs(midi.length - (score((start + 768) / rate) - score(start / rate))) < 1.e-8,
                    "MIDI take length/start ignored the recording tempo map");
            s.loopEnabled = true;
            s.loopStart = 2.4;
            s.loopEnd = score((frame(2.4) + 353) / rate);
            e.setRanges(s);
            e.seek(s.loopStart);
            auto wav = folder.getChildFile("Sources/Recordings/Conductor take.wav");
            ok(e.beginRecording(wav, {true, false, 0}));
            for (int i = 0; i < 4; ++i)
                block();
            const auto take = e.finishAudioCapture();
            require(take.loopIn == frame(2.4) && take.loopOut - take.loopIn == 353 &&
                        take.loopStartBeat == 2.4 && take.frames == 1024,
                    "Cycle recording lost its frame boundaries or musical anchor");
            AudioCapture recalled;
            ok(readCaptureReceipt(wav, recalled));
            require(recalled.loopStartBeat == take.loopStartBeat, "Recovery receipt lost the musical anchor");
            auto dest = session(folder);
            dest.tracks = {makeTrack("audio", "Loop passes", 0)};
            int at = -1;
            ok(placeCycleRecording(dest, 0, wav, recalled, at));
            const auto &clip = dest.tracks[0].clips[(size_t)at];
            require(clip.beat == 2.4 && frame(clip.beat + clip.length) - frame(clip.beat) == 353 &&
                        clip.takes.size() == 3,
                    "Partial or full takes moved off their mapped timestamps");
        });
}
} // namespace
void checkConductorEngine(const File &vstFolder)
{
    const auto folder = File(String::fromUTF8(std::filesystem::temp_directory_path().u8string().c_str()))
                            .getChildFile("Undercut-clock-" + Uuid().toString());
    ScopeGuard cleanup{[&] { folder.deleteRecursively(); }};
    ok(createLayout(folder));
    media(folder.getChildFile("Sources/Audio/Index.wav"));
    rawAudio(folder);
    compWindow(folder);
    hotRegions(folder);
    scheduler(folder);
    liveClock(folder);
    AudioPluginFormatManager plugins;
    addDefaultFormatsToManager(plugins);
    KnownPluginList known;
    Engine scanner;
    device(folder, "eq", plugins, known);
    automatedDevice(scanner, folder, "eq");
    if (vstFolder == File{})
        return;
    String id;
    for (auto d : scanner.scanPlugins(FileSearchPath(vstFolder.getFullPathName()), false))
        if (d.name == "Contour EQ" && File(d.fileOrIdentifier).isAChildOf(vstFolder))
        {
            known.addType(d);
            id = d.createIdentifierString();
            break;
        }
    require(id.isNotEmpty(), "Supply Contour EQ VST3 for the external playhead check");
    device(folder, id, plugins, known);
    automatedDevice(scanner, folder, id);
}
} // namespace studio
