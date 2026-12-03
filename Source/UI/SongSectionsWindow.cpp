#include "SongSectionsWindow.h"
#include "../Model/SectionEdit.h"
#include "../Model/Timeline.h"
#include "ReportPlayback.h"
#include "Theme.h"
#include <atomic>
#include <map>

namespace studio
{
using namespace juce;
namespace
{
const Colour canvas{0xff11171b}, card{0xff182128}, rowBase{0xff131b22}, border{0xff324149},
    primaryText{0xffeff4ee}, secondaryText{0xffa6b6bb}, aqua{0xff77ddc2}, apricot{0xffedba84};
const String dot = String::fromUTF8("  ·  ");
const std::array<std::pair<const char *, uint32>, 9> palette{{{"Mint", 0xff70d6b5},
                                                              {"Violet", 0xffa799ed},
                                                              {"Amber", 0xffefbd72},
                                                              {"Coral", 0xffea997f},
                                                              {"Azure", 0xff7eaff2},
                                                              {"Rose", 0xffe89ac3},
                                                              {"Cyan", 0xff72cdd7},
                                                              {"Lime", 0xffbbd083},
                                                              {"Slate", 0xff9fabbc}}};
void text(Graphics &g, const String &s, Rectangle<int> r, float size, Colour colour, bool bold = false,
          Justification a = Justification::centredLeft)
{
    g.setColour(colour);
    g.setFont(brand::font(size, bold));
    g.drawText(s, r, a, true);
}
void mono(Graphics &g, const String &s, Rectangle<int> r, float size, Colour colour,
          Justification a = Justification::centredLeft)
{
    g.setColour(colour);
    g.setFont(brand::mono(size));
    g.drawText(s, r, a, true);
}
void control(ui::Button &b, const String &id, const String &tip)
{
    b.setTitle(id);
    b.setTooltip(tip);
    b.setWantsKeyboardFocus(true);
}
void field(TextEditor &e, const String &title)
{
    e.setTitle(title);
    e.setSelectAllWhenFocused(true);
    e.setFont(brand::font(13.5f));
    e.setColour(TextEditor::textColourId, primaryText);
    e.setColour(TextEditor::backgroundColourId, rowBase);
    e.setColour(TextEditor::outlineColourId, border);
    e.setColour(TextEditor::focusedOutlineColourId, aqua);
}
void box(ComboBox &e, const String &title)
{
    e.setTitle(title);
    e.setColour(ComboBox::backgroundColourId, rowBase);
    e.setColour(ComboBox::textColourId, primaryText);
    e.setColour(ComboBox::outlineColourId, border);
}
int findSection(const Session &s, const String &id)
{
    for (size_t i = 0; i < s.sections.size(); ++i)
        if (s.sections[i].id == id)
            return int(i);
    return -1;
}
ThreadPool &sectionWorker()
{
    static ThreadPool p(2);
    return p;
}
struct OrderJob
{
    enum class Kind
    {
        publish,
        buildPreview,
        rendering
    };
    Kind kind;
    File project,
        wave = File::getSpecialLocation(File::tempDirectory)
                   .getChildFile("Undercut-section-order-" + Uuid().toString() + ".wav"),
        published;
    String error;
    std::unique_ptr<Session> derived;
    std::atomic<bool> done{false};
    std::uint64_t revision = 0, edit = 0;
    bool wanted = true;
    RenderReport report;
    explicit OrderJob(Kind k) : kind(k) {}
    ~OrderJob() { wave.deleteFile(); }
};
} // namespace
class SongSectionsWindow::Panel final : public Component, public DragAndDropContainer, private Timer
{
    struct Draft
    {
        String id, name;
        std::vector<String> order;
        bool timeline = false;
    };
    class Rows final : public ListBox, private ListBoxModel, public DragAndDropTarget
    {
      public:
        Rows(Panel &p, bool isChain)
            : ListBox(isChain ? "Performance order" : "Song sections", nullptr), owner(p), chain(isChain)
        {
            setTitle(isChain ? "Performance order list" : "Song sections list");
            setRowHeight(45);
            setOutlineThickness(0);
            setMultipleSelectionEnabled(false);
            setColour(ListBox::backgroundColourId, rowBase);
            setWantsKeyboardFocus(true);
        }
        void attach() { setModel(this); }
        ~Rows() override { setModel(nullptr); }
        int getNumRows() override
        {
            return chain ? int(owner.draft.order.size()) : int(owner.session.sections.size());
        }
        String getNameForRow(int row) override { return owner.rowName(chain, row); }
        String getTooltipForRow(int n) override
        {
            return owner.rowName(chain, n) +
                   (chain ? " / drag to reorder" : " / drag into the performance order");
        }
        void paintListBoxItem(int n, Graphics &g, int w, int h, bool selected) override
        {
            owner.paintRow(chain, n, g, w, h, selected);
        }
        void selectedRowsChanged(int n) override
        {
            if (owner.loading)
                return;
            if (chain)
                owner.selectStep(n);
            else
                owner.selectSection(n);
        }
        void listBoxItemDoubleClicked(int n, const MouseEvent &) override
        {
            if (chain)
                owner.locateStep(n);
            else
                owner.locate(false);
        }
        void returnKeyPressed(int n) override
        {
            if (chain)
                owner.locateStep(n);
            else
                owner.append();
        }
        void deleteKeyPressed(int n) override
        {
            if (chain)
                owner.removeStep(n);
            else
                owner.removeSection();
        }
        var getDragSourceDescription(const SparseSet<int> &selected) override
        {
            if (selected.isEmpty())
                return {};
            auto n = selected[0];
            if (n < 0 || n >= getNumRows())
                return {};
            return owner.dragTag(chain, n);
        }
        bool isInterestedInDragSource(const SourceDetails &d) override
        {
            return chain && owner.canChangeDraft() && d.description.toString().startsWith(owner.token + "/");
        }
        void itemDragMove(const SourceDetails &d) override
        {
            insertAt = insertion(d.localPosition.y);
            repaint();
        }
        void itemDragExit(const SourceDetails &) override
        {
            insertAt = -1;
            repaint();
        }
        void itemDropped(const SourceDetails &d) override
        {
            auto target = insertion(d.localPosition.y);
            insertAt = -1;
            owner.drop(d.description.toString(), target);
            repaint();
        }
        void paintOverChildren(Graphics &g) override
        {
            ListBox::paintOverChildren(g);
            if (getNumRows() == 0)
                text(g, chain ? "Append or drag sections here." : "Add the first section or use track clips.",
                     getLocalBounds().reduced(7), 12, secondaryText, false, Justification::centred);
            if (insertAt < 0)
                return;
            auto y = insertAt == getNumRows() && insertAt > 0 ? getRowPosition(insertAt - 1, true).getBottom()
                                                              : getRowPosition(insertAt, true).getY();
            g.setColour(aqua);
            g.fillRect(2, jlimit(0, jmax(0, getHeight() - 2), y), jmax(0, getWidth() - 4), 2);
        }

      private:
        int insertion(int y)
        {
            int n = getRowContainingPosition(5, y);
            if (n < 0)
                return y < 0 ? 0 : getNumRows();
            return jlimit(0, getNumRows(), n + (y >= getRowPosition(n, true).getCentreY() ? 1 : 0));
        }
        Panel &owner;
        bool chain;
        int insertAt = -1;
    };

  public:
    Panel(Session &s, AudioDeviceManager &device, SongSectionActions callbacks)
        : session(s), actions(std::move(callbacks)), clock(s), player(device), source(*this, false),
          steps(*this, true)
    {
        setTitle("Song sections workspace");
        setOpaque(true);
        setWantsKeyboardFocus(true);
        for (auto *c : std::initializer_list<Component *>{
                 &source,       &steps,      &newMarker, &fromTrack,  &locateButton, &loopButton, &appendButton, &moveHere,
                 &removeMarker, &saveMarker, &name,      &boundary,   &colour,       &orderName,  &orders,
                 &saveOrder,    &up,         &down,      &repeat,     &omit,         &create,     &open,
                 &listen,       &thaw,       &exports,   &statusLabel})
            addAndMakeVisible(c);
        control(newMarker, "New song section", "Prepare a new marker. The first section starts at beat zero.");
        control(
            fromTrack, "Use selected track's clips",
            "Start an empty section lane from the names and starting positions of the selected track's clips.");
        control(locateButton, "Locate selected section", "Seek to this source section.");
        control(loopButton, "Loop selected section", "Set the project loop to this section.");
        control(appendButton, "Append selected section",
                "Insert this source after the selected order step. You can also drag a section into the order.");
        control(moveHere, "Move selected section in this arrangement",
                "Swap this section and a neighbor, including their clips, automation and conductor changes.");
        control(saveMarker, "Apply section marker", "Save this section's name, boundary and color.");
        control(removeMarker, "Remove section marker",
                "Remove this boundary from the source and existing saved orders.");
        control(saveOrder, "Save performance order", "Store this named order in the source session.");
        control(up, "Move performance step up", "Move the selected occurrence earlier.");
        control(down, "Move performance step down", "Move the selected occurrence later.");
        control(repeat, "Repeat performance step", "Add another copy of the selected occurrence.");
        control(omit, "Remove performance step", "Omit only the selected occurrence from this order.");
        control(create, "Create arrangement version",
                "Publish a new playable session beside the source. Original clips and files remain available.");
        control(open, "Open arrangement version", "Open the most recently created arrangement version.");
        control(listen, "Preview performance order",
                "Render the chosen order privately and audition the complete mix, including its instruments and "
                "effects.");
        control(thaw, "Thaw frozen tracks in new arrangement",
                "Use the editable source tracks for this preview or new version. The source project retains its "
                "frozen prints.");
        control(exports, "Export song sections", "Open the project's section export controls.");
        field(name, "Section name");
        field(boundary, "Section start position");
        field(orderName, "Performance order name");
        name.setInputRestrictions(160);
        orderName.setInputRestrictions(160);
        boundary.setInputRestrictions(24, "0123456789.+");
        boundary.setTooltip("Project bar.beat.tick, or +quarter-note beats from the song start.");
        box(colour, "Section color");
        for (size_t i = 0; i < palette.size(); ++i)
            colour.addItem(palette[i].first, int(i) + 1);
        colour.setEditableText(true);
        colour.setTooltip("Select a palette color or type #RRGGBB.");
        box(orders, "Saved performance orders");
        orderName.setTextToShowWhenEmpty("Order / version name", secondaryText);
        orderName.setTooltip("Name for the saved order and separate arrangement version.");
        thaw.setClickingTogglesState(true);
        create.primary = true;
        newMarker.onClick = [this] { newSection(); };
        fromTrack.onClick = [this] { importLabels(); };
        locateButton.onClick = [this] { locate(false); };
        loopButton.onClick = [this] { locate(true); };
        appendButton.onClick = [this] { append(); };
        moveHere.onClick = [this] { showMoveMenu(); };
        saveMarker.onClick = [this] { applyMarker(); };
        removeMarker.onClick = [this] { removeSection(); };
        name.onReturnKey = boundary.onReturnKey = [this] { applyMarker(); };
        orderName.onReturnKey = [this] { storeOrder(); };
        orderName.onTextChange = [this]
        {
            if (!loading)
            {
                draft.name = orderName.getText();
                nameEdited = true;
            }
        };
        orders.onChange = [this]
        {
            if (!loading)
                chooseOrder(orders.getSelectedId());
        };
        up.onClick = [this] { moveStep(step, -1); };
        down.onClick = [this] { moveStep(step, 1); };
        repeat.onClick = [this] { repeatStep(); };
        omit.onClick = [this] { removeStep(step); };
        saveOrder.onClick = [this] { storeOrder(); };
        create.onClick = [this] { run(true); };
        listen.onClick = [this]
        {
            if (player.playing() || wantPlay)
                stopPreview();
            else
                run(false);
        };
        open.onClick = [this]
        {
            if (!published.existsAsFile() || !actions.openVersion)
                return;
            auto callback = actions.openVersion;
            const auto target = published;
            stopPreview();
            callback(target);
        };
        exports.onClick = [this]
        {
            if (actions.exportSections)
                actions.exportSections();
        };
        thaw.onClick = [this]
        {
            thaw.active = thaw.getToggleState();
            invalidatePreview();
            updateButtons();
        };
        statusLabel.setTitle("Song sections status");
        statusLabel.setFont(brand::font(12));
        statusLabel.setColour(Label::textColourId, secondaryText);
        statusLabel.setBorderSize({});
        source.attach();
        steps.attach();
        setSize(988, 590);
        refresh();
        startTimerHz(12);
    }
    ~Panel() override
    {
        stopTimer();
        stopPreview();
        work.reset();
        source.setModel(nullptr);
        steps.setModel(nullptr);
    }
    void refresh()
    {
        const auto key = sessionFile(session);
        const bool switched = key != project;
        if (!switched && actions.revision && revision != actions.revision())
            invalidatePreview();
        if (switched)
        {
            nameEdited = false;
            thaw.setToggleState(false, dontSendNotification);
            project = key;
            chosen = {};
            movingSection = false;
            step = -1;
            draft = {};
            back.clear();
            forward.clear();
            published = File{};
            work.reset();
            savedId = {};
            draft.timeline = true;
            draft.name = "Performance edit";
            stopPreview();
        }
        clock = ConductorMap(session);
        byId.clear();
        for (size_t i = 0; i < session.sections.size(); ++i)
            byId[session.sections[i].id] = int(i);
        if (switched || draft.timeline)
        {
            draft.order.clear();
            for (auto &mark : session.sections)
                draft.order.push_back(mark.id);
        }
        else
            draft.order.erase(std::remove_if(draft.order.begin(), draft.order.end(),
                                             [this](auto &id) { return !byId.count(id); }),
                              draft.order.end());
        if (!switched && !savedId.isEmpty() && back.empty() && !nameEdited)
        {
            auto it = std::find_if(session.sectionOrders.begin(), session.sectionOrders.end(),
                                   [this](auto &o) { return o.id == savedId; });
            if (it != session.sectionOrders.end())
            {
                draft.id = it->id;
                draft.name = it->name;
                draft.order = it->sections;
            }
            else
                savedId.clear();
        }
        {
            ScopedValueSetter<bool> hold(loading, true);
            orders.clear(dontSendNotification);
            orders.addItem("Timeline order", 1);
            orders.addItem("New empty order", 2);
            if (!session.sectionOrders.empty())
                orders.addSeparator();
            int idx = 0, selected = draft.timeline ? 1 : 0;
            for (auto &o : session.sectionOrders)
            {
                orders.addItem(o.name, 100 + idx);
                if (o.id == savedId)
                    selected = 100 + idx;
                ++idx;
            }
            if (!draft.timeline)
            {
                orders.addSeparator();
                orders.addItem("Duplicate current order", 3);
            }
            orders.setTextWhenNothingSelected("Custom order");
            orders.setSelectedId(selected, dontSendNotification);
            orderName.setText(draft.name, false);
            source.updateContent();
            steps.updateContent();
        }
        if (!session.sections.empty())
        {
            int i = index(chosen);
            selectSection(i >= 0 ? i : 0);
        }
        else
        {
            chosen.clear();
            newSection(false);
        }
        step = draft.order.empty() ? -1 : jlimit(0, int(draft.order.size()) - 1, jmax(0, step));
        updateOrder();
        if (switched)
            message("Select a source section, then append it or drag it into the order.");
        revision = actions.revision ? actions.revision() : 0;
        resized();
        repaint();
    }
    void choose(const String &id)
    {
        auto i = index(id);
        if (i >= 0)
            selectSection(i);
    }
    void stopPreview()
    {
        wantPlay = false;
        player.stop();
        listen.active = false;
        listen.setButtonText("Preview order");
        listen.repaint();
    }
    void dismiss()
    {
        stopPreview();
        cache.reset();
        if (work && work->kind != OrderJob::Kind::publish)
            work.reset();
    }
    void paint(Graphics &g) override;
    void resized() override;
    bool keyPressed(const KeyPress &k) override;
    void mouseDown(const MouseEvent &e) override
    {
        if (!strip.contains(e.getPosition()) || times.empty() || times.back() <= 0)
            return;
        const auto t = (e.x - strip.getX()) * times.back() / jmax(1, strip.getWidth());
        const int i = int(std::upper_bound(times.begin(), times.end(), t) - times.begin()) - 1;
        selectStep(jlimit(0, int(draft.order.size()) - 1, i));
    }

  private:
    Session &session;
    SongSectionActions actions;
    ConductorMap clock;
    ReportPlayback player;
    File project, published;
    const String token = Uuid().toString();
    Draft draft;
    Rows source, steps;
    TextEditor name, boundary, orderName;
    ComboBox colour, orders;
    Label statusLabel;
    ui::Button newMarker{"New"}, fromTrack{"Use track clips"}, locateButton{"Locate"}, loopButton{"Loop"},
        appendButton{"Append"}, moveHere{"Move here"}, removeMarker{"Delete"}, saveMarker{"Apply"}, up{"Up"}, down{"Down"},
        repeat{"Repeat"}, omit{"Remove"}, saveOrder{"Save order"}, create{"Create version"}, open{"Open version"},
        listen{"Preview order", ui::Icon::play}, thaw{"Thaw in new arrangement"}, exports{"Export sections..."};
    Rectangle<int> left, right, strip, foot;
    String chosen, savedId;
    int step = -1;
    bool creating = true, loading = false, wantPlay = false, nameEdited = false, movingSection = false;
    std::vector<Draft> back, forward;
    std::map<String, int> byId;
    std::vector<double> times;
    std::uint64_t edit = 0, revision = 0;
    bool frozen = false;
    std::shared_ptr<OrderJob> work, cache;
    int index(const String &id) const
    {
        auto it = byId.find(id);
        return it == byId.end() ? -1 : it->second;
    }
    bool allowed() const { return !actions.canEdit || actions.canEdit(); }
    bool canChangeDraft() const { return allowed() && !movingSection && (!work || work->kind != OrderJob::Kind::publish); }
    SongSection *selectedMarker()
    {
        auto n = index(chosen);
        return n >= 0 ? &session.sections[size_t(n)] : nullptr;
    }
    double endBeat(int i) const
    {
        return i + 1 < int(session.sections.size()) ? session.sections[size_t(i + 1)].beat
                                                    : clock.barStart(session.bars);
    }
    void message(const String &s)
    {
        statusLabel.setText(s, dontSendNotification);
        statusLabel.setTooltip(s);
    }
    String rowName(bool chain, int n) const
    {
        int i = chain && isPositiveAndBelow(n, int(draft.order.size())) ? index(draft.order[size_t(n)]) : n;
        if (!isPositiveAndBelow(i, int(session.sections.size())))
            return {};
        const auto &s = session.sections[size_t(i)];
        return s.name + ", " + timeline::musicalPosition(s.beat, clock) +
               (chain ? ", step " + String(n + 1) : "");
    }
    void paintRow(bool chain, int n, Graphics &g, int w, int h, bool selected);
    void selectSection(int n);
    void selectStep(int n);
    void newSection(bool focus = true);
    void applyMarker();
    void removeSection();
    void importLabels();
    void showMoveMenu();
    void moveSection(const String&, SectionMove);
    void locate(bool asLoop);
    void locateStep(int n);
    bool needsThaw() const
    {
        return frozen && (draft.order.size() != session.sections.size() ||
                          !std::equal(draft.order.begin(), draft.order.end(), session.sections.begin(),
                                      [](auto &id, auto &s) { return id == s.id; }));
    }
    void updateButtons();
    void updateOrder();
    void remember();
    void invalidatePreview()
    {
        stopPreview();
        cache.reset();
        ++edit;
    }
    void append();
    void repeatStep();
    void removeStep(int);
    void moveStep(int, int);
    void chooseOrder(int);
    void storeOrder();
    void history(bool redo);
    void drop(const String &, int);
    String dragTag(bool chain, int n) const
    {
        return token + "/" + String(int64(edit)) + "/" + (chain ? "step/" : "source/") +
               (chain ? String(n) : session.sections[size_t(n)].id);
    }
    void run(bool publish);
    void timerCallback() override;
};
void SongSectionsWindow::Panel::selectSection(int n)
{
    if (!isPositiveAndBelow(n, int(session.sections.size())))
        return;
    ScopedValueSetter<bool> hold(loading, true);
    creating = false;
    auto &mark = session.sections[size_t(n)];
    chosen = mark.id;
    source.selectRow(n);
    name.setText(mark.name, false);
    boundary.setText(timeline::musicalPosition(mark.beat, clock), false);
    boundary.setReadOnly(n == 0);
    int id = 0;
    for (size_t i = 0; i < palette.size(); ++i)
        if (Colour(palette[i].second) == mark.colour)
            id = int(i) + 1;
    if (id)
        colour.setSelectedId(id, dontSendNotification);
    else
        colour.setText("#" + mark.colour.toDisplayString(false), dontSendNotification);
    colour.setColour(ComboBox::outlineColourId, mark.colour.withAlpha(.85f));
    updateButtons();
    repaint(left);
}
void SongSectionsWindow::Panel::selectStep(int n)
{
    step = isPositiveAndBelow(n, int(draft.order.size())) ? n : -1;
    ScopedValueSetter<bool> hold(loading, true);
    if (step >= 0)
        steps.selectRow(step);
    else
        steps.deselectAllRows();
    updateButtons();
    repaint(strip);
}
void SongSectionsWindow::Panel::newSection(bool focus)
{
    if (focus && !canChangeDraft())
        return;
    double end = clock.barStart(session.bars);
    double beat = 0;
    if (!session.sections.empty())
    {
        beat = timeline::snap(session, actions.position ? actions.position() : 0., false, clock);
        bool conflict = std::any_of(session.sections.begin(), session.sections.end(),
                                    [&](auto &s) { return std::abs(s.beat - beat) < 1. / 960.; });
        if (beat >= end || conflict)
        {
            int n = index(chosen);
            if (n < 0)
                n = int(session.sections.size()) - 1;
            auto a = session.sections[size_t(n)].beat, b = endBeat(n);
            beat = clock.barStart(clock.barAt(a) + 1);
            if (beat >= b - 1.e-8)
                beat = .5 * (a + b);
        }
    }
    creating = true;
    {
        ScopedValueSetter<bool> hold(loading, true);
        source.deselectAllRows();
        name.setText(session.sections.empty() ? "Intro" : "Section " + String(int(session.sections.size()) + 1),
                     false);
        boundary.setReadOnly(session.sections.empty());
        boundary.setText(timeline::musicalPosition(beat, clock), false);
        colour.setSelectedId(int(session.sections.size() % palette.size()) + 1, dontSendNotification);
    }
    updateButtons();
    if (focus)
    {
        name.grabKeyboardFocus();
        name.selectAll();
    }
    repaint(left);
}
void SongSectionsWindow::Panel::applyMarker()
{
    if (!canChangeDraft())
        return;
    auto pos = boundary.getText().trim();
    std::optional<double> beat;
    if (pos.startsWith("+"))
    {
        auto v = pos.substring(1);
        if (v.containsAnyOf("0123456789") && v.containsOnly("0123456789.") &&
            v.indexOfChar('.') == v.lastIndexOfChar('.'))
            beat = v.getDoubleValue();
    }
    else
        beat = timeline::parseMusicalPosition(pos, clock);
    if (!beat)
    {
        message("Enter a project position as bar.beat.tick or +quarter beats.");
        return;
    }
    SongSection mark;
    if (!creating)
    {
        auto *original = selectedMarker();
        if (!original)
            return;
        mark = *original;
        if (pos == timeline::musicalPosition(mark.beat, clock))
            beat = mark.beat;
    }
    mark.name = name.getText().trim();
    mark.beat = *beat;
    int c = colour.getSelectedId() - 1;
    if (isPositiveAndBelow(c, int(palette.size())))
        mark.colour = Colour(palette[size_t(c)].second);
    else
    {
        auto hex = colour.getText().trim().trimCharactersAtStart("#");
        if (hex.length() != 6 || !hex.containsOnly("0123456789abcdefABCDEF"))
        {
            message("Choose a color or enter six hexadecimal digits.");
            return;
        }
        mark.colour = Colour(0xff000000u | uint32(hex.getHexValue32()));
    }
    if (!creating)
    {
        auto *original = selectedMarker();
        if (original && original->name == mark.name && original->beat == mark.beat &&
            original->colour == mark.colour)
            return;
    }
    auto result = sectionMarkers::put(session, mark);
    if (result.failed())
    {
        message(result.getErrorMessage());
        return;
    }
    chosen = mark.id;
    back.clear();
    forward.clear();
    invalidatePreview();
    if (actions.changed)
        actions.changed();
    refresh();
    message("Saved section " + mark.name + ".");
}
void SongSectionsWindow::Panel::removeSection()
{
    if (creating || !canChangeDraft())
        return;
    auto *mark = selectedMarker();
    if (!mark)
        return;
    auto label = mark->name;
    auto result = sectionMarkers::remove(session, chosen);
    if (result.failed())
    {
        message(result.getErrorMessage());
        return;
    }
    chosen.clear();
    back.clear();
    forward.clear();
    invalidatePreview();
    if (actions.changed)
        actions.changed();
    refresh();
    message("Removed " + label + " from the source sections.");
}
void SongSectionsWindow::Panel::importLabels()
{
    if (!canChangeDraft())
        return;
    const int tr = actions.selectedTrack ? actions.selectedTrack() : -1;
    auto result = sectionMarkers::fromClips(session, tr);
    if (result.failed())
    {
        message(result.getErrorMessage());
        return;
    }
    chosen = session.sections.front().id;
    draft.timeline = true;
    back.clear();
    forward.clear();
    invalidatePreview();
    if (actions.changed)
        actions.changed();
    refresh();
    message("Section names and boundaries were taken from " + session.tracks[size_t(tr)].name + ".");
}
void SongSectionsWindow::Panel::locate(bool looping)
{
    if (creating)
        return;
    int i = index(chosen);
    if (i < 0)
        return;
    stopPreview();
    auto r = sectionMarkers::range(session, chosen);
    if (looping)
    {
        if (actions.loop)
            actions.loop(r);
    }
    else if (actions.seek)
        actions.seek(r.getStart());
}
void SongSectionsWindow::Panel::showMoveMenu()
{
    const auto at = index(chosen);
    if (at < 0 || !canChangeDraft() || !actions.moveSectionHere) return;
    if (actions.canMoveSectionHere && !actions.canMoveSectionHere())
    {
        message("Stop playback and finish any active edit. Thaw frozen tracks before moving sections.");
        return;
    }
    PopupMenu menu;
    menu.addItem(1, "Move section earlier", at > 0);
    menu.addItem(2, "Move section later", at + 1 < int(session.sections.size()));
    menu.showMenuAsync(PopupMenu::Options().withTargetComponent(&moveHere),
        [safe = SafePointer<Panel>(this), project = sessionFile(session), section = chosen](int choice) {
            if (!safe || choice == 0 || sessionFile(safe->session) != project || safe->chosen != section) return;
            safe->moveSection(section, choice == 1 ? SectionMove::earlier : SectionMove::later);
        });
}
void SongSectionsWindow::Panel::moveSection(const String& id, SectionMove direction)
{
    if (!canChangeDraft() || !actions.moveSectionHere) return;
    stopPreview();
    invalidatePreview();
    movingSection = true;
    message("Preparing the section move...");
    updateButtons();
    actions.moveSectionHere(id, direction,
        [safe = SafePointer<Panel>(this), project = sessionFile(session), id, direction](Result installed) {
            if (!safe || sessionFile(safe->session) != project) return;
            safe->movingSection = false;
            if (installed.wasOk())
            {
                safe->chosen = id;
                safe->back.clear();
                safe->forward.clear();
            }
            safe->refresh();
            if (installed.failed()) safe->message(installed.getErrorMessage());
            else if (const auto* mark = safe->selectedMarker())
                safe->message("Moved " + mark->name + (direction == SectionMove::earlier ? " earlier." : " later."));
        });
}
void SongSectionsWindow::Panel::locateStep(int n)
{
    if (!isPositiveAndBelow(n, int(draft.order.size())))
        return;
    int i = index(draft.order[size_t(n)]);
    if (i >= 0)
    {
        selectSection(i);
        locate(false);
    }
}
void SongSectionsWindow::Panel::updateButtons()
{
    const bool editing = canChangeDraft();
    const int n = creating ? -1 : index(chosen);
    const bool chosenStep = isPositiveAndBelow(step, int(draft.order.size()));
    newMarker.setEnabled(editing);
    fromTrack.setEnabled(editing && session.sections.empty() && actions.selectedTrack &&
                         isPositiveAndBelow(actions.selectedTrack(), int(session.tracks.size())));
    removeMarker.setEnabled(editing && n >= 0 && (n > 0 || session.sections.size() == 1));
    saveMarker.setButtonText(creating ? "Add section" : "Apply");
    saveMarker.setEnabled(editing);
    locateButton.setEnabled(n >= 0 && bool(actions.seek));
    loopButton.setEnabled(editing && n >= 0 && bool(actions.loop));
    appendButton.setEnabled(editing && n >= 0 && draft.order.size() < sectionMarkers::maxSteps);
    moveHere.setEnabled(editing && n >= 0 && session.sections.size() > 1 && bool(actions.moveSectionHere));
    up.setEnabled(editing && step > 0);
    down.setEnabled(editing && chosenStep && step + 1 < int(draft.order.size()));
    repeat.setEnabled(editing && chosenStep && draft.order.size() < sectionMarkers::maxSteps);
    omit.setEnabled(editing && chosenStep);
    saveOrder.setEnabled(editing && !draft.order.empty());
    const bool renderable = !draft.order.empty() && (!needsThaw() || thaw.getToggleState());
    create.setEnabled(editing && !work && renderable);
    listen.setEnabled((!work || wantPlay) && renderable && bool(actions.renderPreview));
    open.setEnabled(published != File{} && !work);
    thaw.setVisible(needsThaw());
    thaw.setEnabled(!work);
    exports.setEnabled(!session.sections.empty() && bool(actions.exportSections));
}
void SongSectionsWindow::Panel::updateOrder()
{
    if (!draft.timeline && savedId.isEmpty())
    {
        ScopedValueSetter<bool> hold(loading, true);
        orders.setSelectedId(0, dontSendNotification);
        orders.setTextWhenNothingSelected("Custom order");
        if (orders.indexOfItemId(3) < 0)
        {
            orders.addSeparator();
            orders.addItem("Duplicate current order", 3);
        }
    }
    times.clear();
    times.push_back(0.);
    for (auto &id : draft.order)
    {
        int n = index(id);
        times.push_back(times.back() +
                        (n >= 0 ? clock.secondsBetween(session.sections[size_t(n)].beat, endBeat(n)) : 0.));
    }
    frozen =
        std::any_of(session.tracks.begin(), session.tracks.end(), [](auto &t) { return t.freeze.has_value(); });
    thaw.active = thaw.getToggleState();
    {
        ScopedValueSetter<bool> hold(loading, true);
        steps.updateContent();
        step = draft.order.empty() ? -1 : jlimit(0, int(draft.order.size()) - 1, step);
        if (step >= 0)
            steps.selectRow(step);
        else
            steps.deselectAllRows();
    }
    updateButtons();
    repaint();
}
void SongSectionsWindow::Panel::remember()
{
    if (back.size() >= 40)
        back.erase(back.begin());
    back.push_back(draft);
    forward.clear();
    invalidatePreview();
    draft.timeline = false;
    if (draft.id.isEmpty())
        draft.id = Uuid().toString();
}
void SongSectionsWindow::Panel::append()
{
    if (!canChangeDraft() || creating || !selectedMarker() || draft.order.size() >= sectionMarkers::maxSteps)
        return;
    remember();
    int slot = jlimit(0, int(draft.order.size()), step < 0 ? int(draft.order.size()) : step + 1);
    draft.order.insert(draft.order.begin() + slot, chosen);
    step = slot;
    updateOrder();
}
void SongSectionsWindow::Panel::repeatStep()
{
    if (!canChangeDraft() || !isPositiveAndBelow(step, int(draft.order.size())) ||
        draft.order.size() >= sectionMarkers::maxSteps)
        return;
    auto id = draft.order[size_t(step)];
    remember();
    draft.order.insert(draft.order.begin() + step + 1, id);
    ++step;
    updateOrder();
}
void SongSectionsWindow::Panel::removeStep(int n)
{
    if (!canChangeDraft() || !isPositiveAndBelow(n, int(draft.order.size())))
        return;
    remember();
    draft.order.erase(draft.order.begin() + n);
    step = jmin(n, int(draft.order.size()) - 1);
    updateOrder();
}
void SongSectionsWindow::Panel::moveStep(int n, int distance)
{
    int to = n + distance;
    if (!canChangeDraft() || !isPositiveAndBelow(n, int(draft.order.size())) ||
        !isPositiveAndBelow(to, int(draft.order.size())))
        return;
    remember();
    std::swap(draft.order[size_t(n)], draft.order[size_t(to)]);
    step = to;
    updateOrder();
}
void SongSectionsWindow::Panel::drop(const String &tag, int target)
{
    if (!canChangeDraft())
        return;
    auto parts = StringArray::fromTokens(tag, "/", "");
    if (parts.size() != 4 || parts[0] != token || parts[1] != String(int64(edit)))
        return;
    int to = jlimit(0, int(draft.order.size()), target);
    if (parts[2] == "source" && index(parts[3]) >= 0 && draft.order.size() < sectionMarkers::maxSteps)
    {
        remember();
        draft.order.insert(draft.order.begin() + to, parts[3]);
        step = to;
    }
    else if (parts[2] == "step")
    {
        auto from = parts[3].getIntValue();
        if (!isPositiveAndBelow(from, int(draft.order.size())))
            return;
        if (to > from)
            --to;
        if (to == from)
            return;
        auto moved = draft.order[size_t(from)];
        remember();
        draft.order.erase(draft.order.begin() + from);
        draft.order.insert(draft.order.begin() + to, moved);
        step = to;
    }
    else
        return;
    updateOrder();
}
void SongSectionsWindow::Panel::chooseOrder(int id)
{
    if (id == 0 || !canChangeDraft())
        return;
    remember();
    nameEdited = false;
    if (id == 1)
    {
        draft = {};
        draft.timeline = true;
        draft.name = "Performance edit";
        for (auto &s : session.sections)
            draft.order.push_back(s.id);
        savedId.clear();
    }
    else if (id == 2)
    {
        draft = {};
        draft.id = Uuid().toString();
        draft.name = "New performance";
        savedId.clear();
    }
    else if (id == 3)
    {
        draft.id = Uuid().toString();
        draft.name += " copy";
        savedId.clear();
    }
    else if (isPositiveAndBelow(id - 100, int(session.sectionOrders.size())))
    {
        const auto &o = session.sectionOrders[size_t(id - 100)];
        draft = {o.id, o.name, o.sections, false};
        savedId = o.id;
        back.clear();
        forward.clear();
    }
    step = draft.order.empty() ? -1 : 0;
    refresh();
}
void SongSectionsWindow::Panel::storeOrder()
{
    if (!canChangeDraft())
        return;
    SectionOrder order;
    order.id = draft.id.isEmpty() ? Uuid().toString() : draft.id;
    order.name = orderName.getText().trim();
    order.sections = draft.order;
    auto r = sectionMarkers::saveOrder(session, order);
    if (r.failed())
    {
        message(r.getErrorMessage());
        return;
    }
    nameEdited = false;
    draft.timeline = false;
    savedId = draft.id = order.id;
    draft.name = order.name;
    back.clear();
    forward.clear();
    if (actions.changed)
        actions.changed();
    refresh();
    message("Saved performance order " + order.name + ".");
}
void SongSectionsWindow::Panel::history(bool redo)
{
    auto &take = redo ? forward : back;
    auto &push = redo ? back : forward;
    stopPreview();
    if (!take.empty())
    {
        nameEdited = false;
        push.push_back(draft);
        draft = std::move(take.back());
        take.pop_back();
        savedId.clear();
        for (auto &s : session.sectionOrders)
            if (draft.id == s.id)
            {
                savedId = s.id;
                break;
            }
        invalidatePreview();
        refresh();
        return;
    }
    if (actions.undo)
        actions.undo(redo);
    refresh();
}
void SongSectionsWindow::Panel::run(bool publish)
{
    if (!canChangeDraft() || work || draft.order.empty())
        return;
    if (needsThaw() && !thaw.getToggleState())
    {
        message("Thaw printed tracks in the new arrangement to use this order.");
        return;
    }
    auto policy = needsThaw() && thaw.getToggleState() ? FrozenSectionPolicy::thawInCopy
                                                       : FrozenSectionPolicy::requireThawed;
    if (!publish && cache && cache->edit == edit && cache->revision == revision)
    {
        auto ready = cache;
        if (actions.beginPreview && !actions.beginPreview())
        {
            message("The audio output is unavailable.");
            return;
        }
        auto r = player.start(ready->report, {0., ready->report.duration, 0., false});
        if (r.failed())
        {
            message(r.getErrorMessage());
            return;
        }
        wantPlay = false;
        listen.active = true;
        listen.setButtonText("Stop preview");
        message("Auditioning the performance order.");
        return;
    }
    auto version = orderName.getText().trim();
    if (publish && version.isEmpty())
    {
        message("Name this arrangement version first.");
        orderName.grabKeyboardFocus();
        return;
    }
    stopPreview();
    auto sourceCopy = std::make_shared<Session>(actions.snapshot ? actions.snapshot() : session);
    auto task = std::make_shared<OrderJob>(publish ? OrderJob::Kind::publish : OrderJob::Kind::buildPreview);
    task->project = project;
    task->revision = revision;
    task->edit = edit;
    work = task;
    wantPlay = !publish;
    const auto chain = draft.order;
    double musicalLength = 0.;
    for (const auto &id : chain)
        if (const auto n = index(id); n >= 0)
            musicalLength += endBeat(n) - session.sections[size_t(n)].beat;
    message(publish ? "Creating a separate playable session..." : "Preparing the performance mix...");
    listen.setButtonText(publish ? "Preview order" : "Cancel preview");
    updateButtons();
    sectionWorker().addJob(
        [task, sourceCopy, chain, version, policy, musicalLength]
        {
            try
            {
                auto next = std::make_unique<Session>();
                auto r = task->kind == OrderJob::Kind::publish
                             ? sectionMarkers::publishVersion(*sourceCopy, chain, version, *next, {}, policy)
                             : arrangeSections(*sourceCopy, chain, *next, policy);
                task->error = r.getErrorMessage();
                if (r.wasOk())
                {
                    if (task->kind == OrderJob::Kind::publish)
                        task->published = sessionFile(*next);
                    else
                    {
                        next->songStart = 0.;
                        next->songEnd = musicalLength;
                        task->derived = std::move(next);
                    }
                }
            }
            catch (const std::exception &e)
            {
                task->error = String::fromUTF8(e.what());
            }
            task->done.store(true, std::memory_order_release);
        });
}
void SongSectionsWindow::Panel::timerCallback()
{
    const auto currentRevision = actions.revision ? actions.revision() : revision;
    if (project != sessionFile(session) || currentRevision != revision)
    {
        invalidatePreview();
        refresh();
    }
    if (player.playing())
        repaint(strip);
    else if (listen.active)
    {
        stopPreview();
        message("Preview finished.");
    }
    if (!work || !work->done.load(std::memory_order_acquire))
        return;
    auto task = work;
    work.reset();
    if (task->project != project)
    {
        updateButtons();
        return;
    }
    if (task->error.isNotEmpty())
    {
        wantPlay = false;
        listen.setButtonText("Preview order");
        message(task->error);
        updateButtons();
        return;
    }
    if (task->kind == OrderJob::Kind::publish)
    {
        published = task->published;
        open.setTooltip("Open " + published.getFileName());
        message("Created " + published.getFileName() + ".");
        updateButtons();
        return;
    }
    if (!wantPlay || task->revision != revision || task->edit != edit)
    {
        wantPlay = false;
        listen.setButtonText("Preview order");
        updateButtons();
        return;
    }
    if (task->kind == OrderJob::Kind::buildPreview)
    {
        if (!actions.renderPreview)
        {
            wantPlay = false;
            message("The preview renderer is unavailable.");
            updateButtons();
            return;
        }
        task->kind = OrderJob::Kind::rendering;
        task->done = false;
        work = task;
        message("Rendering the performance order...");
        actions.renderPreview(
            std::move(*task->derived), task->wave,
            [task](String issue)
            {
                sectionWorker().addJob(
                    [task, issue]
                    {
                        task->error = issue;
                        if (issue.isEmpty())
                        {
                            WavAudioFormat fmt;
                            std::unique_ptr<AudioFormatReader> reader(
                                fmt.createReaderFor(task->wave.createInputStream().release(), true));
                            if (!reader || reader->sampleRate <= 0 || reader->lengthInSamples <= 0 ||
                                reader->numChannels < 1 || reader->numChannels > 2)
                                task->error = "The rendered preview could not be opened.";
                            else
                            {
                                auto &r = task->report;
                                r.file = task->wave;
                                r.frames = reader->lengthInSamples;
                                r.channels = int(reader->numChannels);
                                r.sampleRate = reader->sampleRate;
                                r.duration = double(r.frames) / r.sampleRate;
                                r.fileBytes = r.file.getSize();
                                r.modifiedMillis = r.file.getLastModificationTime().toMilliseconds();
                            }
                        }
                        task->done.store(true, std::memory_order_release);
                    });
            });
        return;
    }
    cache = task;
    wantPlay = false;
    run(false);
    updateButtons();
}
void SongSectionsWindow::Panel::paintRow(bool chain, int n, Graphics &g, int w, int h, bool selected)
{
    if (chain && !isPositiveAndBelow(n, int(draft.order.size())))
        return;
    int i = chain ? index(draft.order[size_t(n)]) : n;
    if (!isPositiveAndBelow(i, int(session.sections.size())))
        return;
    const auto &mark = session.sections[size_t(i)];
    g.fillAll(selected ? mark.colour.interpolatedWith(card, .85f) : n % 2 ? Colour(0xff172028) : rowBase);
    g.setColour(mark.colour);
    g.fillRoundedRectangle(8.f, 8.f, 4.f, float(h - 16), 2.f);
    int x = chain ? 42 : 21;
    if (chain)
        mono(g, String(n + 1).paddedLeft('0', 2), {16, 2, 26, h - 4}, 10.8f, secondaryText);
    text(g, mark.name, {x, 2, w - x - 61, 22}, 14, primaryText, true);
    auto start = timeline::musicalPosition(mark.beat, clock),
         finish = timeline::musicalPosition(endBeat(i), clock);
    text(g, start + String::fromUTF8("  →  ") + finish, {x, 22, w - x - 61, 18}, 11.2f, secondaryText);
    mono(g,
         chain && size_t(n) < times.size() ? timeline::clockText(times[size_t(n)]).dropLastCharacters(4)
                                           : String(clock.secondsBetween(mark.beat, endBeat(i)), 1) + " s",
         {w - 67, 3, 57, h - 6}, 11.1f, selected ? mark.colour : secondaryText, Justification::centredRight);
    g.setColour(border.withAlpha(.58f));
    g.drawHorizontalLine(h - 1, 0.f, float(w));
}
void SongSectionsWindow::Panel::resized()
{
    const int w = getWidth(), h = getHeight(), pad = w < 790 ? 11 : 17, gap = 10;
    auto body = Rectangle<int>(pad, 66, w - 2 * pad, h - 129);
    const int split = jlimit(292, 460, roundToInt(body.getWidth() * .435));
    left = body.withWidth(split);
    right = body.withLeft(left.getRight() + gap);
    exports.setBounds(w - pad - 126, 17, 126, 29);
    const int bar = left.getY() + 9;
    newMarker.setBounds(left.getRight() - 59, bar, 49, 25);
    fromTrack.setBounds(newMarker.getX() - 115, bar, 109, 25);
    const int padIn = 10;
    auto lr = left.reduced(padIn, 0);
    auto rr = right.reduced(padIn, 0);
    auto y = left.getBottom() - 151;
    source.setBounds(lr.getX(), left.getY() + 44, lr.getWidth(), jmax(44, y - left.getY() - 48));
    auto action = lr.withY(y).withHeight(25);
    locateButton.setBounds(action.removeFromLeft(62));
    action.removeFromLeft(5);
    loopButton.setBounds(action.removeFromLeft(49));
    action.removeFromLeft(5);
    moveHere.setBounds(action.removeFromRight(83));
    action.removeFromRight(5);
    appendButton.setBounds(action.removeFromLeft(jmin(action.getWidth(), 93)));
    name.setBounds(lr.getX(), y + 49, lr.getWidth() - 96, 25);
    colour.setBounds(name.getRight() + 5, y + 49, 91, 25);
    boundary.setBounds(lr.getX(), y + 99, jmax(72, lr.getWidth() - 154), 26);
    removeMarker.setBounds(boundary.getRight() + 5, y + 99, 58, 26);
    saveMarker.setBounds(removeMarker.getRight() + 5, y + 99, lr.getRight() - removeMarker.getRight() - 5, 26);
    strip = rr.withY(right.getY() + 40).withHeight(11);
    auto row = rr.withY(strip.getBottom() + 21).withHeight(26);
    orders.setBounds(row.removeFromLeft(jlimit(121, 190, rr.getWidth() / 2)));
    row.removeFromLeft(5);
    orderName.setBounds(row);
    auto last = rr.withY(right.getBottom() - 39).withHeight(27);
    up.setBounds(last.removeFromLeft(39));
    last.removeFromLeft(3);
    down.setBounds(last.removeFromLeft(52));
    last.removeFromLeft(3);
    repeat.setBounds(last.removeFromLeft(60));
    last.removeFromLeft(3);
    omit.setBounds(last.removeFromLeft(63));
    last.removeFromLeft(3);
    saveOrder.setBounds(last.removeFromRight(jmin(87, last.getWidth())));
    steps.setBounds(rr.getX(), row.getBottom() + 8, rr.getWidth(), jmax(45, up.getY() - row.getBottom() - 17));
    foot = {pad, h - 55, w - 2 * pad, 50};
    int fy = foot.getY();
    create.setBounds(foot.getRight() - 154, fy, 154, 28);
    open.setBounds(create.getX() - 101, fy, 95, 28);
    listen.setBounds(foot.getX(), fy, 124, 28);
    thaw.setBounds(listen.getRight() + 7, fy, jmin(198, jmax(0, open.getX() - listen.getRight() - 15)), 28);
    statusLabel.setBounds(pad, h - 24, w - 2 * pad, 19);
}
void SongSectionsWindow::Panel::paint(Graphics &g)
{
    const int pad = getWidth() < 790 ? 11 : 17;
    g.fillAll(canvas);
    text(g, session.name, {pad, 5, exports.getX() - pad - 8, 30}, 23, primaryText, true);
    text(g,
         String(int(session.sections.size())) +
             (session.sections.size() == 1 ? " source section" : " source sections") + dot +
             String(session.bars) + (session.bars == 1 ? " bar" : " bars"),
         {pad + 1, 35, exports.getX() - pad - 8, 18}, 12, secondaryText);
    g.setColour(border);
    g.drawHorizontalLine(57, 0, float(getWidth()));
    for (auto block : {left, right})
    {
        g.setColour(card);
        g.fillRoundedRectangle(block.toFloat(), 6);
        g.setColour(border);
        g.drawRoundedRectangle(block.toFloat().reduced(.5f), 6, 1);
    }
    text(g, "Sections", {left.getX() + 11, left.getY() + 5, fromTrack.getX() - left.getX() - 15, 32}, 16,
         primaryText, true);
    text(g, "Performance order", {right.getX() + 11, right.getY() + 5, right.getWidth() - 141, 32}, 16,
         primaryText, true);
    mono(g,
         String(int(draft.order.size())) + (draft.order.size() == 1 ? " step" : " steps") + dot +
             timeline::clockText(times.empty() ? 0. : times.back()).dropLastCharacters(4),
         {right.getRight() - 141, right.getY() + 5, 129, 32}, 11.2f, secondaryText, Justification::centredRight);
    g.setColour(rowBase);
    g.fillRoundedRectangle(strip.toFloat(), 2.f);
    if (times.size() > 1 && times.back() > 0.)
    {
        int lastPixel = strip.getX();
        for (size_t i = 0; i < draft.order.size(); ++i)
        {
            int end = strip.getX() + roundToInt(strip.getWidth() * times[i + 1] / times.back());
            if (end <= lastPixel)
                continue;
            int sourceIdx = index(draft.order[i]);
            g.setColour(sourceIdx < 0 ? secondaryText : session.sections[size_t(sourceIdx)].colour);
            g.fillRect(lastPixel, strip.getY(), jmax(1, end - lastPixel - (end - lastPixel > 5 ? 1 : 0)),
                       strip.getHeight());
            lastPixel = end;
        }
        if (player.playing())
        {
            float v = float(jlimit(0., 1., player.position() / times.back()));
            g.setColour(primaryText);
            g.fillRect(roundToInt(strip.getX() + v * strip.getWidth()), strip.getY() - 1, 2,
                       strip.getHeight() + 2);
        }
    }
    text(g, "Saved orders", orders.getBounds().translated(0, -16).withHeight(16), 10.5f, secondaryText);
    text(g, "Order / version name", orderName.getBounds().translated(0, -16).withHeight(16), 10.5f,
         secondaryText);
    text(g, "Name", name.getBounds().translated(0, -18).withHeight(17), 11, secondaryText, true);
    text(g, "Color", colour.getBounds().translated(0, -18).withHeight(17), 11, secondaryText, true);
    text(g, "Start / bar.beat.tick", boundary.getBounds().translated(0, -19).withHeight(18), 11, secondaryText,
         true);
    text(g,
         creating ? "New marker"
         : sectionMarkers::range(session, chosen).isEmpty()
             ? String()
             : "Ends at " + timeline::musicalPosition(sectionMarkers::range(session, chosen).getEnd(), clock),
         {left.getX() + 11, left.getBottom() - 22, left.getWidth() - 22, 18}, 11, secondaryText);
}
bool SongSectionsWindow::Panel::keyPressed(const KeyPress &k)
{
    int code = k.getKeyCode();
    if (k.getModifiers().isCommandDown())
    {
        if (code == 'z' || code == 'Z')
        {
            history(k.getModifiers().isShiftDown());
            return true;
        }
        if (code == 'y' || code == 'Y')
        {
            history(true);
            return true;
        }
    }
    if (code == KeyPress::escapeKey)
    {
        stopPreview();
        if (creating && !session.sections.empty())
            selectSection(jmax(0, index(chosen)));
        return true;
    }
    if (code == KeyPress::spaceKey && listen.isEnabled())
    {
        listen.onClick();
        return true;
    }
    return false;
}
SongSectionsWindow::SongSectionsWindow(Session &s, Component &owner, AudioDeviceManager &d,
                                       SongSectionActions actions)
    : DocumentWindow("Song sections", canvas, closeButton | maximiseButton)
{
    setUsingNativeTitleBar(true);
    panel = new Panel(s, d, std::move(actions));
    setContentOwned(panel, true);
    setResizable(true, false);
    setResizeLimits(704, 466, 1800, 1200);
    centreAroundComponent(&owner, 988, 590);
    setVisible(true);
}
SongSectionsWindow::~SongSectionsWindow()
{
    if (panel)
        panel->dismiss();
}
void SongSectionsWindow::refresh()
{
    if (panel)
        panel->refresh();
}
void SongSectionsWindow::select(const String &id)
{
    if (panel)
        panel->choose(id);
}
void SongSectionsWindow::stopPreview()
{
    if (panel)
        panel->stopPreview();
}
void SongSectionsWindow::closeButtonPressed()
{
    if (panel)
        panel->dismiss();
    setVisible(false);
}
} // namespace studio
