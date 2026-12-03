#include "LanternDemo.h"
#include "ClipGain.h"
#include "Conductor.h"
#include "PublishFile.h"
#include "../Engine/ClipLevels.h"
#include "Builtins.h"
namespace studio
{
namespace
{
using namespace juce;
Result takeRecording(const File &file, const Session &s, const Clip &score, bool room)
{
    constexpr int rate = 48000;
    const ConductorMap clock(s);
    const int frames = roundToInt((clock.beatToSeconds(36) + 1.3) * rate);
    AudioBuffer<float> music(2, frames);
    music.clear();
    for (size_t k = 0; k < score.notes.size(); ++k)
    {
        const auto &note = score.notes[k];
        double beat = score.beat + note.beat;
        if (room && k % 3 != 0)
            beat += .03;
        const int first = roundToInt(clock.beatToSeconds(beat) * rate);
        const int n = std::min(frames - first, roundToInt(rate * (room ? 1.48 : 1.19)));
        if (first < 0 || n <= 0)
            continue;
        const int pitch = note.pitch + (room && k % 8 == 7 ? 7 : 0);
        const double frequency = MidiMessage::getMidiNoteInHertz(pitch);
        double dynamic = 1;
        if (room)
            dynamic = beat < 14 ? .85 : beat < 17 ? .27 : beat < 19.8 ? 1.32 : beat < 22.1 ? .36 : .94;
        for (int i = 0; i < n; ++i)
        {
            const auto sec = double(i) / rate, phase = sec * MathConstants<double>::twoPi * frequency;
            const auto env = (1. - std::exp(-sec / (room ? .019 : .009))) *
                             std::exp(-sec / (room ? .31 : .24)) * std::min(1., double(n - i) / 160.);
            const double tone = .64 * std::sin(phase) + .23 * std::sin(phase * 2.003) * std::exp(-sec / .17) +
                                .13 * std::sin(phase * (room ? 3.006 : 3.977)) * std::exp(-sec / .13);
            const double width =
                (room ? .16 : .075) * std::sin(phase * 1.0024 + .4 * k) * std::exp(-sec / .35);
            const double amp = .58 * note.velocity * env * dynamic;
            music.addSample(0, first + i, float(amp * (tone + width)));
            music.addSample(1, first + i, float(amp * (tone - width)));
        }
    }
    TemporaryFile tmp(file);
    std::unique_ptr<OutputStream> out = tmp.getFile().createOutputStream();
    auto w = WavAudioFormat().createWriterFor(
        out, AudioFormatWriterOptions().withSampleRate(rate).withNumChannels(2).withBitsPerSample(24));
    if (!w || !w->writeFromAudioSampleBuffer(music, 0, frames))
        return Result::fail("Could not write " + file.getFileName());
    w.reset();
    return publishNewFile(tmp.getFile(), file) ? Result::ok()
                                               : Result::fail("Could not publish the original take.");
}
PluginSlot patch(const String &id, const String &program,
                 const std::vector<std::pair<String, float>> &changes = {})
{
    PluginSlot slot;
    slot.identifier = id;
    auto proc = createBuiltin(id);
    if (!proc)
        return slot;
    if (program.isNotEmpty())
    {
        int i = 0;
        while (i < proc->getNumPrograms() && proc->getProgramName(i) != program)
            ++i;
        if (i == proc->getNumPrograms())
            return slot;
        proc->setCurrentProgram(i);
    }
    for (const auto &change : changes)
    {
        bool found = false;
        for (auto *param : proc->getParameters())
            if (auto *x = dynamic_cast<RangedAudioParameter *>(param);
                x && x->getParameterID() == change.first)
            {
                x->setValueNotifyingHost(x->convertTo0to1(change.second));
                found = true;
                break;
            }
        if (!found)
            return slot;
    }
    MemoryBlock data;
    proc->getStateInformation(data);
    slot.state = data.toBase64Encoding();
    return slot;
}
} // namespace
juce::Result makeLanternEdit(Session &s, const Clip &score)
{
    using namespace juce;
    if (auto r = saveSessionSnapshot(s, s.folder.getChildFile("Porcelain arrangement.undercut"));
        r.failed())
        return r;
    const ConductorMap clock(s);
    s.name = "Porcelain Room - Lantern edit";
    s.loopStart = 9;
    s.loopEnd = 24;
    const String close = "Sources/Recordings/Lantern - close pass.wav",
                 room = "Sources/Recordings/Lantern - room pass.wav";
    if (auto r = takeRecording(s.folder.getChildFile(close), s, score, false); r.failed())
        return r;
    if (auto r = takeRecording(s.folder.getChildFile(room), s, score, true); r.failed())
        return r;
    auto &track = s.tracks[0];
    track.name = "Lantern lead";
    track.gain = .72f;
    track.pan = 0;
    track.parameterLanes.clear();
    track.inserts = {
        patch("compressor", "", {{"threshold", -22}, {"ratio", 2.4f}, {"attack", 21}, {"release", 158}})};
    if (track.inserts[0].state.isEmpty())
        return Result::fail("Could not configure the lead insert.");
    for (int i = 0; i < 3; ++i)
    {
        auto &c = track.clips[size_t(i)];
        c.file = i == 1 ? room : close;
        c.name = i == 0 ? "Close pass" : i == 1 ? "Room pass" : "Reprise";
    }
    auto &brush = s.tracks[3];
    brush.inserts.push_back(
        patch("tide-rider", "Mix / Slow hands", {{"target", -31}, {"boost", 2}, {"cut", 3}}));
    if (brush.inserts.back().state.isEmpty())
        return Result::fail("Could not configure the brush leveler.");
    if (auto r = saveSessionSnapshot(s, s.folder.getChildFile("Recorded levels.undercut")); r.failed())
        return r;
    if (auto r = clipGain::setFade(track.clips[0], true, 0, .32, FadeLaw::smooth, clock); r.failed())
        return r;
    if (auto r = clipGain::setFade(track.clips[2], false, 11., 12., FadeLaw::equalPower, clock); r.failed())
        return r;
    if (auto r = clipGain::crossfade(s, 0, 0, 1, 1., FadeLaw::equalPower); r.failed())
        return r;
    auto &phrase = s.tracks[0].clips[1];
    for (auto kv : std::initializer_list<std::pair<double, float>>{
             {0., 0.f}, {3.1, 1.4f}, {6.5, -1.7f}, {9.2, .5f}, {phrase.length, 0.f}})
        if (auto r =
                clipGain::setNode(phrase, -1, kv.first, kv.second, GainInterpolation::smooth, false, clock);
            r.failed())
            return r;
    if (auto r = saveSessionSnapshot(s, s.folder.getChildFile("Fades and manual gain.undercut"));
        r.failed())
        return r;
    Session live = s;
    auto device = patch("tide-rider", "Bed / Lead above music",
                        {{"target", -22}, {"offset", 5}, {"boost", 9}, {"cut", 11}, {"response", 360}});
    if (device.state.isEmpty())
        return Result::fail("Could not configure the keyed rider.");
    device.sidechainTrackId = live.tracks[1].id;
    live.tracks[0].inserts.insert(live.tracks[0].inserts.begin(), std::move(device));
    if (auto r = saveSessionSnapshot(live, s.folder.getChildFile("Bed-relative rider.undercut"));
        r.failed())
        return r;
    clipLevels::Options ride;
    ride.method = clipLevels::Method::ride;
    ride.target = -22;
    ride.ceiling = -3;
    ride.ride.boost = 12;
    ride.ride.cut = 12;
    ride.ride.speedMs = 340;
    ride.ride.depth = 100;
    ride.ride.gate = -56;
    ride.ride.holdMs = 180;
    clipLevels::ResultData measured;
    if (auto r = clipLevels::plan(s, 0, 1, ride,
                                  s.folder.getChildFile("Comparisons/Clip levels/Room pass ride"), measured);
        r.failed())
        return r;
    phrase.gain = measured.proposed;
    return saveSession(s);
}
} // namespace studio
