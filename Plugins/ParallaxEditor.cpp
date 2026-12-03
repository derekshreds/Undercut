#include "../Source/UI/BrandFonts.h"
#include "Parallax.h"
#include <cmath>

namespace studio::parallax
{
using namespace juce;
namespace
{
const Colour ink{0xff101519}, panel{0xff162024}, well{0xff10191c}, line{0xff344347};
const Colour paper{0xfff2f4ec}, quiet{0xffacbcbb}, mint{0xff85edc5};
const std::array<Colour, bandCount> colours{
    {Colour(0xfff2b276), Colour(0xffe49eb6), Colour(0xffa9a7fb), Colour(0xff71d1d4)}};
const std::array<String, bandCount> names{{"Low", "Low mid", "High mid", "Air"}};
using State = AudioProcessorValueTreeState;
float value(const Processor &p, const String &id)
{
    return p.state.getRawParameterValue(id)->load(std::memory_order_relaxed);
}
String crossID(int i)
{
    return "cross" + String(i + 1);
}
String frequency(float hz)
{
    return hz >= 1000.f
               ? String(hz / 1000.f, hz >= 10000.f ? 1 : 2).trimCharactersAtEnd("0").trimCharactersAtEnd(".") + "k"
               : String(roundToInt(hz));
}
String signedNumber(float n, int places)
{
    return (n > 0 ? "+" : "") + String(n, places);
}
void textAt(Graphics &g, const String &s, Rectangle<int> bounds, Font f, Colour c,
            Justification alignment = Justification::centredLeft)
{
    g.setColour(c);
    g.setFont(f);
    g.drawText(s, bounds, alignment, true);
}
void card(Graphics &g, Rectangle<int> area)
{
    const auto r = area.toFloat();
    g.setColour(panel);
    g.fillRoundedRectangle(r, 8.f);
    g.setColour(line.withAlpha(.8f));
    g.drawRoundedRectangle(r.reduced(.5f), 8.f, 1.f);
}
class Style final : public LookAndFeel_V4
{
  public:
    Style()
    {
        setColour(ComboBox::backgroundColourId, well);
        setColour(ComboBox::outlineColourId, line);
        setColour(ComboBox::textColourId, paper);
        setColour(TextButton::buttonColourId, well);
        setColour(TextButton::buttonOnColourId, mint.withMultipliedBrightness(.37f));
        setColour(TextButton::textColourOffId, quiet);
        setColour(TextButton::textColourOnId, paper);
        setColour(Slider::textBoxTextColourId, paper);
        setColour(Slider::textBoxOutlineColourId, Colours::transparentBlack);
        setColour(Slider::textBoxBackgroundColourId, Colours::transparentBlack);
        setColour(Slider::thumbColourId, mint);
        setColour(PopupMenu::backgroundColourId, panel);
        setColour(PopupMenu::textColourId, paper);
        setColour(PopupMenu::highlightedBackgroundColourId, line);
        setColour(PopupMenu::highlightedTextColourId, paper);
    }
    Font getComboBoxFont(ComboBox &) override { return brand::font(13, true); }
    Font getTextButtonFont(TextButton &, int height) override
    {
        return brand::font(height < 25 ? 11.f : 12.5f, true);
    }
    Font getLabelFont(Label &l) override
    {
        if (auto *slider = l.findParentComponentOfClass<Slider>())
            return brand::mono(slider->getProperties().getWithDefault("largeValue", false) ? 17.f : 11.3f);
        return l.getFont();
    }
    void drawButtonBackground(Graphics &g, Button &b, const Colour &base, bool over, bool down) override
    {
        const auto r = b.getLocalBounds().toFloat().reduced(.5f);
        g.setColour(base.brighter(down ? .18f : over ? .09f : 0.f));
        g.fillRoundedRectangle(r, 4.5f);
        g.setColour(b.hasKeyboardFocus(true) ? paper : b.getToggleState() ? base.brighter(.45f) : line);
        g.drawRoundedRectangle(r, 4.5f, 1.f);
    }
    void drawLinearSlider(Graphics &g, int x, int y, int w, int h, float position, float, float,
                          Slider::SliderStyle, Slider &s) override
    {
        const float mid = y + h * .5f, start = float(x), end = float(x + w);
        const auto accent = s.findColour(Slider::thumbColourId);
        const float zero = float(s.getPositionOfValue(jlimit(s.getMinimum(), s.getMaximum(), 0.)));
        g.setColour(line);
        g.fillRoundedRectangle(start, mid - 1.7f, end - start, 3.4f, 1.7f);
        g.setColour(accent.withAlpha(.75f));
        g.fillRoundedRectangle(jmin(position, zero), mid - 1.7f, std::abs(position - zero), 3.4f, 1.7f);
        if (s.getMinimum() < 0 && s.getMaximum() > 0)
        {
            g.setColour(quiet);
            g.drawVerticalLine(roundToInt(zero), mid - 4, mid + 4);
        }
        g.setColour(ink);
        g.fillEllipse(position - 5.5f, mid - 5.5f, 11, 11);
        g.setColour(accent);
        g.fillEllipse(position - 4.f, mid - 4.f, 8, 8);
    }
};
void identify(Component &control, const String &title)
{
    control.setTitle(title);
    control.setName(title);
}
void identifyParam(Component &control, const String &id)
{
    control.getProperties().set("parameterID", id);
}
void sliderStyle(Slider &s, const String &title, const String &tooltip, Colour accent)
{
    identify(s, title);
    s.setTooltip(tooltip);
    s.setSliderStyle(Slider::LinearHorizontal);
    s.setColour(Slider::thumbColourId, accent);
    s.setColour(Slider::textBoxOutlineColourId, line.withAlpha(.7f));
    s.setColour(Slider::textBoxBackgroundColourId, well);
    s.setColour(Slider::textBoxTextColourId, paper);
    s.setWantsKeyboardFocus(true);
}
std::array<float, 3> boundaries(const Processor &p)
{
    constexpr float ratio = 1.12246205f;
    const auto high = jmin(value(p, "cross3"), float((p.getSampleRate() > 0 ? p.getSampleRate() : 48000.) * .46));
    const auto mid = jmin(value(p, "cross2"), high / ratio);
    return {jmin(value(p, "cross1"), mid / ratio), mid, high};
}
class WidthGraph final : public Component, public SettableTooltipClient
{
  public:
    explicit WidthGraph(Processor &proc) : p(proc)
    {
        identify(*this, "Stereo width by frequency");
        setTooltip("Click a band to select it. Drag its dot vertically for width or a divider horizontally for "
                   "crossover frequency. Hold Shift for fine changes. Double-click a width dot for 100%.");
    }
    ~WidthGraph() override { endGesture(); }
    std::function<void(int)> select;
    int selected = 0;
    void paint(Graphics &g) override
    {
        auto field = plot();
        auto scales = boundaries(p);
        g.setColour(well);
        g.fillRoundedRectangle(field, 3.f);
        for (int tick : {-200, -100, 0, 100, 200})
        {
            auto y = widthY(float(tick));
            g.setColour(tick == 0 ? line.brighter(.18f) : line.withAlpha(.50f));
            g.drawHorizontalLine(roundToInt(y), field.getX(), field.getRight());
            textAt(g, String(tick), {0, roundToInt(y) - 7, roundToInt(field.getX()) - 5, 14}, brand::mono(10),
                   quiet, Justification::centredRight);
        }
        for (auto tick : {20, 100, 1000, 10000, 20000})
        {
            const float x = freqX(float(tick));
            g.setColour(line.withAlpha(.40f));
            g.drawVerticalLine(roundToInt(x), field.getY(), field.getBottom());
            textAt(g, frequency(float(tick)),
                   {jlimit(0, getWidth() - 35, roundToInt(x) - 17), roundToInt(field.getBottom()) + 3, 35, 16},
                   brand::mono(10), quiet, Justification::centred);
        }
        for (int i = 0; i < bandCount; ++i)
        {
            const float a = i == 0 ? field.getX() : freqX(scales[size_t(i - 1)]),
                        b = i == 3 ? field.getRight() : freqX(scales[size_t(i)]);
            const auto active = value(p, bandID(i, "Bypass")) < .5f;
            const auto c = active ? colours[size_t(i)] : quiet.darker(.3f);
            const auto width = value(p, bandID(i, "Width"));
            const float y = widthY(width), zero = widthY(0), cx = (a + b) * .5f;
            g.setColour(c.withAlpha(i == selected ? .085f : .036f));
            g.fillRect(Rectangle<float>(a, field.getY(), b - a, field.getHeight()));
            if (std::abs(y - zero) > 1)
            {
                ColourGradient shade(c.withAlpha(active ? .40f : .13f), cx, y, c.withAlpha(.055f), cx, zero, false);
                g.setGradientFill(shade);
                g.fillRect(Rectangle<float>(a + 1, jmin(y, zero), jmax(0.f, b - a - 2), std::abs(y - zero)));
            }
            g.setColour(c);
            g.drawLine(a + 1, y, b - 1, y, i == selected ? 2.6f : 1.6f);
            g.setColour(well);
            g.fillEllipse(cx - 5.5f, y - 5.5f, 11, 11);
            g.setColour(c);
            g.drawEllipse(cx - 4.7f, y - 4.7f, 9.4f, 9.4f, i == selected ? 2.3f : 1.5f);
            if (i == selected)
            {
                g.setColour(c);
                g.fillEllipse(cx - 1.8f, y - 1.8f, 3.6f, 3.6f);
            }
            if (i < 3)
            {
                g.setColour(quiet.withAlpha(.66f));
                g.drawVerticalLine(roundToInt(b), field.getY(), field.getBottom());
                Path grip;
                grip.startNewSubPath(b - 3.8f, field.getY());
                grip.lineTo(b + 3.8f, field.getY());
                grip.lineTo(b, field.getY() + 5);
                grip.closeSubPath();
                g.fillPath(grip);
            }
        }
    }
    void mouseMove(const MouseEvent &e) override
    {
        setMouseCursor(!plot().expanded(3).contains(e.position) ? MouseCursor::NormalCursor
                       : hitCross(e.position.x) >= 0            ? MouseCursor::LeftRightResizeCursor
                                                                : MouseCursor::UpDownResizeCursor);
    }
    void mouseDown(const MouseEvent &e) override
    {
        endGesture();
        if (!e.mods.isLeftButtonDown() || !plot().expanded(3).contains(e.position))
            return;
        crossing = hitCross(e.position.x);
        const auto edges = boundaries(p);
        if (crossing < 0)
        {
            int i = 0;
            while (i < 3 && e.position.x > freqX(edges[size_t(i)]))
                ++i;
            if (select)
                select(i);
            id = bandID(i, "Width");
        }
        else
            id = crossID(crossing);
        initial = crossing < 0 ? value(p, id) : edges[size_t(crossing)];
    }
    void mouseDrag(const MouseEvent &e) override
    {
        if (id.isEmpty() || e.getDistanceFromDragStart() < 2)
            return;
        auto *parameter = p.state.getParameter(id);
        if (!begun)
        {
            parameter->beginChangeGesture();
            begun = true;
        }
        const float fine = e.mods.isShiftDown() ? .16f : 1.f;
        float v = initial;
        if (crossing < 0)
            v -= 400.f * e.getDistanceFromDragStartY() / plot().getHeight() * fine;
        else
        {
            const auto edges = boundaries(p);
            const auto &range = parameter->getNormalisableRange();
            const float lo =
                crossing == 0 ? range.start : jmax(range.start, edges[size_t(crossing - 1)] * 1.12246205f);
            const float hi =
                crossing == 2 ? jmin(range.end, float((p.getSampleRate() > 0 ? p.getSampleRate() : 48000.) * .46))
                              : jmin(range.end, edges[size_t(crossing + 1)] / 1.12246205f);
            v = initial * std::pow(1000.f, float(e.getDistanceFromDragStartX()) / plot().getWidth() * fine);
            if (hi >= lo)
                v = jlimit(lo, hi, v);
        }
        parameter->setValueNotifyingHost(parameter->convertTo0to1(v));
        repaint();
    }
    void mouseUp(const MouseEvent &) override { endGesture(); }
    void mouseDoubleClick(const MouseEvent &e) override
    {
        if (!plot().contains(e.position) || hitCross(e.position.x) >= 0)
            return;
        endGesture();
        auto *par = p.state.getParameter(bandID(selected, "Width"));
        par->beginChangeGesture();
        par->setValueNotifyingHost(par->getDefaultValue());
        par->endChangeGesture();
        repaint();
    }
    void visibilityChanged() override
    {
        if (!isShowing())
            endGesture();
    }

  private:
    Processor &p;
    String id;
    int crossing = -1;
    float initial = 0;
    bool begun = false;
    Rectangle<float> plot() const
    {
        return getLocalBounds()
            .toFloat()
            .withTrimmedLeft(32)
            .withTrimmedTop(8)
            .withTrimmedRight(12)
            .withTrimmedBottom(20);
    }
    float freqX(float hz) const
    {
        auto f = plot();
        return f.getX() + f.getWidth() * std::log(jlimit(20.f, 20000.f, hz) / 20.f) / std::log(1000.f);
    }
    float widthY(float width) const
    {
        auto f = plot();
        return f.getCentreY() - width / 400.f * f.getHeight();
    }
    int hitCross(float x) const
    {
        auto edges = boundaries(p);
        for (int i = 0; i < 3; ++i)
            if (std::abs(x - freqX(edges[size_t(i)])) <= 5.5f)
                return i;
        return -1;
    }
    void endGesture()
    {
        if (begun && id.isNotEmpty())
            p.state.getParameter(id)->endChangeGesture();
        id.clear();
        begun = false;
    }
};
class StereoScope final : public Component
{
  public:
    explicit StereoScope(Processor &proc) : p(proc)
    {
        identify(*this, "Stereo vectorscope");
        setDescription("Post-monitor left and right audio. A vertical trace is mono, a horizontal trace is "
                       "opposite polarity. The adjacent meters show output sample peaks.");
        identify(zoom, "Scope magnification");
        zoom.setTooltip("Display magnification. Auto fits the measured trace to the field. Output level and "
                        "correlation stay independent of this setting.");
        zoom.addItem("Auto", 1);
        for (int i = 0; i < 6; ++i)
            zoom.addItem(String(1 << i) + String::fromUTF8("×"), i + 2);
        zoom.setSelectedId(1, dontSendNotification);
        zoom.onChange = [this] { repaint(); };
        addAndMakeVisible(zoom);
        identify(hold, "Hold scope");
        hold.setButtonText("Hold");
        hold.setClickingTogglesState(true);
        hold.setTooltip("Hold the vectorscope, correlation and output peak readings. Audio continues.");
        hold.onClick = [this]
        {
            hold.setButtonText(hold.getToggleState() ? "Held" : "Hold");
            repaint();
        };
        addAndMakeVisible(hold);
        identify(correlation, "Output correlation");
        correlation.setJustificationType(Justification::centredRight);
        correlation.setFont(brand::mono(14.f));
        correlation.setColour(Label::textColourId, mint);
        addAndMakeVisible(correlation);
        correlation.setText(String::fromUTF8("—"), dontSendNotification);
    }
    void update(const MeterFrame &frame)
    {
        if (hold.getToggleState())
            return;
        meter = frame;
        ScopeFrame fresh;
        if (p.readScope(fresh) && fresh.count > 0 && (!valid || fresh.sequence != latestSequence))
        {
            float maximumSquare = 0.f;
            for (int i = 0; i < jlimit(0, ScopeFrame::size, fresh.count); ++i)
            {
                const float left = fresh.left[size_t(i)], right = fresh.right[size_t(i)];
                maximumSquare = jmax(maximumSquare, (left * left + right * right) * .5f);
            }
            const auto peak = std::sqrt(maximumSquare);
            const auto fit = jlimit(.25f, 32.f, .82f / jmax(.001f, peak));
            autoScale = valid && fit > autoScale ? autoScale + .12f * (fit - autoScale) : fit;
            latestSequence = fresh.sequence;
            valid = true;
            history[size_t(next)] = fresh;
            next = (next + 1) % int(history.size());
            count = jmin(int(history.size()), count + 1);
        }
        const bool signal = jmax(meter.peakDb[0], meter.peakDb[1]) > -70.f;
        const auto reading = signal ? signedNumber(jlimit(-1.f, 1.f, meter.correlation), 2) : String::fromUTF8("—");
        if (reading != correlation.getText())
            correlation.setText(reading, dontSendNotification);
        correlation.setColour(Label::textColourId, signal && meter.correlation < -.05f ? colours[0] : mint);
        repaint();
    }
    void resized() override
    {
        zoom.setBounds(getWidth() - 126, 10, 66, 24);
        hold.setBounds(getWidth() - 56, 10, 45, 24);
        correlation.setBounds(getWidth() - 77, getHeight() - 65, 65, 23);
    }
    void paint(Graphics &g) override
    {
        const int w = getWidth(), h = getHeight();
        card(g, getLocalBounds());
        textAt(g, "Stereo field", {14, 8, w - 134, 27}, brand::font(15, true), paper);
        const auto box =
            getLocalBounds().toFloat().reduced(14, 0).withTrimmedRight(26).withTrimmedTop(41).withTrimmedBottom(69);
        const float radius = jmax(12.f, jmin(box.getWidth() * .5f - 16.f, box.getHeight() * .5f - 2.f));
        const auto centre = box.getCentre();
        const auto circle = Rectangle<float>(2 * radius, 2 * radius).withCentre(centre);
        g.setColour(well);
        g.fillEllipse(circle);
        for (float fraction : {.33f, .66f, 1.f})
        {
            g.setColour(line.withAlpha(fraction == 1 ? .94f : .62f));
            g.drawEllipse(Rectangle<float>(2 * radius * fraction, 2 * radius * fraction).withCentre(centre), 1.f);
        }
        for (auto angle : {0.f, .25f, .5f, .75f})
        {
            const auto dx = std::cos(angle * MathConstants<float>::pi) * radius,
                       dy = std::sin(angle * MathConstants<float>::pi) * radius;
            g.setColour(line.withAlpha(.65f));
            g.drawLine(centre.x - dx, centre.y - dy, centre.x + dx, centre.y + dy);
        }
        const float diagonal = radius * .70710678f;
        textAt(g, "L", {roundToInt(centre.x - diagonal) - 20, roundToInt(centre.y - diagonal) - 9, 15, 15},
               brand::mono(10), quiet, Justification::centred);
        textAt(g, "R", {roundToInt(centre.x + diagonal) + 5, roundToInt(centre.y - diagonal) - 9, 15, 15},
               brand::mono(10), quiet, Justification::centred);
        const float magnification =
            zoom.getSelectedId() == 1 ? autoScale : float(1 << jlimit(0, 5, zoom.getSelectedId() - 2));
        {
            Graphics::ScopedSaveState clip(g);
            Path region;
            region.addEllipse(circle);
            g.reduceClipRegion(region, AffineTransform());
            for (int age = count - 1; age >= 0; --age)
            {
                const auto &frame = history[size_t((next - 1 - age + int(history.size())) % int(history.size()))];
                Path path;
                for (int i = 0; i < jlimit(0, ScopeFrame::size, frame.count); ++i)
                {
                    const float x =
                        centre.x + (frame.right[size_t(i)] - frame.left[size_t(i)]) * .5f * radius * magnification;
                    const float y =
                        centre.y - (frame.right[size_t(i)] + frame.left[size_t(i)]) * .5f * radius * magnification;
                    if (i == 0)
                        path.startNewSubPath(x, y);
                    else
                        path.lineTo(x, y);
                }
                g.setColour(mint.withAlpha(age == 0 ? .94f : .38f * std::pow(.65f, float(age - 1))));
                g.strokePath(path, PathStrokeType(age == 0 ? 1.4f : 1.f));
            }
        }
        const float meterHeight = jlimit(40.f, 146.f, box.getHeight() - 25.f);
        const float meterTop = centre.y - meterHeight * .5f - 6.f;
        for (int channel = 0; channel < 2; ++channel)
        {
            const float mx = float(w - 31 + 8 * channel);
            const float level = jlimit(0.f, 1.f, (meter.peakDb[size_t(channel)] + 54.f) / 54.f);
            g.setColour(line.withAlpha(.7f));
            g.fillRoundedRectangle(mx, meterTop, 4.f, meterHeight, 2.f);
            if (level > 0.f)
            {
                g.setColour(meter.peakDb[size_t(channel)] >= 0 ? colours[0] : mint.withAlpha(.8f));
                g.fillRoundedRectangle(mx, meterTop + meterHeight * (1 - level), 4.f, meterHeight * level, 2.f);
            }
            textAt(g, channel == 0 ? "L" : "R",
                   {roundToInt(mx) - 3, roundToInt(meterTop + meterHeight) + 2, 10, 14}, brand::mono(10), quiet,
                   Justification::centred);
        }
        const int left = 14, right = w - 14, top = h - 60;
        textAt(g, "Correlation", {left, top, right - 70, 17}, brand::font(12.4f, true), paper);
        const float y = float(h - 35);
        auto colourAt = [&](float v) { return v < 0 ? colours[0] : mint; };
        for (int index = 0; index <= 32; ++index)
        {
            const float x = left + (right - left) * index / 32.f, normalized = index / 16.f - 1.f;
            g.setColour(colourAt(normalized).withAlpha(index % 8 == 0 ? .84f : .38f));
            g.drawVerticalLine(roundToInt(x), y - (index % 8 == 0 ? 3 : 1.5f), y + 2);
        }
        if (jmax(meter.peakDb[0], meter.peakDb[1]) > -70.f)
        {
            const float pos =
                jlimit(float(left), float(right), float(left) + (right - left) * .5f * (1 + meter.correlation));
            g.setColour(colourAt(meter.correlation));
            g.fillRoundedRectangle(pos - 2, y - 7, 4, 13, 2);
        }
        textAt(g, "-1", {left, h - 28, 26, 15}, brand::mono(10), quiet);
        textAt(g, "0", {w / 2 - 15, h - 28, 30, 15}, brand::mono(10), quiet, Justification::centred);
        textAt(g, "+1", {right - 26, h - 28, 26, 15}, brand::mono(10), quiet, Justification::centredRight);
    }

  private:
    Processor &p;
    ComboBox zoom;
    TextButton hold;
    Label correlation;
    MeterFrame meter;
    std::array<ScopeFrame, 7> history{};
    int next = 0, count = 0;
    unsigned latestSequence = 0;
    bool valid = false;
    float autoScale = 1.f;
};

class BandControls final : public Component
{
  public:
    BandControls(Processor &proc, int i) : p(proc), band(i)
    {
        const auto accent = colours[size_t(i)];
        const String tips[]{"Original side level. 100% preserves the stereo image, 0% folds it to mono and "
                            "negative width reverses the sides.",
                            "Move this band left or right while preserving its mono sum.",
                            "Generate a decorrelated side signal from this band's mid. The generated side cancels "
                            "when summed to mono.",
                            "Recover original side into the mono sum as width narrows below 100%. At zero width, "
                            "+100% chooses the original left channel and -100% chooses the right.",
                            "Reduce excess Low-band Side while keeping its Mid. At 100%, the guard aims to keep Side energy at or below Mid energy."};
        const String fields[]{"Width", "Pan", "Generate", "Recover"};
        for (int n = 0; n < shownSliders(); ++n)
        {
            auto &s = sliders[size_t(n)];
            const bool guard = n == 4;
            const auto id = guard ? String("bassSideGuard") : bandID(i, fields[n]);
            const auto title = guard ? titles[size_t(n)] : names[size_t(band)] + " " + titles[size_t(n)].toLowerCase();
            sliderStyle(s, title, tips[n], accent);
            s.getProperties().set("largeValue", true);
            identifyParam(s, id);
            s.setTextBoxStyle(Slider::TextBoxAbove, false, 85, 23);
            addAndMakeVisible(s);
            attachments[size_t(n)] = std::make_unique<State::SliderAttachment>(p.state, id, s);
            s.textFromValueFunction = [guard](double v) {
                if (guard && v == 0.) return String("Off");
                return (std::abs(v - std::round(v)) < .045 ? String(roundToInt(v)) : String(v, 1)) + "%";
            };
            s.valueFromTextFunction = [](const String &v) { return v.getDoubleValue(); };
            if (guard) s.setDoubleClickReturnValue(true, 0.);
            s.updateText();
        }
        auto setup = [&](TextButton &b, const String &field, const String &visible, const String &tip)
        {
            identify(b, names[size_t(band)] + " " + field.toLowerCase());
            identifyParam(b, bandID(i, field));
            b.setButtonText(visible);
            b.setTooltip(tip);
            b.setClickingTogglesState(true);
            b.setColour(TextButton::buttonOnColourId, accent.withMultipliedBrightness(.42f));
            addAndMakeVisible(b);
        };
        setup(solo, "Solo", "Solo band", "Listen to this band. Multiple bands can be soloed together.");
        setup(bypass, "Bypass", "Bypass band", "Pass this band through at its original width, pan and level.");
        soloBinding = std::make_unique<State::ButtonAttachment>(p.state, bandID(i, "Solo"), solo);
        bypassBinding = std::make_unique<State::ButtonAttachment>(p.state, bandID(i, "Bypass"), bypass);
    }
    void update(const MeterFrame &m)
    {
        const float d = m.bandDb[size_t(band)], c = m.bandCorrelation[size_t(band)];
        String newText = d <= -70.f ? String::fromUTF8("—") : signedNumber(c, 2);
        const auto limits = boundaries(p);
        String range = (band == 0 ? String("Below ") + frequency(limits[0])
                                  : frequency(limits[size_t(band - 1)]) +
                                        (band == 3 ? String(" and above")
                                                   : String::fromUTF8(" – ") + frequency(limits[size_t(band)])));
        if (band != 3)
            range += " Hz";
        else
            range = frequency(limits[2]) + " Hz and above";
        if (newText != measured || range != bandRange)
        {
            measured = newText;
            bandRange = range;
            repaint();
        }
    }
    void resized() override
    {
        const int width = getWidth(), height = getHeight(), right = width - 14;
        bypass.setBounds(right - 91, 10, 91, 25);
        solo.setBounds(bypass.getX() - 82, 10, 75, 25);
        const auto count = shownSliders();
        for (int i = 0; i < count; ++i)
        {
            int left = 12 + (width - 24) * i / count, end = 12 + (width - 24) * (i + 1) / count;
            sliders[size_t(i)].setBounds(left + 8, 68 + (height > 132 ? 4 : 0), end - left - 16,
                                         height - 76 - (height > 132 ? 4 : 0));
        }
    }
    void paint(Graphics &g) override
    {
        const int w = getWidth(), h = getHeight();
        const auto accent = colours[size_t(band)];
        card(g, getLocalBounds());
        g.setColour(accent);
        g.fillRoundedRectangle(15, 15, 5, 15, 2.5f);
        textAt(g, names[size_t(band)], {27, 8, 90, 28}, brand::font(17, true), paper);
        const int after = band == 0 ? 69 : band == 3 ? 72 : 106;
        textAt(g, bandRange, {after, 9, 136, 26}, brand::mono(11.3f), quiet);
        if (w > 670)
            textAt(g, "Correlation  " + measured, {after + 158, 10, 159, 25}, brand::font(12), quiet);
        g.setColour(line);
        g.drawHorizontalLine(42, 14.f, float(w - 14));
        const auto count = shownSliders();
        for (int i = 0; i < count; ++i)
        {
            const int left = 12 + (w - 24) * i / count, end = 12 + (w - 24) * (i + 1) / count;
            if (i > 0)
            {
                g.setColour(line.withAlpha(.78f));
                g.drawVerticalLine(left, 51.f, float(h - 12));
            }
            textAt(g, titles[size_t(i)], {left, 46, end - left, 19}, brand::font(12.6f, true), quiet,
                   Justification::centred);
        }
    }

  private:
    int shownSliders() const noexcept { return band == 0 ? 5 : 4; }
    Processor &p;
    int band;
    String measured = String::fromUTF8("—"), bandRange;
    const std::array<String, 5> titles{{"Width", "Pan", "Generate side", "Side recovery", "Bass side guard"}};
    std::array<Slider, 5> sliders;
    TextButton solo, bypass;
    std::array<std::unique_ptr<State::SliderAttachment>, 5> attachments;
    std::unique_ptr<State::ButtonAttachment> soloBinding, bypassBinding;
};
class Editor final : public AudioProcessorEditor, private Timer
{
  public:
    explicit Editor(Processor &proc) : AudioProcessorEditor(proc), p(proc), scope(p), graph(p)
    {
        setLookAndFeel(&style);
        setOpaque(true);
        identify(presets, "Imaging preset");
        presets.setTooltip(
            "Recall a factory imaging preset. The header indicates when the current preset has been edited.");
        for (int i = 0; i < p.getNumPrograms(); ++i)
            presets.addItem(p.getProgramName(i), i + 1);
        presets.addSeparator();
        presets.addItem("Restore current preset", p.getNumPrograms() + 1);
        presets.onChange = [this]
        {
            const int id = presets.getSelectedId();
            if (id > 0)
            {
                p.setCurrentProgram(id > p.getNumPrograms() ? p.getCurrentProgram() : id - 1);
                update();
            }
        };
        addAndMakeVisible(presets);
        identify(monitor, "Imager monitor");
        identifyParam(monitor, "monitor");
        auto *modes = dynamic_cast<AudioParameterChoice *>(p.state.getParameter("monitor"));
        if (modes)
            monitor.addItemList(modes->choices, 1);
        monitor.setTooltip("Choose the full program, its side component, newly generated side, or the difference "
                           "from the original.");
        addAndMakeVisible(monitor);
        monitorBinding = std::make_unique<State::ComboBoxAttachment>(p.state, "monitor", monitor);
        sliderStyle(output, "Output trim", "Final output gain in dB.", mint);
        identifyParam(output, "outputDb");
        output.setTextBoxStyle(Slider::TextBoxRight, false, 62, 24);
        addAndMakeVisible(output);
        outputBinding = std::make_unique<State::SliderAttachment>(p.state, "outputDb", output);
        output.textFromValueFunction = [](double v) { return String(v, 1) + " dB"; };
        output.updateText();
        addAndMakeVisible(scope);
        addAndMakeVisible(graph);
        graph.select = [this](int i) { select(i); };
        for (int i = 0; i < bandCount; ++i)
        {
            auto &button = tabs[size_t(i)];
            identify(button, "Select " + names[size_t(i)].toLowerCase() + " band");
            button.setButtonText(names[size_t(i)]);
            button.setTooltip("Show " + names[size_t(i)].toLowerCase() +
                              " width, pan, generated side, recovery and audition.");
            button.setColour(TextButton::buttonOnColourId, colours[size_t(i)].withMultipliedBrightness(.42f));
            button.onClick = [this, i] { select(i); };
            addAndMakeVisible(button);
            bands[size_t(i)] = std::make_unique<BandControls>(p, i);
            addChildComponent(*bands[size_t(i)]);
        }
        const String crosses[]{"Low / low mid crossover", "Low mid / high mid crossover",
                               "High mid / air crossover"};
        for (int i = 0; i < 3; ++i)
        {
            auto &s = crossovers[size_t(i)];
            const auto id = crossID(i);
            sliderStyle(s, crosses[i],
                        "Set crossover frequency in Hz. The chart shows the effective frequencies, with at least "
                        "one sixth of an octave between adjacent crossovers.",
                        colours[size_t(i)]);
            identifyParam(s, id);
            s.setTextBoxStyle(Slider::TextBoxRight, false, 54, 21);
            addAndMakeVisible(s);
            crossBindings[size_t(i)] = std::make_unique<State::SliderAttachment>(p.state, id, s);
            s.textFromValueFunction = [](double v) { return String(roundToInt(v)); };
            s.updateText();
        }
        p.setScopeActive(true);
        select(0);
        setResizable(true, true);
        setResizeLimits(704, 444, 1500, 960);
        setSize(908, 548);
        update();
        startTimerHz(30);
    }
    ~Editor() override
    {
        stopTimer();
        p.setScopeActive(false);
        setLookAndFeel(nullptr);
    }
    void visibilityChanged() override { p.setScopeActive(isShowing()); }
    int getControlParameterIndex(Component &c) override
    {
        for (auto *k = &c; k != nullptr; k = k->getParentComponent())
            if (auto id = k->getProperties()["parameterID"].toString(); id.isNotEmpty())
                if (auto *par = p.state.getParameter(id))
                    return par->getParameterIndex();
        return -1;
    }
    void resized() override
    {
        const int w = getWidth(), h = getHeight(), margin = w < 780 ? 12 : 18, gap = 10;
        const int head = 67, foot = jlimit(124, 162, h / 4);
        const int trimW = w < 780 ? 107 : 139, monitorW = w < 780 ? 126 : 149, presetW = w < 780 ? 156 : 199;
        monitor.setBounds(w - margin - monitorW, 29, monitorW, 27);
        presets.setBounds(monitor.getX() - gap - presetW, 29, presetW, 27);
        output.setBounds(presets.getX() - gap - trimW, 29, trimW, 27);
        auto content = Rectangle<int>(margin, head, w - 2 * margin, h - head - margin);
        auto controls = content.removeFromBottom(foot);
        content.removeFromBottom(gap);
        int left = jlimit(236, 490, roundToInt(content.getWidth() * .365f));
        scope.setBounds(content.removeFromLeft(left));
        content.removeFromLeft(gap);
        chart = content;
        const int tabTop = chart.getY() + 36, tabsW = chart.getWidth() - 24;
        for (int i = 0; i < 4; ++i)
        {
            int x = chart.getX() + 12 + i * tabsW / 4;
            tabs[size_t(i)].setBounds(x, tabTop, (i + 1) * tabsW / 4 - i * tabsW / 4 - 3, 25);
            bands[size_t(i)]->setBounds(controls);
        }
        graph.setBounds(chart.withTrimmedTop(69).withTrimmedBottom(55).reduced(6, 0));
        const int row = chart.getBottom() - 31;
        for (int i = 0; i < 3; ++i)
        {
            int x = chart.getX() + 12 + tabsW * i / 3;
            crossovers[size_t(i)].setBounds(x, row, tabsW * (i + 1) / 3 - tabsW * i / 3 - 6, 22);
        }
    }
    void paint(Graphics &g) override
    {
        const int margin = getWidth() < 780 ? 12 : 18;
        g.fillAll(ink);
        const float x = float(margin + 2), y = 17.f;
        // Two frequency-band silhouettes share one centre, like the mid and side axes.
        for (int i = 0; i < 3; ++i)
        {
            Path mark;
            const float a = x + 5.f * i;
            mark.startNewSubPath(a, y + 20);
            mark.lineTo(a + 10, y);
            mark.lineTo(a + 16, y + 9);
            mark.lineTo(a + 6, y + 29);
            g.setColour(i == 2 ? mint.withAlpha(.66f) : mint.withAlpha(i == 0 ? .92f : .48f));
            g.strokePath(mark, PathStrokeType(1.7f));
        }
        textAt(g, "Parallax", {margin + 39, 8, 160, 32}, brand::font(26, true), paper);
        textAt(g, "Four-band stereo imager", {margin + 40, 39, 183, 16}, brand::font(11.4f), quiet);
        textAt(g, "Output trim", output.getBounds().translated(2, -18).withHeight(17), brand::font(11.2f, true),
               quiet);
        textAt(g, p.programIsEdited() ? String::fromUTF8("Preset  ·  edited") : "Preset",
               presets.getBounds().translated(2, -18).withHeight(17), brand::font(11.2f, true), quiet);
        textAt(g, "Monitor", monitor.getBounds().translated(2, -18).withHeight(17), brand::font(11.2f, true),
               quiet);
        card(g, chart);
        textAt(g, "Width by frequency", chart.reduced(13, 0).withHeight(36), brand::font(15, true), paper);
        textAt(g, soloBands.isEmpty() ? String("%") : String::fromUTF8("Solo  ·  ") + soloBands,
               chart.reduced(13, 0).withTrimmedLeft(154).withHeight(36), brand::mono(11),
               soloBands.isEmpty() ? quiet : mint, Justification::centredRight);
        textAt(g, "Crossovers  /  Hz", {chart.getX() + 14, chart.getBottom() - 52, chart.getWidth() - 28, 17},
               brand::font(11.5f, true), quiet);
    }

  private:
    Processor &p;
    Style style;
    StereoScope scope;
    WidthGraph graph;
    ComboBox presets, monitor;
    Slider output;
    std::array<TextButton, bandCount> tabs;
    std::array<std::unique_ptr<BandControls>, bandCount> bands;
    std::array<Slider, 3> crossovers;
    std::unique_ptr<State::ComboBoxAttachment> monitorBinding;
    std::unique_ptr<State::SliderAttachment> outputBinding;
    std::array<std::unique_ptr<State::SliderAttachment>, 3> crossBindings;
    Rectangle<int> chart;
    MeterFrame meter;
    int current = 0;
    String soloBands;
    void select(int band)
    {
        current = jlimit(0, bandCount - 1, band);
        graph.selected = current;
        for (int i = 0; i < bandCount; ++i)
        {
            tabs[size_t(i)].setToggleState(current == i, dontSendNotification);
            if (bands[size_t(i)])
                bands[size_t(i)]->setVisible(current == i);
        }
        if (bands[size_t(current)])
            bands[size_t(current)]->update(meter);
        graph.repaint();
    }
    void update()
    {
        presets.setSelectedId(p.getCurrentProgram() + 1, dontSendNotification);
        StringArray soloed;
        for (int i = 0; i < bandCount; ++i)
        {
            const auto &name = names[size_t(i)];
            const bool solo = value(p, bandID(i, "Solo")) >= .5f;
            const bool bypassed = value(p, bandID(i, "Bypass")) >= .5f;
            if (solo)
                soloed.add(name);
            const auto status = bypassed ? "  B" : "";
            auto &tab = tabs[size_t(i)];
            const auto caption = name + status;
            if (tab.getButtonText() != caption)
                tab.setButtonText(caption);
        }
        auto soloSummary = soloed.joinIntoString(", ");
        if (soloSummary != soloBands)
        {
            soloBands = soloSummary;
            repaint(chart.withHeight(36));
        }
        p.getMeters(meter);
        scope.update(meter);
        bands[size_t(current)]->update(meter);
        graph.repaint();
        repaint(0, 0, getWidth(), 65);
    }
    void timerCallback() override
    {
        const auto visible = isShowing();
        p.setScopeActive(visible);
        if (visible)
            update();
    }
};
} // namespace
std::unique_ptr<AudioProcessorEditor> makeEditor(Processor &p)
{
    return std::make_unique<Editor>(p);
}
} // namespace studio::parallax
