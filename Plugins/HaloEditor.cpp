#include "Halo.h"
#include "../Source/UI/BrandFonts.h"
#include <cmath>

namespace studio::halo
{
using namespace juce;
namespace
{
const Colour ink{0xff101619}, panel{0xff182026}, frame{0xff303b42}, white{0xfff1f1e9}, muted{0xff9caaaf},
    teal{0xff56dcc5}, lilac{0xffb6a2f7}, peach{0xffebb58b};
class Faders final : public LookAndFeel_V4
{
  public:
    Font getComboBoxFont(ComboBox &) override
    {
        return brand::font(13, true);
    }
    Font getLabelFont(Label &l) override
    {
        return l.isEditable() ? brand::mono(12) : brand::font(13);
    }
    void drawLinearSlider(Graphics &g, int x, int y, int w, int h, float pos, float, float,
                          Slider::SliderStyle, Slider &slider) override
    {
        const auto cy = y + h * .5f;
        g.setColour(frame.brighter(.2f));
        g.fillRoundedRectangle(float(x), cy - 1.5f, float(w), 3.f, 1.5f);
        const bool bipolar = slider.getMinimum() < 0. && slider.getMaximum() > 0.;
        const auto origin = bipolar ? float(x) + .5f * float(w) : float(x);
        if (bipolar)
        {
            g.setColour(frame.brighter(.65f));
            g.fillRect(origin - .5f, cy - 4.5f, 1.f, 9.f);
        }
        auto accent = slider.findColour(Slider::trackColourId);
        g.setColour(accent.withAlpha(.78f));
        g.fillRoundedRectangle(jmin(origin, pos), cy - 1.5f, std::abs(pos - origin), 3.f, 1.5f);
        g.setColour(ink);
        g.fillEllipse(pos - 6, cy - 6, 12.f, 12.f);
        g.setColour(accent);
        g.fillEllipse(pos - 4.3f, cy - 4.3f, 8.6f, 8.6f);
    }
};
class Editor final : public AudioProcessorEditor, private Timer
{
  public:
    explicit Editor(Processor &p) : AudioProcessorEditor(p), processor(p)
    {
        setLookAndFeel(&look);
        setOpaque(true);
        for (auto control : {preDelay, decay, halo::size, diffuse, bass, lowCross, air, highCross,
                             motion, balance, width, earlyWidth, lateWidth, earlyPan, earlyTiming, mix, ducking, duckRelease, detectorHP,
                             lateOrbitDepth, lateOrbitPhase, lateBassMono})
        {
            const auto i = size_t(control);
            auto &slider = sliders[i];
            slider.setName(controls[i].label);
            slider.setTitle(controls[i].label);
            slider.setSliderStyle(Slider::LinearHorizontal);
            slider.setTextBoxStyle(Slider::TextBoxRight, false, 79, 23);
            slider.setColour(Slider::textBoxTextColourId, white);
            slider.setColour(Slider::textBoxOutlineColourId, Colours::transparentBlack);
            slider.setColour(Slider::textBoxBackgroundColourId, ink.withAlpha(.65f));
            slider.setColour(Slider::trackColourId, i == bass || i == lowCross   ? peach
                                                    : i == air || i == highCross ? lilac
                                                    : i == ducking || i == duckRelease || i == detectorHP ? peach
                                                                                 : teal);
            if (i != detectorHP && i != lateBassMono && i != earlyTiming)
                slider.setTextValueSuffix(" " + String(controls[i].unit));
            addAndMakeVisible(slider);
            bindings[i] = std::make_unique<AudioProcessorValueTreeState::SliderAttachment>(
                p.state, controls[i].id, slider);
        }
        sliders[preDelay].setTitle("Manual pre-delay");
        sliders[preDelay].setTooltip("Manual pre-delay in milliseconds. Also used when the host does not supply tempo.");
        sliders[earlyPan].setTooltip("Move the early reflections left or right within the stereo field.");
        sliders[earlyPan].setDoubleClickReturnValue(true, 0.);
        sliders[earlyWidth].setTooltip("Set how wide the early reflections are before Early reflection pan. Double-click for 100%.");
        sliders[earlyWidth].setDoubleClickReturnValue(true, 100.);
        sliders[earlyTiming].setTooltip("Delay the early reflections in one speaker. Positive delays Right and negative delays Left. Pre-delay and the late tail keep their timing.");
        sliders[earlyTiming].setDoubleClickReturnValue(true, 0.);
        sliders[lateWidth].setTooltip("Set the stereo width of the late tail. Double-click for 100%.");
        sliders[lateWidth].setDoubleClickReturnValue(true, 100.);
        sliders[ducking].setTooltip("Reduce the wet signal while the selected duck source is active.");
        sliders[ducking].setDoubleClickReturnValue(true, 0.);
        sliders[duckRelease].setTooltip("Time for the wet level to recover 90% after the input falls.");
        sliders[duckRelease].setDoubleClickReturnValue(true, 240.);
        sliders[detectorHP].setTooltip("Reduce how much low frequencies in the selected duck source trigger wet reduction.");
        sliders[detectorHP].setDoubleClickReturnValue(true, 0.);
        sliders[lateOrbitDepth].setTooltip("Move the late tail between the speakers while preserving its mono sum.");
        sliders[lateOrbitDepth].setDoubleClickReturnValue(true, 0.);
        sliders[lateOrbitPhase].setTooltip("Rotate the cycle. Set a second return 180 degrees apart for opposite movement.");
        sliders[lateOrbitPhase].setDoubleClickReturnValue(true, 0.);
        sliders[lateBassMono].setTooltip("Center low frequencies in the late tail. Early reflections and the mono sum stay intact.");
        sliders[lateBassMono].setDoubleClickReturnValue(true, 0.);
        for (auto control : {lateOrbitDepth, lateOrbitPhase, lateBassMono})
            sliders[control].setTextBoxStyle(Slider::TextBoxRight, false, 68, 22);
        for (int i = 0; i < int(lateOrbitPeriods.size()); ++i)
            orbitPeriod.addItem(lateOrbitPeriods[size_t(i)], i + 1);
        orbitPeriod.setTitle(controls[lateOrbitPeriod].label);
        orbitPeriod.setTooltip("Set one left and right cycle. The bar choices follow the project's time signature.");
        orbitBinding = std::make_unique<AudioProcessorValueTreeState::ComboBoxAttachment>(
            p.state, controls[lateOrbitPeriod].id, orbitPeriod);
        for (int i = 0; i < int(preDelayDivisions.size()); ++i)
            sync.addItem(preDelayDivisions[size_t(i)], i + 1);
        sync.setTitle(controls[preDelaySync].label);
        sync.setTooltip("Follow the project tempo up to 2 seconds. T is triplet and D is dotted. Free uses milliseconds.");
        syncBinding = std::make_unique<AudioProcessorValueTreeState::ComboBoxAttachment>(
            p.state, controls[preDelaySync].id, sync);
        for (int i = 0; i < int(duckSources.size()); ++i)
            source.addItem(duckSources[size_t(i)], i + 1);
        source.setTitle(controls[duckSource].label);
        source.setTooltip("Trigger ducking from the reverb input or a signal routed to its Sidechain input.");
        sourceBinding = std::make_unique<AudioProcessorValueTreeState::ComboBoxAttachment>(
            p.state, controls[duckSource].id, source);
        for (int i=0;i<int(duckTargets.size());++i)
            targetMenu.addItem(duckTargets[size_t(i)],i+1);
        targetMenu.setTitle(controls[duckTarget].label);
        targetMenu.setTooltip("Choose the whole reverb or the late tail for ducking. Late tail keeps the early reflection cues audible.");
        targetBinding = std::make_unique<AudioProcessorValueTreeState::ComboBoxAttachment>(
            p.state, controls[duckTarget].id, targetMenu);
        for (int i = 0; i < p.getNumPrograms(); ++i)
            programs.addItem(p.getProgramName(i), i + 1);
        programs.setTitle("Factory space");
        programs.onChange = [this] { processor.setCurrentProgram(programs.getSelectedId() - 1); };
        for (auto *combo : {&sync, &source, &targetMenu, &programs, &orbitPeriod})
        {
            combo->setColour(ComboBox::backgroundColourId, panel);
            combo->setColour(ComboBox::outlineColourId, frame);
            combo->setColour(ComboBox::textColourId, white);
            addAndMakeVisible(*combo);
        }
        setResizable(true, true);
        setResizeLimits(680, 465 + orbitReserve, 1280, 900 + orbitReserve);
        setSize(792, 518 + orbitReserve);
        timerCallback();
        startTimerHz(16);
    }
    int getControlParameterIndex(Component& control) override
    {
        if (&control == &targetMenu || targetMenu.isParentOf(&control))
            return processor.state.getParameter(controls[duckTarget].id)->getParameterIndex();
        for (const auto id : {earlyWidth, earlyTiming})
            if (&control == &sliders[id] || sliders[id].isParentOf(&control))
                return processor.state.getParameter(controls[id].id)->getParameterIndex();
        for (auto id : lateFieldControls)
        {
            auto* component = id == lateOrbitPeriod ? static_cast<Component*>(&orbitPeriod)
                                                   : static_cast<Component*>(&sliders[id]);
            if (&control == component || component->isParentOf(&control))
                return processor.state.getParameter(controls[id].id)->getParameterIndex();
        }
        return -1;
    }
    ~Editor() override
    {
        stopTimer();
        endDrag();
        setLookAndFeel(nullptr);
    }
    void resized() override
    {
        sync.setBounds(192, 29, 96, 25);
        programs.setBounds(getWidth() - 228, 19, 202, 32);
        const int body = jmax(465, getHeight() - orbitReserve);
        chart = getLocalBounds().reduced(24, 0).withY(76).withHeight(jlimit(134, 310, (body - 72) / 2 - 54));
        const int top = chart.getBottom() + 16, gap = 14, column = (getWidth() - 48 - 3 * gap) / 4;
        for (int c = 0; c < 4; ++c)
        {
            sections[c] = {24 + c * (column + gap), top, column, body - top - 18};
            const auto row = rowHeight(c);
            for (int i = 0; i < sliderRows(c); ++i)
                sliders[order[c][i]].setBounds(sections[c].getX(), top + 27 + i * row + 13, column,
                                               jmax(18, row - 16));
        }
        const auto dynamics = sections[3];
        const auto dynamicsRow = rowHeight(3);
        auto selection = Rectangle<int>{dynamics.getX(),top + 40 + sliderRows(3)*dynamicsRow,
                                        dynamics.getWidth(),jlimit(18,23,dynamicsRow-16)};
        source.setBounds(selection.removeFromLeft((selection.getWidth()-6)/2));
        selection.removeFromLeft(6);
        targetMenu.setBounds(selection);
        reductionMeter = dynamics.withTrimmedTop(28 + (sliderRows(3) + 1) * dynamicsRow);
        orbitStrip = {24, body - 8, getWidth() - 48, 48};
        auto row = orbitStrip.reduced(10, 4).withTrimmedLeft(90);
        for (size_t i = 0; i < orbitLabels.size(); ++i)
        {
            auto cell = row.removeFromLeft(row.getWidth() / int(orbitLabels.size() - i)).reduced(8, 0);
            orbitLabels[i] = cell.removeFromTop(16);
            const auto control = lateFieldControls[i];
            if (control == lateOrbitPeriod) orbitPeriod.setBounds(cell);
            else sliders[control].setBounds(cell);
        }
    }
    void paint(Graphics &g) override
    {
        g.fillAll(ink);
        g.setFont(brand::font(29, true));
        g.setColour(white);
        g.drawText("Halo", 24, 9, 160, 36, Justification::centredLeft);
        g.setFont(brand::font(13));
        g.setColour(muted);
        g.drawText("Stereo algorithmic reverb", 25, 45, 260, 19, Justification::centredLeft);
        g.setFont(brand::font(11.8f));
        g.drawText(controls[preDelaySync].label, sync.getX(), sync.getY() - 19, sync.getWidth(), 16,
                   Justification::centredLeft);
        const float meterX = float(getWidth() - 376);
        g.setFont(brand::mono(10));
        g.setColour(muted);
        g.drawText("WET", int(meterX), 18, 36, 21, Justification::centredLeft);
        for (int c = 0; c < 2; ++c)
        {
            float y = 24 + 8 * c;
            g.setColour(frame);
            g.fillRoundedRectangle(meterX + 34, y, 89, 4, 2);
            auto level =
                jlimit(0.f, 1.f, (Decibels::gainToDecibels(processor.wetLevel(c), -60.f) + 60.f) / 60.f);
            g.setColour(teal);
            g.fillRoundedRectangle(meterX + 34, y, 89 * level, 4, 2);
        }
        auto box = chart.toFloat();
        g.setColour(panel);
        g.fillRoundedRectangle(box, 9);
        g.setFont(brand::font(12, true));
        g.setColour(white);
        g.drawText("Target decay", chart.getX() + 15, chart.getY() + 8, 144, 19,
                   Justification::centredLeft);
        if (processor.value(preDelaySync) >= 1.f)
        {
            const auto synced = processor.syncedPreDelaySeconds();
            const auto label = synced > 0. ? String(synced * 1000., 1) + " ms synced"
                                          : String(processor.value(preDelay), 1) + " ms fallback";
            g.setFont(brand::mono(10.5f));
            g.setColour(synced > 0. ? teal : muted);
            g.drawText(label, chart.getX() + 112, chart.getY() + 8, 125, 19, Justification::centredLeft);
        }
        const Colour colours[]{peach, teal, lilac};
        const char *legend[]{"Bass", "Mid", "Treble"};
        const auto times = decayTimes();
        for (int i = 0; i < 3; ++i)
        {
            int x = chart.getRight() - 303 + i * 99;
            g.setColour(colours[i]);
            g.fillEllipse(float(x), box.getY() + 15, 6, 6);
            g.setFont(brand::font(11));
            g.setColour(muted);
            g.drawText(String(legend[i]) + "  " + String(times[i], 2) + " s", x + 10, chart.getY() + 8, 88,
                       20, Justification::centredLeft);
        }
        const auto field = plotArea();
        g.setFont(brand::mono(10));
        for (int i = 0; i <= 3; ++i)
        {
            float y = field.getY() + i * field.getHeight() / 3;
            g.setColour(frame);
            g.drawHorizontalLine(roundToInt(y), field.getX(), field.getRight());
            g.setColour(muted);
            g.drawText(i == 0 ? "0" : String(-20 * i), chart.getX() + 5, roundToInt(y) - 8, 29, 16,
                       Justification::centredRight);
        }
        const float delay = delaySeconds();
        float extent = axisSeconds();
        auto xAt = [&](float t) { return field.getX() + t / extent * field.getWidth(); };
        for (int i = 0; i <= 4; ++i)
        {
            float t = extent * i * .25f, x = xAt(t);
            g.setColour(frame.withAlpha(.6f));
            g.drawVerticalLine(roundToInt(x), field.getY(), field.getBottom());
            g.setColour(muted);
            g.drawText(String(t, t < 1 ? 2 : 1) + " s", roundToInt(x) - 20,
                       roundToInt(field.getBottom()) + 5, 40, 15, Justification::centred);
        }
        for (int i = 0; i < 3; ++i)
        {
            Path path;
            path.startNewSubPath(xAt(delay), field.getY());
            path.lineTo(xAt(delay + times[i]), field.getBottom());
            if (i == 1)
            {
                auto fill = path;
                fill.lineTo(xAt(delay), field.getBottom());
                fill.closeSubPath();
                ColourGradient grad(teal.withAlpha(.15f), 0, field.getY(), teal.withAlpha(.01f), 0,
                                    field.getBottom(), false);
                g.setGradientFill(grad);
                g.fillPath(fill);
            }
            g.setColour(colours[i]);
            Graphics::ScopedSaveState clip(g);
            g.reduceClipRegion(field.expanded(4).toNearestInt());
            g.strokePath(path, PathStrokeType(i == drag ? 2.6f : 1.7f));
            auto grip = handle(i);
            g.setColour(ink);
            g.fillEllipse(grip.x - 5, grip.y - 5, 10, 10);
            g.setColour(colours[i]);
            g.drawEllipse(grip.x - 4, grip.y - 4, 8, 8, 1.8f);
        }
        const char *groups[]{"Space", "Decay color", "Stereo field", "Wet dynamics"};
        for (int c = 0; c < 4; ++c)
        {
            auto s = sections[c];
            g.setColour(white);
            g.setFont(brand::font(15, true));
            g.drawText(groups[c], s.withHeight(22), Justification::centredLeft);
            const auto row = rowHeight(c);
            for (int j = 0; j < sliderRows(c); ++j)
            {
                g.setColour(muted);
                g.setFont(brand::font(11.8f));
                const auto control = order[c][j];
                g.drawText(control == preDelay ? "Manual pre-delay" : controls[control].label,
                           s.getX(), s.getY() + 26 + j * row, s.getWidth(), 17,
                           Justification::centredLeft);
            }
        }
        g.setColour(muted);
        g.setFont(brand::font(11.8f));
        g.drawText(controls[duckSource].label, source.getX(), source.getY() - 16, source.getWidth(), 17,
                   Justification::centredLeft);
        g.drawText(controls[duckTarget].label, targetMenu.getX(), targetMenu.getY()-16,targetMenu.getWidth(),17,
                   Justification::centredLeft);
        auto meter = reductionMeter;
        const auto reduction = processor.duckReductionDb();
        const auto active = processor.value(ducking) > 0.f || reduction > .05f;
        const auto noKey = processor.value(duckSource) >= .5f && !processor.externalKeyAvailable() && reduction <= .05f;
        const auto status = noKey ? String("No key") : active ? String(reduction, 1) + " dB" : String("Off");
        auto title = meter.removeFromTop(20);
        g.setColour(muted);
        g.setFont(brand::font(11.5f));
        g.drawFittedText(processor.value(duckTarget)>=.5f ? "Tail reduction" : "Wet reduction",
                         title.removeFromLeft(title.getWidth()-58),Justification::centredLeft,1);
        g.setColour(active && !noKey ? peach : muted);
        g.setFont(brand::mono(10.5f));
        g.drawFittedText(status, title, Justification::centredRight, 1);
        auto strip = meter.removeFromTop(5).toFloat();
        g.setColour(frame);
        g.fillRoundedRectangle(strip, 2.5f);
        g.setColour(peach);
        g.fillRoundedRectangle(strip.withWidth(strip.getWidth() * jlimit(0.f, 1.f, reduction / 24.f)), 2.5f);

        g.setColour(panel);
        g.fillRoundedRectangle(orbitStrip.toFloat(), 7.f);
        g.setColour(white);
        g.setFont(brand::font(13.f, true));
        g.drawText("Late field", orbitStrip.reduced(10, 0).withWidth(84), Justification::centredLeft);
        g.setColour(muted);
        g.setFont(brand::font(11.8f));
        constexpr std::array<const char*, 4> titles{"Orbit depth", "Period", "Phase", "Bass mono"};
        for (size_t i = 0; i < titles.size(); ++i)
            g.drawText(titles[i], orbitLabels[i], Justification::centredLeft);
    }

    void mouseMove(const MouseEvent &event) override
    {
        setMouseCursor(hitHandle(event.position) >= 0 ? MouseCursor::LeftRightResizeCursor
                                                      : MouseCursor::NormalCursor);
    }
    void mouseDown(const MouseEvent &event) override
    {
        int target = hitHandle(event.position);
        if (target < 0 || !event.mods.isLeftButtonDown())
            return;
        endDrag();
        dragExtent = axisSeconds();
        drag = target;
        beginSeconds = decayTimes()[drag];
        processor.state.getParameter(controls[targets[drag]].id)->beginChangeGesture();
    }
    void mouseDrag(const MouseEvent &event) override
    {
        if (drag < 0)
            return;
        const float change =
            float(event.getDistanceFromDragStartX()) * dragExtent / (gripY[drag] * plotArea().getWidth());
        float seconds = beginSeconds + change * (event.mods.isShiftDown() ? .15f : 1.f);
        Control target = targets[drag];
        float value = target == decay ? seconds : seconds / processor.value(decay);
        auto *parameter = processor.state.getParameter(controls[target].id);
        parameter->setValueNotifyingHost(
            parameter->convertTo0to1(jlimit(controls[target].low, controls[target].high, value)));
        repaint(chart);
    }
    void mouseUp(const MouseEvent &) override
    {
        endDrag();
    }

  private:
    int rowHeight(int section) const
    {
        return (sections[section].getHeight() - 24) / sectionRows[section];
    }
    float delaySeconds() const
    {
        const auto synced = processor.syncedPreDelaySeconds();
        return synced > 0. ? float(synced) : .001f * processor.value(preDelay);
    }
    std::array<float, 3> decayTimes() const
    {
        return {processor.value(decay) * processor.value(bass), processor.value(decay),
                processor.value(decay) * processor.value(air)};
    }
    float axisSeconds() const
    {
        auto v = decayTimes();
        return drag >= 0 ? dragExtent : delaySeconds() + 1.15f * std::max({v[0], v[1], v[2]});
    }
    Rectangle<float> plotArea() const
    {
        return chart.toFloat()
            .withTrimmedLeft(43)
            .withTrimmedRight(17)
            .withTrimmedTop(39)
            .withTrimmedBottom(25);
    }
    Point<float> handle(int i) const
    {
        auto field = plotArea();
        float t = delaySeconds() + gripY[i] * decayTimes()[i];
        return {field.getX() + field.getWidth() * t / axisSeconds(),
                field.getY() + field.getHeight() * gripY[i]};
    }
    int hitHandle(Point<float> pos) const
    {
        for (int i = 0; i < 3; ++i)
            if (handle(i).getDistanceFrom(pos) <= 10.f)
                return i;
        return -1;
    }
    void endDrag()
    {
        if (drag < 0)
            return;
        processor.state.getParameter(controls[targets[drag]].id)->endChangeGesture();
        drag = -1;
        repaint(chart);
    }
    void timerCallback() override
    {
        programs.setSelectedId(processor.getCurrentProgram() + 1, dontSendNotification);
        const bool stereo = processor.getMainBusNumOutputChannels() > 1;
        sliders[earlyWidth].setEnabled(stereo);
        sliders[earlyTiming].setEnabled(stereo);
        orbitPeriod.setEnabled(stereo);
        sliders[lateOrbitDepth].setEnabled(stereo);
        sliders[lateOrbitPhase].setEnabled(stereo);
        sliders[lateBassMono].setEnabled(stereo);
        repaint(getWidth() - 376, 16, 133, 32);
        repaint(reductionMeter);
        std::array<float, 6> next{processor.value(preDelay), processor.value(decay), processor.value(bass),
                                  processor.value(air), processor.value(preDelaySync),
                                  float(processor.syncedPreDelaySeconds())};
        if (next != previous)
        {
            previous = next;
            repaint(chart);
        }
    }
    static constexpr float gripY[]{.56f, .74f, .89f};
    static constexpr Control targets[]{bass, decay, air};
    int drag = -1;
    float dragExtent = 1, beginSeconds = 1;
    Processor &processor;
    Faders look;
    ComboBox programs, sync, source, targetMenu, orbitPeriod;
    TooltipWindow help{this};
    std::array<Slider, count> sliders;
    std::array<std::unique_ptr<AudioProcessorValueTreeState::SliderAttachment>, count> bindings;
    std::unique_ptr<AudioProcessorValueTreeState::ComboBoxAttachment> syncBinding, sourceBinding, targetBinding,
        orbitBinding;
    Rectangle<int> chart, reductionMeter, orbitStrip;
    static constexpr std::array<Control, 4> lateFieldControls{lateOrbitDepth, lateOrbitPeriod, lateOrbitPhase, lateBassMono};
    std::array<Rectangle<int>, lateFieldControls.size()> orbitLabels{};
    std::array<Rectangle<int>, 4> sections{};
    std::array<float, 6> previous{};
    static constexpr int sectionRows[]{5, 4, 6, 6};
    static constexpr int sliderRows(int section) { return section == 3 ? sectionRows[section] - 2 : sectionRows[section]; }
    static constexpr int orbitReserve = 58;
    static constexpr int order[4][6]{{preDelay, earlyTiming, decay, halo::size, diffuse},
                                     {bass, lowCross, air, highCross},
                                     {motion, balance, width, earlyWidth, earlyPan, lateWidth},
                                     {mix, ducking, duckRelease, detectorHP}};
};
} // namespace
AudioProcessorEditor *Processor::createEditor()
{
    return new Editor(*this);
}
} // namespace studio::halo
