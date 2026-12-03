#include "FreezeHistoryWindow.h"
#include <algorithm>

namespace studio
{
using namespace juce;
namespace
{
class HistoryPanel final : public Component, private ListBoxModel
{
  public:
    HistoryPanel(String track, std::vector<freeze::Print> entries, String activeId,
                 FreezeHistoryWindow::Actions a)
        : name(std::move(track)), prints(std::move(entries)), active(std::move(activeId)),
          actions(std::move(a)), rows("Retained prints", this)
    {
        setName("Freeze history");
        setOpaque(true);
        addAndMakeVisible(rows);
        rows.setRowHeight(53);
        rows.setMultipleSelectionEnabled(true);
        rows.setColour(ListBox::backgroundColourId, ui::panel);
        rows.setOutlineThickness(0);
        for (auto *b : {&activate, &keep, &reveal, &compare, &recover})
            addAndMakeVisible(b);
        activate.setTitle("Use selected freeze print");
        keep.setTitle("Add selected print as muted audio");
        reveal.setTitle("Reveal selected freeze print");
        compare.setTitle("Compare two retained prints");
        activate.onClick = [this]
        {
            if (auto *p = one())
                actions.activate(*p);
        };
        recover.setTitle("Save the editable source mix used for this print");
        recover.setTooltip("Create a new session beside your mix with the exact notes, plug-ins and mixer "
                           "settings used to print this performance.");
        recover.onClick = [this]
        {
            if (auto *p = one())
                actions.recover(*p);
        };
        keep.onClick = [this]
        {
            if (auto *p = one())
                actions.keep(*p);
        };
        reveal.onClick = [this]
        {
            if (auto *p = one())
                actions.reveal(*p);
        };
        compare.onClick = [this] { compareOutputs(); };
        if (!prints.empty())
            rows.selectRow(0);
        selectedRowsChanged(0);
        setSize(724, 418);
    }
    ~HistoryPanel() override
    {
        rows.setModel(nullptr);
    }
    void resized() override
    {
        auto r = getLocalBounds().reduced(16, 11);
        heading = r.removeFromTop(59);
        auto buttons = r.removeFromBottom(42).reduced(0, 5);
        activate.setBounds(buttons.removeFromLeft(108));
        buttons.removeFromLeft(6);
        keep.setBounds(buttons.removeFromLeft(165));
        buttons.removeFromLeft(6);
        compare.setBounds(buttons.removeFromLeft(122));
        reveal.setBounds(buttons.removeFromRight(79));
        auto top = heading;
        recover.setBounds(top.removeFromRight(136).removeFromTop(30));
        rows.setBounds(r.reduced(0, 3));
        rows.setVisible(!prints.empty());
    }
    void paint(Graphics &g) override
    {
        g.fillAll(ui::bg);
        auto t = heading.withTrimmedRight(144);
        ui::label(g, "Freeze history", t.removeFromTop(30), 24, ui::text, true);
        ui::label(g,
                  name + "   /   " + String(int(prints.size())) +
                      (prints.size() == 1 ? " retained print" : " retained prints"),
                  t, 14, ui::dim);
        if (prints.empty())
            ui::label(g, "Freeze this track to retain its first print.", getLocalBounds().reduced(16), 15,
                      ui::dim, false, Justification::centred);
    }

  private:
    void compareOutputs()
    {
        const auto [a, b] = comparison();
        if (!a || !b || !actions.compare)
            return;
        PopupMenu menu;
        menu.addItem(1, "Main");
        for (const auto &output : a->state.outputs)
        {
            const auto &other = b->state.outputs;
            if (std::none_of(other.begin(), other.end(), [&](const auto &bus) { return bus.bus == output.bus; }))
                continue;
            menu.addItem(output.bus + 1, output.name.isNotEmpty() ? output.name : "Output " + String(output.bus));
        }
        if (menu.getNumItems() == 1)
        {
            actions.compare(*a, *b, 0);
            return;
        }
        menu.showMenuAsync(PopupMenu::Options().withTargetComponent(&compare),
                           [safe = SafePointer<HistoryPanel>(this), first = *a, second = *b](int choice)
        {
            if (safe && choice > 0)
                safe->actions.compare(first, second, choice - 1);
        });
    }
    const freeze::Print *one() const
    {
        const int i = rows.getSelectedRow();
        return rows.getNumSelectedRows() == 1 && isPositiveAndBelow(i, int(prints.size()))
                   ? &prints[size_t(i)]
                   : nullptr;
    }
    std::pair<const freeze::Print *, const freeze::Print *> comparison() const
    {
        if (rows.getNumSelectedRows() == 2)
            return {&prints[size_t(rows.getSelectedRow(0))], &prints[size_t(rows.getSelectedRow(1))]};
        if (auto *p = one(); p && p->state.id != active)
            for (const auto &old : prints)
                if (old.state.id == active)
                    return {&old, p};
        return {};
    }
    int getNumRows() override
    {
        return int(prints.size());
    }
    String getNameForRow(int i) override
    {
        if (!isPositiveAndBelow(i, getNumRows()))
            return {};
        auto &p = prints[size_t(i)];
        return p.stage + " " + p.created + (p.state.id == active ? " active" : "");
    }
    void selectedRowsChanged(int) override
    {
        auto *p = one();
        activate.setEnabled(p && p->state.id != active);
        keep.setEnabled(p);
        const bool multipleOutputs = p && !p->state.outputs.empty();
        keep.setButtonText(multipleOutputs ? "Add muted tracks" : "Add muted audio track");
        keep.setTitle(multipleOutputs ? "Add all selected print outputs as muted audio"
                                      : "Add selected print as muted audio");
        reveal.setEnabled(p);
        recover.setEnabled(p && p->sessionSha256.isNotEmpty());
        compare.setEnabled(comparison().first != nullptr);
    }
    void paintListBoxItem(int i, Graphics &g, int w, int h, bool selected) override
    {
        if (!isPositiveAndBelow(i, getNumRows()))
            return;
        auto &p = prints[size_t(i)];
        g.fillAll(selected ? Colour(0xff2c3443) : ui::panel);
        auto r = Rectangle<int>(11, 1, w - 22, h - 2);
        auto bottom = r.removeFromBottom(23);
        auto right = r.removeFromRight(105);
        ui::label(g, p.stage, r, 15, ui::text, true);
        ui::label(g, p.state.id == active ? "Active print" : "", right, 12, ui::mint, true,
                  Justification::centredRight);
        const auto timestamp = Time::fromISO8601(p.created);
        ui::label(g, timestamp.toString(true, true, true, true), bottom.removeFromLeft(225), 12, ui::dim);
        ui::label(g,
                  String(double(p.state.frames) / p.state.sampleRate, 2) + " s   /   " +
                      String(p.state.sampleRate * .001, 1) + " kHz   /   Stereo float",
                  bottom, 12, ui::dim);
        g.setColour(ui::line);
        g.drawHorizontalLine(h - 1, 9.f, float(w - 9));
    }
    String name;
    std::vector<freeze::Print> prints;
    String active;
    FreezeHistoryWindow::Actions actions;
    ListBox rows;
    ui::Button activate{"Use print"}, keep{"Add muted audio track"}, reveal{"Reveal"},
        compare{"Compare prints"}, recover{"Save source mix"};
    Rectangle<int> heading;
};
} // namespace
FreezeHistoryWindow::FreezeHistoryWindow(String trackName, std::vector<freeze::Print> prints, String active,
                                         Actions actions, Component &owner)
    : DocumentWindow("Freeze history", ui::panel, closeButton)
{
    setUsingNativeTitleBar(true);
    setContentOwned(
        new HistoryPanel(std::move(trackName), std::move(prints), std::move(active), std::move(actions)),
        true);
    setResizable(true, false);
    setResizeLimits(570, 280, 1200, 800);
    centreAroundComponent(&owner, 724, 418);
    setVisible(true);
}
} // namespace studio
