#include "ConductorLane.h"
#include "../Model/AutomationText.h"
#include "ArrangementGraphics.h"
#include "MeterGrid.h"

namespace studio
{
using namespace juce;
namespace
{
const Colour aqua(0xff69dbc3), gold(0xffe9b477), base(0xff141b23);
constexpr int tools = 30, meterStrip = 20;
String bpmText(double bpm)
{
    return String(bpm, 2).trimCharactersAtEnd("0").trimCharactersAtEnd(".");
}
String signature(const MeterEvent &m)
{
    return String(m.numerator) + "/" + String(m.denominator);
}
Result checkExtent(const Session &s, int &bars)
{
    if (auto r = validateConductor(s); r.failed())
        return r;
    ConductorMap revised(s);
    double end = std::max({0., s.songEnd, s.loopEnd, s.songStart + 1. / 960., s.loopStart + 1. / 960.});
    for (const auto &t : s.tracks)
        for (const auto &c : t.clips)
            end = std::max(end, c.beat + c.length);
    if (!s.sections.empty()) end = std::max(end, std::nextafter(s.sections.back().beat, std::numeric_limits<double>::infinity()));
    for (const auto &e : s.tempos)
        end = std::max(end, e.beat + 1. / 960.);
    if (end > revised.barStart(maxProjectBars) + 1.e-8)
        return Result::fail("This meter would put existing material past the project limit.");
    bars = std::max(s.bars, revised.barsForEnd(end));
    if (!s.sections.empty()) bars = std::max(bars, revised.barAt(s.sections.back().beat)+1);
    return Result::ok();
}
class EventForm final : public Component
{
  public:
    using Apply = std::function<Result(String, String, int, int, bool, String)>;
    EventForm(bool m, bool creating, bool first, String location, double tempo, bool linear, MeterEvent meter,
              Apply callback)
        : apply(std::move(callback))
    {
        setTitle(m ? "Time signature event" : "Tempo event");
        for (Component *c : std::initializer_list<Component *>{&heading, &whenLabel, &valueLabel, &modeLabel,
                                                               &position, &bpm, &numerator, &denominator,
                                                               &shape, &pickup, &error, &cancel, &save})
            addAndMakeVisible(c);
        heading.setText((creating ? String("Add ") : String("Edit ")) + (m ? "time signature" : "tempo"),
                        dontSendNotification);
        heading.setFont(brand::font(18, true));
        whenLabel.setText(m ? "Starting bar" : "Bar.beat.tick", dontSendNotification);
        valueLabel.setText(m ? "Time signature" : "Quarter-note BPM", dontSendNotification);
        modeLabel.setText(m ? "Preceding bar (QN)" : "To next tempo", dontSendNotification);
        position.setTitle(m ? "Meter start bar" : "Tempo musical position");
        position.setText(location, false);
        position.setReadOnly(first);
        position.setSelectAllWhenFocused(true);
        bpm.setTitle("Tempo BPM");
        bpm.setText(bpmText(tempo), false);
        bpm.setSelectAllWhenFocused(true);
        numerator.setTitle("Meter numerator");
        denominator.setTitle("Meter denominator");
        for (int i = 1; i <= 32; ++i)
            numerator.addItem(String(i), i);
        for (int i = 1; i <= 64; i *= 2)
            denominator.addItem(String(i), i);
        numerator.setSelectedId(meter.numerator, dontSendNotification);
        denominator.setSelectedId(meter.denominator, dontSendNotification);
        shape.setTitle("Tempo transition");
        shape.addItem("Step", 1);
        shape.addItem("Linear ramp", 2);
        shape.setSelectedId(linear ? 2 : 1, dontSendNotification);
        bpm.setVisible(!m);
        shape.setVisible(!m);
        numerator.setVisible(m);
        denominator.setVisible(m);
        pickup.setTitle("Preceding bar length in quarter notes");
        pickup.setTooltip(
            "Full uses the preceding meter. A shorter length creates a pickup before this marker.");
        pickup.setText(
            meter.precedingBarBeats > 0
                ? String(meter.precedingBarBeats, 6).trimCharactersAtEnd("0").trimCharactersAtEnd(".")
                : String("Full"),
            false);
        pickup.setVisible(m);
        pickup.setEnabled(!first);
        pickup.setSelectAllWhenFocused(true);
        error.setColour(Label::textColourId, Colour(0xfff79b94));
        error.setTitle("Conductor validation");
        save.setTitle("Apply conductor event");
        save.primary = true;
        save.onClick = [this] { submit(); };
        cancel.onClick = [this] { close(); };
        for (auto *field : {&position, &bpm, &pickup})
        {
            field->onReturnKey = [this] { submit(); };
            field->onEscapeKey = [this] { close(); };
        }
        setSize(345, 205);
    }
    void resized() override
    {
        auto r = getLocalBounds().reduced(10, 6);
        heading.setBounds(r.removeFromTop(27));
        auto a = r.removeFromTop(31);
        whenLabel.setBounds(a.removeFromLeft(132));
        position.setBounds(a.reduced(1, 2));
        a = r.removeFromTop(31);
        valueLabel.setBounds(a.removeFromLeft(132));
        bpm.setBounds(a.reduced(1, 2));
        numerator.setBounds(a.removeFromLeft(a.getWidth() / 2 - 3).reduced(1, 2));
        a.removeFromLeft(6);
        denominator.setBounds(a.reduced(1, 2));
        a = r.removeFromTop(31);
        modeLabel.setBounds(a.removeFromLeft(132));
        shape.setBounds(a.reduced(1, 2));
        pickup.setBounds(a.reduced(1, 2));
        error.setBounds(r.removeFromTop(27));
        a = r.removeFromBottom(29);
        save.setBounds(a.removeFromRight(84));
        a.removeFromRight(6);
        cancel.setBounds(a.removeFromRight(76));
    }

  private:
    Apply apply;
    Label heading, whenLabel, valueLabel, modeLabel, error;
    TextEditor position, bpm, pickup;
    ComboBox numerator, denominator, shape;
    ui::Button cancel{"Cancel"}, save{"Apply"};
    void close()
    {
        if (auto *c = findParentComponentOfClass<CallOutBox>())
            c->dismiss();
    }
    void submit()
    {
        auto r = apply(position.getText().trim(), bpm.getText().trim(), numerator.getSelectedId(),
                       denominator.getSelectedId(), shape.getSelectedId() == 2, pickup.getText().trim());
        if (r.failed())
            error.setText(r.getErrorMessage(), dontSendNotification);
        else
            close();
    }
};
} // namespace
ConductorLane::ConductorLane(Session &s) : session(s), map(s)
{
    setOpaque(true);
    setTitle("Conductor lane");
    setWantsKeyboardFocus(true);
    for (Component *c : std::initializer_list<Component *>{&eventList, &addTempo, &addMeter, &edit, &remove})
        addAndMakeVisible(c);
    eventList.setTitle("Conductor events");
    eventList.setTooltip("Select a tempo point or time-signature marker.");
    eventList.onChange = [this] {
        int i = eventList.getSelectedId() - 1;
        if (isPositiveAndBelow(i, int(nodes.size())))
            selectTempo(nodes[size_t(i)].beat);
        else if (isPositiveAndBelow(i - int(nodes.size()), int(signatures.size())))
            selectMeter(signatures[size_t(i - int(nodes.size()))].bar);
    };
    addTempo.setTitle("Add tempo event");
    addMeter.setTitle("Add time signature event");
    edit.setTitle("Edit conductor event");
    remove.setTitle("Remove conductor event");
    addTempo.onClick = [this] { openForm(false, true); };
    addMeter.onClick = [this] { openForm(true, true); };
    edit.onClick = [this] { openForm(meterSelected, false); };
    remove.onClick = [this] { erase(); };
    refresh();
}
ConductorLane::~ConductorLane()
{
    if (form)
        form->dismiss();
}
bool ConductorLane::editable() const
{
    return !canEdit || canEdit();
}
void ConductorLane::refresh()
{
    map = ConductorMap(session);
    nodes = session.tempos;
    signatures = session.meters;
    if (nodes.empty() || nodes.front().beat != 0.)
        nodes.insert(nodes.begin(), {0., session.bpm, false});
    if (signatures.empty() || signatures.front().bar != 0)
        signatures.insert(signatures.begin(), {0, session.initialNumerator, session.initialDenominator});
    double lo = nodes.front().bpm, hi = lo;
    for (size_t i=0;i<nodes.size();++i)
    {
        const auto& n=nodes[i];
        lo=std::min(lo,n.bpm); hi=std::max(hi,n.bpm);
        if(i>0&&nodes[i-1].rampToNext&&n.incomingBpm>0.){
            lo=std::min(lo,n.incomingBpm);hi=std::max(hi,n.incomingBpm);
        }
    }
    double margin = jmax(12., (hi - lo) * .22);
    minBpm = jmax(minimumTempo, std::floor((lo - margin) / 5.) * 5.);
    maxBpm = jmin(maximumTempo, std::ceil((hi + margin) / 5.) * 5.);
    eventList.clear(dontSendNotification);
    eventList.addSectionHeading("Tempo");
    int i = 0;
    for (auto &p : nodes)
        eventList.addItem(timeline::musicalPosition(p.beat, map) + "  /  " + bpmText(p.bpm) + " BPM", ++i);
    eventList.addSectionHeading("Time signatures");
    for (auto &m : signatures)
        eventList.addItem("Bar " + String(m.bar + 1) + "  /  " + signature(m), ++i);
    controls();
    repaint();
}
void ConductorLane::setView(int h, int edge, double pixels, double left)
{
    header = h;
    right = edge;
    scale = pixels;
    scroll = left;
    resized();
    repaint();
}
void ConductorLane::setPlayhead(double b)
{
    if (b == head)
        return;
    const auto previous = head;
    head = b;
    if (!isVisible())
        return;
    repaint(0, tools, header, getHeight() - tools);
    for (auto beat : {previous, b})
        if (x(beat) >= header - 2 && x(beat) < right + 2)
            repaint(roundToInt(x(beat)) - 2, tools, 5, getHeight() - tools);
}

Rectangle<int> ConductorLane::graph() const
{
    return {header, tools + 4, jmax(1, right - header), jmax(2, getHeight() - tools - meterStrip - 8)};
}
Rectangle<int> ConductorLane::meters() const
{
    return {header, getHeight() - meterStrip, jmax(1, right - header), meterStrip};
}
float ConductorLane::x(double b) const
{
    return float(header + b * scale - scroll);
}
double ConductorLane::at(float p) const
{
    return (p - header + scroll) / scale;
}
float ConductorLane::y(double bpm) const
{
    auto g = graph().reduced(0, 4);
    return float(g.getBottom() - (bpm - minBpm) / (maxBpm - minBpm) * g.getHeight());
}
void ConductorLane::resized()
{
    auto row = getLocalBounds().withHeight(tools).reduced(5, 3);
    eventList.setBounds(row.removeFromLeft(jmax(80, header - 11)));
    row.removeFromLeft(4);
    addTempo.setBounds(row.removeFromLeft(73));
    row.removeFromLeft(3);
    addMeter.setBounds(row.removeFromLeft(69));
    remove.setBounds(row.removeFromRight(25));
    row.removeFromRight(3);
    edit.setBounds(row.removeFromRight(50));
}
void ConductorLane::selectTempo(double b)
{
    meterSelected = false;
    selectedBeat = b;
    controls();
    repaint();
}
void ConductorLane::selectMeter(int b)
{
    meterSelected = true;
    selectedBar = b;
    controls();
    repaint();
}
void ConductorLane::controls()
{
    int i = 0;
    if (meterSelected)
    {
        auto m =
            std::find_if(signatures.begin(), signatures.end(), [&](auto e) { return e.bar == selectedBar; });
        if (m == signatures.end())
        {
            selectedBar = 0;
            m = signatures.begin();
        }
        i = int(nodes.size() + std::distance(signatures.begin(), m));
    }
    else
    {
        auto n = std::find_if(nodes.begin(), nodes.end(), [&](auto e) { return e.beat == selectedBeat; });
        if (n == nodes.end())
        {
            selectedBeat = 0;
            n = nodes.begin();
        }
        i = int(std::distance(nodes.begin(), n));
    }
    eventList.setSelectedId(i + 1, dontSendNotification);
    edit.setEnabled(editable());
    remove.setEnabled(editable() && (meterSelected ? selectedBar > 0 : selectedBeat > 0));
    addTempo.setEnabled(editable());
    addMeter.setEnabled(editable());
}
TempoEvent ConductorLane::tempoNode(double b) const
{
    for (auto p : nodes)
        if (p.beat == b)
            return p;
    return {b, map.tempoAt(b), false};
}
void ConductorLane::paint(Graphics &g)
{
    using namespace arrangementGraphics;
    g.fillAll(base);
    auto plot = graph();
    g.setColour(Colour(0xff222730));
    g.fillRect(0, 0, getWidth(), tools);
    g.setColour(Colour(0xff1d242f));
    g.fillRect(0, tools, header, getHeight() - tools);
    auto labelBounds = Rectangle<int>(12, tools + 1, header - 20, jmax(12, plot.getHeight() - 1));
    label(g, "Tempo", labelBounds.withHeight(17), 12.f, dim);
    metric(g, bpmText(dragging ? dragValue : map.tempoAt(head)) + " BPM", labelBounds.withTrimmedTop(14), 15.f,
           aqua);
    g.setColour(Colour(0xff272832));
    g.fillRect(0, meters().getY(), getWidth(), meterStrip);
    label(g, "Meter   " + signature(map.meterAt(head)), {12, meters().getY(), header - 20, meterStrip}, 12.5f,
          gold, true);
    auto toolbarInfo = Rectangle<int>::leftTopRightBottom(addMeter.getRight() + 8, 0, edit.getX() - 7, tools);
    if (toolbarInfo.getWidth() > 82)
    {
        auto m = map.meterAt(map.barStart(selectedBar));
        auto t = tempoNode(selectedBeat);
        String info = meterSelected ? "Bar " + String(m.bar + 1) + "   /   " + signature(m)
                                    : timeline::musicalPosition(dragging ? dragAt : t.beat, map) + "   /   " +
                                          bpmText(dragging ? dragValue : t.bpm) + " BPM   /   " +
                                          (t.rampToNext ? "Ramp" : "Step");
        label(g, info, toolbarInfo, 12.f, dim);
    }
    Graphics::ScopedSaveState clip(g);
    if (!g.reduceClipRegion(getLocalBounds().withTrimmedLeft(header).withTrimmedTop(tools)))
        return;
    meterGrid::pulses(map, at(float(header)), at(float(right)), scale,
                      [&](double beat, int, int pulse, double, double) {
                          g.setColour(pulse ? Colour(0xff252c36) : Colour(0xff39424c));
                          g.drawVerticalLine(roundToInt(x(beat)), float(tools), float(getHeight()));
                      });
    auto point = [&](const TempoEvent &n) {
        return juce::Point<float>(x(dragging && n.beat == selectedBeat ? dragAt : n.beat),
                                  y(dragging && n.beat == selectedBeat ? dragValue : n.bpm));
    };
    const double left = at(float(header)), end = at(float(right));
    auto nodeBeat = [&](const TempoEvent &n) { return dragging && n.beat == selectedBeat ? dragAt : n.beat; };
    auto begin = std::upper_bound(nodes.begin(), nodes.end(), left,
                                  [&](double b, const TempoEvent &n) { return b < nodeBeat(n); });
    if (begin != nodes.begin())
        --begin;
    Path path;
    bool started = false;
    float lastX = float(header), lastY = 0.;
    for (auto it = begin; it != nodes.end() && nodeBeat(*it) <= end; ++it)
    {
        const auto next = std::next(it);
        const double a = nodeBeat(*it), b = next == nodes.end() ? std::max(end, a + 1.) : nodeBeat(*next);
        const double first = std::max(left, a), last = std::min(end, b);
        if (last < first)
            continue;
        const float ya=point(*it).y;
        const float yb=it->rampToNext&&next!=nodes.end()?(next->incomingBpm>0.?y(next->incomingBpm):point(*next).y):ya;
        auto lineY = [&](double time) { return ya + (yb - ya) * float((time - a) / std::max(1.e-12, b - a)); };
        if (!started)
        {
            path.startNewSubPath(x(first), lineY(first));
            started = true;
        }
        else
            path.lineTo(x(first), lineY(first));
        lastX = x(last);
        lastY = lineY(last);
        path.lineTo(lastX, lastY);
    }
    if (started)
    {
        Path fill = path;
        fill.lineTo(lastX, float(plot.getBottom()));
        fill.lineTo(float(header), float(plot.getBottom()));
        fill.closeSubPath();
        g.setGradientFill(ColourGradient(aqua.withAlpha(.19f), 0, float(plot.getY()), aqua.withAlpha(.02f), 0,
                                         float(plot.getBottom()), false));
        g.fillPath(fill);
        g.setColour(aqua);
        g.strokePath(path, PathStrokeType(2.f));
    }
    int previousLabel = -100;
    for (auto it = begin; it != nodes.end() && nodeBeat(*it) <= end + .01; ++it)
    {
        const auto &n = *it;
        auto p = point(n);
        if (p.x < header - 5 || p.x > right + 5)
            continue;
        bool sel = !meterSelected && n.beat == selectedBeat;
        g.setColour(sel ? Colours::white : aqua);
        g.fillEllipse(p.x - 3.8f, p.y - 3.8f, 7.6f, 7.6f);
        if (sel)
        {
            g.setColour(aqua.withAlpha(.6f));
            g.drawEllipse(p.x - 6, p.y - 6, 12, 12, 1.f);
        }
        const int leftX = roundToInt(p.x) + 7;
        if (plot.getHeight() > 42 && leftX >= previousLabel + 45 && leftX + 38 < right)
        {
            const int labelY = roundToInt(p.y) - 15 < plot.getY() ? roundToInt(p.y) + 2 : roundToInt(p.y) - 16;
            metric(g, bpmText(dragging && sel ? dragValue : n.bpm), {leftX, labelY, 50, 14}, 10.5f,
                   sel ? text : dim);
            previousLabel = leftX;
        }
    }
    g.setColour(Colour(0xff24262b));
    g.fillRect(meters());
    for (const auto &m : signatures)
    {
        float mark = x(map.barStart(m.bar));
        if (mark < header - 65 || mark >= right)
            continue;
        int atX = roundToInt(mark);
        g.setColour(gold);
        g.fillRect(atX, meters().getY() + 2, 2, meterStrip - 3);
        label(g, signature(m), {atX + 5, meters().getY(), 55, meterStrip}, 12.f,
              meterSelected && selectedBar == m.bar ? Colours::white : gold, true);
    }
    if (movingMeter)
    {
        const auto m = x(map.barStart(dragBar));
        if (m >= header && m < right)
        {
            g.setColour(gold);
            g.drawVerticalLine(roundToInt(m), float(tools), float(getHeight()));
            label(g, "Bar " + String(dragBar + 1), {roundToInt(m) + 4, meters().getY(), 85, meterStrip}, 12.f,
                  gold, true);
        }
    }
    if (x(head) >= header && x(head) < right)
    {
        g.setColour(Colour(0xffc4bbff).withAlpha(.8f));
        g.drawVerticalLine(roundToInt(x(head)), float(tools), float(getHeight()));
    }
}
void ConductorLane::committed()
{
    refresh();
    if (onChange)
        onChange();
}
Result ConductorLane::storeTempo(double oldBeat, double beat, double bpm, bool ramp)
{
    if (!editable())
        return Result::fail("Finish recording before editing the conductor.");
    if (!std::isfinite(beat) || !std::isfinite(bpm) || beat < 0 || beat >= map.barStart(maxProjectBars) ||
        bpm < minimumTempo || bpm > maximumTempo)
        return Result::fail("Enter a valid position and a tempo from 4 to 999 BPM.");
    if (oldBeat == 0. && beat != 0.)
        return Result::fail("The initial tempo starts at bar 1.");
    for (const auto &n : nodes)
        if (std::abs(n.beat - beat) < 1.e-8 && n.beat != oldBeat)
            return Result::fail("A tempo point already occupies this position.");
    if (oldBeat == beat)
    {
        auto old = tempoNode(oldBeat);
        if (old.bpm == bpm && old.rampToNext == ramp)
            return Result::ok();
    }
    auto &v = session.tempos;
    const auto previous=std::find_if(v.begin(),v.end(),[oldBeat](const TempoEvent& n){return n.beat==oldBeat;});
    const double incoming=beat>0.&&previous!=v.end()?previous->incomingBpm:0.;
    v.erase(std::remove_if(v.begin(), v.end(), [&](auto n) { return n.beat == oldBeat; }), v.end());
    if (beat == 0.)
        session.bpm = bpm;
    if (beat != 0. || ramp)
        v.insert(std::lower_bound(v.begin(), v.end(), beat, [](auto n, double b) { return n.beat < b; }),
                 {beat, bpm, ramp, incoming});
    session.bars = jmax(session.bars, map.barAt(beat) + 1);
    selectedBeat = beat;
    meterSelected = false;
    committed();
    return Result::ok();
}
Result ConductorLane::storeMeter(int oldBar, int bar, int numerator, int denominator, double preceding)
{
    if (!editable())
        return Result::fail("Finish recording before editing the conductor.");
    if (bar < 0 || bar >= maxProjectBars || !validMeter(numerator, denominator))
        return Result::fail("Choose a valid bar and time signature.");
    if (oldBar == 0 && bar != 0)
        return Result::fail("The initial meter starts at bar 1.");
    for (const auto &m : signatures)
        if (m.bar == bar)
        {
            if (bar != oldBar)
                return Result::fail("This bar already has a time signature.");
            if (m.numerator == numerator && m.denominator == denominator && m.precedingBarBeats == preceding)
                return Result::ok();
        }
    auto old = session.meters;
    const int initialN = session.initialNumerator, initialD = session.initialDenominator;
    auto &v = session.meters;
    v.erase(std::remove_if(v.begin(), v.end(), [&](auto m) { return m.bar == oldBar; }), v.end());
    if (bar == 0)
    {
        session.initialNumerator = numerator;
        session.initialDenominator = denominator;
    }
    else
        v.insert(std::lower_bound(v.begin(), v.end(), bar, [](auto m, int b) { return m.bar < b; }),
                 {bar, numerator, denominator, preceding});
    int barsNeeded = session.bars;
    auto checked = checkExtent(session, barsNeeded);
    if (checked.failed())
    {
        session.meters = std::move(old);
        session.initialNumerator = initialN;
        session.initialDenominator = initialD;
        return checked;
    }
    session.bars = std::max(barsNeeded, bar + 1);
    selectedBar = bar;
    meterSelected = true;
    committed();
    return Result::ok();
}
void ConductorLane::openForm(bool meter, bool creating, double atBeat)
{
    if (!editable())
        return;
    const double here = atBeat >= 0. ? atBeat : head;
    int bar = creating ? map.barAt(here) : selectedBar;
    double beat = creating ? timeline::snap(session, here, false, map) : selectedBeat;
    if (creating && meter)
        while (bar < maxProjectBars - 1 &&
               std::any_of(signatures.begin(), signatures.end(), [&](auto m) { return m.bar == bar; }))
            ++bar;
    if (creating && !meter)
        while (std::any_of(nodes.begin(), nodes.end(), [&](auto n) { return std::abs(n.beat - beat) < 1.e-8; }))
            beat = map.barStart(map.barAt(beat) + 1);
    auto tempo = tempoNode(beat);
    auto m = map.meterAt(map.barStart(bar));
    if (creating)
        m.precedingBarBeats = 0.;
    const auto directory = session.folder;
    const auto baseBpm = session.bpm;
    const auto initial = JSON::toString(conductorSettings(session), true);
    auto safe = SafePointer<ConductorLane>(this);
    if (form)
        form->dismiss();
    auto panel = std::make_unique<EventForm>(
        meter, creating, !creating && (meter ? bar == 0 : beat == 0),
        meter ? String(bar + 1) : timeline::musicalPosition(beat, map), tempo.bpm, tempo.rampToNext, m,
        [safe, directory, initial, baseBpm, meter, creating, bar, beat, tempo,
         m](String pos, String value, int num, int den, bool ramp, String pickup) -> Result {
            if (!safe || safe->session.folder != directory || safe->session.bpm != baseBpm ||
                JSON::toString(conductorSettings(safe->session), true) != initial)
                return Result::fail("The conductor has changed. Reopen this event.");
            if (meter)
            {
                if (pos.isEmpty() || !pos.containsOnly("0123456789") || pos.getLargeIntValue() > maxProjectBars)
                    return Result::fail("Enter a starting bar from 1 to 65536.");
                double partial = 0.;
                if (pickup.isNotEmpty() && !pickup.equalsIgnoreCase("Full"))
                {
                    auto length = automation::quantity(pickup);
                    if (!length || length->unit.isNotEmpty() || length->value <= 0)
                        return Result::fail("Enter Full or a positive pickup length.");
                    partial = length->value;
                    if (!creating &&
                        pickup ==
                            String(m.precedingBarBeats, 6).trimCharactersAtEnd("0").trimCharactersAtEnd("."))
                        partial = m.precedingBarBeats;
                }
                if (pos.getIntValue() == 1 && partial != 0.)
                    return Result::fail("The initial meter has no preceding bar.");
                return safe->storeMeter(creating ? -1 : bar, pos.getIntValue() - 1, num, den, partial);
            }
            auto b = timeline::parseMusicalPosition(pos, safe->map);
            auto v = automation::quantity(value);
            if (!b || !v || v->unit.isNotEmpty())
                return Result::fail("Enter bar.beat.tick and a numeric BPM.");
            return safe->storeTempo(creating ? -1. : beat,
                                    (!creating && pos == timeline::musicalPosition(beat, safe->map)) ? beat
                                                                                                     : *b,
                                    (!creating && value == bpmText(tempo.bpm)) ? tempo.bpm : v->value, ramp);
        });
    auto &button = creating ? (meter ? addMeter : addTempo) : edit;
    auto *parent = getTopLevelComponent();
    form = &CallOutBox::launchAsynchronously(std::move(panel),
                                             parent->getLocalArea(&button, button.getLocalBounds()), parent);
    form->setDismissalMouseClicksAreAlwaysConsumed(true);
}
void ConductorLane::editMeterAt(double beat)
{
    const auto meter = map.meterAt(beat);
    selectMeter(meter.bar);
    openForm(true, false);
}
void ConductorLane::erase()
{
    if (!editable())
        return;
    if (meterSelected)
    {
        if (selectedBar <= 0)
            return;
        auto &meters = session.meters;
        auto found = std::find_if(meters.begin(), meters.end(), [&](auto m) { return m.bar == selectedBar; });
        if (found == meters.end())
            return;
        const auto index = std::distance(meters.begin(), found);
        const auto saved = *found;
        meters.erase(found);
        int needed = session.bars;
        if (auto r = checkExtent(session, needed); r.failed())
        {
            meters.insert(meters.begin() + index, saved);
            AlertWindow::showMessageBoxAsync(MessageBoxIconType::WarningIcon, "Remove time signature",
                                             r.getErrorMessage());
            return;
        }
        session.bars = needed;
        selectedBar = 0;
    }
    else
    {
        if (selectedBeat <= 0)
            return;
        auto &tempos = session.tempos;
        tempos.erase(
            std::remove_if(tempos.begin(), tempos.end(), [&](auto n) { return n.beat == selectedBeat; }),
            tempos.end());
        selectedBeat = 0;
    }
    committed();
}
void ConductorLane::mouseDown(const MouseEvent &e)
{
    grabKeyboardFocus();
    if (e.x < header || e.x >= right || !editable())
        return;
    if (meters().contains(e.getPosition()))
    {
        const int bar = map.barAt(jmax(0., at(e.position.x)));
        selectMeter(map.meterAt(map.barStart(bar)).bar);
        if (e.mods.isPopupMenu())
            openForm(true, false);
        else if (selectedBar > 0 && std::abs(x(map.barStart(selectedBar)) - e.position.x) < 43.f)
        {
            movingMeter = true;
            dragBar = selectedBar;
        }
        return;
    }
    if (!graph().expanded(0, 4).contains(e.getPosition()))
        return;
    double best = 11;
    const TempoEvent *nearest = nullptr;
    for (const auto &n : nodes)
    {
        auto d = juce::Point<float>(x(n.beat), y(n.bpm)).getDistanceFrom(e.position);
        if (d < best)
        {
            best = d;
            nearest = &n;
        }
    }
    if (nearest)
    {
        selectTempo(nearest->beat);
        if (e.mods.isPopupMenu())
        {
            openForm(false, false);
            return;
        }
        dragging = true;
        dragAt = selectedBeat;
        dragValue = nearest->bpm;
    }
    else if (e.mods.isPopupMenu())
    {
        openForm(false, true);
    }
}
void ConductorLane::mouseDrag(const MouseEvent &e)
{
    if (movingMeter && e.mouseWasDraggedSinceMouseDown())
    {
        const double beat = jmax(0., at(e.position.x));
        const int bar = map.barAt(beat);
        dragBar = jlimit(1, session.bars - 1,
                         std::max(1, beat - map.barStart(bar) < map.barStart(bar + 1) - beat ? bar : bar + 1));
        repaint();
        return;
    }
    if (!dragging || !e.mouseWasDraggedSinceMouseDown())
        return;
    auto it = std::find_if(nodes.begin(), nodes.end(), [&](auto n) { return n.beat == selectedBeat; });
    if (it == nodes.end())
        return;
    if (selectedBeat > 0.)
    {
        const double first = std::prev(it)->beat + 1. / 960.;
        const double last =
            std::next(it) == nodes.end() ? map.barStart(session.bars) : std::next(it)->beat - 1. / 960.;
        dragAt = jlimit(first, jmax(first, last),
                        timeline::snap(session, at(e.position.x), e.mods.isAltDown(), map));
    }
    const auto r = graph().reduced(0, 4);
    const auto delta = -(e.getDistanceFromDragStartY() / double(jmax(1, r.getHeight()))) * (maxBpm - minBpm) *
                       (e.mods.isShiftDown() ? .1 : 1.);
    dragValue = jlimit(minimumTempo, maximumTempo, std::round((it->bpm + delta) * 10.) / 10.);
    repaint();
}
void ConductorLane::mouseUp(const MouseEvent &)
{
    if (movingMeter)
    {
        movingMeter = false;
        if (dragBar != selectedBar)
        {
            auto m = map.meterAt(map.barStart(selectedBar));
            auto r = storeMeter(selectedBar, dragBar, m.numerator, m.denominator, m.precedingBarBeats);
            if (r.failed())
                AlertWindow::showMessageBoxAsync(MessageBoxIconType::WarningIcon, "Move time signature",
                                                 r.getErrorMessage());
        }
        repaint();
        return;
    }
    if (!dragging)
        return;
    dragging = false;
    auto node = tempoNode(selectedBeat);
    storeTempo(node.beat, dragAt, dragValue, node.rampToNext);
    repaint();
}
void ConductorLane::mouseDoubleClick(const MouseEvent &e)
{
    if (!editable() || e.x < header)
        return;
    if (meters().contains(e.getPosition()))
    {
        const double here = jmax(0., at(e.position.x));
        const int bar = map.barAt(here);
        auto m = map.meterAt(here);
        if (m.bar == bar)
        {
            selectMeter(bar);
            openForm(true, false);
        }
        else
            openForm(true, true, here);
        return;
    }
    if (graph().contains(e.getPosition()))
    {
        auto n = tempoNode(selectedBeat);
        if (std::abs(x(n.beat) - e.x) < 10 && std::abs(y(n.bpm) - e.y) < 10)
            openForm(false, false);
        else
        {
            double b = timeline::snap(session, at(e.position.x), e.mods.isAltDown(), map);
            double value = jlimit(minimumTempo, maximumTempo,
                                  std::round((minBpm + (graph().getBottom() - e.y) * (maxBpm - minBpm) /
                                                           jmax(1, graph().getHeight())) *
                                             10.) /
                                      10.);
            storeTempo(-1., b, value, false);
        }
    }
}
bool ConductorLane::keyPressed(const KeyPress &k)
{
    if (k.getModifiers().isCommandDown() && k.isKeyCode('Z') && onUndo)
    {
        onUndo(k.getModifiers().isShiftDown());
        return true;
    }
    if (k.isKeyCode(KeyPress::returnKey))
    {
        openForm(meterSelected, false);
        return true;
    }
    if (k.isKeyCode(KeyPress::deleteKey) || k.isKeyCode(KeyPress::backspaceKey))
    {
        erase();
        return true;
    }
    if (k.isKeyCode(KeyPress::escapeKey))
    {
        dragging = movingMeter = false;
        repaint();
        return true;
    }
    return false;
}
String ConductorLane::getTooltip()
{
    return "Select a tempo point and drag to move it. Double-click a point or meter to edit; double-click the "
           "curve to add a tempo. Alt bypasses snap.";
}
} // namespace studio
