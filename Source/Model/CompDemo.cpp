#include "CompDemo.h"
#include "Comp.h"
#include "MidiFiles.h"
#include "PublishFile.h"
#include "../Engine/Render.h"
#include <array>
#include <cmath>

namespace studio
{
namespace
{
using namespace juce;
constexpr double rate = 48000.;
constexpr double beats = 32.;

struct Gesture
{
    double beat, duration;
    int voice;
    float velocity;
};

// A Dm9 / Bbmaj9 / Fmaj9 / C6add9 progression. The columns ascend through the chord
// and its extensions, allowing a phrase to keep a recognisable shape across the changes.
constexpr int pitches[][11]{{53, 57, 60, 62, 64, 65, 69, 72, 74, 76, 77},
                            {50, 53, 57, 58, 60, 62, 65, 69, 70, 72, 74},
                            {57, 60, 64, 65, 67, 69, 72, 76, 77, 79, 81},
                            {52, 55, 57, 60, 62, 64, 67, 69, 72, 74, 76}};

constexpr Gesture motif[]{{.02, .35, 5, .65f},  {.54, .24, 6, .55f},  {1.01, .7, 8, .77f},
                          {2.54, .29, 7, .59f}, {3.02, .58, 5, .67f}, {4.02, .41, 4, .61f},
                          {4.54, .22, 5, .53f}, {5.02, .69, 6, .73f}, {6.52, .34, 4, .58f},
                          {7.02, .48, 3, .61f}};
constexpr Gesture replies[]{{.52, .36, 2, .53f},  {.54, .40, 5, .67f},  {1.77, .26, 4, .52f},
                            {2.53, .51, 6, .74f}, {3.55, .23, 5, .56f}, {4.49, .45, 1, .50f},
                            {4.52, .50, 4, .64f}, {5.76, .26, 5, .55f}, {6.54, .55, 7, .72f},
                            {7.29, .31, 6, .56f}};
constexpr Gesture lift[]{{.01, .9, 8, .73f},    {1.04, .30, 7, .55f}, {1.54, .35, 6, .62f},
                         {2.03, .65, 9, .75f},  {3.02, .52, 8, .68f}, {4.03, .34, 5, .61f},
                         {4.53, .29, 6, .58f},  {5.02, .41, 8, .72f}, {5.52, .31, 9, .66f},
                         {6.01, .73, 10, .79f}, {7.02, .57, 8, .61f}};

template <size_t N> void phrase(Clip &clip, int chord, const Gesture (&notes)[N])
{
    for (const auto &event : notes)
        clip.notes.push_back(
            {pitches[chord][event.voice], chord * 8. + event.beat, event.duration, event.velocity});
}

Clip score(int pass, const String &name)
{
    Clip clip;
    clip.name = name;
    clip.length = beats;
    for (int chord = 0; chord < 4; ++chord)
    {
        if (pass == 0)
            phrase(clip, chord, motif);
        else if (pass == 1)
            phrase(clip, chord, replies);
        else
            phrase(clip, chord, lift);
    }
    // The offbeat answer leaves space for the snare pickup. The returning theme resolves
    // to the third below the last high C, with a quieter final D leading back to bar one.
    if (pass == 1)
        clip.notes.erase(std::remove_if(clip.notes.begin(), clip.notes.end(),
                                        [](const Note &n) { return n.beat >= 15. && n.beat < 16.; }),
                         clip.notes.end());
    if (pass == 0)
    {
        clip.notes.back().pitch = 64;
        clip.notes.push_back({62, 31.62, .24, .45f});
    }
    return clip;
}

Track instrumentOnly(const Track &keys)
{
    auto source = makeTrack("midi", keys.name, 3);
    source.instrument = keys.instrument;
    source.instrumentPlugin = keys.instrumentPlugin;
    source.gain = 1;
    for (const auto &lane : keys.parameterLanes)
        if (lane.instanceId == source.instrumentPlugin.instanceId)
            source.parameterLanes.push_back(lane);
    return source;
}

Result printTake(const Session &raw, const File &target, int frames)
{
    constexpr int blockSize = 512;
    AudioFormatManager fm;
    fm.registerBasicFormats();
    AudioPluginFormatManager pm;
    KnownPluginList known;
    RenderGraph graph(raw, fm, pm, known, rate, blockSize, true);
    if (graph.errors.isNotEmpty())
        return Result::fail(graph.errors);
    TemporaryFile staged(target);
    auto wav = openWav(staged.getFile(), rate, 2, 32);
    if (!wav)
        return Result::fail("Could not create " + target.getFileName());
    AudioBuffer<float> block(2, blockSize);
    for (int frame = 0; frame < frames;)
    {
        const int n = std::min(blockSize, frames - frame);
        AudioBuffer<float> view(block.getArrayOfWritePointers(), 2, n);
        graph.render(view, frame, n, true, nullptr, frame == 0);
        if (!wav->writeFromAudioSampleBuffer(view, 0, n))
            return Result::fail("Could not render " + target.getFileName());
        frame += n;
    }
    if (!wav->flush())
        return Result::fail("Could not flush " + target.getFileName());
    wav.reset();
    if (!publishNewFile(staged.getFile(), target))
        return Result::fail("Could not publish " + target.getFileName());
    return Result::ok();
}
} // namespace

Result makeCompDemo(const File &directory, Session &destination)
{
    if (directory == File{} ||
        (directory.exists() &&
         (!directory.isDirectory() || directory.getNumberOfChildFiles(File::findFilesAndDirectories) != 0)))
        return Result::fail("Choose an empty directory for the keys take example.");
    Session s;
    if (auto result = makeDemo(directory, s); result.failed())
        return result;
    auto &keys = s.tracks[3];
    auto original = instrumentOnly(keys);
    original.name = "Keys MIDI sketch";
    original.clips = keys.clips;
    original.mute = true;
    original.gain = keys.gain;
    original.pan = keys.pan;
    const std::array<String, 3> names{"Lantern motif", "Offbeat replies", "Upper refrain"};
    Clip compClip;
    compClip.name = "Keys comp";
    compClip.length = beats;
    compClip.crossfadeMs = 8;
    std::array<String, 3> ids;
    const int frames = (int)std::llround(beats * 60. / s.bpm * rate);
    for (size_t i = 0; i < names.size(); ++i)
    {
        auto performance = instrumentOnly(keys);
        performance.name = names[i];
        // Copper Halo's upper-register parts are quiet at the source. Print them at a common
        // +10 dB recording trim so each performance is audible through the original keys rack.
        performance.gain = Decibels::decibelsToGain(10.f);
        performance.clips = {score((int)i, names[i])};
        Session raw;
        raw.folder = directory;
        raw.bpm = s.bpm;
        raw.bars = s.bars;
        raw.master = 1;
        raw.tracks.push_back(std::move(performance));
        const String fileName = String((int)i + 1).paddedLeft('0', 2) + " " + names[i];
        const String path = "Sources/Recordings/" + fileName + ".wav";
        if (auto result = printTake(raw, directory.getChildFile(path), frames); result.failed())
            return result;
        if (auto result = exportMidi(raw, 0, directory.getChildFile("Sources/MIDI/" + fileName + ".mid"));
            result.failed())
            return result;
        if (auto result = comp::addTake(compClip, names[i], path, 0, 0, frames / rate, s.bpm, &ids[i]);
            result.failed())
            return result;
    }
    for (const auto &edit : std::array<std::array<int, 3>, 3>{{{1, 8, 16}, {2, 16, 24}, {1, 24, 28}}})
        if (auto result = comp::selectRange(compClip, ids[(size_t)edit[0]], edit[1], edit[2], s.bpm);
            result.failed())
            return result;
    const auto instrumentId = keys.instrumentPlugin.instanceId;
    keys.parameterLanes.erase(std::remove_if(keys.parameterLanes.begin(), keys.parameterLanes.end(),
                                             [&](const auto &lane)
                                             { return lane.instanceId == instrumentId; }),
                              keys.parameterLanes.end());
    keys.type = "audio";
    keys.instrument.clear();
    keys.instrumentPlugin = {};
    keys.clips = {compClip};
    s.tracks.push_back(std::move(original));
    s.name = "After Hours - Keys takes";
    if (auto result = saveSession(s); result.failed())
        return result;
    destination = std::move(s);
    return Result::ok();
}
} // namespace studio
