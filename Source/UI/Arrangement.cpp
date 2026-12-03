#include "Arrangement.h"
#include "InstrumentStripLabels.h"
#include "AutomationEnvelope.h"
#include "GenerateWindow.h"
#include "TimelineRuler.h"
#include "SectionLane.h"
#include "ConductorLane.h"
#include "MeterGrid.h"
#include "BeatWaveform.h"
#include "../Engine/TrackPrint.h"
#include "../Engine/ElasticAudio.h"
#include "TakeLaneEditor.h"
#include "MidiTakeEditor.h"
#include "ClipGainEditor.h"
#include "ClipGainTimeline.h"
#include "ArrangementGraphics.h"
#include <juce_audio_utils/juce_audio_utils.h>
#include "MidiEditor.h"
#include "../Model/ClipBatch.h"
#include "../Model/AutomationText.h"
#include "../Model/MidiExpression.h"
#include "../Model/TrackDuplicate.h"
#include "../Model/TrackOrder.h"
#include "../Model/TrackVisibility.h"
#include "../Engine/Render.h"
#include <cmath>
#include <map>
#include <limits>
#include <set>
#include <utility>

namespace studio
{
using namespace arrangementGraphics;

namespace
{
class NoteWindow final : public juce::DocumentWindow
{
public:
    explicit NoteWindow(MidiEditor* content)
        : DocumentWindow("Piano roll", panel, juce::DocumentWindow::closeButton)
    {
        setUsingNativeTitleBar(true);
        setResizable(true, false);
        setResizeLimits(530, 300, 1800, 1200);
        setContentOwned(content, true);
        centreWithSize(960, 620);
        setVisible(true);
    }
    void closeButtonPressed() override
    {
        if (auto* editor=dynamic_cast<MidiEditor*>(getContentComponent())) editor->stopAudition();
        setVisible(false);
    }
    void activeWindowStatusChanged() override
    {
        DocumentWindow::activeWindowStatusChanged();
        if (!isActiveWindow())
            if (auto* editor=dynamic_cast<MidiEditor*>(getContentComponent())) editor->stopAudition();
    }
};

class TakeWindow final : public juce::DocumentWindow
{
public:
    TakeWindow(std::unique_ptr<TakeLaneEditor> content, juce::Component& parent)
        : DocumentWindow("Take lanes", panel, closeButton | maximiseButton), editor(content.get())
    {
        setUsingNativeTitleBar(true); setContentOwned(content.release(),true); setResizable(true,false);
        setResizeLimits(590,310,2200,1450); centreAroundComponent(&parent,908,490); setVisible(true);
    }
    void closeButtonPressed() override { editor->stopAudition(); setVisible(false); }
    TakeLaneEditor* editor;
};
class MidiTakeWindow final : public juce::DocumentWindow
{
public:
    MidiTakeWindow(std::unique_ptr<MidiTakeEditor> content, juce::Component& parent)
       : DocumentWindow("MIDI take lanes",panel,closeButton|maximiseButton),editor(content.get())
    {
        setUsingNativeTitleBar(true);setContentOwned(content.release(),true);setResizable(true,false);
        setResizeLimits(614,398,2200,1450);centreAroundComponent(&parent,936,546);setVisible(true);
    }
    void closeButtonPressed() override {editor->stopAudition();setVisible(false);}
    MidiTakeEditor* editor;
};
class ClipLevelWindow final : public juce::DocumentWindow
{
  public:
    ClipLevelWindow(std::unique_ptr<ClipGainEditor> content, juce::Component &parent)
        : DocumentWindow("Clip gain and fades", panel, closeButton | maximiseButton), editor(content.get())
    {
        setUsingNativeTitleBar(true);
        setContentOwned(content.release(), true);
        setResizable(true, false);
        setResizeLimits(684, 454, 2100, 1400);
        centreAroundComponent(&parent, 944, 573);
        setVisible(true);
    }
    void closeButtonPressed() override
    {
        editor->cancelPreview();
        setVisible(false);
    }
    ClipGainEditor *editor;
};
constexpr int rulerHeight = TimelineRuler::height;
}

class Arrangement::Canvas final : public juce::Component,
                                 public juce::TooltipClient,
                                 public juce::DragAndDropTarget,
                                 private juce::ChangeListener,
                                 private juce::ScrollBar::Listener
{
public:
    Canvas(Session& s, Arrangement& a) : session(s), owner(a), envelope(s, a), rangeRuler(s), conductor(s), sections(s)
    {
        setOpaque(true);
        setWantsKeyboardFocus(true);
        formats.registerBasicFormats();
        for (auto* bar : { &horizontal, &vertical })
        {
            addAndMakeVisible(bar);
            scrollbar(*bar);
            bar->addListener(this);
        }
        addChildComponent(rename);
        rename.setSelectAllWhenFocused(true);
        rename.onReturnKey = [this] { finishRename(true); };
        rename.onEscapeKey = [this] { finishRename(false); };
        rename.onFocusLost = [this] { finishRename(true); };
        addChildComponent(envelope);
        addChildComponent(trackFreeze);
        trackFreeze.onClick = [this] {
            if (auto *t = track(); t && freezeui::eligible(*t))
                freezeui::showMenu(*this, trackFreeze.getBounds(), session, selected, freezeProgress,
                                   owner.onFreeze);
        };
        addAndMakeVisible(rangeRuler);addChildComponent(sections);addAndMakeVisible(sectionButton);
        sectionButton.setTitle("Manage song sections");sectionButton.setTooltip("Add song sections and build a performance order");
        sectionButton.onClick=[this]{if(owner.onManageSections)owner.onManageSections({});};
        sections.manage=[this](const juce::String& id){if(owner.onManageSections)owner.onManageSections(id);};
        sections.seek=[this](double b){position(b);if(owner.onSeek)owner.onSeek(b);};
        sections.loop=[this](juce::Range<double> r){if(r.isEmpty()||(owner.canEditConductor&&!owner.canEditConductor()))return;session.loopStart=r.getStart();session.loopEnd=r.getEnd();session.loopEnabled=true;rangeChanged();position(r.getStart());if(owner.onSeek)owner.onSeek(r.getStart());};
        sections.editable=[this]{return !owner.canEditConductor||owner.canEditConductor();};
        sections.changed=[this]{if(owner.onSectionsChanged)owner.onSectionsChanged();else if(owner.onTrackViewChange)owner.onTrackViewChange();else refresh();};
        addAndMakeVisible(conductorToggle);addChildComponent(conductor);
        conductorToggle.setTitle("Show conductor lane");conductorToggle.setTooltip("Show tempo changes, ramps and time signatures");
        conductorToggle.onClick=[this]{showConductor(!conductor.isVisible());};
        conductor.onChange=[this]{if(owner.onConductorChange)owner.onConductorChange();else change();};
        conductor.onUndo=[this](bool redo){if(owner.onUndoRedo)owner.onUndoRedo(redo);};
        conductor.canEdit=[this]{return !owner.canEditConductor||owner.canEditConductor();};
        rangeRuler.onSeek = [this](double beat) { position(beat); if (owner.onSeek) owner.onSeek(beat); };
        rangeRuler.onZoom = [this](float pixels, double beat, float localX) { zoomAt(pixels, beat, localX); };
        rangeRuler.canEditRange = [this] { return !owner.canEditConductor || owner.canEditConductor(); };
        rangeRuler.onPreview = [this](bool loop, std::optional<juce::Range<double>> beats)
        {
            if (owner.onRangePreview) owner.onRangePreview(loop, beats);
        };
        rangeRuler.onCommit = [this] { rangeChanged(); };
        refresh();
    }

    ~Canvas() override { finishTrackDrag(); cancelLevelPreview();levelWindow.reset(); }
    void showConductor(bool show){conductor.setVisible(show);conductorToggle.active=show;conductorToggle.setToggleState(show,juce::dontSendNotification);conductorToggle.repaint();resized();repaint();}
    bool conductorVisible()const{return conductor.isVisible();}
    void editMeterAt(double b){showConductor(true);conductor.editMeterAt(b);}
    bool cancelRangeDrag() { return rangeRuler.cancelRangeDrag(); }
    int selected = -1;
    int selectedClipIndex() const { return region; }
    clipBatch::Address trackOrderFocus() const
    {
        const auto* channel = track();
        const auto* clip = selectedClip();
        return {channel ? channel->id : juce::String{}, clip ? clip->id : juce::String{}};
    }
    void refreshTrackOrder(const clipBatch::Address& focus)
    {
        selected = trackOrder::index(session, focus.track);
        region = locate(focus).second;
        ++clipFocusRevision;
        refresh();
        setSelected(selected, true, true);
    }
    juce::Range<double> selectedClipSpan() const { return spanOf(selectedAddresses()); }
    std::vector<sendThrows::Window> selectedSendThrowWindows() const
    {
        std::vector<sendThrows::Window> windows;
        for (const auto &address : selectedAddresses())
        {
            const auto [trackIndex, clipIndex] = locate(address);
            if (clipIndex < 0) continue;
            const auto &channel = session.tracks[size_t(trackIndex)];
            if (!clipBatch::editable(channel)) continue;
            const auto &clip = channel.clips[size_t(clipIndex)];
            windows.push_back({channel.id, {clip.beat, clip.beat + clip.length}});
        }
        return windows;
    }
    std::vector<std::pair<int, int>> selectedAudioClips() const
    {
        std::vector<std::pair<int, int>> clips;
        for (const auto &address : selectedAddresses())
        {
            const auto [trackIndex, clipIndex] = locate(address);
            if (clipIndex < 0) continue;
            const auto &channel = session.tracks[size_t(trackIndex)];
            if (channel.type == "audio" && !channel.freeze)
                clips.emplace_back(trackIndex, clipIndex);
        }
        return clips;
    }
    float scale = 25.f;

    void refresh()
    {
        if (viewProject != session.folder || viewManifest != session.manifestName)
        {
            viewProject = session.folder;
            viewManifest = session.manifestName;
            followSongFit = false;
            autoFit = true;
            clipSelection.clear();
            clipboard = {};
            region = -1;
            ++clipFocusRevision;
        }
        map=ConductorMap(session);conductor.refresh();sections.refresh();rangeRuler.setMap(map);
        visibleRows = trackVisibility::Rows(session);
        if (!juce::isPositiveAndBelow(selected, int(session.tracks.size())))
            selected = session.tracks.empty() ? -1 : 0;
        if (const auto visible = visibleRows.visibleIndex(selected); visible >= 0 && visible != selected)
            setSelected(visible, false);
        if (auto* t = track(); t && !juce::isPositiveAndBelow(region, int(t->clips.size()))) region = -1;
        groupSizes.clear();
        for (const auto &channel : session.tracks)
            for (const auto &clip : channel.clips)
                if (clip.clipGroupId.isNotEmpty()) ++groupSizes[clip.clipGroupId];
        if (!clipSelection.empty())
        {
            for (auto it = clipSelection.begin(); it != clipSelection.end();)
            {
                const auto item = locate(*it);
                const auto *channel = item.first < 0 ? nullptr : &session.tracks[size_t(item.first)];
                if (item.second < 0 || (!clipBatch::editable(*channel) &&
                    channel->clips[size_t(item.second)].clipGroupId.isEmpty()))
                    it = clipSelection.erase(it);
                else ++it;
            }
            focusClipSelection(selectionFocus);
        }
        auto frozenId = [&](const juce::String &id) {
            return std::any_of(session.tracks.begin(), session.tracks.end(),
                               [&](const Track &t) { return t.id == id && t.freeze.has_value(); });
        };
        if (window && frozenId(midiEditorId))
            window.reset();
        if(levelWindow){
            if(!levelWindow->editor->valid())levelWindow.reset();
            else if(levelWindow->isVisible())levelWindow->editor->refresh();
        }
        if(levelGrip!=clipGainUi::Grip::none && (!track()||track()->freeze||!selectedClip()||selectedClip()->id!=levelDragId))cancelDirectLevel();
        if (midiTakesWindow)
        {
            if (!midiTakesWindow->editor->valid()) midiTakesWindow.reset();
            else midiTakesWindow->editor->refresh();
        }
        if (takeWindow && frozenId(takeEditorId))
            takeWindow.reset();
        if (window)
            if (auto* editor = dynamic_cast<MidiEditor*>(window->getContentComponent()))
            {
                if (!editor->valid()) window.reset();
                else editor->refreshGrid();
            }
        if (takeWindow)
        {
            if (!takeWindow->editor->valid()) takeWindow.reset();
            else takeWindow->editor->refresh();
        }
        if (clipDrag || clipDrop) cancelClipDrag();
        std::set<juce::String> used;
        compSegments.clear();midiSections.clear();
        auto collect=[&](const juce::String& relative)
        {
            if (relative.isEmpty()) return;
            auto file=session.folder.getChildFile(relative);
            auto path=file.getFullPathName();
            used.insert(path);
            if (!thumbnails.count(path) && file.existsAsFile())
            {
                auto thumb=std::make_unique<juce::AudioThumbnail>(256,formats,cache);
                thumb->addChangeListener(this);thumb->setSource(new juce::FileInputSource(file));
                thumbnails.emplace(path,std::move(thumb));
            }
        };
        for (const auto &t : session.tracks)
        {
            if (t.freeze)
            {
                collect(t.freeze->mainFile);
                continue;
            }
            for (const auto& c : t.clips)
                if(t.type=="midi"&&!c.midiComp.takes.empty())midiSections[{t.id,c.id}]=midiComp::visibleRanges(c);
                else if (t.type == "audio" && c.file.isNotEmpty())
                {
                    collect(c.file);
                    if (!c.takes.empty())
                    {
                        for (const auto& take : c.takes) collect(take.file);
                        compSegments[{t.id,c.id}]=comp::visibleRanges(c,map);
                    }
                }
        }
        for (auto it = thumbnails.begin(); it != thumbnails.end();)
            if (used.count(it->first) == 0) it = thumbnails.erase(it); else ++it;
        resized();
        if (!explicitTarget) envelope.setTarget(selected, {});
        else envelope.refresh();
        repaint();
    }

    void setSelected(int index, bool reveal = true, bool keepClipSelection = false)
    {
        if (!juce::isPositiveAndBelow(index, int(session.tracks.size()))) return;
        if (rowTops.size() != session.tracks.size() + 1) resized();
        if (reveal && !visibleRows.visible(index))
        {
            visibleRows.reveal(session, index);
            resized();
            if (owner.onGroupFoldChanged) owner.onGroupFoldChanged();
        }
        if (index != selected)
        {
            finishRename(true);
            ++clipFocusRevision;
            selected = index;
            region = -1;
            if (!keepClipSelection) clipSelection.clear();
            if (!explicitTarget) envelope.setTarget(index, {});
            if (owner.onSelectionChange) owner.onSelectionChange();
        }
        updateFreezeButton();
        if (reveal)
        {
            const auto y = rowTops[size_t(index)], h = rowTops[size_t(index + 1)] - y;
            if (y < vertical.getCurrentRangeStart()) vertical.setCurrentRangeStart(y);
            else if (y + h > vertical.getCurrentRange().getEnd())
                vertical.setCurrentRangeStart(h > vertical.getCurrentRangeSize() ? y : y + h - vertical.getCurrentRangeSize());
        }
        repaint();
    }

    void revealClip(int trackIndex, int clipIndex)
    {
        if (!juce::isPositiveAndBelow(trackIndex, int(session.tracks.size()))) return;
        const auto& clips = session.tracks[size_t(trackIndex)].clips;
        if (!juce::isPositiveAndBelow(clipIndex, int(clips.size()))) return;
        setSelected(trackIndex);
        ++clipFocusRevision;
        clipSelection.clear();
        selectionFocus = {session.tracks[size_t(trackIndex)].id, clips[size_t(clipIndex)].id};
        region = clipIndex;
        const auto x = clips[size_t(clipIndex)].beat * scale;
        const auto view = horizontal.getCurrentRange();
        if (x < view.getStart() || x >= view.getEnd() - 24.)
            horizontal.setCurrentRangeStart(x - .12 * view.getLength());
        if (owner.onSelectionChange) owner.onSelectionChange();
        repaint();
    }

    void position(double beat)
    {
        rangeRuler.setHead(beat);conductor.setPlayhead(beat);sections.setHead(beat);
        if(levelWindow&&levelWindow->isVisible())levelWindow->editor->position(beat);
        if(takeWindow && takeWindow->isVisible()) takeWindow->editor->position(beat);
        if(midiTakesWindow && midiTakesWindow->isVisible()) midiTakesWindow->editor->position(beat);
        envelope.setPlayhead(beat);
        if (window && window->isVisible())
            if (auto* editor = dynamic_cast<MidiEditor*>(window->getContentComponent())) editor->position(beat);
        if (beat == playhead) return;
        const int old = screenPixel(playhead);
        const bool leavingPage = old >= header && old <= right && xFor(beat) >= right && beat > playhead && beat - playhead < 1.;
        if (leavingPage && horizontal.getCurrentRange().getEnd() < horizontal.getMaximumRangeLimit() - 1.)
            horizontal.setCurrentRangeStart(beat * scale - (right - header) * .08);
        else if (beat < .25 && playhead > beat + 1.) horizontal.setCurrentRangeStart(0.);
        playhead = beat;
        const int next = screenPixel(playhead);
        repaint(old - 7, 0, 14, getHeight());
        repaint(next - 7, 0, 14, getHeight());
    }

    void refreshLiveMidiKeys()
    {
        if (window && window->isVisible())
            if (auto* editor = dynamic_cast<MidiEditor*>(window->getContentComponent()))
                editor->refreshLiveMidiKeys(owner.readLiveMidiKeys);
    }

    void showAutomation(bool visible)
    {
        if (!visible) envelope.finishGesture();
        automation = visible;
        envelope.setVisible(visible);
        if (visible && !explicitTarget) envelope.setTarget(selected, {});
        resized();
        if (visible && selected >= 0) setSelected(selected);
        envelope.refresh(); repaint();
    }
    void automationTarget(int trackIndex, const juce::String& lane)
    {
        explicitTarget = true;
        envelope.setTarget(trackIndex, lane);
    }
    void alignTimeline()
    {
        rangeRuler.setView(scale, horizontal.getCurrentRangeStart(), map.barStart(session.bars));
        sections.setView(scale,horizontal.getCurrentRangeStart(),map.barStart(session.bars));
        if(conductor.isVisible())conductor.setView(header,right,scale,horizontal.getCurrentRangeStart());
        if (automation) envelope.setTimeline(header, right, scale, horizontal.getCurrentRangeStart(), totalBeats());
    }
    void zoomAt(float value, double anchorBeat, float localX)
    {
        autoFit = false;followSongFit=false;
        const auto fitAll = float((right - header) / juce::jmax(1., totalBeats()));
        scale = juce::jlimit(juce::jmax(.0001f, juce::jmin(4.f, fitAll)), 8192.f, value);
        resized();
        horizontal.setCurrentRangeStart(anchorBeat * scale - localX, juce::dontSendNotification);
        alignTimeline(); repaint();
    }
    void zoom(float value) { zoomAt(value, beatAt(header), 0.f); }
    void fitRange(juce::Range<double> range)
    {
        if (range.getLength() > 0) zoomAt(float((right - header) / range.getLength()), range.getStart(), 0.f);
    }
    void fitSong() { followSongFit=true;requestSongFit=true;autoFit=false;resized();repaint(); }
    void fitClip() { const auto span = selectedClipSpan(); if (!span.isEmpty()) fitRange(span); }

    juce::Result submitLevel(const juce::String &tid, const std::vector<ClipGainEdit> &edits, ClipGainPhase phase)
    {
        juce::Result result = juce::Result::ok();
        Track *t = nullptr;
        for (auto &item : session.tracks)
            if (item.id == tid)
            {
                t = &item;
                break;
            }
        if (phase != ClipGainPhase::cancel && (!t || t->type != "audio" || t->freeze))
            return juce::Result::fail("Choose a live audio clip.");
        if (owner.onClipGainEdit)
            result = owner.onClipGainEdit(tid, edits, phase);
        else if (phase == ClipGainPhase::commit && t)
        {
            for (auto &e : edits)
            {
                auto i =
                    std::find_if(t->clips.begin(), t->clips.end(), [&](auto &c) { return c.id == e.clipId; });
                if (i == t->clips.end() || i->gain != e.before)
                    return juce::Result::fail("The clip changed during this gesture.");
            }
            for (auto &e : edits)
                for (auto &c : t->clips)
                    if (c.id == e.clipId)
                        c.gain = e.after;
            change();
        }
        if (phase == ClipGainPhase::preview && result.wasOk() && t)
        {
            levelPreviewTrack = tid;
            for (auto &e : edits)
                for (const auto &c : t->clips)
                    if (c.id == e.clipId)
                    {
                        auto found = levelDrafts.find(e.clipId);
                        if (found == levelDrafts.end())
                            found = levelDrafts.emplace(e.clipId, c).first;
                        found->second.gain = e.after;
                        break;
                    }
        }
        else
        {
            levelDrafts.clear();
            levelPreviewTrack.clear();
        }
        repaint();
        return result;
    }
    const Clip &displayedClip(const Track &t, const Clip &c) const
    {
        if (clipDrag && !clipDrop && clipDrag->address.track == t.id && clipDrag->address.clip == c.id)
            return clipDrag->preview;
        if (t.id == levelPreviewTrack)
        {
            auto found = levelDrafts.find(c.id);
            if (found != levelDrafts.end())
                return found->second;
        }
        return c;
    }
    void cancelDirectLevel()
    {
        levelGrip = clipGainUi::Grip::none;
        auto edits = std::move(levelGesture);
        levelGesture.clear();
        if (!edits.empty())
            submitLevel(levelDragTrack, edits, ClipGainPhase::cancel);
    }
    void cancelLevelPreview()
    {
        cancelDirectLevel();
        if (levelWindow)
            levelWindow->editor->cancelPreview();
    }
    void editClipGain(int index = -1, int ci = -1)
    {
        if (owner.canEditTakes && !owner.canEditTakes())
            return;
        if (index >= int(session.tracks.size()))
            return;
        if (index >= 0)
            setSelected(index);
        auto *t = track();
        if (!t || t->freeze || t->type != "audio" || t->clips.empty())
            return;
        if (index >= 0 && !juce::isPositiveAndBelow(ci, int(t->clips.size())))
            return;
        if (ci >= 0)
            region = ci;
        if (!selectedClip())
        {
            region = clipAt(*t, playhead);
            if (region < 0)
                region = 0;
        }
        auto *c = selectedClip();
        if (!c)
            return;
        if (levelWindow && levelTrack == t->id && levelClip == c->id && levelWindow->editor->valid())
        {
            levelWindow->editor->refresh();
            levelWindow->setVisible(true);
            levelWindow->toFront(true);
            return;
        }
        cancelLevelPreview();
        levelWindow.reset();
        const auto tid = t->id, cid = c->id;
        auto desk = std::make_unique<ClipGainEditor>(session, tid, cid);
        desk->canEdit = owner.canEditTakes;
        desk->onPlay = owner.onPlayTakeComp;
        desk->onSeek = owner.onSeek;
        desk->isPlaying = owner.isTakeCompPlaying;
        desk->onUndo = owner.onUndoRedo;
        desk->onEdit = [this](const auto &id, const auto &edits, auto phase)
        { return submitLevel(id, edits, phase); };
        desk->onCrossfade = owner.onCrossfadeClips;
        desk->onRenderSource = owner.onRenderClipGainSource;
        if (owner.onNormalizeClip)
            desk->onMatch = [this, tid, cid] { owner.onNormalizeClip(tid, cid); };
        desk->refresh();
        desk->position(playhead);
        levelTrack = tid;
        levelClip = cid;
        levelWindow = std::make_unique<ClipLevelWindow>(std::move(desk), *this);
    }
    void editTakes(int index=-1,int requested=-1,const juce::String& takeId={})
    {
        if (owner.canEditTakes && !owner.canEditTakes()) return;
        if (index>=0) setSelected(index);
        auto *t = track();
        if(t && t->type=="midi"){editMidiTakes(index,requested,takeId);return;}
        if (!t || t->freeze || t->type != "audio" || t->clips.empty())
            return;
        if(index>=0 && !juce::isPositiveAndBelow(requested,int(t->clips.size())))return;
        if (requested>=0) region=requested;
        if (!selectedClip()){region=clipAt(*t,playhead);if(region<0)region=0;}
        auto* c=selectedClip();if(!c)return;
        auto editor=std::make_unique<TakeLaneEditor>(session,t->id,c->id);
        editor->canEdit=owner.canEditTakes;editor->sessionPlaying=owner.isTakeCompPlaying;editor->onChange=[this] {change();};
        editor->onDisplayChange=[this] { repaint(); if(owner.onTrackViewChange) owner.onTrackViewChange(); };
        editor->onUndoRedo=owner.onUndoRedo;editor->onPlayComp=owner.onPlayTakeComp;editor->beginAudition=owner.onBeginTakeAudition;
        if (owner.onCompareAudioTakes)
            editor->onCompare = [this, trackId = t->id, clipId = c->id](const auto& id, auto beats, auto context)
            {
                owner.onCompareAudioTakes(trackId, clipId, id, beats, context);
            };
        if (owner.onRevealAudioTakeLane)
            editor->onRevealTakeSource = [this, trackId = t->id, clipId = c->id](const auto& id) {
                owner.onRevealAudioTakeLane(trackId, clipId, id);
            };
        if(takeId.isNotEmpty())editor->selectTake(takeId);
        takeEditorId = t->id;
        editor->position(playhead);
        takeWindow = std::make_unique<TakeWindow>(std::move(editor), *this);
        repaint();
    }
    void stopTakeAudition()
    {
        if(takeWindow)takeWindow->editor->stopAudition();
        if(midiTakesWindow)midiTakesWindow->editor->stopAudition();
    }
    void editMidiTakes(int index=-1,int requested=-1,const juce::String& takeId={})
    {
        if(owner.canEditTakes&&!owner.canEditTakes())return;
        if(index>=int(session.tracks.size()))return;
        if(index>=0)setSelected(index);
        auto* t=track();if(!t||t->freeze||t->type!="midi"||t->clips.empty())return;
        if(index>=0&&!juce::isPositiveAndBelow(requested,int(t->clips.size())))return;
        if(requested>=0)region=requested;
        if(!selectedClip()){region=clipAt(*t,playhead);if(region<0)region=0;}
        auto* c=selectedClip();if(!c)return;
        auto tid=t->id,cid=c->id;
        if(midiTakesWindow&&midiTakesWindow->editor->valid()&&midiTakesTrackId==tid&&midiTakesClipId==cid){
            auto* desk=midiTakesWindow->editor;desk->refresh();if(takeId.isNotEmpty())desk->selectTake(takeId);
            midiTakesWindow->setVisible(true);midiTakesWindow->toFront(true);return;
        }
        auto desk=std::make_unique<MidiTakeEditor>(session,tid,cid);
        desk->canEdit=owner.canEditTakes;desk->isPlaying=owner.isTakeCompPlaying;desk->onPlayComp=owner.onPlayTakeComp;
        desk->onUndoRedo=owner.onUndoRedo;desk->onStopAudition=owner.onStopMidiTakeAudition;desk->isAuditioning=owner.isMidiTakeAuditioning;
        desk->onChange=[this,tid]{if(owner.onMidiPerformanceChange)owner.onMidiPerformanceChange(tid);else change();};
        if(owner.onImportMidiTake)desk->onImport=[this,tid,cid]{owner.onImportMidiTake(tid,cid);};
        if(owner.onGuideMidiTake)desk->onGuide=[this,tid,cid](const auto& id){owner.onGuideMidiTake(tid,cid,id);};
        if(owner.onExportMidiTake)desk->onExport=[this,tid,cid](const auto& id){owner.onExportMidiTake(tid,cid,id);};
        if(owner.onCompareMidiTakes)desk->onCompare=[this,tid,cid](const auto&a,const auto&b){owner.onCompareMidiTakes(tid,cid,a,b);};
        if (owner.onCompareMidiRange)
            desk->onCompareRange = [this, tid, cid](const auto& take, auto beats, auto scope) {
                owner.onCompareMidiRange(tid, cid, take, beats, scope);
            };
        if(owner.onAuditionMidiTake)desk->onAudition=[this,tid,cid](const auto& take,double beat){return owner.onAuditionMidiTake(tid,cid,take,beat);};
        desk->onOpenPiano=[this,tid,cid]{
            for(size_t i=0;i<session.tracks.size();++i)if(session.tracks[i].id==tid)
                for(size_t j=0;j<session.tracks[i].clips.size();++j)if(session.tracks[i].clips[j].id==cid)
                {setSelected(int(i));region=int(j);editMidi();return;}
        };
        if(takeId.isNotEmpty())desk->selectTake(takeId);
        desk->position(playhead);midiTakesTrackId=tid;midiTakesClipId=cid;
        midiTakesWindow=std::make_unique<MidiTakeWindow>(std::move(desk),*this);repaint();
    }
    bool openMidiNotesInRange(int index, juce::Range<double> beats)
    {
        if (!juce::isPositiveAndBelow(index, int(session.tracks.size())) || beats.isEmpty())
            return false;
        const auto &t = session.tracks[size_t(index)];
        if (t.type != "midi" || t.freeze)
            return false;
        int ci = -1, pitch = 0;
        double first = std::numeric_limits<double>::infinity();
        for (size_t i = 0; i < t.clips.size(); ++i)
        {
            const auto &clip = t.clips[i];
            const auto visible = beats.getIntersectionWith({clip.beat, clip.beat + clip.length});
            if (visible.isEmpty() || visible.getStart() >= first)
                continue;
            for (const auto &note : clip.notes)
            {
                const auto range =
                    visible.getIntersectionWith({clip.beat + note.beat, clip.beat + note.beat + note.length});
                if (!range.isEmpty() && range.getStart() < first)
                {
                    first = range.getStart();
                    ci = int(i);
                    pitch = note.pitch;
                }
            }
        }
        if (ci < 0)
            return false;
        setSelected(index);
        region = ci;
        if (owner.onSelectionChange)
            owner.onSelectionChange();
        editMidi();
        if (!window)
            return false;
        if (auto *editor = dynamic_cast<MidiEditor *>(window->getContentComponent()))
            editor->revealNote(first - t.clips[size_t(ci)].beat, pitch);
        window->toFront(true);
        repaint();
        return true;
    }
    void editMidi()
    {
        auto* t = track();
        if (!t || t->freeze || t->type != "midi")
            return;
        if (region < 0 || region >= int(t->clips.size()))
        {
            region = clipAt(*t, playhead);
            if (region < 0 && !t->clips.empty()) region = 0;
            if (region < 0) addMidiClip(playhead);
        }
        if (region < 0) return;
        auto editor = std::make_unique<MidiEditor>(session, t->id, region, [this,id=t->id,clipId=t->clips[size_t(region)].id] {
            for(auto& channel:session.tracks)if(channel.id==id)
                for(auto& clip:channel.clips)if(clip.id==clipId&&!clip.midiComp.takes.empty())
                    if(auto result=midiComp::commitEdits(clip);result.failed()){
                        midiComp::rebuild(clip);repaint();
                        juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::WarningIcon,"MIDI comp edit",result.getErrorMessage());return;
                    }
            if(owner.onMidiPerformanceChange){resized();repaint();owner.onMidiPerformanceChange(id);}
            else change();
        }, owner.onToggleTransport, owner.onSeek, owner.onUndoRedo);
        editor->isPlaying=owner.isTakeCompPlaying;
        editor->onAuditionNote=owner.onAuditionNote;
        editor->onReleaseAudition=owner.onReleaseAudition;
        editor->setAuditionEnabled(auditionNotes);
        editor->onAuditionToggle=[this](bool enabled){auditionNotes=enabled;};
        editor->setSendThrowCallback(owner.onWriteNoteSendThrow);
        if (const auto found = midiReferences.find(t->id); found != midiReferences.end())
            editor->setReferenceContext(found->second);
        editor->onReferenceContextChanged = [this, id = t->id](const midiReferenceNotes::Selection& context) {
            if (context.tracks.isEmpty() && context.harmonyTrack.isEmpty()) midiReferences.erase(id);
            else midiReferences[id] = context;
        };
        editor->onGridChange = [this] { if (owner.onSnapChange) owner.onSnapChange(); else change(); repaint(); };
        editor->position(playhead);
        editor->refreshLiveMidiKeys(owner.readLiveMidiKeys);
        midiEditorId = t->id;
        window = std::make_unique<NoteWindow>(editor.release());
    }

    void resized() override
    {
        const auto oldScale = scale;
        const bool viewportResized = previousBounds != getLocalBounds();
        previousBounds = getLocalBounds();
        header = juce::jlimit(158, 178, juce::roundToInt(getWidth() * .165));
        const int sectionH=session.sections.empty()?0:SectionLane::height;
        const int space=juce::jmax(0,getHeight()-rulerHeight-sectionH-9);
        const int conductorH=conductor.isVisible()?juce::jmin(144,juce::jmin(juce::jmax(64,space/2),juce::jmax(0,space-(automation?57:28)))):0;
        ruler=rulerHeight+sectionH+conductorH;
        conductor.setBounds(0,rulerHeight+sectionH,getWidth(),conductorH);
        conductorToggle.setBounds(header-86,TimelineRuler::barHeight+1,81,2*TimelineRuler::rangeHeight-2);
        const int available = juce::jmax(0, getHeight() - ruler - 9);
        const int laneHeight = automation ? juce::jmin(juce::jlimit(94, 148, juce::roundToInt(getHeight() * .34f)),
                                                        juce::jmax(0, available - juce::jmin(52, available / 2))) : 0;
        visibleRows = trackVisibility::Rows(session);
        int visibleCount = 0;
        for (int i = 0; i < int(session.tracks.size()) && visibleCount < 6; ++i)
            if (visibleRows.visible(i)) ++visibleCount;
        rowHeight = juce::jlimit(automation ? 46 : 52, 74, (getHeight() - laneHeight - ruler - 8) / juce::jmax(1, visibleCount));
        rowTops.resize(session.tracks.size() + 1);
        rowTops[0] = 0;
        for (size_t i = 0; i < session.tracks.size(); ++i)
        {
            const auto h = session.tracks[i].rowHeight;
            rowTops[i + 1] = rowTops[i];
            if (visibleRows.visible(int(i))) rowTops[i + 1] += h > 0 ? juce::jlimit(minRowHeight, maxRowHeight, h) : rowHeight;
        }
        const int contentHeight = rowTops.back();
        const auto length = totalBeats();
        const auto trialWidth = juce::jmax(1, getWidth() - header);
        const auto song=timeline::bounds(session,false,map);
        auto fitted=[&](int width){return followSongFit?juce::jlimit(.0001f,8192.f,float(width/juce::jmax(.00001,song.getLength()))):
            juce::jlimit(4.f,60.f,float(width)/float(map.barStart(juce::jlimit(1,8,session.bars))));};
        // A track-height or lane change can add a scrollbar mid-gesture. Keep horizontal
        // geometry stable until the window itself resizes or Fit song is explicitly requested.
        const bool reframe=autoFit||(followSongFit&&(viewportResized||requestSongFit));
        const auto trialScale=reframe?fitted(trialWidth):scale;
        const bool horizontalNeeded = length * trialScale > trialWidth + .5;
        const bool verticalNeeded = contentHeight > getHeight() - laneHeight - ruler - (horizontalNeeded ? 9 : 0);
        right = juce::jmax(header + 1, getWidth() - (verticalNeeded ? 9 : 0));
        if(reframe)scale=fitted(right-header);
        double totalWidth = juce::jmax(double(right - header), length * scale);
        const int scrollY = getHeight() - (totalWidth > right - header + 0.5 ? 9 : 0);
        bottom = juce::jmax(0, scrollY - laneHeight);
        horizontal.setBounds(header, scrollY, right - header, 9);
        horizontal.setRangeLimits(0.0, totalWidth);
        const auto leftBeat=followSongFit&&reframe?song.getStart():horizontal.getCurrentRangeStart()/juce::jmax(.0001f,oldScale);
        requestSongFit=false;
        horizontal.setCurrentRange(leftBeat * scale, right - header);
        vertical.setBounds(right, ruler, 9, juce::jmax(0, bottom - ruler));
        vertical.setRangeLimits(0, juce::jmax(contentHeight, bottom - ruler));
        vertical.setCurrentRange(vertical.getCurrentRangeStart(), juce::jmax(0, bottom - ruler));
        if (viewportResized && automation && juce::isPositiveAndBelow(selected, int(session.tracks.size()))
            && vertical.getCurrentRangeSize() > 0)
        {
            const auto top = rowTops[size_t(selected)], end = rowTops[size_t(selected + 1)];
            const auto visible = vertical.getCurrentRange();
            if (top < visible.getStart() || end > visible.getEnd())
            {
                auto first = selected;
                while (first > 0 && end - rowTops[size_t(first - 1)] <= visible.getLength()) --first;
                vertical.setCurrentRangeStart(rowTops[size_t(first)], juce::dontSendNotification);
            }
        }
        rangeRuler.setBounds(header, 0, right - header, rulerHeight);
        sections.setVisible(sectionH>0);sections.setBounds(header,rulerHeight,right-header,sectionH);
        sectionButton.setBounds(sectionH>0?juce::Rectangle<int>(8,rulerHeight+2,header-16,sectionH-4):juce::Rectangle<int>(header-98,1,65,20));
        updateFreezeButton();
        envelope.setBounds(0, bottom, getWidth(), laneHeight);
        alignTimeline();
        if (rename.isVisible()) positionRename();
    }

    juce::String getTooltip() override
    {
        const auto p = getMouseXYRelative();
        if (p.y < ruler)
        {
            if (addButton().contains(p)) return "Add a track";
            return p.x >= header ? "Click or drag to set the playhead" : juce::String{};
        }
        const auto i = indexAt(p.y);
        if (!juce::isPositiveAndBelow(i, int(session.tracks.size()))) return {};
        const auto& t = session.tracks[size_t(i)];
        if (p.x < header)
        {
            if (resizeBorderAt(p) >= 0) return "Drag to resize this track. Double-click to restore automatic height.";
            if (visibleRows.hasInputs(i) && groupFoldBox(i).contains(p))
                return t.groupInputsFolded ? "Expand group inputs" : "Collapse group inputs";
            if (button(i, 0).contains(p)) return (t.mute ? "Unmute " : "Mute ") + t.name;
            if (button(i, 1).contains(p)) return (t.solo ? "Clear solo on " : "Solo ") + t.name;
            if ((t.type == "audio" || t.type == "midi") && button(i, 2).contains(p))
                return t.freeze ? "Thaw the original track to record."
                                : (t.armed ? "Disarm " : "Arm for recording: ") + t.name;
            return "Select " + t.name + ". Drag its name to move the track. Double-click to rename.";
        }
        if (t.freeze)
            return "Frozen through " + freezeui::boundary(t) +
                   ". Use the track freeze menu to return to the original source.";
        if (i == selected && t.type == "audio" && !t.freeze && selectedClip())
        {
            const auto &c = displayedClip(t, *selectedClip());
            auto geometry =
                clipGainUi::handles(c, row(i), header, right, map, [this](double b) { return xFor(b); });
            auto grip = geometry.at(p.toFloat());
            if (grip == clipGainUi::Grip::trim)
                return "Clip trim " + juce::String(c.gain.trimDb, 1) +
                       " dB. Drag vertically, Shift for fine control. Double-click for gain and fades.";
            if (grip == clipGainUi::Grip::fadeIn || grip == clipGainUi::Grip::fadeOut)
            {
                const bool in = grip == clipGainUi::Grip::fadeIn;
                auto r = clipGain::fadeRange(c, in, map);
                return juce::String(in ? "Fade in: " : "Fade out: ") +
                       juce::String(r.isEmpty()
                                        ? 0.
                                        : map.secondsBetween(c.beat + r.getStart(), c.beat + r.getEnd()) * 1000.,
                                    1) +
                       " ms. Drag horizontally. Alt bypasses snap; Shift slides a linked pair.";
            }
        }
        auto clip = clipAt(t, beatAt(p.x));
        if(t.type=="audio" && juce::isPositiveAndBelow(clip,int(t.clips.size()))){
            const auto& c=t.clips[size_t(clip)];
            if(p.x>=xFor(c.beat+c.length)-7)return "Drag to trim. Cmd/Ctrl-drag to stretch the recording.";
            if(juce::ModifierKeys::getCurrentModifiers().isShiftDown())return "Shift-double-click to edit warp and pitch.";
        }
        if (clip < 0) return t.type == "midi" ? "Double-click to create a MIDI clip" : "Click to set the playhead";
        const auto& c = t.clips[size_t(clip)];
        if (t.freeze)
            return "Frozen audio. Open the snowflake menu to thaw or keep the print.";
        if (p.x >= xFor(c.beat + c.length) - 7) return "Drag the clip edge to change its length";
        if(t.type=="midi"&&!c.midiComp.takes.empty())return "Double-click to open MIDI take lanes. Shift-double-click for the piano roll.";
        return t.type == "midi" ? "Double-click to edit notes. Drag to move the clip." : "Double-click for take lanes. Alt-double-click or G opens clip gain and fades. Drag to move the clip.";
    }

    bool isInterestedInDragSource(const SourceDetails& details) override
    {
        const auto* take = GenerateWindow::draggedTake(details.description);
        return owner.onDropGeneratedTake && take && take->audio.isAChildOf(session.folder);
    }
    bool shouldDrawDragImageWhenOver() override { return false; }
    void itemDragEnter(const SourceDetails& details) override { itemDragMove(details); }
    void itemDragMove(const SourceDetails& details) override
    {
        const auto* take = GenerateWindow::draggedTake(details.description);
        updateAudioDropPreview(take && isInterestedInDragSource(details) ? audioDropAt(take->duration, details.localPosition)
                                                                       : std::nullopt);
    }
    void itemDragExit(const SourceDetails&) override
    {
        clearAudioDropPreview();
    }
    void itemDropped(const SourceDetails& details) override
    {
        itemDragExit(details);
        if (!isInterestedInDragSource(details)) return;
        const auto& take = *GenerateWindow::draggedTake(details.description);
        const auto drop = audioDropAt(take.duration, details.localPosition);
        if (!drop) return;
        if (drop->issue.isNotEmpty()) { clipStatus(drop->issue); return; }
        const auto result = owner.onDropGeneratedTake(take, drop->start, drop->trackId);
        if (result.failed()) clipStatus(result.getErrorMessage());
    }
    std::optional<Arrangement::FileDropLocation> externalAudioDrop(juce::Point<int> p, double duration, bool showPreview,
                                                                    int count)
    {
        const auto drop = audioDropAt(duration, p, count);
        if (showPreview) updateAudioDropPreview(drop);
        if (!drop) return {};
        return Arrangement::FileDropLocation{drop->start, drop->trackId, drop->issue};
    }
    std::optional<Arrangement::FileDropLocation> externalMidiDrop(juce::Point<int> p, bool showPreview, int count)
    {
        const auto drop = midiDropAt(p, count);
        if (showPreview) updateAudioDropPreview(drop);
        if (!drop) return {};
        return Arrangement::FileDropLocation{drop->start, drop->trackId, drop->issue};
    }
    void clearAudioDropPreview() { updateAudioDropPreview({}); }
    void paint(juce::Graphics& g) override
    {
        g.fillAll(ink);
        g.setColour(panel);
        g.fillRect(0, 0, header, getHeight());
        g.setColour(juce::Colour(0xff191b21));
        g.fillRect(0, 0, getWidth(), ruler);
        label(g, "Tracks", { 8, 0, 42, TimelineRuler::barHeight }, 12.9f, text, true);
        metric(g, juce::String(int(session.tracks.size())).paddedLeft('0', 2), { 48, 0, 19, TimelineRuler::barHeight }, 10.5f, dim);
        for (int i = 0; i < 2; ++i)
        {
            int y = TimelineRuler::barHeight + i * TimelineRuler::rangeHeight;
            auto tone = TimelineRuler::rangeColour(i != 0);
            g.setColour(tone); g.fillRoundedRectangle(13.f, y + 4.f, 10.f, 3.f, 1.f);
            label(g, i == 0 ? "Song" : "Loop", { 30, y, 65, TimelineRuler::rangeHeight }, 11.2f, tone, true);
        }
        const auto add = addButton();
        g.setColour(line);
        g.drawRoundedRectangle(add.toFloat().reduced(.5f), 3.f, 1.f);
        g.setColour(text);
        g.drawLine(float(add.getCentreX() - 4), float(add.getCentreY()), float(add.getCentreX() + 4), float(add.getCentreY()), 1.25f);
        g.drawLine(float(add.getCentreX()), float(add.getCentreY() - 4), float(add.getCentreX()), float(add.getCentreY() + 4), 1.25f);
        {
            juce::Graphics::ScopedSaveState save(g);
            g.reduceClipRegion({ 0, ruler, getWidth(), juce::jmax(0, bottom - ruler) });
            for (int i = 0; i < int(session.tracks.size()); ++i)
            {
                auto r = row(i);
                if (r.isEmpty() || r.getBottom() <= ruler || r.getY() >= bottom) continue;
                const auto& t = session.tracks[size_t(i)];
                g.setColour(panel);
                g.fillRect(0, r.getY(), header, r.getHeight());
                if (i == selected)
                {
                    juce::ColourGradient selectedRail(panel.interpolatedWith(t.colour, .15f), 0.f, 0.f, panel.brighter(.035f), float(header), 0.f, false);
                    g.setGradientFill(selectedRail);
                    g.fillRect(0, r.getY(), header, r.getHeight());
                }
                g.setColour(i == selected ? juce::Colour(0xff1c1d25) : (i % 2 == 0 ? ink : juce::Colour(0xff15171c)));
                g.fillRect(header, r.getY(), right - header, r.getHeight());
                g.setColour(juce::Colour(0xff2d3038));
                g.drawHorizontalLine(r.getBottom() - 1, 0, float(right));
                g.setColour(i == selected ? t.colour : t.colour.withAlpha(.48f));
                g.fillRect(0, r.getY(), i == selected ? 3 : 2, r.getHeight() - 1);
                paintHeader(g, t, i);
            }
        }
        {
            juce::Graphics::ScopedSaveState save(g);
            g.reduceClipRegion({ header, 0, right - header, bottom });
            const double first=beatAt(header),last=beatAt(right);
            meterGrid::pulses(map,first,last,scale,[&](double b,int,int pulse,double,double){
                g.setColour(juce::Colour(!pulse?0xff363943:0xff22252d));g.drawVerticalLine(juce::roundToInt(xFor(b)),float(ruler),float(bottom));});
            if(session.snapGrid>0 && session.snapGrid<1.)meterGrid::subdivisions(map,first,last,timeline::step(session),scale,[&](double b){
                const auto m=map.meterAt(b);const auto position=(b-map.barStart(map.barAt(b)))*m.denominator/4.;
                if(std::abs(position-std::round(position))>1.e-6){g.setColour(juce::Colour(0xff1e222a));g.drawVerticalLine(juce::roundToInt(xFor(b)),float(ruler),float(bottom));}});
            g.reduceClipRegion({ header, ruler, right - header, juce::jmax(0, bottom - ruler) });
            for (int i = 0; i < int(session.tracks.size()); ++i)
            {
                const auto r = row(i);
                if (r.isEmpty() || r.getBottom() <= ruler || r.getY() >= bottom) continue;
                const auto& t = session.tracks[size_t(i)];
                if (t.freeze)
                    paintFrozen(g, t, i);
                else if(t.type=="instrumentOutput")
                {
                    const auto labelArea=r.withTrimmedLeft(header+11).withTrimmedRight(7);
                    label(g,"From "+instrumentStrip::sourceName(session,t)+"  /  Bus "+juce::String(t.instrumentBus),
                          labelArea,12.3f,t.colour.interpolatedWith(dim,.55f),false);
                }
                else
                    for (int j = 0; j < int(t.clips.size()); ++j)
                        paintClip(g, t, i, j);
                if(clipSelection.size()<=1&&i==selected&&!t.freeze&&t.type=="audio"&&juce::isPositiveAndBelow(region,int(t.clips.size()))){
                    const auto& c=displayedClip(t,t.clips[size_t(region)]);auto handles=clipGainUi::handles(c,r,header,right,map,[this](double b){return xFor(b);});
                    clipGainUi::handlesPaint(g,handles,c);
                }
            }
            if (session.tracks.empty())
                label(g, "Add a track to start arranging", { header, ruler + 12, right - header, 50 }, 14, dim, false, juce::Justification::centred);
        }
        g.setColour(line);
        g.drawHorizontalLine(ruler - 1, 0, float(getWidth()));
        g.drawVerticalLine(header - 1, 0, float(getHeight()));
        {
            juce::Graphics::ScopedSaveState save(g);
            g.reduceClipRegion({ header, 0, right - header, bottom });
            const auto x = xFor(playhead);
            if (x >= header - 1 && x <= right + 1)
            {
                g.setColour(ink.withAlpha(.65f)); g.drawLine(x + 1.25f, float(ruler), x + 1.25f, float(bottom), 2.f);
                g.setColour(accent); g.drawLine(x + .5f, float(ruler), x + .5f, float(bottom), 1.55f);
            }
        }
        paintSelectionGesture(g);
    }
    void paintOverChildren(juce::Graphics& g) override
    {
        paintTakeDrop(g);
        if (!trackDropGap || !juce::isPositiveAndBelow(*trackDropGap, int(rowTops.size()))) return;
        const auto y = ruler + rowTops[size_t(*trackDropGap)] - juce::roundToInt(vertical.getCurrentRangeStart());
        if (y < ruler || y >= bottom) return;
        g.setColour(accent);
        g.drawHorizontalLine(y, 4.f, float(right));
        g.fillEllipse(1.f, float(y) - 3.f, 6.f, 6.f);
    }
    void mouseDown(const juce::MouseEvent& e) override
    {
        grabKeyboardFocus();
        ++clipFocusRevision;
        finishTrackDrag();
        cancelDirectLevel();
        clipDrag.reset();
        clipDrop.reset();
        drag = Drag::none;
        changedByDrag = false;
        if (e.y < ruler)
        {
            if (e.x >= header)
            {
                drag = Drag::seek;
                seek(e.x);
            }
            else if (addButton().expanded(3).contains(e.getPosition()) && owner.onAddTrack)
                owner.onAddTrack();
            return;
        }
        if (!e.mods.isPopupMenu())
        {
            heightTrack = resizeBorderAt(e.getPosition());
            if (heightTrack >= 0)
            {
                drag = Drag::height;
                originalHeight = row(heightTrack).getHeight();
                originalHeightSetting = session.tracks[size_t(heightTrack)].rowHeight;
                heightTrackId = session.tracks[size_t(heightTrack)].id;
                return;
            }
        }
        const bool addClips = e.mods.isShiftDown() && !e.mods.isPopupMenu() && e.x >= header && e.x < right;
        const auto previous = addClips ? selectedAddresses() : clipBatch::Selection{};
        const int index = indexAt(e.y);
        if (!juce::isPositiveAndBelow(index, int(session.tracks.size())))
        {
            if (addClips && e.y < bottom) beginMarquee(e.getPosition(), previous);
            else if (e.x >= header && e.y < bottom && !e.mods.isPopupMenu()) clearClipSelection();
            return;
        }
        if (!e.mods.isPopupMenu() && e.mods.isLeftButtonDown() && visibleRows.hasInputs(index) &&
            groupFoldBox(index).contains(e.getPosition()))
        {
            toggleGroupFold(index);
            return;
        }
        if (index == selected && owner.onSelectionChange) owner.onSelectionChange();
        setSelected(index, false, e.x >= header || index == selected);
        auto& t = session.tracks[size_t(index)];
        if (e.x < header)
        {
            if (owner.onFreeze && freezeui::eligible(t) && freezeBox(index).contains(e.getPosition()))
            {
                showFreeze(index);
                return;
            }
            if (e.mods.isPopupMenu()) { showContext(t, false, 0, false); return; }
            if (button(index, 0).contains(e.getPosition())) t.mute = !t.mute;
            else if (button(index, 1).contains(e.getPosition())) t.solo = !t.solo;
            else if ((t.type=="audio" || t.type=="midi") && button(index, 2).contains(e.getPosition()))
            {
                if (t.freeze)
                    return;
                bool newState = !t.armed;
                if (newState)
                    for (auto& other : session.tracks)
                        if (!(e.mods.isShiftDown() && t.type == "audio" && other.type == "audio"))
                            other.armed = false;
                t.armed = newState;
            }
            else
            {
                if (e.mods.isLeftButtonDown() && owner.onMoveTrack && (!owner.canMoveTracks || owner.canMoveTracks()))
                {
                    drag = Drag::track;
                    trackDragSource = t.id;
                    trackDragProject = sessionFile(session);
                }
                return;
            }
            clipSelection.clear();
            mixChange();
            return;
        }
        if (clipSelection.size() <= 1 && !e.mods.isPopupMenu() && !e.mods.isCommandDown() && !e.mods.isCtrlDown() && t.type == "audio" &&
            !t.freeze && selectedClip() && (!owner.canEditTakes || owner.canEditTakes()))
        {
            const auto &c = *selectedClip();
            auto handles =
                clipGainUi::handles(c, row(index), header, right, map, [this](double b) { return xFor(b); });
            if (auto hit = handles.at(e.position); hit != clipGainUi::Grip::none)
            {
                cancelLevelPreview();
                levelGrip = hit;
                levelDragTrack = t.id;
                levelDragId = c.id;
                levelStartBeat = beatAt(e.x);
                return;
            }
        }
        region = clipAt(t, beatAt(e.x));
        const auto clicked = primaryAddress();
        const bool single = e.mods.isCommandDown() || e.mods.isCtrlDown();
        auto unit = selectedClip() && !single ? clipBatch::groupMembers(session, selectedClip()->clipGroupId)
                                               : clipBatch::Selection{};
        if (unit.empty() && selectedClip()) unit.insert(clicked);
        if (addClips)
        {
            if (region < 0) beginMarquee(e.getPosition(), previous);
            else if (clipBatch::editable(t))
            {
                clipSelection = previous;
                if (std::all_of(unit.begin(), unit.end(), [&](const auto &member) { return clipSelection.count(member) != 0; }))
                    for (const auto &member : unit) clipSelection.erase(member);
                else clipSelection.insert(unit.begin(), unit.end());
                focusClipSelection(clicked);
            }
            repaint();
            return;
        }
        if (single) clipSelection.clear();
        else if (clipSelection.count(clicked) == 0) clipSelection = unit.size() > 1 ? unit : clipBatch::Selection{};
        else clipSelection.insert(unit.begin(), unit.end());
        selectionFocus = clicked;
        if (clipSelection.size() > 1) focusClipSelection(clicked);
        if (e.mods.isPopupMenu())
        {
            showContext(t, true, beatAt(e.x), e.mods.isAltDown());
            repaint();
            return;
        }
        if (t.freeze)
        {
            seek(e.x);
            repaint();
            return;
        }
        if (region >= 0)
        {
            const auto& c = t.clips[size_t(region)];
            originalBeat = c.beat;
            originalLength = c.length;
            const bool atEnd = e.x >= xFor(c.beat + c.length) - 7;
            const bool stretching=atEnd && t.type=="audio" && (e.mods.isCommandDown()||e.mods.isCtrlDown());
            if (!atEnd && clipSelection.size() > 1 && !batchPending)
            {
                if (lockedSelection())
                {
                    clipStatus("Thaw the grouped tracks or select an individual clip to move it.");
                    return;
                }
                moveSpan = spanOf(clipSelection);
                moveFocus = clicked;
                moveDelta = 0.;
                drag = Drag::group;
                repaint();
                return;
            }
            if (atEnd) clipSelection.clear();
            if (!atEnd && clipSelection.size() > 1) return;
            clipDrag = ClipDrag{clicked, c, {}, t.type == "audio" && (stretching || elastic::hasSettings(c))};
            drag = stretching ? Drag::stretch : atEnd ? Drag::resize : Drag::clip;
        }
        else seek(e.x);
        repaint();
    }

    void mouseDrag(const juce::MouseEvent& e) override
    {
        if (drag == Drag::track)
        {
            if (trackDragScrolling || std::abs(e.getDistanceFromDragStartY()) > 4)
                updateTrackDrag(e.getPosition());
            return;
        }
        if (levelGrip != clipGainUi::Grip::none)
        {
            if (!e.mouseWasDraggedSinceMouseDown())
                return;
            auto *c = selectedClip();
            auto *t = track();
            if (!c || !t || t->freeze || c->id != levelDragId)
            {
                cancelDirectLevel();
                return;
            }
            std::vector<ClipGainEdit> edits;
            if (levelGrip == clipGainUi::Grip::trim)
            {
                auto adjusted = c->gain;
                adjusted.trimDb = juce::jlimit(
                    -96.f, 24.f,
                    float(c->gain.trimDb - e.getDistanceFromDragStartY() * (e.mods.isShiftDown() ? .035 : .23)));
                edits.push_back({c->id, c->gain, std::move(adjusted)});
            }
            else
            {
                const bool in = levelGrip == clipGainUi::Grip::fadeIn;
                const auto &f = in ? c->gain.fadeIn : c->gain.fadeOut;
                auto r = clipGain::fadeRange(*c, in, map);
                auto local = juce::jlimit(
                    0., c->length, timeline::snap(session, beatAt(e.x), e.mods.isAltDown(), map) - c->beat);
                auto a = r.isEmpty() ? 0. : r.getStart(), b = r.isEmpty() ? c->length : r.getEnd();
                if (e.mods.isShiftDown() && f.pairId.isNotEmpty())
                {
                    a += local - (levelStartBeat - c->beat);
                    b += local - (levelStartBeat - c->beat);
                }
                else if (in)
                    b = juce::jmax(a, local);
                else
                    a = juce::jmin(b, local);
                if (changeClipFade(*t, *c, in, a, b, f.law, map, edits).failed())
                    return;
            }
            if (submitLevel(t->id, edits, ClipGainPhase::preview).wasOk())
                levelGesture = std::move(edits);
            return;
        }
        if (drag == Drag::seek) { seek(e.x); return; }
        if (!e.mouseWasDraggedSinceMouseDown()) return;
        if (drag == Drag::marquee)
        {
            marqueePoint = e.getPosition();
            repaint();
            return;
        }
        if (drag == Drag::group)
        {
            updateClipDrop(e.y, moveFocus, clipSelection);
            const auto dx = e.getDistanceFromDragStartX();
            const auto target = clipDrop && dx == 0 ? originalBeat
                : timeline::snap(session, originalBeat + double(dx) / scale, e.mods.isAltDown(), map);
            moveDelta = juce::jlimit(-moveSpan.getStart(), map.barStart(maxProjectBars) - moveSpan.getEnd(),
                                     target - originalBeat);
            repaint();
            return;
        }
        if (drag == Drag::height)
        {
            if (juce::isPositiveAndBelow(heightTrack, int(session.tracks.size())) && session.tracks[size_t(heightTrack)].id == heightTrackId)
            {
                int h = juce::jlimit(minRowHeight, maxRowHeight, originalHeight + e.getDistanceFromDragStartY());
                auto& t = session.tracks[size_t(heightTrack)];
                t.rowHeight = h == originalHeight ? originalHeightSetting : h;
                changedByDrag = t.rowHeight != originalHeightSetting;
                resized(); repaint();
            }
            return;
        }
        if (!clipDrag || !(clipDrag->address == primaryAddress()) || track()->freeze)
            return;
        auto& preview = clipDrag->preview;
        const auto delta = double(e.getDistanceFromDragStartX()) / scale;
        if (drag == Drag::clip)
        {
            updateClipDrop(e.y, clipDrag->address, {clipDrag->address});
            preview.beat = clipDrop && delta == 0. ? originalBeat
                : timeline::snap(session, originalBeat + delta, e.mods.isAltDown(), map);
        }
        else if (drag == Drag::stretch)
        {
            const auto end = timeline::snap(session, originalBeat + originalLength + delta, e.mods.isAltDown(), map);
            const auto length = juce::jmax(1. / 960., end - originalBeat);
            auto proposal = *selectedClip();
            if (std::abs(length - originalLength) >= 1.e-9)
            {
                if (!proposal.elastic.enabled && elastic::enable(proposal, map).failed()) return;
                if (elastic::fitBeats(proposal, length, map).failed()) return;
            }
            preview = std::move(proposal);
        }
        else if (drag == Drag::resize)
        {
            const auto target = timeline::snap(session, originalBeat + originalLength + delta, e.mods.isAltDown(), map);
            preview.length = juce::jmax(1. / 960., target - originalBeat);
            if (track()->type == "audio")
            {
                double lastStackSecond = 0.;
                auto availableEnd = [&](const juce::String& file, double start, double offset, double duration)
                {
                    const auto i = thumbnails.find(session.folder.getChildFile(file).getFullPathName());
                    if (i != thumbnails.end() && i->second->getTotalLength() > 0.)
                    {
                        const auto readable = juce::jmax(0., i->second->getTotalLength() - offset);
                        duration = duration >= 0. ? juce::jmin(duration, readable) : readable;
                    }
                    if (duration >= 0.) lastStackSecond = juce::jmax(lastStackSecond, start + duration);
                };
                if (preview.takes.empty()) availableEnd(preview.file, 0., 0., -1.);
                else for (const auto& take : preview.takes) availableEnd(take.file, take.start, take.offset, take.length);
                if (preview.elastic.enabled && !preview.elastic.markers.empty())
                    preview.length = juce::jmin(preview.length, preview.elastic.markers.back().beat - preview.elastic.viewStart);
                else if (lastStackSecond > preview.offset)
                    preview.length = juce::jmin(preview.length, elastic::localBeatAt(preview, lastStackSecond, map));
            }
        }
        changedByDrag = preview.beat != originalBeat || preview.length != originalLength;
        if (!preview.takes.empty()) clipDrag->segments = comp::visibleRanges(preview, map);
        repaint();
    }

    void mouseUp(const juce::MouseEvent& e) override
    {
        if (drag == Drag::track)
        {
            const bool moved = trackDragScrolling;
            const auto from = trackDragSource;
            const auto destination = moved ? trackGapAt(e.getPosition()) : std::optional<int>{};
            const auto target = destination && *destination < int(session.tracks.size())
                              ? session.tracks[size_t(*destination)].id : juce::String{};
            const bool sameProject = trackDragProject == sessionFile(session);
            finishTrackDrag();
            drag = Drag::none;
            if (destination && sameProject && owner.onMoveTrack) owner.onMoveTrack(from, target);
            return;
        }
        if (levelGrip != clipGainUi::Grip::none)
        {
            levelGrip = clipGainUi::Grip::none;
            auto edits = std::move(levelGesture);
            levelGesture.clear();
            if (!edits.empty())
            {
                bool changed =
                    std::any_of(edits.begin(), edits.end(), [](auto &e) { return e.before != e.after; });
                if (submitLevel(levelDragTrack, edits, changed ? ClipGainPhase::commit : ClipGainPhase::cancel)
                        .failed())
                    submitLevel(levelDragTrack, edits, ClipGainPhase::cancel);
            }
            return;
        }
        if (drag == Drag::marquee || drag == Drag::group)
        {
            const auto finished = std::exchange(drag, Drag::none);
            auto drop = std::exchange(clipDrop, std::nullopt);
            if (finished == Drag::marquee)
            {
                if (e.mouseWasDraggedSinceMouseDown()) finishMarquee(e.getPosition());
                else focusClipSelection(selectionFocus);
            }
            if (finished == Drag::group && drop)
            {
                if (spanOf(clipSelection) == moveSpan && clipSelection.count(moveFocus) != 0)
                    moveClipsToDrop(*drop, clipSelection, moveFocus, moveDelta);
            }
            else if (finished == Drag::group && moveDelta != 0.) moveSelection();
            repaint();
            return;
        }
        const auto operation = std::exchange(drag, Drag::none);
        const auto changed = std::exchange(changedByDrag, false);
        auto completed = std::exchange(clipDrag, std::nullopt);
        auto drop = std::exchange(clipDrop, std::nullopt);
        if (completed)
        {
            repaint();
            if (!(completed->address == primaryAddress()) || track()->freeze) return;
            if (operation == Drag::clip && drop)
            {
                moveClipsToDrop(*drop, {completed->address}, completed->address, completed->preview.beat - originalBeat);
                return;
            }
            if (!changed || batchPending) return;
            auto& original = *selectedClip();
            auto& preview = completed->preview;
            if (completed->prepareAudio && owner.onStretchClip)
            {
                owner.onStretchClip(selected, region, original, preview);
                return;
            }
            if (operation == Drag::resize && !preview.midiComp.takes.empty() && midiComp::rebuild(preview).failed()) return;
            auto next = session;
            auto& destination = next.tracks[size_t(selected)];
            next.bars = juce::jmax(next.bars, map.barsForEnd(preview.beat + preview.length));
            destination.clips[size_t(region)] = std::move(preview);
            if (operation == Drag::clip && destination.type == "audio") clipGain::detachPairs(destination, region);
            commitBatch(std::move(next), false, {completed->address}, completed->address);
        }
        else if (changed && operation == Drag::height) trackViewChanged();
    }

    void mouseDoubleClick(const juce::MouseEvent& e) override
    {
        if (e.y < ruler || e.mods.isPopupMenu() || !track()) return;
        if (e.mods.isShiftDown() && e.x >= header)
        {
            const auto index = indexAt(e.y);
            if (!juce::isPositiveAndBelow(index, int(session.tracks.size()))) return;
            setSelected(index, false);
            clipSelection.clear();
            region = clipAt(*track(), beatAt(e.x));
        }
        if (e.x < header)
        {
            const int index = indexAt(e.y);
            if (visibleRows.hasInputs(index) && groupFoldBox(index).contains(e.getPosition())) return;
            if (const int border = resizeBorderAt(e.getPosition()); border >= 0)
            {
                if (session.tracks[size_t(border)].rowHeight != 0) { session.tracks[size_t(border)].rowHeight = 0; trackViewChanged(); }
            }
            else if (e.y < row(selected).getY() + row(selected).getHeight() / 2 + 2) startRename(false);
        }
        else if (track()->freeze)
        {
            showFreeze(selected);
        }
        else if(track()->type=="audio" && selectedClip()) {
            const auto handles=clipGainUi::handles(*selectedClip(),row(selected),header,right,map,[this](double beat){return xFor(beat);});
            if(e.mods.isAltDown()||handles.at(e.position)!=clipGainUi::Grip::none){cancelDirectLevel();editClipGain();}
            else if(e.mods.isShiftDown() && owner.onEditWarp)owner.onEditWarp();
            else editTakes();
        }
        else if (track()->type == "midi")
        {
            if (region < 0) addMidiClip(beatAt(e.x), e.mods.isAltDown());
            if(auto* c=selectedClip();c&&!c->midiComp.takes.empty()&&!e.mods.isShiftDown())editMidiTakes();else editMidi();
        }
    }

    void mouseMove(const juce::MouseEvent& e) override
    {
        auto cursor = juce::MouseCursor::NormalCursor;
        const auto idx = indexAt(e.y);
        if (e.y < ruler)
            cursor = e.x >= header ? juce::MouseCursor::DraggingHandCursor
                                   : (addButton().contains(e.getPosition()) ? juce::MouseCursor::PointingHandCursor : cursor);
        else if (juce::isPositiveAndBelow(idx, int(session.tracks.size())))
        {
            if (e.x < header)
            {
                if (resizeBorderAt(e.getPosition()) >= 0) cursor = juce::MouseCursor::UpDownResizeCursor;
                else for (int b = 0; b < (session.tracks[size_t(idx)].type=="audio" || session.tracks[size_t(idx)].type=="midi" ? 3 : 2); ++b)
                    if (button(idx, b).contains(e.getPosition())) cursor = juce::MouseCursor::PointingHandCursor;
            }
            else
            {
                const auto& t = session.tracks[size_t(idx)];
                const auto i = clipAt(t, beatAt(e.x));
                if (i >= 0)
                {
                    const auto& c = t.clips[size_t(i)];
                    cursor = e.x >= xFor(c.beat + c.length) - 7 ? juce::MouseCursor::LeftRightResizeCursor : juce::MouseCursor::DraggingHandCursor;
                }
            }
        }
        if (clipSelection.size() <= 1 && idx == selected && track() && track()->type == "audio" && !track()->freeze && selectedClip() &&
            e.x >= header)
        {
            auto h = clipGainUi::handles(displayedClip(*track(), *selectedClip()), row(idx), header, right, map,
                                         [this](double b) { return xFor(b); })
                         .at(e.position);
            if (h == clipGainUi::Grip::trim)
                cursor = juce::MouseCursor::UpDownResizeCursor;
            if (h == clipGainUi::Grip::fadeIn || h == clipGainUi::Grip::fadeOut)
                cursor = juce::MouseCursor::LeftRightResizeCursor;
        }
        setMouseCursor(cursor);
    }

    void mouseWheelMove(const juce::MouseEvent& e, const juce::MouseWheelDetails& w) override
    {
        if (e.mods.isCommandDown() || e.mods.isCtrlDown())
        {
            zoomAt(scale * std::pow(1.8f, w.deltaY), beatAt(e.x), float(e.x - header));
        }
        else if (e.mods.isShiftDown() || std::abs(w.deltaX) > std::abs(w.deltaY))
            horizontal.setCurrentRangeStart(horizontal.getCurrentRangeStart() - 185 * (w.deltaX != 0 ? w.deltaX : w.deltaY));
        else vertical.setCurrentRangeStart(vertical.getCurrentRangeStart() - 175 * w.deltaY);
    }

    bool keyPressed(const juce::KeyPress& k) override
    {
        if (k.getKeyCode() == juce::KeyPress::escapeKey && drag == Drag::track)
        {
            finishTrackDrag();
            drag = Drag::none;
            return true;
        }
        if (k.getKeyCode() == juce::KeyPress::escapeKey && levelGrip != clipGainUi::Grip::none)
        {
            cancelDirectLevel();
            return true;
        }
        if (k.getKeyCode() == juce::KeyPress::escapeKey && clipDrag)
        {
            cancelClipDrag();
            return true;
        }
        if (k.getKeyCode() == juce::KeyPress::escapeKey &&
            (drag == Drag::group || drag == Drag::marquee || selectedClip()))
        {
            drag = Drag::none;
            clipDrop.reset();
            clearClipSelection();
            return true;
        }
        const auto keyCode = k.getKeyCode();
        const auto mods = k.getModifiers().withoutMouseButtons().getRawFlags();
        if ((keyCode == juce::KeyPress::leftKey || keyCode == juce::KeyPress::rightKey) &&
            (mods == 0 || mods == juce::ModifierKeys::altModifier))
            return nudgeSelection(keyCode == juce::KeyPress::rightKey, k.getModifiers().isAltDown());
        if ((keyCode == juce::KeyPress::upKey || keyCode == juce::KeyPress::downKey) &&
            (mods == juce::ModifierKeys::altModifier || mods == (juce::ModifierKeys::altModifier | juce::ModifierKeys::shiftModifier)) &&
            track() && track()->type == "midi" && !track()->freeze && selectedClip())
        {
            const int step = k.getModifiers().isShiftDown() ? 12 : 1;
            return transposeSelection(keyCode == juce::KeyPress::upKey ? step : -step);
        }
        if (!k.getModifiers().isAnyModifierKeyDown() && track() && !track()->freeze && track()->type == "audio" &&
            selectedClip())
        {
            const auto key = juce::CharacterFunctions::toLowerCase(k.getKeyCode());
            if (key == 'g')
            {
                editClipGain();
                return true;
            }
            if (key == 'x' && owner.onCrossfadeClips)
            {
                if (selectedAddresses().size() > 1) requestAdjacentCrossfades();
                else chooseClipCrossfade(*this, session, track()->id, selectedClip()->id, owner.onCrossfadeClips);
                return true;
            }
        }
        if (k.getKeyCode() == 'F' && k.getModifiers().isShiftDown() && track() &&
            freezeui::eligible(*track()) && owner.onFreeze)
        {
            showFreeze(selected);
            return true;
        }
        if (k.getKeyCode() == juce::KeyPress::deleteKey || k.getKeyCode() == juce::KeyPress::backspaceKey)
            return eraseRegion();
        if (k.getModifiers().isCommandDown() && juce::CharacterFunctions::toLowerCase(k.getKeyCode()) == 'g')
            return groupSelection(!k.getModifiers().isShiftDown());
        if (k.getModifiers().isCommandDown() && juce::CharacterFunctions::toLowerCase(k.getKeyCode()) == 'j')
        {
            if (!k.getModifiers().isShiftDown() && track() && track()->type == "midi") return joinMidiSelection();
            return printSelection(k.getModifiers().isShiftDown() ? clipBatch::Print::reverse : clipBatch::Print::consolidate);
        }
        if (k.getModifiers().isCommandDown() && k.getModifiers().isShiftDown() &&
            juce::CharacterFunctions::toLowerCase(k.getKeyCode()) == 'v' && track())
            return pasteSelection(clipboard, timeline::snap(session, playhead, k.getModifiers().isAltDown(), map), track()->id);
        if (k.getModifiers().isCommandDown())
        {
            const auto key = juce::CharacterFunctions::toLowerCase(k.getKeyCode());
            const bool withAutomation = k.getModifiers().isShiftDown();
            constexpr auto loopCopyMods = juce::ModifierKeys::commandModifier | juce::ModifierKeys::altModifier;
            if (key == 'c' && (mods == loopCopyMods || mods == (loopCopyMods | juce::ModifierKeys::shiftModifier)))
                return copyLoopSelection(withAutomation);
            if (key == 'c') return copySelection(withAutomation);
            if (key == 'd') return duplicate(withAutomation);
            if (key == 'v' && !withAutomation)
                return pasteSelection(clipboard, timeline::snap(session, playhead, k.getModifiers().isAltDown(), map));
            if (key == 'k' && mods == (juce::ModifierKeys::commandModifier | juce::ModifierKeys::altModifier))
                return isolateLoopSelection();
            if (key == 'k' && !withAutomation) return splitRegion(playhead);
            if (mods == juce::ModifierKeys::commandModifier && (key == '[' || key == ']'))
                return trimSelection(key == '[' ? clipBatch::TrimEdge::start : clipBatch::TrimEdge::end);
        }
        if (k.getKeyCode()==juce::KeyPress::returnKey && track() && track()->type=="audio" && selectedClip()) { editTakes();return true; }
        if (k.getKeyCode() == juce::KeyPress::returnKey && track() && track()->type == "midi") { editMidi(); return true; }
        if (k.getModifiers().isAltDown() && track() && (track()->type == "audio" || track()->freeze) &&
            (k.getKeyCode() == juce::KeyPress::upKey || k.getKeyCode() == juce::KeyPress::downKey))
        {
            setWaveScale(juce::jlimit(1.f, 8.f, track()->waveformScale * (k.getKeyCode() == juce::KeyPress::upKey ? 2.f : .5f)));
            return true;
        }
        if (k.getKeyCode() == juce::KeyPress::upKey || k.getKeyCode() == juce::KeyPress::downKey)
        {
            const int direction = k.getKeyCode() == juce::KeyPress::upKey ? -1 : 1;
            for (int next = selected + direction; juce::isPositiveAndBelow(next, int(session.tracks.size())); next += direction)
                if (visibleRows.visible(next)) { setSelected(next); break; }
            return true;
        }
        return false;
    }

private:
    Session& session;
    Arrangement& owner;
    AutomationEnvelope envelope;
    TimelineRuler rangeRuler;
    ConductorLane conductor;
    SectionLane sections;
    ui::Button sectionButton{"Sections"};
    ui::Button conductorToggle{"Conductor"};
    freezeui::Button trackFreeze{true};
    freezeui::Progress freezeProgress;
    juce::String midiEditorId, takeEditorId;
    static constexpr int minRowHeight = 32, maxRowHeight = 560;
    std::vector<int> rowTops { 0 };
    trackVisibility::Rows visibleRows;
    int heightTrack = -1, originalHeight = 0, originalHeightSetting = 0;
    juce::String heightTrackId;
    int ruler=rulerHeight;
    ConductorMap map;
    juce::AudioFormatManager formats;
    juce::AudioThumbnailCache cache { 24 };
    std::map<juce::String, std::unique_ptr<juce::AudioThumbnail>> thumbnails;
    juce::ScrollBar horizontal { false }, vertical { true };
    juce::TextEditor rename;
    std::unique_ptr<NoteWindow> window;
    bool auditionNotes=true;
    std::map<juce::String, midiReferenceNotes::Selection> midiReferences;
    std::unique_ptr<TakeWindow> takeWindow;
    std::unique_ptr<ClipLevelWindow> levelWindow;
    juce::String levelTrack,levelClip,levelPreviewTrack,levelDragTrack,levelDragId;
    std::map<juce::String,Clip> levelDrafts;
    std::vector<ClipGainEdit> levelGesture;
    clipGainUi::Grip levelGrip=clipGainUi::Grip::none; double levelStartBeat=0;
    std::unique_ptr<MidiTakeWindow> midiTakesWindow;
    juce::String midiTakesTrackId,midiTakesClipId;
    std::map<std::pair<juce::String,juce::String>,std::vector<comp::VisibleRange>> compSegments;
    std::map<std::pair<juce::String,juce::String>,std::vector<MidiCompRange>> midiSections;
    juce::Rectangle<int> previousBounds;
    int header = 166, rowHeight = 57, right = 180, bottom = 40, region = -1;
    juce::File viewProject;juce::String viewManifest;bool followSongFit=false,requestSongFit=false;
    bool autoFit = true, automation = false, explicitTarget = false, changedByDrag = false, renamingRegion = false;
    double playhead = 0, originalBeat = 0, originalLength = 0;
    enum class Drag { none, seek, clip, resize, stretch, height, marquee, group, track } drag = Drag::none;
    juce::File trackDragProject;
    juce::String trackDragSource;
    std::optional<int> trackDropGap;
    bool trackDragScrolling = false;

    std::optional<int> trackGapAt(juce::Point<int> point) const
    {
        if (point.x < 0 || point.x >= right || point.y < ruler || point.y >= bottom ||
            trackDragProject != sessionFile(session)) return {};
        const auto from = trackOrder::index(session, trackDragSource);
        if (from < 0 || rowTops.size() != session.tracks.size() + 1) return {};
        const int hovered = indexAt(point.y);
        const int gap = hovered < 0 ? int(session.tracks.size())
                                  : hovered + (point.y >= row(hovered).getCentreY() ? 1 : 0);
        return (gap == from || gap == from + 1) ? std::optional<int>{} : std::optional<int>{gap};
    }

    void updateTrackDrag(juce::Point<int> point)
    {
        if (!trackDragScrolling) juce::Component::beginDragAutoRepeat(35);
        trackDragScrolling = true;
        if (point.x >= 0 && point.x < right && point.y >= ruler && point.y < bottom)
        {
            const auto nearTop = point.y - ruler;
            const auto nearBottom = bottom - 1 - point.y;
            if (nearTop < 20) vertical.setCurrentRangeStart(vertical.getCurrentRangeStart() - (20 - nearTop) / 2.);
            else if (nearBottom < 20) vertical.setCurrentRangeStart(vertical.getCurrentRangeStart() + (20 - nearBottom) / 2.);
        }
        trackDropGap = trackGapAt(point);
        repaint();
    }

    void finishTrackDrag()
    {
        if (trackDragScrolling) juce::Component::beginDragAutoRepeat(0);
        const bool hadGap = trackDropGap.has_value();
        trackDragScrolling = false;
        trackDropGap.reset();
        trackDragSource.clear();
        if (hadGap) repaint();
    }
    struct ClipDrag
    {
        clipBatch::Address address;
        Clip preview;
        std::vector<comp::VisibleRange> segments;
        bool prepareAudio;
    };
    std::optional<ClipDrag> clipDrag;
    struct ClipDrop
    {
        int hovered;
        bool down;
        std::map<juce::String, juce::String> tracks;
        juce::String issue;
    };
    std::optional<ClipDrop> clipDrop;
    void cancelClipDrag()
    {
        clipDrag.reset();
        clipDrop.reset();
        drag = Drag::none;
        changedByDrag = false;
        repaint();
    }
    clipBatch::Selection clipSelection;
    std::map<juce::String, size_t> groupSizes;
    clipBatch::Address selectionFocus, moveFocus;
    clipBatch::Clipboard clipboard;
    juce::Point<int> marqueeStart, marqueePoint;
    juce::Range<double> moveSpan;
    double moveDelta = 0.;
    bool batchPending = false;
    std::uint64_t clipFocusRevision = 0;

  public:
    void showProgress(int index, double value)
    {
        if (freezeProgress.set(session, index, value))
        {
            updateFreezeButton();
            repaint();
        }
    }

  private:
    juce::Rectangle<int> freezeBox(int index) const
    {
        auto r = row(index);
        return {header - 28, r.getY() + 1, 24, juce::jmin(24, juce::jmax(16, r.getHeight() - 17))};
    }
    void showFreeze(int index)
    {
        if (juce::isPositiveAndBelow(index, int(session.tracks.size())))
            freezeui::showMenu(*this, freezeBox(index), session, index, freezeProgress, owner.onFreeze);
    }
    void updateFreezeButton()
    {
        const auto *t = track();
        bool visible =
            t && owner.onFreeze && freezeui::eligible(*t) && rowTops.size() == session.tracks.size() + 1;
        if (visible)
        {
            auto area = freezeBox(selected);
            visible = area.getY() >= ruler && area.getBottom() <= bottom;
            if (visible)
            {
                trackFreeze.setBounds(area);
                trackFreeze.show(*t, freezeProgress);
            }
        }
        trackFreeze.setVisible(visible);
    }
    Track* track() const
    {
        return juce::isPositiveAndBelow(selected, int(session.tracks.size())) ? &session.tracks[size_t(selected)] : nullptr;
    }
    Clip* selectedClip() const
    {
        auto* t = track();
        return t && juce::isPositiveAndBelow(region, int(t->clips.size())) ? &t->clips[size_t(region)] : nullptr;
    }

    clipBatch::Address primaryAddress() const
    {
        const auto *clip = selectedClip();
        return clip ? clipBatch::Address{track()->id, clip->id} : clipBatch::Address{};
    }

    clipBatch::Selection selectedAddresses() const
    {
        if (!clipSelection.empty()) return clipSelection;
        if (selectedClip()) return {primaryAddress()};
        return {};
    }

    std::pair<int, int> locate(const clipBatch::Address &address) const
    {
        const auto t = std::find_if(session.tracks.begin(), session.tracks.end(), [&](const Track &item) { return item.id == address.track; });
        if (t == session.tracks.end()) return {-1, -1};
        const auto c = std::find_if(t->clips.begin(), t->clips.end(), [&](const Clip &item) { return item.id == address.clip; });
        return {int(t - session.tracks.begin()), c == t->clips.end() ? -1 : int(c - t->clips.begin())};
    }

    juce::Range<double> spanOf(const clipBatch::Selection &selection) const
    {
        juce::Range<double> span;
        if (selection.empty()) return span;
        for (const auto &track : session.tracks)
            for (const auto &clip : track.clips)
                if (selection.count({track.id, clip.id}))
                {
                    const juce::Range<double> extent(clip.beat, clip.beat + clip.length);
                    span = span.isEmpty() ? extent : span.getUnionWith(extent);
                }
        return span;
    }

    void clearClipSelection()
    {
        ++clipFocusRevision;
        clipSelection.clear();
        selectionFocus = {};
        region = -1;
        if (owner.onSelectionChange) owner.onSelectionChange();
        repaint();
    }

    void focusClipSelection(clipBatch::Address wanted)
    {
        if (clipSelection.empty())
        {
            clearClipSelection();
            return;
        }
        if (clipSelection.count(wanted) == 0)
        {
            const auto found = std::find_if(clipSelection.begin(), clipSelection.end(), [&](const auto &item) { return item.track == wanted.track; });
            wanted = found == clipSelection.end() ? *clipSelection.begin() : *found;
        }
        selectionFocus = wanted;
        const auto [t, c] = locate(wanted);
        if (c < 0) return;
        setSelected(t, !visibleRows.visible(t), true);
        region = c;
        if (clipSelection.size() == 1) clipSelection.clear();
        if (owner.onSelectionChange) owner.onSelectionChange();
    }

    juce::Rectangle<int> marqueeArea(juce::Point<int> end) const
    {
        return juce::Rectangle<int>::leftTopRightBottom(std::min(marqueeStart.x, end.x), std::min(marqueeStart.y, end.y),
                                                        std::max(marqueeStart.x, end.x) + 1, std::max(marqueeStart.y, end.y) + 1)
            .getIntersection({header, ruler, right - header, bottom - ruler});
    }

    void beginMarquee(juce::Point<int> point, const clipBatch::Selection &previous)
    {
        drag = Drag::marquee;
        marqueeStart = marqueePoint = point;
        clipSelection = previous;
    }

    void finishMarquee(juce::Point<int> end)
    {
        const auto box = marqueeArea(end);
        if (box.isEmpty()) return;
        const auto startBeat = beatAt(box.getX()), endBeat = beatAt(box.getRight());
        std::set<juce::String> groups;
        for (int i = 0; i < int(session.tracks.size()); ++i)
        {
            const auto &t = session.tracks[size_t(i)];
            if (!clipBatch::editable(t) || !row(i).intersects(box)) continue;
            for (const auto &clip : t.clips)
                if (clip.beat < endBeat && clip.beat + clip.length > startBeat)
                {
                    clipSelection.insert({t.id, clip.id});
                    if (clip.clipGroupId.isNotEmpty()) groups.insert(clip.clipGroupId);
                }
        }
        for (const auto &group : groups)
        {
            const auto members = clipBatch::groupMembers(session, group);
            clipSelection.insert(members.begin(), members.end());
        }
        focusClipSelection(selectionFocus);
    }

    void paintSelectionGesture(juce::Graphics &g) const
    {
        if (!clipDrop && drag != Drag::marquee && (drag != Drag::group || moveDelta == 0.)) return;
        juce::Graphics::ScopedSaveState saved(g);
        g.reduceClipRegion({header, ruler, right - header, bottom - ruler});
        if (drag == Drag::marquee)
        {
            const auto area = marqueeArea(marqueePoint);
            g.setColour(accent.withAlpha(.13f)); g.fillRect(area);
            g.setColour(accent.withAlpha(.8f)); g.drawRect(area);
            return;
        }
        if (clipDrop && clipDrop->issue.isNotEmpty())
        {
            const auto lane = row(clipDrop->hovered).withLeft(header);
            if (!lane.isEmpty())
            {
                g.setColour(juce::Colour(0xfffb7775).withAlpha(.22f));
                g.fillRect(lane);
            }
            return;
        }
        const auto delta = drag == Drag::group ? moveDelta :
                           clipDrag ? clipDrag->preview.beat - originalBeat : 0.;
        const auto paintGhost = [&](const clipBatch::Address& item) {
            const auto [t, c] = locate(item);
            if (c < 0) return;
            const auto &clip = session.tracks[size_t(t)].clips[size_t(c)];
            auto target = t;
            if (clipDrop)
            {
                const auto found = clipDrop->tracks.find(item.track);
                if (found == clipDrop->tracks.end()) return;
                target = trackOrder::index(session, found->second);
            }
            const auto lane = row(target);
            if (lane.isEmpty()) return;
            const float start = xFor(clip.beat + delta), end = xFor(clip.beat + clip.length + delta);
            const juce::Rectangle<float> box(start + 1.f, float(lane.getY() + 3), std::max(1.f, end - start - 2.f), float(lane.getHeight() - 7));
            g.setColour(accent.withAlpha(.22f)); g.fillRoundedRectangle(box, 2.5f);
            g.setColour(accent); g.drawRoundedRectangle(box.reduced(.5f), 2.5f, 1.3f);
        };
        if (drag == Drag::group)
            for (const auto& item : clipSelection) paintGhost(item);
        else if (clipDrag) paintGhost(clipDrag->address);
    }

    void updateClipDrop(int y, const clipBatch::Address& focus, const clipBatch::Selection& clips)
    {
        const auto from = trackOrder::index(session, focus.track);
        const auto hovered = indexAt(y);
        if (from < 0 || hovered == from)
        {
            clipDrop.reset();
            return;
        }
        if (clipDrop && clipDrop->hovered == hovered) return;
        ClipDrop drop{hovered, hovered > from, {}, {}};
        const auto reject = [&](const juce::String& issue) {
            drop.issue = issue;
            clipDrop = std::move(drop);
        };
        if (!visibleRows.visible(hovered))
            return reject("Drop the clips on visible audio or instrument tracks.");
        std::vector<int> visible;
        std::vector<int> positions(session.tracks.size(), -1);
        for (int i = 0; i < int(session.tracks.size()); ++i)
            if (visibleRows.visible(i))
            {
                positions[size_t(i)] = int(visible.size());
                visible.push_back(i);
            }
        if (positions[size_t(from)] < 0) return reject("Reveal the selected tracks before moving their clips.");
        const auto displacement = positions[size_t(hovered)] - positions[size_t(from)];
        for (const auto& clip : clips)
        {
            if (drop.tracks.count(clip.track)) continue;
            const auto source = trackOrder::index(session, clip.track);
            if (source < 0 || positions[size_t(source)] < 0)
                return reject("Reveal the selected tracks before moving their clips.");
            const auto target = positions[size_t(source)] + displacement;
            if (!juce::isPositiveAndBelow(target, int(visible.size())))
                return reject("The selection would extend beyond the available tracks.");
            const auto& destination = session.tracks[size_t(visible[size_t(target)])];
            if (!clipBatch::editable(destination) || destination.type != session.tracks[size_t(source)].type)
                return reject("Each destination must be an editable track of the same type.");
            drop.tracks.emplace(clip.track, destination.id);
        }
        clipDrop = std::move(drop);
    }

    void moveClipsToDrop(const ClipDrop& drop, const clipBatch::Selection& clips, clipBatch::Address focus, double delta)
    {
        if (batchPending) return;
        if (drop.issue.isNotEmpty()) { clipStatus(drop.issue); return; }
        auto next = session;
        if (delta != 0.)
            if (auto result = clipBatch::move(next, clips, delta, map); result.failed())
            {
                clipStatus(result.getErrorMessage());
                return;
            }
        std::map<int, clipBatch::Selection> byTrack;
        bool prepareAudio = false;
        for (const auto& clip : clips)
        {
            const auto [track, index] = locate(clip);
            if (index < 0 || !drop.tracks.count(clip.track))
            {
                clipStatus("The selection changed before the clips could move.");
                return;
            }
            byTrack[track].insert(clip);
            prepareAudio |= elastic::hasSettings(session.tracks[size_t(track)].clips[size_t(index)]);
        }
        std::vector<int> order;
        for (const auto& lane : byTrack) order.push_back(lane.first);
        // Move the outermost lane first so a selected target is clear for the following lane.
        if (drop.down) std::reverse(order.begin(), order.end());
        clipBatch::Selection after;
        for (int index : order)
        {
            const auto& destination = drop.tracks.at(session.tracks[size_t(index)].id);
            clipBatch::Selection moved;
            bool warped = false;
            if (auto result = clipBatch::moveToTrack(next, byTrack.at(index), destination, moved, warped); result.failed())
            {
                clipStatus(result.getErrorMessage());
                return;
            }
            prepareAudio |= warped;
            after.merge(moved);
        }
        focus.track = drop.tracks.at(focus.track);
        commitBatch(std::move(next), prepareAudio, std::move(after), focus);
    }

    void clipStatus(const juce::String &text)
    {
        if (owner.onClipBatchMessage) owner.onClipBatchMessage(text);
    }

    bool lockedSelection() const
    {
        for (const auto &address : clipSelection)
        {
            const auto [channel, clip] = locate(address);
            if (clip < 0 || !clipBatch::editable(session.tracks[size_t(channel)])) return true;
        }
        return false;
    }

    bool groupSelection(bool grouped)
    {
        const auto selection = selectedAddresses();
        if (batchPending || selection.empty() || (grouped && selection.size() < 2)) return false;
        bool edited = false;
        if (auto result = clipBatch::setGrouped(session, selection, grouped, edited); result.failed())
            clipStatus(result.getErrorMessage());
        else if (edited)
        {
            if (owner.onClipGroupsChanged) owner.onClipGroupsChanged();
            else if (owner.onChange) owner.onChange();
            refresh();
            clipStatus(grouped ? "Grouped " + juce::String(int(selection.size())) + " clips" : "Removed clip grouping");
        }
        return true;
    }

    bool canPrintSelection() const
    {
        if (!owner.onPrintClips || batchPending || !selectedClip()) return false;
        const auto selection = selectedAddresses();
        return std::all_of(selection.begin(), selection.end(), [&](const auto &member) {
            const auto [channel, clip] = locate(member);
            return clip >= 0 && session.tracks[size_t(channel)].type == "audio" && !session.tracks[size_t(channel)].freeze;
        });
    }

    bool printSelection(clipBatch::Print kind)
    {
        if (!canPrintSelection()) return false;
        batchPending = true;
        const auto focus = primaryAddress();
        const auto revision = clipFocusRevision;
        const auto project = sessionFile(session);
        owner.onPrintClips(kind, selectedAddresses(), [safe = SafePointer<Canvas>(this), focus, revision, project, kind]
                                 (juce::Result result, clipBatch::Selection created) {
            if (!safe) return;
            safe->batchPending = false;
            if (sessionFile(safe->session) != project) return;
            if (result.failed()) { safe->clipStatus(result.getErrorMessage()); return; }
            if (safe->clipFocusRevision == revision)
            {
                safe->clipSelection = std::move(created);
                safe->focusClipSelection(focus);
            }
            safe->refresh();
            safe->clipStatus(kind == clipBatch::Print::reverse ? "Reversed audio. Originals are in Previous saves."
                                                             : "Consolidated audio. Originals are in Previous saves.");
        });
        return true;
    }

    void commitBatch(Session next, bool prepareWarp, clipBatch::Selection after, clipBatch::Address focus,
                     bool includeTrackAutomation = false, juce::String success = {})
    {
        batchPending = true;
        const auto focusRevision = clipFocusRevision;
        const auto project = sessionFile(session);
        auto done = [safe = SafePointer<Canvas>(this), focusRevision, after = std::move(after), focus, project,
                     includeTrackAutomation, success = std::move(success)](juce::Result result) mutable {
            if (!safe) return;
            safe->batchPending = false;
            if (sessionFile(safe->session) != project) return;
            if (result.failed()) { safe->clipStatus(result.getErrorMessage()); return; }
            if (safe->clipFocusRevision == focusRevision)
            {
                safe->clipSelection = std::move(after);
                safe->focusClipSelection(focus);
            }
            safe->refresh();
            if (success.isNotEmpty()) safe->clipStatus(success);
            else if (includeTrackAutomation) safe->clipStatus("Pasted clips and track automation");
        };
        if (owner.onCommitClipBatch)
            owner.onCommitClipBatch(std::move(next), prepareWarp, std::move(done), includeTrackAutomation);
        else
        {
            session = std::move(next);
            done(juce::Result::ok());
            if (owner.onChange) owner.onChange();
        }
    }

    bool copySelection(bool withAutomation = false, std::optional<juce::Range<double>> loop = {})
    {
        const auto selection = selectedAddresses();
        if (selection.empty()) return false;
        if (loop && (batchPending || drag != Drag::none || levelGrip != clipGainUi::Grip::none)) return true;
        const auto result = loop ? clipBatch::captureLoop(session, selection, *loop, map, clipboard, withAutomation)
                                 : clipBatch::capture(session, selection, clipboard, withAutomation);
        if (result.failed())
            clipStatus(result.getErrorMessage());
        else
        {
            const auto count = int(clipboard.entries.size());
            clipStatus("Copied " + juce::String(count) + (count == 1 ? " clip" : " clips") +
                       (loop ? " inside loop" : "") + (clipboard.automation.empty() ? "" : " with track automation"));
        }
        return true;
    }

    bool copyLoopSelection(bool withAutomation)
    {
        return copySelection(withAutomation, timeline::bounds(session, true, map));
    }

    bool pasteSelection(const clipBatch::Clipboard &material, double at, const juce::String &destination = {})
    {
        if (material.entries.empty()) return false;
        if (batchPending) return true;
        auto next = session;
        clipBatch::Selection created;
        if (auto result = clipBatch::paste(next, material, at, map, created, destination); result.failed())
            clipStatus(result.getErrorMessage());
        else commitBatch(std::move(next), material.warped, std::move(created), primaryAddress(), !material.automation.empty());
        return true;
    }

    void requestRepeat()
    {
        using namespace juce;
        const auto selection = selectedAddresses();
        if (batchPending || selection.empty() || lockedSelection()) return;
        auto* dialog = new AlertWindow("Repeat clips", "Add copies directly after the selected phrase.",
                                       MessageBoxIconType::NoIcon, this);
        dialog->addTextEditor("copies", "3", "New copies");
        dialog->addComboBox("contents", {"Clips and track automation", "Clips only"}, "Contents");
        dialog->getComboBoxComponent("contents")->setSelectedId(1, dontSendNotification);
        dialog->addButton("Repeat", 1, KeyPress(KeyPress::returnKey));
        dialog->addButton("Cancel", 0, KeyPress(KeyPress::escapeKey));
        auto* copies = dialog->getTextEditor("copies");
        copies->setInputRestrictions(3, "0123456789");
        copies->setSelectAllWhenFocused(true);
        dialog->enterModalState(true, ModalCallbackFunction::create(
            [safe = SafePointer<Canvas>(this), form = SafePointer<AlertWindow>(dialog), selection,
             project = sessionFile(session)](int choice) {
                if (choice != 1 || !safe || !form || safe->batchPending || sessionFile(safe->session) != project) return;
                if (safe->selectedAddresses() != selection)
                {
                    safe->clipStatus("Select the intended clips and open Repeat clips again.");
                    return;
                }
                const auto count = form->getTextEditorContents("copies").getIntValue();
                const bool automation = form->getComboBoxComponent("contents")->getSelectedId() == 1;
                Session next;
                clipBatch::Repetition repeated;
                if (auto result = clipBatch::repeat(safe->session, selection, count, automation, safe->map, next, repeated);
                    result.failed())
                    safe->clipStatus(result.getErrorMessage());
                else
                    safe->commitBatch(std::move(next), repeated.prepareWarp, std::move(repeated.copies), safe->primaryAddress(),
                                      repeated.includeAutomation, "Created " + String(count) + (count == 1 ? " copy." : " copies."));
            }), true);
        copies->grabKeyboardFocus();
    }

    void moveSelectionTo(const juce::String &destination)
    {
        if (batchPending) return;
        auto next = session;
        clipBatch::Selection moved;
        bool warped = false;
        auto focus = primaryAddress();
        if (auto result = clipBatch::moveToTrack(next, selectedAddresses(), destination, moved, warped); result.failed())
        {
            clipStatus(result.getErrorMessage());
            return;
        }
        focus.track = destination;
        commitBatch(std::move(next), warped, std::move(moved), focus);
    }

    void moveSelection()
    {
        if (batchPending || spanOf(clipSelection) != moveSpan || clipSelection.count(moveFocus) == 0) return;
        moveSelectionBy(moveDelta, clipSelection, moveFocus);
    }

    bool joinMidiSelection()
    {
        const auto selection = selectedAddresses();
        if (selection.empty()) return false;
        if (batchPending || drag != Drag::none || levelGrip != clipGainUi::Grip::none) return true;
        auto next = session;
        clipBatch::Selection joined;
        if (auto result = clipBatch::joinMidi(next, selection, joined); result.failed())
            clipStatus(result.getErrorMessage());
        else
        {
            auto focus = primaryAddress();
            const auto found = std::find_if(joined.begin(), joined.end(), [&](const auto& address) {
                return address.track == focus.track;
            });
            if (found != joined.end()) focus = *found;
            commitBatch(std::move(next), false, std::move(joined), focus);
        }
        return true;
    }

    double nudgeTarget(double beat, bool later, bool fine) const
    {
        if (fine || timeline::step(session) <= 0.)
            return std::max(0., beat + (later ? 1. : -1.) / 96.);

        constexpr double tolerance = 1.e-9;
        int bar = map.barAt(beat + tolerance);
        if (!later && bar > 0 && beat <= map.barStart(bar) + tolerance)
            --bar;
        const auto start = map.barStart(bar);
        const auto step = timeline::step(session, start, map);
        if (later)
        {
            const auto index = std::floor((beat - start + tolerance) / step) + 1.;
            return std::min(map.barStart(bar + 1), start + index * step);
        }
        const auto index = std::ceil((beat - start - tolerance) / step) - 1.;
        return std::max(start, start + index * step);
    }

    bool nudgeSelection(bool later, bool fine = false)
    {
        const auto* clip = selectedClip();
        if (!clip) return false;
        if (batchPending || drag != Drag::none || levelGrip != clipGainUi::Grip::none) return true;
        const auto delta = nudgeTarget(clip->beat, later, fine) - clip->beat;
        if (delta != 0.)
            moveSelectionBy(delta, selectedAddresses(), primaryAddress());
        return true;
    }

    bool transposeSelection(int semitones)
    {
        auto selection = selectedAddresses();
        if (selection.empty()) return false;
        if (batchPending || drag != Drag::none || levelGrip != clipGainUi::Grip::none) return true;
        auto next = session;
        bool changed = false;
        if (auto result = clipBatch::transposeMidi(next, selection, semitones, changed); result.failed())
            clipStatus(result.getErrorMessage());
        else if (changed)
            commitBatch(std::move(next), false, std::move(selection), primaryAddress());
        return true;
    }

    void requestTranspose()
    {
        using namespace juce;
        const auto selection = selectedAddresses();
        if (batchPending || selection.empty()) return;
        auto* dialog = new AlertWindow(selection.size() == 1 ? "Transpose MIDI clip" : "Transpose MIDI clips",
            "Shift the notes and polyphonic pressure in the selected clips and their takes.", MessageBoxIconType::NoIcon, this);
        dialog->addTextEditor("semitones", "0", "Semitones");
        dialog->addButton("Transpose", 1, KeyPress(KeyPress::returnKey));
        dialog->addButton("Cancel", 0, KeyPress(KeyPress::escapeKey));
        auto* editor = dialog->getTextEditor("semitones");
        editor->setInputRestrictions(4, "+-0123456789");
        editor->setSelectAllWhenFocused(true);
        dialog->enterModalState(true, ModalCallbackFunction::create(
            [safe = SafePointer<Canvas>(this), form = SafePointer<AlertWindow>(dialog), selection, project = sessionFile(session)](int result) {
                if (result != 1 || !safe || !form || sessionFile(safe->session) != project) return;
                if (safe->selectedAddresses() != selection)
                {
                    safe->clipStatus("Select the intended clips and open Transpose again.");
                    return;
                }
                const auto entered = form->getTextEditorContents("semitones").trim();
                const auto value = entered.startsWithChar('-') || entered.startsWithChar('+') ? entered.substring(1) : entered;
                if (value.isEmpty() || !value.containsOnly("0123456789"))
                    safe->clipStatus("Enter a whole number of semitones.");
                else safe->transposeSelection(entered.startsWithChar('-') ? -value.getIntValue() : value.getIntValue());
            }), true);
        editor->grabKeyboardFocus();
    }

    void requestClipGainAdjustment()
    {
        using namespace juce;
        const auto selection = selectedAddresses();
        if (batchPending || selection.empty() || lockedSelection()) return;
        auto* dialog = new AlertWindow("Adjust clip gain",
            "Raise or lower each selected clip by the same amount before track effects.",
            MessageBoxIconType::NoIcon, this);
        dialog->addTextEditor("amount", "0", "Gain adjustment (dB)");
        dialog->addButton("Apply", 1, KeyPress(KeyPress::returnKey));
        dialog->addButton("Cancel", 0, KeyPress(KeyPress::escapeKey));
        auto* editor = dialog->getTextEditor("amount");
        editor->setSelectAllWhenFocused(true);
        dialog->enterModalState(true, ModalCallbackFunction::create(
            [safe = SafePointer<Canvas>(this), form = SafePointer<AlertWindow>(dialog), selection,
             project = sessionFile(session)](int result) {
                if (result != 1 || !safe || !form || safe->batchPending || sessionFile(safe->session) != project) return;
                if (safe->selectedAddresses() != selection)
                {
                    safe->clipStatus("Select the intended audio clips and open Adjust clip gain again.");
                    return;
                }
                const auto amount = automation::quantity(form->getTextEditorContents("amount"));
                if (!amount || (!amount->unit.isEmpty() && !amount->unit.equalsIgnoreCase("dB")))
                {
                    safe->clipStatus("Enter a gain adjustment in dB.");
                    return;
                }
                auto next = safe->session;
                bool changed = false;
                if (auto applied = clipBatch::adjustAudioGain(next, selection, amount->value, changed); applied.failed())
                    safe->clipStatus(applied.getErrorMessage());
                else if (changed)
                {
                    safe->cancelLevelPreview();
                    safe->commitBatch(std::move(next), false, selection, safe->primaryAddress(), false, "Adjusted clip gain");
                }
            }), true);
        editor->grabKeyboardFocus();
    }

    void requestAudioTranspose()
    {
        using namespace juce;
        const auto selection = selectedAddresses();
        if (batchPending || selection.empty() || lockedSelection()) return;
        auto* dialog = new AlertWindow("Transpose audio clips", "Enter the same pitch change for each selected clip.",
                                       MessageBoxIconType::NoIcon, this);
        dialog->addTextEditor("amount", "0", "Semitones or cents (e.g. +35 cents)");
        dialog->addButton("Transpose", 1, KeyPress(KeyPress::returnKey));
        dialog->addButton("Cancel", 0, KeyPress(KeyPress::escapeKey));
        auto* editor = dialog->getTextEditor("amount");
        editor->setSelectAllWhenFocused(true);
        dialog->enterModalState(true, ModalCallbackFunction::create(
            [safe = SafePointer<Canvas>(this), form = SafePointer<AlertWindow>(dialog), selection,
             project = sessionFile(session)](int result) {
                if (result != 1 || !safe || !form || safe->batchPending || sessionFile(safe->session) != project) return;
                if (safe->selectedAddresses() != selection)
                {
                    safe->clipStatus("Select the intended audio clips and open Transpose again.");
                    return;
                }
                const auto amount = automation::quantity(form->getTextEditorContents("amount"));
                if (!amount) { safe->clipStatus("Enter a change in semitones or cents."); return; }
                const auto unit = amount->unit.toLowerCase();
                const bool cents = unit == "cents" || unit == "cent" || unit == "c";
                if (!cents && unit.isNotEmpty() && unit != "st" && unit != "semitone" && unit != "semitones")
                {
                    safe->clipStatus("Enter a change in semitones or cents.");
                    return;
                }
                auto next = safe->session;
                bool changed = false;
                if (auto applied = clipBatch::transposeAudio(next, selection, cents ? amount->value / 100. : amount->value, changed);
                    applied.failed()) safe->clipStatus(applied.getErrorMessage());
                else if (changed)
                    safe->commitBatch(std::move(next), true, selection, safe->primaryAddress(), false, "Transposed audio clips");
            }), true);
        editor->grabKeyboardFocus();
    }

    void requestAudioSourceSlip()
    {
        using namespace juce;
        const auto selection = selectedAddresses();
        if (batchPending || selection.empty() || lockedSelection()) return;
        auto* dialog = new AlertWindow("Slip audio sources", "Positive values read later in the source. Negative values read earlier.",
                                       MessageBoxIconType::NoIcon, this);
        dialog->addTextEditor("amount", "0", "Source shift (ms)");
        dialog->addButton("Slip", 1, KeyPress(KeyPress::returnKey));
        dialog->addButton("Cancel", 0, KeyPress(KeyPress::escapeKey));
        auto* editor = dialog->getTextEditor("amount");
        editor->setSelectAllWhenFocused(true);
        dialog->enterModalState(true, ModalCallbackFunction::create(
            [safe = SafePointer<Canvas>(this), form = SafePointer<AlertWindow>(dialog), selection,
             project = sessionFile(session)](int result) {
                if (result != 1 || !safe || !form || safe->batchPending || sessionFile(safe->session) != project) return;
                if (safe->selectedAddresses() != selection)
                {
                    safe->clipStatus("Select the intended audio clips and open Slip audio sources again.");
                    return;
                }
                const auto amount = automation::quantity(form->getTextEditorContents("amount"));
                if (!amount || (amount->unit.isNotEmpty() && !amount->unit.equalsIgnoreCase("ms")))
                {
                    safe->clipStatus("Enter a source shift in milliseconds.");
                    return;
                }
                auto next = safe->session;
                const ConductorMap clock(next);
                const auto sourceBounds = [&](const Clip& clip, Range<double>& bounds) {
                    return elasticAudio::sourceBounds(next, clip, bounds);
                };
                bool changed = false, warped = false;
                if (auto applied = clipBatch::slipAudioSources(next, selection, amount->value * .001, clock,
                                                               sourceBounds, changed, warped); applied.failed())
                    safe->clipStatus(applied.getErrorMessage());
                else if (changed)
                    safe->commitBatch(std::move(next), warped, selection, safe->primaryAddress(), false, "Slipped audio sources");
            }), true);
        editor->grabKeyboardFocus();
    }

    void requestMidiQuantize()
    {
        using namespace juce;
        const auto selection = selectedAddresses();
        if (batchPending || selection.empty()) return;
        if (session.snapGrid <= 0.)
        {
            clipStatus("Set Snap to a grid before quantizing.");
            return;
        }
        auto* dialog = new AlertWindow("Quantize MIDI clips", "Move note starts toward the current project grid.",
                                       MessageBoxIconType::NoIcon, this);
        dialog->addComboBox("strength", {"25%", "50%", "75%", "100%"}, "Strength");
        dialog->getComboBoxComponent("strength")->setSelectedId(4, dontSendNotification);
        dialog->addButton("Quantize", 1, KeyPress(KeyPress::returnKey));
        dialog->addButton("Cancel", 0, KeyPress(KeyPress::escapeKey));
        dialog->enterModalState(true, ModalCallbackFunction::create(
            [safe = SafePointer<Canvas>(this), form = SafePointer<AlertWindow>(dialog), selection,
             project = sessionFile(session), grid = session.snapGrid, triplets = session.tripletGrid](int result) {
                if (result != 1 || !safe || !form || safe->batchPending || sessionFile(safe->session) != project) return;
                if (safe->selectedAddresses() != selection || safe->session.snapGrid != grid || safe->session.tripletGrid != triplets)
                {
                    safe->clipStatus("The selection or grid changed. Open Quantize again.");
                    return;
                }
                auto next = safe->session;
                const auto strength = form->getComboBoxComponent("strength")->getSelectedId() * .25;
                bool changed = false;
                if (auto applied = clipBatch::quantizeMidi(next, selection, strength, changed); applied.failed())
                    safe->clipStatus(applied.getErrorMessage());
                else if (changed)
                    safe->commitBatch(std::move(next), false, selection, safe->primaryAddress());
                else
                    safe->clipStatus("No note starts changed.");
            }), true);
    }

    void requestAdjacentCrossfades()
    {
        using namespace juce;
        const auto selection = selectedAddresses();
        if (batchPending || selection.size() < 2 || lockedSelection()) return;
        auto* dialog = new AlertWindow("Crossfade adjacent clips",
            String::fromUTF8(u8"Apply linked fades to selected joins using the clips’ overlap or available source handles."),
            MessageBoxIconType::NoIcon, this);
        dialog->addTextEditor("duration", "0.025", "Duration (quarter-note beats)");
        dialog->addComboBox("curve", {"Linear", "Equal power", "Smooth"}, "Curve");
        dialog->getComboBoxComponent("curve")->setSelectedId(2, dontSendNotification);
        dialog->addButton("Crossfade", 1, KeyPress(KeyPress::returnKey));
        dialog->addButton("Cancel", 0, KeyPress(KeyPress::escapeKey));
        auto* editor = dialog->getTextEditor("duration");
        editor->setSelectAllWhenFocused(true);
        dialog->enterModalState(true, ModalCallbackFunction::create(
            [safe = SafePointer<Canvas>(this), form = SafePointer<AlertWindow>(dialog), selection,
             project = sessionFile(session)](int result) {
                if (result != 1 || !safe || !form || safe->batchPending || sessionFile(safe->session) != project) return;
                if (safe->selectedAddresses() != selection)
                {
                    safe->clipStatus("Select the intended clips and open Crossfade again.");
                    return;
                }
                const auto duration = automation::quantity(form->getTextEditorContents("duration"));
                if (!duration || (!duration->unit.isEmpty() && !duration->unit.equalsIgnoreCase("beats") &&
                                  !duration->unit.equalsIgnoreCase("beat")))
                {
                    safe->clipStatus("Enter a positive crossfade duration in beats.");
                    return;
                }
                auto next = safe->session;
                int joined = 0;
                bool warped = false;
                const auto law = FadeLaw(form->getComboBoxComponent("curve")->getSelectedId() - 1);
                if (auto applied = clipBatch::crossfadeAdjacentAudio(next, selection, duration->value, law, joined, warped); applied.failed())
                    safe->clipStatus(applied.getErrorMessage());
                else
                {
                    safe->cancelLevelPreview();
                    const auto status = "Crossfaded " + String(joined) + (joined == 1 ? " join" : " joins");
                    safe->commitBatch(std::move(next), warped, selection, safe->primaryAddress(), false, status);
                }
            }), true);
        editor->grabKeyboardFocus();
    }

    void requestAutomationMove()
    {
        using namespace juce;
        const auto selection = selectedAddresses();
        if (batchPending || selection.empty() || lockedSelection()) return;
        const auto span = spanOf(selection);
        const auto defaultStart = timeline::musicalPosition(playhead, map);
        auto* dialog = new AlertWindow("Move clips and automation",
            "Enter where the earliest selected clip starts. The selected clips keep their spacing.",
            MessageBoxIconType::NoIcon, this);
        dialog->addTextEditor("start", defaultStart, "New start (bar.beat.tick)");
        dialog->addButton("Move", 1, KeyPress(KeyPress::returnKey));
        dialog->addButton("Cancel", 0, KeyPress(KeyPress::escapeKey));
        auto* editor = dialog->getTextEditor("start");
        editor->setInputRestrictions(28, "0123456789.");
        editor->setSelectAllWhenFocused(true);
        dialog->enterModalState(true, ModalCallbackFunction::create(
            [safe = SafePointer<Canvas>(this), form = SafePointer<AlertWindow>(dialog), selection,
             span, focus = primaryAddress(), project = sessionFile(session)](int result) {
                if (result != 1 || !safe || !form || safe->batchPending || sessionFile(safe->session) != project) return;
                if (safe->selectedAddresses() != selection || safe->spanOf(selection) != span)
                {
                    safe->clipStatus("The selected clips changed. Open the move again.");
                    return;
                }
                const auto start = timeline::parseMusicalPosition(form->getTextEditorContents("start"), safe->map);
                if (!start)
                {
                    safe->clipStatus("Enter a valid start in bars, beats and ticks.");
                    return;
                }
                if (*start != span.getStart()) safe->moveSelectionBy(*start - span.getStart(), selection, focus, *start);
            }), true);
        editor->grabKeyboardFocus();
    }

    void moveSelectionBy(double delta, clipBatch::Selection selection, const clipBatch::Address& focus,
                         std::optional<double> automationStart = {})
    {
        auto next = session;
        bool movedAutomation = false;
        const auto result = automationStart ? clipBatch::moveWithAutomation(next, selection, *automationStart, map, movedAutomation)
                                           : clipBatch::move(next, selection, delta, map);
        if (result.failed())
        {
            clipStatus(result.getErrorMessage());
            return;
        }
        const bool warped = std::any_of(selection.begin(), selection.end(), [&](const auto &address) {
            const auto [t, c] = locate(address);
            return c >= 0 && session.tracks[size_t(t)].clips[size_t(c)].elastic.enabled;
        });
        commitBatch(std::move(next), warped, std::move(selection), focus, movedAutomation,
                    automationStart ? (movedAutomation ? "Moved clips and track automation" : "Moved selected clips") : "");
    }
    double totalBeats() const
    {
        auto result = map.barStart(juce::jmax(1,session.bars));
        for (const auto &t : session.tracks)
        {
            for (const auto &c : t.clips)
                result = juce::jmax(result, c.beat + c.length);
            if (t.freeze && t.freeze->sampleRate > 0)
                result = juce::jmax(
                    result, map.frameToBeat(t.freeze->startFrame + t.freeze->frames, t.freeze->sampleRate));
        }
        return result;
    }
    void extend(double lastBeat) { session.bars = juce::jmax(session.bars, map.barsForEnd(lastBeat)); }
    struct TakeDrop
    {
        double start, end;
        juce::Rectangle<int> lane;
        juce::String trackId, label, issue;
    };
    std::optional<TakeDrop> takeDrop;

    void updateAudioDropPreview(std::optional<TakeDrop> drop)
    {
        auto dirty = takeDrop ? takeDrop->lane : juce::Rectangle<int>{};
        if (drop) dirty = dirty.getUnion(drop->lane);
        takeDrop = std::move(drop);
        if (!dirty.isEmpty()) repaint(dirty);
    }
    std::optional<TakeDrop> fileDropAt(juce::Point<int> point) const
    {
        if (point.x < header || point.x >= right || point.y < 0 || point.y >= bottom ||
            (point.y >= rulerHeight && point.y < ruler))
            return {};
        const double start = timeline::snap(session, beatAt(point.x),
                                            juce::ModifierKeys::getCurrentModifiersRealtime().isAltDown(), map);
        const int index = indexAt(point.y);
        const bool onTrack = juce::isPositiveAndBelow(index, int(session.tracks.size()));
        const auto visible = juce::Rectangle<int>{header, 0, right - header, bottom};
        const int blank = session.tracks.empty() ? ruler : row(int(session.tracks.size()) - 1).getBottom();
        const auto lane = onTrack ? row(index) : point.y < rulerHeight
            ? visible.withHeight(rulerHeight) : visible.withTop(juce::jmax(ruler, blank)).withHeight(34);
        return TakeDrop{start, start, lane.getIntersection(point.y < rulerHeight ? visible : visible.withTop(ruler)),
                        {}, {}, {}};
    }
    std::optional<TakeDrop> audioDropAt(double duration, juce::Point<int> point, int count = 1) const
    {
        if (!std::isfinite(duration) || duration <= 0.) return {};
        auto found = fileDropAt(point);
        if (!found) return {};
        auto& drop = *found;
        const auto start = drop.start;
        const auto length = map.beatAfterSeconds(start, duration) - start;
        const auto end = start + length;
        drop.end = std::isfinite(end) ? end : start;
        const int index = indexAt(point.y);
        const auto title = count > 1 ? juce::String(count) + " aligned audio tracks" : juce::String("New audio track");
        drop.label = title + "  /  " + timeline::musicalPosition(start, map);
        if (!std::isfinite(end) || end <= start || end > map.barStart(maxProjectBars))
            drop.issue = "The audio exceeds the project length limit.";
        if (juce::isPositiveAndBelow(index, int(session.tracks.size())) && count == 1 && drop.issue.isEmpty())
        {
            const auto& track = session.tracks[size_t(index)];
            drop.trackId = track.id;
            drop.label = track.name + "  /  " + timeline::musicalPosition(start, map);
            if (track.type != "audio" || track.freeze)
                drop.issue = "Choose an editable audio track or the time ruler.";
            else if (std::any_of(track.clips.begin(), track.clips.end(),
                                [&](const auto& clip) { return clip.beat < end && start < clip.beat + clip.length; }))
                drop.issue = "Choose a gap large enough for the audio.";
        }
        return found;
    }
    std::optional<TakeDrop> midiDropAt(juce::Point<int> point, int count) const
    {
        auto found = fileDropAt(point);
        if (!found) return {};
        auto& drop = *found;
        const auto when = timeline::musicalPosition(drop.start, map);
        drop.label = "New MIDI tracks  /  " + when;
        if (drop.start >= map.barStart(maxProjectBars))
            drop.issue = "The MIDI insertion point is outside the project.";
        else if (const int index = indexAt(point.y); juce::isPositiveAndBelow(index, int(session.tracks.size())))
        {
            const auto& track = session.tracks[size_t(index)];
            drop.trackId = track.id;
            drop.label = track.name + "  /  " + when;
            if (track.type != "midi" || track.freeze)
                drop.issue = "Choose an editable instrument track or the time ruler.";
            else if (count > 1)
                drop.issue = "Drop one MIDI file here, or drop several below the tracks.";
        }
        return found;
    }
    void paintTakeDrop(juce::Graphics& g) const
    {
        if (!takeDrop || takeDrop->lane.isEmpty()) return;
        const auto& drop = *takeDrop;
        const int left = juce::jmax(drop.lane.getX(), screenPixel(drop.start));
        const int rightEdge = juce::jmax(left + 2, screenPixel(drop.end));
        const auto range = drop.lane.withX(left).withRight(juce::jmin(rightEdge, drop.lane.getRight())).reduced(0, 2);
        const auto tint = drop.issue.isEmpty() ? accent : juce::Colour(0xfff89491);
        g.setColour(ink.withAlpha(.93f));
        g.fillRoundedRectangle(range.toFloat(), 3.f);
        g.setColour(tint.withAlpha(.22f));
        g.fillRoundedRectangle(range.toFloat(), 3.f);
        g.setColour(tint);
        g.drawRoundedRectangle(range.toFloat().reduced(.5f), 3.f, 1.f);
        auto label = drop.lane.withHeight(24).reduced(5, 2);
        const int width = juce::jmin(label.getWidth(), 295);
        label = label.withX(juce::jlimit(label.getX(), label.getRight() - width, left + 5)).withWidth(width);
        g.setColour(ink.withAlpha(.94f));
        g.fillRoundedRectangle(label.toFloat(), 3.f);
        g.setColour(tint);
        g.setFont(brand::font(11.5f, true));
        g.drawFittedText(drop.issue.isEmpty() ? drop.label : drop.issue, label.reduced(5, 0),
                         juce::Justification::centredLeft, 1);
    }
    double beatAt(int x) const { return (x - header + horizontal.getCurrentRangeStart()) / scale; }
    float xFor(double beat) const { return float(header + beat * scale - horizontal.getCurrentRangeStart()); }
    int screenPixel(double beat) const { return juce::roundToInt(juce::jlimit(-16.f, getWidth() + 16.f, xFor(beat))); }
    int indexAt(int y) const
    {
        if (y < ruler || y >= bottom) return -1;
        const int h = y - ruler + juce::roundToInt(vertical.getCurrentRangeStart());
        return int(std::upper_bound(rowTops.begin(), rowTops.end(), h) - rowTops.begin()) - 1;
    }
    juce::Rectangle<int> row(int i) const
    {
        if (i < 0 || size_t(i + 1) >= rowTops.size()) return {};
        const int y = rowTops[size_t(i)];
        return { 0, ruler + y - juce::roundToInt(vertical.getCurrentRangeStart()), right, rowTops[size_t(i + 1)] - y };
    }
    int resizeBorderAt(juce::Point<int> p) const
    {
        if (p.x >= header || p.y <= ruler || p.y >= bottom) return -1;
        const int first = indexAt(p.y - 2), second = indexAt(p.y);
        for (int idx : {first, second})
            if (juce::isPositiveAndBelow(idx, int(session.tracks.size())) && std::abs(row(idx).getBottom() - p.y) <= 3) return idx;
        return -1;
    }
    juce::Rectangle<int> addButton() const { return { header - 30, 1, 21, 20 }; }
    juce::Rectangle<int> groupFoldBox(int index) const { return { header - 26, row(index).getY() + 3, 21, 19 }; }
    juce::Rectangle<int> button(int index, int which) const
    {
        const auto r = row(index);
        const auto h = r.getHeight();
        return { header - 75 + 21 * which, r.getY() + juce::jmin(h, 74) - (h < 44 ? 16 : h < 51 ? 19 : 22), 19, h < 44 ? 12 : 16 };
    }
    int clipAt(const Track& t, double beat) const
    {
        for (int i = int(t.clips.size()) - 1; i >= 0; --i)
        {
            const auto& c = t.clips[size_t(i)];
            if (beat >= c.beat && beat < c.beat + c.length) return i;
        }
        return -1;
    }

    void paintHeader(juce::Graphics& g, const Track& t, int index)
    {
        const auto r = row(index);
        const auto controlsY = button(index, 0).getY();
        const auto upperY = r.getY() + juce::jmax(3, (controlsY - r.getY() - 26) / 2);
        const auto glyph = trackGlyphFor(t.name, t.type, t.instrument);
        const auto pigment = t.mute ? dim : t.colour;
        const bool dense = r.getHeight() < 44, tight = r.getHeight() < 51;
        const float glyphSize = dense ? 15.f : tight ? 22.f : 25.f;
        trackGlyph(g, { 12.f, float(upperY), glyphSize, glyphSize }, glyph, pigment);
        const bool freezeTarget = owner.onFreeze && freezeui::eligible(t);
        if (freezeTarget && index != selected)
            freezeui::snowflake(g, freezeBox(index).toFloat().withSizeKeepingCentre(13, 13),
                                t.freeze ? freezeui::ice : dim.withAlpha(.6f));
        const bool hasInputs = visibleRows.hasInputs(index);
        if (hasInputs)
        {
            const auto centre = groupFoldBox(index).getCentre().toFloat();
            juce::Path arrow;
            if (t.groupInputsFolded)
            {
                arrow.startNewSubPath(centre.x - 2.f, centre.y - 4.f);
                arrow.lineTo(centre.x + 2.f, centre.y);
                arrow.lineTo(centre.x - 2.f, centre.y + 4.f);
            }
            else
            {
                arrow.startNewSubPath(centre.x - 4.f, centre.y - 2.f);
                arrow.lineTo(centre.x, centre.y + 2.f);
                arrow.lineTo(centre.x + 4.f, centre.y - 2.f);
            }
            g.setColour(t.groupInputsFolded ? pigment : dim);
            g.strokePath(arrow, juce::PathStrokeType(1.5f, juce::PathStrokeType::curved));
        }
        label(g, t.name,
              {dense ? 32 : 44, dense ? r.getY() : upperY - 1,
               header - (dense ? 37 : 49) - (freezeTarget || hasInputs ? 25 : 0),
               dense   ? 17
               : tight ? 23
                       : 27},
              dense ? 13.f : 17.f, t.mute ? dim : text, true);
        metric(g, juce::String(index + 1).paddedLeft('0', 2), { 12, controlsY, 24, 16 }, 11.5f, pigment);
        auto type = t.type=="instrumentOutput" ? "Bus "+juce::String(t.instrumentBus) : t.type == "group" ? juce::String("Group") : t.type == "return" ? juce::String("Return") : t.type == "midi" ? juce::String("MIDI") : t.waveformScale == 1.f ? juce::String("Audio") : "Audio " + juce::String(t.waveformScale, t.waveformScale < 1 ? 2 : 0) + "x";
        if (t.freeze)
            type = "Frozen";
        else if (freezeProgress.busy(t))
            type = freezeProgress.text();
        else if (t.type == "audio" && !t.audioInput.automatic())
            type = "In " + juce::String(t.audioInput.left + 1) + (t.audioInput.stereo() ? "/" + juce::String(t.audioInput.right + 1) : juce::String{});
        label(g, type, { 37, controlsY, juce::jmax(21, header - 113), dense ? 12 : 16 }, dense ? 10.5f : 12.3f, dim);
        for (int which = 0; which < (t.type=="audio" || t.type=="midi" ? 3 : 2); ++which)
        {
            const auto b = button(index, which);
            const bool active = which == 0 ? t.mute : (which == 1 ? t.solo : t.armed);
            const auto activeColour = which == 0 ? juce::Colour(0xfff7c071) : (which == 1 ? accent : juce::Colour(0xffff766e));
            g.setColour(active ? activeColour : juce::Colour(0xff282b33));
            g.fillRoundedRectangle(b.toFloat(), 3.f);
            if (which == 2)
            {
                g.setColour(t.freeze ? dim.withAlpha(.35f) : active ? ink : dim);
                if (active) g.fillEllipse(b.getCentreX() - 3.1f, b.getCentreY() - 3.1f, 6.2f, 6.2f);
                else g.drawEllipse(b.getCentreX() - 3.1f, b.getCentreY() - 3.1f, 6.2f, 6.2f, 1.25f);
            }
            else
                label(g, which == 0 ? "M" : "S", b, 12.f, active ? ink : dim, true, juce::Justification::centred);
        }
    }

    void paintFrozen(juce::Graphics &g, const Track &t, int ti)
    {
        const auto &f = *t.freeze;
        if (f.sampleRate <= 0 || f.frames <= 0)
            return;
        const double first = map.frameToBeat(f.startFrame, f.sampleRate),
                     end = map.frameToBeat(f.startFrame + f.frames, f.sampleRate);
        if (xFor(end) <= header || xFor(first) >= right)
            return;
        auto r = row(ti).reduced(0, 3);
        const int left =
            juce::jmax(header, juce::roundToInt(juce::jlimit(float(header - 1), float(right), xFor(first))));
        const int last =
            juce::jmin(right, juce::roundToInt(juce::jlimit(float(header), float(right + 1), xFor(end))));
        auto box = r.withLeft(left).withRight(last);
        if (box.getWidth() < 2)
            return;
        g.setColour(freezeui::iceSurface);
        g.fillRoundedRectangle(box.toFloat(), 3.f);
        const int capHeight = r.getHeight() < 36 ? 13 : 17;
        auto cap = box.withHeight(capHeight);
        g.setColour(freezeui::ice.withAlpha(.85f));
        g.fillRoundedRectangle(cap.toFloat(), 2.f);
        if (cap.getWidth() > 22)
            freezeui::snowflake(g, cap.removeFromLeft(20).toFloat().withSizeKeepingCentre(11, 11), ink);
        if (cap.getWidth() > 185 && std::abs(t.waveformScale - 1.f) > .001f)
        {
            auto scaleBox = cap.removeFromRight(81);
            metric(g, "Wave " + juce::String(t.waveformScale, t.waveformScale < 1 ? 2 : 0) + "x",
                   scaleBox.reduced(5, 0), 10.3f, ink, juce::Justification::centredRight);
        }
        if (cap.getWidth() > 30)
            label(g, "Frozen " + juce::String::fromUTF8("· ") + freezeui::boundary(t), cap.withTrimmedLeft(2),
                  11.8f, ink, true);
        auto samples = box.withTrimmedTop(capHeight + 1).reduced(1, 1);
        auto thumb = thumbnails.find(session.folder.getChildFile(f.mainFile).getFullPathName());
        if (thumb == thumbnails.end())
        {
            label(g, "Frozen audio unavailable", samples.reduced(5, 0), 12.f, dim);
            return;
        }
        const int channels = juce::jmin(2, thumb->second->getNumChannels());
        for (int ch = 0; ch < channels; ++ch)
        {
            auto lane = samples.withTop(samples.getY() + samples.getHeight() * ch / channels)
                            .withBottom(samples.getY() + samples.getHeight() * (ch + 1) / channels);
            g.setColour(freezeui::ice.withAlpha(.22f));
            g.drawHorizontalLine(lane.getCentreY(), float(left), float(last));
            g.setColour(freezeui::ice.withAlpha(t.mute ? .45f : ch ? .76f : 1.f));
            drawBeatWaveform(g, *thumb->second, lane, ch, juce::jlimit(.125f, 32.f, t.waveformScale), map,
                             first, 0., [this](int x) { return beatAt(x); });
        }
        g.setColour(freezeui::ice.withAlpha(.43f));
        for (const auto &clip : t.clips)
        {
            const auto x = xFor(clip.beat);
            if (x > left + 2 && x < last - 2)
                g.drawVerticalLine(juce::roundToInt(x), float(samples.getBottom() - 5),
                                   float(samples.getBottom()));
        }
        g.setColour(freezeui::ice.withAlpha(ti == selected ? .62f : .31f));
        g.drawRoundedRectangle(box.toFloat().reduced(.5f), 3.f, 1.f);
    }

    void paintClip(juce::Graphics& g, const Track& t, int ti, int ci)
    {
        const auto& c = displayedClip(t,t.clips[size_t(ci)]);
        const auto startX = xFor(c.beat), endX = xFor(c.beat + c.length);
        const auto dirty = g.getClipBounds();
        const auto lane = row(ti);
        if (endX <= juce::jmax(header, dirty.getX()) || startX >= juce::jmin(right, dirty.getRight()) || endX - startX < 1
            || lane.getY() >= dirty.getBottom() || lane.getBottom() <= dirty.getY()) return;
        const auto pigment = t.mute ? t.colour.withMultipliedSaturation(.22f).withMultipliedBrightness(.66f) : t.colour;
        const bool focused = selected == ti && region == ci;
        const bool selectedTogether = clipSelection.count({t.id, c.id}) != 0;
        const bool midi = t.type == "midi";
        const float leftEdge = juce::jmax(float(header - 4), startX + 1.f);
        const float rightEdge = juce::jmin(float(right + 4), juce::jmax(leftEdge + 1.f, endX - 1.f));
        auto block = juce::Rectangle<float>::leftTopRightBottom(leftEdge, float(lane.getY() + 3), rightEdge, float(lane.getBottom() - 4));
        juce::Graphics::ScopedSaveState save(g);
        g.reduceClipRegion(block.getSmallestIntegerContainer());
        const auto bodyTop = ink.interpolatedWith(pigment, t.mute ? .15f : .29f);
        const auto bodyBottom = ink.interpolatedWith(pigment, t.mute ? .08f : .155f);
        g.setGradientFill(juce::ColourGradient(bodyTop, 0.f, block.getY() + 12, bodyBottom, 0.f, block.getBottom(), false));
        g.fillRoundedRectangle(block, 2.5f);

        const int visibleLeft = juce::jmax(header, int(std::ceil(leftEdge)));
        const int visibleRight = juce::jmin(right, int(std::ceil(rightEdge)));
        const int width = visibleRight - visibleLeft;
        if (width <= 1) return;
        const int y = juce::roundToInt(block.getY());
        const int capHeight = lane.getHeight() >= 62 ? 17 : lane.getHeight() < 44 ? 12 : 15;
        auto content = juce::Rectangle<int>(visibleLeft, y + capHeight + 2, width, juce::jmax(2, int(block.getHeight()) - capHeight - 5));
        meterGrid::pulses(map,beatAt(juce::jmax(visibleLeft,dirty.getX())),beatAt(juce::jmin(visibleRight,dirty.getRight())),scale,[&](double beat,int,int pulse,double,double){
            g.setColour(ink.withAlpha(!pulse?.37f:.17f));g.drawVerticalLine(juce::roundToInt(xFor(beat)),float(y+capHeight),block.getBottom());});
        auto waveInk = pigment.interpolatedWith(text, .24f);
        int channels = 0;
        if (midi)
        {
            if(auto found=midiSections.find({t.id,c.id});found!=midiSections.end())
            {
                for(auto& section:found->second){
                    const auto lo=juce::jmax(float(content.getX()),xFor(c.beat+section.start));
                    const auto hi=juce::jmin(float(content.getRight()),xFor(c.beat+section.end));
                    if(hi<=lo)continue;
                    auto take=std::find_if(c.midiComp.takes.begin(),c.midiComp.takes.end(),[&](const auto& v){return v.id==section.takeId;});
                    if(take==c.midiComp.takes.end())continue;
                    const auto colour=midiTakeColour(size_t(take-c.midiComp.takes.begin()));g.setColour(colour.withAlpha(.13f));
                    g.fillRect(juce::Rectangle<float>(lo,float(content.getY()),hi-lo,float(content.getHeight())));g.setColour(colour);g.fillRect(juce::Rectangle<float>(lo,float(content.getBottom()-2),hi-lo,2));
                }
            }
            if (!c.notes.empty())
            {
                int low = 127, high = 0;
                for (const auto& n : c.notes) { low = juce::jmin(low, n.pitch); high = juce::jmax(high, n.pitch); }
                const auto span = juce::jmax(9, high - low + 1);
                const double middle = (low + high) * .5;
                const float noteSpacing = (content.getHeight() - 4.f) / float(span);
                const float noteHeight = juce::jlimit(2.f, 3.5f, noteSpacing * 1.12f);
                for (const auto& n : c.notes)
                {
                    const auto x1 = juce::jmax(leftEdge, xFor(c.beat + n.beat) + .8f);
                    const auto x2 = juce::jmin(rightEdge, xFor(c.beat + juce::jmin(c.length, n.beat + n.length)) - .8f);
                    if (x2 <= leftEdge || x1 >= rightEdge || x2 < dirty.getX() || x1 > dirty.getRight()) continue;
                    const auto noteY = float(content.getCentreY() - (n.pitch - middle) * noteSpacing - noteHeight * .5);
                    const auto noteWidth = juce::jmax(1.f, x2 - x1);
                    g.setColour(waveInk.withAlpha(.62f + .38f * juce::jlimit(0.f, 1.f, n.velocity)));
                    g.fillRoundedRectangle(x1, noteY, noteWidth, noteHeight, .65f);
                    if (noteWidth > 11.f)
                    {
                        g.setColour(waveInk);
                        g.fillRect(x1, noteY, 1.45f, noteHeight);
                    }
                }
            }
        }
        else
        {
            const float displayGain=juce::jlimit(.125f,32.f,t.waveformScale);
            auto drawSource=[&](const juce::String& file,double sourceStart,double sourceOffset,
                                double from,double to,juce::Colour tint,bool comp)
            {
                if(to<=beatAt(content.getX())-c.beat || from>=beatAt(content.getRight())-c.beat)return;
                auto part=content.withLeft(juce::jmax(content.getX(),juce::roundToInt(juce::jlimit(float(header-4),float(right+4),xFor(c.beat+from)))))
                                 .withRight(juce::jmin(content.getRight(),juce::roundToInt(juce::jlimit(float(header-4),float(right+4),xFor(c.beat+to)))));
                if(part.isEmpty())return;
                auto thumb=thumbnails.find(session.folder.getChildFile(file).getFullPathName());
                if(thumb==thumbnails.end()){if(part.getWidth()>64)label(g,"Missing audio",part.reduced(6,0),11.5f,dim);return;}
                const int chans=juce::jmin(2,thumb->second->getNumChannels());channels=juce::jmax(channels,chans);
                if(comp){g.setColour(tint);g.fillRect(part.withHeight(2));part.removeFromTop(2);}
                for(int ch=0;ch<chans;++ch){auto trace=part.withTop(part.getY()+part.getHeight()*ch/chans).withBottom(part.getY()+part.getHeight()*(ch+1)/chans);
                    g.setColour(pigment.withAlpha(.32f));g.drawHorizontalLine(trace.getCentreY(),float(part.getX()),float(part.getRight()));
                    g.setColour(ch==0?waveInk:pigment.interpolatedWith(text,.10f));clipGainUi::waveform(g,*thumb->second,trace,ch,displayGain,map,c,sourceOffset-sourceStart,[this](int x){return beatAt(x);});}
            };
            const auto segments = compSegments.find({t.id, c.id});
            const bool preview = clipDrag && &c == &clipDrag->preview;
            if (segments != compSegments.end())
            {
                const auto& visible = preview && changedByDrag ? clipDrag->segments : segments->second;
                for(const auto& part : visible)
                {
                    if(part.endBeat<=beatAt(content.getX())-c.beat || part.startBeat>=beatAt(content.getRight())-c.beat)continue;
                    auto take=std::find_if(c.takes.begin(),c.takes.end(),[&](const AudioTake& a){return a.id==part.takeId;});
                    if(take==c.takes.end())continue;
                    drawSource(take->file,take->start,take->offset,part.startBeat,part.endBeat,takeLaneColour(size_t(take-c.takes.begin())),true);
                }
            }
            else drawSource(c.file,0.,0.,0.,c.length,pigment,false);
            clipGainUi::fades(g,c,content,map,[this](double b){return xFor(b);},[this](float x){return beatAt(x);});
        }

        auto cap = block.withHeight(float(capHeight));
        auto capPigment = pigment.interpolatedWith(text, .19f);
        g.setGradientFill(juce::ColourGradient(capPigment, block.getX(), 0, pigment.interpolatedWith(ink, .09f), block.getRight(), 0, false));
        juce::Path titleBand;
        titleBand.addRoundedRectangle(cap.getX(), cap.getY(), cap.getWidth(), cap.getHeight(), 2.5f, 2.5f, true, true, false, false);
        g.fillPath(titleBand);
        if (width >= 28)
        {
            const int infoWidth = width >= 151 ? 50 : 0;
            label(g, c.name, { visibleLeft + 6, y, juce::jmax(0, width - 11 - infoWidth), capHeight },
                  13.2f, juce::Colour(0xff101218), true);
            if (infoWidth > 0)
            {
                juce::String info;
                if (midi && !c.midiComp.takes.empty()) info=juce::String(int(c.midiComp.takes.size()))+(c.midiComp.takes.size()==1?" take":" takes");
                else if (midi) info = juce::String(int(c.notes.size())) + (c.notes.size() == 1 ? " note" : " notes");
                else if(c.elastic.enabled || std::abs(c.elastic.pitchSemitones)>.001)info=c.elastic.enabled?"Warp":"Pitch";
                else if (!c.takes.empty()) info = juce::String(int(c.takes.size())) + (c.takes.size() == 1 ? " take" : " takes");
                else info = channels > 1 ? "Stereo" : channels == 1 ? "Mono" : "";
                if(c.timeLocked && !midi)info="Time lock";
                if(!midi && clipGain::hasSettings(c.gain)){
                    if(c.gain.bypassed)info="Bypass";else if(c.gain.muted)info="Muted";else if(c.gain.trimDb!=0)info=juce::String(c.gain.trimDb,1)+" dB";
                    else if(c.gain.inverted)info="Inverted";else if(!c.gain.rideNodes.empty())info="Ride";
                }
                metric(g, info, { visibleRight - infoWidth - 5, y, infoWidth, capHeight }, 11.1f,
                       juce::Colour(0xff20222a), juce::Justification::centredRight);
            }
        }
        g.setColour(focused ? text : selectedTogether ? accent : pigment.withAlpha(.65f));
        g.drawRoundedRectangle(block.reduced(.5f), 2.5f, focused || selectedTogether ? 1.65f : .75f);
        if (auto count = groupSizes.find(c.clipGroupId); count != groupSizes.end() && count->second > 1 && width >= 34)
        {
            const float x = float(visibleRight - 21), y = block.getBottom() - 11.f;
            g.setColour(ink.withAlpha(.88f));
            g.fillRoundedRectangle({x - 2.f, y - 1.f, 16.f, 9.f}, 2.f);
            g.setColour(focused || selectedTogether ? accent : text.withAlpha(.8f));
            g.drawRoundedRectangle({x, y, 8.f, 4.f}, 2.f, 1.f);
            g.drawRoundedRectangle({x + 4.f, y + 2.f, 8.f, 4.f}, 2.f, 1.f);
        }
        if (focused && width > 18)
        {
            g.setColour(text);
            g.fillRoundedRectangle(rightEdge - 4.f, block.getCentreY() - 5.f, 1.6f, 10.f, .8f);
        }
    }
    void seek(int x)
    {
        auto beat = juce::jlimit(0., totalBeats(), beatAt(x));
        position(beat);
        if (owner.onSeek) owner.onSeek(beat);
    }
    void change()
    {
        resized();
        repaint();
        if (owner.onChange) owner.onChange();
    }
    void mixChange()
    {
        repaint();
        if (owner.onMixChange) owner.onMixChange();
        else if (owner.onChange) owner.onChange();
    }
    void rangeChanged()
    {
        rangeRuler.repaint();
        if (owner.onRangeChange) owner.onRangeChange(); else if (owner.onChange) owner.onChange();
    }
    void trackViewChanged()
    {
        resized(); repaint();
        if (owner.onTrackViewChange) owner.onTrackViewChange(); else if (owner.onMixChange) owner.onMixChange();
    }
    void toggleGroupFold(int index)
    {
        if (!visibleRows.hasInputs(index) || batchPending || drag != Drag::none) return;
        finishRename(true);
        auto& group = session.tracks[size_t(index)];
        group.groupInputsFolded = !group.groupInputsFolded;
        resized();
        for (auto item = clipSelection.begin(); item != clipSelection.end();)
            if (!visibleRows.visible(locate(*item).first)) item = clipSelection.erase(item);
            else ++item;
        if (const auto visible = visibleRows.visibleIndex(selected); visible >= 0 && visible != selected)
        {
            if (clipSelection.empty()) setSelected(visible);
            else focusClipSelection(selectionFocus);
        }
        if (owner.onGroupFoldChanged) owner.onGroupFoldChanged();
        repaint();
    }
    void setWaveScale(float gain)
    {
        if (auto *t = track(); t && (t->type == "audio" || t->freeze) && t->waveformScale != gain)
        { t->waveformScale = gain; trackViewChanged(); }
    }
    void addMidiClip(double beat, bool free = false)
    {
        auto* t = track();
        if (!t || t->freeze || t->type != "midi")
            return;
        Clip c;
        c.name = t->name;
        c.beat = timeline::snap(session,beat,free,map);
        c.length = map.barLengthAt(c.beat);
        extend(c.beat + c.length);
        t->clips.push_back(std::move(c));
        region = int(t->clips.size()) - 1;
        change();
    }
    bool duplicate(bool withAutomation = false)
    {
        const auto selection = selectedAddresses();
        if (selection.empty()) return false;
        clipBatch::Clipboard copy;
        if (auto result = clipBatch::capture(session, selection, copy, withAutomation); result.failed())
        { clipStatus(result.getErrorMessage()); return true; }
        return pasteSelection(copy, copy.span.getEnd());
    }
    bool splitRegion(double beat)
    {
        const auto selection = selectedAddresses();
        if (selection.empty()) return false;
        if (batchPending) return true;
        auto next = session;
        clipBatch::Split edit;
        if (auto result = clipBatch::split(next, selection, beat, map, edit); result.failed())
        {
            clipStatus(result.getErrorMessage());
            return true;
        }
        auto focus = primaryAddress();
        if (const auto match = edit.splitClips.find(focus); match != edit.splitClips.end()) focus = match->second;
        if (track() && track()->type == "midi") window.reset();
        commitBatch(std::move(next), edit.prepareWarp, std::move(edit.right), focus);
        return true;
    }

    bool trimSelection(clipBatch::TrimEdge edge)
    {
        auto selection = selectedAddresses();
        if (selection.empty()) return false;
        if (batchPending || drag != Drag::none || levelGrip != clipGainUi::Grip::none) return true;
        auto next = session;
        bool warped = false;
        if (auto result = clipBatch::trim(next, selection, playhead, edge, map, warped); result.failed())
        {
            clipStatus(result.getErrorMessage());
            return true;
        }
        if (track() && track()->type == "midi") window.reset();
        commitBatch(std::move(next), warped, std::move(selection), primaryAddress());
        return true;
    }

    bool isolateLoopSelection()
    {
        const auto selection = selectedAddresses();
        if (selection.empty()) return false;
        if (batchPending || drag != Drag::none || levelGrip != clipGainUi::Grip::none) return true;
        auto next = session;
        clipBatch::LoopIsolation edit;
        if (auto result = clipBatch::isolateLoop(next, selection, timeline::bounds(session, true, map), map, edit);
            result.failed())
        {
            clipStatus(result.getErrorMessage());
            return true;
        }
        auto focus = primaryAddress();
        if (const auto match = edit.isolatedClips.find(focus); match != edit.isolatedClips.end()) focus = match->second;
        if (edit.changed)
        {
            if (track() && track()->type == "midi") window.reset();
            commitBatch(std::move(next), edit.prepareWarp, std::move(edit.inside), focus);
        }
        else
        {
            clipSelection = std::move(edit.inside);
            focusClipSelection(focus);
            repaint();
        }
        return true;
    }

    bool anySelectedCrosses(double beat) const
    {
        const auto selection = selectedAddresses();
        for (const auto &member : selection)
        {
            const auto [trackIndex, index] = locate(member);
            if (index < 0) continue;
            const auto &clip = session.tracks[size_t(trackIndex)].clips[size_t(index)];
            if (beat - clip.beat > .001 && beat - clip.beat < clip.length - .001) return true;
        }
        return false;
    }

    bool eraseRegion()
    {
        const auto selection = selectedAddresses();
        if (selection.empty()) return false;
        if (batchPending) return true;
        auto next = session;
        if (auto result = clipBatch::erase(next, selection); result.failed()) clipStatus(result.getErrorMessage());
        else commitBatch(std::move(next), false, {}, {});
        return true;
    }

    void showContext(const Track& t, bool inTimeline, double b, bool free)
    {
        juce::PopupMenu menu;
        if (freezeui::eligible(t) && owner.onFreeze)
        {
            juce::PopupMenu submenu;
            freezeui::menuItems(submenu, *this, session, selected, freezeProgress, owner.onFreeze);
            menu.addSubMenu(t.freeze ? "Frozen track" : "Freeze track", submenu);
        }
        if (instrumentStrip::routable(t) && owner.onInstrumentOutputs)menu.addItem(40,"Instrument outputs...");
        if (t.type=="instrumentOutput" && owner.onShowInstrumentSource)menu.addItem(41,"Show source / "+instrumentStrip::sourceName(session,t));
        if (!inTimeline && t.type == "audio" && owner.onChooseAudioInput)
            menu.addItem(42, "Recording input / " + t.audioInput.label(), !t.freeze);
        if (!inTimeline) menu.addItem(1, "Rename track");
        if (!inTimeline && visibleRows.hasInputs(selected))
            menu.addItem(77, t.groupInputsFolded ? "Expand group inputs" : "Collapse group inputs", !batchPending);
        if (!inTimeline && owner.onDuplicateTrack && trackDuplicate::available(t))
        {
            menu.addItem(72, "Duplicate track", !batchPending);
            menu.addItem(73, "Duplicate track settings", !batchPending);
        }
        if (!inTimeline && owner.onMoveTrack && session.tracks.size() > 1)
        {
            const bool canMove = !batchPending && (!owner.canMoveTracks || owner.canMoveTracks());
            menu.addItem(74, "Move track up", canMove && trackOrder::step(session, selected, -1).has_value());
            menu.addItem(75, "Move track down", canMove && trackOrder::step(session, selected, 1).has_value());
        }
        if (inTimeline && t.freeze && selectedClip())
            menu.addItem(8, "Loop original clip");
        const auto count = clipSelection.size();
        if (owner.onPrintChannel && trackPrint::canPrint(t) && (!inTimeline || (selectedClip() && count <= 1)))
            menu.addItem(55, juce::String::fromUTF8(u8"Print channel to audio…"), !batchPending);
        if (inTimeline && !clipboard.entries.empty())
            menu.addItem(44, clipboard.automation.empty() ? "Paste clips on original tracks"
                                                          : "Paste clips and automation on original tracks", !batchPending);
        if (clipBatch::canPasteTo(clipboard, t))
            menu.addItem(56, inTimeline ? "Paste clips to this track" : "Paste clips to this track at the playhead", !batchPending);
        constexpr int firstMoveTarget = 100;
        juce::StringArray moveTargets;
        if (inTimeline && selectedClip() && t.type == "audio" && owner.onCaptureAudioGroove)
            menu.addItem(46, juce::String::fromUTF8(u8"Capture audio groove…"), count <= 1);
        if (inTimeline && selectedClip() && t.type == "audio" && owner.onCreateAudioTriggers)
            menu.addItem(66, juce::String::fromUTF8(u8"Audio hits to MIDI…"), count <= 1 && !t.freeze);
        if (inTimeline && selectedClip() && t.type == "audio" && owner.onCreatePitchedMidi)
            menu.addItem(71, juce::String::fromUTF8(u8"Pitched audio to MIDI…"), count <= 1 && !t.freeze);
        if (inTimeline && selectedClip() && (t.type == "audio" || t.type == "midi") && owner.onDraftAudioVariation)
            menu.addItem(67, juce::String::fromUTF8(u8"Draft Stable Audio variation…"), count <= 1 && !t.freeze);
        if (inTimeline && t.type == "audio" && selectedClip() && owner.hasPlacedTakeSource && owner.onRevealPlacedTake &&
            owner.hasPlacedTakeSource(*selectedClip())) menu.addItem(53, "Reveal source take in Generate");
        if (inTimeline && selectedClip() && !t.freeze)
        {
            const auto selection = selectedAddresses();
            const auto canNudge = !batchPending && !lockedSelection();
            menu.addItem(59, "Nudge earlier (Left arrow)", canNudge);
            menu.addItem(60, "Nudge later (Right arrow)", canNudge);
            menu.addItem(85, juce::String::fromUTF8(u8"Repeat clips…"), canNudge);
            if (t.type == "audio" && std::all_of(selection.begin(), selection.end(), [&](const auto& address) {
                    const auto [channel, index] = locate(address);
                    return index >= 0 && session.tracks[size_t(channel)].type == "audio" &&
                           session.tracks[size_t(channel)].clips[size_t(index)].file.isNotEmpty();
                }))
            {
                menu.addItem(81, juce::String::fromUTF8(u8"Adjust clip gain…"), canNudge);
                menu.addItem(83, juce::String::fromUTF8(u8"Transpose audio clips…"), canNudge);
                menu.addItem(84, juce::String::fromUTF8(u8"Slip audio sources…"), canNudge);
                if (selection.size() >= 2)
                    menu.addItem(82, juce::String::fromUTF8(u8"Crossfade adjacent clips…"), canNudge);
            }
            if (t.type == "midi")
            {
                const bool midiOnly = std::all_of(selection.begin(), selection.end(), [&](const auto& address) {
                    const auto [channel, index] = locate(address);
                    return index >= 0 && session.tracks[size_t(channel)].type == "midi";
                });
                menu.addItem(76, juce::String::fromUTF8(count > 1 ? u8"Transpose MIDI clips…" : u8"Transpose MIDI clip…"),
                             canNudge && midiOnly);
                menu.addItem(80, juce::String::fromUTF8(count > 1 ? u8"Quantize MIDI clips…" : u8"Quantize MIDI clip…"),
                             canNudge && midiOnly);
                if (midiOnly && selection.size() > 1)
                    menu.addItem(78, "Join selected MIDI clips", canNudge);
            }
            const auto canTrim = canNudge && anySelectedCrosses(playhead);
            menu.addItem(61, "Trim start to playhead", canTrim);
            menu.addItem(62, "Trim end to playhead", canTrim);
            const auto loop = timeline::bounds(session, true, map);
            const bool touchesLoop = std::any_of(selection.begin(), selection.end(), [&](const auto& address) {
                const auto [channel, index] = locate(address);
                if (index < 0) return false;
                const auto& clip = session.tracks[size_t(channel)].clips[size_t(index)];
                return loop.intersects({clip.beat, clip.beat + clip.length});
            });
            menu.addItem(68, "Isolate clips inside loop", canNudge && touchesLoop);
            menu.addItem(69, "Copy clips inside loop", canNudge && touchesLoop);
            if (std::all_of(selection.begin(), selection.end(), [&](const auto &address) {
                    const auto [channel, clip] = locate(address);
                    return clip >= 0 && session.tracks[size_t(channel)].type == t.type &&
                           clipBatch::editable(session.tracks[size_t(channel)]);
                }))
            {
                juce::PopupMenu targets;
                for (const auto &candidate : session.tracks)
                    if (candidate.id != t.id && candidate.type == t.type && clipBatch::editable(candidate))
                    {
                        targets.addItem(firstMoveTarget + moveTargets.size(), candidate.name);
                        moveTargets.add(candidate.id);
                    }
                if (!moveTargets.isEmpty())
                    menu.addSubMenu(count > 1 ? "Move selected clips to track" : "Move clip to track", targets, !batchPending);
            }
            if (owner.onWriteSendThrow) menu.addItem(45, juce::String::fromUTF8(u8"Write send throw…"), !lockedSelection());
            juce::PopupMenu automationActions;
            automationActions.addItem(57, "Copy with track automation");
            automationActions.addItem(58, "Duplicate with track automation");
            automationActions.addItem(79, juce::String::fromUTF8(u8"Move clips and automation…"));
            automationActions.addItem(70, "Copy clips and automation inside loop", touchesLoop);
            menu.addSubMenu("Track automation", automationActions, !batchPending && !lockedSelection());
            if (canPrintSelection())
            {
                menu.addItem(52, "Consolidate selected audio");
                menu.addItem(54, count > 1 ? "Reverse selected audio" : "Reverse audio");
            }
            const auto *focused = selectedClip();
            if (owner.onPadKitFromClips && !selectedAudioClips().empty())
                menu.addItem(65, juce::String::fromUTF8(u8"Build pad kit from selected audio…"), !batchPending);
            if (t.type == "audio" && owner.hasPlacedInstrumentFit && owner.onReviewPlacedInstrumentFit &&
                owner.hasPlacedInstrumentFit(*focused))
                menu.addItem(63, juce::String::fromUTF8(u8"Review fitted part…"), !batchPending);
            if (t.type == "audio" && owner.onReviseCueFit)
            {
                if (!t.freeze && owner.hasSavedSingleCueFit && owner.hasSavedSingleCueFit(*focused))
                    menu.addItem(50, juce::String::fromUTF8(u8"Review alternate for this cue…"));
                else if (owner.hasSavedCueFit && owner.hasSavedCueFit(*focused))
                    menu.addItem(50, juce::String::fromUTF8(u8"Revise saved section fit…"));
            }
            if (count > 1) menu.addItem(47, "Group clips", !batchPending);
            if (focused->clipGroupId.isNotEmpty() ||
                std::any_of(clipSelection.begin(), clipSelection.end(), [&](const auto &address) {
                    const auto [channel, clip] = locate(address);
                    return clip >= 0 && session.tracks[size_t(channel)].clips[size_t(clip)].clipGroupId.isNotEmpty();
                }))
                menu.addItem(48, count > 1 ? "Ungroup clips" : "Remove from group", !batchPending);
            if (count > 1)
            {
                const auto title = juce::String(int(count)) + " clips";
                const bool movable = !lockedSelection();
                menu.addItem(43, "Copy " + title, movable);
                menu.addItem(4, "Duplicate " + title, !batchPending && movable);
                menu.addItem(7, "Split selected clips here",
                             !batchPending && movable && anySelectedCrosses(timeline::snap(session, b, free, map)));
                menu.addItem(8, "Loop selected clips");
                menu.addItem(5, "Delete " + title, !batchPending && movable);
            }
            else
            {
            if (t.type == "midi")
            {
                menu.addItem(2, "Open piano roll");
                menu.addItem(35, "Open MIDI take lanes...");
                if (owner.onPrintVectorArpeggio && canPrintVectorArpeggio(t))
                    menu.addItem(51, "Print Vector arpeggio to MIDI", !batchPending);
            }
            if (t.type == "audio") {
                menu.addItem(36,"Clip gain and fades...");if(owner.onCrossfadeClips)menu.addItem(37,"Crossfade with another clip...",t.clips.size()>1);
                if(owner.onNormalizeClip)menu.addItem(38,"Match clip levels...");
                if(owner.onSampleClip)menu.addItem(39,"Slice to Meridian...");
                if(owner.onChromaticSample)menu.addItem(64,juce::String::fromUTF8(u8"Create chromatic instrument…"));
                if(owner.onEditWarp)menu.addItem(29,"Edit warp, pitch and slip...");
                menu.addItem(26,"Open take lanes...");
                menu.addItem(27,selectedClip()->elastic.enabled?"Lock to elapsed time (warp enabled)":"Lock to elapsed time",!selectedClip()->elastic.enabled,selectedClip()->timeLocked);
            }
            if(owner.onMapBeats)menu.addItem(28,"Map beats from this clip...");
            menu.addItem(3, "Rename clip");
            menu.addItem(43, "Copy clip");
            menu.addItem(4, "Duplicate clip");
            const auto cut = timeline::snap(session,b,free,map) - selectedClip()->beat;
            menu.addItem(7, "Split clip here", cut > .001 && cut < selectedClip()->length - .001);
            menu.addItem(8, "Loop this clip");
            menu.addSeparator();
            menu.addItem(5, "Delete clip");
            }
        }
        else if (inTimeline && t.type == "midi" && !t.freeze)
            menu.addItem(6, "Create MIDI clip");
        if (t.type == "audio" || t.freeze)
        {
            juce::PopupMenu zoomMenu;
            for (int i = 0; i < 4; ++i)
                zoomMenu.addItem(20 + i, juce::String(1 << i) + "x" + (i == 0 ? "  (actual amplitude)" : ""), true, t.waveformScale == float(1 << i));
            menu.addSubMenu("Waveform magnification", zoomMenu);
        }
        if (!inTimeline) menu.addItem(25, "Automatic track height", true, t.rowHeight == 0);
        if (menu.getNumItems() == 0) return;
        auto safe = juce::Component::SafePointer<Canvas>(this);
        const auto trackID = t.id;
        const int clipIndex = region;
        const auto clipID=selectedClip()?selectedClip()->id:juce::String();
        menu.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(this).withMousePosition(),
                           [safe, trackID, clipID, clipIndex, b, free, inTimeline, project = sessionFile(session),
                            moveTargets = std::move(moveTargets)](int choice)
        {
            if (safe == nullptr || safe->track() == nullptr || safe->track()->id != trackID || safe->region != clipIndex) return;
            if (safe->track()->freeze && ((choice >= 2 && choice <= 7) || (choice >= 26 && choice <= 29)))
                return;
            if (sessionFile(safe->session) != project ||
                (clipID.isNotEmpty() && (!safe->selectedClip() || safe->selectedClip()->id != clipID))) return;
            if (juce::isPositiveAndBelow(choice - firstMoveTarget, moveTargets.size()))
            {
                safe->moveSelectionTo(moveTargets[choice - firstMoveTarget]);
                return;
            }
            if (choice >= 20 && choice < 24) { safe->setWaveScale(float(1 << (choice - 20))); return; }
            switch (choice)
            {
                case 40: if(safe->owner.onInstrumentOutputs)safe->owner.onInstrumentOutputs(safe->selected);break;
                case 41: if(safe->owner.onShowInstrumentSource)safe->owner.onShowInstrumentSource(safe->selected);break;
                case 42: if(safe->owner.onChooseAudioInput)safe->owner.onChooseAudioInput(safe->selected);break;
                case 1: safe->startRename(false); break;
                case 77: safe->toggleGroupFold(safe->selected); break;
                case 72:
                case 73:
                    if (safe->owner.onDuplicateTrack) safe->owner.onDuplicateTrack(trackID, choice == 72);
                    break;
                case 74:
                case 75:
                    if (const auto before = trackOrder::step(safe->session, safe->selected, choice == 74 ? -1 : 1);
                        before && safe->owner.onMoveTrack) safe->owner.onMoveTrack(trackID, *before);
                    break;
                case 2: safe->editMidi(); break;
                case 35: safe->editMidiTakes();break;
                case 36: safe->editClipGain();break;
                case 37: if(!safe->track()->freeze&&safe->owner.onCrossfadeClips&&safe->selectedClip()){safe->cancelLevelPreview();chooseClipCrossfade(*safe,safe->session,trackID,clipID,safe->owner.onCrossfadeClips);}break;
                case 39: if(safe->owner.onSampleClip)safe->owner.onSampleClip();break;
                case 64: if(safe->owner.onChromaticSample)safe->owner.onChromaticSample();break;
                case 65: if(safe->owner.onPadKitFromClips)safe->owner.onPadKitFromClips();break;
                case 38: if(!safe->track()->freeze&&safe->owner.onNormalizeClip){safe->cancelLevelPreview();safe->owner.onNormalizeClip(trackID,clipID);}break;
                case 3: safe->startRename(true); break;
                case 43: safe->copySelection(); break;
                case 57: safe->copySelection(true); break;
                case 58: safe->duplicate(true); break;
                case 79: safe->requestAutomationMove(); break;
                case 59: safe->nudgeSelection(false); break;
                case 60: safe->nudgeSelection(true); break;
                case 76: safe->requestTranspose(); break;
                case 80: safe->requestMidiQuantize(); break;
                case 81: safe->requestClipGainAdjustment(); break;
                case 82: safe->requestAdjacentCrossfades(); break;
                case 83: safe->requestAudioTranspose(); break;
                case 84: safe->requestAudioSourceSlip(); break;
                case 85: safe->requestRepeat(); break;
                case 78: safe->joinMidiSelection(); break;
                case 61: safe->trimSelection(clipBatch::TrimEdge::start); break;
                case 62: safe->trimSelection(clipBatch::TrimEdge::end); break;
                case 68: safe->isolateLoopSelection(); break;
                case 69: safe->copyLoopSelection(false); break;
                case 70: safe->copyLoopSelection(true); break;
                case 44: safe->pasteSelection(safe->clipboard, timeline::snap(safe->session,b,free,safe->map)); break;
                case 56: safe->pasteSelection(safe->clipboard,
                    timeline::snap(safe->session, inTimeline ? b : safe->playhead, free, safe->map), trackID); break;
                case 45: if (safe->owner.onWriteSendThrow) safe->owner.onWriteSendThrow(); break;
                case 46: if (safe->owner.onCaptureAudioGroove) safe->owner.onCaptureAudioGroove(); break;
                case 66: if (safe->owner.onCreateAudioTriggers) safe->owner.onCreateAudioTriggers(); break;
                case 71: if (safe->owner.onCreatePitchedMidi) safe->owner.onCreatePitchedMidi(); break;
                case 67: if (safe->owner.onDraftAudioVariation) safe->owner.onDraftAudioVariation(trackID, clipID); break;
                case 47: safe->groupSelection(true); break;
                case 48: safe->groupSelection(false); break;
                case 52: safe->printSelection(clipBatch::Print::consolidate); break;
                case 54: safe->printSelection(clipBatch::Print::reverse); break;
                case 55: if (safe->owner.onPrintChannel)
                    safe->owner.onPrintChannel(trackID, inTimeline ? clipID : juce::String{}); break;
                case 4: safe->duplicate(); break;
                case 5: safe->eraseRegion(); break;
                case 6: safe->addMidiClip(b, free); safe->editMidi(); break;
                case 7: safe->splitRegion(timeline::snap(safe->session,b,free,safe->map)); break;
                case 8:
                    if (const auto span = safe->selectedClipSpan(); !span.isEmpty())
                    {
                        safe->session.loopStart = span.getStart(); safe->session.loopEnd = span.getEnd();
                        safe->session.loopEnabled = true; safe->rangeChanged();
                    }
                    break;
                case 26: safe->editTakes();break;
                case 29: if(safe->owner.onEditWarp)safe->owner.onEditWarp();break;
                case 50: if(safe->owner.onReviseCueFit)safe->owner.onReviseCueFit(trackID, clipID);break;
                case 53: if(safe->owner.onRevealPlacedTake)safe->owner.onRevealPlacedTake(trackID, clipID);break;
                case 63: if(safe->owner.onReviewPlacedInstrumentFit)safe->owner.onReviewPlacedInstrumentFit(trackID, clipID);break;
                case 51:
                    if (safe->owner.onPrintVectorArpeggio && safe->selectedClip() && canPrintVectorArpeggio(*safe->track()))
                        safe->owner.onPrintVectorArpeggio(trackID, clipID);
                    break;
                case 28: if(safe->owner.onMapBeats)safe->owner.onMapBeats();break;
                case 27: if(auto*c=safe->selectedClip()){c->timeLocked=!c->timeLocked;safe->mixChange();}break;
                case 25:
                    if (safe->track()->rowHeight != 0) { safe->track()->rowHeight = 0; safe->trackViewChanged(); }
                    break;
                default: break;
            }
        });
    }
    void startRename(bool clipName)
    {
        if (clipName && track() && track()->freeze)
            return;
        if (!track() || (clipName && !selectedClip())) return;
        renamingRegion = clipName;
        rename.setText(clipName ? selectedClip()->name : track()->name, false);
        positionRename();
        rename.setVisible(true);
        rename.grabKeyboardFocus();
        rename.selectAll();
    }
    void positionRename()
    {
        if (selected < 0) return;
        auto r = row(selected);
        if (renamingRegion && selectedClip())
        {
            const int x = juce::jlimit(header, juce::jmax(header, right - 80), int(xFor(selectedClip()->beat)));
            rename.setBounds(x, r.getY() + 3, juce::jmin(180, right - x), 25);
        }
        else rename.setBounds(40, r.getY() + 3, header - 45, 25);
    }
    void finishRename(bool save)
    {
        if (!rename.isVisible()) return;
        const auto value = rename.getText().trim();
        rename.setVisible(false);
        if (save && value.isNotEmpty() && track())
        {
            if (renamingRegion && track()->freeze)
                return;
            if (renamingRegion && selectedClip()) selectedClip()->name = value;
            else if (!renamingRegion) track()->name = value;
            mixChange();
        }
    }
    void changeListenerCallback(juce::ChangeBroadcaster*) override { repaint(); }
    void scrollBarMoved(juce::ScrollBar* bar,double) override
    {
        if(bar==&horizontal&&followSongFit&&std::abs(horizontal.getCurrentRangeStart()-timeline::bounds(session,false,map).getStart()*scale)>1.)followSongFit=false;
        alignTimeline();
        positionRename();
        updateFreezeButton();
        repaint();
    }
};

Arrangement::Arrangement(Session& s) : canvas(std::make_unique<Canvas>(s, *this))
{
    addAndMakeVisible(*canvas);
    setTitle("Arrangement");
}
Arrangement::~Arrangement() = default;
void Arrangement::resized() { canvas->setBounds(getLocalBounds()); }
void Arrangement::visibilityChanged() { if (!isVisible()) cancelRangeDrag(); }
int Arrangement::selectedClipIndex() const { return canvas->selectedClipIndex(); }
clipBatch::Address Arrangement::trackOrderFocus() const { return canvas->trackOrderFocus(); }
void Arrangement::refreshTrackOrder(const clipBatch::Address& focus) { canvas->refreshTrackOrder(focus); }
juce::Range<double> Arrangement::selectedClipSpan() const { return canvas->selectedClipSpan(); }
std::vector<sendThrows::Window> Arrangement::selectedSendThrowWindows() const { return canvas->selectedSendThrowWindows(); }
std::vector<std::pair<int, int>> Arrangement::selectedAudioClips() const { return canvas->selectedAudioClips(); }
void Arrangement::refresh() { canvas->refresh(); }
bool Arrangement::cancelRangeDrag() { return canvas->cancelRangeDrag(); }
void Arrangement::setFreezeProgress(int i, double proportion)
{
    canvas->showProgress(i, proportion);
}
void Arrangement::setConductorVisible(bool state){canvas->showConductor(state);}
bool Arrangement::conductorVisible()const{return canvas->conductorVisible();}
void Arrangement::editMeterAt(double beat){canvas->editMeterAt(beat);}
void Arrangement::setPlayhead(double beat) { canvas->position(beat); }
void Arrangement::refreshLiveMidiKeys() { canvas->refreshLiveMidiKeys(); }
void Arrangement::setAutomationVisible(bool visible) { canvas->showAutomation(visible); }
void Arrangement::setAutomationTarget(int trackIndex, const juce::String& laneId) { canvas->automationTarget(trackIndex, laneId); }
void Arrangement::editClipGain(int track,int clip) {canvas->editClipGain(track,clip);}
void Arrangement::cancelClipGainPreview() {canvas->cancelLevelPreview();}
void Arrangement::editMidi() { canvas->editMidi(); }
bool Arrangement::openMidiNotesInRange(int index, juce::Range<double> beats)
{
    return canvas->openMidiNotesInRange(index,beats);
}
void Arrangement::editMidiTakes(int track,int clip,const juce::String& id) {canvas->editMidiTakes(track,clip,id);}
void Arrangement::editTakes() { canvas->editTakes(); }
void Arrangement::editTakes(int index,int clip,const juce::String& takeId) { canvas->editTakes(index,clip,takeId); }
void Arrangement::stopTakeAudition() { canvas->stopTakeAudition(); }
void Arrangement::fitSong() { canvas->fitSong(); }
void Arrangement::zoomToSelectedClip() { canvas->fitClip(); }
void Arrangement::setPixelsPerBeat(float value) { canvas->zoom(value); }
float Arrangement::pixelsPerBeat() const { return canvas->scale; }
int Arrangement::selectedTrack() const { return canvas->selected; }
void Arrangement::selectTrack(int index) { canvas->setSelected(index); }
void Arrangement::revealClip(int trackIndex, int clipIndex) { canvas->revealClip(trackIndex, clipIndex); }
std::optional<Arrangement::FileDropLocation> Arrangement::externalAudioDrop(juce::Point<int> p,
    double duration, bool showPreview, int count)
{
    return canvas->externalAudioDrop(canvas->getLocalPoint(this, p), duration, showPreview, count);
}
std::optional<Arrangement::FileDropLocation> Arrangement::externalMidiDrop(juce::Point<int> p, bool showPreview, int count)
{
    return canvas->externalMidiDrop(canvas->getLocalPoint(this, p), showPreview, count);
}
void Arrangement::clearAudioDropPreview() { canvas->clearAudioDropPreview(); }
}
