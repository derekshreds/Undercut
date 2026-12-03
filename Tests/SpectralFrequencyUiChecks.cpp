#include "../Plugins/ParametricEQ.h"
#include <chrono>
#include <stdexcept>

namespace studio
{
namespace
{
using namespace juce;
using namespace spectral;
void checkUI(bool ok, const String &what)
{
    if (!ok)
        throw std::runtime_error(("Spectral frequency UI: " + what).toStdString());
}
template <class T> T *findUi(Component &p, const String &name)
{
    if (auto *c = dynamic_cast<T *>(&p))
    {
        if (c->getTitle() == name || c->getName() == name)
            return c;
        if (auto *b = dynamic_cast<Button *>(c); b && b->getButtonText() == name)
            return c;
    }
    for (auto *child : p.getChildren())
        if (auto *c = findUi<T>(*child, name))
            return c;
    return nullptr;
}
template <class T> T &ui(Component &p, const String &name)
{
    auto *c = findUi<T>(p, name);
    checkUI(c != nullptr, "Missing control " + name);
    return *c;
}
void click(Component &parent, const String &name)
{
    auto &b = ui<Button>(parent, name);
    checkUI(b.isShowing() && b.isEnabled(), "Unavailable button " + name);
    if (b.getClickingTogglesState())
        b.setToggleState(!b.getToggleState(), sendNotificationSync);
    else if (b.onClick)
        b.onClick();
}
void set(Processor &p, int i, const char *key, float v)
{
    auto *parameter = p.parameters.getParameter(parameterID(i, key));
    checkUI(parameter != nullptr, "Parameter " + String(key));
    parameter->beginChangeGesture();
    parameter->setValueNotifyingHost(parameter->convertTo0to1(v));
    parameter->endChangeGesture();
}
void containsChildren(Component &editor, int width, int height)
{
    editor.setSize(width, height);
    for (auto name : {"Per-frequency engine", "Band dynamics mode", "Spectral detector reference",
                      "Dynamics detector source", "Selectivity", "Dynamic gain"})
    {
        auto &c = ui<Component>(editor, name);
        checkUI(c.isShowing() && c.getHeight() >= 20 && c.getWidth() >= 38,
                "Control too small or hidden: " + String(name));
        auto bounds = editor.getLocalArea(&c, c.getLocalBounds());
        checkUI(editor.getLocalBounds().contains(bounds), "Control extends outside editor: " + String(name));
        auto *front = editor.getComponentAt(bounds.getCentre());
        // A slider textbox or the label child of a combo can occupy the centre.
        checkUI(front == &c || (front && c.isParentOf(front)), "Overlapped control: " + String(name));
    }
    auto &reference = ui<ComboBox>(editor, "Spectral detector reference");
    auto *text = dynamic_cast<Label *>(reference.getChildComponent(0));
    checkUI(text != nullptr, "Missing native reference label");
    const int available = text->getBorderSize().subtractedFrom(text->getLocalBounds()).getWidth();
    const int needed = GlyphArrangement::getStringWidthInt(text->getFont(), "Absolute");
    checkUI(available >= needed, "Compact detector reference elides Absolute (" + String(available) + " vs " +
                                     String(needed) + " px)");
}
} // namespace
void checkSpectralFrequencyUi()
{
    using namespace juce;
    using namespace spectral;
    auto plugin = createParametricEQ();
    auto &eq = dynamic_cast<Processor &>(*plugin);
    auto layout = eq.getBusesLayout();
    layout.inputBuses.set(1, AudioChannelSet::stereo());
    checkUI(eq.setBusesLayout(layout), "Stereo external bus");
    eq.prepareToPlay(48000., 256);
    DocumentWindow window("Frequency dynamics check", Colours::black, DocumentWindow::closeButton);
    window.setUsingNativeTitleBar(true);
    std::unique_ptr<AudioProcessorEditor> ed(eq.createEditor());
    window.setContentNonOwned(ed.get(), false);
    window.setContentComponentSize(960, 600);
    window.setVisible(true);
    auto &engine = ui<ComboBox>(*ed, "Per-frequency engine");
    auto &processing = ui<ComboBox>(*ed, "Band dynamics mode");
    auto &readout = ui<Label>(*ed, "Per-frequency gain readout");
    auto &reference = ui<ComboBox>(*ed, "Spectral detector reference");
    auto &key = ui<ComboBox>(*ed, "Dynamics detector source");
    auto &selectivity = ui<Slider>(*ed, "Selectivity");
    checkUI(engine.getSelectedId() == 1, "Old neutral program enabled the spectral engine");
    click(*ed, "Band 4");
    click(*ed, "Dynamics");
    checkUI(processing.getSelectedId() == 1 && !selectivity.isShowing(),
            "Broadband inspector did not preserve old settings");
    processing.setSelectedId(2, sendNotificationSync);
    checkUI(eq.band(3).spectral && eq.band(3).dynamic,
            "Mode selection failed to engage selected-band dynamics");
    // An audio host applies the reported topology/latency change at its prepare boundary.
    eq.prepareToPlay(48000., 256);
    checkUI(eq.frequencyProcessingEnabled() && eq.frequencyLatencySamples() > 0, "Engine latency not active");
    key.setSelectedId(2, sendNotificationSync);
    reference.setSelectedId(2, sendNotificationSync);
    selectivity.setValue(88., sendNotificationSync);
    checkUI(eq.band(3).external && eq.band(3).relative && std::abs(eq.band(3).selectivity - 88.f) < .05f,
            "Detector controls did not reach audio parameters");
    set(eq, 3, "hz", 750.f);
    set(eq, 3, "q", 1.f);
    set(eq, 3, "range", -8.f);
    set(eq, 3, "threshold", -45.f);
    set(eq, 3, "attack", 8.f);
    set(eq, 3, "release", 90.f);
    containsChildren(*ed, 720, 450);
    containsChildren(*ed, 960, 600);
    AudioBuffer<float> io(4, 256);
    MidiBuffer midi;
    int64 cursor = 0;
    auto feed = [&] {
        for (int i = 0; i < 256; ++i, ++cursor)
        {
            const auto w = MathConstants<double>::twoPi * double(cursor) / 48000.;
            const auto voice = float(.23 * std::sin(750. * w));
            for (int ch = 0; ch < 2; ++ch)
            {
                io.setSample(ch, i, float(.11 * std::sin(750. * w) + .1 * std::sin(1000. * w)));
                io.setSample(ch + 2, i, voice);
            }
        }
        eq.processBlock(io, midi);
    };
    for (int j = 0; j < 300; ++j)
    {
        feed();
        if (j % 20 == 0)
        {
            Thread::sleep(5);
            Timer::callPendingTimersSynchronously();
        }
    }
    checkUI(readout.isShowing() && readout.getText().contains("dB  near  "),
            "Missing measured dynamic gain: " + readout.getText());
    SpectralMotionFrame frame;
    checkUI(eq.readMotionFrame(frame) && frame.band == 3, "No selected-band data");
    const auto minimum = *std::min_element(frame.gainDb.begin(), frame.gainDb.end());
    checkUI(minimum < -2.f, "Displayed gain is not based on audible processing");
    const auto valueAt = [&](float hz) {
        auto k = roundToInt(std::log(hz / frame.minHz) / std::log(frame.maxHz / frame.minHz) *
                            float(frame.gainDb.size() - 1));
        return frame.gainDb[size_t(jlimit(0, int(frame.gainDb.size()) - 1, k))];
    };
    checkUI(valueAt(750.f) < -2.f && valueAt(1000.f) > -.5f,
            "Applied trace failed to distinguish the external partial from its neighbor");
    set(eq, 3, "range", 4.f);
    for (int j = 0; j < 220; ++j)
    {
        feed();
        if (j % 20 == 0)
        {
            Thread::sleep(5);
            Timer::callPendingTimersSynchronously();
        }
    }
    checkUI(readout.getText().contains("+") && eq.readMotionFrame(frame) && valueAt(750.f) > 1.f,
            "Upward spectral gain was lost");
    auto &time = ui<Label>(*ed, "Plug-in processing delay");
    checkUI(time.getDescription().contains(String(eq.getLatencySamples()) + " samples") &&
                time.getText().contains("ms"),
            "Missing actual latency readout");
    auto &phase = ui<ComboBox>(*ed, "EQ phase mode");
    phase.setSelectedId(2, sendNotificationSync);
    eq.prepareToPlay(48000., 256);
    for (int j = 0; j < 20; ++j)
    {
        feed();
        Thread::sleep(3);
        Timer::callPendingTimersSynchronously();
    }
    checkUI(eq.linearPhaseEnabled() && eq.frequencyProcessingEnabled() &&
                eq.getLatencySamples() > eq.frequencyLatencySamples() && processing.isShowing() &&
                selectivity.isEnabled(),
            "Per-frequency controls or delay lost under static linear phase");
    auto &monitor = ui<ComboBox>(*ed, "Audition signal");
    monitor.setSelectedId(3, sendNotificationSync);
    checkUI(eq.monitorMode() == MonitorMode::detector,
            "Spectral detector audition unavailable in linear phase");
    monitor.setSelectedId(1, sendNotificationSync);
    phase.setSelectedId(1, sendNotificationSync);
    eq.prepareToPlay(48000., 256);
    engine.setSelectedId(1, sendNotificationSync);
    eq.prepareToPlay(48000., 256);
    for (int n = 0; n < 15; ++n)
    {
        feed();
        Thread::sleep(4);
        Timer::callPendingTimersSynchronously();
    }
    checkUI(!eq.frequencyProcessingEnabled() && eq.band(3).spectral && readout.getText().contains("engine off"),
            "Disabling engine lost stored mode or left stale readout");
    engine.setSelectedId(2, sendNotificationSync);
    eq.prepareToPlay(48000., 256);
    processing.setSelectedId(1, sendNotificationSync);
    checkUI(!eq.band(3).spectral && eq.frequencyProcessingEnabled(),
            "One broadband band disabled the global engine");
    click(*ed, "Band 5");
    checkUI(processing.getSelectedId() == 1 && !readout.isVisible(),
            "Stale spectral gain after changing focus");
    window.clearContentComponent();
    ed.reset();
    eq.releaseResources();
}
} // namespace studio
