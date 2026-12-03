#include "AutomationEnvelope.h"
#include "SendTargets.h"
#include "MeterGrid.h"
#include "PanAutomation.h"
#include "../Model/Automation.h"
#include "../Model/Timeline.h"
#include "../Model/AutomationCurve.h"
#include "../Model/AutomationText.h"
#include "../Model/SectionAutomation.h"
#include "ArrangementGraphics.h"
#include <juce_audio_basics/juce_audio_basics.h>
#include <algorithm>
#include <cmath>

namespace studio
{
namespace
{
using namespace juce;
using namespace arrangementGraphics;
const Colour surface(0xff151820), rail(0xff1b1f28), seam(0xff383d49), quiet(0xffa8adbd);
constexpr double separation = 1.e-6;
constexpr int toolbar = 31;

std::optional<double> parseBeat(const String& text, const ConductorMap& map)
{
    if (text.containsChar(':')) return timeline::parseMusicalPosition(text.replaceCharacter(':', '.'), map);
    if (const auto beat = automation::quantity(text); beat && beat->unit.isEmpty()) return beat->value;
    return {};
}

class AutomationEditForm final : public Component
{
  public:
    using Apply = std::function<Result(const String&, const String&, const String&)>;
    struct TrimFields { String end, amountLabel; };
    AutomationEditForm(String name, String beat, String initialValue, Apply callback,
                       std::optional<TrimFields> trimFields = {})
        : apply(std::move(callback)), range(trimFields.has_value())
    {
        setTitle(range ? "Trim automation range" : "Edit automation point");
        title.setText(name, dontSendNotification);
        title.setFont(brand::font(17, true));
        positionLabel.setText(range ? "Start beat" : "Beat or bar:beat:tick", dontSendNotification);
        valueLabel.setText(range ? trimFields->amountLabel : "Value", dontSendNotification);
        for (Component *c : std::initializer_list<Component *>{&title, &positionLabel, &valueLabel, &position,
                                                               &value, &error, &cancel, &save})
            addAndMakeVisible(*c);
        position.setTitle(range ? "Range start beat" : "Project beat, zero-based");
        position.setTooltip("Enter a project quarter-note beat from 0, or a named location such as 3:2:000.");
        position.setComponentID(range ? "rangeStart" : "exactBeat");
        value.setTitle(range ? trimFields->amountLabel : "Automation point value");
        value.setComponentID(range ? "rangeAmount" : "exactValue");
        error.setTitle(range ? "Range validation" : "Point validation");
        error.setComponentID(range ? "rangeError" : "exactError");
        error.setColour(Label::textColourId, Colour(0xffffa7a3));
        if (range)
        {
            endLabel.setText("End beat", dontSendNotification);
            end.setTitle("Range end beat");
            end.setTooltip(position.getTooltip());
            end.setComponentID("rangeEnd");
            end.setText(trimFields->end, false);
            addAndMakeVisible(endLabel);
            addAndMakeVisible(end);
        }
        for (auto *e : {&position, &end, &value})
        {
            e->setMultiLine(false);
            e->setSelectAllWhenFocused(true);
            e->onReturnKey = [this] { submit(); };
            e->onEscapeKey = [this] { close(); };
        }
        position.setText(beat, false);
        value.setText(initialValue, false);
        save.setComponentID(range ? "rangeApply" : "exactApply");
        cancel.setComponentID(range ? "rangeCancel" : "exactCancel");
        save.setTooltip(range ? "Apply one trim to the envelope inside this beat range." : "Apply the point edit.");
        save.onClick = [this] { submit(); };
        cancel.onClick = [this] { close(); };
        setSize(352, range ? 201 : 171);
    }
    void focus()
    {
        auto &first = range ? value : position;
        first.grabKeyboardFocus();
        first.selectAll();
    }
    void resized() override
    {
        auto r = getLocalBounds().reduced(10, 6);
        title.setBounds(r.removeFromTop(27));
        auto field = [&](Label& label, TextEditor& editor) {
            auto row = r.removeFromTop(30);
            label.setBounds(row.removeFromLeft(156));
            editor.setBounds(row.reduced(0, 2));
        };
        field(positionLabel, position);
        if (range) field(endLabel, end);
        field(valueLabel, value);
        error.setBounds(r.removeFromTop(38));
        auto buttons = r.removeFromBottom(28);
        save.setBounds(buttons.removeFromRight(78));
        buttons.removeFromRight(6);
        cancel.setBounds(buttons.removeFromRight(78));
    }

  private:
    void close()
    {
        if (auto *callout = findParentComponentOfClass<CallOutBox>())
            callout->dismiss();
    }
    void submit()
    {
        auto r = apply(position.getText(), value.getText(), end.getText());
        if (r.failed())
        {
            error.setText(r.getErrorMessage(), dontSendNotification);
            return;
        }
        close();
    }
    Apply apply;
    const bool range;
    Label title, positionLabel, endLabel, valueLabel, error;
    TextEditor position, end, value;
    TextButton cancel{"Cancel"}, save{"Apply"};
};

} // namespace

class AutomationEnvelope::Control final : public juce::Button
{
public:
    enum class Kind { chooser, read, remove, edit, trim, ramp };
    Control(Kind control, juce::String title) : juce::Button(title), kind(control)
    {
        setTitle(title);
        setWantsKeyboardFocus(true);
        setMouseCursor(juce::MouseCursor::PointingHandCursor);
    }
    juce::String caption;
    juce::Colour pigment = arrangementGraphics::accent;
    bool active = false;

    void paintButton(juce::Graphics& g, bool over, bool down) override
    {
        using namespace juce;
        using namespace arrangementGraphics;
        auto b = getLocalBounds().toFloat().reduced(.5f);
        const bool on = (kind == Kind::read || kind == Kind::ramp) && active;
        const auto fg = !isEnabled() ? quiet.withAlpha(.4f) : (on ? pigment : arrangementGraphics::text);
        auto fill = on ? rail.interpolatedWith(pigment, .13f) : Colour(0xff242933);
        if (over) fill = fill.brighter(.09f);
        if (down) fill = fill.darker(.12f);
        g.setColour(fill); g.fillRoundedRectangle(b, 3.5f);
        g.setColour(hasKeyboardFocus(false) ? pigment : (on ? pigment.withAlpha(.55f) : seam));
        g.drawRoundedRectangle(b, 3.5f, 1.f);
        if (kind == Kind::chooser)
        {
            auto r = getLocalBounds().reduced(7, 0);
            const auto tip = r.removeFromRight(14).toFloat().getCentre();
            juce::Path p;
            p.startNewSubPath(tip.x - 3.5f, tip.y - 1.5f); p.lineTo(tip.x, tip.y + 2); p.lineTo(tip.x + 3.5f, tip.y - 1.5f);
            g.setColour(quiet); g.strokePath(p, PathStrokeType(1.3f));
            label(g, caption, r, 13.f, fg, true);
        }
        else if (kind == Kind::read)
        {
            g.setColour(active ? pigment : quiet);
            auto dot = Rectangle<float>(5, 5).withCentre({ float(b.getX() + 9), b.getCentreY() });
            if (active) g.fillEllipse(dot); else g.drawEllipse(dot, 1.f);
            label(g, active ? "Read" : "Off", getLocalBounds().withTrimmedLeft(16), 12.f, fg, true);
        }
        else if (kind == Kind::edit || kind == Kind::trim || kind == Kind::ramp)
            label(g, caption, getLocalBounds(), 12.f, fg, true,
                  Justification::centred);
        else
        {
            const auto c = b.getCentre();
            Path p; p.startNewSubPath(c.x - 4.5f, c.y - 3.f); p.lineTo(c.x + 4.5f, c.y - 3.f);
            p.startNewSubPath(c.x - 2.f, c.y - 5.f); p.lineTo(c.x + 2.f, c.y - 5.f);
            p.startNewSubPath(c.x - 3.5f, c.y - 1.5f); p.lineTo(c.x - 3.f, c.y + 4.8f); p.lineTo(c.x + 3.f, c.y + 4.8f); p.lineTo(c.x + 3.5f, c.y - 1.5f);
            g.setColour(fg); g.strokePath(p, PathStrokeType(1.3f, PathStrokeType::curved, PathStrokeType::rounded));
        }
    }
private:
    Kind kind;
};

AutomationEnvelope::AutomationEnvelope(Session& s, Arrangement& a)
    : session(s),map(s), owner(a), picker(std::make_unique<Control>(Control::Kind::chooser, "Choose automation target")),
      read(std::make_unique<Control>(Control::Kind::read, "Automation read")),
      remove(std::make_unique<Control>(Control::Kind::remove, "Delete selected automation point")),
      edit(std::make_unique<Control>(Control::Kind::edit,"Edit selected automation point")),
      trim(std::make_unique<Control>(Control::Kind::trim, "Trim automation range")),
      ramp(std::make_unique<Control>(Control::Kind::ramp, "Draw automation ramp"))
{
    setOpaque(true);
    setTitle("Automation envelope");
    setWantsKeyboardFocus(true);
    for (auto* c : { picker.get(), read.get(), remove.get(), edit.get(), trim.get(), ramp.get() }) addAndMakeVisible(c);
    addAndMakeVisible(shape);
    shape.setComponentID("curveShape");
    setShapeChoices();
    shape.onChange=[this]{changeShape();};
    picker->onClick = [this] { finishGesture(); if (owner.onChooseAutomationTarget) owner.onChooseAutomationTarget(); };
    read->setClickingTogglesState(true);
    read->onClick = [this] {
        if (frozenLane())
        {
            refreshControls();
            return;
        }
        finishGesture();
        if (auto* l = lane())
        {
            l->enabled = read->getToggleState();
            refreshControls();
            commit();
        }
    };
    remove->setTooltip("Delete the selected point (Delete or Backspace)");
    remove->onClick = [this] { erasePoint(); };
    edit->caption = "Edit point";
    edit->setComponentID("editAutomationPoint");
    edit->setTooltip("Enter the exact time and value of the selected point (Enter).");
    edit->onClick=[this]{editPoint();};
    trim->caption = "Trim range";
    trim->setComponentID("trimAutomationRange");
    trim->setTooltip("Trim the loop or select another range with Shift+Option/Alt-drag.");
    trim->onClick = [this] { trimRange(); };
    ramp->caption = "Ramp";
    ramp->setComponentID("drawAutomationRamp");
    ramp->setClickingTogglesState(true);
    ramp->setTooltip("Draw a ramp between two values. Drag across the lane and use Option/Alt for free timing.");
    ramp->onClick = [this] { setRampMode(ramp->getToggleState()); };
}
AutomationEnvelope::~AutomationEnvelope(){if(exactBox)exactBox->dismiss();}

Track* AutomationEnvelope::track() const
{
    if (master || trackId.isEmpty()) return nullptr;
    auto it = std::find_if(session.tracks.begin(), session.tracks.end(), [&](const Track& t) { return t.id == trackId; });
    return it != session.tracks.end() ? &*it : nullptr;
}
ParameterLane* AutomationEnvelope::lane() const
{
    if (laneId.isEmpty()) return nullptr;
    auto* t = track();
    if (!master && !t) return nullptr;
    auto& lanes = master ? session.masterParameterLanes : t->parameterLanes;
    auto it = std::find_if(lanes.begin(), lanes.end(), [&](const ParameterLane& l) { return l.id == laneId; });
    return it != lanes.end() ? &*it : nullptr;
}
bool AutomationEnvelope::frozenLane() const
{
    auto *t = track();
    if (!t || !t->freeze)
        return false;
    auto *l = lane();
    if (!l || l->instanceId.isEmpty())
        return false;
    const auto &f = *t->freeze;
    return l->instanceId == f.instrumentId ||
           std::find(f.insertIds.begin(), f.insertIds.end(), l->instanceId) != f.insertIds.end();
}
Send* AutomationEnvelope::sendRoute() const { return sendsUI::automationRoute(track(), laneId); }
bool AutomationEnvelope::isGain() const { return !master && laneId.isEmpty() && track() != nullptr; }
bool AutomationEnvelope::isPan() const { return laneId == panAutomationUI::laneId && track() != nullptr; }
bool AutomationEnvelope::canEditRange() const { return points() && !frozenLane(); }
bool AutomationEnvelope::canTrimRange() const
{
    const auto* target = lane();
    return canEditRange() && (!target || !target->discrete);
}
std::vector<Point>* AutomationEnvelope::points() const
{
    if (auto* l = lane()) return &l->points;
    if (auto* send = sendRoute())
        return sendsUI::isBalanceLane(laneId) ? &send->balanceAutomation : &send->automation;
    if (isPan()) return &track()->panAutomation;
    if (isGain()) return &track()->automation;
    return nullptr;
}
const std::vector<Point>* AutomationEnvelope::visiblePoints() const
{
    return pointDrag ? &pointDrag->proposed : points();
}
void AutomationEnvelope::beginPointDrag(const std::vector<Point>& current)
{
    pointDrag = PointDrag{sessionFile(session), current, current, selected};
}
bool AutomationEnvelope::pointDragIsCurrent() const
{
    const auto* actual = points();
    return pointDrag && actual && !frozenLane() && sessionFile(session) == pointDrag->project &&
           *actual == pointDrag->before;
}
float AutomationEnvelope::maximum() const
{
    return sendRoute() && !sendsUI::isBalanceLane(laneId) ? 2.f : isGain() ? 1.25f : 1.f;
}
float AutomationEnvelope::initial() const
{
    if (auto* send = sendRoute())
        return sendsUI::isBalanceLane(laneId) ? automation::panToUnit(send->balance) : send->gain;
    if (auto* l = lane()) return l->initialValue;
    if (isPan()) return automation::panToUnit(track()->pan);
    return 1.f;
}
juce::Colour AutomationEnvelope::pigment() const
{
    if (auto* t = track()) return t->colour;
    return arrangementGraphics::accent;
}
juce::String AutomationEnvelope::targetName() const
{
    if (auto* l = lane())
        return l->deviceName.isEmpty() ? l->parameterName : l->deviceName + "  /  " + l->parameterName;
    if (auto* send=sendRoute())
        if(auto* target=sendsUI::channel(session,send->targetId))
            return "Send / " + target->name + (sendsUI::isBalanceLane(laneId) ? " / Balance" : " / Level") +
                   (send->enabled ? "" : " (off)");
    return isGain() ? "Track volume" : isPan() ? "Track pan" : "Choose parameter";
}
juce::String AutomationEnvelope::formatted(float v) const
{
    if (isPan() || sendsUI::isBalanceLane(laneId)) return panAutomationUI::format(v);
    if (isGain() || sendRoute()) return v <= 0.f ? juce::String::fromUTF8("−∞ dB") : juce::String(20.*std::log10(v), 1) + " dB";
    if (owner.formatAutomationValue)
        if (auto s = owner.formatAutomationValue(juce::jlimit(0.f, 1.f, v)); s.isNotEmpty()) return s;
    return juce::String(juce::roundToInt(100 * v)) + "%";
}
float AutomationEnvelope::valueAt(double beat) const
{
    const auto* v = visiblePoints();
    if (!v || v->empty()) return initial();
    auto next = std::upper_bound(v->begin(), v->end(), beat, [](double x, const Point& p) { return x < p.beat; });
    if (next == v->end()) return v->back().value;
    if (next == v->begin())
    {
        if (isGain() || next->beat <= 0.) return next->value;
        if(auto* l=lane();l && l->discrete)return initial();
        return initial() + float(juce::jlimit(0., 1., beat / next->beat)) * (automation::arrival(*next) - initial());
    }
    const auto prev = std::prev(next);
    const double length = next->beat - prev->beat;
    return length<=0. ? next->value : automation::value(*prev,automation::arrival(*next),(beat-prev->beat)/length);
}
int AutomationEnvelope::segmentIndex() const
{
    const auto* v=visiblePoints();
    return v && selected>=0 && selected<int(v->size()) && v->size()>1 ? std::min(selected,int(v->size())-2) : -1;
}
juce::Point<float> AutomationEnvelope::controlPosition(int index,int h) const
{
    const auto& v=*visiblePoints();const auto& a=v[size_t(index)];const auto& b=v[size_t(index+1)];
    return {xFor(a.beat+(b.beat-a.beat)*h/3.),yFor(a.value+(automation::arrival(b)-a.value)*(h==1?a.handle1:a.handle2))};
}
int AutomationEnvelope::hitHandle(juce::Point<float> pos) const
{
    const int i=segmentIndex();if(i<0)return 0;
    const auto& v=*visiblePoints();
    if(v[size_t(i)].interpolation!=Interpolation::bezier ||
       xFor(v[size_t(i+1)].beat)-xFor(v[size_t(i)].beat)<32.f || automation::arrival(v[size_t(i+1)])==v[size_t(i)].value)return 0;
    for(int h:{1,2})if(controlPosition(i,h).getDistanceFrom(pos)<8.f)return h;
    return 0;
}
void AutomationEnvelope::setShapeChoices()
{
    using namespace juce;
    shape.clear(dontSendNotification);
    shape.addItem("Linear", 1);
    if (!rampMode) shape.addItem("Hold", 2);
    shape.addItem("Ease in", 3);
    shape.addItem("Ease out", 4);
    shape.addItem("S-curve", 5);
    if (!rampMode) shape.addItem(String::fromUTF8(u8"Bézier"), 6);
    shape.setTitle(rampMode ? "Automation ramp shape" : "Automation segment shape");
    shape.setTextWhenNothingSelected("Curve shape");
    shape.setTooltip(rampMode ? "Choose the shape for the next ramp."
                              : String::fromUTF8(u8"Set the curve leading to the next point. Drag its diamonds to adjust Bézier curvature."));
}
void AutomationEnvelope::setRampMode(bool enabled)
{
    enabled = enabled && canTrimRange();
    if (enabled != rampMode)
    {
        finishGesture();
        rampMode = enabled;
        setShapeChoices();
    }
    refreshControls();
    repaint();
}
namespace
{
using sectionAutomation::RampShape;
std::optional<RampShape> rampShapeForItem(int id)
{
    switch (id)
    {
        case 1: return RampShape::linear;
        case 3: return RampShape::easeIn;
        case 4: return RampShape::easeOut;
        case 5: return RampShape::sCurve;
        default: return {};
    }
}
} // namespace
void AutomationEnvelope::changeShape()
{
    if (frozenLane())
        return;
    const int choice = shape.getSelectedId();
    if (pointDrag) cancelGesture();
    const auto preset = rampShapeForItem(choice);
    if (rampMode)
    {
        if (preset) rampShape = *preset;
        repaint();
        return;
    }
    const int i=segmentIndex();if(i<0)return;
    auto& p=(*points())[size_t(i)];
    const auto before=p;
    if (preset)
    {
        const auto start = sectionAutomation::rampStart(p, *preset);
        p.interpolation = start.interpolation;
        if (p.interpolation == Interpolation::bezier)
        {
            p.handle1 = start.handle1;
            p.handle2 = start.handle2;
        }
    }
    else if (choice == 2) p.interpolation = Interpolation::hold;
    else if (choice == 6)
    {
        if (p.interpolation != Interpolation::bezier) { p.handle1 = 1.f / 3.f; p.handle2 = 2.f / 3.f; }
        p.interpolation = Interpolation::bezier;
    }
    else return;
    if(!(before==p)){refreshControls();commit();}
}
void AutomationEnvelope::setTarget(int index, const juce::String& id)
{
    const bool newMaster = index == -1;
    const juce::String newTrack = juce::isPositiveAndBelow(index, int(session.tracks.size())) ? session.tracks[size_t(index)].id : juce::String();
    if (newMaster != master || newTrack != trackId || id != laneId)
    {
        finishGesture();
        ++targetRevision;
        master = newMaster; trackId = newTrack; laneId = id;
        selected = hovered = -1;
        selectedRange = {};
    }
    refresh();
}
void AutomationEnvelope::setTimeline(int h, int r, double pixels, double origin, double duration)
{
    header = h; right = r; scale = pixels; scroll = origin; beats = duration;
    resized(); repaint();
}
void AutomationEnvelope::setPlayhead(double beat)
{
    if (head == beat) return;
    auto pixel = [&](double b) { return juce::roundToInt(juce::jlimit(-8.f, getWidth() + 8.f, xFor(b))); };
    const auto old = pixel(head); head = beat;
    const auto now = pixel(head);
    if (isVisible())
    {
        repaint(old - 7, toolbar, 14, getHeight());
        repaint(now - 7, toolbar, 14, getHeight());
        repaint(valueBox());
    }
}
void AutomationEnvelope::refresh()
{
    map=ConductorMap(session);
    if (rampMode && !canTrimRange()) setRampMode(false);
    if (pointDrag && !pointDragIsCurrent()) cancelGesture();
    if (frozenLane())
    {
        dragHandle = 0;
        dragSegment = -1;
        if (exactBox)
            exactBox->dismiss();
    }
    const auto* v = visiblePoints();
    if (!v || !juce::isPositiveAndBelow(selected, int(v->size()))) selected = -1;
    if (!v || !juce::isPositiveAndBelow(hovered, int(v->size()))) hovered = -1;
    if (!canEditRange() || selectedRange.getEnd() > beats)
    {
        selectedRange = {};
        rangeAnchor.reset();
    }
    refreshControls(); resized(); repaint();
}
void AutomationEnvelope::refreshControls()
{
    auto* l = lane();
    const auto colour = pigment();
    const bool frozen = frozenLane();
    picker->caption = targetName() + (frozen ? juce::String("  (frozen)") : juce::String());
    picker->setDescription("Current automation target " + picker->caption);
    picker->setTooltip("Choose channel volume, pan, a send or a plug-in parameter. Current target: " + picker->caption);
    picker->pigment = read->pigment = remove->pigment = edit->pigment = trim->pigment = ramp->pigment = colour;
    read->setVisible(l != nullptr);
    read->setEnabled(!frozen);
    read->active = l && l->enabled;
    read->setToggleState(read->active, juce::dontSendNotification);
    read->setTooltip(read->active ? "Suspend automation playback for this parameter" : "Read this parameter envelope during playback");
    const auto* v = visiblePoints();
    remove->setEnabled(!frozen && v && juce::isPositiveAndBelow(selected, int(v->size())));
    edit->setEnabled(remove->isEnabled());
    trim->setEnabled(canTrimRange());
    ramp->setEnabled(trim->isEnabled());
    ramp->active = rampMode;
    ramp->setToggleState(rampMode, juce::dontSendNotification);
    const int seg = segmentIndex();
    shape.setEnabled(!frozen && (rampMode || seg >= 0));
    int shapeId=0;
    if (rampMode)
    {
        for (const auto id : {1, 3, 4, 5})
            if (rampShapeForItem(id) == rampShape) shapeId = id;
    }
    else if(seg>=0)
    {
        const auto& p=(*v)[size_t(seg)];
        shapeId=p.interpolation==Interpolation::linear?1:p.interpolation==Interpolation::hold?2:
            p.handle1==0.f && p.handle2==0.f?3:p.handle1==1.f && p.handle2==1.f?4:
            p.handle1==0.f && p.handle2==1.f?5:6;
    }
    shape.setSelectedId(shapeId,juce::dontSendNotification);
    picker->repaint(); read->repaint(); remove->repaint(); ramp->repaint();
}
juce::Rectangle<int> AutomationEnvelope::chart() const
{
    const int pad = getHeight() > 84 ? 9 : 5;
    return { header, toolbar + pad, juce::jmax(1, right - header), juce::jmax(1, getHeight() - toolbar - 2 * pad) };
}
juce::Rectangle<int> AutomationEnvelope::valueBox() const
{
    return { 9, juce::jmax(42, getHeight() - 42), juce::jmax(1, header - 18), 40 };
}
float AutomationEnvelope::xFor(double b) const { return float(header + b * scale - scroll); }
double AutomationEnvelope::beatAt(float x) const { return (x - header + scroll) / juce::jmax(.0001, scale); }
float AutomationEnvelope::yFor(float v) const { auto p = chart(); return p.getBottom() - p.getHeight() * juce::jlimit(0.f, 1.f, v / maximum()); }
float AutomationEnvelope::valueFor(float y) const { auto p = chart(); return maximum() * juce::jlimit(0.f, 1.f, (p.getBottom() - y) / p.getHeight()); }
void AutomationEnvelope::resized()
{
    const int available = juce::jmax(1, right - header);
    const int rightX = juce::jmin(right, getWidth());
    int end = rightX - 6;
    remove->setBounds(end - 25, 5, 25, 21); end -= 30;
    edit->setBounds(end-62,5,62,21);end-=68;
    if (read->isVisible()) { read->setBounds(end - 51, 5, 51, 21); end -= 57; }
    const int width=juce::jlimit(72,106,available/5);
    shape.setBounds(end-width,4,width,23);end-=width+7;
    ramp->setBounds(end - 54, 5, 54, 21); end -= 60;
    trim->setBounds(end - 84, 5, 84, 21); end -= 90;
    const int free = juce::jmax(1, end - header - 10);
    picker->setBounds(header + 6, 4, juce::jmin(free, juce::jlimit(145, 345, available * 46 / 100)), 23);
}
void AutomationEnvelope::paint(juce::Graphics& g)
{
    using namespace juce;
    using namespace arrangementGraphics;
    g.fillAll(surface);
    auto railArea = getLocalBounds().withWidth(header);
    g.setColour(rail); g.fillRect(railArea);
    g.setColour(Colour(0xff1a1e27)); g.fillRect(header, 0, getWidth() - header, toolbar);
    g.setColour(seam); g.drawHorizontalLine(0, 0, float(getWidth())); g.drawVerticalLine(header - 1, 0, float(getHeight()));
    const auto c = pigment();
    Path glyph;
    glyph.startNewSubPath(12, 21); glyph.lineTo(18, 14); glyph.lineTo(25, 18);
    g.setColour(c); g.strokePath(glyph, PathStrokeType(1.45f));
    for (const auto pt : { juce::Point<float>(12, 21), juce::Point<float>(18, 14), juce::Point<float>(25, 18) })
        g.fillEllipse(pt.x - 1.65f, pt.y - 1.65f, 3.3f, 3.3f);
    label(g, "Automation", { 32, 5, header - 37, 25 }, 15.5f, text, true);
    const auto* t = track();
    const auto source = master ? String("Master bus") : (t ? t->name : String("Choose a channel"));
    label(g, source, { 12, 28, header - 21, 18 }, 12.4f, quiet);
    if (points() && getHeight() > 68 && g.clipRegionIntersects(valueBox()))
    {
        auto value = valueBox();
        metric(g, formatted(valueAt(head)), value.removeFromTop(24), 17.5f, c);
        if (getHeight() >= 89) label(g, "At playhead", value.withHeight(14), 11.4f, quiet);
    }
    const auto* v = visiblePoints();
    auto toolbarSpace = Rectangle<int>(picker->getRight() + 9, 5,
                            juce::jmax(0, trim->getX() - picker->getRight() - 17), 22);
    if (toolbarSpace.getWidth() > 104 && v)
    {
        const auto help = !selectedRange.isEmpty()
            ? timeline::musicalPosition(selectedRange.getStart(), map) + " - " +
              timeline::musicalPosition(selectedRange.getEnd(), map)
            : rampMode ? "Drag to draw a ramp" : selected >= 0 && selected < int(v->size())
                ? "Point " + String(selected + 1) + "   /   " + timeline::musicalPosition((*v)[size_t(selected)].beat, map)
                : v->empty() ? "Click the grid to add a point" : String(int(v->size())) + (v->size() == 1 ? " point" : " points");
        label(g, help, toolbarSpace, 11.8f, quiet);
    }
    g.setColour(seam); g.drawHorizontalLine(toolbar - 1, float(header), float(right));
    if (v) paintCurve(g);
    else label(g, "Choose a plug-in parameter to edit its envelope.", chart().reduced(10, 0), 13.f, quiet);
}

void AutomationEnvelope::paintCurve(juce::Graphics& g)
{
    using namespace juce;
    using namespace arrangementGraphics;
    Graphics::ScopedSaveState clipped(g);
    if (!g.reduceClipRegion({ header, toolbar, juce::jmax(1, right - header), juce::jmax(1, getHeight() - toolbar) })) return;
    const auto plot = chart();
    const auto visible = g.getClipBounds();
    const float left = float(juce::jmax(header, visible.getX() - 2));
    const float end = float(juce::jmin(right, visible.getRight() + 2));
    const auto from = beatAt(left), to = beatAt(end);
    meterGrid::pulses(map,from,to,scale,[&](double b,int,int pulse,double,double){g.setColour(Colour(pulse?0xff232834:0xff383d48));g.drawVerticalLine(roundToInt(xFor(b)),float(toolbar),float(getHeight()));});
    if (!selectedRange.isEmpty())
    {
        const auto a = std::clamp(xFor(selectedRange.getStart()), left, end);
        const auto b = std::clamp(xFor(selectedRange.getEnd()), left, end);
        g.setColour(pigment().withAlpha(.16f));
        g.fillRect(a, float(toolbar), b - a, float(getHeight() - toolbar));
    }
    const bool volume = isGain() || (sendRoute() && !sendsUI::isBalanceLane(laneId));
    const auto max = maximum();
    const int ticks = plot.getHeight() >= 55 ? 3 : 2;
    const std::array<float, 3> values = { 0.f, volume && plot.getHeight() >= 80 ? 1.f : .5f, max };
    for (int i = 0; i < 3; ++i)
    {
        if (i == 1 && ticks < 3) continue;
        g.setColour(i == 1 ? Colour(0xff3b404d) : Colour(0xff2b303c));
        g.drawHorizontalLine(roundToInt(yFor(values[size_t(i)])), left, end);
    }

    const auto* l = lane();
    const auto* v = visiblePoints();
    if (!v) return;
    const auto* send = sendRoute();
    const auto c = ((l && !l->enabled) || (send && !send->enabled)) ? quiet.withAlpha(.65f) : pigment();
    Path curve;
    curve.startNewSubPath(left,yFor(valueAt(from)));
    auto next=std::upper_bound(v->begin(),v->end(),from,[](double t,const Point& p){return t<p.beat;});
    double pos=from;
    while(next!=v->end() && pos<to)
    {
        Point start=next==v->begin()?Point{0.,isGain()?next->value:initial(),l && l->discrete?Interpolation::hold:Interpolation::linear}:*(next-1);
        if(start.beat<pos && next->beat>pos)start=automation::split(start,*next,pos);
        Point finish=*next;
        if(finish.beat>to && to>start.beat)finish=automation::split(start,finish,to);
        const float x=xFor(finish.beat),y=yFor(automation::arrival(finish));
        if(start.interpolation==Interpolation::hold)curve.lineTo(x,yFor(start.value));
        if(start.interpolation==Interpolation::bezier)
        {
            const auto w=finish.beat-start.beat;const auto dy=automation::arrival(finish)-start.value;
            curve.cubicTo(xFor(start.beat+w/3),yFor(start.value+dy*start.handle1),
                          xFor(start.beat+w*2/3),yFor(start.value+dy*start.handle2),x,y);
        }
        else curve.lineTo(x,y);
        if(finish.incomingValue>=0.f)curve.lineTo(x,yFor(finish.value));
        pos=finish.beat;++next;
    }
    curve.lineTo(end,yFor(valueAt(to)));
    if (v->empty())
    {
        Path dashes;
        constexpr float pattern[] { 4.f, 4.f };
        PathStrokeType(1.2f).createDashedStroke(dashes, curve, pattern, 2);
        g.setColour(c.withAlpha(.62f)); g.fillPath(dashes);
    }
    else
    {
        Path wash(curve);
        wash.lineTo(end, float(getHeight())); wash.lineTo(left, float(getHeight())); wash.closeSubPath();
        g.setGradientFill(ColourGradient(c.withAlpha(.14f), 0, float(plot.getY()), c.withAlpha(.016f), 0, float(plot.getBottom()), false));
        g.fillPath(wash);
        g.setColour(Colour(0xff101219)); g.strokePath(curve, PathStrokeType(3.2f));
        g.setColour(c); g.strokePath(curve, PathStrokeType(1.65f, PathStrokeType::curved, PathStrokeType::rounded));
    }
    // Native-unit axis labels occupy the far end of the lane without shifting
    // the graph's beat origin away from the arrangement ruler.
    for (int i = 0; i < 3; ++i)
    {
        if (visible.getRight() < right - 90 || (i == 1 && ticks < 3)) continue;
        auto val = values[size_t(i)];
        auto labelY = jlimit(toolbar, jmax(toolbar, getHeight() - 14), roundToInt(yFor(val)) - 7);
        const auto valueText = formatted(val);
        const int labelWidth = jlimit(36, 86, roundToInt(valueText.length() * 6.8f + 9));
        Rectangle<int> axis(right - labelWidth - 3, labelY, labelWidth, 14);
        if (!axis.intersects(visible)) continue;
        g.setColour(surface.withAlpha(.87f)); g.fillRoundedRectangle(axis.toFloat(), 2);
        metric(g, valueText, axis.reduced(3, 0), 10.6f, quiet, Justification::centredRight);
    }
    const float playX = xFor(head);
    if (playX >= header && playX < right)
    {
        g.setColour(accent.withAlpha(.77f)); g.drawLine(playX + .5f, float(toolbar), playX + .5f, float(getHeight()), 1.2f);
        const auto y = yFor(valueAt(head));
        g.setColour(surface); g.fillEllipse(playX - 3, y - 3, 6, 6);
        g.setColour(accent); g.drawEllipse(playX - 2.8f, y - 2.8f, 5.6f, 5.6f, 1.2f);
    }
    // Include handles whose centres lie just outside a narrow repaint stripe.
    auto node = std::lower_bound(v->begin(), v->end(), beatAt(left - 8), [](const Point& p, double b) { return p.beat < b; });
    for (; node != v->end() && node->beat <= beatAt(end + 8); ++node)
    {
        const int index = int(node - v->begin());
        const float x = xFor(node->beat), y = yFor(node->value);
        const bool focus = index == selected || index == hovered;
        const float radius = focus ? 4.5f : 3.15f;
        if (focus)
        {
            g.setColour(c.withAlpha(.22f)); g.fillEllipse(x - 7, y - 7, 14, 14);
        }
        g.setColour(focus ? c : surface); g.fillEllipse(x - radius, y - radius, radius * 2, radius * 2);
        g.setColour(focus ? text : c); g.drawEllipse(x - radius, y - radius, radius * 2, radius * 2, focus ? 1.4f : 1.2f);
    }
    const int segment=segmentIndex();
    if(segment>=0)
    {
        const auto& a=(*v)[size_t(segment)];const auto& b=(*v)[size_t(segment+1)];
        if(a.interpolation==Interpolation::bezier && xFor(b.beat)-xFor(a.beat)>=32.f && a.value!=automation::arrival(b))
        {
            for(int h:{1,2})
            {
                auto grip=controlPosition(segment,h);
                const auto& anchor=h==1?a:b;
                g.setColour(c.withAlpha(.55f));g.drawLine(xFor(anchor.beat),yFor(h==1?anchor.value:automation::arrival(anchor)),grip.x,grip.y,.85f);
                Path diamond;diamond.addQuadrilateral(grip.x,grip.y-4,grip.x+4,grip.y,grip.x,grip.y+4,grip.x-4,grip.y);
                g.setColour(surface);g.fillPath(diamond);g.setColour(c);g.strokePath(diamond,PathStrokeType(1.4f));
            }
        }
    }
    const int focus = pointDrag || hovered < 0 ? selected : hovered;
    if (isPositiveAndBelow(focus, int(v->size())))
    {
        const auto& p = (*v)[size_t(focus)];
        const auto at = xFor(p.beat); const auto y = roundToInt(yFor(p.value));
        if (at >= header && at <= right)
        {
            const auto x = roundToInt(at);
            const auto caption = formatted(p.value);
            const int width = jmin(right - header, jlimit(41, 119, roundToInt(caption.length() * 7.f + 14)));
            auto chip = Rectangle<int>(jlimit(header, jmax(header, right - width), x + 8), y - 24, width, 18);
            if (chip.getY() < toolbar + 1) chip.setY(jmin(getHeight() - 19, y + 7));
            g.setColour(Colour(0xff222630)); g.fillRoundedRectangle(chip.toFloat(), 3.f);
            g.setColour(c.withAlpha(.76f)); g.drawRoundedRectangle(chip.toFloat().reduced(.5f), 3.f, 1.f);
            metric(g, caption, chip.reduced(3, 0), 11.4f, text, Justification::centred);
        }
    }
    paintRamp(g);
}

void AutomationEnvelope::paintRamp(juce::Graphics& g)
{
    using namespace juce;
    if (!rampDrag) return;
    auto left = rampDrag->anchor, rightPoint = rampDrag->edge;
    if (left.beat > rightPoint.beat) std::swap(left, rightPoint);
    left = sectionAutomation::rampStart(left, rampShape);
    const auto x0 = xFor(left.beat), x1 = xFor(rightPoint.beat);
    const auto y0 = yFor(left.value), y1 = yFor(rightPoint.value);
    const auto c = pigment().interpolatedWith(Colours::white, .24f);
    g.setColour(c.withAlpha(.15f));
    g.fillRect(x0, float(toolbar), x1 - x0, float(getHeight() - toolbar));
    g.setColour(c.withAlpha(.65f));
    for (const auto pixel : {x0, x1})
        g.drawVerticalLine(roundToInt(pixel), float(toolbar), float(getHeight()));
    Path line;
    line.startNewSubPath(x0, y0);
    if (left.interpolation == Interpolation::bezier)
    {
        const auto step = (x1 - x0) / 3.f;
        const auto change = rightPoint.value - left.value;
        line.cubicTo(x0 + step, yFor(left.value + change * left.handle1),
                     x1 - step, yFor(left.value + change * left.handle2), x1, y1);
    }
    else line.lineTo(x1, y1);
    g.setColour(c);
    g.strokePath(line, PathStrokeType(2.5f));
    for (const auto p : {juce::Point<float>{x0, y0}, juce::Point<float>{x1, y1}})
        g.fillEllipse(p.x - 3.5f, p.y - 3.5f, 7.f, 7.f);

    const auto caption = formatted(rampDrag->edge.value);
    const int width = jmin(jmax(1, right - header), jlimit(41, 119, roundToInt(caption.length() * 7.f + 14)));
    const auto ex = roundToInt(xFor(rampDrag->edge.beat)), ey = roundToInt(yFor(rampDrag->edge.value));
    auto chip = Rectangle<int>(jlimit(header, jmax(header, right - width), ex + 8), ey - 24, width, 18);
    if (chip.getY() < toolbar + 1) chip.setY(jmin(getHeight() - 19, ey + 7));
    g.setColour(Colour(0xff222630));
    g.fillRoundedRectangle(chip.toFloat(), 3.f);
    g.setColour(c);
    g.drawRoundedRectangle(chip.toFloat().reduced(.5f), 3.f, 1.f);
    arrangementGraphics::metric(g, caption, chip.reduced(3, 0), 11.4f, arrangementGraphics::text, Justification::centred);
}

double AutomationEnvelope::limitBeat(double value, bool free, int index) const
{
    double low = 0, high = beats;
    if (const auto* v = visiblePoints(); v && juce::isPositiveAndBelow(index, int(v->size())))
    {
        if (index > 0) low = (*v)[size_t(index - 1)].beat + separation;
        if (index + 1 < int(v->size())) high = juce::jmin(high, (*v)[size_t(index + 1)].beat - separation);
        if (high < low) return (*v)[size_t(index)].beat;
    }
    return meterGrid::snapWithin(session,map,value,low,high,free);
}
int AutomationEnvelope::nearest(juce::Point<float> pos) const
{
    const auto* v = visiblePoints();
    if (!v || pos.x < header - 1 || pos.y < toolbar) return -1;
    const double firstBeat = beatAt(pos.x - 9), lastBeat = beatAt(pos.x + 9);
    auto first = std::lower_bound(v->begin(), v->end(), firstBeat, [](const Point& p, double b) { return p.beat < b; });
    float distance = 8.5f; int closest = -1;
    for (; first != v->end() && first->beat <= lastBeat; ++first)
    {
        const auto d = juce::Point<float>(xFor(first->beat), yFor(first->value)).getDistanceFrom(pos);
        if (d < distance) { closest = int(first - v->begin()); distance = d; }
    }
    return closest;
}
void AutomationEnvelope::notifyPreview()
{
    if (!owner.onAutomationPreview) return;
    if (!pointDrag)
    {
        owner.onAutomationPreview(nullptr);
        return;
    }
    using Kind = automation::CurvePreview::Kind;
    const auto* send = sendRoute();
    const auto kind = lane() ? Kind::parameter : isPan() ? Kind::pan : !send ? Kind::level :
                      sendsUI::isBalanceLane(laneId) ? Kind::sendBalance : Kind::sendLevel;
    const automation::CurvePreview preview{kind, trackId, send ? send->targetId : laneId, pointDrag->proposed};
    owner.onAutomationPreview(&preview);
}
void AutomationEnvelope::commit()
{
    repaint();
    if (lane() && owner.onParameterAutomationChange) owner.onParameterAutomationChange();
    else if (owner.onMixChange) owner.onMixChange();
    else if (owner.onChange) owner.onChange();
}
Point AutomationEnvelope::rampPoint(const juce::MouseEvent& e) const
{
    return {limitBeat(beatAt(e.position.x), e.mods.isAltDown(), -1), valueFor(e.position.y)};
}
void AutomationEnvelope::commitRamp(const juce::MouseEvent& e)
{
    const auto gesture = std::move(*rampDrag);
    rampDrag.reset();
    repaint();
    if (!e.mouseWasDraggedSinceMouseDown()) return;
    auto* data = points();
    if (!rampMode || !canTrimRange() || sessionFile(session) != gesture.project ||
        *data != gesture.before || initial() != gesture.initial)
    {
        rangeStatus("The automation changed during the drag. Draw the ramp again.");
        return;
    }
    const auto edge = rampPoint(e);
    const auto style = rangeStyle(*data);
    if (auto result = sectionAutomation::writeRamp(*data, style.initial, style.firstShape, style.limit,
                                                    gesture.anchor, edge, rampShape); result.failed())
    {
        rangeStatus(result.getErrorMessage());
        return;
    }
    if (*data == gesture.before) return;
    selectedRange = juce::Range<double>::between(gesture.anchor.beat, edge.beat);
    refreshControls();
    commit();
}
void AutomationEnvelope::mouseDown(const juce::MouseEvent& e)
{
    if (frozenLane())
        return;
    if (e.y < toolbar || e.x < header || e.x >= right) return;
    grabKeyboardFocus();
    finishGesture();
    auto* v = points();
    if (!v) { if (owner.onChooseAutomationTarget) owner.onChooseAutomationTarget(); return; }
    if (rampMode && e.mods.isLeftButtonDown() && !e.mods.isPopupMenu() && canTrimRange())
    {
        const auto at = rampPoint(e);
        rampDrag = RampDrag{sessionFile(session), at, at, initial(), *v};
        selected = hovered = -1;
        selectedRange = {};
        refreshControls();
        repaint();
        return;
    }
    if (e.mods.isShiftDown() && e.mods.isAltDown() && !e.mods.isPopupMenu() && canEditRange())
    {
        rangeAnchor = limitBeat(beatAt(e.position.x), false, -1);
        selectedRange = {};
        selected = hovered = -1;
        refreshControls();
        repaint();
        return;
    }
    dragSegment=-1;dragHandle=0;
    if(!e.mods.isPopupMenu())
    {
        int h=hitHandle(e.position),seg=segmentIndex();
        if(!h && e.mods.isCommandDown() && v->size()>1)
        {
            const double t=beatAt(e.position.x);
            const auto r=std::upper_bound(v->begin(),v->end(),t,[](double x,const Point& p){return x<p.beat;});
            if(r!=v->begin() && r!=v->end() && std::abs(e.position.y-yFor(valueAt(t)))<=10.f)
            {
                const auto& l=*(r-1);const double u=(t-l.beat)/(r->beat-l.beat);
                if(u>.025 && u<.975 && r->value!=l.value)
                {seg=int(r-v->begin())-1;selected=seg;h=3;bendWeight=3*u*(1-u);}
            }
        }
        if(h && seg>=0)
        {
            beginPointDrag(*v);
            dragSegment=seg;dragHandle=h;pressValue=valueFor(e.position.y);
            original=(*v)[size_t(seg)];refreshControls();repaint();return;
        }
    }
    selected = nearest(e.position);
    hovered = selected;
    if (e.mods.isPopupMenu())
    {
        if (selected >= 0) erasePoint();
        else
        {
            refreshControls();
            repaint();
            showRangeMenu();
        }
        return;
    }
    beginPointDrag(*v);
    v = &pointDrag->proposed;
    if (selected < 0)
    {
        const double b = limitBeat(beatAt(e.position.x), e.mods.isAltDown(), -1);
        auto at = std::lower_bound(v->begin(), v->end(), b, [](const Point& p, double beat) { return p.beat < beat; });
        if (at != v->begin() && std::abs(std::prev(at)->beat - b) < separation) --at;
        if (at == v->end() || std::abs(at->beat - b) >= separation)
        {
            Point added{b,valueFor(e.position.y)};
            if(auto* l=lane();l && l->discrete)added.interpolation=Interpolation::hold;
            if(at!=v->begin() && at!=v->end())
            {
                auto& left=*(at-1);
                const float rendered=valueAt(b);
                auto split=automation::split(left,*at,b);
                if(std::abs(e.position.y-yFor(rendered))>4.f)split.value=added.value;
                added=split;
            }
            at=v->insert(at,added);
            original = *at;
        }
        else
        {
            original = *at;
            at->value = valueFor(e.position.y);
        }
        selected = int(at - v->begin());
    }
    else original = (*v)[size_t(selected)];
    hovered = selected;
    refreshControls(); repaint();
    if (pointDrag->before != *v) notifyPreview();
}
void AutomationEnvelope::mouseDrag(const juce::MouseEvent& e)
{
    if (frozenLane())
        return;
    if (rampDrag)
    {
        rampDrag->edge = rampPoint(e);
        repaint();
        return;
    }
    if (rangeAnchor)
    {
        const auto edge = limitBeat(beatAt(e.position.x), false, -1);
        selectedRange = juce::Range<double>::between(*rangeAnchor, edge);
        repaint();
        return;
    }
    if (!pointDrag || !e.mouseWasDraggedSinceMouseDown()) return;
    if (!pointDragIsCurrent()) { cancelGesture(); return; }
    auto& v = pointDrag->proposed;
    if (!juce::isPositiveAndBelow(selected, int(v.size()))) return;
    if(dragSegment>=0)
    {
        auto& p=v[size_t(dragSegment)];const float delta=automation::arrival(v[size_t(dragSegment+1)])-p.value;
        if(delta==0.f)return;
        p.interpolation=Interpolation::bezier;
        const auto norm=juce::jlimit(0.f,1.f,(valueFor(e.position.y)-p.value)/delta);
        if(dragHandle==1)p.handle1=norm;
        else if(dragHandle==2)p.handle2=norm;
        else
        {
            const auto move=float((valueFor(e.position.y)-pressValue)/(delta*bendWeight));
            p.handle1=juce::jlimit(0.f,1.f,(original.interpolation==Interpolation::bezier?original.handle1:1.f/3.f)+move);
            p.handle2=juce::jlimit(0.f,1.f,(original.interpolation==Interpolation::bezier?original.handle2:2.f/3.f)+move);
        }
        refreshControls();notifyPreview();repaint();return;
    }
    auto& p = v[size_t(selected)];
    const auto b = limitBeat(original.beat + e.getDistanceFromDragStartX() / scale, e.mods.isAltDown(), selected);
    const auto val = e.mods.isShiftDown() ? juce::jlimit(0.f, maximum(), original.value - maximum() * e.getDistanceFromDragStartY() / (6.f * chart().getHeight()))
                                         : valueFor(e.position.y);
    if (b == p.beat && p.value == val) return;
    p.beat=b;p.value=val;
    notifyPreview(); repaint();
}
void AutomationEnvelope::finishGesture()
{
    if (rampDrag)
    {
        rampDrag.reset();
        repaint();
    }
    if (rangeAnchor)
    {
        rangeAnchor.reset();
        if (selectedRange.getLength() < 1. / 960. - separation) selectedRange = {};
        repaint();
    }
    if (pointDrag) cancelGesture();
}
void AutomationEnvelope::mouseUp(const juce::MouseEvent& e)
{
    if (rampDrag) commitRamp(e);
    else if (pointDrag) commitPointGesture();
    else finishGesture();
}
void AutomationEnvelope::cancelGesture()
{
    if (!pointDrag) return;
    selected = hovered = pointDrag->selection;
    pointDrag.reset();
    dragSegment = -1;
    dragHandle = 0;
    notifyPreview();
    refreshControls();
    repaint();
}
void AutomationEnvelope::commitPointGesture()
{
    if (!pointDragIsCurrent()) { cancelGesture(); return; }
    const bool changed = pointDrag->proposed != pointDrag->before;
    if (changed) *points() = std::move(pointDrag->proposed);
    pointDrag.reset();
    dragSegment = -1;
    dragHandle = 0;
    notifyPreview();
    refreshControls();
    if (changed) commit();
    else repaint();
}
void AutomationEnvelope::editPoint()
{
    if (frozenLane())
        return;
    using namespace juce;
    finishGesture();
    const auto *nodes = points();
    if (!nodes || !isPositiveAndBelow(selected, (int)nodes->size()))
        return;
    if (exactBox)
        exactBox->dismiss();
    const auto before = (*nodes)[(size_t)selected];
    const int index = selected;
    const auto revision = targetRevision;
    const auto project = session.folder, manifest = sessionFile(session);
    const auto instance = lane() ? lane()->instanceId : String{};
    const auto parameter = lane() ? lane()->parameterId : String{};
    const auto spelling = formatted(before.value);
    auto positionText = String(before.beat, 12).trimCharactersAtEnd("0").trimCharactersAtEnd(".");
    if (positionText.isEmpty())
        positionText = "0";
    auto safe = Component::SafePointer<AutomationEnvelope>(this);
    auto form = std::make_unique<AutomationEditForm>(
        targetName(), positionText, spelling,
        [safe, before, index, revision, project, manifest, instance, parameter, positionText,
         spelling](const String &position, const String &value, const String&) {
            if (!safe || safe->frozenLane() || safe->targetRevision != revision ||
                safe->session.folder != project || sessionFile(safe->session) != manifest ||
                safe->selected != index)
                return Result::fail("The project, lane or selected point has changed.");
            auto *data = safe->points();
            auto *lane = safe->lane();
            if (!data || !isPositiveAndBelow(index, (int)data->size()) ||
                !((*data)[(size_t)index] == before) ||
                (lane && (lane->instanceId != instance || lane->parameterId != parameter)))
                return Result::fail("This point has changed. Reopen it to edit.");
            Point edited = before;
            if (position.trim() != positionText)
            {
                const auto at = parseBeat(position, safe->map);
                if(!at||*at<0||*at>safe->beats)
                    return Result::fail("Enter a valid project beat or bar:beat:tick position.");
                edited.beat=*at;
                for (size_t i = 0; i < data->size(); ++i)
                    if (i != (size_t)index && std::abs((*data)[i].beat - edited.beat) < separation)
                        return Result::fail("Another point already occupies that time.");
            }
            if (value.trim() != spelling.trim())
            {
                if (safe->isPan() || sendsUI::isBalanceLane(safe->laneId))
                {
                    if (const auto pan = panAutomationUI::parse(value)) edited.value = *pan;
                    else return Result::fail("Enter Center, L or R with a percentage, or a signed percentage from -100 to 100.");
                }
                else if (safe->isGain() || safe->sendRoute())
                {
                    auto text = automation::cleanNumber(value).toLowerCase();
                    if (text.endsWith("db"))
                        text = text.dropLastCharacters(2).trim();
                    if (text == "-inf" || text == "-infinity" || text == String::fromUTF8("-∞"))
                        edited.value = 0;
                    else
                    {
                        auto db = automation::quantity(text);
                        if (!db || db->unit.isNotEmpty() ||
                            db->value > 20. * std::log10(double(safe->maximum())) + 1.e-9)
                            return Result::fail("Enter a valid gain in dB, or -inf for silence.");
                        const auto gain = (float)std::pow(10., db->value / 20.);
                        if (!std::isfinite(gain) || gain <= 0)
                            return Result::fail("This gain is too small. Use -inf for silence.");
                        edited.value = gain;
                    }
                }
                else if (lane && safe->owner.parseAutomationValue)
                {
                    auto r = safe->owner.parseAutomationValue(*lane, value, edited.value);
                    if (r.failed())
                        return r;
                }
                else
                    return Result::fail("The assigned parameter is unavailable.");
            }
            if (edited == before)
                return Result::ok();
            data->erase(data->begin() + index);
            auto at = std::lower_bound(data->begin(), data->end(), edited.beat,
                                       [](const Point &p, double b) { return p.beat < b; });
            safe->selected = int(at - data->begin());
            data->insert(at, edited);
            safe->hovered = -1;
            safe->refreshControls();
            safe->commit();
            return Result::ok();
        });
    auto *field = form.get();
    auto *parent = getTopLevelComponent();
    const auto anchor = parent->getLocalArea(edit.get(), edit->getLocalBounds());
    exactBox = &CallOutBox::launchAsynchronously(std::move(form), anchor, parent);
    exactBox->setDismissalMouseClicksAreAlwaysConsumed(true);
    field->focus();
}
AutomationEnvelope::RangeStyle AutomationEnvelope::rangeStyle(const std::vector<Point>& data) const
{
    const auto* target = lane();
    const bool volume = isGain();
    return {volume && !data.empty() ? data.front().value : initial(),
            volume ? 4.f : maximum(),
            volume || (target && target->discrete) ? Interpolation::hold : Interpolation::linear};
}
juce::Range<double> AutomationEnvelope::rangeToEdit() const
{
    return selectedRange.isEmpty() ? timeline::bounds(session, true, map) : selectedRange;
}
bool AutomationEnvelope::hasMatchingRangeCopy() const
{
    if (!canEditRange() || !copiedRange) return false;
    const auto& copied = *copiedRange;
    const auto* target = lane();
    return copied.project == sessionFile(session) && copied.track == trackId && copied.lane == laneId &&
           copied.master == master &&
           (target ? copied.instance == target->instanceId && copied.parameter == target->parameterId &&
                     copied.discrete == target->discrete
                   : copied.instance.isEmpty() && copied.parameter.isEmpty());
}
bool AutomationEnvelope::canPasteRange(double at) const
{
    return hasMatchingRangeCopy() && std::isfinite(at) && at >= 0. && at + copiedRange->length <= beats;
}
bool AutomationEnvelope::canFitCopiedRange(juce::Range<double> target) const
{
    return hasMatchingRangeCopy() && std::isfinite(target.getStart()) && std::isfinite(target.getEnd()) &&
           target.getStart() >= 0. && target.getEnd() <= beats && target.getLength() >= 1. / 960. - separation;
}
void AutomationEnvelope::rangeStatus(const juce::String& status)
{
    if (owner.onClipBatchMessage) owner.onClipBatchMessage(status);
}
void AutomationEnvelope::copyRange()
{
    finishGesture();
    const auto* data = points();
    if (!canEditRange() || data->empty())
    {
        rangeStatus("Add automation points before copying a range.");
        return;
    }
    const auto span = rangeToEdit();
    if (span.getEnd() > beats || span.getLength() < 1. / 960. - separation)
    {
        rangeStatus("Choose an automation range inside the arrangement.");
        return;
    }
    const auto* target = lane();
    RangeCopy copy{sessionFile(session), trackId, laneId, target ? target->instanceId : juce::String{},
                   target ? target->parameterId : juce::String{}, master, target && target->discrete, span.getLength(), {}};
    const auto style = rangeStyle(*data);
    if (auto result = sectionAutomation::captureFragments(*data, style.initial, style.firstShape, style.limit,
                                                          {span}, span.getStart(), copy.fragments); result.failed())
    {
        rangeStatus(result.getErrorMessage());
        return;
    }
    copiedRange = std::move(copy);
    rangeStatus("Copied automation range.");
}
void AutomationEnvelope::pasteRange(double at)
{
    finishGesture();
    if (!canPasteRange(at))
    {
        rangeStatus("Copy a range from this lane and put the playhead where the full range fits.");
        return;
    }
    pasteFragments({at, at + copiedRange->length}, copiedRange->fragments, at, "Pasted automation at the playhead.");
}
void AutomationEnvelope::fitCopiedRange()
{
    finishGesture();
    const auto target = rangeToEdit();
    if (!canFitCopiedRange(target))
    {
        rangeStatus("Copy automation from this lane and choose a destination range inside the arrangement.");
        return;
    }
    std::vector<sectionAutomation::Fragment> fitted;
    if (auto result = sectionAutomation::fitFragments(copiedRange->fragments, copiedRange->length, target, fitted); result.failed())
    {
        rangeStatus(result.getErrorMessage());
        return;
    }
    pasteFragments(target, fitted, 0., "Fitted copied automation to the range.");
}
void AutomationEnvelope::pasteFragments(juce::Range<double> destination, const std::vector<sectionAutomation::Fragment>& fragments,
                                     double anchor, const juce::String& status)
{
    auto* data = points();
    std::vector<Point> edited;
    const auto style = rangeStyle(*data);
    if (auto result = sectionAutomation::overlayFragments(*data, style.initial, style.firstShape, style.limit,
                                                          fragments, anchor, edited); result.failed())
    {
        rangeStatus(result.getErrorMessage());
        return;
    }
    if (edited == *data) return;
    *data = std::move(edited);
    selectedRange = destination;
    selected = hovered = -1;
    refreshControls();
    commit();
    rangeStatus(status);
}
void AutomationEnvelope::showRangeMenu()
{
    const auto* data = points();
    juce::PopupMenu menu;
    menu.addItem(1, selectedRange.isEmpty() ? "Copy loop automation" : "Copy selected automation",
                 canEditRange() && !data->empty());
    menu.addItem(2, "Paste automation at playhead", canPasteRange(head));
    menu.addItem(3, selectedRange.isEmpty() ? "Fit copied automation to loop" : "Fit copied automation to selected range",
                 canFitCopiedRange(rangeToEdit()));
    menu.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(this).withMousePosition(),
        [safe = SafePointer<AutomationEnvelope>(this), project = sessionFile(session),
         revision = targetRevision](int choice) {
            if (!safe || sessionFile(safe->session) != project || safe->targetRevision != revision) return;
            if (choice == 1) safe->copyRange();
            if (choice == 2) safe->pasteRange(safe->head);
            if (choice == 3) safe->fitCopiedRange();
        });
}
void AutomationEnvelope::trimRange()
{
    using namespace juce;
    if (!canTrimRange()) return;
    finishGesture();
    if (exactBox) exactBox->dismiss();

    const auto chosen = rangeToEdit();
    const auto revision = targetRevision;
    const auto project = sessionFile(session);
    const auto before = *points();
    const auto initialValue = initial();
    const auto* target = lane();
    const auto instance = target ? target->instanceId : String{};
    const auto parameter = target ? target->parameterId : String{};
    const bool trackGain = isGain();
    const bool db = trackGain || (sendRoute() && !sendsUI::isBalanceLane(laneId));
    const auto unit = db ? sectionAutomation::TrimUnit::decibels : sectionAutomation::TrimUnit::normalized;
    const auto style = rangeStyle(before);
    const auto label = db ? "Gain change (dB)" : "Change (% of range)";
    auto form = std::make_unique<AutomationEditForm>(
        targetName(), String(chosen.getStart(), 17), "0",
        [safe = SafePointer<AutomationEnvelope>(this), revision, project, before, initialValue,
         instance, parameter, db, unit, style](const String& start, const String& amount, const String& end) {
            if (!safe || !safe->canTrimRange() || safe->targetRevision != revision ||
                sessionFile(safe->session) != project || safe->initial() != initialValue)
                return Result::fail("The project or automation lane changed. Open Trim range again.");
            const auto* lane = safe->lane();
            auto* points = safe->points();
            if (*points != before || (lane && (lane->instanceId != instance || lane->parameterId != parameter)))
                return Result::fail("The automation changed. Open Trim range again.");

            const auto first = parseBeat(start, safe->map), last = parseBeat(end, safe->map);
            if (!first || !last || *first < 0. || *last <= *first || *last > safe->beats)
                return Result::fail("Enter start and end beats inside the arrangement.");
            const auto change = automation::quantity(amount);
            if (!change || (change->unit.isNotEmpty() && !change->unit.equalsIgnoreCase(db ? "dB" : "%")))
                return Result::fail(db ? "Enter a signed gain change in dB." : "Enter a signed percentage of the full lane range.");
            const Range<double> span{*first, *last};
            const auto delta = db ? change->value : change->value / 100.;
            if (auto result = sectionAutomation::trimRange(*points, style.initial, style.firstShape, style.limit,
                                                            span, unit, delta);
                result.failed())
                return result;
            if (*points != before)
            {
                safe->selectedRange = span;
                safe->selected = safe->hovered = -1;
                safe->refreshControls();
                safe->commit();
            }
            return Result::ok();
        }, AutomationEditForm::TrimFields{String(chosen.getEnd(), 17), label});
    auto* fields = form.get();
    auto* parent = getTopLevelComponent();
    const auto anchor = parent->getLocalArea(trim.get(), trim->getLocalBounds());
    exactBox = &CallOutBox::launchAsynchronously(std::move(form), anchor, parent);
    exactBox->setDismissalMouseClicksAreAlwaysConsumed(true);
    fields->focus();
}
void AutomationEnvelope::mouseDoubleClick(const juce::MouseEvent &e)
{
    if (frozenLane() || rampMode)
        return;
    if (!e.mods.isPopupMenu() && nearest(e.position) >= 0)
        editPoint();
}
void AutomationEnvelope::erasePoint()
{
    if (frozenLane())
        return;
    if (pointDrag) cancelGesture();
    auto* v = points();
    if (!v || !juce::isPositiveAndBelow(selected, int(v->size()))) return;
    v->erase(v->begin() + selected); selected = hovered = -1;
    refreshControls(); commit();
}
void AutomationEnvelope::mouseMove(const juce::MouseEvent& e)
{
    if (frozenLane())
    {
        setMouseCursor(juce::MouseCursor::NormalCursor);
        return;
    }
    if (rampMode && e.x >= header && e.x < right && e.y >= toolbar)
    {
        setMouseCursor(juce::MouseCursor::CrosshairCursor);
        return;
    }
    if(hitHandle(e.position)){setMouseCursor(juce::MouseCursor::UpDownResizeCursor);return;}
    const int next = nearest(e.position);
    if (next != hovered) { hovered = next; repaint(); }
    setMouseCursor(e.position.x >= header && e.y >= toolbar && points() ?
        juce::MouseCursor(next >= 0 ? juce::MouseCursor::DraggingHandCursor : juce::MouseCursor::CrosshairCursor) : juce::MouseCursor::NormalCursor);
}
void AutomationEnvelope::mouseExit(const juce::MouseEvent&) { if (hovered >= 0) { hovered = -1; repaint(); } }
juce::String AutomationEnvelope::getTooltip()
{
    if (frozenLane())
        return "This parameter envelope is included in the frozen audio. Thaw the channel to edit it.";
    auto pos = getMouseXYRelative().toFloat();
    if (pos.x < header || pos.y < toolbar || !points()) return {};
    if (rampMode) return "Drag across the lane to draw a ramp. Hold Option/Alt for free timing. Press Escape to leave Ramp mode.";
    if(hitHandle(pos))return "Drag the diamond vertically to shape this segment.";
    return nearest(pos) >= 0 ? "Double-click or press Enter for exact time and value. Shift-drag for fine changes, Option/Alt for free timing. Right-click or Delete to remove."
                             : "Click to add a point. Shift+Option/Alt-drag to select a range. Right-click the background to copy or paste.";
}
bool AutomationEnvelope::keyPressed(const juce::KeyPress& k)
{
    using juce::KeyPress;
    const auto code = juce::CharacterFunctions::toLowerCase(k.getKeyCode());
    const auto mods = k.getModifiers().withoutMouseButtons().getRawFlags();
    if (code == 'v' && mods == (juce::ModifierKeys::commandModifier | juce::ModifierKeys::shiftModifier))
    {
        fitCopiedRange();
        return true;
    }
    if (mods == juce::ModifierKeys::commandModifier &&
        (code == 'c' || code == 'v'))
    {
        if (code == 'c') copyRange();
        else pasteRange(head);
        return true;
    }
    if (k.getKeyCode() == KeyPress::escapeKey && pointDrag) { cancelGesture(); return true; }
    if (k.getKeyCode() == KeyPress::escapeKey && rampMode)
    {
        if (rampDrag) finishGesture();
        else setRampMode(false);
        return true;
    }
    if (k.getKeyCode() == KeyPress::escapeKey && (rangeAnchor || !selectedRange.isEmpty()))
    {
        rangeAnchor.reset();
        selectedRange = {};
        repaint();
        return true;
    }
    if (k.getKeyCode() == KeyPress::returnKey && selected < 0 && !selectedRange.isEmpty() && canTrimRange())
    {
        trimRange();
        return true;
    }
    if (k.getKeyCode() == KeyPress::deleteKey || k.getKeyCode() == KeyPress::backspaceKey)
    {
        erasePoint(); return true;
    }
    auto* v = points();
    if (!v || !juce::isPositiveAndBelow(selected, int(v->size())) || pointDrag) return false;
    if(k.getKeyCode()==KeyPress::returnKey){editPoint();return true;}
    auto& p = (*v)[size_t(selected)];
    auto old = p;
    const auto step = maximum() * (k.getModifiers().isShiftDown() ? .001f : .01f);
    const auto gridStep = session.snapGrid > 0. ? timeline::step(session,p.beat,map) : 1. / juce::jmax(1., scale);
    if (k.getKeyCode() == KeyPress::upKey) p.value = juce::jmin(maximum(), p.value + step);
    else if (k.getKeyCode() == KeyPress::downKey) p.value = juce::jmax(0.f, p.value - step);
    else if (k.getKeyCode() == KeyPress::leftKey || k.getKeyCode() == KeyPress::rightKey)
        p.beat = limitBeat(p.beat + (k.getKeyCode() == KeyPress::leftKey ? -gridStep : gridStep), false, selected);
    else return false;
    if (p.beat != old.beat || p.value != old.value) commit();
    return true;
}
}
