#include "../Source/Model/Timeline.h"
#include "../Source/UI/Arrangement.h"
#include "../Source/UI/SectionLane.h"
#include "../Source/UI/SongSectionsWindow.h"
#include <stdexcept>

namespace studio
{
namespace
{
using namespace juce;
void expect(bool pass, const String &why)
{
    if (!pass)
        throw std::runtime_error(("Song sections UI: " + why).toStdString());
}
template <class T> T *child(Component &c, const String &title)
{
    if (auto *item = dynamic_cast<T *>(&c); item && c.getTitle() == title)
        return item;
    for (auto *ch : c.getChildren())
        if (auto *item = child<T>(*ch, title))
            return item;
    return nullptr;
}
template <class T> T &need(Component &c, const String &name)
{
    auto *v = child<T>(c, name);
    expect(v, "Missing " + name);
    return *v;
}
void click(Component &c, const String &name)
{
    auto &b = need<Button>(c, name);
    expect(b.isEnabled() && b.isShowing() && bool(b.onClick), "Unavailable " + name);
    if (b.getClickingTogglesState())
        b.setToggleState(!b.getToggleState(), dontSendNotification);
    b.onClick();
}
void hit(Component &root, Component &control)
{
    auto r = root.getLocalArea(&control, control.getLocalBounds());
    expect(control.isShowing() && root.getLocalBounds().contains(r), "Hidden control " + control.getTitle());
    auto *front = root.getComponentAt(r.getCentre());
    expect(front == &control || (front && control.isParentOf(front)), "Covered " + control.getTitle());
}
MouseEvent event(Component &c, float x, float from, bool moved, bool down = true, int clicks = 1)
{
    auto time = Time::getCurrentTime();
    return {Desktop::getInstance().getMainMouseSource(),
            {x, float(c.getHeight() / 2)},
            ModifierKeys(down ? ModifierKeys::leftButtonModifier : 0),
            1,
            0,
            0,
            0,
            0,
            &c,
            &c,
            time,
            {from, float(c.getHeight() / 2)},
            time,
            clicks,
            moved};
}
} // namespace
void checkSongSectionsUi()
{
    using namespace juce;
    auto temp =
        File::getSpecialLocation(File::tempDirectory).getChildFile("Undercut-section-ui-" + Uuid().toString());
    ScopeGuard cleanup{[&] { temp.deleteRecursively(); }};
    Session s;
    s.folder = temp;
    s.name = "Mix structure";
    s.bars = 4;
    s.bpm = 120.;
    s.snapGrid = .25;
    auto track = makeTrack("midi", "Guide clips", 0);
    for (int i = 0; i < 3; ++i)
    {
        Clip c;
        c.name = StringArray{"Intro", "Drop", "Air"}[i];
        c.beat = i * 4.;
        c.length = i == 2 ? 8. : 4.;
        c.notes = {{60 + i * 3, 0., 1., .73f, 2, .42f}};
        track.clips.push_back(c);
    }
    s.tracks.push_back(track);
    expect(createLayout(temp).wasOk() && saveSession(s).wasOk(), "Original project");
    MemoryBlock original;
    expect(sessionFile(s).loadFileAsData(original), "Original manifest");
    Arrangement view(s);
    DocumentWindow shell("Arrangement", Colours::black, DocumentWindow::closeButton);
    shell.setContentNonOwned(&view, false);
    shell.setContentComponentSize(920, 400);
    shell.setVisible(true);
    int manager = 0, edits = 0, rangeEdits = 0, metadata = 0;
    double seek = -1;
    view.onManageSections = [&](const String &) { ++manager; };
    view.onSeek = [&](double b) { seek = b; };
    view.onRangeChange = [&] { ++rangeEdits; };
    view.onSectionsChanged = [&]
    {
        ++metadata;
        view.refresh();
    };
    auto &lane = need<SectionLane>(view, "Song section lane");
    expect(!lane.isVisible(), "Empty projects should keep their previous track area");
    click(view, "Manage song sections");
    expect(manager == 1, "First section entry");
    SongSectionActions a;
    a.changed = [&]
    {
        ++edits;
        view.refresh();
    };
    a.position = [] { return 5.; };
    a.selectedTrack = [] { return 0; };
    a.canEdit = [] { return true; };
    a.seek = [&](double v) { seek = v; };
    a.loop = [](Range<double>) {};
    File opened;
    a.openVersion = [&](auto &file) { opened = file; };
    a.snapshot = [&] { return s; };
    AudioDeviceManager devices;
    SongSectionsWindow w(s, view, devices, std::move(a));
    auto &p = *w.getContentComponent();
    click(p, "Use selected track's clips");
    expect(s.sections.size() == 3 && s.sections.front().beat == 0 && s.sections[1].name == "Drop" && edits == 1,
           "Migrate selected track's actual clips");
    const String id = s.sections[1].id;
    w.select(id);
    auto &name = need<TextEditor>(p, "Section name");
    auto &pos = need<TextEditor>(p, "Section start position");
    name.setText("Drop A", false);
    pos.setText("2.1.240", false);
    need<ComboBox>(p, "Section color").setText("#56A398", dontSendNotification);
    click(p, "Apply section marker");
    expect(s.sections[1].name == "Drop A" && std::abs(s.sections[1].beat - 4.25) < 1.e-9 &&
               s.sections[1].colour == Colour(0xff56a398),
           "Precise boundary, name and RGB color");
    click(p, "Locate selected section");
    expect(seek == 4.25, "Locate section");
    expect(!need<Button>(p, "Use selected track's clips").isEnabled(),
           "Cannot overwrite authored markers using track import");
    for (auto size : {juce::Point<int>{704, 466}, juce::Point<int>{988, 590}})
    {
        w.setContentComponentSize(size.x, size.y);
        for (auto title : {"Song sections list", "Performance order list", "Saved performance orders",
                           "Performance order name", "Section start position", "Create arrangement version",
                           "Append selected section", "Save performance order", "Loop selected section"})
            hit(p, need<Component>(p, title));
    }
    auto &steps = need<ListBox>(p, "Performance order list");
    steps.selectRow(1);
    click(p, "Repeat performance step");
    expect(steps.getListBoxModel()->getNumRows() == 4, "Repeat an occurrence");
    steps.selectRow(3);
    click(p, "Move performance step up");
    expect(steps.getListBoxModel()->getNameForRow(2).startsWith("Air"), "Reorder occurrences");
    steps.selectRow(0);
    click(p, "Remove performance step");
    expect(steps.getListBoxModel()->getNumRows() == 3, "Omit one occurrence");
    p.keyPressed(KeyPress('Z', ModifierKeys::commandModifier, 0));
    expect(steps.getListBoxModel()->getNumRows() == 4, "Draft undo");
    p.keyPressed(KeyPress('Z', ModifierKeys::commandModifier | ModifierKeys::shiftModifier, 0));
    expect(steps.getListBoxModel()->getNumRows() == 3, "Draft redo");
    need<TextEditor>(p, "Performance order name").setText("Short edit", false);
    click(p, "Save performance order");
    const std::vector<String> expected{s.sections[1].id, s.sections[2].id, s.sections[1].id};
    expect(s.sectionOrders.size() == 1 && s.sectionOrders[0].sections == expected &&
               s.sectionOrders[0].name == "Short edit",
           "Persisted exact named/repeated order");
    click(p, "Create arrangement version");
    const auto until = Time::getMillisecondCounterHiRes() + 8000.;
    while (Time::getMillisecondCounterHiRes() < until && !need<Button>(p, "Open arrangement version").isEnabled())
    {
        Thread::sleep(8);
        Timer::callPendingTimersSynchronously();
    }
    click(p, "Open arrangement version");
    Session version;
    expect(opened.existsAsFile() && opened != sessionFile(s) && loadSession(opened, version).wasOk() &&
               version.name == "Short edit",
           "Separate playable version");
    expect(version.sections.size() == 3 && version.sections[0].name == "Drop A" &&
               version.sections[1].name == "Air" && version.sections[2].name == "Drop A",
           "Published section order");
    MemoryBlock after;
    expect(sessionFile(s).loadFileAsData(after) && original == after,
           "Version publication overwrote the source manifest");
    s.tracks[0].freeze.emplace();
    w.refresh();
    expect(!need<Button>(p, "Create arrangement version").isEnabled(), "Implicit thaw of printed source");
    click(p, "Thaw frozen tracks in new arrangement");
    expect(need<Button>(p, "Create arrangement version").isEnabled() && s.tracks[0].freeze.has_value(),
           "Explicit thaw policy altered source");
    s.tracks[0].freeze.reset();
    w.refresh();
    view.setPixelsPerBeat(42.f);
    auto *h = static_cast<ScrollBar *>(nullptr);
    for (auto *c : view.getChildComponent(0)->getChildren())
        if (auto *bar = dynamic_cast<ScrollBar *>(c); bar && !bar->isVertical())
            h = bar;
    expect(lane.isVisible() && h, "Section lane and shared ruler");
    auto x = [&](double b) { return float(b * view.pixelsPerBeat() - h->getCurrentRangeStart()); };
    auto q = x(5.);
    lane.mouseDown(event(lane, q, q, false));
    lane.mouseUp(event(lane, q, q, false, false));
    expect(seek == 4.25, "Lane click seeks to section start");
    lane.mouseDoubleClick(event(lane, q, q, false, true, 2));
    expect(s.loopEnabled && s.loopStart == 4.25 && s.loopEnd == 8. && rangeEdits == 1,
           "Double-click sets exact source loop");
    auto old = x(4.25), next = x(5.03);
    lane.mouseDown(event(lane, old, old, false));
    lane.mouseDrag(event(lane, next, old, true));
    expect(s.sections[1].beat == 4.25 && metadata == 0, "Boundary drag changed source before release");
    lane.mouseUp(event(lane, next, old, true, false));
    expect(s.sections[1].beat == 5. && metadata == 1, "Boundary did not snap or made multiple commits");
    s.songStart = 2.;
    s.songEnd = 13.;
    view.fitSong();
    for (int width : {720, 1030, 812})
    {
        shell.setContentComponentSize(width, 400);
        expect(std::abs(view.pixelsPerBeat() * (s.songEnd - s.songStart) - lane.getWidth()) < .1 &&
                   std::abs(h->getCurrentRangeStart() / view.pixelsPerBeat() - s.songStart) < .01,
               "Fit song lost its left boundary/width on resize");
    }
    view.setPixelsPerBeat(67.);
    shell.setContentComponentSize(943, 400);
    expect(std::abs(view.pixelsPerBeat() - 67.) < .01, "Manual zoom unexpectedly reset on resize");
    w.closeButtonPressed();
    shell.clearContentComponent();
}
} // namespace studio
