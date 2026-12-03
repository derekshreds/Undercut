#pragma once

#include "../AI/Lyria.h"
#include "../Model/Elastic.h"
#include "../Model/Groove.h"
#include "../Model/MidiNoteName.h"
#include "../Model/Timeline.h"
#include "ReportPlayback.h"
#include "Theme.h"
#include <algorithm>
#include <atomic>
#include <cmath>
#include <memory>
#include <juce_audio_utils/juce_audio_utils.h>

namespace studio
{
class TakeExcerptEditor final : public juce::Component, private juce::Timer
{
    using Frame = juce::int64;
    using Frames = juce::Range<Frame>;
    using Placement = std::function<juce::Result(const lyria::TakeExcerpt&, const juce::String&)>;
    using PartComparison = std::function<juce::Result(const lyria::TakeExcerpt&, std::function<bool()>,
                                                      std::function<void(juce::String)>, bool surroundingBars)>;

    class Waveform final : public juce::Component, public juce::SettableTooltipClient, private juce::ChangeListener
    {
      public:
        struct FitMark { Frame frame; juce::String position; };
        Waveform(juce::AudioThumbnail& thumb, const lyria::ExcerptSource& source)
            : audio(thumb), rate(source.sampleRate), frames(source.frames), visible(0, frames), selected(visible)
        {
            audio.addChangeListener(this);
            setTitle("Take waveform and selected excerpt");
            setTooltip("Drag a boundary or select a new range. Scroll to zoom, Shift-scroll to pan.");
        }
        ~Waveform() override { audio.removeChangeListener(this); }
        std::function<void(Frames)> onSelect;
        std::function<void(Frame, int)> onFitMark;
        std::function<void()> onExitFitMarks;
        void setSelection(Frames selection) { selected = selection; repaint(); }
        void setCueBoundaries(const std::vector<Frame>& next) { cueBoundaries = next; repaint(); }
        void setAttackMarkers(std::vector<Frame> markers) { cueAttacks = std::move(markers); repaint(); }
        void setFitMarks(std::vector<FitMark> next) { fitMarks = std::move(next); repaint(); }
        void pickFitMark(bool active)
        {
            picking = active;
            setWantsKeyboardFocus(active);
            setMouseCursor(active ? juce::MouseCursor::CrosshairCursor : juce::MouseCursor::NormalCursor);
            setTooltip(active ? "Click a source hit to set its project beat. Click a marker to edit or remove it."
                              : "Drag a boundary or select a new range. Scroll to zoom, Shift-scroll to pan.");
        }
        void showAll() { visible = {0, frames}; repaint(); }
        void setCursor(double seconds) { cursor = seconds; repaint(); }

        void paint(juce::Graphics& g) override
        {
            const auto bounds = getLocalBounds();
            const auto area = bounds.reduced(8, 5).withTrimmedBottom(20);
            g.setColour(juce::Colour(0xff10171e));
            g.fillRoundedRectangle(bounds.toFloat(), 7.f);
            const int left = frameX(selected.getStart()), right = frameX(selected.getEnd());
            g.setColour(juce::Colour(0xff264249));
            g.fillRect(area.getIntersection({left, area.getY(), right - left, area.getHeight()}));
            g.setColour(juce::Colour(0xff8fc9c5));
            if (audio.getNumChannels() > 0)
                audio.drawChannels(g, area.reduced(0, 5), visible.getStart() / rate, visible.getEnd() / rate, .91f);
            g.setColour(ui::dim.withAlpha(.6f));
            for (const auto frame : cueBoundaries)
                if (frame >= visible.getStart() && frame <= visible.getEnd() &&
                    frame != selected.getStart() && frame != selected.getEnd())
                    g.drawVerticalLine(frameX(frame), float(area.getY()), float(area.getBottom()));
            g.setColour(ui::pink.withAlpha(.85f));
            constexpr float dash[] = {4.f, 3.f};
            for (auto frame : cueAttacks)
                if (visible.contains(frame))
                {
                    const float x = float(frameX(frame));
                    g.drawDashedLine({x, float(area.getY()), x, float(area.getBottom())}, dash, 2, 1.f);
                }
            g.setColour(ui::accent);
            for (const auto& mark : fitMarks)
                if (visible.contains(mark.frame))
                    g.drawVerticalLine(frameX(mark.frame), float(area.getY()), float(area.getBottom()));
            int labelEnd = area.getX() - 4;
            for (const auto& mark : fitMarks)
                if (visible.contains(mark.frame))
                {
                    const auto name = juce::Rectangle<int>(frameX(mark.frame) + 3, area.getY() + 2, 73, 16).constrainedWithin(area);
                    if (name.getX() < labelEnd + 4) continue;
                    g.setColour(ui::bg.withAlpha(.9f));
                    g.fillRoundedRectangle(name.toFloat(), 2.f);
                    ui::label(g, mark.position, name.reduced(3, 0), 11.f, ui::accent, true);
                    labelEnd = name.getRight();
                }
            for (const auto frame : {selected.getStart(), selected.getEnd()})
                if (frame >= visible.getStart() && frame <= visible.getEnd())
                {
                    const auto x = frameX(frame);
                    g.setColour(ui::mint);
                    g.drawVerticalLine(x, float(area.getY()), float(area.getBottom()));
                    g.fillRect(x - 2, area.getY(), 5, 7);
                }
            if (cursor >= visible.getStart() / rate && cursor <= visible.getEnd() / rate)
            {
                g.setColour(ui::pink);
                g.drawVerticalLine(frameX(Frame(std::llround(cursor * rate))), float(area.getY()), float(area.getBottom()));
            }
            const auto labels = bounds.withTrimmedTop(area.getBottom()).reduced(8, 0);
            ui::label(g, reference::timeText(visible.getStart() / rate), labels, 12.f, ui::dim);
            ui::label(g, reference::timeText(visible.getEnd() / rate), labels, 12.f, ui::dim, false,
                      juce::Justification::centredRight);
        }
        void mouseDown(const juce::MouseEvent& e) override
        {
            if (picking && onFitMark)
            {
                auto frame = at(e.x);
                for (size_t i = 0; i < fitMarks.size(); ++i)
                    if (visible.contains(fitMarks[i].frame) && std::abs(frameX(fitMarks[i].frame) - e.x) <= 7)
                    {
                        onFitMark(fitMarks[i].frame, int(i));
                        return;
                    }
                if (!e.mods.isShiftDown())
                {
                    int distance = 8;
                    for (const auto hit : cueAttacks)
                        if (selected.contains(hit) && visible.contains(hit))
                        {
                            const int current = std::abs(frameX(hit) - e.x);
                            if (current < distance) { frame = hit; distance = current; }
                        }
                }
                onFitMark(frame, -1);
                return;
            }
            anchor = at(e.x);
            const auto left = std::abs(frameX(selected.getStart()) - e.x);
            const auto right = std::abs(frameX(selected.getEnd()) - e.x);
            edge = left <= right && left <= 7 ? -1 : right <= 7 ? 1 : 0;
        }
        void mouseDrag(const juce::MouseEvent& e) override
        {
            if (picking) return;
            const auto frame = at(e.x);
            auto edit = selected;
            if (edge == -1) edit.setStart(std::min(frame, selected.getEnd() - 1));
            else if (edge == 1) edit.setEnd(std::max(frame, selected.getStart() + 1));
            else if (frame != anchor) edit = {std::min(anchor, frame), std::max(anchor, frame)};
            if (edit != selected && onSelect) onSelect(edit);
        }
        void mouseWheelMove(const juce::MouseEvent& e, const juce::MouseWheelDetails& wheel) override
        {
            const auto old = visible.getLength();
            auto span = old;
            Frame left;
            if (e.mods.isShiftDown() || std::abs(wheel.deltaX) > std::abs(wheel.deltaY))
                left = visible.getStart() - Frame(std::llround(old * (wheel.deltaX != 0.f ? wheel.deltaX : wheel.deltaY) * .8));
            else
            {
                const double zoom = std::clamp(double(wheel.deltaY), -2., 2.);
                span = std::clamp<Frame>(Frame(std::llround(old * std::exp(-2.5 * zoom))), std::min<Frame>(frames, 64), frames);
                const auto focus = at(e.x);
                left = focus - Frame(std::llround(double(focus - visible.getStart()) * span / old));
            }
            left = std::clamp<Frame>(left, 0, frames - span);
            visible = {left, left + span};
            repaint();
        }
        bool keyPressed(const juce::KeyPress& key) override
        {
            if (!picking) return false;
            if (key.getKeyCode() == juce::KeyPress::returnKey && onFitMark)
            {
                const auto inside = visible.getIntersectionWith(selected);
                if (!inside.isEmpty()) onFitMark(inside.getStart() + inside.getLength() / 2, -1);
                return true;
            }
            if (key.getKeyCode() == juce::KeyPress::escapeKey && onExitFitMarks)
            {
                onExitFitMarks();
                return true;
            }
            return false;
        }

      private:
        void changeListenerCallback(juce::ChangeBroadcaster*) override { repaint(); }
        int frameX(Frame frame) const
        {
            const auto f = std::clamp(double(frame - visible.getStart()) / visible.getLength(), -1., 2.);
            return 8 + juce::roundToInt(f * std::max(1, getWidth() - 16));
        }
        Frame at(int x) const
        {
            const auto f = std::clamp(double(x - 8) / std::max(1, getWidth() - 16), 0., 1.);
            return visible.getStart() + Frame(std::llround(f * visible.getLength()));
        }
        juce::AudioThumbnail& audio;
        double rate, cursor = -1.;
        Frame frames, anchor = 0;
        Frames visible, selected;
        std::vector<Frame> cueBoundaries, cueAttacks;
        std::vector<FitMark> fitMarks;
        bool picking = false;
        int edge = 0;
    };

  public:
    struct ClipTarget
    {
        juce::String name;
        double startBeat = 0.;
        std::function<juce::Result(const lyria::TakeExcerpt&, double localBeat)> add;
        double endBeat = 0.;
        std::function<juce::Result(const lyria::TakeExcerpt&, juce::Range<double>)> fit;
        std::function<juce::Result(const lyria::TakeExcerpt&, juce::Range<double>,
                                   std::function<bool()>, std::function<void(juce::String)>)> compare;
    };
    struct CueTarget
    {
        lyria::CueWarpReview review;
        std::function<juce::Result(const lyria::CueWarpReview&, const std::vector<Frame>&)> place;
        std::function<juce::Result(const lyria::CueWarpReview&, const std::vector<Frame>&, int, bool)> compare;
        std::function<void(juce::Component&, const lyria::CueWarpReview&)> chooseTake;
        std::function<void(juce::Component&)> savedComparisons;
        std::function<juce::Result(const lyria::CueWarpReview&, const std::vector<Frame>&, int)> auditionMix;
        std::function<void(const lyria::CueWarpReview&, juce::Component&)> saveDraft;
        std::function<juce::Result(const lyria::CueWarpReview&, const std::vector<Frame>&, int)> placeCue;
        juce::String initialSectionId;
    };
    struct GrooveTarget
    {
        lyria::TakeGrooveGrid grid;
        std::function<juce::Result(const lyria::TakeExcerpt&, const lyria::TakeGrooveGrid&)> review;
    };
    struct TriggerTarget
    {
        double startBeat = 0.;
        std::function<juce::Result(const lyria::TakeExcerpt&, double startBeat)> review;
        bool pitched = false;
    };
    struct TimelineTarget
    {
        double startBeat = 0.;
        juce::String trackId;
        std::function<juce::Result(const lyria::TakeExcerpt&, double, const juce::String&)> place;
        std::function<juce::Result(const lyria::TakeExcerpt&, double, const juce::String&,
                                   std::function<bool()>, std::function<void(juce::String)>)> compare;
    };
    struct VariationTarget
    {
        juce::String label;
        juce::Range<double> originalBeats;
        bool asLane = false;
        std::function<juce::Result(const lyria::TakeExcerpt&, juce::Range<double>)> place;
        std::function<juce::Result(const lyria::TakeExcerpt&, juce::Range<double>,
                                   std::function<bool()>, std::function<void(juce::String)>)> compare;
    };
    struct PartAlternates
    {
        std::function<juce::String()> heldLabel;
        std::function<void(const lyria::TakeExcerpt&)> hold;
        PartComparison compare;
        std::function<void()> clear;
        std::function<void(const lyria::TakeExcerpt&, const juce::String& destination)> saveDraft;
    };
    struct PlacedPartView
    {
        std::optional<lyria::TakeExcerpt> openingFit;
        juce::String trackName;
        std::function<void(juce::Component&)> chooseTake;
        float clipLevelDb = 0.f;
        bool levelBypassed = false;
        std::optional<lyria::CueEdgeFades> edgeFades;
    };

    TakeExcerptEditor(const Session& session, const lyria::Take& take, lyria::ExcerptSource source,
                      juce::AudioDeviceManager& devices, std::function<bool()> begin, Placement place,
                      std::optional<ClipTarget> clip = {}, std::optional<CueTarget> sectionFit = {},
                      std::optional<GrooveTarget> groove = {}, std::optional<Frames> comparedRange = {},
                      std::function<void(Frames)> draftComparedAlternate = {},
                      std::optional<lyria::InstrumentPartTarget> part = {}, PartComparison auditionPart = {},
                      std::optional<PartAlternates> alternateParts = {}, std::optional<PlacedPartView> placed = {},
                      std::optional<TriggerTarget> triggers = {}, std::optional<VariationTarget> variation = {},
                      std::optional<TimelineTarget> timelinePlacement = {})
        : song(session), title(take.brief.title), cues(take.brief.arrangement), snapshot(source),
          selected(0, source.frames), beginAudition(std::move(begin)), commit(std::move(place)),
          clipTarget(std::move(clip)), cueTarget(std::move(sectionFit)), grooveTarget(std::move(groove)),
          triggerTarget(std::move(triggers)), variationTarget(std::move(variation)), timelineTarget(std::move(timelinePlacement)),
          partTarget(std::move(part)), comparePart(std::move(auditionPart)), partAlternates(std::move(alternateParts)),
          revisingPart(placed.has_value()),
          player(devices), thumbnail(128, formats, cache),
          waveform(thumbnail, snapshot)
    {
        using namespace juce;
        for (Component* c : std::initializer_list<Component*>{&waveform, &cue, &target, &in, &out, &preview,
                                                              &overview, &fit, &status})
            addAndMakeVisible(c);
        if (comparedRange && draftComparedAlternate)
        {
            addAndMakeVisible(excerptAlternate);
            excerptAlternate.setTitle("Draft alternate from the selected source range");
            excerptAlternate.setTooltip("Draft a fresh brief from the current In/Out range.");
            excerptAlternate.onClick = [this, draft = std::move(draftComparedAlternate)] {
                if (applyFields()) draft(selected);
            };
        }
        if (clipTarget)
        {
            addAndMakeVisible(clipLabel);
            addAndMakeVisible(clipOffset);
            target.setVisible(false);
            clipLabel.setTitle("Pinned destination audio clip");
            clipLabel.setText(clipTarget->name, dontSendNotification);
            clipLabel.setFont(brand::font(15));
            clipLabel.setColour(Label::textColourId, ui::text);
            clipOffset.setTitle("Clip offset in beats");
            clipOffset.setTooltip("Quarter-note beats after the start of the destination clip.");
            clipOffset.setFont(brand::font(14));
            clipOffset.setInputRestrictions(21, "0123456789.-");
            if (clipTarget->fit)
            {
                addAndMakeVisible(clipEnd);
                clipEnd.setTitle("Clip out in beats");
                clipEnd.setTooltip("End of the fitted range in quarter-note beats after the start of the clip.");
                clipEnd.setFont(brand::font(14));
                clipEnd.setInputRestrictions(21, "0123456789.-");
                setFittedRange({clipTarget->startBeat, clipTarget->endBeat});
                fit.setButtonText("Fit as take");
                clipOffset.onTextChange = clipEnd.onTextChange = [this] { if (!variationPending) showSelection(); };
                if (clipTarget->compare)
                {
                    addAndMakeVisible(partMix);
                    partMix.setTooltip("Hear the current comp and the fitted take through this track.");
                    partMix.onClick = [this] { compareFittedRangeInMix(); };
                }
            }
            else
            {
                clipOffset.setText(decimalText(clipTarget->startBeat, 9), false);
                fit.setButtonText("Add as take");
            }
        }
        if (cueTarget)
        {
            addAndMakeVisible(clipLabel);
            addAndMakeVisible(attackSearch);
            addAndMakeVisible(transpose);
            addAndMakeVisible(clipTrim);
            transpose.setTitle("Transpose fitted take in semitones");
            transpose.setTooltip("Shift the entire fitted take by semitones. Use In mix to hear the fitted pitch at project tempo.");
            transpose.setSliderStyle(Slider::IncDecButtons);
            transpose.setTextBoxStyle(Slider::TextBoxLeft, false, 54, 26);
            transpose.setTextValueSuffix(" st");
            transpose.setRange(-elastic::maxPitchSemitones, elastic::maxPitchSemitones, 1.);
            transpose.setValue(cueTarget->review.pitchSemitones, dontSendNotification);
            transpose.setDoubleClickReturnValue(true, 0.);
            transpose.onValueChange = [this] {
                if (!cuePending) note("Transpose applies to all cues. Hear the fitted draft with In mix.");
            };
            clipTrim.setTitle("Fitted clip gain in decibels");
            clipTrim.setTooltip("Set the level of the entire fitted clip. Use In mix to hear it against the arrangement.");
            clipTrim.setSliderStyle(Slider::IncDecButtons);
            clipTrim.setTextBoxStyle(Slider::TextBoxLeft, false, 70, 26);
            clipTrim.setTextValueSuffix(" dB");
            clipTrim.setRange(clipGain::minDb, clipGain::maxDb, .1);
            clipTrim.setValue(cueTarget->review.clipTrimDb, dontSendNotification);
            clipTrim.setDoubleClickReturnValue(true, 0.);
            clipTrim.onValueChange = [this] {
                if (cuePending) return;
                cueTarget->review.clipTrimDb = juce::roundToInt(clipTrim.getValue() * 10.) / 10.f;
                note("Clip gain applies to all cues. Hear the fitted level with In mix.");
            };
            attackSearch.setTitle("Find nearby cue attacks");
            attackSearch.setTooltip("Find clear attacks near the shared cue boundaries and review the proposed source time.");
            attackSearch.onClick = [this] { findAttacks(); };
            clipLabel.setTitle("Current song section beat range");
            clipLabel.setFont(brand::font(15));
            clipLabel.setColour(Label::textColourId, ui::text);
            target.setVisible(false);
            const bool revise = cueTarget->review.revision.has_value();
            const bool replaceSingle = cueTarget->review.replaceSingleCue;
            const bool alternate = cueTarget->review.alternateSourceSHA256.isNotEmpty();
            fit.setButtonText(replaceSingle ? "Replace this cue" : alternate ? "Apply take" : revise ? "Refit clip" : "Fit sections");
            fit.setTitle(replaceSingle ? "Replace the placed cue with the reviewed audio" :
                         alternate ? "Apply alternate take to this clip" : revise ? "Refit the original section clip"
                                                                                                : "Fit reviewed section cues");
            preview.setButtonText("Source cue");
            preview.setTooltip("Hear the selected frames at their original speed, pitch and level.");
            if (cueTarget->auditionMix)
            {
                addAndMakeVisible(inMix);
                inMix.setTitle("Audition selected draft cue in mix");
                inMix.setTooltip(replaceSingle ? "Compare this cue and its replacement through the same track."
                                               : "Hear the current mix with this cue at Cue destination.");
                inMix.onClick = [this] { auditionCueInMix(int(activeCue)); };
            }
            if (revise && cueTarget->compare)
            {
                addAndMakeVisible(compare);
                compare.setTitle("Compare current fit with cue draft");
                compare.setTooltip(juce::String::fromUTF8(u8"Compare the placed fit or preview the whole draft at the project’s levels."));
                compare.onClick = [this] { compareCue(); };
            }
            else if (cueTarget->auditionMix && !replaceSingle)
            {
                addAndMakeVisible(compare);
                compare.setButtonText("Full fit");
                compare.setTitle("Audition the full reviewed fit in mix");
                compare.setTooltip("Hear every reviewed cue as one fit against the current mix.");
                compare.onClick = [this] { auditionCueInMix(-1); };
            }
            if (revise && cueTarget->chooseTake)
            {
                addAndMakeVisible(otherTake);
                otherTake.setTitle("Choose another saved take for this section fit");
                otherTake.setTooltip(replaceSingle ? "Review another saved take for this named cue."
                                                   : "Review another saved take with the same ordered song cues.");
                otherTake.onClick = [this] {
                    if (cuePending) return;
                    syncCueDestination();
                    syncCueFades();
                    cueTarget->review.pitchSemitones = juce::roundToInt(transpose.getValue());
                    cueTarget->chooseTake(otherTake, cueTarget->review);
                };
            }
            if (cueTarget->saveDraft)
            {
                addAndMakeVisible(saveDraft);
                saveDraft.setTitle("Save section cue draft");
                saveDraft.setTooltip(replaceSingle ? "Save these source frames, pitch, gain and fades for the placed cue."
                                                  : "Save the cue frames, transpose and clip gain locally. Reopen it from Take actions.");
                saveDraft.onClick = [this] {
                    if (!cuePending && applyFields()) cueTarget->saveDraft(cueTarget->review, saveDraft);
                };
            }
            if (cueTarget->placeCue)
            {
                addAndMakeVisible(placeCue);
                placeCue.setTitle("Place this reviewed cue at its selected destination");
                placeCue.setTooltip("Fit the selected source frames to this section at Cue destination.");
                placeCue.onClick = [this] { placeSelection(true); };
                if (!revise && !replaceSingle && cueTarget->review.sections.size() > 1)
                {
                    addAndMakeVisible(separateCueClips);
                    separateCueClips.setTitle("Place sections as separate clips");
                    separateCueClips.setTooltip("Place all reviewed sections on one track as independent editable clips.");
                    separateCueClips.setToggleState(cueTarget->review.separateClips, dontSendNotification);
                    const auto updateMode = [this] {
                        const auto separate = separateCueClips.getToggleState();
                        cueTarget->review.separateClips = separate;
                        fit.setButtonText(separate ? "Place section clips" : "Fit sections");
                        fit.setTitle(separate ? "Place the reviewed sections as separate clips" : "Fit reviewed section cues");
                        compare.setButtonText(separate ? "Preview clips" : "Full fit");
                        compare.setTooltip(separate ? "Hear the separate clips through their chosen destination."
                                                    : "Hear every reviewed cue as one fit against the current mix.");
                    };
                    separateCueClips.onClick = [this, updateMode] {
                        if (cuePending) return;
                        updateMode();
                        note(separateCueClips.getToggleState() ? "All clips use Cue destination and their own edge fades."
                                                              : "The full fit uses one continuous clip.");
                    };
                    updateMode();
                }
            }
            if (cueTarget->placeCue || cueTarget->auditionMix)
            {
                if (!replaceSingle)
                {
                    addAndMakeVisible(cueOutput);
                    cueOutput.setTitle("Destination for the selected cue");
                    cueOutput.setTooltip("Use an existing audio track or create one routed to Master or a group.");
                    cueOutput.onChange = [this] { if (!cuePending) syncCueDestination(); };
                    updateCueDestinations();
                }
                addFadeControls("the selected cue", replaceSingle ? "Applies to In mix and Replace this cue."
                    : "Applies to In mix and Place this cue. Each edge is limited to a quarter of the cue.",
                    [this] { if (!cuePending) syncCueFades(); });
            }
        }
        if (grooveTarget)
        {
            addAndMakeVisible(clipLabel);
            clipLabel.setTitle("Groove capture reference grid");
            clipLabel.setFont(brand::font(15));
            clipLabel.setColour(Label::textColourId, ui::text);
            clipLabel.setText("From bar " + String(grooveTarget->grid.firstBar + 1) + " / Original speed", dontSendNotification);
            target.setVisible(false);
            fit.setButtonText("Review attacks");
            fit.setTitle("Review source excerpt as a groove");
            setSelection({0, grooveTarget->grid.firstBarFrames});
        }
        if (triggerTarget)
        {
            addAndMakeVisible(clipLabel);
            clipLabel.setTitle("MIDI trigger destination");
            clipLabel.setFont(brand::font(15));
            clipLabel.setColour(Label::textColourId, ui::text);
            clipLabel.setText(timeline::musicalPosition(triggerTarget->startBeat, ConductorMap(song)), dontSendNotification);
            target.setVisible(false);
            fit.setButtonText(triggerTarget->pitched ? "Review notes" : "Review hits");
            fit.setTitle(fit.getButtonText());
            fit.setTooltip(triggerTarget->pitched ? "Review pitches in an isolated bass or lead excerpt."
                : "Find hits in the selected original audio and review them before creating MIDI notes.");
        }
        if (variationTarget)
        {
            addAndMakeVisible(clipLabel);
            clipLabel.setTitle("Original variation destination");
            clipLabel.setFont(brand::font(15));
            clipLabel.setColour(Label::textColourId, ui::text);
            clipLabel.setText(variationTarget->label, dontSendNotification);
            clipLabel.setTooltip(variationTarget->label);
            target.setVisible(false);
            fit.setButtonText(variationTarget->asLane ? "Add fitted take" : "Fit on new track");
            fit.setTooltip(variationTarget->asLane
                ? "Fit the reviewed source range as an alternate in the original clip."
                : "Place the reviewed source range on a new track at the captured arrangement position.");
            if (variationTarget->asLane)
            {
                for (auto* field : {&clipOffset, &clipEnd})
                {
                    addAndMakeVisible(*field);
                    field->setFont(brand::font(14));
                    field->setInputRestrictions(24, "0123456789.");
                    field->onTextChange = [this] { if (!variationPending) showSelection(); };
                }
                clipOffset.setTitle("Variation clip in beats");
                clipEnd.setTitle("Variation clip out beats");
                clipOffset.setTooltip("Start of the fit in quarter-note beats from the start of the captured reference.");
                clipEnd.setTooltip("End of the fit in quarter-note beats from the start of the captured reference.");
                setFittedRange({0., variationTarget->originalBeats.getLength()});
                addAndMakeVisible(variationUseLoop);
                variationUseLoop.setTitle("Use current loop for variation range");
                variationUseLoop.setTooltip("Set Clip In and Out from loop markers inside the original clip.");
                variationUseLoop.onClick = [this] {
                    const auto loop = timeline::bounds(song, true);
                    const auto original = variationTarget->originalBeats;
                    if (loop.isEmpty() || !original.contains(loop))
                    {
                        note("Set both loop markers inside the original clip.");
                        return;
                    }
                    setFittedRange(loop - original.getStart());
                    showSelection();
                };
            }
            if (variationTarget->compare)
            {
                addAndMakeVisible(partMix);
                partMix.setTitle("Compare variation in mix");
                partMix.setTooltip("Hear this fit and the current arrangement at the project mix levels.");
                partMix.onClick = [this] { compareFittedRangeInMix(); };
            }
        }
        if (partTarget)
        {
            if (revisingPart) addAndMakeVisible(clipLabel);
            else
            {
                addAndMakeVisible(partRange);
                partRange.setTitle("Choose project range for fitted part");
                partRange.onClick = [this] { choosePartRange(); };
            }
            addAndMakeVisible(trimEdges);
            addAndMakeVisible(fullSource);
            addAndMakeVisible(partPulse);
            addAndMakeVisible(partAlign);
            addAndMakeVisible(partPitch);
            addAndMakeVisible(partLevel);
            partLevel.setFont(brand::font(14));
            partLevel.setTitle("Fitted clip level in decibels");
            partLevel.setInputRestrictions(18, "0123456789.+-");
            partLevel.setSelectAllWhenFocused(true);
            partLevelBypassed = placed && placed->levelBypassed;
            partLevel.setTooltip(partLevelBypassed ? "Clip gain is bypassed. Enable it on the arrangement clip to change its level here."
                : "Set the level before track effects. Compare in mix to hear the fitted clip through the chosen track.");
            partLevel.onTextChange = [this] {
                if (enteredPartLevel() != comparedPartLevel) cancelPartComparison();
            };
            setPartLevel(placed ? placed->clipLevelDb : 0.f);
            if (!placed || placed->edgeFades)
            {
                addFadeControls("the fitted clip",
                    "Hear this smooth fade in Compare in mix. Each edge is limited to a quarter of the fitted clip.",
                    [this] { if (selectedFadeControls() != comparedPartFades) cancelPartComparison(); });
                selectFadeControls(placed ? *placed->edgeFades : lyria::CueEdgeFades{});
            }
            addChildComponent(pulseSummary);
            addChildComponent(partSuggest);
            addChildComponent(undoPartSuggest);
            pulseSummary.setVisible(false);
            pulseSummary.setTitle("Measured source pulse");
            pulseSummary.setFont(brand::font(13));
            pulseSummary.setColour(Label::textColourId, ui::dim);
            partPulse.setTooltip("Mark strong source attacks and estimate repeated pulse spacing in the selection. Pulse may be a subdivision.");
            partPulse.onClick = [this, take] { findPartPulse(take); };
            partSuggest.setTooltip("Suggest nearby source anchors using a straight grid or a captured groove.");
            partSuggest.onClick = [this] { suggestPartAnchors(); };
            undoPartSuggest.onClick = [this] {
                if (!partAnchorUndo || partPending || partScan) return;
                stopPreview();
                cancelPartComparison();
                partAnchors = std::move(*partAnchorUndo);
                partAnchorUndo.reset();
                displayPartAnchors();
                refreshPartControls();
                note("Restored the anchors used before the last suggestion.");
            };
            partAlign.setTooltip("Align selected source hits to project beats while preserving their timing between anchors.");
            partAlign.onClick = [this] {
                partAlign.active = !partAlign.active;
                partAlign.setToggleState(partAlign.active, juce::dontSendNotification);
                partAlign.repaint();
                waveform.pickFitMark(partAlign.active);
                if (partAlign.active) waveform.grabKeyboardFocus();
                note(partAlign.active ? "Click a hit or press Return to enter a source time and project beat." : juce::String{});
            };
            waveform.onFitMark = [this](Frame frame, int index) { editPartAnchor(frame, index); };
            waveform.onExitFitMarks = [this] { partAlign.onClick(); partAlign.grabKeyboardFocus(); };
            partPitch.setTitle("Instrument part pitch");
            partPitch.setTooltip("Tune or transpose the fitted part. Compare in mix auditions the new pitch through the chosen track.");
            partPitch.onClick = [this, take] { showPartPitchMenu(take); };
            in.onTextChange = out.onTextChange = [this] {
                // A queued editor notification can arrive after Compare has applied these fields.
                if (enteredSourceRange() == selected) return;
                cancelPartComparison();
                clearPartPulse();
            };
            target.setVisible(false);
            clipLabel.setTitle("Instrument part fit target");
            clipLabel.setFont(brand::font(13));
            clipLabel.setColour(Label::textColourId, ui::text);
            updatePartRangeLabel();
            fit.setButtonText(revisingPart ? "Update fitted clip"
                : partTarget->role == lyria::InstrumentRole::importedAudio ? "Fit reviewed take" : "Fit reviewed part");
            fit.setTooltip("Fit the selected source In and Out to the target range on the chosen track, preserving pitch.");
            partOutput.setTitle("Instrument part destination track");
            partOutput.setTooltip("Choose a track for the fit and the comparison at the current mix settings.");
            partOutput.addItem(placed ? placed->trackName : "New audio track", 1);
            if (!placed)
                for (const auto& track : song.tracks)
                    if (track.type == "audio" && !track.freeze)
                    {
                        partOutputIds.add(track.id);
                        partOutput.addItem(track.name + (track.mute ? " (muted)" : ""), partOutputIds.size() + 1);
                    }
            partOutput.setSelectedId(1, dontSendNotification);
            partOutput.onChange = [this] { cancelPartComparison(); refreshPartControls(); note({}); };
            if (placed || !partOutputIds.isEmpty()) addAndMakeVisible(partOutput);
            if (placed && placed->chooseTake)
            {
                addAndMakeVisible(otherTake);
                otherTake.setTitle("Choose another saved instrument take");
                otherTake.setTooltip("Review another saved performance for this part on the same track and time range.");
                otherTake.onClick = [this, choose = std::move(placed->chooseTake)] {
                    if (!partPending && !partScan && !partComparing) choose(otherTake);
                };
            }
            trimEdges.setTooltip("Suggest source In and Out by scanning for clear edge silence. The original file stays intact.");
            trimEdges.onClick = [this, take] { findPartEdges(take); };
            fullSource.setTooltip("Restore the entire original take as the source selection.");
            fullSource.onClick = [this] {
                stopPreview();
                setSelection({0, snapshot.frames});
            };
            if (comparePart)
            {
                addAndMakeVisible(partMix);
                addAndMakeVisible(partContext);
                partContext.setTitle("Include adjacent bars in the mix comparison");
                partContext.setTooltip("Hear a bar before and after the fit when available. Placement still uses the fit range.");
                partContext.onClick = [this] { cancelPartComparison(); };
                partMix.setTooltip(revisingPart
                    ? "Compare the placed and reviewed performances through the same track at the current mix levels."
                    : "Compare the project mix with and without the reviewed part at the same mix levels.");
                partMix.onClick = [this] { comparePartInMix(); };
            }
            if (partAlternates)
            {
                addAndMakeVisible(partPair);
                partPair.setTooltip("Hold this reviewed range as A or compare it in the mix with another reviewed range.");
                partPair.onClick = [this] { showPartAlternates(); };
            }
        }
        formats.registerBasicFormats();
        report.file = take.audio;
        report.frames = source.frames;
        report.sampleRate = source.sampleRate;
        report.channels = source.channels;
        report.fileBytes = source.bytes;
        report.modifiedMillis = source.modified.toMilliseconds();
        thumbnail.setSource(new FileInputSource(take.audio));
        configureTime(in, "Source in seconds");
        configureTime(out, "Source out seconds");
        cue.setTitle("Source range from a submitted cue");
        cue.setTextWhenNothingSelected("Choose submitted cue");
        cue.setTooltip("Start with a time range from the submitted brief, then audition the returned audio.");
        if (cueTarget)
        {
            cue.setTitle("Section to review");
            cue.setTooltip("Choose a section to review, then audition or edit its source boundaries.");
            in.setTooltip("Shared with the prior cue's source out when there is a preceding cue.");
            out.setTooltip("Shared with the next cue's source in when there is a following cue.");
            for (size_t i = 0; i < cueTarget->review.sections.size(); ++i)
                cue.addItem(cueTarget->review.sections[i].name, int(i + 1));
            const auto& sections = cueTarget->review.sections;
            const auto first = std::find_if(sections.begin(), sections.end(), [&](const auto& section) {
                return section.id == cueTarget->initialSectionId;
            });
            selectSectionCue(first == sections.end() ? 0 : size_t(first - sections.begin()));
        }
        else for (int i = 0; i < int(cues.size()); ++i)
        {
            const auto& saved = cues[size_t(i)];
            cue.addItem(saved.name + "   " + lyria::arrangementCueRange(saved), i + 1);
            cue.setItemEnabled(i + 1, !lyria::cueSourceFrames(saved, snapshot).isEmpty());
        }
        cue.setVisible(cueTarget.has_value() || (!partTarget && !triggerTarget && !variationTarget && !cues.empty()));
        cue.onChange = [this] {
            if (cueTarget)
            {
                const auto picked = cue.getSelectedId() - 1;
                if (applyFields() && isPositiveAndBelow(picked, int(cueTarget->review.sections.size())))
                    selectSectionCue(size_t(picked));
                else cue.setSelectedId(int(activeCue + 1), dontSendNotification);
                return;
            }
            if (const int i = cue.getSelectedId() - 1; isPositiveAndBelow(i, int(cues.size())))
                chooseCue(cues[size_t(i)]);
        };
        target.setTitle("Destination section or loop");
        target.setTooltip("The selected audio will fit the current span of this destination.");
        if (timelineTarget)
        {
            target.setTitle("Excerpt destination track");
            target.setTooltip("Choose a new audio track or a clear range on an existing audio track.");
            addAndMakeVisible(clipOffset);
            clipOffset.setTitle("Excerpt start bar.beat.tick");
            clipOffset.setTooltip("Start of the excerpt in bars, beats and ticks. Opens at the current playhead.");
            clipOffset.setFont(brand::font(14));
            clipOffset.setInputRestrictions(24, "0123456789.");
            timelineStartText = studio::timeline::musicalPosition(timelineTarget->startBeat, ConductorMap(song));
            clipOffset.setText(timelineStartText, false);
            clipOffset.onTextChange = [this] { showSelection(); };
            fit.setButtonText("Place excerpt");
            fit.setTooltip("Place the selected source range at its original speed.");
            if (timelineTarget->compare)
            {
                addAndMakeVisible(partMix);
                partMix.setTitle("Compare original-speed excerpt in mix");
                partMix.setTooltip("Compare the current mix with the selected excerpt at its placement position.");
                partMix.onClick = [this] { compareTimelineInMix(); };
            }
            updateTargets(timelineTarget->trackId);
        }
        else if (!clipTarget && !cueTarget && !grooveTarget && !partTarget && !triggerTarget && !variationTarget)
        {
            auto id = take.brief.section ? take.brief.section->id : String{};
            Range<double> span;
            if (comparedRange && lyria::excerptDestination(song, id, span).failed()) id.clear();
            updateTargets(id);
        }
        target.onChange = [this] { showSelection(); };
        waveform.onSelect = [this](Frames frames) {
            if (cueTarget)
            {
                updateCueBoundaries(frames);
                return;
            }
            cue.setSelectedId(0, dontSendNotification);
            setSelection(frames);
        };
        overview.onClick = [this] { waveform.showAll(); };
        preview.setTitle(cueTarget ? "Audition original section cue" : "Audition selected source excerpt");
        preview.onClick = [this] { audition(); };
        fit.primary = true;
        fit.onClick = [this] { placeSelection(); };
        status.setFont(brand::font(13));
        status.setColour(Label::textColourId, ui::dim);
        if (placed && placed->openingFit && partTarget)
        {
            setSelection(placed->openingFit->frames);
            partAnchors = placed->openingFit->fitAnchors;
            displayPartAnchors();
            partPitchSemitones = placed->openingFit->pitchSemitones;
            updatePartPitchLabel();
            showSelection();
        }
        else if (comparedRange && !cueTarget && !grooveTarget && !triggerTarget)
            setSelection(*comparedRange);
        else
        {
            showSelection();
            updateFields();
        }
        setSize(790, 392);
        startTimerHz(8);
    }
    static std::unique_ptr<TakeExcerptEditor> makeTriggerReview(const Session& session, const lyria::Take& take,
        lyria::ExcerptSource source, juce::AudioDeviceManager& devices, std::function<bool()> begin, TriggerTarget target)
    {
        return std::make_unique<TakeExcerptEditor>(session, take, source, devices, std::move(begin), Placement{},
            std::nullopt, std::nullopt, std::nullopt, std::nullopt, std::function<void(Frames)>{}, std::nullopt,
            PartComparison{}, std::nullopt, std::nullopt, std::move(target));
    }
    static std::unique_ptr<TakeExcerptEditor> makeTimelinePlacement(const Session& session, const lyria::Take& take,
        lyria::ExcerptSource source, juce::AudioDeviceManager& devices, std::function<bool()> begin, TimelineTarget target)
    {
        return std::make_unique<TakeExcerptEditor>(session, take, source, devices, std::move(begin), Placement{},
            std::nullopt, std::nullopt, std::nullopt, std::nullopt, std::function<void(Frames)>{}, std::nullopt,
            PartComparison{}, std::nullopt, std::nullopt, std::nullopt, std::nullopt, std::move(target));
    }
    static std::unique_ptr<TakeExcerptEditor> makeVariationReview(const Session& session, const lyria::Take& take,
        lyria::ExcerptSource source, juce::AudioDeviceManager& devices, std::function<bool()> begin, VariationTarget target)
    {
        return std::make_unique<TakeExcerptEditor>(session, take, source, devices, std::move(begin), Placement{},
            std::nullopt, std::nullopt, std::nullopt, std::nullopt, std::function<void(Frames)>{}, std::nullopt,
            PartComparison{}, std::nullopt, std::nullopt, std::nullopt, std::move(target));
    }
    ~TakeExcerptEditor() override
    {
        stopTimer();
        cancelAttackScan();
        cancelPartScan();
        stopPreview();
    }
    void cancelPartScan()
    {
        if (!partScan) return;
        partScan->store(true);
        partScan.reset();
        refreshPartControls();
        clearPartPulse();
    }
    void cancelPartComparison()
    {
        if (!comparePart) return;
        if (partComparing) note("Fit settings changed. Compare again to hear the current fit.");
        ++partComparisonRevision;
        partComparing = false;
        refreshPartControls();
    }
    void cancelAttackScan()
    {
        if (attackScan)
        {
            attackScan->store(true);
            attackScan.reset();
            setCuePending(false);
        }
        waveform.setAttackMarkers({});
    }
    void stopPreview()
    {
        player.stop();
        auditioning = false;
        preview.setButtonText(cueTarget ? "Source cue" : "Audition excerpt");
        preview.glyph = ui::Icon::play;
        waveform.setCursor(-1.);
    }
    void note(const juce::String& text)
    {
        status.setText(text, juce::dontSendNotification);
        status.setTooltip(text);
    }
    juce::String partDestinationTrack() const
    {
        const auto index = partOutput.getSelectedId() - 2;
        return juce::isPositiveAndBelow(index, partOutputIds.size()) ? partOutputIds[index] : juce::String{};
    }
    const lyria::InstrumentPartTarget& partProjectRange() const { return *partTarget; }
    void setPartClipRangeReader(std::function<std::optional<lyria::PartFitClipRange>()> reader)
    {
        readPartClipRange = std::move(reader);
    }
    static std::vector<lyria::InstrumentPartTarget> addPartRangeChoices(juce::PopupMenu& menu, const Session& song,
        lyria::InstrumentRole role, const std::optional<lyria::PartFitClipRange>& selected,
        const lyria::InstrumentPartTarget* current = nullptr)
    {
        using namespace juce;
        using Scope = lyria::InstrumentPartScope;
        std::vector<lyria::InstrumentPartTarget> choices;
        const ConductorMap clock(song);
        const auto append = [&](const lyria::InstrumentPartTarget& choice) {
            const auto name = choice.fitClip ? "Selected clip / " + choice.timing.name : choice.timing.name;
            const auto label = name + " / " + timeline::musicalPosition(choice.timing.startBeat, clock) +
                " to " + timeline::musicalPosition(choice.timing.endBeat, clock);
            choices.push_back(choice);
            menu.addItem(int(choices.size()), label, true, current && choice == *current);
        };
        if (selected)
        {
            lyria::InstrumentPartTarget choice;
            if (lyria::describeInstrumentPartClipFit(song, role, *selected, choice).wasOk()) append(choice);
        }
        const auto appendRange = [&](Scope scope, const String& section) {
            lyria::InstrumentPartTarget choice;
            if (lyria::describeInstrumentPart(song, role, scope, section, choice).wasOk()) append(choice);
        };
        appendRange(Scope::loop, {});
        appendRange(Scope::song, {});
        for (const auto& section : song.sections) appendRange(Scope::section, section.id);
        return choices;
    }
    void restorePartDraft(const lyria::TakeExcerpt& excerpt, const juce::String& destination)
    {
        if (!partTarget || revisingPart) return;
        setSelection(excerpt.frames);
        partAnchors = excerpt.fitAnchors;
        partPitchSemitones = excerpt.pitchSemitones;
        setPartLevel(excerpt.clipTrimDb.value_or(0.f));
        if (cueFadeIn.isVisible()) selectFadeControls(excerpt.edgeFades.value_or(lyria::CueEdgeFades{}));
        displayPartAnchors();
        updatePartPitchLabel();
        if (destination.isNotEmpty())
        {
            const int track = partOutputIds.indexOf(destination);
            addAndMakeVisible(partOutput);
            partOutput.setTextWhenNothingSelected("Choose destination");
            partOutput.setSelectedId(track < 0 ? 0 : track + 2, juce::dontSendNotification);
        }
        refreshPartControls();
        resized();
        note(partDestinationReady() ? "Saved fit restored." : "The saved track is unavailable. Choose a destination.");
    }
    void placementFinished(const juce::String& text)
    {
        if (cueTarget) setCuePending(false);
        if (partTarget)
        {
            partPending = false;
            refreshPartControls();
        }
        if (variationTarget || (clipTarget && clipTarget->compare))
            setVariationPending(false);
        note(text);
    }
    bool preparePartSourceChange()
    {
        if (!isShowing() || !revisingPart || partPending || partScan || partComparing) return false;
        stopPreview();
        cancelPartComparison();
        partPending = true;
        refreshPartControls();
        note("Reading the saved instrument take...");
        return true;
    }
    void setComparedAlternatePending(bool pending)
    {
        excerptAlternate.setEnabled(!pending);
        fit.setEnabled(!pending);
        waveform.setEnabled(!pending);
        cue.setEnabled(!pending);
        in.setEnabled(!pending);
        out.setEnabled(!pending);
    }
    bool prepareCueOperation(const juce::String& text)
    {
        if (!cueTarget || cuePending) return false;
        stopPreview();
        setCuePending(true);
        note(text);
        return true;
    }
    void paint(juce::Graphics& g) override
    {
        g.fillAll(ui::bg);
        const int titleWidth = partLevel.isVisible() ? partLevel.getX() - 34
            : getWidth() - (otherTake.isVisible() ? 166 : (isFitting() || hasVariationClipRange()) ? 136 : 36);
        ui::label(g, title, {18, 10, titleWidth, 32},
                  22.f, ui::text, true);
        auto caption = [&](const juce::Component& c, const juce::String& label) {
            auto r = c.getBounds();
            ui::eyebrow(g, label, {r.getX(), r.getY() - 18, r.getWidth(), 17});
        };
        if (cue.isVisible()) caption(cue, cueTarget ? "SECTION TO REVIEW" : "SUBMITTED CUE");
        const auto& destination = partRange.isVisible() ? static_cast<const juce::Component&>(partRange)
            : clipTarget || cueTarget || grooveTarget || partTarget || triggerTarget || variationTarget
                ? static_cast<const juce::Component&>(clipLabel) : target;
        caption(destination,
                variationTarget ? "ORIGINAL ARRANGEMENT RANGE" : triggerTarget ? "MIDI DESTINATION" : grooveTarget ? "PROJECT GRID" : cueTarget ? "CURRENT DESTINATION" : clipTarget ? "DESTINATION CLIP" :
                partTarget ? "PROJECT RANGE" : timelineTarget ? "AUDIO TRACK" : "DESTINATION");
        if (partOutput.isVisible()) caption(partOutput, revisingPart ? "CLIP TRACK" : "PLACE ON TRACK");
        if (partLevel.isVisible()) caption(partLevel, "CLIP LEVEL (DB)");
        caption(in, "SOURCE IN (S)");
        caption(out, "SOURCE OUT (S)");
        if (cueTarget)
        {
            caption(transpose, "TRANSPOSE");
            caption(clipTrim, "CLIP GAIN");
        }
        if (cueFadeIn.isVisible())
        {
            if (cueOutput.isVisible()) caption(cueOutput, "CUE DESTINATION");
            caption(cueFadeIn, "FADE IN");
            caption(cueFadeOut, "FADE OUT");
        }
        if (clipTarget || hasVariationClipRange())
            caption(clipOffset, isFitting() || hasVariationClipRange() ? "CLIP IN (BEATS)" : "CLIP OFFSET (BEATS)");
        if (timelineTarget) caption(clipOffset, "START (BAR.BEAT.TICK)");
        if (isFitting() || hasVariationClipRange()) caption(clipEnd, "CLIP OUT (BEATS)");
    }
    void resized() override
    {
        auto r = getLocalBounds().reduced(18, 12);
        if (otherTake.isVisible()) otherTake.setBounds(getWidth() - 143, 13, 125, 26);
        if (partOutput.isVisible())
            partOutput.setBounds(getWidth() - (revisingPart && otherTake.isVisible() ? 334 : 278), 21,
                                 revisingPart && otherTake.isVisible() ? 180 : 260, 26);
        if (partLevel.isVisible())
        {
            const int right = partOutput.isVisible() ? partOutput.getX() - 10 : getWidth() - 18;
            partLevel.setBounds(right - 92, 21, 92, 26);
        }
        r.removeFromTop(53);
        auto setup = r.removeFromTop(30);
        if (cueTarget)
        {
            clipTrim.setBounds(setup.removeFromRight(122));
            setup.removeFromRight(10);
            transpose.setBounds(setup.removeFromRight(110));
            setup.removeFromRight(10);
        }
        if (cue.isVisible())
        {
            cue.setBounds(setup.removeFromLeft((setup.getWidth() - 10) / 2));
            setup.removeFromLeft(10);
        }
        if (partTarget)
        {
            const auto compact = getWidth() < 720;
            const auto gap = compact ? 6 : 8;
            fullSource.setBounds(setup.removeFromRight(compact ? 90 : 106));
            setup.removeFromRight(gap);
            trimEdges.setBounds(setup.removeFromRight(compact ? 120 : 140));
            setup.removeFromRight(gap);
            partAlign.setBounds(setup.removeFromRight(compact ? 90 : 106));
            setup.removeFromRight(gap);
            partPitch.setBounds(setup.removeFromRight(compact ? 94 : 102));
            setup.removeFromRight(gap);
        }
        if (variationUseLoop.isVisible())
        {
            variationUseLoop.setBounds(setup.removeFromRight(136));
            setup.removeFromRight(10);
        }
        if (timelineTarget)
        {
            clipOffset.setBounds(setup.removeFromRight(146));
            setup.removeFromRight(10);
        }
        if (partRange.isVisible()) partRange.setBounds(setup);
        else if (clipTarget || cueTarget || grooveTarget || partTarget || triggerTarget || variationTarget) clipLabel.setBounds(setup);
        else target.setBounds(setup);
        r.removeFromTop(10);
        if (pulseSummary.isVisible())
        {
            auto pulse = r.removeFromTop(28).reduced(0, 2);
            if (undoPartSuggest.isVisible())
            {
                undoPartSuggest.setBounds(pulse.removeFromRight(66));
                pulse.removeFromRight(6);
            }
            if (partSuggest.isVisible())
            {
                partSuggest.setBounds(pulse.removeFromRight(144));
                pulse.removeFromRight(8);
            }
            pulseSummary.setBounds(pulse);
        }
        if (cueFadeIn.isVisible())
        {
            auto placement = r.removeFromTop(47).withTrimmedTop(18).withTrimmedBottom(4);
            if (cueOutput.isVisible())
            {
                cueOutput.setBounds(placement.removeFromLeft(190));
                placement.removeFromLeft(10);
            }
            cueFadeIn.setBounds(placement.removeFromLeft(102));
            placement.removeFromLeft(10);
            cueFadeOut.setBounds(placement.removeFromLeft(102));
            placement.removeFromLeft(10);
            if (separateCueClips.isVisible()) separateCueClips.setBounds(placement.removeFromLeft(142));
        }
        auto footer = r.removeFromBottom(34);
        fit.setBounds(footer.removeFromRight(144));
        if (placeCue.isVisible())
        {
            footer.removeFromRight(6);
            placeCue.setBounds(footer.removeFromRight(120));
        }
        if (compare.isVisible())
        {
            footer.removeFromRight(6);
            compare.setBounds(footer.removeFromRight(101));
        }
        if (saveDraft.isVisible())
        {
            footer.removeFromRight(6);
            saveDraft.setBounds(footer.removeFromRight(104));
        }
        if (excerptAlternate.isVisible())
        {
            footer.removeFromRight(6);
            excerptAlternate.setBounds(footer.removeFromRight(144));
        }
        if (partMix.isVisible())
        {
            footer.removeFromRight(6);
            partMix.setBounds(footer.removeFromRight(132));
        }
        if (partPair.isVisible())
        {
            footer.removeFromRight(6);
            partPair.setBounds(footer.removeFromRight(100));
        }
        if (partContext.isVisible())
        {
            partContext.setBounds(footer.removeFromLeft(115));
            status.setBounds(r.removeFromBottom(19));
        }
        else status.setBounds(footer.withTrimmedRight(10));
        r.removeFromBottom(10);
        auto controls = r.removeFromBottom(30);
        const bool compactCueControls = inMix.isVisible() && getWidth() < 712;
        const bool hasFitFields = isFitting() || hasVariationClipRange();
        const int sourceWidth = hasFitFields ? 102 : (clipTarget || partTarget) ? 108 :
                                compactCueControls ? 92 : cueTarget ? 110 : 130;
        in.setBounds(controls.removeFromLeft(sourceWidth));
        controls.removeFromLeft(8);
        out.setBounds(controls.removeFromLeft(sourceWidth));
        if (clipTarget || hasVariationClipRange())
        {
            controls.removeFromLeft(8);
            clipOffset.setBounds(controls.removeFromLeft(hasFitFields ? 102 : 116));
        }
        if (hasFitFields)
        {
            controls.removeFromLeft(8);
            clipEnd.setBounds(controls.removeFromLeft(102));
        }
        controls.removeFromLeft(12);
        preview.setBounds(controls.removeFromLeft(clipTarget ? 136 : compactCueControls ? 112 : cueTarget ? 126 : 142));
        if (cueTarget)
        {
            controls.removeFromLeft(8);
            attackSearch.setBounds(controls.removeFromLeft(compactCueControls ? 100 : 112));
        }
        if (hasFitFields) overview.setBounds(getWidth() - 112, 13, 94, 26);
        else overview.setBounds(controls.removeFromRight(clipTarget ? 86 : compactCueControls ? 80 : 90));
        if (partTarget)
        {
            controls.removeFromRight(8);
            partPulse.setBounds(controls.removeFromRight(116));
        }
        if (inMix.isVisible()) inMix.setBounds(controls.reduced(8, 0).removeFromLeft(100));
        r.removeFromBottom(23);
        waveform.setBounds(r);
    }

  private:
    void addFadeControls(const juce::String& scope, const juce::String& help, const std::function<void()>& changed)
    {
        for (auto* control : {&cueFadeIn, &cueFadeOut})
        {
            addAndMakeVisible(*control);
            control->setTitle(juce::String(control == &cueFadeIn ? "Fade in for " : "Fade out for ") + scope);
            control->setTooltip(help);
            int id = 0;
            for (const auto duration : lyria::cueFadeChoicesMs)
                control->addItem(duration == 0 ? juce::String("Off") : juce::String(duration) + " ms", ++id);
            control->onChange = changed;
        }
    }
    void selectFadeControls(lyria::CueEdgeFades fades)
    {
        const auto option = [](int ms) {
            const auto& choices = lyria::cueFadeChoicesMs;
            const auto i = std::find(choices.begin(), choices.end(), ms);
            return i == choices.end() ? 1 : int(i - choices.begin()) + 1;
        };
        cueFadeIn.setSelectedId(option(fades.inMs), juce::dontSendNotification);
        cueFadeOut.setSelectedId(option(fades.outMs), juce::dontSendNotification);
    }
    std::optional<lyria::CueEdgeFades> selectedFadeControls() const
    {
        if (!cueFadeIn.isVisible()) return {};
        const auto& choices = lyria::cueFadeChoicesMs;
        const auto first = cueFadeIn.getSelectedId() - 1, last = cueFadeOut.getSelectedId() - 1;
        if (!juce::isPositiveAndBelow(first, int(choices.size())) || !juce::isPositiveAndBelow(last, int(choices.size())))
            return {};
        return lyria::CueEdgeFades{choices[size_t(first)], choices[size_t(last)]};
    }

    bool isFitting() const { return clipTarget && bool(clipTarget->fit); }
    bool hasVariationClipRange() const { return variationTarget && variationTarget->asLane; }
    void setFittedRange(juce::Range<double> range)
    {
        fittedRangeSeed = range;
        clipOffset.setText(decimalText(range.getStart(), 12), false);
        clipEnd.setText(decimalText(range.getEnd(), 12), false);
    }
    std::optional<juce::Range<double>> enteredFittedRange() const
    {
        if (!variationTarget && !isFitting()) return {};
        const auto length = variationTarget ? variationTarget->originalBeats.getLength() : clipTarget->endBeat;
        if (variationTarget && !hasVariationClipRange()) return juce::Range<double>{0., length};
        const auto read = [](const juce::TextEditor& field, double seed) -> std::optional<double> {
            const auto text = field.getText().trim();
            return text == decimalText(seed, 12) ? std::optional<double>{seed} : parseDecimal(text);
        };
        const auto first = read(clipOffset, fittedRangeSeed.getStart());
        const auto last = read(clipEnd, fittedRangeSeed.getEnd());
        if (!first || !last || *first < 0. || *last > length || *last <= *first) return {};
        return juce::Range<double>{*first, *last};
    }
    void setVariationPending(bool pending)
    {
        variationPending = pending;
        const bool valid = !pending && !selected.isEmpty() && enteredFittedRange().has_value();
        fit.setEnabled(valid);
        partMix.setEnabled(valid);
        in.setEnabled(!pending);
        out.setEnabled(!pending);
        waveform.setEnabled(!pending);
        clipOffset.setEnabled(!pending);
        clipEnd.setEnabled(!pending);
        variationUseLoop.setEnabled(!pending);
    }
    void compareFittedRangeInMix()
    {
        const auto* compare = variationTarget ? &variationTarget->compare : clipTarget ? &clipTarget->compare : nullptr;
        if (!compare || !*compare || variationPending || !applyFields()) return;
        const auto destination = enteredFittedRange();
        if (!destination) { showSelection(); return; }
        stopPreview();
        const auto range = selected;
        auto current = [safe = SafePointer<TakeExcerptEditor>(this), range, destination, revision = ++variationComparisonRevision] {
            return safe && safe->isShowing() && safe->variationComparisonRevision == revision &&
                safe->selected == range && safe->enteredSourceRange() == range &&
                safe->enteredFittedRange() == destination;
        };
        auto finish = [safe = SafePointer<TakeExcerptEditor>(this), current](juce::String status) {
            if (safe && current())
                safe->placementFinished(status.isEmpty() ? "Reference is ready. Listen to A and B." : status);
        };
        const auto result = (*compare)({snapshot, range}, *destination, current, finish);
        setVariationPending(result.wasOk());
        note(result.wasOk() ? "Printing both sides at the reviewed range..." : result.getErrorMessage());
    }
    void setTimelineComparing(bool comparing)
    {
        timelineComparing = comparing;
        for (juce::Component* control : std::initializer_list<juce::Component*>{&cue, &target, &clipOffset, &in, &out, &preview, &waveform})
            control->setEnabled(!comparing);
        showSelection();
    }
    void compareTimelineInMix()
    {
        if (!timelineTarget || !timelineTarget->compare || timelineComparing || !applyFields()) return;
        const auto beat = timelineStart();
        const auto track = selectedTarget();
        if (!beat || !track) { showSelection(); return; }
        stopPreview();
        const auto frames = selected;
        const auto revision = ++timelineComparisonRevision;
        auto operating = [safe = SafePointer<TakeExcerptEditor>(this), revision] {
            return safe && safe->isShowing() && safe->timelineComparisonRevision == revision;
        };
        auto current = [safe = SafePointer<TakeExcerptEditor>(this), operating, frames, beat, track] {
            return operating() && (safe->timelineComparing ||
                (safe->selected == frames && safe->enteredSourceRange() == frames &&
                 safe->timelineStart() == beat && safe->selectedTarget() == track));
        };
        auto complete = [safe = SafePointer<TakeExcerptEditor>(this), operating](juce::String issue) {
            if (!operating()) return;
            safe->setTimelineComparing(false);
            safe->note(issue.isEmpty() ? "Reference is ready. Listen to A and B." : issue);
        };
        setTimelineComparing(true);
        note("Printing the mix with and without the excerpt...");
        if (auto result = timelineTarget->compare({snapshot, frames}, *beat, *track, current, complete); result.failed())
            complete(result.getErrorMessage());
    }
    void refreshPartControls()
    {
        const bool busy = partPending || partScan != nullptr;
        trimEdges.setEnabled(!busy);
        fullSource.setEnabled(!busy);
        partPulse.setEnabled(!busy && !selected.isEmpty());
        partAlign.setEnabled(!busy && !selected.isEmpty());
        partPitch.setEnabled(!busy && !partComparing && !selected.isEmpty());
        fit.setEnabled(!busy && !selected.isEmpty() && partDestinationReady());
        partMix.setEnabled(!busy && !partComparing && !selected.isEmpty() && partDestinationReady());
        partContext.setEnabled(!busy);
        partPair.setEnabled(!busy && !partComparing && !selected.isEmpty());
        partOutput.setEnabled(!busy && !revisingPart);
        partRange.setEnabled(!busy && !revisingPart);
        partLevel.setEnabled(!busy && !partLevelBypassed);
        cueFadeIn.setEnabled(!busy);
        cueFadeOut.setEnabled(!busy);
        otherTake.setEnabled(!busy && !partComparing);
        preview.setEnabled(!busy);
        waveform.setEnabled(!busy);
        in.setEnabled(!busy);
        out.setEnabled(!busy);
        const bool canSuggest = pulseSummary.isVisible() && partPulseReview && !partPulseReview->attacks.empty();
        const bool canUndo = pulseSummary.isVisible() && partAnchorUndo.has_value();
        if (partSuggest.isVisible() != canSuggest || undoPartSuggest.isVisible() != canUndo)
        {
            partSuggest.setVisible(canSuggest);
            undoPartSuggest.setVisible(canUndo);
            resized();
        }
        partSuggest.setEnabled(!busy && canSuggest);
        undoPartSuggest.setEnabled(!busy && canUndo);
    }
    bool partDestinationReady() const { return !partOutput.isVisible() || partOutput.getSelectedId() > 0; }
    lyria::TakeExcerpt reviewedPart() const
    {
        return {snapshot, selected, partAnchors, partPitchSemitones, enteredPartLevel(), selectedFadeControls()};
    }

    void setPartLevel(float level)
    {
        partLevelSeed = level;
        partLevel.setText(decimalText(level, 6), false);
    }

    std::optional<float> enteredPartLevel() const
    {
        auto entered = partLevel.getText().trim();
        if (entered == decimalText(partLevelSeed, 6)) return partLevelSeed;
        if (entered.startsWithChar('+')) entered = entered.substring(1);
        const auto level = parseDecimal(entered);
        if (!level || *level < clipGain::minDb || *level > clipGain::maxDb) return {};
        return float(*level);
    }

    void updatePartRangeLabel()
    {
        using namespace juce;
        const auto& part = *partTarget;
        const auto summary = part.timing.name + " / " + String(part.bars) + (part.bars == 1 ? " bar" : " bars") +
            (part.wholeBars ? "" : " touched") + " / " + String(part.timing.bpm, 3) + " BPM / " +
            String(part.timing.seconds, 3) + " s";
        clipLabel.setText(summary, dontSendNotification);
        clipLabel.setTooltip(summary);
        partRange.setButtonText(part.timing.name + " / " + String(part.bars) + (part.bars == 1 ? " bar" : " bars"));
        partRange.setTooltip(summary + "\nChoose a selected clip, loop, song range or named section for this performance.");
    }

    void choosePartRange()
    {
        using namespace juce;
        if (!partTarget || revisingPart || partPending || partScan) return;
        PopupMenu menu;
        auto choices = addPartRangeChoices(menu, song, partTarget->role, readPartClipRange ? readPartClipRange() : std::nullopt,
                                           &*partTarget);
        if (choices.empty()) { note("Choose a clip, loop or section from 1 to 300 seconds."); return; }
        menu.showMenuAsync(PopupMenu::Options().withTargetComponent(&partRange),
            [safe = SafePointer<TakeExcerptEditor>(this), choices = std::move(choices)](int item) {
                if (safe && isPositiveAndBelow(item - 1, int(choices.size())))
                    safe->setPartRange(choices[size_t(item - 1)]);
            });
    }

    void setPartRange(const lyria::InstrumentPartTarget& next)
    {
        using namespace juce;
        if (!isShowing() || partPending || partScan || next == *partTarget) return;
        lyria::InstrumentPartTarget current;
        if (lyria::refreshInstrumentPartFitTarget(song, next, current).failed() || !(current == next))
        {
            note("The range changed. Open the project range chooser again.");
            return;
        }
        if (!applyFields()) return;
        const Range<double> destination(next.timing.startBeat, next.timing.endBeat);
        auto fitForRange = reviewedPart();
        const auto offset = destination.getStart() - partTarget->timing.startBeat;
        for (auto& anchor : fitForRange.fitAnchors) anchor.projectBeat += offset;
        if (auto result = lyria::validateTakeFitAnchors(song, destination, fitForRange); result.failed())
        {
            note("The beat anchors do not fit this range. Choose a longer range or edit the anchors.");
            return;
        }
        stopPreview();
        cancelPartComparison();
        partAnchorUndo.reset();
        clearPartPulse();
        partTarget = next;
        partAnchors = std::move(fitForRange.fitAnchors);
        updatePartRangeLabel();
        displayPartAnchors();
        showSelection();
    }

    void showPartPitchMenu(const lyria::Take& take)
    {
        using namespace juce;
        if (!partTarget || partPending || partComparing || partScan || !applyFields()) return;
        PopupMenu menu;
        menu.addItem(1, String::fromUTF8(u8"Set pitch shift…"));
        menu.addItem(2, "Measure source pitch");
        menu.addItem(3, "Reset pitch shift", partPitchSemitones != 0.);
        menu.showMenuAsync(PopupMenu::Options().withTargetComponent(&partPitch),
            [safe = SafePointer<TakeExcerptEditor>(this), take](int action) {
                if (!safe || !safe->isShowing() || safe->partPending || safe->partComparing || safe->partScan) return;
                if (action == 1) safe->editPartPitch();
                if (action == 2) safe->measurePartPitch(take);
                if (action == 3) safe->setPartPitch(0.);
            });
    }

    void setPartPitch(double semitones)
    {
        if (auto valid = lyria::validateTakeFitPitch(semitones); valid.failed()) { note(valid.getErrorMessage()); return; }
        semitones = std::round(semitones * 1000.) / 1000.;
        if (partPitchSemitones == semitones) return;
        stopPreview();
        cancelPartComparison();
        partPitchSemitones = semitones;
        updatePartPitchLabel();
        note(juce::String("Pitch shift ") + (semitones > 0. ? "+" : "") + decimalText(semitones, 3) + " semitones.");
    }

    void updatePartPitchLabel()
    {
        const auto semitones = partPitchSemitones;
        partPitch.setButtonText(semitones == 0. ? juce::String("Pitch")
            : juce::String("Pitch ") + (semitones > 0. ? "+" : "") + decimalText(semitones, 3));
    }

    void editPartPitch()
    {
        using namespace juce;
        auto* dialog = new AlertWindow("Set part pitch", "Enter semitones from the original. A value of 0.25 raises it by 25 cents.",
                                      MessageBoxIconType::NoIcon, this);
        dialog->addTextEditor("shift", decimalText(partPitchSemitones, 3), "Shift in semitones");
        dialog->addButton("Apply pitch", 1, KeyPress(KeyPress::returnKey));
        dialog->addButton("Cancel", 0, KeyPress(KeyPress::escapeKey));
        dialog->enterModalState(true, ModalCallbackFunction::create(
            [safe = SafePointer<TakeExcerptEditor>(this), dialog = SafePointer<AlertWindow>(dialog)](int action) {
                if (!safe || !dialog || !action || !safe->isShowing()) return;
                auto value = dialog->getTextEditorContents("shift").trim();
                if (value.startsWithChar('+')) value = value.substring(1);
                if (auto pitch = parseDecimal(value)) safe->setPartPitch(*pitch);
                else safe->note("Enter a pitch shift in semitones, such as -2 or +0.25.");
            }), true);
        dialog->getTextEditor("shift")->grabKeyboardFocus();
        dialog->getTextEditor("shift")->selectAll();
    }

    void measurePartPitch(const lyria::Take& take)
    {
        using namespace juce;
        stopPreview();
        const auto cancel = std::make_shared<std::atomic<bool>>(false);
        partScan = cancel;
        refreshPartControls();
        note("Measuring the pitch of the selected original audio.");
        if (!Thread::launch([safe = SafePointer<TakeExcerptEditor>(this), project = song.folder, take,
                             excerpt = lyria::TakeExcerpt{snapshot, selected}, cancel] {
            lyria::PartTuningReview measured;
            auto result = Result::ok();
            try { result = lyria::reviewInstrumentPartTuning(project, take, excerpt, measured, [cancel] { return cancel->load(); }); }
            catch (const std::exception&) { result = Result::fail("Could not measure the source pitch."); }
            MessageManager::callAsync([safe, cancel, result, measured] {
                if (!safe || cancel->load() || safe->partScan != cancel) return;
                safe->partScan.reset();
                safe->refreshPartControls();
                if (!safe->isShowing()) return;
                if (result.failed()) safe->note(result.getErrorMessage());
                else safe->showMeasuredPitch(measured);
            });
        }))
        {
            partScan.reset();
            refreshPartControls();
            note("Could not start the pitch measurement.");
        }
    }

    void showMeasuredPitch(const lyria::PartTuningReview& measured)
    {
        using namespace juce;
        const auto cents = measured.centsFromNearest;
        const auto description = MidiMessage::getMidiNoteName(measured.midiNote, true, true, 4) + " / " +
            (cents >= 0. ? "+" : "") + String(cents, 1) + " cents / " + String(measured.frequencyHz, 2) + " Hz";
        const auto target = jlimit(0, 127, roundToInt(measured.midiNote + cents / 100. + partPitchSemitones));
        auto* dialog = new AlertWindow("Measured source pitch", description,
                                      MessageBoxIconType::NoIcon, this);
        dialog->addTextEditor("target", MidiMessage::getMidiNoteName(target, true, true, 4), "Target note, e.g. F#1");
        dialog->addButton("Tune to note", 1, KeyPress(KeyPress::returnKey));
        dialog->addButton("Close", 0, KeyPress(KeyPress::escapeKey));
        dialog->enterModalState(true, ModalCallbackFunction::create(
            [safe = SafePointer<TakeExcerptEditor>(this), dialog = SafePointer<AlertWindow>(dialog), measured](int action) {
                if (!safe || !dialog || !action || !safe->isShowing()) return;
                if (const auto pitch = parseMidiNoteName(dialog->getTextEditorContents("target")))
                    safe->setPartPitch(*pitch - measured.midiNote - measured.centsFromNearest / 100.);
                else safe->note("Enter a note with an octave, such as F#1 or Eb2.");
            }), true);
        dialog->getTextEditor("target")->grabKeyboardFocus();
        dialog->getTextEditor("target")->selectAll();
    }

    double projectedPartBeat(Frame frame, const ConductorMap& map) const
    {
        lyria::TakeFitAnchor left{selected.getStart(), partTarget->timing.startBeat};
        lyria::TakeFitAnchor right{selected.getEnd(), partTarget->timing.endBeat};
        for (const auto& mark : partAnchors)
        {
            if (mark.sourceFrame > frame) { right = mark; break; }
            left = mark;
        }
        const double fraction = double(frame - left.sourceFrame) / double(right.sourceFrame - left.sourceFrame);
        const double estimated = map.beatAfterSeconds(left.projectBeat,
            fraction * map.secondsBetween(left.projectBeat, right.projectBeat));
        const double snapped = timeline::snap(song, estimated, false, map);
        return snapped > left.projectBeat && snapped < right.projectBeat ? snapped : estimated;
    }

    void displayPartAnchors()
    {
        const ConductorMap map(song);
        std::vector<Waveform::FitMark> marks;
        for (const auto& anchor : partAnchors)
            marks.push_back({anchor.sourceFrame, timeline::musicalPosition(anchor.projectBeat, map)});
        waveform.setFitMarks(std::move(marks));
    }

    void editPartAnchor(Frame frame, int clickedIndex)
    {
        using namespace juce;
        if (!partTarget || partPending || partScan || !applyFields()) return;
        if (frame <= selected.getStart() || frame >= selected.getEnd())
        {
            note("Choose a source hit between In and Out. The ends already map to the project range.");
            return;
        }
        const auto previous = std::find_if(partAnchors.begin(), partAnchors.end(), [=](const auto& mark) {
            return mark.sourceFrame == frame;
        });
        const bool existing = previous != partAnchors.end();
        if (clickedIndex >= 0 && !existing) return;
        if (!existing && partAnchors.size() >= lyria::maxTakeFitAnchors)
        {
            note("Remove a beat anchor before adding another.");
            return;
        }
        stopPreview();
        const ConductorMap map(song);
        const auto suggested = existing ? previous->projectBeat : projectedPartBeat(frame, map);
        auto* dialog = new AlertWindow(existing ? "Edit beat anchor" : "Map source hit", "Enter the project position as bar.beat.tick.",
                                      MessageBoxIconType::NoIcon, this);
        dialog->addTextEditor("source", decimalText(frame / snapshot.sampleRate, 8), "Source seconds");
        dialog->addTextEditor("project", timeline::musicalPosition(suggested, map), "Project position");
        dialog->addButton(existing ? "Update anchor" : "Add anchor", 1, KeyPress(KeyPress::returnKey));
        if (existing) dialog->addButton("Remove anchor", 2);
        dialog->addButton("Cancel", 0, KeyPress(KeyPress::escapeKey));
        dialog->enterModalState(true, ModalCallbackFunction::create(
            [safe = SafePointer<TakeExcerptEditor>(this), dialog = SafePointer<AlertWindow>(dialog),
             range = selected, frame, existing](int action) {
                if (safe && dialog && action && safe->selected == range && !safe->partPending && !safe->partScan)
                    safe->applyPartAnchor(*dialog, frame, existing, action == 2);
            }), true);
        dialog->getTextEditor("project")->grabKeyboardFocus();
        dialog->getTextEditor("project")->selectAll();
    }

    void applyPartAnchor(const juce::AlertWindow& dialog, Frame oldFrame, bool existing, bool remove)
    {
        auto next = partAnchors;
        if (existing)
            next.erase(std::remove_if(next.begin(), next.end(), [=](const auto& mark) { return mark.sourceFrame == oldFrame; }), next.end());
        const ConductorMap map(song);
        if (!remove)
        {
            const auto source = parseTime(dialog.getTextEditorContents("source"));
            const auto beat = timeline::parseMusicalPosition(dialog.getTextEditorContents("project"), map);
            if (!source || !beat) { note("Enter valid source seconds and a project position such as 4.2.000."); return; }
            next.push_back({*source, *beat});
            std::sort(next.begin(), next.end(), [](const auto& a, const auto& b) { return a.sourceFrame < b.sourceFrame; });
            const auto& timing = partTarget->timing;
            const auto result = lyria::validateTakeFitAnchors(song, {timing.startBeat, timing.endBeat}, {snapshot, selected, next});
            if (result.failed()) { note(result.getErrorMessage()); return; }
        }
        if (next == partAnchors) return;
        cancelPartComparison();
        partAnchors = std::move(next);
        partAnchorUndo.reset();
        displayPartAnchors();
        showSelection();
    }
    void clearPartPulse()
    {
        partPulseReview.reset();
        if (!pulseSummary.isVisible()) return;
        waveform.setAttackMarkers({});
        pulseSummary.setVisible(false);
        refreshPartControls();
        resized();
    }
    void suggestPartAnchors()
    {
        using namespace juce;
        if (!partTarget || partPending || partScan || !applyFields() || !partPulseReview) return;
        stopPreview();
        std::vector<GrooveTemplate> patterns{groove::swing(1., 50.f), groove::swing(.5, 50.f), groove::swing(.25, 50.f)};
        StringArray names{"Straight quarters", "Straight eighths", "Straight sixteenths"};
        for (const auto& pattern : song.grooves)
            if (groove::valid(pattern)) { patterns.push_back(pattern); names.add(pattern.name); }
        const auto midiClip = readPartClipRange ? readPartClipRange() : std::nullopt;
        const juce::Range<double> beats{partTarget->timing.startBeat, partTarget->timing.endBeat};
        auto onsets = midiClip ? lyria::partFitMidiOnsets(song, *midiClip, beats) : std::vector<double>{};
        if (!onsets.empty()) names.add("Selected MIDI clip");
        auto* dialog = new AlertWindow("Suggest beat anchors", "Match nearby attacks. Existing anchors and clip ends stay fixed.",
                                        MessageBoxIconType::NoIcon, this);
        dialog->addComboBox("timing", names, "Timing");
        dialog->getComboBoxComponent("timing")->setSelectedId(2, dontSendNotification);
        dialog->addTextEditor("strength", "65", "Strength (%)");
        dialog->addButton("Add to review", 1, KeyPress(KeyPress::returnKey));
        dialog->addButton("Cancel", 0, KeyPress(KeyPress::escapeKey));
        dialog->enterModalState(true, ModalCallbackFunction::create(
            [safe = SafePointer<TakeExcerptEditor>(this), form = SafePointer<AlertWindow>(dialog),
             range = selected, existing = partAnchors, patterns = std::move(patterns), beats,
             midiClip, onsets = std::move(onsets)](int accepted) {
                if (!accepted || !safe || !form || !safe->isShowing() || !safe->partPulseReview || safe->partScan ||
                    safe->partPending || safe->enteredSourceRange() != range || safe->partAnchors != existing) return;
                const auto id = form->getComboBoxComponent("timing")->getSelectedId() - 1;
                const auto strength = parseDecimal(form->getTextEditorContents("strength"));
                const bool useMidi = !onsets.empty() && id == int(patterns.size());
                if (!strength || (!useMidi && !isPositiveAndBelow(id, int(patterns.size()))) || *strength <= 0. || *strength > 100.)
                {
                    safe->note("Choose a timing pattern and strength above zero and up to 100%.");
                    return;
                }
                const auto& target = *safe->partTarget;
                lyria::InstrumentPartTarget live;
                if (lyria::refreshInstrumentPartFitTarget(safe->song, target, live).failed() || !(live == target) ||
                    beats != Range<double>(live.timing.startBeat, live.timing.endBeat))
                {
                    safe->note("The destination changed. Open the part review again.");
                    return;
                }
                if (useMidi && (!midiClip || lyria::partFitMidiOnsets(safe->song, *midiClip, beats) != onsets))
                {
                    safe->note("The MIDI timing changed. Open Suggest anchors again.");
                    return;
                }
                lyria::PartAnchorSuggestion proposal;
                const auto excerpt = safe->reviewedPart();
                auto result = useMidi ? lyria::suggestPartFitAnchors(safe->song, beats, excerpt, *safe->partPulseReview,
                                                                      onsets, *strength / 100., proposal)
                                      : lyria::suggestPartFitAnchors(safe->song, beats, excerpt, *safe->partPulseReview,
                                                                      patterns[size_t(id)], *strength / 100., proposal);
                if (result.failed()) { safe->note(result.getErrorMessage()); return; }
                safe->cancelPartComparison();
                safe->partAnchorUndo = safe->partAnchors;
                safe->partAnchors = std::move(proposal.anchors);
                safe->displayPartAnchors();
                safe->refreshPartControls();
                safe->note(String(proposal.added) + (proposal.added == 1 ? " suggested anchor" : " suggested anchors") +
                           " / Largest move " + String(proposal.largestMoveMs, 1) + " ms. Compare in mix to listen.");
            }), true);
    }
    void findPartPulse(const lyria::Take& take)
    {
        using namespace juce;
        if (!partTarget || partScan || partPending || !applyFields()) return;
        stopPreview();
        clearPartPulse();
        const auto cancel = std::make_shared<std::atomic<bool>>(false);
        partScan = cancel;
        refreshPartControls();
        pulseSummary.setText("Measuring source attacks and pulse spacing...", dontSendNotification);
        pulseSummary.setVisible(true);
        resized();
        if (!Thread::launch([safe = SafePointer<TakeExcerptEditor>(this), project = song.folder,
                             take, excerpt = lyria::TakeExcerpt{snapshot, selected}, cancel] {
            lyria::PartPulseReview review;
            auto scanned = Result::ok();
            try { scanned = lyria::reviewInstrumentPartPulse(project, take, excerpt, review, [cancel] { return cancel->load(); }); }
            catch (const std::exception&) { scanned = Result::fail("Could not measure the selected source pulse."); }
            MessageManager::callAsync([safe, cancel, review = std::move(review), scanned]() mutable {
                if (!safe || cancel->load() || safe->partScan != cancel) return;
                safe->partScan.reset();
                safe->refreshPartControls();
                if (!safe->isShowing()) return;
                if (scanned.failed())
                {
                    safe->pulseSummary.setText(scanned.getErrorMessage(), dontSendNotification);
                    return;
                }
                safe->waveform.setAttackMarkers(review.attacks);
                String label;
                if (review.changes)
                    label = "Changing source pulse: " + String(review.earlyPulse, 1) + "/min early, " +
                            String(review.latePulse, 1) + "/min late";
                else if (review.pulsesPerMinute > 0.)
                    label = "Source pulse ~ " + String(review.pulsesPerMinute, 1) + "/min (may be a subdivision)";
                else label = "No single source pulse measured";
                safe->pulseSummary.setText(label + " / " + String(review.detected) + " strong attacks", dontSendNotification);
                safe->partPulseReview = std::move(review);
                safe->refreshPartControls();
            });
        }))
        {
            partScan.reset();
            refreshPartControls();
            pulseSummary.setText("Could not start the source pulse scan.", dontSendNotification);
        }
    }
    void showPartAlternates()
    {
        using namespace juce;
        if (!partAlternates || partPending || partComparing || partScan) return;
        const auto held = partAlternates->heldLabel();
        PopupMenu menu;
        if (held.isNotEmpty()) menu.addSectionHeader("A: " + held);
        menu.addItem(1, "Hold this reviewed range as A");
        menu.addItem(2, "Compare held A with this range", held.isNotEmpty());
        menu.addItem(3, "Clear held A", held.isNotEmpty());
        if (partAlternates->saveDraft)
        {
            menu.addSeparator();
            menu.addItem(4, String::fromUTF8(u8"Save fit draft…"), partDestinationReady());
        }
        menu.showMenuAsync(PopupMenu::Options().withTargetComponent(&partPair),
            [safe = SafePointer<TakeExcerptEditor>(this)](int action) {
                if (safe) safe->usePartAlternateAction(action);
            });
    }
    void usePartAlternateAction(int action)
    {
        if (!partAlternates || !isShowing() || partPending || partComparing || partScan) return;
        if (action == 4)
        {
            if (partAlternates->saveDraft && partDestinationReady() && applyFields())
            {
                stopPreview();
                partAlternates->saveDraft(reviewedPart(), partDestinationTrack());
            }
            return;
        }
        if (action == 2) { comparePartInMix(true); return; }
        if (action == 3)
        {
            partAlternates->clear();
            note("Held A cleared.");
        }
        else if (action == 1 && applyFields())
        {
            partAlternates->hold(reviewedPart());
            note("Held as A. Review the next range, then compare.");
        }
    }
    void comparePartInMix(bool withHeld = false)
    {
        using namespace juce;
        const auto& operation = withHeld && partAlternates ? partAlternates->compare : comparePart;
        if (!operation || partComparing || partPending || partScan || !partDestinationReady() || !applyFields()) return;
        stopPreview();
        partComparing = true;
        const auto surroundingBars = partContext.getToggleState();
        comparedPartLevel = enteredPartLevel();
        comparedPartFades = selectedFadeControls();
        refreshPartControls();
        note(withHeld ? "Printing both reviewed parts in the mix..." : "Printing the current mix and reviewed part...");
        auto current = [safe = SafePointer<TakeExcerptEditor>(this), revision = ++partComparisonRevision,
                        range = selected, level = comparedPartLevel, fades = comparedPartFades, surroundingBars] {
            return safe && safe->isShowing() && safe->partComparisonRevision == revision &&
                   safe->selected == range && safe->enteredSourceRange() == range && safe->enteredPartLevel() == level &&
                   safe->selectedFadeControls() == fades && safe->partContext.getToggleState() == surroundingBars;
        };
        auto done = [safe = SafePointer<TakeExcerptEditor>(this), current](String issue) {
            if (!current()) return;
            safe->partComparing = false;
            safe->refreshPartControls();
            safe->note(issue.isEmpty() ? "Reference is ready. Listen to A and B before placing the part." : issue);
        };
        if (auto result = operation(reviewedPart(), current, done, surroundingBars); result.failed())
            done(result.getErrorMessage());
    }
    void findPartEdges(const lyria::Take& take)
    {
        using namespace juce;
        if (!partTarget || partScan || partPending) return;
        stopPreview();
        cancelPartComparison();
        const auto cancel = std::make_shared<std::atomic<bool>>(false);
        partScan = cancel;
        refreshPartControls();
        note("Checking the original audio for clear edge silence...");
        const auto launched = Thread::launch([safe = SafePointer<TakeExcerptEditor>(this), project = song.folder,
                                              take, source = snapshot, cancel] {
            Frames trimmed;
            auto result = lyria::suggestInstrumentPartRange(project, take, source, trimmed, [cancel] { return cancel->load(); });
            MessageManager::callAsync([safe, cancel, trimmed, result] {
                if (!safe || cancel->load() || safe->partScan != cancel) return;
                safe->partScan.reset();
                safe->refreshPartControls();
                if (!safe->isShowing()) return;
                if (result.failed()) safe->note(result.getErrorMessage());
                else safe->setSelection(trimmed);
            });
        });
        if (!launched)
        {
            partScan.reset();
            refreshPartControls();
            note("Could not start the edge scan.");
        }
    }
    void findAttacks()
    {
        using namespace juce;
        if (!cueTarget || cuePending || !applyFields()) return;
        stopPreview();
        setCuePending(true);
        note(juce::String::fromUTF8(u8"Scanning the original audio near the shared boundaries…"));
        auto cancel = std::make_shared<std::atomic<bool>>(false);
        attackScan = cancel;
        if (!Thread::launch([safe = SafePointer<TakeExcerptEditor>(this), cancel, project = song.folder,
                             review = cueTarget->review, cue = activeCue] () mutable {
            std::vector<lyria::CueAttackSuggestion> suggestions;
            auto result = Result::ok();
            try { result = lyria::suggestCueAttacks(project, review, cue, suggestions, [cancel]{ return cancel->load(); }); }
            catch (const std::exception&) { result = Result::fail("Could not scan the reviewed cue audio."); }
            MessageManager::callAsync([safe, cancel, cue, boundaries = std::move(review.boundaries),
                                       suggestions = std::move(suggestions), result]() mutable {
                if (!safe || cancel->load() || safe->attackScan != cancel) return;
                safe->attackScan.reset();
                safe->setCuePending(false);
                if (!safe->isShowing()) return;
                if (result.failed()) { safe->note(result.getErrorMessage()); return; }
                if (safe->activeCue != cue || safe->cueTarget->review.boundaries != boundaries) return;
                safe->showAttackSuggestions(cue, std::move(boundaries), std::move(suggestions));
            });
        }))
        {
            cancelAttackScan();
            note("Could not start the source attack scan.");
        }
    }
    void showAttackSuggestions(size_t cue, std::vector<Frame> boundaries,
                               std::vector<lyria::CueAttackSuggestion> suggestions)
    {
        using namespace juce;
        if (suggestions.empty()) { note("No clear nearby attack to move a shared boundary."); return; }
        PopupMenu menu;
        menu.addSectionHeader("Detected source attacks");
        std::vector<Frame> markers;
        for (size_t i = 0; i < suggestions.size(); ++i)
        {
            const auto& suggestion = suggestions[i];
            const auto shiftMs = double(suggestion.attackFrame - suggestion.originalFrame) * 1000. / snapshot.sampleRate;
            auto direction = suggestion.boundary == cue ? "Source in to " : "Source out to ";
            auto position = decimalText(suggestion.attackFrame / snapshot.sampleRate, 6);
            auto shift = (shiftMs > 0. ? "+" : "") + String(shiftMs, 1) + " ms";
            menu.addItem(int(i + 1), direction + position + " s  (" + shift + ")");
            markers.push_back(suggestion.attackFrame);
        }
        waveform.setAttackMarkers(std::move(markers));
        note("Choose an attack to move the draft boundary, then audition the cue.");
        menu.showMenuAsync(PopupMenu::Options().withTargetComponent(&attackSearch),
                           [safe = SafePointer<TakeExcerptEditor>(this), cue, boundaries = std::move(boundaries),
                            suggestions = std::move(suggestions)](int choice) mutable {
            if (!safe) return;
            safe->waveform.setAttackMarkers({});
            if (!safe->isShowing() || safe->cuePending || !isPositiveAndBelow(choice - 1, int(suggestions.size())) ||
                safe->activeCue != cue || !safe->applyFields() || safe->cueTarget->review.boundaries != boundaries)
                return;
            const auto& accepted = suggestions[size_t(choice - 1)];
            boundaries[accepted.boundary] = accepted.attackFrame;
            if (safe->updateCueBoundaries({boundaries[cue], boundaries[cue + 1]}))
                safe->note("Draft boundary moved to source frame " + String(accepted.attackFrame) + ". Audition before fitting.");
        });
    }
    void auditionCueInMix(int cue)
    {
        if (!cueTarget || !cueTarget->auditionMix || cuePending || !applyFields() ||
            !prepareCueOperation(cue < 0 ? juce::String::fromUTF8(u8"Printing a temporary full-fit preview…")
                                         : juce::String::fromUTF8(u8"Printing this cue in the mix…"))) return;
        auto result = cueTarget->auditionMix(cueTarget->review, cueTarget->review.boundaries, cue);
        if (result.failed()) placementFinished(result.getErrorMessage());
    }
    void compareCue()
    {
        if (!cueTarget || cuePending || !cueTarget->compare) return;
        juce::PopupMenu menu;
        menu.addSectionHeader("Track with effects");
        menu.addItem(1, "Selected cue");
        menu.addItem(2, "Entire fit");
        menu.addSectionHeader("Full mix");
        menu.addItem(3, "Selected cue");
        menu.addItem(4, "Entire fit");
        if (cueTarget->auditionMix)
        {
            menu.addSeparator();
            menu.addItem(6, "Preview full fit in mix");
        }
        if (cueTarget->savedComparisons)
        {
            menu.addSeparator();
            menu.addItem(5, "Saved comparisons...");
        }
        menu.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(&compare),
                           [safe = SafePointer<TakeExcerptEditor>(this)](int choice) {
            if (!safe || choice <= 0 || safe->cuePending) return;
            if (choice == 6) { safe->auditionCueInMix(-1); return; }
            if (choice == 5)
            {
                if (safe->cueTarget->savedComparisons) safe->cueTarget->savedComparisons(safe->compare);
                return;
            }
            if (!safe->applyFields()) return;
            safe->stopPreview();
            const auto cue = choice % 2 == 1 ? int(safe->activeCue) : -1;
            safe->setCuePending(true);
            safe->note(juce::String::fromUTF8(u8"Printing the current fit and draft for level-matched comparison…"));
            const auto result = safe->cueTarget->compare(safe->cueTarget->review, safe->cueTarget->review.boundaries,
                                                         cue, choice > 2);
            if (safe && result.failed()) safe->placementFinished(result.getErrorMessage());
        });
    }
    void placeSelection(bool selectedCue = false)
    {
        if (partTarget && (partPending || partScan)) return;
        if (variationPending) return;
        if (!applyFields()) return;
        if (timelineTarget)
        {
            if (timelineComparing) return;
            const auto track = selectedTarget();
            const auto start = timelineStart();
            if (!track) { note("Choose an audio track for this excerpt."); return; }
            if (!start) { note("Enter a valid start in bars, beats and ticks."); return; }
            stopPreview();
            const auto result = timelineTarget->place({snapshot, selected}, *start, *track);
            note(result.wasOk() ? "Placed the excerpt at original speed." : result.getErrorMessage());
            return;
        }
        if (variationTarget)
        {
            const auto destination = enteredFittedRange();
            if (!destination) { showSelection(); return; }
            stopPreview();
            ++variationComparisonRevision;
            const auto result = variationTarget->place({snapshot, selected}, *destination);
            setVariationPending(result.wasOk());
            note(result.wasOk() ? "Preparing the variation at the original range..." : result.getErrorMessage());
            return;
        }
        if (partTarget)
        {
            if (!partDestinationReady()) { note("Choose a destination audio track."); return; }
            stopPreview();
            cancelPartComparison();
            const auto result = commit(reviewedPart(), {});
            if (result.wasOk()) partPending = true;
            refreshPartControls();
            note(result.wasOk() ? "Preparing the reviewed instrument part..." : result.getErrorMessage());
            return;
        }
        if (triggerTarget)
        {
            if (!triggerTarget->review) return;
            stopPreview();
            const auto result = triggerTarget->review({snapshot, selected}, triggerTarget->startBeat);
            note(result.wasOk() ? juce::String(triggerTarget->pitched ? "Review the detected pitches before creating MIDI."
                                                                     : "Review the detected hits before creating MIDI notes.")
                               : result.getErrorMessage());
            return;
        }
        if (grooveTarget)
        {
            stopPreview();
            const auto result = grooveTarget->review({snapshot, selected}, grooveTarget->grid);
            note(result.wasOk() ? "Review the attacks in Beat Map, then save the groove." : result.getErrorMessage());
            return;
        }
        if (cueTarget)
        {
            if (cuePending) return;
            stopPreview();
            const auto result = selectedCue
                ? cueTarget->placeCue(cueTarget->review, cueTarget->review.boundaries, int(activeCue))
                : cueTarget->place(cueTarget->review, cueTarget->review.boundaries);
            if (result.wasOk()) setCuePending(true);
            note(result.wasOk() ? selectedCue ? juce::String::fromUTF8(u8"Preparing the selected cue…") : juce::String::fromUTF8(u8"Preparing the reviewed timing and pitch…")
                                : result.getErrorMessage());
            return;
        }
        if (clipTarget)
        {
            if (isFitting())
            {
                const auto destination = enteredFittedRange();
                if (!destination) { showSelection(); return; }
                stopPreview();
                const auto result = clipTarget->fit({snapshot, selected}, *destination);
                if (clipTarget->compare && result.wasOk()) setVariationPending(true);
                note(result.wasOk() ? "Preparing a fitted take..." : result.getErrorMessage());
                return;
            }
            const auto offset = parseDecimal(clipOffset.getText());
            if (!offset || *offset < 0.) { note("Enter a nonnegative beat offset inside the clip."); return; }
            stopPreview();
            const auto result = clipTarget->add({snapshot, selected}, *offset);
            note(result.wasOk() ? "Take lanes opened. Select the range you want to use." : result.getErrorMessage());
            return;
        }
        const auto section = selectedTarget();
        if (!section) { note("Choose a destination section or loop."); return; }
        stopPreview();
        const auto result = commit({snapshot, selected}, *section);
        note(result.wasOk() ? "Preparing fitted excerpt..." : result.getErrorMessage());
    }
    void configureTime(juce::TextEditor& field, const juce::String& label)
    {
        field.setTitle(label);
        field.setFont(brand::font(14));
        field.setInputRestrictions(21, "0123456789.-");
        field.onReturnKey = [this] { applyFields(); };
    }
    static juce::String decimalText(double value, int digits)
    {
        return juce::String(value, digits).trimCharactersAtEnd("0").trimCharactersAtEnd(".");
    }
    void updateFields()
    {
        in.setText(decimalText(selected.getStart() / snapshot.sampleRate, 6), false);
        out.setText(decimalText(selected.getEnd() / snapshot.sampleRate, 6), false);
    }
    static std::optional<double> parseDecimal(const juce::String& raw)
    {
        const auto text = raw.trim();
        const auto digits = text.startsWithChar('-') ? text.substring(1) : text;
        if (!digits.containsAnyOf("0123456789") || !digits.containsOnly("0123456789.") ||
            digits.indexOfChar('.') != digits.lastIndexOfChar('.')) return {};
        const auto value = text.getDoubleValue();
        return std::isfinite(value) ? std::optional<double>{value} : std::nullopt;
    }
    std::optional<Frame> parseTime(const juce::String& raw) const
    {
        const auto value = parseDecimal(raw);
        if (!value) return {};
        const auto frame = *value * snapshot.sampleRate;
        if (!std::isfinite(frame) || frame < 0. || frame >= double(snapshot.frames) + .5) return {};
        return Frame(std::llround(frame));
    }
    std::optional<Frames> enteredSourceRange() const
    {
        const auto a = parseTime(in.getText()), b = parseTime(out.getText());
        if (!a || !b || *b <= *a) return {};
        return Frames{*a, *b};
    }
    bool applyFields()
    {
        if (partTarget && !enteredPartLevel())
        {
            note("Enter a clip level from -96 to +24 dB.");
            return false;
        }
        const auto range = enteredSourceRange();
        if (!range)
        {
            note("Enter a start and a later end within the source audio.");
            return false;
        }
        const auto edit = *range;
        if (cueTarget)
        {
            if (!updateCueBoundaries(edit)) return false;
            cueTarget->review.pitchSemitones = juce::roundToInt(transpose.getValue());
            syncCueDestination();
            syncCueFades();
            return true;
        }
        if (edit != selected) cue.setSelectedId(0, juce::dontSendNotification);
        setSelection(edit);
        return true;
    }
    bool updateCueBoundaries(Frames edit)
    {
        if (cuePending) return false;
        auto& boundaries = cueTarget->review.boundaries;
        if ((activeCue > 0 && edit.getStart() <= boundaries[activeCue - 1]) ||
            (activeCue + 2 < boundaries.size() && edit.getEnd() >= boundaries[activeCue + 2]))
        {
            note("Keep a nonempty source range for each neighboring section.");
            return false;
        }
        boundaries[activeCue] = edit.getStart();
        boundaries[activeCue + 1] = edit.getEnd();
        waveform.setCueBoundaries(boundaries);
        setSelection(edit);
        return true;
    }
    void selectSectionCue(size_t index)
    {
        activeCue = index;
        cue.setSelectedId(int(index + 1), juce::dontSendNotification);
        const auto& review = cueTarget->review;
        const auto beats = review.sections[index].beats;
        if (cueFadeIn.isVisible())
        {
            const auto edge = index < review.cueEdgeFades.size() ? review.cueEdgeFades[index] : lyria::CueEdgeFades{};
            selectFadeControls(edge);
        }
        clipLabel.setText("Project beats " + decimalText(beats.getStart(), 5) + juce::String::fromUTF8(u8"–") + decimalText(beats.getEnd(), 5),
                          juce::dontSendNotification);
        waveform.setCueBoundaries(review.boundaries);
        setSelection({review.boundaries[index], review.boundaries[index + 1]});
    }
    void setCuePending(bool pending)
    {
        cuePending = pending;
        for (juce::Component* c : std::initializer_list<juce::Component*>{&cue, &waveform, &in, &out, &fit, &preview,
                                                                         &compare, &otherTake, &attackSearch, &inMix,
                                                                         &transpose, &clipTrim, &saveDraft, &placeCue,
                                                                         &cueOutput, &cueFadeIn, &cueFadeOut, &separateCueClips})
            c->setEnabled(!pending);
    }
    void setSelection(Frames frames)
    {
        if (frames != selected)
        {
            partAnchorUndo.reset();
            stopPreview();
            cancelPartComparison();
            clearPartPulse();
            if (partTarget && !partAnchors.empty())
            {
                partAnchors.erase(std::remove_if(partAnchors.begin(), partAnchors.end(), [&](const auto& anchor) {
                    return anchor.sourceFrame <= frames.getStart() || anchor.sourceFrame >= frames.getEnd();
                }), partAnchors.end());
                displayPartAnchors();
            }
        }
        selected = frames;
        waveform.setSelection(selected);
        updateFields();
        showSelection();
    }
    void chooseCue(const lyria::ArrangementCue& saved)
    {
        if (auto range = lyria::cueSourceFrames(saved, snapshot); !range.isEmpty())
        {
            const bool limited = grooveTarget && range.getLength() > grooveTarget->grid.maxFrames;
            if (limited) range.setLength(grooveTarget->grid.maxFrames);
            if (!timelineTarget)
            {
                const int index = targetIds.indexOf(saved.sectionId);
                if (index >= 0) target.setSelectedId(index + 1, juce::dontSendNotification);
            }
            setSelection(range);
            if (limited) note("Showing the start of this cue within the capture limit. Adjust the source in and out.");
        }
    }
    std::optional<juce::String> selectedTarget() const
    {
        const int index = target.getSelectedId() - 1;
        return juce::isPositiveAndBelow(index, targetIds.size()) ? std::optional<juce::String>{targetIds[index]}
                                                                : std::nullopt;
    }
    void updateTargets(const std::optional<juce::String>& selectedId)
    {
        juce::StringArray ids{juce::String{}}, names{timelineTarget ? "New audio track" : "Current loop"};
        if (timelineTarget)
        {
            for (size_t i = 0; i < song.tracks.size(); ++i)
            {
                const auto& track = song.tracks[i];
                if (track.type != "audio" || track.freeze) continue;
                ids.add(track.id);
                names.add(juce::String(i + 1) + ". " + track.name + (track.mute ? " (muted)" : ""));
            }
        }
        else for (const auto& section : song.sections)
        {
            ids.add(section.id);
            names.add(section.name);
        }
        if (targetIds == ids && targetNames == names) return;
        targetIds = std::move(ids);
        targetNames = std::move(names);
        target.clear(juce::dontSendNotification);
        for (int i = 0; i < targetNames.size(); ++i) target.addItem(targetNames[i], i + 1);
        const int index = selectedId ? targetIds.indexOf(*selectedId) : -1;
        target.setSelectedId(index >= 0 ? index + 1 : 0, juce::dontSendNotification);
        target.setTextWhenNothingSelected("Choose destination");
        showSelection();
    }
    std::optional<double> timelineStart() const
    {
        const auto text = clipOffset.getText().trim();
        if (text == timelineStartText) return timelineTarget->startBeat;
        return timeline::parseMusicalPosition(text, ConductorMap(song));
    }
    void showSelection()
    {
        if (timelineTarget)
        {
            const auto start = timelineStart();
            const auto track = selectedTarget();
            const bool ready = !timelineComparing && !selected.isEmpty() && bool(track) && start.has_value();
            fit.setEnabled(ready);
            partMix.setEnabled(ready && bool(timelineTarget->compare));
            if (timelineComparing) return;
            if (!track) note("Choose an available audio track for this excerpt.");
            else note(start ? juce::String(selected.getLength() / snapshot.sampleRate, 3) + " s at original speed"
                            : "Enter a valid start in bars, beats and ticks.");
            return;
        }
        if (variationTarget || isFitting())
        {
            const auto range = enteredFittedRange();
            const auto valid = !variationPending && !selected.isEmpty() && range.has_value();
            fit.setEnabled(valid);
            partMix.setEnabled(valid);
            if (!variationPending)
                note(!range ? juce::String("Choose Clip In and Out inside the original clip.")
                            : juce::String(selected.getLength() / snapshot.sampleRate, 3) + " s selected / " +
                                  juce::String(range->getLength(), 3) + " beats in the fit.");
            return;
        }
        if (triggerTarget)
        {
            fit.setEnabled(bool(triggerTarget->review) && !selected.isEmpty());
            note(juce::String(selected.getLength() / snapshot.sampleRate, 3) +
                 " s selected. Source In starts at the displayed project position.");
            return;
        }
        if (partTarget)
        {
            refreshPartControls();
            const double seconds = selected.getLength() / snapshot.sampleRate;
            if (seconds > 0.)
                note(juce::String(seconds, 3) + " s selected / Fit length " +
                     juce::String(100. * partTarget->timing.seconds / seconds, 1) + "% of source" +
                     (partAnchors.empty() ? juce::String{} : " / " + juce::String(int(partAnchors.size())) +
                         (partAnchors.size() == 1 ? " beat anchor" : " beat anchors")));
            return;
        }
        if (grooveTarget)
        {
            const auto fits = !selected.isEmpty() && selected.getLength() <= grooveTarget->grid.maxFrames;
            fit.setEnabled(!selected.isEmpty());
            note(fits ? "Source In maps to the displayed downbeat at the take's original speed."
                      : "Choose a source range of up to " + juce::String(grooveTarget->grid.bars) + " project bars.");
            return;
        }
        if (cueTarget)
        {
            fit.setEnabled(!cuePending);
            if (cueTarget->review.alternateSourceSHA256.isNotEmpty())
                note(cueTarget->review.replaceSingleCue
                    ? "Listen in mix, then use Replace this cue to apply the alternate."
                    : "Review or compare this alternate, then Apply take to switch the placed clip.");
            else if (cueTarget->review.revision)
                note("Edit shared boundaries and refit this clip in its existing destination.");
            else if (cueTarget->review.embeddedCueCount >= 0)
            {
                const auto matched = cueTarget->review.embeddedCueCount;
                note(matched == 0 ? "Starting boundaries follow section lengths. Listen and adjust the timing."
                    : juce::String(matched) + (matched == 1 ? " WAV cue matched. " : " WAV cues matched. ") +
                      "Listen and adjust the shared boundaries.");
            }
            else if (cueTarget->review.scaledSuggestions)
                note("Shorter take. Suggested times were scaled. Audition and edit the shared boundaries.");
            else note("Audition each cue and edit its source times. Adjacent cues share a boundary.");
            return;
        }
        fit.setEnabled(clipTarget.has_value() || target.getSelectedId() > 0);
        note(juce::String(selected.getLength() / snapshot.sampleRate, 3) + " s of original audio selected");
    }
    void audition()
    {
        if (auditioning) { stopPreview(); return; }
        if (!applyFields()) return;
        if (beginAudition && !beginAudition())
        {
            note("Finish recording before auditioning the excerpt.");
            return;
        }
        const double start = selected.getStart() / snapshot.sampleRate;
        const double end = selected.getEnd() / snapshot.sampleRate;
        if (auto result = player.start(report, {start, end, start, false}, true); result.failed())
        {
            note(result.getErrorMessage());
            return;
        }
        auditioning = true;
        preview.setButtonText("Stop");
        preview.glyph = ui::Icon::stop;
    }
    struct CueDestination
    {
        juce::String outputId, trackId, label;
        bool available = true;
        bool operator==(const CueDestination& other) const
        {
            return outputId == other.outputId && trackId == other.trackId && label == other.label &&
                   available == other.available;
        }
    };
    void syncCueDestination()
    {
        const int index = cueOutput.getSelectedId() - 1;
        if (cueTarget && juce::isPositiveAndBelow(index, int(cueDestinations.size())))
        {
            const auto& destination = cueDestinations[size_t(index)];
            cueTarget->review.cueOutputId = destination.outputId;
            cueTarget->review.cueTargetTrackId = destination.trackId;
        }
    }
    void syncCueFades()
    {
        if (!cueTarget || !cueFadeIn.isVisible()) return;
        const auto& choices = lyria::cueFadeChoicesMs;
        const int in = cueFadeIn.getSelectedId() - 1, out = cueFadeOut.getSelectedId() - 1;
        if (!juce::isPositiveAndBelow(in, int(choices.size())) || !juce::isPositiveAndBelow(out, int(choices.size()))) return;
        auto& review = cueTarget->review;
        if (review.cueEdgeFades.empty() && in == 0 && out == 0) return;
        if (review.cueEdgeFades.empty()) review.cueEdgeFades.resize(review.sections.size());
        if (activeCue < review.cueEdgeFades.size())
            review.cueEdgeFades[activeCue] = {choices[size_t(in)], choices[size_t(out)]};
    }
    void updateCueDestinations()
    {
        if (!cueTarget || !cueOutput.isVisible() || cuePending) return;
        std::vector<CueDestination> options{{{}, {}, "New track to Master"}};
        for (const auto& channel : song.tracks)
            if (channel.type == "group")
                options.push_back({channel.id, {}, "New track to " + channel.name + (channel.name == "Master" ? " (group)" : "")});
        for (const auto& channel : song.tracks)
            if (channel.type == "audio" && !channel.freeze)
                options.push_back({{}, channel.id, "Add to " + channel.name});
        const auto& review = cueTarget->review;
        const auto found = std::find_if(options.begin(), options.end(), [&](const auto& option) {
            return option.outputId == review.cueOutputId && option.trackId == review.cueTargetTrackId;
        });
        const int selected = int(found - options.begin());
        if (found == options.end())
        {
            const bool existing = review.cueTargetTrackId.isNotEmpty();
            options.push_back({review.cueOutputId, review.cueTargetTrackId,
                               existing ? "Audio track unavailable" : "Group unavailable", false});
        }
        if (options == cueDestinations) return;
        cueDestinations = std::move(options);
        cueOutput.clear(juce::dontSendNotification);
        for (size_t i = 0; i < cueDestinations.size(); ++i)
        {
            const auto& option = cueDestinations[i];
            cueOutput.addItem(option.label, int(i + 1));
            if (!option.available) cueOutput.setItemEnabled(int(i + 1), false);
        }
        cueOutput.setSelectedId(selected + 1, juce::dontSendNotification);
    }
    void timerCallback() override
    {
        if (!isShowing()) return;
        updateCueDestinations();
        if (!clipTarget && !cueTarget && !grooveTarget && !partTarget && !triggerTarget && !variationTarget) updateTargets(selectedTarget());
        if (!auditioning) return;
        if (player.playing()) waveform.setCursor(player.position());
        else
        {
            const bool failed = player.failed();
            stopPreview();
            if (failed) note("The audio output changed. Audition the excerpt again.");
        }
    }

    const Session& song;
    juce::String title;
    std::vector<lyria::ArrangementCue> cues;
    lyria::ExcerptSource snapshot;
    Frames selected;
    juce::StringArray targetIds, targetNames, partOutputIds;
    std::vector<CueDestination> cueDestinations;
    std::function<bool()> beginAudition;
    Placement commit;
    std::optional<ClipTarget> clipTarget;
    std::optional<CueTarget> cueTarget;
    std::optional<GrooveTarget> grooveTarget;
    std::optional<TriggerTarget> triggerTarget;
    std::optional<VariationTarget> variationTarget;
    std::optional<TimelineTarget> timelineTarget;
    juce::String timelineStartText;
    bool timelineComparing = false;
    std::uint64_t timelineComparisonRevision = 0;
    juce::Range<double> fittedRangeSeed;
    bool variationPending = false;
    std::uint64_t variationComparisonRevision = 0;
    std::optional<lyria::InstrumentPartTarget> partTarget;
    std::function<std::optional<lyria::PartFitClipRange>()> readPartClipRange;
    std::vector<lyria::TakeFitAnchor> partAnchors;
    std::optional<lyria::PartPulseReview> partPulseReview;
    std::optional<std::vector<lyria::TakeFitAnchor>> partAnchorUndo;
    double partPitchSemitones = 0.;
    float partLevelSeed = 0.f;
    std::optional<float> comparedPartLevel;
    std::optional<lyria::CueEdgeFades> comparedPartFades;
    bool partLevelBypassed = false;
    PartComparison comparePart;
    std::optional<PartAlternates> partAlternates;
    bool revisingPart = false;
    std::shared_ptr<std::atomic<bool>> attackScan;
    std::shared_ptr<std::atomic<bool>> partScan;
    size_t activeCue = 0;
    bool cuePending = false;
    bool partPending = false;
    bool partComparing = false;
    std::uint64_t partComparisonRevision = 0;
    RenderReport report;
    ReportPlayback player;
    juce::AudioFormatManager formats;
    juce::AudioThumbnailCache cache{2};
    juce::AudioThumbnail thumbnail;
    Waveform waveform;
    juce::ComboBox cue, target, cueOutput, cueFadeIn, cueFadeOut, partOutput;
    juce::ToggleButton separateCueClips{"Separate clips"};
    juce::TextEditor in, out, clipOffset, clipEnd, partLevel;
    juce::Slider transpose, clipTrim;
    juce::Label clipLabel;
    ui::Button preview{"Audition excerpt", ui::Icon::play}, overview{"Full view"}, fit{"Fit excerpt", ui::Icon::add};
    ui::Button compare{"Compare"}, saveDraft{juce::String::fromUTF8(u8"Save draft…")}, placeCue{"Place this cue"};
    ui::Button excerptAlternate{"Draft alternate"};
    ui::Button otherTake{"Other take..."};
    ui::Button attackSearch{"Find attacks"}, inMix{"In mix"};
    ui::Button trimEdges{"Trim edge silence"}, fullSource{"Full source"};
    ui::Button partMix{"Compare in mix"};
    juce::ToggleButton partContext{"Adjacent bars"};
    ui::Button variationUseLoop{"Use loop range"};
    ui::Button partPair{"Part A/B..."};
    ui::Button partPulse{"Source pulse"};
    ui::Button partAlign{"Align beats"};
    ui::Button partRange{"", ui::Icon::caret};
    ui::Button partSuggest{juce::String::fromUTF8(u8"Suggest anchors…")}, undoPartSuggest{"Undo"};
    ui::Button partPitch{"Pitch"};
    juce::Label pulseSummary;
    juce::Label status;
    bool auditioning = false;
};
} // namespace studio
