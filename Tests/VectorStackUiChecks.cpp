#include "../Plugins/VectorSynth.h"
#include <stdexcept>

namespace studio
{
namespace
{
using namespace juce;
void expectStack(bool condition, const String &issue)
{
    if (!condition)
        throw std::runtime_error(("Stack voice UI: " + issue).toStdString());
}
template <class T> T *findStackControl(Component &c, const String &key)
{
    if (auto *t = dynamic_cast<T *>(&c);
        t && (c.getTitle() == key || c.getComponentID() == key || c.getName() == key))
        return t;
    for (auto *part : c.getChildren())
        if (auto *t = findStackControl<T>(*part, key))
            return t;
    return nullptr;
}
template <class T> T &needStackControl(Component &c, const String &key)
{
    auto *result = findStackControl<T>(c, key);
    expectStack(result, "Missing " + key);
    return *result;
}
void checkSlot(Component &root, Component &control)
{
    auto r = root.getLocalArea(&control, control.getLocalBounds());
    auto *hit = root.getComponentAt(r.getCentre());
    expectStack(control.isShowing() && root.getLocalBounds().contains(r) &&
                    (hit == &control || control.isParentOf(hit)),
                "Unreachable " + control.getTitle());
}
struct Touch final : AudioProcessorParameter::Listener
{
    AudioProcessorParameter &value;
    int start = 0, stop = 0, updates = 0;
    bool moving = false, unbalanced = false;
    explicit Touch(AudioProcessorParameter &p) : value(p) { p.addListener(this); }
    ~Touch() override { value.removeListener(this); }
    void parameterValueChanged(int, float) override
    {
        ++updates;
        if (!moving)
            unbalanced = true;
    }
    void parameterGestureChanged(int, bool begin) override
    {
        if (begin == moving)
            unbalanced = true;
        moving = begin;
        if (begin)
            ++start;
        else
            ++stop;
    }
};
MouseEvent gesture(Slider &slider, juce::Point<float> at, juce::Point<float> from, bool down, bool dragged)
{
    const auto now = Time::getCurrentTime();
    return {Desktop::getInstance().getMainMouseSource(),
            at,
            ModifierKeys(down ? ModifierKeys::leftButtonModifier : 0),
            1,
            0,
            0,
            0,
            0,
            &slider,
            &slider,
            now,
            from,
            now,
            1,
            dragged};
}
float processNotes(VectorSynth &synth, int blocks)
{
    float peak = 0;
    for (int i = 0; i < blocks; ++i)
    {
        AudioBuffer<float> b(2, 256);
        MidiBuffer m;
        synth.processBlock(b, m);
        peak = jmax(peak, b.getMagnitude(0, 256));
    }
    return peak;
}
} // namespace
void checkVectorStackUi()
{
    using namespace juce;
    VectorSynth synth;
    synth.setRateAndBufferSizeDetails(48000, 256);
    synth.prepareToPlay(48000, 256);
    synth.setNonRealtime(false);
    int factory = -1;
    for (int i = 0; i < synth.getNumPrograms(); ++i)
        if (synth.getProgramName(i) == "Stack / Aurora Ceiling")
            factory = i;
    expectStack(factory >= 32, "Stack factory program displaced older programs");
    DocumentWindow frame("Vector Poly", Colours::black, DocumentWindow::closeButton);
    frame.setUsingNativeTitleBar(true);
    std::unique_ptr<AudioProcessorEditor> editor(synth.createEditor());
    frame.setContentNonOwned(editor.get(), false);
    frame.setVisible(true);
    frame.setContentComponentSize(976, 632);
    auto &tab = needStackControl<Button>(*editor, "Stack voice page");
    tab.onClick();
    auto &model = needStackControl<ComboBox>(*editor, "Voice model");
    auto &detune = needStackControl<Slider>(*editor, "stackDetune");
    auto& lowCut = needStackControl<Slider>(*editor, "stackToneLowCutHz");
    auto& subFade = needStackControl<Slider>(*editor, "stackSubFadeInMs");
    auto& subPhase = needStackControl<Slider>(*editor, "stackSubStartPhase");
    expectStack(model.getSelectedId() == 1 && !detune.isEnabled() &&
                    !needStackControl<Slider>(*editor, "stackDetuneCurve").isEnabled() && !lowCut.isEnabled() &&
                    !subFade.isEnabled() && !subPhase.isEnabled(),
                "Classic should retain its own voice settings");
    {
        auto *value = synth.state.getParameter("voiceModel");
        Touch trace(*value);
        model.setSelectedId(2, sendNotificationSync);
        Timer::callPendingTimersSynchronously();
        expectStack(value->convertFrom0to1(value->getValue()) > .5f && trace.start == 1 && trace.stop == 1 &&
                        !trace.unbalanced,
                    "Voice-model gesture");
    }
    auto &presets = needStackControl<ComboBox>(*editor, "Factory preset");
    presets.setSelectedItemIndex(factory, sendNotificationSync);
    Timer::callPendingTimersSynchronously();
    for (auto size : {juce::Point<int>{780, 505}, juce::Point<int>{976, 632}})
    {
        frame.setContentComponentSize(size.x, size.y);
        checkSlot(*editor, model);
        checkSlot(*editor, tab);
        for (auto id : {"stackMix", "stackDetune", "stackDetuneCurve", "stackWidth", "stackPhase", "stackSub", "stackPM",
                        "stackRatio", "stackDrive", "stackToneLowCutHz", "stackSubFadeInMs", "stackSubStartPhase"})
        {
            auto &ctl = needStackControl<Slider>(*editor, id);
            checkSlot(*editor, ctl);
            expectStack(editor->getControlParameterIndex(ctl) ==
                            synth.state.getParameter(id)->getParameterIndex(),
                        "Host lost parameter " + String(id));
        }
        checkSlot(*editor, needStackControl<Button>(*editor, "Audition current voice"));
        checkSlot(*editor, needStackControl<ComboBox>(*editor, "Stack audition pitch"));
    }
    lowCut.setValue(155, sendNotificationSync);
    expectStack(lowCut.isEnabled() && lowCut.getTextFromValue(0) == "Off" &&
                    lowCut.getTextFromValue(155) == "155 Hz" &&
                    synth.state.getRawParameterValue("stackToneLowCutHz")->load() == 155.f,
                "Stack tone low cut display or host value");
    subFade.setValue(85, sendNotificationSync);
    expectStack(subFade.isEnabled() && subFade.getTextFromValue(85) == "85 ms" &&
                    synth.state.getRawParameterValue("stackSubFadeInMs")->load() == 85.f,
                "Stack sub fade display or host value");
    subPhase.setValue(135, sendNotificationSync);
    expectStack(subPhase.isEnabled() && subPhase.getTextFromValue(135) == "135 deg" &&
                    synth.state.getRawParameterValue("stackSubStartPhase")->load() == 135.f,
                "Stack sub phase display or host value");
    {
        auto *parameter = synth.state.getParameter("stackDetune");
        Touch trace(*parameter);
        auto initial = detune.getValue();
        auto from = detune.getLocalBounds().toFloat().getCentre().translated(0, -7),
             to = from.translated(21, -23);
        detune.mouseDown(gesture(detune, from, from, true, false));
        detune.mouseDrag(gesture(detune, to, from, true, true));
        detune.mouseUp(gesture(detune, to, from, false, true));
        expectStack(trace.start == 1 && trace.stop == 1 && trace.updates > 0 && !trace.unbalanced &&
                        std::abs(detune.getValue() - initial) > .2,
                    "Detune drag was not one real host gesture");
    }
    auto &response = needStackControl<ComboBox>(*editor, "Stack filter response");
    response.setSelectedId(2, sendNotificationSync);
    expectStack(synth.state.getRawParameterValue("filterMode")->load() == 1.f &&
                    editor->getControlParameterIndex(response) ==
                        synth.state.getParameter("filterMode")->getParameterIndex(),
                "Shared Stack filter routing");
    auto &ratio = needStackControl<Slider>(*editor, "stackRatio");
    ratio.setValue(3, sendNotificationSync);
    expectStack(std::abs(synth.state.getRawParameterValue("stackRatio")->load() - 3.f) < .001f &&
                    ratio.getTextFromValue(3) == "3:1",
                "PM ratio mapping");
    detune.setValue(27.2, sendNotificationSync);
    auto &testPitch = needStackControl<ComboBox>(*editor, "Stack audition pitch");
    testPitch.setSelectedId(31, dontSendNotification);
    needStackControl<Button>(*editor, "Audition current voice").onClick();
    float peak = processNotes(synth, 20);
    expectStack(peak > .0001f && synth.keyDown(30), "Reference note did not sound through Stack");
    needStackControl<Button>(*editor, "Filter & envelopes").onClick();
    processNotes(synth, 1);
    expectStack(!synth.keyDown(30), "Leaving Stack held the audition note");
    auto& solo = needStackControl<Button>(*editor, "Solo edited layer");
    auto& mono = needStackControl<Button>(*editor, "Monitor in mono");
    checkSlot(*editor, solo);
    checkSlot(*editor, mono);
    expectStack(!solo.getToggleState() && !mono.getToggleState() && solo.getButtonText() == "Solo A" &&
                    editor->getControlParameterIndex(solo) == -1 && editor->getControlParameterIndex(mono) == -1,
                "temporary monitoring controls appeared as saved host parameters");
    MemoryBlock dryState;
    synth.getStateInformation(dryState);
    solo.setToggleState(true, dontSendNotification);
    solo.onClick();
    mono.setToggleState(true, dontSendNotification);
    mono.onClick();
    needStackControl<Button>(*editor, "Layer B  /  C + D").onClick();
    expectStack(solo.getButtonText() == "Solo B" && solo.getToggleState() && mono.getToggleState(),
                "solo did not follow editing Layer B");
    tab.onClick();
    expectStack(solo.getButtonText() == "Solo A" && solo.getToggleState(),
                "solo did not follow editing Stack's Layer A");
    MemoryBlock state;
    synth.getStateInformation(state);
    expectStack(state == dryState, "layer and mono monitor wrote patch state");
    frame.clearContentComponent();
    editor.reset();
    VectorSynth again;
    again.setStateInformation(state.getData(), int(state.getSize()));
    std::unique_ptr<AudioProcessorEditor> replay(again.createEditor());
    frame.setContentNonOwned(replay.get(), false);
    frame.setContentComponentSize(780, 505);
    expectStack(!needStackControl<Button>(*replay, "Solo edited layer").getToggleState() &&
                    !needStackControl<Button>(*replay, "Monitor in mono").getToggleState(),
                "saved preset recalled the temporary monitor switches");
    auto &restored = needStackControl<Slider>(*replay, "stackDetune");
    expectStack(restored.isShowing() && std::abs(restored.getValue() - 27.2) < .11,
                "Reopened patch lost Stack settings or page");
    auto &engine = needStackControl<ComboBox>(*replay, "Voice model");
    engine.setSelectedId(1, sendNotificationSync);
    expectStack(again.state.getRawParameterValue("stackMix")->load() > 0,
                "Classic comparison discarded Stack settings");
    frame.clearContentComponent();
    replay.reset();
    synth.releaseResources();
}
} // namespace studio
