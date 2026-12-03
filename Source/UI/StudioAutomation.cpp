#include "../Model/Automation.h"
#include "../Model/MidiBindings.h"
#include "../Model/SectionAutomation.h"
#include "../Model/Timeline.h"
#include "ParameterBrowser.h"
#include "PanAutomation.h"
#include "Studio.h"

namespace studio
{
using namespace juce;
namespace
{
class BrowserWindow final : public DocumentWindow
{
  public:
    BrowserWindow(std::unique_ptr<Component> browser, Component &parent)
        : DocumentWindow("Automation parameters", ui::bg, closeButton)
    {
        setUsingNativeTitleBar(true);
        setContentOwned(browser.release(), true);
        setResizable(true, false);
        setResizeLimits(440, 350, 1040, 900);
        centreAroundComponent(&parent, jmax(520, getWidth()), jmax(470, getHeight()));
        setVisible(true);
    }
    void closeButtonPressed() override
    {
        setVisible(false);
    }
};
} // namespace
StringArray Studio::pluginStates(const Session &s)
{
    StringArray values;
    for (auto &t : s.tracks)
    {
        values.add(t.instrumentPlugin.state);
        for (const auto *chain : {&t.inserts, &t.postFx})
            for (const auto &fx : *chain)
                values.add(fx.state);
    }
    for (const auto *chain : {&s.masterInserts, &s.masterPostFx})
        for (const auto &fx : *chain)
            values.add(fx.state);
    return values;
}
String Studio::channelId(int track) const
{
    return isPositiveAndBelow(track, (int)session.tracks.size()) ? session.tracks[(size_t)track].id
                                                                 : String{};
}
void Studio::refreshLane()
{
    const auto channel = channelId(active);
    const auto &lanes = automation::lanes(session, active);
    auto it = selectedLanes.try_emplace(channel, lanes.empty() ? String{} : lanes.front().id).first;
    auto &id = it->second;
    if (id.isNotEmpty() && !(active >= 0 && id == panAutomationUI::laneId) && !automation::findLane(session, active, id) &&
        !sendsUI::automationRoute(selected(), id))
        id = lanes.empty() ? String{} : lanes.front().id;
    arrangement.setAutomationTarget(active, id);
}
void Studio::selectLane(int track, const String &laneId, bool reveal)
{
    if (track < -1 || track >= (int)session.tracks.size())
        return;
    selectedLanes[channelId(track)] = laneId;
    if (track >= 0 && arrangement.selectedTrack() != track)
        arrangement.selectTrack(track);
    if (active != track)
        select(track);
    if (reveal)
    {
        if (mixerMode == MixerMode::expanded)
            setMixerMode(MixerMode::docked);
        automating = true;
        automation.active = true;
        automation.repaint();
        arrangement.setAutomationVisible(true);
    }
    refreshLane();
    if (reveal)
    {
        resized();
        repaint();
    }
}
ParameterLane *Studio::bindParameter(int track, int slot, const ParameterInfo &info, double beat,
                                     bool seedPoint)
{
    auto *device = automation::device(session, {track, slot});
    if (!device || bakedDevice(track, slot))
        return nullptr;
    auto &lanes = automation::lanes(session, track);
    auto it = std::find_if(lanes.begin(), lanes.end(),
                           [&](const auto &lane)
                           {
                               return lane.instanceId == device->instanceId &&
                                      (info.id.isNotEmpty() ? lane.parameterId == info.id
                                                            : lane.parameterId.isEmpty() &&
                                                                  lane.parameterIndex == info.index &&
                                                                  lane.parameterName == info.name);
                           });
    if (it != lanes.end())
        return &*it;
    ParameterLane lane;
    lane.instanceId = device->instanceId;
    lane.parameterId = info.id;
    lane.parameterIndex = info.index;
    lane.parameterName = info.name;
    lane.initialValue = info.value;
    lane.discrete = info.discrete;
    auto id = device->identifier;
    if (slot == -1 && id.isEmpty())
        id = session.tracks[(size_t)track].instrument;
    lane.deviceName = rack.deviceName(id);
    if (seedPoint)
    {
        automation::writePoint(lane, beat, info.value);
        if (info.discrete && !lane.points.empty())
            lane.points.back().interpolation = Interpolation::hold;
    }
    lanes.push_back(std::move(lane));
    return &lanes.back();
}
void Studio::removeDeviceLanes(const String &id)
{
    auto &lanes = automation::lanes(session, active);
    lanes.erase(std::remove_if(lanes.begin(), lanes.end(), [&](const auto &l) { return l.instanceId == id; }),
                lanes.end());
}
void Studio::browseParameters(int track, int slot)
{
    if(bakedDevice(track,slot)){notify("Thaw the track to edit a printed parameter.");return;}
    auto *target = automation::device(session, {track, slot});
    if (!target)
        return;
    auto params = engine.parameters(track, slot);
    if (params.empty())
    {
        showProblem("This device exposes no automatable parameters. Check that it is installed and loaded.");
        return;
    }
    const auto owner = channelId(track), instance = target->instanceId;
    auto safe = SafePointer<Studio>(this);
    auto resolve = [safe, owner, instance]() -> std::optional<automation::Address>
    { return safe ? automation::locate(safe->session, owner, instance) : std::nullopt; };
    String deviceName =
        rack.deviceName(target->identifier.isEmpty() && slot == -1 ? session.tracks[(size_t)track].instrument
                                                                   : target->identifier);
    auto browser = std::make_unique<ParameterBrowser>(
        deviceName, std::move(params),
        [safe, resolve](const String &id, float value)
        {
            if (auto d = resolve())
                return safe->engine.parameterText(d->track, d->slot, id, value);
            return String{};
        },
        [safe, resolve, instance](const String &id)
        {
            if (auto d = resolve())
            {
                for (const auto &lane : automation::lanes(safe->session, d->track))
                    if (lane.instanceId == instance && lane.parameterId == id)
                        return true;
            }
            return false;
        },
        [safe, resolve](ParameterInfo p)
        {
            if (!safe)
                return;
            if (auto d = resolve())
            {
                if (safe->bakedDevice(d->track,d->slot))
                {
                    safe->notify("This parameter belongs to a printed stage.");
                    if (safe->parameterPicker) safe->parameterPicker->setVisible(false);
                    return;
                }
                // A modeless picker may have been open while playback or an editor changed the control.
                for (const auto &current : safe->engine.parameters(d->track, d->slot))
                    if (current.id == p.id && current.index == p.index)
                    {
                        p = current;
                        break;
                    }
                const auto n = automation::lanes(safe->session, d->track).size();
                if (auto *lane = safe->bindParameter(d->track, d->slot, p, safe->engine.position(), true))
                {
                    auto id = lane->id;
                    if (automation::lanes(safe->session, d->track).size() != n)
                    {
                        safe->engine.setParameterLanes(safe->session);
                        safe->checkpoint();
                    }
                    safe->selectLane(d->track, id, true);
                    safe->rack.setTrack(safe->active);
                    safe->notify("Automation lane: " + p.name);
                }
            }
            else
                safe->notify("This device is no longer in the project.");
            if (safe->parameterPicker)
                safe->parameterPicker->setVisible(false);
        });
    parameterPicker = std::make_unique<BrowserWindow>(std::move(browser), *this);
}
void Studio::chooseAutomationTarget()
{
    const int track = active;
    const auto owner = channelId(track);
    PopupMenu menu;
    menu.addSectionHeader(track == -1 ? "Master automation"
                                      : session.tracks[(size_t)track].name + " automation");
    std::vector<std::function<void()>> actions;
    auto addAction = [&](PopupMenu &dst, String label, std::function<void()> action, bool checked = false, bool enabled = true)
    {
        actions.push_back(std::move(action));
        dst.addItem((int)actions.size(), label, enabled, checked);
    };
    if (track >= 0)
    {
        addAction(
            menu, "Track volume", [this, track] { selectLane(track, {}, true); },
            selectedLanes[owner].isEmpty());
        addAction(menu, "Track pan", [this, track] { selectLane(track, panAutomationUI::laneId, true); },
                  selectedLanes[owner] == panAutomationUI::laneId);
    }
    if (auto *t = selected())
        for (const auto &send : t->sends)
            if (auto *target = sendsUI::channel(session, send.targetId))
            {
                const auto label = "Send / " + target->name + " / ";
                const auto sendId = sendsUI::laneId(send.targetId), balanceId = sendsUI::balanceLaneId(send.targetId);
                addAction(menu, label + "Level", [this, track, sendId] { selectLane(track, sendId, true); },
                          selectedLanes[owner] == sendId);
                addAction(menu, label + "Balance", [this, track, balanceId] { selectLane(track, balanceId, true); },
                          selectedLanes[owner] == balanceId);
            }
    for (auto &l : automation::lanes(session, track))
    {
        auto id = l.id;
        addAction(
            menu, l.deviceName + " / " + l.parameterName, [this, track, id] { selectLane(track, id, true); },
            selectedLanes[owner] == id);
    }
    menu.addSeparator();
    menu.addSectionHeader("Add a parameter lane");
    auto addDevice = [&](int slot, String stage)
    {
        auto *d = automation::device(session, {track, slot});
        if (!d)
            return;
        const auto name = rack.deviceName(
            d->identifier.isEmpty() && slot == -1 ? session.tracks[(size_t)track].instrument : d->identifier);
        auto id = d->instanceId;
        addAction(menu, stage + " / " + name,
                  [this, owner, id]
                  {
                      if (auto a = automation::locate(session, owner, id))
                          browseParameters(a->track, a->slot);
                  }, false, !bakedDevice(track,slot));
    };
    if (track >= 0 && session.tracks[(size_t)track].type == "midi")
        addDevice(-1, "Instrument");
    for (bool post : {false, true})
    {
        auto &chain = effectChain(post);
        for (int i = 0; i < (int)chain.size(); ++i)
            addDevice(post ? postSlot(i) : i, (post ? "Post FX " : "Insert ") + String(i + 1));
    }
    if (auto *l = automation::findLane(session, track, selectedLanes[owner]))
    {
        auto id = l->id;
        menu.addSeparator();
        const auto device=l->instanceId;
        const auto address=automation::locate(session,owner,device);
        addAction(menu, "Remove this lane",
                  [this, track, id, owner, device]
                  {
                      auto current=automation::locate(session,owner,device);
                      if (!current || bakedDevice(current->track,current->slot)) return;
                      auto &lanes = automation::lanes(session, track);
                      lanes.erase(std::remove_if(lanes.begin(), lanes.end(),
                                                 [&](const auto &l) { return l.id == id; }),
                                  lanes.end());
                      engine.setParameterLanes(session);
                      checkpoint();
                      selectLane(track, lanes.empty() ? String() : lanes.front().id, true);
                      rack.setTrack(active);
                  }, false, address && !bakedDevice(track,address->slot));
    }
    const auto currentLane = selectedLanes[owner];
    if (auto *send = sendsUI::automationRoute(selected(), currentLane); send)
    {
        const bool balance = sendsUI::isBalanceLane(currentLane);
        const auto& points = balance ? send->balanceAutomation : send->automation;
        menu.addSeparator();
        addAction(menu, balance ? "Clear send balance automation" : "Clear send level automation",
                  [this, currentLane, balance]
                  {
                      if (auto *route = sendsUI::automationRoute(selected(), currentLane))
                      {
                          (balance ? route->balanceAutomation : route->automation).clear();
                          sync(false);
                      }
                  }, false, !points.empty());
    }
    if (auto *t = selected(); t && selectedLanes[owner] == panAutomationUI::laneId)
    {
        menu.addSeparator();
        addAction(menu, "Mirror pan in loop", [this] {
            if (recording || exporting || audibleConductor)
                return;
            if (auto *channel = selected())
            {
                const auto status = sectionAutomation::mirrorPan(*channel, timeline::bounds(session, true));
                if (status.failed())
                    notify(status.getErrorMessage());
                else
                {
                    sync(false);
                    notify("Mirrored pan in the loop.");
                }
            }
        }, false, !recording && !exporting && !audibleConductor && (!t->panAutomation.empty() || t->pan != 0.f));
        addAction(menu, "Clear pan automation", [this] {
            if (auto *channel = selected())
            {
                channel->panAutomation.clear();
                sync(false);
            }
        }, false, !t->panAutomation.empty());
    }
    menu.showMenuAsync(PopupMenu::Options().withTargetComponent(&arrangement).withMousePosition(),
                       [safe = SafePointer<Studio>(this), actions = std::move(actions), owner](int result)
                       {
                           if (safe && safe->channelId(safe->active) == owner &&
                               isPositiveAndBelow(result - 1, (int)actions.size()))
                               actions[(size_t)result - 1]();
                       });
}
void Studio::updateEditorBar()
{
    if (!editor)
        return;
    auto label = learnArmed ? String("Move a control") : touchedName;
    const auto held =
        std::count_if(gestures.begin(), gestures.end(), [](const auto &p) { return p.second.latched; });
    if (held)
        label = String((int)held) + (held == 1 ? " control latched" : " controls latched");
    editor->setAutomationState(learnArmed, writeArmed, writeMode == AutomationWriteMode::latch, label);
}
void Studio::updateWriteMode()
{
    engine.setAutomationWriteMode(writeArmed ? writeMode : AutomationWriteMode::read);
    updateEditorBar();
}
void Studio::commitWritePass()
{
    gestures.clear();
    if (!writeDirty)
        return;
    engine.setParameterLanes(session);
    engine.capturePluginState(session);
    editorBaseline = pluginStates(session);
    if (writeUndoStart)
    {
        // Other editors can change a track, region or mixer while a latch is rolling. Undo
        // replaces this pass's lanes and device state in the current project, keeping those edits.
        auto before = session;
        auto priorAddress = automation::locate(*writeUndoStart, watchedTrack, watchedDevice);
        auto currentAddress = automation::locate(before, watchedTrack, watchedDevice);
        if (priorAddress && currentAddress)
        {
            auto &lanes = automation::lanes(before, currentAddress->track);
            for (const auto &id : writtenLaneIds)
            {
                auto found =
                    std::find_if(lanes.begin(), lanes.end(), [&](const auto &l) { return l.id == id; });
                auto *previous = automation::findLane(*writeUndoStart, priorAddress->track, id);
                if (found != lanes.end())
                {
                    if (previous)
                        *found = *previous;
                    else
                        lanes.erase(found);
                }
            }
            const auto *prior = automation::device(*writeUndoStart, *priorAddress);
            auto restore = [&](PluginSlot &slot)
            {
                if (slot.instanceId == watchedDevice)
                    slot.state = prior->state;
            };
            const int track = currentAddress->track;
            if (track >= 0)
                restore(before.tracks[(size_t)track].instrumentPlugin);
            for (auto &slot : track < 0 ? before.masterInserts : before.tracks[(size_t)track].inserts)
                restore(slot);
            for (auto &slot : track < 0 ? before.masterPostFx : before.tracks[(size_t)track].postFx)
                restore(slot);
        }
        lastEdit = std::move(before);
    }
    writtenLaneIds.clear();
    writeUndoStart.reset();
    checkpoint();
    writeDirty = false;
    rack.setTrack(active);
}
void Studio::finishWritePass()
{
    // Saving while rolling prints the current endpoint into the saved session. The open
    // pass keeps its manual controls and its original undo snapshot until transport punch-out.
    if (!engine.playing())
        commitWritePass();
}
void Studio::controllerBar(bool populate)
{
    if (!editor)
        return;
    const auto a = automation::locate(session, watchedTrack, watchedDevice);
    const auto *device = a ? automation::device(session, *a) : nullptr;
    if (!device)
        return;
    String status = learningController ? "Move a plug-in control" : "MIDI controller";
    bool mapped = false;
    StringArray names;
    Array<int> ids;
    for (const auto &p : controllerParams)
    {
        if (!populate && p.index != selectedControllerParam)
            continue;
        auto it = std::find_if(device->midiBindings.begin(), device->midiBindings.end(),
                               [&](const auto &b) { return midiMap::matches(b, p.id, p.index, p.name); });
        String label = p.groupName.isEmpty() ? p.name : p.groupName + " / " + p.name;
        if (it != device->midiBindings.end())
        {
            const auto channel = "Ch " + String(it->channel) + juce::String::fromUTF8(u8" · CC ") + String(it->cc);
            if (populate)
                label += "   (" + channel + ")";
            if (p.index == selectedControllerParam)
            {
                status = channel;
                mapped = true;
            }
        }
        if (populate)
        {
            names.add(label);
            ids.add(p.index);
        }
    }
    if (learningController && selectedControllerParam >= 0)
        status = "Move a MIDI knob";
    else if (selectedControllerParam >= 0 && !mapped)
        status = "Unassigned";
    if (controllerNotice.isNotEmpty() && !learningController)
        status = controllerNotice;
    if (populate)
        editor->setControllerTargets(names, ids);
    editor->setControllerState(selectedControllerParam, learningController, mapped, status);
}
void Studio::pickControllerTarget(int index)
{
    if (selectedControllerParam == index)
        return;
    selectedControllerParam = index;
    controllerNotice.clear();
    if (learningController && index >= 0)
        engine.beginControllerLearn();
    controllerBar(false);
}
void Studio::pollControllerLearn()
{
    const auto revision = engine.controllerRevision();
    if (lastControllerRevision != revision)
    {
        lastControllerRevision = revision;
        dirty = true;
        repaint(footer);
    }
    if (!editor || !learningController || selectedControllerParam < 0)
        return;
    const auto cc = engine.learnedController();
    if (!cc)
        return;
    auto a = automation::locate(session, watchedTrack, watchedDevice);
    auto p = std::find_if(controllerParams.begin(), controllerParams.end(),
                          [&](const auto &option) { return option.index == selectedControllerParam; });
    if (a && p != controllerParams.end())
    {
        const auto result = engine.assignController(session, a->track, a->slot, *p, cc->channel, cc->cc);
        if (result.wasOk())
        {
            checkpoint();
            notify("Mapped " + p->name + " to Ch " + String(cc->channel) + " CC " + String(cc->cc));
        }
        else
        {
            controllerNotice = "Ch " + String(cc->channel) + " CC " + String(cc->cc) + " unavailable";
            notify(result.getErrorMessage());
        }
    }
    learningController = false;
    engine.cancelControllerLearn();
    controllerBar(true);
}
void Studio::captureTouches()
{
    pollControllerLearn();
    if (!editor)
        return;
    const auto addr = automation::locate(session, watchedTrack, watchedDevice);
    const auto events = engine.drainParameterTouches();
    if (!addr)
        return;
    const bool playing = engine.playing();
    const double now = Time::getMillisecondCounterHiRes();
    const auto clamp = [&](double beat) { return jlimit(0., 4. * session.bars, beat); };
    bool changed = false, readChanged = false, barChanged = false;
    auto mark = [&]
    {
        if (!writeDirty)
            writeUndoStart = lastEdit;
        writeDirty = dirty = changed = true;
    };
    auto extend = [&](TouchGesture &g, double to)
    {
        if (!g.rolling || g.lane.isEmpty())
            return;
        if (auto *lane = automation::findLane(session, addr->track, g.lane))
        {
            const double at = std::max(g.punch.start, clamp(to));
            if (at == g.lastBeat)
                return;
            g.punch.write(*lane, at);
            g.lastBeat = at;
            dirty = changed = true;
        }
    };
    for (const auto &e : events)
    {
        if (e.track != addr->track || e.slot != addr->slot)
            continue;
        if (e.passEnd)
        {
            for (auto &pair : gestures)
                extend(pair.second, e.beat);
            commitWritePass();
            readChanged = false;
            barChanged = true;
            continue;
        }
        const auto &p = e.parameter;
        const auto token = p.id.isNotEmpty() ? p.id : String(p.index);
        auto it = gestures.find(token);
        const double beat = clamp(e.beat);
        if (e.gestureStart)
        {
            if (!writeArmed && !learnArmed)
                continue;
            auto &g = gestures[token];
            if (g.latched && !g.punch.moves.empty())
                g.punch.move(beat, g.punch.moves.back().value);
            g.down = true;
            g.startBeat = beat;
            g.startValue = p.value;
            continue;
        }
        if (e.gestureEnd)
        {
            if (it == gestures.end())
                continue;
            auto &g = it->second;
            g.down = false;
            if (!e.hardware && g.rolling && !g.punch.moves.empty() &&
                std::abs(g.punch.moves.back().value - p.value) > 1.e-6f)
            {
                g.punch.move(beat, p.value);
                g.lastBeat = -1;
            }
            if (writeArmed && e.rolling && g.rolling && !g.lane.isEmpty() &&
                writeMode == AutomationWriteMode::latch)
            {
                g.latched = true;
                extend(g, beat);
                barChanged = true;
            }
            else
            {
                extend(g, beat);
                readChanged |= !g.lane.isEmpty();
                gestures.erase(it);
                if (!e.rolling && writeDirty && gestures.empty())
                {
                    commitWritePass();
                    readChanged = false;
                }
            }
            continue;
        }
        if (!e.hardware && (!learningController || selectedControllerParam < 0))
            pickControllerTarget(p.index);
        touchedName = p.name;
        barChanged = true;
        if (!writeArmed && !learnArmed)
            continue;
        // Host preset/program recall can emit a burst of value notifications. Only edit gestures
        // take ownership of a rolling write; stopped edits and Learn still accept a single value.
        if (writeArmed && e.rolling && (it == gestures.end() || (!it->second.down && !it->second.latched)))
            continue;
        auto &g = gestures[token];
        auto start = p;
        if (g.down)
            start.value = g.startValue;
        const auto before = automation::lanes(session, addr->track).size();
        auto *lane = bindParameter(addr->track, addr->slot, start, beat, false);
        if (!lane)
            continue;
        const bool fresh = before != automation::lanes(session, addr->track).size();
        const auto laneId = lane->id;
        if (writeArmed || fresh)
        {
            mark();
            writtenLaneIds.addIfNotAlreadyThere(laneId);
            if (writeArmed && e.rolling)
            {
                if (g.punch.moves.empty())
                    g.punch.begin(*lane, g.down ? std::min(g.startBeat, beat) : beat, start.value,
                                  p.discrete || e.hardware);
                g.rolling = true;
                g.punch.move(beat, p.value);
                g.punch.write(*lane, beat);
                g.lastBeat = beat;
                // Until release the processor follows the actual knob. Keep its original read
                // trajectory in the graph so Touch returns immediately even between UI ticks.
            }
            else
            {
                const auto count = lane->points.size();
                automation::writePoint(*lane, beat, p.value);
                if (p.discrete && lane->points.size() > count)
                {
                    const double at = std::round(beat * 960.) / 960.;
                    auto point = std::lower_bound(lane->points.begin(), lane->points.end(), at,
                                                  [](const Point &a, double b) { return a.beat < b; });
                    if (point != lane->points.end())
                        point->interpolation = Interpolation::hold;
                }
                lane->enabled = true;
                readChanged = true;
            }
            g.lane = laneId;
            g.lastChangeMs = now;
            lastTouchMs = now;
        }
        if (fresh || learnArmed || selectedLanes[watchedTrack] != laneId)
            selectLane(addr->track, laneId, true);
        if (learnArmed)
        {
            learnArmed = false;
            notify("Linked " + lane->deviceName + " / " + p.name);
        }
    }
    if (playing)
        for (auto &pair : gestures)
            if (pair.second.rolling && (pair.second.down || pair.second.latched))
                extend(pair.second, engine.watchedPosition());
    if (readChanged)
        engine.setParameterLanes(session);
    if (writeDirty && !playing &&
        (previousRun ||
         (now - lastTouchMs > 700. &&
          std::none_of(gestures.begin(), gestures.end(), [](const auto &pair) { return pair.second.down; }))))
        commitWritePass();
    previousRun = playing;
    if (changed)
    {
        arrangement.repaint();
        repaint(footer);
    }
    if (barChanged || !events.empty())
        updateEditorBar();
}
void Studio::openEditor(int slot)
{
    openEditor(active,slot);
}
void Studio::openEditor(int track, int slot)
{
    if(bakedDevice(track,slot)){notify("Thaw the track to open this printed device.");return;}
    closeEditor();
    auto *device = automation::device(session, {track, slot});
    if (!device)
        return;
    auto instance = engine.createEditor(track, slot);
    if (!instance)
    {
        showProblem(
            "The device editor is unavailable. Scan its VST3 folder in settings and reopen the editor.");
        return;
    }
    auto title = instance->getAudioProcessor()->getName();
    engine.capturePluginState(session);
    editorBaseline = pluginStates(session);
    watchedTrack = channelId(track);
    watchedDevice = device->instanceId;
    touchedName.clear();
    const auto safe = SafePointer<Studio>(this);
    const auto id = watchedDevice;
    DeviceWindow::Actions a;
    if (engine.acceptsSidechain(track,slot))
    {
        a.keySource = "Internal";
        for (const auto& t : session.tracks)
            if (t.id == device->sidechainTrackId) { a.keySource = t.name; break; }
        a.chooseKey = [safe, owner = watchedTrack, id](Component& anchor)
        {
            if (safe)
                if (auto address = automation::locate(safe->session, owner, id))
                    safe->sidechainMenu(address->track, address->slot, anchor);
        };
    }
    a.close = [safe, id]
    {
        MessageManager::callAsync(
            [safe, id]
            {
                if (safe && safe->watchedDevice == id)
                    safe->closeEditor();
            });
    };
    a.presets = [safe]
    {
        if (safe)
            safe->devicePresets();
    };
    a.browse = [safe]
    {
        if (safe)
            if (auto d = automation::locate(safe->session, safe->watchedTrack, safe->watchedDevice))
                safe->browseParameters(d->track, d->slot);
    };
    a.learn = [safe]
    {
        if (!safe)
            return;
        safe->captureTouches();
        safe->engine.endParameterWritePass();
        safe->captureTouches();
        safe->commitWritePass();
        safe->learnArmed = !safe->learnArmed;
        safe->writeArmed = false;
        safe->updateWriteMode();
    };
    a.write = [safe]
    {
        if (!safe)
            return;
        safe->captureTouches();
        safe->engine.endParameterWritePass();
        safe->captureTouches();
        safe->commitWritePass();
        safe->writeArmed = !safe->writeArmed;
        safe->learnArmed = false;
        safe->updateWriteMode();
    };
    a.latch = [safe](bool latch)
    {
        if (!safe)
            return;
        safe->captureTouches();
        safe->engine.endParameterWritePass();
        safe->captureTouches();
        safe->commitWritePass();
        safe->writeMode = latch ? AutomationWriteMode::latch : AutomationWriteMode::touch;
        safe->updateWriteMode();
    };
    a.selectMidiTarget = [safe](int index)
    {
        if (safe)
            safe->pickControllerTarget(index);
    };
    a.learnCC = [safe]
    {
        if (!safe)
            return;
        safe->captureTouches();
        safe->controllerNotice.clear();
        safe->learningController = !safe->learningController;
        if (safe->learningController && safe->selectedControllerParam >= 0)
            safe->engine.beginControllerLearn();
        else
            safe->engine.cancelControllerLearn();
        safe->controllerBar(false);
    };
    a.unmap = [safe]
    {
        if (!safe)
            return;
        auto loc = automation::locate(safe->session, safe->watchedTrack, safe->watchedDevice);
        if (!loc)
            return;
        for (const auto &p : safe->controllerParams)
            if (p.index == safe->selectedControllerParam)
            {
                safe->captureTouches();
                safe->engine.endParameterWritePass();
                safe->captureTouches();
                if (safe->engine.removeController(safe->session, loc->track, loc->slot, p))
                    safe->checkpoint();
                break;
            }
        safe->controllerBar(true);
    };
    editor = std::make_unique<DeviceWindow>(title, std::move(instance), std::move(a));
    engine.watchParameters(track, slot);
    controllerParams = engine.parameters(track, slot);
    selectedControllerParam = -1;
    for (const auto &p : controllerParams)
    {
        if (std::any_of(device->midiBindings.begin(), device->midiBindings.end(),
                        [&](const auto &b) { return midiMap::matches(b, p.id, p.index, p.name); }))
        {
            selectedControllerParam = p.index;
            break;
        }
    }
    controllerBar(true);
    updateEditorBar();
}
void Studio::closeEditor()
{
    if (!editor)
        return;
    captureTouches();
    engine.endParameterWritePass();
    captureTouches();
    commitWritePass();
    engine.clearParameterWatch();
    learningController = false;
    controllerNotice.clear();
    selectedControllerParam = -1;
    controllerParams.clear();
    editor.reset();
    learnArmed = false;
    writeArmed = false;
    touchedName.clear();
    watchedDevice.clear();
    watchedTrack.clear();
    engine.capturePluginState(session);
    if (pluginStates(session) != editorBaseline)
        checkpoint();
    editorBaseline.clear();
}
} // namespace studio
