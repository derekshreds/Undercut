#include "ExampleBrowser.h"
#include "BeatReferencePlayer.h"
#include "Theme.h"

namespace studio
{
using namespace juce;

namespace
{
String previewTime(double seconds)
{
    const auto hundredths = roundToInt(seconds * 100.);
    const auto withinMinute = (hundredths / 100) % 60;
    return String(hundredths / 6000) + ":" + String(withinMinute).paddedLeft('0', 2) +
           "." + String(hundredths % 100).paddedLeft('0', 2);
}
}

class ExampleBrowser::Panel final : public Component, private ListBoxModel, private Timer
{
  public:
    Panel(std::vector<Entry> pages, AudioDeviceManager& devices, std::function<bool()> begin)
        : entries(std::move(pages)), player(devices), beginAudition(std::move(begin))
    {
        for (auto* component : std::initializer_list<Component*>{&search, &list, &listen, &open, &status,
                                                                 &position, &elapsed, &cues})
            addAndMakeVisible(component);
        search.setTitle("Search examples");
        search.setTextToShowWhenEmpty("Search by project, style or technique", ui::dim);
        search.setFont(brand::font(15));
        search.setExplicitFocusOrder(1);
        search.onTextChange = [this] { filter(); };
        search.onEscapeKey = [this] { search.setText({}); };
        search.onReturnKey = [this] { choose(list.getSelectedRow()); };
        list.setTitle("Example projects");
        list.setRowHeight(52);
        list.setColour(ListBox::backgroundColourId, ui::bg);
        list.setOutlineThickness(1);
        list.setColour(ListBox::outlineColourId, ui::line);
        list.setExplicitFocusOrder(2);
        position.setSliderStyle(Slider::LinearHorizontal);
        position.setTextBoxStyle(Slider::NoTextBox, false, 0, 0);
        position.setTitle("Preview position");
        position.setTooltip("Seek within the listening preview.");
        position.setExplicitFocusOrder(3);
        position.setRange(0., 1.);
        position.setScrollWheelEnabled(false);
        position.textFromValueFunction = previewTime;
        position.onDragStart = [this] { dragging = true; };
        position.onDragEnd = [this] { dragging = false; };
        position.onValueChange = [this] {
            if (listening) seek(position.getValue());
        };
        elapsed.setColour(Label::textColourId, ui::dim);
        elapsed.setFont(brand::font(13));
        elapsed.setTitle("Preview elapsed time");
        cues.setExplicitFocusOrder(4);
        cues.setTooltip("Play from a marked passage in this preview.");
        cues.onClick = [this] { showCues(); };
        listen.setExplicitFocusOrder(5);
        listen.onClick = [this] {
            if (listening) stopAudition();
            else playFrom(0.);
        };
        open.setExplicitFocusOrder(6);
        open.primary = true;
        open.onClick = [this] { choose(list.getSelectedRow()); };
        status.setColour(Label::textColourId, ui::dim);
        status.setFont(brand::font(13));
        player.setGuide({}, false);
        filter();
        setSize(676, 540);
    }

    ~Panel() override
    {
        stopAudition();
        list.setModel(nullptr);
    }

    void focusSearch() { search.grabKeyboardFocus(); }

    void stopAudition()
    {
        stopTimer();
        player.stop();
        if (listening)
        {
            listening = false;
            dragging = false;
            position.setValue(0., dontSendNotification);
            elapsed.setText({}, dontSendNotification);
            status.setText({}, dontSendNotification);
            updateActions();
        }
    }

    void paint(Graphics& g) override { g.fillAll(ui::bg); }

    void resized() override
    {
        auto area = getLocalBounds().reduced(18);
        search.setBounds(area.removeFromTop(34));
        area.removeFromTop(10);
        auto bottom = area.removeFromBottom(34);
        open.setBounds(bottom.removeFromRight(154));
        bottom.removeFromRight(8);
        listen.setBounds(bottom.removeFromRight(134));
        status.setBounds(bottom);
        area.removeFromBottom(10);
        if (position.isVisible())
        {
            auto preview = area.removeFromBottom(30);
            if (cues.isVisible())
            {
                cues.setBounds(preview.removeFromRight(122));
                preview.removeFromRight(8);
            }
            elapsed.setBounds(preview.removeFromLeft(146));
            position.setBounds(preview);
            area.removeFromBottom(8);
        }
        list.setBounds(area);
    }

  private:
    const Entry* at(int row) const
    {
        return isPositiveAndBelow(row, int(visible.size())) ? &entries[visible[size_t(row)]] : nullptr;
    }
    int getNumRows() override { return int(visible.size()); }

    String getNameForRow(int row) override
    {
        const auto* item = at(row);
        return item ? item->name + ", " + item->details : String{};
    }

    void paintListBoxItem(int row, Graphics& g, int width, int height, bool selected) override
    {
        const auto* item = at(row);
        if (!item) return;
        g.setColour(selected ? Colour(0xff302e42) : row % 2 == 0 ? ui::panel : ui::bg);
        g.fillAll();
        if (selected)
        {
            g.setColour(ui::accent);
            g.fillRect(0, 1, 2, height - 2);
        }
        auto rowArea = Rectangle<int>{12, 4, width - 24, height - 8};
        ui::label(g, item->name, rowArea.removeFromTop(23), 16, ui::text, true);
        ui::label(g, item->details, rowArea, 13, ui::dim);
    }

    void filter()
    {
        const auto previous = at(list.getSelectedRow());
        const auto words = StringArray::fromTokens(search.getText().toLowerCase(), " \t\r\n", "");
        visible.clear();
        int keep = -1;
        for (size_t i = 0; i < entries.size(); ++i)
        {
            const auto& item = entries[i];
            const auto text = (item.name + " " + item.details).toLowerCase();
            if (!std::all_of(words.begin(), words.end(), [&](const auto& word) { return text.contains(word); })) continue;
            if (&item == previous) keep = int(visible.size());
            visible.push_back(i);
        }
        {
            const ScopedValueSetter<bool> guard(filtering, true);
            list.deselectAllRows();
            list.updateContent();
            if (!visible.empty()) list.selectRow(keep >= 0 ? keep : 0);
        }
        if (at(list.getSelectedRow()) != previous)
        {
            stopAudition();
            status.setText(visible.empty() ? "No matching examples" : String{}, dontSendNotification);
        }
        updateActions();
    }

    void selectedRowsChanged(int) override
    {
        if (filtering) return;
        stopAudition();
        status.setText({}, dontSendNotification);
        updateActions();
    }

    void updateActions()
    {
        const auto* item = at(list.getSelectedRow());
        const bool hasPreview = item && item->preview.existsAsFile() && !item->preview.isSymbolicLink();
        open.setButtonText(item && item->freshCopy ? "Open editable copy" : "Open project");
        open.setEnabled(item != nullptr);
        listen.setButtonText(listening ? "Stop preview" : "Play preview");
        listen.glyph = listening ? ui::Icon::stop : ui::Icon::play;
        listen.setEnabled(hasPreview);
        const bool hasCues = hasPreview && !item->cues.empty();
        const bool layoutChanged = position.isVisible() != hasPreview || cues.isVisible() != hasCues;
        position.setVisible(hasPreview);
        position.setEnabled(listening);
        elapsed.setVisible(listening);
        cues.setVisible(hasCues);
        if (layoutChanged) resized();
    }

    void choose(int row)
    {
        const auto* item = at(row);
        if (!item) return;
        stopAudition();
        auto action = item->open;
        if (action) action();
    }
    void listBoxItemDoubleClicked(int row, const MouseEvent&) override { choose(row); }
    void returnKeyPressed(int row) override { choose(row); }

    void showCues()
    {
        const auto* item = at(list.getSelectedRow());
        if (!item || item->cues.empty()) return;
        PopupMenu menu;
        for (const auto& cue : item->cues)
            menu.addItem(cue.name + " (" + previewTime(cue.seconds) + ")", [safe = SafePointer<Panel>(this), item, cue] {
                if (safe && safe->isShowing() && safe->at(safe->list.getSelectedRow()) == item)
                    safe->playFrom(cue.seconds);
            });
        menu.showMenuAsync(PopupMenu::Options{}.withTargetComponent(cues));
    }

    void playFrom(double seconds)
    {
        const auto* item = at(list.getSelectedRow());
        if (!item || !item->preview.existsAsFile() || item->preview.isSymbolicLink()) return;
        if (listening && player.playing())
        {
            seek(seconds);
            return;
        }
        stopAudition();
        if (!beginAudition || !beginAudition())
        {
            status.setText("Finish recording before previewing.", dontSendNotification);
            return;
        }
        auto result = player.load(item->preview);
        if (result.wasOk() && seconds >= player.length())
            result = Result::fail("This cue is beyond the end of the preview.");
        if (result.wasOk()) result = player.play(seconds);
        if (result.failed()) { status.setText(result.getErrorMessage(), dontSendNotification); return; }
        listening = true;
        position.setRange(0., player.length());
        refreshPosition(seconds);
        status.setText("Listening to " + item->name, dontSendNotification);
        updateActions();
        startTimerHz(8);
    }

    void seek(double seconds)
    {
        player.seek(seconds);
        refreshPosition(seconds);
    }

    void refreshPosition(double seconds)
    {
        if (!dragging) position.setValue(seconds, dontSendNotification);
        elapsed.setText(previewTime(seconds) + " / " + previewTime(player.length()), dontSendNotification);
    }

    void timerCallback() override
    {
        if (!player.playing()) stopAudition();
        else if (!dragging) refreshPosition(player.position());
    }

    std::vector<Entry> entries;
    std::vector<size_t> visible;
    BeatReferencePlayer player;
    std::function<bool()> beginAudition;
    TextEditor search;
    ListBox list{"Example projects", this};
    ui::Button listen{"Play preview", ui::Icon::play}, open{"Open project"}, cues{"Preview cues", ui::Icon::caret};
    Label status, elapsed;
    Slider position;
    bool filtering = false, listening = false, dragging = false;
};

ExampleBrowser::ExampleBrowser(std::vector<Entry> entries, AudioDeviceManager& devices, std::function<bool()> begin)
    : DocumentWindow("Example projects", ui::bg, closeButton)
{
    setUsingNativeTitleBar(true);
    setResizable(true, false);
    setResizeLimits(520, 370, 1060, 860);
    panel = new Panel(std::move(entries), devices, std::move(begin));
    setContentOwned(panel, true);
    centreWithSize(676, 540);
    setVisible(true);
    panel->focusSearch();
}

ExampleBrowser::~ExampleBrowser() { stopAudition(); }
void ExampleBrowser::stopAudition() { panel->stopAudition(); }

void ExampleBrowser::closeButtonPressed()
{
    stopAudition();
    setVisible(false);
}
} // namespace studio
