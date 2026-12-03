#include "../Source/Engine/Render.h"
#include "../Source/Model/Comp.h"
#include <cmath>
#include <filesystem>
#include <stdexcept>

namespace studio
{
namespace
{
using namespace juce;
constexpr double rate = 48000., bpm = 120., framesPerBeat = rate * 60. / bpm;
using Audio = AudioBuffer<float>;
void check(bool ok, const String &why)
{
    if (!ok)
        throw std::runtime_error(("Audio take comping: " + why).toStdString());
}
void require(const Result &result)
{
    check(result.wasOk(), result.getErrorMessage());
}
double beat(double frames)
{
    return frames / framesPerBeat;
}
struct Project
{
    File dir = File(String::fromUTF8(std::filesystem::temp_directory_path().u8string().c_str()))
                   .getChildFile("Undercut-comp-" + Uuid().toString());
    Project()
    {
        require(createLayout(dir));
    }
    ~Project()
    {
        dir.deleteRecursively();
    }
};
using Signal = std::function<float(int, int)>;
void write(const File &file, int frames, double hz, const Signal &signal)
{
    Audio audio(2, frames);
    for (int ch = 0; ch < 2; ++ch)
        for (int i = 0; i < frames; ++i)
            audio.setSample(ch, i, signal(ch, i));
    auto wav = openWav(file, hz, 2, 24);
    check(wav && wav->writeFromAudioSampleBuffer(audio, 0, frames), "Couldn't create calibration WAV.");
}
Audio read(const File &file)
{
    AudioFormatManager fm;
    fm.registerBasicFormats();
    std::unique_ptr<AudioFormatReader> reader(fm.createReaderFor(file));
    check(reader && reader->numChannels == 2, "Couldn't read stereo WAV.");
    Audio audio(2, (int)reader->lengthInSamples);
    check(reader->read(&audio, 0, audio.getNumSamples(), 0, true, true), "Couldn't read WAV samples.");
    return audio;
}
MemoryBlock bytes(const File &file)
{
    MemoryBlock memory;
    check(file.loadFileAsData(memory), "Could not read the immutable take source.");
    return memory;
}
Audio render(const Session &s, int first, int frames, int block, int stem = -1, bool offline = false,
             double renderRate = rate)
{
    AudioFormatManager fm;
    fm.registerBasicFormats();
    AudioPluginFormatManager formats;
    KnownPluginList known;
    RenderGraph graph(s, fm, formats, known, renderRate, block, offline, stem);
    check(graph.errors.isEmpty(), graph.errors);
    Audio output(2, frames);
    for (int cursor = 0; cursor < frames;)
    {
        int count = std::min(frames - cursor, block);
        Audio portion(output.getArrayOfWritePointers(), 2, cursor, count);
        graph.render(portion, first + cursor, count, true, nullptr, cursor == 0);
        cursor += count;
    }
    return output;
}
void same(const Audio &a, int offsetA, const Audio &b, int offsetB, int n, float tolerance,
          const String &what)
{
    check(a.getNumSamples() >= offsetA + n && b.getNumSamples() >= offsetB + n, what + " length");
    for (int ch = 0; ch < 2; ++ch)
        for (int i = 0; i < n; ++i)
            if (std::abs(a.getSample(ch, offsetA + i) - b.getSample(ch, offsetB + i)) > tolerance)
                check(false, what + " on channel " + String(ch) + ", frame " + String(i));
}
float original(int c, int i)
{
    return (c == 0 ? .125f : .25f) + float((i % 137) - 68) / 2048.f;
}
float other(int c, int i)
{
    return (c == 0 ? .5f : -.25f) + float((i % 193) - 96) / 2048.f;
}

void editAndRender(Project &project)
{
    Session s;
    s.folder = project.dir;
    s.master = 1;
    s.bpm = bpm;
    s.bars = 1;
    s.songEnd = beat(30000);
    s.renderBits = 32;
    s.tracks.push_back(makeTrack("audio", "Vocal", 0));
    auto &track = s.tracks.front();
    track.gain = 1;
    track.clips.emplace_back();
    auto &clip = track.clips.front();
    clip.name = "Original performance";
    clip.file = "Sources/Audio/Lead.wav";
    clip.beat = beat(81);
    clip.offset = 115 / rate;
    clip.length = beat(29350);
    const String alt = "Sources/Audio/Passes.wav";
    write(project.dir.getChildFile(clip.file), 33000, rate, original);
    write(project.dir.getChildFile(alt), 34234, rate, other);
    const auto originalBytes = bytes(project.dir.getChildFile(clip.file));
    const auto alternateBytes = bytes(project.dir.getChildFile(alt));
    const auto legacy = render(s, 0, 30000, 211);
    String added;
    require(comp::addTake(clip, "Pickup", alt, beat(1000), 415 / rate, 18000 / rate, bpm, &added));
    check(clip.takes.size() == 2 && clip.takes[0].file == clip.file && clip.takes[0].name == clip.name,
          "Adding a take lost the original source.");
    same(legacy, 0, render(s, 0, 30000, 184), 0, 30000, 0, "Adding a dormant alternate changed playback");
    auto model = clip;
    require(comp::selectWhole(model, added, bpm));
    const auto ranges = comp::visibleRanges(model, bpm);
    check(ranges.size() == 3 && std::abs(ranges[1].startBeat - beat(1000)) < 1.e-10 &&
              std::abs(ranges[1].endBeat - beat(19000)) < 1.e-10,
          "Partial whole-take selection escaped its coverage.");
    require(comp::selectRange(model, model.takes[0].id, beat(7000), beat(11000), bpm));
    check(model.compRanges.size() == 2, "Punching the original failed to split a take selection.");
    require(comp::selectRange(model, added, beat(7000), beat(11000), bpm));
    check(model.compRanges.size() == 1, "Adjacent ranges on the same performance failed to coalesce.");
    require(comp::moveBoundary(model, beat(1000), beat(2000), bpm));
    check(comp::activeTake(model, beat(1999), bpm)->id == model.takes[0].id &&
              comp::activeTake(model, beat(2001), bpm)->id == added,
          "Editing a splice selected the wrong take.");
    check(comp::selectRange(model, added, beat(20000), beat(25000), bpm).failed(),
          "Selected a disjoint partial take.");

    constexpr int start = 6000, end = 14500, fade = 240, offset = 81;
    require(comp::selectRange(clip, added, beat(start), beat(end), bpm));
    const auto result = render(s, 0, 30000, 113);
    const auto seek = render(s, offset + start - 63, 213, 101);
    same(result, offset + start - 63, seek, 0, 213, 0, "Seek into the splice lost the fade phase");
    for (int ch = 0; ch < 2; ++ch)
        for (int i = 0; i < 29350; ++i)
        {
            const double a = original(ch, 115 + i), b = other(ch, 415 + i - 1000);
            double expected = i < start || i >= end ? a : b;
            for (int boundary : {start, end})
            {
                const double p = (i - (boundary - fade / 2)) / double(fade);
                if (p < 0 || p >= 1)
                    continue;
                expected = std::cos(MathConstants<double>::halfPi * p) * (boundary == start ? a : b) +
                           std::sin(MathConstants<double>::halfPi * p) * (boundary == start ? b : a);
            }
            check(std::abs(result.getSample(ch, i + offset) - expected) < 3.e-7,
                  "The rendered stereo splice differs from its sample-level equal-power reference at " +
                      String(i));
        }
    const auto stem = render(s, 0, 30000, 283, 0, true);
    same(result, 0, stem, 0, 30000, 0, "Isolated stem and playback differed");
    auto hard = s;
    hard.tracks[0].clips[0].crossfadeMs = 0;
    auto switched = render(hard, offset + start - 1, 2, 37);
    check(switched.getSample(1, 0) == original(1, 115 + start - 1) &&
              switched.getSample(1, 1) == other(1, 415 + start - 1000),
          "Zero-ms splice moved the switching sample.");
    auto split = s;
    auto &clips = split.tracks[0].clips;
    auto right = clips[0];
    const double cut = beat(start + 31.45);
    clips[0].length = cut;
    right.beat += cut;
    right.length -= cut;
    right.offset += cut * 60. / bpm;
    right.id = Uuid().toString();
    clips.push_back(right);
    same(result, 0, render(split, 0, 30000, 257), 0, 30000, 0, "Splitting inside the fade changed its phase");
    split.tracks[0].clips.erase(split.tracks[0].clips.begin());
    auto &moved = split.tracks[0].clips[0];
    moved.beat += beat(800);
    same(result, offset + start + 32, render(split, offset + start + 32 + 800, 4800, 67), 0, 4800, 0,
         "Trimming and moving clipped the retained take handles");
    Engine engine;
    s.songStart = beat(offset + start - 10);
    s.songEnd = beat(offset + end + 40);
    for (int index : {-1, 0})
    {
        auto wav = project.dir.getChildFile(index < 0 ? "Mixdowns/Comp.wav" : "Stems/Vocal.wav");
        const auto error = engine.exportAudio(s, wav, index);
        check(error.isEmpty(), error);
        const auto decoded = read(wav);
        check(decoded.getNumSamples() == (end - start + 50),
              "Range writer emitted an incorrect frame count.");
        same(result, offset + start - 10, decoded, 0, decoded.getNumSamples(), 0,
             "Published waveform differed from playback");
    }
    require(saveSession(s));
    Project relocated;
    check(project.dir.copyDirectoryTo(relocated.dir), "Could not relocate the take stack.");
    Session restored;
    require(loadSession(relocated.dir.getChildFile(s.manifestName), restored));
    const auto &copy = restored.tracks[0].clips[0];
    check(copy.id == clip.id && copy.takes.size() == 2 && copy.takes[1].id == added &&
              copy.takes[1].file == alt && copy.compRanges[0].takeId == added && copy.crossfadeMs == 5,
          "Recall dropped the take source, selection or clip identity.");
    same(result, 0, render(restored, 0, 30000, 181), 0, 30000, 0, "Relocated session changed its comp");
    check(originalBytes == bytes(project.dir.getChildFile(clip.file)) &&
              alternateBytes == bytes(project.dir.getChildFile(alt)),
          "Comping changed a source WAV.");
    auto json = JSON::parse(sessionFile(s));
    auto *savedClip = json["tracks"][0]["clips"][0].getDynamicObject();
    savedClip->getProperty("compRanges")[0].getDynamicObject()->setProperty("takeId", "missing-take");
    auto corrupt = project.dir.getChildFile("Broken.undercut");
    check(corrupt.replaceWithText(JSON::toString(json)), "Could not write broken-file fixture.");
    check(loadSession(corrupt, restored).failed() && restored.folder == relocated.dir,
          "An invalid edit mutated the active session.");
    auto *projectJson = json.getDynamicObject();
    projectJson->setProperty("version", 6);
    for (auto key : {"id", "takes", "compRanges", "compOrigin", "crossfadeMs"})
        savedClip->removeProperty(key);
    check(corrupt.replaceWithText(JSON::toString(json)), "Could not write legacy fixture.");
    require(loadSession(corrupt, restored));
    check(restored.tracks[0].clips[0].id.isNotEmpty() && restored.tracks[0].clips[0].takes.empty(),
          "A legacy clip was not assigned a stable identity.");
    same(legacy, 0, render(restored, 0, 30000, 227), 0, 30000, 0, "Legacy source playback changed");
}

void boundedPasses(Project &folder)
{
    Session s;
    s.folder = folder.dir;
    s.master = 1;
    s.bpm = bpm;
    s.tracks.push_back(makeTrack("audio", "Passes", 0));
    auto &track = s.tracks[0];
    track.gain = 1;
    auto &clip = track.clips.emplace_back();
    clip.length = 1;
    constexpr int first = 526, second = 3052, passLength = 1900;
    const double srcRate = 44100;
    // The two selected windows contain digital silence. The samples immediately outside them
    // are loud. An unbounded sinc interpolator would ring audibly into both passes.
    const String file = "Sources/Audio/Cycle.wav";
    write(folder.dir.getChildFile(file), 6500, srcRate,
          [](int c, int i)
          {
              if ((first <= i && i < first + passLength) || (second <= i && i < second + passLength))
                  return 0.f;
              return c == 0 ? .875f : -.75f;
          });
    String take1, take2;
    require(
        comp::addTake(clip, "Cycle 1", file, beat(700), first / srcRate, passLength / srcRate, bpm, &take1));
    require(comp::addTake(clip, "Cycle 2", file, beat(3900), second / srcRate, passLength / srcRate, bpm,
                          &take2));
    require(comp::selectWhole(clip, take2, bpm));
    check(comp::activeTake(clip, beat(100), bpm) == nullptr &&
              comp::activeTake(clip, beat(5000), bpm)->id == take2,
          "Unrecorded loop portions were not represented as silence.");
    for (double width : {0., 5., 100.})
    {
        clip.crossfadeMs = width;
        auto audio = render(s, 0, 12208, 137);
        check(audio.getMagnitude(0, audio.getNumSamples()) == 0.f,
              "A resampling tap escaped its source pass and leaked a different performance.");
    }
    // Each pass has no material on the other side of this splice; a crossfade may not
    // borrow that material from the neighbouring performance in the same recording.
    clip = {};
    clip.length = beat(8000);
    const String limited = "Sources/Audio/Adjacent.wav";
    write(folder.dir.getChildFile(limited), 8900, rate,
          [](int ch, int i) { return (i < 4100 ? .5f : -.25f) * (ch == 0 ? 1.f : .5f); });
    require(comp::addTake(clip, "First", limited, 0, 100 / rate, 4000 / rate, bpm, &take1));
    require(comp::addTake(clip, "Second", limited, beat(4000), 4100 / rate, 4000 / rate, bpm, &take2));
    require(comp::selectWhole(clip, take2, bpm));
    const auto joined = render(s, 3000, 2000, 79);
    check(joined.getSample(0, 400) == .5f && joined.getSample(0, 1600) == -.25f &&
              std::abs(joined.getSample(0, 999)) < .004f && joined.getSample(0, 1000) == 0.f,
          "A splice without shared handles failed to fade through silence.");
    for (int i = 1; i < joined.getNumSamples(); ++i)
        check(std::abs(joined.getSample(0, i) - joined.getSample(0, i - 1)) < .004f,
              "A handle-limited splice produced an abrupt level jump.");
    check(comp::addTake(clip, "Bad", "../outside.wav", 0, 0, 1, bpm).failed() &&
              comp::addTake(clip, "Bad", "C:\\outside.wav", 0, 0, 1, bpm).failed(),
          "A take accepted a source outside its project.");
}

void roundedSpliceBoundary(Project& folder)
{
    const double end = 4. / 3.;
    Clip clip;
    clip.takes = {{"dry", "Dry", "Original.wav", 0., 0., 2.},
                  {"fit", "Fitted", "Fitted.wav", 0., 0., end}};
    clip.compRanges = {{"fit", 0., end}};
    const std::vector<double> fileEnds{2., end};
    const auto baseline = comp::audioSlices(clip, fileEnds);
    check(baseline.size() == 2 && baseline.front().fadeOut == baseline.back().fadeIn &&
              std::abs(baseline.front().fadeOut.getLength() - .005) < 1.e-12,
          "The dry take did not crossfade into the end of the fit.");
    for (const auto limit : {std::nextafter(end, 0.), std::nextafter(end, 2.)})
    {
        clip.compRanges.front().end = limit;
        const auto recalled = comp::audioSlices(clip, fileEnds);
        check(recalled.size() == 2 && recalled.front().fadeOut == recalled.back().fadeIn &&
                  std::abs(recalled.front().fadeOut.getStart() - baseline.front().fadeOut.getStart()) < 1.e-12 &&
                  std::abs(recalled.front().fadeOut.getEnd() - baseline.front().fadeOut.getEnd()) < 1.e-12,
              "Rounding the fitted take boundary changed an overlapping splice.");
    }
    clip.compRanges.front().end = end + 1. / rate;
    const auto separated = comp::audioSlices(clip, fileEnds);
    check(separated.size() == 2 && separated.front().fadeOut.getEnd() == end &&
              separated.back().fadeIn.getStart() == clip.compRanges.front().end,
          "A recorded one-sample gap lost its fade through silence.");

    constexpr double renderRate = 44100.;
    Session s;
    s.folder = folder.dir;
    s.bpm = bpm;
    s.master = 1.;
    s.tracks.push_back(makeTrack("audio", "Triplet fill", 0));
    s.tracks[0].gain = 1.;
    clip.file = clip.takes[0].file = "Sources/Audio/Rounded splice dry.wav";
    clip.takes[1].file = "Sources/Audio/Rounded splice fit.wav";
    clip.length = 3.;
    clip.compRanges[0].end = end;
    write(folder.dir.getChildFile(clip.takes[0].file), 88200, renderRate, original);
    write(folder.dir.getChildFile(clip.takes[1].file), 58800, renderRate, other);
    s.tracks[0].clips.push_back(clip);
    const auto print = render(s, 58560, 280, 113, -1, true, renderRate);
    auto& recalled = s.tracks[0].clips[0];
    recalled.takes[1].length = recalled.compRanges[0].end = 1.33333333333333;
    same(print, 0, render(s, 58560, 280, 79, -1, true, renderRate), 0, 280, 0,
         "Saving an exact half-frame fade moved the splice phase");
}
} // namespace
void checkComping()
{
    Project project;
    editAndRender(project);
    boundedPasses(project);
    roundedSpliceBoundary(project);
}
} // namespace studio
