#pragma once
#include "../Model/Groove.h"
#include "../Model/Conductor.h"
#include "../Model/Timeline.h"
#include "../Model/MidiNoteSelection.h"
#include "Theme.h"
#include <juce_gui_basics/juce_gui_basics.h>

namespace studio
{
class GroovePanel final : public juce::Component
{
  public:
    using ClipReader = std::function<Clip *()>;
    using SelectionReader = std::function<std::set<int>()>;
    GroovePanel(juce::Component &anchor, Session &s, ClipReader clip, SelectionReader selected,
                std::function<void()> committed)
        : owner(&anchor), session(s), project(s.folder), readClip(std::move(clip)),
          readSelection(std::move(selected)), commit(std::move(committed))
    {
        auto *c = readClip();
        if (c)
            clipId = c->id;
        setTitle("Groove quantize");
        setOpaque(true);
        for (auto *item :
             std::initializer_list<Component *>{&pattern, &grid, &swing, &timing, &dynamics, &barCount, &name,
                                                &capture, &apply, &remove, &files})
            addAndMakeVisible(item);
        pattern.setTitle("Groove pattern");
        pattern.setTooltip("Use swing or a groove captured in this project.");
        grid.setTitle("Groove subdivision");
        grid.addItemList({"1/8", "1/16", "1/32", "1/8 triplet", "1/16 triplet"}, 1);
        auto active = timeline::step(session);
        int closest = 2;
        if (active > 0)
            for (int i = 0; i < 5; ++i)
                if (std::abs(steps[i] - active) < std::abs(steps[closest - 1] - active))
                    closest = i + 1;
        grid.setSelectedId(closest, juce::dontSendNotification);
        auto slider = [&](juce::Slider &control, const char *title, double lo, double hi, double v) {
            control.setTitle(title);
            control.setSliderStyle(juce::Slider::LinearHorizontal);
            control.setTextBoxStyle(juce::Slider::TextBoxRight, false, 57, 21);
            control.setRange(lo, hi, .1);
            control.setValue(v, juce::dontSendNotification);
            control.setTextValueSuffix(" %");
            control.onValueChange = [this] { update(); };
        };
        slider(swing, "Swing percentage", 50, 75, 58);
        slider(timing, "Timing strength", 0, 100, 100);
        slider(dynamics, "Accent strength", 0, 100, 65);
        name.setTitle("New groove name");
        name.setText(c && c->name.isNotEmpty() ? c->name + " groove" : "Captured groove");
        name.setSelectAllWhenFocused(true);
        name.setInputRestrictions(96);
        barCount.setTitle("Length of captured groove");
        barCount.addItem("1 bar", 1);
        barCount.addItem("2 bars", 2);
        barCount.setSelectedId(1, juce::dontSendNotification);
        barCount.onChange = [this] { update(); };
        capture.setTitle("Capture timing and accents");
        capture.setTooltip(
            "Save selected timing and accents in one or two project bars, including pickups and meter changes.");
        apply.setTitle("Apply groove to selected notes");
        apply.primary = true;
        files.setTitle("Groove files");
        files.setTooltip("Import or export a portable .undercutgroove pattern.");
        files.onClick = [this] { fileMenu(); };
        remove.setTitle("Remove selected groove");
        remove.setTooltip("Remove this saved groove from the project.");
        capture.onClick = [this] { storePattern(); };
        apply.onClick = [this] { applyPattern(); };
        remove.onClick = [this] {
            auto *c = live();
            if (!c || selectedPattern.isEmpty())
                return;
            session.grooves.erase(
                std::remove_if(session.grooves.begin(), session.grooves.end(),
                               [&](const GrooveTemplate &g) { return g.id == selectedPattern; }),
                session.grooves.end());
            selectedPattern.clear();
            populate();
            update();
            if (commit)
                commit();
        };
        pattern.onChange = [this] {
            int i = pattern.getSelectedId() - 2;
            selectedPattern = juce::isPositiveAndBelow(i, int(ids.size())) ? ids[size_t(i)] : juce::String{};
            update();
        };
        grid.onChange = [this] { update(); };
        populate();
        setSize(442, 390);
        update();
    }
    void resized() override
    {
        const int w = getWidth() - 32;
        files.setBounds(getWidth() - 84, 9, 68, 26);
        const bool fixed = selectedPattern.isNotEmpty();
        pattern.setBounds(16, 43, fixed ? w - 34 : w - 124, 28);
        grid.setBounds(fixed ? getWidth() - 251 : getWidth() - 132, fixed ? 289 : 43, fixed ? 66 : 84, 28);
        remove.setBounds(getWidth() - 44, 43, 28, 28);
        swing.setBounds(86, 159, w - 70, 26);
        timing.setBounds(86, 190, w - 70, 26);
        dynamics.setBounds(86, 221, w - 70, 26);
        name.setBounds(16, 289, w - (fixed ? 245 : 174), 28);
        barCount.setBounds(getWidth() - 180, 289, 76, 28);
        capture.setBounds(getWidth() - 98, 289, 82, 28);
        apply.setBounds(getWidth() - 124, getHeight() - 48, 108, 32);
    }
    void paint(juce::Graphics &g) override
    {
        using namespace juce;
        g.fillAll(ui::panel);
        ui::label(g, "Groove quantize", {16, 6, 300, 32}, 20, ui::text, true);
        const Rectangle<float> chart(16, 82, float(getWidth() - 32), 67);
        g.setColour(Colour(0xff111a1f));
        g.fillRoundedRectangle(chart, 6.f);
        const auto gridArea = chart.reduced(11, 8);
        const int number = int(preview.cells.size()), visible = std::min(number, 64);
        const double width = gridArea.getWidth() / std::max(1.e-9, preview.beats);
        auto xFor = [&](double beat) { return float(gridArea.getX() + beat * width); };
        for (const auto &cell : preview.cells)
            if (cell.downbeat)
            {
                g.setColour(ui::dim);
                g.drawVerticalLine(roundToInt(xFor(cell.beat)), gridArea.getY(), gridArea.getBottom());
            }
        for (int i = 0; i < visible; ++i)
        {
            const auto &cell = preview.cells[size_t(int(double(i) * number / visible))];
            const float x = xFor(cell.beat);
            if (!cell.downbeat)
            {
                g.setColour(ui::line);
                g.drawVerticalLine(roundToInt(x), gridArea.getY() + 6, gridArea.getBottom());
            }
            if (!cell.active)
                continue;
            const auto displaced = xFor(cell.beat + cell.shift * timing.getValue() * .01);
            const auto y = gridArea.getBottom() - 7 - (gridArea.getHeight() - 11) * cell.velocity;
            g.setColour(Colour(0xff56d8c5));
            g.drawLine(displaced, y, displaced, gridArea.getBottom(),
                       jlimit(1.2f, 5.f, float(width * display.step * .19)));
            g.fillEllipse(displaced - 2.7f, y - 2.7f, 5.4f, 5.4f);
        }
        for (auto pair : {std::pair{"Swing", 159}, {"Timing", 190}, {"Accents", 221}})
            if (pair.second != 159 || selectedPattern.isEmpty())
                ui::label(g, pair.first, {16, pair.second, 70, 26}, 13, ui::dim);
        if (selectedPattern.isNotEmpty())
        {
            int hits = 0;
            float early = 0, late = 0;
            for (const auto &cell : preview.cells)
                if (cell.active)
                {
                    const auto ms = float(cell.shiftMs * timing.getValue() * .01);
                    early = hits ? std::min(early, ms) : ms;
                    late = hits ? std::max(late, ms) : ms;
                    ++hits;
                }
            const auto text = preview.meter + "   /   " + String(hits) + " active steps   /   " +
                              String(roundToInt(early)) + " to " + String(roundToInt(late)) + " ms";
            ui::label(g, text, {16, 159, getWidth() - 32, 26}, 13, ui::text);
        }
        g.setColour(ui::line);
        g.drawHorizontalLine(258, 16.f, float(getWidth() - 16));
        ui::label(g, captureLabel, {16, 264, 350, 20}, 13, ui::text, true);
        ui::label(g, status, {16, getHeight() - 50, getWidth() - 150, 34}, 12, ui::dim);
    }

  private:
    static constexpr double steps[]{.5, .25, .125, 1. / 3., 1. / 6.};
    Clip *live() const
    {
        if (!owner || session.folder != project || !readClip)
            return nullptr;
        auto *c = readClip();
        return c && c->id == clipId ? c : nullptr;
    }
    GrooveTemplate current() const
    {
        for (const auto &g : session.grooves)
            if (g.id == selectedPattern)
                return g;
        return groove::swing(steps[juce::jlimit(0, 4, grid.getSelectedId() - 1)], float(swing.getValue()));
    }
    void populate()
    {
        pattern.clear(juce::dontSendNotification);
        pattern.addItem("Swing", 1);
        int selected = 1;
        ids.clear();
        for (const auto &g : session.grooves)
        {
            ids.push_back(g.id);
            int id = int(ids.size()) + 1;
            pattern.addItem(g.name, id);
            if (g.id == selectedPattern)
                selected = id;
        }
        pattern.setSelectedId(selected, juce::dontSendNotification);
    }
    void update()
    {
        auto *c = live();
        if (!c)
        {
            apply.setEnabled(false);
            capture.setEnabled(false);
            return;
        }
        const bool fixed = selectedPattern.isNotEmpty();
        display = current();
        swing.setVisible(!fixed);
        resized();
        swing.setEnabled(!fixed);
        dynamics.setEnabled(fixed && display.accents);
        remove.setEnabled(fixed);
        // The pattern's own grid is used to apply it. The selector also sets the grid for the next capture.
        const auto selected = readSelection();
        double beat = c->beat, first = std::numeric_limits<double>::infinity();
        for (const int i : selected)
            if (juce::isPositiveAndBelow(i, int(c->notes.size())))
                first = std::min(first, c->notes[size_t(i)].beat);
        if (std::isfinite(first))
            beat += first;
        preview = groove::preview(session, beat, display);
        const ConductorMap map(session);
        const int origin = map.barAt(beat);
        const int bars = std::max(1, barCount.getSelectedId());
        captureLabel = (bars == 1 ? "Capture bar " : "Capture bars ") + juce::String(origin + 1);
        if (bars == 2)
            captureLabel += juce::String::fromUTF8("–") + juce::String(origin + 2);
        juce::StringArray capturedMeters;
        for (int i = 0; i < bars; ++i)
        {
            const double at = map.barStart(origin + i), length = map.barStart(origin + i + 1) - at;
            const auto meter = map.meterAt(at);
            auto text = juce::String(meter.numerator) + "/" + juce::String(meter.denominator);
            if (length < 4. * meter.numerator / meter.denominator - 1.e-8)
                text += " (" + juce::String(length, 2) + " beats)";
            capturedMeters.add(text);
        }
        captureLabel += "   /   " + capturedMeters.joinIntoString(" + ");
        if (fixed && !display.bars.empty())
        {
            juce::StringArray source;
            for (const auto &bar : display.bars)
                source.add(juce::String(bar.numerator) + "/" + juce::String(bar.denominator) + " (" +
                           juce::String(bar.beats, 2) + " beats)");
            pattern.setTooltip("Captured from " + source.joinIntoString(" + ") +
                               ". The preview follows the selected destination bars.");
        }
        else
            pattern.setTooltip("Swing starts again on each project downbeat.");
        auto result = groove::changes(session, *c, selected, current(), float(timing.getValue() * .01),
                                      fixed ? float(dynamics.getValue() * .01) : 0.f);
        apply.setEnabled(!result.empty());
        capture.setEnabled(!selected.empty());
        status = result.empty() ? "No note changes"
                                : juce::String(int(result.size())) +
                                      (result.size() == 1 ? " note will change" : " notes will change");
        repaint();
    }
    void storePattern()
    {
        auto *c = live();
        if (!c)
            return;
        GrooveTemplate g;
        auto r =
            groove::capture(session, *c, readSelection(), steps[juce::jlimit(0, 4, grid.getSelectedId() - 1)],
                            barCount.getSelectedId(), name.getText(), g);
        if (r.failed())
        {
            status = r.getErrorMessage();
            repaint();
            return;
        }
        selectedPattern = groove::addToPool(session, std::move(g));
        populate();
        update();
        if (commit)
            commit();
    }
    void fileMenu()
    {
        juce::PopupMenu m;
        m.addItem(1, "Import groove...");
        m.addItem(2, "Export groove...");
        m.showMenuAsync(
            juce::PopupMenu::Options().withTargetComponent(&files),
            [safe = juce::Component::SafePointer<GroovePanel>(this)](int choice) {
                if (!safe || !choice || !safe->live())
                    return;
                auto folder = safe->project.getChildFile("Grooves");
                auto pattern = safe->current();
                if (choice == 2 && folder.createDirectory().failed())
                {
                    safe->status = "Could not open the project groove folder.";
                    safe->repaint();
                    return;
                }
                const auto target =
                    choice == 1 ? (folder.isDirectory() ? folder : safe->project)
                                : folder.getNonexistentChildFile(juce::File::createLegalFileName(pattern.name),
                                                                 ".undercutgroove");
                safe->chooser = std::make_unique<juce::FileChooser>(
                    choice == 1 ? "Import groove" : "Export groove", target, "*.undercutgroove");
                safe->chooser->launchAsync(
                    juce::FileBrowserComponent::canSelectFiles |
                        (choice == 1 ? juce::FileBrowserComponent::openMode
                                     : juce::FileBrowserComponent::saveMode),
                    [safe, choice, pattern](const auto &f) {
                        if (!safe || !safe->live() || f.getResult() == juce::File{})
                            return;
                        if (choice == 2)
                        {
                            const auto file = f.getResult().withFileExtension(".undercutgroove");
                            auto r = groove::save(pattern, file);
                            safe->status = r.wasOk() ? "Exported " + file.getFileName() : r.getErrorMessage();
                            safe->repaint();
                            return;
                        }
                        GrooveTemplate imported;
                        auto r = groove::load(f.getResult(), imported);
                        if (r.failed())
                        {
                            safe->status = r.getErrorMessage();
                            safe->repaint();
                            return;
                        }
                        const auto before = safe->session.grooves.size();
                        safe->selectedPattern = groove::addToPool(safe->session, std::move(imported));
                        safe->populate();
                        safe->update();
                        if (safe->session.grooves.size() != before && safe->commit)
                            safe->commit();
                    });
            });
    }
    void applyPattern()
    {
        auto *c = live();
        if (!c)
            return;
        const auto selected = readSelection();
        auto edits = groove::changes(session, *c, selected, current(), float(timing.getValue() * .01),
                                     selectedPattern.isEmpty() ? 0.f : float(dynamics.getValue() * .01));
        if (edits.empty())
            return;
        auto pressure = midiEdit::pressureFor(*c, selected);
        for (const auto &edit : edits)
        {
            auto &n = c->notes[size_t(edit.index)];
            n.beat = edit.start;
            n.length = edit.length;
            n.velocity = edit.velocity;
        }
        midiEdit::followNotes(*c, pressure);
        if (auto *box = findParentComponentOfClass<juce::CallOutBox>())
            box->dismiss();
        if (commit)
            commit();
    }
    juce::Component::SafePointer<juce::Component> owner;
    Session &session;
    juce::File project;
    juce::String clipId, selectedPattern, status;
    ClipReader readClip;
    SelectionReader readSelection;
    std::function<void()> commit;
    juce::ComboBox pattern, grid, barCount;
    juce::Slider swing, timing, dynamics;
    juce::TextEditor name;
    std::unique_ptr<juce::FileChooser> chooser;
    ui::Button files{"Files"}, capture{"Capture"}, apply{"Apply groove"}, remove{"", ui::Icon::trash};
    std::vector<juce::String> ids;
    GrooveTemplate display;
    groove::Preview preview;
    juce::String captureLabel;
};
inline void showGrooveMenu(juce::Component &anchor, Session &s, GroovePanel::ClipReader clip,
                           GroovePanel::SelectionReader selected, std::function<void()> committed)
{
    if (!clip || !selected || !clip())
        return;
    auto panel =
        std::make_unique<GroovePanel>(anchor, s, std::move(clip), std::move(selected), std::move(committed));
    juce::CallOutBox::launchAsynchronously(std::move(panel), anchor.getScreenBounds(), nullptr);
}
} // namespace studio
