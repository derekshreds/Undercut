#include "FreezeHistory.h"
#include "Conductor.h"
#include "Timeline.h"
#include "PublishFile.h"
#include "ProjectMedia.h"
#include <juce_cryptography/juce_cryptography.h>
#include <algorithm>

namespace studio::freeze
{
using namespace juce;
Result writeReceipt(const File &staging, const Session &s, int index, const TrackFreeze &f)
{
    if (!isPositiveAndBelow(index, int(s.tracks.size())))
        return Result::fail("The source channel is unavailable.");
    if (auto valid = validateDescriptor(f); valid.failed())
        return valid;
    const auto &t = s.tracks[size_t(index)];
    DynamicObject::Ptr doc = new DynamicObject;
    doc->setProperty("format", "Undercut track freeze");
    doc->setProperty("version", 1);
    doc->setProperty("trackId", t.id);
    doc->setProperty("trackName", t.name);
    const String stage = f.insertIds.empty()
                             ? (t.type == "midi" ? String("Instrument") : String("Audio source"))
                             : "Through insert " + String(int(f.insertIds.size()));
    doc->setProperty("stage", stage);
    doc->setProperty("created", Time::getCurrentTime().toISO8601(true));
    doc->setProperty("freeze", encode(f));
    auto authored = s;
    authored.tracks[size_t(index)].freeze.reset();
    const auto snapshot = staging.getChildFile("Source.undercutversion");
    if (auto r = saveSessionSnapshot(authored, snapshot); r.failed())
        return r;
    doc->setProperty("sourceSessionSha256", SHA256(snapshot).toHexString());
    auto target = staging.getChildFile("Freeze.json");
    if (!staging.isDirectory() || target.exists() ||
        !target.replaceWithText(JSON::toString(var(doc.get()), false, 17) + "\n"))
        return Result::fail("Could not write the freeze receipt.");
    return Result::ok();
}
Result readReceipt(const File &project, const File &receipt, Print &result)
{
    auto root = project.getChildFile("Sources/Freezes");
    auto folder = receipt.getParentDirectory();
    if (folder.getParentDirectory() != root || folder.isSymbolicLink() || root.isSymbolicLink() ||
        project.getChildFile("Sources").isSymbolicLink() || receipt.getFileName() != "Freeze.json" ||
        receipt.isSymbolicLink() || !receipt.existsAsFile() || receipt.getSize() <= 0 ||
        receipt.getSize() > 16 * 1024 * 1024)
        return Result::fail("Choose a freeze receipt from this project.");
    auto doc = JSON::parse(receipt);
    Print next;
    if (doc["format"].toString() != "Undercut track freeze" || int(doc["version"]) != 1)
        return Result::fail("Invalid freeze history entry.");
    if (auto parsed = decode(doc["freeze"], next.state); parsed.failed())
        return parsed;
    if (next.state.id != folder.getFileName())
        return Result::fail("The receipt and its print folder differ.");
    next.trackId = doc["trackId"].toString();
    next.trackName = doc["trackName"].toString();
    next.stage = doc["stage"].toString();
    next.created = doc["created"].toString();
    next.sessionSha256 = doc["sourceSessionSha256"].toString();
    if (next.sessionSha256.isNotEmpty() &&
        (next.sessionSha256.length() != 64 || !next.sessionSha256.containsOnly("0123456789abcdef")))
        return Result::fail("Invalid source session hash.");
    if (next.trackId.isEmpty() || next.trackName.isEmpty() || next.stage.isEmpty())
        return Result::fail("The print has no channel or stage.");
    result = std::move(next);
    return Result::ok();
}
std::vector<Print> history(const File &project, const String &trackId)
{
    std::vector<Print> entries;
    const auto root = project.getChildFile("Sources/Freezes");
    if (!root.isDirectory() || root.isSymbolicLink() || project.getChildFile("Sources").isSymbolicLink())
        return entries;
    for (auto &folder : root.findChildFiles(File::findDirectories, false))
    {
        Print entry;
        if (readReceipt(project, folder.getChildFile("Freeze.json"), entry).wasOk() &&
            (trackId.isEmpty() || entry.trackId == trackId))
            entries.push_back(std::move(entry));
    }
    std::sort(entries.begin(), entries.end(), [](const auto &a, const auto &b)
              { return a.created == b.created ? a.state.id > b.state.id : a.created > b.created; });
    return entries;
}
Result recoverSourceMix(const File &project, const Print &print, const File &newManifest)
{
    if (print.sessionSha256.isEmpty())
        return Result::fail("This older print has no captured source session.");
    if (newManifest.getParentDirectory() != project || !newManifest.hasFileExtension("undercut") ||
        newManifest.exists())
        return Result::fail("Choose a new session file in this project.");
    File main;
    if (auto r = resolveFile(project, print.state, false, main); r.failed())
        return r;
    const auto source = main.getSiblingFile("Source.undercutversion");
    TemporaryFile staged(newManifest);
    if (!source.existsAsFile() || source.isSymbolicLink() || !source.copyFileTo(staged.getFile()) ||
        SHA256(staged.getFile()).toHexString() != print.sessionSha256)
        return Result::fail("The captured source session is missing or has changed.");
    Session check;
    if (auto r = loadSession(staged.getFile(), check); r.failed())
        return r;
    auto owner = std::find_if(check.tracks.begin(), check.tracks.end(),
                              [&](const Track &t) { return t.id == print.trackId; });
    if (owner == check.tracks.end() || owner->freeze)
        return Result::fail("The snapshot has no editable source channel.");
    return publishNewFile(staged.getFile(), newManifest)
               ? Result::ok()
               : Result::fail("Could not publish a new source mix.");
}

Result readFrozenSibling(const Session& live, Session& frozen, const Cancel& cancel)
{
    const auto missing = Result::fail("No verified frozen arrangement was found for this project.");
    File liveFile, sibling;
    if (live.manifestName == "Session.undercut" ||
        projectMedia::resolvePath(live.folder, live.manifestName, liveFile).failed() ||
        projectMedia::resolvePath(live.folder, "Session.undercut", sibling).failed() ||
        !liveFile.existsAsFile() || !sibling.existsAsFile())
        return missing;

    Session candidate;
    if (auto r = loadSession(sibling, candidate); r.failed()) return r;
    if (candidate.tracks.size() != live.tracks.size()) return missing;
    auto authored = candidate;
    bool found = false;
    for (size_t i = 0; i < candidate.tracks.size(); ++i)
    {
        if (live.tracks[i].freeze || !candidate.tracks[i].freeze) continue;
        authored.tracks[i].freeze.reset();
        found = true;
    }
    if (!found || sessionSnapshotDigest(authored) != sessionSnapshotDigest(live)) return missing;

    const auto liveHash = SHA256(liveFile).toHexString();
    for (size_t i = 0; i < candidate.tracks.size(); ++i)
    {
        if (cancel && cancel()) return Result::fail("Frozen arrangement check canceled.");
        const auto& track = candidate.tracks[i];
        if (!track.freeze) continue;
        if (auto verified = verifyMedia(live.folder, *track.freeze, cancel); verified.failed()) return verified;
        if (live.tracks[i].freeze) continue;

        File main, captured;
        if (resolveFile(live.folder, *track.freeze, false, main).failed() ||
            projectMedia::resolvePath(live.folder, main.getSiblingFile("Source.undercutversion")
                .getRelativePathFrom(live.folder).replaceCharacter('\\', '/'), captured).failed() ||
            !captured.existsAsFile())
            return missing;
        Print entry;
        if (!prefixMatches(track) || readReceipt(live.folder, main.getSiblingFile("Freeze.json"), entry).failed() ||
            entry.trackId != track.id || entry.sessionSha256 != liveHash ||
            JSON::toString(encode(entry.state), true, 17) != JSON::toString(encode(*track.freeze), true, 17) ||
            SHA256(captured).toHexString() != liveHash)
            return missing;
        if (auto verified = checkSources(live.folder, *track.freeze, cancel); verified.failed()) return verified;
    }

    projectMedia::Audit media;
    if (auto verified = projectMedia::scan(candidate, media, cancel); verified.failed()) return verified;
    for (const auto& entry : media.entries)
        if (entry.current && entry.playback &&
            (entry.status == projectMedia::Status::missing || entry.status == projectMedia::Status::changed ||
             entry.status == projectMedia::Status::unsafe))
            return Result::fail("The frozen arrangement is missing required audio or its media changed.");
    frozen = std::move(candidate);
    return Result::ok();
}

Result addMutedPrint(Session &s, const Print &print, int &added)
{
    if (auto r = verifyMedia(s.folder, print.state); r.failed())
        return r;
    const ConductorMap clock(s);
    const double start = double(print.state.startFrame) / print.state.sampleRate,
                 end = start + double(print.state.frames) / print.state.sampleRate;
    Clip c;
    c.name = print.trackName + " - " + print.stage;
    c.file = print.state.mainFile;
    c.timeLocked = true;
    c.beat = clock.secondsToBeat(start);
    c.length = clock.secondsToBeat(end) - c.beat;
    if (!std::isfinite(c.length) || c.length <= 0 || c.beat + c.length > clock.barStart(maxProjectBars))
        return Result::fail("This print is longer than the project timeline supports.");
    const auto owner = std::find_if(s.tracks.begin(), s.tracks.end(),
                                   [&](const Track &track) { return track.id == print.trackId; });
    std::vector<Track> muted;
    muted.reserve(1 + print.state.outputs.size());
    auto append = [&](const String &name, Clip clip)
    {
        auto track = makeTrack("audio", name, int(s.tracks.size() + muted.size()));
        track.gain = 1;
        track.mute = true;
        if (owner != s.tracks.end())
            track.colour = owner->colour;
        track.clips.push_back(std::move(clip));
        muted.push_back(std::move(track));
    };
    append(print.trackName + " - print", c);
    for (const auto &output : print.state.outputs)
    {
        File file;
        if (auto r = resolveOutput(s.folder, print.state, output.bus, false, file); r.failed())
            return r;
        auto clip = c;
        const auto name = output.name.isNotEmpty() ? output.name : "Output " + String(output.bus);
        clip.name = print.trackName + " - " + name;
        clip.file = file.getRelativePathFrom(s.folder).replaceCharacter('\\', '/');
        append(clip.name + " - print", clip);
    }
    int newBars = clock.barsForEnd(c.beat + c.length);
    if (newBars > s.bars)
    {
        const auto song = timeline::bounds(s, false, clock), loop = timeline::bounds(s, true, clock);
        if (s.songEnd < 0)
            s.songEnd = song.getEnd();
        if (s.loopEnd < 0)
            s.loopEnd = loop.getEnd();
        s.bars = newBars;
    }
    added = int(s.tracks.size());
    s.tracks.reserve(s.tracks.size() + muted.size());
    for (auto &track : muted)
        s.tracks.push_back(std::move(track));
    return Result::ok();
}
} // namespace studio::freeze
