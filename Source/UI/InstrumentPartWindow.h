#pragma once

#include "../AI/Lyria.h"
#include "../Model/Timeline.h"
#include "Theme.h"

namespace studio
{
class InstrumentPartWindow final : public juce::DocumentWindow
{
    using Apply = std::function<juce::Result(const lyria::InstrumentPartTarget&, bool reviewMidi)>;

    class Panel final : public juce::Component
    {
      public:
        Panel(const Session& project, const std::optional<lyria::InstrumentPartTarget>& initial,
              std::optional<lyria::PartFitClipRange> pickedClip, Apply apply)
            : song(project), selectedClip(std::move(pickedClip)), linkedClip(initial ? initial->fitClip : std::nullopt),
              linkedChoice(int(song.sections.size()) + 3)
        {
            using namespace juce;
            for (auto* item : std::initializer_list<Component*>{&role, &range, &summary, &use, &review})
                addAndMakeVisible(item);
            for (int i = int(lyria::InstrumentRole::bass); i <= int(lyria::InstrumentRole::texture); ++i)
                role.addItem(lyria::instrumentRoleName(lyria::InstrumentRole(i)), i + 1);
            role.setTitle("Instrument role");
            role.setSelectedId(initial ? int(initial->role) + 1 : 1, dontSendNotification);
            range.setTitle("Instrument part target");
            if (selectedClip) range.addItem(clipLabel(*selectedClip, "Selected clip"), 1);
            if (linkedClip && !(selectedClip == linkedClip)) range.addItem(clipLabel(*linkedClip, "Linked clip"), linkedChoice);
            range.addItem("Loop In and Out", 2);
            if (!song.sections.empty()) range.addSectionHeading("Song sections");
            int selected = 2;
            for (const auto& marker : song.sections)
            {
                sectionIds.add(marker.id);
                const auto id = sectionIds.size() + 2;
                range.addItem(marker.name, id);
                if (initial && initial->scope == lyria::InstrumentPartScope::section && initial->timing.id == marker.id)
                    selected = id;
            }
            if (linkedClip) selected = linkedClip == selectedClip ? 1 : linkedChoice;
            range.setSelectedId(selected, dontSendNotification);
            role.onChange = range.onChange = [this] { update(); };
            summary.setTitle("Project tempo and target duration");
            summary.setColour(Label::textColourId, ui::text);
            summary.setFont(brand::font(14));
            summary.setJustificationType(Justification::centredLeft);
            use.primary = true;
            review.setTooltip("Use this clip's range and open its written notes for approval.");
            const auto applyChoice = [this, apply = std::move(apply)](bool reviewMidi) {
                if (!pending) return;
                if (auto result = apply(*pending, reviewMidi); result.failed())
                {
                    update();
                    summary.setText(result.getErrorMessage() + "\n" + summary.getText(), dontSendNotification);
                }
            };
            use.onClick = [applyChoice] { applyChoice(false); };
            review.onClick = [applyChoice] { applyChoice(true); };
            update();
            setSize(575, 253);
        }
        void resized() override
        {
            auto bounds = getLocalBounds().reduced(20, 16);
            bounds.removeFromTop(33);
            auto row = bounds.removeFromTop(51);
            row.removeFromTop(17);
            role.setBounds(row.removeFromLeft(170));
            row.removeFromLeft(12);
            range.setBounds(row);
            bounds.removeFromTop(9);
            auto actions = bounds.removeFromBottom(34);
            use.setBounds(actions.removeFromRight(122));
            actions.removeFromRight(9);
            review.setBounds(actions.removeFromRight(155));
            summary.setBounds(bounds);
        }
        void paint(juce::Graphics& g) override
        {
            g.fillAll(ui::bg);
            ui::label(g, "Instrument part", {20, 11, getWidth() - 40, 34}, 21, ui::text, true);
            ui::eyebrow(g, "ROLE", role.getBounds().translated(0, -17).withHeight(16));
            ui::eyebrow(g, "PROJECT RANGE", range.getBounds().translated(0, -17).withHeight(16));
        }

      private:
        juce::String clipLabel(const lyria::PartFitClipRange& address, const juce::String& label) const
        {
            lyria::InstrumentPartTarget part;
            if (lyria::describeInstrumentPartClipFit(song, lyria::InstrumentRole::bass, address, part).failed())
                return label + " (unavailable)";
            return label + " / " + part.timing.name;
        }

        void update()
        {
            using namespace juce;
            const auto choice = range.getSelectedId(), index = choice - 3;
            const auto scope = choice == 2 ? lyria::InstrumentPartScope::loop : lyria::InstrumentPartScope::section;
            const auto section = isPositiveAndBelow(index, sectionIds.size()) ? sectionIds[index] : String{};
            const auto instrument = lyria::InstrumentRole(role.getSelectedId() - 1);
            const auto address = choice == 1 ? selectedClip : choice == linkedChoice ? linkedClip : std::nullopt;
            lyria::InstrumentPartTarget part;
            auto result = address ? lyria::describeInstrumentPartClipFit(song, instrument, *address, part)
                                  : lyria::describeInstrumentPart(song, instrument, scope, section, part);
            if (result.wasOk() && part.timing.seconds < 1.)
                result = Result::fail("Choose a clip with a duration of at least one second.");
            pending.reset();
            use.setEnabled(result.wasOk());
            review.setVisible(result.wasOk() && address && std::any_of(song.tracks.begin(), song.tracks.end(), [&](const auto& track) {
                return track.id == address->trackId && track.type == "midi";
            }));
            if (result.failed())
            {
                summary.setText(result.getErrorMessage(), dontSendNotification);
                return;
            }
            const ConductorMap clock(song);
            const auto& timing = part.timing;
            auto text = timeline::musicalPosition(timing.startBeat, clock) + " to " +
                        timeline::musicalPosition(timing.endBeat, clock) + "   /   " + String(part.bars) +
                        (part.bars == 1 ? " bar" : " bars") + (part.wholeBars ? "" : " touched");
            text += "\n" + String(timing.bpm, 3) + " quarter-note BPM" +
                    (part.variableTempo ? " start, " + String(part.endBpm, 3) + " end" : String{}) +
                    "   /   " + String(timing.seconds, 3) + " s";
            text += "\n" + String(timing.endBeat - timing.startBeat, 3) + " quarter notes   /   Request " +
                    String(roundToInt(timing.seconds)) + " s";
            summary.setText(text, dontSendNotification);
            pending = std::move(part);
        }
        const Session& song;
        juce::ComboBox role, range;
        juce::Label summary;
        ui::Button use{"Use brief"}, review{"Review MIDI notes"};
        juce::StringArray sectionIds;
        std::optional<lyria::PartFitClipRange> selectedClip, linkedClip;
        const int linkedChoice;
        std::optional<lyria::InstrumentPartTarget> pending;
    };

  public:
    InstrumentPartWindow(juce::Component& owner, const Session& song,
                         const std::optional<lyria::InstrumentPartTarget>& chosen,
                         std::optional<lyria::PartFitClipRange> selected, Apply apply)
        : DocumentWindow("Instrument part", ui::bg, closeButton)
    {
        setUsingNativeTitleBar(true);
        setContentOwned(new Panel(song, chosen, std::move(selected), [this, apply = std::move(apply)](const auto& part, bool reviewMidi) {
            auto result = apply(part, reviewMidi);
            if (result.wasOk()) closeButtonPressed();
            return result;
        }), true);
        centreAroundComponent(&owner, getWidth(), getHeight());
        setVisible(true);
    }
    void closeButtonPressed() override { setVisible(false); }
};
} // namespace studio
