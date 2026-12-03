#include "../Plugins/ParametricEQ.h"
#include <cmath>
#include <map>
#include <stdexcept>

namespace studio
{
namespace
{
using namespace juce;
using namespace spectral;
void requireGraph(bool value, const String &detail)
{
    if (!value)
        throw std::runtime_error(("Spectral graph: " + detail).toStdString());
}
template <class T = Component> T *named(Component &parent, const String &name)
{
    if (auto *c = dynamic_cast<T *>(&parent); c && c->getTitle() == name)
        return c;
    for (auto *child : parent.getChildren())
        if (auto *found = named<T>(*child, name))
            return found;
    return nullptr;
}
template <class T = Component> T &component(Component &parent, const String &name)
{
    auto *c = named<T>(parent, name);
    requireGraph(c != nullptr, "Missing " + name);
    return *c;
}
struct HostGestures final : AudioProcessorParameter::Listener
{
    explicit HostGestures(Processor &p) : owner(p)
    {
        for (auto *value : p.getParameters())
            value->addListener(this);
    }
    ~HostGestures() override
    {
        for (auto *value : owner.getParameters())
            value->removeListener(this);
    }
    void parameterValueChanged(int i, float) override
    {
        if (depth[i] != 1)
            outside = true;
    }
    void parameterGestureChanged(int i, bool start) override
    {
        if (start)
        {
            ++starts[i];
            ++depth[i];
        }
        else
        {
            ++ends[i];
            --depth[i];
        }
        if (depth[i] < 0 || depth[i] > 1)
            outside = true;
    }
    void clear()
    {
        requireClosed();
        starts.clear();
        ends.clear();
    }
    void requireClosed() const
    {
        for (auto [i, n] : depth)
            requireGraph(n == 0, "Unclosed gesture " + String(i));
        requireGraph(!outside, "A graph write fell outside a host gesture or reopened one");
    }
    int touches(int i, const String &field) const
    {
        auto *value = owner.parameters.getParameter(parameterID(i, field.toRawUTF8()));
        const auto it = starts.find(value->getParameterIndex());
        return it == starts.end() ? 0 : it->second;
    }
    Processor &owner;
    std::map<int, int> depth, starts, ends;
    bool outside = false;
};
struct Pointer
{
    Component &editor;
    static constexpr int left = ModifierKeys::leftButtonModifier;
    MouseEvent event(Point<float> p, Point<float> start, int mods, int count, bool moved) const
    {
        const auto time = Time::getCurrentTime();
        return {Desktop::getInstance().getMainMouseSource(),
                p,
                ModifierKeys(mods),
                1.f,
                0,
                0,
                0,
                0,
                &editor,
                &editor,
                time,
                start,
                time,
                count,
                moved};
    }
    void click(Point<float> at, int mods = 0)
    {
        editor.mouseDown(event(at, at, left | mods, 1, false));
        editor.mouseUp(event(at, at, mods, 1, false));
    }
    void doubleClick(Point<float> at)
    {
        click(at);
        editor.mouseDown(event(at, at, left, 2, false));
        editor.mouseDoubleClick(event(at, at, left, 2, false));
        editor.mouseUp(event(at, at, 0, 2, false));
    }
    void drag(Point<float> from, Point<float> to, int mods = 0, bool finish = true)
    {
        editor.mouseDown(event(from, from, left | mods, 1, false));
        editor.mouseDrag(event(from + (to - from) * .5f, from, left | mods, 1, true));
        editor.mouseDrag(event(to, from, left | mods, 1, true));
        if (finish)
            editor.mouseUp(event(to, from, mods, 1, true));
    }
};
struct Plot
{
    Rectangle<int> rect;
    float range = 24.f;
    Point<float> at(double hz, float db) const
    {
        return {float(rect.getX() + rect.getWidth() * std::log(hz / 20.) / std::log(1000.)),
                jlimit(float(rect.getY()), float(rect.getBottom()),
                       rect.getCentreY() - db * rect.getHeight() / (2.f * range))};
    }
    Point<float> band(const Band &b) const
    {
        return at(b.hz, isCut(b.shape) ? Decibels::gainToDecibels(b.q) : b.gain);
    }
};
void setParam(Processor &p, int band, const char *field, float actual)
{
    auto *value = p.parameters.getParameter(parameterID(band, field));
    value->beginChangeGesture();
    value->setValueNotifyingHost(value->convertTo0to1(actual));
    value->endChangeGesture();
}
std::array<Band, bandCount> snapshot(const Processor &p)
{
    std::array<Band, bandCount> bands;
    for (int i = 0; i < bandCount; ++i)
        bands[size_t(i)] = p.band(i);
    return bands;
}
void checkAtSize(int width, int height)
{
    auto processor = createParametricEQ();
    auto &eq = dynamic_cast<Processor &>(*processor);
    eq.prepareToPlay(48000., 128);
    auto original = snapshot(eq);
    DocumentWindow window("EQ edit check", Colours::black, DocumentWindow::closeButton);
    window.setUsingNativeTitleBar(true);
    std::unique_ptr<AudioProcessorEditor> editor(eq.createEditor());
    window.setContentNonOwned(editor.get(), false);
    window.setContentComponentSize(width, height);
    window.setVisible(true);
    auto &graph = component(*editor, "EQ response graph");
    auto &pages = component<ComboBox>(*editor, "Band page");
    auto &actions = component<Button>(*editor, "Band actions");
    requireGraph(editor->getLocalBounds().contains(actions.getBounds()) && actions.getWidth() >= 46 &&
                     actions.getHeight() >= 24,
                 "Band menu hit target");
    requireGraph(pages.getNumItems() == 3 && pages.getWidth() >= 60, "Band page selector");
    for (int i = 0; i < bandCount; ++i)
        requireGraph(component<Button>(*editor, "Band " + String(i + 1)).isVisible() == (i < 8),
                     "Initial tab page");
    Plot plot{graph.getBounds()};
    Pointer pointer{*editor};
    HostGestures gestures(eq);
    pointer.doubleClick(plot.at(740., 9.f));
    auto b = eq.band(8);
    requireGraph(b.enabled && b.shape == Shape::bell && std::abs(b.hz - 740.) < 1. &&
                     std::abs(b.gain - 9.f) < .04f && pages.getSelectedId() == 2,
                 "Empty-space creation or paging");
    for (int i = 0; i < legacyBandCount; ++i)
        requireGraph(original[size_t(i)] == eq.band(i), "Creation altered original band " + String(i + 1));
    pointer.doubleClick(plot.at(2200., 5.f));
    requireGraph(eq.band(9).enabled, "Second empty band was unavailable");
    pointer.doubleClick(plot.band(eq.band(8)));
    requireGraph(!eq.band(8).enabled && std::abs(eq.band(8).gain - 9.f) < .04f,
                 "Bypass failed to preserve band settings");
    pointer.doubleClick(plot.at(5600., -11.f));
    requireGraph(eq.band(10).enabled && !eq.band(8).enabled && std::abs(eq.band(8).hz - 740.) < 1.,
                 "Creating a bell overwrote an existing bypassed band");
    pointer.doubleClick(plot.band(eq.band(8)));
    pointer.click(plot.band(eq.band(8)));
    pointer.click(plot.band(eq.band(9)), ModifierKeys::shiftModifier);
    requireGraph(graph.getDescription().startsWith("2 bands selected"), "Shift multi-selection");
    gestures.clear();
    auto beforeA = eq.band(8), beforeB = eq.band(9);
    auto from = plot.band(beforeA);
    Point<float> delta{float(plot.rect.getWidth() * std::log(1.17) / std::log(1000.)),
                       float(-2. * plot.rect.getHeight() / 48.)};
    pointer.drag(from, from + delta);
    for (int i : {8, 9})
    {
        requireGraph(gestures.touches(i, "hz") == 1 && gestures.touches(i, "gain") == 1,
                     "A group drag must be one host gesture per changed parameter");
    }
    gestures.requireClosed();
    auto afterA = eq.band(8), afterB = eq.band(9);
    requireGraph(
        std::abs(afterA.hz / beforeA.hz - 1.17) < .0005 && std::abs(afterB.hz / beforeB.hz - 1.17) < .0005 &&
            std::abs(afterA.gain - beforeA.gain - 2.) < .02 && std::abs(afterB.gain - beforeB.gain - 2.) < .02,
        "Group movement lost logarithmic interval or gain spacing");
    MouseWheelDetails wheel{};
    wheel.deltaY = .35f;
    editor->mouseWheelMove(pointer.event(plot.band(afterA), plot.band(afterA), 0, 1, false), wheel);
    requireGraph(eq.band(8).q > beforeA.q + .1 && std::abs(eq.band(8).q / eq.band(9).q - 1.) < .0001,
                 "Wheel did not change the group's Q");
    auto preNudge = eq.band(8);
    requireGraph(editor->keyPressed(KeyPress(KeyPress::rightKey)), "Horizontal key");
    requireGraph(std::abs(eq.band(8).hz / preNudge.hz - std::exp2(1. / 12.)) < .0004, "Semitone nudge failed");
    requireGraph(editor->keyPressed(KeyPress(KeyPress::upKey, ModifierKeys::altModifier, 0)) &&
                     std::abs(eq.band(8).gain - preNudge.gain - .1f) < .02f,
                 "Fine dB nudge");
    const auto cancelA = eq.band(8), cancelB = eq.band(9);
    from = plot.band(cancelA);
    pointer.drag(from, from + Point<float>(10, 12), 0, false);
    editor->keyPressed(KeyPress(KeyPress::escapeKey));
    editor->mouseUp(pointer.event(from, from, 0, 1, true));
    requireGraph(std::abs(eq.band(8).hz - cancelA.hz) < .001 && std::abs(eq.band(9).gain - cancelB.gain) < .001,
                 "Esc failed to restore a pending multi-band move");
    gestures.requireClosed();

    auto &displayRange = component<ComboBox>(*editor, "EQ display range");
    displayRange.setSelectedId(1, sendNotificationSync);
    Plot narrow{graph.getBounds(), 3.f};
    const auto atEdge = narrow.band(eq.band(8));
    pointer.drag(atEdge, atEdge + Point<float>(0.f, narrow.rect.getHeight() / 6.f), 0, false);
    requireGraph(std::abs(eq.band(8).gain - (cancelA.gain - 1.f)) < .03,
                 "Dragging a zoom-clipped node jumped to the visible range");
    editor->keyPressed(KeyPress(KeyPress::escapeKey));
    editor->mouseUp(pointer.event(atEdge, atEdge, 0, 1, true));
    displayRange.setSelectedId(4, sendNotificationSync);
    from = plot.band(eq.band(8));
    pointer.drag(from, from + Point<float>(2.f * plot.rect.getWidth(), -2.f * plot.rect.getHeight()), 0, false);
    requireGraph(std::abs(eq.band(9).hz - 20000.) < .1 && std::abs(eq.band(8).gain - 24.f) < .02f &&
                     std::abs(eq.band(8).hz / eq.band(9).hz - cancelA.hz / cancelB.hz) < .0001 &&
                     std::abs((eq.band(8).gain - eq.band(9).gain) - (cancelA.gain - cancelB.gain)) < .021f,
                 "A group stretched when one band reached the frequency or gain limit");
    editor->keyPressed(KeyPress(KeyPress::escapeKey));
    editor->mouseUp(pointer.event(from, from, 0, 1, true));
    gestures.requireClosed();
    // The lasso encloses only the two elevated bells, independently of the eight original 0 dB controls.
    pointer.click(plot.band(eq.band(10)));
    auto a = plot.band(eq.band(8)), other = plot.band(eq.band(9));
    pointer.drag({a.x - 22, jmin(a.y, other.y) - 20}, {other.x + 22, jmax(a.y, other.y) + 13});
    requireGraph(graph.getDescription().startsWith("2 bands selected"), "Marquee selection");
    editor->keyPressed(KeyPress('B'));
    requireGraph(!eq.band(8).enabled && !eq.band(9).enabled && eq.band(10).enabled, "Group bypass");
    editor->keyPressed(KeyPress('B'));
    const auto survivor = eq.band(10);
    editor->keyPressed(KeyPress(KeyPress::deleteKey));
    requireGraph(!eq.band(8).enabled && !eq.band(9).enabled && std::abs(eq.band(8).gain) < .00001f &&
                     std::abs(eq.band(8).q - 1.f) < .0001 && eq.band(10) == survivor,
                 "Remove left enabled states " + String(int(eq.band(8).enabled)) + "/" +
                     String(int(eq.band(9).enabled)) + ", gain " + String(eq.band(8).gain, 4) + ", Q " +
                     String(eq.band(8).q, 4) + ", surviving band equal " +
                     String(int(eq.band(10) == survivor)));
    pointer.doubleClick(plot.at(770., -5.f));
    requireGraph(eq.band(8).enabled && std::abs(eq.band(8).hz - 770.) < 1., "Removed slot was not reusable");
    pages.setSelectedId(3, sendNotificationSync);
    auto &last = component<Button>(*editor, "Band 24");
    requireGraph(last.isShowing() && bool(last.onClick) && last.getWidth() >= 48, "Band 24 tab inaccessible");
    last.onClick();
    requireGraph(graph.getDescription().contains("band 24."), "Final band inspector");
    // Exhaustion must preserve customized bypassed bands and enabled neutral bands as well as audible filters.
    for (int i = 0; i < bandCount; ++i)
        setParam(eq, i, "enabled", 1.f);
    setParam(eq, 22, "enabled", 0.f);
    setParam(eq, 22, "gain", 3.f);
    auto full = snapshot(eq);
    pointer.doubleClick(plot.at(5900., 17.f));
    requireGraph(snapshot(eq) == full, "Full bank silently replaced an occupied slot");
    gestures.requireClosed();
    MemoryBlock state;
    eq.getStateInformation(state);
    auto reopened = createParametricEQ();
    reopened->setStateInformation(state.getData(), int(state.getSize()));
    auto loaded = snapshot(dynamic_cast<Processor &>(*reopened));
    for (int i = 0; i < bandCount; ++i)
        requireGraph(std::abs(loaded[size_t(i)].hz - full[size_t(i)].hz) < .01 &&
                         loaded[size_t(i)].enabled == full[size_t(i)].enabled &&
                         std::abs(loaded[size_t(i)].gain - full[size_t(i)].gain) < .001,
                     "Graph edit state recall");
    window.clearContentComponent();
    editor.reset();
    eq.releaseResources();
}
} // namespace
void checkSpectralGraph()
{
    checkAtSize(720, 450);
    checkAtSize(980, 620);
}
} // namespace studio
