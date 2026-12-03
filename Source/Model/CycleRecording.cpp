#include "CycleRecording.h"
#include "Comp.h"
#include "Conductor.h"
#include "Elastic.h"
#include "PublishFile.h"
#include "../Engine/AudioCapture.h"
#include "../Engine/Render.h"
#include <cmath>
#include <map>
#include <tuple>

namespace studio
{
namespace
{
using namespace juce;
using Frame = std::int64_t;
constexpr int blockSize = 2048;

String relative(const File &file, const Session &s)
{
    return file.getRelativePathFrom(s.folder).replaceCharacter('\\', '/');
}

Result collect(const Session &session, const File &raw, File &source, std::vector<File> &created)
{
    source = raw;
    if (raw.isAChildOf(session.folder))
        return Result::ok();
    auto dir = session.folder.getChildFile("Sources/Recordings");
    source = dir.getChildFile(raw.getFileName());
    if (source.existsAsFile() && raw.hasIdenticalContentTo(source))
        return Result::ok();
    source = dir.getNonexistentChildFile(raw.getFileNameWithoutExtension(), raw.getFileExtension());
    TemporaryFile copy(source);
    if (!raw.copyFileTo(copy.getFile()) || !publishNewFile(copy.getFile(), source))
        return Result::fail("Could not collect the raw loop recording in the project.");
    created.push_back(source);
    return Result::ok();
}

Result printOriginal(const Session &session, const std::vector<Clip> &overlapping, const File &destination,
                     Frame first, Frame last, double sampleRate)
{
    if (last - first > (0xffffffffLL - 8192) / 8)
        return Result::fail("The loop is too long to consolidate as a stereo float WAV.");
    Session raw;
    raw.folder = session.folder;
    raw.bpm = session.bpm;
    raw.tempos = session.tempos;
    raw.meters = session.meters;
    raw.initialNumerator = session.initialNumerator;
    raw.initialDenominator = session.initialDenominator;
    raw.bars = session.bars;
    raw.master = 1;
    auto t = makeTrack("audio", "Prior edit", 0);
    t.gain = 1;
    t.clips = overlapping;
    raw.tracks.push_back(std::move(t));
    AudioFormatManager files;
    files.registerBasicFormats();
    AudioPluginFormatManager plugins;
    KnownPluginList known;
    RenderGraph graph(raw, files, plugins, known, sampleRate, blockSize, true);
    if (graph.errors.isNotEmpty())
        return Result::fail(graph.errors);
    TemporaryFile staged(destination);
    auto writer = openWav(staged.getFile(), sampleRate, 2, 32);
    if (!writer)
        return Result::fail("Cannot create the prior edit WAV.");
    AudioBuffer<float> block(2, blockSize);
    for (Frame frame = first; frame < last;)
    {
        const int count = (int)std::min<Frame>(blockSize, last - frame);
        AudioBuffer<float> view(block.getArrayOfWritePointers(), 2, count);
        graph.render(view, frame, count, true);
        if (!writer->writeFromAudioSampleBuffer(view, 0, count))
            return Result::fail("Could not write the prior edit WAV. Check free disk space.");
        frame += count;
    }
    if (!writer->flush())
        return Result::fail("Could not flush the prior edit WAV.");
    writer.reset();
    if (!publishNewFile(staged.getFile(), destination))
        return Result::fail("Could not publish the prior edit WAV.");
    return Result::ok();
}

void retainAnchor(Clip &clip)
{
    if (!clip.takes.empty() || clip.file.isEmpty())
        return;
    // Rounding an ordinary clip's new start after trimming can shift its source by a partial
    // sample. Retain the former start anchor, just as the take editor does on a split.
    clip.compOrigin = clip.gain.sourceAnchor >= 0. ? clip.gain.sourceAnchor : clip.offset;
    auto &original = clip.takes.emplace_back();
    original.name = clip.name;
    original.file = clip.file;
}

using PassKey = std::tuple<Frame, Frame, Frame>;
std::map<PassKey, String> existingPasses(const Clip &clip, const String &file, double loopBeat,
                                         const ConductorMap &map, double rate)
{
    std::map<PassKey, String> result;
    const double origin = elastic::sourceAt(clip, loopBeat - clip.beat, map);
    for (const auto &t : clip.takes)
        if (t.file == file && t.length >= 0)
            result.emplace(PassKey{std::llround(t.offset * rate), std::llround(t.length * rate),
                                   std::llround((t.start - origin) * rate)},
                           t.id);
    return result;
}
bool alreadyPlaced(const Clip &clip, const String &file, const std::vector<CapturePass> &passes,
                   double loopBeat, const ConductorMap &map, double rate)
{
    if (clip.takes.size() < passes.size())
        return false;
    const auto existing = existingPasses(clip, file, loopBeat, map, rate);
    return std::all_of(passes.begin(), passes.end(), [&](const CapturePass &p)
                       { return existing.count({p.fileStart, p.length, p.loopOffset}) > 0; });
}

Result attach(Clip &clip, const String &file, const String &runName, const std::vector<CapturePass> &passes,
              Frame loopFrames, double loopBeat, double rate, const ConductorMap &map, bool punch)
{
    std::vector<String> ids;
    int complete = -1;
    const auto existing = existingPasses(clip, file, loopBeat, map, rate);
    for (const auto &pass : passes)
    {
        String id;
        const double localStart = map.beatAfterSeconds(loopBeat, pass.loopOffset / rate) - clip.beat;
        const auto name = punch ? runName : runName + juce::String::fromUTF8(u8" · Pass ") + String(pass.number);
        const auto prior = existing.find({pass.fileStart, pass.length, pass.loopOffset});
        if (prior != existing.end())
            id = prior->second;
        else if (auto r = comp::addTake(clip, name, file, localStart, pass.fileStart / rate,
                                        pass.length / rate, map, &id);
                 r.failed())
            return r;
        if (pass.loopOffset == 0 && pass.length == loopFrames)
            complete = (int)ids.size();
        ids.push_back(id);
    }
    if (complete >= 0)
        return comp::selectWhole(clip, ids[(size_t)complete], map);
    // Chronological order gives the latest partial performance priority only where it played.
    for (const auto &id : ids)
        if (auto r = comp::selectWhole(clip, id, map); r.failed())
            return r;
    return Result::ok();
}
} // namespace

Result placeCycleRecording(Session &session, int trackIndex, const File &raw, const AudioCapture &capture,
                           int &clipIndex, bool checkpoint)
{
    if (!isPositiveAndBelow(trackIndex, (int)session.tracks.size()) ||
        session.tracks[(size_t)trackIndex].type != "audio")
        return Result::fail("Choose an audio track for the recorded passes.");
    if (!capture.cycle || !std::isfinite(capture.sampleRate) || capture.sampleRate <= 0 ||
        !std::isfinite(capture.samplesPerBeat) || capture.samplesPerBeat <= 0 || capture.frames <= 0 ||
        capture.compensation < 0 || capture.compensation >= capture.frames || capture.loopIn < 0 ||
        capture.loopOut <= capture.loopIn || capture.startFrame < capture.loopIn ||
        capture.startFrame >= capture.loopOut || !std::isfinite(session.bpm) || session.bpm <= 0)
        return Result::fail("This recording has no usable loop passes or valid timing.");
    WavAudioFormat wav;
    auto stream = raw.createInputStream();
    std::unique_ptr<AudioFormatReader> reader(stream ? wav.createReaderFor(stream.release(), true) : nullptr);
    if (!reader || reader->lengthInSamples < capture.frames || reader->sampleRate != capture.sampleRate ||
        reader->numChannels == 0)
        return Result::fail("The recorded WAV does not match its capture length or sample rate.");
    reader.reset();
    if (capture.selectedCount() > AudioCapture::maxPassesPerImport)
        return Result::fail("Open up to " + String(AudioCapture::maxPassesPerImport) +
                            " recorded passes at a time. All passes remain in the WAV.");
    auto passes = capture.passes();
    const auto loopFrames = capture.loopOut - capture.loopIn;
    if (passes.empty())
        return Result::fail("No recorded pass extends beyond the input latency.");
    for (const auto &pass : passes)
        if (pass.fileStart < 0 || pass.length <= 0 || pass.length > capture.frames - pass.fileStart ||
            pass.loopOffset < 0 || pass.length > loopFrames - pass.loopOffset)
            return Result::fail("A recorded pass extends outside the source or loop.");
    const auto rate = capture.sampleRate;
    const ConductorMap map(session);
    // If a recovered project has since changed tempo, keep the original musical start and the
    // actual elapsed duration of each performance.
    const double loopBeat =
        capture.loopStartBeat >= 0 ? capture.loopStartBeat : capture.loopIn / capture.samplesPerBeat;
    const double endBeat = map.beatAfterSeconds(loopBeat, loopFrames / rate);
    if (!(endBeat <= map.barStart(65536)))
        return Result::fail("The recorded loop extends beyond the supported project length.");
    const Frame first = map.beatToFrame(loopBeat, rate), end = first + loopFrames;
    auto &track = session.tracks[(size_t)trackIndex];
    if (auto result = createLayout(session.folder); result.failed())
        return result;
    bool committed = false;
    std::vector<File> created;
    ScopeGuard clean{[&]
                     {
                         if (!committed)
                             for (const auto &file : created)
                                 file.deleteFile();
                     }};
    File source;
    if (auto result = collect(session, raw, source, created); result.failed())
        return result;
    const auto file = relative(source, session);
    std::vector<size_t> overlaps;
    for (size_t i = 0; i < track.clips.size(); ++i)
    {
        const auto &clip = track.clips[i];
        const auto begin = map.beatToFrame(clip.beat, rate);
        const auto finish = map.beatToFrame(clip.beat + clip.length, rate);
        if (begin >= end || finish <= first)
            continue;
        if (alreadyPlaced(clip, file, passes, loopBeat, map, rate))
        {
            clipIndex = (int)i;
            committed = true;
            return Result::ok();
        }
        overlaps.push_back(i);
    }
    auto edited = track.clips;
    bool contains = false;
    if (overlaps.size() == 1)
    {
        const auto &clip = edited[overlaps.front()];
        // A live performance was recorded against the *sounding* material. Reusing the original's
        // warp/pitch on the newly recorded pass would process it twice relative to that timeline.
        contains = !elastic::hasSettings(clip) && map.beatToFrame(clip.beat, rate) <= first &&
                   map.beatToFrame(clip.beat + clip.length, rate) >= end;
    }
    size_t index = contains ? overlaps.front() : edited.size();
    if (!contains)
    {
        Clip folder;
        folder.name = raw.getFileNameWithoutExtension();
        folder.beat = loopBeat;
        folder.length = endBeat - loopBeat;
        if (!overlaps.empty())
        {
            std::vector<Clip> previous;
            for (auto i : overlaps)
                previous.push_back(track.clips[i]);
            auto dest = session.folder.getChildFile("Sources/Recordings")
                            .getChildFile("Prior edit " + Uuid().toString() + ".wav");
            // Keep physical handles for future splices to the prior edit at the loop locators.
            const Frame handle = (Frame)std::ceil(rate * .1);
            const Frame pre = std::min(first, handle);
            if (auto r = printOriginal(session, previous, dest, first - pre, end + handle, rate); r.failed())
                return r;
            created.push_back(dest);
            folder.file = relative(dest, session);
            folder.offset = pre / rate;
            retainAnchor(folder);
            folder.takes.front().name = "Prior edit";
            edited.clear();
            size_t next = 0;
            for (size_t i = 0; i < track.clips.size(); ++i)
            {
                const auto &old = track.clips[i];
                if (next == overlaps.size() || overlaps[next] != i)
                {
                    edited.push_back(old);
                    continue;
                }
                ++next;
                const double oldEnd = old.beat + old.length;
                const bool keepLeft = map.beatToFrame(old.beat, rate) < first;
                if (keepLeft)
                {
                    auto left = old;
                    left.length = loopBeat - old.beat;
                    edited.push_back(std::move(left));
                }
                if (map.beatToFrame(oldEnd, rate) > end)
                {
                    auto right = old;
                    if (!elastic::hasSettings(right)) retainAnchor(right);
                    if (auto r = elastic::trimLeft(right, endBeat - old.beat, map); r.failed())
                        return r;
                    if (keepLeft)
                        right.id = Uuid().toString();
                    edited.push_back(std::move(right));
                }
            }
        }
        index = edited.size();
        edited.push_back(std::move(folder));
    }
    auto &folder = edited[index];
    if (auto r =
            attach(folder, file, raw.getFileNameWithoutExtension(), passes, loopFrames, loopBeat, rate, map, capture.punch);
        r.failed())
        return r;
    if (auto r = comp::validate(folder); r.failed())
        return r;
    if (checkpoint)
        if (auto r = saveWorkingVersion(session, "Before cycle recording"); r.failed())
            return r;
    track.clips.swap(edited);
    session.bars = std::max(session.bars, map.barsForEnd(endBeat));
    clipIndex = (int)index;
    committed = true;
    return Result::ok();
}
} // namespace studio
