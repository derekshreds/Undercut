#include "Studio.h"
#include "../Model/Automation.h"
#include "FreezeControls.h"
#include "FreezeHistoryWindow.h"
#include "../Model/FreezeHistory.h"
#include "../Model/Conductor.h"
#include "../Model/InstrumentOutputs.h"

namespace studio
{
using namespace juce;
namespace
{
int channelIndex(const Session &s, const String &id)
{
    for (int i = 0; i < int(s.tracks.size()); ++i)
        if (s.tracks[size_t(i)].id == id)
            return i;
    return -1;
}
} // namespace
bool Studio::bakedDevice(int track, int slot) const
{
    if (!isPositiveAndBelow(track, int(session.tracks.size())))
        return false;
    const auto &channel = session.tracks[size_t(track)];
    const bool printing =
        channel.id == freezeInProgress && (slot == -1 || (slot >= 0 && slot < printingInsertCount));
    return printing || freeze::ownsSlot(channel, slot);
}
void Studio::freezeFeedback()
{
    const int track = channelIndex(session, freezeInProgress);
    const auto progress = track < 0 ? -1. : engine.freezeProgress();
    arrangement.setFreezeProgress(track, progress);
    mixer.setFreezeProgress(track, progress);
    rack.setFreezeProgress(track, progress);
}
void Studio::stopFreezing()
{
    ++freezeGeneration;
    freezeQueue.clear();
    freezeInProgress.clear();
    engine.cancelFreeze();
    freezeFeedback();
}
void Studio::freezeAction(int track, int prefix, FreezeAction action)
{
    if (!isPositiveAndBelow(track, int(session.tracks.size())))
        return;
    auto &channel = session.tracks[size_t(track)];
    if (!freezeui::eligible(channel))
        return;
    if (action == FreezeAction::cancel)
    {
        stopFreezing();
        notify("Freeze canceled");
        return;
    }
    if (action == FreezeAction::history)
    {
        openFreezeHistory(channel.id);
        return;
    }
    if (action == FreezeAction::reveal && channel.freeze)
    {
        File file;
        if (auto r = freeze::resolveFile(session.folder, *channel.freeze, false, file); r.wasOk())
            file.getParentDirectory().revealToUser();
        return;
    }
    if (recording || exporting)
        return;
    if (action == FreezeAction::thaw)
    {
        if (!channel.freeze)
            return;
        auto candidate = session;
        if (auto valid = freeze::thaw(candidate, track); valid.failed())
        {
            showProblem(valid.getErrorMessage());
            return;
        }
        installTrackState(std::move(candidate), track, false);
        return;
    }
    if (action == FreezeAction::keepAudio)
    {
        if (!channel.freeze)
            return;
        freeze::Print print;
        print.state = *channel.freeze;
        print.trackName = channel.name;
        print.trackId = channel.id;
        print.stage = freezeui::boundary(channel);
        keepFreezePrint(print);
        return;
    }
    if (action == FreezeAction::refresh)
    {
        if (!channel.freeze)
            return;
        prefix = int(channel.freeze->insertIds.size());
    }
    if (prefix < 0 || prefix > int(channel.inserts.size()))
        return;
    if (channel.id == freezeInProgress)
    {
        notify("This track is already printing");
        return;
    }
    auto exists = std::find_if(freezeQueue.begin(), freezeQueue.end(),
                               [&](const auto &q) { return q.first == channel.id; });
    if (exists != freezeQueue.end())
        exists->second = prefix;
    else
        freezeQueue.emplace_back(channel.id, prefix);
    if (freezeInProgress.isEmpty())
        nextFreeze();
    else
        notify(channel.name + " queued for freeze");
}
void Studio::nextFreeze()
{
    if (freezeInProgress.isNotEmpty() || freezeQueue.empty())
        return;
    if (recording || exporting)
    {
        freezeQueue.clear();
        return;
    }
    const auto id = freezeQueue.front().first;
    const int prefix = freezeQueue.front().second;
    freezeQueue.pop_front();
    const int track = channelIndex(session, id);
    if (track < 0 || !freezeui::eligible(session.tracks[size_t(track)]) ||
        prefix > int(session.tracks[size_t(track)].inserts.size()))
    {
        MessageManager::callAsync(
            [safe = SafePointer<Studio>(this)]
            {
                if (safe)
                    safe->nextFreeze();
            });
        return;
    }
    const auto address = automation::locate(session, watchedTrack, watchedDevice);
    if (editor && address && address->track == track &&
        (address->slot == -1 || (address->slot >= 0 && address->slot < prefix)))
        closeEditor();
    engine.capturePluginState(session);
    auto &channel = session.tracks[size_t(track)];
    const auto prior = channel.freeze ? channel.freeze->id : String{};
    const auto generation = ++freezeGeneration;
    freezeInProgress = id;
    printingInsertCount = prefix;
    freezeFeedback();
    notify("Freezing " + channel.name + juce::String::fromUTF8(u8"…"));
    auto *device = engine.devices().getCurrentAudioDevice();
    const auto rate = device && device->getCurrentSampleRate() > 0 ? device->getCurrentSampleRate()
                                                                   : double(session.renderRate);
    const auto tail =
        session.freezeTailSeconds < 0 ? std::max(3., session.exportTailSeconds) : session.freezeTailSeconds;
    engine.freezeTrackAsync(
        session, id, prefix, rate, tail,
        [safe = SafePointer<Studio>(this), id, prefix, prior, generation,
         owner = sessionFile(session)](Result result, TrackFreeze print)
        {
            if (!safe || safe->freezeGeneration != generation)
                return;
            safe->freezeInProgress.clear();
            safe->freezeFeedback();
            if (result.failed())
                safe->notify(result.getErrorMessage());
            else if (owner == sessionFile(safe->session))
            {
                const int index = channelIndex(safe->session, id);
                if (index < 0 || safe->recording || safe->exporting)
                    safe->notify("The completed audio is available in freeze history.");
                else
                {
                    const auto &current = safe->session.tracks[size_t(index)];
                    if ((current.freeze ? current.freeze->id : String{}) != prior ||
                        freeze::fingerprint(safe->session, index, prefix) != print.sourceFingerprint)
                        safe->notify(
                            "The source changed while printing. The retained version is in freeze history.");
                    else
                    {
                        auto candidate = safe->session;
                        candidate.tracks[size_t(index)].freeze = std::move(print);
                        safe->installTrackState(std::move(candidate), index, true);
                    }
                }
            }
            safe->nextFreeze();
        });
}
void Studio::installTrackState(Session candidate, int track, bool freezing)
{
    auto &target = candidate.tracks[size_t(track)];
    if (freezing)
    {
        if (auto valid = freeze::validate(target); valid.failed())
        {
            showProblem(valid.getErrorMessage());
            return;
        }
        target.armed = false;
    }
    // Keep current mixer/plug-in state, including a still-open downstream editor.
    engine.capturePluginState(session);
    const auto openOwner = watchedTrack, openInstance = watchedDevice;
    const auto bounds = editor ? editor->getBounds() : Rectangle<int>{};
    auto reopen = [&]
    {
        if (editor || openInstance.isEmpty())
            return;
        if (auto addr = automation::locate(session, openOwner, openInstance);
            addr && !bakedDevice(addr->track, addr->slot))
        {
            openEditor(addr->track, addr->slot);
            if (editor && !bounds.isEmpty())
                editor->setBoundsConstrained(bounds);
        }
    };
    const auto watched = automation::locate(session, watchedTrack, watchedDevice);
    if (editor && freezing && watched && watched->track == track && freeze::ownsSlot(target, watched->slot))
        closeEditor();
    auto next = session;
    if (freezing)
    {
        // A moving automation lane may have changed the live knob since the request.
        // Preserve the authored starting state that actually produced this print.
        auto &restored = next.tracks[size_t(track)];
        if (restored.type == "midi")
            restored.instrumentPlugin.state = target.instrumentPlugin.state;
        for (size_t i = 0; i < target.freeze->insertIds.size(); ++i)
            restored.inserts[i].state = target.inserts[i].state;
    }
    next.tracks[size_t(track)].freeze = target.freeze;
    next.tracks[size_t(track)].armed = target.armed;
    if (!freezing || engine.installFreeze(next, target.id).failed())
    {
        closeEditor();
        engine.capturePluginState(session);
        const auto bakedTrack = next.tracks[size_t(track)];
        next = session;
        if (freezing)
        {
            if (bakedTrack.type == "midi")
                next.tracks[size_t(track)].instrumentPlugin.state = bakedTrack.instrumentPlugin.state;
            for (size_t i = 0; i < target.freeze->insertIds.size(); ++i)
                next.tracks[size_t(track)].inserts[i].state = bakedTrack.inserts[i].state;
        }
        next.tracks[size_t(track)].freeze = target.freeze;
        next.tracks[size_t(track)].armed = target.armed;
        auto error = engine.setSession(next, true, true);
        if (error.isNotEmpty())
        {
            reopen();
            showProblem(error);
            return;
        }
    }
    session = std::move(next);
    sync(false);
    reopen();
    notify(freezing ? "Freeze applied to " + session.tracks[size_t(track)].name
                    : "Live processing restored on " + session.tracks[size_t(track)].name);
}
void Studio::keepFreezePrint(const freeze::Print &print)
{
    if (recording || exporting)
        return;
    int added = -1;
    if (auto r = freeze::addMutedPrint(session, print, added); r.failed())
    {
        showProblem(r.getErrorMessage());
        return;
    }
    sync();
    arrangement.selectTrack(added);
    select(added);
    notify(print.state.outputs.empty() ? "Added muted print on a new audio track."
                                      : "Added Main and auxiliary prints as aligned muted audio tracks.");
}
void Studio::openFreezeHistory(const String &id)
{
    const auto owner = sessionFile(session);
    const auto folder = session.folder;
    const auto request = ++freezeHistoryRevision;
    Thread::launch(
        [safe = SafePointer<Studio>(this), id, owner, folder, request]
        {
            auto prints = freeze::history(folder, id);
            MessageManager::callAsync(
                [safe, id, owner, request, prints = std::move(prints)]() mutable
                {
                    if (!safe || request != safe->freezeHistoryRevision ||
                        sessionFile(safe->session) != owner)
                        return;
                    const int i = channelIndex(safe->session, id);
                    if (i < 0)
                        return;
                    const auto &c = safe->session.tracks[size_t(i)];
                    FreezeHistoryWindow::Actions actions;
                    actions.activate = [safe, id, owner](const freeze::Print &p)
                    {
                        if (!safe || safe->recording || safe->exporting ||
                            sessionFile(safe->session) != owner)
                            return;
                        const int t = channelIndex(safe->session, id);
                        if (t < 0)
                            return;
                        if (auto r = freeze::verifyMedia(safe->session.folder, p.state); r.failed())
                        {
                            safe->showProblem(r.getErrorMessage());
                            return;
                        }
                        auto next = safe->session;
                        next.tracks[size_t(t)].freeze = p.state;
                        if (auto layout = instrumentOutputs::validate(next); layout.failed())
                        {
                            safe->showProblem("This print does not cover the current output layout. "
                                              + layout.getErrorMessage());
                            return;
                        }
                        safe->installTrackState(std::move(next), t, true);
                        if (safe->freezeHistoryWindow)
                            safe->freezeHistoryWindow->setVisible(false);
                    };
                    actions.keep = [safe, owner](const freeze::Print &p)
                    {
                        if (safe && sessionFile(safe->session) == owner)
                            safe->keepFreezePrint(p);
                    };
                    actions.recover = [safe, owner](const freeze::Print &p)
                    {
                        if (!safe || sessionFile(safe->session) != owner)
                            return;
                        const auto project = owner.getParentDirectory();
                        const auto name = File::createLegalFileName(p.trackName + " - freeze source");
                        const auto file = project.getNonexistentChildFile(name, ".undercut");
                        if (auto r = freeze::recoverSourceMix(project, p, file); r.failed())
                        {
                            safe->showProblem(r.getErrorMessage());
                            return;
                        }
                        safe->notify("Saved editable source mix to " + file.getFileName());
                    };
                    actions.reveal = [safe, owner](const freeze::Print &p)
                    {
                        if (safe && sessionFile(safe->session) == owner)
                        {
                            File f;
                            if (freeze::resolveFile(safe->session.folder, p.state, false, f).wasOk())
                                f.getParentDirectory().revealToUser();
                        }
                    };
                    actions.compare = [safe, owner](const freeze::Print &a, const freeze::Print &b, int bus)
                    {
                        if (!safe || sessionFile(safe->session) != owner)
                            return;
                        auto resolve = [safe, bus](const freeze::Print &print, File &audio)
                        {
                            const auto &folder = safe->session.folder;
                            return bus == 0 ? freeze::resolveFile(folder, print.state, false, audio)
                                            : freeze::resolveOutput(folder, print.state, bus, false, audio);
                        };
                        File x, y;
                        auto resolved = resolve(a, x);
                        if (resolved.wasOk())
                            resolved = resolve(b, y);
                        if (resolved.failed())
                        {
                            safe->showProblem(resolved.getErrorMessage());
                            return;
                        }
                        safe->openReference(x, y);
                    };
                    safe->freezeHistoryWindow = std::make_unique<FreezeHistoryWindow>(
                        c.name, std::move(prints), c.freeze ? c.freeze->id : String{}, std::move(actions),
                        *safe);
                });
        });
}
} // namespace studio
