#include "MidiPerformanceLane.h"
#include "../Model/MidiExpression.h"
#include "ArrangementGraphics.h"
#include "MeterGrid.h"
#include <cmath>
#include <juce_audio_basics/juce_audio_basics.h>

namespace studio
{
using namespace juce;
namespace
{
constexpr int attack = 1, release = 2, bend = 3, pressure = 4, poly = 5, cc = 100;
constexpr int pencil = 1, selectTool = 2, rampTool = 3, keys = 64, scrollbarWidth = 10, toolbar = 32;
String ccName(int n)
{
    switch (n)
    {
    case 1:
        return "Mod wheel / CC 1";
    case 7:
        return "Volume / CC 7";
    case 10:
        return "Pan / CC 10";
    case 11:
        return "Expression / CC 11";
    case 64:
        return "Sustain / CC 64";
    case 74:
        return "Timbre / CC 74";
    default:
        break;
    }
    if (const char *name = MidiMessage::getControllerName(n))
        return "CC " + String(n) + "  " + String::fromUTF8(name);
    return "CC " + String(n);
}
} // namespace
MidiPerformanceLane::MidiPerformanceLane(Session &s, std::function<Clip *()> source, std::set<int> &notes,
                                         bool secondLane)
    : session(s), clip(std::move(source)), selectedNotes(notes)
{
    setTitle(secondLane ? "Second MIDI performance lane" : "MIDI performance lane");
    setWantsKeyboardFocus(true);
    setOpaque(true);
    for (Component *c : std::initializer_list<Component *>{&kind, &tool, &polyKey, &number, &laneToggle, &velocityRange})
        addAndMakeVisible(c);
    laneToggle.setTitle(secondLane ? "Close second performance lane" : "Toggle second performance lane");
    laneToggle.glyph = secondLane ? ui::Icon::minus : ui::Icon::add;
    laneToggle.setTooltip(secondLane ? "Close this performance lane"
                                     : "Show or hide a second performance lane");
    laneToggle.onClick = [this] {
        if (onLaneToggle)
            onLaneToggle();
    };
    kind.setTitle("Performance lane");
    kind.setTooltip("Choose note velocity, a controller, pitch bend or pressure.");
    kind.addItem("Note velocity", attack);
    kind.addItem("Release velocity", release);
    kind.addSeparator();
    for (int n : {1, 7, 10, 11, 64, 74})
        kind.addItem(ccName(n), cc + n);
    kind.addItem("Pitch bend", bend);
    kind.addItem("Channel pressure", pressure);
    kind.addItem("Poly pressure", poly);
    PopupMenu all;
    for (int bank = 0; bank < 4; ++bank)
    {
        PopupMenu sub;
        for (int i = bank * 32; i < (bank + 1) * 32; ++i)
            if (i != 1 && i != 7 && i != 10 && i != 11 && i != 64 && i != 74)
                sub.addItem(cc + i, ccName(i));
        all.addSubMenu("CC " + String(bank * 32) + " - " + String(bank * 32 + 31), sub);
    }
    kind.getRootMenu()->addSubMenu("More controllers", all);
    kind.setSelectedId(secondLane ? cc + 1 : attack, dontSendNotification);
    kind.onChange = [this] {
        resetGesture(true);
        selected.clear();
        polyKey.setVisible(kind.getSelectedId() == poly);
        reload();
        resized();
    };
    tool.setTitle("Performance editing tool");
    tool.addItem("Draw", pencil);
    tool.addItem("Select", selectTool);
    tool.addItem("Ramp", rampTool);
    tool.setSelectedId(pencil, dontSendNotification);
    tool.onChange = [this] {
        resetGesture(true);
        repaint();
    };
    tool.setTooltip(
        "Draw points or paint velocities. Select to move or box-select. Ramp draws a straight transition.");
    polyKey.setTitle("Poly pressure key");
    for (int p = 0; p < 128; ++p)
        polyKey.addItem(MidiMessage::getMidiNoteName(p, true, true, 4) + "  " + String(p), p + 1);
    polyKey.setSelectedId(selectedPitch + 1, dontSendNotification);
    polyKey.setVisible(false);
    polyKey.onChange = [this] { followPitch(polyKey.getSelectedId() - 1); };
    number.setTitle("Selected MIDI value");
    number.setTooltip("Enter the selected MIDI value. Pitch bend uses -8192 to +8191, with zero at center.");
    number.setInputRestrictions(7, "+-0123456789");
    number.setSelectAllWhenFocused(true);
    number.setJustification(Justification::centred);
    number.onReturnKey = [this] {
        applyValue();
        grabKeyboardFocus();
    };
    velocityRange.setTitle("Remap selected note velocity range");
    velocityRange.setTooltip("Set the softest and loudest selected note attacks while keeping their relative accents.");
    velocityRange.setVisible(kind.getSelectedId() == attack);
    velocityRange.setEnabled(false);
    velocityRange.onClick = [this] { remapVelocity(); };
    setValue(readValue);
}
MidiPerformanceLane::~MidiPerformanceLane()
{
    if (velocityDialog) velocityDialog->exitModalState(0);
}
bool MidiPerformanceLane::velocity() const
{
    return kind.getSelectedId() == attack || kind.getSelectedId() == release;
}
int MidiPerformanceLane::maximum() const
{
    return kind.getSelectedId() == bend ? 16383 : 127;
}
int MidiPerformanceLane::minimum() const
{
    return kind.getSelectedId() == attack ? 1 : 0;
}
MidiControlType MidiPerformanceLane::controlType() const
{
    switch (kind.getSelectedId())
    {
    case bend:
        return MidiControlType::pitchBend;
    case pressure:
        return MidiControlType::channelPressure;
    case poly:
        return MidiControlType::polyPressure;
    default:
        return MidiControlType::cc;
    }
}
int MidiPerformanceLane::controlNumber() const
{
    return kind.getSelectedId() == poly ? selectedPitch
           : kind.getSelectedId() >= cc ? kind.getSelectedId() - cc
                                        : 0;
}
bool MidiPerformanceLane::matches(const MidiControl &p) const
{
    return p.channel == channel && p.type == controlType() && p.number == controlNumber();
}
bool MidiPerformanceLane::visible(const Note &n) const
{
    return showAll || n.channel == channel;
}
bool MidiPerformanceLane::canRemap(const Clip& c, const Note& n) const
{
    return visible(n) && n.beat >= 0. && n.beat < c.length && std::isfinite(n.velocity) && n.velocity > 0.f;
}
int MidiPerformanceLane::velocityOf(const Note &n) const
{
    return jlimit(minimum(), 127,
                  roundToInt(127.f * (kind.getSelectedId() == release ? n.releaseVelocity : n.velocity)));
}
Colour MidiPerformanceLane::colour() const
{
    if (velocity())
        return Colour(kind.getSelectedId() == attack ? 0xfff5b76c : 0xffe7a1bc);
    if (kind.getSelectedId() == bend)
        return Colour(0xffb7a8ff);
    if (kind.getSelectedId() == pressure || kind.getSelectedId() == poly)
        return Colour(0xffed9ed0);
    return Colour(kind.getSelectedId() == cc + 64 ? 0xffefc16f : 0xff65d7c1);
}
Rectangle<int> MidiPerformanceLane::chart() const
{
    return {keys, toolbar + 3, jmax(1, getWidth() - keys - scrollbarWidth), jmax(2, getHeight() - toolbar - 7)};
}
float MidiPerformanceLane::xAt(double beat) const
{
    return float(keys + beat * scale - origin);
}
double MidiPerformanceLane::beatAt(float x, bool snapped, bool bypass) const
{
    auto *c = clip();
    if (!c)
        return 0.;
    auto b = (x - keys + origin) / scale;
    return snapped ? midi::snapStart(session, *c, b, bypass,map) : jlimit(0., jmax(0., c->length - .000001), b);
}
int MidiPerformanceLane::valueAt(float y) const
{
    auto r = chart().reduced(0, 4);
    return jlimit(minimum(), maximum(),
                  roundToInt((r.getBottom() - y) * maximum() / jmax(1.f, float(r.getHeight()))));
}
float MidiPerformanceLane::yAt(int value) const
{
    auto r = chart().reduced(0, 4);
    return r.getBottom() - float(value) * r.getHeight() / maximum();
}
String MidiPerformanceLane::display(int v) const
{
    return String(kind.getSelectedId() == bend ? v - 8192 : v);
}
void MidiPerformanceLane::setValue(int value)
{
    readValue = jlimit(minimum(), maximum(), value);
    number.setText(display(readValue), false);
}
void MidiPerformanceLane::followPitch(int pitch)
{
    if (!isPositiveAndBelow(pitch, 128) || pitch == selectedPitch)
        return;
    selectedPitch = pitch;
    polyKey.setSelectedId(pitch + 1, dontSendNotification);
    if (kind.getSelectedId() == poly)
    {
        resetGesture(true);
        selected.clear();
        reload();
    }
}
void MidiPerformanceLane::refresh(int next, bool all)
{
    map=ConductorMap(session);
    if (next != channel || all != showAll)
    {
        resetGesture(false);
        selected.clear();
    }
    channel = next;
    showAll = all;
    if (gesture == Gesture::none)
        reload();
}
void MidiPerformanceLane::reload()
{
    points.clear();
    if (auto *c = clip(); c && !velocity())
        for (const auto &e : c->controls)
            if (matches(e))
                points[e.beat] = e.value;
    for (auto i = selected.begin(); i != selected.end();)
        if (!points.count(*i))
            i = selected.erase(i);
        else
            ++i;
    velocityOffsets.clear();
    if (auto *c = clip(); c && velocity())
    {
        velocityOffsets.resize(c->notes.size());
        std::map<double, std::vector<size_t>> chords;
        for (size_t i = 0; i < c->notes.size(); ++i)
            if (visible(c->notes[i]))
                chords[c->notes[i].beat].push_back(i);
        for (const auto &group : chords)
        {
            const auto &members = group.second;
            if (members.size() < 2)
                continue;
            const float halfWidth = std::min(7.f, 2.5f * float(members.size() - 1));
            for (size_t i = 0; i < members.size(); ++i)
                velocityOffsets[members[i]] =
                    juce::jmap(float(i) / float(members.size() - 1), -halfWidth, halfWidth);
        }
    }
    updateReadout();
    repaint();
}
float MidiPerformanceLane::velocityX(size_t i, const Note &note) const
{
    const float onset = xAt(note.beat);
    const float handle = onset + (i < velocityOffsets.size() ? velocityOffsets[i] : 0.f);
    return onset >= keys ? jmax(float(keys) + 1.f, handle) : handle;
}
void MidiPerformanceLane::updateReadout()
{
    const bool hasSelection = velocity() ? !selectedNotes.empty() : !selected.empty();
    number.setEnabled(hasSelection);
    const bool attackLane = kind.getSelectedId() == attack;
    velocityRange.setVisible(attackLane);
    const auto* c = clip();
    velocityRange.setEnabled(attackLane && c && std::any_of(selectedNotes.begin(), selectedNotes.end(), [&](int i) {
        return isPositiveAndBelow(i, int(c->notes.size())) && canRemap(*c, c->notes[size_t(i)]);
    }));
    if (gesture != Gesture::none)
        return;
    if (velocity())
    {
        if (auto *c = clip())
            for (int i : selectedNotes)
                if (isPositiveAndBelow(i, int(c->notes.size())) && visible(c->notes[size_t(i)]))
                {
                    setValue(velocityOf(c->notes[size_t(i)]));
                    return;
                }
        number.setText(String::fromUTF8("–"), false);
        return;
    }
    if (!selected.empty())
    {
        if (auto it = points.find(*selected.begin()); it != points.end())
            setValue(it->second);
        return;
    }
    const auto next = points.upper_bound(head);
    const int value =
        next == points.begin() ? defaultMidiValue(controlType(), controlNumber()) : std::prev(next)->second;
    if (value != readValue || number.getText() != display(value))
        setValue(value);
}
void MidiPerformanceLane::timeline(double p, double start, double cursor)
{
    if (scale == p && origin == start)
    {
        if (head == cursor)
            return;
        auto invalidate = [&](double b) {
            if (xAt(b) >= keys - 2 && xAt(b) < getWidth() + 2)
                repaint(roundToInt(xAt(b)) - 2, toolbar, 5, getHeight() - toolbar);
        };
        invalidate(head);
        head = cursor;
        if (!velocity() && selected.empty())
            updateReadout();
        invalidate(head);
        return;
    }
    scale = p;
    origin = start;
    head = cursor;
    if (!velocity() && selected.empty())
        updateReadout();
    repaint();
}
void MidiPerformanceLane::resized()
{
    auto r = getLocalBounds().removeFromTop(toolbar).reduced(7, 3);
    r.removeFromLeft(57);
    kind.setBounds(r.removeFromLeft(jlimit(120, 180, getWidth() / 4)));
    r.removeFromLeft(6);
    tool.setBounds(r.removeFromLeft(76));
    r.removeFromLeft(6);
    if (polyKey.isVisible())
        polyKey.setBounds(r.removeFromLeft(95));
    laneToggle.setBounds(r.removeFromRight(24));
    r.removeFromRight(4);
    number.setBounds(r.removeFromRight(54));
    if (velocityRange.isVisible())
    {
        r.removeFromRight(6);
        velocityRange.setBounds(r.removeFromRight(76));
    }
}
std::map<double, int>::const_iterator MidiPerformanceLane::hitControl(juce::Point<float> pos) const
{
    auto best = points.end();
    float d = 9.f;
    const auto first = (pos.x - keys + origin - 9.) / scale;
    for (auto i = points.lower_bound(first); i != points.end() && xAt(i->first) <= pos.x + 9; ++i)
    {
        auto dist = juce::Point<float>(xAt(i->first), yAt(i->second)).getDistanceFrom(pos);
        if (dist < d)
        {
            best = i;
            d = dist;
        }
    }
    return best;
}
int MidiPerformanceLane::hitNote(juce::Point<float> pos) const
{
    auto *c = clip();
    if (!c)
        return -1;
    int best = -1;
    float distance = std::numeric_limits<float>::max();
    for (size_t i = 0; i < c->notes.size(); ++i)
    {
        auto &n = c->notes[i];
        if (!visible(n))
            continue;
        auto dx = std::abs(velocityX(i, n) - pos.x);
        if (dx > 8.f)
            continue;
        auto d = dx * 5.f + std::abs(yAt(velocityOf(n)) - pos.y);
        if (d < distance)
        {
            best = int(i);
            distance = d;
        }
    }
    return best;
}
void MidiPerformanceLane::paint(Graphics &g)
{
    using namespace arrangementGraphics;
    const auto r = chart();
    auto *c = clip();
    auto tint = colour();
    g.fillAll(Colour(0xff151820));
    g.setColour(Colour(0xff242630));
    g.fillRect(0, 0, getWidth(), toolbar);
    g.setColour(tint);
    g.fillRect(0, 0, 3, toolbar);
    label(g, "Lane", {11, 0, 50, toolbar}, 13.4f, text, true);
    auto detail = Rectangle<int>::leftTopRightBottom(
        (polyKey.isVisible() ? polyKey.getRight() : tool.getRight()) + 10, 0, number.getX() - 50, toolbar);
    if (detail.getWidth() > 81)
        label(g, velocity() && showAll ? String("All channels") : "Channel " + String(channel), detail, 12.f,
              dim);
    if (!polyKey.isVisible() || number.getX() - polyKey.getRight() > 42)
        label(g, "Value", number.getBounds().translated(-45, 0).withWidth(42), 12.f, dim, false,
              Justification::centredRight);
    metric(g, display(maximum()), {3, r.getY(), 53, 16}, 11.f, tint, Justification::centredRight);
    metric(g, display(minimum()), {3, r.getBottom() - 16, 53, 16}, 11.f, dim, Justification::centredRight);
    if (!c)
        return;
    Graphics::ScopedSaveState save(g);
    g.reduceClipRegion(r);
    const auto dirty = g.getClipBounds();
    if (dirty.isEmpty())
        return;
    const float drawLeft = float(jmax(keys, dirty.getX() - 5)),
                drawRight = float(jmin(r.getRight(), dirty.getRight() + 5));
    const double left = (origin + drawLeft - keys) / scale, right = (origin + drawRight - keys) / scale;
    meterGrid::pulses(map,c->beat+left,c->beat+right,scale,[&](double beat,int,int pulse,double,double){g.setColour(Colour(pulse?0xff292d36:0xff383c47));g.drawVerticalLine(roundToInt(xAt(beat-c->beat)),float(r.getY()),float(r.getBottom()));});
    const int halfway = kind.getSelectedId() == bend ? 8192 : 64;
    g.setColour(Colour(0xff343841));
    g.drawHorizontalLine(roundToInt(yAt(halfway)), float(keys), float(r.getRight()));
    auto endX = jlimit(float(keys), float(r.getRight()), xAt(c->length));
    if (endX < r.getRight())
    {
        g.setColour(Colours::black.withAlpha(.4f));
        g.fillRect(endX, float(r.getY()), r.getRight() - endX, float(r.getHeight()));
    }
    if (velocity())
    {
        for (size_t i = 0; i < c->notes.size(); ++i)
        {
            auto &n = c->notes[i];
            if (!visible(n) || n.beat < left - 8 / scale || n.beat > right)
                continue;
            auto it = changedVelocity.find(int(i));
            auto y = yAt(it == changedVelocity.end() ? velocityOf(n) : it->second);
            auto x = velocityX(i, n);
            bool marked = selectedNotes.count(int(i)) > 0;
            g.setColour(marked ? tint : tint.withAlpha(.62f));
            g.fillRect(x - 1.6f, y, 3.2f, jmax(1.f, yAt(0) - y));
            g.setColour(marked ? text : tint);
            g.fillRoundedRectangle(x - 3.8f, y - 2.f, 7.6f, 4.f, 1.4f);
        }
    }
    else
    {
        auto next = points.lower_bound(left);
        bool havePrevious = next != points.begin();
        float px = drawLeft, py = havePrevious ? yAt(std::prev(next)->second)
                                               : yAt(defaultMidiValue(controlType(), controlNumber()));
        Path curve;
        curve.startNewSubPath(px, py);
        for (auto i = next; i != points.end() && i->first <= right; ++i)
        {
            float x = xAt(i->first), y = yAt(i->second);
            curve.lineTo(x, py);
            curve.lineTo(x, y);
            py = y;
        }
        const float tail = jlimit(drawLeft, drawRight, endX);
        curve.lineTo(tail, py);
        g.setColour(tint);
        g.strokePath(curve, PathStrokeType(1.7f));
        Path wash = curve;
        wash.lineTo(tail, float(r.getBottom()));
        wash.lineTo(px, float(r.getBottom()));
        wash.closeSubPath();
        g.setColour(tint.withAlpha(.09f));
        g.fillPath(wash);
        float previousHandle = drawLeft - 10.f;
        for (auto i = next; i != points.end() && i->first <= right; ++i)
        {
            float x = xAt(i->first), y = yAt(i->second);
            bool focus = selected.count(i->first) > 0;
            if (x - previousHandle < 7.f && !focus)
                continue;
            previousHandle = x;
            g.setColour(focus ? text : tint);
            float d = focus ? 6.6f : 4.5f;
            g.fillEllipse(x - d * .5f, y - d * .5f, d, d);
        }
    }
    if (gesture == Gesture::marquee)
    {
        g.setColour(tint.withAlpha(.18f));
        g.fillRect(box);
        g.setColour(tint);
        g.drawRect(box, 1.f);
    }
    if (head >= 0 && head < c->length)
    {
        g.setColour(accent);
        g.drawVerticalLine(roundToInt(xAt(head)), float(r.getY()), float(r.getBottom()));
    }
}
void MidiPerformanceLane::resetGesture(bool restore)
{
    if (gesture != Gesture::none && restore)
    {
        points = originalPoints;
        selected = originalSelected;
        selectedNotes = originalNotes;
    }
    gesture = Gesture::none;
    gestureClip.clear();
    changedVelocity.clear();
    originalPoints.clear();
    originalSelected.clear();
    originalNotes.clear();
    box = {};
    repaint();
}
void MidiPerformanceLane::selectionChanged()
{
    updateReadout();
    if (velocity() && onSelection)
        onSelection();
    repaint();
}
void MidiPerformanceLane::finish()
{
    auto *c = clip();
    if (!c || gestureClip != c->id)
    {
        resetGesture(false);
        reload();
        return;
    }
    bool edited = false;
    if (velocity())
    {
        for (const auto &p : changedVelocity)
            if (isPositiveAndBelow(p.first, int(c->notes.size())))
            {
                auto &n = c->notes[size_t(p.first)];
                if (!visible(n) || p.second == velocityOf(n))
                    continue;
                auto &v = kind.getSelectedId() == release ? n.releaseVelocity : n.velocity;
                v = p.second / 127.f;
                edited = true;
            }
    }
    else if (points != originalPoints)
    {
        auto &controls = c->controls;
        // Preserve simultaneous MIDI ordering. RPN/NRPN selectors can share a tick with data entry,
        // and the same controller can occur twice on that tick. Update only the last displayed value.
        std::set<double> seen;
        for (auto it = controls.rbegin(); it != controls.rend(); ++it)
            if (matches(*it) && seen.insert(it->beat).second)
                if (auto found = points.find(it->beat); found != points.end())
                    it->value = found->second;
        controls.erase(std::remove_if(controls.begin(), controls.end(),
                                      [&](const auto &e) { return matches(e) && !points.count(e.beat); }),
                       controls.end());
        for (const auto &[beat, value] : points)
            if (!originalPoints.count(beat))
                controls.push_back({controlType(), channel, controlNumber(), value, beat});
        std::stable_sort(controls.begin(), controls.end(),
                         [](const auto &a, const auto &b) { return a.beat < b.beat; });
        edited = true;
    }
    resetGesture(false);
    selectionChanged();
    if (edited && onChange)
        onChange();
}
void MidiPerformanceLane::ramp(double a, int av, double b, int bv, bool replace)
{
    auto *c = clip();
    if (!c)
        return;
    if (b < a)
    {
        std::swap(a, b);
        std::swap(av, bv);
    }
    const double width = b - a;
    if (replace)
    {
        points = originalPoints;
        changedVelocity.clear();
        selected.clear();
    }
    auto value = [&](double time) {
        return width > 1e-9 ? roundToInt(av + (bv - av) * jlimit(0., 1., (time - a) / width)) : bv;
    };
    if (velocity())
    {
        for (size_t i = 0; i < c->notes.size(); ++i)
        {
            auto &n = c->notes[i];
            if (visible(n) && n.beat >= a - 1.e-9 && n.beat <= b + 1.e-9)
                changedVelocity[int(i)] = value(n.beat);
        }
        return;
    }
    points.erase(points.lower_bound(a), points.upper_bound(b));
    // Generate real, bounded MIDI events. A receiver holds each value until the next event.
    const int steps = jlimit(1, 256, int(std::ceil(jmin(256., width * 48.))));
    int lastValue = -1;
    for (int i = 0; i <= steps; ++i)
    {
        const double beat = i == steps ? b : a + width * i / steps;
        const int v = value(beat);
        if (v != lastValue || i == steps)
        {
            points[beat] = v;
            lastValue = v;
        }
    }
    selected.clear();
    selected.insert(b);
}
void MidiPerformanceLane::mouseDown(const MouseEvent &e)
{
    // JUCE posts scrollbar notifications asynchronously. Read the current scroll position before a gesture.
    if (onBeginEdit) onBeginEdit();
    auto *c = clip();
    if (!c || !chart().contains(e.getPosition()) || (e.x - keys + origin) / scale >= c->length)
        return;
    grabKeyboardFocus();
    resetGesture(false);
    gestureClip = c->id;
    originalPoints = points;
    originalSelected = selected;
    originalNotes = selectedNotes;
    anchor = last = e.position;
    anchorBeat = beatAt(e.position.x, true, e.mods.isAltDown());
    anchorValue = valueAt(e.position.y);
    bool additive = e.mods.isShiftDown() || e.mods.isCommandDown();
    const auto hit = hitControl(e.position);
    const int note = velocity() ? hitNote(e.position) : -1;
    const bool found = velocity() ? note >= 0 : hit != points.end();
    if (e.mods.isPopupMenu())
    {
        if (!found)
        {
            resetGesture(false);
            return;
        }
        if (velocity())
        {
            if (!selectedNotes.count(note))
                selectedNotes = {note};
        }
        else if (!selected.count(hit->first))
            selected = {hit->first};
        erase();
        return;
    }
    if (tool.getSelectedId() == selectTool)
    {
        if (!found)
        {
            gesture = Gesture::marquee;
            if (!additive)
            {
                selected.clear();
                if (velocity())
                    selectedNotes.clear();
            }
            originalSelected = selected;
            originalNotes = selectedNotes;
            selectionChanged();
            return;
        }
        if (velocity())
        {
            if (additive && selectedNotes.erase(note))
            {
                resetGesture(false);
                selectionChanged();
                return;
            }
            if (!additive && !selectedNotes.count(note))
                selectedNotes.clear();
            selectedNotes.insert(note);
            anchorValue = velocityOf(c->notes[size_t(note)]);
        }
        else
        {
            const auto at = hit->first;
            if (additive && selected.erase(at))
            {
                resetGesture(false);
                repaint();
                return;
            }
            if (!additive && !selected.count(at))
                selected.clear();
            selected.insert(at);
            anchorValue = hit->second;
            anchorBeat = at;
        }
        originalSelected = selected;
        originalNotes = selectedNotes;
        gesture = Gesture::move;
        setValue(anchorValue);
        selectionChanged();
        return;
    }
    gesture = tool.getSelectedId() == rampTool ? Gesture::ramp : Gesture::draw;
    if (velocity())
    {
        if (note >= 0)
        {
            changedVelocity[note] = anchorValue;
            selectedNotes = {note};
        }
        else if (!additive)
            selectedNotes.clear();
    }
    else
    {
        if (hit != points.end())
            anchorBeat = hit->first;
        points[anchorBeat] = anchorValue;
        selected = {anchorBeat};
    }
    setValue(anchorValue);
    selectionChanged();
}
void MidiPerformanceLane::mouseDrag(const MouseEvent &e)
{
    auto *c = clip();
    if (!c || gesture == Gesture::none || gestureClip != c->id)
        return;
    const double to = beatAt(e.position.x, true, e.mods.isAltDown());
    const int value = valueAt(e.position.y);
    if (gesture == Gesture::marquee)
    {
        box = Rectangle<float>(anchor, e.position).getIntersection(chart().toFloat());
        selected = originalSelected;
        selectedNotes = originalNotes;
        if (velocity())
        {
            for (size_t i = 0; i < c->notes.size(); ++i)
            {
                const auto &n = c->notes[i];
                if (visible(n) && box.contains(velocityX(i, n), yAt(velocityOf(n))))
                    selectedNotes.insert(int(i));
            }
        }
        else
            for (auto it = points.lower_bound(beatAt(box.getX(), false, true));
                 it != points.end() && xAt(it->first) <= box.getRight(); ++it)
                if (box.contains(xAt(it->first), yAt(it->second)))
                    selected.insert(it->first);
        selectionChanged();
        return;
    }
    if (gesture == Gesture::move)
    {
        int deltaV = value - valueAt(anchor.y);
        if (velocity())
        {
            changedVelocity.clear();
            for (int i : selectedNotes)
                if (isPositiveAndBelow(i, int(c->notes.size())) && visible(c->notes[size_t(i)]))
                {
                    const auto initial = velocityOf(c->notes[size_t(i)]);
                    const int edited = e.mods.isAltDown()
                                           ? roundToInt(initial * double(value) / jmax(1, anchorValue))
                                           : initial + deltaV;
                    changedVelocity[i] = jlimit(minimum(), maximum(), edited);
                }
        }
        else
        {
            if (originalSelected.empty())
                return;
            double dx = (e.position.x - anchor.x) / scale;
            double dt = std::abs(dx) < 1e-10
                            ? 0.
                            : midi::snapStart(session, *c, anchorBeat + dx, e.mods.isAltDown(),map) - anchorBeat;
            dt = jlimit(-*originalSelected.begin(), jmax(0., c->length - .000001 - *originalSelected.rbegin()),
                        dt);
            points = originalPoints;
            selected.clear();
            for (auto b : originalSelected)
                points.erase(b);
            for (auto b : originalSelected)
            {
                double newBeat = b + dt;
                points[newBeat] = jlimit(minimum(), maximum(), originalPoints.at(b) + deltaV);
                selected.insert(newBeat);
            }
        }
        setValue(anchorValue + deltaV);
        repaint();
        return;
    }
    if (gesture == Gesture::ramp)
        ramp(anchorBeat, anchorValue, to, value, true);
    else if (gesture == Gesture::draw)
    {
        const auto previous = beatAt(last.x, true, e.mods.isAltDown());
        ramp(previous, valueAt(last.y), to, value, false);
        if (velocity() && std::abs(e.position.x - anchor.x) < 4.f)
        {
            const int i = hitNote(anchor);
            if (i >= 0)
                changedVelocity[i] = value;
        }
    }
    last = e.position;
    setValue(value);
    repaint();
}
void MidiPerformanceLane::mouseUp(const MouseEvent &e)
{
    if (gesture == Gesture::none)
        return;
    if (e.getDistanceFromDragStart() > 2)
        mouseDrag(e);
    finish();
}
void MidiPerformanceLane::erase()
{
    auto *c = clip();
    if (!c)
        return;
    gestureClip = c->id;
    originalPoints = points;
    gesture = Gesture::draw;
    if (velocity())
    {
        for (auto i : selectedNotes)
            if (isPositiveAndBelow(i, int(c->notes.size())) && visible(c->notes[size_t(i)]))
                changedVelocity[i] = kind.getSelectedId() == release ? 0 : 96;
    }
    else
    {
        for (auto b : selected)
            points.erase(b);
        selected.clear();
    }
    finish();
}
void MidiPerformanceLane::applyValue()
{
    auto *c = clip();
    if (!c)
        return;
    auto text = number.getText().trim();
    auto digits = text.trimCharactersAtStart("+-");
    if (digits.isEmpty() || !digits.containsOnly("0123456789") || text.length() - digits.length() > 1)
    {
        setValue(readValue);
        return;
    }
    setValue(text.getIntValue() + (kind.getSelectedId() == bend ? 8192 : 0));
    gestureClip = c->id;
    originalPoints = points;
    gesture = Gesture::draw;
    if (velocity())
    {
        for (int i : selectedNotes)
            if (isPositiveAndBelow(i, int(c->notes.size())) && visible(c->notes[size_t(i)]))
                changedVelocity[i] = readValue;
    }
    else
        for (double b : selected)
            if (points.count(b))
                points[b] = readValue;
    finish();
}
void MidiPerformanceLane::remapVelocity()
{
    if (velocityDialog || kind.getSelectedId() != attack || gesture != Gesture::none) return;
    const auto* c = clip();
    if (!c) return;
    std::vector<std::pair<int, Note>> reviewed;
    int softest = 127, loudest = 1;
    for (const auto i : selectedNotes)
        if (isPositiveAndBelow(i, int(c->notes.size())) && canRemap(*c, c->notes[size_t(i)]))
        {
            const auto& note = c->notes[size_t(i)];
            reviewed.emplace_back(i, note);
            const auto value = velocityOf(note);
            softest = std::min(softest, value);
            loudest = std::max(loudest, value);
        }
    if (reviewed.empty()) return;
    auto* dialog = new AlertWindow("Remap note velocities",
        "Set the softest and loudest attacks. Velocities between them keep their relative spacing.",
        MessageBoxIconType::NoIcon, this);
    dialog->addTextEditor("minimum", String(softest), "Softest");
    dialog->addTextEditor("maximum", String(loudest), "Loudest");
    for (const auto* field : {"minimum", "maximum"})
    {
        auto* input = dialog->getTextEditor(field);
        input->setInputRestrictions(3, "0123456789");
        input->setSelectAllWhenFocused(true);
    }
    dialog->addButton("Apply", 1, KeyPress(KeyPress::returnKey));
    dialog->addButton("Cancel", 0, KeyPress(KeyPress::escapeKey));
    dialog->getButton("Apply")->onClick =
        [safe = SafePointer<MidiPerformanceLane>(this), form = SafePointer<AlertWindow>(dialog), source = c->id,
         project = sessionFile(session), selection = selectedNotes, reviewed = std::move(reviewed), softest, loudest] {
            if (!safe || !form) return;
            auto* current = safe->clip();
            if (!current || current->id != source || sessionFile(safe->session) != project ||
                safe->kind.getSelectedId() != attack || safe->selectedNotes != selection ||
                safe->gesture != Gesture::none ||
                !std::all_of(reviewed.begin(), reviewed.end(), [&](const auto& item) {
                    const auto& [i, before] = item;
                    if (!isPositiveAndBelow(i, int(current->notes.size()))) return false;
                    const auto& live = current->notes[size_t(i)];
                    return safe->canRemap(*current, live) && live.pitch == before.pitch && live.channel == before.channel &&
                           live.beat == before.beat && live.length == before.length && live.velocity == before.velocity;
                }))
            {
                form->setMessage("The selected notes changed. Close this window and review the selection again.");
                return;
            }
            auto endpoint = [&](const char* field) {
                const auto value = form->getTextEditorContents(field);
                return value.length() <= 3 && value.containsOnly("0123456789") ? value.getIntValue() : 0;
            };
            const auto low = endpoint("minimum"), high = endpoint("maximum");
            if (low < 1 || high > 127 || low > high)
            {
                form->setMessage("Enter an ordered range from 1 to 127.");
                return;
            }
            if (softest == loudest && low != high)
            {
                form->setMessage("These notes share one velocity. Enter the same value in both fields.");
                return;
            }
            if (safe->onBeginEdit) safe->onBeginEdit();
            safe->gestureClip = source;
            safe->gesture = Gesture::draw;
            for (const auto& [i, before] : reviewed)
            {
                const double t = softest == loudest ? 0. :
                    double(safe->velocityOf(before) - softest) / double(loudest - softest);
                safe->changedVelocity[i] = roundToInt(low + t * (high - low));
            }
            safe->velocityDialog = nullptr;
            form->exitModalState(1);
            safe->finish();
        };
    velocityDialog = dialog;
    dialog->enterModalState(true, nullptr, true);
    dialog->getTextEditor("minimum")->grabKeyboardFocus();
}
bool MidiPerformanceLane::keyPressed(const KeyPress &k)
{
    auto *c = clip();
    if (!c)
        return false;
    auto code = CharacterFunctions::toLowerCase(k.getKeyCode());
    auto mods = k.getModifiers();
    if (mods.isCommandDown() && (code == 'z' || code == 'y'))
    {
        resetGesture(true);
        if (onUndo)
            onUndo(code == 'y' || mods.isShiftDown());
        return true;
    }
    if (mods.isCommandDown() && code == 'a')
    {
        if (velocity())
        {
            selectedNotes.clear();
            for (size_t i = 0; i < c->notes.size(); ++i)
                if (visible(c->notes[i]))
                    selectedNotes.insert(int(i));
        }
        else
        {
            selected.clear();
            for (const auto &p : points)
                selected.insert(p.first);
        }
        selectionChanged();
        return true;
    }
    if (k.isKeyCode(KeyPress::escapeKey))
    {
        resetGesture(true);
        return true;
    }
    if (k.isKeyCode(KeyPress::deleteKey) || k.isKeyCode(KeyPress::backspaceKey))
    {
        erase();
        return true;
    }
    if (k.isKeyCode(KeyPress::spaceKey) && onTransport)
    {
        onTransport();
        return true;
    }
    const bool up = k.isKeyCode(KeyPress::upKey), down = k.isKeyCode(KeyPress::downKey),
               left = k.isKeyCode(KeyPress::leftKey), right = k.isKeyCode(KeyPress::rightKey);
    if (!up && !down && !left && !right)
        return false;
    if ((velocity() && selectedNotes.empty()) || (!velocity() && selected.empty()) ||
        (velocity() && (left || right)))
        return false;
    originalPoints = points;
    gestureClip = c->id;
    gesture = Gesture::move;
    int dv = (up ? 1 : down ? -1 : 0) * (mods.isShiftDown() ? 10 : 1);
    if (velocity())
    {
        for (int i : selectedNotes)
            if (isPositiveAndBelow(i, int(c->notes.size())) && visible(c->notes[size_t(i)]))
                changedVelocity[i] = jlimit(minimum(), maximum(), velocityOf(c->notes[size_t(i)]) + dv);
    }
    else
    {
        double step = timeline::step(session,c->beat+*selected.begin(),map);
        if (mods.isAltDown() || step <= 0)
            step = 1. / 96.;
        double dt = (left ? -1. : right ? 1. : 0.) * step;
        dt = jlimit(-*selected.begin(), jmax(0., c->length - .000001 - *selected.rbegin()), dt);
        auto old = selected;
        selected.clear();
        for (double b : old)
            points.erase(b);
        for (double b : old)
        {
            auto val = jlimit(minimum(), maximum(), originalPoints.at(b) + dv);
            points[b + dt] = val;
            selected.insert(b + dt);
            setValue(val);
        }
    }
    finish();
    return true;
}
void MidiPerformanceLane::mouseWheelMove(const MouseEvent &e, const MouseWheelDetails &w)
{
    if (onWheel)
        onWheel(e, w);
}
String MidiPerformanceLane::getTooltip()
{
    if (velocity())
    {
        auto p = getMouseXYRelative().toFloat();
        auto i = hitNote(p);
        auto *c = clip();
        if (c && i >= 0)
        {
            const auto &n = c->notes[size_t(i)];
            return MidiMessage::getMidiNoteName(n.pitch, true, true, 4) + "  /  Ch " + String(n.channel) +
                   "  /  " + String(velocityOf(n));
        }
    }
    if (velocity())
        return "Draw over note starts to edit velocities, or use Ramp across a phrase. Select handles to edit "
               "exact values. Alt-drag scales selected velocities proportionally. Delete resets velocities.";
    return "Draw or ramp the selected controller on this channel. Select and drag nodes to move them. Shift "
           "extends selection. Alt bypasses snap. Delete removes selected events.";
}
} // namespace studio
