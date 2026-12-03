#include "../Model/Automation.h"
#include "../Model/Timeline.h"
#include "ProductionNotesWindow.h"
#include "PanAutomation.h"
#include "Studio.h"
#include <algorithm>

namespace studio
{
using namespace juce;
namespace
{
struct BorrowedTransport
{
    bool active = false, wasPlaying = false, layers = false;
    productionNotes::Chapter chapter;
    uint64_t revision = 0;
    double position = 0;
    File project;
};
int channelFor(const Session &s, const String &id)
{
    for (size_t i = 0; i < s.tracks.size(); ++i)
        if (s.tracks[i].id == id)
            return int(i);
    return -1;
}
Result chapterMix(const Session &current, Session &audible, const productionNotes::Chapter &c, bool layers)
{
    if (c.beats.isEmpty())
        return Result::fail("This chapter is outside the current arrangement.");
    if (layers)
    {
        if (c.tracks.isEmpty())
            return Result::fail("This chapter has no featured layers.");
        for (auto &id : c.tracks)
            if (channelFor(current, id) < 0)
                return Result::fail("A featured layer was removed from this version.");
        for (auto &track : audible.tracks)
        {
            track.solo = c.tracks.contains(track.id);
            if (track.solo)
                track.mute = false;
        }
    }
    audible.loopStart = c.beats.getStart();
    audible.loopEnd = c.beats.getEnd();
    audible.loopEnabled = true;
    return Result::ok();
}

} // namespace
void Studio::showProductionNotes()
{
    if (!productionNotesWindow)
    {
        productionNotes::Guide guide;
        const auto guideFile = productionNotes::file(session);
        if (!guideFile.exists() && !guideFile.isSymbolicLink() && !guideFile.getParentDirectory().isSymbolicLink())
            guide.name = session.name;
        else if (auto r = productionNotes::read(session, guide); r.failed())
        {
            showProblem(r.getErrorMessage());
            return;
        }
        const auto borrowed = std::make_shared<BorrowedTransport>();
        const auto openedProject = sessionFile(session);
        ProductionNotesActions a;
        a.openDraft = [this, openedProject](productionNotes::Draft &draft)
        {
            if (sessionFile(session) != openedProject)
                return Result::fail("The arrangement changed. Reopen Production Notes for the current project.");
            return productionNotes::openDraft(session, draft);
        };
        a.saveDraft = [this, openedProject](productionNotes::Draft &draft)
        {
            if (sessionFile(session) != openedProject)
                return Result::fail("The arrangement changed. Reopen Production Notes for the current project.");
            if (auto status = productionNotes::saveDraft(session, draft); status.failed())
                return status;
            guideCover.setVisible(true);
            resized();
            return Result::ok();
        };
        a.captureChapter = [this, openedProject](productionNotes::Chapter &chapter)
        {
            if (sessionFile(session) != openedProject)
                return Result::fail("The arrangement changed. Reopen Production Notes for the current project.");
            const ConductorMap map(session);
            const Range<double> song(0., map.barStart(session.bars));
            const auto selectedClips = arrangement.selectedClipSpan().getIntersectionWith(song);
            chapter.id = Uuid().toString();
            chapter.beats = selectedClips;
            if (chapter.beats.isEmpty())
            {
                if (session.loopEnabled)
                    chapter.beats = timeline::bounds(session, true, map);
                else
                {
                    const auto at = std::clamp(engine.position(), 0., jmax(0., song.getEnd() - 1.e-7));
                    const auto bar = map.barAt(at);
                    chapter.beats = {map.barStart(bar), map.barStart(bar + 1)};
                }
            }
            chapter.title = "Bar " + String(map.barAt(chapter.beats.getStart()) + 1);
            if (!selectedClips.isEmpty())
                for (const auto &window : arrangement.selectedSendThrowWindows())
                    chapter.tracks.addIfNotAlreadyThere(window.track);
            const auto owner = arrangement.selectedTrack();
            if (!isPositiveAndBelow(owner, int(session.tracks.size())))
                return Result::ok();
            const auto &track = session.tracks[size_t(owner)];
            chapter.focusTrack = track.id;
            if (chapter.tracks.isEmpty())
                chapter.tracks.add(track.id);
            const auto clip = arrangement.selectedClipIndex();
            if (!selectedClips.isEmpty() && isPositiveAndBelow(clip, int(track.clips.size())))
            {
                if (const auto &name = track.clips[size_t(clip)].name; name.trim().isNotEmpty())
                    chapter.title = name.substring(0, 160);
                if (track.type == "midi")
                    chapter.parameter = "clip:notes";
            }
            if (const auto selected = selectedLanes.find(track.id); selected != selectedLanes.end())
            {
                if (selected->second == panAutomationUI::laneId)
                {
                    chapter.parameter = panAutomationUI::laneId;
                }
                else
                {
                    const auto lane = std::find_if(track.parameterLanes.begin(), track.parameterLanes.end(),
                        [&](const auto &candidate) { return candidate.id == selected->second; });
                    if (lane != track.parameterLanes.end() &&
                        automation::locate(session, track.id, lane->instanceId))
                    {
                        chapter.instance = lane->instanceId;
                        chapter.parameter = lane->parameterId;
                    }
                }
            }
            return Result::ok();
        };
        a.finish = [this, borrowed](bool resume)
        {
            if (!borrowed->active)
                return;
            borrowed->active = false;
            if (sessionFile(session) != borrowed->project || recording)
                return;
            engine.stop();
            engine.setMix(session);
            engine.setRanges(session);
            engine.setMetronome(click.active);
            engine.seek(borrowed->position);
            arrangement.setPlayhead(engine.position());
            if (resume && borrowed->wasPlaying && !exporting)
                engine.play();
        };
        a.play = [this, borrowed](const productionNotes::Chapter &chapter, bool layers)
        {
            if (recording || exporting || writeArmed || startupAudioPreparing)
                return Result::fail("Finish recording, writing automation or exporting before listening.");
            auto *device = engine.devices().getCurrentAudioDevice();
            if (!device || device->getActiveOutputChannels().isZero())
                return Result::fail("Choose an audio output in Settings to listen.");
            Session heard = session;
            if (auto r = chapterMix(session, heard, chapter, layers); r.failed())
                return r;
            if (!borrowed->active)
            {
                const bool wasPlaying = engine.playing();
                const double beat = engine.position();
                if (!beginClipPreview())
                    return Result::fail("Playback is unavailable.");
                borrowed->wasPlaying = wasPlaying;
                borrowed->position = beat;
                borrowed->project = sessionFile(session);
                borrowed->active = true;
                borrowed->chapter = {};
                engine.setMetronome(false);
            }
            engine.setMix(heard);
            engine.setRanges(heard);
            if (borrowed->chapter.id != chapter.id || !engine.playing())
            {
                engine.seek(chapter.beats.getStart());
                engine.play();
            }
            borrowed->chapter = chapter;
            borrowed->layers = layers;
            borrowed->revision = editSerial;
            return Result::ok();
        };
        a.position = [this, borrowed]() -> std::optional<double>
        {
            if (!borrowed->active || !engine.playing() || recording || writeArmed ||
                sessionFile(session) != borrowed->project)
                return {};
            if (borrowed->revision != editSerial)
            {
                Session heard = session;
                if (chapterMix(session, heard, borrowed->chapter, borrowed->layers).failed())
                    return {};
                engine.setMix(heard);
                engine.setRanges(heard);
                borrowed->revision = editSerial;
            }
            return engine.position();
        };
        a.showControl = [this](const productionNotes::Chapter &c)
        {
            const int n = channelFor(session, c.focusTrack);
            if (n < 0)
                return Result::fail("The featured channel is unavailable in this version.");
            arrangement.selectTrack(n);
            select(n);
            if (c.parameter == "clip:notes")
            {
                if (session.tracks[size_t(n)].freeze)
                    return Result::fail("Thaw the track to open its performance.");
                return arrangement.openMidiNotesInRange(n, c.beats)
                           ? Result::ok()
                           : Result::fail("This chapter has no playable notes on the featured channel.");
            }
            if (c.parameter == "track:volume" || c.parameter == panAutomationUI::laneId || c.instance.isEmpty())
            {
                if (c.parameter == "track:volume")
                    selectLane(n, {}, true);
                else if (c.parameter == panAutomationUI::laneId)
                    selectLane(n, panAutomationUI::laneId, true);
                arrangement.repaint();
                getTopLevelComponent()->toFront(true);
                return Result::ok();
            }
            auto address = automation::locate(session, c.focusTrack, c.instance);
            if (!address)
                return Result::fail("The featured device was removed from this channel.");
            if (bakedDevice(n, address->slot))
                return Result::fail("This control is printed. Thaw the track to open its device.");
            for (const auto &lane : session.tracks[size_t(n)].parameterLanes)
                if (c.parameter.isNotEmpty() && lane.instanceId == c.instance && lane.parameterId == c.parameter)
                {
                    selectLane(n, lane.id, true);
                    break;
                }
            openEditor(n, address->slot);
            if (!editor)
                return Result::fail("The featured device editor is unavailable.");
            if (c.parameter.isNotEmpty())
            {
                auto p = std::find_if(controllerParams.begin(), controllerParams.end(),
                                      [&](const auto &v) { return v.id == c.parameter; });
                if (p == controllerParams.end())
                    return Result::fail(
                        "The device is open. Its saved parameter is unavailable in this version.");
                pickControllerTarget(p->index);
                touchedName = p->name;
                updateEditorBar();
            }
            editor->toFront(true);
            return Result::ok();
        };
        productionNotesWindow =
            std::make_unique<ProductionNotesWindow>(session, std::move(guide), projectArt, *this, std::move(a));
    }
    productionNotesWindow->setVisible(true);
    productionNotesWindow->toFront(true);
}
} // namespace studio
