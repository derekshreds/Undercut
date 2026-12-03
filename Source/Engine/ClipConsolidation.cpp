#include "ClipConsolidation.h"
#include "../Model/BeatMapping.h"
#include "../Model/ClipGain.h"
#include "../Model/PublishFile.h"
#include <algorithm>
#include <cmath>

namespace studio::clipConsolidation
{
using namespace juce;

namespace
{
const Track *findTrack(const Session &s, const String &id)
{
    const auto track = std::find_if(s.tracks.begin(), s.tracks.end(), [&](const auto &candidate) { return candidate.id == id; });
    return track == s.tracks.end() ? nullptr : &*track;
}
const Clip *findClip(const Track &track, const String &id)
{
    const auto clip = std::find_if(track.clips.begin(), track.clips.end(), [&](const auto &item) { return item.id == id; });
    return clip == track.clips.end() ? nullptr : &*clip;
}
}

Batch::~Batch()
{
    if (committed) return;
    const auto path = published ? destination : staging;
    if (path != File{} && path.isDirectory() && !path.isSymbolicLink()) path.deleteRecursively();
    if (version != File{}) version.deleteFile();
}

bool Batch::stillCurrent(const Session &session) const
{
    if (sessionFile(session) != project) return false;
    for (const auto &lane : lanes)
    {
        const auto *track = findTrack(session, lane.trackId);
        if (!track || track->type != "audio" || track->freeze) return false;
        for (const auto &item : lane.sources)
        {
            const auto *clip = findClip(*track, item.id);
            if (!clip || clip->clipGroupId != item.group || clipLevels::recipe(session, *clip) != item.recipe ||
                beatmap::sourceFingerprint(session, *clip) != item.stamp) return false;
        }
    }
    return true;
}

Result Batch::prepare(const Session &session, const clipBatch::Selection &selected, const clipLevels::Cancel &cancel)
{
    const bool reverse = operation == clipBatch::Print::reverse;
    if (!lanes.empty() || selected.empty()) return Result::fail("Choose editable audio clips to print.");
    if (auto status = validateConductor(session); status.failed()) return status;
    const auto end = ConductorMap(session).barStart(session.bars);
    size_t found = 0;
    std::vector<std::vector<Clip>> audio;
    auto addLane = [&](Lane pendingLane, std::vector<Clip> clips, const String &label) {
        const auto shortName = File::createLegalFileName(label).trim().substring(0, 48);
        pendingLane.file = String(int(lanes.size() + 1)).paddedLeft('0', 2) + " " +
                         (shortName.isEmpty() ? String("Audio") : shortName) +
                         (reverse ? " reversed.wav" : " consolidated.wav");
        lanes.push_back(std::move(pendingLane));
        audio.push_back(std::move(clips));
    };
    for (const auto &track : session.tracks)
    {
        Lane lane;
        std::vector<Clip> clips;
        for (const auto &clip : track.clips)
        {
            if (selected.count({track.id, clip.id}) == 0) continue;
            if (track.type != "audio" || track.freeze || (clip.file.isEmpty() && clip.takes.empty()))
                return Result::fail("Print audio clips on unfrozen tracks.");
            if (!std::isfinite(clip.beat) || !std::isfinite(clip.length) || clip.length <= 0.)
                return Result::fail("Every selected audio clip needs a valid project range.");
            const Range<double> bounds{clip.beat, clip.beat + clip.length};
            if (bounds.isEmpty() || !std::isfinite(bounds.getEnd()) || bounds.getStart() < 0. || bounds.getEnd() > end + 1.e-9)
                return Result::fail("Every selected audio clip needs a valid project range.");
            span = found == 0 ? bounds : span.getUnionWith(bounds);
            if (found == 0) groupId = clip.clipGroupId;
            else if (groupId != clip.clipGroupId) groupId.clear();
            ++found;
            lane.sources.push_back({clip.id, clipLevels::recipe(session, clip), clip.clipGroupId,
                                    beatmap::sourceFingerprint(session, clip)});
            clips.push_back(clip);
        }
        if (clips.empty()) continue;
        lane.trackId = track.id;
        if (reverse)
            for (size_t i = 0; i < clips.size(); ++i)
            {
                const auto displayName = clips[i].name.isNotEmpty() ? clips[i].name : track.name;
                std::vector<Clip> one;
                one.push_back(std::move(clips[i]));
                addLane({track.id, {}, {std::move(lane.sources[i])}}, std::move(one), displayName);
            }
        else addLane(std::move(lane), std::move(clips), track.name);
    }
    if (found != selected.size()) return Result::fail("The selected audio clips have changed.");
    project = sessionFile(session);
    const auto token = Uuid().toString();
    const String directory = reverse ? "Reversed" : "Consolidated";
    const auto parent = session.folder.getChildFile("Sources").getChildFile(directory);
    if (reverse && (parent.isSymbolicLink() || parent.getParentDirectory().isSymbolicLink()))
        return Result::fail("Choose a project-local folder for the reversed audio.");
    destination = parent.getChildFile(directory + " " + token);
    const auto pending = destination.getSiblingFile(".pending-" + token);
    if (pending.exists() || pending.isSymbolicLink() || destination.exists() || destination.isSymbolicLink())
        return Result::fail("Could not reserve a folder for the new audio.");
    if (auto status = pending.createDirectory(); status.failed()) return status;
    staging = pending;
    for (size_t i = 0; i < lanes.size(); ++i)
    {
        const auto output = staging.getChildFile(lanes[i].file);
        const auto status = reverse ? clipLevels::printReversed(session, audio[i].front(), output, cancel)
                                    : clipLevels::print(session, std::move(audio[i]), span, output, cancel);
        if (status.failed()) return status;
    }
    if (!stillCurrent(session)) return Result::fail("A source changed while printing audio.");
    ready = true;
    return Result::ok();
}

Result Batch::publish(const Session &current, Session &next, clipBatch::Selection &created)
{
    if (!ready || staging == File{} || published || !stillCurrent(current))
        return Result::fail("The selected clips changed while printing audio.");
    const bool reverse = operation == clipBatch::Print::reverse;
    auto candidate = current;
    clipBatch::Selection newSelection;
    const auto relative = destination.getRelativePathFrom(current.folder).replaceCharacter('\\', '/');
    for (const auto &lane : lanes)
    {
        if (!staging.getChildFile(lane.file).existsAsFile()) return Result::fail("A prepared audio file is missing.");
        auto track = std::find_if(candidate.tracks.begin(), candidate.tracks.end(),
                                  [&](const auto &item) { return item.id == lane.trackId; });
        const auto isSource = [&](const Clip &clip) {
            return std::any_of(lane.sources.begin(), lane.sources.end(), [&](const auto &item) { return item.id == clip.id; });
        };
        for (size_t i = 0; i < track->clips.size(); ++i)
            if (isSource(track->clips[i])) clipGain::detachPairs(*track, int(i));
        auto first = std::find_if(track->clips.begin(), track->clips.end(), isSource);
        if (reverse)
        {
            Clip made;
            made.id = first->id;
            made.name = (first->name.isNotEmpty() ? first->name : track->name) + " reversed";
            made.file = relative + "/" + lane.file;
            made.beat = first->beat;
            made.length = first->length;
            made.timeLocked = first->timeLocked;
            made.clipGroupId = first->clipGroupId;
            made.gain.muted = first->gain.muted && !first->gain.bypassed;
            newSelection.insert({track->id, made.id});
            *first = std::move(made);
            continue;
        }
        const auto insertAt = first - track->clips.begin();
        Clip made;
        made.name = track->name + " consolidated";
        made.file = relative + "/" + lane.file;
        made.beat = span.getStart();
        made.length = span.getLength();
        made.clipGroupId = groupId;
        newSelection.insert({track->id, made.id});
        track->clips.erase(std::remove_if(first, track->clips.end(), isSource), track->clips.end());
        track->clips.insert(track->clips.begin() + insertAt, std::move(made));
    }
    if (!reverse) clipBatch::pruneSingletonGroups(candidate);
    const auto original = versionDirectory(current).getChildFile(
        Time::getCurrentTime().formatted("%Y-%m-%d %H-%M-%S") + (reverse ? " Before reversal " : " Before consolidation ") +
        destination.getFileName().getLastCharacters(12) + ".undercutversion");
    if (auto status = saveSessionSnapshot(current, original); status.failed()) return status;
    version = original;
    if (!publishNewFile(staging, destination)) return Result::fail("Could not publish the new source audio.");
    published = true;
    next = std::move(candidate);
    created = std::move(newSelection);
    return Result::ok();
}
}
