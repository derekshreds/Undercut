#include "../Source/UI/BrandFonts.h"
#include "DeviceFace.h"

namespace studio::devices
{
namespace
{
using namespace juce;
const Colour shell(0xff101216), console(0xff1b1e25), rule(0xff343942), ink(0xfff4f2f5), muted(0xffaaaebb),
    quiet(0xff818797), focus(0xffb8b1ff);

void textLine(Graphics &g, const String &text, Rectangle<int> bounds, Font font, Colour colour,
              Justification j = Justification::centredLeft)
{
    g.setColour(colour);
    g.setFont(font);
    g.drawFittedText(text, bounds, j, 1, .9f);
}

class DialStyle final : public LookAndFeel_V4
{
  public:
    Label *createSliderTextBox(Slider &slider) override
    {
        auto *label = LookAndFeel_V4::createSliderTextBox(slider);
        label->setFont(brand::mono(13.f));
        label->setBorderSize({});
        label->setColour(Label::outlineColourId, Colours::transparentBlack);
        label->setColour(Label::textWhenEditingColourId, ink);
        label->setColour(Label::backgroundWhenEditingColourId, shell);
        label->setColour(TextEditor::highlightColourId, focus.withAlpha(.4f));
        return label;
    }
    void drawRotarySlider(Graphics &g, int x, int y, int w, int h, float value, float start, float end,
                          Slider &slider) override
    {
        const Point<float> centre(float(x) + .5f * w, float(y) + .5f * h);
        const float radius = jmin(float(w), float(h)) * .45f;
        const auto accent = slider.findColour(Slider::rotarySliderFillColourId);
        const auto angle = start + value * (end - start);
        auto circle = [&](float size) { return Rectangle<float>(size * 2, size * 2).withCentre(centre); };
        auto point = [&](float size, float a) { return centre.getPointOnCircumference(size, a); };
        for (int i = 0; i <= 18; ++i)
        {
            float a = start + (end - start) * i / 18.f;
            g.setColour(a <= angle ? accent.withAlpha(.85f) : Colour(0xff4b505b));
            g.drawLine({point(radius - (i % 3 == 0 ? 4.7f : 2.7f), a), point(radius, a)},
                       i % 3 == 0 ? 1.25f : .9f);
        }
        const float body = radius - 7.f;
        g.setColour(Colours::black.withAlpha(.4f));
        g.fillEllipse(circle(body + 1.7f).translated(0, 1.6f));
        ColourGradient rim(Colour(0xff9da0a8), centre.x - body, centre.y - body, Colour(0xff31343c),
                           centre.x + body * .8f, centre.y + body, false);
        rim.addColour(.48, Colour(0xff4a4e58));
        g.setGradientFill(rim);
        g.fillEllipse(circle(body));
        // Shallow flutes on the turned metal perimeter catch light from above.
        for (int i = 0; i < 38; ++i)
        {
            float a = MathConstants<float>::twoPi * i / 38.f;
            g.setColour(Colours::black.withAlpha(.30f));
            g.drawLine({point(body - 2.45f, a), point(body - .45f, a)}, .85f);
        }
        float faceRadius = body - 3.2f;
        ColourGradient surface(Colour(0xff565a64), centre.x - faceRadius, centre.y - faceRadius,
                               Colour(0xff2c3039), centre.x + faceRadius, centre.y + faceRadius, false);
        g.setGradientFill(surface);
        g.fillEllipse(circle(faceRadius));
        g.setColour(Colours::white.withAlpha(.10f));
        g.drawEllipse(circle(faceRadius - .1f), .7f);
        g.setColour(accent);
        g.drawLine({point(faceRadius * .48f, angle), point(faceRadius * .9f, angle)}, 2.55f);
        if (slider.hasKeyboardFocus(false))
        {
            g.setColour(focus);
            g.drawEllipse(circle(radius + 3.f), 1.2f);
        }
    }
};

class Dial final : public Component
{
  public:
    Dial(Processor &processor, const Parameter &p, Colour colour)
    {
        label.setText(p.name, dontSendNotification);
        label.setFont(brand::font(13.6f, true));
        label.setJustificationType(Justification::centred);
        label.setColour(Label::textColourId, ink);
        addAndMakeVisible(label);
        slider.setName(p.name);
        slider.setTitle(p.name);
        if (String(p.id) == "stereoLink")
            slider.setTooltip("Blend independent left and right gain reduction with the shared detector. 100% fully links both channels.");
        if (String(p.id) == "keyLP")
            slider.setTooltip("Roll high frequencies out of the compressor detector. This filters the key signal only. Off uses the full upper range.");
        if (String(p.id) == "maxReduction")
            slider.setTooltip("Limit how far compression can reduce gain, in dB before Makeup and Mix. Off uses the full compression range.");
        slider.setSliderStyle(Slider::RotaryHorizontalVerticalDrag);
        slider.setRotaryParameters(MathConstants<float>::pi * 1.23f, MathConstants<float>::pi * 2.77f, true);
        slider.setTextBoxStyle(Slider::TextBoxBelow, false, 100, 22);
        slider.setColour(Slider::rotarySliderFillColourId, colour);
        slider.setColour(Slider::textBoxTextColourId, colour);
        slider.setColour(Slider::textBoxOutlineColourId, Colours::transparentBlack);
        slider.setColour(Slider::textBoxBackgroundColourId, Colours::transparentBlack);
        addAndMakeVisible(slider);
        attachment =
            std::make_unique<AudioProcessorValueTreeState::SliderAttachment>(processor.state, p.id, slider);
        if (String(p.id) != "keyLP" && String(p.id) != "maxReduction")
        {
            const int digits = p.step < .1f ? 2 : p.step < 1 ? 1 : 0;
            slider.textFromValueFunction = [digits, unit = String(p.unit)](double value)
            { return face::number(float(value), digits) + unit; };
            slider.valueFromTextFunction = [](const String &text) { return text.getDoubleValue(); };
        }
        slider.setDoubleClickReturnValue(true, p.initial);
        slider.updateText();
    }
    void resized() override
    {
        auto r = getLocalBounds().reduced(3, 0);
        label.setBounds(r.removeFromTop(21));
        slider.setBounds(r.reduced(2, 0));
    }

  private:
    Label label;
    Slider slider;
    std::unique_ptr<AudioProcessorValueTreeState::SliderAttachment> attachment;
};

class DeviceEditor final : public AudioProcessorEditor, private Timer
{
  public:
    explicit DeviceEditor(Processor &processor)
        : AudioProcessorEditor(processor), device(processor), theme(face::identity(processor.kind))
    {
        setOpaque(true);
        setLookAndFeel(&style);
        for (const auto &p : parametersFor(device.kind))
        {
            const String id(p.id);
            if (id == "bandlimit")
            {
                quality.setButtonText("Band-limited");
                quality.setClickingTogglesState(true);
                quality.setTitle("Band-limited oscillator mode");
                quality.setTooltip("Use the band-limited oscillator bank for the high register.");
                quality.setColour(TextButton::buttonOnColourId, theme.colour);
                quality.setColour(TextButton::textColourOnId, console);
                addAndMakeVisible(quality);
                qualityLink = std::make_unique<AudioProcessorValueTreeState::ButtonAttachment>(device.state,
                                                                                               p.id, quality);
                continue;
            }
            if (device.kind == Kind::compressor && (id == "detectorMode" || id == "linkedDetector"))
            {
                const bool choosingField = id == "linkedDetector";
                auto& box = choosingField ? linkedDetector : detector;
                auto& link = choosingField ? linkedDetectorLink : detectorLink;
                if (choosingField)
                {
                    const auto& choice = static_cast<const AudioParameterChoice&>(*device.state.getParameter(p.id));
                    box.addItemList(choice.choices, 1);
                    box.setTitle("Linked detector");
                    box.setTooltip("Choose what drives shared gain reduction. L/R power averages both channels. "
                                   "Mid hears the center. Side hears differences between left and right.");
                }
                else
                {
                    box.addItemList({"Peak detector", "RMS detector"}, 1);
                    box.setTitle("Detector mode");
                    box.setTooltip("Peak reacts to transients. RMS uses a 20 ms power average for bus compression.");
                }
                box.setColour(ComboBox::backgroundColourId, shell);
                box.setColour(ComboBox::outlineColourId, rule);
                box.setColour(ComboBox::textColourId, ink);
                addAndMakeVisible(box);
                link = std::make_unique<AudioProcessorValueTreeState::ComboBoxAttachment>(device.state, p.id, box);
                continue;
            }
            auto dial = std::make_unique<Dial>(device, p, theme.colour);
            addAndMakeVisible(*dial);
            dials.push_back(std::move(dial));
        }
        if (device.getNumPrograms() > 1)
        {
            for (int i = 0; i < device.getNumPrograms(); ++i)
                presets.addItem(device.getProgramName(i), i + 1);
            presets.setTitle("Factory preset");
            presets.setSelectedId(device.getCurrentProgram() + 1, dontSendNotification);
            presets.onChange = [this] { device.setCurrentProgram(presets.getSelectedId() - 1); };
            addAndMakeVisible(presets);
        }
        columns = device.kind == Kind::compressor ? 6 : dials.size() > 6 ? 4 : 3;
        rows = (int(dials.size()) + columns - 1) / columns;
        readValues();
        setSize(device.kind == Kind::compressor ? 680 : columns == 4 ? 620 : 560,
                headerH + 14 + rows * rowH + meterH);
        startTimerHz(25);
    }
    ~DeviceEditor() override
    {
        stopTimer();
        setLookAndFeel(nullptr);
    }

    int getControlParameterIndex(Component& control) override
    {
        if (&control == &linkedDetector || linkedDetector.isParentOf(&control))
            return device.state.getParameter("linkedDetector")->getParameterIndex();
        if (&control == &detector || detector.isParentOf(&control))
            return device.state.getParameter("detectorMode")->getParameterIndex();
        if (device.kind == Kind::compressor)
            for (auto* item = &control; item != nullptr && item != this; item = item->getParentComponent())
                if (dynamic_cast<Slider*>(item) != nullptr && item->getName() == "Max reduction")
                    return device.state.getParameter("maxReduction")->getParameterIndex();
        return -1;
    }

    void resized() override
    {
        if (quality.isVisible())
            quality.setBounds(getWidth() - 123, 16, 99, 22);
        if (detector.isVisible())
            detector.setBounds(getWidth() - 149, 18, 124, 21);
        if (linkedDetector.isVisible())
            linkedDetector.setBounds(getWidth() - 255, 18, 99, 21);
        presets.setBounds(18, headerH - 32, jmax(158, int(getWidth() * .365f) - 30), 25);
        auto r = getLocalBounds().withTrimmedTop(headerH + 9).reduced(14, 0);
        for (size_t i = 0; i < dials.size(); ++i)
        {
            const int col = int(i) % columns, row = int(i) / columns;
            int left = r.getX() + r.getWidth() * col / columns;
            int right = r.getX() + r.getWidth() * (col + 1) / columns;
            dials[i]->setBounds(left, r.getY() + row * rowH + 3, right - left, rowH - 10);
        }
    }
    void paint(Graphics &g) override
    {
        g.fillAll(console);
        auto r = getLocalBounds();
        auto header = r.removeFromTop(headerH);
        ColourGradient finish(console.interpolatedWith(theme.colour, .14f), 0, 0, shell,
                              header.getWidth() * .78f, float(headerH), false);
        g.setGradientFill(finish);
        g.fillRect(header);
        g.setColour(theme.colour);
        g.fillRect(0, 0, getWidth(), 2);
        const int split = juce::jmax(191, int(getWidth() * .365f));
        drawIdentity(g, {0, 0, split, headerH});
        drawScreen(g, header.withTrimmedLeft(split).reduced(14, 13).withTrimmedLeft(-3));
        g.setColour(rule);
        g.drawHorizontalLine(headerH - 1, 0, float(getWidth()));
        auto surface = r.withTrimmedBottom(meterH).reduced(14, 2);
        for (int col = 1; col < columns; ++col)
        {
            const int x = surface.getX() + surface.getWidth() * col / columns;
            g.setColour(rule.withAlpha(.60f));
            g.drawVerticalLine(x, float(surface.getY() + 11), float(surface.getBottom() - 8));
        }
        for (int row = 1; row < rows; ++row)
        {
            g.setColour(rule);
            g.drawHorizontalLine(headerH + 7 + row * rowH, float(surface.getX()), float(surface.getRight()));
        }
        drawMeter(g, getLocalBounds().removeFromBottom(meterH));
    }

  private:
    void drawIdentity(Graphics &g, Rectangle<int> r) const
    {
        auto left = r.reduced(21, 0);
        Path mark;
        const float levels[]{4.f, 10.f, 15.f, 8.f, 12.f};
        for (int i = 0; i < 5; ++i)
            mark.addRoundedRectangle(float(left.getX() + i * 3), 28 - levels[i] * .5f, 1.8f, levels[i], .9f);
        g.setColour(theme.colour);
        g.fillPath(mark);
        textLine(g, "Undercut", {left.getX() + 23, 17, left.getWidth() - 22, 20}, brand::font(13.f, true),
                 ink);
        textLine(g, theme.name, {left.getX() - 2, 49, r.getWidth() - left.getX(), 58},
                 brand::font(48.f, true).withExtraKerningFactor(-.045f), ink);
        textLine(g, theme.type, {left.getX(), presets.isVisible() ? 92 : 108, r.getWidth() - left.getX(), 22},
                 brand::font(13.5f), theme.colour);
    }

    void drawScreen(Graphics &g, Rectangle<int> r) const
    {
        g.setColour(Colour(0xff0e1117));
        g.fillRoundedRectangle(r.toFloat(), 6.f);
        g.setColour(rule);
        g.drawRoundedRectangle(r.toFloat().reduced(.5f), 6.f, 1.f);
        auto inside = r.reduced(9, 3);
        auto head = inside.removeFromTop(23);
        if (quality.isVisible())
            head.removeFromRight(98);
        if (detector.isVisible())
            head.removeFromRight(128);
        if (linkedDetector.isVisible())
            head.removeFromRight(106);
        textLine(g, theme.display, head, brand::font(11.8f, true), muted);
        auto foot = inside.removeFromBottom(17);
        auto left = String(), right = String();
        if (device.kind == Kind::eq)
        {
            left = "20 Hz";
            right = face::frequency(float(std::min(20000., sampleRate * .475)));
        }
        else if (device.isInstrument())
        {
            left = "OSC A";
            right = "OSC B";
        }
        else
        {
            left = "-54 dB input";
            right = "+6 dB";
        }
        textLine(g, left, foot, brand::mono(9.7f), quiet);
        textLine(g, right, foot, brand::mono(9.7f), quiet, Justification::centredRight);
        face::drawPlot(g, inside.toFloat(), device.kind, values, theme.colour, sampleRate, true);
    }
    void drawMeter(Graphics &g, Rectangle<int> r) const
    {
        g.setColour(shell);
        g.fillRect(r);
        g.setColour(rule);
        g.drawHorizontalLine(r.getY(), 0, float(r.getWidth()));
        auto meter = r.reduced(19, 0);
        textLine(g, "Output", meter.removeFromLeft(54), brand::font(12.f, true), muted);
        if (device.kind == Kind::compressor)
        {
            auto reduction = meter.removeFromRight(113);
            textLine(g, "GR  " + String(displayReduction, 1) + " dB", reduction, brand::mono(12), theme.colour,
                     Justification::centredRight);
        }
        auto number = meter.removeFromRight(90);
        float db = Decibels::gainToDecibels(displayPeak, -72.f);
        textLine(g, db < -71.9f ? String::fromUTF8("−∞ dBFS") : String(db, 1) + " dBFS", number,
                 brand::mono(11.f), db >= 0 ? Colour(0xfffc9d89) : ink, Justification::centredRight);
        const float span = float(meter.getWidth()) / 44.f;
        for (int i = 0; i < 44; ++i)
        {
            const float threshold = -60.f + 60.f * (i + 1) / 44.f;
            g.setColour(db >= threshold ? (i < 38 ? theme.colour : Colour(0xffffa489)) : Colour(0xff333843));
            g.fillRoundedRectangle(float(meter.getX()) + i * span, float(meter.getCentreY()) - 3.5f,
                                   span - 1.6f, 7.f, .9f);
        }
    }
    void readValues()
    {
        const auto count = std::min(values.size(), parametersFor(device.kind).size());
        for (size_t i = 0; i < count; ++i)
            values[i] = device.value(i);
        sampleRate = device.getSampleRate() > 1000. ? device.getSampleRate() : 48000.;
    }
    void timerCallback() override
    {
        if (presets.isVisible())
            presets.setSelectedId(device.getCurrentProgram() + 1, dontSendNotification);
        const auto old = values;
        const auto rate = sampleRate;
        readValues();
        if (old != values || rate != sampleRate)
            repaint(0, 0, getWidth(), headerH);
        const float next =
            std::max(displayPeak * .85f, device.outputPeak.exchange(0.f, std::memory_order_relaxed));
        const float gr =
            std::max(0.f, std::max(displayReduction - 1.f,
                                   device.gainReductionDb.exchange(0.f, std::memory_order_relaxed)));
        if (std::abs(next - displayPeak) > .000001f || gr != displayReduction)
        {
            displayPeak = next;
            displayReduction = gr;
            repaint(0, getHeight() - meterH, getWidth(), meterH);
        }
    }

    Processor &device;
    ComboBox presets, detector, linkedDetector;
    TextButton quality;
    std::unique_ptr<AudioProcessorValueTreeState::ButtonAttachment> qualityLink;
    std::unique_ptr<AudioProcessorValueTreeState::ComboBoxAttachment> detectorLink, linkedDetectorLink;
    face::Identity theme;
    DialStyle style;
    std::vector<std::unique_ptr<Dial>> dials;
    face::Values values{};
    int columns = 3, rows = 2;
    float displayPeak = 0.f, displayReduction = 0.f;
    double sampleRate = 48000.;
    static constexpr int headerH = 150, rowH = 119, meterH = 39;
};
} // namespace

juce::AudioProcessorEditor *Processor::createEditor()
{
    return new DeviceEditor(*this);
}
} // namespace studio::devices
