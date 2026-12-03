#include "ControlRoom.h"
#include <array>
#include <cmath>

namespace studio
{
using namespace juce;
namespace
{
constexpr MonitorMode modes[]{MonitorMode::stereo, MonitorMode::mono,  MonitorMode::side,
                              MonitorMode::left,   MonitorMode::right, MonitorMode::swap};
const char *labels[]{"Stereo", "Mono", "Side", "Left", "Right", "Swap L/R"};
const char *tips[]{"Listen to the stereo program.",
                   "Sum left and right at half gain into both speakers.",
                   "Isolate the stereo difference with its original polarity in each speaker.",
                   "Play the left channel through both speakers.",
                   "Play the right channel through both speakers.",
                   "Exchange the monitor speakers."};
const char* const inputModes[]{"Off", "Auto", "Input"};
constexpr const char* bandNames[]{"Full range", "Sub", "Bass body", "Small speaker"};
String bandLabel(size_t i)
{
    if (i == 0) return bandNames[0];
    const auto limits = monitorBandLimits[i];
    return String(bandNames[i]) + "  " + String(int(limits.low)) + " to " + String(int(limits.high)) + " Hz";
}
class Desk final : public Component, private Timer
{
  public:
    Desk(Engine &e, std::function<void()> callback) : engine(e), changed(std::move(callback))
    {
        for (size_t i = 0; i < choices.size(); ++i)
        {
            auto &b = choices[i];
            b.setButtonText(labels[i]);
            b.setTitle("Monitor " + String(labels[i]));
            b.setTooltip(tips[i]);
            b.onClick = [this, i]
            {
                engine.setMonitorMode(modes[i]);
                update();
                changed();
            };
            addAndMakeVisible(b);
        }
        dim.setTitle("Dim monitoring by 18 dB");
        dim.setTooltip("Attenuate hardware playback by 18 dB.");
        dim.onClick = [this]
        {
            engine.setMonitorDim(!engine.monitorDim());
            update();
            changed();
        };
        addAndMakeVisible(dim);
        band.setTitle("Listening band");
        band.setTooltip("Filter hardware listening with eight dB of headroom. Applies to the mix and references.");
        for (size_t i = 0; i < std::size(bandNames); ++i)
            band.addItem(bandLabel(i), int(i + 1));
        band.onChange = [this]
        {
            const auto id = band.getSelectedId();
            if (id > 0) engine.setMonitorBand(MonitorBand(id - 1));
            update();
            changed();
        };
        addAndMakeVisible(band);
        inputMonitor.setTitle("Audio input monitoring");
        inputMonitor.setTooltip("Hear armed audio tracks through their effects. Auto follows Stop and Record. Input stays on during playback.");
        for (int i = 0; i < int(std::size(inputModes)); ++i)
            inputMonitor.addItem(inputModes[i], i + 1);
        inputMonitor.onChange = [this]
        {
            const int id = inputMonitor.getSelectedId();
            if (id > 0 && engine.setAudioInputMonitorMode(AudioInputMonitorMode(id - 1)))
                changed();
            update();
        };
        addAndMakeVisible(inputMonitor);
        update();
        setSize(610, 442);
    }
    void setMeterActive(bool visible)
    {
        if (visible)
        {
            count = 0;
            head = 0;
            startTimerHz(24);
            update();
        }
        else
            stopTimer();
    }
    void resized() override
    {
        auto area = getLocalBounds().reduced(20, 16);
        auto row = area.removeFromTop(35);
        dim.setBounds(row.removeFromRight(116));
        area.removeFromTop(12);
        row = area.removeFromTop(34);
        for (size_t i = 0; i < choices.size(); ++i)
        {
            choices[i].setBounds(row.removeFromLeft(row.getWidth() / int(choices.size() - i)).reduced(2, 0));
        }
        area.removeFromTop(10);
        bandLine = area.removeFromTop(31);
        band.setBounds(bandLine.withLeft(bandLine.getRight() - 258));
        area.removeFromTop(7);
        inputLine = area.removeFromTop(31);
        inputMonitor.setBounds(inputLine.withLeft(inputLine.getRight() - 134));
        area.removeFromTop(16);
        field = area.removeFromTop(area.getHeight() - 71);
        area.removeFromTop(9);
        levels = area;
    }
    void paint(Graphics &g) override
    {
        g.fillAll(ui::bg);
        ui::label(g, "Control room", {21, 11, getWidth() - 163, 29}, 23, ui::text, true);
        ui::label(g, "Listening band", bandLine.withTrimmedRight(268), 14, ui::text, true);
        ui::label(g, inputAvailable ? "Armed audio input" : "No active audio input",
                  inputLine.withTrimmedRight(144), 14, inputAvailable ? ui::text : ui::dim, true);
        g.setColour(ui::panel);
        g.fillRoundedRectangle(field.toFloat(), 7);
        auto r = field.reduced(13, 7);
        auto h = r.removeFromTop(24);
        ui::label(g, "Program correlation", h, 14, ui::text, true);
        ui::label(g, reading.correlationValid ? String(reading.correlation, 2) : String::fromUTF8("—"), h, 15,
                  ui::mint, true, Justification::centredRight);
        auto axis = r.removeFromLeft(25);
        auto area = r.reduced(2, 7).toFloat();
        const auto y = [&](float value) { return area.getCentreY() - value * area.getHeight() * .5f; };
        for (int v : {1, 0, -1})
        {
            const auto yy = y(float(v));
            g.setColour(v == 0 ? ui::quiet.withAlpha(.55f) : ui::line);
            g.drawHorizontalLine(roundToInt(yy), area.getX(), area.getRight());
            ui::label(g, v > 0 ? "+1" : String(v), {axis.getX(), roundToInt(yy) - 9, 24, 18}, 11, ui::dim);
        }
        Path trace;
        bool pen = false;
        for (int i = 0; i < count; ++i)
        {
            const int at = (head + int(history.size()) - count + i) % int(history.size());
            if (!std::isfinite(history[size_t(at)]))
            {
                pen = false;
                continue;
            }
            const float x = area.getRight() - (count - 1 - i) * area.getWidth() / float(history.size() - 1);
            if (!pen)
                trace.startNewSubPath(x, y(history[size_t(at)]));
            else
                trace.lineTo(x, y(history[size_t(at)]));
            pen = true;
        }
        g.setColour(ui::mint);
        g.strokePath(trace, PathStrokeType(1.8f));
        auto meters = levels;
        const int half = (meters.getWidth() - 8) / 2;
        meter(g, meters.removeFromLeft(half), "Mid energy", reading.midDb, ui::mint);
        meters.removeFromLeft(8);
        meter(g, meters, "Side energy", reading.sideDb, ui::accent);
    }

  private:
    void meter(Graphics &g, Rectangle<int> area, const String &name, float db, Colour color) const
    {
        g.setColour(ui::panel);
        g.fillRoundedRectangle(area.toFloat(), 6);
        area.reduce(11, 5);
        auto title = area.removeFromTop(24);
        ui::label(g, name, title, 13, ui::dim, true);
        ui::label(g, reading.valid && db > -100 ? String(db, 1) + " dBFS" : String::fromUTF8("−∞ dBFS"),
                  title, 13, ui::text, false, Justification::centredRight);
        auto bar = area.withSizeKeepingCentre(area.getWidth(), 5).toFloat();
        g.setColour(ui::line);
        g.fillRoundedRectangle(bar, 2);
        g.setColour(color);
        g.fillRoundedRectangle(bar.withWidth(bar.getWidth() * jlimit(0.f, 1.f, (db + 60.f) / 60.f)), 2);
    }
    void update()
    {
        for (size_t i = 0; i < choices.size(); ++i)
        {
            choices[i].active = engine.monitorMode() == modes[i];
            choices[i].setToggleState(choices[i].active, dontSendNotification);
            choices[i].repaint();
        }
        dim.active = engine.monitorDim();
        dim.setToggleState(dim.active, dontSendNotification);
        dim.repaint();
        band.setSelectedId(int(engine.monitorBand()) + 1, dontSendNotification);
        inputAvailable = engine.hasAudioInput();
        inputMonitor.setSelectedId(int(engine.audioInputMonitorMode()) + 1, dontSendNotification);
        inputMonitor.setItemEnabled(2, inputAvailable);
        inputMonitor.setItemEnabled(3, inputAvailable);
        repaint();
    }
    void timerCallback() override
    {
        reading = engine.monitorField();
        history[size_t(head)] =
            reading.correlationValid ? reading.correlation : std::numeric_limits<float>::quiet_NaN();
        head = (head + 1) % int(history.size());
        count = jmin(count + 1, int(history.size()));
        if (choices[0].active != (engine.monitorMode() == MonitorMode::stereo) ||
            dim.active != engine.monitorDim() || inputAvailable != engine.hasAudioInput() ||
            inputMonitor.getSelectedId() != int(engine.audioInputMonitorMode()) + 1 ||
            band.getSelectedId() != int(engine.monitorBand()) + 1)
            update();
        else
            for (size_t i = 1; i < choices.size(); ++i)
                if (choices[i].active != (engine.monitorMode() == modes[i]))
                {
                    update();
                    break;
                }
        repaint();
    }
    Engine &engine;
    std::function<void()> changed;
    std::array<ui::Button, 6> choices{ui::Button{""}, ui::Button{""}, ui::Button{""},
                                      ui::Button{""}, ui::Button{""}, ui::Button{""}};
    ui::Button dim{"Dim -18 dB"};
    ComboBox inputMonitor, band;
    bool inputAvailable = false;
    Rectangle<int> field, levels, inputLine, bandLine;
    StereoFieldReading reading{};
    std::array<float, 192> history{};
    int head = 0, count = 0;
};
} // namespace
String monitorName(MonitorMode mode)
{
    for (size_t i = 0; i < std::size(modes); ++i)
        if (modes[i] == mode)
            return labels[i];
    return "Stereo";
}
String monitorBandName(MonitorBand band)
{
    const auto i = int(band);
    return isPositiveAndBelow(i, int(std::size(bandNames))) ? String(bandNames[i]) : String(bandNames[0]);
}
ControlRoom::ControlRoom(Engine &engine, Component &owner, std::function<void()> changed)
    : DocumentWindow("Control room", ui::bg, closeButton)
{
    setUsingNativeTitleBar(true);
    setContentOwned(new Desk(engine, std::move(changed)), true);
    setResizable(true, false);
    setResizeLimits(490, 382, 1050, 700);
    centreAroundComponent(&owner, 610, 442);
}
void ControlRoom::visibilityChanged()
{
    DocumentWindow::visibilityChanged();
    if (auto *body = dynamic_cast<Desk *>(getContentComponent()))
        body->setMeterActive(isVisible());
}
void showMonitorOptions(Component &anchor, Engine &engine, std::function<void()> changed, bool includeInput)
{
    PopupMenu m;
    m.addSectionHeader("Hardware monitoring");
    for (size_t i = 0; i < std::size(modes); ++i)
        m.addItem(int(i + 1), labels[i], true, modes[i] == engine.monitorMode());
    m.addSeparator();
    m.addItem(10, "Dim -18 dB", true, engine.monitorDim());
    PopupMenu bands;
    for (size_t i = 0; i < std::size(bandNames); ++i)
        bands.addItem(30 + int(i), bandLabel(i), true, MonitorBand(i) == engine.monitorBand());
    m.addSubMenu("Listening band", bands);
    if (includeInput)
    {
        PopupMenu input;
        const bool hasInput = engine.hasAudioInput();
        for (int i = 0; i < int(std::size(inputModes)); ++i)
            input.addItem(20 + i, inputModes[i], i == 0 || hasInput, int(engine.audioInputMonitorMode()) == i);
        m.addSubMenu("Armed audio input", input);
    }
    m.showMenuAsync(PopupMenu::Options().withTargetComponent(&anchor),
                    [safe = Component::SafePointer<Component>(&anchor), &engine, changed](int id)
                    {
                        if (!safe || id <= 0)
                            return;
                        if (id == 10)
                            engine.setMonitorDim(!engine.monitorDim());
                        else if (id <= int(std::size(modes)))
                            engine.setMonitorMode(modes[id - 1]);
                        else if (isPositiveAndBelow(id - 30, int(std::size(bandNames))))
                            engine.setMonitorBand(MonitorBand(id - 30));
                        else if (isPositiveAndBelow(id - 20, int(std::size(inputModes))))
                            engine.setAudioInputMonitorMode(AudioInputMonitorMode(id - 20));
                        changed();
                    });
}
} // namespace studio
