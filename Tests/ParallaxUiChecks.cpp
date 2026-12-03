#include "../Plugins/Parallax.h"
#include <cmath>
#include <stdexcept>

namespace studio
{
namespace
{
using namespace juce;
using parallax::Processor;
void expect(bool ok, const String &why)
{
    if (!ok)
        throw std::runtime_error(("Parallax editor: " + why).toStdString());
}
template <class T> T *locate(Component &c, const String &title)
{
    if (auto *v = dynamic_cast<T *>(&c); v && v->getTitle() == title)
        return v;
    for (auto *child : c.getChildren())
        if (auto *found = locate<T>(*child, title))
            return found;
    return nullptr;
}
template <class T> T &at(Component &c, const String &title)
{
    auto *item = locate<T>(c, title);
    expect(item != nullptr, "Missing " + title);
    return *item;
}
void hit(Component &ed, Component &c)
{
    const auto region = ed.getLocalArea(&c, c.getLocalBounds());
    expect(c.isShowing() && c.getHeight() >= 20 && ed.getLocalBounds().contains(region),
           "Hidden or clipped " + c.getTitle());
    auto *inside = ed.getComponentAt(region.getCentre());
    expect(inside == &c || (inside && c.isParentOf(inside)), "Covered " + c.getTitle());
}
void press(Component &ed, const String &name)
{
    auto &b = at<Button>(ed, name);
    hit(ed, b);
    if (b.getClickingTogglesState())
        b.setToggleState(!b.getToggleState(), sendNotificationSync);
    else if (b.onClick)
        b.onClick();
}
float raw(Processor &p, const String &id)
{
    return *p.state.getRawParameterValue(id);
}
struct Gestures final : AudioProcessorParameter::Listener
{
    int opened = 0, closed = 0, updates = 0;
    bool bad = false;
    void parameterValueChanged(int, float) override
    {
        ++updates;
        if (opened != closed + 1)
            bad = true;
    }
    void parameterGestureChanged(int, bool started) override
    {
        if (started)
            ++opened;
        else
            ++closed;
    }
};
void drag(Component &c, Point<float> from, Point<float> to)
{
    auto e = [&](Point<float> at, int mods, bool moved)
    {
        auto time = Time::getCurrentTime();
        return MouseEvent(Desktop::getInstance().getMainMouseSource(), at, ModifierKeys(mods), 1.f, 0, 0, 0, 0, &c,
                          &c, time, from, time, 1, moved);
    };
    c.mouseDown(e(from, ModifierKeys::leftButtonModifier, false));
    c.mouseDrag(e(to, ModifierKeys::leftButtonModifier, true));
    c.mouseUp(e(to, 0, true));
}
void refresh()
{
    Thread::sleep(44);
    Timer::callPendingTimersSynchronously();
}
template <class Predicate> void expectMeterUpdate(Predicate ready, const String &message)
{
    const auto limit = Time::getMillisecondCounterHiRes() + 1500.;
    while (!ready() && Time::getMillisecondCounterHiRes() < limit)
    {
        Thread::sleep(8);
        Timer::callPendingTimersSynchronously();
    }
    expect(ready(), message);
}
void feed(Processor &p, float direction, int blocks)
{
    AudioBuffer<float> io(2, 256);
    MidiBuffer midi;
    for (int k = 0; k < blocks; ++k)
    {
        for (int i = 0; i < 256; ++i)
        {
            float v = .22f * float(std::sin(MathConstants<double>::twoPi * 750. * (k * 256 + i) / 48000.));
            io.setSample(0, i, v);
            io.setSample(1, i, v * direction);
        }
        p.processBlock(io, midi);
    }
    refresh();
}
} // namespace
void checkParallaxUi()
{
    using namespace juce;
    Processor p;
    p.setRateAndBufferSizeDetails(48000, 256);
    p.prepareToPlay(48000, 256);
    DocumentWindow w("Parallax controls", Colours::black, DocumentWindow::closeButton);
    w.setUsingNativeTitleBar(true);
    std::unique_ptr<AudioProcessorEditor> ed(p.createEditor());
    w.setContentNonOwned(ed.get(), false);
    w.setVisible(true);
    for (auto dimensions : {Point<int>(704, 444), Point<int>(960, 600)})
    {
        w.setContentComponentSize(dimensions.x, dimensions.y);
        for (auto *title : {"Imaging preset", "Imager monitor", "Output trim", "Scope magnification", "Hold scope",
                            "Select low band", "Select low mid band", "Select high mid band", "Select air band",
                            "Low / low mid crossover", "High mid / air crossover", "Stereo width by frequency"})
            hit(*ed, at<Component>(*ed, title));
        press(*ed, "Select high mid band");
        for (auto *title : {"High mid width", "High mid pan", "High mid generate side", "High mid side recovery",
                            "High mid solo", "High mid bypass"})
            hit(*ed, at<Component>(*ed, title));
    }
    auto &width = at<Slider>(*ed, "High mid width");
    width.setValue(61.5, sendNotificationSync);
    auto &recover = at<Slider>(*ed, "High mid side recovery");
    recover.setValue(-36., sendNotificationSync);
    expect(std::abs(raw(p, "band3Width") - 61.5f) < .06f && std::abs(raw(p, "band3Recover") + 36.f) < .06f,
           "Editable numeric controls did not reach the band");
    expect(ed->getControlParameterIndex(width) == p.state.getParameter("band3Width")->getParameterIndex(),
           "Host parameter identification");
    press(*ed, "High mid solo");
    expect(raw(p, "band3Solo") > .5f, "Solo");
    press(*ed, "High mid bypass");
    expect(raw(p, "band3Bypass") > .5f, "Bypass");
    auto &monitor = at<ComboBox>(*ed, "Imager monitor");
    monitor.setSelectedId(4, sendNotificationSync);
    expect(raw(p, "monitor") == 3, "Difference monitor");
    p.setCurrentProgram(0);
    refresh();
    expect(monitor.getSelectedId() == 1 && std::abs(width.getValue() - 100) < .06f, "Host program recall");
    auto &graph = at<Component>(*ed, "Stereo width by frequency");
    const auto plot = graph.getLocalBounds()
                          .toFloat()
                          .withTrimmedLeft(32)
                          .withTrimmedTop(8)
                          .withTrimmedRight(12)
                          .withTrimmedBottom(20);
    auto x = [&](float hz) { return plot.getX() + plot.getWidth() * std::log(hz / 20.f) / std::log(1000.f); };
    Gestures widthMoves, crossMoves;
    auto *first = p.state.getParameter("band1Width");
    auto *split = p.state.getParameter("cross1");
    first->addListener(&widthMoves);
    split->addListener(&crossMoves);
    const Point<float> node((x(20) + x(140)) * .5f, plot.getY() + plot.getHeight() * .25f);
    drag(graph, node, node.translated(0, plot.getHeight() * .25f));
    const Point<float> edge(x(140), plot.getY() + 5);
    drag(graph, edge, edge.translated(x(230) - x(140), 0));
    first->removeListener(&widthMoves);
    split->removeListener(&crossMoves);
    expect(!widthMoves.bad && widthMoves.opened == 1 && widthMoves.closed == 1 && widthMoves.updates > 0 &&
               std::abs(raw(p, "band1Width")) < 3.f,
           "Width gesture and host automation");
    expect(!crossMoves.bad && crossMoves.opened == 1 && crossMoves.closed == 1 && crossMoves.updates > 0 &&
               std::abs(raw(p, "cross1") - 230) < 8,
           "Crossover gesture and host automation");
    expect(at<Slider>(*ed, "Low width").isShowing(), "Clicking a graph region selected the wrong inspector");
    auto &presets = at<ComboBox>(*ed, "Imaging preset");
    presets.setSelectedId(p.getNumPrograms() + 1, sendNotificationSync);
    expect(p.getCurrentProgram() == 0 && presets.getSelectedId() == 1 && !p.programIsEdited(),
           "Restore current edited preset");
    auto &corr = at<Label>(*ed, "Output correlation");
    feed(p, 1.f, 280);
    expectMeterUpdate([&] { return corr.getText().getFloatValue() > .98f; }, "Mono output did not display +1");
    press(*ed, "Hold scope");
    const auto held = corr.getText();
    feed(p, -1.f, 340);
    parallax::MeterFrame measured;
    p.getMeters(measured);
    expect(corr.getText() == held && measured.correlation < -.97f,
           "Scope hold changed audio or failed to hold the view");
    press(*ed, "Hold scope");
    refresh();
    expectMeterUpdate([&] { return corr.getText().getFloatValue() < -.97f; },
                      "Releasing hold did not show the live negative correlation");
    parallax::ScopeFrame frame;
    expect(p.readScope(frame) && frame.count > 0, "No live vectorscope samples with editor visible");
    double nullError = 0, level = 0;
    for (int i = 0; i < frame.count; ++i)
    {
        nullError += std::abs(frame.left[size_t(i)] + frame.right[size_t(i)]);
        level += std::abs(frame.left[size_t(i)]);
    }
    expect(level > 1. && nullError < level * .002, "Scope points do not represent the anti-phase output signal");
    w.clearContentComponent();
    ed.reset();
    expect(!p.readScope(frame), "Closed editor left the scope active");
}
} // namespace studio
