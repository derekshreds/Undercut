#pragma once
#include "../Model/AutomationText.h"
#include "../Model/MidiArticulation.h"
#include "../Model/NoteQuantize.h"
#include "../Model/SendThrows.h"
#include "ArrangementGraphics.h"
#include "GrooveMenu.h"
#include "MeterGrid.h"
#include "MidiPerformanceLane.h"
#include "MidiReferenceNotes.h"
#include "MidiScale.h"
#include "Theme.h"
#include <bitset>
#include <cmath>
#include <cstdint>
#include <functional>
#include <juce_audio_basics/juce_audio_basics.h>
#include <set>

namespace studio
{
class MidiEditor final : public juce::Component, public juce::TooltipClient, private juce::ScrollBar::Listener
{
  public:
    MidiEditor(Session &s, const juce::String &id, int index, std::function<void()> changed,
               std::function<void()> transport, std::function<void(double)> seek,
               std::function<void(bool)> undo = {})
        : session(s), trackID(id), clipIndex(index), onChange(std::move(changed)),
          onTransport(std::move(transport)), onSeek(std::move(seek)), onUndo(std::move(undo)),
          performance(
              s, [this] { return clip(); }, selection),
          secondary(s, [this] { return clip(); }, selection, true)
    {
        using namespace arrangementGraphics;
        if (auto *t = track(); t && juce::isPositiveAndBelow(index, int(t->clips.size())))
            clipID = t->clips[size_t(index)].id;
        setTitle("MIDI piano roll");
        setOpaque(true);
        setWantsKeyboardFocus(true);
        for (auto *child : std::initializer_list<juce::Component *>{
                 &gridSize, &triplets, &strength, &quantizeButton, &velocity, &horizontal, &vertical,
                 &performance, &channels, &allChannels, &zoomIn, &zoomOut, &fit, &play, &grooveButton,
                 &audition, &scaleButton, &lengthButton})
            addAndMakeVisible(child);
        addChildComponent(secondary);
        addChildComponent(referenceNotes);
        referenceNotes.setTitle("Piano-roll reference notes");
        referenceNotes.setTooltip("Show notes from other instrument tracks against this clip.");
        referenceNotes.onClick = [this] { showReferenceMenu(); };
        addChildComponent(sendThrow);
        sendThrow.setTitle("Write send throw from selected notes");
        sendThrow.setTooltip("Open a track send during selected notes, with optional alternating stereo balance.");
        sendThrow.onClick = [this] {
            const auto* channel = track();
            const auto* region = clip();
            if (!writeSendThrow || !channel || channel->freeze || !region) return;
            std::vector<sendThrows::Window> windows;
            for (const int index : selection)
            {
                if (!juce::isPositiveAndBelow(index, int(region->notes.size()))) continue;
                const auto& note = region->notes[size_t(index)];
                if (!visible(note) || !std::isfinite(note.beat) || !std::isfinite(note.length)) continue;
                const auto start = std::max(0., note.beat);
                const auto end = std::min(region->length, note.beat + note.length);
                if (end > start)
                    windows.push_back({channel->id, {region->beat + start, region->beat + end}});
            }
            if (!windows.empty()) writeSendThrow(std::move(windows));
        };
        for (auto* child : std::initializer_list<juce::Component*>{&scaleRoot, &scaleMode, &snapPitch})
            addChildComponent(child);
        scaleButton.setTitle("Edit piano-roll scale guide");
        scaleRoot.setTitle("Scale root");
        scaleMode.setTitle("Piano-roll scale");
        scaleRoot.setTooltip("Tonic pitch class, applied across all octaves.");
        scaleMode.setTooltip("Highlight notes in this scale. Settings apply to this piano-roll window.");
        for (size_t i = 0; i < midiScale::roots.size(); ++i)
            scaleRoot.addItem(midiScale::roots[i], int(i) + 1);
        for (size_t i = 0; i < midiScale::modes.size(); ++i)
            scaleMode.addItem(midiScale::modes[i].name, int(i) + 1);
        scaleRoot.setSelectedId(1, juce::dontSendNotification);
        scaleMode.setSelectedId(1, juce::dontSendNotification);
        scaleRoot.onChange = scaleMode.onChange = [this] { readScaleGuide(); };
        snapPitch.setTitle("Snap new notes to scale");
        snapPitch.setTooltip("Snap new note pitches to the nearest scale tone. Hold Alt / Option for a chromatic note.");
        snapPitch.setClickingTogglesState(true);
        snapPitch.onClick = [this] { readScaleGuide(); };
        scaleButton.onClick = [this] {
            showScale = !showScale;
            for (auto* child : std::initializer_list<juce::Component*>{&scaleRoot, &scaleMode, &snapPitch})
                child->setVisible(showScale);
            readScaleGuide();
            resized();
        };
        readScaleGuide();
        lengthButton.setTitle("Note length tools");
        lengthButton.setTooltip("Scale note gates, stretch phrase timing or repeat within selected notes.");
        lengthButton.onClick = [this] { showLengthMenu(); };
        audition.setTitle("Audition piano-roll notes");
        audition.setTooltip(
            "Hear this instrument when you play the keys, draw or move notes while the transport is stopped.");
        audition.setClickingTogglesState(true);
        setAuditionEnabled(true);
        audition.onClick = [this] {
            setAuditionEnabled(audition.getToggleState());
            if (onAuditionToggle)
                onAuditionToggle(audition.getToggleState());
        };
        play.setTitle("Piano-roll transport");
        play.setTooltip("Play or stop the session (Space)");
        play.onClick = [this] {
            stopAudition();
            if (onTransport)
                onTransport();
        };
        channels.setTitle("Edit MIDI channel");
        channels.setTooltip(
            "Choose the channel for new notes and controller edits. The lower menu reassigns selected notes.");
        juce::PopupMenu assign;
        for (int ch = 1; ch <= 16; ++ch)
        {
            channels.addItem("Ch " + juce::String(ch), ch);
            assign.addItem(100 + ch, "Channel " + juce::String(ch));
        }
        channels.getRootMenu()->addSeparator();
        channels.getRootMenu()->addSubMenu("Move selected notes to channel", assign);
        if (auto *c = clip(); c && !c->notes.empty())
            editChannel = juce::jlimit(1, 16, c->notes.front().channel);
        else if (c && !c->controls.empty())
            editChannel = juce::jlimit(1, 16, c->controls.front().channel);
        channels.setSelectedId(editChannel, juce::dontSendNotification);
        channels.onChange = [this] {
            const int id = channels.getSelectedId();
            if (id >= 101 && id <= 116)
            {
                const int target = id - 100;
                if (auto *c = clip())
                {
                    const auto linked = midiEdit::pressureFor(*c, selection);
                    bool changed = false;
                    for (int i : selection)
                        if (juce::isPositiveAndBelow(i, int(c->notes.size())) &&
                            c->notes[size_t(i)].channel != target)
                        {
                            c->notes[size_t(i)].channel = target;
                            changed = true;
                        }
                    if (changed)
                    {
                        midiEdit::followNotes(*c, linked);
                        editChannel = target;
                        if (onChange)
                            onChange();
                    }
                }
                channels.setSelectedId(editChannel, juce::dontSendNotification);
            }
            else if (id >= 1 && id <= 16)
                editChannel = id;
            refreshGrid();
        };
        allChannels.setTitle("Show notes on all channels");
        allChannels.setTooltip(
            "Show notes on all channels. Turn off to see and edit only the selected channel.");
        allChannels.setClickingTogglesState(true);
        allChannels.setToggleState(true, juce::dontSendNotification);
        allChannels.active = true;
        allChannels.onClick = [this] {
            allChannels.active = allChannels.getToggleState();
            refreshGrid();
        };
        zoomOut.setTitle("Zoom out in time");
        zoomIn.setTitle("Zoom in in time");
        fit.setTitle("Fit MIDI clip");
        fit.setTooltip("Fit the clip and the visible reference pitches in the editor.");
        zoomIn.onClick = [this] { zoomTime(beatWidth * 1.6, grid().getCentreX()); };
        zoomOut.onClick = [this] { zoomTime(beatWidth / 1.6, grid().getCentreX()); };
        fit.onClick = [this] { fitView(); };
        for (auto *lane : {&performance, &secondary})
        {
            lane->onChange = [this] {
                refreshSelection();
                refreshLanes();
                repaint();
                if (onChange)
                    onChange();
            };
            lane->onSelection = [this] {
                refreshSelection();
                performance.repaint();
                secondary.repaint();
                repaint();
            };
            lane->onTransport = onTransport;
            lane->onBeginEdit = [this] { alignLanes(); };
            lane->onUndo = onUndo;
            lane->onWheel = [this](const juce::MouseEvent &e, const juce::MouseWheelDetails &w) {
                auto ev = e.getEventRelativeTo(this);
                if (e.mods.isCommandDown() || e.mods.isCtrlDown())
                    zoomTime(beatWidth * std::pow(1.9, w.deltaY), ev.x);
                else
                    horizontal.setCurrentRangeStart(horizontal.getCurrentRangeStart() -
                                                    (w.deltaX != 0 ? w.deltaX : w.deltaY) * 185.);
            };
            lane->onLaneToggle = [this] {
                secondary.setVisible(!secondary.isVisible());
                refreshLanes();
                resized();
                repaint();
            };
        }
        const char *labels[] = {"Off", "1/1", "1/2", "1/4", "1/8", "1/16", "1/32", "1/64"};
        for (int i = 0; i < int(gridValues.size()); ++i)
            gridSize.addItem(labels[i], i + 1);
        gridSize.setTitle("Piano-roll grid");
        gridSize.setTooltip("Shared project snap grid. Hold Alt / Option to bypass it for one edit.");
        triplets.setTitle("Triplet grid");
        triplets.setTooltip("Use triplet subdivisions for editing and quantizing");
        triplets.setClickingTogglesState(true);
        strength.setTitle("Quantize strength");
        strength.setTooltip("How far each existing note moves toward its nearest grid line");
        for (int pct : {25, 50, 75, 100})
            strength.addItem(juce::String(pct) + "%", pct);
        strength.setSelectedId(100, juce::dontSendNotification);
        grooveButton.setTitle("Groove quantization");
        grooveButton.setTooltip(
            "Capture or apply timing and velocity patterns to the selected notes or visible channel.");
        grooveButton.onClick = [this] {
            auto safe = juce::Component::SafePointer<MidiEditor>(this);
            showGrooveMenu(
                grooveButton, session, [safe] { return safe ? safe->clip() : nullptr; },
                [safe] { return safe ? safe->targetNotes() : std::set<int>{}; },
                [safe] {
                    if (safe)
                    {
                        safe->refreshGrid();
                        if (safe->onChange)
                            safe->onChange();
                    }
                });
        };
        quantizeButton.setTitle("Quantize note starts");
        quantizeButton.onClick = [this] { applyQuantize(); };
        for (auto *picker : {&gridSize, &strength, &scaleRoot, &scaleMode})
        {
            picker->setColour(juce::ComboBox::backgroundColourId, juce::Colour(0xff262931));
            picker->setColour(juce::ComboBox::outlineColourId, line);
            picker->setColour(juce::ComboBox::textColourId, text);
            picker->setWantsKeyboardFocus(false);
        }
        gridSize.onChange = [this] {
            int i = gridSize.getSelectedId() - 1;
            if (juce::isPositiveAndBelow(i, int(gridValues.size())) &&
                session.snapGrid != gridValues[size_t(i)])
            {
                session.snapGrid = gridValues[size_t(i)];
                gridChanged();
            }
        };
        triplets.onClick = [this] {
            session.tripletGrid = triplets.getToggleState();
            gridChanged();
        };
        velocity.setSliderStyle(juce::Slider::LinearHorizontal);
        velocity.setTextBoxStyle(juce::Slider::TextBoxRight, false, 37, 20);
        velocity.setTitle("Note velocity");
        velocity.setTooltip("Velocity of selected notes and newly drawn notes");
        velocity.setColour(juce::Slider::trackColourId, accent.withAlpha(.7f));
        velocity.setColour(juce::Slider::thumbColourId, accent);
        velocity.setColour(juce::Slider::backgroundColourId, line);
        velocity.setColour(juce::Slider::textBoxTextColourId, text);
        velocity.setColour(juce::Slider::textBoxOutlineColourId, line);
        velocity.setColour(juce::Slider::textBoxBackgroundColourId, juce::Colour(0xff25272e));
        velocity.setRange(1, 127, 1);
        velocity.setValue(98, juce::dontSendNotification);
        velocity.onDragStart = [this] {
            editingVelocity = true;
            velocityChanged = false;
        };
        velocity.onValueChange = [this] {
            auto *c = clip();
            if (!c)
                return;
            const auto v = float(velocity.getValue() / 127.);
            bool changed = false;
            for (int index : selection)
                if (juce::isPositiveAndBelow(index, int(c->notes.size())))
                {
                    auto &n = c->notes[size_t(index)];
                    changed |= n.velocity != v;
                    n.velocity = v;
                }
            if (changed && editingVelocity)
                velocityChanged = true;
            else if (changed && onChange)
                onChange();
            repaint();
        };
        velocity.onDragEnd = [this] {
            editingVelocity = false;
            if (velocityChanged && onChange)
                onChange();
            velocityChanged = false;
        };
        refreshGrid();
        for (auto *bar : {&horizontal, &vertical})
        {
            scrollbar(*bar);
            bar->addListener(this);
        }
        setSize(960, 620);
        int center = 62;
        if (auto *c = clip(); c && !c->notes.empty())
        {
            center = 0;
            for (const auto &n : c->notes)
                center += n.pitch;
            center /= int(c->notes.size());
        }
        vertical.setCurrentRangeStart((127 - center) * keyHeight - grid().getHeight() * .5);
    }

    ~MidiEditor() override
    {
        stopAudition();
    }
    std::function<std::uint64_t(const juce::String &, int, int, float)> onAuditionNote;
    std::function<void(std::uint64_t)> onReleaseAudition;
    std::function<void(bool)> onAuditionToggle;
    void setAuditionEnabled(bool enabled)
    {
        audition.setToggleState(enabled, juce::dontSendNotification);
        audition.active = enabled;
        if (!enabled)
            stopAudition();
        audition.repaint();
    }
    void stopAudition()
    {
        auditionGesture = AuditionGesture::none;
        releaseVoice();
    }
    void focusLost(FocusChangeType) override
    {
        cancelPointerEdit();
    }
    void visibilityChanged() override
    {
        if (!isShowing())
            cancelPointerEdit();
    }
    std::function<void()> onGridChange;
    std::function<bool()> isPlaying;

    void setSendThrowCallback(std::function<void(std::vector<sendThrows::Window>)> callback)
    {
        writeSendThrow = std::move(callback);
        sendThrow.setVisible(bool(writeSendThrow));
        refreshSelection();
        resized();
    }

    std::function<void(const midiReferenceNotes::Selection&)> onReferenceContextChanged;
    void setReferenceContext(midiReferenceNotes::Selection selected)
    {
        referenceContext = std::move(selected);
        refreshReferences();
        resized();
        repaint();
    }

    void refreshGrid()
    {
        map=ConductorMap(session);
        if (noteDrag)
        {
            const auto* current = clip();
            if (!current || !dragMatches(*current))
                cancelPointerEdit();
        }
        auto position = std::find(gridValues.begin(), gridValues.end(), session.snapGrid);
        if (position != gridValues.end())
            gridSize.setSelectedId(int(position - gridValues.begin()) + 1, juce::dontSendNotification);
        else
            gridSize.setText(juce::String(session.snapGrid, 3) + " beats", juce::dontSendNotification);
        triplets.setToggleState(session.tripletGrid, juce::dontSendNotification);
        triplets.active = session.tripletGrid;
        triplets.setEnabled(session.snapGrid > 0);
        refreshSelection();
        refreshLanes();
        refreshReferences();
        resized();
        repaint();
    }

    bool valid() const
    {
        return clip() != nullptr;
    }

    void revealNote(double clipBeat, int pitch)
    {
        horizontal.setCurrentRangeStart(juce::jmax(0.,clipBeat*beatWidth-grid().getWidth()*.15));
        vertical.setCurrentRangeStart((127-pitch+.5)*keyHeight-grid().getHeight()*.5);
        alignLanes();
        repaint();
    }

    void position(double beat)
    {
        const auto *c = clip();
        if (!c)
            return;
        if (isPlaying)
        {
            bool running = isPlaying();
            if (running && auditionGesture != AuditionGesture::none)
                stopAudition();
            if (play.active != running)
            {
                play.active = running;
                play.glyph = running ? ui::Icon::stop : ui::Icon::play;
                play.repaint();
            }
        }
        const auto localBeat = beat - c->beat;
        if (localBeat == playhead)
            return;
        const auto old = juce::roundToInt(xFor(playhead)), next = juce::roundToInt(xFor(localBeat));
        playhead = localBeat;
        alignLanes();
        repaint(old - 3, rulerTop(), 6, grid().getHeight() + timeline + harmonyHeight());
        repaint(next - 3, rulerTop(), 6, grid().getHeight() + timeline + harmonyHeight());
    }

    void refreshLiveMidiKeys(const std::function<std::bitset<128>(int)>& read)
    {
        if (!read) return;
        const auto current = read(allChannels.getToggleState() ? 0 : editChannel);
        if (current == liveMidiKeys) return;
        liveMidiKeys = current;
        repaint(keyboard());
    }

    void resized() override
    {
        const bool compact = getHeight() < 365;
        top = (compact ? 78 : 101) + (showScale ? (compact ? 27 : 31) : 0) + harmonyHeight();
        timeline = compact ? 18 : 24;
        const auto r = grid();
        audition.setBounds(2, rulerTop(), keys - 4, timeline - 1);
        const auto w = getWidth();
        auto header = getLocalBounds().removeFromTop(compact ? 30 : 38).reduced(10, compact ? 2 : 5);
        play.setBounds(header.removeFromRight(32));
        header.removeFromRight(4);
        fit.setBounds(header.removeFromRight(36));
        header.removeFromRight(3);
        zoomIn.setBounds(header.removeFromRight(25));
        zoomOut.setBounds(header.removeFromRight(25));
        header.removeFromRight(8);
        allChannels.setBounds(header.removeFromRight(70));
        header.removeFromRight(4);
        channels.setBounds(header.removeFromRight(75));
        header.removeFromRight(8);
        velocity.setBounds(header.removeFromRight(w >= 700 ? 116 : 75));
        captionEnd = velocity.getX() - (w >= 700 ? 55 : 10);
        const auto toolY = compact ? 32 : 44;
        const auto toolH = compact ? 23 : 25;
        const bool narrow = w < 700;
        gridSize.setBounds(narrow ? 30 : 42, toolY, narrow ? 62 : 60, toolH);
        triplets.setBounds(narrow ? 96 : 108, toolY, narrow ? 48 : 55, toolH);
        strength.setBounds(narrow ? 192 : 220, toolY, narrow ? 56 : 77, toolH);
        quantizeButton.setBounds(w - (narrow ? 113 : 144), toolY - 1, narrow ? 103 : 134, toolH + 2);
        grooveButton.setBounds(quantizeButton.getX() - (narrow ? 63 : 79), toolY - 1, narrow ? 58 : 73, toolH + 2);
        lengthButton.setBounds(grooveButton.getX() - (narrow ? 58 : 68), toolY - 1, narrow ? 53 : 62, toolH + 2);
        const auto scaleX = strength.getRight() + 7;
        scaleButton.setBounds(scaleX, toolY - 1, juce::jlimit(1, 108, lengthButton.getX() - scaleX - 5), toolH + 2);
        const int guideY = compact ? 58 : 74;
        scaleRoot.setBounds(51, guideY, 108, toolH);
        scaleMode.setBounds(210, guideY, 144, toolH);
        snapPitch.setBounds(362, guideY, 108, toolH);
        vertical.setBounds(r.getRight(), r.getY(), 10, r.getHeight());
        const int lower = secondary.isVisible() ? laneHeight() / 2 : 0;
        performance.setBounds(0, r.getBottom(), getWidth(), laneHeight() - lower);
        secondary.setBounds(0, performance.getBottom(), getWidth(), lower);
        horizontal.setBounds(r.getX(), r.getBottom() + laneHeight(), r.getWidth(), 10);
        sendThrow.setBounds(getWidth() - 110, getHeight() - 25, 100, 22);
        const int referenceRight = sendThrow.isVisible() ? sendThrow.getX() - 6 : getWidth() - 10;
        referenceNotes.setBounds(referenceRight - 126, getHeight() - 25, 126, 22);
        vertical.setRangeLimits(0, 128 * keyHeight);
        vertical.setCurrentRange(vertical.getCurrentRangeStart(), r.getHeight());
        horizontal.setRangeLimits(0,
                                  juce::jmax(double(r.getWidth()), clip() ? clip()->length * beatWidth : 0.0));
        horizontal.setCurrentRange(horizontal.getCurrentRangeStart(), r.getWidth());
        alignLanes();
    }

    juce::String getTooltip() override
    {
        const auto p = getMouseXYRelative();
        if (keyboard().contains(p))
            return "Play " + juce::MidiMessage::getMidiNoteName(keyAt(p.y), true, true, 4) + " on channel " +
                   juce::String(editChannel) + ". Shift-click selects the note row. Right-click a key to move or swap rows.";
        if (p.y >= top - harmonyHeight() && p.y < top && p.x >= keys)
        {
            const auto beat = beatAt(p.x);
            for (const auto& span : harmonySpans)
                if (span.beats.contains(beat)) return harmonyName + " / " + span.name + " / " + span.notes;
            return harmonyName + " / Click to set the playhead";
        }
        if (p.y >= rulerTop() && p.y < top && p.x >= keys)
            return "Click to set the playhead";
        if (!grid().contains(p))
            return {};
        if (auto *c = clip())
            for (const auto &n : c->notes)
                if (visible(n) && noteBounds(n).contains(p.toFloat()))
                    return juce::MidiMessage::getMidiNoteName(n.pitch, true, true, 4) + "  (" +
                           juce::String(n.pitch) + ")   /   Velocity " +
                           juce::String(juce::roundToInt(n.velocity * 127.f)) + "   /   " +
                           juce::String(n.length, 2) +
                           " beats. Shift-click to extend selection; drag the right edge to resize.";
        for (const auto& layer : referenceLayers)
            for (const auto& region : layer.notes)
                if (referenceBounds(region).contains(p.toFloat()))
                    return layer.name + " / " + juce::MidiMessage::getMidiNoteName(region.pitch, true, true, 4) +
                           " / Reference note";
        if (scaleGuide.enabled() && scaleGuide.snap)
            return "Click to draw " + juce::MidiMessage::getMidiNoteName(scaleGuide.entryPitch(keyAt(p.y), false),
                true, true, 4) + ". Hold Alt / Option for a chromatic note or drag a box to select notes.";
        return "Click to draw a note or drag a box to select notes";
    }

    void paint(juce::Graphics &g) override
    {
        using namespace arrangementGraphics;
        g.fillAll(ink);
        const auto r = grid();
        const auto *t = track();
        const auto *c = clip();
        const auto pigment = t ? t->colour : accent;
        g.setColour(panel);
        g.fillRect(0, 0, getWidth(), rulerTop());
        trackGlyph(g, {13.f, 11.f, 23.f, 23.f},
                   t && t->instrument == "pad" ? TrackGlyph::pad : TrackGlyph::keys, pigment);
        label(g, c ? c->name : "Piano roll", {46, 3, juce::jmax(0, captionEnd - 46), 33}, 19.f, text, true);
        const bool narrow = getWidth() < 700;
        label(g, "Grid", gridSize.getBounds().translated(narrow ? -25 : -33, 0).withWidth(narrow ? 24 : 32),
              narrow ? 12.3f : 13.f, dim);
        const int strengthLabelWidth = narrow ? 43 : 52;
        label(g, "Strength", strength.getBounds().translated(-strengthLabelWidth - 2, 0).withWidth(strengthLabelWidth),
              12.6f, dim, false, juce::Justification::centredRight);
        if (showScale)
        {
            g.setColour(ink.interpolatedWith(panel, .6f));
            g.fillRoundedRectangle(juce::Rectangle<float>(8.f, float(scaleRoot.getY()) - 1.f,
                float(getWidth() - 16), float(scaleRoot.getHeight()) + 2.f), 4.f);
            label(g, "Root", scaleRoot.getBounds().translated(-40, 0).withWidth(34), 12.6f, dim, false,
                  juce::Justification::centredRight);
            label(g, "Scale", scaleMode.getBounds().translated(-43, 0).withWidth(37), 12.6f, dim, false,
                  juce::Justification::centredRight);
        }
        if (getWidth() >= 700)
            label(g, "Velocity", velocity.getBounds().translated(-52, 0).withWidth(50), 12.5f, dim);
        const juce::String count = selection.empty()
                                       ? "No notes selected"
                                       : juce::String(int(selection.size())) +
                                             (selection.size() == 1 ? " note selected" : " notes selected");
        if (footerHeight() > 0)
            label(g, count, {11, getHeight() - 25, 145, 24}, 12.2f, dim, true);
        if (getHeight() >= 365)
        {
            const auto helpRight = referenceNotes.isVisible() ? referenceNotes.getX()
                                 : sendThrow.isVisible() ? sendThrow.getX() : getWidth();
            label(g, "Click to draw   /   Drag empty space to select   /   Q to quantize",
                  {161, getHeight() - 25, juce::jmax(0, helpRight - 174), 24},
                  12.f, dim);
        }
        g.setColour(juce::Colour(0xff202229));
        g.fillRect(r.getX(), rulerTop(), r.getWidth(), timeline);
        if (harmonyHeight() > 0)
        {
            g.setColour(juce::Colour(0xff202731));
            g.fillRect(0, top - harmonyHeight(), getWidth(), harmonyHeight());
            label(g, "Harmony", {5, top - harmonyHeight(), keys - 8, harmonyHeight()}, 11.1f, dim, true);
        }
        std::array<bool, 128> selectedPitches{};
        if (c)
            for (int i : selection)
                if (juce::isPositiveAndBelow(i, int(c->notes.size())))
                {
                    const auto pitch = previewNote(i, c->notes[size_t(i)]).pitch;
                    if (juce::isPositiveAndBelow(pitch, 128))
                        selectedPitches[size_t(pitch)] = true;
                }
        g.saveState();
        g.reduceClipRegion(juce::Rectangle<int>(0, r.getY(), getWidth(), r.getHeight()));
        for (int pitch = keyAt(r.getY()); pitch >= 0; --pitch)
        {
            const auto y = juce::roundToInt(yFor(pitch));
            if (y >= r.getBottom())
                break;
            const auto visible = juce::Rectangle<int>(0, y, getWidth() - 10, keyHeight)
                                     .getIntersection({0, r.getY(), getWidth(), r.getHeight()});
            if (visible.isEmpty())
                continue;
            const auto pitchClass = pitch % 12;
            const bool black =
                pitchClass == 1 || pitchClass == 3 || pitchClass == 6 || pitchClass == 8 || pitchClass == 10;
            auto rowColour = selectedPitches[size_t(pitch)] ? ink.interpolatedWith(pigment, .12f)
                                                           : juce::Colour(black ? 0xff14161c : 0xff1d2027);
            const bool rootPitch = scaleGuide.enabled() && scaleGuide.isRoot(pitch);
            if (scaleGuide.enabled() && scaleGuide.contains(pitch))
                rowColour = rowColour.interpolatedWith(accent, rootPitch ? .18f : .076f);
            g.setColour(rowColour);
            g.fillRect(visible);
            const bool pressed = liveMidiKeys[size_t(pitch)];
            const bool auditioning = auditionToken != 0 && pitch == auditionPitch;
            const auto keyColour = pressed ? accent : pigment;
            g.setColour(pressed || auditioning ? keyColour : juce::Colour(0xffc9cad1));
            g.fillRect(visible.withWidth(keys - 1));
            g.setColour(juce::Colour(0xff8f919c));
            g.fillRect(visible.withWidth(keys - 1).withHeight(1));
            if (black)
            {
                auto blackKey = visible.withWidth(keys - 9);
                g.setColour(pressed || auditioning ? keyColour : juce::Colour(0xff282b33));
                g.fillRoundedRectangle(blackKey.toFloat(), 1.5f);
                g.setColour(juce::Colour(0xff444854));
                g.fillRect(blackKey.reduced(1, 1).withHeight(1));
            }
            if (selectedPitches[size_t(pitch)])
            {
                g.setColour(pigment);
                g.fillRect(visible.withX(keys - 6).withWidth(4));
            }
            if (rootPitch)
            {
                g.setColour(accent.withAlpha(.68f));
                g.fillRect(visible.withX(keys).withWidth(2));
            }
            if (keyHeight >= 13)
            {
                const int labelHeight = juce::jmax(keyHeight, 12);
                metric(g, juce::MidiMessage::getMidiNoteName(pitch, true, true, 4), {4, y, 32, labelHeight},
                       pitchClass == 0 ? 12.f : 11.f, black && !pressed ? text : ink);
                if (keyHeight >= 13)
                    metric(g, juce::String(pitch), {34, y, 25, labelHeight}, 10.f,
                           black && !pressed ? dim : juce::Colour(0xff484c56));
            }
            if (pitchClass == 0)
            {
                g.setColour(juce::Colour(0xff41444f));
                if (y + keyHeight - 1 < r.getBottom())
                    g.drawHorizontalLine(y + keyHeight - 1, float(r.getX()), float(r.getRight()));
            }
        }
        if (keyHeight < 13)
        {
            // At overview scales a readable octave label spans several narrow semitone rows.
            for (int pitch = 0; pitch < 128; pitch += 12)
            {
                const int y = juce::roundToInt(yFor(pitch) + .5f * keyHeight - 6.f);
                if (y + 12 <= r.getY() || y >= r.getBottom())
                    continue;
                juce::Rectangle<int> tab(1, y, 25, 12);
                g.setColour(juce::Colour(0xff303641));
                g.fillRoundedRectangle(tab.toFloat(), 2.f);
                metric(g, juce::MidiMessage::getMidiNoteName(pitch, true, true, 4), tab, 10.6f, text,
                       juce::Justification::centred);
            }
        }
        g.restoreState();
        if (!c)
            return;
        juce::Graphics::ScopedSaveState save(g);
        g.reduceClipRegion(r.withTop(rulerTop()));
        const auto leftBeat = c->beat + beatAt(r.getX()), rightBeat = c->beat + beatAt(r.getRight());
        const auto step=timeline::step(session);
        if(session.snapGrid!=4.)meterGrid::subdivisions(map,leftBeat,rightBeat,step,beatWidth,[&](double time){g.setColour(juce::Colour(0xff292c35));g.drawVerticalLine(juce::roundToInt(xFor(time-c->beat)),float(top),float(r.getBottom()));});
        int lastLabel=-100;
        meterGrid::pulses(map,leftBeat,rightBeat,beatWidth,[&](double time,int bar,int pulse,double,double){
            const int x=juce::roundToInt(xFor(time-c->beat));g.setColour(juce::Colour(pulse?0xff343842:0xff505461));g.drawVerticalLine(x,float(pulse?top-4:rulerTop()),float(r.getBottom()));
            if(!pulse && x>=lastLabel+36){metric(g,juce::String(bar+1).paddedLeft('0',2),{x+4,rulerTop(),48,timeline},12.f,text);lastLabel=x;}});
        const auto endX = juce::roundToInt(xFor(c->length));
        if (harmonyHeight() > 0)
        {
            const auto strip = juce::Rectangle<int>(keys, top - harmonyHeight(), r.getWidth(), harmonyHeight());
            if (harmonySpans.empty())
                label(g, "No simultaneous chord voicing in this clip", strip.reduced(8, 0), 11.5f, dim);
            for (const auto& span : harmonySpans)
            {
                const int start = juce::roundToInt(xFor(span.beats.getStart()));
                const int end = juce::roundToInt(xFor(span.beats.getEnd()));
                auto item = strip.getIntersection({start, strip.getY(), end - start, strip.getHeight()});
                if (item.isEmpty()) continue;
                g.setColour(harmonyColour.withAlpha(.29f));
                g.fillRoundedRectangle(item.reduced(1, 2).toFloat(), 3.f);
                g.setColour(harmonyColour.withAlpha(.8f));
                g.fillRect(item.withWidth(2).reduced(0, 3));
                if (item.getWidth() >= 32)
                    label(g, span.name, item.reduced(6, 0), 11.5f, text, true);
            }
        }
        if (endX < r.getRight())
        {
            g.setColour(juce::Colours::black.withAlpha(.47f));
            g.fillRect(endX, r.getY(), r.getRight() - endX, r.getHeight());
        }
        {
            juce::Graphics::ScopedSaveState notes(g);
            g.reduceClipRegion(r.withRight(juce::jmin(r.getRight(), endX)));
            for (const auto& layer : referenceLayers)
                for (const auto& region : layer.notes)
                {
                    const auto bounds = referenceBounds(region);
                    if (!g.clipRegionIntersects(bounds.getSmallestIntegerContainer())) continue;
                    const auto colour = layer.colour.interpolatedWith(dim, .22f);
                    g.setColour(colour.withAlpha(.20f));
                    g.fillRoundedRectangle(bounds, 2.f);
                    g.setColour(colour.withAlpha(.76f));
                    g.drawRoundedRectangle(bounds.reduced(.5f), 2.f, .9f);
                }
            const auto* drag = noteDrag && noteDrag->changed() ? &*noteDrag : nullptr;
            size_t nextEdited = 0;
            for (int i = 0; i < int(c->notes.size()); ++i)
            {
                auto n = c->notes[size_t(i)];
                if (drag && nextEdited < drag->originals.size() && drag->originals[nextEdited].first == i)
                {
                    drag->apply(n);
                    ++nextEdited;
                }
                if (!visible(n))
                    continue;
                const auto b = noteBounds(n);
                if (!g.clipRegionIntersects(b.getSmallestIntegerContainer()))
                    continue;
                const bool isSelected = selection.count(i) != 0;
                const auto noteColour =
                    n.channel == editChannel
                        ? pigment
                        : juce::Colour::fromHSV(std::fmod(.12f + n.channel * .139f, 1.f), .52f, .86f, 1.f);
                const auto face = ink.interpolatedWith(noteColour, .53f + .47f * n.velocity);
                g.setGradientFill(juce::ColourGradient(face.interpolatedWith(text, .1f), 0, b.getY(),
                                                       face.interpolatedWith(ink, .11f), 0, b.getBottom(),
                                                       false));
                g.fillRoundedRectangle(b, 2.f);
                g.setColour(isSelected ? text : noteColour);
                g.fillRoundedRectangle(b.withWidth(juce::jmin(b.getWidth(), 2.f)), .7f);
                if (isSelected)
                    g.drawRoundedRectangle(b.reduced(.6f), 2.f, 1.2f);
                if (b.getWidth() > 32 && b.getHeight() >= 12)
                    metric(g, juce::MidiMessage::getMidiNoteName(n.pitch, true, true, 4),
                           b.toNearestInt().reduced(5, 0), 10.5f, ink);
            }
        }
        if (marquee)
        {
            auto area = selectionBox.getIntersection(r.toFloat());
            g.setColour(accent.withAlpha(.13f));
            g.fillRect(area);
            g.setColour(accent.withAlpha(.9f));
            g.drawRect(area, 1.f);
        }
        if (playhead >= 0 && playhead < c->length)
        {
            const auto head = xFor(playhead) + .5f;
            g.setColour(accent);
            g.drawLine(head, float(rulerTop()), head, float(r.getBottom()), 1.5f);
            g.fillRect(head - 2.f, float(rulerTop()), 4.f, 5.f);
        }
    }

    void mouseDown(const juce::MouseEvent &e) override
    {
        cancelPointerEdit();
        auto *c = clip();
        if (!c)
            return;
        if (keyboard().contains(e.getPosition()))
        {
            const int pitch = keyAt(e.y);
            if (e.mods.isPopupMenu())
            {
                grabKeyboardFocus();
                showPitchRowMenu(pitch);
            }
            else if (e.mods.isLeftButtonDown())
            {
                grabKeyboardFocus();
                if (e.mods.isShiftDown())
                {
                    if (e.mods.isCommandDown()) swapSelectedPitchRow(pitch);
                    else selectPitchRow(pitch);
                }
                else
                {
                    auditionGesture = AuditionGesture::keyboard;
                    auditionVoice(pitch, editChannel, float(velocity.getValue() / 127.));
                }
            }
            return;
        }
        if (e.x >= keys && e.y >= rulerTop() && e.y < top)
        {
            const auto target = c->beat + juce::jlimit(0., c->length, beatAt(e.x));
            if (onSeek)
                onSeek(target);
            editCursor = target - c->beat;
            position(target);
            grabKeyboardFocus();
            return;
        }
        if (!grid().contains(e.getPosition()))
            return;
        grabKeyboardFocus();
        editCursor = beatAt(e.x);
        click = e.position;
        const bool additive = e.mods.isShiftDown() || e.mods.isCommandDown();
        int hit = -1;
        for (int i = int(c->notes.size()) - 1; i >= 0; --i)
            if (visible(c->notes[size_t(i)]) && noteBounds(c->notes[size_t(i)]).contains(e.position))
            {
                hit = i;
                break;
            }
        if (e.mods.isPopupMenu())
        {
            if (hit >= 0)
            {
                if (!selection.count(hit))
                    selection = {hit};
                erase();
            }
            return;
        }
        if (hit < 0)
        {
            emptyDown = true;
            allowDraw = !additive;
            if (allowDraw && beatAt(e.x) < c->length)
            {
                auditionGesture = AuditionGesture::note;
                auditionVoice(scaleGuide.entryPitch(keyAt(e.y), e.mods.isAltDown()), editChannel,
                              float(velocity.getValue() / 127.));
            }
            if (!additive)
                selection.clear();
            baseSelection = selection;
            refreshSelection();
            repaint();
            return;
        }
        if (additive && selection.count(hit))
        {
            selection.erase(hit);
            refreshSelection();
            repaint();
            return;
        }
        if (!additive && !selection.count(hit))
            selection.clear();
        else if (!additive && selection.size() > 1)
            collapse = true;
        selection.insert(hit);
        primary = hit;
        if (allChannels.getToggleState() && editChannel != c->notes[size_t(hit)].channel)
        {
            editChannel = c->notes[size_t(hit)].channel;
            channels.setSelectedId(editChannel, juce::dontSendNotification);
            refreshLanes();
        }
        performance.followPitch(c->notes[size_t(hit)].pitch);
        secondary.followPitch(c->notes[size_t(hit)].pitch);
        refreshSelection();
        const auto bounds = noteBounds(c->notes[size_t(hit)]);
        const bool resizing = e.position.x >= bounds.getRight() - juce::jmin(7.f, bounds.getWidth() / 3);
        noteDrag.emplace(NoteDrag{session.folder, c->beat, c->length, c->notes.size(),
                                  c->notes[size_t(primary)], {}, resizing});
        auto& drag = *noteDrag;
        drag.originals.reserve(selection.size());
        for (int i : selection)
            drag.originals.emplace_back(i, c->notes[size_t(i)]);
        if (!additive)
        {
            auditionGesture = AuditionGesture::note;
            auditionVoice(drag.anchor.pitch, drag.anchor.channel, drag.anchor.velocity);
        }
        repaint();
    }

    void mouseDrag(const juce::MouseEvent &e) override
    {
        if (auditionGesture == AuditionGesture::keyboard)
        {
            if (keyboard().contains(e.getPosition()))
                auditionVoice(keyAt(e.y), editChannel, float(velocity.getValue() / 127.));
            else
                releaseVoice();
            return;
        }
        auto *c = clip();
        if (!c || !e.mouseWasDraggedSinceMouseDown())
            return;
        if (emptyDown)
        {
            stopAudition();
            marquee = true;
            selectionBox = juce::Rectangle<float>(click, e.position);
            selection = baseSelection;
            for (size_t i = 0; i < c->notes.size(); ++i)
                if (visible(c->notes[i]) && selectionBox.intersects(noteBounds(c->notes[i])))
                    selection.insert(int(i));
            refreshSelection();
            repaint();
            return;
        }
        if (!noteDrag)
            return;
        if (!dragMatches(*c))
        {
            cancelPointerEdit();
            return;
        }
        auto& drag = *noteDrag;
        const auto& anchor = drag.anchor;
        const bool resizing = drag.resizing;
        collapse = false;
        const double dx = double(e.getDistanceFromDragStartX()) / beatWidth;
        double delta =
            dx == 0
                ? 0.
                : (resizing ? timeline::snap(session, c->beat + anchor.beat + anchor.length + dx,
                                             e.mods.isAltDown()) -
                                  c->beat - anchor.beat - anchor.length
                            : midi::snapStart(session, *c, anchor.beat + dx, e.mods.isAltDown(),map) - anchor.beat);
        double lower = -c->length, upper = c->length;
        int lowPitch = -127, highPitch = 127;
        for (const auto &item : drag.originals)
        {
            auto &n = item.second;
            lower = std::max(lower, resizing ? .001 - n.length : -n.beat);
            upper = std::min(upper, c->length - n.beat - n.length);
            lowPitch = std::max(lowPitch, -n.pitch);
            highPitch = std::min(highPitch, 127 - n.pitch);
        }
        delta = juce::jlimit(std::min(lower, 0.), std::max(upper, 0.), delta);
        const int pitchDelta = juce::jlimit(
            lowPitch, highPitch, -juce::roundToInt(double(e.getDistanceFromDragStartY()) / keyHeight));
        drag.timeOffset = delta;
        drag.pitchOffset = resizing ? 0 : pitchDelta;
        if (auditionGesture == AuditionGesture::note && !resizing)
            auditionVoice(anchor.pitch + pitchDelta, anchor.channel, anchor.velocity);
        repaint();
    }

    void mouseUp(const juce::MouseEvent &e) override
    {
        stopAudition();
        auto *c = clip();
        bool changed = false;
        if (c && emptyDown && !marquee && allowDraw && beatAt(e.x) < c->length &&
            grid().contains(e.getPosition()))
        {
            const double start = midi::snapStart(session, *c, beatAt(e.x), e.mods.isAltDown(),map);
            c->notes.push_back({scaleGuide.entryPitch(keyAt(e.y), e.mods.isAltDown()), start,
                                std::min(std::max(.5, timeline::step(session,c->beat+start,map)), c->length - start),
                                float(velocity.getValue() / 127.), editChannel});
            primary = int(c->notes.size()) - 1;
            selection = {primary};
            changed = true;
        }
        if (c && noteDrag && noteDrag->changed() && dragMatches(*c))
        {
            std::set<int> targets;
            for (const auto& entry : noteDrag->originals)
                targets.insert(entry.first);
            if (noteDrag->resizing)
            {
                const auto linked = midiEdit::pressureFor(*c, targets);
                for (const auto& entry : noteDrag->originals)
                    noteDrag->apply(c->notes[size_t(entry.first)]);
                midiEdit::followNotes(*c, linked);
                changed = true;
            }
            else changed = moveNotes(*c, targets, noteDrag->timeOffset, noteDrag->pitchOffset);
        }
        if (collapse && primary >= 0)
            selection = {primary};
        clearPointerEdit();
        refreshSelection();
        repaint();
        refreshLanes();
        if (changed && onChange)
            onChange();
    }

    void mouseWheelMove(const juce::MouseEvent &e, const juce::MouseWheelDetails &w) override
    {
        if (e.mods.isCommandDown() || e.mods.isCtrlDown())
        {
            zoomTime(beatWidth * std::pow(1.9, w.deltaY), e.x);
            return;
        }
        if (e.mods.isAltDown())
        {
            const int pitch = keyAt(e.y);
            keyHeight = juce::jlimit(3, 36, juce::roundToInt(keyHeight * std::pow(1.8, w.deltaY)));
            resized();
            vertical.setCurrentRangeStart((127 - pitch + .5) * keyHeight - e.y + top);
            repaint();
            return;
        }
        if (e.mods.isShiftDown() || std::abs(w.deltaX) > std::abs(w.deltaY))
            horizontal.setCurrentRangeStart(horizontal.getCurrentRangeStart() -
                                            185 * (w.deltaX != 0 ? w.deltaX : w.deltaY));
        else
            vertical.setCurrentRangeStart(vertical.getCurrentRangeStart() - 175 * w.deltaY);
    }

    bool keyPressed(const juce::KeyPress &k) override
    {
        stopAudition();
        const int code = k.getKeyCode();
        const auto lower = juce::CharacterFunctions::toLowerCase(code);
        if (k.getModifiers().isCommandDown() && (lower == 'c' || lower == 'x' || lower == 'v' || lower == 'd'))
        {
            auto *c = clip();
            if (!c)
                return false;
            if (lower == 'v')
                return paste(midiEdit::clipboard(),
                             midi::snapStart(session, *c, editCursor, k.getModifiers().isAltDown(),map));
            if (selection.empty())
                return false;
            auto copied = midiEdit::copyNotes(*c, selection);
            if (lower == 'd')
                return paste(copied, copied.first + copied.duration);
            midiEdit::clipboard() = std::move(copied);
            if (lower == 'x')
                erase();
            return true;
        }
        if (k.getModifiers().isCommandDown() && (code == 'A' || code == 'a'))
        {
            selection.clear();
            if (auto *c = clip())
                for (size_t i = 0; i < c->notes.size(); ++i)
                    if (visible(c->notes[i]))
                        selection.insert(int(i));
            refreshSelection();
            repaint();
            return true;
        }
        if (lower == 'b' && k.getModifiers().withoutMouseButtons().getRawFlags() == juce::ModifierKeys::commandModifier)
            return applyRepeats(2);
        if (k.getModifiers().isCommandDown() && (code == 'Z' || code == 'z') && onUndo)
        {
            onUndo(k.getModifiers().isShiftDown());
            return true;
        }
        if (k.getModifiers().isCommandDown() && (code == 'Y' || code == 'y') && onUndo)
        {
            onUndo(true);
            return true;
        }
        if (!selection.empty() && (code == juce::KeyPress::upKey || code == juce::KeyPress::downKey ||
                                   code == juce::KeyPress::leftKey || code == juce::KeyPress::rightKey))
        {
            if (auto *c = clip())
            {
                const int semitones = k.getModifiers().isShiftDown() ? 12 : 1;
                int dp = code == juce::KeyPress::upKey     ? semitones
                         : code == juce::KeyPress::downKey ? -semitones
                                                           : 0;
                double step = timeline::step(session,c->beat+c->notes[size_t(*selection.begin())].beat,map);
                if (k.getModifiers().isAltDown() || step <= 0)
                    step = 1. / 96.;
                double dt = code == juce::KeyPress::leftKey    ? -step
                            : code == juce::KeyPress::rightKey ? step
                                                               : 0.;
                for (int i : selection)
                {
                    const auto &n = c->notes[size_t(i)];
                    dp = juce::jlimit(-n.pitch, 127 - n.pitch, dp);
                    dt = juce::jlimit(-n.beat, juce::jmax(0., c->length - n.beat - n.length), dt);
                }
                if ((dp != 0 || dt != 0.) && moveNotes(*c, selection, dt, dp))
                {
                    refreshGrid();
                    if (onChange)
                        onChange();
                }
            }
            return true;
        }
        if ((code == 'Q' || code == 'q') && !k.getModifiers().isCommandDown())
        {
            applyQuantize();
            return true;
        }
        if (code == juce::KeyPress::escapeKey)
        {
            clearPointerEdit();
            selection.clear();
            refreshSelection();
            repaint();
            return true;
        }
        if (k.getKeyCode() == juce::KeyPress::spaceKey && onTransport)
        {
            onTransport();
            return true;
        }
        if (k.getKeyCode() == juce::KeyPress::deleteKey || k.getKeyCode() == juce::KeyPress::backspaceKey)
        {
            erase();
            return true;
        }
        return false;
    }

  private:
    static constexpr int keys = 64;
    int top = 101, timeline = 24;
    int keyHeight = 17, editChannel = 1, captionEnd = 300;
    static constexpr std::array<double, 8> gridValues{0., 4., 2., 1., .5, .25, .125, .0625};
    double beatWidth = 68.0;
    Session &session;
    ConductorMap map;
    juce::String trackID, clipID;
    int clipIndex, primary = -1;
    std::set<int> selection, baseSelection;
    struct NoteDrag
    {
        juce::File project;
        double clipBeat, clipLength;
        size_t noteCount;
        Note anchor;
        std::vector<std::pair<int, Note>> originals;
        bool resizing;
        double timeOffset = 0.;
        int pitchOffset = 0;

        bool changed() const { return std::abs(timeOffset) > 1.e-9 || pitchOffset != 0; }
        void apply(Note& note) const
        {
            if (resizing)
                note.length += timeOffset;
            else
            {
                note.beat += timeOffset;
                note.pitch += pitchOffset;
            }
        }
    };
    std::optional<NoteDrag> noteDrag;
    double editCursor = 0.;
    std::function<void()> onChange, onTransport;
    std::function<void(double)> onSeek;
    std::function<void(bool)> onUndo;
    std::function<void(std::vector<sendThrows::Window>)> writeSendThrow;
    double playhead = -1;
    juce::ComboBox gridSize, strength, scaleRoot, scaleMode;
    ui::Button triplets{"Triplet"}, quantizeButton{"Quantize clip"}, grooveButton{"Groove"}, lengthButton{"Length"};
    ui::Button audition{"Audition"};
    ui::Button sendThrow{juce::String::fromUTF8("FX throw…")};
    ui::Button referenceNotes{"Reference notes", ui::Icon::caret};
    midiReferenceNotes::Selection referenceContext;
    std::vector<midiReferenceNotes::Layer> referenceLayers;
    std::vector<midiReferenceNotes::ChordSpan> harmonySpans;
    juce::String harmonyName;
    juce::Colour harmonyColour;
    ui::Button scaleButton{"Scale"}, snapPitch{"Snap entry"};
    midiScale::Guide scaleGuide;
    bool showScale = false;
    enum class AuditionGesture
    {
        none,
        keyboard,
        note
    } auditionGesture = AuditionGesture::none;
    std::uint64_t auditionToken = 0;
    int auditionPitch = -1, auditionChannel = 0;
    std::bitset<128> liveMidiKeys;
    juce::Slider velocity;
    juce::ScrollBar horizontal{false}, vertical{true};
    juce::ComboBox channels;
    ui::Button allChannels{"Show all"}, zoomIn{"", ui::Icon::add}, zoomOut{"", ui::Icon::minus}, fit{"Fit"},
        play{"", ui::Icon::play};
    MidiPerformanceLane performance, secondary;
    juce::Point<float> click;
    juce::Rectangle<float> selectionBox;
    bool collapse = false;
    bool emptyDown = false, marquee = false, allowDraw = false;
    bool editingVelocity = false, velocityChanged = false;
    bool moveNotes(Clip& current, const std::set<int>& targets, double beats, int semitones)
    {
        if (const auto result = midi::moveNotes(current, targets, beats, semitones); result.failed())
        {
            juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::WarningIcon, "Move notes",
                                                   result.getErrorMessage(), "OK", this);
            return false;
        }
        return true;
    }
    bool dragMatches(const Clip& current) const
    {
        const auto* channel = track();
        return channel && !channel->freeze && session.folder == noteDrag->project &&
               current.beat == noteDrag->clipBeat && current.length == noteDrag->clipLength &&
               current.notes.size() == noteDrag->noteCount &&
               std::all_of(noteDrag->originals.begin(), noteDrag->originals.end(), [&](const auto& entry) {
                   const auto& old = entry.second;
                   const auto& note = current.notes[size_t(entry.first)];
                   return note.beat == old.beat && note.length == old.length &&
                          note.pitch == old.pitch && note.channel == old.channel;
               });
    }
    Note previewNote(int index, Note note) const
    {
        if (noteDrag && noteDrag->changed())
        {
            const auto& items = noteDrag->originals;
            const auto at = std::lower_bound(items.begin(), items.end(), index,
                                             [](const auto& entry, int i) { return entry.first < i; });
            if (at != items.end() && at->first == index)
                noteDrag->apply(note);
        }
        return note;
    }
    void clearPointerEdit()
    {
        noteDrag.reset();
        collapse = emptyDown = marquee = allowDraw = false;
        baseSelection.clear();
    }
    void cancelPointerEdit()
    {
        stopAudition();
        if (!noteDrag && !emptyDown)
            return;
        clearPointerEdit();
        repaint();
    }
    void readScaleGuide()
    {
        scaleGuide.root = juce::jlimit(0, int(midiScale::roots.size()) - 1, scaleRoot.getSelectedId() - 1);
        scaleGuide.mode = juce::jlimit(0, int(midiScale::modes.size()) - 1, scaleMode.getSelectedId() - 1);
        scaleGuide.snap = snapPitch.getToggleState();
        snapPitch.active = scaleGuide.snap;
        snapPitch.setEnabled(scaleGuide.enabled());
        scaleButton.active = showScale || scaleGuide.enabled();
        auto caption = juce::String("Scale guide settings apply to this piano-roll window.");
        if (scaleGuide.enabled())
            caption = juce::String(midiScale::roots[size_t(scaleGuide.root)]) + " " +
                      midiScale::modes[size_t(scaleGuide.mode)].name + ". " + caption;
        scaleButton.setTooltip(caption);
        repaint();
    }
    Track *track() const
    {
        for (auto &t : session.tracks)
            if (t.id == trackID)
                return &t;
        return nullptr;
    }
    Clip *clip() const
    {
        auto *t = track();
        if (!t || t->type != "midi")
            return nullptr;
        if (juce::isPositiveAndBelow(clipIndex, int(t->clips.size())) &&
            t->clips[size_t(clipIndex)].id == clipID)
            return &t->clips[size_t(clipIndex)];
        for (auto &c : t->clips)
            if (c.id == clipID)
                return &c;
        return nullptr;
    }
    Note *active()
    {
        auto *c = clip();
        return c && juce::isPositiveAndBelow(primary, int(c->notes.size())) ? &c->notes[size_t(primary)]
                                                                            : nullptr;
    }
    juce::Rectangle<int> keyboard() const
    {
        auto r = grid();
        return {0, r.getY(), keys, r.getHeight()};
    }
    void releaseVoice()
    {
        const auto previous = auditionToken;
        auditionToken = 0;
        auditionPitch = -1;
        auditionChannel = 0;
        if (previous != 0)
        {
            if (onReleaseAudition)
                onReleaseAudition(previous);
            repaint(keyboard());
        }
    }
    void auditionVoice(int pitch, int channel, float intensity)
    {
        if (!audition.getToggleState() || !onAuditionNote || !onReleaseAudition || (isPlaying && isPlaying()))
        {
            stopAudition();
            return;
        }
        if (pitch == auditionPitch && channel == auditionChannel)
            return;
        releaseVoice();
        auditionPitch = pitch;
        auditionChannel = channel;
        auditionToken = onAuditionNote(trackID, pitch, channel, intensity);
        if (auditionToken != 0)
            repaint(keyboard());
    }
    bool visible(const Note &n) const
    {
        return allChannels.getToggleState() || n.channel == editChannel;
    }
    struct PitchRow
    {
        int pitch = -1;
        std::set<int> channels;
        bool operator==(const PitchRow& other) const { return pitch == other.pitch && channels == other.channels; }
    };
    bool visibleRowNote(const Clip& c, const Note& note) const
    {
        return visible(note) && note.beat >= 0. && note.beat < c.length;
    }
    void selectPitchRow(int pitch)
    {
        const auto* c = clip();
        if (!c) return;
        selection.clear();
        for (size_t i = 0; i < c->notes.size(); ++i)
            if (c->notes[i].pitch == pitch && visibleRowNote(*c, c->notes[i]))
                selection.insert(int(i));
        primary = -1;
        performance.followPitch(pitch);
        secondary.followPitch(pitch);
        refreshSelection();
        refreshLanes();
        repaint();
    }
    std::optional<PitchRow> selectedPitchRow() const
    {
        const auto* c = clip();
        if (!c || track()->freeze) return {};
        PitchRow row;
        for (const auto i : selection)
        {
            if (!juce::isPositiveAndBelow(i, int(c->notes.size()))) continue;
            const auto& note = c->notes[size_t(i)];
            if (!visibleRowNote(*c, note)) continue;
            if (row.pitch >= 0 && row.pitch != note.pitch) return {};
            row.pitch = note.pitch;
            row.channels.insert(note.channel);
        }
        return row.channels.empty() ? std::nullopt : std::optional<PitchRow>{std::move(row)};
    }
    void swapSelectedPitchRow(int destination)
    {
        const auto source = selectedPitchRow();
        auto* c = clip();
        if (!source || !c || source->pitch == destination) return;
        stopAudition();
        if (auto result = midiEdit::swapPitchRows(*c, source->pitch, destination, source->channels); result.failed())
        {
            juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::WarningIcon, "Swap note rows",
                                                   result.getErrorMessage(), "OK", this);
            return;
        }
        performance.followPitch(destination);
        secondary.followPitch(destination);
        refreshGrid();
        if (onChange) onChange();
    }
    void showPitchRowMenu(int destination)
    {
        const auto* c = clip();
        if (!c) return;
        const auto source = selectedPitchRow();
        const auto name = [](int pitch) { return juce::MidiMessage::getMidiNoteName(pitch, true, true, 4); };
        const auto destinationName = name(destination);
        juce::PopupMenu menu;
        const bool hasVisible = std::any_of(c->notes.begin(), c->notes.end(), [&](const auto& note) {
            return note.pitch == destination && visibleRowNote(*c, note);
        });
        menu.addItem(1, "Select " + destinationName + " notes", hasVisible);
        if (source && source->pitch != destination)
        {
            const bool populated = std::any_of(c->notes.begin(), c->notes.end(), [&](const auto& note) {
                return note.pitch == destination && source->channels.count(note.channel) != 0;
            });
            menu.addItem(2, populated ? "Swap " + name(source->pitch) + " and " + destinationName + " note rows"
                                      : "Move " + name(source->pitch) + " notes to " + destinationName);
        }
        menu.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(this).withMousePosition(),
            [safe = SafePointer<MidiEditor>(this), project = sessionFile(session), source, destination](int choice) {
                if (!safe || sessionFile(safe->session) != project || !safe->clip()) return;
                if (choice == 1) safe->selectPitchRow(destination);
                if (choice == 2 && source == safe->selectedPitchRow()) safe->swapSelectedPitchRow(destination);
            });
    }
    void refreshReferences()
    {
        juce::StringArray available;
        for (const auto& candidate : session.tracks)
            if (midiReferenceNotes::canReference(candidate, trackID)) available.add(candidate.id);
        auto& tracks = referenceContext.tracks;
        for (int i = tracks.size(); --i >= 0;)
            if (!available.contains(tracks[i])) tracks.remove(i);
        if (!available.contains(referenceContext.harmonyTrack)) referenceContext.harmonyTrack.clear();
        referenceNotes.setVisible(!available.isEmpty());
        referenceNotes.active = !tracks.isEmpty() || referenceContext.harmonyTrack.isNotEmpty();
        referenceNotes.setButtonText(tracks.isEmpty() ? "Reference notes" :
            "References (" + juce::String(tracks.size()) + ")");
        referenceNotes.repaint();
        referenceLayers.clear();
        harmonySpans.clear();
        if (const auto* active = clip())
        {
            referenceLayers = midiReferenceNotes::project(session, trackID, *active, tracks);
            if (referenceContext.harmonyTrack.isNotEmpty())
            {
                const auto backing = std::find_if(session.tracks.begin(), session.tracks.end(), [&](const auto& t) {
                    return t.id == referenceContext.harmonyTrack;
                });
                harmonyName = backing->name;
                harmonyColour = backing->colour;
                const auto layer = midiReferenceNotes::project(session, trackID, *active, {backing->id});
                if (!layer.empty()) harmonySpans = midiReferenceNotes::chords(layer.front());
            }
        }
    }
    void showReferenceMenu()
    {
        juce::PopupMenu menu;
        menu.addItem(1, "Clear references", referenceNotes.active);
        menu.addSeparator();
        juce::StringArray ids;
        for (const auto& track : session.tracks)
            if (midiReferenceNotes::canReference(track, trackID))
            {
                ids.add(track.id);
                menu.addItem(ids.size() + 1, track.name, true, referenceContext.tracks.contains(track.id));
            }
        juce::PopupMenu harmony;
        const auto harmonyOff = ids.size() + 2;
        harmony.addItem(harmonyOff, "Off", true, referenceContext.harmonyTrack.isEmpty());
        for (int i = 0; i < ids.size(); ++i)
        {
            const auto backing = std::find_if(session.tracks.begin(), session.tracks.end(), [&](const auto& t) { return t.id == ids[i]; });
            harmony.addItem(harmonyOff + i + 1, backing->name, true, referenceContext.harmonyTrack == ids[i]);
        }
        menu.addSeparator();
        menu.addSubMenu("Chord guide from track", harmony);
        menu.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(&referenceNotes),
            [safe = SafePointer<MidiEditor>(this), ids, harmonyOff](int choice) {
                if (!safe || !safe->valid() || choice <= 0) return;
                auto selected = safe->referenceContext;
                if (choice == 1) selected = {};
                else if (juce::isPositiveAndBelow(choice - 2, ids.size()))
                {
                    const auto& toggle = ids[choice - 2];
                    if (selected.tracks.contains(toggle)) selected.tracks.removeString(toggle);
                    else selected.tracks.add(toggle);
                }
                else if (choice == harmonyOff) selected.harmonyTrack.clear();
                else if (juce::isPositiveAndBelow(choice - harmonyOff - 1, ids.size()))
                    selected.harmonyTrack = ids[choice - harmonyOff - 1];
                else return;
                safe->setReferenceContext(std::move(selected));
                if (safe->onReferenceContextChanged) safe->onReferenceContextChanged(safe->referenceContext);
            });
    }
    void refreshLanes()
    {
        performance.refresh(editChannel, allChannels.getToggleState());
        if (secondary.isVisible())
            secondary.refresh(editChannel, allChannels.getToggleState());
    }
    void alignLanes()
    {
        performance.timeline(beatWidth, horizontal.getCurrentRangeStart(), playhead);
        if (secondary.isVisible())
            secondary.timeline(beatWidth, horizontal.getCurrentRangeStart(), playhead);
    }
    int footerHeight() const
    {
        return getHeight() >= 365 || sendThrow.isVisible() || referenceNotes.isVisible() ? 27 : 0;
    }
    int harmonyHeight() const
    {
        return referenceContext.harmonyTrack.isEmpty() ? 0 : getHeight() < 365 ? 18 : 23;
    }
    int rulerTop() const { return top - timeline - harmonyHeight(); }
    int laneHeight() const
    {
        const int usable = getHeight() - top;
        const int preferred = secondary.isVisible() ? juce::jlimit(142, 335, juce::roundToInt(usable * .51))
                                                    : juce::jlimit(78, 220, juce::roundToInt(usable * .32));
        return juce::jmin(preferred, juce::jmax(0, usable - footerHeight() - 50));
    }
    juce::Rectangle<int> grid() const
    {
        return {keys, top, juce::jmax(0, getWidth() - keys - 10),
                juce::jmax(0, getHeight() - top - 10 - footerHeight() - laneHeight())};
    }
    void zoomTime(double value, int anchorX)
    {
        const auto *c = clip();
        if (!c || c->length <= 0)
            return;
        const double anchorBeat = beatAt(anchorX);
        const auto lower = juce::jmin(4., juce::jmax(.00001, grid().getWidth() / c->length));
        beatWidth = juce::jlimit(lower, 4096., value);
        resized();
        horizontal.setCurrentRangeStart(anchorBeat * beatWidth - anchorX + keys);
        alignLanes();
        repaint();
    }
    void fitView()
    {
        const auto *c = clip();
        if (!c || c->length <= 0)
            return;
        zoomTime(grid().getWidth() / c->length, keys);
        horizontal.setCurrentRangeStart(0.);
        int lo = 127, hi = 0;
        for (const auto &n : c->notes)
            if (visible(n))
            {
                lo = juce::jmin(lo, n.pitch);
                hi = juce::jmax(hi, n.pitch);
            }
        for (const auto& layer : referenceLayers)
            for (const auto& region : layer.notes)
            {
                lo = std::min(lo, region.pitch);
                hi = std::max(hi, region.pitch);
            }
        if (lo <= hi)
        {
            keyHeight = juce::jlimit(2, 23, grid().getHeight() / juce::jmax(1, hi - lo + 5));
            resized();
            vertical.setCurrentRangeStart((127 - (hi + lo) * .5 + .5) * keyHeight - grid().getHeight() * .5);
        }
        repaint();
    }
    float xFor(double beat) const
    {
        return float(keys + beat * beatWidth - horizontal.getCurrentRangeStart());
    }
    double beatAt(int x) const
    {
        return (x - keys + horizontal.getCurrentRangeStart()) / beatWidth;
    }
    int keyAt(int y) const
    {
        return juce::jlimit(0, 127,
                            127 - int(std::floor((y - top + vertical.getCurrentRangeStart()) / keyHeight)));
    }
    float yFor(int pitch) const
    {
        return float(top + (127 - pitch) * keyHeight - vertical.getCurrentRangeStart());
    }
    juce::Rectangle<float> noteBounds(const Note &n) const
    {
        return noteBounds(n.pitch, n.beat, n.length);
    }
    juce::Rectangle<float> referenceBounds(const midiReferenceNotes::Region &note) const
    {
        return noteBounds(note.pitch, note.beats.getStart(), note.beats.getLength());
    }
    juce::Rectangle<float> noteBounds(int pitch, double start, double length) const
    {
        return {xFor(start), yFor(pitch) + 1.f, juce::jmax(2.f, float(length * beatWidth) - 1.f),
                juce::jmax(1.f, keyHeight - (keyHeight < 8 ? .6f : 2.f))};
    }
    void scrollBarMoved(juce::ScrollBar *, double) override
    {
        alignLanes();
        repaint();
    }
    void refreshSelection()
    {
        if (auto *c = clip())
        {
            for (auto i = selection.begin(); i != selection.end();)
            {
                if (!juce::isPositiveAndBelow(*i, int(c->notes.size())))
                    i = selection.erase(i);
                else
                    ++i;
            }
        }
        else
            selection.clear();
        if (selection.empty())
            primary = -1;
        else if (!selection.count(primary))
            primary = *selection.rbegin();
        if (auto *n = active())
            velocity.setValue(juce::jlimit(1, 127, juce::roundToInt(n->velocity * 127)),
                              juce::dontSendNotification);
        const auto *c = clip();
        quantizeButton.primary =
            c && std::any_of(c->notes.begin(), c->notes.end(), [this](const auto &n) { return visible(n); }) &&
            timeline::step(session) > 0.;
        quantizeButton.setEnabled(quantizeButton.primary);
        grooveButton.setEnabled(
            c && std::any_of(c->notes.begin(), c->notes.end(), [this](const auto &n) { return visible(n); }));
        lengthButton.setEnabled(grooveButton.isEnabled());
        sendThrow.setEnabled(c && std::any_of(selection.begin(), selection.end(), [&](int i) {
            return visible(c->notes[size_t(i)]);
        }));
        quantizeButton.setButtonText(selection.empty()
                                         ? (allChannels.getToggleState() ? "Quantize clip" : "Quantize channel")
                                         : "Quantize selection");
        quantizeButton.setTooltip(selection.empty() ? "Quantize all note starts in this clip (Q)"
                                                    : "Quantize only selected note starts (Q)");
    }
    void gridChanged()
    {
        refreshGrid();
        if (onGridChange)
            onGridChange();
        else if (onChange)
            onChange();
    }
    std::set<int> targetNotes() const
    {
        if (!selection.empty())
            return selection;
        std::set<int> targets;
        if (auto *c = clip())
            for (size_t i = 0; i < c->notes.size(); ++i)
                if (visible(c->notes[i]))
                    targets.insert(int(i));
        return targets;
    }
    void applyQuantize()
    {
        auto *c = clip();
        const auto targets = targetNotes();
        if (!c || targets.empty())
            return;
        const auto linked = midiEdit::pressureFor(*c, targets);
        if (midi::quantize(session, *c, targets, strength.getSelectedId() / 100.))
        {
            midiEdit::followNotes(*c, linked);
            refreshLanes();
            repaint();
            if (onChange)
                onChange();
        }
    }
    void applyLength(midi::LengthEdit edit, double percent = 100.)
    {
        auto *c = clip();
        if (!c || !midi::articulate(*c, targetNotes(), edit, percent)) return;
        stopAudition();
        refreshLanes();
        repaint();
        if (onChange) onChange();
    }
    bool applyRepeats(int count)
    {
        auto* c = clip();
        if (!c || track()->freeze || selection.empty()) return false;
        stopAudition();
        if (auto result = midi::repeatWithinNotes(*c, selection, count); result.failed())
        {
            juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::WarningIcon, "Repeat within notes",
                                                   result.getErrorMessage(), "OK", this);
            return true;
        }
        primary = -1;
        refreshGrid();
        if (onChange) onChange();
        return true;
    }
    void showLengthMenu()
    {
        using namespace juce;
        if (!clip() || targetNotes().empty()) return;
        PopupMenu menu;
        menu.addSectionHeader(selection.empty() ? "Length of visible notes" : "Length of selected notes");
        menu.addItem(50, "Gate 50%");
        menu.addItem(70, "Gate 70%");
        menu.addItem(85, "Gate 85%");
        menu.addItem(125, "Gate 125%");
        menu.addItem(1, "Set gate percentage...");
        menu.addSeparator();
        menu.addItem(2, "Legato to next attack");
        PopupMenu repeats;
        repeats.addItem(102, "Two hits (Cmd/Ctrl+B)");
        repeats.addItem(103, "Three hits");
        repeats.addItem(104, "Four hits");
        menu.addSubMenu("Repeat within selected notes", repeats, !selection.empty() && !track()->freeze);
        menu.addItem(3, String::fromUTF8(u8"Stretch note timing…"), !track()->freeze);
        menu.showMenuAsync(PopupMenu::Options().withTargetComponent(&lengthButton),
            [safe = SafePointer<MidiEditor>(this)](int choice) {
                if (!safe || choice == 0) return;
                if (choice == 1) safe->setCustomGate();
                else if (choice == 2) safe->applyLength(midi::LengthEdit::legato);
                else if (choice == 3) safe->requestTimingStretch();
                else if (choice >= 102 && choice <= 104) safe->applyRepeats(choice - 100);
                else safe->applyLength(midi::LengthEdit::gate, choice);
            });
    }
    void setCustomGate()
    {
        using namespace juce;
        auto *form = new AlertWindow("Scale note gates", juce::String::fromUTF8(u8"Enter a percentage of each note’s current length from 1 to 400."),
                                     MessageBoxIconType::NoIcon, this);
        form->addTextEditor("percent", "70%", "Gate");
        form->addButton("Apply", 1, KeyPress(KeyPress::returnKey));
        form->addButton("Cancel", 0, KeyPress(KeyPress::escapeKey));
        form->enterModalState(true, ModalCallbackFunction::create(
            [safe = SafePointer<MidiEditor>(this), dialog = SafePointer<AlertWindow>(form)](int accepted) {
                if (!accepted || !safe || !dialog) return;
                const auto amount = automation::quantity(dialog->getTextEditorContents("percent"));
                if (!amount || (amount->unit.isNotEmpty() && amount->unit != "%") || amount->value < 1. || amount->value > 400.)
                {
                    AlertWindow::showMessageBoxAsync(MessageBoxIconType::WarningIcon, "Invalid gate", "Enter 1% to 400%.", "OK", safe.getComponent());
                    return;
                }
                safe->applyLength(midi::LengthEdit::gate, amount->value);
            }), true);
    }
    void requestTimingStretch()
    {
        using namespace juce;
        const auto* c = clip();
        const auto targets = targetNotes();
        if (!c || track()->freeze || targets.empty()) return;
        auto* form = new AlertWindow("Stretch note timing", "Scale starts and lengths from the first selected attack.",
                                     MessageBoxIconType::NoIcon, this);
        form->addTextEditor("percent", "150%", "Timing scale");
        form->addButton("Apply", 1, KeyPress(KeyPress::returnKey));
        form->addButton("Double time", 2);
        form->addButton("Half time", 3);
        form->addButton("Cancel", 0, KeyPress(KeyPress::escapeKey));
        auto* field = form->getTextEditor("percent");
        field->setSelectAllWhenFocused(true);
        form->enterModalState(true, ModalCallbackFunction::create(
            [safe = SafePointer<MidiEditor>(this), dialog = SafePointer<AlertWindow>(form),
             targets, before = *c, project = sessionFile(session)](int accepted) {
                if (accepted == 0 || !safe || !dialog || sessionFile(safe->session) != project) return;
                auto* next = safe->clip();
                auto error = [&](const String& message) {
                    AlertWindow::showMessageBoxAsync(MessageBoxIconType::WarningIcon, "Stretch note timing", message, "OK", safe.getComponent());
                };
                if (!next || safe->track()->freeze || next->id != before.id || next->length != before.length ||
                    next->beat != before.beat || safe->targetNotes() != targets || !midiComp::sameVisiblePerformance(*next, before))
                {
                    error("The MIDI phrase changed. Open Stretch note timing again.");
                    return;
                }
                const auto amount = automation::quantity(dialog->getTextEditorContents("percent"));
                if (accepted == 1 && (!amount || (amount->unit.isNotEmpty() && amount->unit != "%")))
                {
                    error("Enter a stretch from 25% to 400%.");
                    return;
                }
                const auto percent = accepted == 2 ? 50. : accepted == 3 ? 200. : amount->value;
                bool changed = false;
                if (auto result = midi::stretchTiming(*next, targets, percent, changed); result.failed())
                {
                    error(result.getErrorMessage());
                    return;
                }
                if (!changed) return;
                safe->stopAudition();
                safe->refreshGrid();
                if (safe->onChange) safe->onChange();
            }), true);
        field->grabKeyboardFocus();
    }
    bool paste(const midiEdit::NoteCopy &material, double at)
    {
        auto *c = clip();
        if (!c || material.notes.empty())
            return false;
        at = juce::jmax(0., at);
        if (at + material.duration > map.barStart(maxProjectBars) - c->beat)
            return false;
        selection.clear();
        for (auto n : material.notes)
        {
            n.beat += at;
            selection.insert(int(c->notes.size()));
            c->notes.push_back(n);
        }
        for (auto e : material.pressure)
        {
            e.beat += at;
            c->controls.push_back(e);
        }
        std::stable_sort(c->controls.begin(), c->controls.end(),
                         [](const auto &a, const auto &b) { return a.beat < b.beat; });
        c->length = juce::jmax(c->length, at + material.duration);
        session.bars = juce::jmax(session.bars, map.barsForEnd(c->beat+c->length));
        if (!allChannels.getToggleState())
        {
            editChannel = material.notes.front().channel;
            channels.setSelectedId(editChannel, juce::dontSendNotification);
        }
        primary = int(c->notes.size() - 1);
        editCursor = at + material.duration;
        refreshGrid();
        if (onChange)
            onChange();
        return true;
    }
    void erase()
    {
        auto *c = clip();
        if (!c || selection.empty())
            return;
        const auto linked = midiEdit::pressureFor(*c, selection);
        for (auto i = linked.rbegin(); i != linked.rend(); ++i)
            c->controls.erase(c->controls.begin() + std::ptrdiff_t(i->event));
        for (auto i = selection.rbegin(); i != selection.rend(); ++i)
            if (juce::isPositiveAndBelow(*i, int(c->notes.size())))
                c->notes.erase(c->notes.begin() + *i);
        selection.clear();
        refreshSelection();
        repaint();
        if (onChange)
            onChange();
    }
};
} // namespace studio
