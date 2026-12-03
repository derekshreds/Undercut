#include "../Source/UI/BrandFonts.h"
#include "ParametricEQ.h"
#include "SpectralGainDisplay.h"
#include "SpectralGraphEditing.h"
#include "SpectralWorkbench.h"
#include <algorithm>
#include <cmath>
#include <complex>

namespace studio::spectral
{
namespace
{
using namespace juce;
const Colour shell(0xff14171e), paper(0xfff1f2f6), grey(0xffabb1c1), rule(0xff353c49), panel(0xff1c2029),
    ice(0xffcbd9f8);
const std::array<Colour, 8> pigments{Colour(0xfff89779), Colour(0xffffbd67), Colour(0xffc9d970),
                                     Colour(0xff6ce0ba), Colour(0xff76dae9), Colour(0xff929ffc),
                                     Colour(0xffca9eef), Colour(0xfff49dbb)};

Colour bandColour(int i)
{
    return pigments[size_t(i) % pigments.size()];
}

void drawLabel(Graphics &g, String s, Rectangle<int> r, Font font, Colour colour,
               Justification justify = Justification::centredLeft)
{
    g.setFont(font);
    g.setColour(colour);
    g.drawText(s, r, justify, true);
}

String frequency(float hz, bool unit)
{
    if (hz >= 1000.f)
        return String(hz / 1000.f, hz >= 10000 ? 1 : 2) + (unit ? " kHz" : "k");
    return String(roundToInt(hz)) + (unit ? " Hz" : "");
}

const std::array<Colour, 3> traceColours{Colour(0xff9bb4de), Colour(0xff71e4cb), Colour(0xfff4b67f)};

class TraceSwitch final : public Button
{
  public:
    TraceSwitch(const String &label, Colour c) : Button(label), colour(c)
    {
        setClickingTogglesState(true);
        setMouseCursor(MouseCursor::PointingHandCursor);
    }
    void paintButton(Graphics &g, bool hover, bool down) override
    {
        const bool on = getToggleState();
        auto r = getLocalBounds().toFloat().reduced(.5f, 1.f);
        g.setColour(on ? panel.interpolatedWith(colour, .11f) : (hover || down ? panel.brighter(.1f) : shell));
        g.fillRoundedRectangle(r, 4.f);
        g.setColour(on ? colour.withAlpha(.43f) : rule);
        g.drawRoundedRectangle(r, 4.f, 1.f);
        auto text = getLocalBounds().reduced(8, 0);
        auto dash = text.removeFromLeft(11).toFloat();
        g.setColour(on ? colour : grey.withAlpha(.45f));
        g.drawLine(dash.getX(), dash.getCentreY(), dash.getRight() - 2, dash.getCentreY(), 2.f);
        drawLabel(g, getName(), text.withTrimmedLeft(3), brand::font(12.f, true), on ? paper : grey,
                  Justification::centred);
    }

  private:
    Colour colour;
};

class BandTab final : public Button
{
  public:
    explicit BandTab(int index) : Button("Band " + String(index + 1)), number(index)
    {
        setTitle(getName());
        setTooltip("Select " + getName().toLowerCase());
        setMouseCursor(MouseCursor::PointingHandCursor);
    }
    Band settings;
    bool current = false, partOfSelection = false, vacant = false;
    void paintButton(Graphics &g, bool hover, bool down) override
    {
        const auto c = bandColour(number);
        auto box = getLocalBounds().toFloat().reduced(.5f, 0.f);
        g.setColour(current ? panel.interpolatedWith(c, .13f) : (hover || down ? panel.brighter(.08f) : panel));
        g.fillRoundedRectangle(box, 4);
        g.setColour(partOfSelection ? c.withAlpha(current ? .90f : .65f) : rule);
        g.drawRoundedRectangle(box.reduced(.5f), 4, 1);
        auto area = getLocalBounds().reduced(getWidth() < 86 ? 4 : 7, 0);
        auto width = area.removeFromLeft(getWidth() < 82 ? 10 : 16);
        g.setColour(c.withAlpha(settings.enabled ? .88f : .42f));
        if (settings.enabled)
            g.fillEllipse(width.getCentreX() - 3.1f, width.getCentreY() - 3.1f, 6.2f, 6.2f);
        else
            g.drawEllipse(width.getCentreX() - 3.1f, width.getCentreY() - 3.1f, 6.2f, 6.2f, 1.25f);
        drawLabel(g, String(number + 1), area.removeFromLeft(number >= 9 ? 17 : 11), brand::mono(12.f),
                  current ? paper : grey);
        drawLabel(g, vacant ? String::fromUTF8("—") : frequency(settings.hz, false), area, brand::mono(11.f),
                  settings.enabled ? c : grey, Justification::centredRight);
    }

  private:
    int number;
};

class ResponseGraphAccess final : public juce::Component
{
  public:
    ResponseGraphAccess()
    {
        setTitle("EQ response graph");
        setWantsKeyboardFocus(true);
        setInterceptsMouseClicks(false, false);
    }
    std::unique_ptr<juce::AccessibilityHandler> createAccessibilityHandler() override
    {
        return std::make_unique<juce::AccessibilityHandler>(*this, juce::AccessibilityRole::group);
    }
};

class Surface final : public LookAndFeel_V4
{
  public:
    Surface()
    {
        setColour(ComboBox::backgroundColourId, Colour(0xff252b36));
        setColour(ComboBox::outlineColourId, rule);
        setColour(ComboBox::textColourId, paper);
        setColour(PopupMenu::backgroundColourId, panel);
        setColour(PopupMenu::textColourId, paper);
        setColour(PopupMenu::highlightedBackgroundColourId, Colour(0xff414a60));
        setColour(ToggleButton::textColourId, paper);
        setColour(ToggleButton::tickColourId, pigments[3]);
        setColour(ToggleButton::tickDisabledColourId, grey);
    }
    Font getComboBoxFont(ComboBox &) override
    {
        return brand::font(14.f, true);
    }
    Label *createSliderTextBox(Slider &s) override
    {
        auto *l = LookAndFeel_V4::createSliderTextBox(s);
        l->setFont(brand::mono(12.5f));
        l->setBorderSize({});
        l->setColour(Label::textWhenEditingColourId, paper);
        return l;
    }
    void drawRotarySlider(Graphics &g, int x, int y, int w, int h, float position, float start, float end,
                          Slider &slider) override
    {
        const Point<float> ctr(float(x) + .5f * w, float(y) + .5f * h);
        const float r = jmin(float(w), float(h)) * .4f;
        const auto col = slider.findColour(Slider::rotarySliderFillColourId)
                             .withMultipliedAlpha(slider.isEnabled() ? 1.f : .35f);
        const auto angle = start + position * (end - start);
        Path track, signal;
        track.addCentredArc(ctr.x, ctr.y, r, r, 0, start, end, true);
        signal.addCentredArc(ctr.x, ctr.y, r, r, 0, start, angle, true);
        const PathStrokeType stroke(2.3f, PathStrokeType::curved, PathStrokeType::rounded);
        g.setColour(rule.brighter(.14f));
        g.strokePath(track, stroke);
        g.setColour(col);
        g.strokePath(signal, stroke);
        const auto body = Rectangle<float>(2 * (r - 4), 2 * (r - 4)).withCentre(ctr);
        g.setGradientFill(ColourGradient(Colour(0xff414857), ctr.x - r, ctr.y - r, Colour(0xff252a34),
                                         ctr.x + r, ctr.y + r, false));
        g.fillEllipse(body);
        g.setColour(col);
        g.drawLine({ctr.getPointOnCircumference(r * .3f, angle), ctr.getPointOnCircumference(r * .65f, angle)},
                   2.f);
    }
};

class Knob final : public Component
{
  public:
    explicit Knob(String title) : name(std::move(title))
    {
        addAndMakeVisible(slider);
        slider.setName(name);
        slider.setTitle(name);
        slider.setTooltip("Drag to change " + name.toLowerCase() + ", or enter a value below");
        slider.setSliderStyle(Slider::RotaryHorizontalVerticalDrag);
        slider.setTextBoxStyle(Slider::TextBoxBelow, false, 88, 20);
        slider.setRotaryParameters(MathConstants<float>::pi * 1.22f, MathConstants<float>::pi * 2.78f, true);
        slider.setColour(Slider::textBoxOutlineColourId, Colours::transparentBlack);
        slider.setColour(Slider::textBoxBackgroundColourId, Colours::transparentBlack);
        slider.setColour(Slider::textBoxTextColourId, paper);
    }
    void resized() override
    {
        slider.setBounds(getLocalBounds().withTrimmedTop(17));
    }
    void paint(Graphics &g) override
    {
        drawLabel(g, name, getLocalBounds().withHeight(18), brand::font(13.f, true), grey,
                  Justification::centred);
    }
    Slider slider;

  private:
    String name;
};

class Editor final : public AudioProcessorEditor, private Timer, public TooltipClient
{
  public:
    explicit Editor(Processor &p) : AudioProcessorEditor(p), eq(p)
    {
        setLookAndFeel(&style);
        setOpaque(true);
        setWantsKeyboardFocus(true);
        for (auto *c : std::initializer_list<Component *>{
                 &type,         &placement,      &source,      &preset,    &phaseModeBox, &resolutionBox,
                 &enabled,      &dynamic,        &preTrace,    &postTrace, &keyTrace,     &freeze,
                 &componentBox, &findButton,     &monitorBox,  &rangeBox,  &filterPage,   &dynamicsPage,
                 &hz,           &gain,           &width,       &trim,      &threshold,    &amount,
                 &attack,       &release,        &selectivity, &engineBox, &bandModeBox,  &referenceBox,
                 &delayLabel,   &frequencyStatus})
            addAndMakeVisible(c);
        type.addItemList(shapeNames(), 1);
        type.setTitle("Filter shape");
        enabled.setButtonText("Band active");
        placement.addItemList(placementNames(), 1);
        placement.setTitle("Band placement");
        placement.setTooltip("Process this stereo component. In mono, Stereo, Left and Mid process the input.");
        source.addItemList({"Internal", "External"}, 1);
        source.setTitle("Dynamics detector source");
        source.setTooltip(
            "Internal follows the selected component. External listens to the routed auxiliary key.");
        engineBox.setTitle("Per-frequency engine");
        engineBox.addItemList({"Spectral engine off", "Spectral engine on"}, 1);
        engineBox.setTooltip("Enable frequency-selective dynamics for the plug-in. The engine adds a fixed, "
                             "host-compensated delay even when all per-frequency bands are idle.");
        engineAttachment = std::make_unique<AudioProcessorValueTreeState::ComboBoxAttachment>(
            eq.parameters, "frequencyProcessing", engineBox);
        delayLabel.setTitle("Plug-in processing delay");
        delayLabel.setFont(brand::mono(10.5f));
        delayLabel.setColour(Label::textColourId, grey);
        delayLabel.setJustificationType(Justification::centred);
        delayLabel.setBorderSize({});
        bandModeBox.setTitle("Band dynamics mode");
        bandModeBox.addItemList({"Broadband", "Per frequency"}, 1);
        bandModeBox.setTooltip("Broadband moves one gain for the entire band. Per frequency follows individual "
                               "spectral components and enables the spectral engine.");
        referenceBox.setTitle("Spectral detector reference");
        referenceBox.addItemList({"Absolute", "Relative"}, 1);
        referenceBox.setTooltip("Absolute uses the bin level. Relative favours partials 3 to 15 dB above the "
                                "nearby spectrum. Threshold remains a level floor in dBFS.");
        bandModeBox.onChange = [this] {
            auto *mode = parameter("spectral");
            auto *dyn = parameter("dynamic");
            auto *global = eq.parameters.getParameter("frequencyProcessing");
            if (!mode || !dyn || !global)
                return;
            const bool perFrequency = bandModeBox.getSelectedId() == 2;
            GraphParameterChanges changes;
            changes.set(*mode, perFrequency ? 1.f : 0.f);
            if (perFrequency)
            {
                changes.set(*global, 1.f);
                changes.set(*dyn, 1.f);
            }
            changes.apply();
            refresh(true);
        };
        selectivity.slider.setTooltip(
            "Higher values isolate closer partials. Band Q sets the overall frequency region.");
        frequencyStatus.setTitle("Per-frequency gain readout");
        frequencyStatus.setDescription("Signed gain contributed by this band before the combined boost limit. "
                                       "Each frequency cell shows its strongest gain change.");
        frequencyStatus.setFont(brand::font(12.f, true));
        frequencyStatus.setJustificationType(Justification::centredRight);
        frequencyStatus.setBorderSize({});
        frequencyStatus.setInterceptsMouseClicks(false, false);
        phaseModeBox.addItemList({"Minimum phase", "Linear phase"}, 1);
        phaseModeBox.setTitle("EQ phase mode");
        phaseModeBox.setTooltip("Minimum phase supports broadband dynamics. Linear phase uses a compensated "
                                "static FIR. Per-frequency dynamics can follow either EQ phase mode.");
        resolutionBox.addItemList({"Standard resolution", "High resolution", "Maximum resolution"}, 1);
        resolutionBox.setTitle("Linear phase resolution");
        resolutionBox.setTooltip("Higher resolution preserves narrower bass curves and increases "
                                 "pre-ringing, memory use and compensated delay.");
        resolutionAttachment = std::make_unique<AudioProcessorValueTreeState::ComboBoxAttachment>(
            eq.parameters, "linearResolution", resolutionBox);
        phaseAttachment = std::make_unique<AudioProcessorValueTreeState::ComboBoxAttachment>(
            eq.parameters, "phaseMode", phaseModeBox);
        preset.setTitle("Factory preset");
        preset.setTooltip("Choose a factory sound or revert edits to the current one.");
        for (int i = 0; i < eq.getNumPrograms(); ++i)
            preset.addItem(eq.getProgramName(i), i + 1);
        preset.addSeparator();
        preset.addItem("Revert factory sound", revertPresetId);
        preset.setSelectedId(eq.getCurrentProgram() + 1, dontSendNotification);
        preset.onChange = [this] {
            const int choice = preset.getSelectedId();
            eq.setCurrentProgram(choice == revertPresetId ? eq.getCurrentProgram() : choice - 1);
            showPreset();
            select(eq.programFocus());
            showInspector(eq.band(selected).dynamic);
        };
        dynamic.setButtonText("Dynamic gain");
        dynamic.setTooltip("Apply a level-dependent gain change to this bell or shelf");
        filterPage.setButtonText("Filter");
        dynamicsPage.setButtonText("Dynamics");
        for (auto *tab : {&filterPage, &dynamicsPage})
        {
            tab->setColour(TextButton::buttonColourId, Colour(0xff222731));
            tab->setColour(TextButton::buttonOnColourId, Colour(0xff414c61));
            tab->setColour(TextButton::textColourOffId, grey);
            tab->setColour(TextButton::textColourOnId, paper);
        }
        filterPage.onClick = [this] { showInspector(false); };
        dynamicsPage.onClick = [this] { showInspector(true); };
        setupSpectrumTools();
        for (int i = 0; i < bandCount; ++i)
        {
            tabs[size_t(i)] = std::make_unique<BandTab>(i);
            auto &tab = *tabs[size_t(i)];
            tab.onClick = [this, i] { select(i); };
            addAndMakeVisible(tab);
        }
        addAndMakeVisible(bandPage);
        addAndMakeVisible(graphMenu);
        addAndMakeVisible(graphAccess);
        bandPage.setTitle("Band page");
        bandPage.setTooltip("Choose a page of eight EQ bands.");
        for (int i = 0; i < bandCount; i += bandsPerPage)
            bandPage.addItem(String(i + 1) + String::fromUTF8("–") + String(jmin(i + bandsPerPage, bandCount)),
                             i / bandsPerPage + 1);
        bandPage.setSelectedId(1, dontSendNotification);
        bandPage.onChange = [this] {
            select(jmin(bandCount - 1, page() * bandsPerPage + selected % bandsPerPage));
        };
        graphMenu.setButtonText("Bands");
        graphMenu.setTitle("Band actions");
        graphMenu.setTooltip(
            "Add, bypass, reset, remove or select bands. Shift-click or drag a box to select several.");
        graphMenu.onClick = [this] { bandMenu({}, true); };
        trimAttachment = std::make_unique<SliderAttachment>(eq.parameters, "output", trim.slider);
        trim.slider.setColour(Slider::rotarySliderFillColourId, ice);
        dbReadout(trim.slider);
        setResizable(true, false);
        setResizeLimits(720, 450, 1500, 900);
        restoreView();
        startTimerHz(28);
    }
    ~Editor() override
    {
        endDrag();
        stopTimer();
        eq.setMonitor(MonitorMode::off);
        eq.releaseAnalyser();
        eq.requestMotionBand(-1);
        setLookAndFeel(nullptr);
    }

    void resized() override
    {
        auto r = getLocalBounds().reduced(20, 0);
        auto banner = r.removeFromTop(58);
        const int presetWidth = getWidth() < 810 ? 126 : 160;
        preset.setBounds(banner.removeFromRight(presetWidth).withSizeKeepingCentre(presetWidth, 27));
        banner.removeFromRight(6);
        auto engineColumn = banner.removeFromRight(getWidth() < 810 ? 147 : 162);
        engineBox.setBounds(engineColumn.withY(6).withHeight(25));
        delayLabel.setBounds(engineColumn.withY(32).withHeight(19));
        banner.removeFromRight(6);
        auto phaseColumn = banner.removeFromRight(getWidth() < 810 ? 136 : 151);
        const bool linear = eq.linearPhaseEnabled();
        phaseModeBox.setBounds(linear ? phaseColumn.withY(4).withHeight(24)
                                      : phaseColumn.withSizeKeepingCentre(phaseColumn.getWidth(), 27));
        resolutionBox.setBounds(phaseColumn.withY(30).withHeight(24));
        auto toolsRow = r.removeFromTop(32);
        auto place = [&](Component &control, int width) {
            control.setBounds(toolsRow.removeFromLeft(width).reduced(0, 2));
            toolsRow.removeFromLeft(4);
        };
        place(preTrace, 58);
        place(postTrace, 67);
        place(keyTrace, 53);
        toolsRow.removeFromLeft(4);
        place(componentBox, 93);
        place(freeze, 65);
        toolsRow.removeFromLeft(3);
        place(findButton, 89);
        place(rangeBox, 74);
        const int monitorWidth = getWidth() < 810 ? 128 : 148;
        monitorBox.setBounds(toolsRow.removeFromRight(monitorWidth).reduced(0, 2));
        r.removeFromTop(5);
        r.removeFromBottom(12);
        auto lower = r.removeFromBottom(85);
        const bool spectralInspector = dynamicPage && values[size_t(selected)].spectral;
        const int leftWidth = spectralInspector ? jlimit(208, 245, lower.getWidth() * 31 / 100)
                                                : jlimit(165, 215, lower.getWidth() * 24 / 100);
        auto filter = lower.removeFromLeft(leftWidth).reduced(0, 3);
        const int x = filter.getX(), w = filter.getWidth() - 12;
        type.setBounds(x, filter.getY() + 14, w, 24);
        placement.setBounds(x, filter.getY() + 53, w, 24);
        bandModeBox.setBounds(x, filter.getY() + 14, w, 24);
        if (values[size_t(selected)].spectral)
        {
            const int half = (w - 4) / 2;
            source.setBounds(x, filter.getY() + 53, half, 24);
            referenceBox.setBounds(x + half + 4, filter.getY() + 53, w - half - 4, 24);
        }
        else
            source.setBounds(x, filter.getY() + 53, w, 24);
        controlBounds = lower;
        const auto layoutKnobs = [&](std::initializer_list<Knob *> list) {
            auto remaining = controlBounds;
            const int width = remaining.getWidth() / int(list.size());
            int index = 0;
            for (auto *k : list)
                k->setBounds(++index == int(list.size()) ? remaining : remaining.removeFromLeft(width));
        };
        layoutKnobs({&hz, &gain, &width, &trim});
        if (values[size_t(selected)].spectral)
            layoutKnobs({&threshold, &amount, &selectivity, &attack, &release});
        else
            layoutKnobs({&threshold, &amount, &attack, &release});
        auto tools = r.removeFromBottom(35);
        filterPage.setBounds(tools.removeFromLeft(70).reduced(0, 5));
        tools.removeFromLeft(3);
        dynamicsPage.setBounds(tools.removeFromLeft(86).reduced(0, 5));
        tools.removeFromLeft(10);
        enabled.setBounds(tools.removeFromLeft(97).reduced(0, 4));
        if (dynamicPage)
        {
            dynamic.setBounds(tools.removeFromLeft(100).reduced(0, 3));
            tools.removeFromLeft(5);
        }
        meterArea = tools.reduced(5, 4);
        frequencyStatus.setBounds(meterArea);
        auto bandRow = r.removeFromBottom(45).reduced(0, 7);
        graphMenu.setBounds(bandRow.removeFromRight(55));
        bandRow.removeFromRight(4);
        bandPage.setBounds(bandRow.removeFromRight(getWidth() < 820 ? 68 : 80));
        bandRow.removeFromRight(5);
        for (int i = 0; i < bandCount; ++i)
        {
            const int slot = i % bandsPerPage;
            const int x = bandRow.getX() + bandRow.getWidth() * slot / bandsPerPage;
            const int next = bandRow.getX() + bandRow.getWidth() * (slot + 1) / bandsPerPage;
            tabs[size_t(i)]->setBounds(x, bandRow.getY(), next - x - (slot + 1 < bandsPerPage ? 3 : 0),
                                       bandRow.getHeight());
        }
        frame = r;
        plot = frame.withTrimmedLeft(40).withTrimmedRight(39).withTrimmedTop(16).withTrimmedBottom(27);
        graphAccess.setBounds(plot);
        rebuildCurves();
        rebuildSpectrumPaths();
        rememberView();
    }

    void paint(Graphics &g) override
    {
        g.fillAll(shell);
        auto banner = getLocalBounds().withHeight(58).reduced(20, 0);
        const auto emblem = banner.removeFromLeft(46).withSizeKeepingCentre(39, 39).toFloat();
        g.setColour(Colour(0xff213435));
        g.fillRoundedRectangle(emblem, 8);
        Path icon;
        icon.startNewSubPath(emblem.getX() + 6, emblem.getCentreY() + 3);
        icon.cubicTo(emblem.getX() + 14, emblem.getCentreY() + 3, emblem.getCentreX() - 4, emblem.getY() + 7,
                     emblem.getCentreX(), emblem.getY() + 7);
        icon.cubicTo(emblem.getCentreX() + 4, emblem.getY() + 7, emblem.getCentreX() + 3,
                     emblem.getBottom() - 9, emblem.getCentreX() + 7, emblem.getBottom() - 9);
        icon.quadraticTo(emblem.getRight() - 6, emblem.getBottom() - 9, emblem.getRight() - 5,
                         emblem.getCentreY());
        g.setColour(pigments[3]);
        g.strokePath(icon, PathStrokeType(2.f, PathStrokeType::curved, PathStrokeType::rounded));
        banner.removeFromLeft(8);
        drawLabel(g, "Spectral EQ", banner.withY(6).withHeight(30), brand::font(26.f, true), paper);
        drawLabel(g, eq.linearPhaseEnabled() ? "Linear-phase mastering EQ" : "24-band dynamic equalizer",
                  banner.withY(37).withHeight(18), brand::font(13.f), grey);
        g.setColour(panel);
        g.fillRoundedRectangle(frame.toFloat(), 5.f);
        g.setColour(rule);
        g.drawRoundedRectangle(frame.toFloat().reduced(.5f), 5.f, 1);
        paintGraph(g);
        if (dynamicPage)
        {
            drawLabel(g, "Band processing", bandModeBox.getBounds().translated(0, -15).withHeight(14),
                      brand::font(11.8f), grey);
            drawLabel(g, values[size_t(selected)].spectral ? "Key" : "Detector source",
                      source.getBounds().translated(0, -15).withHeight(14), brand::font(11.8f), grey);
            if (values[size_t(selected)].spectral)
                drawLabel(g, "Detection", referenceBox.getBounds().translated(0, -15).withHeight(14),
                          brand::font(11.8f), grey);
        }
        else
        {
            drawLabel(g, "Filter shape", type.getBounds().translated(0, -15).withHeight(14), brand::font(11.8f),
                      grey);
            drawLabel(g, "Stereo placement", placement.getBounds().translated(0, -15).withHeight(14),
                      brand::font(11.8f), grey);
        }
        paintMeters(g);
        g.setColour(rule);
        g.drawVerticalLine(controlBounds.getX(), float(controlBounds.getY() + 5),
                           float(controlBounds.getBottom() - 4));
        if (!dynamicPage)
            g.drawVerticalLine(trim.getX(), float(controlBounds.getY() + 5),
                               float(controlBounds.getBottom() - 4));
    }

    int createBandAt(float frequencyHz, float gainDb, std::optional<float> externalThreshold = {},
                     Placement target = Placement::stereo, bool perFrequency = false)
    {
        if (!std::isfinite(frequencyHz) || !std::isfinite(gainDb) ||
            (externalThreshold && !std::isfinite(*externalThreshold)))
            return -1;
        endDrag();
        const auto i = graphEdits.create(jlimit(20.f, float(upperHz()), frequencyHz),
                                         jlimit(-24.f, 24.f, gainDb), externalThreshold, target, perFrequency);
        if (i < 0)
        {
            tips.displayTip(localPointToGlobal(plot.getCentre()),
                            "All bands are occupied. Remove a band to free a slot.");
            return -1;
        }
        select(i);
        if (externalThreshold)
            showInspector(true);
        return i;
    }

    String getTooltip() override
    {
        const auto pos = getMouseXYRelative().toFloat();
        if (hit(pos) >= 0)
            return "Drag to tune. Shift-click to select several bands. Scroll to change Q. Double-click to "
                   "bypass.";
        if (plot.contains(pos.toInt()))
            return "Double-click to add a bell. Drag empty space to select bands. Right-click for band "
                   "actions.";
        return {};
    }
    void mouseMove(const MouseEvent &e) override
    {
        setMouseCursor(hit(e.position) >= 0             ? MouseCursor::DraggingHandCursor
                       : plot.contains(e.getPosition()) ? MouseCursor::CrosshairCursor
                                                        : MouseCursor::NormalCursor);
    }
    void mouseDown(const MouseEvent &e) override
    {
        const int i = hit(e.position);
        if (i < 0 && !plot.contains(e.getPosition()))
            return;
        grabKeyboardFocus();
        endDrag();
        if (e.mods.isPopupMenu())
        {
            if (i >= 0)
                chooseNode(i, false);
            bandMenu(e.position);
            return;
        }
        if (!e.mods.isLeftButtonDown() || e.getNumberOfClicks() > 1)
            return;
        const bool extend = e.mods.isShiftDown() || e.mods.isCommandDown();
        dragOrigin = e.position;
        if (i >= 0)
        {
            chooseNode(i, extend);
            if (chosen.test(size_t(i)))
                graphEdits.begin(chosen);
        }
        else
        {
            lasso = true;
            lassoBase = chosen;
            lassoAdd = extend;
            lassoBounds = {};
        }
    }
    void mouseDoubleClick(const MouseEvent &e) override
    {
        if (e.mods.isAltDown() && placeMeasuredPeak(e.position))
            return;
        if (e.mods.isPopupMenu())
            return;
        const auto i = hit(e.position);
        if (i >= 0)
        {
            select(i);
            graphEdits.enable(chosen, !eq.band(i).enabled);
            refresh(true);
        }
        else if (plot.contains(e.getPosition()))
            createBandAt(float(frequencyAt(e.position.x)), dbAtY(e.position.y));
    }
    void mouseDrag(const MouseEvent &e) override
    {
        if (!e.mouseWasDraggedSinceMouseDown())
            return;
        if (lasso)
        {
            auto p = e.position;
            lassoBounds = Rectangle<float>::leftTopRightBottom(jmin(dragOrigin.x, p.x), jmin(dragOrigin.y, p.y),
                                                               jmax(dragOrigin.x, p.x), jmax(dragOrigin.y, p.y))
                              .getIntersection(plot.toFloat());
            BandSelection result = lassoAdd ? lassoBase : BandSelection{};
            for (int i = 0; i < bandCount; ++i)
                if (showHandle(i) && lassoBounds.contains(handle(i)))
                    result.set(size_t(i));
            if (result.any())
                setGroup(result, selected);
            else
            {
                chosen.reset();
                updateTabs();
            }
            repaint(frame);
            return;
        }
        if (!graphEdits.moving())
            return;
        const auto d = e.position - dragOrigin;
        const double fine = e.mods.isAltDown() ? .15 : 1.;
        graphEdits.move(d.x / jmax(1, plot.getWidth()) * std::log2(upperHz() / 20.) * fine,
                        -d.y * 2. * plotRangeDb() / jmax(1, plot.getHeight()) * fine, upperHz(), true);
        refresh();
    }
    void mouseUp(const MouseEvent &) override
    {
        if (lasso && chosen.none())
        {
            chosen = lassoBase;
            updateTabs();
        }
        endDrag();
        repaint(frame);
    }
    void mouseWheelMove(const MouseEvent &e, const MouseWheelDetails &wheel) override
    {
        const int i = hit(e.position);
        if (i < 0 || wheel.deltaY == 0.f)
            return;
        chooseNode(i, false);
        graphEdits.changeQ(chosen, double(wheel.deltaY) * (e.mods.isAltDown() ? .15 : 1.));
        refresh();
    }
    bool keyPressed(const KeyPress &k) override
    {
        auto *focus = Component::getCurrentlyFocusedComponent();
        if (focus && focus != this && focus != &graphAccess && isParentOf(focus))
            return false;
        const auto key = CharacterFunctions::toLowerCase(k.getKeyCode());
        if (k.isKeyCode(KeyPress::escapeKey))
        {
            if (lasso)
            {
                auto prior = lassoBase;
                endDrag();
                setGroup(prior, selected);
            }
            else if (graphEdits.moving())
            {
                graphEdits.finish(true);
                refresh(true);
            }
            else
                select(selected);
            return true;
        }
        if (k.getModifiers().isCommandDown())
        {
            if (key == 'a')
            {
                selectActiveBands();
                return true;
            }
            return false;
        }
        if (k.isKeyCode(KeyPress::deleteKey) || k.isKeyCode(KeyPress::backspaceKey))
        {
            removeChosen();
            return true;
        }
        if (key == 'b')
        {
            graphEdits.enable(chosen, !anyEnabled());
            refresh(true);
            return true;
        }
        if (k.isKeyCode(KeyPress::leftKey) || k.isKeyCode(KeyPress::rightKey) || k.isKeyCode(KeyPress::upKey) ||
            k.isKeyCode(KeyPress::downKey))
        {
            const auto fine = k.getModifiers().isAltDown();
            double octaves = 0., db = 0.;
            if (k.isKeyCode(KeyPress::leftKey) || k.isKeyCode(KeyPress::rightKey))
                octaves = (k.isKeyCode(KeyPress::leftKey) ? -1. : 1.) * (fine ? .1 : 1.) / 12.;
            else
                db = (k.isKeyCode(KeyPress::upKey) ? 1. : -1.) * (fine ? .1 : .5);
            graphEdits.begin(chosen);
            graphEdits.move(octaves, db, upperHz(), true);
            graphEdits.finish();
            refresh();
            return true;
        }
        return false;
    }
    void focusLost(FocusChangeType) override
    {
        endDrag();
        repaint(frame);
    }
    void visibilityChanged() override
    {
        if (!isShowing())
            endDrag();
    }

  private:
    using SliderAttachment = AudioProcessorValueTreeState::SliderAttachment;
    Processor &eq;
    Surface style;
    SpectralAnalyser analyser;
    SpectrumFrame samples;
    bool haveFrame = false, pendingAnalysis = false;
    static constexpr int revertPresetId = 1000;
    int displayedProgram = -1;
    bool displayedEdited = false;
    std::vector<float> factoryReference;
    TraceSwitch preTrace{"Input", traceColours[0]}, postTrace{"Output", traceColours[1]},
        keyTrace{"Key", traceColours[2]};
    TextButton freeze{"Freeze"}, findButton{"Find peaks"};
    ComboBox componentBox, monitorBox, rangeBox;
    bool restoringView = true;
    unsigned viewRevision = 0;
    ToggleButton enabled, dynamic;
    TextButton filterPage, dynamicsPage;
    ComboBox type, placement, source, preset, phaseModeBox, resolutionBox;
    Knob hz{"Frequency"}, gain{"Gain"}, width{"Q"}, trim{"Output trim"};
    Knob threshold{"Threshold"}, amount{"Dynamic range"}, attack{"Attack"}, release{"Release"},
        selectivity{"Selectivity"};
    ComboBox engineBox, bandModeBox, referenceBox;
    SpectralGainDisplay frequencyGain;
    Label delayLabel, frequencyStatus;
    std::unique_ptr<AudioProcessorValueTreeState::ComboBoxAttachment> engineAttachment, referenceAttachment;
    int shownDelay = -1, shownSpectralDelay = -1;
    double shownRate = 0.;
    bool lastFrequencyEngine = false;

    std::unique_ptr<SliderAttachment> hzAttachment, gainAttachment, qAttachment, trimAttachment;
    std::array<std::unique_ptr<SliderAttachment>, 5> dynamicsAttachments;
    std::unique_ptr<AudioProcessorValueTreeState::ComboBoxAttachment> shapeAttachment, placementAttachment,
        sourceAttachment, phaseAttachment, resolutionAttachment;
    std::unique_ptr<AudioProcessorValueTreeState::ButtonAttachment> enableAttachment, dynamicAttachment;
    std::array<std::unique_ptr<BandTab>, bandCount> tabs;
    std::array<Band, bandCount> values{};
    int selected = 3;
    SpectralGraphEditing graphEdits{eq};
    BandSelection chosen, lassoBase;
    Point<float> dragOrigin;
    bool lasso = false, lassoAdd = false;
    Rectangle<float> lassoBounds;
    ResponseGraphAccess graphAccess;
    ComboBox bandPage;
    TextButton graphMenu;
    float outputDb = 0;
    double rate = 48000;
    Rectangle<int> frame, plot, controlBounds, meterArea;
    std::array<float, bandCount> motion{};
    float keyLevel = -120;
    int auxChannels = 0;
    int lastTaps = -1;
    bool lastLinear = false, dynamicPage = false, split = false, midSide = false, showNominal = false;
    Path response, alternate, nominal, highlight, rangeWash;
    std::array<Path, 3> spectrumPaths;
    Path outputSpectrumFill;
    String spectrumNotice;
    uint32 noticeUntil = 0;
    TooltipWindow tips{this, 600};

    RangedAudioParameter *parameter(const char *field) const
    {
        return eq.parameters.getParameter(parameterID(selected, field));
    }
    static constexpr int bandsPerPage = 8;
    int page() const
    {
        return jmax(0, bandPage.getSelectedId() - 1);
    }
    void updateTabs()
    {
        graphAccess.setDescription(
            String(chosen.count()) +
            (chosen.count() == 1 ? " band selected. Inspector band " : " bands selected. Inspector band ") +
            String(selected + 1) +
            ". Arrows tune by a semitone or half a decibel. Alt uses smaller steps. B "
            "toggles bypass. Delete removes the selection.");
        for (int i = 0; i < bandCount; ++i)
        {
            auto &tab = *tabs[size_t(i)];
            tab.current = (i == selected && chosen.test(size_t(i)));
            tab.partOfSelection = chosen.test(size_t(i));
            tab.setVisible(i / bandsPerPage == page());
            tab.repaint();
        }
    }
    bool showHandle(int i) const
    {
        return i < legacyBandCount || values[size_t(i)].enabled || chosen.test(size_t(i)) ||
               !graphEdits.factorySettings(i);
    }
    void endDrag()
    {
        graphEdits.finish();
        lasso = false;
        lassoBounds = {};
    }
    void setGroup(BandSelection group, int primary)
    {
        if (group.none())
            group.set(size_t(selected));
        if (!group.test(size_t(primary)))
            for (int i = 0; i < bandCount; ++i)
                if (group.test(size_t(i)))
                {
                    primary = i;
                    break;
                }
        chosen = group;
        if (primary != selected)
            select(primary, true);
        else
        {
            updateTabs();
            repaint(frame);
        }
    }
    void chooseNode(int i, bool toggle)
    {
        auto group = chosen;
        if (toggle)
            group.flip(size_t(i));
        else if (!group.test(size_t(i)))
        {
            group.reset();
            group.set(size_t(i));
        }
        setGroup(group, i);
    }
    void selectActiveBands()
    {
        BandSelection active;
        for (int i = 0; i < bandCount; ++i)
            if (eq.band(i).enabled)
                active.set(size_t(i));
        if (active.any())
            setGroup(active, selected);
    }
    bool anyEnabled() const
    {
        for (int i = 0; i < bandCount; ++i)
            if (chosen.test(size_t(i)) && eq.band(i).enabled)
                return true;
        return false;
    }
    void removeChosen()
    {
        endDrag();
        graphEdits.remove(chosen);
        // Move the inspector to a surviving band. Removed slots continue to be selectable in the page tabs.
        int target = -1;
        for (int distance = 0; distance < bandCount && target < 0; ++distance)
            for (const auto i : {selected - distance, selected + distance})
                if (isPositiveAndBelow(i, bandCount) && !chosen.test(size_t(i)) && eq.band(i).enabled)
                {
                    target = i;
                    break;
                }
        select(target >= 0 ? target : selected);
    }
    void bandMenu(Point<float> at, bool toolbar = false)
    {
        const auto point = toolbar ? Point<float>{xFor(values[size_t(selected)].hz), yFor(0.f)} : at;
        const float f = float(frequencyAt(point.x)), g = dbAtY(point.y);
        PopupMenu menu;
        menu.addItem(1, toolbar ? "Add bell at selected frequency" : "Add bell here",
                     graphEdits.available(f) >= 0);
        menu.addSeparator();
        menu.addItem(2, anyEnabled() ? "Bypass selection" : "Enable selection");
        menu.addItem(3, "Reset selected band settings");
        menu.addItem(4, "Remove selected bands");
        menu.addSeparator();
        menu.addItem(5, "Select all active bands");
        menu.addSectionHeader("Shift-click or drag to select bands");
        menu.addSectionHeader("Scroll for Q  /  Arrows to nudge");
        auto opts =
            PopupMenu::Options().withTargetComponent(toolbar ? static_cast<Component *>(&graphMenu) : this);
        if (!toolbar)
        {
            const auto atScreen = localPointToGlobal(at.roundToInt());
            opts = opts.withTargetScreenArea({atScreen.x, atScreen.y, 1, 1});
        }
        menu.showMenuAsync(opts, [safe = SafePointer<Editor>(this), f, g](int action) {
            if (!safe)
                return;
            switch (action)
            {
            case 1:
                safe->createBandAt(f, g);
                break;
            case 2:
                safe->graphEdits.enable(safe->chosen, !safe->anyEnabled());
                safe->refresh(true);
                break;
            case 3:
                safe->graphEdits.reset(safe->chosen);
                safe->refresh(true);
                break;
            case 4:
                safe->removeChosen();
                break;
            case 5:
                safe->selectActiveBands();
                break;
            default:
                break;
            }
        });
    }
    static void dbReadout(Slider &slider)
    {
        slider.textFromValueFunction = [](double d) { return String(std::abs(d) < .005 ? 0. : d, 2) + " dB"; };
        slider.valueFromTextFunction = [](const String &s) { return s.getDoubleValue(); };
        slider.updateText();
    }
    void showInspector(bool dyn)
    {
        const bool linear = eq.linearPhaseEnabled();
        dynamicsPage.setEnabled(true);
        resolutionBox.setVisible(linear);
        dynamicsPage.setTooltip("Band processing, internal or external detector and dynamic gain controls");
        dynamicPage = dyn;
        rememberView();
        filterPage.setToggleState(!dyn, dontSendNotification);
        dynamicsPage.setToggleState(dyn, dontSendNotification);
        for (Component *c : std::initializer_list<Component *>{&type, &placement, &hz, &gain, &width, &trim})
            c->setVisible(!dyn);
        for (Component *c : std::initializer_list<Component *>{&source, &dynamic, &bandModeBox, &threshold,
                                                               &amount, &attack, &release})
            c->setVisible(dyn);
        selectivity.setVisible(dyn && eq.band(selected).spectral);
        referenceBox.setVisible(dyn && eq.band(selected).spectral);
        resized();
        updateFrequencyReadout();
        repaint();
    }
    void updateFrequencyReadout()
    {
        const auto &b = values[size_t(selected)];
        const bool engine = eq.frequencyProcessingEnabled();
        const bool active = b.spectral && engine && b.enabled && b.dynamic && !isCut(b.shape);
        if (frequencyGain.poll(eq, active ? selected : -1))
            repaint(frame);
        frequencyStatus.setVisible(b.spectral);
        if (!b.spectral)
            return;
        String status;
        if (!b.enabled)
            status = "Band bypassed";
        else if (isCut(b.shape))
            status = "Select a bell or shelf for dynamics";
        else if (!b.dynamic)
            status = "Dynamic gain off";
        else if (!engine)
            status = "Spectral engine off";
        else if (b.external && eq.externalChannels() == 0)
            status = "External key not connected";
        else if (!frequencyGain.available())
            status = "Waiting for audio";
        else if (std::abs(frequencyGain.peakGain()) < .05f)
            status = "Applied gain  0.0 dB";
        else
        {
            const float delta = frequencyGain.peakGain();
            status = (delta > 0 ? String("+") : String{}) + String(delta, 1) + " dB  near  " +
                     frequency(frequencyGain.peakHz(), true);
        }
        auto display = "Band " + String(selected + 1) + String::fromUTF8("  ·  ") + status;
        if (frequencyStatus.getText() != display)
        {
            frequencyStatus.setColour(Label::textColourId, active ? gainInk() : grey);
            frequencyStatus.setText(display, dontSendNotification);
        }
    }
    void updateDelay()
    {
        const int total = eq.getLatencySamples();
        const double sr = eq.currentRate();
        const int extra = eq.frequencyLatencySamples();
        if (shownDelay == total && shownRate == sr && shownSpectralDelay == extra)
            return;
        shownDelay = total;
        shownRate = sr;
        shownSpectralDelay = extra;
        const auto ms = 1000. * total / jmax(1., sr);
        delayLabel.setText("Delay " + String(ms, ms == 0 ? 0 : 1) + " ms", dontSendNotification);
        const auto details = "Total " + String(total) + " samples at " + String(sr, 0) + " Hz, including " +
                             String(extra) + " samples from the spectral engine.";
        delayLabel.setTooltip(details);
        delayLabel.setDescription(details);
    }
    Colour gainInk() const
    {
        return Colour(0xffe8b8ff);
    }
    void paintMeters(Graphics &g)
    {
        if (values[size_t(selected)].spectral)
            return;
        if (eq.linearPhaseEnabled())
        {
            const auto delay = 1000. * eq.getLatencySamples() / std::max(1., eq.currentRate());
            const double resolution = eq.currentRate() / std::max(1, eq.linearPhaseTaps());
            const bool narrow = std::any_of(values.begin(), values.end(), [&](const auto &b) {
                return b.enabled && b.shape == Shape::bell && std::abs(b.gain) > .1f &&
                       b.hz / b.q < 2.5 * resolution;
            });
            auto status = (narrow ? String("Narrow bass target may be softened") : String("Static FIR")) +
                          String::fromUTF8("  ·  ") + "Broadband paused" + String::fromUTF8("  ·  ") +
                          String(delay, 1) + " ms";
            if (eq.lateLinearKernels() > 0)
                status += " (curve update delayed)";
            drawLabel(g, status, meterArea, brand::font(12.f, true), ice, Justification::centredRight);
            return;
        }
        const auto &b = values[size_t(selected)];
        if (isCut(b.shape))
        {
            if (dynamicPage)
                drawLabel(g, "Dynamic gain is available on bells and shelves.", meterArea, brand::font(12.5f),
                          grey, Justification::centredRight);
            return;
        }
        if (!b.dynamic)
        {
            if (dynamicPage)
                drawLabel(g, "Enable Dynamic gain for this band.", meterArea, brand::font(12.5f), grey,
                          Justification::centredRight);
            return;
        }
        auto r = meterArea;
        auto val = r.removeFromRight(94);
        const auto delta = motion[size_t(selected)];
        drawLabel(g, (delta > .05f ? "+" : "") + String(std::abs(delta) < .05f ? 0.f : delta, 1) + " dB", val,
                  brand::mono(14.f), bandColour(selected), Justification::centredRight);
        auto graph = r.removeFromRight(jmin(125, r.getWidth() / 2))
                         .withSizeKeepingCentre(jmin(120, meterArea.getWidth() / 4), 5)
                         .toFloat();
        g.setColour(rule);
        g.fillRoundedRectangle(graph, 2);
        g.setColour(bandColour(selected));
        auto gainBar = graph.withWidth(graph.getWidth() *
                                       jlimit(0.f, 1.f, std::abs(delta) / jmax(.1f, std::abs(b.range))));
        g.fillRoundedRectangle(gainBar, 2);
        auto label = b.external && auxChannels == 0
                         ? String("External key unconnected")
                         : (b.external ? "Aux key  " : "Band key  ") +
                               (keyLevel < -90 ? String("< -90") : String(keyLevel, 1)) + " dBFS";
        drawLabel(g, label, r.reduced(5, 0), brand::mono(11.7f), grey, Justification::centredRight);
    }
    void select(int next, bool keepGroup = false)
    {
        if (!keepGroup)
        {
            endDrag();
            chosen.reset();
            chosen.set(size_t(next));
        }
        selected = next;
        rememberView();
        bandPage.setSelectedId(next / bandsPerPage + 1, dontSendNotification);
        updateTabs();
        hzAttachment.reset();
        gainAttachment.reset();
        qAttachment.reset();
        shapeAttachment.reset();
        enableAttachment.reset();
        placementAttachment.reset();
        sourceAttachment.reset();
        referenceAttachment.reset();
        dynamicAttachment.reset();
        for (auto &attachment : dynamicsAttachments)
            attachment.reset();
        auto id = [&](const char *key) { return parameterID(selected, key); };
        hzAttachment = std::make_unique<SliderAttachment>(eq.parameters, id("hz"), hz.slider);
        gainAttachment = std::make_unique<SliderAttachment>(eq.parameters, id("gain"), gain.slider);
        qAttachment = std::make_unique<SliderAttachment>(eq.parameters, id("q"), width.slider);
        shapeAttachment = std::make_unique<AudioProcessorValueTreeState::ComboBoxAttachment>(eq.parameters,
                                                                                             id("shape"), type);
        enableAttachment = std::make_unique<AudioProcessorValueTreeState::ButtonAttachment>(
            eq.parameters, id("enabled"), enabled);
        dynamicAttachment = std::make_unique<AudioProcessorValueTreeState::ButtonAttachment>(
            eq.parameters, id("dynamic"), dynamic);
        placementAttachment = std::make_unique<AudioProcessorValueTreeState::ComboBoxAttachment>(
            eq.parameters, id("placement"), placement);
        sourceAttachment = std::make_unique<AudioProcessorValueTreeState::ComboBoxAttachment>(
            eq.parameters, id("key"), source);
        referenceAttachment = std::make_unique<AudioProcessorValueTreeState::ComboBoxAttachment>(
            eq.parameters, id("relative"), referenceBox);
        const char *fields[]{"threshold", "range", "attack", "release", "selectivity"};
        Knob *knobs[]{&threshold, &amount, &attack, &release, &selectivity};
        for (size_t i = 0; i < dynamicsAttachments.size(); ++i)
        {
            auto &slider = knobs[i]->slider;
            dynamicsAttachments[i] = std::make_unique<SliderAttachment>(eq.parameters, id(fields[i]), slider);
            const auto suffix = i == 0 ? " dBFS" : i == 1 ? " dB" : i == 4 ? " %" : " ms";
            slider.textFromValueFunction = [suffix, i](double v) {
                return String(std::abs(v) < .005 ? 0. : v, i < 2 || v < 10 ? 1 : 0) + suffix;
            };
            slider.valueFromTextFunction = [](const String &s) { return s.getDoubleValue(); };
            slider.setColour(Slider::rotarySliderFillColourId, bandColour(selected));
            slider.updateText();
        }
        hz.slider.textFromValueFunction = [](double v) { return frequency(float(v), true); };
        hz.slider.valueFromTextFunction = [](const String &s) {
            return s.getDoubleValue() * (s.containsIgnoreCase("k") ? 1000. : 1.);
        };
        width.slider.textFromValueFunction = [](double v) { return String(v, 2); };
        width.slider.valueFromTextFunction = [](const String &s) { return s.getDoubleValue(); };
        hz.slider.updateText();
        width.slider.updateText();
        dbReadout(gain.slider);
        for (auto *k : {&hz, &gain, &width})
            k->slider.setColour(Slider::rotarySliderFillColourId, bandColour(selected));
        refresh(true);
    }

    double upperHz() const
    {
        return jmin(20000., rate * .499);
    }
    float xFor(double f) const
    {
        return float(plot.getX() +
                     plot.getWidth() * std::log(jlimit(20., upperHz(), f) / 20.) / std::log(upperHz() / 20.));
    }
    float plotRangeDb() const
    {
        constexpr float ranges[]{3.f, 6.f, 12.f, 24.f};
        return ranges[jlimit(0, 3, rangeBox.getSelectedId() - 1)];
    }
    float yFor(float db) const
    {
        return plot.getCentreY() - db * plot.getHeight() / (2.f * plotRangeDb());
    }
    float dbAtY(float y) const
    {
        return jlimit(-24.f, 24.f, (plot.getCentreY() - y) * 2.f * plotRangeDb() / jmax(1, plot.getHeight()));
    }
    double frequencyAt(float x) const
    {
        return 20. * std::pow(upperHz() / 20., (x - plot.getX()) / jmax(1.f, float(plot.getWidth())));
    }
    Point<float> handle(int i) const
    {
        const auto &b = values[size_t(i)];
        const auto rawY = yFor(isCut(b.shape) ? Decibels::gainToDecibels(b.q) : b.gain);
        return {xFor(b.hz), jlimit(float(plot.getY()), float(plot.getBottom()), rawY)};
    }
    int hit(Point<float> pos) const
    {
        if (!plot.expanded(10).contains(pos.toInt()))
            return -1;
        float closest = 15.f;
        int result = -1;
        for (int i = 0; i < bandCount; ++i)
        {
            if (!showHandle(i))
                continue;
            const auto distance = handle(i).getDistanceFrom(pos);
            if (distance < closest || (i == selected && distance == closest))
            {
                closest = distance;
                result = i;
            }
        }
        return result;
    }
    void refresh(bool force = false)
    {
        const bool priorMode = values[size_t(selected)].spectral;
        bool changed = force;
        for (int i = 0; i < bandCount; ++i)
        {
            auto b = eq.band(i);
            auto &cached = values[size_t(i)];
            if (!(cached == b) || force)
            {
                cached = b;
                changed = true;
                auto &tab = *tabs[size_t(i)];
                tab.settings = b;
                tab.vacant = i >= legacyBandCount && !b.enabled && graphEdits.factorySettings(i);
                tab.current = i == selected && chosen.test(size_t(i));
                tab.partOfSelection = chosen.test(size_t(i));
                tab.repaint();
            }
        }
        changed = changed || outputDb != eq.trimDb() || rate != eq.currentRate();
        if (!changed)
            return;
        outputDb = eq.trimDb();
        rate = eq.currentRate();
        const bool canMove = !isCut(values[size_t(selected)].shape);
        gain.setEnabled(canMove);
        dynamic.setEnabled(canMove);
        const auto &focused = values[size_t(selected)];
        bandModeBox.setSelectedId(focused.spectral ? 2 : 1, dontSendNotification);
        bandModeBox.setEnabled(canMove);
        const bool active = canMove && focused.dynamic &&
                            (focused.spectral ? eq.frequencyProcessingEnabled() : !eq.linearPhaseEnabled());
        selectivity.setEnabled(active);
        referenceBox.setEnabled(active);
        referenceBox.setVisible(dynamicPage && focused.spectral);
        selectivity.setVisible(dynamicPage && focused.spectral);
        if (force || priorMode != focused.spectral)
            resized();
        updateFrequencyReadout();
        source.setEnabled(active);
        threshold.setEnabled(active);
        amount.setEnabled(active);
        attack.setEnabled(active);
        release.setEnabled(active);
        rebuildCurves();
        repaint();
    }
    std::array<const TraceSwitch *, 3> traceButtons() const
    {
        return {&preTrace, &postTrace, &keyTrace};
    }
    bool tracesEnabled() const
    {
        return preTrace.getToggleState() || postTrace.getToggleState() || keyTrace.getToggleState();
    }

    void setupSpectrumTools()
    {
        preTrace.setTitle("Input spectrum");
        postTrace.setTitle("Output spectrum");
        keyTrace.setTitle("Sidechain spectrum");
        preTrace.setTooltip("Show the input spectrum aligned to the processed output");
        postTrace.setTooltip("Show the EQ output before audition monitoring");
        keyTrace.setTooltip("Overlay audio arriving at the plug-in sidechain input");
        postTrace.setToggleState(true, dontSendNotification);
        for (auto *button : {&preTrace, &postTrace, &keyTrace})
            button->onClick = [this] {
                eq.enableAnalyser(tracesEnabled() && !freeze.getToggleState());
                if (!tracesEnabled())
                {
                    haveFrame = false;
                    freeze.setToggleState(false, dontSendNotification);
                    freeze.setButtonText("Freeze");
                }
                rebuildSpectrumPaths();
                rememberView();
                repaint(frame);
            };

        componentBox.setTitle("Spectrum channel");
        componentBox.addItemList({"Stereo", "Left", "Right", "Mid", "Side"}, 1);
        componentBox.setSelectedId(1, dontSendNotification);
        componentBox.onChange = [this] {
            rememberView();
            if (haveFrame)
                analyseFrame();
        };
        rangeBox.setTitle("EQ display range");
        rangeBox.setTooltip("Set the vertical range for fine or broad gain edits");
        rangeBox.addItemList({String::fromUTF8("±3 dB"), String::fromUTF8("±6 dB"), String::fromUTF8("±12 dB"),
                              String::fromUTF8("±24 dB")},
                             1);
        rangeBox.setSelectedId(4, dontSendNotification);
        rangeBox.onChange = [this] {
            rememberView();
            rebuildCurves();
            repaint(frame);
        };
        freeze.setTitle("Freeze spectrum");
        freeze.setTooltip(
            "Hold the measured input, output and key spectra. Applied band gain and meters remain live.");
        freeze.setClickingTogglesState(true);
        freeze.setColour(TextButton::buttonOnColourId, Colour(0xff88d7c7));
        freeze.setColour(TextButton::textColourOnId, shell);
        freeze.onClick = [this] {
            if (!haveFrame)
                freeze.setToggleState(false, dontSendNotification);
            freeze.setButtonText(freeze.getToggleState() ? "Frozen" : "Freeze");
            eq.enableAnalyser(tracesEnabled() && !freeze.getToggleState());
            repaint(frame);
        };
        findButton.setTitle("Find spectrum peaks");
        findButton.setTooltip("Create a bell at a measured tone or duck a frequency shared with the sidechain");
        findButton.onClick = [this] { showPeakMenu(); };
        monitorBox.setTitle("Audition signal");
        monitorBox.setTooltip(
            "Listen to the selected band, its dynamics detector, or the change made by the complete EQ");
        monitorBox.addItemList({"Listen: Mix", "Listen: Band", "Listen: Detector", "Listen: Difference"}, 1);
        monitorBox.setSelectedId(1, dontSendNotification);
        monitorBox.onChange = [this] {
            eq.setMonitor(static_cast<MonitorMode>(jlimit(0, 3, monitorBox.getSelectedId() - 1)), selected);
            syncMonitor();
        };
        eq.enableAnalyser(true);
    }

    void restoreView()
    {
        restoringView = true;
        viewRevision = eq.viewRestoreCount();
        const auto view = eq.editorView();
        rangeBox.setSelectedId(view.range, dontSendNotification);
        componentBox.setSelectedId(view.channel, dontSendNotification);
        preTrace.setToggleState((view.traces & 1) != 0, dontSendNotification);
        postTrace.setToggleState((view.traces & 2) != 0, dontSendNotification);
        keyTrace.setToggleState((view.traces & 4) != 0, dontSendNotification);
        monitorBox.setSelectedId(1, dontSendNotification);
        eq.setMonitor(MonitorMode::off);
        freeze.setToggleState(false, dontSendNotification);
        freeze.setButtonText("Freeze");
        haveFrame = pendingAnalysis = false;
        if (tracesEnabled())
            analyser.prepare(eq.currentRate());
        eq.enableAnalyser(tracesEnabled());
        setSize(view.width, view.height);
        select(view.selected);
        showInspector(view.dynamics);
        rebuildSpectrumPaths();
        restoringView = false;
    }
    void rememberView()
    {
        if (restoringView)
            return;
        const int traces = (preTrace.getToggleState() ? 1 : 0) | (postTrace.getToggleState() ? 2 : 0) |
                           (keyTrace.getToggleState() ? 4 : 0);
        eq.rememberEditorView({rangeBox.getSelectedId(), componentBox.getSelectedId(), traces, selected,
                               getWidth(), getHeight(), dynamicPage});
    }

    void syncMonitor()
    {
        const auto b = eq.band(selected);
        const bool hasDetector = b.enabled && b.dynamic && !isCut(b.shape) &&
                                 (b.spectral ? eq.frequencyProcessingEnabled() : !eq.linearPhaseEnabled());
        monitorBox.setItemEnabled(3, hasDetector);
        auto actual = eq.monitorMode();
        if (actual == MonitorMode::detector && !hasDetector)
        {
            eq.setMonitor(MonitorMode::off);
            actual = MonitorMode::off;
        }
        if (actual != MonitorMode::off && eq.monitorBand() != selected)
            eq.setMonitor(actual, selected);
        monitorBox.setSelectedId(int(actual) + 1, dontSendNotification);
    }

    void analyseFrame()
    {
        pendingAnalysis = !analyser.update(
            samples, static_cast<SpectrumChannel>(jlimit(0, 4, componentBox.getSelectedId() - 1)));
        if (pendingAnalysis)
            return;
        rebuildSpectrumPaths();
        repaint(frame);
    }

    void rebuildSpectrumPaths()
    {
        const auto buttons = traceButtons();
        positionMarkers();
        outputSpectrumFill.clear();
        freeze.setEnabled(haveFrame && !pendingAnalysis && tracesEnabled());
        findButton.setEnabled(haveFrame && !pendingAnalysis && tracesEnabled());
        for (int i = 0; i < 3; ++i)
        {
            auto &path = spectrumPaths[size_t(i)];
            path.clear();
            const auto tap = static_cast<SpectrumTap>(i);
            if (!haveFrame || plot.isEmpty() || !buttons[size_t(i)]->getToggleState() ||
                !analyser.available(tap))
                continue;
            for (int x = plot.getX(); x <= plot.getRight(); x += 2)
            {
                const float db =
                    jlimit(-84.f, 0.f, analyser.level(tap, frequencyAt(float(x)), frequencyAt(float(x + 2))));
                const Point<float> point(float(x), plot.getBottom() - (db + 84.f) / 84.f * plot.getHeight());
                if (x == plot.getX())
                    path.startNewSubPath(point);
                else
                    path.lineTo(point);
            }
        }
        if (!spectrumPaths[1].isEmpty())
        {
            outputSpectrumFill = spectrumPaths[1];
            outputSpectrumFill.lineTo(float(plot.getRight()), float(plot.getBottom()));
            outputSpectrumFill.lineTo(float(plot.getX()), float(plot.getBottom()));
            outputSpectrumFill.closeSubPath();
        }
    }

    void paintSpectrum(Graphics &g)
    {
        for (int i = 0; i < 3; ++i)
        {
            const auto &line = spectrumPaths[size_t(i)];
            if (line.isEmpty())
                continue;
            const auto colour = traceColours[size_t(i)];
            if (i == 1)
            {
                g.setGradientFill(ColourGradient(colour.withAlpha(.22f), 0, float(plot.getY()),
                                                 colour.withAlpha(.025f), 0, float(plot.getBottom()), false));
                g.fillPath(outputSpectrumFill);
            }
            g.setColour(colour.withAlpha(i == 1 ? .82f : .68f));
            g.strokePath(line, PathStrokeType(i == 1 ? 1.35f : 1.f));
        }
    }

    struct Marker
    {
        float frequency, level;
        std::optional<float> keyThreshold;
        Point<float> at;
        String label;
    };
    std::vector<Marker> markers;
    int markerSource = 0;
    Point<int> hoverPoint{-1, -1};

    void positionMarkers()
    {
        markers.clear();
        if (!haveFrame || markerSource == 0 || plot.isEmpty())
            return;
        const auto add = [&](float hz, float db, std::optional<float> threshold) {
            if (hz < 20.f || hz > upperHz() || markers.size() >= 4)
                return;
            const auto at = Point<float>(xFor(hz), float(plot.getBottom()) - (jlimit(-84.f, 0.f, db) + 84.f) *
                                                                                 plot.getHeight() / 84.f);
            if (std::any_of(markers.begin(), markers.end(),
                            [&](const auto &m) { return std::abs(m.at.x - at.x) < 68.f; }))
                return;
            markers.push_back({hz, db, threshold, at, frequency(hz, true)});
        };
        if (markerSource == 4)
        {
            for (const auto &tone : sharedTones(analyser))
                add(tone.hz, tone.programmeDb, jlimit(-72.f, 0.f, tone.keyDb - 10.f));
        }
        else
        {
            const auto tap = static_cast<SpectrumTap>(markerSource - 1);
            if (!analyser.available(tap))
                return;
            for (const auto &peak : analyser.peaks(tap))
                add(peak.hz, peak.db, {});
        }
    }
    bool placeMeasuredPeak(Point<float> pos)
    {
        const auto best = std::min_element(markers.begin(), markers.end(), [&](const auto &a, const auto &b) {
            return a.at.getDistanceSquaredFrom(pos) < b.at.getDistanceSquaredFrom(pos);
        });
        if (best == markers.end() || best->at.getDistanceFrom(pos) > 16.f)
            return false;
        addMeasuredBand(best->frequency, best->keyThreshold,
                        static_cast<Placement>(componentBox.getSelectedId() - 1));
        return true;
    }
    void addMeasuredBand(float hzValue, std::optional<float> thresholdValue, Placement axis,
                         bool perFrequency = false)
    {
        if (thresholdValue && (!eq.externalChannels() || (eq.linearPhaseEnabled() && !perFrequency)))
            return;
        if (createBandAt(hzValue, 0.f, thresholdValue, axis, perFrequency) >= 0)
            showInspector(thresholdValue.has_value());
        else
        {
            spectrumNotice = "All 24 bands are in use";
            noticeUntil = Time::getMillisecondCounter() + 2700;
            repaint(frame);
        }
    }

    void paintMeasurements(Graphics &g)
    {
        if (plot.isEmpty())
            return;
        Graphics::ScopedSaveState save(g);
        g.reduceClipRegion(plot);
        const auto markerColour =
            markerSource == 4 ? traceColours[2] : traceColours[size_t(jlimit(0, 2, markerSource - 1))];
        for (const auto &m : markers)
        {
            g.setColour(markerColour);
            g.fillEllipse(m.at.x - 2.5f, m.at.y - 2.5f, 5.f, 5.f);
            Rectangle<float> label(64, 16);
            label.setCentre(jlimit(float(plot.getX() + 32), float(plot.getRight() - 32), m.at.x),
                            jmax(float(plot.getY() + 9), m.at.y - 13));
            g.setColour(shell.withAlpha(.89f));
            g.fillRoundedRectangle(label, 3.f);
            drawLabel(g, m.label, label.toNearestInt(), brand::mono(10.5f), markerColour,
                      Justification::centred);
        }
        if (!plot.contains(hoverPoint) || !isMouseOver() ||
            ModifierKeys::getCurrentModifiers().isAnyMouseButtonDown())
            return;
        const auto x = float(hoverPoint.x);
        const float dash[]{2.f, 4.f};
        g.setColour(paper.withAlpha(.27f));
        g.drawDashedLine({x, float(plot.getY()), x, float(plot.getBottom())}, dash, 2);
        const double h = frequencyAt(x);
        const int note = jlimit(0, 127, roundToInt(69. + 12. * std::log2(h / 440.)));
        String readout = frequency(float(h), true) + "   " + MidiMessage::getMidiNoteName(note, true, true, 4);
        int chips = 0;
        auto buttons = traceButtons();
        for (int i = 0; i < 3; ++i)
            if (haveFrame && buttons[size_t(i)]->getToggleState() &&
                analyser.available(static_cast<SpectrumTap>(i)))
                ++chips;
        const int w = 122 + 72 * chips + (frequencyGain.available() ? 92 : 0);
        const int left = jlimit(plot.getX() + 4, plot.getRight() - 4 - w,
                                hoverPoint.x < plot.getCentreX() ? hoverPoint.x + 12 : hoverPoint.x - w - 12);
        Rectangle<int> box(left, hoverPoint.y < plot.getCentreY() ? plot.getBottom() - 25 : plot.getY() + 3, w,
                           21);
        g.setColour(shell.withAlpha(.95f));
        g.fillRoundedRectangle(box.toFloat(), 4.f);
        g.setColour(rule);
        g.drawRoundedRectangle(box.toFloat(), 4.f, 1.f);
        auto cells = box.reduced(6, 0);
        drawLabel(g, readout, cells.removeFromLeft(110), brand::mono(10.8f), paper);
        for (int i = 0; i < 3; ++i)
        {
            const auto tap = static_cast<SpectrumTap>(i);
            if (!haveFrame || !buttons[size_t(i)]->getToggleState() || !analyser.available(tap))
                continue;
            const auto db = analyser.level(tap, frequencyAt(x - 1), frequencyAt(x + 1));
            drawLabel(g, String(db, 1) + " dBFS", cells.removeFromLeft(72), brand::mono(10.5f),
                      traceColours[size_t(i)], Justification::centredRight);
        }
        if (frequencyGain.available())
        {
            const auto gain = frequencyGain.gainAt(h);
            const auto tag = "Gain " + String(gain > 0 ? "+" : "") + String(gain, 1) + " dB";
            drawLabel(g, tag, cells.removeFromLeft(92), brand::mono(10.5f), gainInk(),
                      Justification::centredRight);
        }
    }

    struct PeakAction
    {
        float hz = 0;
        std::optional<float> keyThreshold;
        bool perFrequency = false;
    };
    void showPeakMenu()
    {
        if (!haveFrame || !tracesEnabled())
            return;
        PopupMenu menu;
        std::vector<PeakAction> actions;
        PopupMenu labels;
        const StringArray choices{"Off", "Input peaks", "Output peaks", "Key peaks", "Shared tones"};
        for (int i = 0; i < choices.size(); ++i)
            labels.addItem(1000 + i, choices[i], i < 3 || analyser.available(SpectrumTap::key),
                           i == markerSource);
        menu.addSubMenu("Graph labels", labels);
        const auto include = [&](PopupMenu &list, String label, float hz, std::optional<float> threshold,
                                 bool perFrequency = false) {
            actions.push_back({hz, threshold, perFrequency});
            list.addItem(int(actions.size()), label);
        };
        const auto overlap = sharedTones(analyser);
        PopupMenu duck;
        for (const auto &tone : overlap)
        {
            include(duck, frequency(tone.hz, true) + "    Key " + String(tone.keyDb, 1) + " dBFS", tone.hz,
                    jlimit(-72.f, 0.f, tone.keyDb - 10.f));
        }
        const bool canDuck = eq.externalChannels() > 0 && !eq.linearPhaseEnabled();
        if (overlap.empty() || !canDuck)
        {
            const auto help = !eq.externalChannels()    ? "Route an external sidechain to find shared tones"
                              : eq.linearPhaseEnabled() ? "Broadband ducking requires minimum phase"
                                                        : "No shared tones in this frame";
            menu.addItem(-1, help, false);
        }
        else
        {
            const auto &strongest = overlap.front();
            include(menu, "Duck " + frequency(strongest.hz, true) + " from sidechain", strongest.hz,
                    jlimit(-72.f, 0.f, strongest.keyDb - 10.f));
            menu.addSubMenu("Duck shared tones", duck);
        }

        if (eq.externalChannels() > 0 && !overlap.empty())
        {
            const auto &best = overlap.front();
            String title = "Spectral duck " + frequency(best.hz, true) + " from sidechain";
            if (!eq.frequencyProcessingEnabled())
                title += String::fromUTF8("  ·  enable engine");
            include(menu, title, best.hz, jlimit(-72.f, 0.f, best.keyDb - 10.f), true);
            if (overlap.size() > 1)
            {
                PopupMenu choices;
                for (const auto &t : overlap)
                    include(choices, frequency(t.hz, true) + "    Key " + String(t.keyDb, 1) + " dBFS", t.hz,
                            jlimit(-72.f, 0.f, t.keyDb - 10.f), true);
                menu.addSubMenu("Spectral duck frequencies", choices);
            }
        }
        const StringArray sources{"Input", "Output", "Sidechain"};
        for (int i = 0; i < 3; ++i)
        {
            const auto tap = static_cast<SpectrumTap>(i);
            if (!analyser.available(tap))
                continue;
            PopupMenu bell;
            const auto &peaks = analyser.peaks(tap);
            for (size_t j = 0; j < std::min<size_t>(6, peaks.size()); ++j)
            {
                const auto &peak = peaks[j];
                if (peak.hz >= 20.f && peak.hz <= upperHz())
                    include(bell, frequency(peak.hz, true) + "    " + String(peak.db, 1) + " dBFS", peak.hz,
                            {});
            }
            if (bell.getNumItems())
                menu.addSubMenu("Add bell from " + sources[i].toLowerCase(), bell);
        }
        if (actions.empty())
            menu.addItem(-2, "No measurable peaks in this frame", false);
        const auto axis = static_cast<Placement>(jlimit(0, 4, componentBox.getSelectedId() - 1));
        Component::SafePointer<Editor> safe(this);
        menu.showMenuAsync(PopupMenu::Options().withTargetComponent(&findButton),
                           [safe, actions = std::move(actions), axis](int id) {
                               if (!safe)
                                   return;
                               if (id >= 1000 && id <= 1004)
                               {
                                   safe->markerSource = id - 1000;
                                   safe->positionMarkers();
                                   safe->repaint(safe->frame);
                                   return;
                               }
                               if (id <= 0 || size_t(id) > actions.size())
                                   return;
                               const auto &a = actions[size_t(id - 1)];
                               safe->addMeasuredBand(a.hz, a.keyThreshold, axis, a.perFrequency);
                           });
    }

    void showPreset()
    {
        const int current = eq.getCurrentProgram();
        const bool changed = current != displayedProgram;
        if (changed)
        {
            if (displayedProgram >= 0)
                preset.changeItemText(displayedProgram + 1, eq.getProgramName(displayedProgram));
            displayedProgram = current;
            factoryReference = eq.factoryValues(current);
        }
        bool dirty = false;
        for (const auto *p : eq.getParameters())
        {
            // Phase and resolution are global choices across the factory bank.
            if (!p->isAutomatable())
                continue;
            if (std::abs(p->getValue() - factoryReference[size_t(p->getParameterIndex())]) > 1.e-5f)
            {
                dirty = true;
                break;
            }
        }
        if (changed || dirty != displayedEdited)
        {
            displayedEdited = dirty;
            preset.changeItemText(current + 1, eq.getProgramName(current) + (dirty ? " (edited)" : ""));
            preset.setItemEnabled(revertPresetId, dirty);
        }
        preset.setSelectedId(current + 1, dontSendNotification);
    }
    void timerCallback() override
    {
        if (viewRevision != eq.viewRestoreCount())
            restoreView();
        const bool linear = eq.linearPhaseEnabled();
        updateDelay();
        const bool frequencyEngine = eq.frequencyProcessingEnabled();
        if (linear != lastLinear || lastTaps != eq.linearPhaseTaps() || frequencyEngine != lastFrequencyEngine)
        {
            lastLinear = linear;
            lastFrequencyEngine = frequencyEngine;
            engineBox.setColour(ComboBox::outlineColourId, frequencyEngine ? gainInk().withAlpha(.65f) : rule);
            engineBox.setColour(ComboBox::backgroundColourId,
                                frequencyEngine ? panel.interpolatedWith(gainInk(), .11f) : Colour(0xff252b36));
            delayLabel.setColour(Label::textColourId, frequencyEngine ? gainInk() : grey);
            lastTaps = eq.linearPhaseTaps();
            showInspector(dynamicPage);
            refresh(true);
        }
        else
            refresh();
        updateFrequencyReadout();
        showPreset();
        bool moved = false;
        for (int i = 0; i < bandCount; ++i)
        {
            const auto activity = eq.gainMotion(i);
            if (std::abs(activity - motion[size_t(i)]) > .035f || (activity == 0 && motion[size_t(i)] != 0))
            {
                motion[size_t(i)] = activity;
                moved = moved || !values[size_t(i)].spectral;
            }
        }
        const auto level = eq.detectorDb(selected);
        if (std::abs(level - keyLevel) > .2f || moved || auxChannels != eq.externalChannels())
        {
            keyLevel = level;
            auxChannels = eq.externalChannels();
            repaint(meterArea);
        }
        if (moved)
        {
            rebuildCurves();
            repaint(frame);
        }
        syncMonitor();
        const auto mouse = getMouseXYRelative();
        if (mouse != hoverPoint)
        {
            const bool needsRepaint = plot.contains(mouse) || plot.contains(hoverPoint);
            hoverPoint = mouse;
            if (needsRepaint)
                repaint(frame);
        }
        if (tracesEnabled() && !freeze.getToggleState())
            analyser.prepare(eq.currentRate());
        if (!freeze.getToggleState() && tracesEnabled() && eq.takeSpectrum(samples))
        {
            haveFrame = true;
            analyseFrame();
        }
        else if (haveFrame && pendingAnalysis)
            analyseFrame();
        if (noticeUntil != 0 && int32(Time::getMillisecondCounter() - noticeUntil) >= 0)
        {
            spectrumNotice.clear();
            noticeUntil = 0;
            repaint(frame);
        }
    }
    void rebuildCurves()
    {
        response.clear();
        alternate.clear();
        nominal.clear();
        highlight.clear();
        rangeWash.clear();
        if (plot.isEmpty())
            return;
        auto live = values;
        const auto &focused = values[size_t(selected)];
        midSide = focused.placement == Placement::mid || focused.placement == Placement::side;
        split = false;
        showNominal = false;
        for (int i = 0; i < bandCount; ++i)
        {
            auto &b = live[size_t(i)];
            split = split || (b.enabled && b.placement != Placement::stereo);
            if (!eq.linearPhaseEnabled() && !b.spectral && b.enabled && b.dynamic && !isCut(b.shape))
            {
                b.gain += motion[size_t(i)];
                showNominal = showNominal || std::abs(motion[size_t(i)]) > .04f;
            }
        }
        const bool linear = eq.linearPhaseEnabled();
        const auto delay = jmax(0, eq.getLatencySamples() - eq.frequencyLatencySamples()),
                   taps = eq.linearPhaseTaps();
        bool bounds =
            !linear && !focused.spectral && focused.dynamic && focused.enabled && !isCut(focused.shape);
        auto limit = focused;
        limit.gain += focused.range;
        highlight.startNewSubPath(float(plot.getX()), yFor(0));
        auto add = [&](Path &path, int x, float db) {
            auto p = Point<float>(float(plot.getX() + x), yFor(jlimit(-60.f, 60.f, db)));
            if (x == 0)
                path.startNewSubPath(p);
            else
                path.lineTo(p);
        };
        for (int x = 0; x <= plot.getWidth(); x += 2)
        {
            auto px = float(plot.getX() + x);
            const auto frequencyHz = frequencyAt(px);
            auto pair = linear ? linearCurveDb(live, frequencyHz, rate, midSide, delay, taps)
                               : stereoResponseDb(live, frequencyHz, rate, midSide);
            add(response, x, pair[0] + outputDb);
            if (split)
                add(alternate, x, pair[1] + outputDb);
            if (showNominal)
                add(nominal, x,
                    stereoResponseDb(values, frequencyHz, rate, midSide, eq.linearPhaseEnabled())[0] +
                        outputDb);
            highlight.lineTo(px, yFor(jlimit(-60.f, 60.f, responseDb(focused, frequencyHz, rate))));
            if (bounds)
                add(rangeWash, x, responseDb(limit, frequencyHz, rate));
        }
        if (bounds)
        {
            for (int x = plot.getWidth(); x >= 0; x -= 2)
                rangeWash.lineTo(
                    float(plot.getX() + x),
                    yFor(jlimit(-60.f, 60.f, responseDb(focused, frequencyAt(float(plot.getX() + x)), rate))));
            rangeWash.closeSubPath();
        }
        highlight.lineTo(float(plot.getRight()), yFor(0));
        highlight.closeSubPath();
    }
    void paintGraph(Graphics &g)
    {
        if (plot.isEmpty())
            return;
        for (int tick = -4; tick <= 4; ++tick)
        {
            const float db = .25f * tick * plotRangeDb();
            const auto y = roundToInt(yFor(float(db)));
            g.setColour(db == 0 ? Colour(0xff626b7c) : rule.withAlpha(.72f));
            g.drawHorizontalLine(y, float(plot.getX()), float(plot.getRight()));
            drawLabel(g,
                      (db > 0 ? "+" : "") +
                          String(db, db == std::floor(db) ? 0 : (2.f * db == std::floor(2.f * db) ? 1 : 2)),
                      {frame.getX() + 2, y - 8, 31, 16}, brand::mono(10.7f), db == 0 ? paper : grey,
                      Justification::centredRight);
        }
        constexpr int ticks[]{20,   30,   40,   50,   60,   70,   80,    90,    100,  200,
                              300,  400,  500,  600,  700,  800,  900,   1000,  2000, 3000,
                              4000, 5000, 6000, 7000, 8000, 9000, 10000, 15000, 20000};
        drawLabel(g, "dB", {frame.getX() + 6, frame.getY(), 26, 12}, brand::mono(9.f), grey,
                  Justification::centredRight);
        drawLabel(g, "Hz", {frame.getX() + 6, plot.getBottom() + 5, 25, 15}, brand::mono(10.f), grey);
        for (auto freq : ticks)
        {
            if (freq > upperHz())
                break;
            const auto x = roundToInt(xFor(freq));
            const bool mark = freq == 20 || freq == 50 || freq == 100 || freq == 200 || freq == 500 ||
                              freq == 1000 || freq == 2000 || freq == 5000 || freq == 10000 || freq == 20000;
            g.setColour(mark ? rule : rule.withAlpha(.36f));
            g.drawVerticalLine(x, float(plot.getY()), float(plot.getBottom()));
            if (mark)
                drawLabel(g, freq >= 1000 ? String(freq / 1000) + "k" : String(freq),
                          {x - 18, plot.getBottom() + 5, 36, 15}, brand::mono(11.f), grey,
                          Justification::centred);
        }
        if (tracesEnabled())
        {
            drawLabel(g, "dBFS", {plot.getRight() + 5, frame.getY(), 30, 12}, brand::mono(9.f), grey);
            for (int db = -84; db <= 0; db += 12)
            {
                const auto y = roundToInt(plot.getBottom() - (db + 84.f) / 84.f * plot.getHeight());
                drawLabel(g, String(db), {plot.getRight() + 6, y - 8, 30, 16}, brand::mono(10.5f),
                          ice.withAlpha(.76f));
            }
        }
        {
            Graphics::ScopedSaveState save(g);
            g.reduceClipRegion(plot);
            paintSpectrum(g);
            const auto c = bandColour(selected);
            g.setColour(c.withAlpha(.16f));
            g.fillPath(highlight);
            g.setColour(c.withAlpha(.53f));
            g.strokePath(highlight, PathStrokeType(1.f));
            g.setColour(c.withAlpha(.16f));
            g.fillPath(rangeWash);
            if (showNominal)
            {
                g.setColour(paper.withAlpha(.32f));
                g.strokePath(nominal, PathStrokeType(1.f));
            }
            if (split)
            {
                g.setColour(Colour(0xff76d9dd));
                g.strokePath(alternate, PathStrokeType(2.f));
            }
            g.setColour(shell.withAlpha(.8f));
            g.strokePath(response, PathStrokeType(3.4f));
            g.setColour(paper);
            g.strokePath(response, PathStrokeType(1.8f));
            frequencyGain.paint(
                g, gainInk(), [this](float f) { return xFor(f); }, [this](float db) { return yFor(db); });
        }
        paintMeasurements(g);
        if (noticeUntil)
        {
            auto space = plot.withHeight(21).reduced(3, 0);
            drawLabel(g, spectrumNotice, space, brand::font(12.f, true), paper, Justification::centredLeft);
        }
        else if (keyTrace.getToggleState() && !eq.externalChannels())
            drawLabel(g, "No sidechain input", plot.withHeight(18).withTrimmedLeft(5), brand::font(12.f),
                      traceColours[2]);
        if (!noticeUntil && values[size_t(selected)].spectral && eq.frequencyProcessingEnabled() &&
            !(keyTrace.getToggleState() && !eq.externalChannels()))
        {
            auto label = plot.withHeight(21).reduced(5, 1).withWidth(203);
            g.setColour(shell.withAlpha(.86f));
            g.fillRoundedRectangle(label.toFloat(), 3.f);
            label.reduce(5, 0);
            auto legend = [&](Rectangle<int> box, String name, Colour ink) {
                g.setColour(ink);
                g.fillRoundedRectangle(float(box.getX()), float(box.getCentreY()) - 1.f, 12.f, 2.f, 1.f);
                drawLabel(g, name, box.withTrimmedLeft(16), brand::font(11.f, true), ink);
            };
            legend(label.removeFromLeft(66), "EQ curve", paper);
            legend(label, "Band " + String(selected + 1) + " spectral gain", gainInk());
        }
        if (split)
        {
            auto legend = plot.withHeight(16).withTrimmedLeft(jmax(0, plot.getWidth() - 107));
            drawLabel(g, midSide ? "Mid" : "Left", legend.removeFromLeft(46), brand::mono(10.5f), paper,
                      Justification::centredRight);
            drawLabel(g, midSide ? "Side" : "Right", legend.withTrimmedRight(4), brand::mono(10.5f),
                      Colour(0xff76d9dd), Justification::centredRight);
        }
        for (int i = 0; i < bandCount; ++i)
            if (i != selected && showHandle(i))
                paintHandle(g, i);
        if (showHandle(selected))
            paintHandle(g, selected);
        if (lasso && !lassoBounds.isEmpty())
        {
            g.setColour(ice.withAlpha(.12f));
            g.fillRect(lassoBounds);
            g.setColour(ice.withAlpha(.85f));
            g.drawRect(lassoBounds, 1.f);
        }
    }
    void paintHandle(Graphics &g, int index)
    {
        const auto &b = values[size_t(index)];
        const auto pos = handle(index);
        const auto c = bandColour(index);
        const bool marked = chosen.test(size_t(index));
        const bool current = index == selected && marked;
        const float radius = current ? 9.f : 7.5f;
        auto circle = Rectangle<float>(2 * radius, 2 * radius).withCentre(pos);
        if (!b.spectral && b.dynamic && b.enabled && !isCut(b.shape) && std::abs(motion[size_t(index)]) > .2f)
        {
            const float y =
                jlimit(float(plot.getY()), float(plot.getBottom()), yFor(b.gain + motion[size_t(index)]));
            g.setColour(c);
            g.drawLine(pos.x, pos.y, pos.x, y, 1.3f);
            g.fillEllipse(pos.x - 3.f, y - 3.f, 6.f, 6.f);
        }
        const float actualDb = isCut(b.shape) ? Decibels::gainToDecibels(b.q) : b.gain;
        if (std::abs(actualDb) > plotRangeDb() + .01f)
        {
            const float direction = actualDb > 0 ? -1.f : 1.f;
            const float x = pos.x > plot.getRight() - 28.f ? pos.x - 16.f : pos.x + 16.f;
            const float y = pos.y - direction * 2.f;
            Path arrow;
            arrow.startNewSubPath(x - 3.5f, y - direction * 3.f);
            arrow.lineTo(x, y);
            arrow.lineTo(x + 3.5f, y - direction * 3.f);
            g.setColour(c);
            g.strokePath(arrow, PathStrokeType(1.4f));
        }
        if (marked)
        {
            g.setColour(c.withAlpha(current ? .22f : .13f));
            g.fillEllipse(circle.expanded(3.f));
            g.setColour(c);
            g.drawEllipse(circle.expanded(3.f), 1.f);
        }
        g.setColour(b.enabled ? c : panel);
        g.fillEllipse(circle);
        g.setColour(c.withAlpha(b.enabled ? 1.f : .77f));
        g.drawEllipse(circle.reduced(.5f), 1.2f);
        drawLabel(g, String(index + 1), circle.getSmallestIntegerContainer(), brand::mono(11.5f),
                  b.enabled ? shell : c, Justification::centred);
    }
};
} // namespace
juce::AudioProcessorEditor *Processor::createEditor()
{
    return new Editor(*this);
}
} // namespace studio::spectral
