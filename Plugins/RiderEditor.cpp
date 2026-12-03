#include "Rider.h"
#include "../Source/UI/BrandFonts.h"
#include <array>

namespace studio::rider
{
namespace
{
using namespace juce;
const Colour base{0xff10181d}, panel{0xff17242b}, well{0xff101c22}, edge{0xff33444b};
const Colour text{0xfff2f3e8}, soft{0xffadbdc3}, mint{0xff83edcf}, coral{0xffeca582}, lilac{0xffc2adee};
void words(Graphics &g, String s, Rectangle<int> area, Font font, Colour c,
           Justification j = Justification::centredLeft)
{
    g.setColour(c);
    g.setFont(font);
    g.drawText(s, area, j, true);
}
void skin(Graphics &g, Rectangle<int> a)
{
    g.setColour(panel);
    g.fillRoundedRectangle(a.toFloat(), 8);
    g.setColour(edge);
    g.drawRoundedRectangle(a.toFloat().reduced(.5f), 8, 1);
}
String number(float v)
{
    return std::isfinite(v) && v > -110 ? String(v, 1) : String::fromUTF8("—");
}
class Control final : public Component
{
  public:
    Control(Processor &proc, const char *id, const char *title, const char *unit, Colour col)
        : name(title), colour(col)
    {
        auto *p = proc.state.getParameter(id);
        knob.setTitle(p->getName(128));
        knob.setTooltip(p->getName(128));
        knob.setSliderStyle(Slider::LinearHorizontal);
        knob.setTextBoxStyle(Slider::TextBoxRight, false, 67, 22);
        knob.setColour(Slider::trackColourId, col);
        knob.setColour(Slider::thumbColourId, col);
        knob.setColour(Slider::backgroundColourId, edge);
        knob.setColour(Slider::textBoxTextColourId, text);
        knob.setColour(Slider::textBoxBackgroundColourId, well);
        knob.setColour(Slider::textBoxOutlineColourId, edge);
        knob.setTextValueSuffix(String(" ") + unit);
        knob.setDoubleClickReturnValue(true, p->convertFrom0to1(p->getDefaultValue()));
        addAndMakeVisible(knob);
        link = std::make_unique<AudioProcessorValueTreeState::SliderAttachment>(proc.state, id, knob);
    }
    void paint(Graphics &g) override
    {
        words(g, name, getLocalBounds().reduced(4, 0).removeFromTop(17), brand::font(12, true), soft);
    }
    void resized() override
    {
        knob.setBounds(getLocalBounds().withTrimmedTop(17));
    }

  private:
    String name;
    Colour colour;
    Slider knob;
    std::unique_ptr<AudioProcessorValueTreeState::SliderAttachment> link;
};
class Editor final : public AudioProcessorEditor, private Timer
{
  public:
    explicit Editor(Processor &proc) : AudioProcessorEditor(proc), p(proc)
    {
        setOpaque(true);
        program.setTitle("Tide Rider preset");
        mode.setTitle("Target source");
        for (int i = 0; i < p.getNumPrograms(); ++i)
            program.addItem(p.getProgramName(i), i + 1);
        program.setSelectedId(p.getCurrentProgram() + 1, dontSendNotification);
        program.onChange = [this] { p.setCurrentProgram(program.getSelectedId() - 1); };
        mode.addItemList({"Fixed target", "Music bed"}, 1);
        for (auto *box : {&program, &mode})
        {
            box->setColour(ComboBox::backgroundColourId, well);
            box->setColour(ComboBox::textColourId, text);
            box->setColour(ComboBox::outlineColourId, edge);
            addAndMakeVisible(*box);
        }
        modeLink = std::make_unique<AudioProcessorValueTreeState::ComboBoxAttachment>(p.state, "mode", mode);
        constexpr const char *ids[]{"target", "boost", "cut",    "offset", "response",
                                    "gate",   "hold",  "amount", "trim"};
        constexpr const char *labels[]{"Target",     "Upward range", "Downward range",
                                       "Above bed",  "Response",     "Activity threshold",
                                       "Pause hold", "Ride amount",  "Output trim"};
        constexpr const char *units[]{"LUFS", "dB", "dB", "LU", "ms", "LUFS", "ms", "%", "dB"};
        for (int i = 0; i < 9; ++i)
        {
            controls[i] = std::make_unique<Control>(p, ids[i], labels[i], units[i],
                                                    i < 4   ? mint
                                                    : i < 7 ? lilac
                                                            : coral);
            addAndMakeVisible(*controls[i]);
        }
        chart.setTitle("History display");
        chart.addItemList({"Gain history", "Level history"}, 1);
        chart.setSelectedId(1, dontSendNotification);
        chart.onChange = [this] { repaint(); };
        hold.setButtonText("Hold");
        hold.setTitle("Hold history display");
        hold.setTooltip("Hold the graph for inspection while audio continues.");
        hold.setClickingTogglesState(true);
        addAndMakeVisible(chart);
        addAndMakeVisible(hold);
        learn.setButtonText("Capture input");
        learn.setTitle("Capture input as fixed target");
        learn.setTooltip("Set Target to the current active input loudness.");
        learn.onClick = [this]
        {
            const auto m = p.meters();
            if (!m.active)
                return;
            auto *target = p.state.getParameter("target");
            target->beginChangeGesture();
            target->setValueNotifyingHost(target->convertTo0to1(jlimit(-48.f, -6.f, m.input)));
            target->endChangeGesture();
        };
        addAndMakeVisible(learn);
        setResizable(true, true);
        setResizeLimits(614, 404, 1320, 840);
        setSize(790, 500);
        timerCallback();
        startTimerHz(25);
    }
    void resized() override
    {
        auto area = getLocalBounds().reduced(18, 12);
        auto top = area.removeFromTop(42);
        program.setBounds(top.removeFromRight(jmin(255, getWidth() / 3)).reduced(0, 3));
        area.removeFromTop(9);
        auto meters = area.removeFromTop(48);
        values = meters;
        area.removeFromTop(9);
        auto footer = area.removeFromBottom(153);
        auto target = footer.removeFromTop(31);
        mode.setBounds(target.removeFromLeft(153));
        target.removeFromLeft(7);
        learn.setBounds(target.removeFromLeft(116));
        footer.removeFromTop(8);
        for (int row = 0; row < 2; ++row)
        {
            auto line = footer.removeFromTop(50);
            const int n = row ? 5 : 4;
            for (int col = 0; col < n; ++col)
                controls[row ? 4 + col : col]->setBounds(
                    line.removeFromLeft(line.getWidth() / (n - col)).reduced(3, 1));
            footer.removeFromTop(4);
        }
        graph = area.withTrimmedBottom(9);
        auto head = graph.reduced(9, 5).removeFromTop(24);
        hold.setBounds(head.removeFromRight(55));
        head.removeFromRight(5);
        chart.setBounds(head.removeFromRight(119));
    }
    void paint(Graphics &g) override
    {
        g.fillAll(base);
        auto title = Rectangle<int>(20, 11, getWidth() / 2, 43);
        g.setColour(mint);
        Path wave;
        wave.startNewSubPath(21, 35);
        wave.cubicTo(27, 35, 26, 19, 34, 19);
        wave.cubicTo(43, 19, 39, 41, 48, 41);
        wave.cubicTo(54, 41, 57, 27, 61, 27);
        g.strokePath(wave, PathStrokeType(2.8f, PathStrokeType::curved, PathStrokeType::rounded));
        words(g, "Tide Rider", title.withTrimmedLeft(53), brand::font(27, true), text);
        auto v = values;
        const std::array<String, 4> captions{"Input", "Active target", "Ride gain", "Output"};
        const float data[]{current.input, current.target, current.gain, current.out};
        for (int i = 0; i < 4; ++i)
        {
            auto cell = v.removeFromLeft(v.getWidth() / (4 - i)).reduced(3, 0);
            skin(g, cell);
            cell.reduce(10, 3);
            words(g, captions[i], cell.removeFromTop(16), brand::font(11.5f, true), soft);
            const auto s = i == 2 ? ((data[i] > 0 ? String("+") : String{}) + String(data[i], 1) + " dB")
                                  : number(data[i]) + " LUFS";
            words(g, s, cell, brand::mono(15), i == 2 ? coral : i == 1 ? lilac : mint);
        }
        skin(g, graph);
        auto inner = graph.reduced(12, 7);
        auto header = inner.removeFromTop(22);
        auto status = header.withTrimmedRight(181);
        String display = p.settings().relative && !current.followingBed ? "Bed inactive / fixed target"
                         : !current.active                              ? "Below activity gate"
                         : current.followingBed                         ? "Following music bed"
                                                                        : "Following fixed target";
        words(g, display, status, brand::font(13, true), current.active ? mint : soft);
        inner.removeFromTop(6);
        auto axis = inner.removeFromLeft(35);
        auto labels = inner.removeFromBottom(14);
        auto plot = inner.reduced(0, 3).toFloat();
        const bool levels = chart.getSelectedId() == 2;
        const double range = jmax(6., p.settings().boost, p.settings().cut);
        auto y = [&](double n)
        {
            return levels ? float(plot.getBottom() - jlimit(0., 1., (n + 60.) / 60.) * plot.getHeight())
                          : float(plot.getCentreY() - jlimit(-1., 1., n / range) * plot.getHeight() * .5);
        };
        const std::array<double, 3> ticks =
            levels ? std::array<double, 3>{0, -30, -60} : std::array<double, 3>{range, 0, -range};
        for (double n : ticks)
        {
            g.setColour(edge);
            g.drawHorizontalLine(roundToInt(y(n)), plot.getX(), plot.getRight());
            words(g, (n > 0 ? "+" : "") + String(roundToInt(n)), {axis.getX(), roundToInt(y(n)) - 8, 31, 16},
                  brand::mono(10), soft);
        }
        auto draw = [&](auto field, Colour colour, bool filled)
        {
            Path line, fill;
            bool started = false;
            float last = 0;
            for (int i = 0; i < tape.count; ++i)
            {
                const auto x =
                    plot.getRight() - float(tape.count - 1 - i) * plot.getWidth() / (tape.samples.size() - 1);
                const float v = field(tape.samples[size_t(i)]);
                if (v < -110)
                {
                    started = false;
                    continue;
                }
                const auto yy = y(v);
                if (!started)
                {
                    line.startNewSubPath(x, yy);
                    fill.startNewSubPath(x, plot.getCentreY());
                    started = true;
                }
                else
                    line.lineTo(x, yy);
                fill.lineTo(x, yy);
                last = x;
            }
            if (started && filled)
            {
                fill.lineTo(last, plot.getCentreY());
                fill.closeSubPath();
                g.setColour(colour.withAlpha(.14f));
                g.fillPath(fill);
            }
            g.setColour(colour);
            g.strokePath(line, PathStrokeType(1.65f));
        };
        if (levels)
        {
            draw([](const Reading &r) { return r.input; }, soft, false);
            draw([](const Reading &r) { return r.target; }, lilac, false);
            if (p.settings().relative)
                draw([](const Reading &r) { return r.bed; }, coral, false);
            draw([](const Reading &r) { return r.out; }, mint, false);
            for (const auto &entry : std::initializer_list<std::pair<String, Colour>>{
                     {"Input", soft}, {"Output", mint}, {"Target", lilac}, {"Bed", coral}})
                if (entry.first != "Bed" || p.settings().relative)
                    words(g, entry.first, labels.removeFromLeft(48), brand::font(10.5f, true), entry.second);
        }
        else
            draw([](const Reading &r) { return r.gain; }, coral, true);
        words(g, "8 s", labels, brand::mono(10), soft, Justification::centredRight);
    }

  private:
    void timerCallback() override
    {
        current = p.meters();
        if (!hold.getToggleState())
            p.readHistory(tape);
        program.setSelectedId(p.getCurrentProgram() + 1, dontSendNotification);
        const bool bed = p.settings().relative;
        controls[3]->setEnabled(bed);
        controls[3]->setAlpha(bed ? 1.f : .48f);
        learn.setEnabled(current.active && !bed);
        repaint();
    }
    Processor &p;
    ComboBox program, mode, chart;
    TextButton learn, hold;
    std::unique_ptr<AudioProcessorValueTreeState::ComboBoxAttachment> modeLink;
    std::array<std::unique_ptr<Control>, 9> controls;
    Rectangle<int> graph, values;
    Reading current;
    Processor::History tape;
};
} // namespace
juce::AudioProcessorEditor *makeEditor(Processor &p)
{
    return new Editor(p);
}
} // namespace studio::rider
