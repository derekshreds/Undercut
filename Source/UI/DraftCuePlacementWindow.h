#pragma once

#include "../AI/Lyria.h"
#include "../Model/Timeline.h"
#include "Theme.h"

namespace studio
{
class DraftCuePlacementWindow final : public juce::DocumentWindow
{
public:
    using Apply = std::function<juce::Result(const lyria::DraftCuePlacement&)>;

    DraftCuePlacementWindow(juce::Component& owner, const Session& song, const lyria::Brief& draft,
                            lyria::DraftCuePlacement placement, Apply apply)
        : DocumentWindow("Draft cue placement", ui::bg, closeButton)
    {
        setUsingNativeTitleBar(true);
        setResizable(true, false);
        setResizeLimits(540, 290, 1000, 770);
        setContentOwned(new Review(song, draft, std::move(placement), std::move(apply),
                                   [this] { setVisible(false); }), true);
        centreAroundComponent(&owner, 660, 410);
        setVisible(true);
        toFront(true);
    }
    void closeButtonPressed() override { setVisible(false); }

private:
    class Review final : public juce::Component, private juce::ListBoxModel
    {
    public:
        Review(const Session& song, const lyria::Brief& draft, lyria::DraftCuePlacement plan,
               Apply apply, std::function<void()> dismiss)
            : placement(std::move(plan))
        {
            using namespace juce;
            const ConductorMap clock(song);
            const auto position = [&](double beat) { return timeline::musicalPosition(beat, clock); };
            if (placement.addIntro) entries.push_back({"Intro", "", position(0.), false});
            for (size_t i = 0; i < placement.rows.size(); ++i)
            {
                const auto& row = placement.rows[i];
                entries.push_back({row.name, lyria::arrangementCueRange(draft.arrangement[i]),
                    position(row.beats.getStart()) + juce::String::fromUTF8(u8"  –  ") + position(row.beats.getEnd()), row.existingId.isNotEmpty()});
            }
            if (placement.addEnd)
                entries.push_back({"After draft", "", position(placement.beats.getEnd()), false});

            caption = String(int(placement.rows.size())) + (placement.rows.size() == 1 ? " cue" : " cues") +
                "  /  " + position(placement.beats.getStart()) + juce::String::fromUTF8(u8"  –  ") + position(placement.beats.getEnd());
            for (Component* child : std::initializer_list<Component*>{&list, &status, &applyButton, &cancel})
                addAndMakeVisible(child);
            list.setTitle("Proposed song markers");
            list.setModel(this);
            list.setRowHeight(41);
            list.setColour(ListBox::backgroundColourId, ui::bg);
            list.setColour(ListBox::outlineColourId, ui::line);
            list.setOutlineThickness(1);
            status.setFont(brand::font(12));
            status.setColour(Label::textColourId, ui::dim);
            status.setMinimumHorizontalScale(.94f);
            setStatus("Positions follow the receiving project's tempo map from the previewed playhead.");
            applyButton.primary = true;
            applyButton.onClick = [this, apply = std::move(apply), dismiss] {
                const auto result = apply(placement);
                if (result.wasOk()) dismiss();
                else setStatus(result.getErrorMessage());
            };
            cancel.onClick = std::move(dismiss);
            list.updateContent();
            setSize(660, 410);
        }
        ~Review() override { list.setModel(nullptr); }

        void paint(juce::Graphics& g) override
        {
            g.fillAll(ui::panel);
            auto header = getLocalBounds().reduced(16, 12).removeFromTop(63);
            ui::label(g, "Place timed cues", header.removeFromTop(29), 21, ui::text, true);
            ui::label(g, caption, header.removeFromTop(23), 13, ui::dim);
            auto headings = header.withY(61).withHeight(17).reduced(10, 0);
            ui::label(g, "Song marker", headings.removeFromLeft(headings.getWidth() / 2), 12, ui::dim);
            ui::label(g, "Arrangement position", headings, 12, ui::dim);
        }
        void resized() override
        {
            auto area = getLocalBounds().reduced(16, 12);
            area.removeFromTop(70);
            auto buttons = area.removeFromBottom(34);
            applyButton.setBounds(buttons.removeFromRight(135));
            buttons.removeFromRight(7);
            cancel.setBounds(buttons.removeFromRight(78));
            status.setBounds(area.removeFromBottom(35));
            list.setBounds(area);
        }

    private:
        struct Entry { juce::String name, source, target; bool existing; };
        lyria::DraftCuePlacement placement;
        juce::String caption;
        std::vector<Entry> entries;
        juce::ListBox list;
        juce::Label status;
        ui::Button applyButton{"Place cues", ui::Icon::add}, cancel{"Cancel"};

        void setStatus(const juce::String& text)
        {
            status.setText(text, juce::dontSendNotification);
            status.setTooltip(text);
        }
        int getNumRows() override { return int(entries.size()); }
        juce::String getNameForRow(int row) override
        {
            if (!juce::isPositiveAndBelow(row, getNumRows())) return {};
            const auto& entry = entries[size_t(row)];
            return entry.name + " " + entry.source + " " + entry.target +
                (entry.existing ? " existing marker" : " new marker");
        }
        juce::String getTooltipForRow(int row) override { return getNameForRow(row); }
        void paintListBoxItem(int row, juce::Graphics& g, int width, int height, bool selected) override
        {
            if (!juce::isPositiveAndBelow(row, getNumRows())) return;
            const auto& entry = entries[size_t(row)];
            if (selected) g.fillAll(ui::accent.withAlpha(.11f));
            auto area = juce::Rectangle<int>{0, 0, width, height}.reduced(8, 3);
            auto left = area.removeFromLeft(area.getWidth() / 2);
            ui::label(g, entry.name, entry.source.isEmpty() ? left : left.removeFromTop(19), 14, ui::text, selected);
            ui::label(g, entry.source, left, 12, ui::dim);
            ui::label(g, entry.target, area.removeFromTop(19), 14, ui::text);
            ui::label(g, entry.existing ? "Keep existing marker" : "Add marker", area, 12, ui::dim);
        }
    };
};
} // namespace studio
