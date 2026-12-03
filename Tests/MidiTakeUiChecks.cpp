#include "../Source/Model/Timeline.h"
#include "../Source/UI/MidiTakeEditor.h"
#include <filesystem>
#include <stdexcept>

namespace studio
{
namespace
{
using namespace juce;
void check(bool pass, const String &why)
{
    if (!pass)
        throw std::runtime_error(("MIDI take editor: " + why).toStdString());
}
template <class T> T &part(Component &root, const String &name)
{
    for (auto *c : root.getChildren())
        if (auto *target = dynamic_cast<T *>(c); target && target->getTitle() == name)
            return *target;
    throw std::runtime_error(("Missing " + name).toStdString());
}
void click(Component &root, const String &name)
{
    auto &b = part<Button>(root, name);
    check(b.isEnabled() && b.isShowing(), "Unavailable " + name);
    if (b.getClickingTogglesState())
        b.setToggleState(!b.getToggleState(), dontSendNotification);
    if (b.onClick)
        b.onClick();
}
void gesture(Component &c, juce::Point<float> from, juce::Point<float> to, int mods = 0,
             const std::function<void()> &beforeRelease = {})
{
    const auto time = Time::getCurrentTime();
    auto e = [&](juce::Point<float> p, int flags, bool moved)
    {
        return MouseEvent(Desktop::getInstance().getMainMouseSource(), p, ModifierKeys(flags | mods), 1, 0, 0, 0,
                          0, &c, &c, time, from, time, 1, moved);
    };
    c.mouseDown(e(from, ModifierKeys::leftButtonModifier, false));
    c.mouseDrag(e(to, ModifierKeys::leftButtonModifier, true));
    if (beforeRelease)
        beforeRelease();
    c.mouseUp(e(to, 0, true));
}
String data(const MidiTake &t)
{
    StringArray bits;
    for (auto &n : t.notes)
        bits.add(String(n.pitch) + "/" + String(n.beat, 8) + "/" + String(n.length, 8) + "/" +
                 String(n.velocity, 8) + "/" + String(n.channel) + "/" + String(n.releaseVelocity, 8));
    for (auto &c : t.controls)
        bits.add(String(int(c.type)) + "/" + String(c.number) + "/" + String(c.value) + "/" + String(c.channel) +
                 "/" + String(c.beat, 8));
    return bits.joinIntoString("|");
}
} // namespace
void checkMidiTakeUi()
{
    const auto temp =
        File::getSpecialLocation(File::tempDirectory).getChildFile("Undercut-MIDI-source-" + Uuid().toString());
    const ScopeGuard clean{[&] { temp.deleteRecursively(); }};
    auto project = temp.getChildFile("Project"), source = project.getChildFile("Sources/Recordings/Cycle.mid");
    check(source.getParentDirectory().createDirectory().wasOk(), "Source fixture folder");
    const uint8_t smf[]{'M',  'T', 'h', 'd', 0,   0, 0, 6, 0, 0, 0,    1,    3,
                        0xc0, 'M', 'T', 'r', 'k', 0, 0, 0, 4, 0, 0xff, 0x2f, 0};
    check(source.replaceWithData(smf, sizeof(smf)), "Original MIDI fixture");
    Clip provenance;
    provenance.file = "Sources/Recordings/Cycle.mid";
    const auto canonical = originalMidiTakeFile(project, provenance, {});
    check(canonical.existsAsFile(), "Collected plain source missing");
    MidiTake one, two;
    one.file = two.file = provenance.file;
    provenance.midiComp.takes = {one, two};
    check(originalMidiTakeFile(project, provenance, one.id) == canonical &&
              originalMidiTakeFile(project, provenance, two.id) == canonical,
          "Cycle passes must reveal the same complete SMF");
    auto &sourceEdit = provenance.midiComp.takes[1];
    sourceEdit.edited = true;
    check(originalMidiTakeFile(project, provenance, two.id) == File{}, "Edited take exposed a stale original");
    sourceEdit.edited = false;
    auto outside = temp.getChildFile("Outside.mid");
    check(source.copyFileTo(outside), "Outside fixture");
    for (const String &bad :
         StringArray{"../Outside.mid", outside.getFullPathName(), "Sources/Missing.mid", "C:/Outside.mid"})
    {
        sourceEdit.file = bad;
        check(originalMidiTakeFile(project, provenance, two.id) == File{},
              "Non-collected MIDI path was accepted");
    }
    std::error_code symlinkError;
    auto alias = project.getChildFile("Alias.mid");
    std::filesystem::create_symlink(std::filesystem::u8path(outside.getFullPathName().toRawUTF8()),
                                    std::filesystem::u8path(alias.getFullPathName().toRawUTF8()), symlinkError);
    if (!symlinkError)
    {
        sourceEdit.file = "Alias.mid";
        check(originalMidiTakeFile(project, provenance, two.id) == File{}, "Escaping symbolic link accepted");
    }
    Session session;
    session.initialNumerator = 7;
    session.initialDenominator = 8;
    session.snapGrid = .25;
    auto t = makeTrack("midi", "Copper keys", 0);
    Clip c;
    c.name = "Underpass";
    c.beat = 3.5;
    c.length = 7;
    const auto add = [&](int k)
    {
        for (int m = 0; m < 10; ++m)
            c.notes.push_back({52 + (m * 3 + k) % 12, m * .58, .42, float(.34 + .055 * m), 2, .22f});
    };
    add(2);
    check(midiComp::create(c, "Copper line").wasOk(), "Base creation");
    MidiTake alternate;
    alternate.name = "Lifted pocket";
    alternate.length = 7;
    alternate.notes = {{72, 1., 2., .92f, 3, .27f}, {65, 5., .5, .73f, 3, .16f}};
    alternate.controls = {{MidiControlType::pitchBend, 3, 0, 8810, 1.125},
                          {MidiControlType::polyPressure, 3, 72, 93, 1.5},
                          {MidiControlType::cc, 3, 11, 104, 5.}};
    check(midiComp::addTake(c, alternate).wasOk(), "Alternate creation");
    MidiTake partial;
    partial.name = "Partial pickup";
    partial.start = 3.;
    partial.length = 1.5;
    partial.notes = {{84, .125, .8, .77f, 6, .13f}};
    check(midiComp::addTake(c, partial).wasOk(), "Partial pass creation");
    t.clips.push_back(c);
    session.tracks.push_back(t);
    auto current = [&]() -> Clip & { return session.tracks[0].clips[0]; };
    const auto original = c.midiComp.takes[0].id;
    std::vector<String> sources;
    for (auto &take : c.midiComp.takes)
        sources.push_back(data(take));
    MidiTakeEditor ed(session, t.id, c.id);
    int commits = 0, stops = 0;
    bool audible = false, imported = false, piano = false;
    String heard;
    double fromBeat = -1;
    Session snapshot = session;
    std::vector<Session> back, forward;
    ed.onChange = [&]
    {
        ++commits;
        back.push_back(snapshot);
        snapshot = session;
        forward.clear();
    };
    ed.onUndoRedo = [&](bool redo)
    {
        auto &pop = redo ? forward : back;
        auto &push = redo ? back : forward;
        if (pop.empty())
            return;
        push.push_back(session);
        session = pop.back();
        pop.pop_back();
        snapshot = session;
        ed.refresh();
    };
    ed.onImport = [&] { imported = true; };
    ed.onOpenPiano = [&] { piano = true; };
    ed.onCompare = [](auto &, auto &) {};
    ed.onPlayComp = [](double) {};
    ed.onAudition = [&](const String &take, double beat)
    {
        audible = true;
        heard = take;
        fromBeat = beat;
        return Result::ok();
    };
    ed.isAuditioning = [&] { return audible; };
    ed.onStopAudition = [&]
    {
        audible = false;
        ++stops;
    };
    DocumentWindow window("MIDI take editor check", Colours::black, DocumentWindow::closeButton);
    window.setUsingNativeTitleBar(true);
    window.setContentNonOwned(&ed, false);
    window.setVisible(true);
    for (auto size : {juce::Point<int>{614, 398}, juce::Point<int>{936, 546}})
    {
        window.setContentComponentSize(size.x, size.y);
        ed.refresh();
        for (auto name : {"Selected MIDI take", "Use whole MIDI take", "Audition MIDI take", "Compare MIDI takes",
                          "MIDI expression display", "MIDI comp range start", "MIDI comp range end",
                          "Use MIDI take for range", "Open comp in piano roll", "Import MIDI takes",
                          "Active MIDI comp section"})
        {
            auto &control = part<Component>(ed, name);
            auto *front = ed.getComponentAt(control.getBounds().getCentre());
            check(control.isShowing() && ed.getLocalBounds().contains(control.getBounds()) &&
                      (front == &control || (front && control.isParentOf(front))),
                  "Clipped/covered control " + String(name));
        }
    }
    auto &picker = part<ComboBox>(ed, "Selected MIDI take");
    auto &display = part<ComboBox>(ed, "MIDI expression display");
    check(picker.getNumItems() == 3 && display.getText() == "Pitch bend",
          "Performance and recorded expression choices");
    ScrollBar *horizontal = nullptr, *vertical = nullptr;
    for (auto *k : ed.getChildren())
        if (auto *bar = dynamic_cast<ScrollBar *>(k))
        {
            if (bar->isVertical())
                vertical = bar;
            else
                horizontal = bar;
        }
    check(horizontal && vertical, "Scroll views");
    const auto x = [&](double b) { return float(horizontal->getX() + b / 7. * horizontal->getWidth()); };
    const auto lanesTop = float(vertical->getY());
    const int rh = jlimit(66, 99, vertical->getHeight() / 3);
    const float second = lanesTop + rh * 1.5f;
    const auto *originalNotes = current().notes.data();
    const auto *originalTakes = current().midiComp.takes.data();
    gesture(ed, {x(1.04), second}, {x(2.49), second}, 0,
            [&]
            {
                check(commits == 0 && current().notes.data() == originalNotes &&
                          current().midiComp.takes.data() == originalTakes && current().midiComp.ranges.empty(),
                      "Pointer movement changed the audible timeline or source stack before release");
            });
    auto ranges = midiComp::visibleRanges(current());
    check(commits == 1 && ranges.size() == 3 && ranges[1].takeId == alternate.id && ranges[1].start == 1. &&
              ranges[1].end == 2.5,
          "Swiped wrong pass/range or committed more than once");
    check(picker.getSelectedId() == 2 && std::any_of(current().notes.begin(), current().notes.end(),
                                                     [](auto &n) { return n.pitch == 72 && n.channel == 3; }),
          "Wrong audible source");
    const float compY = float(part<ComboBox>(ed, "Active MIDI comp section").getY());
    gesture(ed, {x(1.), compY}, {x(.73), compY});
    check(commits == 2 && midiComp::visibleRanges(current())[1].start == .75, "Boundary drag");
    ed.keyPressed(KeyPress('Z', ModifierKeys::commandModifier, 0));
    check(midiComp::visibleRanges(current())[1].start == 1., "Undo");
    ed.keyPressed(KeyPress('Z', ModifierKeys::commandModifier | ModifierKeys::shiftModifier, 0));
    check(midiComp::visibleRanges(current())[1].start == .75, "Redo");
    picker.setSelectedId(3, sendNotificationSync);
    click(ed, "Use whole MIDI take");
    ranges = midiComp::visibleRanges(current());
    auto it = std::find_if(ranges.begin(), ranges.end(), [&](auto &r) { return r.takeId == partial.id; });
    check(it != ranges.end() && it->start == 3. && it->end == 4.5 && ranges.back().takeId == original,
          "A partial whole take overwrote uncovered music");
    click(ed, "Audition MIDI take");
    check(audible && heard == partial.id && fromBeat >= c.beat + 3, "Audition source ID and position");
    ed.stopAudition();
    ed.stopAudition();
    check(stops == 1, "Recursive preview stop");
    auto &start = part<TextEditor>(ed, "MIDI comp range start");
    auto &end = part<TextEditor>(ed, "MIDI comp range end");
    picker.setSelectedId(2, sendNotificationSync);
    click(ed, "Snap MIDI take edits");
    start.setText("+4.125", false);
    end.setText("+5.375", false);
    click(ed, "Use MIDI take for range");
    ranges = midiComp::visibleRanges(current());
    check(std::any_of(ranges.begin(), ranges.end(),
                      [&](auto &r) { return r.takeId == alternate.id && r.start == 4.125 && r.end == 5.375; }),
          "Free typed range");
    const int before = commits;
    start.setText("32..9", false);
    end.setText("1.1.000", false);
    click(ed, "Use MIDI take for range");
    check(commits == before, "Invalid entry modified comp");
    auto now = Time::getCurrentTime();
    ed.mouseDoubleClick(MouseEvent(Desktop::getInstance().getMainMouseSource(), {12.f, second},
                                   ModifierKeys(ModifierKeys::leftButtonModifier), 1, 0, 0, 0, 0, &ed, &ed, now,
                                   {12.f, second}, now, 2, false));
    auto &label = part<TextEditor>(ed, "MIDI take name");
    label.setText("Blue answer", false);
    label.onReturnKey();
    check(current().midiComp.takes[1].name == "Blue answer", "Rename");
    click(ed, "Import MIDI takes");
    click(ed, "Open comp in piano roll");
    check(imported && piano, "Source/import routing");
    for (size_t i = 0; i < sources.size(); ++i)
        check(data(current().midiComp.takes[i]) == sources[i],
              "Original note velocity, duration, release or expression changed");
    MidiTake fourth;
    fourth.name = "Fourth performance";
    fourth.length = 7.;
    fourth.notes = {{67, .5, .5, .7f, 3, .35f}};
    check(midiComp::addTake(current(), fourth).wasOk(), "Four-source viewport fixture");
    ed.refresh();
    // Increasing and decreasing the available lane area must not suddenly reintroduce scrolling.
    // All four source rows fit once at least 4 × 45 pixels are available.
    for (int direction : {1, -1})
        for (int i = 0; i < 39; ++i)
        {
            const int h = direction == 1 ? 444 + i : 482 - i;
            window.setContentComponentSize(754, h);
            const double available = vertical->getHeight();
            if (available >= 180.)
                check(vertical->getMaximumRangeLimit() <= available + 1.,
                      "Larger or smaller laptop viewport lost a previously visible take");
        }
    window.clearContentComponent();
}
} // namespace studio
