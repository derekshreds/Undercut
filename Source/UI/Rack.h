#pragma once

#include "../Engine/Engine.h"
#include "BrandFonts.h"
#include "InstrumentStripLabels.h"
#include "Builtins.h"
#include "FreezeControls.h"
#include "LoudnessPanel.h"
#include "Theme.h"
#include <juce_dsp/juce_dsp.h>

namespace studio
{
class MasterSpectrum
{
public:
    static constexpr int bands = 92;
    static constexpr float lowHz = 30.f;
    float highHz = 20000.f;
    std::array<float, bands> levels {};

    void update(const Engine::MasterSamples* frame, double now)
    {
        const float dt = float(juce::jlimit(0., .4, now - lastTick));
        lastTick = now;
        if (frame && frame->sampleRate > 1000.)
        {
            analyse(*frame);
            lastFrame = now;
        }
        else if (now - lastFrame > .25)
            target.fill(0.f);
        for (size_t i = 0; i < levels.size(); ++i)
            levels[i] = std::max(target[i], levels[i] - dt * .95f);
    }

    float frequencyAt(float fraction) const { return lowHz * std::pow(highHz / lowHz, fraction); }
    float positionOf(float hz) const { return std::log(hz / lowHz) / std::log(highHz / lowHz); }

private:
    void analyse(const Engine::MasterSamples& frame)
    {
        constexpr int n = Engine::MasterSamples::size;
        highHz = static_cast<float>(std::min(20000., frame.sampleRate * .5));
        auto extrema = juce::FloatVectorOperations::findMinAndMax(frame.mono.data(), n);
        if (std::max(std::abs(extrema.getStart()), std::abs(extrema.getEnd())) < .00005f)
        {
            target.fill(0.f);
            return;
        }
        std::copy(frame.mono.begin(), frame.mono.end(), work.begin());
        std::fill(work.begin() + n, work.end(), 0.f);
        window.multiplyWithWindowingTable(work.data(), n);
        fft.performFrequencyOnlyForwardTransform(work.data(), true);
        auto bin = [&](float i) {
            float fraction = juce::jlimit(0.f, 1.f, i / (bands - 1));
            return std::min(float(n / 2), float(frequencyAt(fraction) * n / frame.sampleRate));
        };
        for (int i = 0; i < bands; ++i)
        {
            float middle = bin(float(i));
            int lower = int(middle);
            float peak = juce::jmap(middle - lower, work[size_t(lower)], work[size_t(std::min(lower + 1, n / 2))]);
            const int first = int(std::ceil(bin(i - .5f))), last = int(std::floor(bin(i + .5f)));
            for (int k = first; k <= last; ++k) peak = std::max(peak, work[size_t(k)]);
            float db = juce::Decibels::gainToDecibels(peak * (2.f / n), -72.f);
            target[size_t(i)] = juce::jlimit(0.f, 1.f, (db + 72.f) / 72.f);
        }
    }

    juce::dsp::FFT fft {Engine::MasterSamples::fftOrder};
    juce::dsp::WindowingFunction<float> window {Engine::MasterSamples::size, juce::dsp::WindowingFunction<float>::hann, true};
    std::array<float, Engine::MasterSamples::size * 2> work {};
    std::array<float, bands> target {};
    double lastTick = 0, lastFrame = 0;
};

class Rack final : public juce::Component, private juce::Timer
{
    using Rectangle = juce::Rectangle<int>;
    using Point = juce::Point<float>;
    using Colour = juce::Colour;
    using String = juce::String;
    using Graphics = juce::Graphics;

    inline static const Colour background{0xff15171d}, surface{0xff1c2028}, edge{0xff343841},
        white{0xfff0eff3}, secondary{0xffa5a8b7}, tertiary{0xff818697}, focus{0xffb8b1ff};

    static void word(Graphics& g, const String& text, Rectangle bounds, float height, Colour colour,
                     bool bold = false, bool mono = false, juce::Justification justification = juce::Justification::centredLeft)
    {
        g.setColour(colour);
        g.setFont(mono ? brand::mono(height) : brand::font(height, bold));
        g.drawFittedText(text, bounds, justification, 1, .86f);
    }

    class StageHeading final : public juce::Component, public juce::SettableTooltipClient
    {
    public:
        StageHeading(String title, String position)
            : caption(std::move(title)), route(std::move(position))
        {
            setTitle(caption + " / " + route);
            setTooltip(route);
        }
        void setCount(int count) { total = count; repaint(); }
        void paint(Graphics& g) override
        {
            auto r = getLocalBounds();
            auto right = r.removeFromRight(83);
            int titleWidth = juce::GlyphArrangement::getStringWidthInt(brand::font(13.3f, true), caption) + 6;
            word(g, caption, r.removeFromLeft(titleWidth), 13.3f, white, true);
            word(g, String(total), r, 10.4f, tertiary, false, true);
            word(g, route, right, 10.5f, secondary, false, false, juce::Justification::centredRight);
        }
    private:
        String caption, route;
        int total = 0;
    };

    enum class Action { automate, power, menu, remove };
    class CardControl final : public juce::Button
    {
    public:
        CardControl(Action action, const String& name) : juce::Button(name), mode(action)
        {
            setWantsKeyboardFocus(true);
            setMouseCursor(juce::MouseCursor::PointingHandCursor);
        }

        void paintButton(Graphics& g, bool hover, bool down) override
        {
            auto r = getLocalBounds().toFloat().reduced(.6f);
            const bool automated = mode == Action::automate && lanes > 0;
            const bool bypassed = mode == Action::power && getToggleState();
            const auto tint = automated ? focus : bypassed ? Colour(0xffefb589) : secondary;
            if (mode != Action::menu || hover || down)
            {
                g.setColour((automated || bypassed) ? tint.withAlpha(down ? .24f : .13f) :
                             hover ? Colour(0xff343945) : Colour(0xff292d37));
                g.fillRoundedRectangle(r, 4.f);
            }
            if (mode == Action::menu)
            {
                g.setColour(hover ? white : secondary);
                for (int j = -1; j <= 1; ++j)
                    g.fillEllipse(r.getCentreX() + 4 * j - 1.1f, r.getCentreY() - 1.1f, 2.2f, 2.2f);
            }
            else if (mode == Action::remove)
            {
                ui::icon(g, ui::Icon::trash, juce::Rectangle<float>(14.f, 14.f).withCentre(r.getCentre()),
                         hover ? Colour(0xfff6a79b) : secondary);
            }
            else
            {
                const auto glyph = mode == Action::automate ? ui::Icon::autoLine : ui::Icon::power;
                ui::icon(g, glyph, juce::Rectangle<float>(13.f, 13.f).withCentre({11.f, r.getCentreY()}), hover ? white : tint);
                String caption;
                if (mode == Action::power) caption = bypassed ? "Bypassed" : "Bypass";
                else if (lanes > 0) caption = String(lanes) + (lanes == 1 ? " lane" : " lanes");
                else caption = "Automate";
                word(g, caption, getLocalBounds().withTrimmedLeft(22).withTrimmedRight(3),
                     12.5f, hover ? white : tint, automated || bypassed);
            }
            if (hasKeyboardFocus(false))
            {
                g.setColour(focus); g.drawRoundedRectangle(r.reduced(.4f), 4.f, 1.4f);
            }
        }

        int lanes = 0;
    private:
        Action mode;
    };

    class DragHandle final : public juce::Component, public juce::SettableTooltipClient
    {
    public:
        DragHandle(Rack& owner, int source) : rack(owner), slot(source)
        {
            setMouseCursor(juce::MouseCursor::DraggingHandCursor);
            setTooltip("Drag to reorder or move between Inserts and Post FX.");
        }
        void mouseDrag(const juce::MouseEvent& event) override
        {
            if (event.mods.isLeftButtonDown() && event.getDistanceFromDragStart() >= 4)
                rack.dragEffect(slot, rack.getLocalPoint(this, event.position), false);
        }
        void mouseUp(const juce::MouseEvent& event) override
        {
            if (rack.draggedSlot == slot)
                rack.dragEffect(slot, rack.getLocalPoint(this, event.position), true);
        }
        void paint(Graphics& g) override
        {
            g.setColour(isMouseOverOrDragging() ? white : secondary);
            for (int row = -1; row <= 1; ++row)
                for (int column : {-1, 1})
                    g.fillEllipse(getWidth() * .5f + 2.f * column - 1.f,
                                  getHeight() * .5f + 4.f * row - 1.f, 2.f, 2.f);
        }
    private:
        Rack& rack;
        const int slot;
    };

    class KeyInput final : public juce::Button
    {
    public:
        KeyInput():juce::Button("Sidechain input"){setMouseCursor(juce::MouseCursor::PointingHandCursor);}
        void setSource(const String& name,Colour tint,bool connected){
            setButtonText(name);colour=tint;active=connected;repaint();
        }
        void paintButton(Graphics& g,bool hover,bool down) override{
            auto r=getLocalBounds().reduced(1);
            g.setColour((active?colour.withAlpha(.13f):Colour(0xff242831)).brighter(hover&&!down?.08f:0.f));
            g.fillRoundedRectangle(r.toFloat(),3.5f);
            auto text=r.reduced(6,0);auto port=text.removeFromLeft(15);
            const auto x=(float)port.getX()+2, y=(float)port.getCentreY();
            g.setColour(active?colour:tertiary);g.drawEllipse(x,y-5,3,3,1);g.drawLine(x+1.5f,y-2,x+1.5f,y+3,1);
            g.drawLine(x+1.5f,y+3,x+7,y+3,1);g.fillEllipse(x+6,y+1.5f,3,3);
            auto arrow=text.removeFromRight(11);
            ui::icon(g,ui::Icon::caret,arrow.toFloat().withSizeKeepingCentre(10,10),secondary);
            word(g,"Key input",text.removeFromLeft(51),11,secondary);
            word(g,getButtonText(),text,11.5f,active?colour:white,true,false,juce::Justification::centredRight);
            if(hasKeyboardFocus(false)){g.setColour(focus);g.drawRoundedRectangle(r.toFloat(),3.5f,1);}
        }
    private: Colour colour=focus;bool active=false;
    };

    class Card final : public juce::Button
    {
    public:
        Card(Rack& owner, int slotIndex, const String& name)
            : juce::Button(name), slot(slotIndex), rack(owner), grip(owner, slotIndex)
        {
            setWantsKeyboardFocus(true);
            setTitle("Open " + name); setTooltip("Open " + name);
            setMouseCursor(juce::MouseCursor::PointingHandCursor);
            addAndMakeVisible(automate); addAndMakeVisible(power); addAndMakeVisible(menu);
            addChildComponent(stageFreeze); addChildComponent(remove); addChildComponent(grip);
            stageFreeze.onClick = [this] {
                rack.showFreeze(rack.getLocalArea(&stageFreeze, stageFreeze.getLocalBounds()), slot);
            };
            if(slot!=-1 && rack.engine.acceptsSidechain(rack.index,slot)){
                addAndMakeVisible(key);
                key.setTitle("Set sidechain source for "+name);
                key.onClick = [this] {
                    if (!frozen() && rack.onKeySource)
                        rack.onKeySource(slot);
                };
                key.setTooltip("Select the dry signal that drives this device's sidechain.");
            }
            automate.setTitle("Automate " + name);
            menu.setTitle("Options for " + name);
            menu.setTooltip("Device options");
            grip.setTitle("Move " + name);
            remove.setTitle("Remove " + name);
            remove.setTooltip(remove.getTitle());
            remove.onClick = [this] { if (!frozen()) rack.queueChainEdit(slot, {}); };
            onClick = [this] {
                if (frozen())
                    manage();
                else if (rack.onOpen)
                    rack.onOpen(slot);
            };
            automate.onClick = [this] {
                if (!frozen() && rack.onAutomate)
                    rack.onAutomate(slot);
            };
            power.onClick = [this] {
                if (!frozen() && rack.onBypass)
                    rack.onBypass(slot);
            };
            menu.onClick = [this] {
                if (frozen())
                    manage();
                else if (rack.onMenu)
                    rack.onMenu(slot);
            };
            updateReadings();
        }

        void updateReadings()
        {
            const auto *channel = rack.track();
            const bool baked = frozen();
            if (!initialised || baked != shownFrozen)
            {
                shownFrozen = baked;
                const bool canFreeze =
                    channel && freezeui::eligible(*channel) && !isPostSlot(slot) && bool(rack.onFreeze);
                stageFreeze.setVisible(canFreeze);
                if (canFreeze)
                    stageFreeze.show(*channel, rack.freezeProgress, false, baked);
                stageFreeze.setTitle(baked      ? "Manage freeze through " + getButtonText()
                                     : slot < 0 ? "Freeze instrument"
                                                : "Freeze through " + getButtonText());
                stageFreeze.setTooltip(baked ? "Manage the frozen audio"
                                             : "Freeze the source and all processing through this stage.");
                setTitle((baked ? "Frozen device " : "Open ") + getButtonText());
                setTooltip(baked ? "Included in the frozen audio. Open to manage this print."
                                 : "Open " + getButtonText());
                automate.setVisible(!baked);
                power.setVisible(!baked);
                menu.setVisible(!baked);
                remove.setVisible(!baked && bool(rack.onChainEdit));
                grip.setVisible(!baked && slot != -1 && bool(rack.onChainEdit));
                if (key.getParentComponent())
                    key.setVisible(!baked);
                resized();
            }
            const auto* saved = rack.slotAt(slot);
            const bool next = saved && saved->bypass;
            const int nextLanes = saved ? rack.activeLaneCount(saved->instanceId) : 0;
            if(key.isVisible() && saved){
                const auto& source=saved->sidechainTrackId;
                if (!initialised || source!=shownKey) {
                    shownKey=source;
                    auto label=String("Internal");Colour colour=secondary;
                    if (source.isNotEmpty()){
                        label="Unavailable";
                        for(auto& t:rack.session.tracks)if(t.id==source){label=t.name;colour=t.colour;break;}
                    }
                    key.setSource(label,colour,source.isNotEmpty());
                }
            }
            if (initialised && next == bypassed && nextLanes == automate.lanes) return;
            initialised = true;
            bypassed = next; automate.lanes = nextLanes;
            auto info = "Choose an automation parameter for " + getButtonText();
            if (nextLanes > 0) info += ". " + String(nextLanes) + (nextLanes == 1 ? " enabled lane." : " enabled lanes.");
            automate.setTooltip(info); automate.setDescription(info);
            power.setTitle((bypassed ? "Enable " : "Bypass ") + getButtonText());
            power.setTooltip(power.getTitle());
            power.setToggleState(bypassed, juce::dontSendNotification);
            automate.repaint(); power.repaint(); repaint();
        }

        void resized() override
        {
            menu.setBounds(getWidth()-33, 2, 29, 27);
            remove.setBounds(getWidth() - 59, 4, 24, 23);
            grip.setBounds(3, 2, 18, 27);
            const bool lowerFreeze = stageFreeze.isVisible() && !shownFrozen && (getWidth() < 220 || remove.isVisible());
            if (!lowerFreeze)
                stageFreeze.setBounds(getWidth() - (shownFrozen ? 31 : 60), 3, 25, 24);
            if(key.isVisible())key.setBounds(9,27,getWidth()-18,21);
            auto controls = getLocalBounds().withTrimmedTop(getHeight() - 29).reduced(9, 0).withHeight(23);
            if (lowerFreeze)
            {
                stageFreeze.setBounds(controls.removeFromRight(23));
                controls.removeFromRight(3);
            }
            automate.setBounds(controls.removeFromLeft(juce::jmin(89, controls.getWidth() / 2)));
            controls.removeFromLeft(5);
            power.setBounds(controls.removeFromLeft(juce::jmin(74, controls.getWidth())));
        }

        void mouseUp(const juce::MouseEvent& event) override
        {
            if (event.mods.isPopupMenu())
            {
                if (frozen())
                    manage();
                else if (rack.onMenu)
                    rack.onMenu(slot);
                return;
            }
            juce::Button::mouseUp(event);
        }

        void paintButton(Graphics& g, bool hover, bool down) override
        {
            auto r = getLocalBounds().toFloat().reduced(.55f);
            g.setColour(shownFrozen ? freezeui::iceSurface
                                    : (down    ? Colour(0xff282c35)
                                       : hover ? Colour(0xff252932)
                                               : surface));
            g.fillRoundedRectangle(r, 5.f);
            g.setColour(hover ? edge.brighter(.15f) : edge.withAlpha(.76f)); g.drawRoundedRectangle(r, 5.f, 1.f);
            g.setFont(brand::font(16.9f, true));
            g.setColour(shownFrozen ? freezeui::ice : bypassed ? secondary : white);
            const int tools = shownFrozen ? 35 : remove.isVisible() || (stageFreeze.isVisible() && getWidth() >= 220) ? 64 : 43;
            const int textLeft = grip.isVisible() ? 23 : 10;
            g.drawText(getButtonText(), Rectangle(textLeft, 1, getWidth() - tools - textLeft, 28),
                       juce::Justification::centredLeft, true);
            if (shownFrozen)
            {
                const auto *t = rack.track();
                bool end = t && t->freeze && int(t->freeze->insertIds.size()) == slot + 1;
                word(g, end ? "Freeze ends here" : "Included in freeze", {10, 29, getWidth() - 18, 23}, 12.1f,
                     freezeui::ice, end);
            }
            if (hasKeyboardFocus(false))
            {
                g.setColour(focus); g.drawRoundedRectangle(r.reduced(.6f), 4.f, 1.4f);
            }
        }

        const int slot;
        int desiredHeight() const {return cardHeight+(key.isVisible()?24:0);}
    private:
      bool frozen() const
      {
          auto *t = rack.track();
          return t && freeze::ownsSlot(*t, slot);
      }
      void manage()
      {
          rack.showFreeze(getBounds(), slot, true);
      }
      freezeui::Button stageFreeze{true};
      bool shownFrozen = false;
      Rack &rack;
      CardControl automate{Action::automate, "Automate parameter"}, power{Action::power, "Bypass device"},
          menu{Action::menu, "Device options"}, remove{Action::remove, "Remove device"};
      DragHandle grip;
      KeyInput key;
      String shownKey;
      bool initialised = false, bypassed = false;
    };

public:
    Rack(Session& s, Engine& e) : session(s), engine(e)
    {
        setOpaque(true);
        addChildComponent(trackFreeze);
        trackFreeze.onClick = [this] { showFreeze(trackFreeze.getBounds()); };
        addChildComponent(loudness);loudness.onReset=[this]{engine.resetMasterLoudness();};
        addAndMakeVisible(viewport);
        viewport.setViewedComponent(&body, false);
        viewport.setScrollBarsShown(true, false);
        viewport.setScrollBarThickness(5);
        viewport.getVerticalScrollBar().setColour(juce::ScrollBar::thumbColourId, edge.brighter(.12f));
        body.addAndMakeVisible(instrumentHeading);
        body.addChildComponent(instrumentBuses);body.addChildComponent(sourceLink);
        body.addChildComponent(addInstrument);
        addInstrument.setTitle("Add instrument to this MIDI track");
        addInstrument.onClick = [this] { if (onAddInstrument) onAddInstrument(); };
        instrumentBuses.setTitle("Manage instrument outputs");instrumentBuses.setTooltip("Create and manage separate mixer strips for this instrument's output buses.");
        instrumentBuses.onClick=[this]{if(onInstrumentOutputs)onInstrumentOutputs(index);};
        sourceLink.setTitle("Go to source instrument strip");
        sourceLink.onClick=[this]{if(onShowInstrumentSource)onShowInstrumentSource(index);};

        instrumentHeading.setColour(juce::Label::textColourId, white);
        instrumentHeading.setFont(brand::font(13.3f, true));
        instrumentHeading.setBorderSize({});
        instrumentHeading.setText("Instrument", juce::dontSendNotification);
        body.addAndMakeVisible(insertHeading); body.addAndMakeVisible(postHeading);
        addAndMakeVisible(add); addAndMakeVisible(addPost);
        add.setTooltip("Add an effect before the fader");
        addPost.setTooltip("Add an effect after the fader");
        add.onClick = [this] { if (onAdd) onAdd(); };
        addPost.onClick = [this] { if (onAddPost) onAddPost(); };
        addAndMakeVisible(output);
        output.setTooltip("Open the master channel rack");
        output.onClick = [this] { if (onMaster) onMaster(); };
    }
    ~Rack() override { viewport.setViewedComponent(nullptr, false); }
    struct DropLocation { bool post; int before; };
    std::function<void()> onAdd, onAddPost, onAddInstrument, onMaster;
    std::function<void(int)> onOpen, onMenu, onBypass, onAutomate, onKeySource,onInstrumentOutputs,onShowInstrumentSource;
    std::function<void(int, std::optional<DropLocation>)> onChainEdit;

    FreezeCommand onFreeze;
    void setFreezeProgress(int trackIndex, double proportion)
    {
        if (freezeProgress.set(session, trackIndex, proportion))
        {
            updateFreezeHeader();
            repaint();
        }
    }

    void setTrack(int i)
    {
        ++cardRevision;
        cancelDrag();
        index = i;
        auto* selected = track();
        const String key = selected ? selected->id : "master";
        const bool changed = key != channelKey;
        channelKey = key;
        stale = selected && selected->freeze && freeze::isStale(session, index);
        updateFreezeHeader();
        int previousInsertCount = 0, previousPostCount = 0;
        for (const auto& card : cards)
        {
            if (isPostSlot(card->slot)) ++previousPostCount;
            else if (card->slot >= 0) ++previousInsertCount;
        }
        rebuild();
        if (changed) viewport.setViewPosition(0, 0);
        else if (int(slots(true).size()) == previousPostCount + 1) revealSlot(postSlot(previousPostCount));
        else if (int(slots(false).size()) == previousInsertCount + 1) revealSlot(previousInsertCount);
        repaint();
    }
    void updateMeter()
    {
        for (int ch = 0; ch < 2; ++ch) peaks[ch] = juce::jmax(peaks[ch] * .88f, engine.level(-1, ch));
        const int top = viewport.getViewPositionY(), bottom = top + viewport.getMaximumVisibleHeight();
        for (auto& card : cards)
            if (card->getBottom() >= top && card->getY() <= bottom) card->updateReadings();
        if (showSpectrum())
        {
            const bool fresh = engine.readMasterSamples(masterSamples);
            spectrum.update(fresh ? &masterSamples : nullptr, juce::Time::getMillisecondCounterHiRes() * .001);
        }
        if(loudness.isVisible())loudness.setReading(engine.masterLoudness());
        repaint(0, getHeight() - footerHeight(), getWidth(), footerHeight());
    }
    void showEffect(int slot) { revealSlot(slot); }
    String deviceName(const String& id) const
    {
        if (auto name = builtinName(id); name.isNotEmpty()) return name;
        for (const auto& p : engine.knownPlugins())
            if (p.createIdentifierString() == id) return p.name;
        // Even when a saved VST3 moved, its JUCE identifier retains the full
        // product name before the final two hexadecimal fields.
        if (id.startsWith("VST3-"))
        {
            const auto withoutUid = id.upToLastOccurrenceOf("-", false, false);
            const auto prefix = withoutUid.upToLastOccurrenceOf("-", false, false);
            const auto name = prefix.substring(5);
            const auto uid = id.fromLastOccurrenceOf("-", false, false);
            const auto pathHash = withoutUid.fromLastOccurrenceOf("-", false, false);
            if (name.isNotEmpty() && uid.isNotEmpty() && pathHash.isNotEmpty() &&
                uid.containsOnly("0123456789abcdefABCDEF") && pathHash.containsOnly("0123456789abcdefABCDEF"))
                return name;
        }
        return id;
    }

    void resized() override
    {
        trackFreeze.setBounds(getWidth() - 93, 7, 80, 27);
        loudness.setVisible(index<0);
        loudness.setBounds(12,getHeight()-footerHeight()+3,getWidth()-24,65);
        const int insertTop = getHeight() - footerHeight() - 39;
        viewport.setBounds(0, headerHeight, getWidth(), juce::jmax(1, insertTop - headerHeight));
        auto actions = Rectangle(12, insertTop + 3, getWidth() - 24, 29);
        add.setBounds(actions.removeFromLeft((actions.getWidth() - 5) / 2));
        actions.removeFromLeft(5);
        addPost.setBounds(actions);
        output.setBounds(13, getHeight() - 48, getWidth() - 26, 28);
        layoutCards();
    }
    void paint(Graphics& g) override
    {
        g.fillAll(background);
        g.setColour(edge); g.drawVerticalLine(0, 0, float(getHeight()));
        ui::icon(g, ui::Icon::settings, {14, 12, 15, 15}, focus);
        word(g, "Device rack", {36, 6, getWidth() - (trackFreeze.isVisible() ? 137 : 49), 27}, 17.f, white,
             true);
        auto* t = track();
        const auto tint = t ? t->colour : focus;
        auto strip = Rectangle(12, 40, getWidth() - 24, 50);
        g.setColour(surface); g.fillRoundedRectangle(strip.toFloat(), 5.f);
        g.setColour(tint); g.fillRoundedRectangle(12.f, 44.f, 3.f, 42.f, 1.5f);
        auto glyphBounds = juce::Rectangle<float>(17, 17).withCentre({31.f, 65.f});
        ui::icon(g, t ? t->type == "group" ? ui::Icon::mixer : (t->type == "return" || t->type=="instrumentOutput") ? ui::Icon::plug : t->type == "midi" ? ui::Icon::piano : ui::Icon::wave : ui::Icon::speaker, glyphBounds, tint);
        const auto channel = t ? String(index + 1).paddedLeft('0', 2) + (t->type=="instrumentOutput" ? " / INSTRUMENT OUT "+String(t->instrumentBus) : t->type == "group" ? " / GROUP BUS" : t->type == "return" ? " / FX RETURN" : t->type == "midi" ? " / MIDI" : " / AUDIO") : String("STEREO OUT");
        word(g, channel + (t && t->freeze ? (stale ? "  /  CHANGED" : "  /  FROZEN") : ""),
             {48, 45, getWidth() - 66, 15}, 10.2f, tint, false, true);
        word(g, t ? t->name : "Master", {47, 59, getWidth() - 61, 23}, 16.8f, white, true);
        paintFooter(g);
    }

    void paintOverChildren(Graphics& g) override
    {
        if (!drop) return;
        const auto y = getLocalPoint(&body, juce::Point<int>{0, dropLine}).y;
        if (!viewport.getBounds().contains(12, y)) return;
        g.setColour(focus);
        g.fillRect(12, y - 1, getWidth() - 28, 2);
        g.fillEllipse(9.f, float(y) - 3.f, 6.f, 6.f);
    }

private:
    void queueChainEdit(int slot, std::optional<DropLocation> where)
    {
        juce::MessageManager::callAsync([safe = SafePointer<Rack>(this), revision = cardRevision, slot, where] {
            if (safe && safe->cardRevision == revision && safe->onChainEdit)
                safe->onChainEdit(slot, where);
        });
    }

    void cancelDrag()
    {
        stopTimer();
        draggedSlot = -1;
        drop.reset();
        repaint();
    }

    void dragEffect(int slot, Point pointer, bool finish)
    {
        if (!slotAt(slot) || !onChainEdit) return;
        draggedSlot = slot;
        dragPoint = pointer;
        updateDrop();
        if (finish)
        {
            if (drop) queueChainEdit(slot, drop);
            cancelDrag();
        }
        else if (!isTimerRunning()) startTimerHz(45);
    }

    void timerCallback() override
    {
        const auto local = viewport.getLocalPoint(this, dragPoint).roundToInt();
        if (viewport.getLocalBounds().contains(local) && viewport.autoScroll(local.x, local.y, 25, 11))
            updateDrop();
    }

    void updateDrop()
    {
        drop.reset();
        const int y = body.getLocalPoint(this, dragPoint).roundToInt().y;
        if (viewport.getBounds().contains(dragPoint.roundToInt()) && y >= insertHeading.getY())
        {
            const bool post = y >= postHeading.getY();
            const auto& heading = post ? postHeading : insertHeading;
            int position = 0;
            dropLine = heading.getBottom() - 1;
            for (const auto& card : cards)
            {
                if (card->slot == -1 || isPostSlot(card->slot) != post) continue;
                if (y < card->getBounds().getCentreY()) { dropLine = card->getY() - 2; break; }
                ++position;
                dropLine = card->getBottom() + 3;
            }
            const int source = isPostSlot(draggedSlot) ? postSlotIndex(draggedSlot) : draggedSlot;
            const bool sameGap = isPostSlot(draggedSlot) == post && (position == source || position == source + 1);
            const auto* t = track();
            if (!sameGap && (post || !t || !freeze::ownsSlot(*t, position)))
                drop = DropLocation{post, position};
        }
        repaint();
    }

  freezeui::Button trackFreeze;
  freezeui::Progress freezeProgress;
  bool stale = false;
  void updateFreezeHeader()
  {
      auto *t = track();
      trackFreeze.setVisible(t && freezeui::eligible(*t) && bool(onFreeze));
      if (t && trackFreeze.isVisible())
          trackFreeze.show(*t, freezeProgress, stale);
  }
  void showFreeze(juce::Rectangle<int> anchor, int slot = -2, bool inBody = false)
  {
      if (inBody)
          anchor = getLocalArea(&body, anchor);
      freezeui::showMenu(*this, anchor, session, index, freezeProgress, onFreeze, slot);
  }
    Track* track() const
    {
        return juce::isPositiveAndBelow(index, int(session.tracks.size())) ? &session.tracks[size_t(index)] : nullptr;
    }
    const std::vector<PluginSlot>& slots(bool post) const
    {
        if (auto* t = track()) return post ? t->postFx : t->inserts;
        return post ? session.masterPostFx : session.masterInserts;
    }
    int activeLaneCount(const String& instanceId) const
    {
        if (instanceId.isEmpty()) return 0;
        const auto* t = track();
        const auto& lanes = t ? t->parameterLanes : session.masterParameterLanes;
        return int(std::count_if(lanes.begin(), lanes.end(), [&](const auto& lane) {
            return lane.enabled && lane.instanceId == instanceId;
        }));
    }
    const PluginSlot* slotAt(int slot) const
    {
        if (slot == -1) { if (auto* t = track()) return &t->instrumentPlugin; return nullptr; }
        const bool post = isPostSlot(slot);
        const auto& chain = slots(post);
        const int position = post ? postSlotIndex(slot) : slot;
        return juce::isPositiveAndBelow(position, int(chain.size())) ? &chain[size_t(position)] : nullptr;
    }
    void rebuild()
    {
        cards.clear();
        auto append = [this](int slot, const String& id) {
            auto card = std::make_unique<Card>(*this, slot, deviceName(id));
            body.addAndMakeVisible(*card); cards.push_back(std::move(card));
        };
        if (auto* t = track(); t && t->type == "midi")
        {
            const auto id = t->instrumentPlugin.identifier.isEmpty() ? t->instrument : t->instrumentPlugin.identifier;
            if (id.isNotEmpty()) append(-1, id);
        }
        for (bool post : {false, true})
        {
            const auto& chain = slots(post);
            (post ? postHeading : insertHeading).setCount(int(chain.size()));
            for (size_t i = 0; i < chain.size(); ++i)
                append(post ? postSlot(int(i)) : int(i), chain[i].identifier);
        }
        layoutCards();
    }
    void revealSlot(int encoded)
    {
        for (const auto& card : cards)
        {
            if (card->slot != encoded) continue;
            const auto visible = viewport.getViewArea();
            if (card->getY() < visible.getY())
                viewport.setViewPosition(0, card->getY());
            else if (card->getBottom() > visible.getBottom())
                viewport.setViewPosition(0, card->getBottom() - visible.getHeight() + 3);
            return;
        }
    }
    void layoutCards()
    {
        constexpr int headingHeight = 26, gap = 7;
        const bool hasInstrument = !cards.empty() && cards.front()->slot == -1;
        const auto* t=track();const bool aux=t && t->type=="instrumentOutput";
        const bool midi = t && t->type == "midi";
        const bool emptyInstrument = midi && !hasInstrument;
        const int headings=4+headingHeight*((midi||aux)?3:2)+2*gap+(aux||emptyInstrument?34:0);
        int fullHeight=headings;for(const auto& card:cards)fullHeight+=card->desiredHeight()+gap;
        const int width = juce::jmax(1, viewport.getWidth() - (fullHeight > viewport.getHeight() ? viewport.getScrollBarThickness() : 0));
        body.setSize(width, fullHeight);
        int y = 4;
        auto heading = [&](juce::Component& label)
        {
            label.setBounds(14, y, width - 28, headingHeight);
            y += headingHeight;
        };
        auto place = [&](Card& card)
        {
            card.setBounds(12, y, width - 24, card.desiredHeight());
            y += card.desiredHeight() + gap;
        };
        const bool busControls=(hasInstrument||aux) && bool(onInstrumentOutputs);
        instrumentBuses.setVisible(busControls);
        instrumentHeading.setVisible(midi || aux);sourceLink.setVisible(aux);
        addInstrument.setVisible(emptyInstrument);
        if(midi || aux)
        {
            instrumentHeading.setText(aux?"Source instrument":"Instrument",juce::dontSendNotification);
            heading(instrumentHeading);auto head=instrumentHeading.getBounds();
            if(busControls){instrumentBuses.setBounds(head.removeFromRight(84).reduced(0,1));instrumentHeading.setBounds(head);}
            if(hasInstrument)place(*cards.front());
            else if (emptyInstrument)
            {
                addInstrument.setBounds(12,y,width-24,28); y+=34;
            }
            else
            {
                const auto name=instrumentStrip::sourceName(session,*t);
                sourceLink.setButtonText(name);sourceLink.setTooltip("Show MIDI source: "+name+". Bus "+String(t->instrumentBus)+".");
                sourceLink.setBounds(12,y,width-24,28);y+=34;
            }
        }
        heading(insertHeading);
        for (auto& card : cards)
            if (card->slot >= 0) place(*card);
        y += gap;
        heading(postHeading);
        for (auto& card : cards)
            if (isPostSlot(card->slot)) place(*card);
    }
    void paintFooter(Graphics& g) const
    {
        const int top = getHeight() - footerHeight() + (index<0?71:0);
        const float left = 14.f, right = float(getWidth()) - 14.f;
        g.setColour(edge); g.drawHorizontalLine(top, 1.f, float(getWidth()));
        word(g, index<0?"Maximum true peak":"Master output", {14, top + 7, getWidth() - 28, 23}, 13.2f, white, true);
        float peak = index<0?engine.maximumMasterTruePeak():std::max(peaks[0], peaks[1]);
        auto db = juce::Decibels::gainToDecibels(peak, -72.f);
        String reading = (db<-71.9f ? String::fromUTF8("−∞") : String(db,1))+(index<0?" dBTP":" dBFS");
        word(g, reading, {14, top + 7, getWidth() - 28, 23}, 10.2f, db > -.1f ? Colour(0xfffd958c) : secondary,
             false, true, juce::Justification::centredRight);
        if (showSpectrum()) drawSpectrum(g, Rectangle(14, top + 33, getWidth() - 28, spectrumHeight - 4));
        for (int ch = 0; ch < 2; ++ch)
        {
            float y = float(top + 35 + (showSpectrum() ? spectrumHeight : 0) + ch * 10);
            word(g, ch == 0 ? "L" : "R", {14, int(y) - 5, 12, 14}, 9.f, tertiary, false, true);
            float channelDb = juce::Decibels::gainToDecibels(peaks[ch], -60.f);
            float span = right - left - 15;
            for (int j = 0; j < 33; ++j)
            {
                float ratio = (j + 1) / 33.f;
                auto colour = ratio < .80f ? Colour(0xff93d7bf) : ratio < .94f ? Colour(0xffe7cb91) : Colour(0xffed938b);
                g.setColour(channelDb >= -60.f + ratio * 60.f ? colour : Colour(0xff303540));
                g.fillRoundedRectangle(left + 15 + j * span / 33.f, y, std::max(1.f, span / 33.f - 1.45f), 4.4f, .8f);
            }
        }
        auto* device = engine.devices().getCurrentAudioDevice();
        word(g, device ? device->getName() : "Audio device offline", {15, getHeight() - 20, getWidth() - 29, 17},
             10.2f, tertiary);
    }

    bool showSpectrum() const { return getHeight() >= 535; }
    LoudnessPanel loudness;
    int footerHeight() const { return 112 + (index<0?71:0) + (showSpectrum() ? spectrumHeight : 0); }

    void drawSpectrum(Graphics& g, Rectangle bounds) const
    {
        auto glass = bounds.toFloat();
        g.setColour(Colour(0xff0f1218)); g.fillRoundedRectangle(glass, 4.f);
        auto field = glass.reduced(5.f, 3.f).withTrimmedBottom(12.f);
        const float x = field.getX(), y = field.getY(), w = field.getWidth(), h = field.getHeight() - 1;
        for (float height : {.33f, .66f, 1.f})
        {
            g.setColour(Colour(0xff292e38));
            g.drawHorizontalLine(juce::roundToInt(y + height * h), x, x + w);
        }
        for (float hz : {100.f, 1000.f, 10000.f})
        {
            if (hz >= spectrum.highHz) continue;
            const float gx = x + w * spectrum.positionOf(hz);
            g.setColour(Colour(0xff2c313c)); g.drawVerticalLine(juce::roundToInt(gx), y, y + h);
            auto label = hz == 100 ? String("100") : hz == 1000 ? String("1k") : String("10k Hz");
            word(g, label, {juce::roundToInt(gx) - 15, bounds.getBottom() - 14, 30, 12}, 9.4f,
                 tertiary, false, true, juce::Justification::centred);
        }
        if (std::none_of(spectrum.levels.begin(), spectrum.levels.end(), [](float v) { return v > .001f; }))
        {
            g.setColour(focus.withAlpha(.34f)); g.drawHorizontalLine(juce::roundToInt(y + h), x, x + w);
            return;
        }
        juce::Path trace;
        for (int i = 0; i < MasterSpectrum::bands; ++i)
        {
            float px = x + w * i / float(MasterSpectrum::bands - 1);
            float py = y + h * (1.f - spectrum.levels[size_t(i)]);
            if (i == 0) trace.startNewSubPath(px, py); else trace.lineTo(px, py);
        }
        auto fill = trace;
        fill.lineTo(x + w, y + h); fill.lineTo(x, y + h); fill.closeSubPath();
        juce::ColourGradient glow(focus.withAlpha(.32f), x, y, Colour(0xff78d5c5).withAlpha(.02f), x, y + h, false);
        g.setGradientFill(glow); g.fillPath(fill);
        juce::ColourGradient stroke(Colour(0xff80e6d2), x, y, Colour(0xffc3a2ff), x + w, y, false);
        stroke.addColour(.55, Colour(0xff88bdff));
        g.setGradientFill(stroke); g.strokePath(trace, juce::PathStrokeType(1.55f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
    }

    constexpr static int headerHeight = 95, cardHeight = 61, spectrumHeight = 61;
    Engine::MasterSamples masterSamples;
    MasterSpectrum spectrum;
    Session& session;
    Engine& engine;
    int index = 0;
    String channelKey;
    float peaks[2] {};
    std::uint64_t cardRevision = 0;
    int draggedSlot = -1, dropLine = 0;
    Point dragPoint;
    std::optional<DropLocation> drop;
    juce::Component body;
    juce::Viewport viewport;
    juce::Label instrumentHeading;
    ui::Button instrumentBuses{"Outputs..."},sourceLink{"Source",ui::Icon::piano},
        addInstrument{"Add instrument",ui::Icon::add};
    StageHeading insertHeading{"Inserts", "Before fader"}, postHeading{"Post FX", "After fader"};
    ui::Button add{"Add insert", ui::Icon::add}, addPost{"Add post FX", ui::Icon::add}, output{"Master bus", ui::Icon::speaker};
    std::vector<std::unique_ptr<Card>> cards;
};
}
