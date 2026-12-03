#include "Studio.h"
#include "ClipLevelsWindow.h"
#include "../Engine/ClipConsolidation.h"
#include "../Model/ClipGain.h"
#include "../Model/BeatMapping.h"

namespace studio
{
using namespace juce;
namespace
{
int trackIndex(const Session &s, const String &id)
{
    for (int i = 0; i < int(s.tracks.size()); ++i)
        if (s.tracks[size_t(i)].id == id && s.tracks[size_t(i)].type == "audio")
            return i;
    return -1;
}
int clipIndex(const Track &t, const String &id)
{
    for (int i = 0; i < int(t.clips.size()); ++i)
        if (t.clips[size_t(i)].id == id)
            return i;
    return -1;
}
} // namespace
void Studio::setupClipLevels()
{
    arrangement.onPrintClips = [this](auto operation, auto clips, auto done) {
        printClips(operation, std::move(clips), std::move(done));
    };
    arrangement.onClipGainEdit = [this](const String &tr, const std::vector<ClipGainEdit> &edits,
                                        ClipGainPhase phase) { return changeClipGain(tr, edits, phase); };
    arrangement.onCrossfadeClips =
        [this](const String &tr, const String &a, const String &b, double beats, FadeLaw law, bool move)
    { return crossfadeClips(tr, a, b, beats, law, move); };
    arrangement.onNormalizeClip = [this](const String &tr, const String &ci) { openClipLevels(tr, ci); };
    arrangement.onRenderClipGainSource =
        [this](const String &track, const String &clip, const File &dest, std::function<void(String)> done)
    {
        const int tr = trackIndex(session, track);
        const int ci = tr < 0 ? -1 : clipIndex(session.tracks[size_t(tr)], clip);
        if (ci < 0)
        {
            done("This clip has moved.");
            return;
        }
        auto snap = std::make_shared<Session>(clipLevels::timing(session));
        auto clean=session.tracks[size_t(tr)].clips[size_t(ci)];
        clean.gain.bypassed = true;
        if(gainSourceCancel)gainSourceCancel->store(true);
        gainSourceCancel=std::make_shared<std::atomic<bool>>(false);
        if(!gainSourceWorkers)gainSourceWorkers=std::make_unique<ThreadPool>(1);
        gainSourceWorkers->addJob(
            [snap, clean = std::move(clean), dest, done = std::move(done), cancel=gainSourceCancel]
            {
                auto r = clipLevels::print(*snap,clean,dest,[cancel]{return cancel->load();});
                MessageManager::callAsync([r, done] { done(r.getErrorMessage()); });
            });
    };
}

void Studio::printClips(clipBatch::Print operation, clipBatch::Selection selected, clipBatch::PrintComplete done)
{
    if (recording || exporting || startupAudioPreparing || audibleConductor || clipPrintCancel)
    {
        done(Result::fail("Finish the active audio job before printing clips."), {});
        return;
    }
    auto cancel = std::make_shared<std::atomic<bool>>(false);
    clipPrintCancel = cancel;
    auto batch = std::make_shared<clipConsolidation::Batch>(operation);
    notify(operation == clipBatch::Print::reverse ? juce::String::fromUTF8(u8"Reversing selected audio before track effects…")
                                                   : juce::String::fromUTF8(u8"Printing selected audio before track effects…"));
    if (!Thread::launch([safe = SafePointer<Studio>(this), batch, cancel, selected = std::move(selected),
                         snapshot = session, serial = editSerial, project = projectOpenRevision, done] {
            const auto result = batch->prepare(snapshot, selected, [cancel] { return cancel->load(); });
            MessageManager::callAsync([safe, batch, cancel, serial, project, result, done] {
                if (!safe) return;
                if (safe->clipPrintCancel == cancel) safe->clipPrintCancel.reset();
                if (safe->projectOpenRevision != project || safe->editSerial != serial || safe->recording || safe->exporting ||
                    safe->startupAudioPreparing || safe->audibleConductor || cancel->load())
                {
                    done(Result::fail("The arrangement changed while printing audio."), {});
                    return;
                }
                if (result.failed()) { done(result, {}); return; }
                safe->engine.capturePluginState(safe->session);
                Session next;
                clipBatch::Selection made;
                if (auto published = batch->publish(safe->session, next, made); published.failed())
                {
                    done(published, {});
                    return;
                }
                safe->commitClipBatch(std::move(next), false, [batch, done, made = std::move(made)](Result commit) {
                    if (commit.wasOk()) batch->keep();
                    done(commit, made);
                });
            });
        }))
    {
        clipPrintCancel.reset();
        done(Result::fail("Could not start printing audio."), {});
    }
}
Result Studio::changeClipGain(const String &id, const std::vector<ClipGainEdit> &edits, ClipGainPhase phase)
{
    const int t = trackIndex(session, id);
    if (t < 0 || edits.empty())
        return Result::fail("The audio clip is unavailable.");
    auto &track = session.tracks[size_t(t)];
    if (track.freeze)
        return Result::fail("Thaw the track to edit clip gain.");
    std::vector<String> ids;
    std::vector<std::pair<String, ClipGain>> states;
    std::vector<int> indices;
    bool changed = false;
    for (const auto &edit : edits)
    {
        const int i = clipIndex(track, edit.clipId);
        if (i < 0 || std::find(ids.begin(), ids.end(), edit.clipId) != ids.end())
            return Result::fail("The audio selection changed.");
        ids.push_back(edit.clipId);
        indices.push_back(i);
    }
    if (phase == ClipGainPhase::cancel)
        return engine.updateClipGains(session, id, ids);
    if (recording || exporting)
    {
        engine.updateClipGains(session, id, ids);
        return Result::fail("Finish recording or exporting before editing clip gain.");
    }
    for (size_t i = 0; i < edits.size(); ++i)
    {
        const auto &e = edits[i];
        const auto &clip = track.clips[size_t(indices[i])];
        if (!(clip.gain == e.before))
        {
            engine.updateClipGains(session, id, ids);
            return Result::fail("The clip gain changed. Review the current edit.");
        }
        changed |= !(clip.gain == e.after);
        states.emplace_back(e.clipId, e.after);
    }
    auto r = engine.previewClipGains(session, id, states);
    if (r.failed() || phase == ClipGainPhase::preview || !changed)
        return r;
    for (size_t i = 0; i < edits.size(); ++i)
        track.clips[size_t(indices[i])].gain = edits[i].after;
    checkpoint();
    undoStack.back().gainTrack = id;
    undoStack.back().gainClips = ids;
    ++warpEditRevision;
    arrangement.refresh();
    notify("Clip gain updated");
    return Result::ok();
}
bool Studio::undoClipGain(bool redo)
{
    auto &from = redo ? redoStack : undoStack;
    auto &to = redo ? undoStack : redoStack;
    if (from.empty() || from.back().gainTrack.isEmpty())
        return false;
    const auto &entry = from.back();
    const int t = trackIndex(session, entry.gainTrack), old = trackIndex(entry.snapshot, entry.gainTrack);
    if (t < 0 || old < 0)
        return false;
    if (entry.gainGeometry)
    {
        auto candidate = std::make_shared<Session>(session);
        candidate->tracks[size_t(t)].clips = entry.snapshot.tracks[size_t(old)].clips;
        candidate->bars = entry.snapshot.bars;
        const auto id = entry.gainTrack;
        const auto ids = entry.gainClips;
        const auto serial = editSerial;
        const auto revision = ++warpEditRevision;
        const auto project = sessionFile(session);
        auto safe = SafePointer<Studio>(this);
        auto guard = [safe, serial, revision, project]
        {
            return safe && !safe->recording && !safe->exporting && safe->editSerial == serial &&
                   safe->warpEditRevision == revision && sessionFile(safe->session) == project;
        };
        if (ids.empty())
            return false;
        engine.setElasticClipAsync(
            *candidate, id, ids.front(),
            [safe, candidate, id, ids, redo, guard](String issue)
            {
                if (!guard())
                    return;
                if (issue.isNotEmpty())
                {
                    safe->showProblem(issue);
                    return;
                }
                auto &stack = redo ? safe->redoStack : safe->undoStack;
                auto &target = redo ? safe->undoStack : safe->redoStack;
                const auto tr = trackIndex(safe->session, id);
                if (stack.empty() || tr < 0)
                    return;
                HistoryEntry inverse{safe->session, {}};
                inverse.gainTrack = id;
                inverse.gainClips = ids;
                inverse.gainGeometry = true;
                target.push_back(std::move(inverse));
                stack.pop_back();
                safe->session.tracks[size_t(tr)].clips = std::move(candidate->tracks[size_t(tr)].clips);
                safe->session.bars = candidate->bars;
                safe->lastEdit = safe->session;
                ++safe->editSerial;
                safe->dirty = true;
                safe->arrangement.refresh();
                safe->syncTimelineControls();
                safe->repaint();
                safe->notify(redo ? "Crossfade restored" : "Crossfade undone");
            },
            guard);
        return true;
    }
    std::vector<ClipGainEdit> edits;
    for (const auto &id : entry.gainClips)
    {
        const int a = clipIndex(session.tracks[size_t(t)], id),
                  b = clipIndex(entry.snapshot.tracks[size_t(old)], id);
        if (a < 0 || b < 0)
            return false;
        edits.push_back({id, session.tracks[size_t(t)].clips[size_t(a)].gain,
                         entry.snapshot.tracks[size_t(old)].clips[size_t(b)].gain});
    }
    std::vector<std::pair<String, ClipGain>> candidate;
    for (const auto &e : edits)
        candidate.emplace_back(e.clipId, e.after);
    if (auto r = engine.previewClipGains(session, entry.gainTrack, candidate); r.failed())
    {
        showProblem(r.getErrorMessage());
        return true;
    }
    HistoryEntry inverse{session, {}};
    inverse.gainTrack = entry.gainTrack;
    inverse.gainClips = entry.gainClips;
    for (const auto &e : edits)
        session.tracks[size_t(t)].clips[size_t(clipIndex(session.tracks[size_t(t)], e.clipId))].gain =
            e.after;
    to.push_back(std::move(inverse));
    from.pop_back();
    lastEdit = session;
    ++editSerial;
    dirty = true;
    arrangement.refresh();
    repaint();
    notify(redo ? "Clip gain restored" : "Clip gain undone");
    return true;
}
Result Studio::crossfadeClips(const String &id, const String &out, const String &in, double beats,
                              FadeLaw law, bool move)
{
    const int t = trackIndex(session, id);
    if (recording || exporting || t < 0 || session.tracks[size_t(t)].freeze)
        return Result::fail("Select two editable audio regions.");
    const auto &tr = session.tracks[size_t(t)];
    const auto a = clipIndex(tr, out), b = clipIndex(tr, in);
    if (a < 0 || b < 0)
        return Result::fail("Select both clip edges.");
    auto next = std::make_shared<Session>(session);
    if (auto r = clipGain::crossfade(*next, t, a, b, beats, law, move); r.failed())
        return r;
    const auto &changed = next->tracks[size_t(t)];
    bool geometry = false;
    std::vector<ClipGainEdit> updates;
    for (size_t i = 0; i < tr.clips.size(); ++i)
    {
        const auto &x = tr.clips[i];
        const auto &y = changed.clips[i];
        geometry |= x.beat != y.beat || x.length != y.length || x.offset != y.offset ||
                    x.elastic.viewStart != y.elastic.viewStart;
        if (!(x.gain == y.gain))
            updates.push_back({x.id, x.gain, y.gain});
    }
    if (!geometry)
        return changeClipGain(id, updates, ClipGainPhase::commit);
    const auto owner = sessionFile(session);
    const auto serial = editSerial;
    const auto revision = ++warpEditRevision;
    auto safe = SafePointer<Studio>(this);
    auto guard = [safe, owner, serial, revision]
    {
        return safe && !safe->recording && !safe->exporting && safe->editSerial == serial &&
               safe->warpEditRevision == revision && sessionFile(safe->session) == owner;
    };
    engine.setElasticClipAsync(
        *next, id, out,
        [safe, next, id, out, in, guard](String issue)
        {
            if (!guard())
                return;
            if (issue.isNotEmpty())
            {
                safe->showProblem(issue);
                return;
            }
            const int i = trackIndex(safe->session, id);
            if (i < 0)
                return;
            safe->session.tracks[size_t(i)].clips = std::move(next->tracks[size_t(i)].clips);
            safe->session.bars = next->bars;
            safe->checkpoint();
            safe->undoStack.back().gainTrack = id;
            safe->undoStack.back().gainClips = {out, in};
            safe->undoStack.back().gainGeometry = true;
            safe->arrangement.refresh();
            safe->syncTimelineControls();
            safe->notify("Crossfade applied");
        },
        guard);
    notify("Preparing the crossfade...");
    return Result::ok();
}
Result Studio::placeLevelTake(const lyria::Take& take)
{
    if(recording || exporting)return Result::fail("Finish recording or exporting before placing a take.");
    int channel=-1;if(auto r=lyria::place(session,take,engine.position(),-1,-1,channel);r.failed())return r;
    sync();arrangement.selectTrack(channel);select(channel);
    const auto& added=session.tracks[size_t(channel)];openClipLevels(added.id,added.clips.front().id);
    notify("Added "+take.brief.title+" for level matching");return Result::ok();
}
void Studio::openClipLevels(const String &id, const String &clip)
{
    int t = trackIndex(session, id), c = t < 0 ? -1 : clipIndex(session.tracks[size_t(t)], clip);
    if (c < 0 || recording || exporting || session.tracks[size_t(t)].freeze)
        return;
    const auto &original = session.tracks[size_t(t)].clips[size_t(c)];
    auto before = original.gain;
    const auto signature = clipLevels::recipe(session, original);
    const auto stamp = beatmap::sourceFingerprint(session, original);
    const auto owner = sessionFile(session);
    auto safe = SafePointer<Studio>(this);
    levelWindow = std::make_unique<ClipLevelsWindow>(
        session, t, c, engine.devices(), *this, [safe] { return safe && safe->beginClipPreview(); },
        [safe, id, clip, owner, before, signature, stamp](const ClipGain &proposed)
        {
            if (!safe || sessionFile(safe->session) != owner)
                return Result::fail("The project changed.");
            int t = trackIndex(safe->session, id),
                c = t < 0 ? -1 : clipIndex(safe->session.tracks[size_t(t)], clip);
            if (c < 0)
                return Result::fail("The clip moved.");
            const auto &target = safe->session.tracks[size_t(t)].clips[size_t(c)];
            if (clipLevels::recipe(safe->session, target) != signature ||
                beatmap::sourceFingerprint(safe->session, target) != stamp)
                return Result::fail("The clip or its source changed. Open Match levels again.");
            return safe->changeClipGain(id, {{clip, before, proposed}}, ClipGainPhase::commit);
        });
}
} // namespace studio
