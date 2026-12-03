#include "../Plugins/VectorSynth.h"
#include "../Plugins/VectorModulation.h"
#include <cmath>
#include <stdexcept>

namespace studio
{
namespace
{
using namespace juce;
void require(bool v, const String &message)
{
    if (!v)
        throw std::runtime_error(("Vector morph UI: " + message).toStdString());
}
template <class T> T *search(Component &c, const String &name)
{
    if ((c.getName() == name || c.getTitle() == name) && dynamic_cast<T *>(&c))
        return dynamic_cast<T *>(&c);
    for (auto *child : c.getChildren())
        if (auto *answer = search<T>(*child, name))
            return answer;
    return nullptr;
}
template <class T> T &control(Component &c, const String &name)
{
    auto *value = search<T>(c, name);
    require(value != nullptr, "Missing " + name);
    return *value;
}
void click(Component &root, const String &name)
{
    auto &button = control<Button>(root, name);
    require(button.isEnabled() && button.isVisible() && bool(button.onClick), "Inactive " + name);
    button.onClick();
}
MouseEvent mouse(Component &target, juce::Point<float> p, juce::Point<float> origin, int mods, bool dragged)
{
    const auto time = Time::getCurrentTime();
    return {Desktop::getInstance().getMainMouseSource(),
            p,
            ModifierKeys(mods),
            1,
            0,
            0,
            0,
            0,
            &target,
            &target,
            time,
            origin,
            time,
            1,
            dragged};
}
struct Gestures final : AudioProcessorParameter::Listener
{
    explicit Gestures(AudioProcessorParameter &param) : p(param)
    {
        p.addListener(this);
    }
    ~Gestures()
    {
        p.removeListener(this);
    }
    void parameterValueChanged(int, float) override
    {
        if (!active)
            outside = true;
    }
    void parameterGestureChanged(int, bool begins) override
    {
        if (active == begins)
            outside = true;
        active = begins;
        if (begins)
            ++starts;
        else
            ++ends;
    }
    void check(int n)
    {
        require(!outside && !active && n == starts && n == ends, "Unbalanced host automation gesture");
    }
    AudioProcessorParameter &p;
    bool active = false, outside = false;
    int starts = 0, ends = 0;
};
void set(VectorSynth &synth, const String &id, float v)
{
    auto *p = synth.state.getParameter(id);
    p->beginChangeGesture();
    p->setValueNotifyingHost(p->convertTo0to1(v));
    p->endChangeGesture();
}
float value(VectorSynth &s, const String &id)
{
    return s.state.getRawParameterValue(id)->load();
}
void imageOf(Component &editor, const String &name)
{
    const auto folder = SystemStats::getEnvironmentVariable("UNDERCUT_VECTOR_MORPH_CAPTURES", {});
    if (folder.isEmpty())
        return;
    auto dir = File(folder);
    require(dir.createDirectory().wasOk(), "Cannot create screenshot folder");
    auto file = dir.getChildFile(name + ".png");
    auto out = file.createOutputStream();
    require(out && out->setPosition(0) && out->truncate().wasOk() &&
                PNGImageFormat{}.writeImageToStream(
                    editor.createComponentSnapshot(editor.getLocalBounds(), true, 1.f), *out),
            "Could not save editor image.");
}
} // namespace
void checkVectorMorphUi()
{
    VectorSynth p;
    int atlas = -1;
    for (int i = 0; i < p.getNumPrograms(); ++i)
        if (p.getProgramName(i) == "Atlas / Chromatic keys")
            atlas = i;
    require(atlas >= 0, "Factory Atlas is missing");
    std::unique_ptr<AudioProcessorEditor> editor(p.createEditor());
    click(*editor, "Timbre morph page");
    auto &pad = control<Component>(*editor, "Timbre morph XY pad");
    require(pad.isVisible(), "Morph pad did not open.");
    auto &preset = control<ComboBox>(*editor, "Factory preset");
    preset.setSelectedItemIndex(atlas, sendNotificationSync);
    require(p.hasMorphCorner(0) && p.morphCornerName(0) == "Felt", "Factory corner display failed");
    auto &cornerName = control<Label>(*editor, "Morph corner name");
    cornerName.setText("Velvet", sendNotificationSync);
    require(p.morphCornerName(0) == "Velvet", "Corner rename failed");
    set(p, "morphX", 32.f);
    set(p, "morphY", 68.f);
    set(p, "morphMix", 74.f);
    const auto liveBase = value(p, "cutoff");
    click(*editor, "Select morph corner D");
    require(std::abs(value(p, "morphX") - 32.f) < .01f && value(p, "cutoff") == liveBase &&
                p.morphCornerName(3) == "Glass",
            "Selection mutated the timbre or XY");
    {
        Gestures x(*p.state.getParameter("morphX")), y(*p.state.getParameter("morphY"));
        auto box = pad.getLocalBounds().toFloat().reduced(17, 16);
        auto a = box.getRelativePoint(.146f, .265f), b = box.getRelativePoint(.72f, .39f);
        pad.mouseDown(mouse(pad, a, a, ModifierKeys::leftButtonModifier, false));
        pad.mouseDrag(mouse(pad, b, a, ModifierKeys::leftButtonModifier, true));
        pad.mouseUp(mouse(pad, b, a, 0, true));
        x.check(1);
        y.check(1);
        require(std::abs(value(p, "morphX") - 72.) < .03 && std::abs(value(p, "morphY") - 61.) < .03,
                "Pad used incorrect corner orientation");
        require(pad.keyPressed(KeyPress(KeyPress::leftKey)) &&
                    pad.keyPressed(KeyPress(KeyPress::upKey, ModifierKeys::shiftModifier, 0)),
                "Keyboard unavailable");
        x.check(2);
        y.check(2);
        require(std::abs(value(p, "morphX") - 71.) < .03 && std::abs(value(p, "morphY") - 61.1) < .03,
                "Fine keyboard movement");
        control<Label>(*editor, "Morph X percent").setText("23.47%", sendNotificationSync);
        x.check(3);
        require(std::abs(value(p, "morphX") - 23.47) < .011, "Numeric X edit lost precision.");
        control<Label>(*editor, "Morph Y percent").setText("1.2.3", sendNotificationSync);
        y.check(2);
        require(std::abs(value(p, "morphY") - 61.1) < .03, "Invalid numeric text changed parameter.");
    }
    click(*editor, "Go to morph corner");
    require(value(p, "morphMix") == 100 && value(p, "morphX") == 100 && value(p, "morphY") == 100 &&
                value(p, "cutoff") == liveBase,
            "Go to corner overwrote live knobs");
    const float target = p.morphedValue("cutoff");
    require(std::abs(target - liveBase) > 5., "Fixture lacks distinct corner.");
    set(p, "oscATune", -11.f);
    click(*editor, "Load morph corner into knobs");
    require(value(p, "cutoff") == liveBase, "First load click replaced base controls");
    click(*editor, "Load morph corner into knobs");
    require(std::abs(value(p, "cutoff") - target) < 1.1f && value(p, "morphMix") == 0 &&
                value(p, "oscATune") == -11.f,
            "Load to knobs failed to expose editable base");
    set(p, "cutoff", 1234.f);
    click(*editor, "Timbre morph page");
    click(*editor, "Capture base knobs into corner");
    click(*editor, "Capture base knobs into corner");
    click(*editor, "Go to morph corner");
    require(std::abs(p.morphedValue("cutoff") - 1234.f) < 1.1f,
            "Edited corner failed to capture base timbre");
    require(p.hasMorphCorner(1) && p.hasMorphCorner(2) && p.morphCornerName(0) == "Velvet",
            "Capture touched other corners.");
    click(*editor, "Clear morph corner");
    require(p.hasMorphCorner(3), "First clear click destroyed a scene");
    click(*editor, "Clear morph corner");
    require(!p.hasMorphCorner(3) && p.hasMorphCorner(0), "Clear removed wrong corner.");
    click(*editor, "Capture base knobs into corner");
    require(p.hasMorphCorner(3), "Capturing an empty corner failed");
    control<Label>(*editor, "Morph corner name").setText("Frost", sendNotificationSync);
    MemoryBlock state;
    p.getStateInformation(state);
    VectorSynth reloaded;
    reloaded.setStateInformation(state.getData(), int(state.getSize()));
    require(reloaded.morphCornerName(3) == "Frost" && reloaded.morphCornerName(0) == "Velvet" &&
                std::abs(reloaded.morphedValue("cutoff") - 1234.f) < 1.1f,
            "Edited state did not survive restart.");
    preset.setSelectedItemIndex(atlas + 1, sendNotificationSync);
    set(p, "morphX", 44.5f);
    set(p, "morphY", 61.f);
    set(p, "morphMix", 100.f);
    click(*editor, "Select morph corner C");
    editor->setSize(976, 632);
    imageOf(*editor, "Vector-morph-976");
    editor->setSize(780, 505);
    require(pad.getScreenBounds().getWidth() > 320, "Small editor made pad unreachable");
    imageOf(*editor, "Vector-morph-780");
    click(*editor, "Routing matrix");
    require(!control<Component>(*editor, "Timbre Atlas").isVisible(), "Morph panel covered routing matrix");
    click(*editor, "Filter & envelopes");
    require(!control<Component>(*editor, "Timbre Atlas").isVisible(), "Morph panel covered tone controls");

    auto &compareA = control<Button>(*editor, "Compare patch A");
    auto &compareB = control<Button>(*editor, "Compare patch B");
    auto &copy = control<Button>(*editor, "Copy current patch to other slot");
    editor->setVisible(true);
    for (auto *button : {&compareA, &compareB, &copy})
    {
        const auto area = editor->getLocalArea(button, button->getLocalBounds());
        require(editor->getLocalBounds().contains(area) && editor->getComponentAt(area.getCentre()) == button,
                "Patch comparison control is unreachable in the compact editor");
    }
    require(compareA.getToggleState(), "A starts selected");
    const auto cutoffA = value(p, "cutoff");
    click(*editor, "Compare patch B");
    require(compareB.getToggleState() && value(p, "cutoff") == cutoffA, "First B switch did not clone A");
    set(p, "cutoff", 937.f);
    click(*editor, "Routing matrix");
    click(*editor, "Compare patch A");
    require(compareA.getToggleState() && value(p, "cutoff") == cutoffA &&
                control<Button>(*editor, "Routing matrix").getToggleState(),
            "A/B lost A's knob settings or moved off the edited page");
    click(*editor, "Compare patch B");
    require(std::abs(value(p, "cutoff") - 937.f) < 1.1f, "A/B lost B's edit");
    click(*editor, "Copy current patch to other slot");
    click(*editor, "Compare patch A");
    require(compareA.getToggleState() && std::abs(value(p, "cutoff") - 937.f) < 1.1f, "Copy B to A failed");
    imageOf(*editor, "Vector-comparison-780");

    click(*editor, "Filter & envelopes");
    click(*editor, "Layer A  /  A + B");
    auto& wave = control<ComboBox>(*editor, "Osc A waveform");
    wave.setSelectedId(2, sendNotificationSync);
    auto& width = control<Slider>(*editor, "Osc A pulse width");
    auto& pwm = control<Slider>(*editor, "Osc A PWM depth");
    auto& sawBlend = control<Slider>(*editor, "Osc A saw blend");
    for (auto* slider : {&width, &pwm, &sawBlend})
    {
        const auto area = editor->getLocalArea(slider, slider->getLocalBounds());
        const auto* hit = editor->getComponentAt(area.getCentre());
        require(slider->getParentComponent()->isVisible() && editor->getLocalBounds().contains(area) &&
                    (hit == slider || slider->isParentOf(hit)),
                "Unreachable compact control " + slider->getTitle() + " at " + area.toString());
    }
    width.setValue(32., sendNotificationSync);
    pwm.setValue(-18., sendNotificationSync);
    sawBlend.setValue(68.5, sendNotificationSync);
    require(std::abs(value(p, "oscAPulseWidth") - 32.f) < .01f &&
                std::abs(value(p, "oscAPwmDepth") + 18.f) < .01f &&
                std::abs(value(p, "oscASawBlend") - 68.5f) < .01f &&
                editor->getControlParameterIndex(sawBlend) == 204,
            "Oscillator editor did not write the host parameters");
    imageOf(*editor, "Vector-pulse-780");
    wave.setSelectedId(4, sendNotificationSync);
    imageOf(*editor, "Vector-saw-blend-780");
    wave.setSelectedId(1, sendNotificationSync);
    require(!width.getParentComponent()->isVisible() && !pwm.getParentComponent()->isVisible() &&
                !sawBlend.getParentComponent()->isVisible(),
            "Pulse or blend controls stayed active for the saw waveform");
    preset.setSelectedItemIndex(41, sendNotificationSync);
    require(p.getCurrentProgram() == 41 && p.macroNames()[0] == "Open the saw" &&
                control<Button>(*editor, "Routing matrix").getToggleState(),
            "the new factory patch did not open its named Macro");
    imageOf(*editor, "Vector-saw-current-780");
    preset.setSelectedItemIndex(42, sendNotificationSync);
    require(p.getCurrentProgram() == 42 && p.macroNames()[0] == "Open low saw" &&
                control<Button>(*editor, "Routing matrix").getToggleState(),
            "Low Ripple did not open its named Macro");
    imageOf(*editor, "Vector-low-ripple-780");

    preset.setSelectedItemIndex(36, sendNotificationSync);
    auto& ripple = control<Slider>(*editor, "Ripple Saw");
    const auto area = editor->getLocalArea(&ripple, ripple.getLocalBounds());
    require(p.getCurrentProgram() == 36 && editor->getComponentAt(area.getCentre()) == &ripple &&
                editor->getControlParameterIndex(ripple) == 124, "Ripple Saw is not reachable for host automation");
    ripple.setValue(83., sendNotificationSync);
    require(std::abs(value(p, "rippleSaw") - 83.f) < .01f, "Ripple Saw knob did not write its parameter");
    preset.setSelectedItemIndex(37, sendNotificationSync);
    auto& wheel = control<Slider>(*editor, "Ripple Wheel Depth");
    const auto wheelArea = editor->getLocalArea(&wheel, wheel.getLocalBounds());
    const auto* hit = editor->getComponentAt(wheelArea.getCentre());
    require(p.getCurrentProgram() == 37 && (hit == &wheel || wheel.isParentOf(hit)) &&
                editor->getControlParameterIndex(wheel) == 125 && std::abs(value(p, "rippleWheelDepth") - 100.f) < .01f,
            "Ripple Wheel Depth is unreachable or the patch did not opt in");
    wheel.setValue(64., sendNotificationSync);
    require(std::abs(value(p, "rippleWheelDepth") - 64.f) < .01f && value(p, "rippleSaw") == 0.f,
            "Ripple Wheel depth changed the saved Ripple Saw position");
    imageOf(*editor, "Vector-ripple-saw-780");

    preset.setSelectedItemIndex(38, sendNotificationSync);
    auto& wingIntervals = control<ComboBox>(*editor, "Stack Wing Intervals");
    auto& harmony = control<Slider>(*editor, "Stack Harmony Mix");
    for (auto* element : {static_cast<Component*>(&wingIntervals), static_cast<Component*>(&harmony)})
    {
        const auto bounds = editor->getLocalArea(element, element->getLocalBounds());
        auto* at = editor->getComponentAt(bounds.getCentre());
        require(element->isVisible() && editor->getLocalBounds().contains(bounds) &&
                    (at == element || element->isParentOf(at)), "Harmonic Wings control is not reachable in the compact editor");
    }
    require(wingIntervals.getSelectedId() == 3 && std::abs(value(p, "stackHarmonyMix") - 73.f) < .01f &&
                editor->getControlParameterIndex(wingIntervals) == 126 && editor->getControlParameterIndex(harmony) == 127,
            "Skyline Wings failed to expose its preset voicing or host automation");
    wingIntervals.setSelectedId(2, sendNotificationSync);
    harmony.setValue(88., sendNotificationSync);
    require(value(p, "stackWingIntervals") == 1.f && std::abs(value(p, "stackHarmonyMix") - 88.f) < .01f,
            "Harmonic Wings controls did not update the audio parameters");
    imageOf(*editor, "Vector-harmonic-wings-780");

    preset.setSelectedItemIndex(39, sendNotificationSync);
    auto& syncMix = control<Slider>(*editor, "Osc B Sync Mix");
    auto& syncPitch = control<Slider>(*editor, "Osc B Sync Pitch");
    for (auto* slider : {&syncMix, &syncPitch})
    {
        const auto bounds = editor->getLocalArea(slider, slider->getLocalBounds());
        auto* at = editor->getComponentAt(bounds.getCentre());
        require(slider->isVisible() && editor->getLocalBounds().contains(bounds) &&
                    (at == slider || slider->isParentOf(at)), "hard-sync control is not reachable in the compact editor");
    }
    require(editor->getControlParameterIndex(syncMix) == 128 && editor->getControlParameterIndex(syncPitch) == 129 &&
                std::abs(value(p, "oscBSyncPitch") - 7.5f) < .01f, "Sync Arc failed to expose its automation or preset tuning");
    syncMix.setValue(82., sendNotificationSync);
    syncPitch.setValue(18., sendNotificationSync);
    require(std::abs(value(p, "oscBSyncMix") - 82.f) < .01f && std::abs(value(p, "oscBSyncPitch") - 18.f) < .01f,
            "hard-sync controls did not update their parameters");
    imageOf(*editor, "Vector-hard-sync-780");

    preset.setSelectedItemIndex(40, sendNotificationSync);
    auto& source = control<ComboBox>(*editor, "Stack Harmony Source");
    auto& depth = control<Slider>(*editor, "Stack Harmony Depth");
    for (auto* element : {static_cast<Component*>(&source), static_cast<Component*>(&depth)})
    {
        const auto bounds = editor->getLocalArea(element, element->getLocalBounds());
        auto* at = editor->getComponentAt(bounds.getCentre());
        require(element->isVisible() && editor->getLocalBounds().contains(bounds) &&
                    (at == element || element->isParentOf(at)), "expressive Wings control is not reachable in the compact editor");
    }
    require(source.getSelectedId() == 2 && value(p, "stackHarmonyDepth") == 100.f &&
                editor->getControlParameterIndex(source) == 130 && editor->getControlParameterIndex(depth) == 131,
            "Accent Wings failed to expose its velocity assignment or host automation");
    imageOf(*editor, "Vector-expressive-wings-780");
    source.setSelectedId(5, sendNotificationSync);
    depth.setValue(64., sendNotificationSync);
    require(value(p, "stackHarmonySource") == 4.f && std::abs(value(p, "stackHarmonyDepth") - 64.f) < .01f &&
                value(p, "stackHarmonyMix") == 0.f, "the expression controls overwrote the original Wings blend");

    click(*editor, "Performance");
    const auto originalVoiceMode = value(p, "voiceMode");
    set(p, "voiceMode", 2.f);
    click(*editor, "Glide curve and legato articulation");
    auto& glideCurve = control<Slider>(*editor, "Glide curve");
    auto& legato = control<ComboBox>(*editor, "Legato retrigger");
    for (auto* item : {static_cast<Component*>(&glideCurve), static_cast<Component*>(&legato)})
    {
        const auto area = editor->getLocalArea(item, item->getLocalBounds());
        auto* visible = editor->getComponentAt(area.getCentre());
        require(item->isVisible() && item->isEnabled() && editor->getLocalBounds().contains(area) &&
                    (visible == item || item->isParentOf(visible)),
                "Glide articulation was clipped in the compact editor");
    }
    glideCurve.setValue(-64., sendNotificationSync);
    legato.setSelectedId(2, sendNotificationSync);
    require(editor->getControlParameterIndex(glideCurve) == 208 &&
                editor->getControlParameterIndex(legato) == 209 &&
                value(p, "glideCurve") == -64.f && value(p, "legatoRetrigger") == 1.f,
            "Glide articulation did not write both host controls");
    imageOf(*editor, "Vector-glide-articulation-780");
    click(*editor, "Velocity accents");
    auto& accentCutoff = control<Slider>(*editor, "A cutoff accent");
    auto& accentDrive = control<Slider>(*editor, "Layer B velocity drive");
    auto& accentThreshold = control<Slider>(*editor, "Velocity drive threshold");
    auto& accentDecay = control<Slider>(*editor, "Velocity drive decay");
    for (auto* item : {&accentCutoff, &accentDrive, &accentThreshold, &accentDecay})
    {
        const auto area = editor->getLocalArea(item, item->getLocalBounds());
        auto* visible = editor->getComponentAt(area.getCentre());
        require(item->isVisible() && item->isEnabled() && editor->getLocalBounds().contains(area) &&
                    (visible == item || item->isParentOf(visible)), "Compact accent control was clipped");
    }
    accentCutoff.setValue(7.5, sendNotificationSync);
    accentDrive.setValue(9.4, sendNotificationSync);
    accentThreshold.setValue(81., sendNotificationSync);
    accentDecay.setValue(137., sendNotificationSync);
    require(editor->getControlParameterIndex(accentCutoff) == 241 &&
                editor->getControlParameterIndex(accentDrive) == 211 &&
                editor->getControlParameterIndex(accentThreshold) == 212 &&
                editor->getControlParameterIndex(accentDecay) == 213 &&
                value(p, "layerAAccentCutoff") == 7.5f &&
                std::abs(value(p, "layerBVelocityDrive") - 9.4f) < .01f &&
                value(p, "velocityDriveThreshold") == 81.f && value(p, "velocityDriveDecay") == 137.f,
            "The compact Accent editor did not reach all hosted controls");
    imageOf(*editor, "Vector-velocity-drive-780");
    set(p, "layerAAccentCutoff", 0.f);
    set(p, "layerBVelocityDrive", 0.f);
    set(p, "velocityDriveThreshold", 80.f);
    set(p, "velocityDriveDecay", 110.f);
    click(*editor, "Dead note articulation");
    auto& deadEnable = control<ToggleButton>(*editor, "Dead notes");
    auto& deadKey = control<Slider>(*editor, "Dead-note key");
    auto& deadDecay = control<Slider>(*editor, "Dead-note decay");
    auto& deadColor = control<Slider>(*editor, "Dead-note color");
    for (auto* item : {static_cast<Component*>(&deadEnable), static_cast<Component*>(&deadKey),
                       static_cast<Component*>(&deadDecay), static_cast<Component*>(&deadColor)})
    {
        const auto area = editor->getLocalArea(item, item->getLocalBounds());
        auto* visible = editor->getComponentAt(area.getCentre());
        require(item->isVisible() && item->isEnabled() && editor->getLocalBounds().contains(area) &&
                    (visible == item || item->isParentOf(visible)), "The compact Dead notes control was clipped");
    }
    deadEnable.setToggleState(true, sendNotificationSync);
    deadKey.setValue(12., sendNotificationSync);
    deadDecay.setValue(35., sendNotificationSync);
    deadColor.setValue(47., sendNotificationSync);
    require(editor->getControlParameterIndex(deadEnable) == 214 && editor->getControlParameterIndex(deadKey) == 215 &&
                editor->getControlParameterIndex(deadDecay) == 216 && editor->getControlParameterIndex(deadColor) == 217 &&
                value(p, "deadNoteMode") == 1.f && value(p, "deadNoteKey") == 12.f &&
                value(p, "deadNoteDecay") == 35.f && std::abs(value(p, "deadNoteColor") - 47.f) < .01f,
            "The compact Dead notes page did not write the hosted controls");
    imageOf(*editor, "Vector-dead-notes-780");
    set(p, "deadNoteMode", 0.f);
    set(p, "deadNoteDecay", 32.f);
    set(p, "deadNoteColor", 42.f);
    click(*editor, "Voice and glide");
    set(p, "voiceMode", originalVoiceMode);
    set(p, "glideCurve", 0.f);
    set(p, "legatoRetrigger", 0.f);
    click(*editor, "Arpeggiator step editor");
    auto& enable = control<Button>(*editor, "Arp step pattern");
    auto& accent = control<Slider>(*editor, "Arp step 1 Accent");
    auto& stepGate = control<Slider>(*editor, "Arp step 3 Gate");
    auto& rest = control<ToggleButton>(*editor, "Arp step 8 Rest");
    for (auto* element : {static_cast<Component*>(&enable), static_cast<Component*>(&accent),
                          static_cast<Component*>(&stepGate), static_cast<Component*>(&rest)})
    {
        const auto bounds = editor->getLocalArea(element, element->getLocalBounds());
        auto* at = editor->getComponentAt(bounds.getCentre());
        require(element->isVisible() && editor->getLocalBounds().contains(bounds) &&
                    (at == element || element->isParentOf(at)) && editor->getControlParameterIndex(*element) >= 132,
                "arp step control is unreachable for host automation");
    }
    enable.setToggleState(true, sendNotificationSync);
    accent.setValue(140., sendNotificationSync);
    stepGate.setValue(47., sendNotificationSync);
    rest.setToggleState(true, sendNotificationSync);
    require(value(p, "arpStepPattern") == 1.f && value(p, "arpStep1Accent") == 140.f &&
                value(p, "arpStep3Gate") == 47.f && value(p, "arpStep8Rest") == 1.f &&
                value(p, "arpGate") == 72.f, "the step editor did not write independent timing controls");
    imageOf(*editor, "Vector-arp-steps-780");
    click(*editor, "Arpeggiator step editor");
    require(!enable.isShowing() && !accent.isShowing(), "step settings did not return to Arpeggiator");

    click(*editor, "Routing matrix");
    auto& lfoClock = control<ComboBox>(*editor, "Voice LFO 2 clock division");
    auto& lfoAnchor = control<ComboBox>(*editor, "Voice LFO 2 anchor");
    auto& lfoPhase = control<Slider>(*editor, "Voice LFO 2 phase");
    lfoClock.setSelectedId(1, sendNotificationSync);
    require(!lfoAnchor.isEnabled() && lfoPhase.isEnabled(), "Free should keep phase and disable host grid choice");
    lfoClock.setSelectedId(9, sendNotificationSync);
    require(lfoAnchor.isEnabled(), "A tempo division should make Grid available");
    lfoAnchor.setSelectedId(2, sendNotificationSync);
    lfoPhase.setValue(90., sendNotificationSync);
    for (auto* element : {static_cast<Component*>(&lfoAnchor), static_cast<Component*>(&lfoPhase)})
    {
        const auto hitBounds = editor->getLocalArea(element, element->getLocalBounds());
        auto* hitElement = editor->getComponentAt(hitBounds.getCentre());
        require(element->isVisible() && editor->getLocalBounds().contains(hitBounds) &&
                (hitElement == element || element->isParentOf(hitElement)) && editor->getControlParameterIndex(*element) >= 173,
                "Voice LFO timing control is unreachable or has a reused host ordinal: " + element->getTitle());
    }
    require(value(p, "voiceLfoAnchor") == 1.f && std::abs(value(p, "voiceLfoPhase") - 90.f) < .001f,
            "Voice LFO timing controls did not write their host parameters");
    imageOf(*editor, "Vector-voice-lfo-timing-780");
    lfoAnchor.setSelectedId(1, sendNotificationSync);
    lfoPhase.setValue(0., sendNotificationSync);
    lfoClock.setSelectedId(1, sendNotificationSync);
    auto& firstMacro = control<Slider>(*editor, "Macro 1");
    auto& fourthMacro = control<Slider>(*editor, "Macro 4");
    auto& macroSource = control<ComboBox>(*editor, "Route 1 macro source");
    auto& lateSource = control<ComboBox>(*editor, "Route 8 macro source");
    auto& originalSource = control<ComboBox>(*editor, "Route 1 source");
    for (auto* element : {static_cast<Component*>(&firstMacro), static_cast<Component*>(&fourthMacro),
                          static_cast<Component*>(&macroSource), static_cast<Component*>(&lateSource)})
    {
        const auto bounds = editor->getLocalArea(element, element->getLocalBounds());
        auto* at = editor->getComponentAt(bounds.getCentre());
        require(element->isVisible() && editor->getLocalBounds().contains(bounds) &&
                    (at == element || element->isParentOf(at)) && editor->getControlParameterIndex(*element) >= 157,
                "a performance Macro control is unreachable for host automation");
    }
    originalSource.setSelectedId(3, sendNotificationSync);
    macroSource.setSelectedId(2, sendNotificationSync);
    firstMacro.setValue(58., sendNotificationSync);
    require(value(p, "route1MacroSource") == 1.f && value(p, "route1Source") == 2.f &&
                std::abs(value(p, "macro1") - 58.f) < .01f && !originalSource.isEnabled(),
            "Macro assignment displaced the stored legacy source");
    for (int i = 1; i <= 4; ++i)
    {
        auto& response = control<Slider>(*editor, "Macro " + String(i) + " response");
        const auto area = editor->getLocalArea(&response, response.getLocalBounds());
        auto* hit = editor->getComponentAt(area.getCentre());
        require(response.isVisible() && editor->getLocalBounds().contains(area) &&
                    (hit == &response || response.isParentOf(hit)) && editor->getControlParameterIndex(response) == 174 + i &&
                    response.getTextFromValue(0.) == "Linear",
                "Macro response is clipped or moved its host ordinal");
        response.setValue(i % 2 == 0 ? -65. : 65., sendNotificationSync);
        require(std::abs(value(p, "macro" + String(i) + "Curve") - (i % 2 == 0 ? -65.f : 65.f)) < .001f &&
                    std::abs(value(p, "macro1") - 58.f) < .01f && value(p, "route1MacroSource") == 1.f,
                "editing response changed the dial or its route assignment");
    }
    imageOf(*editor, "Vector-macro-response-780");
    for (int i = 1; i <= 4; ++i)
        control<Slider>(*editor, "Macro " + String(i) + " response").setValue(0., sendNotificationSync);
    auto& name = control<Label>(*editor, "Macro 1 name");
    const auto bounds = editor->getLocalArea(&name, name.getLocalBounds());
    auto* labelHit = editor->getComponentAt(bounds.getCentre());
    require(name.getText() == "Macro 1" && editor->getLocalBounds().contains(bounds) &&
                (labelHit == &name || name.isParentOf(labelHit)) && editor->getControlParameterIndex(name) == -1,
            "editable name is clipped or exposed to host automation");
    name.showEditor();
    require(name.getCurrentTextEditor() != nullptr, "Macro name did not open a native text editor");
    name.getCurrentTextEditor()->setText("  Bass to Saw  ");
    name.hideEditor(false);
    require(p.macroNames()[0] == "Bass to Saw" && name.getText() == "Bass to Saw" &&
                macroSource.getText() == "1  Bass to Saw" && macroSource.getSelectedId() == 2 &&
                firstMacro.getTitle() == "Macro 1" && value(p, "route1MacroSource") == 1.f,
            "editing a name did not update the route label or changed a host mapping");
    imageOf(*editor, "Vector-macros-780");
    const auto originalSlot = p.activeComparisonSlot();
    click(*editor, "Copy current patch to other slot");
    click(*editor, originalSlot == 0 ? "Compare patch B" : "Compare patch A");
    require(name.getText() == "Bass to Saw", "A/B copy did not carry the displayed label");
    name.setText("Wet edge", sendNotificationSync);
    click(*editor, originalSlot == 0 ? "Compare patch A" : "Compare patch B");
    require(name.getText() == "Bass to Saw" && macroSource.getText() == "1  Bass to Saw",
            "A/B switch did not refresh the displayed label and route");
    name.setText("   ", sendNotificationSync);
    require(name.getText() == "Macro 1" && p.macroNames()[0].isEmpty() && macroSource.getText() == "Macro 1" &&
                macroSource.getSelectedId() == 2 && value(p, "route1MacroSource") == 1.f,
            "clearing a name changed the Macro assignment or lost the fallback");
    macroSource.setSelectedId(1, sendNotificationSync);
    require(originalSource.isEnabled() && originalSource.getSelectedId() == 3 &&
                value(p, "route1Source") == 2.f && value(p, "route1MacroSource") == 0.f,
            "disabling Macro override did not restore the legacy source in the editor");

    auto& view = control<ComboBox>(*editor, "Macro route view");
    auto& add = control<ComboBox>(*editor, "Add destination to focused macro");
    const auto shown = [&](const Component& item) {
        for (auto* child = &item; child && child != editor.get(); child = child->getParentComponent())
            if (!child->isVisible()) return false;
        return editor->isParentOf(&item);
    };
    for (auto* item : {&view, &add})
    {
        const auto area = editor->getLocalArea(item, item->getLocalBounds());
        auto* at = editor->getComponentAt(area.getCentre());
        require(shown(*item) && editor->getLocalBounds().contains(area) &&
                    (at == item || item->isParentOf(at)) && editor->getControlParameterIndex(*item) == -1,
                "Macro route views are clipped or exposed as host automation");
    }
    require(view.getSelectedId() == 1 && !add.isEnabled() && shown(lateSource), "All routes did not open intact");
    auto& secondTarget = control<ComboBox>(*editor, "Route 2 destination");
    auto& thirdMacro = control<ComboBox>(*editor, "Route 3 macro source");
    auto& fourthTarget = control<ComboBox>(*editor, "Route 4 destination");
    auto& fourthDepth = control<Slider>(*editor, "Route 4 depth");
    auto& fifthTarget = control<ComboBox>(*editor, "Route 5 destination");
    secondTarget.setSelectedId(7, sendNotificationSync); // A reserved, currently inactive destination.
    thirdMacro.setSelectedId(3, sendNotificationSync);  // A separate Macro 2 assignment.
    name.setText("Bass to Saw", sendNotificationSync);
    MemoryBlock allRoutes;
    p.getStateInformation(allRoutes);
    view.setSelectedId(2, sendNotificationSync);
    MemoryBlock focused;
    p.getStateInformation(focused);
    require(allRoutes == focused && view.getText() == "1  Bass to Saw" && add.isEnabled() &&
                !shown(macroSource) && !shown(thirdMacro) && !shown(lateSource),
            "focus changed the patch or displayed routes from a different source");
    {
        Gestures assignment(*p.state.getParameter("route4MacroSource")), destination(*p.state.getParameter("route4Target"));
        add.setSelectedId(8, sendNotificationSync); // B cutoff.
        assignment.check(1);
        destination.check(1);
    }
    require(shown(fourthTarget) && fourthTarget.getSelectedId() == 8 &&
                value(p, "route4MacroSource") == 1.f && std::abs(value(p, "route4Depth")) < .01f &&
                value(p, "route1Source") == 2.f && secondTarget.getSelectedId() == 7 &&
                value(p, "route3MacroSource") == 2.f,
            "quick assignment overwrote a reserved slot or entered at an audible depth");
    fourthDepth.setValue(37., sendNotificationSync);
    add.setSelectedId(11, sendNotificationSync); // B gain.
    require(shown(fifthTarget) && fifthTarget.getSelectedId() == 11 &&
                value(p, "route5MacroSource") == 1.f && std::abs(value(p, "route4Depth") - 37.f) < .01f,
            "the focused view did not retain existing editable destinations");
    auto& sixthTarget = control<ComboBox>(*editor, "Route 6 destination");
    auto* sixthOscillatorTarget = p.state.getParameter("route6TextureTarget");
    {
        Gestures oscillator(*sixthOscillatorTarget);
        add.setSelectedId(vectorMod::legacyDestinationCount + 2, sendNotificationSync);
        oscillator.check(1);
    }
    require(shown(sixthTarget) && sixthTarget.getText().contains("Unison width"),
            "quick assignment did not show the oscillator destination, got " + sixthTarget.getText());
    require(value(p, "route6TextureTarget") == 2.f && value(p, "route6Target") == 0.f &&
                value(p, "route6MacroSource") == 1.f && std::abs(value(p, "route6Depth")) < .01f,
            "quick assignment did not save the oscillator destination at zero depth");
    require(editor->getControlParameterIndex(sixthTarget) == sixthOscillatorTarget->getParameterIndex(),
            "the new destination did not expose its own host automation parameter");
    set(p, "route6TextureTarget", 3.f);
    require(sixthTarget.getText().contains("Osc 2 level"), "host oscillator destination did not refresh the row");
    imageOf(*editor, "Vector-oscillator-routes-780");
    sixthTarget.setSelectedId(8, sendNotificationSync);
    require(sixthTarget.getSelectedId() == 8 && value(p, "route6TextureTarget") == 0.f &&
                value(p, "route6Target") == 7.f &&
                editor->getControlParameterIndex(sixthTarget) == p.state.getParameter("route6Target")->getParameterIndex(),
            "selecting an original destination did not clear the override");
    name.setText("Saw Lift", sendNotificationSync);
    require(view.getSelectedId() == 2 && view.getText() == "1  Saw Lift" && shown(fourthTarget),
            "renaming a focused Macro changed the view's identity");
    imageOf(*editor, "Vector-focused-macro-780");
    view.setSelectedId(3, sendNotificationSync);
    require(shown(thirdMacro) && !shown(fourthTarget) && !shown(fifthTarget),
            "selecting another Macro did not filter by the saved route assignments");
    view.setSelectedId(1, sendNotificationSync);
    require(shown(macroSource) && shown(fourthTarget) && shown(lateSource) && !add.isEnabled(),
            "All routes failed to restore the original row list");
    for (int n : {6, 7, 8}) set(p, "route" + String(n) + "Target", 12.f);
    view.setSelectedId(2, sendNotificationSync);
    require(!add.isEnabled(), "full matrix offered quick assignment");
    p.getStateInformation(allRoutes);
    add.setSelectedId(14, sendNotificationSync);
    focused.reset();
    p.getStateInformation(focused);
    require(allRoutes == focused, "attempting to add a route to a full matrix changed the patch");

    click(*editor, "Filter & envelopes");
    auto& copyTone = control<Button>(*editor, "Copy layer tone");
    auto& pasteTone = control<Button>(*editor, "Paste layer tone");
    for (auto* button : {&copyTone, &pasteTone})
    {
        const auto area = editor->getLocalArea(button, button->getLocalBounds());
        auto* at = editor->getComponentAt(area.getCentre());
        require(shown(*button) && editor->getLocalBounds().contains(area) && at == button &&
                    editor->getControlParameterIndex(*button) == -1,
                "tone clipboard controls are clipped or mapped as host parameters");
    }
    require(!pasteTone.isEnabled(), "a fresh editor did not start with an empty tone clipboard");
    click(*editor, "Layer B  /  C + D");
    set(p, "layerBCutoff", 612.8f);
    set(p, "oscCUnison", 7.f);
    set(p, "oscCPulseWidth", 32.75f);
    set(p, "layerBFilterSustain", 39.1f);
    p.getStateInformation(allRoutes);
    copyTone.onClick();
    focused.reset();
    p.getStateInformation(focused);
    require(allRoutes == focused && pasteTone.isEnabled(), "copying a layer tone changed state or left Paste inactive");
    set(p, "layerBCutoff", 935.3f);
    set(p, "oscAExtra", 2.f);
    click(*editor, "Stack voice page"); // Stack edits Layer A even when the last tone page was on B.
    {
        Gestures cutoff(*p.state.getParameter("cutoff")), unison(*p.state.getParameter("oscAUnison"));
        Gestures extras(*p.state.getParameter("oscAExtra")), macroGuard(*p.state.getParameter("macro1"));
        pasteTone.onClick();
        cutoff.check(1);
        unison.check(1);
        extras.check(0);
        macroGuard.check(0);
    }
    require(std::abs(value(p, "cutoff") - 612.8f) < .01f &&
                std::abs(value(p, "layerBCutoff") - 935.3f) < .01f && value(p, "oscAUnison") == 4.f &&
                value(p, "oscAExtra") == 2.f && value(p, "oscAPulseWidth") == 32.75f &&
                std::abs(value(p, "filterSustain") - 39.1f) < .01f,
            "paste missed the edited layer, changed extras or lost the captured snapshot");
    imageOf(*editor, "Vector-layer-tone-780");
    editor.reset();
    std::unique_ptr<AudioProcessorEditor> reopened(p.createEditor());
    require(!control<Button>(*reopened, "Paste layer tone").isEnabled(), "closing the editor retained its clipboard");
    reopened->setSize(780, 505);
    reopened->setVisible(true);
    auto& noiseSwitch = control<Button>(*reopened, "Show layer noise controls");
    auto& noisePanel = control<Component>(*reopened, "Layer noise sources");
    require(!noisePanel.isVisible(), "fresh editor opened with the Noise overlay visible");
    noiseSwitch.setToggleState(true, dontSendNotification);
    noiseSwitch.onClick();
    const char* ids[]{"layerANoise", "layerBNoise", "layerANoiseColour", "layerBNoiseColour"};
    const char* names[]{"Layer A Noise", "Layer B Noise", "Layer A Noise Color", "Layer B Noise Color"};
    const float played[]{13.f, 8.f, 24.f, 71.f};
    for (int i = 0; i < 4; ++i)
    {
        auto& knob = control<Slider>(*reopened, names[i]);
        const auto area = reopened->getLocalArea(&knob, knob.getLocalBounds());
        auto* at = reopened->getComponentAt(area.getCentre());
        require(noisePanel.isVisible() && reopened->getLocalBounds().contains(area) &&
                    (at == &knob || knob.isParentOf(at)) && reopened->getControlParameterIndex(knob) == 169 + i,
                "Noise panel clipped or failed to expose its host parameter");
        knob.setValue(played[i], sendNotificationSync);
        require(std::abs(value(p, ids[i]) - played[i]) < .01f, "Noise control changed another layer or failed to write");
    }
    require(control<ComboBox>(*reopened, "Osc A waveform").getNumItems() == 4, "Noise changed osc waveform choices");
    imageOf(*reopened, "Vector-layer-noise-780");
    noiseSwitch.setToggleState(false, dontSendNotification);
    noiseSwitch.onClick();
    require(!noisePanel.isVisible() && std::abs(value(p, "layerANoise") - 13.f) < .01f &&
                std::abs(value(p, "layerBNoise") - 8.f) < .01f,
            "closing the Noise panel changed the patch");
    click(*reopened, "Filter & envelopes");
    click(*reopened, "Layer A  /  A + B");
    auto checkSlope = [&](const String& name, const char* id, int index) {
        auto& box = control<ComboBox>(*reopened, name);
        const auto area = reopened->getLocalArea(&box, box.getLocalBounds());
        auto* at = reopened->getComponentAt(area.getCentre());
        require(shown(box) && reopened->getLocalBounds().contains(area) && (at == &box || box.isParentOf(at)) &&
                    reopened->getControlParameterIndex(box) == index && box.getNumItems() == 2,
                "Filter slope selector is clipped or missing its host identity");
        Gestures gestures(*p.state.getParameter(id));
        box.setSelectedId(2, sendNotificationSync);
        gestures.check(1);
        require(value(p, id) == 1.f, "The selected layer slope did not reach the processor");
    };
    checkSlope("Layer A filter slope", "layerAFilterSlope", 179);
    require(value(p, "layerBFilterSlope") == 0.f, "Layer A slope also changed Layer B");
    click(*reopened, "Layer B  /  C + D");
    checkSlope("Layer B filter slope", "layerBFilterSlope", 180);
    require(value(p, "layerAFilterSlope") == 1.f, "Layer B slope also changed Layer A");
    imageOf(*reopened, "Vector-filter-slope-780");

    const auto findParameter = [](auto&& find, Component& component, const char* id) -> Slider* {
        if (!component.isVisible()) return nullptr;
        if (component.getComponentID() == id) return dynamic_cast<Slider*>(&component);
        for (auto* child : component.getChildren())
            if (auto* result = find(find, *child, id)) return result;
        return nullptr;
    };
    auto checkParameter = [&](const char* id, int index, double low, double high, const String& text) {
        auto* knob = findParameter(findParameter, *reopened, id);
        require(knob != nullptr, "Missing or hidden Vector layer control " + String(id));
        const auto area = reopened->getLocalArea(knob, knob->getLocalBounds());
        auto* at = reopened->getComponentAt(area.getCentre());
        require(reopened->getLocalBounds().contains(area) && (at == knob || knob->isParentOf(at)) &&
                    reopened->getControlParameterIndex(*knob) == index &&
                    knob->getMinimum() == low && knob->getMaximum() == high,
                "Vector layer control is clipped or missing its host identity " + String(id));
        Gestures gestures(*p.state.getParameter(id));
        knob->showTextBox();
        TextEditor* editor = nullptr;
        for (auto* child : knob->getChildren())
            if (auto* label = dynamic_cast<Label*>(child); label && label->getCurrentTextEditor())
                editor = label->getCurrentTextEditor();
        require(editor != nullptr, "Vector layer control did not offer exact text entry");
        editor->setText(text);
        knob->hideTextBox(false);
        gestures.check(1);
        const auto amount = text.getDoubleValue();
        require(std::abs(value(p, id) - float(amount)) < .001f && knob->getTextFromValue(amount) == text,
                "Vector layer control did not write or display " + text + " for " + id);
    };
    checkParameter("layerBFilterKeyTrack", 182, -100., 100., "-62.5 %");
    checkParameter("layerBPitchDrift", 184, 0., 20., "7.4 ct");
    checkParameter("layerBPhaseScatter", 186, 0., 100., "37 %");
    checkParameter("layerBFilterDrive", 188, 0., 18., "7.3 dB");
    checkParameter("layerBFilterEnvVelocity", 190, 0., 100., "74 %");
    checkParameter("layerBFilterPoleMorph", 193, 0., 100., "63.5 %");
    require(value(p, "layerAFilterPoleMorph") == 0.f, "Layer B slope morph changed Layer A");
    imageOf(*reopened, "Vector-slope-morph-layer-b-780");
    require(value(p, "layerAFilterKeyTrack") == 0.f, "Layer B key tracking changed Layer A");
    require(value(p, "layerAPitchDrift") == 0.f, "Layer B drift changed Layer A");
    require(value(p, "layerAPhaseScatter") == 0.f, "Layer B scatter changed Layer A");
    require(value(p, "layerAFilterDrive") == 0.f, "Layer B Drive changed Layer A");
    require(value(p, "layerAFilterEnvVelocity") == 45.f, "Layer B envelope velocity changed Layer A");
    imageOf(*reopened, "Vector-phase-scatter-layer-b-780");
    imageOf(*reopened, "Vector-filter-drive-layer-b-780");
    imageOf(*reopened, "Vector-envelope-velocity-layer-b-780");
    click(*reopened, "Layer A  /  A + B");
    checkParameter("layerAFilterKeyTrack", 181, -100., 100., "+62.25 %");
    checkParameter("layerAPitchDrift", 183, 0., 20., "5.8 ct");
    control<ComboBox>(*reopened, "Voice model").setSelectedId(1, sendNotificationSync);
    control<ComboBox>(*reopened, "Osc A waveform").setSelectedId(2, sendNotificationSync);
    checkParameter("layerAPhaseScatter", 185, 0., 100., "53 %");
    checkParameter("layerAFilterDrive", 187, 0., 18., "5.6 dB");
    checkParameter("layerAFilterEnvVelocity", 189, 0., 100., "81 %");
    checkParameter("layerAFilterPoleMorph", 192, 0., 100., "36.2 %");
    require(std::abs(value(p, "layerBFilterPoleMorph") - 63.5f) < .001f, "Layer A slope morph changed Layer B");
    imageOf(*reopened, "Vector-slope-morph-classic-a-780");
    require(value(p, "layerBFilterKeyTrack") == -62.5f, "Layer A key tracking changed Layer B");
    require(std::abs(value(p, "layerBPitchDrift") - 7.4f) < .001f, "Layer A drift changed Layer B");
    require(std::abs(value(p, "layerBPhaseScatter") - 37.f) < .001f, "Layer A scatter changed Layer B");
    require(std::abs(value(p, "layerBFilterDrive") - 7.3f) < .001f, "Layer A Drive changed Layer B");
    require(value(p, "layerBFilterEnvVelocity") == 74.f, "Layer A envelope velocity changed Layer B");
    imageOf(*reopened, "Vector-phase-scatter-classic-a-pwm-780");
    imageOf(*reopened, "Vector-filter-drive-classic-a-780");
    imageOf(*reopened, "Vector-envelope-velocity-layer-a-780");
    control<ComboBox>(*reopened, "Voice model").setSelectedId(2, sendNotificationSync);
    click(*reopened, "Stack voice page");
    checkParameter("layerAFilterKeyTrack", 181, -100., 100., "+50 %");
    checkParameter("layerAPitchDrift", 183, 0., 20., "6.5 ct");
    const auto ladderDrive = value(p, "stackDrive");
    checkParameter("layerAFilterDrive", 187, 0., 18., "6.7 dB");
    checkParameter("layerAFilterEnvVelocity", 189, 0., 100., "91 %");
    checkParameter("layerAFilterPoleMorph", 192, 0., 100., "58 %");
    imageOf(*reopened, "Vector-slope-morph-stack-780");
    require(value(p, "stackDrive") == ladderDrive, "Layer A Filter Drive changed the original Stack ladder drive");
    imageOf(*reopened, "Vector-pitch-drift-stack-780");
    imageOf(*reopened, "Vector-filter-drive-stack-780");
    imageOf(*reopened, "Vector-envelope-velocity-stack-780");
    const auto detuneSetting = value(p, "stackDetune"), widthSetting = value(p, "stackWidth");
    checkParameter("stackDetuneCurve", 191, -100., 100., "-66 %");
    imageOf(*reopened, "Vector-detune-curve-cluster-780");
    checkParameter("stackDetuneCurve", 191, -100., 100., "+73 %");
    imageOf(*reopened, "Vector-detune-curve-wide-780");
    require(value(p, "stackDetune") == detuneSetting && value(p, "stackWidth") == widthSetting,
            "Detune curve moved the outer spread or stereo width controls");

    auto& keyWidth = control<Button>(*reopened, "Show key width controls");
    keyWidth.setToggleState(true, dontSendNotification);
    keyWidth.onClick();
    require(shown(control<Component>(*reopened, "Key width controls")), "The key width panel did not open in Stack view");
    checkParameter("stereoKeyTrack", 194, 0., 100., "93.5 %");
    auto* pivot = findParameter(findParameter, *reopened, "stereoKeyPivot");
    require(pivot && reopened->getControlParameterIndex(*pivot) == 195 && pivot->getMinimum() == 24. &&
            pivot->getMaximum() == 84. && pivot->getTextFromValue(48.) == "C3" && pivot->getValueFromText("D3") == 50.,
            "Key width pivot is hidden or uses incorrect MIDI note names");
    pivot->setValue(50., sendNotificationSync);
    require(value(p, "stereoKeyPivot") == 50.f && value(p, "stackWidth") == widthSetting,
            "Changing the pivot did not reach the synth or altered the written width");
    const auto anchorIndex = p.state.getParameter("layerAAccentCutoff")->getParameterIndex() + 1;
    checkParameter("classicBassAnchor", anchorIndex, 0., 100., "87.5 %");
    imageOf(*reopened, "Vector-key-width-780");
}
} // namespace studio
