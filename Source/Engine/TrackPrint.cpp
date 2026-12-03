#include "TrackPrint.h"
#include "../Model/Conductor.h"
#include "../Model/PublishFile.h"
#include "../Model/Timeline.h"
#include <cmath>
#include <juce_audio_formats/juce_audio_formats.h>

namespace studio::trackPrint
{
using namespace juce;

bool canPrint(const Track &track)
{
    return track.type == "audio" || track.type == "midi" || track.type == "instrumentOutput" ||
           track.type == "group" || track.type == "return";
}

Job::~Job()
{
    if (retained) return;
    const auto path = published ? destination : staging;
    if (path != File{} && path.isDirectory() && !path.isSymbolicLink()) path.deleteRecursively();
}

Result Job::begin(const Session &session, const String &trackId, const String &clipId, double seconds)
{
    return prepare(session, trackId, clipId, seconds, false);
}

Result Job::beginLoopMix(const Session &session)
{
    return prepare(session, {}, {}, 0., true);
}

Result Job::prepare(const Session &session, const String &trackId, const String &clipId, double seconds, bool loopMix)
{
    if (staging != File{}) return Result::fail("This audio print is already prepared.");
    if (auto valid = validateConductor(session); valid.failed()) return valid;
    if (!std::isfinite(seconds) || seconds < 0. || seconds > 120.)
        return Result::fail("Enter a tail from 0 to 120 seconds.");
    if (session.renderRate != 44100 && session.renderRate != 48000 && session.renderRate != 88200 && session.renderRate != 96000)
        return Result::fail("Choose a supported render sample rate.");
    const auto sourceTrack = std::find_if(session.tracks.begin(), session.tracks.end(),
        [&](const Track &track) { return track.id == trackId; });
    if (!loopMix && (sourceTrack == session.tracks.end() || !canPrint(*sourceTrack)))
        return Result::fail("Choose a channel to print.");
    if (loopMix && std::none_of(session.tracks.begin(), session.tracks.end(), canPrint))
        return Result::fail("Add a channel before printing the loop mix.");
    const ConductorMap map(session);
    auto range = timeline::bounds(session, true, map);
    if (clipId.isNotEmpty())
    {
        const auto clip = std::find_if(sourceTrack->clips.begin(), sourceTrack->clips.end(),
            [&](const Clip &item) { return item.id == clipId; });
        if (clip == sourceTrack->clips.end()) return Result::fail("The print clip moved or was removed.");
        const auto end = clip->beat + clip->length;
        if (!std::isfinite(clip->beat) || !std::isfinite(end) || clip->beat < 0. || end <= clip->beat ||
            end > map.barStart(session.bars)) return Result::fail("Choose a clip inside the arrangement.");
        range = {clip->beat, end};
    }

    const auto startFrame = map.beatToFrame(range.getStart(), session.renderRate);
    const auto stopFrame = map.beatToFrame(range.getEnd(), session.renderRate);
    const auto lastFrame = stopFrame + std::llround(seconds * session.renderRate);
    if (stopFrame <= startFrame || lastFrame > map.beatToFrame(map.barStart(maxProjectBars), session.renderRate) ||
        lastFrame - startFrame > (0xffffffffLL - 8192) / 8)
        return Result::fail("Choose a nonempty range and tail inside the supported project and WAV duration.");

    auto label = loopMix ? String("Loop mix")
                         : File::createLegalFileName(sourceTrack->name).trim().substring(0, 48).trimCharactersAtEnd(". ");
    if (label.isEmpty()) label = "Channel";
    const auto folder = session.folder.getChildFile("Sources/Channel prints");
    if (folder.isSymbolicLink() || folder.getParentDirectory().isSymbolicLink())
        return Result::fail("Choose a project-local folder for channel prints.");
    const auto token = Uuid().toString();
    destination = folder.getChildFile(label + " " + token);
    auto pending = folder.getChildFile(".pending-" + token);
    if (pending.exists() || pending.isSymbolicLink() || destination.exists() || destination.isSymbolicLink())
        return Result::fail("Could not reserve a new channel print.");
    if (auto made = pending.createDirectory(); made.failed()) return made;
    staging = pending;
    project = sessionFile(session);
    source = trackId;
    title = loopMix ? String("Loop mix print") : sourceTrack->name + " print";
    index = loopMix ? -1 : int(sourceTrack - session.tracks.begin());
    window = range;
    tail = seconds;
    rate = session.renderRate;
    frames = lastFrame - startFrame;
    endWithTail = loopMix ? range.getEnd() : std::max(range.getEnd(), map.frameToBeat(lastFrame, rate));
    return Result::ok();
}

Session Job::renderSession(Session session) const
{
    session.songStart = window.getStart();
    session.songEnd = window.getEnd();
    session.exportTailSeconds = tail;
    session.renderBits = 32;
    if (!isLoopMix()) session.tracks[size_t(index)].mute = false;
    return session;
}

Result Job::publish(const Session &current, Session &next, int &audioTrack)
{
    if (staging == File{} || published || sessionFile(current) != project)
        return Result::fail("The project changed while printing.");
    const ConductorMap clock(current);
    if (isLoopMix())
    {
        if (current.renderRate != rate || timeline::bounds(current, true, clock) != window ||
            clock.beatToFrame(window.getEnd(), rate) - clock.beatToFrame(window.getStart(), rate) != frames)
            return Result::fail("The loop range or tempo changed while printing.");
    }
    else if (!isPositiveAndBelow(index, int(current.tracks.size())) || current.tracks[size_t(index)].id != source)
        return Result::fail("The source channel changed while printing.");
    WavAudioFormat format;
    auto stream = pendingAudio().createInputStream();
    if (!stream) return Result::fail("Could not read the channel print.");
    {
        std::unique_ptr<AudioFormatReader> reader(format.createReaderFor(stream.release(), true));
        if (!reader || reader->numChannels != 2 || !reader->usesFloatingPointData ||
            reader->sampleRate != rate || reader->lengthInSamples != frames)
            return Result::fail("The printed audio does not match the planned range.");
    }
    auto candidate = current;
    const Track *sourceTrack = isLoopMix() ? nullptr : &current.tracks[size_t(index)];
    int position = int(candidate.tracks.size());
    if (sourceTrack)
    {
        position = index + 1;
        while (isPositiveAndBelow(position, int(candidate.tracks.size())) &&
               candidate.tracks[size_t(position)].instrumentSourceId == source)
            ++position;
    }
    auto audio = makeTrack("audio", title, position);
    if (sourceTrack)
    {
        audio.colour = sourceTrack->colour;
        audio.outputId = sourceTrack->outputId;
    }
    audio.gain = 1.f;
    audio.mute = true;
    Clip clip;
    clip.name = title;
    clip.file = destination.getChildFile("Audio.wav").getRelativePathFrom(current.folder).replaceCharacter('\\', '/');
    clip.beat = window.getStart();
    clip.length = endWithTail - window.getStart();
    clip.timeLocked = true;
    audio.clips.push_back(std::move(clip));
    candidate.tracks.insert(candidate.tracks.begin() + position, std::move(audio));
    candidate.bars = std::max(candidate.bars, clock.barsForEnd(endWithTail));
    if (!publishNewFile(staging, destination)) return Result::fail("Could not collect the channel print.");
    published = true;
    audioTrack = position;
    next = std::move(candidate);
    return Result::ok();
}
}
