#include "MeridianEditor.h"
#include "../Source/UI/BrandFonts.h"
#include "Meridian.h"
#include "MeridianState.h"
#include <cmath>
#include <juce_gui_extra/juce_gui_extra.h>
#include <map>
#include <optional>

namespace studio::meridian
{
using namespace juce;
namespace
{
const Colour shell{0xff16131c}, card{0xff211c28}, well{0xff17151e}, line{0xff3b3444}, paper{0xfff1f3ed},
    soft{0xffb3aebc}, mint{0xff84e6c6}, violet{0xffbca4e6};
const std::array<Colour, 4> pigments{
    {Colour(0xffedaa8b), Colour(0xffdca1ca), Colour(0xffaaace7), Colour(0xff81d4c0)}};
const String separator = String::fromUTF8("  ·  ");
String frameText(int frame, const Sample& sample, bool frames)
{
    return frames ? String(frame) : String(frame * 1000. / sample.sampleRate, 3);
}
std::optional<int> parseFrame(const String& input, int previous, const Sample& sample, bool frames)
{
    const auto text = input.trim();
    if (text == frameText(previous, sample, frames)) return previous;
    if (text.isEmpty() || !text.containsAnyOf("0123456789") ||
        !text.containsOnly(frames ? "0123456789" : "0123456789.") ||
        text.indexOfChar('.') != text.lastIndexOfChar('.'))
        return {};
    const auto value = text.getDoubleValue() * (frames ? 1. : sample.sampleRate / 1000.);
    return std::isfinite(value) && value >= 0. && value <= sample.pcm.getNumSamples() + .50001
        ? std::optional<int>(roundToInt(value)) : std::nullopt;
}
const char *groupKeys = "ZXCVASDFQWER1234";
using ValueState = AudioProcessorValueTreeState;
void words(Graphics &g, const String &s, Rectangle<int> r, float size, Colour colour, bool bold = false,
           Justification align = Justification::centredLeft)
{
    g.setFont(brand::font(size, bold));
    g.setColour(colour);
    g.drawText(s, r, align, true);
}
void mono(Graphics &g, const String &s, Rectangle<int> r, float size, Colour colour,
          Justification align = Justification::centredLeft)
{
    g.setFont(brand::mono(size));
    g.setColour(colour);
    g.drawText(s, r, align, true);
}
void panel(Graphics &g, Rectangle<int> r)
{
    g.setColour(card);
    g.fillRoundedRectangle(r.toFloat(), 7.f);
    g.setColour(line);
    g.drawRoundedRectangle(r.toFloat().reduced(.5f), 7.f, 1.f);
}
void identity(Component &c, const String &name)
{
    c.setTitle(name);
    c.setName(name);
}
void button(TextButton &c, const String &name, const String &tip)
{
    identity(c, name);
    c.setTooltip(tip);
    c.setWantsKeyboardFocus(true);
}
void combo(ComboBox &c, const String &name, const String &tip)
{
    identity(c, name);
    c.setTooltip(tip);
    c.setWantsKeyboardFocus(true);
}
void field(TextEditor &c, const String &name, const String &tip)
{
    identity(c, name);
    c.setTooltip(tip);
    c.setSelectAllWhenFocused(true);
    c.setJustification(Justification::centred);
    c.setInputRestrictions(14, "0123456789.");
    c.setFont(brand::mono(12));
}
int endOf(const Layer &l)
{
    return !l.sample ? 0 : l.endFrame < 0 ? l.sample->pcm.getNumSamples() : l.endFrame;
}
String padNumber(int i)
{
    return String(i + 1).paddedLeft('0', 2);
}
String note(int pad)
{
    return MidiMessage::getMidiNoteName(firstNote + pad, true, true, 3);
}
String duration(double seconds)
{
    if (seconds < 1.)
        return String(seconds * 1000., seconds < .01 ? 1 : 0) + " ms";
    return String(seconds, seconds < 10 ? 2 : 1) + " s";
}
String rangeLabel(const Pad &p, int i)
{
    if (!isPositiveAndBelow(i, int(p.layers.size())))
        return {};
    auto &l = p.layers[size_t(i)];
    int n = 0, ordinal = 0;
    for (int j = 0; j < int(p.layers.size()); ++j)
    {
        auto &other = p.layers[size_t(j)];
        if (other.velocityLow == l.velocityLow && other.velocityHigh == l.velocityHigh)
        {
            ++n;
            if (j == i)
                ordinal = n;
        }
    }
    return "Vel " + String(l.velocityLow) + String::fromUTF8("–") + String(l.velocityHigh) +
           (n > 1 ? separator + "RR " + String(ordinal) + "/" + String(n) : String());
}
bool sampleFiles(const StringArray &files)
{
    return !files.isEmpty() && files.size() <= maxLayers &&
           std::all_of(files.begin(), files.end(),
                       [](const String &f) { return File(f).hasFileExtension("wav;aif;aiff"); });
}

class Skin final : public LookAndFeel_V4
{
  public:
    Skin()
    {
        setColour(ComboBox::backgroundColourId, well);
        setColour(ComboBox::outlineColourId, line);
        setColour(ComboBox::textColourId, paper);
        setColour(TextButton::buttonColourId, well);
        setColour(TextButton::textColourOffId, soft);
        setColour(TextButton::buttonOnColourId, Colour(0xff304d49));
        setColour(TextButton::textColourOnId, mint);
        setColour(TextEditor::backgroundColourId, well);
        setColour(TextEditor::textColourId, paper);
        setColour(TextEditor::outlineColourId, line);
        setColour(TextEditor::focusedOutlineColourId, mint);
        setColour(PopupMenu::backgroundColourId, card);
        setColour(PopupMenu::textColourId, paper);
        setColour(PopupMenu::highlightedBackgroundColourId, Colour(0xff36534f));
        setColour(PopupMenu::highlightedTextColourId, paper);
    }
    Font getComboBoxFont(ComboBox &) override { return brand::font(12.5f, true); }
    Font getTextButtonFont(TextButton &, int h) override { return brand::font(h <= 24 ? 11.4f : 12.5f, true); }
    Font getLabelFont(Label &l) override
    {
        if (l.findParentComponentOfClass<Slider>())
            return brand::mono(11.4f);
        return l.getFont();
    }
    void drawButtonBackground(Graphics &g, Button &b, const Colour &colour, bool hover, bool down) override
    {
        auto r = b.getLocalBounds().toFloat().reduced(.5f);
        g.setColour(colour.brighter(down ? .16f : hover ? .08f : 0.f));
        g.fillRoundedRectangle(r, 4.5f);
        g.setColour(b.hasKeyboardFocus(true) ? paper : b.getToggleState() ? mint.withAlpha(.68f) : line);
        g.drawRoundedRectangle(r, 4.5f, 1.f);
    }
    void drawLinearSlider(Graphics &g, int x, int y, int w, int h, float position, float, float,
                          Slider::SliderStyle, Slider &s) override
    {
        float cy = y + h * .5f;
        auto accent = s.findColour(Slider::thumbColourId);
        g.setColour(line);
        g.fillRoundedRectangle(float(x), cy - 1.6f, float(w), 3.2f, 1.6f);
        float zero = float(s.getPositionOfValue(jlimit(s.getMinimum(), s.getMaximum(), 0.)));
        g.setColour(accent.withAlpha(.78f));
        g.fillRoundedRectangle(jmin(zero, position), cy - 1.6f, std::abs(position - zero), 3.2f, 1.6f);
        g.setColour(accent);
        g.fillEllipse(position - 4.4f, cy - 4.4f, 8.8f, 8.8f);
    }
};
void slider(Slider &s, const String &name, const String &tip, Colour tint, int numberWidth)
{
    identity(s, name);
    s.setTooltip(tip);
    s.setSliderStyle(Slider::LinearHorizontal);
    s.setTextBoxStyle(Slider::TextBoxRight, false, numberWidth, 22);
    s.setColour(Slider::thumbColourId, tint);
    s.setColour(Slider::textBoxTextColourId, paper);
    s.setColour(Slider::textBoxOutlineColourId, line);
    s.setColour(Slider::textBoxBackgroundColourId, well);
    s.setWantsKeyboardFocus(true);
}
void param(Component &c, RangedAudioParameter &p)
{
    c.getProperties().set("meridianParameter", p.getParameterIndex());
}
void valueText(Slider &s, String unit, int decimals)
{
    s.textFromValueFunction = [unit, decimals](double v)
    {
        auto number = decimals > 0 && std::abs(v - std::round(v)) >= .5 * std::pow(10., -decimals)
                          ? String(v, decimals).trimCharactersAtEnd("0").trimCharactersAtEnd(".")
                          : String(roundToInt(v));
        return number + (unit == "%" ? unit : " " + unit);
    };
    s.valueFromTextFunction = [](const String &v) { return v.trim().getDoubleValue(); };
    s.updateText();
}
class PadControls final : public Component
{
  public:
    PadControls(Processor &p, int index) : pad(index)
    {
        const char *fields[]{"gain", "pan", "tune", "velocity", "attack", "decay", "sustain", "release"};
        const char *units[]{"dB", "%", "st", "%", "ms", "ms", "%", "ms"};
        for (size_t i = 0; i < values.size(); ++i)
        {
            auto &s = values[i];
            auto id = padID(pad, fields[i]);
            auto *parameter = p.state.getParameter(id);
            jassert(parameter);
            slider(s, parameter->getName(150), labels[i], i < 4 ? mint : violet, i == 2 ? 62 : 59);
            param(s, *parameter);
            addAndMakeVisible(s);
            links[i] = std::make_unique<ValueState::SliderAttachment>(p.state, id, s);
            valueText(s, units[i], i == 0 || i == 2 || i == 4 ? 2 : 1);
            s.setDoubleClickReturnValue(true, parameter->convertFrom0to1(parameter->getDefaultValue()));
        }
        auto toggle = [&](TextButton &b, const char *fieldName, const String &label, const String &tip)
        {
            auto id = padID(pad, fieldName);
            auto *parameter = p.state.getParameter(id);
            button(b, parameter->getName(150), tip);
            param(b, *parameter);
            b.setButtonText(label);
            b.setClickingTogglesState(true);
            addAndMakeVisible(b);
            return std::make_unique<ValueState::ButtonAttachment>(p.state, id, b);
        };
        gateLink = toggle(gate, "gate", "Gate",
                          "Release this pad when its MIDI note ends. In one-shot mode the sample plays through.");
        reverseLink =
            toggle(reverse, "reverse", "Reverse", "Play the trimmed region from its end toward its start.");
        auto groupId = padID(pad, "choke");
        auto *group = p.state.getParameter(groupId);
        combo(choke, group->getName(150),
              "An incoming hit cuts off other pads assigned to the same choke group.");
        param(choke, *group);
        choke.addItem("Choke off", 1);
        for (int i = 1; i <= 8; ++i)
            choke.addItem("Choke " + String(i), i + 1);
        addAndMakeVisible(choke);
        chokeLink = std::make_unique<ValueState::ComboBoxAttachment>(p.state, groupId, choke);
        auto outId = padID(pad, "output");
        auto *route = p.state.getParameter(outId);
        combo(output, route->getName(150),
              "Route this pad to Main or an enabled auxiliary output. Disabled host outputs play through Main.");
        param(output, *route);
        output.addItemList({"Main", "Aux 1", "Aux 2", "Aux 3"}, 1);
        addAndMakeVisible(output);
        outputLink = std::make_unique<ValueState::ComboBoxAttachment>(p.state, outId, output);
    }
    void name(String s)
    {
        title = std::move(s);
        repaint();
    }
    void resized() override
    {
        int w = getWidth(), h = getHeight(), right = w - 12;
        output.setBounds(right - 79, 8, 79, 23);
        choke.setBounds(output.getX() - 101, 8, 95, 23);
        reverse.setBounds(choke.getX() - 76, 8, 70, 23);
        gate.setBounds(reverse.getX() - 54, 8, 48, 23);
        int start = 38, row = (h - start - 5) / 2;
        for (int i = 0; i < 8; ++i)
        {
            int col = i % 4;
            auto a = 12 + (w - 24) * col / 4, b = 12 + (w - 24) * (col + 1) / 4;
            values[size_t(i)].setBounds(a + 2, start + (i / 4) * row + 15, b - a - 11, jmax(19, row - 17));
        }
    }
    void paint(Graphics &g) override
    {
        panel(g, getLocalBounds());
        auto left = getLocalBounds().reduced(12, 0).withHeight(36).withRight(gate.getX() - 7);
        words(g, "Pad " + padNumber(pad) + " / " + title, left, 15.5f, paper, true);
        g.setColour(line);
        g.drawHorizontalLine(36, 12.f, float(getWidth() - 12));
        const int row = (getHeight() - 43) / 2;
        for (int i = 0; i < 8; ++i)
        {
            auto s = values[size_t(i)].getBounds();
            words(g, labels[size_t(i)], {s.getX(), 38 + (i / 4) * row, s.getWidth(), 17}, 11.7f, soft, true);
        }
    }

  private:
    int pad;
    String title;
    const std::array<String, 8> labels{
        {"Gain", "Pan", "Tune", "Velocity depth", "Attack", "Decay", "Sustain", "Release"}};
    std::array<Slider, 8> values;
    std::array<std::unique_ptr<ValueState::SliderAttachment>, 8> links;
    TextButton gate, reverse;
    ComboBox choke, output;
    std::unique_ptr<ValueState::ButtonAttachment> gateLink, reverseLink;
    std::unique_ptr<ValueState::ComboBoxAttachment> chokeLink, outputLink;
};
class PadCell final : public Button, public FileDragAndDropTarget
{
  public:
    explicit PadCell(int p) : Button("Pad " + padNumber(p)), pad(p)
    {
        setWantsKeyboardFocus(true);
        setMouseCursor(MouseCursor::PointingHandCursor);
        onClick = [this]
        {
            if (tap)
                tap(pad);
        };
    }
    std::function<void(int, float, bool)> down;
    std::function<void()> up;
    std::function<void(int)> tap, options;
    std::function<void(juce::Point<int>, bool)> across;
    std::function<void(int, const StringArray &)> dropped;
    void configure(String title, int count, bool selected)
    {
        caption = std::move(title);
        layers = count;
        chosen = selected;
        identity(*this, "Pad " + padNumber(pad) + " " + caption);
        setToggleState(chosen, dontSendNotification);
        setTooltip("Pad " + padNumber(pad) + " / MIDI " + String(firstNote + pad) + " / key " +
                   String::charToString(groupKeys[pad]) +
                   ". Shift-click selects silently. Drop WAV or AIFF files to add sample layers.");
        repaint();
    }
    void setActivity(float newPeak, bool pressed)
    {
        newPeak = jlimit(0.f, 1.f, newPeak);
        if (std::abs(newPeak - peak) > .012f || held != pressed || (newPeak == 0 && peak > 0))
        {
            peak = newPeak;
            held = pressed;
            repaint();
        }
    }
    void mouseDown(const MouseEvent &e) override
    {
        if (e.mods.isPopupMenu())
        {
            if (options)
                options(pad);
            return;
        }
        grabKeyboardFocus();
        if (down)
            down(pad, velocityAt(e.position.y), e.mods.isShiftDown());
    }
    void mouseUp(const MouseEvent &) override
    {
        if (up)
            up();
    }
    void focusLost(FocusChangeType) override
    {
        if (up)
            up();
    }
    void mouseDrag(const MouseEvent &e) override
    {
        if (across)
            across(localPointToGlobal(e.getPosition()), e.mods.isShiftDown());
    }
    bool isInterestedInFileDrag(const StringArray &f) override { return sampleFiles(f); }
    void fileDragEnter(const StringArray &, int, int) override
    {
        dragged = true;
        repaint();
    }
    void fileDragExit(const StringArray &) override
    {
        dragged = false;
        repaint();
    }
    void filesDropped(const StringArray &f, int, int) override
    {
        dragged = false;
        repaint();
        if (dropped)
            dropped(pad, f);
    }
    float velocityAt(float y) const
    {
        return float(jlimit(1, 127, roundToInt(127.f - 126.f * jlimit(0.f, 1.f, y / jmax(1, getHeight() - 1))))) /
               127.f;
    }
    void paintButton(Graphics &g, bool hovered, bool) override
    {
        auto colour = pigments[size_t(pad / 4)];
        auto r = getLocalBounds().toFloat().reduced(.8f);
        const auto accent = chosen ? mint : colour;
        const float light = jlimit(0.f, 1.f, jmax(held ? .63f : 0.f, std::sqrt(peak)));
        g.setGradientFill(
            ColourGradient(accent.interpolatedWith(well, chosen ? .66f : .84f).brighter(hovered ? .07f : 0.f),
                           r.getX(), r.getY(), well, r.getRight(), r.getBottom(), false));
        g.fillRoundedRectangle(r, 6);
        if (light > .005f)
        {
            g.setColour(accent.withAlpha(.32f * light));
            g.fillRoundedRectangle(r, 6);
        }
        g.setColour(dragged ? paper : chosen ? mint : hasKeyboardFocus(true) ? violet : colour.withAlpha(.33f));
        g.drawRoundedRectangle(r, 6, dragged ? 2.5f : chosen ? 1.65f : 1.f);
        auto body = getLocalBounds().reduced(getWidth() < 62 ? 5 : 8, 2);
        mono(g, padNumber(pad), body.withHeight(18), 10.5f, accent);
        mono(g, note(pad), body.withHeight(18), 10.f, soft, Justification::centredRight);
        words(g, caption.isEmpty() ? "Empty" : caption, body.withTrimmedTop(15).withTrimmedBottom(5),
              getWidth() < 66 ? 11.5f : 14.f, layers ? paper : soft, chosen);
        if (layers)
        {
            g.setColour(accent.withAlpha(.48f));
            for (int i = 0; i < jmin(layers, 8); ++i)
                g.fillRoundedRectangle(float(body.getX() + i * 4), r.getBottom() - 5.5f, 2.5f, 1.8f, .8f);
        }
        if (light > 0.f)
        {
            g.setColour(accent);
            g.fillRoundedRectangle(r.getX() + 4, r.getBottom() - 3, jmax(1.f, (r.getWidth() - 8) * light), 1.7f,
                                   .85f);
        }
    }

  private:
    int pad, layers = 0;
    String caption;
    float peak = 0;
    bool chosen = false, held = false, dragged = false;
};
struct WaveCache
{
    using Span = std::pair<float, float>;
    std::shared_ptr<const Sample> sample;
    std::array<std::vector<Span>, 2> bins;
    int stride = 1, channels = 0, frames = 0;
    float maximum = 0;
    std::atomic<bool> cancel{false}, done{false};
    explicit WaveCache(std::shared_ptr<const Sample> s) : sample(std::move(s)) {}
    void build()
    {
        frames = sample->pcm.getNumSamples();
        channels = jmin(2, sample->pcm.getNumChannels());
        stride = jmax(64, (frames + 8191) / 8192);
        for (int ch = 0; ch < channels; ++ch)
        {
            auto &v = bins[size_t(ch)];
            v.reserve(size_t((frames + stride - 1) / stride));
            for (int n = 0; n < frames; n += stride)
            {
                if (cancel.load(std::memory_order_relaxed))
                    return;
                auto r = sample->pcm.findMinMax(ch, n, jmin(stride, frames - n));
                v.emplace_back(r.getStart(), r.getEnd());
                maximum = jmax(maximum, std::abs(r.getStart()), std::abs(r.getEnd()));
            }
        }
        done.store(true, std::memory_order_release);
    }
    Span extent(int ch, int first, int end) const
    {
        first = jlimit(0, frames - 1, first);
        end = jlimit(first + 1, frames, end);
        if (end - first <= 2 * stride)
        {
            auto r = sample->pcm.findMinMax(ch, first, end - first);
            return {r.getStart(), r.getEnd()};
        }
        const int a = (first + stride - 1) / stride, z = end / stride;
        float lo = 1.f, hi = -1.f;
        auto take = [&](float l, float h)
        {
            lo = jmin(lo, l);
            hi = jmax(hi, h);
        };
        if (a * stride > first)
        {
            auto r = sample->pcm.findMinMax(ch, first, a * stride - first);
            take(r.getStart(), r.getEnd());
        }
        for (int i = a; i < z; ++i)
        {
            const auto &r = bins[size_t(ch)][size_t(i)];
            take(r.first, r.second);
        }
        if (end > z * stride)
        {
            auto r = sample->pcm.findMinMax(ch, z * stride, end - z * stride);
            take(r.getStart(), r.getEnd());
        }
        return {lo, hi};
    }
};
ThreadPool &editorWorkers()
{
    static ThreadPool pool(2);
    return pool;
}
class SampleView final : public Component, public TooltipClient, public FileDragAndDropTarget
{
  public:
    explicit SampleView(Processor &p) : processor(p)
    {
        identity(*this, "Meridian sample waveform");
        setWantsKeyboardFocus(true);
    }
    ~SampleView() override
    {
        if (peaks)
            peaks->cancel = true;
    }
    std::function<void(int)> chooseLayer;
    std::function<void(const Layer &)> showDraft;
    std::function<void(int, int, Layer, std::uint64_t)> commit;
    std::function<void(const StringArray &)> dropFiles;
    void setKit(std::shared_ptr<const Kit> k, int p, int l, std::uint64_t serial)
    {
        const auto old = draft.sample;
        kit = std::move(k);
        pad = p;
        layer = l;
        version = serial;
        drag = Drag::none;
        draft = {};
        if (current())
            draft = *current();
        if (old != draft.sample)
        {
            seenReady = false;
            if (peaks)
                peaks->cancel = true;
            peaks.reset();
            view = 0;
            span = draft.sample ? draft.sample->pcm.getNumSamples() : 1;
            cursor = 0;
            if (draft.sample)
            {
                peaks = std::make_shared<WaveCache>(draft.sample);
                auto job = peaks;
                editorWorkers().addJob(
                    [job]
                    {
                        if (!job->cancel.load())
                            job->build();
                    });
            }
        }
        repaint();
    }
    void setMapping(bool show)
    {
        mapping = show;
        drag = Drag::none;
        if (current())
            draft = *current();
        identity(*this, show ? "Meridian velocity map" : "Meridian sample waveform");
        repaint();
    }
    void updatePlayhead(PadMeter m)
    {
        const bool was = playing;
        const double before = position;
        playing = m.layer == layer && m.peak > .0005f && m.sourceFrame >= 0.;
        position = m.sourceFrame;
        if (mapping || was != playing || std::abs(before - position) > .5 ||
            (peaks && peaks->done.load(std::memory_order_acquire) && !seenReady))
        {
            seenReady = peaks && peaks->done.load();
            repaint();
        }
    }
    void setUnits(bool frames)
    {
        frameUnits = frames;
        repaint();
    }
    void setAutoScale(bool automatic)
    {
        autoScale = automatic;
        repaint();
    }
    void zoom(double factor, double centre = -1.)
    {
        if (!draft.sample)
            return;
        const double total = draft.sample->pcm.getNumSamples(), visible = std::min(total, jmax(1., span));
        centre = centre < 0 ? (view + visible * .5) : jlimit(view, view + visible, centre);
        const double width = jlimit(jmin(8., total), total, visible * factor);
        view = jlimit(0., jmax(0., total - width), centre - (centre - view) * width / visible);
        span = width;
        repaint();
    }
    void fit(bool selection = false)
    {
        if (!draft.sample)
            return;
        view = selection ? draft.startFrame : 0;
        span = selection ? jmax(1, endOf(draft) - draft.startFrame) : draft.sample->pcm.getNumSamples();
        repaint();
    }
    bool isInterestedInFileDrag(const StringArray &f) override { return sampleFiles(f); }
    void fileDragEnter(const StringArray &, int, int) override
    {
        draggedFile = true;
        repaint();
    }
    void fileDragExit(const StringArray &) override
    {
        draggedFile = false;
        repaint();
    }
    void filesDropped(const StringArray &f, int, int) override
    {
        draggedFile = false;
        repaint();
        if (dropFiles)
            dropFiles(f);
    }
    void paint(Graphics &g) override
    {
        auto all = getLocalBounds();
        g.setColour(well);
        g.fillRoundedRectangle(all.toFloat(), 4.f);
        if (!kit || kit->pads[size_t(pad)].layers.empty() || !draft.sample)
        {
            words(g, "Drop WAV or AIFF files here", all.reduced(8), 14, soft, true, Justification::centred);
            return;
        }
        if (mapping)
            drawMap(g);
        else
            drawWave(g);
        if (draggedFile)
        {
            g.setColour(mint.withAlpha(.18f));
            g.fillRoundedRectangle(all.toFloat(), 4);
            g.setColour(mint);
            g.drawRoundedRectangle(all.toFloat().reduced(1), 4, 2);
        }
    }
    void mouseDown(const MouseEvent &e) override
    {
        grabKeyboardFocus();
        drag = Drag::none;
        if (!kit || !draft.sample || !e.mods.isLeftButtonDown())
            return;
        if (mapping)
        {
            auto box = mapBox();
            if (!box.contains(e.getPosition()))
                return;
            int count = int(kit->pads[size_t(pad)].layers.size()),
                n = jlimit(0, count - 1, (e.y - box.getY()) * count / jmax(1, box.getHeight()));
            if (n != layer && chooseLayer)
                chooseLayer(n);
            if (!current())
                return;
            draft = *current();
            startVel = draft.velocityLow;
            endVel = draft.velocityHigh;
            const auto lo = velX(startVel), hi = velX(endVel + 1);
            if (std::abs(e.position.x - lo) <= 6)
                drag = Drag::low;
            else if (std::abs(e.position.x - hi) <= 6)
                drag = Drag::high;
            else if (e.position.x >= lo && e.position.x <= hi)
                drag = Drag::zone;
        }
        else
        {
            drag = trimHit(e.position);
            if (drag == Drag::none && waveBox().contains(e.getPosition()))
                cursor = frameAt(e.position.x);
        }
        repaint();
    }
    void mouseDrag(const MouseEvent &e) override
    {
        if (drag == Drag::none || !draft.sample || processor.revision() != version ||
            !e.mouseWasDraggedSinceMouseDown())
            return;
        if (drag == Drag::start || drag == Drag::end)
        {
            auto frames = draft.sample->pcm.getNumSamples(), end = endOf(draft);
            int at = frameAt(e.position.x);
            if (e.mods.isShiftDown())
                at = (drag == Drag::start ? current()->startFrame : endOf(*current())) +
                     roundToInt(e.getDistanceFromDragStartX() * .2 * span / jmax(1, waveBox().getWidth()));
            if (drag == Drag::start)
                draft.startFrame = jlimit(0, end - 1, at);
            else
            {
                int value = jlimit(draft.startFrame + 1, frames, at);
                draft.endFrame = value == frames ? -1 : value;
            }
        }
        else
        {
            int delta = roundToInt(e.getDistanceFromDragStartX() * 127. / jmax(1, mapBox().getWidth()));
            if (drag == Drag::low)
                draft.velocityLow = jlimit(1, endVel, startVel + delta);
            else if (drag == Drag::high)
                draft.velocityHigh = jlimit(startVel, 127, endVel + delta);
            else
            {
                delta = jlimit(1 - startVel, 127 - endVel, delta);
                draft.velocityLow = startVel + delta;
                draft.velocityHigh = endVel + delta;
            }
        }
        if (showDraft)
            showDraft(draft);
        repaint();
    }
    void mouseUp(const MouseEvent &) override
    {
        if (drag == Drag::none)
            return;
        drag = Drag::none;
        auto *saved = current();
        if (saved && commit && processor.revision() == version &&
            (saved->startFrame != draft.startFrame || saved->endFrame != draft.endFrame ||
             saved->velocityLow != draft.velocityLow || saved->velocityHigh != draft.velocityHigh))
            commit(pad, layer, draft, version);
        else if (saved)
        {
            draft = *saved;
            if (showDraft)
                showDraft(draft);
        }
        repaint();
    }
    void mouseDoubleClick(const MouseEvent &e) override
    {
        if (!mapping && draft.sample)
            fit(!e.mods.isAltDown());
    }
    void mouseMove(const MouseEvent &e) override
    {
        if (!mapping)
        {
            setMouseCursor(trimHit(e.position) != Drag::none ? MouseCursor::LeftRightResizeCursor
                                                             : MouseCursor::NormalCursor);
            return;
        }
        auto r = mapBox();
        if (!kit || !r.contains(e.getPosition()) || kit->pads[size_t(pad)].layers.empty())
        {
            setMouseCursor(MouseCursor::NormalCursor);
            return;
        }
        const auto &ls = kit->pads[size_t(pad)].layers;
        auto &l =
            ls[size_t(jlimit(0, int(ls.size()) - 1, (e.y - r.getY()) * int(ls.size()) / jmax(1, r.getHeight())))];
        const auto x = e.position.x;
        setMouseCursor(std::abs(x - velX(l.velocityLow)) < 7 || std::abs(x - velX(l.velocityHigh + 1)) < 7
                           ? MouseCursor::LeftRightResizeCursor
                       : x >= velX(l.velocityLow) && x <= velX(l.velocityHigh + 1)
                           ? MouseCursor::DraggingHandCursor
                           : MouseCursor::NormalCursor);
    }
    bool keyPressed(const KeyPress &k) override
    {
        if (k.getKeyCode() == KeyPress::escapeKey && drag != Drag::none)
        {
            drag = Drag::none;
            if (current())
                draft = *current();
            if (showDraft)
                showDraft(draft);
            repaint();
            return true;
        }
        if (k.getKeyCode() == '+' || k.getKeyCode() == '=')
        {
            zoom(.6);
            return true;
        }
        if (k.getKeyCode() == '-')
        {
            zoom(1.6);
            return true;
        }
        return false;
    }
    void mouseWheelMove(const MouseEvent &e, const MouseWheelDetails &d) override
    {
        if (mapping || !draft.sample)
            return;
        if (e.mods.isCommandDown() || e.mods.isCtrlDown())
        {
            zoom(d.deltaY > 0 ? .75 : 1.3, frameAt(e.position.x));
            return;
        }
        float delta = std::abs(d.deltaX) > std::abs(d.deltaY) ? d.deltaX : d.deltaY;
        view = jlimit(0., jmax(0., draft.sample->pcm.getNumSamples() - span), view - delta * span * .45);
        repaint();
    }
    void mouseMagnify(const MouseEvent &e, float scale) override
    {
        if (!mapping && scale > 0)
            zoom(1. / scale, frameAt(e.position.x));
    }
    String getTooltip() override
    {
        if (mapping)
            return "Rows are sample layers. Drag a velocity edge or the colored range. Equal ranges alternate "
                   "round robin.";
        if (!draft.sample)
            return "Drop local WAV or AIFF samples into this pad.";
        int frame = frameAt(float(getMouseXYRelative().x));
        return "Frame " + String(frame) + separator + duration(frame / draft.sample->sampleRate) +
               ". Drag a trim flag, or double-click to fit the selection.";
    }

  private:
    enum class Drag
    {
        none,
        start,
        end,
        low,
        high,
        zone
    };
    Drag drag = Drag::none;
    Processor &processor;
    std::shared_ptr<const Kit> kit;
    std::shared_ptr<WaveCache> peaks;
    int pad = 0, layer = 0, startVel = 1, endVel = 127, cursor = 0;
    std::uint64_t version = 0;
    Layer draft;
    double view = 0, span = 1, position = -1;
    bool mapping = false, frameUnits = false, autoScale = false, playing = false, draggedFile = false,
         seenReady = false;
    const Layer *current() const
    {
        if (!kit)
            return nullptr;
        auto &ls = kit->pads[size_t(pad)].layers;
        return isPositiveAndBelow(layer, int(ls.size())) ? &ls[size_t(layer)] : nullptr;
    }
    Rectangle<int> waveBox() const
    {
        return getLocalBounds()
            .reduced(7, 0)
            .withTrimmedLeft(15)
            .withTrimmedRight(2)
            .withTrimmedTop(19)
            .withTrimmedBottom(21);
    }
    Rectangle<int> mapBox() const
    {
        return getLocalBounds()
            .reduced(7, 0)
            .withTrimmedLeft(jlimit(45, 94, getWidth() / 6))
            .withTrimmedTop(5)
            .withTrimmedBottom(18);
    }
    float frameX(double f) const
    {
        return float(waveBox().getX() + (f - view) * waveBox().getWidth() / jmax(1., span));
    }
    int frameAt(float x) const
    {
        return !draft.sample
                   ? 0
                   : roundToInt(jlimit(0., double(draft.sample->pcm.getNumSamples()),
                                       view + (x - waveBox().getX()) * span / jmax(1, waveBox().getWidth())));
    }
    Drag trimHit(juce::Point<float> p) const
    {
        if (!draft.sample)
            return Drag::none;
        auto rect = waveBox();
        if (p.y < 0 || p.y > rect.getBottom() + 3)
            return Drag::none;
        const float a = frameX(draft.startFrame), b = frameX(endOf(draft));
        auto within = [&](float x) { return x >= rect.getX() - .5f && x <= rect.getRight() + .5f; };
        bool first = within(a) && (std::abs(p.x - a) <= 7 || (p.y < rect.getY() && p.x >= a && p.x <= a + 31));
        bool last = within(b) && (std::abs(p.x - b) <= 7 || (p.y < rect.getY() && p.x >= b - 31 && p.x <= b));
        if (first && last)
            return std::abs(p.x - a) < std::abs(p.x - b) ? Drag::start : Drag::end;
        return first ? Drag::start : last ? Drag::end : Drag::none;
    }
    float velX(int v) const
    {
        auto b = mapBox();
        return b.getX() + (v - 1) * b.getWidth() / 127.f;
    }
    void drawWave(Graphics &g)
    {
        const auto r = waveBox();
        if (r.getWidth() < 1 || r.getHeight() < 1 || !draft.sample)
            return;
        const auto rate = draft.sample->sampleRate;
        const int channels = draft.sample->pcm.getNumChannels();
        const auto damage = g.getClipBounds().getIntersection(r);
        const float in = frameX(draft.startFrame), out = frameX(endOf(draft));
        int a = roundToInt(jlimit(float(r.getX()), float(r.getRight()), in)),
            b = roundToInt(jlimit(float(r.getX()), float(r.getRight()), out));
        g.setColour(mint.withAlpha(.055f));
        g.fillRect(a, r.getY(), jmax(0, b - a), r.getHeight());
        const auto loop = draft.loop;
        const bool showLoop = loop && detail::validLoop(*loop, draft.startFrame, endOf(draft));
        if (showLoop)
        {
            const auto clip = [&](int f) {
                return jlimit(float(r.getX()), float(r.getRight()), frameX(f));
            };
            const auto shade = [&](int from, int to, float alpha) {
                const auto first = clip(from), last = clip(to);
                g.setColour(violet.withAlpha(alpha));
                g.fillRect(first, float(r.getY()), last - first, float(r.getHeight()));
            };
            shade(loop->startFrame, loop->endFrame, .09f);
            shade(loop->startFrame, loop->startFrame + loop->crossfadeFrames, .12f);
            shade(loop->endFrame - loop->crossfadeFrames, loop->endFrame, .12f);
        }
        const bool ready = peaks && peaks->done.load(std::memory_order_acquire);
        const float mag = autoScale && ready ? jlimit(.35f, 16.f, .9f / jmax(.0001f, peaks->maximum)) : 1.f;
        for (int ch = 0; ch < jmin(2, channels); ++ch)
        {
            auto band = r.withTop(r.getY() + r.getHeight() * ch / channels)
                            .withBottom(r.getY() + r.getHeight() * (ch + 1) / channels);
            const float mid = band.getY() + band.getHeight() * .5f, scale = band.getHeight() * .455f * mag;
            g.setColour(line);
            g.drawHorizontalLine(roundToInt(mid), float(r.getX()), float(r.getRight()));
            mono(g,
                 channels == 1 ? "M"
                 : ch          ? "R"
                               : "L",
                 {2, band.getY(), 17, band.getHeight()}, 10, soft, Justification::centred);
            if (ready)
            {
                RectangleList<float> kept, cut;
                for (int x = damage.getX(); x < damage.getRight(); ++x)
                {
                    auto first = frameAt(float(x)), last = frameAt(float(x + 1));
                    auto m = peaks->extent(ch, first, last);
                    float top = jlimit(float(band.getY()), float(band.getBottom()), mid - m.second * scale),
                          bottom = jlimit(float(band.getY()), float(band.getBottom()), mid - m.first * scale);
                    if (bottom > top)
                        (x >= a && x < b ? kept : cut).addWithoutMerging({float(x), top, 1.f, bottom - top});
                }
                g.setColour(ch ? mint.darker(.18f) : mint);
                g.fillRectList(kept);
                g.setColour(Colour(0xff776d84));
                g.fillRectList(cut);
            }
        }
        if (!ready)
            words(g, "Reading waveform...", r, 12, soft, false, Justification::centred);
        auto flag = [&](float x, bool start)
        {
            if (x < r.getX() - .5f || x > r.getRight() + .5f)
                return;
            const auto col = start ? mint : violet;
            g.setColour(col);
            g.drawVerticalLine(jlimit(r.getX(), r.getRight() - 1, roundToInt(x)), float(r.getY()),
                               float(r.getBottom()));
            auto label = Rectangle<int>(roundToInt(x) - (start ? 0 : 31), 2, 31, 15);
            g.fillRoundedRectangle(label.toFloat(), 3);
            mono(g, start ? "IN" : "OUT", label, 10, shell, Justification::centred);
        };
        flag(in, true);
        flag(out, false);
        if (showLoop)
            for (int frame : {loop->startFrame, loop->endFrame})
            {
                const auto x = frameX(frame);
                if (x >= r.getX() && x <= r.getRight())
                {
                    g.setColour(violet);
                    g.drawVerticalLine(jmin(r.getRight() - 1, roundToInt(x)), float(r.getY()), float(r.getBottom()));
                }
            }
        if (playing && position >= view && position < view + span)
        {
            auto x = frameX(position);
            g.setColour(paper.withAlpha(.9f));
            g.drawVerticalLine(roundToInt(x), float(r.getY()), float(r.getBottom()));
        }
        else if (cursor > 0 && cursor >= view && cursor < view + span)
        {
            g.setColour(soft.withAlpha(.65f));
            g.drawVerticalLine(roundToInt(frameX(cursor)), float(r.getY()), float(r.getBottom()));
        }
        double desired = span * 62. / r.getWidth(), unit = frameUnits ? 1. : rate / 1000.;
        double magnitude = std::pow(10., std::floor(std::log10(jmax(.001, desired / unit))));
        double step = unit * magnitude *
                      (desired / (unit * magnitude) > 5   ? 10.
                       : desired / (unit * magnitude) > 2 ? 5.
                       : desired / (unit * magnitude) > 1 ? 2.
                                                          : 1.);
        if (frameUnits)
            step = jmax(1., step);
        for (double f = std::ceil(view / step - 1.e-10) * step; f <= view + span + 1.e-8; f += step)
        {
            float x = frameX(f);
            g.setColour(line);
            g.drawVerticalLine(roundToInt(x), float(r.getBottom()), float(r.getBottom() + 3));
            mono(g,
                 frameUnits      ? String(roundToInt(f))
                 : f / rate >= 1 ? String(f / rate, 2) + "s"
                                 : String(f * 1000. / rate, span / rate < .01 ? 1 : 0) + "ms",
                 {jlimit(0, getWidth() - 48, roundToInt(x) + 2), r.getBottom() + 2, 47, 16}, 10, soft);
        }
    }
    void drawMap(Graphics &g)
    {
        const auto &ls = kit->pads[size_t(pad)].layers;
        auto r = mapBox();
        if (ls.empty())
            return;
        const int count = int(ls.size());
        for (int v : {1, 32, 64, 96, 127})
        {
            float x = velX(v);
            g.setColour(line);
            g.drawVerticalLine(roundToInt(x), float(r.getY()), float(r.getBottom()));
            mono(g, String(v), {jlimit(0, getWidth() - 26, roundToInt(x) - 12), r.getBottom(), 26, 17}, 10, soft,
                 Justification::centred);
        }
        for (int i = 0; i < count; ++i)
        {
            const auto &l = i == layer ? draft : ls[size_t(i)];
            const int y = r.getY() + r.getHeight() * i / count, last = r.getY() + r.getHeight() * (i + 1) / count;
            const float a = velX(l.velocityLow), b = velX(l.velocityHigh + 1);
            const auto tint = i == layer ? mint : pigments[size_t(i) % 4];
            int margin = last - y > 13 ? 3 : 1;
            g.setColour(tint.withAlpha(i == layer ? .32f : .17f));
            g.fillRoundedRectangle(a, float(y + margin), jmax(1.f, b - a), float(jmax(1, last - y - 2 * margin)),
                                   3);
            g.setColour(tint);
            g.drawVerticalLine(roundToInt(a), float(y + margin), float(last - margin));
            g.drawVerticalLine(roundToInt(b - 1), float(y + margin), float(last - margin));
            if (last - y > 12)
            {
                auto title = String(i + 1) + "  " + (l.sample ? l.sample->name : String("Empty"));
                words(g, title, {6, y, r.getX() - 11, last - y}, 11, tint, i == layer);
                if (b - a > 72)
                    mono(g, String(l.velocityLow) + String::fromUTF8("–") + String(l.velocityHigh),
                         {roundToInt(a) + 5, y, roundToInt(b - a) - 9, last - y}, 10.2f,
                         i == layer ? paper : tint);
            }
        }
    }
};
String midiName(int n)
{
    return MidiMessage::getMidiNoteName(n, true, true, 3);
}
class Keys final : public Component
{
  public:
    explicit Keys(Processor &p) : processor(p)
    {
        identity(*this, "Meridian playable keyboard");
        setWantsKeyboardFocus(true);
        setDescription("Click or drag keys to audition. Left and right arrows select a semitone; Space plays the "
                       "selected key.");
    }
    ~Keys() override { release(); }
    std::function<float()> velocity;
    void centreOn(int n)
    {
        int next = jlimit(0, 8, n / 12 - 1) * 12;
        if (first != next)
        {
            release();
            first = next;
        }
        cursor = n;
        repaint();
    }
    void octave(int d)
    {
        release();
        first = jlimit(0, 96, first + d * 12);
        cursor = jlimit(first, first + 23, cursor);
        repaint();
    }
    void release()
    {
        if (held >= 0)
        {
            processor.auditionNote(held, false);
            held = -1;
            repaint();
        }
    }
    void paint(Graphics &g) override
    {
        const auto bounds = getLocalBounds().toFloat();
        g.setColour(well);
        g.fillRoundedRectangle(bounds, 3);
        const float width = bounds.getWidth() / 14.f;
        int white = 0;
        for (int i = 0; i < 24; ++i)
            if (!MidiMessage::isMidiNoteBlack(first + i))
            {
                auto rect = Rectangle<float>(white * width, 0.f, width - 1, bounds.getHeight());
                g.setColour(held == first + i ? mint : Colour(0xffd9d4dc));
                g.fillRoundedRectangle(rect, 2.5f);
                if ((first + i) % 12 == 0)
                    mono(g, midiName(first + i), rect.toNearestInt().withTop(getHeight() - 17), 10,
                         Colour(0xff413b46), Justification::centred);
                if (first + i == cursor && hasKeyboardFocus(true))
                {
                    g.setColour(Colour(0xff74678f));
                    g.fillRect(rect.withTop(rect.getBottom() - 3));
                }
                ++white;
            }
        white = 0;
        for (int i = 0; i < 24; ++i)
        {
            if (!MidiMessage::isMidiNoteBlack(first + i))
            {
                ++white;
                continue;
            }
            auto rect = Rectangle<float>((white - .31f) * width, 0, width * .60f, bounds.getHeight() * .61f);
            g.setColour(held == first + i ? mint : Colour(0xff382f40));
            g.fillRoundedRectangle(rect, 2.f);
        }
    }
    void mouseDown(const MouseEvent &e) override
    {
        grabKeyboardFocus();
        play(keyAt(e.position));
    }
    void mouseDrag(const MouseEvent &e) override
    {
        if (getLocalBounds().contains(e.getPosition()))
            play(keyAt(e.position));
        else
            release();
    }
    void mouseUp(const MouseEvent &) override { release(); }
    void focusLost(FocusChangeType) override { release(); }
    bool keyPressed(const KeyPress &k) override
    {
        int code = k.getKeyCode();
        if (code == KeyPress::leftKey || code == KeyPress::rightKey)
        {
            release();
            cursor = jlimit(first, first + 23, cursor + (code == KeyPress::leftKey ? -1 : 1));
            repaint();
            return true;
        }
        if (code == KeyPress::spaceKey || code == KeyPress::returnKey)
        {
            play(jlimit(first, first + 23, cursor));
            return true;
        }
        return false;
    }
    bool keyStateChanged(bool down) override
    {
        if (!down && !KeyPress::isKeyCurrentlyDown(KeyPress::spaceKey) &&
            !KeyPress::isKeyCurrentlyDown(KeyPress::returnKey))
            release();
        return false;
    }

  private:
    Processor &processor;
    int first = 48, cursor = 60, held = -1;
    int keyAt(juce::Point<float> pt) const
    {
        const float width = float(getWidth()) / 14.f;
        int white = 0;
        if (pt.y < getHeight() * .61f)
            for (int i = 0; i < 24; ++i)
            {
                if (!MidiMessage::isMidiNoteBlack(first + i))
                {
                    ++white;
                    continue;
                }
                if (pt.x >= (white - .31f) * width && pt.x < (white + .29f) * width)
                    return first + i;
            }
        int which = jlimit(0, 13, int(pt.x / width));
        white = 0;
        for (int i = 0; i < 24; ++i)
            if (!MidiMessage::isMidiNoteBlack(first + i) && white++ == which)
                return first + i;
        return first;
    }
    void play(int n)
    {
        if (n == held)
            return;
        release();
        cursor = held = n;
        processor.auditionNote(n, true, velocity ? velocity() : .8f);
        repaint();
    }
};
class KeyboardSetup final : public Component
{
  public:
    explicit KeyboardSetup(Processor &proc) : p(proc), keys(proc)
    {
        combo(
            mode, "Sampler keyboard mode",
            "Pads respond to MIDI 36-51. Chromatic mode transposes the selected source pad across the keyboard.");
        mode.addItemList({"Pads", "Chromatic"}, 1);
        combo(
            source, "Chromatic source pad",
            "This pad supplies the sample, velocity layers, envelopes and output for incoming chromatic notes.");
        for (int i = 0; i < padCount; ++i)
            source.addItem("Pad " + padNumber(i), i + 1);
        slider(root, "Chromatic root note", "The MIDI note that plays the source pad at its recorded pitch.",
               violet, 80);
        combo(legato, "Chromatic play mode",
              "Mono legato keeps the sample and envelope moving between overlapping keys on the same MIDI channel.");
        legato.addItemList({"Polyphonic", "Mono legato"}, 1);
        slider(glide, "Chromatic glide time",
               "Time to slide between overlapping chromatic notes in Mono legato. Zero changes pitch immediately.",
               violet, 57);
        for (auto *c : std::initializer_list<Component *>{&mode, &source, &root, &legato, &glide, &keys, &lower, &higher})
            addAndMakeVisible(c);
        for (auto pair :
             {std::pair<Component *, String>{&mode, "keyboardMode"}, {&source, "sourcePad"}, {&root, "rootNote"},
              {&legato, "chromaticLegato"}, {&glide, "chromaticGlideMs"}})
            param(*pair.first, *p.state.getParameter(pair.second));
        modeLink = std::make_unique<ValueState::ComboBoxAttachment>(p.state, "keyboardMode", mode);
        sourceLink = std::make_unique<ValueState::ComboBoxAttachment>(p.state, "sourcePad", source);
        rootLink = std::make_unique<ValueState::SliderAttachment>(p.state, "rootNote", root);
        legatoLink = std::make_unique<ValueState::ComboBoxAttachment>(p.state, "chromaticLegato", legato);
        glideLink = std::make_unique<ValueState::SliderAttachment>(p.state, "chromaticGlideMs", glide);
        glide.setDoubleClickReturnValue(true, 0.);
        valueText(glide, "ms", 1);
        mode.onChange = legato.onChange = [this] { refresh(); };
        root.textFromValueFunction = [](double v)
        {
            int n = roundToInt(v);
            return midiName(n) + "  " + String(n);
        };
        root.valueFromTextFunction = [](String input)
        {
            auto value = input.trim();
            if (value.containsOnly("0123456789"))
                return value.getDoubleValue();
            for (int n = 0; n < 128; ++n)
                if (midiName(n).equalsIgnoreCase(value))
                    return double(n);
            return value.fromLastOccurrenceOf(" ", false, false).getDoubleValue();
        };
        root.updateText();
        button(lower, "Lower preview keyboard octave", "Show the previous two-octave range.");
        button(higher, "Raise preview keyboard octave", "Show the next two-octave range.");
        lower.setButtonText("-");
        higher.setButtonText("+");
        lower.onClick = [this] { keys.octave(-1); };
        higher.onClick = [this] { keys.octave(1); };
        refresh();
    }
    void setKit(const Kit &kit)
    {
        for (int i = 0; i < padCount; ++i)
            source.changeItemText(i + 1, padNumber(i) + "   " + kit.pads[size_t(i)].name);
        repaint();
    }
    void setVelocity(std::function<float()> f) { keys.velocity = std::move(f); }
    void release() { keys.release(); }
    void refresh()
    {
        int m = mode.getSelectedId(), v = roundToInt(root.getValue());
        bool chrom = m == 2;
        root.setEnabled(chrom);
        source.setEnabled(chrom);
        legato.setEnabled(chrom);
        const int playing = legato.getSelectedId();
        glide.setEnabled(chrom && playing == 2);
        if (m != lastMode || v != lastRoot || lastSource != source.getSelectedId() || playing != lastLegato)
        {
            keys.release();
            keys.centreOn(chrom ? v : 48);
            lastMode = m;
            lastRoot = v;
            lastSource = source.getSelectedId();
            lastLegato = playing;
            repaint();
        }
    }
    void resized() override
    {
        auto b = getLocalBounds().reduced(8, 0);
        int half = b.getWidth() / 2, w = jlimit(91, 130, half - 17);
        mode.setBounds(b.getX(), 19, w, 25);
        source.setBounds(mode.getRight() + 8, 19, b.getRight() - mode.getRight() - 8, 25);
        Rectangle<int> row(b.getX(), 50, b.getWidth(), 24);
        const auto cellWidth = row.getWidth() / 3;
        auto rootCell = row.removeFromLeft(cellWidth).withTrimmedRight(7);
        auto playCell = row.removeFromLeft(cellWidth).withTrimmedRight(7);
        rootLabel = rootCell.removeFromLeft(57);
        legatoLabel = playCell.removeFromLeft(38);
        glideLabel = row.removeFromLeft(34);
        root.setBounds(rootCell);
        legato.setBounds(playCell);
        glide.setBounds(row);
        lower.setBounds(b.getX(), b.getBottom() - 24, 24, 21);
        higher.setBounds(b.getX() + 27, b.getBottom() - 24, 24, 21);
        keys.setBounds(b.getX(), 82, b.getWidth(), jmax(24, b.getHeight() - 111));
    }
    void paint(Graphics &g) override
    {
        words(g, "Play mode", mode.getBounds().translated(0, -18).withHeight(17), 11, soft, true);
        words(g, "Source pad", source.getBounds().translated(0, -18).withHeight(17), 11, soft, true);
        words(g, "Root note", rootLabel, 11.4f, soft, true);
        words(g, "Notes", legatoLabel, 11.4f, soft, true);
        words(g, "Glide", glideLabel, 11.4f, soft, true);
        words(g,
              mode.getSelectedId() == 2 ? "Chromatic notes use the source pad."
                                        : "MIDI notes 36-51 trigger the pad bank.",
              {66, getHeight() - 26, getWidth() - 75, 24}, 11.2f, soft);
    }

  private:
    Processor &p;
    ComboBox mode, source, legato;
    Slider root, glide;
    Rectangle<int> rootLabel, legatoLabel, glideLabel;
    Keys keys;
    TextButton lower, higher;
    int lastMode = -1, lastRoot = -1, lastSource = -1, lastLegato = -1;
    std::unique_ptr<ValueState::ComboBoxAttachment> modeLink, sourceLink, legatoLink;
    std::unique_ptr<ValueState::SliderAttachment> rootLink, glideLink;
};
struct ImportTask
{
    std::vector<File> files;
    std::vector<Layer> replacement;
    std::atomic<bool> cancel{false}, done{false};
    std::atomic<int> read{0};
    Result result = Result::ok();
    int pad = 0, last = 0, replace = -1;
    std::uint64_t revision = 0;
    void load()
    {
        try
        {
            size_t loaded = 0;
            for (auto &file : files)
            {
                if (cancel.load())
                    break;
                std::shared_ptr<const Sample> s;
                result = Processor::readSample(file, s);
                if (result.failed())
                    break;
                if (!s)
                {
                    result = Result::fail("The sample could not be decoded.");
                    break;
                }
                const auto bytes =
                    size_t(s->pcm.getNumChannels()) * size_t(s->pcm.getNumSamples()) * sizeof(float);
                if (bytes > maxPcmBytes - loaded)
                {
                    result = Result::fail("These samples exceed Meridian's 48 MiB custom audio budget.");
                    break;
                }
                loaded += bytes;
                Layer next;
                next.sample = std::move(s);
                if (replace >= 0)
                {
                    auto &prior = replacement[size_t(replace)];
                    next.velocityLow = prior.velocityLow;
                    next.velocityHigh = prior.velocityHigh;
                    prior = std::move(next);
                    last = replace;
                }
                else
                {
                    replacement.push_back(std::move(next));
                    last = int(replacement.size()) - 1;
                }
                ++read;
            }
        }
        catch (const std::exception &e)
        {
            result = Result::fail(String::fromUTF8(e.what()));
        }
        done.store(true, std::memory_order_release);
    }
};
class Editor final : public AudioProcessorEditor, private Timer
{
  public:
    explicit Editor(Processor &proc) : AudioProcessorEditor(proc), p(proc), wave(p), keyboard(p)
    {
        setLookAndFeel(&skin);
        setOpaque(true);
        setWantsKeyboardFocus(true);
        combo(presets, "Meridian factory kit",
              "Recall a kit with its sample layers and pad controls. Restore current factory kit reloads the "
              "named factory sound.");
        for (int i = 0; i < p.getNumPrograms(); ++i)
            presets.addItem(p.getProgramName(i), i + 1);
        presets.addSeparator();
        presets.addItem("Restore current factory kit", p.getNumPrograms() + 1);
        presets.onChange = [this]
        {
            if (loading)
                return;
            int n = presets.getSelectedId() - 1;
            if (n < 0)
                return;
            stopPads();
            if (task)
                task->cancel = true;
            p.setCurrentProgram(n >= p.getNumPrograms() ? p.getCurrentProgram() : n);
            refresh();
        };
        slider(master, "Meridian master gain", "Final sampler output gain.", mint, 64);
        param(master, *p.state.getParameter("masterGain"));
        masterLink = std::make_unique<ValueState::SliderAttachment>(p.state, "masterGain", master);
        valueText(master, "dB", 1);
        for (auto *c : std::initializer_list<Component *>{
                 &presets,    &master,    &auditionMode, &velocity, &layerSelect, &padName,    &add,     &actions,
                 &waveButton, &mapButton, &keyButton,    &wave,     &units,       &trimIn,     &trimOut, &zoomOut,
                 &zoomIn,     &fit,       &loopButton,   &velLow,   &velHigh,    &allVel,   &statusLabel})
            addAndMakeVisible(c);
        addChildComponent(keyboard);
        addChildComponent(cancel);
        combo(auditionMode, "Pad audition mode",
              "Choose a fixed velocity, use vertical pad position, or select silently. Shift-click always "
              "selects silently.");
        auditionMode.addItemList({"Fixed velocity", "Pad position", "Select only"}, 1);
        auditionMode.setSelectedId(1, dontSendNotification);
        slider(velocity, "Audition velocity",
               "Velocity sent by pad clicks, accessible pad actions and the audition keyboard.", violet, 38);
        velocity.setRange(1, 127, 1);
        velocity.setValue(100, dontSendNotification);
        combo(layerSelect, "Selected sample layer",
              "Choose a sample layer to inspect, trim or map. Equal velocity ranges alternate round robin.");
        layerSelect.onChange = [this]
        {
            if (!loading)
                select(pad, layerSelect.getSelectedId() - 1);
        };
        identity(padName, "Selected pad name");
        padName.setEditable(false, true, true);
        padName.setFont(brand::font(17, true));
        padName.setColour(Label::textColourId, paper);
        padName.setBorderSize({});
        padName.setTooltip("Double-click the pad name to rename it.");
        padName.onEditorShow = [this]
        {
            renameTarget = pad;
            renameRevision = version;
        };
        padName.onTextChange = [this]
        {
            if (loading)
                return;
            if (p.revision() != renameRevision || pad != renameTarget)
            {
                message("The kit changed before the rename.");
                refresh();
                return;
            }
            auto r = p.namePad(pad, padName.getText().trim());
            message(r.wasOk() ? "Pad renamed." : r.getErrorMessage());
            refresh();
        };
        button(add, "Add Meridian sample layers",
               "Add local WAV or AIFF samples as new layers. Equal velocity ranges form a round-robin group.");
        add.setButtonText("Add layers...");
        add.onClick = [this] { browse(false); };
        button(actions, "Sample layer actions",
               "Replace or remove the selected layer, rename this pad or change waveform magnification.");
        actions.setButtonText("Actions");
        actions.onClick = [this] { menu(actions); };
        auto pageButton = [&](TextButton &b, const String &title, const String &shown, int n)
        {
            button(b, title, title);
            b.setButtonText(shown);
            b.onClick = [this, n] { setPage(n); };
        };
        pageButton(waveButton, "Show sample waveform", "Waveform", 0);
        pageButton(mapButton, "Show velocity and round-robin map", "Velocity map", 1);
        pageButton(keyButton, "Show MIDI keyboard setup", "Keyboard", 2);
        combo(units, "Trim position units",
              "Use exact source frames or milliseconds for both trim boundaries and the waveform ruler.");
        units.addItemList({"Frames", "ms"}, 1);
        units.setSelectedId(2, dontSendNotification);
        units.onChange = [this]
        {
            wave.setUnits(units.getSelectedId() == 1);
            if (auto *l = current())
                updateFields(*l);
        };
        field(trimIn, "Sample trim start",
              "First source frame included in playback. Enter commits both boundaries.");
        field(trimOut, "Sample trim end", "First source frame after playback. Enter commits both boundaries.");
        field(velLow, "Layer minimum velocity", juce::String::fromUTF8(u8"Lowest incoming MIDI note velocity for this layer (1–127)."));
        field(velHigh, "Layer maximum velocity", juce::String::fromUTF8(u8"Highest incoming MIDI note velocity for this layer (1–127)."));
        trimIn.onReturnKey = trimOut.onReturnKey = [this] { typedTrim(); };
        button(loopButton, "Sustain loop", "Edit loop in, loop out, and the overlap. Gate voices repeat while held.");
        loopButton.setButtonText("Loop");
        loopButton.onClick = [this] { editLoop(); };
        velLow.onReturnKey = velHigh.onReturnKey = [this] { typedVelocity(); };
        for (auto *f : {&trimIn, &trimOut, &velLow, &velHigh})
            f->onEscapeKey = [this]
            {
                if (auto *l = current())
                    updateFields(*l);
                grabKeyboardFocus();
            };
        button(zoomOut, "Zoom out waveform", "Show more of the sample.");
        button(zoomIn, "Zoom in waveform", "Zoom around the current view.");
        button(fit, "Fit sample waveform", "Show the complete original sample.");
        zoomOut.setButtonText("-");
        zoomIn.setButtonText("+");
        fit.setButtonText("Fit");
        zoomOut.onClick = [this] { wave.zoom(1.7); };
        zoomIn.onClick = [this] { wave.zoom(1. / 1.7); };
        fit.onClick = [this] { wave.fit(); };
        button(allVel, "Map layer to full velocity", juce::String::fromUTF8(u8"Map this layer to MIDI velocities 1–127."));
        allVel.setButtonText("Full range");
        allVel.onClick = [this]
        {
            if (auto *l = current())
            {
                auto n = *l;
                n.velocityLow = 1;
                n.velocityHigh = 127;
                commitLayer(pad, layer, n, version);
            }
        };
        button(cancel, "Cancel sample import", "Discard this pending sample import before it reaches the kit.");
        cancel.setButtonText("Cancel");
        cancel.onClick = [this]
        {
            if (task)
            {
                task->cancel = true;
                message("Canceling import...");
            }
        };
        identity(statusLabel, "Meridian instrument status");
        statusLabel.setFont(brand::font(11.5f));
        statusLabel.setColour(Label::textColourId, soft);
        statusLabel.setBorderSize({});
        wave.chooseLayer = [this](int l) { select(pad, l); };
        wave.showDraft = [this](const Layer &l) { updateFields(l); };
        wave.commit = [this](int which, int index, const Layer &l, std::uint64_t rev)
        { commitLayer(which, index, l, rev); };
        wave.dropFiles = [this](const StringArray &f) { import(pad, f, false); };
        keyboard.setVelocity([this] { return float(velocity.getValue() / 127.); });
        for (int i = 0; i < padCount; ++i)
        {
            auto cell = std::make_unique<PadCell>(i);
            cell->down = [this](int i, float v, bool silent) { pressPad(i, v, silent); };
            cell->up = [this] { releaseMouse(); };
            cell->tap = [this](int n) { tap(n); };
            cell->options = [this](int n)
            {
                select(n);
                menu(*pads[size_t(n)]);
            };
            cell->dropped = [this](int n, const StringArray &f)
            {
                if (task)
                {
                    message("Finish or cancel the current sample import first.");
                    return;
                }
                select(n);
                import(n, f, false);
            };
            cell->across = [this](juce::Point<int> at, bool silent)
            {
                for (int n = 0; n < padCount; ++n)
                {
                    auto *p = pads[size_t(n)].get();
                    if (p && p->getScreenBounds().contains(at))
                    {
                        if (n != mousePad && n != pad)
                            pressPad(n, p->velocityAt(float(p->getLocalPoint(nullptr, at).y)), silent);
                        return;
                    }
                }
                releaseMouse();
            };
            addAndMakeVisible(*cell);
            pads[size_t(i)] = std::move(cell);
        }
        setResizable(true, true);
        setResizeLimits(724, 492, 1600, 1060);
        setSize(950, 600);
        wave.setAutoScale(automatic);
        pad = jlimit(0, padCount - 1, p.uiPad());
        layer = p.uiLayer();
        refresh();
        setPage(0);
        message("Drop WAV or AIFF files onto a pad to add layers.");
        startTimerHz(30);
    }
    ~Editor() override
    {
        stopTimer();
        stopPads();
        if (task)
            task->cancel = true;
        chooser.reset();
        setLookAndFeel(nullptr);
    }
    void visibilityChanged() override
    {
        if (!isShowing())
            stopPads();
    }
    void focusOfChildComponentChanged(FocusChangeType) override
    {
        if (!hasKeyboardFocus(true))
            stopPads();
    }
    int getControlParameterIndex(Component &control) override
    {
        for (auto *c = &control; c; c = c->getParentComponent())
            if (c->getProperties().contains("meridianParameter"))
                return int(c->getProperties()["meridianParameter"]);
        return -1;
    }
    bool keyPressed(const KeyPress &key) override
    {
        if (key.getModifiers().isAnyModifierKeyDown())
            return false;
        auto *focus = Component::getCurrentlyFocusedComponent();
        if (dynamic_cast<TextEditor *>(focus) || (focus && focus->findParentComponentOfClass<TextEditor>()))
            return false;
        int code = key.getKeyCode(), target = pad;
        if (code == KeyPress::leftKey)
            target = jmax(0, pad - 1);
        else if (code == KeyPress::rightKey)
            target = jmin(15, pad + 1);
        else if (code == KeyPress::upKey)
            target = jmin(15, pad + 4);
        else if (code == KeyPress::downKey)
            target = jmax(0, pad - 4);
        else if (code == KeyPress::spaceKey || code == KeyPress::returnKey)
        {
            tap(pad);
            return true;
        }
        else
        {
            for (int i = 0; i < padCount; ++i)
                if (CharacterFunctions::toUpperCase(code) == groupKeys[i])
                {
                    if (!keyboardDown[size_t(i)])
                    {
                        keyboardDown[size_t(i)] = true;
                        select(i);
                        p.audition(i, true, float(velocity.getValue() / 127.));
                    }
                    return true;
                }
            return false;
        }
        select(target);
        pads[size_t(target)]->grabKeyboardFocus();
        return true;
    }
    bool keyStateChanged(bool) override
    {
        for (int i = 0; i < padCount; ++i)
            if (keyboardDown[size_t(i)] && !KeyPress::isKeyCurrentlyDown(groupKeys[i]))
            {
                keyboardDown[size_t(i)] = false;
                p.audition(i, false);
            }
        return false;
    }
    void resized() override;
    void paint(Graphics &g) override;

  private:
    Processor &p;
    Skin skin;
    std::shared_ptr<const Kit> kit;
    std::uint64_t version = 0;
    std::array<std::unique_ptr<PadCell>, padCount> pads;
    std::array<std::unique_ptr<PadControls>, padCount> inspectors;
    ComboBox presets, auditionMode, layerSelect, units;
    Slider master, velocity;
    Label padName, statusLabel;
    SampleView wave;
    KeyboardSetup keyboard;
    TextButton add, actions, waveButton, mapButton, keyButton, cancel, zoomOut, zoomIn, fit, allVel, loopButton;
    TextEditor trimIn, trimOut, velLow, velHigh;
    std::unique_ptr<ValueState::SliderAttachment> masterLink;
    std::unique_ptr<FileChooser> chooser;
    std::shared_ptr<ImportTask> task;
    Rectangle<int> grid, editor, controls, footer;
    int pad = 0, layer = 0, page = 0, mousePad = -1, tapPad = -1;
    uint32 tapUntil = 0;
    int renameTarget = -1;
    std::uint64_t renameRevision = 0;
    bool loading = false, automatic = true;
    std::array<int, padCount> rememberedLayers{};
    std::array<bool, padCount> keyboardDown{};
    std::array<float, 2> levels{};
    void refresh();
    void select(int n, int l = -1);
    void setPage(int);
    void updateFields(const Layer &);
    void message(const String &what)
    {
        statusLabel.setText(what, dontSendNotification);
        statusLabel.setTooltip(what);
    }
    void commitLayer(int, int, Layer, std::uint64_t);
    void typedTrim();
    void editLoop();
    void typedVelocity();
    void menu(Component &);
    void browse(bool);
    void import(int, const StringArray &, bool);
    const Layer *current() const
    {
        if (!kit)
            return nullptr;
        auto &ls = kit->pads[size_t(pad)].layers;
        return isPositiveAndBelow(layer, int(ls.size())) ? &ls[size_t(layer)] : nullptr;
    }
    void releaseMouse()
    {
        if (mousePad >= 0)
        {
            p.audition(mousePad, false);
            mousePad = -1;
        }
    }
    void stopPads()
    {
        releaseMouse();
        if (tapPad >= 0)
        {
            p.audition(tapPad, false);
            tapPad = -1;
        }
        for (int i = 0; i < padCount; ++i)
            if (keyboardDown[size_t(i)])
            {
                keyboardDown[size_t(i)] = false;
                p.audition(i, false);
            }
        keyboard.release();
    }
    void pressPad(int i, float v, bool silent)
    {
        releaseMouse();
        select(i);
        if (silent || auditionMode.getSelectedId() == 3)
            return;
        mousePad = i;
        p.audition(i, true, auditionMode.getSelectedId() == 2 ? v : float(velocity.getValue() / 127.));
    }
    void tap(int i)
    {
        select(i);
        if (auditionMode.getSelectedId() == 3)
            return;
        if (tapPad >= 0)
            p.audition(tapPad, false);
        tapPad = i;
        p.audition(i, true, float(velocity.getValue() / 127.));
        tapUntil = Time::getMillisecondCounter() + 160;
    }
    void timerCallback() override;
};
void Editor::refresh()
{
    const auto first = p.revision();
    auto next = p.snapshot();
    const auto now = p.revision();
    if (!next || first != now)
        return;
    kit = std::move(next);
    version = now;
    {
        ScopedValueSetter<bool> guard(loading, true);
        presets.setSelectedId(p.getCurrentProgram() + 1, dontSendNotification);
        keyboard.setKit(*kit);
    }
    select(pad, layer);
}
void Editor::select(int n, int requested)
{
    if (!kit || !isPositiveAndBelow(n, padCount))
        return;
    ScopedValueSetter<bool> guard(loading, true);
    if (inspectors[size_t(pad)] && n != pad)
        inspectors[size_t(pad)]->setVisible(false);
    if (n != pad && requested < 0)
        requested = rememberedLayers[size_t(n)];
    pad = n;
    const auto &sound = kit->pads[size_t(pad)];
    layer = sound.layers.empty()
                ? -1
                : jlimit(0, int(sound.layers.size()) - 1, requested < 0 ? jmax(0, layer) : requested);
    rememberedLayers[size_t(pad)] = jmax(0, layer);
    p.setUiSelection(pad, layer);
    if (!inspectors[size_t(pad)])
    {
        inspectors[size_t(pad)] = std::make_unique<PadControls>(p, pad);
        addChildComponent(*inspectors[size_t(pad)]);
    }
    auto &inspector = *inspectors[size_t(pad)];
    inspector.setVisible(true);
    inspector.setBounds(controls);
    inspector.name(sound.name);
    for (int i = 0; i < padCount; ++i)
        pads[size_t(i)]->configure(kit->pads[size_t(i)].name, int(kit->pads[size_t(i)].layers.size()), i == pad);
    padName.setText(sound.name.isEmpty() ? "Empty pad" : sound.name, dontSendNotification);
    layerSelect.clear(dontSendNotification);
    for (int i = 0; i < int(sound.layers.size()); ++i)
    {
        const auto &item = sound.layers[size_t(i)];
        layerSelect.addItem(String(i + 1) + "   " + (item.sample ? item.sample->name : String("Empty")), i + 1);
    }
    layerSelect.setTextWhenNothingSelected("No sample layers");
    layerSelect.setSelectedId(layer + 1, dontSendNotification);
    layerSelect.setEnabled(layer >= 0);
    wave.setKit(kit, pad, layer, version);
    if (auto *l = current())
        updateFields(*l);
    else
        for (auto *f : {&trimIn, &trimOut, &velLow, &velHigh})
            f->setText({}, false);
    setPage(page);
    repaint();
}
void Editor::setPage(int which)
{
    page = jlimit(0, 2, which);
    if (page != 2)
        keyboard.release();
    waveButton.setToggleState(page == 0, dontSendNotification);
    mapButton.setToggleState(page == 1, dontSendNotification);
    keyButton.setToggleState(page == 2, dontSendNotification);
    wave.setVisible(page != 2);
    keyboard.setVisible(page == 2);
    layerSelect.setVisible(page != 2);
    wave.setMapping(page == 1);
    for (auto *v : std::initializer_list<Component *>{&units, &trimIn, &trimOut, &zoomOut, &zoomIn, &fit, &loopButton})
    {
        v->setVisible(page == 0);
        v->setEnabled(current() != nullptr);
    }
    loopButton.setEnabled(current() && endOf(*current()) - current()->startFrame >= 3);
    loopButton.setButtonText(current() && current()->loop ? "Loop on" : "Loop");
    for (auto *v : std::initializer_list<Component *>{&velLow, &velHigh, &allVel})
    {
        v->setVisible(page == 1);
        v->setEnabled(current() != nullptr);
    }
    if (page == 2)
        keyboard.refresh();
    if (auto *l = current())
        updateFields(*l);
    repaint(editor);
}
void Editor::updateFields(const Layer &l)
{
    if (!l.sample)
        return;
    const bool frames = units.getSelectedId() == 1;
    auto fmt = [&](int f) { return frameText(f, *l.sample, frames); };
    auto set = [](TextEditor &e, const String &value)
    {
        if (e.getText() != value)
            e.setText(value, false);
    };
    set(trimIn, fmt(l.startFrame));
    set(trimOut, fmt(endOf(l)));
    set(velLow, String(l.velocityLow));
    set(velHigh, String(l.velocityHigh));
}
void Editor::commitLayer(int n, int at, Layer edited, std::uint64_t expected)
{
    if (!kit || p.revision() != expected || !isPositiveAndBelow(n, padCount))
    {
        message("The kit changed. Select the layer again.");
        refresh();
        return;
    }
    auto next = kit->pads[size_t(n)].layers;
    if (!isPositiveAndBelow(at, int(next.size())))
        return;
    const auto& original = next[size_t(at)];
    const bool trimMoved = original.startFrame != edited.startFrame || original.endFrame != edited.endFrame;
    const bool trimRemovedLoop = trimMoved && edited.loop && !detail::validLoop(*edited.loop, edited.startFrame, endOf(edited));
    if (trimRemovedLoop) edited.loop.reset();
    next[size_t(at)] = std::move(edited);
    auto r = p.replaceLayers(n, std::move(next), expected);
    if (r.failed())
        message(r.getErrorMessage());
    else if (trimRemovedLoop)
        message("Trim updated. The sustain loop was outside the new trim and was removed.");
    else
        message("Updated " + kit->pads[size_t(n)].name + separator + "Layer " + String(at + 1));
    refresh();
}
void Editor::typedTrim()
{
    auto *l = current();
    if (!l || !l->sample)
        return;
    const bool frames = units.getSelectedId() == 1;
    const auto a = parseFrame(trimIn.getText(), l->startFrame, *l->sample, frames);
    const auto b = parseFrame(trimOut.getText(), endOf(*l), *l->sample, frames);
    if (!a || !b || *a >= *b)
    {
        message("Trim end must follow trim start inside this sample.");
        return;
    }
    auto edited = *l;
    edited.startFrame = *a;
    edited.endFrame = *b == edited.sample->pcm.getNumSamples() ? -1 : *b;
    commitLayer(pad, layer, std::move(edited), version);
}
void Editor::editLoop()
{
    const auto* zone = current();
    if (!zone || endOf(*zone) - zone->startFrame < 3) return;
    const int n = pad, which = layer, length = endOf(*zone) - zone->startFrame;
    const auto revision = version;
    const bool frames = units.getSelectedId() == 1;
    const int inset = length >= 6 ? length / 4 : 0;
    const int width = length - 2 * inset;
    const SustainLoop initial{zone->startFrame + inset, endOf(*zone) - inset,
                              jlimit(1, (width - 1) / 2, roundToInt(.005 * zone->sample->sampleRate))};
    const auto values = zone->loop.value_or(initial);
    const auto shown = [&](int frame) { return frameText(frame, *zone->sample, frames); };
    const String unit(frames ? "frames" : "ms");
    auto message = String("Gate voices repeat this part of the sample while the note is held. "
                          "The crossfade joins the boundaries and is counted once per cycle.");
    if (zone->clock)
        message += " Applying a loop releases the slice's original timing lock.";
    auto* form = new AlertWindow("Sustain loop", message, MessageBoxIconType::NoIcon, &loopButton);
    form->addTextEditor("start", shown(values.startFrame), "Loop in (" + unit + ")");
    form->addTextEditor("end", shown(values.endFrame), "Loop out (" + unit + ")");
    form->addTextEditor("crossfade", shown(values.crossfadeFrames), "Crossfade (" + unit + ")");
    form->addButton("Apply", 1, KeyPress(KeyPress::returnKey));
    if (zone->loop) form->addButton("Remove loop", 2);
    form->addButton("Cancel", 0, KeyPress(KeyPress::escapeKey));
    auto safe = Component::SafePointer<Editor>(this);
    form->enterModalState(true, ModalCallbackFunction::create(
        [safe, form = Component::SafePointer<AlertWindow>(form), n, which, revision, frames, values](int result) {
        if (!safe || !form || result == 0) return;
        if (safe->p.revision() != revision || safe->pad != n || safe->layer != which || !safe->current())
        {
            safe->message("The selected layer changed. Open its sustain loop again.");
            return;
        }
        auto edited = *safe->current();
        if (result == 2)
            edited.loop.reset();
        else
        {
            const auto frame = [&](const char* id, int previous) {
                return parseFrame(form->getTextEditorContents(id), previous, *edited.sample, frames);
            };
            const auto start = frame("start", values.startFrame), end = frame("end", values.endFrame);
            const auto crossfade = frame("crossfade", values.crossfadeFrames);
            if (!start || !end || !crossfade ||
                !detail::validLoop({*start, *end, *crossfade}, edited.startFrame, endOf(edited)))
            {
                safe->message("Choose loop points inside the trim and a crossfade shorter than half the loop.");
                return;
            }
            edited.loop = SustainLoop{*start, *end, *crossfade};
            edited.clock.reset();
        }
        safe->commitLayer(n, which, std::move(edited), revision);
    }), true);
}
void Editor::typedVelocity()
{
    auto *l = current();
    if (!l)
        return;
    auto a = velLow.getText().trim(), b = velHigh.getText().trim();
    if (a.isEmpty() || b.isEmpty() || a.length() > 3 || b.length() > 3 || !a.containsOnly("0123456789") ||
        !b.containsOnly("0123456789") || a.getIntValue() < 1 || b.getIntValue() > 127 ||
        a.getIntValue() > b.getIntValue())
    {
        message("Enter a velocity range from 1 to 127, with the lower value first.");
        return;
    }
    auto edited = *l;
    edited.velocityLow = a.getIntValue();
    edited.velocityHigh = b.getIntValue();
    commitLayer(pad, layer, std::move(edited), version);
}
void Editor::menu(Component &anchor)
{
    if (!kit)
        return;
    const int n = pad, which = layer;
    const auto revision = version;
    PopupMenu m;
    m.addSectionHeader("Pad " + padNumber(n) + " / " + kit->pads[size_t(n)].name);
    m.addItem(1, "Add sample layers...", !task && kit->pads[size_t(n)].layers.size() < maxLayers);
    m.addItem(2, "Replace selected sample...", !task && current());
    m.addItem(3, "Remove selected layer", !task && current());
    m.addSeparator();
    m.addItem(4, "Rename pad...");
    m.addItem(5, "Reset sample trim", current() != nullptr);
    m.addItem(6, "Zoom to trimmed region", current() != nullptr);
    m.addItem(7, "Fit waveform amplitude", true, automatic);
    Component::SafePointer<Editor> safe(this);
    m.showMenuAsync(PopupMenu::Options().withTargetComponent(&anchor),
                    [safe, n, which, revision](int id)
                    {
                        if (!safe || id == 0)
                            return;
                        if (revision != safe->p.revision() || safe->pad != n || safe->layer != which)
                        {
                            safe->message("The selected layer changed. Open its actions again.");
                            return;
                        }
                        if (id == 1 || id == 2)
                            safe->browse(id == 2);
                        else if (id == 3)
                        {
                            auto r = safe->p.removeLayer(n, which);
                            safe->message(r.wasOk() ? "Layer removed." : r.getErrorMessage());
                            safe->refresh();
                        }
                        else if (id == 4)
                            safe->padName.showEditor();
                        else if (id == 5 && safe->current())
                        {
                            auto l = *safe->current();
                            l.startFrame = 0;
                            l.endFrame = -1;
                            safe->commitLayer(n, which, std::move(l), revision);
                        }
                        else if (id == 6)
                        {
                            safe->setPage(0);
                            safe->wave.fit(true);
                        }
                        else if (id == 7)
                        {
                            safe->automatic = !safe->automatic;
                            safe->wave.setAutoScale(safe->automatic);
                        }
                    });
}
void Editor::browse(bool replace)
{
    if (!kit || task)
        return;
    int n = pad, l = layer;
    const auto revision = version;
    chooser = std::make_unique<FileChooser>(replace ? "Replace this sample" : "Add sample layers", File{},
                                            "*.wav;*.aif;*.aiff");
    auto safe = Component::SafePointer<Editor>(this);
    chooser->launchAsync(FileBrowserComponent::openMode | FileBrowserComponent::canSelectFiles |
                             (replace ? 0 : FileBrowserComponent::canSelectMultipleItems),
                         [safe, n, l, revision, replace](const FileChooser &dialog)
                         {
                             if (!safe)
                                 return;
                             StringArray paths;
                             for (auto &f : dialog.getResults())
                                 paths.add(f.getFullPathName());
                             if (paths.isEmpty())
                                 return;
                             if (revision != safe->p.revision())
                             {
                                 safe->message("The kit changed before the sample was chosen.");
                                 return;
                             }
                             safe->select(n, l);
                             safe->import(n, paths, replace);
                         });
}
void Editor::import(int n, const StringArray &paths, bool replace)
{
    if (!kit || paths.isEmpty())
        return;
    if (task)
    {
        message("Finish or cancel the current sample import first.");
        return;
    }
    const auto &original = kit->pads[size_t(n)].layers;
    if (!sampleFiles(paths))
    {
        message("Choose up to eight WAV or AIFF files.");
        return;
    }
    if ((replace && (paths.size() != 1 || !isPositiveAndBelow(layer, int(original.size())))) ||
        (!replace && int(original.size()) + paths.size() > maxLayers))
    {
        message("A pad holds eight layers. Replace or remove a layer to make room.");
        return;
    }
    task = std::make_shared<ImportTask>();
    task->pad = n;
    task->revision = version;
    task->replacement = original;
    task->replace = replace ? layer : -1;
    for (auto &path : paths)
        task->files.emplace_back(path);
    auto job = task;
    message("Loading " + String(paths.size()) + (paths.size() == 1 ? " sample into " : " samples into ") +
            kit->pads[size_t(n)].name + "...");
    cancel.setVisible(true);
    add.setEnabled(false);
    resized();
    editorWorkers().addJob([job] { job->load(); });
}
void Editor::timerCallback()
{
    if (tapPad >= 0 && int32(Time::getMillisecondCounter() - tapUntil) >= 0)
    {
        p.audition(tapPad, false);
        tapPad = -1;
    }
    if (task && task->done.load(std::memory_order_acquire))
    {
        auto completed = std::move(task);
        task.reset();
        if (completed->cancel.load())
            message("Sample import canceled.");
        else if (completed->result.failed())
            message(completed->result.getErrorMessage());
        else
        {
            auto r = p.replaceLayers(completed->pad, std::move(completed->replacement), completed->revision);
            if (r.wasOk())
            {
                if (pad == completed->pad)
                    layer = completed->last;
                message(completed->replace >= 0
                            ? "Replaced the selected sample."
                            : "Added " + String(int(completed->files.size())) +
                                  (completed->files.size() == 1 ? " sample to " : " samples to ") +
                                  kit->pads[size_t(completed->pad)].name + ".");
            }
            else
                message(r.getErrorMessage());
        }
        cancel.setVisible(false);
        resized();
        refresh();
    }
    if (!isShowing())
    {
        stopPads();
        return;
    }
    if (p.revision() != version)
        refresh();
    if (!kit)
        return;
    add.setEnabled(!task && kit->pads[size_t(pad)].layers.size() < maxLayers);
    keyboard.refresh();
    for (int i = 0; i < padCount; ++i)
    {
        auto m = p.meter(i);
        pads[size_t(i)]->setActivity(m.peak, mousePad == i || tapPad == i || keyboardDown[size_t(i)]);
        if (i == pad)
            wave.updatePlayhead(m);
    }
    levels = {p.outputPeak(0), p.outputPeak(1)};
    repaint(getWidth() - 100, 0, 100, 61);
    repaint(footer);
}
void Editor::resized()
{
    const int w = getWidth(), h = getHeight(), padEdge = w < 800 ? 10 : 16, gap = 9;
    const int head = 61;
    int mw = w < 800 ? 124 : 161, pw = w < 800 ? 163 : 205;
    master.setBounds(w - padEdge - 89 - mw, 26, mw, 25);
    presets.setBounds(master.getX() - 10 - pw, 25, pw, 27);
    auto area = Rectangle<int>(padEdge, head, w - padEdge * 2, h - head - 25);
    controls = area.removeFromBottom(jlimit(135, 176, roundToInt(h * .25f)));
    area.removeFromBottom(gap);
    int gw = jlimit(230, 432, roundToInt(area.getWidth() * .34));
    grid = area.removeFromLeft(gw);
    area.removeFromLeft(gap);
    editor = area;
    auditionMode.setBounds(grid.getRight() - jmin(123, grid.getWidth() / 2) - 9, grid.getY() + 8,
                           jmin(123, grid.getWidth() / 2), 24);
    auto padArea = grid.reduced(9, 0).withTrimmedTop(40).withTrimmedBottom(37);
    int pgap = 5;
    for (int i = 0; i < padCount; ++i)
    {
        int col = i % 4, row = 3 - i / 4;
        int x = padArea.getX() + col * (padArea.getWidth() + pgap) / 4,
            y = padArea.getY() + row * (padArea.getHeight() + pgap) / 4;
        int end = padArea.getX() + (col + 1) * (padArea.getWidth() + pgap) / 4 - pgap,
            b = padArea.getY() + (row + 1) * (padArea.getHeight() + pgap) / 4 - pgap;
        if (pads[size_t(i)])
            pads[size_t(i)]->setBounds(x, y, jmax(0, end - x), jmax(0, b - y));
    }
    velocity.setBounds(grid.getX() + 60, grid.getBottom() - 30, grid.getWidth() - 70, 23);
    actions.setBounds(editor.getRight() - 72, editor.getY() + 9, 62, 25);
    add.setBounds(actions.getX() - 92, actions.getY(), 86, 25);
    padName.setBounds(editor.getX() + 12, editor.getY() + 6, add.getX() - editor.getX() - 19, 29);
    const int top = editor.getY() + 43, marg = 10;
    bool small = editor.getWidth() < 492;
    int tab = small ? 53 : 74;
    keyButton.setButtonText(small ? "Keys" : "Keyboard");
    mapButton.setButtonText(small ? "Map" : "Velocity map");
    waveButton.setButtonText(small ? "Wave" : "Waveform");
    keyButton.setBounds(editor.getRight() - marg - tab, top, tab, 24);
    mapButton.setBounds(keyButton.getX() - tab - (small ? 3 : 12), top, tab + (small ? 0 : 9), 24);
    waveButton.setBounds(mapButton.getX() - tab - 3, top, tab, 24);
    layerSelect.setBounds(editor.getX() + marg, top, waveButton.getX() - editor.getX() - marg - 7, 24);
    auto rest = editor.reduced(marg, 0).withTrimmedTop(75).withTrimmedBottom(7);
    keyboard.setBounds(rest);
    auto bottom = rest.removeFromBottom(44);
    rest.removeFromBottom(3);
    wave.setBounds(rest);
    int y = bottom.getY() + 16;
    const int ww = bottom.getWidth();
    auto x = bottom.getX();
    int size = jlimit(67, 102, (ww - 244) / 2);
    trimIn.setBounds(x, y, size, 22);
    trimOut.setBounds(trimIn.getRight() + 6, y, size, 22);
    units.setBounds(trimOut.getRight() + 6, y, 72, 22);
    fit.setBounds(bottom.getRight() - 34, y, 34, 22);
    zoomIn.setBounds(fit.getX() - 26, y, 23, 22);
    zoomOut.setBounds(zoomIn.getX() - 26, y, 23, 22);
    loopButton.setBounds(zoomOut.getX() - 63, y, 56, 22);
    velLow.setBounds(x, y, 68, 22);
    velHigh.setBounds(x + 75, y, 68, 22);
    allVel.setBounds(bottom.getRight() - 86, y, 86, 22);
    if (inspectors[size_t(pad)])
        inspectors[size_t(pad)]->setBounds(controls);
    footer = {padEdge, h - 24, w - 2 * padEdge, 23};
    cancel.setBounds(footer.getRight() - 61, footer.getY() + 1, 61, 21);
    statusLabel.setBounds(footer.withTrimmedRight(cancel.isVisible() ? 70 : 99));
}
void Editor::paint(Graphics &g)
{
    g.fillAll(shell);
    const int padX = getWidth() < 800 ? 10 : 16;
    const float x = float(padX + 2), y = 13.f;
    Path mark;
    mark.addEllipse(x, y + 1, 30, 30);
    g.setColour(mint.withAlpha(.82f));
    g.strokePath(mark, PathStrokeType(1.4f));
    for (float a : {.30f, .62f})
    {
        Path arc;
        arc.addEllipse(x + 15 - 15 * a, y + 1, 30 * a, 30);
        g.setColour(mint.withAlpha(a < .5f ? .92f : .54f));
        g.strokePath(arc, PathStrokeType(1.3f));
    }
    g.setColour(mint.withAlpha(.8f));
    g.drawLine(x + 1, y + 16, x + 29, y + 16, 1.3f);
    words(g, "Meridian", {padX + 42, 5, 180, 31}, 25, paper, true);
    words(g, "Pad sampler", {padX + 43, 35, 160, 16}, 11.7f, soft);
    words(g, "Factory kit", presets.getBounds().translated(1, -18).withHeight(17), 11.4f, soft, true);
    words(g, "Master gain", master.getBounds().translated(1, -18).withHeight(17), 11.4f, soft, true);
    int mx = master.getRight() + 10;
    for (int i = 0; i < 2; ++i)
    {
        float yy = float(25 + i * 13);
        mono(g, i == 0 ? "L" : "R", {mx, roundToInt(yy) - 3, 12, 13}, 10, soft);
        float level = Decibels::gainToDecibels(jmax(0.f, levels[size_t(i)]), -48.f);
        float width = float(getWidth() - padX - mx - 15);
        g.setColour(line);
        g.fillRoundedRectangle(mx + 14.f, yy, width, 4, 2);
        g.setColour(level >= 0 ? pigments[0] : mint);
        g.fillRoundedRectangle(mx + 14.f, yy, width * jlimit(0.f, 1.f, (48 + level) / 48), 4, 2);
    }
    panel(g, grid);
    panel(g, editor);
    words(g, "Pads", {grid.getX() + 12, grid.getY() + 4, auditionMode.getX() - grid.getX() - 16, 30}, 16, paper,
          true);
    words(g, "Velocity", {grid.getX() + 11, velocity.getY(), 50, velocity.getHeight()}, 11.5f, soft, true);
    if (page == 2)
    {
        words(g, "MIDI playback", layerSelect.getBounds(), 13, soft, true);
    }
    else if (page == 0)
    {
        words(g, "Trim in", trimIn.getBounds().translated(0, -16).withHeight(16), 11, soft, true);
        words(g, "Trim out", trimOut.getBounds().translated(0, -16).withHeight(16), 11, soft, true);
        if (current() && zoomOut.getX() - units.getRight() > 92)
        {
            auto &smp = *current()->sample;
            mono(g,
                 String(smp.sampleRate / 1000., smp.sampleRate == 44100 ? 1 : 0) + " kHz" + separator +
                     (smp.pcm.getNumChannels() == 2 ? "Stereo" : "Mono"),
                 {units.getRight() + 7, trimIn.getY(), jmax(0, loopButton.getX() - units.getRight() - 11), 22},
                 10.4f, soft);
        }
    }
    else
    {
        words(g, "Low velocity", velLow.getBounds().translated(0, -16).withHeight(16), 11, soft, true);
        words(g, "High velocity", velHigh.getBounds().translated(0, -16).withHeight(16), 11, soft, true);
        if (kit && current())
            mono(g, rangeLabel(kit->pads[size_t(pad)], layer),
                 {velHigh.getRight() + 7, velHigh.getY(), allVel.getX() - velHigh.getRight() - 13, 22}, 10.9f,
                 mint, Justification::centred);
    }
    if (!task)
        mono(g, String(p.activeVoices()) + " / " + String(maxVoices) + " voices",
             footer.withWidth(102).withX(footer.getRight() - 102), 10.2f, soft, Justification::centredRight);
}
} // namespace
std::unique_ptr<AudioProcessorEditor> makeEditor(Processor &p)
{
    return std::make_unique<Editor>(p);
}
} // namespace studio::meridian
