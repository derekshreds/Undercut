#pragma once

#include "../AI/Lyria.h"
#include "Theme.h"
#include <algorithm>

namespace studio
{
class ArrangementGuideEditor final : public juce::Component, private juce::ListBoxModel
{
  public:
    using Apply = std::function<void(lyria::Brief)>;
    ArrangementGuideEditor(const Session& song, lyria::Brief guide, bool attached,
                           Apply apply, std::function<void()> dismiss)
        : session(song), draft(std::move(guide)), onApply(std::move(apply)), onDismiss(std::move(dismiss))
    {
        setTitle(draft.instrumentPart ? "Timed part arrangement editor" : "Timed arrangement editor");
        setOpaque(true);
        for (juce::Component* component : std::initializer_list<juce::Component*>{
                 &sections, &direction, &refresh, &attach, &remove, &cancel, &status})
            addAndMakeVisible(component);
        sections.setTitle("Timed song sections");
        sections.setModel(this);
        sections.setRowHeight(44);
        sections.setOutlineThickness(1);
        sections.setColour(juce::ListBox::backgroundColourId, ui::bg);
        sections.setColour(juce::ListBox::outlineColourId, ui::line);
        direction.setTitle("Selected section direction");
        direction.setMultiLine(true, true);
        direction.setReturnKeyStartsNewLine(true);
        direction.setScrollbarsShown(true);
        direction.setInputRestrictions(lyria::maxCueDirectionCharacters);
        direction.setFont(brand::font(15));
        direction.setColour(juce::TextEditor::backgroundColourId, ui::bg);
        direction.setColour(juce::TextEditor::outlineColourId, ui::line);
        direction.setTextToShowWhenEmpty(draft.instrumentPart
            ? "Describe this part's register, rhythm, energy or rests in this section."
            : "Describe the instrument entries, dynamics or lyrics for this section.", ui::quiet);
        direction.onTextChange = [this]
        {
            saveDirection();
            updateStatus({});
        };
        direction.onEscapeKey = onDismiss;
        status.setColour(juce::Label::textColourId, ui::dim);
        status.setFont(brand::font(12));
        if (draft.instrumentPart)
        {
            for (auto* field : std::initializer_list<juce::Component*>{&harmonyRoot, &harmonyMode, &chords})
                addAndMakeVisible(field);
            harmonyRoot.setTitle("Section key root");
            harmonyRoot.setTooltip("Choose this section's key root. Use the brief's overall key when inherited.");
            harmonyRoot.addItem("Use overall key", 1);
            for (int root = 0; root < 12; ++root)
                harmonyRoot.addItem(lyria::partRootName(root), root + 2);
            harmonyMode.setTitle("Section mode");
            for (int i = int(lyria::PartMode::major); i <= int(lyria::PartMode::locrian); ++i)
                harmonyMode.addItem(lyria::partModeName(lyria::PartMode(i)), i + 1);
            chords.setTitle("Section chord progression");
            chords.setTooltip("Write the intended progression for this section. Use bars or beats if the chord lengths vary.");
            chords.setInputRestrictions(lyria::maxPartChordsCharacters);
            chords.setTextToShowWhenEmpty("e.g. Fm7 / Dbmaj7 / Ab / Eb7", ui::quiet);
            const auto changed = [this] {
                harmonyMode.setEnabled(harmonyRoot.isEnabled() && harmonyRoot.getSelectedId() > 1);
                saveDirection();
                updateStatus({});
            };
            harmonyRoot.onChange = harmonyMode.onChange = changed;
            chords.onTextChange = changed;
            refresh.setButtonText("Refresh from target");
            refresh.setTooltip("Use the current part target and conductor. Harmony and directions follow their section.");
            attach.setButtonText("Attach part guide");
        }
        else refresh.setTooltip("Recalculate from Song In, Song Out and the conductor. Directions follow their section.");
        refresh.onClick = [this] { refreshTimes(); };
        attach.primary = true;
        attach.onClick = [this]
        {
            saveDirection();
            if (onApply && lyria::validateArrangement(draft).wasOk())
                onApply(draft);
        };
        remove.setVisible(attached);
        remove.onClick = [this]
        {
            draft.arrangement.clear();
            if (onApply)
                onApply(draft);
        };
        cancel.onClick = onDismiss;
        setSize(690, 420);
        sections.updateContent();
        sections.selectRow(0);
        updateStatus({});
    }
    ~ArrangementGuideEditor() override { sections.setModel(nullptr); }

    void resized() override
    {
        auto area = getLocalBounds().reduced(16, 12);
        auto header = area.removeFromTop(56);
        refresh.setBounds(header.removeFromRight(141).removeFromTop(29));
        auto footer = area.removeFromBottom(33);
        attach.setBounds(footer.removeFromRight(133));
        footer.removeFromRight(6);
        cancel.setBounds(footer.removeFromRight(72));
        remove.setBounds(footer.removeFromLeft(111));
        status.setBounds(area.removeFromBottom(27));
        sections.setBounds(area.removeFromLeft(juce::jlimit(190, 292, area.getWidth() * 2 / 5)));
        area.removeFromLeft(12);
        if (draft.instrumentPart)
        {
            auto keys = area.removeFromTop(49).withTrimmedTop(16).withTrimmedBottom(5);
            harmonyRoot.setBounds(keys.removeFromLeft(juce::jmin(135, keys.getWidth() / 2)));
            keys.removeFromLeft(8);
            harmonyMode.setBounds(keys);
            chords.setBounds(area.removeFromTop(49).withTrimmedTop(16).withTrimmedBottom(5));
        }
        direction.setBounds(area);
    }
    void paint(juce::Graphics& g) override
    {
        g.fillAll(ui::panel);
        auto title = getLocalBounds().reduced(16, 12).withTrimmedRight(145);
        ui::label(g, draft.instrumentPart ? "Part arrangement" : "Timed arrangement", title.removeFromTop(27), 21, ui::text, true);
        const auto target = draft.instrumentPart ? draft.instrumentPart->timing.name : juce::String("Song In");
        ui::label(g, juce::String(draft.seconds) + " s  /  " + juce::String(draft.bpm, 1) + " BPM at " + target,
                  title.removeFromTop(20), 13, ui::dim);
        if (draft.instrumentPart)
        {
            ui::eyebrow(g, "SECTION KEY", harmonyRoot.getBounds().translated(0, -16).withHeight(16));
            ui::eyebrow(g, "MODE", harmonyMode.getBounds().translated(0, -16).withHeight(16));
            ui::eyebrow(g, "CHORD PROGRESSION", chords.getBounds().translated(0, -16).withHeight(16));
        }
    }

  private:
    const Session& session;
    lyria::Brief draft;
    Apply onApply;
    std::function<void()> onDismiss;
    juce::ListBox sections;
    juce::TextEditor direction;
    juce::ComboBox harmonyRoot, harmonyMode;
    juce::TextEditor chords;
    juce::Label status;
    ui::Button refresh{"Refresh from song"}, attach{"Attach arrangement", ui::Icon::add}, remove{"Remove guide"},
        cancel{"Cancel"};
    int editingCue = -1;

    int getNumRows() override { return int(draft.arrangement.size()); }
    juce::String getNameForRow(int row) override
    {
        if (!juce::isPositiveAndBelow(row, getNumRows()))
            return {};
        const auto& cue = draft.arrangement[size_t(row)];
        return caption(cue) + " " + lyria::arrangementCueRange(cue);
    }
    static juce::String caption(const lyria::ArrangementCue& cue)
    {
        if (cue.harmony.root < 0) return cue.name;
        return cue.name + " / " + lyria::partRootName(cue.harmony.root) + " " + lyria::partModeName(cue.harmony.mode);
    }
    void paintListBoxItem(int row, juce::Graphics& g, int width, int height, bool selected) override
    {
        if (!juce::isPositiveAndBelow(row, getNumRows()))
            return;
        if (selected)
            g.fillAll(ui::accent.withAlpha(.12f));
        const auto& cue = draft.arrangement[size_t(row)];
        auto area = juce::Rectangle<int>(0, 0, width, height).reduced(8, 3);
        ui::label(g, caption(cue), area.removeFromTop(20), 14, ui::text, selected);
        auto timing = lyria::arrangementCueRange(cue);
        if (cue.startBpm > 0.)
        {
            timing += " / " + juce::String(cue.startBpm, 1);
            if (std::abs(cue.startBpm - cue.endBpm) > 1.e-9) timing += " to " + juce::String(cue.endBpm, 1);
            timing += " BPM";
        }
        ui::label(g, timing, area, 12, ui::dim);
    }
    void selectedRowsChanged(int row) override
    {
        saveDirection();
        editingCue = row;
        const bool available = juce::isPositiveAndBelow(row, getNumRows());
        direction.setEnabled(available);
        direction.setText(available ? draft.arrangement[size_t(row)].direction : juce::String{}, false);
        if (draft.instrumentPart)
        {
            const auto harmony = available ? draft.arrangement[size_t(row)].harmony : lyria::PartHarmony{};
            harmonyRoot.setSelectedId(harmony.root + 2, juce::dontSendNotification);
            harmonyMode.setSelectedId(int(harmony.mode) + 1, juce::dontSendNotification);
            harmonyRoot.setEnabled(available);
            harmonyMode.setEnabled(available && harmony.root >= 0);
            chords.setEnabled(available);
            chords.setText(harmony.chords, false);
        }
    }
    void saveDirection()
    {
        if (!juce::isPositiveAndBelow(editingCue, getNumRows())) return;
        auto& cue = draft.arrangement[size_t(editingCue)];
        cue.direction = direction.getText().trim();
        if (!draft.instrumentPart) return;
        const int root = harmonyRoot.getSelectedId() - 2;
        cue.harmony = {root, root < 0 ? lyria::PartMode::major : lyria::PartMode(harmonyMode.getSelectedId() - 1),
                       chords.getText().trim()};
        sections.repaintRow(editingCue);
    }
    void refreshTimes()
    {
        saveDirection();
        const auto row = sections.getSelectedRow();
        const auto id = juce::isPositiveAndBelow(row, getNumRows()) ? draft.arrangement[size_t(row)].sectionId
                                                                   : juce::String{};
        auto next = draft;
        const auto result = draft.instrumentPart ? lyria::draftInstrumentPartArrangement(session, next)
                                                 : lyria::draftSongArrangement(session, next);
        if (result.failed())
        {
            updateStatus(result.getErrorMessage());
            return;
        }
        const auto omitted = std::count_if(draft.arrangement.begin(), draft.arrangement.end(), [&](const auto& cue)
        {
            return (cue.direction.isNotEmpty() || !cue.harmony.empty()) && std::none_of(next.arrangement.begin(), next.arrangement.end(),
                [&](const auto& candidate) { return candidate.sectionId == cue.sectionId; });
        });
        editingCue = -1;
        draft = std::move(next);
        const auto index = std::find_if(draft.arrangement.begin(), draft.arrangement.end(),
                                        [&](const auto& cue) { return cue.sectionId == id; }) - draft.arrangement.begin();
        const auto selected = index == getNumRows() ? 0 : int(index);
        sections.updateContent();
        sections.selectRow(selected);
        selectedRowsChanged(selected);
        updateStatus(omitted > 0 ? juce::String(int(omitted)) + " edited cues lie outside the updated guide."
                                 : "Updated the cue times and tempo from the project.");
        repaint();
    }
    void updateStatus(const juce::String& info)
    {
        const auto valid = lyria::validateArrangement(draft);
        attach.setEnabled(getNumRows() > 0 && valid.wasOk());
        const auto message = valid.failed() ? valid.getErrorMessage() : info;
        status.setText(message, juce::dontSendNotification);
        status.setTooltip(message);
    }
};

class ArrangementGuideWindow final : public juce::DocumentWindow
{
  public:
    ArrangementGuideWindow(juce::Component& owner, const Session& session, lyria::Brief draft, bool attached,
                           ArrangementGuideEditor::Apply apply)
        : DocumentWindow(draft.instrumentPart ? "Part arrangement" : "Timed arrangement", ui::bg, closeButton)
    {
        setUsingNativeTitleBar(true);
        setResizable(true, false);
        setResizeLimits(565, 325, 1100, 850);
        setContentOwned(new ArrangementGuideEditor(session, std::move(draft), attached,
                            [this, apply = std::move(apply)](lyria::Brief edited)
                            {
                                setVisible(false);
                                if (apply)
                                    apply(std::move(edited));
                            }, [this] { setVisible(false); }), true);
        centreAroundComponent(&owner, 690, 420);
        setVisible(true);
        toFront(true);
    }
    void closeButtonPressed() override { setVisible(false); }
};
} // namespace studio
