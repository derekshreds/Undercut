#include "../Source/UI/MidiEditor.h"
#include <cmath>
#include <stdexcept>

namespace studio
{
namespace
{
using namespace juce;

void check(bool valid, const char *what)
{
    if (!valid)
        throw std::runtime_error(String("MIDI quantize: ").toStdString() + what);
}
bool near(double a, double b)
{
    return std::abs(a - b) < 1.e-8;
}

template <class T> T *control(Component &parent, const String &title)
{
    for (auto *c : parent.getChildren())
        if (auto *item = dynamic_cast<T *>(c); item && item->getTitle() == title)
            return item;
    return nullptr;
}

class RollFixture
{
  public:
    RollFixture()
        : session(makeSession()), roll(
                                      session, session.tracks.front().id, 0, [this] { checkpoint(); }, [] {},
                                      [](double) {}, [this](bool redo) { restore(redo); })
    {
        snapshot = session;
        for (auto *child : roll.getChildren())
            if (auto *scroll = dynamic_cast<ScrollBar *>(child))
                (scroll->isVertical() ? vertical : horizontal) = scroll;
        check(vertical && horizontal, "scrollbars missing");
        setView();
    }

    static Session makeSession()
    {
        Session s;
        s.snapGrid = .25;
        Track track;
        track.type = "midi";
        track.name = "Quantize test";
        Clip c;
        c.name = "Loose phrase";
        c.length = 16.;
        c.notes = {{60, .16, .31, .61f}, {64, .36, .22, .75f}, {69, .61, .12, .83f}, {55, 1.06, .3, .57f}};
        track.clips.push_back(std::move(c));
        s.tracks.push_back(std::move(track));
        return s;
    }
    void setView()
    {
        horizontal->setCurrentRangeStart(0);
        vertical->setCurrentRangeStart((127 - 72) * rowHeight());
    }
    Clip &clip() { return session.tracks.front().clips.front(); }
    double rowHeight() const { return vertical->getRangeLimit().getLength() / 128.; }
    double beatWidth() const
    {
        return horizontal->getRangeLimit().getLength() / session.tracks.front().clips.front().length;
    }
    juce::Point<float> at(double beat, int pitch) const
    {
        float x = float(horizontal->getX() + beat * beatWidth() - horizontal->getCurrentRangeStart());
        float y = float(vertical->getY() + (127 - pitch + .5) * rowHeight() - vertical->getCurrentRangeStart());
        return {x, y};
    }
    MouseEvent event(juce::Point<float> point, juce::Point<float> start, int modifiers, bool drag = false)
    {
        const auto now = Time::getCurrentTime();
        return {Desktop::getInstance().getMainMouseSource(),
                point,
                ModifierKeys(modifiers),
                1.f,
                0.f,
                0.f,
                0.f,
                0.f,
                &roll,
                &roll,
                now,
                start,
                now,
                1,
                drag};
    }
    void click(juce::Point<float> point, int modifiers = 0)
    {
        roll.mouseDown(event(point, point, modifiers | ModifierKeys::leftButtonModifier));
        roll.mouseUp(event(point, point, modifiers));
    }
    void drag(juce::Point<float> start, juce::Point<float> end, int modifiers = 0)
    {
        roll.mouseDown(event(start, start, modifiers | ModifierKeys::leftButtonModifier));
        roll.mouseDrag(event(end, start, modifiers | ModifierKeys::leftButtonModifier, true));
        roll.mouseUp(event(end, start, modifiers, true));
    }
    void pick(int index, int modifiers = 0)
    {
        auto &n = clip().notes[size_t(index)];
        click(at(n.beat + 2. / beatWidth(), n.pitch), modifiers);
    }
    void checkpoint()
    {
        undo.push_back(snapshot);
        redo.clear();
        snapshot = session;
        ++changes;
    }
    void restore(bool forwards)
    {
        auto &source = forwards ? redo : undo;
        auto &dest = forwards ? undo : redo;
        if (source.empty())
            return;
        dest.push_back(session);
        session = source.back();
        source.pop_back();
        snapshot = session;
        roll.refreshGrid();
    }
    Session session, snapshot;
    std::vector<Session> undo, redo;
    int changes = 0;
    MidiEditor roll;
    ScrollBar *horizontal = nullptr;
    ScrollBar *vertical = nullptr;
};

void checkScaleGuide()
{
    using midiScale::Guide;
    for (int root = 0; root < 12; ++root)
        for (int mode = 1; mode < int(midiScale::modes.size()); ++mode)
        {
            Guide scale{root, mode, true};
            check(scale.contains(root) && scale.isRoot(root) && scale.contains(root + 12),
                  "a transposed scale lost its tonic");
            for (int pitch = 0; pitch <= 127; ++pitch)
            {
                const auto chosen = scale.entryPitch(pitch, false);
                check(chosen >= 0 && chosen <= 127 && scale.contains(chosen) &&
                          scale.entryPitch(pitch, true) == pitch &&
                          (!scale.contains(pitch) || pitch == chosen),
                      "scale snapping escaped MIDI or changed an in-scale note");
                if (pitch >= 12)
                    check(scale.contains(pitch) == scale.contains(pitch - 12), "pitch classes drift between octaves");
            }
        }
    check(Guide{2, 1, true}.entryPitch(0, false) == 1 &&
              Guide{11, 7, true}.entryPitch(127, false) == 126 &&
              Guide{11, 1, true}.entryPitch(60, false) == 59,
          "nearest scale tone failed at the MIDI edges or across the octave");

    RollFixture f;
    auto* show = control<Button>(f.roll, "Edit piano-roll scale guide");
    auto* tonic = control<ComboBox>(f.roll, "Scale root");
    auto* mode = control<ComboBox>(f.roll, "Piano-roll scale");
    auto* snap = control<Button>(f.roll, "Snap new notes to scale");
    check(show && tonic && mode && snap && !mode->isVisible() && mode->getSelectedId() == 1,
          "scale guide must open off with its settings tucked away");
    show->onClick();
    check(mode->isVisible() && !snap->isEnabled(), "scale controls did not open with snap inactive");
    tonic->setSelectedId(7, dontSendNotification);
    tonic->onChange();
    const auto sample = [&](int pitch) {
        const auto point = f.at(8.106, pitch).toInt();
        return f.roll.createComponentSnapshot(f.roll.getLocalBounds()).getPixelAt(point.x, point.y);
    };
    const auto rootBefore = sample(66), memberBefore = sample(64), outsideBefore = sample(65);
    mode->setSelectedId(3, dontSendNotification);
    mode->onChange();
    check(snap->isEnabled() && sample(66) != rootBefore && sample(64) != memberBefore &&
              sample(65) == outsideBefore && f.changes == 0 && f.clip().notes.size() == 4,
          "the F-sharp guide failed to shade the right rows or changed the arrangement");

    int heard = -1;
    f.roll.onAuditionNote = [&](const String&, int pitch, int, float) { heard = pitch; return std::uint64_t(1); };
    f.roll.onReleaseAudition = [](std::uint64_t) {};
    f.click(f.at(3.05, 65));
    check(f.clip().notes.back().pitch == 65 && heard == 65, "guide-only editing snapped a note");
    snap->setToggleState(true, dontSendNotification);
    snap->onClick();
    f.click(f.at(4.03, 65));
    const auto snapped = f.clip().notes.size() - 1;
    check(f.clip().notes[snapped].pitch == 64 && heard == 64 && near(f.clip().notes[snapped].beat, 4.),
          "actual note entry or its audition ignored the nearest scale tone");
    f.click(f.at(5.19, 65), ModifierKeys::altModifier);
    check(f.clip().notes.back().pitch == 65 && heard == 65 &&
              std::abs(f.clip().notes.back().beat - 5.19) < .03,
          "Alt/Option failed to bypass pitch and time snap for a new note");
    auto keyboard = f.at(3., 65);
    keyboard.x = 19.f;
    const auto size = f.clip().notes.size();
    f.click(keyboard);
    check(heard == 65 && f.clip().notes.size() == size, "the chromatic keyboard was constrained by the guide");
    const auto from = f.at(4. + 2. / f.beatWidth(), 64);
    f.drag(from, f.at(4. + 2. / f.beatWidth(), 65));
    check(f.clip().notes[snapped].pitch == 65 && near(f.clip().notes[snapped].beat, 4.),
          "the guide snapped an already-written note during a drag");
    f.pick(int(size) - 1);
    f.roll.keyPressed(KeyPress('Q'));
    check(f.clip().notes.back().pitch == 65 && near(f.clip().notes.back().beat, 5.25),
          "time quantize ran a pitch operation");
    show->onClick();
    f.click(f.at(7.03, 60));
    check(!mode->isVisible() && f.clip().notes.back().pitch == 59,
          "closing the panel switched off an active scale");
    show->onClick();
    mode->setSelectedId(1, dontSendNotification);
    mode->onChange();
    f.click(f.at(8.04, 65));
    check(!snap->isEnabled() && f.clip().notes.back().pitch == 65, "off retained pitch snapping");

    f.roll.setSize(530, 300);
    f.roll.setVisible(true);
    for (auto* item : {static_cast<Component*>(show), static_cast<Component*>(tonic),
                      static_cast<Component*>(mode), static_cast<Component*>(snap)})
    {
        const auto area = item->getBounds();
        auto* hit = f.roll.getComponentAt(area.getCentre());
        check(!area.isEmpty() && f.roll.getLocalBounds().contains(area) && (hit == item || item->isParentOf(hit)),
              "scale settings were clipped or unreachable at minimum editor size");
    }
}
} // namespace

void checkQuantize()
{
    RollFixture f;
    auto *strength = control<ComboBox>(f.roll, "Quantize strength");
    auto *grid = control<ComboBox>(f.roll, "Piano-roll grid");
    auto *apply = control<Button>(f.roll, "Quantize note starts");
    auto *triplet = control<Button>(f.roll, "Triplet grid");
    check(strength && grid && apply && triplet, "editing controls missing");
    const auto original = f.clip().notes;
    strength->setSelectedId(50, dontSendNotification);
    f.pick(0);
    f.pick(2, ModifierKeys::shiftModifier);
    check(apply->getButtonText() == "Quantize selection", "multi-select not active");
    check(f.roll.keyPressed(KeyPress('Q')), "Q did not trigger quantization");
    check(f.changes == 1 && f.undo.size() == 1, "selected notes must yield one undo edit");
    check(near(f.clip().notes[0].beat, .205) && near(f.clip().notes[2].beat, .555),
          "50 percent strength on selected notes");
    check(near(f.clip().notes[1].beat, .36) && near(f.clip().notes[3].beat, 1.06), "unselected notes changed");
    for (size_t i = 0; i < original.size(); ++i)
        check(near(f.clip().notes[i].length, original[i].length) &&
                  f.clip().notes[i].pitch == original[i].pitch &&
                  f.clip().notes[i].velocity == original[i].velocity,
              "length, pitch, or velocity changed");
    f.roll.keyPressed(KeyPress('Z', ModifierKeys::commandModifier, 0));
    check(near(f.clip().notes[0].beat, .16) && near(f.clip().notes[2].beat, .61),
          "undo did not restore the entire action");
    f.roll.keyPressed(KeyPress('Z', ModifierKeys::commandModifier | ModifierKeys::shiftModifier, 0));
    check(near(f.clip().notes[0].beat, .205) && near(f.clip().notes[2].beat, .555),
          "redo did not restore the action");

    // A marquee beginning on empty space selects just the two enclosed pitches.
    f.drag(f.at(.01, 65), f.at(.53, 59));
    strength->setSelectedId(100, dontSendNotification);
    apply->onClick();
    check(near(f.clip().notes[0].beat, .25) && near(f.clip().notes[1].beat, .25) &&
              near(f.clip().notes[2].beat, .555),
          "marquee selection and button action");
    const int before = f.changes;
    f.roll.keyPressed(KeyPress('Q'));
    check(f.changes == before, "already aligned selection created undo history");
    f.roll.keyPressed(KeyPress('A', ModifierKeys::commandModifier, 0));
    f.session.tripletGrid = true;
    f.roll.refreshGrid();
    check(triplet->getToggleState(), "global triplet setting did not reach the roll");
    f.roll.keyPressed(KeyPress('Q'));
    check(near(f.clip().notes[0].beat, 1. / 3.) && near(f.clip().notes[3].beat, 1.),
          "select all and triplet quantize");

    f.session.snapGrid = 0;
    f.roll.refreshGrid();
    const int edits = f.changes;
    const double unsnapped = f.clip().notes[0].beat;
    check(!apply->isEnabled() && !triplet->isEnabled(), "grid-off action should be disabled");
    f.roll.keyPressed(KeyPress('Q'));
    check(f.changes == edits && near(f.clip().notes[0].beat, unsnapped), "grid-off quantize changed timing");
    f.click(f.at(3.137, 70));
    auto loose = f.clip().notes.back();
    check(std::abs(loose.beat - 3.137) < 1. / f.beatWidth() && std::abs(loose.beat - 3.) > .08,
          "free note drawing");

    int gridEdits = 0;
    f.roll.onGridChange = [&] { ++gridEdits; };
    f.session.tripletGrid = false;
    grid->setSelectedId(6, dontSendNotification);
    grid->onChange();
    check(near(f.session.snapGrid, .25) && gridEdits == 1, "roll grid did not update the project");
    f.click(f.at(5.11, 70), ModifierKeys::altModifier);
    auto free = f.clip().notes.back();
    check(std::abs(free.beat - 5.11) < 1. / f.beatWidth() && std::abs(free.beat - 5.) > .05,
          "Alt drawing did not bypass snapping");
    f.drag(f.at(free.beat + 2. / f.beatWidth(), 70), f.at(free.beat + 2. / f.beatWidth() + .11, 70),
           ModifierKeys::altModifier);
    check(f.clip().notes.back().beat > free.beat + .075 && f.clip().notes.back().beat < free.beat + .145,
          "Alt movement snapped to grid");

    auto moved = f.clip().notes.back();
    auto rim = f.at(moved.beat + moved.length - 3. / f.beatWidth(), 70);
    f.drag(rim, rim.translated(12.f, 0.f));
    auto resized = f.clip().notes.back();
    check(near(resized.beat, moved.beat) && resized.length > moved.length &&
              near((resized.beat + resized.length) * 4., std::round((resized.beat + resized.length) * 4.)),
          "resize end did not snap to the project grid");
    rim = f.at(resized.beat + resized.length - 3. / f.beatWidth(), 70);
    f.drag(rim, rim.translated(7.f, 0.f), ModifierKeys::altModifier);
    check(near(f.clip().notes.back().length, resized.length + 7. / f.beatWidth()), "Alt bypass for note ends");

    Clip edge;
    edge.beat = .1;
    edge.length = 1.;
    edge.notes = {{62, .07, .2, .7f}, {65, .81, .19, .8f}, {72, .95, .04, .9f}};
    Session s;
    s.snapGrid = .25;
    check(midi::quantize(s, edge, {}, 1.), "project-aligned clip quantize");
    check(near(edge.notes[0].beat, .15) && near(edge.notes[0].length, .2), "off-grid clip origin");
    check(near(edge.notes[1].beat, .9) && near(edge.notes[1].length, .1), "trim at exclusive clip end");
    check(edge.notes.back().beat < edge.length && edge.notes.back().length > 0, "last onset became unplayable");
    Clip last;
    last.length = 1.;
    last.notes = {{72, .974, .025, .66f}};
    midi::quantize(s, last, {}, 1.);
    check(near(last.notes[0].beat, .75) && near(last.notes[0].length, .025),
          "onset rounded to exclusive clip end");
    checkScaleGuide();
}
} // namespace studio
