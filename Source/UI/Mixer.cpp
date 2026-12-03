#include "Mixer.h"
#include "../Model/AutomationText.h"
#include "../Model/TrackDuplicate.h"
#include "../Model/TrackOrder.h"
#include "PanAutomation.h"
#include "InstrumentStripLabels.h"
#include "ChannelOutput.h"
#include "BrandFonts.h"
#include "Builtins.h"
#include <cmath>
#include <cstdlib>
#include <utility>

namespace studio
{
using namespace juce;
namespace
{
constexpr float floorDb = -60.f, ceilingDb = 6.f;
const Colour graphite(0xff14171c), edge(0xff343a44), opal(0xfff1f2f5), soft(0xffa6aeba), scaleInk(0xff929ba8),
    violet(0xffb8b1ff), green(0xff65ddbb), yellow(0xffefd17c), red(0xfff78688);

constexpr int stageTitleHeight = 20, stageSlotHeight = 22;
Rectangle<int> slotBox(Rectangle<int> stage, int index)
{
    return stage.withY(stage.getY() + stageTitleHeight + index * stageSlotHeight).withHeight(stageSlotHeight - 2);
}
Rectangle<int> stageAddBox(Rectangle<int> stage)
{
    return stage.withHeight(stageTitleHeight).removeFromRight(22);
}
Rectangle<int> extraBox(Rectangle<int> slot)
{
    return slot.removeFromRight(29);
}

Rectangle<int> instrumentBusBox(Rectangle<int> source)
{
    return source.removeFromRight(jmin(38,source.getWidth()/3)).reduced(1,1);
}

struct Mark
{
    float db, distance;
};
constexpr Mark taper[]{{6.f, 0.f},    {0.f, .23f},   {-6.f, .41f}, {-12.f, .56f},
                       {-24.f, .75f}, {-36.f, .87f}, {-60.f, 1.f}};

float positionForDb(float db)
{
    for (size_t i = 1; i < std::size(taper); ++i)
        if (db >= taper[i].db)
            return jmap(jlimit(taper[i].db, taper[i - 1].db, db), taper[i - 1].db, taper[i].db,
                        taper[i - 1].distance, taper[i].distance);
    return 1.f;
}
float dbForPosition(float pos)
{
    for (size_t i = 1; i < std::size(taper); ++i)
        if (pos <= taper[i].distance)
            return jmap(jlimit(0.f, 1.f, pos), taper[i - 1].distance, taper[i].distance, taper[i - 1].db,
                        taper[i].db);
    return floorDb;
}
String dbLabel(float gain)
{
    if (gain <= 0.f)
        return String::fromUTF8("−∞");
    const float db = 20.f * std::log10(gain);
    return (db > .049f ? "+" : "") + String(db, 1);
}
String panLabel(float pan)
{
    int percent = roundToInt(std::abs(pan) * 100.f);
    return percent == 0 ? "C" : String(percent) + (pan < 0 ? " L" : " R");
}
void write(Graphics &g, const String &text, Rectangle<int> box, const Font &font, Colour colour,
           Justification align = Justification::centredLeft)
{
    g.setFont(font);
    g.setColour(colour);
    g.drawFittedText(text, box, align, 1, .92f);
}
void drawPanKnob(Graphics &g, Rectangle<float> circle, float balance, Colour ink)
{
    const auto centre = circle.getCentre();
    const float r = circle.getWidth() * .5f;
    constexpr float angle = MathConstants<float>::pi * .76f;
    auto arc = [&](float from, float to, Colour colour, float thickness)
    {
        Path p;
        p.addCentredArc(centre.x, centre.y, r - 1, r - 1, 0, from, to, true);
        g.setColour(colour);
        g.strokePath(p, PathStrokeType(thickness, PathStrokeType::curved, PathStrokeType::rounded));
    };
    arc(-angle, angle, Colour(0xff47505d), 1.5f);
    if (std::abs(balance) > .015f)
        arc(jmin(0.f, balance * angle), jmax(0.f, balance * angle), ink, 1.8f);
    const auto shell = circle.reduced(3.3f);
    g.setColour(Colour(0xff0a0d11));
    g.fillEllipse(shell.translated(0, 1.3f));
    g.setGradientFill(
        ColourGradient(Colour(0xff636c78), shell.getTopLeft(), Colour(0xff262b33), shell.getBottomRight(), false));
    g.fillEllipse(shell);
    g.setColour(Colour(0xff11151b));
    g.drawEllipse(shell, 1.f);
    auto dotStart = centre.getPointOnCircumference(r * .22f, balance * angle);
    auto dotEnd = centre.getPointOnCircumference(r * .58f, balance * angle);
    g.setColour(ink);
    g.drawLine({dotStart, dotEnd}, 2.f);
}
void drawFader(Graphics &g, float x, float y, int top, int bottom, float capWidth, float capHeight, Colour accent)
{
    Rectangle<float> shaft(x - 3.5f, (float)top - 4, 7, (float)(bottom - top + 8));
    g.setColour(Colour(0xff515763));
    g.fillRoundedRectangle(shaft.translated(0, 1), 3);
    g.setColour(Colour(0xff0b0e12));
    g.fillRoundedRectangle(shaft, 3);
    g.setColour(Colour(0xff242932));
    g.fillRoundedRectangle(shaft.reduced(2.6f, 1), 1);
    Rectangle<float> cap(x - capWidth * .5f, y - capHeight * .5f, capWidth, capHeight);
    g.setColour(Colours::black.withAlpha(.36f));
    g.fillRoundedRectangle(cap.expanded(1, 0).translated(0, 2.5f), 3.5f);
    g.setColour(Colour(0xff0b0d12));
    g.fillRoundedRectangle(cap.expanded(.65f), 3.f);
    ColourGradient metal(Colour(0xfff2f3f4), cap.getCentreX(), cap.getY(), Colour(0xff9aa2ae), cap.getCentreX(),
                         cap.getBottom(), false);
    metal.addColour(.18, Colour(0xffc0c7ce));
    metal.addColour(.48, Colour(0xff9da6b1));
    metal.addColour(.51, Colour(0xff848e9a));
    metal.addColour(.87, Colour(0xffbdc4cc));
    g.setGradientFill(metal);
    g.fillRoundedRectangle(cap, 2.6f);
    g.setColour(Colours::white.withAlpha(.62f));
    g.drawHorizontalLine(roundToInt(cap.getY() + 1), cap.getX() + 3, cap.getRight() - 3);
    Rectangle<float> indicator(cap.getX() + 4, y - 1.8f, cap.getWidth() - 8, 3.6f);
    g.setColour(Colour(0xff353d49));
    g.fillRoundedRectangle(indicator, 1.f);
    g.setColour(accent);
    g.fillRoundedRectangle(indicator.reduced(1.2f, 1.f), .6f);
}
} // namespace

Mixer::Mixer(Session &s, Engine &e) : session(s), engine(e)
{
    setOpaque(true);
    setWantsKeyboardFocus(true);
    addAndMakeVisible(scroll);
    scroll.setSingleStepSize(64);
    scroll.addListener(this);
    addChildComponent(entry);
    entry.setTitle("Channel gain in decibels");
    entry.setJustification(Justification::centred);
    entry.setColour(TextEditor::backgroundColourId, Colour(0xff14151d));
    entry.setColour(TextEditor::textColourId, opal);
    entry.setColour(TextEditor::focusedOutlineColourId, violet);
    entry.setSelectAllWhenFocused(true);
    entry.onReturnKey = [this] { finishEntry(true); };
    entry.onEscapeKey = [this] { finishEntry(false); };
    entry.onFocusLost = [this] { finishEntry(true); };
}
Mixer::~Mixer()
{
    entry.onFocusLost = nullptr;
    scroll.removeListener(this);
}
void Mixer::setFreezeProgress(int i, double amount)
{
    if (freezeProgress.set(session, i, amount))
        repaint();
}
String Mixer::getTooltip()
{
    const auto p = getMouseXYRelative();
    const auto i = channelAt(p);
    if (i < -1)
        return {};
    const auto a = layout(i);
    if (i >= 0 && a.nameplate.contains(p))
    {
        const auto &t = session.tracks[size_t(i)];
        if (freezeProgress.busy(t))
            return "Preparing frozen audio. Open for Cancel.";
#if JUCE_MAC
        const String toggle = "Command-click";
#else
        const String toggle = "Ctrl-click";
#endif
        String hint = toggle + " to add or remove a channel. Shift-click to select a range.";
        hint += linked(i) ? " Right-click for actions on the selected channels." : " Right-click for channel actions.";
        return t.freeze ? "Frozen through " + freezeui::boundary(t) + ". " + hint : hint;
    }
    if (a.routing.contains(p))
    {
        if (a.sends.contains(p))
        {
            if (i < 0) return "Add a group bus or an FX return";
            StringArray summary;
            for(const auto& send:session.tracks[size_t(i)].sends)
                for (const auto& target:session.tracks)
                    if (target.id==send.targetId) {summary.add(target.name+"   "+dbLabel(send.gain)+" dB   /   "+(send.preFader?"Pre-fader":"Post-fader")+(send.enabled?"":"   /   Off"));break;}
            return summary.isEmpty() ? String("Add a channel send") : summary.joinIntoString("\n")+"\nClick to edit sends.";
        }
        if(i>=0 && instrumentStrip::routable(session.tracks[size_t(i)]) && instrumentBusBox(a.source).contains(p))
            return "Manage the instrument's output buses and mixer strips.";
        if(i>=0 && session.tracks[size_t(i)].type=="instrumentOutput" && a.source.contains(p))
            return "Show source instrument: "+instrumentStrip::sourceName(session,session.tracks[size_t(i)]);
        if (i >= 0 && a.output.contains(p)) return "Choose main output. Currently feeds " + channelOutputName(session, session.tracks[size_t(i)]);
        if (i >= 0 && a.source.contains(p) && session.tracks[size_t(i)].type == "group") return "Choose channels feeding this group";
        if (a.source.contains(p) && i >= 0 && session.tracks[size_t(i)].freeze)
            return "Open the freeze menu for this printed source";
        if (a.source.contains(p) && i >= 0 && session.tracks[size_t(i)].type == "midi") return "Open the instrument editor";
        for (int stage = 0; stage < 2; ++stage)
        {
            const bool post = stage == 1;
            const auto area = a.stages[size_t(stage)];
            if (!area.contains(p)) continue;
            if (stageAddBox(area).contains(p)) return post ? "Add a post-fader effect" : "Add a pre-fader insert";
            if (area.withHeight(stageTitleHeight).contains(p)) return "Show every device in this stage";
            const auto index = (p.y - area.getY() - stageTitleHeight) / stageSlotHeight;
            const auto& slots = chain(i, post);
            if (isPositiveAndBelow(index, int(slots.size())))
            {
                if (i >= 0 && !post && freeze::ownsSlot(session.tracks[size_t(i)], index))
                    return "Included in the frozen audio. Click to manage the print.";
                if (index == a.visibleSlots - 1 && int(slots.size()) > a.visibleSlots && extraBox(slotBox(area, index)).contains(p))
                    return "Show every device in this stage";
                const auto& fx = slots[size_t(index)];
                return deviceName(fx.identifier) + (fx.bypass ? " (bypassed)" : "") + ". Click to open, right-click for the chain.";
            }
            if (slots.empty() && index == 0) return post ? "Add a post-fader effect" : "Add a pre-fader insert";
        }
    }
    if (i >= 0 && a.mute.contains(p))
        return "Mute channel";
    if (i >= 0 && a.solo.contains(p))
        return linked(i) ? "Solo channel. Option/Alt-click to solo the selection only."
                         : "Solo channel. Option/Alt-click to solo this channel only.";
    if (i >= 0 && a.pan.contains(p))
        return session.tracks[size_t(i)].panAutomation.empty()
            ? "Drag to pan. Shift-drag for fine adjustment. Double-click to center. Right-click to automate pan."
            : "Reading track pan automation. Click to edit its envelope.";
    if (a.readout.contains(p))
        return linked(i) ? "Double-click to enter a relative trim for the selected channels."
                         : "Double-click to enter gain in dB. Right-click for relative trim.";
    if (a.fader.contains(p))
        return linked(i) ? "Drag to move the selected faders by the same dB. Shift-drag for fine adjustment."
                         : "Drag to set gain. Shift-drag for fine adjustment. Double-click for unity gain.";
    if (a.meter.contains(p))
        return "Post-fader stereo peak level";
    return {};
}
int Mixer::masterWidth() const
{
    return jmin(getWidth() / 3, jlimit(112, 160, roundToInt(getWidth() * .143f)));
}
int Mixer::stripWidth() const
{
    return jlimit(108, 215, (getWidth() - masterWidth()) / jmax(1, count()));
}
Mixer::Layout Mixer::layout(int i) const
{
    const bool master = i < 0;
    const int w = master ? masterWidth() : stripWidth();
    const int x = master ? getWidth() - w : i * w - roundToInt(scroll.getCurrentRangeStart());
    const int h = getHeight() - (scroll.isVisible() ? 7 : 0);
    const bool compact = h < 180;
    const int head = compact ? 26 : 32, controls = compact ? 30 : jlimit(36, 48, h / 5);
    const int footer = compact ? 24 : 30;
    const int cap = jlimit(28, 50, roundToInt(w * .27f));
    Layout a;
    a.strip = {x, 0, w, h};
    a.nameplate = {x, 0, w, head};
    // Preserve the compact console layout and reserve extra slots for taller strips.
    if (h >= 390)
    {
        a.visibleSlots = h >= 540 ? 2 : 1;
        const int stageHeight = stageTitleHeight + a.visibleSlots * stageSlotHeight;
        a.routing = {x, head, w, 36 + stageHeight * 2 + 54};
        a.source = {x + 7, head + 6, w - 14, 23};
        a.sends = {x + 7, a.routing.getBottom() - 50, w - 14, 22};
        a.output = a.sends.translated(0, 25);
        for (int stage = 0; stage < 2; ++stage)
            a.stages[size_t(stage)] = {x + 7, head + 33 + stage * (stageHeight + 3), w - 14, stageHeight};
    }
    const int controlY = head + a.routing.getHeight();
    a.controls = {x, controlY, w, controls};
    const int keySize = w >= 145 ? 22 : 18;
    a.solo = {x + w - keySize - (w < 135 ? 6 : 9), a.controls.getCentreY() - 9, keySize, 19};
    a.mute = a.solo.translated(-keySize - 3, 0);
    a.pan = {x + 5, controlY + 1, a.mute.getX() - x - 10, controls - 2};
    const int knobX = x + roundToInt(w * .29f);
    a.footer = {x, h - footer, w, footer};
    a.readout = {x + w - jmin(75, w - 47) - 9, a.footer.getY() + 3, jmin(75, w - 47), footer - 6};
    a.travelTop = a.controls.getBottom() + (compact ? 11 : 15);
    a.travelBottom = jmax(a.travelTop + 5, a.footer.getY() - (compact ? 9 : 13));
    a.fader = {knobX - cap / 2 - 3, a.travelTop - 8, cap + 6, a.travelBottom - a.travelTop + 16};
    const int meterWidth = master ? jlimit(19, 28, w / 5) : jlimit(13, 21, w / 10);
    const int meterX = x + roundToInt(w * .72f);
    a.meter = {meterX, a.travelTop - 2, meterWidth, a.travelBottom - a.travelTop + 5};
    a.scale = {a.fader.getRight() + 1, a.travelTop - 7, jmax(13, a.meter.getX() - a.fader.getRight() - 7),
               a.travelBottom - a.travelTop + 14};
    return a;
}
void Mixer::resized()
{
    auto area = getLocalBounds().removeFromBottom(7);
    area.removeFromRight(masterWidth());
    scroll.setBounds(area);
    scroll.setRangeLimits(0, jmax(area.getWidth(), count() * stripWidth()));
    scroll.setCurrentRange(scroll.getCurrentRangeStart(), area.getWidth());
    scroll.setVisible(count() * stripWidth() > area.getWidth());
    if (editing >= -1)
        entry.setBounds(layout(editing).readout);
}
void Mixer::scrollBarMoved(ScrollBar *, double)
{
    if (editing >= -1)
        finishEntry(true);
    repaint();
}
void Mixer::setSelection(int index)
{
    if (editing >= -1 && index != editing)
        finishEntry(true);
    const auto project = sessionFile(session);
    const auto id = isPositiveAndBelow(index, count()) ? session.tracks[size_t(index)].id : String();
    const bool changed = selected != index || selectedId != id;
    if (changed || selectionProject != project) cancelControlDrag();
    if (selectionProject != project || (selectedId != id && !changingSelection))
        selectOnly(index);
    else
        for (int i = selectedChannels.size(); --i >= 0;)
            if (channelIndex(selectedChannels[i]) < 0)
                selectedChannels.remove(i);
    selectionProject = project;
    selected = index;
    selectedId = id;
    resized();
    if (changed && index >= 0 && scroll.isVisible())
    {
        const int x = index * stripWidth();
        const int visible = getWidth() - masterWidth();
        scroll.setCurrentRangeStart(
            jlimit((double)(x + stripWidth() - visible), (double)x, scroll.getCurrentRangeStart()));
    }
    repaint();
}
int Mixer::channelIndex(const String& id) const
{
    if (id.isEmpty()) return -1;
    const auto found = std::find_if(session.tracks.begin(), session.tracks.end(),
                                    [&](const Track& track) { return track.id == id; });
    return found == session.tracks.end() ? -1 : int(found - session.tracks.begin());
}
void Mixer::selectOnly(int index)
{
    selectedChannels.clear();
    rangeAnchor = String();
    if (isPositiveAndBelow(index, count()))
    {
        rangeAnchor = session.tracks[size_t(index)].id;
        selectedChannels.add(rangeAnchor);
    }
}
void Mixer::focusChannel(int index, bool keepSelection)
{
    if (!keepSelection) selectOnly(index);
    const ScopedValueSetter<bool> change(changingSelection, true);
    setSelection(index);
    if (onSelect) onSelect(index);
}
void Mixer::selectNames(int index, const ModifierKeys& modifiers)
{
    const auto& id = session.tracks[size_t(index)].id;
    if (modifiers.isShiftDown())
    {
        int anchor = channelIndex(rangeAnchor);
        if (anchor < 0)
        {
            anchor = index;
            rangeAnchor = id;
        }
        selectedChannels.clear();
        for (int i = std::min(index, anchor); i <= std::max(index, anchor); ++i)
            selectedChannels.add(session.tracks[size_t(i)].id);
    }
    else if (selectedChannels.contains(id) && selectedChannels.size() > 1)
    {
        selectedChannels.removeString(id);
        if (index == selected) index = channelIndex(selectedChannels[selectedChannels.size() - 1]);
        rangeAnchor = session.tracks[size_t(index)].id;
    }
    else
    {
        selectedChannels.addIfNotAlreadyThere(id);
        rangeAnchor = id;
    }
    focusChannel(index, true);
}
bool Mixer::linked(int index) const
{
    return selectedChannels.size() > 1 && isPositiveAndBelow(index, count()) &&
           selectedChannels.contains(session.tracks[size_t(index)].id);
}
void Mixer::tick()
{
    const bool newTracks = meters.size() != session.tracks.size() + 1;
    meters.resize(session.tracks.size() + 1);
    const double now = Time::getMillisecondCounterHiRes();
    for (int i = -1; i < count(); ++i)
        for (int ch = 0; ch < 2; ++ch)
        {
            auto &lane = meters[(size_t)(i + 1)][(size_t)ch];
            const auto before = lane;
            lane.peak = jmax(engine.level(i, ch), lane.peak * .82f);
            if (lane.peak < .001f)
                lane.peak = 0;
            if (lane.peak >= lane.held || now >= lane.holdUntil)
            {
                if (lane.peak >= lane.held)
                    lane.holdUntil = now + 700.;
                lane.held = jmax(lane.peak, lane.held * .88f);
                if (lane.held < .001f)
                    lane.held = 0;
            }
            if (before.peak != lane.peak || before.held != lane.held)
                repaint(layout(i).meter.expanded(2));
        }
    if (newTracks)
        repaint();
    for (int i = 0; i < count(); ++i)
        if (!session.tracks[size_t(i)].panAutomation.empty()) repaint(layout(i).pan);
}
const std::vector<PluginSlot>& Mixer::chain(int channel, bool post) const
{
    if (channel < 0) return post ? session.masterPostFx : session.masterInserts;
    const auto& t = session.tracks[size_t(channel)];
    return post ? t.postFx : t.inserts;
}

String Mixer::deviceName(const String& id) const
{
    if (auto built = builtinName(id); built.isNotEmpty()) return built;
    for (const auto& description : engine.knownPlugins())
        if (description.createIdentifierString() == id) return description.name;
    if (id.startsWith("VST3-"))
    {
        auto name = id.substring(5).upToLastOccurrenceOf("-", false, false).upToLastOccurrenceOf("-", false, false);
        if (name.isNotEmpty()) return name;
    }
    return id.isEmpty() ? "No instrument" : id;
}

void Mixer::paintRouting(Graphics& g, const Layout& a, int channel, Colour accent)
{
    if (a.routing.isEmpty() || !g.clipRegionIntersects(a.routing)) return;
    const auto* t = channel >= 0 ? &session.tracks[size_t(channel)] : nullptr;
    const bool instrument = t && t->type == "midi";
    auto sourceLabel = a.source.reduced(6, 0);
    const bool group = t && t->type == "group";
    const bool auxiliary=t && t->type=="instrumentOutput";
    if (instrument || group || auxiliary)
    {
        g.setColour(accent.withAlpha(.10f));
        g.fillRoundedRectangle(a.source.toFloat(), 3.f);
    }
    if((instrument||auxiliary)&&onInstrumentOutputs)
    {
        const auto busBox=instrumentBusBox(a.source);
        g.setColour(accent.withAlpha(.17f));g.fillRoundedRectangle(busBox.toFloat(),3.f);
        g.setFont(brand::font(11.4f,true));g.setColour(accent);g.drawText("I/O",busBox,Justification::centred);
        sourceLabel=sourceLabel.withRight(busBox.getX()-2);
    }
    auto sourceIcon = sourceLabel.removeFromLeft(15).toFloat().withSizeKeepingCentre(13, 13);
    ui::icon(g, instrument ? ui::Icon::piano : auxiliary ? ui::Icon::plug : group ? ui::Icon::mixer : t && t->type=="return" ? ui::Icon::plug : t ? ui::Icon::wave : ui::Icon::speaker, sourceIcon, accent);
    String source = t ? (t->type=="return" ? "FX return" : "Audio clips") : "Channel sum";
    if (group)
    {
        const auto members = std::count_if(session.tracks.begin(), session.tracks.end(), [&](const Track& c) { return c.outputId == t->id; });
        source = "Inputs  " + String(int(members));
    }
    if(auxiliary)source=instrumentStrip::sourceName(session,*t);
    if (instrument) source = deviceName(t->instrumentPlugin.identifier.isEmpty() ? t->instrument : t->instrumentPlugin.identifier);
    if (t && t->freeze)
        source = "Frozen source";
    write(g, source, sourceLabel.withTrimmedLeft(5), brand::font(12.8f, true), instrument ? opal : soft);

    for (int stage = 0; stage < 2; ++stage)
    {
        const bool post = stage == 1;
        const auto area = a.stages[size_t(stage)];
        const auto& slots = chain(channel, post);
        auto title = area.withHeight(stageTitleHeight);
        const auto add = stageAddBox(area);
        write(g, post ? "Post-fader" : "Pre-fader", title.withRight(add.getX()).withTrimmedLeft(2),
              brand::font(11.7f, true), soft);
        ui::icon(g, ui::Icon::add, add.toFloat().withSizeKeepingCentre(11, 11), soft);
        for (int index = 0; index < a.visibleSlots; ++index)
        {
            auto box = slotBox(area, index);
            const bool occupied = index < int(slots.size());
            if (!occupied && (!slots.empty() || index != 0)) break;
            const bool bypass = occupied && slots[size_t(index)].bypass;
            const bool baked = occupied && !post && t && freeze::ownsSlot(*t, index);
            g.setColour(baked ? freezeui::iceSurface : occupied ? Colour(0xff272c36) : Colour(0xff20242b));
            g.fillRoundedRectangle(box.toFloat(), 3.f);
            g.setColour(occupied && !bypass ? accent.withAlpha(.50f) : edge);
            g.fillRoundedRectangle(box.toFloat().withWidth(2.f), .8f);
            auto caption = box.reduced(6, 0);
            if (occupied)
            {
                auto marker = caption.removeFromLeft(8).toFloat().withSizeKeepingCentre(4.f, 4.f);
                if (bypass) { g.setColour(scaleInk); g.drawEllipse(marker, 1.f); }
                else { g.setColour(accent); g.fillEllipse(marker); }
                if (index == a.visibleSlots - 1 && int(slots.size()) > a.visibleSlots)
                {
                    const auto more = extraBox(box);
                    caption.setRight(more.getX() - 2);
                    g.setColour(edge);
                    g.drawVerticalLine(more.getX(), float(box.getY() + 3), float(box.getBottom() - 3));
                    write(g, "+" + String(int(slots.size()) - a.visibleSlots), more, brand::mono(10.2f), accent, Justification::centred);
                }
                if (baked)
                    freezeui::snowflake(g, caption.removeFromLeft(15).toFloat().withSizeKeepingCentre(11, 11),
                                        freezeui::ice);
                write(g, deviceName(slots[size_t(index)].identifier), caption.withTrimmedLeft(3),
                      brand::font(12.3f),
                      baked    ? freezeui::ice
                      : bypass ? scaleInk
                               : opal);
            }
            else
            {
                write(g, "Add effect", caption.withTrimmedLeft(3), brand::font(11.8f), scaleInk);
            }
        }
    }
    auto sendBox=a.sends.toFloat();
    g.setColour(Colour(0xff242b32));g.fillRoundedRectangle(sendBox,3.f);
    auto labelBox=a.sends.reduced(7,0);
    String descriptor = t ? "Sends" : "Add bus";
    if(t && !t->sends.empty())descriptor+="  "+String(int(t->sends.size()));
    if (t && t->sends.size()==1 && labelBox.getWidth()>134)
    {
        const auto& send=t->sends.front();
        auto readout=labelBox.removeFromRight(77);
        write(g,(send.preFader?String("Pre  "):String("Post  "))+dbLabel(send.gain),
              readout,brand::mono(10.2f),send.enabled?accent:scaleInk,Justification::centredRight);
    }
    const auto face = brand::font(12.4f, true);
    const auto content = ui::iconCaptionLayout(labelBox, ui::buttonCaptionWidth(descriptor, face), 12, 5, 0);
    ui::icon(g, t ? ui::Icon::arrow : ui::Icon::add, content.glyph.toFloat(), t ? accent : violet);
    write(g, descriptor, content.caption, face, opal, Justification::centred);
    auto output = a.output.reduced(5, 0);
    const auto* groupDestination = t ? channelOutputGroup(session,*t) : nullptr;
    g.setColour(groupDestination ? groupDestination->colour.withAlpha(.12f) : Colour(0xff191d25));
    g.fillRoundedRectangle(a.output.toFloat(), 3.f);
    write(g, "Out", output.removeFromLeft(23), brand::font(11.f), scaleInk);
    if (t) ui::icon(g, ui::Icon::caret, output.removeFromRight(10).toFloat().withSizeKeepingCentre(8,8), soft);
    write(g, groupDestination ? groupDestination->name : t ? String("Master") : String("Stereo out"), output,
          brand::font(12.f,true), groupDestination ? groupDestination->colour : soft);
    g.setColour(edge);
    g.drawHorizontalLine(a.routing.getBottom() - 1, float(a.strip.getX()), float(a.strip.getRight() - 1));
}

void Mixer::showChainMenu(int channel, bool post, Rectangle<int> anchor, int picked)
{
    const auto& slots = chain(channel, post);
    const bool master = channel < 0;
    const auto trackID = master ? String{} : session.tracks[size_t(channel)].id;
    const auto project = session.folder;
    PopupMenu menu;
    menu.addSectionHeader(post ? "Post-fader effects" : "Pre-fader inserts");
    StringArray identifiers;
    for (size_t i = 0; i < slots.size(); ++i)
    {
        const auto& fx = slots[i];
        identifiers.add(fx.instanceId);
        const bool baked = !post && !master && freeze::ownsSlot(session.tracks[size_t(channel)], int(i));
        menu.addItem(int(i) + 2,
                     String(int(i) + 1) + ".  " + deviceName(fx.identifier) +
                         (baked       ? "  (frozen)"
                          : fx.bypass ? "  (bypassed)"
                                      : ""),
                     !baked);
    }
    if (!post && !master && picked >= 0 && picked < int(slots.size()) && onFreeze)
    {
        menu.addSeparator();
        freezeui::addStageAction(menu, *this, session, channel, picked, onFreeze);
    }
    if (!slots.empty()) menu.addSeparator();
    menu.addItem(1, post ? "Add post-fader effect..." : "Add pre-fader insert...");
    menu.showMenuAsync(PopupMenu::Options().withTargetComponent(this).withTargetScreenArea(localAreaToGlobal(anchor)),
                       [safe = Component::SafePointer<Mixer>(this), post, master, trackID, project, identifiers](int choice)
    {
        if (!safe || choice <= 0 || safe->session.folder != project) return;
        int index = -1;
        if (!master)
        {
            const auto& tracks = safe->session.tracks;
            auto found = std::find_if(tracks.begin(), tracks.end(), [&](const Track& t) { return t.id == trackID; });
            if (found == tracks.end()) return;
            index = int(found - tracks.begin());
        }
        const int slot = choice - 2;
        if (choice >= 2)
        {
            const auto& current = safe->chain(index, post);
            if (!isPositiveAndBelow(slot, int(current.size())) ||
                current[size_t(slot)].instanceId != identifiers[slot])
                return;
            if (!post && !master && freeze::ownsSlot(safe->session.tracks[size_t(index)], slot))
                return;
        }
        safe->setSelection(index);
        if (safe->onSelect) safe->onSelect(index);
        if (choice == 1) { if (safe->onAddEffect) safe->onAddEffect(post); }
        else if (safe->onOpenDevice) safe->onOpenDevice(post ? postSlot(slot) : slot);
    });
}

bool Mixer::clickRouting(const MouseEvent& e, const Layout& a, int channel)
{
    const auto p = e.getPosition();
    if (!a.routing.contains(p)) return false;
    if(channel>=0 && a.source.contains(p) && instrumentStrip::routable(session.tracks[size_t(channel)]))
    {
        if(instrumentBusBox(a.source).contains(p) && onInstrumentOutputs){onInstrumentOutputs(channel);return true;}
        if(session.tracks[size_t(channel)].type=="instrumentOutput" && onShowInstrumentSource){onShowInstrumentSource(channel);return true;}
    }
    if (channel >= 0 && a.output.contains(p))
    {
        if (onChooseOutput) onChooseOutput(channel, localAreaToGlobal(a.output));
        return true;
    }
    if (channel >= 0 && a.source.contains(p) && session.tracks[size_t(channel)].type == "group")
    {
        if (onGroupInputs) onGroupInputs(channel, localAreaToGlobal(a.source));
        return true;
    }
    if(a.sends.contains(p))
    {
        if(channel>=0){if(onOpenSends)onOpenSends(channel);}
        else if(onCreateReturn)onCreateReturn();
        return true;
    }
    if (channel >= 0 && a.source.contains(p) && session.tracks[size_t(channel)].freeze)
    {
        freezeui::showMenu(*this, a.source, session, channel, freezeProgress, onFreeze);
        return true;
    }
    if (a.source.contains(p) && channel >= 0 && session.tracks[size_t(channel)].type == "midi")
    {
        if (onOpenDevice) onOpenDevice(-1);
        return true;
    }
    for (int stage = 0; stage < 2; ++stage)
    {
        const bool post = stage == 1;
        const auto area = a.stages[size_t(stage)];
        if (!area.contains(p)) continue;
        const auto& slots = chain(channel, post);
        if (e.mods.isPopupMenu())
        {
            const int picked = p.y >= area.getY() + stageTitleHeight
                                   ? (p.y - area.getY() - stageTitleHeight) / stageSlotHeight
                                   : -2;
            if (channel >= 0 && !post && picked >= 0 &&
                freeze::ownsSlot(session.tracks[size_t(channel)], picked))
                freezeui::showMenu(*this, slotBox(area, picked), session, channel, freezeProgress, onFreeze,
                                   picked);
            else if (onDeviceMenu && isPositiveAndBelow(picked, int(slots.size())))
                onDeviceMenu(post ? postSlot(picked) : picked);
            else
                showChainMenu(channel, post, area, picked);
            return true;
        }
        if (stageAddBox(area).contains(p))
        {
            if (onAddEffect) onAddEffect(post);
            return true;
        }
        if (area.withHeight(stageTitleHeight).contains(p)) { showChainMenu(channel, post, area); return true; }
        const int index = (p.y - area.getY() - stageTitleHeight) / stageSlotHeight;
        if (index == a.visibleSlots - 1 && int(slots.size()) > a.visibleSlots && extraBox(slotBox(area, index)).contains(p))
            showChainMenu(channel, post, area);
        else if (isPositiveAndBelow(index, int(slots.size())))
        {
            if (channel >= 0 && !post && freeze::ownsSlot(session.tracks[size_t(channel)], index))
                freezeui::showMenu(*this, slotBox(area, index), session, channel, freezeProgress, onFreeze,
                                   index);
            else if (onOpenDevice)
                onOpenDevice(post ? postSlot(index) : index);
        }
        else if (slots.empty() && index == 0 && onAddEffect) onAddEffect(post);
        return true;
    }
    return true;
}

void Mixer::paint(Graphics &g)
{
    g.fillAll(graphite);
    std::optional<double> automationBeat;
    auto draw = [&](int i)
    {
        const auto a = layout(i);
        const bool master = i < 0;
        const Track *t = master ? nullptr : &session.tracks[(size_t)i];
        const bool sel = master ? i == selected : selectedChannels.contains(t->id);
        const Colour accent = master ? violet : t->colour;
        const bool compact = a.strip.getHeight() < 180;
        const float gain = displayedControl(i, false);
        const int w = a.strip.getWidth();
        const Colour surface = master ? Colour(0xff252534) : sel ? Colour(0xff242730) : Colour(0xff1c2026);
        g.setColour(surface);
        g.fillRect(a.strip);
        g.setGradientFill(ColourGradient(surface.interpolatedWith(accent, .15f), a.nameplate.getTopLeft().toFloat(),
                                         surface.interpolatedWith(accent, .055f),
                                         a.nameplate.getBottomRight().toFloat(), false));
        g.fillRect(a.nameplate);
        g.setColour(accent.withAlpha(sel || master ? .97f : .77f));
        g.fillRect(a.nameplate.withHeight(2));
        g.setColour(Colours::black.withAlpha(.26f));
        g.drawHorizontalLine(a.nameplate.getBottom() - 1, (float)a.strip.getX(), (float)a.strip.getRight());
        auto caption = a.nameplate.reduced(9, 0);
        const bool hasFreeze =
            t && freezeui::eligible(*t) && onFreeze && (i == selected || t->freeze || freezeProgress.busy(*t));
        const bool leftFreeze = hasFreeze && a.nameplate.getWidth() < 116;
        if (hasFreeze && !leftFreeze)
        {
            auto glyph = caption.removeFromRight(17);
            freezeui::snowflake(g, glyph.toFloat().withSizeKeepingCentre(13, 13),
                                t->freeze || freezeProgress.busy(*t) ? freezeui::ice : soft.withAlpha(.77f));
            if (freezeProgress.busy(*t) && freezeProgress.proportion >= 0)
            {
                g.setColour(freezeui::ice);
                g.fillRect(a.nameplate.withY(a.nameplate.getBottom() - 3)
                               .withHeight(2)
                               .withWidth(roundToInt(a.nameplate.getWidth() * freezeProgress.proportion)));
            }
        }
        auto iconBox = caption.removeFromLeft(17).toFloat().withSizeKeepingCentre(15, 15);
        if (leftFreeze)
            freezeui::snowflake(g, iconBox, t->freeze || freezeProgress.busy(*t) ? freezeui::ice : soft);
        else
            ui::icon(g,
                     master                ? ui::Icon::speaker
                     : t->type == "group"  ? ui::Icon::mixer
                     : t->type == "return" || t->type=="instrumentOutput" ? ui::Icon::plug
                     : t->type == "audio"  ? ui::Icon::wave
                                           : ui::Icon::piano,
                     iconBox, accent);
        caption.removeFromLeft(5);
        write(g, master ? "Master" : t->name, caption, brand::font(compact ? 14.f : 15.5f, true), opal);

        paintRouting(g, a, i, accent);
        if (master)
        {
            auto row = a.controls.reduced(10, 0);
            auto patch = row.removeFromLeft(21).withSizeKeepingCentre(16, 14).toFloat();
            g.setColour(violet);
            for (int j = 0; j < 2; ++j)
            {
                auto jack = patch.withWidth(9).withHeight(9).translated(j * 6.f, 1.5f + j * 1.4f);
                g.drawEllipse(jack, 1.25f);
            }
            write(g, "Stereo out", row.withTrimmedLeft(3), brand::font(13.f), soft);
        }
        else
        {
            auto diameter = a.controls.getHeight() < 34 || w < 135 ? 23.f : 29.f;
            Rectangle<float> knob((float)a.pan.getX() + 2, a.pan.getCentreY() - diameter * .5f, diameter, diameter);
            const bool automatic = !t->panAutomation.empty();
            if (automatic && !automationBeat) automationBeat = engine.position();
            const auto pan = automatic ? automation::panAt(*t, *automationBeat) : displayedControl(i, true);
            drawPanKnob(g, knob, pan, accent);
            auto read = a.pan.withLeft(roundToInt(knob.getRight()) + 4);
            if (read.getWidth() >= 42 && !compact)
            {
                write(g, automatic ? "Pan auto" : "Pan", read.withBottom(read.getCentreY() + 1), brand::font(12.f), soft,
                      Justification::bottomLeft);
                write(g, panLabel(pan), read.withTop(read.getCentreY() + 1), brand::mono(13.f), opal,
                      Justification::topLeft);
            }
            else
                write(g, panLabel(pan).removeCharacters(" "), read, brand::mono(11.5f), automatic ? accent : soft);
            auto button = [&](Rectangle<int> box, const String &label, bool active, Colour colour)
            {
                g.setColour(active ? colour : surface.brighter(.115f));
                g.fillRoundedRectangle(box.toFloat(), 4);
                g.setColour(active ? colour : edge.brighter(.06f));
                g.drawRoundedRectangle(box.toFloat().reduced(.5f), 4, 1);
                write(g, label, box, brand::font(13.f, true), active ? graphite : soft, Justification::centred);
            };
            button(a.mute, "M", t->mute, red);
            button(a.solo, "S", t->solo, yellow);
        }
        g.setColour(Colours::black.withAlpha(.30f));
        g.drawHorizontalLine(a.controls.getBottom(), (float)a.strip.getX() + 1, (float)a.strip.getRight() - 1);
        g.setColour(Colours::white.withAlpha(.028f));
        g.drawHorizontalLine(a.controls.getBottom() + 1, (float)a.strip.getX() + 1, (float)a.strip.getRight() - 1);

        const int span = a.travelBottom - a.travelTop;
        const float cx = (float)a.fader.getCentreX();
        auto yFor = [&](float db) { return a.travelTop + positionForDb(db) * span; };
        const int scaleGap = compact ? 12 : 13;
        int lastText = -100;
        for (const int db : {6, 3, 0, -3, -6, -9, -12, -18, -24, -30, -36, -48, -60})
        {
            int y = roundToInt(yFor((float)db));
            bool major = db == 6 || db == 0 || db == -6 || db == -12 || db == -24 || db == -36 || db == -60;
            g.setColour(db == 0 ? Colour(0xffa7adba) : major ? Colour(0xff59616c) : Colour(0xff363c45));
            float arm = major ? jmin(14.f, w * .08f) : 6.f;
            g.drawHorizontalLine(y, cx - arm - 6, cx - 6);
            g.drawHorizontalLine(y, cx + 6, cx + arm + 6);
            const bool roomAboveUnity = db != 6 || yFor(0) - y >= scaleGap;
            if (major && roomAboveUnity && y - lastText >= scaleGap && !(db < -36 && y - lastText < 16))
            {
                const String number = db == 6 ? "+6" : db == -60 ? String::fromUTF8("−∞") : String(db);
                write(g, number, a.scale.withY(y - 6).withHeight(12), brand::mono(compact ? 10.f : 11.5f),
                      db == 0 ? opal : scaleInk, Justification::centredRight);
                lastText = y;
            }
        }
        const auto meter = a.meter.toFloat();
        g.setColour(Colour(0xff0f1216));
        g.fillRoundedRectangle(meter.expanded(2, 1), 2.5f);
        const int segments = jlimit(8, 60, roundToInt(meter.getHeight() / (compact ? 4.f : 4.8f)));
        const float pitch = meter.getHeight() / segments;
        const float width = (meter.getWidth() - 2.f) * .5f;
        for (int ch = 0; ch < 2; ++ch)
        {
            Meter lane;
            if ((size_t)(i + 1) < meters.size())
                lane = meters[(size_t)(i + 1)][(size_t)ch];
            const float peak = positionForDb(Decibels::gainToDecibels(lane.peak, floorDb));
            const int hold =
                lane.held <= .001f
                    ? -1
                    : jlimit(0, segments - 1,
                             (int)(positionForDb(Decibels::gainToDecibels(lane.held, floorDb)) * segments));
            for (int k = 0; k < segments; ++k)
            {
                const float fraction = (k + .5f) / segments;
                const float db = dbForPosition(fraction);
                const Colour led = db > 0 ? red : db > -6 ? yellow : green;
                Colour tone = Colour(0xff151a20).interpolatedWith(led, .15f);
                if (fraction >= peak)
                    tone = led;
                if (k == hold)
                    tone = led.brighter(.3f);
                g.setColour(tone);
                g.fillRect(meter.getX() + ch * (width + 2), meter.getY() + k * pitch, width,
                           jmax(1.f, pitch - 1.4f));
            }
        }
        drawFader(g, cx, yFor(Decibels::gainToDecibels(gain, floorDb)), a.travelTop, a.travelBottom,
                  (float)a.fader.getWidth() - 6, compact ? 14.f : 17.f, accent);
        g.setColour(Colours::black.withAlpha(.24f));
        g.fillRect(a.footer);
        g.setColour(Colour(0xff363c44));
        g.drawHorizontalLine(a.footer.getY(), (float)a.strip.getX() + 1, (float)a.strip.getRight() - 1);
        const bool linkedFader = sel && !master && selectedChannels.size() > 1;
        write(g, linkedFader ? "Trim" : "Gain", a.footer.withTrimmedLeft(10).withRight(a.readout.getX() - 2),
              brand::font(13.f), linkedFader ? violet : soft);
        g.setColour(master || sel ? Colour(0xff171922) : Colour(0xff16191e));
        g.fillRoundedRectangle(a.readout.toFloat(), 3.5f);
        write(g, dbLabel(gain) + " dB", a.readout, brand::mono(compact ? 11.8f : 13.2f),
              sel || master ? opal : soft, Justification::centred);
        g.setColour(Colour(0xff0f1216));
        g.fillRect(a.strip.withTrimmedLeft(a.strip.getWidth() - 1));
        if (sel)
        {
            g.setColour(violet.withAlpha(linkedFader && i == selected ? .64f : .33f));
            g.drawRect(a.strip, 1);
        }
        if (master)
        {
            g.setColour(violet.withAlpha(.42f));
            g.drawVerticalLine(a.strip.getX(), 0, (float)a.strip.getHeight());
        }
    };
    {
        Graphics::ScopedSaveState clip(g);
        g.reduceClipRegion(0, 0, getWidth() - masterWidth(), getHeight());
        for (int i = 0; i < count(); ++i)
            if (layout(i).strip.intersects(g.getClipBounds()))
                draw(i);
    }
    draw(-1);
}
int Mixer::channelAt(juce::Point<int> p) const
{
    if (layout(-1).strip.contains(p))
        return -1;
    const auto index = (int)(p.x + scroll.getCurrentRangeStart()) / stripWidth();
    return isPositiveAndBelow(index, count()) ? index : -2;
}
Mixer::LevelTrim Mixer::captureLevelTrim() const
{
    LevelTrim trim;
    trim.project = sessionFile(session);
    bool hasGain = false;
    for (int index = 0; index < count(); ++index)
    {
        const auto& track = session.tracks[size_t(index)];
        if (!selectedChannels.contains(track.id)) continue;
        trim.channels.push_back({index, track.id, track.gain});
        if (track.gain <= 0.f) continue;
        hasGain = true;
        const double decibels = 20. * std::log10(track.gain);
        // An older session may already have a level outside the visible fader range.
        // Leave its original value reachable and only allow motion toward the range.
        trim.minimumDb = std::max(trim.minimumDb, std::min(0., floorDb - decibels));
        trim.maximumDb = std::min(trim.maximumDb, std::max(0., ceilingDb - decibels));
    }
    if (!hasGain) trim.minimumDb = trim.maximumDb = 0.;
    return trim;
}
bool Mixer::trimChannelsMatch(const LevelTrim& trim) const
{
    return sessionFile(session) == trim.project &&
           std::all_of(trim.channels.begin(), trim.channels.end(), [&](const LevelTrim::Channel& channel) {
               return isPositiveAndBelow(channel.index, count()) && session.tracks[size_t(channel.index)].id == channel.id;
           });
}
bool Mixer::levelTrimChanged(const LevelTrim& trim) const
{
    return trimChannelsMatch(trim) &&
           std::any_of(trim.channels.begin(), trim.channels.end(), [&](const LevelTrim::Channel& channel) {
               return session.tracks[size_t(channel.index)].gain != channel.gain;
           });
}
bool Mixer::applyLevelTrim(const LevelTrim& trim, double decibels)
{
    if (!trimChannelsMatch(trim)) return false;
    const double factor = std::pow(10., jlimit(trim.minimumDb, trim.maximumDb, decibels) / 20.);
    bool changed = false;
    for (const auto& channel : trim.channels)
    {
        auto& gain = session.tracks[size_t(channel.index)].gain;
        const float next = float(channel.gain * factor);
        changed |= next != gain;
        gain = next;
    }
    if (changed)
    {
        if (onMix) onMix();
        repaint();
    }
    return changed;
}
void Mixer::showLevelTrim(const LevelTrim& trim)
{
    if (trim.channels.empty() || !trimChannelsMatch(trim) || levelTrimChanged(trim)) return;
    const int numChannels = int(trim.channels.size());
    const auto title = numChannels == 1 ? String("Trim channel level") : "Trim " + String(numChannels) + " channel levels";
    const auto min = std::ceil(100. * trim.minimumDb) / 100.;
    const auto max = std::floor(100. * trim.maximumDb) / 100.;
    const bool hasSilence = std::any_of(trim.channels.begin(), trim.channels.end(),
                                       [](const LevelTrim::Channel& channel) { return channel.gain == 0.f; });
    const auto summary = (numChannels == 1 ? String("Adjust the fader by a relative amount.")
                                         : String("Move the selected faders by the same amount.")) +
                         " Written automation stays as drawn." + (hasSilence ? " Faders at silence stay there." : "") +
                         "\nAvailable adjustment is " + String(min + 0., 2) +
                         " to " + (max > 0. ? "+" : "") + String(max + 0., 2) + " dB.";
    auto* form = new AlertWindow(title, summary, MessageBoxIconType::NoIcon, this);
    form->addTextEditor("amount", "0", "Relative trim (dB)");
    form->addButton("Apply trim", 1, KeyPress(KeyPress::returnKey));
    form->addButton("Cancel", 0, KeyPress(KeyPress::escapeKey));
    auto* input = form->getTextEditor("amount");
    auto* apply = form->getButton("Apply trim");
    const auto amount = [input, min, max]() -> std::optional<double> {
        const auto value = automation::quantity(input->getText());
        if (!value || !(value->unit.isEmpty() || value->unit.equalsIgnoreCase("dB")) || value->value == 0. ||
            value->value < min || value->value > max)
            return {};
        return value->value;
    };
    input->onTextChange = [apply, amount] { apply->setEnabled(amount().has_value()); };
    input->setSelectAllWhenFocused(true);
    apply->setEnabled(false);
    apply->onClick = [safe = SafePointer<Mixer>(this), dialog = SafePointer<AlertWindow>(form), trim, amount] {
        if (!dialog) return;
        const auto decibels = amount();
        if (!decibels) return;
        if (safe && safe->trimChannelsMatch(trim) && !safe->levelTrimChanged(trim) &&
            safe->applyLevelTrim(trim, *decibels)) safe->commit();
        if (dialog)
        {
            dialog->exitModalState(1);
            dialog->setVisible(false);
        }
    };
    form->enterModalState(true, nullptr, true);
    input->grabKeyboardFocus();
    input->selectAll();
}
bool Mixer::auditionWouldChange(const StringArray& channels, AuditionFlag flag, bool enabled, bool replace) const
{
    return std::any_of(session.tracks.begin(), session.tracks.end(), [&](const auto& track) {
        const auto chosen = channels.contains(track.id);
        return (chosen || replace) && track.*flag != (chosen && enabled);
    });
}

void Mixer::setAudition(const StringArray& channels, AuditionFlag flag, bool enabled, bool replace)
{
    if (!auditionWouldChange(channels, flag, enabled, replace)) return;
    for (auto& track : session.tracks)
    {
        const auto chosen = channels.contains(track.id);
        if (chosen || replace) track.*flag = chosen && enabled;
    }
    if (onMix) onMix();
    commit();
    repaint();
}

void Mixer::addAuditionMenu(PopupMenu& menu)
{
    PopupMenu audition;
    const auto selected = selectedChannels;
    const auto action = [&](const String& label, const StringArray& channels, AuditionFlag flag, bool enabled, bool replace = false) {
        audition.addItem(label, auditionWouldChange(channels, flag, enabled, replace), false,
            [safe = SafePointer<Mixer>(this), project = sessionFile(session), selected, channels, flag, enabled, replace] {
                if (safe && sessionFile(safe->session) == project && safe->selectedChannels == selected)
                    safe->setAudition(channels, flag, enabled, replace);
            });
    };
    action("Mute selection", selected, &Track::mute, true);
    action("Unmute selection", selected, &Track::mute, false);
    audition.addSeparator();
    action("Solo selection only", selected, &Track::solo, true, true);
    action("Add selection to solo", selected, &Track::solo, true);
    action("Remove selection from solo", selected, &Track::solo, false);
    action("Clear all solos", {}, &Track::solo, false, true);
    menu.addSubMenu("Mute and solo", audition);
}

void Mixer::showChannelMenu(int channel, Rectangle<int> anchor, bool includeFreeze)
{
    PopupMenu menu;
    const auto trim = captureLevelTrim();
    const bool canMove = trim.minimumDb < 0. || trim.maximumDb > 0.;
    menu.addItem(trim.channels.size() == 1 ? "Trim channel level..." : "Trim selected channel levels...", canMove, false,
                 [safe = SafePointer<Mixer>(this), trim] { if (safe) safe->showLevelTrim(trim); });
    if (includeFreeze) addAuditionMenu(menu);
    if (includeFreeze && onRouteOutputs && linked(channel))
    {
        PopupMenu routes;
        const auto sources = selectedChannels;
        const auto parent = commonOutput(session, sources);
        auto route = [safe = SafePointer<Mixer>(this), project = sessionFile(session), sources](const String& destination, bool create) {
            if (safe && safe->onRouteOutputs && sessionFile(safe->session) == project && safe->selectedChannels == sources)
                safe->onRouteOutputs(sources, destination, create);
        };
        auto add = [&](const String& label, const String& destination) {
            routes.addItem(label, validateOutputBatch(session, sources, destination).wasOk(), parent && *parent == destination,
                           [route, destination] { route(destination, false); });
        };
        add("Master", {});
        for (size_t i = 0; i < session.tracks.size(); ++i)
        {
            const auto& track = session.tracks[i];
            if (track.type == "group") add(String(i + 1) + ". " + track.name, track.id);
        }
        routes.addSeparator();
        routes.addItem("New group for selected channels...", parent.has_value(), false, [route] { route({}, true); });
        menu.addSubMenu("Route selected outputs", routes, !canMoveTracks || canMoveTracks());
    }
    if (includeFreeze && onAddSharedSend && linked(channel))
        menu.addItem(juce::String::fromUTF8(u8"Add shared send…"), !canMoveTracks || canMoveTracks(), false,
            [safe = SafePointer<Mixer>(this), project = sessionFile(session), sources = selectedChannels] {
                if (safe && safe->onAddSharedSend && sessionFile(safe->session) == project && safe->selectedChannels == sources)
                    safe->onAddSharedSend(sources);
            });
    if (includeFreeze && onDuplicateTrack && trackDuplicate::available(session.tracks[size_t(channel)]))
    {
        const auto& track = session.tracks[size_t(channel)];
        auto duplicate = [safe = SafePointer<Mixer>(this), owner = sessionFile(session), id = track.id](bool performance) {
            if (safe && safe->onDuplicateTrack && sessionFile(safe->session) == owner)
                safe->onDuplicateTrack(id, performance);
        };
        menu.addItem("Duplicate track", [duplicate] { duplicate(true); });
        menu.addItem("Duplicate track settings", [duplicate] { duplicate(false); });
    }
    if (includeFreeze && onAddChannelEffectsMenu) onAddChannelEffectsMenu(menu, channel);
    if (includeFreeze && onMoveTrack && session.tracks.size() > 1)
    {
        const auto& id = session.tracks[size_t(channel)].id;
        const bool canMove = !canMoveTracks || canMoveTracks();
        for (const int step : {-1, 1})
        {
            const auto before = trackOrder::step(session, channel, step);
            menu.addItem(step < 0 ? "Move track left" : "Move track right", canMove && before.has_value(), false,
                [safe = SafePointer<Mixer>(this), project = sessionFile(session), id, before] {
                    if (safe && before && safe->onMoveTrack && sessionFile(safe->session) == project)
                        safe->onMoveTrack(id, *before);
                });
        }
    }
    if (includeFreeze && onFreeze && freezeui::eligible(session.tracks[size_t(channel)]))
    {
        menu.addSeparator();
        freezeui::menuItems(menu, *this, session, channel, freezeProgress, onFreeze);
    }
    menu.showMenuAsync(PopupMenu::Options().withTargetComponent(this).withTargetScreenArea(localAreaToGlobal(anchor)));
}
namespace
{
float gainForDb(float db)
{
    return db <= floorDb ? 0.f : Decibels::decibelsToGain(jlimit(floorDb, ceilingDb, db));
}
}

float Mixer::controlValue(int channel, bool pan) const
{
    if (channel < 0) return session.master;
    const auto& track = session.tracks[size_t(channel)];
    return pan ? track.pan : track.gain;
}

float Mixer::displayedControl(int channel, bool pan) const
{
    if (drag && drag->pan == pan && drag->project == session.folder)
    {
        const auto found = std::find_if(drag->proposed.begin(), drag->proposed.end(), [&](const auto& control) {
            return control.channel == channel && (channel < 0 || session.tracks[size_t(channel)].id == control.trackId);
        });
        if (found != drag->proposed.end()) return found->value;
    }
    return controlValue(channel, pan);
}

void Mixer::startControlDrag(int channel, bool pan)
{
    ControlDrag next;
    next.project = session.folder;
    next.channel = channel;
    next.pan = pan;
    if (!pan && linked(channel))
    {
        const auto linkedTrim = captureLevelTrim();
        next.trim = Range<double>(linkedTrim.minimumDb, linkedTrim.maximumDb);
        for (const auto& entry : linkedTrim.channels)
            next.initial.push_back({entry.index, entry.id, entry.gain});
    }
    else
        next.initial.push_back({channel, channel < 0 ? String() : session.tracks[size_t(channel)].id,
                                controlValue(channel, pan)});
    next.proposed = next.initial;
    drag = std::move(next);
}

bool Mixer::dragControlsMatch() const
{
    return drag && drag->project == session.folder && !drag->initial.empty() &&
           std::all_of(drag->initial.begin(), drag->initial.end(), [&](const auto& control) {
               if (control.channel == -1) return !drag->pan && session.master == control.value;
               if (!isPositiveAndBelow(control.channel, count())) return false;
               const auto& track = session.tracks[size_t(control.channel)];
               return track.id == control.trackId && (!drag->pan || track.panAutomation.empty()) &&
                      controlValue(control.channel, drag->pan) == control.value;
           });
}

bool Mixer::cancelControlDrag()
{
    if (!drag) return false;
    auto old = std::exchange(drag, std::nullopt);
    if (old->project == session.folder)
    {
        std::vector<MixerControlPreview> committed;
        committed.reserve(old->initial.size());
        for (const auto& control : old->initial)
        {
            const auto channel = control.channel < 0 ? -1 : channelIndex(control.trackId);
            if (control.channel < 0 || channel >= 0)
                committed.push_back({channel, control.trackId, controlValue(channel, old->pan)});
        }
        engine.previewMixerControls(committed, old->pan);
    }
    repaint();
    return true;
}

void Mixer::focusLost(Component::FocusChangeType)
{
    cancelControlDrag();
}

void Mixer::visibilityChanged()
{
    if (!isShowing()) cancelControlDrag();
}

void Mixer::changeGain(int i, float db)
{
    const auto v = gainForDb(db);
    if (i < 0)
        session.master = v;
    else
        session.tracks[(size_t)i].gain = v;
    if (onMix)
        onMix();
    repaint();
}
void Mixer::commit()
{
    if (onCommit)
        onCommit();
}
void Mixer::editGain(int index)
{
    if (editing >= -1)
        finishEntry(true);
    editing = index;
    const float gain = index < 0 ? session.master : session.tracks[(size_t)index].gain;
    entry.setBounds(layout(index).readout);
    entry.setFont(brand::mono(12.f));
    entry.setText(gain > 0 ? String(Decibels::gainToDecibels(gain), 1) : "-inf", false);
    entry.setVisible(true);
    entry.grabKeyboardFocus();
    entry.selectAll();
}
void Mixer::finishEntry(bool apply)
{
    if (editing < -1)
        return;
    const int index = editing;
    editing = -2;
    const auto value = entry.getText().trim().toLowerCase();
    entry.setVisible(false);
    if (!apply || index >= count())
        return;
    char *end = nullptr;
    const auto input = value.upToFirstOccurrenceOf("db", false, false).trim();
    const auto *raw = input.toRawUTF8();
    const float db = std::strtof(raw, &end);
    if (input == "-inf" || input == String::fromUTF8("−∞"))
        changeGain(index, floorDb);
    else if (end != raw && *end == '\0' && std::isfinite(db))
        changeGain(index, db);
    else
        return;
    commit();
}
void Mixer::mouseDown(const MouseEvent &e)
{
    cancelControlDrag();
    auto p = e.getPosition();
    const auto i = channelAt(p);
    if (i < -1)
        return;
    const auto a = layout(i);
    grabKeyboardFocus();
    const bool name = a.nameplate.contains(p), popup = e.mods.isPopupMenu();
    const bool fader = a.fader.expanded(5, 2).contains(p);
    if (i >= 0 && name && !popup && (e.mods.isShiftDown() || e.mods.isCommandDown()))
    {
        selectNames(i, e.mods);
        return;
    }
    focusChannel(i, linked(i) && (!name || popup));
    if (i == -1 && popup && name && onAddChannelEffectsMenu)
    {
        PopupMenu menu;
        onAddChannelEffectsMenu(menu, i);
        menu.showMenuAsync(PopupMenu::Options().withTargetComponent(this).withTargetScreenArea(localAreaToGlobal(a.nameplate)));
        return;
    }
    if (i >= 0 && popup && (name || fader || a.readout.contains(p)))
    {
        showChannelMenu(i, name ? a.nameplate : a.readout, name);
        return;
    }
    if (i >= 0 && onFreeze && freezeui::eligible(session.tracks[size_t(i)]) && name &&
        (a.nameplate.getWidth() < 116 ? p.x < a.nameplate.getX() + 29 : p.x >= a.nameplate.getRight() - 29))
    {
        freezeui::showMenu(*this, a.nameplate, session, i, freezeProgress, onFreeze);
        return;
    }
    if (clickRouting(e, a, i))
        return;
    if (i >= 0)
    {
        auto &t = session.tracks[(size_t)i];
        if (a.mute.contains(p) || a.solo.contains(p))
        {
            if (a.solo.contains(p) && e.mods.isAltDown() && !popup)
            {
                const auto channels = selectedChannels;
                if (auditionWouldChange(channels, &Track::solo, true, true))
                    setAudition(channels, &Track::solo, true, true);
                else
                    setAudition({}, &Track::solo, false, true);
            }
            else
            {
                const auto flag = a.mute.contains(p) ? &Track::mute : &Track::solo;
                setAudition({t.id}, flag, !(t.*flag));
            }
            return;
        }
        if (a.pan.contains(p))
        {
            if (e.mods.isPopupMenu() || !t.panAutomation.empty())
            {
                if (onAutomatePan) onAutomatePan(i);
                return;
            }
            startControlDrag(i, true);
            return;
        }
    }
    if (fader && !popup && !(linked(i) && e.getNumberOfClicks() > 1))
    {
        startControlDrag(i, false);
        drag->startDb = Decibels::gainToDecibels(controlValue(i, false), floorDb);
        if (drag->trim) drag->startDb = jlimit(floorDb, ceilingDb, drag->startDb);
        const auto centre = a.travelTop + positionForDb(drag->startDb) * (a.travelBottom - a.travelTop);
        drag->gripOffset = std::abs(e.y - centre) < 9.f ? e.y - centre : 0.f;
        mouseDrag(e);
    }
}
void Mixer::mouseDrag(const MouseEvent &e)
{
    if (!drag) return;
    if (!dragControlsMatch())
    {
        cancelControlDrag();
        return;
    }
    const auto a = layout(drag->channel);
    if (drag->pan)
    {
        const auto delta =
            (e.getDistanceFromDragStartX() - e.getDistanceFromDragStartY()) / (e.mods.isShiftDown() ? 240.f : 70.f);
        drag->proposed.front().value = jlimit(-1.f, 1.f, drag->initial.front().value + delta);
    }
    else
    {
        const auto position = jlimit(0.f, 1.f, (e.y - drag->gripOffset - a.travelTop) / (a.travelBottom - a.travelTop));
        const auto db = e.mods.isShiftDown() ? drag->startDb - e.getDistanceFromDragStartY() * .065f
                                             : dbForPosition(position);
        if (drag->trim)
        {
            const auto offset = double(db) - drag->startDb;
            const auto allowed = drag->trim->clipValue(std::abs(offset) < 1.e-5 ? 0. : offset);
            const auto gain = std::pow(10., allowed / 20.);
            for (size_t i = 0; i < drag->proposed.size(); ++i)
                drag->proposed[i].value = float(drag->initial[i].value * gain);
        }
        else
            drag->proposed.front().value = std::abs(db - drag->startDb) < 1.e-5f
                ? drag->initial.front().value : gainForDb(db);
    }
    engine.previewMixerControls(drag->proposed, drag->pan);
    repaint();
}
void Mixer::mouseUp(const MouseEvent &)
{
    if (!drag) return;
    if (!dragControlsMatch())
    {
        cancelControlDrag();
        return;
    }
    auto finished = std::exchange(drag, std::nullopt);
    bool changed = false;
    for (const auto& control : finished->proposed)
    {
        auto& value = control.channel == -1 ? session.master
            : finished->pan ? session.tracks[size_t(control.channel)].pan : session.tracks[size_t(control.channel)].gain;
        changed |= value != control.value;
        value = control.value;
    }
    if (changed)
    {
        if (onMix) onMix();
        commit();
    }
    repaint();
}
void Mixer::mouseDoubleClick(const MouseEvent &e)
{
    const auto p = e.getPosition();
    const auto i = channelAt(p);
    if (i < -1)
        return;
    auto a = layout(i);
    if (linked(i) && (a.readout.contains(p) || a.fader.expanded(5, 2).contains(p)))
    {
        showLevelTrim(captureLevelTrim());
        return;
    }
    if (a.readout.contains(p))
    {
        editGain(i);
        return;
    }
    if (i >= 0 && a.pan.contains(p))
    {
        if (!session.tracks[size_t(i)].panAutomation.empty()) return;
        session.tracks[(size_t)i].pan = 0;
        if (onMix)
            onMix();
    }
    else if (a.fader.expanded(5, 2).contains(p))
        changeGain(i, 0);
    else
        return;
    commit();
    repaint();
}
void Mixer::mouseWheelMove(const MouseEvent &e, const MouseWheelDetails &wheel)
{
    if (!scroll.isVisible())
    {
        Component::mouseWheelMove(e, wheel);
        return;
    }
    float delta = std::abs(wheel.deltaX) > std::abs(wheel.deltaY) ? wheel.deltaX : wheel.deltaY;
    scroll.setCurrentRangeStart(scroll.getCurrentRangeStart() - 2 * stripWidth() * delta);
}
bool Mixer::keyPressed(const KeyPress &key)
{
    if (key == KeyPress::escapeKey && cancelControlDrag()) return true;
    if (key.getKeyCode() == 'F' && key.getModifiers().isShiftDown() && isPositiveAndBelow(selected, count()) &&
        onFreeze && freezeui::eligible(session.tracks[size_t(selected)]))
    {
        freezeui::showMenu(*this, layout(selected).nameplate, session, selected, freezeProgress, onFreeze);
        return true;
    }
    if (selected < -1 || selected >= count() || (key != KeyPress::upKey && key != KeyPress::downKey))
        return false;
    cancelControlDrag();
    const float delta = key == KeyPress::upKey ? 1.f : -1.f;
    if (linked(selected))
    {
        if (applyLevelTrim(captureLevelTrim(), delta)) commit();
        return true;
    }
    const auto gain = selected < 0 ? session.master : session.tracks[(size_t)selected].gain;
    changeGain(selected, Decibels::gainToDecibels(gain, floorDb) + delta);
    commit();
    return true;
}
} // namespace studio
