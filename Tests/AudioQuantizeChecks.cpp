#include "../Source/Model/AudioQuantize.h"
#include "../Source/Model/Elastic.h"
#include "../Source/Model/Groove.h"
#include "../Source/Engine/Render.h"
#include <filesystem>
#include <stdexcept>

namespace studio
{
namespace
{
using namespace juce;
void verify(bool ok, const String &why)
{
    if (!ok)
        throw std::runtime_error(("Audio quantize: " + why).toStdString());
}
void require(const Result &r)
{
    verify(r.wasOk(), r.getErrorMessage());
}
} // namespace
void checkAudioQuantize()
{
    const auto folder = File(String::fromUTF8(std::filesystem::temp_directory_path().u8string().c_str()))
                            .getChildFile("UndercutQuantize-" + Uuid().toString());
    ScopeGuard cleanup{[&] { folder.deleteRecursively(); }};
    require(createLayout(folder));
    Session s;
    s.folder = folder;
    s.bpm = 120;
    s.bars = 3;
    auto track = makeTrack("audio", "Human pulse", 0);
    Clip c;
    c.beat = 0;
    c.length = 8;
    c.file = "Sources/Recordings/Pulses.wav";
    c.name = "Dry";
    track.clips.push_back(c);
    s.tracks.push_back(track);
    AudioBuffer<float> audio(2, 192000);
    audio.clear();
    for (int i = 0; i < 16; ++i)
    {
        const double at = i * .25 + ((i % 2) ? .035 : (i > 0 ? -.022 : 0.));
        for (int k = 0; k < 1000; ++k)
            for (int ch = 0; ch < 2; ++ch)
                audio.addSample(ch, roundToInt(at * 48000) + k,
                                float(.45 * std::exp(-k / 170.) * std::sin(k * .55)));
    }
    auto w = openWav(folder.getChildFile(c.file), 48000, 2);
    verify(bool(w) && w->writeFromAudioSampleBuffer(audio, 0, audio.getNumSamples()), "source write");
    w.reset();
    beatmap::Analysis a;
    require(beatmap::analyse(s, 0, 0, .5, 0, a, {}, true));
    verify(a.markers.size() == 17 && a.candidates.size() >= 14, "grid and measured onsets");
    audioquant::Proposal original, half, full;
    require(audioquant::propose(s, a, 0, nullptr, original));
    verify(!elastic::hasSettings(original.clip) && original.clip.file == c.file,
           "zero strength changed source");
    require(audioquant::propose(s, a, .5, nullptr, half));
    require(audioquant::propose(s, a, 1, nullptr, full));
    verify(full.used >= 13 && full.beforeRmsMs > 20 && full.afterRmsMs < .000001 &&
               std::abs(half.afterRmsMs * 2 - full.beforeRmsMs) < .000001,
           "strength response");
    const ConductorMap map(s);
    for (const auto &m : a.markers)
        if (m.enabled)
            verify(std::abs(elastic::sourceAt(full.clip, m.beat, map) - m.seconds) < 1.e-8,
                   "measured source time moved");
    auto feel = groove::swing(.5, 64);
    audioquant::Proposal swung;
    require(audioquant::propose(s, a, 1, &feel, swung));
    auto targets = groove::timingTargets(map, feel, {.5});
    verify(targets.front().has_value() && *targets.front() > .5 &&
               std::abs(elastic::sourceAt(swung.clip, *targets.front(), map) - a.markers[1].seconds) < 1.e-7,
           "captured subdivision offset");
    auto counted = a;
    require(beatmap::setBeatCount(s, counted, 12));
    for (int i = 1; i < 12; ++i)
        require(beatmap::setMarker(counted, i, counted.duration * i / 12));
    audioquant::Proposal fitted;
    require(audioquant::propose(s, counted, .5, nullptr, fitted));
    verify(std::abs(fitted.clip.length - 7) < 1.e-8 &&
               std::abs(elastic::sourceAt(fitted.clip, 7, map) - 4) < 1.e-8,
           "counted span at partial strength");
    auto other = s;
    other.tracks[0].clips[0].name = "New display name";
    require(audioquant::propose(other, a, 1, nullptr, full));
    other.tracks[0].clips[0].offset = .1;
    verify(audioquant::propose(other, a, 1, nullptr, full).failed(), "accepted stale audio");
    // A clip starting between grid points keeps its two boundaries but targets the absolute musical grid.
    s.tracks[0].clips[0].beat = .2;
    s.tracks[0].clips[0].length = 4;
    require(beatmap::analyse(s, 0, 0, .5, 0, a, {}, true));
    verify(std::abs(a.markers[1].beat - .5) < 1.e-8, "off-grid region origin shifted the project grid");

    s.tracks[0].clips[0] = c;
    require(beatmap::analyse(s, 0, 0, .5, 0, a, {}, true));
    std::vector<groove::AudioPulse> attacks;
    require(groove::reviewedAudioPulses(s, a, attacks));
    GrooveTemplate captured;
    require(groove::captureAudio(s, attacks, a.step, 0, 2, "Recorded pulse", captured));
    verify(captured.accents && captured.bars.size() == 2 && captured.slots.size() == 16 &&
               captured.slots[1].active && captured.slots[1].offset > .08f &&
               captured.slots[2].active && captured.slots[2].offset < -.025f,
           "Audio capture lost the sign of the played early and late attacks");
    Clip midi;
    midi.length = 8;
    midi.notes = {{45, .5, .15, .72f}, {45, 1., .15, .61f}};
    const auto transferred = groove::changes(s, midi, {0, 1}, captured, 1.f, 0.f);
    verify(transferred.size() == 2 &&
               std::abs(transferred[0].start - (.5 + captured.slots[1].offset * .5)) < 1.e-8 &&
               std::abs(transferred[1].start - (1. + captured.slots[2].offset * .5)) < 1.e-8 &&
               transferred[0].velocity == midi.notes[0].velocity,
           "MIDI did not inherit the reviewed timing independently of accents");
    auto portable = folder.getChildFile("Grooves/Recorded pulse.undercutgroove");
    require(groove::save(captured, portable));
    GrooveTemplate decoded;
    require(groove::load(portable, decoded));
    verify(decoded.id == captured.id && decoded.slots[1].offset == captured.slots[1].offset,
           "Portable audio groove lost the exact pocket");

    a.markers[1].enabled = false;
    require(groove::reviewedAudioPulses(s, a, attacks));
    require(groove::captureAudio(s, attacks, a.step, 0, 2, "Muted hit", decoded));
    verify(!decoded.slots[1].active, "A disabled attack was silently reintroduced");
    const auto lastId = decoded.id;
    verify(groove::captureAudio(s, attacks, a.step, 2, 1, "Silent bar", decoded).failed() && decoded.id == lastId,
           "Saving a silent window changed the output template");
    s.tracks[0].clips[0].offset = .1;
    verify(groove::reviewedAudioPulses(s, a, attacks).failed(), "An audio groove accepted a stale source review");
}
} // namespace studio
