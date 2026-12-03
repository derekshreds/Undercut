#include "../Source/UI/BrandFonts.h"
#include "VectorSynth.h"
#include "VectorStack.h"
#include "VectorClock.h"
#include "VectorMorphPanel.h"
#include "VectorModulation.h"
#include <algorithm>
#include <cmath>

namespace studio
{
namespace
{
using namespace juce;
const Colour shell(0xff10131b), panel(0xff1b202c), border(0xff343b4c), ink(0xfff3f4fa), muted(0xffaab4c6),
    aqua(0xff75e3d5), lilac(0xffbba9ff), amber(0xfff0bf86), surface(0xff262d3c);
using Attachment = AudioProcessorValueTreeState::SliderAttachment;
using ChoiceAttachment = AudioProcessorValueTreeState::ComboBoxAttachment;
constexpr int canvasW = 976, canvasH = 632;

void drawType(Graphics &g, const String &value, Rectangle<int> bounds, const Font &font, Colour colour,
              Justification place = Justification::centredLeft)
{
    g.setFont(font);
    g.setColour(colour);
    g.drawFittedText(value, bounds, place, 1, .92f);
}
void drawPanel(Graphics &g, Rectangle<int> bounds)
{
    auto r = bounds.toFloat().reduced(.5f);
    g.setColour(panel);
    g.fillRoundedRectangle(r, 8);
    g.setColour(border);
    g.drawRoundedRectangle(r, 8, 1);
}
void line(Graphics &g, const Path &p, Colour colour, float thickness)
{
    g.setColour(colour);
    g.strokePath(p, PathStrokeType(thickness, PathStrokeType::curved, PathStrokeType::rounded));
}
String displayUnit(double value, const String &unit)
{
    if (unit == "st" && std::abs(value) < 1.e-5)
        return "0 st";
    if (unit == "Hz" && value >= 1000.)
        return String(value * .001, 2) + " kHz";
    if (unit == "ms" && value >= 1000.)
        return String(value * .001, 2) + " s";
    if (unit == "oct")
        return (value > 0. ? "+" : "") +
               String(value, 2).trimCharactersAtEnd("0").trimCharactersAtEnd(".") + " oct";
    const int precision =
        unit == "Hz" && value < 20                                                                    ? 2
        : unit == "dB" || unit == "ct" || (unit == "st" && std::abs(value - std::round(value)) > .01) ? 1
                                                                                                      : 0;
    return String(value, precision) + (unit.isEmpty() ? "" : " " + unit);
}
class Style final : public LookAndFeel_V4
{
  public:
    Style()
    {
        setColour(ComboBox::backgroundColourId, Colour(0xff111621));
        setColour(ComboBox::textColourId, ink);
        setColour(ComboBox::outlineColourId, border);
        setColour(PopupMenu::backgroundColourId, panel);
        setColour(PopupMenu::textColourId, ink);
        setColour(PopupMenu::highlightedBackgroundColourId, Colour(0xff37394e));
        setColour(PopupMenu::highlightedTextColourId, lilac);
        setColour(TextButton::buttonColourId, surface);
        setColour(TextButton::textColourOffId, ink);
    }
    Font getComboBoxFont(ComboBox &) override { return brand::font(15.5f, true); }
    Font getPopupMenuFont() override { return brand::font(15.5f); }
    void drawComboBox(Graphics &g, int w, int h, bool, int, int, int, int, ComboBox &box) override
    {
        auto r = Rectangle<float>(0, 0, (float)w, (float)h).reduced(.5f);
        g.setColour(Colour(0xff111620));
        g.fillRoundedRectangle(r, 5);
        g.setColour(box.hasKeyboardFocus(true) ? lilac : border);
        g.drawRoundedRectangle(r, 5, 1);
        Path arrow;
        arrow.startNewSubPath(w - 17.f, h * .5f - 2);
        arrow.lineTo(w - 13.f, h * .5f + 2);
        arrow.lineTo(w - 9.f, h * .5f - 2);
        line(g, arrow, muted, 1.5f);
    }
    Label *createSliderTextBox(Slider &s) override
    {
        auto *l = LookAndFeel_V4::createSliderTextBox(s);
        l->setFont(brand::mono(12.5f));
        l->setBorderSize({});
        l->setColour(Label::textWhenEditingColourId, ink);
        l->setColour(Label::backgroundWhenEditingColourId, shell);
        return l;
    }
    void drawRotarySlider(Graphics &g, int x, int y, int w, int h, float value, float from, float to,
                          Slider &s) override
    {
        const Point<float> c((float)x + w * .5f, (float)y + h * .5f);
        const float r = jmax(3.f, jmin((float)w, (float)h) * .465f);
        const float angle = from + (to - from) * value;
        const auto accent = s.findColour(Slider::rotarySliderFillColourId);
        auto arc = [&](float start, float end, Colour col, float weight) {
            Path p;
            p.addCentredArc(c.x, c.y, r - 1.6f, r - 1.6f, 0, start, end, true);
            line(g, p, col, weight);
        };
        arc(from, to, Colour(0xff40495c), 2.8f);
        const bool bipolar = s.getComponentID().endsWith("FilterKeyTrack") || s.getComponentID() == "lfoSkew";
        const float zero = bipolar ? (from + to) * .5f : from;
        if (angle != zero)
            arc(std::min(zero, angle), std::max(zero, angle), accent, 2.8f);
        const auto knob = Rectangle<float>(2 * r - 10, 2 * r - 10).withCentre(c);
        g.setColour(Colours::black.withAlpha(.42f));
        g.fillEllipse(knob.translated(0, 1.8f));
        ColourGradient face(Colour(0xff606879), knob.getTopLeft(), Colour(0xff282f3c), knob.getBottomRight(),
                            false);
        g.setGradientFill(face);
        g.fillEllipse(knob);
        g.setColour(Colour(0xff777e8c).withAlpha(.65f));
        g.drawEllipse(knob.reduced(.5f), .8f);
        const auto p = c.getPointOnCircumference(r * .30f, angle), q = c.getPointOnCircumference(r * .66f, angle);
        g.setColour(ink);
        g.drawLine({p, q}, 2.1f);
    }
    void drawLinearSlider(Graphics &g, int x, int y, int w, int h, float pos, float, float,
                          Slider::SliderStyle style, Slider &slider) override
    {
        if (style == Slider::LinearHorizontal && slider.getMinimum() < 0 && slider.getMaximum() > 0)
        {
            const float cy = y + h * .5f, centre = x + w * .5f;
            g.setColour(border);
            g.fillRoundedRectangle(float(x), cy - 2, float(w), 4, 2);
            g.setColour(pos < centre ? lilac : aqua);
            g.fillRoundedRectangle(std::min(centre, pos), cy - 2, std::abs(pos - centre), 4, 2);
            g.setColour(muted);
            g.drawVerticalLine(juce::roundToInt(centre), cy - 5, cy + 5);
            g.setColour(ink);
            g.fillEllipse(pos - 4.5f, cy - 4.5f, 9, 9);
            return;
        }
        if (style != Slider::LinearVertical)
        {
            LookAndFeel_V4::drawLinearSlider(g, x, y, w, h, pos, 0, 0, style, slider);
            return;
        }
        const float cx = x + w * .5f;
        g.setColour(Colour(0xff0d1119));
        g.fillRoundedRectangle(cx - 3.f, (float)y, 6.f, (float)h, 3);
        g.setColour(slider.findColour(Slider::rotarySliderFillColourId).withAlpha(.65f));
        g.fillRoundedRectangle(cx - 1.f, pos, 2.f, jmax(1.f, y + h - pos), 1);
        auto cap = Rectangle<float>(20, 8).withCentre({cx, pos});
        g.setColour(Colour(0xffaeb7c5));
        g.fillRoundedRectangle(cap, 2);
        g.setColour(Colour(0xff374054));
        g.drawHorizontalLine(roundToInt(pos), cx - 7, cx + 7);
    }
};

class Control final : public Component
{
  public:
    Control(VectorSynth &synth, const String &id, const String &name, Colour colour, bool fader = false, const String& hint = {})
    {
        auto *p = synth.state.getParameter(id);
        jassert(p);
        title.setText(name, dontSendNotification);
        title.setFont(brand::font(13.5f, true));
        title.setJustificationType(Justification::centred);
        title.setColour(Label::textColourId, muted);
        addAndMakeVisible(title);
        slider.setTitle(p->getName(80));
        slider.setComponentID(id);
        slider.getProperties().set("parameterID",id);
        slider.setTooltip(hint.isNotEmpty()?hint:id=="liftAmp" || id=="liftFilter" ?
            "Scales release time with note-off velocity. At full lift, +1 octave doubles the time and -1 halves it." : p->getName(80));
        slider.setSliderStyle(fader ? Slider::LinearVertical : Slider::RotaryHorizontalVerticalDrag);
        slider.setRotaryParameters(MathConstants<float>::pi * 1.24f, MathConstants<float>::pi * 2.76f, true);
        slider.setTextBoxStyle(Slider::TextBoxBelow, false, 80, 18);
        slider.setColour(Slider::rotarySliderFillColourId, colour);
        slider.setColour(Slider::textBoxTextColourId, ink);
        slider.setColour(Slider::textBoxBackgroundColourId, Colours::transparentBlack);
        slider.setColour(Slider::textBoxOutlineColourId, Colours::transparentBlack);
        addAndMakeVisible(slider);
        link = std::make_unique<Attachment>(synth.state, id, slider);
        const auto unit = p->getLabel();
        slider.textFromValueFunction = [unit,id](double n) { return id=="stackRatio"?String(roundToInt(n))+":1":displayUnit(n, unit); };
        if (id.endsWith("FilterKeyTrack"))
            slider.textFromValueFunction = [](double amount) {
                const auto value = String(amount, 2).trimCharactersAtEnd("0").trimCharactersAtEnd(".");
                return (amount > 0. ? "+" : "") + value + " %";
            };
        if (id == "layerAAccentCutoff")
            slider.textFromValueFunction = [](double amount) {
                return amount == 0. ? String("Off") : displayUnit(amount, "st");
            };
        slider.valueFromTextFunction = [unit](const String &word) {
            auto s = word.trim().toLowerCase();
            auto n = s.getDoubleValue();
            if ((unit == "Hz" && s.contains("khz")) || (unit == "ms" && s.endsWith("s") && !s.endsWith("ms")))
                n *= 1000.;
            return n;
        };
        slider.setDoubleClickReturnValue(true, p->convertFrom0to1(p->getDefaultValue()));
        slider.updateText();
    }
    void resized() override
    {
        auto r = getLocalBounds();
        title.setBounds(r.removeFromTop(20));
        slider.setBounds(r);
    }

  private:
    Label title;
    Slider slider;
    std::unique_ptr<Attachment> link;
};
class LayerSlider final : public Component
{
  public:
    LayerSlider(VectorSynth &s, const String &id, const String &name, Colour ink, const String& tip = {})
    {
        auto* parameter = s.state.getParameter(id);
        const bool drift = id.endsWith("PitchDrift");
        const bool detuneCurve = id == "stackDetuneCurve";
        const bool poleMorph = id.endsWith("FilterPoleMorph");
        const bool decayTouch = id.endsWith("FilterDecayVelocity");
        const bool sawSpacing = id.endsWith("SawSpacing") || id.endsWith("SawContour");
        const bool subDirect = id == "stackSubDirect";
        const bool subFade = id == "stackSubFadeInMs";
        const bool subPhase = id == "stackSubStartPhase";
        const bool wingFade = id == "stackWingFadeInMs";
        const bool toneLowCut = id == "stackToneLowCutHz";
        const bool bassAnchor = id == "classicBassAnchor";
        const bool keyWidth = id == "stereoKeyTrack" || id == "stereoKeyPivot" || bassAnchor;
        const bool formatted = drift || detuneCurve || poleMorph || decayTouch || sawSpacing || keyWidth || subDirect ||
                               subFade || subPhase || wingFade || toneLowCut || id.endsWith("PhaseScatter") || id.endsWith("EnvVelocity");
        labelWidth = bassAnchor ? 133 : detuneCurve || poleMorph || decayTouch || keyWidth || toneLowCut || wingFade ? 89 :
                     sawSpacing ? 77 : subDirect || subFade || subPhase ? 70 : drift ? 39 : 48;
        label.setText(name, dontSendNotification);
        label.setFont(brand::font(13.f, true));
        label.setColour(Label::textColourId, muted);
        addAndMakeVisible(label);
        slider.setSliderStyle(Slider::LinearHorizontal);
        slider.setTextBoxStyle(Slider::TextBoxRight, false, 53, 22);
        slider.setColour(Slider::trackColourId, ink);
        slider.setColour(Slider::thumbColourId, ink);
        slider.setColour(Slider::textBoxTextColourId, ink);
        slider.setColour(Slider::textBoxOutlineColourId, Colours::transparentBlack);
        slider.setTitle(formatted ? parameter->getName(80) : name);
        slider.setComponentID(id);
        slider.getProperties().set("parameterID", id);
        if (tip.isNotEmpty()) slider.setTooltip(tip);
        if (!formatted) slider.setTextValueSuffix("%");
        addAndMakeVisible(slider);
        attachment = std::make_unique<Attachment>(s.state, id, slider);
        slider.setNumDecimalPlacesToDisplay(drift ? 1 : 0);
        if (poleMorph || decayTouch || sawSpacing || keyWidth || subDirect || subFade || subPhase || toneLowCut || wingFade)
            slider.setDoubleClickReturnValue(true, parameter->convertFrom0to1(parameter->getDefaultValue()));
        if (formatted)
        {
            slider.textFromValueFunction = [unit = parameter->getLabel(), bipolar = detuneCurve || id.endsWith("SawContour")](double amount) {
                return (bipolar && amount > 0. ? "+" : "") + displayUnit(amount, unit);
            };
            if (toneLowCut || wingFade)
                slider.textFromValueFunction = [unit = parameter->getLabel()](double amount) {
                    return amount > 0. ? displayUnit(amount, unit) : String("Off");
                };
            if (id == "stereoKeyPivot")
            {
                slider.textFromValueFunction = [](double note) {
                    return MidiMessage::getMidiNoteName(roundToInt(note), true, true, 4);
                };
                slider.valueFromTextFunction = [this](const String& value) {
                    const auto entered = value.trim();
                    if (entered.isNotEmpty() && entered.containsOnly("0123456789"))
                        return double(entered.getIntValue());
                    for (int note = 24; note <= 84; ++note)
                        if (entered.equalsIgnoreCase(MidiMessage::getMidiNoteName(note, true, true, 4)) ||
                            entered.equalsIgnoreCase(MidiMessage::getMidiNoteName(note, false, true, 4))) return double(note);
                    return slider.getValue();
                };
            }
            slider.updateText();
        }
    }
    void resized() override
    {
        auto r = getLocalBounds();
        label.setBounds(r.removeFromLeft(labelWidth));
        slider.setBounds(r);
    }

  private:
    int labelWidth = 48;
    Label label;
    Slider slider;
    std::unique_ptr<Attachment> attachment;
};

class TabButton final : public Button
{
  public:
    TabButton(String name, bool arrow = false) : Button(name), chevron(arrow)
    {
        setMouseCursor(MouseCursor::PointingHandCursor);
    }
    void paintButton(Graphics &g, bool over, bool down) override
    {
        auto r = getLocalBounds().toFloat().reduced(.5f);
        g.setColour(getToggleState() ? Colour(0xff423b57) : over ? Colour(0xff343c4e) : surface);
        g.fillRoundedRectangle(r, 5);
        g.setColour(getToggleState() ? lilac.withAlpha(.58f) : border);
        g.drawRoundedRectangle(r, 5, 1);
        if (chevron)
        {
            auto c = r.getCentre();
            float sign = getButtonText() == "Previous preset" ? -1.f : 1.f;
            Path p;
            p.startNewSubPath(c.x - 2.f * sign, c.y - 4);
            p.lineTo(c.x + 2.f * sign, c.y);
            p.lineTo(c.x - 2.f * sign, c.y + 4);
            line(g, p, down ? lilac : ink, 1.7f);
        }
        else
            drawType(g, getButtonText(), getLocalBounds(), brand::font(14.5f, true),
                     getToggleState() ? lilac : ink, Justification::centred);
    }

  private:
    bool chevron;
};

class SawSpacingControls final : public Component
{
  public:
    SawSpacingControls(VectorSynth& synth, bool second, Colour colour)
        : spacing(synth, second ? "layerBSawSpacing" : "layerASawSpacing", "Saw spacing", colour,
                  "Separate two phase-aligned saw copies to move the upper harmonics. The first partial and Stack sub keep their pitch. "
                  "Affects saw waves and the saw portion of a blend before hard sync."),
          envelope(synth, second ? "layerBSawContour" : "layerASawContour", "Envelope", colour,
                   "Move spacing with this layer's filter envelope, even with the filter bypassed. Positive spreads the saw at the peak; "
                   "negative brings it back together. Double-click either control to reset it.")
    {
        addAndMakeVisible(spacing);
        addAndMakeVisible(envelope);
    }
    void resized() override
    {
        auto r = getLocalBounds();
        spacing.setBounds(r.removeFromLeft((r.getWidth() - 12) / 2));
        r.removeFromLeft(12);
        envelope.setBounds(r);
    }

  private:
    LayerSlider spacing, envelope;
};

class OscPanel final : public Component, private Timer
{
  public:
    OscPanel(VectorSynth &s, int i)
        : synth(s), index(i), colour(i < 2 ? (i == 0 ? aqua : lilac) : (i == 2 ? amber : Colour(0xffe7aaca))),
          prefix("osc" + String::charToString((juce_wchar)('A' + i))),
          pulseWidth(synth, prefix + "PulseWidth", "Pulse %", colour, false,
                     "Set the pulse duty cycle. 50% is the original square wave."),
          pwmDepth(synth, prefix + "PwmDepth", "PWM", colour, false,
                   "Voice LFO 2 moves pulse width by this many percentage points. Use the Matrix page to change its shape or clock."),
          sawBlend(synth, prefix + "SawBlend", "Saw blend", colour, false,
                   "Blend this waveform into a saw at the same pitch and phase. Comes before Osc B hard sync.")
    {
        wave.addItemList({"Saw", "Pulse", "Triangle", "Sine"}, 1);
        wave.setTitle("Osc " + String::charToString(juce_wchar('A' + index)) + " waveform");
        addAndMakeVisible(wave);
        select = std::make_unique<ChoiceAttachment>(synth.state, prefix + "Shape", wave);
        StringArray ids{"Tune", "Unison", "Detune", "Width", "Level"},
            names{"Tune", "Voices", "Detune", "Stereo", "Level"};
        if (index < 2)
        {
            ids.insert(2, "Extra");
            names.set(1, "Base");
            names.insert(2, "Extra");
        }
        count = synth.state.getRawParameterValue(prefix + "Unison");
        if (index < 2)
            extra = synth.state.getRawParameterValue(prefix + "Extra");
        for (int j = 0; j < ids.size(); ++j)
        {
            auto c = std::make_unique<Control>(synth, prefix + ids[j], names[j], colour);
            addAndMakeVisible(*c);
            controls.push_back(std::move(c));
        }
        if (index == 0 || index == 2)
        {
            const auto* id = index == 0 ? "layerAPhaseScatter" : "layerBPhaseScatter";
            const auto tip = index == 0
                ? "Vary both Classic oscillator start phases each time a voice starts. Stack uses its own Start phase."
                : "Vary both Layer B oscillator start phases each time a voice starts.";
            scatter = std::make_unique<LayerSlider>(synth, id, "Scatter", colour, tip);
            addAndMakeVisible(*scatter);
            spacingControls = std::make_unique<SawSpacingControls>(synth, index == 2, colour);
            addAndMakeVisible(*spacingControls);
        }
        shape = synth.state.getRawParameterValue(prefix + "Shape");
        duty = synth.state.getRawParameterValue(prefix + "PulseWidth");
        blend = synth.state.getRawParameterValue(prefix + "SawBlend");
        spacing = synth.state.getRawParameterValue(index < 2 ? "layerASawSpacing" : "layerBSawSpacing");
        addChildComponent(pulseWidth);
        addChildComponent(pwmDepth);
        addChildComponent(sawBlend);
        wave.onChange = [this] { updateWave(); };
        updateWave();
        startTimerHz(18);
    }
    void resized() override
    {
        auto r = getLocalBounds().reduced(13, 8);
        auto head = r.removeFromTop(33);
        wave.setBounds(head.removeFromRight(99).reduced(0, 2));
        if (scatter)
        {
            head.removeFromRight(8);
            scatter->setBounds(head.removeFromRight(137));
        }
        r.removeFromTop(spacingControls ? 2 : 6);
        if (spacingControls)
        {
            spacingControls->setBounds(r.removeFromBottom(23).reduced(2, 0));
            r.removeFromBottom(2);
        }
        int remaining = int(controls.size()) + (pulseWidth.isVisible() ? 2 : 0) + int(sawBlend.isVisible());
        const auto slot = [&] { return r.removeFromLeft(r.getWidth() / remaining--).reduced(3, 0); };
        for (auto& control : controls)
            control->setBounds(slot());
        if (pulseWidth.isVisible())
        {
            pulseWidth.setBounds(slot());
            pwmDepth.setBounds(slot());
        }
        if (sawBlend.isVisible()) sawBlend.setBounds(slot());
    }
    void paint(Graphics &g) override
    {
        drawPanel(g, getLocalBounds());
        const auto header = getLocalBounds().reduced(14, 8).removeFromTop(32);
        auto badge = header.withWidth(24).withHeight(24).withCentre({header.getX() + 12, header.getCentreY()});
        g.setColour(colour.withAlpha(.13f));
        g.fillRoundedRectangle(badge.toFloat(), 4);
        drawType(g, String::charToString((juce_wchar)('A' + index)), badge, brand::mono(16.f), colour,
                 Justification::centred);
        drawType(g, "Oscillator", header.withTrimmedLeft(32), brand::font(18.f, true), ink);
        const auto box = Rectangle<float>((float)header.getX() + 124, (float)header.getCentreY() - 9, 68, 18);
        Path p;
        const int kind = roundToInt(shape->load());
        const float pulse = duty->load() * .01f;
        const float amount = kind == 0 ? 0.f : blend->load() * .01f;
        const auto saw = [](float phase) { return 2.f * (phase - std::floor(phase)) - 1.f; };
        const auto split = spacing->load() / 720.f;
        const auto correction = -2.f / MathConstants<float>::pi * (1.f - std::cos(MathConstants<float>::twoPi * split));
        const auto pulseOffset = (pulse - .5f) * .5f;
        for (int j = 0; j < 69; ++j)
        {
            float phase = std::fmod(j / 34.f, 1.f);
            const auto sine = std::sin(MathConstants<float>::twoPi * phase);
            const auto shaped = .5f * (saw(phase + split) + saw(phase - split)) + correction * sine;
            float y = kind == 0   ? shaped
                      : kind == 1 ? saw(phase + .5f - pulseOffset) - saw(phase + pulseOffset)
                      : kind == 2 ? 2.f / MathConstants<float>::pi * std::asin(sine)
                                  : sine;
            y += amount * (-shaped - y);
            float py = box.getCentreY() - y * 6.8f;
            if (j == 0)
                p.startNewSubPath(box.getX(), py);
            else
                p.lineTo(box.getX() + j, py);
        }
        line(g, p, colour, 1.4f);
        if (!scatter)
        {
            const int voices = roundToInt(count->load() + (extra ? extra->load() : 0.f));
            drawType(g, String(voices) + (voices == 1 ? " voice" : " voices"),
                     {header.getX() + 211, header.getY(), 105, header.getHeight()}, brand::mono(12), muted);
        }
    }

    void updateWave()
    {
        const int kind = roundToInt(shape->load());
        const auto width = duty->load();
        const auto blendValue = blend->load();
        const auto spacingValue = spacing->load();
        if (kind != shownShape)
        {
            pulseWidth.setVisible(kind == 1);
            pwmDepth.setVisible(kind == 1);
            sawBlend.setVisible(kind != 0);
            resized();
        }
        if (kind != shownShape || (kind == 1 && width != shownDuty) || blendValue != shownBlend ||
            spacingValue != shownSpacing) repaint();
        shownShape = kind;
        shownDuty = width;
        shownBlend = blendValue;
        shownSpacing = spacingValue;
    }

  private:
    void timerCallback() override
    {
        if (isVisible()) updateWave();
    }
    VectorSynth &synth;
    int index;
    Colour colour;
    String prefix;
    ComboBox wave;
    std::unique_ptr<ChoiceAttachment> select;
    std::vector<std::unique_ptr<Control>> controls;
    std::unique_ptr<LayerSlider> scatter;
    std::unique_ptr<SawSpacingControls> spacingControls;
    Control pulseWidth, pwmDepth, sawBlend;
    std::atomic<float> *shape{}, *count{}, *extra{}, *duty{}, *blend{}, *spacing{};
    int shownShape = -1;
    float shownDuty = 50.f, shownBlend = 0.f, shownSpacing = 0.f;
};
constexpr auto keyTrackingTip = "Follow the played MIDI note from C4. +100% raises cutoff one octave per octave up the keyboard, and -100% reverses it.";
constexpr auto pitchDriftTip = "Add independent, slow pitch variation to each voice on this layer. The Stack sine sub stays on pitch.";
constexpr auto filterDriveTip = "Add soft saturation before the filter. Zero keeps the original response, and Bypass skips the drive.";
constexpr auto slopeMorphTip =
    "Gradually move to the opposite slope. 0% follows the slope switch. In low-pass or high-pass, 50% adds one pole to Original.";
constexpr auto envelopeVelocityTip =
    "Set how much note velocity changes the filter envelope depth. At 0% every note uses the same depth. "
    "At 100% soft notes get a smaller sweep. The envelope times stay the same.";
constexpr auto decayVelocityTip =
    "Change filter decay time with the velocity that started the envelope. Positive values make hard notes ring longer "
    "and soft pickups close faster. One time octave doubles the change at either end of the velocity range. "
    "Zero keeps the original timing.";
constexpr auto detuneCurveTip =
    "Move the inner pairs closer to the center with negative values or farther out with positive values. "
    "The outer detune, stereo positions, center saw and sub stay fixed.";

class Section final : public Component
{
  public:
    enum Type
    {
        filter,
        ampEnv,
        filterEnv,
        lfo,
        delay,
        sync
    };
    Section(VectorSynth &s, Type t, bool second = false)
        : synth(s), type(t), colour(second                        ? amber
                                    : t == ampEnv || t == sync   ? aqua
                                    : t == delay  ? amber
                                                  : lilac)
    {
        auto param = [second](const String &id) {
            return second ? "layerB" + id.substring(0, 1).toUpperCase() + id.substring(1) : id;
        };
        auto add = [&](const String &id, const String &name, bool fader = false, const String& tip = {}) {
            auto c = std::make_unique<Control>(synth, param(id), name, colour, fader, tip);
            addAndMakeVisible(*c);
            controls.push_back(std::move(c));
        };
        if (type == filter)
        {
            select.addItemList({"Low-pass", "Band-pass", "High-pass"}, 1);
            addAndMakeVisible(select);
            select.setTitle("Filter mode");
            slope.addItemList({"Original", "Steep"}, 1);
            slope.setTitle(second ? "Layer B filter slope" : "Layer A filter slope");
            slope.setTooltip("Steep adds two poles at the same cutoff. Low- and high-pass slopes are 12 or 24 dB/oct for Classic and Layer B, and 24 or 36 dB/oct for Stack Layer A.");
            const auto* slopeId = second ? "layerBFilterSlope" : "layerAFilterSlope";
            slope.getProperties().set("parameterID", slopeId);
            addAndMakeVisible(slope);
            slopeLink = std::make_unique<ChoiceAttachment>(synth.state, slopeId, slope);
            bypass.setClickingTogglesState(true);
            bypass.setTitle(second ? "Bypass layer B filter" : "Bypass layer A filter");
            addAndMakeVisible(bypass);
            bypassLink = std::make_unique<AudioProcessorValueTreeState::ButtonAttachment>(
                synth.state, second ? "layerBFilterBypass" : "layerAFilterBypass", bypass);
            modeLink = std::make_unique<ChoiceAttachment>(synth.state, param("filterMode"), select);
            add("cutoff", "Cutoff");
            add("resonance", "Resonance");
            add("envAmount", "Envelope");
            auto tracking = std::make_unique<Control>(synth, second ? "layerBFilterKeyTrack" : "layerAFilterKeyTrack",
                                                      "Key track", colour, false, keyTrackingTip);
            addAndMakeVisible(*tracking);
            controls.push_back(std::move(tracking));
            auto drive = std::make_unique<Control>(synth, second ? "layerBFilterDrive" : "layerAFilterDrive",
                                                   "Drive", colour, false, filterDriveTip);
            addAndMakeVisible(*drive);
            controls.push_back(std::move(drive));
            auto morph = std::make_unique<Control>(synth, second ? "layerBFilterPoleMorph" : "layerAFilterPoleMorph",
                                                 "Slope morph", colour, false, slopeMorphTip);
            addAndMakeVisible(*morph);
            controls.push_back(std::move(morph));
        }
        if (type == ampEnv || type == filterEnv)
        {
            const String prefix = type == ampEnv ? "amp" : "filter";
            for (auto name : {"Attack", "Decay", "Sustain", "Release"})
            {
                const auto id = prefix + name;
                add(id, name, true);
                envelope.push_back(synth.state.getRawParameterValue(param(id)));
            }
        }
        if (type == filterEnv)
        {
            for (const bool decay : {false, true})
            {
                const auto *id = decay ? (second ? "layerBFilterDecayVelocity" : "layerAFilterDecayVelocity")
                                       : (second ? "layerBFilterEnvVelocity" : "layerAFilterEnvVelocity");
                auto velocity = std::make_unique<Control>(synth, id, decay ? "Decay" : "Depth", colour, true,
                                                          decay ? decayVelocityTip : envelopeVelocityTip);
                addAndMakeVisible(*velocity);
                controls.push_back(std::move(velocity));
            }
        }
        if (type == lfo)
        {
            add("lfoRate", "Rate");
            add("lfoPitch", "Pitch depth");
            add("lfoFilter", "Filter depth");
            add("lfoSkew", "Contour", false,
                "Negative values reach the modulation peak earlier. Positive values swell later within the same cycle. "
                "Zero uses the original sine. This also shapes the Ripple Saw filter motion.");
            select.addItemList(vectorClock::divisions(), 1);
            select.setTitle("Global LFO clock division");
            select.setTooltip("Free uses the Rate knob. Note divisions follow song position. One bar follows the "
                              "current meter.");
            select.onChange = [this] { controls.front()->setEnabled(select.getSelectedId() == 1); };
            addAndMakeVisible(select);
            modeLink = std::make_unique<ChoiceAttachment>(synth.state, "lfoSync", select);
            controls.front()->setEnabled(select.getSelectedId() == 1);
        }
        if (type == delay)
        {
            add("delayTime", "Time");
            add("delayFeedback", "Feedback");
            add("delayMix", "Mix");
        }
        if (type == sync)
        {
            add("oscBSyncMix", "Mix", false, "Blend Osc B's original wave into the hard-synced saw. The reset follows Osc A's tuning.");
            add("oscBSyncPitch", "Sync pitch", false, "Set the saw's pitch before reset. Osc 2 pitch routes can sweep the synced harmonics.");
        }
    }
    void resized() override
    {
        auto r = getLocalBounds().reduced(12, 9);
        auto head = r.removeFromTop(28);
        if (type == filter)
        {
            select.setBounds(head.removeFromRight(91));
            head.removeFromRight(5);
            slope.setBounds(head.removeFromRight(73));
            head.removeFromRight(5);
            bypass.setBounds(head.removeFromRight(56));
        }
        if (type == lfo)
            select.setBounds(head.removeFromRight(108));
        r.removeFromTop(8);
        r.removeFromBottom(1);
        if (type == filter)
        {
            auto first = r.removeFromTop(r.getHeight() / 2);
            r.removeFromTop(3);
            const std::array rows{first, r};
            for (size_t i = 0; i < rows.size(); ++i)
            {
                auto row = rows[i];
                for (int j = 0; j < 3; ++j)
                    controls[3 * i + size_t(j)]->setBounds(row.removeFromLeft(row.getWidth() / (3 - j)).reduced(2, 0));
            }
            return;
        }
        velocityHeading = {};
        for (size_t i = 0; i < controls.size(); ++i)
        {
            auto b = r.removeFromLeft(r.getWidth() / (int)(controls.size() - i)).reduced(2, 0);
            if (type == filterEnv && i >= envelope.size())
                velocityHeading = velocityHeading.getUnion(b.removeFromTop(13));
            controls[i]->setBounds(b);
        }
    }
    void paint(Graphics &g) override
    {
        drawPanel(g, getLocalBounds());
        auto head = getLocalBounds().reduced(14, 8).removeFromTop(29);
        const char *titles[]{"Filter", "Amplitude", "Filter envelope", "LFO 1", "Stereo delay", "Hard sync"};
        drawType(g, titles[(int)type], head, brand::font(18.f, true), ink);
        if (type == sync)
            drawType(g, "Osc B", head.withTrimmedLeft(100), brand::mono(12.f), muted, Justification::centredRight);
        if (type == ampEnv || type == filterEnv)
        {
            auto r = head.removeFromRight(89).reduced(1, 2).toFloat();
            const auto attack = envelope[0]->load(), decay = envelope[1]->load();
            const auto sus = envelope[2]->load() * .01f, release = envelope[3]->load();
            const auto ax = 3.f + 13.f * std::log1p(attack) / 8.5f;
            const auto dx = 5.f + 13.f * std::log1p(decay) / 8.5f;
            const auto rx = 5.f + 19.f * std::log1p(release) / 9.1f;
            const float y = r.getBottom() - r.getHeight() * sus;
            Path p;
            p.startNewSubPath(r.getX(), r.getBottom());
            p.lineTo(r.getX() + ax, r.getY());
            p.quadraticTo(r.getX() + ax + 2, y, r.getX() + ax + dx, y);
            p.lineTo(r.getRight() - rx, y);
            p.quadraticTo(r.getRight() - rx + 4, r.getBottom(), r.getRight(), r.getBottom());
            line(g, p, colour, 1.6f);
        }
        if (type == filterEnv)
            drawType(g, "Velocity", velocityHeading, brand::font(10.5f, true), muted, Justification::centred);
        if (type == delay)
        {
            auto r = head.removeFromRight(77).reduced(1, 3).toFloat();
            g.setColour(colour);
            for (int i = 0; i < 6; ++i)
            {
                float h = r.getHeight() * std::exp(-i * .29f);
                g.fillRect(r.getX() + i * 12, r.getBottom() - h, 2.8f, h);
            }
        }
    }

  private:
    VectorSynth &synth;
    Type type;
    Colour colour;
    ComboBox select, slope;
    std::unique_ptr<ChoiceAttachment> modeLink, slopeLink;
    TabButton bypass{"Bypass"};
    std::unique_ptr<AudioProcessorValueTreeState::ButtonAttachment> bypassLink;
    std::vector<std::unique_ptr<Control>> controls;
    std::vector<std::atomic<float> *> envelope;
    Rectangle<int> velocityHeading;
};

class Keyboard final : public Component
{
  public:
    explicit Keyboard(VectorSynth &s) : synth(s)
    {
        setWantsKeyboardFocus(true);
        setTitle("Audition keyboard");
        pointers.fill(-1);
    }
    ~Keyboard() override { releaseKeys(); }
    int firstNote() const { return base; }
    void transpose(int octaves)
    {
        releaseKeys();
        base = jlimit(0, 72, base + octaves * 12);
        repaint();
    }
    void paint(Graphics &g) override
    {
        const auto h = (float)getHeight(), w = getWidth() / 28.f;
        const auto white = Colour(0xffd6dae3), black = Colour(0xff222632);
        for (int i = 0; i < 28; ++i)
        {
            auto note = whiteNote(i);
            auto r = Rectangle<float>(i * w + .5f, 0, w - 1.f, h - 1);
            g.setColour(synth.keyDown(note) ? aqua : white);
            g.fillRoundedRectangle(r, 2.f);
            g.setColour(Colours::black.withAlpha(.18f));
            g.fillRect(r.withTop(h - 4));
            if (i % 7 == 0)
                drawType(g, "C" + String(note / 12 - 1), r.toNearestInt().removeFromBottom(18), brand::mono(10.5f),
                         Colour(0xff555e71), Justification::centred);
        }
        for (int i = 0; i < 27; ++i)
            if (hasBlackAfter(i))
            {
                auto b = blackKey(i);
                g.setColour(Colours::black.withAlpha(.42f));
                g.fillRoundedRectangle(b.translated(1, 2), 2);
                g.setColour(synth.keyDown(whiteNote(i) + 1) ? lilac : black);
                g.fillRoundedRectangle(b, 2);
                g.setColour(Colours::white.withAlpha(.13f));
                g.fillRect(b.reduced(2, 0).withHeight(2));
            }
    }
    void mouseDown(const MouseEvent &e) override
    {
        grabKeyboardFocus();
        moveFinger(e);
    }
    void mouseDrag(const MouseEvent &e) override { moveFinger(e); }
    void mouseUp(const MouseEvent &e) override { finger(jlimit(0, 7, e.source.getIndex()), -1, .8f); }
    bool keyPressed(const KeyPress &k) override
    {
        if (k.getModifiers().isAnyModifierKeyDown())
            return false;
        return updateComputerKeys();
    }
    bool keyStateChanged(bool) override { return updateComputerKeys(); }
    void focusLost(FocusChangeType) override { releaseKeys(); }

  private:
    static constexpr const char *characters = "awsedftgyhujk";
    int whiteNote(int i) const
    {
        constexpr int steps[]{0, 2, 4, 5, 7, 9, 11};
        return base + i / 7 * 12 + steps[i % 7];
    }
    bool hasBlackAfter(int i) const { return i % 7 != 2 && i % 7 != 6; }
    Rectangle<float> blackKey(int i) const
    {
        float w = getWidth() / 28.f;
        return {(i + 1) * w - w * .31f, 0, w * .62f, getHeight() * .62f};
    }
    int hit(Point<float> p) const
    {
        if (!getLocalBounds().toFloat().contains(p))
            return -1;
        for (int i = 0; i < 27; ++i)
            if (hasBlackAfter(i) && blackKey(i).contains(p))
                return whiteNote(i) + 1;
        return whiteNote(jlimit(0, 27, (int)(28 * p.x / getWidth())));
    }
    void moveFinger(const MouseEvent &e)
    {
        finger(jlimit(0, 7, e.source.getIndex()), hit(e.position),
               .48f + .5f * jlimit(0.f, 1.f, e.position.y / getHeight()));
    }
    void finger(int source, int note, float vel)
    {
        auto &previous = pointers[(size_t)source];
        if (note == previous)
            return;
        if (previous >= 0)
            synth.keyboardNote(previous, false);
        previous = note;
        if (note >= 0)
            synth.keyboardNote(note, true, vel);
        repaint();
    }
    bool updateComputerKeys()
    {
        bool changed = false;
        for (int i = 0; i < 13; ++i)
        {
            bool held = KeyPress::isKeyCurrentlyDown(CharacterFunctions::toUpperCase(characters[i]));
            if (held != computer[(size_t)i])
            {
                computer[(size_t)i] = held;
                synth.keyboardNote(base + 12 + i, held);
                changed = true;
            }
        }
        return changed;
    }
    void releaseKeys()
    {
        for (int i = 0; i < 8; ++i)
            finger(i, -1, .75f);
        for (int i = 0; i < 13; ++i)
            if (computer[(size_t)i])
            {
                synth.keyboardNote(base + 12 + i, false);
                computer[(size_t)i] = false;
            }
    }
    VectorSynth &synth;
    int base = 36;
    std::array<int, 8> pointers{};
    std::array<bool, 13> computer{};
};

class PerformanceMenu final : public Component
{
  public:
    PerformanceMenu(VectorSynth &synth, const char *id, const char *caption, StringArray items = {},
                    const char* hint = nullptr)
    {
        auto *parameter = synth.state.getParameter(id);
        if (items.isEmpty())
            if (auto *choice = dynamic_cast<AudioParameterChoice *>(parameter))
                items = choice->choices;
        menu.addItemList(items, 1);
        menu.setTitle(parameter->getName(80));
        menu.getProperties().set("parameterID", id);
        if (hint != nullptr) menu.setTooltip(hint);
        label.setText(caption, dontSendNotification);
        label.setFont(brand::font(13.f, true));
        label.setColour(Label::textColourId, muted);
        addAndMakeVisible(label);
        addAndMakeVisible(menu);
        attachment = std::make_unique<ChoiceAttachment>(synth.state, id, menu);
    }
    void resized() override
    {
        auto r = getLocalBounds();
        label.setBounds(r.removeFromTop(17));
        menu.setBounds(r);
    }

  private:
    Label label;
    ComboBox menu;
    std::unique_ptr<ChoiceAttachment> attachment;
};

class ArpStepPattern final : public Component
{
  public:
    explicit ArpStepPattern(VectorSynth& synth) : processor(synth)
    {
        enable.setTitle("Arp step pattern");
        enable.getProperties().set("parameterID", "arpStepPattern");
        enable.setTooltip("Apply these eight steps to the arpeggiator. Select a Note order to hear the pattern.");
        enable.setClickingTogglesState(true);
        addAndMakeVisible(enable);
        enableLink = std::make_unique<ButtonAttachment>(synth.state, "arpStepPattern", enable);
        used = synth.state.getRawParameterValue("arpStepPattern");
        for (size_t i = 0; i < cells.size(); ++i)
        {
            auto& cell = cells[i];
            const auto step = String(int(i + 1));
            const auto prefix = "arpStep" + step;
            auto slider = [&](Slider& control, const String& field, Colour accent, const char* help)
            {
                const auto id = prefix + field;
                control.getProperties().set("parameterID", id);
                control.setTitle("Arp step " + step + " " + field);
                control.setTooltip(help);
                control.setSliderStyle(Slider::LinearBar);
                control.setTextBoxStyle(Slider::TextBoxLeft, false, 46, 23);
                control.setColour(Slider::trackColourId, accent.withAlpha(.38f));
                control.setColour(Slider::textBoxTextColourId, ink);
                control.setColour(Slider::textBoxOutlineColourId, border);
                control.setTextValueSuffix("%");
                control.setNumDecimalPlacesToDisplay(0);
                control.setDoubleClickReturnValue(true, 100.);
                addAndMakeVisible(control);
                return std::make_unique<Attachment>(synth.state, id, control);
            };
            cell.accentLink = slider(cell.accent, "Accent", aqua, "Multiply the held note's velocity for this step.");
            cell.gateLink = slider(cell.gate, "Gate", lilac, "Multiply the global Gate for this step, up to the next tick.");
            const auto rest = prefix + "Rest";
            cell.rest.getProperties().set("parameterID", rest);
            cell.rest.setTitle("Arp step " + step + " Rest");
            cell.rest.setTooltip("Skip this note and advance the pattern.");
            cell.rest.setColour(ToggleButton::tickColourId, amber);
            addAndMakeVisible(cell.rest);
            cell.restLink = std::make_unique<ButtonAttachment>(synth.state, rest, cell.rest);
            cell.gateValue = synth.state.getRawParameterValue(prefix + "Gate");
            cell.restValue = synth.state.getRawParameterValue(rest);
        }
    }
    bool silent(int step) const noexcept { return enabled() && cells[size_t(step)].restValue->load() > .5f; }
    float duration(int step, float gate) const noexcept
    {
        return enabled() ? std::min(1.f, gate * cells[size_t(step)].gateValue->load() * .01f) : gate;
    }
    void resized() override
    {
        enable.setBounds(8, 5, 111, 23);
        auto columns = getLocalBounds().withTrimmedLeft(67).withTrimmedRight(8);
        for (size_t i = 0; i < cells.size(); ++i)
        {
            auto& cell = cells[i];
            auto column = columns.removeFromLeft(columns.getWidth() / int(cells.size() - i)).reduced(3, 0);
            cell.column = column;
            cell.accent.setBounds(column.withY(56).withHeight(23));
            cell.gate.setBounds(column.withY(84).withHeight(23));
            cell.rest.setBounds(column.withY(112).withHeight(22).withSizeKeepingCentre(23, 22));
        }
    }
    void paint(Graphics& g) override
    {
        g.setColour(shell);
        g.fillRoundedRectangle(getLocalBounds().toFloat(), 5);
        const auto current = processor.arpStep();
        for (size_t i = 0; i < cells.size(); ++i)
        {
            const auto column = cells[i].column.withY(32).withHeight(19);
            const bool live = int(i) == current;
            g.setColour(live ? (silent(int(i)) ? amber : aqua).withAlpha(.2f) : panel);
            g.fillRoundedRectangle(column.toFloat(), 3);
            drawType(g, String(int(i + 1)), column, brand::mono(12.f), live ? ink : muted, Justification::centred);
        }
        drawType(g, "Accent", {10, 56, 54, 23}, brand::font(13.f, true), aqua);
        drawType(g, "Gate", {10, 84, 54, 23}, brand::font(13.f, true), lilac);
        drawType(g, "Rest", {10, 112, 54, 22}, brand::font(13.f, true), muted);
    }

  private:
    using ButtonAttachment = AudioProcessorValueTreeState::ButtonAttachment;
    bool enabled() const noexcept { return used->load() > .5f; }
    struct Cell
    {
        Slider accent, gate;
        ToggleButton rest;
        std::unique_ptr<Attachment> accentLink, gateLink;
        std::unique_ptr<ButtonAttachment> restLink;
        std::atomic<float> *gateValue{}, *restValue{};
        Rectangle<int> column;
    };
    VectorSynth& processor;
    TabButton enable{"Step pattern"};
    std::unique_ptr<ButtonAttachment> enableLink;
    std::atomic<float>* used{};
    std::array<Cell, VectorSynth::arpPatternSteps> cells{};
};

class Performance final : public Component, private Timer
{
    enum class Page { voice, lift, slides, accents, deadNotes };
  public:
    explicit Performance(VectorSynth &device)
        : synth(device), mode(device, "voiceMode", "Playing mode"), priority(device, "notePriority", "Priority"),
          slide(device, "glideMode", "Glide trigger"), order(device, "arpMode", "Note order"),
          rateMenu(device, "arpRate", "Division"), octaves(device, "arpOctaves", "Octaves", {"1", "2", "3", "4"}),
          attack(device, "legatoRetrigger", "Legato retrigger", {},
                 "Re-open the selected envelopes on a fresh legato note. The envelopes start at their current level."),
          glide(device, "glideTime", "Glide time", lilac),
          shape(device, "glideCurve", "Glide curve", lilac, false,
                "Positive moves early, negative moves late. The curve is captured when each slide starts."),
          wheelPitch(device, "wheelPitch", "Wheel vibrato", lilac),
          wheelFilter(device, "wheelFilter", "Wheel filter", lilac), gate(device, "arpGate", "Gate", aqua),
          swing(device, "arpSwing", "Swing", aqua),
          ampLift(device,"liftAmp","Amp release",aqua), filterLift(device,"liftFilter","Filter release",lilac),
          pattern(device)
    {
        for (Component *control :
             std::initializer_list<Component *>{&mode, &priority, &slide, &order, &rateMenu, &octaves, &glide,
                                                &wheelPitch, &wheelFilter, &gate, &swing, &latch})
            addAndMakeVisible(control);
        for(auto* b:{&voicePage,&liftPage,&slidePage,&accentPage,&deadPage})addAndMakeVisible(*b);
        for(Component* child:std::initializer_list<Component*>{&ampLift,&filterLift,&attack,&shape})
            addChildComponent(*child);
        constexpr const char* accentIds[]{"layerAAccentCutoff", "layerAVelocityDrive", "layerBVelocityDrive",
                                           "velocityDriveThreshold", "velocityDriveDecay"};
        constexpr const char* accentNames[]{"A cutoff", "A drive", "B drive", "Threshold", "Decay"};
        constexpr const char* accentHelp[]{
            "Lift Layer A cutoff on hard notes, even while Legato Hold keeps the main envelopes running.",
            "Add or reduce Layer A filter drive on strong notes. The amp and filter envelopes keep their settings.",
            "Add or reduce Layer B filter drive on strong notes. The amp and filter envelopes keep their settings.",
            "Notes above this velocity trigger the chosen accents. Harder strikes have more effect.",
            "Set how long a cutoff or drive accent takes to fade to 10% of its peak."
        };
        for (size_t i = 0; i < accentControls.size(); ++i)
        {
            accentControls[i] = std::make_unique<Control>(synth, accentIds[i], accentNames[i],
                                                          i < 2 ? aqua : i == 2 ? amber : lilac, false, accentHelp[i]);
            addChildComponent(*accentControls[i]);
        }
        constexpr const char* deadIds[]{"deadNoteKey", "deadNoteColor", "deadNoteDecay", "deadNoteLevel"};
        constexpr const char* deadNames[]{"MIDI key", "Color", "Decay", "Level"};
        constexpr const char* deadHelp[]{
            "Play this MIDI key to make an unpitched strike. A held key retains its first articulation until release.",
            "Move from a rounded body toward brighter contact noise.",
            "Set the total time for a strike to reach silence.",
            "Set the muted strike level before Vector's delay and main output."
        };
        for (size_t i = 0; i < deadControls.size(); ++i)
        {
            deadControls[i] = std::make_unique<Control>(synth, deadIds[i], deadNames[i], aqua, false, deadHelp[i]);
            addChildComponent(*deadControls[i]);
        }
        deadEnable.setTitle("Dead notes");
        deadEnable.setTooltip("Use the assigned key for an unpitched muted hit that leaves held bass notes alone.");
        deadEnable.getProperties().set("parameterID", "deadNoteMode");
        deadEnable.setColour(ToggleButton::textColourId, ink);
        addChildComponent(deadEnable);
        deadLink = std::make_unique<AudioProcessorValueTreeState::ButtonAttachment>(synth.state, "deadNoteMode", deadEnable);
        voicePage.setTitle("Voice and glide");liftPage.setTitle("Key release expression");
        slidePage.setTitle("Glide curve and legato articulation");
        accentPage.setTitle("Velocity accents");
        deadPage.setTitle("Dead note articulation");
        voicePage.onClick=[this]{showLift(false);};liftPage.onClick=[this]{showLift(true);};
        slidePage.onClick=[this]{showPanel(Page::slides);};
        accentPage.onClick=[this]{showPanel(Page::accents);};
        deadPage.onClick=[this]{showPanel(Page::deadNotes);};
        addAndMakeVisible(stepsPage);
        addChildComponent(pattern);
        stepsPage.setTitle("Arpeggiator step editor");
        stepsPage.onClick = [this] { showSteps(!editingSteps); };
        latch.setClickingTogglesState(true);
        latch.setTooltip("Keep the chord after key release. Play a new chord to replace it.");
        latchLink =
            std::make_unique<AudioProcessorValueTreeState::ButtonAttachment>(synth.state, "arpLatch", latch);
        gateValue = synth.state.getRawParameterValue("arpGate");
        swingValue = synth.state.getRawParameterValue("arpSwing");
        arpOrder = synth.state.getRawParameterValue("arpMode");
        playingMode = synth.state.getRawParameterValue("voiceMode");
        showLift(false);
        startTimerHz(20);
    }
    void showLift(bool show)
    {
        showPanel(show ? Page::lift : Page::voice);
    }
    void showPanel(Page choice)
    {
        selected = choice;
        for(Component* c:std::initializer_list<Component*>{&mode,&priority,&slide,&glide,&wheelPitch,&wheelFilter})
            c->setVisible(choice == Page::voice);
        ampLift.setVisible(choice == Page::lift);filterLift.setVisible(choice == Page::lift);
        glide.setVisible(choice == Page::voice || choice == Page::slides);
        attack.setVisible(choice == Page::slides);
        shape.setVisible(choice == Page::slides);
        for (auto& control : accentControls) control->setVisible(choice == Page::accents);
        for (auto& control : deadControls) control->setVisible(choice == Page::deadNotes);
        deadEnable.setVisible(choice == Page::deadNotes);
        voicePage.setToggleState(choice == Page::voice,dontSendNotification);
        liftPage.setToggleState(choice == Page::lift,dontSendNotification);
        slidePage.setToggleState(choice == Page::slides,dontSendNotification);
        accentPage.setToggleState(choice == Page::accents,dontSendNotification);
        deadPage.setToggleState(choice == Page::deadNotes,dontSendNotification);
        updateAvailability();
        resized();
        repaint();
    }
    void resized() override
    {
        voicePage.setBounds(9,7,106,26);liftPage.setBounds(118,7,61,26);
        slidePage.setBounds(182,7,56,26);accentPage.setBounds(241,7,60,26);deadPage.setBounds(304,7,78,26);
        ampLift.setBounds(12,51,115,113);filterLift.setBounds(132,51,115,113);
        mode.setBounds(13, 36, 109, 45);
        priority.setBounds(132, 36, 103, 45);
        slide.setBounds(245, 36, 131, 45);
        glide.setBounds(selected == Page::slides ? Rectangle<int>{14, 53, 115, 120} : Rectangle<int>{14, 86, 115, 92});
        shape.setBounds(137, 53, 109, 120);
        attack.setBounds(259, 72, 119, 52);
        for (size_t i = 0; i < accentControls.size(); ++i)
            accentControls[i]->setBounds(10 + int(i) * 75, 54, 71, 119);
        deadEnable.setBounds(12, 37, 176, 24);
        for (size_t i = 0; i < deadControls.size(); ++i)
            deadControls[i]->setBounds(11 + int(i) * 94, 62, 88, 113);
        wheelPitch.setBounds(139, 86, 112, 92);
        wheelFilter.setBounds(260, 86, 115, 92);
        order.setBounds(416, 36, 152, 45);
        rateMenu.setBounds(579, 36, 122, 45);
        octaves.setBounds(712, 36, 92, 45);
        latch.setBounds(819, 53, 108, 28);
        gate.setBounds(417, 86, 96, 92);
        swing.setBounds(522, 86, 96, 92);
        stepsPage.setBounds(677, 7, 81, 26);
        pattern.setBounds(416, 39, 511, 138);
    }
    void paint(Graphics &g) override
    {
        drawPanel(g, {0, 0, 391, getHeight()});
        drawPanel(g, {402, 0, getWidth() - 402, getHeight()});
        if(selected == Page::lift)
        {
            const int v=synth.lastKeyLift();
            drawType(g,"Last key lift",{253,55,122,21},brand::font(13.f,true),muted);
            drawType(g,v<0?String("--"):String(v)+" / 127",{253,78,123,28},brand::mono(16.f),aqua);
            auto factor=[this](const char* id){return String(std::exp2(synth.state.getRawParameterValue(id)->load()),2)+"x";};
            drawType(g,"At full lift",{253,115,123,18},brand::font(12.f,true),muted);
            drawType(g,"Amp  "+factor("liftAmp"),{253,136,123,18},brand::mono(12.f),aqua);
            drawType(g,"Filter  "+factor("liftFilter"),{253,154,123,18},brand::mono(12.f),lilac);
        }
        drawType(g, "Arpeggiator", {416, 7, 260, 25}, brand::font(18.f, true), ink);
        const auto bpm = arpOrder->load() > .5f ? String(synth.arpTempo(), 1) + " BPM" : String("Host sync");
        drawType(g, bpm, {777, 8, 150, 24}, brand::mono(12.f), muted, Justification::centredRight);
        if (editingSteps) return;
        auto display = Rectangle<float>(638, 96, 289, 75);
        g.setColour(shell);
        g.fillRoundedRectangle(display, 5);
        const int step = synth.arpStep(), note = synth.arpNote();
        drawType(g, "Gate pattern", {650, 101, 140, 20}, brand::font(13.f, true), muted);
        if (note >= 0)
            drawType(g, MidiMessage::getMidiNoteName(note, true, true, 4), {849, 101, 66, 20}, brand::mono(13.f),
                     aqua, Justification::centredRight);
        const float skew = (swingValue->load() - 50.f) / 50.f, active = gateValue->load() * .01f;
        float x = 650;
        for (int i = 0; i < VectorSynth::arpPatternSteps; ++i)
        {
            const float w = 33.f * (i % 2 == 0 ? 1.f + skew : 1.f - skew);
            g.setColour(border);
            g.fillRoundedRectangle(x, 132, w - 2, 18, 2);
            if (!pattern.silent(i))
            {
                g.setColour(i == step ? aqua : aqua.withAlpha(.42f));
                g.fillRoundedRectangle(x, 132, jmax(1.f, w * pattern.duration(i, active) - 2), 18, 2);
            }
            x += w;
        }
    }

  private:
    void showSteps(bool show)
    {
        editingSteps = show;
        for (Component* child : std::initializer_list<Component*>{&order, &rateMenu, &octaves, &gate, &swing, &latch})
            child->setVisible(!show);
        pattern.setVisible(show);
        stepsPage.setButtonText(show ? "Settings" : "Steps");
        stepsPage.setToggleState(show, dontSendNotification);
        repaint(402, 0, getWidth() - 402, getHeight());
    }
    void updateAvailability()
    {
        const auto mono = playingMode->load() > .5f, arpeggiating = arpOrder->load() > .5f;
        auto available = [](Component &item, bool on) {
            if (item.isEnabled() != on)
            {
                item.setEnabled(on);
                item.setAlpha(on ? 1.f : .48f);
            }
        };
        for (Component *item : std::initializer_list<Component *>{&priority, &slide, &glide})
            available(*item, mono);
        available(shape, mono);
        available(attack, playingMode->load() > 1.5f);
        for (Component *item : std::initializer_list<Component *>{&rateMenu, &octaves, &gate, &swing, &latch})
            available(*item, arpeggiating);
    }
    void timerCallback() override
    {
        if (isShowing())
        {
            updateAvailability();
            if(selected == Page::lift)repaint(250,52,130,126);
            if (editingSteps) pattern.repaint();
            else repaint(638, 94, 292, 79);
            repaint(777, 8, 150, 24);
        }
    }
    VectorSynth &synth;
    PerformanceMenu mode, priority, slide, order, rateMenu, octaves, attack;
    Control glide, shape, wheelPitch, wheelFilter, gate, swing,ampLift,filterLift;
    TabButton voicePage{"Voice & glide"},liftPage{"Key lift"},slidePage{"Slides"},accentPage{"Accents"},deadPage{"Dead notes"};
    std::array<std::unique_ptr<Control>, 5> accentControls;
    std::array<std::unique_ptr<Control>, 4> deadControls;
    ToggleButton deadEnable{"Use strike key"};
    Page selected = Page::voice;
    TabButton stepsPage{"Steps"};
    ArpStepPattern pattern;
    bool editingSteps = false;
    TabButton latch{"Latch"};
    std::unique_ptr<AudioProcessorValueTreeState::ButtonAttachment> latchLink, deadLink;
    std::atomic<float> *gateValue{}, *swingValue{}, *arpOrder{}, *playingMode{};
};

class NoisePanel final : public Component
{
  public:
    explicit NoisePanel(VectorSynth& synth)
    {
        constexpr const char* ids[]{"layerANoise", "layerANoiseColour", "layerBNoise", "layerBNoiseColour"};
        constexpr const char* names[]{"Layer A Noise", "Layer A Noise Color", "Layer B Noise", "Layer B Noise Color"};
        setTitle("Layer noise sources");
        for (size_t i = 0; i < knobs.size(); ++i)
        {
            auto& knob = knobs[i];
            knob.setTitle(names[i]);
            knob.getProperties().set("parameterID", ids[i]);
            knob.setTooltip(i % 2 == 0 ? "Set the noise entering this layer's filter. The amplitude envelope shapes its output."
                                      : "Warm at 0%. White at 100%.");
            knob.setSliderStyle(Slider::LinearHorizontal);
            knob.setTextBoxStyle(Slider::TextBoxRight, false, 49, 21);
            knob.setColour(Slider::trackColourId, i < 2 ? aqua : amber);
            knob.setColour(Slider::textBoxTextColourId, ink);
            knob.setColour(Slider::textBoxBackgroundColourId, surface);
            knob.setColour(Slider::textBoxOutlineColourId, Colours::transparentBlack);
            knob.setTextValueSuffix("%");
            knob.setDoubleClickReturnValue(true, i % 2 == 0 ? 0. : 30.);
            addAndMakeVisible(knob);
            links[i] = std::make_unique<Attachment>(synth.state, ids[i], knob);
        }
    }
    void resized() override
    {
        for (size_t i = 0; i < knobs.size(); ++i)
            knobs[i].setBounds(79 + int(i % 2) * 148, 46 + int(i / 2) * 33, 138, 26);
    }
    void paint(Graphics& g) override
    {
        drawPanel(g, getLocalBounds());
        drawType(g, "Layer noise", {12, 10, 145, 25}, brand::font(17.f, true), ink);
        drawType(g, "Level", {83, 32, 124, 16}, brand::font(12.5f, true), muted);
        drawType(g, "Color", {231, 32, 124, 16}, brand::font(12.5f, true), muted);
        drawType(g, "Layer A", {12, 46, 62, 26}, brand::font(13.f, true), aqua);
        drawType(g, "Layer B", {12, 79, 62, 26}, brand::font(13.f, true), amber);
    }

  private:
    std::array<Slider, 4> knobs;
    std::array<std::unique_ptr<Attachment>, 4> links;
};

class KeyWidthPanel final : public Component
{
public:
    explicit KeyWidthPanel(VectorSynth& synth)
        : amount(synth, "stereoKeyTrack", "Amount", aqua,
                 "Narrow the played note's stereo image below the pivot. The shared delay can still add stereo movement."),
          pivot(synth, "stereoKeyPivot", "Full width at", aqua,
                "Keep the written width at and above this key. The full narrowing applies one octave below it."),
          bass(synth, "classicBassAnchor", "Classic bass anchor", aqua,
               "Keep the low partials of Classic unison at the played pitch in the center. The upper harmonics stay spread. "
               "This works on both Classic layers. Stack and the hard-sync part of oscillator B keep their own tone.")
    {
        setTitle("Key width controls");
        addAndMakeVisible(amount);
        addAndMakeVisible(pivot);
        addAndMakeVisible(bass);
    }
    void resized() override
    {
        auto row = getLocalBounds().reduced(13, 7).withTrimmedTop(33);
        amount.setBounds(row.removeFromTop(29));
        pivot.setBounds(row.removeFromTop(29));
        bass.setBounds(row.removeFromTop(29));
    }
    void paint(Graphics& g) override
    {
        drawPanel(g, getLocalBounds());
        drawType(g, "Key width", {13, 10, 154, 23}, brand::font(17.f, true), ink);
    }

private:
    LayerSlider amount, pivot, bass;
};

class MatrixRow final : public Component
{
  public:
    MatrixRow(VectorSynth &p, int index) : synth(p), slot(index)
    {
        source.addItemList(vectorMod::sources(), 1);
        macro.addItemList(vectorMod::macroSources(), 1);
        target.addItemList(vectorMod::allDestinations(), 1);
        shape.addItemList(vectorMod::sourceShapes(), 1);
        const auto row = "Route " + String(slot + 1) + " ";
        source.setTitle(row + "source");
        macro.setTitle(row + "macro source");
        target.setTitle(row + "destination");
        shape.setTitle(row + "source shape");
        depth.setTitle(row + "depth");
        source.setTooltip("Pressure, timbre and wheel follow the MIDI channel. Poly pressure follows the held "
                          "key. Key position is centered on C4 and spans four octaves each way.");
        macro.setTooltip("Use a performance Macro knob for this route. Off restores the source at left.");
        target.setTooltip("A and B select the layer. Osc 2 is oscillator B in layer A or oscillator D in layer B."
                          " Osc 2 level acts on the Classic oscillators. Unison width also spreads the Stack wings.");
        shape.setTooltip("Shape a bipolar source before applying signed Depth. Positive and Negative half each "
                         "keep one half of the motion. Rectified turns both halves positive. The setting is "
                         "retained when you choose a Macro or unipolar source.");
        depth.setSliderStyle(Slider::LinearHorizontal);
        depth.setTextBoxStyle(Slider::TextBoxRight, false, 65, 22);
        depth.setTooltip(
            "Signed route depth. Double-click to clear. Type a percentage to set the amount exactly.");
        depth.setColour(Slider::trackColourId, lilac);
        depth.setColour(Slider::textBoxTextColourId, ink);
        depth.setColour(Slider::textBoxBackgroundColourId, surface);
        depth.setColour(Slider::textBoxOutlineColourId, Colours::transparentBlack);
        const auto sourceId = vectorMod::id(slot, "Source");
        const auto macroId = vectorMod::id(slot, "MacroSource");
        const auto targetId = vectorMod::id(slot, "Target");
        const auto oscillatorTargetId = vectorMod::id(slot, "TextureTarget");
        const auto depthId = vectorMod::id(slot, "Depth");
        const auto shapeId = vectorMod::id(slot, "Shape");
        sourceValue = p.state.getRawParameterValue(sourceId);
        macroValue = p.state.getRawParameterValue(macroId);
        originalTarget = p.state.getParameter(targetId);
        oscillatorTarget = p.state.getParameter(oscillatorTargetId);
        depthValue = p.state.getRawParameterValue(depthId);
        source.getProperties().set("parameterID", sourceId);
        macro.getProperties().set("parameterID", macroId);
        target.getProperties().set("parameterID", targetId);
        depth.getProperties().set("parameterID", depthId);
        shape.getProperties().set("parameterID", shapeId);
        for (auto *c : std::initializer_list<Component *>{&source, &macro, &target, &shape, &depth})
            addAndMakeVisible(c);
        sourceLink = std::make_unique<ChoiceAttachment>(p.state, sourceId, source);
        macroLink = std::make_unique<ChoiceAttachment>(p.state, macroId, macro);
        shapeLink = std::make_unique<ChoiceAttachment>(p.state, shapeId, shape);
        auto refreshDestination = [this](float) {
            const int oscillator = selected(*oscillatorTarget);
            target.getProperties().set("parameterID",
                (oscillator == 0 ? originalTarget : oscillatorTarget)->getParameterID());
            target.setSelectedId(oscillator == 0 ? selected(*originalTarget) + 1
                                                 : vectorMod::legacyDestinationCount + oscillator,
                                 dontSendNotification);
            repaint();
        };
        targetLink = std::make_unique<ParameterAttachment>(*originalTarget, refreshDestination);
        oscillatorTargetLink = std::make_unique<ParameterAttachment>(*oscillatorTarget, refreshDestination);
        target.onChange = [this] {
            const auto item = target.getSelectedId();
            if (item > vectorMod::legacyDestinationCount)
                oscillatorTargetLink->setValueAsCompleteGesture(float(item - vectorMod::legacyDestinationCount));
            else if (item > 0)
            {
                targetLink->setValueAsCompleteGesture(float(item - 1));
                oscillatorTargetLink->setValueAsCompleteGesture(0.f);
            }
        };
        oscillatorTargetLink->sendInitialUpdate();
        depthLink = std::make_unique<Attachment>(p.state, depthId, depth);
        macro.onChange = source.onChange = [this] { updateSourceControls(); };
        shape.onChange = [this] { repaint(); };
        updateSourceControls();
        depth.setTextValueSuffix(" %");
        depth.setDoubleClickReturnValue(true, 0);
    }
    int macroAssignment() const noexcept { return roundToInt(macroValue->load(std::memory_order_relaxed)); }
    bool isBlank() const noexcept
    {
        return macroAssignment() == 0 && sourceValue->load(std::memory_order_relaxed) == 0.f &&
               selected(*originalTarget) == 0 && selected(*oscillatorTarget) == 0 &&
               std::abs(depthValue->load(std::memory_order_relaxed)) < .05f;
    }
    void assignMacro(int assignment, int destinationItem)
    {
        // Reserve an empty row at 0% depth. The producer can set the amount without
        // a surprise modulation jump, including while the instrument is playing.
        target.setSelectedId(destinationItem, sendNotificationSync);
        macro.setSelectedId(assignment + 1, sendNotificationSync);
    }
    void resized() override
    {
        source.setBounds(40, 2, 154, getHeight() - 4);
        macro.setBounds(202, 2, 106, getHeight() - 4);
        target.setBounds(326, 2, 161, getHeight() - 4);
        shape.setBounds(495, 2, 115, getHeight() - 4);
        depth.setBounds(616, 1, 133, getHeight() - 2);
    }
    void setMacroNames(const VectorSynth::MacroNames& names)
    {
        const auto selected = macro.getSelectedId();
        for (size_t i = 0; i < names.size(); ++i)
        {
            const auto number = String(int(i + 1));
            macro.changeItemText(int(i) + 2, names[i].isEmpty() ? "Macro " + number : number + "  " + names[i]);
        }
        macro.setSelectedId(selected, dontSendNotification);
    }
    void paint(Graphics &g) override
    {
        if (slot & 1)
        {
            g.setColour(Colour(0xff1d2431));
            g.fillRoundedRectangle(getLocalBounds().toFloat(), 4);
        }
        const auto colour = macro.getSelectedId() > 1 ? amber : source.getSelectedId() > 1 ? aqua : muted;
        drawType(g, String(slot + 1), {6, 0, 24, getHeight()}, brand::mono(13), colour, Justification::centred);
        drawType(g, String::fromUTF8("→"), {308, 0, 16, getHeight()}, brand::font(13), muted,
                 Justification::centred);
        const bool negativeHalf = shape.isEnabled() &&
            shape.getSelectedId() == int(vectorMod::SourceShape::negativeHalf) + 1;
        const auto range = vectorMod::range(std::max(0, target.getSelectedId() - 1),
                                            float(negativeHalf ? -depth.getValue() : depth.getValue()));
        drawType(g, range,
                 {754, 0, 77, getHeight()}, brand::mono(12.5f), ink, Justification::centredRight);
        const auto r = Rectangle<float>(846, (getHeight() - 5) * .5f, 62, 5);
        g.setColour(border);
        g.fillRoundedRectangle(r, 2);
        const auto value = synth.routeActivity(slot), x = r.getCentreX();
        g.setColour(value < 0 ? lilac : aqua);
        g.fillRect(Rectangle<float>(x + std::min(0.f, value) * 31, r.getY(), std::abs(value) * 31, 5));
        g.setColour(muted);
        g.drawVerticalLine(int(x), r.getY() - 2, r.getBottom() + 2);
    }

  private:
    static int selected(const RangedAudioParameter& parameter) noexcept
    {
        return roundToInt(parameter.convertFrom0to1(parameter.getValue()));
    }
    void updateSourceControls()
    {
        const bool usesLegacySource = macro.getSelectedId() <= 1;
        source.setEnabled(usesLegacySource);
        source.setAlpha(usesLegacySource ? 1.f : .45f);
        const bool allowShape = usesLegacySource && vectorMod::isBipolarSource(source.getSelectedId() - 1);
        shape.setEnabled(allowShape);
        shape.setAlpha(allowShape ? 1.f : .45f);
        repaint();
    }
    VectorSynth &synth;
    int slot;
    ComboBox source, macro, target, shape;
    Slider depth;
    const std::atomic<float> *sourceValue{}, *macroValue{}, *depthValue{};
    RangedAudioParameter *originalTarget{}, *oscillatorTarget{};
    std::unique_ptr<ChoiceAttachment> sourceLink, macroLink, shapeLink;
    std::unique_ptr<ParameterAttachment> targetLink, oscillatorTargetLink;
    std::unique_ptr<Attachment> depthLink;
};
class MatrixPanel final : public Component, private Timer
{
  public:
    explicit MatrixPanel(VectorSynth &p) : synth(p)
    {
        for (int i = 0; i < vectorMod::slots; ++i)
        {
            auto row = std::make_unique<MatrixRow>(p, i);
            addAndMakeVisible(*row);
            rows[size_t(i)] = std::move(row);
        }
        for (size_t i = 0; i < macros.size(); ++i)
        {
            auto& knob = macros[i];
            auto& response = macroCurves[i];
            const auto id = vectorMod::macroId(int(i));
            const auto responseId = vectorMod::macroCurveId(int(i));
            knob.setTitle("Macro " + String(int(i + 1)));
            knob.getProperties().set("parameterID", id);
            knob.setTooltip("Assign this control to one or more rows using Macro override.");
            response.setTitle(knob.getTitle() + " response");
            response.getProperties().set("parameterID", responseId);
            response.setTooltip("Positive values open early. Negative values open late. Double-click for a linear response.");
            for (auto* slider : {&knob, &response})
            {
                const bool level = slider == &knob;
                const auto colour = level ? amber : lilac;
                slider->setSliderStyle(Slider::LinearHorizontal);
                slider->setTextBoxStyle(Slider::TextBoxRight, false, level ? 57 : 79, 18);
                slider->setColour(Slider::trackColourId, colour);
                slider->setColour(Slider::thumbColourId, colour);
                slider->setColour(Slider::textBoxTextColourId, ink);
                slider->setColour(Slider::textBoxBackgroundColourId, surface);
                slider->setColour(Slider::textBoxOutlineColourId, Colours::transparentBlack);
                addAndMakeVisible(*slider);
            }
            knob.setTextValueSuffix(" %");
            macroLinks[i] = std::make_unique<Attachment>(p.state, id, knob);
            curveLinks[i] = std::make_unique<Attachment>(p.state, responseId, response);
            auto& name = macroLabels[i];
            name.setTitle(knob.getTitle() + " name");
            name.setText(knob.getTitle(), dontSendNotification);
            name.setFont(brand::font(13.f, true));
            name.setBorderSize({1, 4, 1, 4});
            name.setColour(Label::textColourId, amber);
            name.setColour(Label::backgroundColourId, Colour(0xff171d29));
            name.setColour(Label::outlineColourId, border);
            name.setColour(Label::textWhenEditingColourId, ink);
            name.setColour(Label::backgroundWhenEditingColourId, Colour(0xff171d29));
            name.setEditable(true, true, true);
            name.setTooltip("Click to name " + knob.getTitle() + ". Clear the name and press Enter to restore its number.");
            name.onTextChange = [this, i] {
                synth.setMacroName(int(i), macroLabels[i].getText());
                refresh();
                macroLabels[i].setText(macroHeading(i), dontSendNotification);
            };
            addAndMakeVisible(name);
        }
        routeView.setTitle("Macro route view");
        routeView.setTooltip("Show all routes or the destinations assigned to one Macro. This view does not change the patch.");
        routeView.addItem("All routes", 1);
        for (size_t i = 0; i < macros.size(); ++i)
            routeView.addItem(macros[i].getTitle(), int(i) + 2);
        routeView.setSelectedId(1, dontSendNotification);
        routeView.onChange = [this] { refreshRoutes(); };
        addAndMakeVisible(routeView);
        addDestination.setTitle("Add destination to focused macro");
        addDestination.setTextWhenNothingSelected("Add destination");
        addDestination.addItemList(vectorMod::allDestinations(), 1);
        addDestination.onChange = [this] { addFocusedRoute(); };
        addAndMakeVisible(addDestination);
        wave.addItemList({"Sine", "Triangle", "Ramp", "Square"}, 1);
        wave.setTitle("Voice LFO 2 waveform");
        rate.setTitle("Voice LFO 2 rate");
        phase.setTitle("Voice LFO 2 phase");
        fade.setTitle("Voice LFO 2 fade in");
        wave.getProperties().set("parameterID", "voiceLfoWave");
        rate.getProperties().set("parameterID", "voiceLfoRate");
        phase.getProperties().set("parameterID", "voiceLfoPhase");
        fade.getProperties().set("parameterID", "voiceLfoFade");
        for (auto* slider : {&rate, &phase, &fade})
        {
            slider->setSliderStyle(Slider::LinearHorizontal);
            slider->setTextBoxStyle(Slider::TextBoxRight, false, slider == &rate ? 61 : 51, 24);
            slider->setColour(Slider::textBoxTextColourId, ink);
            slider->setColour(Slider::textBoxBackgroundColourId, surface);
            slider->setColour(Slider::textBoxOutlineColourId, Colours::transparentBlack);
            addAndMakeVisible(*slider);
        }
        wave.setTooltip("Choose the waveform used by Voice LFO 2 routes and pulse-width modulation.");
        phase.setTooltip("Rotate the modulation cycle from 0 to 360 degrees. Double-click for zero.");
        fade.setTooltip("Time for a new voice to reach full Voice LFO 2 depth, including pulse-width motion. "
                        "The clock keeps running and legato carries the current fade. Double-click for zero.");
        addAndMakeVisible(wave);
        division.addItemList(vectorClock::divisions(), 1);
        division.setTitle("Voice LFO 2 clock division");
        division.getProperties().set("parameterID", "voiceLfoSync");
        division.setTooltip("Free runs in Hz. Synchronized cycles follow song tempo. One bar follows the current meter.");
        division.onChange = [this] { updateTimingControls(); };
        addAndMakeVisible(division);
        anchor.addItemList({"Note", "Grid"}, 1);
        anchor.setTitle("Voice LFO 2 anchor");
        anchor.getProperties().set("parameterID", "voiceLfoAnchor");
        anchor.setTooltip("Note restarts on each note and holds phase through legato. Grid aligns synced cycles to the running host.");
        addAndMakeVisible(anchor);
        divisionLink = std::make_unique<ChoiceAttachment>(p.state, "voiceLfoSync", division);
        updateTimingControls();
        waveLink = std::make_unique<ChoiceAttachment>(p.state, "voiceLfoWave", wave);
        anchorLink = std::make_unique<ChoiceAttachment>(p.state, "voiceLfoAnchor", anchor);
        rateLink = std::make_unique<Attachment>(p.state, "voiceLfoRate", rate);
        phaseLink = std::make_unique<Attachment>(p.state, "voiceLfoPhase", phase);
        fadeLink = std::make_unique<Attachment>(p.state, "voiceLfoFade", fade);
        rate.setTextValueSuffix(" Hz");
        phase.setTextValueSuffix(String::fromUTF8("°"));
        phase.setDoubleClickReturnValue(true, 0.);
        fade.setTextValueSuffix(" ms");
        fade.setDoubleClickReturnValue(true, 0.);
        refresh();
    }
    ~MatrixPanel() override { synth.showRouteActivity(false); }
    void visibilityChanged() override
    {
        synth.showRouteActivity(isVisible());
        if (isVisible())
        {
            refresh();
            startTimerHz(24);
        }
        else
            stopTimer();
    }
    void resized() override
    {
        wave.setBounds(304, 10, 82, 26);
        division.setBounds(392, 10, 91, 26);
        rate.setBounds(489, 8, 111, 30);
        anchor.setBounds(606, 10, 68, 26);
        phase.setBounds(680, 8, 103, 30);
        fade.setBounds(832, 8, 99, 30);
        macroStrip = {12, 45, getWidth() - 24, 69};
        auto cells = macroStrip.reduced(10, 4);
        for (size_t i = 0; i < macros.size(); ++i)
        {
            auto cell = cells.removeFromLeft(cells.getWidth() / int(macros.size() - i)).reduced(5, 0);
            macroLabels[i].setBounds(cell.removeFromTop(20).reduced(0, 1));
            macros[i].setBounds(cell.removeFromTop(20));
            macroCurves[i].setBounds(cell.withTrimmedLeft(64));
        }
        routeView.setBounds(69, 117, 196, 25);
        addDestination.setBounds(276, 117, 179, 25);
        refreshRoutes();
    }
    void paint(Graphics &g) override
    {
        drawPanel(g, getLocalBounds());
        drawType(g, "Modulation matrix", {16, 4, 196, 40}, brand::font(23, true), ink);
        drawType(g, "Voice LFO 2", {212, 6, 85, 34}, brand::font(14, true), lilac, Justification::centredRight);
        drawType(g, "Fade in", {788, 8, 42, 30}, brand::font(12.5f, true), muted);
        g.setColour(shell);
        g.fillRoundedRectangle(macroStrip.toFloat(), 5);
        for (const auto& curve : macroCurves)
            drawType(g, "Response", curve.getBounds().translated(-64, 0).withWidth(62), brand::font(12.5f), muted);
        drawType(g, "View", {17, 117, 47, 25}, brand::font(13.5f, true), muted);
        const auto count = String(shownRoutes) + (shownRoutes == 1 ? " route" : " routes");
        const auto free = String(blankRoutes) + (blankRoutes == 1 ? " blank slot" : " blank slots");
        drawType(g, count + "   /   " + free, {578, 117, 352, 25}, brand::mono(12.5f), muted, Justification::centredRight);
        drawType(g, "Source", {52, 145, 150, 20}, brand::font(14, true), muted);
        drawType(g, "Macro override", {214, 145, 113, 20}, brand::font(14, true), muted);
        drawType(g, "Destination", {338, 145, 155, 20}, brand::font(14, true), muted);
        drawType(g, "Source shape", {507, 145, 115, 20}, brand::font(14, true), muted);
        drawType(g, "Depth", {628, 145, 115, 20}, brand::font(14, true), muted);
        drawType(g, "Range", {766, 145, 77, 20}, brand::font(14, true), muted, Justification::centredRight);
        drawType(g, "Activity", {851, 145, 80, 20}, brand::font(14, true), muted, Justification::centred);
        if (shownRoutes == 0)
            drawType(g, blankRoutes > 0 ? "Add a destination to route this macro."
                                      : "All route slots are in use. Review them in All routes.",
                     {51, 176, 838, 30}, brand::font(14.f), muted);
    }
    void refresh()
    {
        auto next = synth.macroNames();
        if (next != shownMacroNames)
        {
            shownMacroNames = std::move(next);
            const auto selected = routeView.getSelectedId();
            for (size_t i = 0; i < macroLabels.size(); ++i)
            {
                macroLabels[i].setText(macroHeading(i), dontSendNotification);
                const auto slot = macros[i].getTitle();
                macros[i].setTooltip(shownMacroNames[i].isEmpty()
                    ? "Assign this control to one or more rows using Macro override."
                    : "Automate " + slot + " to move " + shownMacroNames[i] + ".");
                routeView.changeItemText(int(i) + 2, shownMacroNames[i].isEmpty()
                    ? slot : String(int(i) + 1) + "  " + shownMacroNames[i]);
            }
            routeView.setSelectedId(selected, dontSendNotification);
            for (auto& row : rows) row->setMacroNames(shownMacroNames);
        }
        refreshRoutes();
    }

  private:
    void updateTimingControls()
    {
        const bool free = division.getSelectedId() == 1;
        rate.setEnabled(free);
        anchor.setEnabled(!free);
    }
    String macroHeading(size_t i) const
    {
        return shownMacroNames[i].isEmpty() ? macros[i].getTitle() : shownMacroNames[i];
    }
    int focusedMacro() const noexcept { return std::max(0, routeView.getSelectedId() - 1); }
    void addFocusedRoute()
    {
        const auto item = addDestination.getSelectedId();
        addDestination.setSelectedId(0, dontSendNotification);
        if (const auto assignment = focusedMacro(); assignment > 0 && item > 0)
            if (const auto blank = std::find_if(rows.begin(), rows.end(), [](const auto& row) { return row->isBlank(); });
                blank != rows.end())
                (*blank)->assignMacro(assignment, item);
        refreshRoutes();
    }
    void refreshRoutes()
    {
        const auto assignment = focusedMacro();
        int visible = 0, free = 0;
        for (auto& row : rows)
        {
            const bool show = assignment == 0 || row->macroAssignment() == assignment;
            row->setVisible(show);
            if (show && getWidth() >= 24)
                row->setBounds(12, 166 + 27 * visible, getWidth() - 24, 24);
            visible += show ? 1 : 0;
            free += row->isBlank() ? 1 : 0;
        }
        addDestination.setEnabled(assignment > 0 && free > 0);
        addDestination.setTooltip(assignment == 0 ? "Focus a Macro to add a destination."
            : free == 0 ? "Every route slot is in use." : "Use a blank route slot at 0% depth.");
        if (shownRoutes != visible || blankRoutes != free)
        {
            shownRoutes = visible;
            blankRoutes = free;
            repaint();
        }
    }
    void timerCallback() override
    {
        refresh();
        for (auto &row : rows)
            if (row->isVisible()) row->repaint();
    }
    VectorSynth &synth;
    std::array<std::unique_ptr<MatrixRow>, vectorMod::slots> rows;
    std::array<Slider, vectorMod::macros> macros, macroCurves;
    std::array<std::unique_ptr<Attachment>, vectorMod::macros> macroLinks, curveLinks;
    std::array<Label, vectorMod::macros> macroLabels;
    VectorSynth::MacroNames shownMacroNames;
    Rectangle<int> macroStrip;
    ComboBox wave, division, anchor, routeView, addDestination;
    int shownRoutes = 0, blankRoutes = 0;
    std::unique_ptr<ChoiceAttachment> divisionLink;
    Slider rate, phase, fade;
    std::unique_ptr<ChoiceAttachment> waveLink, anchorLink;
    std::unique_ptr<Attachment> rateLink, phaseLink, fadeLink;
};

// Display the oscillator tuning and stereo positions from the same constants used by the voice engine.
class StackBankPlot final : public Component
{
  public:
    explicit StackBankPlot(VectorSynth &s) : synth(s)
    {
        setTitle("Stack tuning and stereo positions");
        setDescription("Seven oscillators. Horizontal position shows pitch in cents. Vertical position shows "
                       "stereo pan, including the widest active wheel sweep. Detune is relative to the wing's interval. "
                       "The center oscillator keeps the played fundamental.");
        detune = s.state.getRawParameterValue("stackDetune");
        curve = s.state.getRawParameterValue("stackDetuneCurve");
        width = s.state.getRawParameterValue("stackWidth");
        ripple = s.state.getRawParameterValue("rippleSaw");
    }
    float stereoSpread() const noexcept
    {
        const float original = width->load();
        return original + std::min(1.f, .01f * ripple->load() + synth.liveRippleOffset()) * (100.f - original);
    }
    float detuneCurve() const noexcept { return curve->load(); }
    void paint(Graphics &g) override
    {
        const auto area = getLocalBounds().toFloat();
        g.setColour(Colour(0xff111922));
        g.fillRoundedRectangle(area, 5);
        g.setColour(Colour(0xff2d4650));
        g.drawRoundedRectangle(area.reduced(.5f), 5, 1);
        const float pad = 25.f;
        const auto plot = area.reduced(pad, 23);
        const auto cy = plot.getCentreY(), cx = plot.getCentreX();
        const float spread = detune->load(), stereo = stereoSpread() * .01f;
        const auto positions = vectorStack::detuneLayout(detuneCurve());
        auto xp = [&](float c) { return cx + plot.getWidth() * .5f * (c / 70.f); };
        auto yp = [&](float pan) { return cy + plot.getHeight() * .5f * pan; };
        g.setFont(brand::mono(10.6f));
        g.setColour(muted);
        g.drawText("L", 3, roundToInt(plot.getY()) - 7, 15, 14, Justification::centred);
        g.drawText("R", 3, roundToInt(plot.getBottom()) - 7, 15, 14, Justification::centred);
        for (float c : {-70.f, -35.f, 0.f, 35.f, 70.f})
        {
            g.setColour(c == 0.f ? Colour(0xff4d6874) : Colour(0xff263540));
            g.drawLine(xp(c), plot.getY() - 4, xp(c), plot.getBottom() + 4, 1);
        }
        g.setColour(Colour(0xff45606a));
        g.drawLine(plot.getX(), cy, plot.getRight(), cy, 1);
        for (size_t i = 0; i < positions.size(); ++i)
        {
            const auto x = xp(spread * positions[i]),
                       y = yp(stereo * vectorStack::panPositions[i]);
            if (i == 3)
                continue;
            g.setColour(aqua.withAlpha(.38f));
            g.drawVerticalLine(roundToInt(x), jmin(y, cy), jmax(y, cy));
            g.setColour(aqua);
            g.fillEllipse(x - 3.6f, y - 3.6f, 7.2f, 7.2f);
        }
        g.setColour(panel);
        g.fillEllipse(cx - 6, cy - 6, 12, 12);
        g.setColour(lilac);
        g.drawEllipse(cx - 5.5f, cy - 5.5f, 11, 11, 1.4f);
        g.fillEllipse(cx - 2.8f, cy - 2.8f, 5.6f, 5.6f);
        g.setColour(muted);
        g.drawText("-70 ct", getLocalBounds().removeFromBottom(19).reduced(9, 0), Justification::centredLeft);
        g.drawText("+70 ct", getLocalBounds().removeFromBottom(19).reduced(9, 0), Justification::centredRight);
        g.setColour(lilac);
        g.drawText("Center", getLocalBounds().removeFromBottom(19), Justification::centred);
    }
    std::unique_ptr<AccessibilityHandler> createAccessibilityHandler() override
    {
        return std::make_unique<AccessibilityHandler>(*this, AccessibilityRole::image);
    }

  private:
    VectorSynth& synth;
    std::atomic<float> *detune = nullptr, *curve = nullptr;
    std::atomic<float> *width = nullptr;
    std::atomic<float> *ripple = nullptr;
};

class StackPanel final : public Component, private Timer
{
  public:
    explicit StackPanel(VectorSynth &s)
        : synth(s), plot(s), envelopeVelocity(s, "layerAFilterEnvVelocity", "Depth vel.", amber, envelopeVelocityTip),
          decayVelocity(s, "layerAFilterDecayVelocity", "Decay velocity", amber, decayVelocityTip),
          detuneCurve(s, "stackDetuneCurve", "Detune curve", aqua, detuneCurveTip),
          slopeMorph(s, "layerAFilterPoleMorph", "Slope morph", amber, slopeMorphTip),
          subDirect(s, "stackSubDirect", "Sub direct", lilac,
                    "Blend the centered sine past the Stack filter. Its amplitude envelope and output controls still apply."),
          subFadeIn(s, "stackSubFadeInMs", "Sub fade in", lilac,
                    "Fade in the centered sine at the start of each note. Overlapping legato notes continue the existing fade."),
          subStartPhase(s, "stackSubStartPhase", "Sub phase", lilac,
                        "Set where the centered sine starts on each new note. Overlapping legato notes continue the current cycle."),
          toneLowCut(s, "stackToneLowCutHz", "Tone low cut", aqua,
                     "Cut low frequencies from Layer A's oscillators before the main filter. The centered sine keeps its own routing."),
          wingFadeIn(s, "stackWingFadeInMs", "Wing fade in", aqua,
                     "Fade in the six detuned or harmonized saws at each new note. The center and sub start immediately. Overlapping legato notes continue the fade."),
          spacingControls(s, false, aqua)
    {
        static constexpr const char *ids[]{"stackMix", "stackDetune", "stackWidth", "stackPhase", "stackSub",
                                           "stackPM",  "stackRatio",  "stackDrive", "cutoff", "resonance", "rippleSaw",
                                           "rippleWheelDepth", "layerAFilterKeyTrack", "layerAPitchDrift", "layerAFilterDrive"};
        static constexpr const char *names[]{"Bank mix",  "Detune", "Stereo width", "Start phase", "Sub level",
                                             "Phase mod", "Ratio", "Ladder drive", "Cutoff", "Resonance", "Ripple Saw",
                                             "Ripple Wheel", "Key track", "Drift", "Filter drive"};
        static constexpr const char *tips[]{
            "Blend the existing Layer A oscillators with the center carrier and six detuned saws.",
            "Pitch offset of the outer saws in cents. The center stays on pitch.",
            "Place the six detuned saws across the stereo field. The center and sub stay centered.",
            "Move from a repeatable phase-locked attack toward evolving oscillator starts.",
            "Set the level of the centered sine sub at the chosen octave.",
            "Add phase modulation to the center carrier to bring out upper harmonics.",
            "Set the modulator frequency as a multiple of the carrier frequency.",
            "Drive the four-pole Stack filter input. Compare at the same listening level.",
            "Layer A filter cutoff. Its envelope and modulation routes remain active.",
            "Layer A filter resonance.",
            "Automate from rounded bass into stereo saws. LFO 1 sets the speed of the filter ripple.",
            "Set how far the MIDI mod wheel (CC1) can open Ripple Saw above its current automation value.",
            keyTrackingTip, pitchDriftTip,
            "Add soft saturation before the ladder. The centered sine sub skips this stage."};
        for (int i = 0; i < int(knobs.size()); ++i)
        {
            auto c = std::make_unique<Control>(s, ids[i], names[i],
                                               i < 4   ? aqua
                                               : i < 7 ? lilac
                                                       : amber,
                                               false, tips[i]);
            addAndMakeVisible(*c);
            knobs[size_t(i)] = std::move(c);
        }
        filterType.addItemList({"Low-pass", "Band-pass", "High-pass"}, 1);
        filterType.setTitle("Stack filter response");
        filterType.getProperties().set("parameterID", "filterMode");
        filterType.setTooltip("Select the Layer A filter response.");
        filterTypeLink = std::make_unique<ChoiceAttachment>(s.state, "filterMode", filterType);
        filterSlope.addItemList({"Original", "Steep"}, 1);
        filterSlope.setTitle("Stack filter slope");
        filterSlope.getProperties().set("parameterID", "layerAFilterSlope");
        filterSlope.setTooltip("Choose the Stack slope that Slope morph starts from.");
        filterSlopeLink = std::make_unique<ChoiceAttachment>(s.state, "layerAFilterSlope", filterSlope);
        filterBypass.setTitle("Bypass Stack filter");
        filterBypass.getProperties().set("parameterID", "layerAFilterBypass");
        filterBypass.setClickingTogglesState(true);
        filterBypass.setTooltip("Bypass the main Layer A filter and its drive.");
        filterBypassLink = std::make_unique<AudioProcessorValueTreeState::ButtonAttachment>(
            s.state, "layerAFilterBypass", filterBypass);
        addAndMakeVisible(envelopeVelocity);
        addAndMakeVisible(decayVelocity);
        addAndMakeVisible(detuneCurve);
        addAndMakeVisible(slopeMorph);
        addAndMakeVisible(spacingControls);
        addAndMakeVisible(subDirect);
        addAndMakeVisible(subFadeIn);
        addAndMakeVisible(subStartPhase);
        addAndMakeVisible(toneLowCut);
        addAndMakeVisible(wingFadeIn);
        subOctave.addItemList(vectorStack::subOctaveNames(), 1);
        subOctave.setTitle("Stack sub octave");
        subOctave.setComponentID("stackSubOctave");
        subOctave.getProperties().set("parameterID", "stackSubOctave");
        subOctave.setTooltip("Tune the centered sine one octave down or at the played pitch.");
        subOctaveLink = std::make_unique<ChoiceAttachment>(s.state, "stackSubOctave", subOctave);
        addAndMakeVisible(subOctave);
        wingIntervals.addItemList(vectorStack::wingIntervalNames(), 1);
        wingIntervals.setTitle("Stack Wing Intervals");
        wingIntervals.getProperties().set("parameterID", "stackWingIntervals");
        wingIntervals.setTooltip("Choose the musical intervals of the six stereo wings. The center saw and sub keep the played pitch.");
        wingIntervalsLink = std::make_unique<ChoiceAttachment>(s.state, "stackWingIntervals", wingIntervals);
        harmonySource.addItemList(vectorStack::harmonySourceNames(), 1);
        harmonySource.setTitle("Stack Harmony Source");
        harmonySource.getProperties().set("parameterID", "stackHarmonySource");
        harmonySource.setTooltip("Play the tuned wings with note velocity, pressure, timbre or the mod wheel. Velocity builds most on strong accents.");
        harmonySourceLink = std::make_unique<ChoiceAttachment>(s.state, "stackHarmonySource", harmonySource);
        auto styleHarmony = [&](Slider& slider, const char* id, const char* title, const char* tip)
        {
            slider.setTitle(title);
            slider.setComponentID(id);
            slider.getProperties().set("parameterID", id);
            slider.setTooltip(tip);
            slider.setSliderStyle(Slider::LinearHorizontal);
            slider.setTextBoxStyle(Slider::TextBoxRight, false, 55, 21);
            slider.setColour(Slider::trackColourId, aqua);
            slider.setColour(Slider::textBoxTextColourId, ink);
            slider.setColour(Slider::textBoxOutlineColourId, Colours::transparentBlack);
            slider.setColour(Slider::textBoxBackgroundColourId, Colours::transparentBlack);
            slider.setTextValueSuffix("%");
            slider.setDoubleClickReturnValue(true, 0.);
            return std::make_unique<Attachment>(s.state, id, slider);
        };
        harmonyLink = styleHarmony(harmony, "stackHarmonyMix", "Stack Harmony Mix",
                                   "Crossfade from the detuned unison wings into the selected intervals.");
        harmonyDepthLink = styleHarmony(harmonyDepth, "stackHarmonyDepth", "Stack Harmony Depth",
                                        "Set how much the selected MIDI source can add to the current Harmony Mix.");
        addAndMakeVisible(filterType);
        addAndMakeVisible(filterSlope);
        addAndMakeVisible(filterBypass);
        addAndMakeVisible(wingIntervals);
        addAndMakeVisible(harmony);
        addAndMakeVisible(harmonySource);
        addAndMakeVisible(harmonyDepth);
        addAndMakeVisible(plot);
        for (const auto &item : std::array<std::pair<int, const char *>, 4>{
                 {{30, "F#1  ·  46 Hz"}, {45, "A2  ·  110 Hz"}, {57, "A3  ·  220 Hz"}, {69, "A4  ·  440 Hz"}}})
            notes.addItem(String::fromUTF8(item.second), item.first + 1);
        notes.addItem(String::fromUTF8("F#m9  ·  chord"), chordOption);
        notes.setTitle("Stack audition pitch");
        notes.setTooltip("Compare the current sound on the same single note or five-note F-sharp minor ninth.");
        notes.onChange = [this]
        { audition.setButtonText(notes.getSelectedId() == chordOption ? "Play chord" : "Play note"); };
        defaultAudition(s.factoryProgramName(s.currentFactoryProgram()));
        audition.setTitle("Audition current voice");
        audition.setTooltip(
            "Play the selected note or chord through the instrument. The keys release automatically.");
        audition.onClick = [this]
        {
            release();
            const bool chord = notes.getSelectedId() == chordOption;
            if (chord)
            {
                held = {54, 57, 61, 64, 68};
                heldCount = int(held.size());
            }
            else
            {
                held[0] = notes.getSelectedId() - 1;
                heldCount = 1;
            }
            for (int i = 0; i < heldCount; ++i)
                synth.keyboardNote(held[size_t(i)], true, chord ? .66f : .78f);
            liftAt = Time::getMillisecondCounterHiRes() + (chord ? 950. : 650.);
            audition.setToggleState(true, dontSendNotification);
        };
        addAndMakeVisible(notes);
        addAndMakeVisible(audition);
        setTitle("Stack voice controls");
        model = s.state.getRawParameterValue("voiceModel");
        update();
        startTimerHz(20);
    }
    ~StackPanel() override
    {
        stopTimer();
        release();
    }
    void defaultAudition(const String &patch)
    {
        release();
        const bool chord = patch == "Stack / Aurora Ceiling" || patch == "Stack / Slow Bloom";
        notes.setSelectedId(chord ? chordOption : patch.startsWith("Stack /") ? 31 : 46, dontSendNotification);
        audition.setButtonText(chord ? "Play chord" : "Play note");
    }
    void visibilityChanged() override
    {
        if (!isShowing())
            release();
        else
            update();
    }
    void resized() override
    {
        const auto w = getWidth();
        auto head = getLocalBounds().removeFromTop(43);
        audition.setBounds(head.removeFromRight(93).reduced(1, 6));
        head.removeFromRight(5);
        notes.setBounds(head.removeFromRight(132).reduced(0, 6));
        auto body = getLocalBounds().withTrimmedTop(48);
        left = body.removeFromLeft(roundToInt(w * .515f));
        body.removeFromLeft(10);
        right = body;
        auto bank = left.reduced(13, 10);
        auto attack = bank.removeFromTop(34);
        attack.removeFromLeft(85);
        detuneCurve.setBounds(attack.removeFromRight(185));
        wingFadeIn.setBounds(attack.withTrimmedRight(7));
        plot.setBounds(bank.removeFromTop(85));
        bank.removeFromTop(7);
        auto harmonyRow = [&bank](ComboBox& choice, Slider& slider, Rectangle<int>& label, Rectangle<int>& amountLabel)
        {
            auto row = bank.removeFromTop(29);
            label = row.removeFromLeft(55);
            choice.setBounds(row.removeFromLeft(142).reduced(0, 2));
            row.removeFromLeft(13);
            amountLabel = row.removeFromLeft(51);
            slider.setBounds(row);
        };
        harmonyRow(wingIntervals, harmony, wingLabel, blendLabel);
        harmonyRow(harmonySource, harmonyDepth, sourceLabel, depthLabel);
        bank.removeFromTop(5);
        spacingControls.setBounds(bank.removeFromTop(27));
        bank.removeFromTop(4);
        auto row = bank.removeFromTop(jmin(153, bank.getHeight()));
        for (int i = 0; i < 4; ++i)
            knobs[size_t(i)]->setBounds(row.removeFromLeft(row.getWidth() / (5 - i)).reduced(3, 1));
        knobs[10]->setBounds(row.reduced(3, 1));
        auto tone = right.reduced(13, 10);
        tone.removeFromTop(29);
        auto bottom = tone.removeFromTop(25);
        subOctave.setBounds(bottom.removeFromRight(jmin(135, bottom.getWidth() / 2)).reduced(0, 2));
        subDirect.setBounds(bottom.withTrimmedRight(8));
        auto onset = tone.removeFromTop(25);
        subStartPhase.setBounds(onset.removeFromLeft(onset.getWidth() / 2).withTrimmedRight(7));
        subFadeIn.setBounds(onset.withTrimmedLeft(7));
        auto high = tone.removeFromTop(74);
        constexpr std::array harmonicKnobs{4, 5, 6, 11, 13};
        for (size_t i = 0; i < harmonicKnobs.size(); ++i)
            knobs[size_t(harmonicKnobs[i])]->setBounds(
                high.removeFromLeft(high.getWidth() / int(harmonicKnobs.size() - i)).reduced(4, 0));
        auto filterHead = tone.removeFromTop(30).reduced(0, 3);
        filterTitle = filterHead.removeFromLeft(65);
        filterBypass.setBounds(filterHead.removeFromRight(64));filterHead.removeFromRight(6);
        filterType.setBounds(filterHead.removeFromRight(100));
        filterHead.removeFromRight(7);
        filterSlope.setBounds(filterHead.removeFromRight(78));
        auto response = tone.removeFromTop(28);
        envelopeVelocity.setBounds(response.removeFromLeft(154));
        decayVelocity.setBounds(response.withTrimmedLeft(16));
        auto contour = tone.removeFromTop(25);
        slopeMorph.setBounds(contour.removeFromLeft(contour.getWidth() / 2).withTrimmedRight(8));
        toneLowCut.setBounds(contour.withTrimmedLeft(8));
        constexpr std::array filterKnobs{7, 8, 9, 12, 14};
        for (size_t i = 0; i < filterKnobs.size(); ++i)
            knobs[size_t(filterKnobs[i])]->setBounds(
                tone.removeFromLeft(tone.getWidth() / int(filterKnobs.size() - i)).reduced(4, 0));
    }
    void paint(Graphics &g) override
    {
        auto head = getLocalBounds().removeFromTop(43);
        drawType(g, "Stack voice", head.removeFromLeft(132), brand::font(23, true), ink);
        drawType(g, enabled ? "Layer A" : "Choose Stack to hear its saw bank",
                 head.withTrimmedRight(230), brand::font(14), enabled ? aqua : amber);
        drawPanel(g, left);
        drawPanel(g, right);
        auto a = left.reduced(14, 8).removeFromTop(29), b = right.reduced(14, 8).removeFromTop(29);
        drawType(g, "Saw bank", a.removeFromLeft(132), brand::font(19, true), ink);
        drawType(g, "Sub & harmonics", b, brand::font(19, true), ink);
        drawType(g, "Wings", wingLabel, brand::font(13.5f, true), muted);
        drawType(g, "Blend", blendLabel, brand::font(13.5f, true), muted);
        drawType(g, "Source", sourceLabel, brand::font(13.5f, true), muted);
        drawType(g, "Depth", depthLabel, brand::font(13.5f, true), muted);
        g.setColour(border);
        g.drawHorizontalLine(filterTitle.getY() - 5, filterTitle.getX(), right.getRight() - 13);
        drawType(g, "Filter", filterTitle, brand::font(17, true), ink);

    }
    void update()
    {
        const bool on = model && model->load() > .5f;
        const auto detune = synth.state.getRawParameterValue("stackDetune")->load();
        const auto width = plot.stereoSpread();
        const auto curve = plot.detuneCurve();
        const bool bypassed = synth.state.getRawParameterValue("layerAFilterBypass")->load() > .5f;
        if (!initial || on != enabled || bypassed != shownBypass)
        {
            initial = true;
            enabled = on;
            for (size_t i = 0; i < 8; ++i)
                knobs[i]->setEnabled(on);
            plot.setAlpha(on ? 1.f : .5f);
            shownBypass = bypassed;
            knobs[7]->setEnabled(on && !bypassed);
            knobs[8]->setEnabled(!bypassed);
            knobs[9]->setEnabled(!bypassed);
            knobs[10]->setEnabled(on);
            knobs[11]->setEnabled(on);
            knobs[12]->setEnabled(!bypassed);
            knobs[14]->setEnabled(!bypassed);
            envelopeVelocity.setEnabled(!bypassed);
            decayVelocity.setEnabled(!bypassed);
            filterSlope.setEnabled(!bypassed);
            slopeMorph.setEnabled(!bypassed);
            detuneCurve.setEnabled(on);
            wingIntervals.setEnabled(on);
            harmony.setEnabled(on);
            harmonySource.setEnabled(on);
            harmonyDepth.setEnabled(on);
            subDirect.setEnabled(on);
            subFadeIn.setEnabled(on);
            subStartPhase.setEnabled(on);
            subOctave.setEnabled(on);
            toneLowCut.setEnabled(on);
            wingFadeIn.setEnabled(on);
            repaint();
        }
        if (detune != shownDetune || width != shownWidth || curve != shownCurve)
        {
            shownDetune = detune;
            shownWidth = width;
            shownCurve = curve;
            plot.repaint();
        }
    }

  private:
    void release()
    {
        for (int i = 0; i < heldCount; ++i)
            synth.keyboardNote(held[size_t(i)], false);
        heldCount = 0;
        audition.setToggleState(false, dontSendNotification);
    }
    void timerCallback() override
    {
        if (heldCount > 0 && Time::getMillisecondCounterHiRes() >= liftAt)
            release();
        if (isShowing())
            update();
    }
    VectorSynth &synth;
    StackBankPlot plot;
    LayerSlider envelopeVelocity, decayVelocity, detuneCurve, slopeMorph, subDirect, subFadeIn, subStartPhase, toneLowCut, wingFadeIn;
    SawSpacingControls spacingControls;
    std::array<std::unique_ptr<Control>, 15> knobs;
    ComboBox wingIntervals, harmonySource, subOctave;
    Slider harmony, harmonyDepth;
    std::unique_ptr<ChoiceAttachment> wingIntervalsLink, harmonySourceLink, subOctaveLink;
    std::unique_ptr<Attachment> harmonyLink, harmonyDepthLink;
    Rectangle<int> wingLabel, blendLabel, sourceLabel, depthLabel;
    ComboBox notes;
    TabButton audition{"Play note"}, filterBypass{"Bypass"};
    ComboBox filterType, filterSlope;
    std::unique_ptr<ChoiceAttachment> filterTypeLink, filterSlopeLink;
    std::unique_ptr<AudioProcessorValueTreeState::ButtonAttachment> filterBypassLink;
    std::atomic<float> *model = nullptr;
    Rectangle<int> left, right, filterTitle;
    bool initial = false, enabled = false;
    static constexpr int chordOption = 1001;
    std::array<int, 5> held{};
    int heldCount = 0;
    bool shownBypass = false;
    double liftAt = 0;
    float shownDetune = -1, shownWidth = -1, shownCurve = 0.f;
};

class Surface final : public Component, private Timer
{
  public:
    explicit Surface(VectorSynth &s)
        : synth(s), left(s, 0), right(s, 1), cOsc(s, 2), dOsc(s, 3), filter(s, Section::filter),
          amp(s, Section::ampEnv), env(s, Section::filterEnv), filterB(s, Section::filter, true),
          ampB(s, Section::ampEnv, true), envB(s, Section::filterEnv, true), mod(s, Section::lfo),
          delay(s, Section::delay), sync(s, Section::sync), performance(s), matrixPanel(s), morphPanel(s), stackPanel(s), keyboard(s),
          volume(s, "output", "Output", aqua), mixA(s, "layerALevel", "A level", aqua),
          mixB(s, "layerBLevel", "B level", amber), driftA(s, "layerAPitchDrift", "Drift", aqua, pitchDriftTip),
          driftB(s, "layerBPitchDrift", "Drift", amber, pitchDriftTip), noisePanel(s), keyWidthPanel(s)
    {
        setOpaque(true);
        setLookAndFeel(&style);
        for (Component *c : std::initializer_list<Component *>{
                 &left,     &right,       &filter,    &amp,         &env,   &mod,   &delay, &sync,
                 &keyboard, &volume,      &presets,   &prev,        &next,  &tone,  &motion,
                 &perform,  &performance, &matrixTab, &matrixPanel, &morphTab, &morphPanel, &stackTab, &stackPanel,
                 &voiceModel, &lower, &higher, &compareA, &compareB, &copyPatch, &layerListen, &monoListen,
                 &copyTone, &pasteTone, &noiseButton, &keyWidthButton})
            addAndMakeVisible(c);
        for (Component *c : std::initializer_list<Component *>{&cOsc, &dOsc, &filterB, &ampB, &envB, &layerA,
                                                               &layerB, &mixA, &mixB, &driftA, &driftB})
            addAndMakeVisible(c);
        for (int i = 0; i < synth.factoryProgramCount(); ++i)
            presets.addItem(synth.factoryProgramName(i), i + 1);
        bandMode.addItemList({"Smooth", "Extended"}, 1);
        voiceModel.setTitle("Voice model");
        voiceModel.setComponentID("voiceModel");
        voiceModel.setTooltip(
            "Select Classic or Stack for Layer A. Open the Stack voice page to edit its sound.");
        voiceModel.getProperties().set("parameterID", "voiceModel");
        voiceModel.addItemList({"Classic", "Stack"}, 1);
        modelLink = std::make_unique<ChoiceAttachment>(synth.state, "voiceModel", voiceModel);
        voiceModel.onChange = [this] { stackPanel.update(); };
        stackTab.setTitle("Stack voice page");
        stackTab.setTooltip("Edit the saw bank, phase, sub and driven filter.");
        stackTab.onClick = [this] { page(5); };
        bandMode.setTitle("Oscillator bandwidth");
        bandMode.setTooltip(
            "Smooth uses the original octave bands. Extended retains additional upper partials below Nyquist.");
        addAndMakeVisible(bandMode);
        bandLink = std::make_unique<ChoiceAttachment>(synth.state, "oscillatorBandwidth", bandMode);
        presets.setTitle("Factory preset");
        presets.setSelectedItemIndex(synth.currentFactoryProgram(), dontSendNotification);
        presets.onChange = [this] {
            if (presets.getSelectedItemIndex() >= 0)
                selectProgram(presets.getSelectedItemIndex());
        };
        prev.onClick = [this] { changeProgram(-1); };
        next.onClick = [this] { changeProgram(1); };
        compareA.setTitle("Compare patch A");
        compareA.setTooltip("Hear and edit patch A. Each slot keeps its own edits.");
        compareB.setTitle("Compare patch B");
        compareB.setTooltip("Hear and edit patch B. The first switch copies patch A.");
        compareA.onClick = [this] { comparePatch(0); };
        compareB.onClick = [this] { comparePatch(1); };
        copyPatch.setTitle("Copy current patch to other slot");
        copyPatch.onClick = [this] { synth.copyComparisonToOtherSlot(); };
        updateComparisonButtons();
        tone.onClick = [this] { page(0); };
        motion.onClick = [this] { page(1); };
        perform.onClick = [this] { page(2); };
        matrixTab.onClick = [this] { page(3); };
        morphTab.setTitle("Timbre morph page");
        morphTab.onClick = [this] { page(4); };
        morphPanel.onEditKnobs = [this] { page(0); };
        lower.onClick = [this] { keyboard.transpose(-1); };
        higher.onClick = [this] { keyboard.transpose(1); };
        lower.setTitle("Lower keyboard octave");
        higher.setTitle("Raise keyboard octave");
        layerA.onClick = [this] { selectLayer(false); };
        layerB.onClick = [this] { selectLayer(true); };
        layerListen.setTitle("Solo edited layer");
        layerListen.setTooltip("Hear the layer under edit at its current level. Shared delay tails decay normally.");
        layerListen.setClickingTogglesState(true);
        layerListen.onClick = [this] { updateMonitor(); };
        monoListen.setTitle("Monitor in mono");
        monoListen.setTooltip("Preview the instrument's stereo output in mono, including its delay.");
        monoListen.setClickingTogglesState(true);
        monoListen.onClick = [this] { updateMonitor(); };
        copyTone.setTitle("Copy layer tone");
        pasteTone.setTitle("Paste layer tone");
        addChildComponent(noisePanel);
        addChildComponent(keyWidthPanel);
        noisePanel.setAlwaysOnTop(true);
        keyWidthPanel.setAlwaysOnTop(true);
        noiseButton.setTitle("Show layer noise controls");
        noiseButton.setTooltip("Open the Noise Level and Color controls for both layers.");
        noiseButton.setClickingTogglesState(true);
        noiseButton.onClick = [this] {
            noisePanel.setVisible(noiseButton.getToggleState());
            if (noisePanel.isVisible())
            {
                keyWidthButton.setToggleState(false, dontSendNotification);
                keyWidthPanel.setVisible(false);
            }
        };
        keyWidthButton.setTitle("Show key width controls");
        keyWidthButton.setTooltip("Set note-dependent stereo width and anchor the low partials of Classic unison.");
        keyWidthButton.setClickingTogglesState(true);
        keyWidthButton.onClick = [this] {
            keyWidthPanel.setVisible(keyWidthButton.getToggleState());
            if (keyWidthPanel.isVisible())
            {
                noiseButton.setToggleState(false, dontSendNotification);
                noisePanel.setVisible(false);
            }
        };
        copyTone.onClick = [this] {
            const auto layerB = editingLayerB();
            if (auto tone = synth.captureLayerTone(layerB))
            {
                copiedTone = std::move(tone);
                copiedLayerB = layerB;
                toneStatus = layerName(layerB) + " tone copied.";
            }
            else
                toneStatus = "Patch is changing. Copy again when ready.";
            updateToneActions();
            repaint();
        };
        pasteTone.onClick = [this] {
            if (!copiedTone) return;
            const auto layerB = editingLayerB();
            switch (synth.pasteLayerTone(layerB, *copiedTone))
            {
            case VectorSynth::LayerTonePaste::unchanged: toneStatus = layerName(layerB) + " already matches."; break;
            case VectorSynth::LayerTonePaste::pasted: toneStatus = "Pasted tone into " + layerName(layerB) + "."; break;
            case VectorSynth::LayerTonePaste::unisonLimited:
                toneStatus = "Layer A pasted. Base unison capped at four.";
                break;
            }
            repaint();
        };
        selectLayer(false);
        lastProgram=synth.currentFactoryProgram();const auto patch=synth.factoryProgramName(lastProgram);
        performance.showLift(patch.startsWith("Touch /"));
        page(patch == "Motion / Saw Current" || patch == "Bass / Low Ripple" ? 3 :
             voiceModel.getSelectedId()==2 ? 5 : patch.startsWith("Atlas /") ? 4 : patch.startsWith("Touch /") ? 2 :
             synth.state.getRawParameterValue("oscBSyncMix")->load() > 0.f ? 1 : 0);
        startTimerHz(24);
    }
    ~Surface() override
    {
        stopTimer();
        setLookAndFeel(nullptr);
    }
    void paint(Graphics &g) override
    {
        g.fillAll(shell);
        const auto h = Rectangle<int>(0, 0, canvasW, 74);
        g.setColour(Colour(0xff171d29));
        g.fillRect(h);
        g.setColour(border);
        g.drawHorizontalLine(73, 0, canvasW);
        auto mark = Rectangle<float>(19, 17, 40, 40);
        ColourGradient badge(Colour(0xff2e4150), mark.getTopLeft(), Colour(0xff343149), mark.getBottomRight(),
                             false);
        g.setGradientFill(badge);
        g.fillRoundedRectangle(mark, 9);
        Path a, b;
        a.startNewSubPath(26, 28);
        a.lineTo(36, 47);
        a.lineTo(48, 26);
        b.startNewSubPath(34, 27);
        b.lineTo(42, 42);
        b.lineTo(51, 26);
        line(g, b, lilac, 2.5f);
        line(g, a, aqua, 3.f);
        drawType(g, "Vector Poly", {70, 8, 208, 54}, brand::font(34.f, true), ink);
        drawType(g, "PRESET", {294, 7, 200, 17}, brand::mono(11.f), muted);
        if (synth.programIsEdited())
            drawType(g, "Edited", {566, 7, 68, 17}, brand::font(12.f), amber, Justification::centredRight);
        drawType(g, "VOICE ACTIVITY", {744, 8, 175, 17}, brand::mono(11.f), muted);
        const int active = synth.activeVoices();
        for (int i = 0; i < 16; ++i)
        {
            g.setColour(i < active ? aqua : Colour(0xff343d4e));
            g.fillRoundedRectangle(745 + i * 7.5f, 32, 4.6f, 11, 1);
        }
        drawType(g, String(active) + " / 16", {870, 25, 92, 23}, brand::mono(13.5f), ink,
                 Justification::centredRight);
        const float lr[]{synth.outputPeak(0), synth.outputPeak(1)};
        for (int c = 0; c < 2; ++c)
        {
            const float val = jlimit(0.f, 1.f, (Decibels::gainToDecibels(lr[c], -48.f) + 48.f) / 48.f);
            g.setColour(Colour(0xff2b3341));
            g.fillRoundedRectangle(745, 50 + c * 5.f, 215, 2.4f, 1);
            g.setColour(val > .87f ? amber : aqua);
            g.fillRoundedRectangle(745, 50 + c * 5.f, 215 * val, 2.4f, 1);
        }
        drawType(g, "Voice model", {15, 78, 82, 31}, brand::font(14, true), ink);
        if (activePage < 3)
        {
            drawType(g, morphPanel.editingCorner() ? "Corner " + morphPanel.editingLetter() : String("Layer"),
                     {15, 116, 62, 30}, brand::font(13.5f, true), muted);
            drawType(g, "Bandwidth", {773, 116, 77, 30}, brand::font(13.5f, true), muted);
        }
        drawType(g, "Monitor", {174, 510, 62, 24}, brand::font(13.5f, true), muted);
        if (toneStatus.isNotEmpty())
            drawType(g, toneStatus, {752, 510, 208, 24}, brand::font(12.f), muted);
        Graphics::ScopedSaveState sectionOffset(g);
        g.addTransform(AffineTransform::translation(0, 42));

        g.setColour(border);
        g.drawHorizontalLine(479, 14, 164);
        if (toneStatus.isEmpty())
            g.drawHorizontalLine(479, 656, canvasW - 14);
        drawType(g, "Octave", {85, 486, 76, 20}, brand::font(13.5f, true), muted, Justification::centred);
        drawType(g, "C" + String(keyboard.firstNote() / 12 - 1), {85, 508, 76, 25}, brand::mono(16), ink,
                 Justification::centred);
    }
    void resized() override
    {
        voiceModel.setBounds(99, 80, 101, 28);
        bandMode.setBounds(852, 116, 110, 30);
        prev.setBounds(294, 27, 30, 30);
        presets.setBounds(331, 27, 266, 30);
        next.setBounds(604, 27, 30, 30);
        compareA.setBounds(641, 27, 24, 30);
        compareB.setBounds(671, 27, 24, 30);
        copyPatch.setBounds(701, 27, 39, 30);
        layerA.setBounds(78, 116, 113, 30);
        layerB.setBounds(197, 116, 113, 30);
        mixA.setBounds(325, 116, 148, 30);
        mixB.setBounds(479, 116, 148, 30);
        driftA.setBounds(634, 116, 133, 30);
        driftB.setBounds(driftA.getBounds());
        left.setBounds(14, 157, 468, 145);
        right.setBounds(494, 157, 468, 145);
        tone.setBounds(211, 80, 138, 28);
        motion.setBounds(355, 80, 152, 28);
        perform.setBounds(513, 80, 111, 28);
        matrixTab.setBounds(630, 80, 124, 28);
        morphTab.setBounds(760, 80, 94, 28);
        stackTab.setBounds(860, 80, 102, 28);
        stackPanel.setBounds(14, 119, 948, 390);
        morphPanel.setBounds(14, 119, 948, 390);
        matrixPanel.setBounds(14, 119, 948, 390);
        performance.setBounds(14, 321, 948, 188);
        filter.setBounds(14, 321, 304, 188);
        amp.setBounds(329, 321, 310, 188);
        env.setBounds(650, 321, 312, 188);
        mod.setBounds(14, 321, 304, 188);
        sync.setBounds(329, 321, 310, 188);
        delay.setBounds(650, 321, 312, 188);
        volume.setBounds(12, 529, 67, 88);
        lower.setBounds(91, 580, 28, 25);
        higher.setBounds(126, 580, 28, 25);
        layerListen.setBounds(239, 510, 76, 23);
        monoListen.setBounds(322, 510, 56, 23);
        copyTone.setBounds(395, 510, 89, 23);
        pasteTone.setBounds(491, 510, 89, 23);
        noiseButton.setBounds(589, 510, 60, 23);
        noisePanel.setBounds(582, 386, 380, 118);
        keyWidthButton.setBounds(656, 510, 89, 23);
        keyWidthPanel.setBounds(582, 365, 380, 139);
        keyboard.setBounds(173, 535, 789, 81);
        cOsc.setBounds(left.getBounds());
        dOsc.setBounds(right.getBounds());
        filterB.setBounds(filter.getBounds());
        ampB.setBounds(amp.getBounds());
        envB.setBounds(env.getBounds());
    }

  private:
    void comparePatch(int slot)
    {
        if (synth.activeComparisonSlot() == slot)
            return;
        synth.selectComparisonSlot(slot);
        // A/B keeps the open editor page so the same controls stay under comparison.
        lastProgram = synth.currentFactoryProgram();
        presets.setSelectedItemIndex(lastProgram, dontSendNotification);
        stackPanel.defaultAudition(synth.factoryProgramName(lastProgram));
        morphPanel.refresh();
        updateComparisonButtons();
        page(activePage);
    }
    void updateComparisonButtons()
    {
        const int slot = synth.activeComparisonSlot();
        if (shownComparison == slot)
            return;
        shownComparison = slot;
        compareA.setToggleState(slot == 0, dontSendNotification);
        compareB.setToggleState(slot == 1, dontSendNotification);
        copyPatch.setButtonText(String::fromUTF8(slot == 0 ? "A→B" : "B→A"));
        copyPatch.setTooltip(slot == 0 ? "Replace patch B with a copy of A." : "Replace patch A with a copy of B.");
    }
    void selectProgram(int index)
    {
        synth.selectFactoryProgram(index);
        followProgram(index);
    }
    void followProgram(int index)
    {
        lastProgram = index;
        if (activePage == 3) matrixPanel.refresh();
        const auto patch = synth.factoryProgramName(index);
        stackPanel.defaultAudition(patch);
        morphPanel.refresh();
        if (patch == "Motion / Saw Current" || patch == "Bass / Low Ripple")
            page(3);
        else if (synth.state.getRawParameterValue("voiceModel")->load() > .5f)
            page(5);
        else if (patch.startsWith("Atlas /"))
            page(4);
        else if (patch.startsWith("Touch /"))
        {
            performance.showLift(true);
            page(2);
        }
        else if (synth.state.getRawParameterValue("oscBSyncMix")->load() > 0.f)
            page(1);
        else if (activePage == 5)
            page(0);
    }
    void changeProgram(int delta)
    {
        const int n = synth.factoryProgramCount();
        selectProgram((synth.currentFactoryProgram() + n + delta) % n);
        presets.setSelectedItemIndex(synth.currentFactoryProgram(), dontSendNotification);
    }
    void selectLayer(bool second)
    {
        secondLayer = second;
        layerA.setToggleState(!second, dontSendNotification);
        layerB.setToggleState(second, dontSendNotification);
        left.setVisible(!second);
        right.setVisible(!second);
        cOsc.setVisible(second);
        dOsc.setVisible(second);
        page(activePage);
    }
    void updateMonitor()
    {
        using Layer = VectorSynth::MonitorLayer;
        const bool second = editingLayerB();
        layerListen.setButtonText(second ? "Solo B" : "Solo A");
        const auto chosen = second ? Layer::layerB : Layer::layerA;
        synth.setEditorMonitoring(layerListen.getToggleState() ? chosen : Layer::mix, monoListen.getToggleState());
        updateToneActions();
    }
    bool editingLayerB() const noexcept { return activePage != 5 && secondLayer; }
    static String layerName(bool layerB) { return layerB ? "Layer B" : "Layer A"; }
    void updateToneActions()
    {
        const auto destination = layerName(editingLayerB());
        copyTone.setTooltip("Copy the shared oscillator, filter and envelope knobs from " + destination + ".");
        pasteTone.setEnabled(copiedTone.has_value());
        pasteTone.setTooltip(copiedTone ? "Paste the shared tone from " + layerName(copiedLayerB) + " into " + destination + "."
                                        : "Copy a layer tone before pasting.");
    }
    void page(int index)
    {
        activePage = index;
        stackTab.setToggleState(index == 5, dontSendNotification);
        stackPanel.setVisible(index == 5);
        if (index == 5)
            stackPanel.update();
        const bool matrix = index == 3;
        matrixTab.setToggleState(matrix, dontSendNotification);
        matrixPanel.setVisible(matrix);
        if (matrix) matrixPanel.refresh();
        const bool layers = index < 3;
        morphTab.setToggleState(index == 4, dontSendNotification);
        morphTab.setButtonText(morphPanel.editingCorner() && index != 4
                                   ? "Morph / " + morphPanel.editingLetter() : String("Morph XY"));
        morphPanel.setVisible(index==4);
        for (auto *c : std::initializer_list<Component *>{&layerA, &layerB, &mixA, &mixB, &bandMode})
            c->setVisible(layers);
        driftA.setVisible(layers && !secondLayer);
        driftB.setVisible(layers && secondLayer);
        left.setVisible(layers && !secondLayer);
        right.setVisible(layers && !secondLayer);
        cOsc.setVisible(layers && secondLayer);
        dOsc.setVisible(layers && secondLayer);
        if (layers)
        {
            left.updateWave();
            right.updateWave();
            cOsc.updateWave();
            dOsc.updateWave();
        }
        tone.setToggleState(index == 0, dontSendNotification);
        motion.setToggleState(index == 1, dontSendNotification);
        perform.setToggleState(index == 2, dontSendNotification);
        performance.setVisible(index == 2);
        for (auto *c : {&filter, &amp, &env})
            c->setVisible(index == 0 && !secondLayer);
        for (auto *c : {&filterB, &ampB, &envB})
            c->setVisible(index == 0 && secondLayer);
        for (auto *c : {&mod, &delay, &sync})
            c->setVisible(index == 1);
        updateMonitor();
        repaint();
    }
    void timerCallback() override
    {
        const int program=synth.currentFactoryProgram();
        if(program!=lastProgram)followProgram(program);
        presets.setSelectedItemIndex(program, dontSendNotification);
        updateComparisonButtons();
        repaint(566, 6, 398, 60);
        keyboard.repaint();
        repaint(85, 548, 76, 29);
        for (auto *oscillator : {&left, &right, &cOsc, &dOsc})
            if (oscillator->isVisible())
                oscillator->repaint(119, 9, 212, 31);
        for (auto *section : {&amp, &env, &ampB, &envB})
            if (section->isVisible())
                section->repaint(193, 9, 113, 29);
    }
    VectorSynth &synth;
    Style style;
    OscPanel left, right, cOsc, dOsc;
    Section filter, amp, env, filterB, ampB, envB, mod, delay, sync;
    Performance performance;
    MatrixPanel matrixPanel;
    vectorui::VectorMorphPanel morphPanel;
    StackPanel stackPanel;
    ComboBox voiceModel;
    std::unique_ptr<ChoiceAttachment> modelLink;
    TabButton stackTab{"Stack voice"};
    Keyboard keyboard;
    Control volume;
    LayerSlider mixA, mixB, driftA, driftB;
    NoisePanel noisePanel;
    KeyWidthPanel keyWidthPanel;
    bool secondLayer = false;
    int activePage = 0, lastProgram = -1, shownComparison = -1;
    TabButton layerA{"Layer A  /  A + B"}, layerB{"Layer B  /  C + D"};
    TabButton layerListen{"Solo A"}, monoListen{"Mono"};
    TabButton copyTone{"Copy tone"}, pasteTone{"Paste tone"};
    TabButton noiseButton{"Noise"}, keyWidthButton{"Key width"};
    std::optional<VectorSynth::LayerTone> copiedTone;
    bool copiedLayerB = false;
    String toneStatus;
    ComboBox presets, bandMode;
    std::unique_ptr<ChoiceAttachment> bandLink;
    TabButton prev{"Previous preset", true}, next{"Next preset", true}, tone{"Filter & envelopes"},
        motion{"Modulation & delay"}, perform{"Performance"}, matrixTab{"Routing matrix"}, morphTab{"Morph XY"},
        lower{"-"}, higher{"+"}, compareA{"A"}, compareB{"B"}, copyPatch{"Copy"};
};
class Editor final : public AudioProcessorEditor
{
  public:
    explicit Editor(VectorSynth &p) : AudioProcessorEditor(p), synth(p), surface(p)
    {
        setOpaque(true);
        addAndMakeVisible(surface);
        setResizable(true, true);
        setResizeLimits(780, 505, 1464, 948);
        if (auto *bounds = getConstrainer())
            bounds->setFixedAspectRatio((double)canvasW / canvasH);
        setSize(canvasW, canvasH);
        synth.setEditorOpen(true);
    }
    int getControlParameterIndex(Component& control) override
    {
        for(Component* c=&control;c && c!=this;c=c->getParentComponent())
            if(auto id=c->getProperties()["parameterID"].toString();id.isNotEmpty())
                if(auto* p=synth.state.getParameter(id))return p->getParameterIndex();
        return -1;
    }
    ~Editor() override { synth.setEditorOpen(false); }
    void paint(Graphics &g) override { g.fillAll(shell); }
    void resized() override
    {
        const float scale = jmin((float)getWidth() / canvasW, (float)getHeight() / canvasH);
        surface.setBounds(0, 0, canvasW, canvasH);
        surface.setTransform(AffineTransform::scale(scale).translated((getWidth() - canvasW * scale) * .5f,
                                                                      (getHeight() - canvasH * scale) * .5f));
    }

  private:
    VectorSynth &synth;
    Surface surface;
};
} // namespace
std::unique_ptr<juce::AudioProcessorEditor> makeVectorEditor(VectorSynth &synth)
{
    return std::make_unique<Editor>(synth);
}
} // namespace studio
