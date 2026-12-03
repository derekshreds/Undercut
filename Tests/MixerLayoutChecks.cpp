#include "../Source/UI/Studio.h"
#include "../Source/Engine/Render.h"
#include <filesystem>
#include <stdexcept>

namespace studio
{
namespace
{
using namespace juce;

void requireLayout(bool condition, const String& detail)
{
    if (!condition) throw std::runtime_error(("Mixer layout: " + detail).toStdString());
}

template <typename T> T& panel(Studio& studio)
{
    for (auto* child : studio.getChildren())
        if (auto* match = dynamic_cast<T*>(child)) return *match;
    throw std::runtime_error("Mixer layout: missing workspace panel");
}

void clickButton(Studio& studio, const String& caption)
{
    for (auto* child : studio.getChildren())
    {
        auto* button = dynamic_cast<Button*>(child);
        if (!button || button->getButtonText() != caption || !button->isVisible()) continue;
        requireLayout(button->isEnabled() && !button->getBounds().isEmpty() && bool(button->onClick),
                      caption + " is not actionable");
        const auto* hit = studio.getComponentAt(button->getBounds().getCentre());
        requireLayout(hit == button || button->isParentOf(hit), caption + " is covered by another component");
        button->onClick();
        return;
    }
    throw std::runtime_error(("Mixer layout: could not find the visible " + caption + " button").toStdString());
}

MouseEvent mixerMouse(Mixer& mixer, juce::Point<int> position, juce::Point<int> start, int mods, int clicks = 1)
{
    const auto now = Time::getCurrentTime();
    return {Desktop::getInstance().getMainMouseSource(), position.toFloat(), ModifierKeys(mods), 1, 0, 0, 0, 0,
            &mixer, &mixer, now, start.toFloat(), now, clicks, position != start};
}

void checkTrimRender(const Session& base, const Session& trimmed, float factor)
{
    constexpr int block = 512, rate = 48000, blocks = 64;
    AudioFormatManager formats;
    formats.registerBasicFormats();
    AudioPluginFormatManager plugins;
    KnownPluginList known;
    RenderGraph graph(base, formats, plugins, known, rate, block, true);
    requireLayout(graph.errors.isEmpty(), graph.errors);
    graph.prepare(rate, block);
    AudioBuffer<float> before(2, block * blocks), after(2, block * blocks), rendered(2, block);
    const auto render = [&](AudioBuffer<float>& result) {
        for (int i = 0; i < blocks; ++i)
        {
            const int frame = i * block;
            graph.render(rendered, frame, block, true, nullptr, i == 0);
            for (int ch = 0; ch < 2; ++ch) result.copyFrom(ch, frame, rendered, ch, 0, block);
        }
    };
    render(before);
    graph.reset();
    graph.mixSettings(trimmed);
    render(after);
    for (int channel = 0; channel < 2; ++channel)
    {
        requireLayout(before.getMagnitude(channel, 0, block * blocks) > .02f, "trim render fixture is silent");
        for (int frame = 0; frame < block * blocks; ++frame)
            requireLayout(std::abs(after.getSample(channel, frame) - factor * before.getSample(channel, frame)) < 2.e-6f,
                          "mixer render lost the common adjustment through an automation curve");
    }
}
}

void checkMixerLevelTrim()
{
    const auto temp = File(String::fromUTF8(std::filesystem::temp_directory_path().u8string().c_str()))
                          .getChildFile("UndercutMixerTrim-" + Uuid().toString());
    const ScopeGuard cleanup { [&] { temp.deleteRecursively(); } };
    Session source;
    source.folder = temp;
    source.name = "Mixer level trim";
    source.bpm = 120;
    source.bars = 1;
    source.master = .92f;
    const auto layout = createLayout(temp);
    requireLayout(layout.wasOk(), "could not prepare the trim fixture: " + layout.getErrorMessage());
    Clip tone;
    tone.name = "Trim fixture";
    tone.file = "Sources/Audio/Trim.wav";
    constexpr int rate = 48000;
    AudioBuffer<float> wave(1, rate * 2);
    for (int i = 0; i < wave.getNumSamples(); ++i)
        wave.setSample(0, i, .26f * float(std::sin(MathConstants<double>::twoPi * 71. * i / rate)));
    auto writer = openWav(temp.getChildFile(tone.file), rate, 1, 32);
    requireLayout(writer && writer->writeFromAudioSampleBuffer(wave, 0, wave.getNumSamples()), "could not write trim audio");
    writer.reset();
    for (const char* name : {"Sub", "Other", "Saw", "Silenced"})
        source.tracks.push_back(makeTrack("audio", name, int(source.tracks.size())));
    auto& sub = source.tracks[0];
    auto& saw = source.tracks[2];
    sub.gain = .4f;
    source.tracks[1].gain = .98f;
    saw.gain = .75f;
    source.tracks[3].gain = 0.f;
    sub.pan = -1.f;
    saw.pan = 1.f;
    sub.clips = {tone};
    tone.id = Uuid().toString();
    saw.clips = {tone};
    sub.automation = {{0., .84f, Interpolation::hold}, {.25, .43f, Interpolation::bezier, .16f, .79f, .17f},
                      {1.1, .97f, Interpolation::linear, 1.f / 3.f, 2.f / 3.f, .78f}};
    saw.automation = {{0., .74f, Interpolation::linear}, {.63, .38f, Interpolation::hold}};
    sub.panAutomation = {{0., 0.f, Interpolation::hold}};
    requireLayout(saveSession(source).wasOk(), "could not save the trim fixture");

    Studio studio(sessionFile(source), temp);
    studio.setSize(1360, 828);
    studio.setVisible(true);
    auto& mixer = panel<Mixer>(studio);
    const int strip = 215;
    requireLayout(mixer.getWidth() >= strip * 4 + 160 && mixer.getHeight() > 100 && mixer.getHeight() < 390,
                  "fixture does not expose all four docked channel strips");
    const auto select = [&](int index, int mods = 0) {
        const juce::Point<int> name(index * strip + strip / 2, 12);
        mixer.mouseDown(mixerMouse(mixer, name, name, mods | ModifierKeys::leftButtonModifier));
        mixer.mouseUp(mixerMouse(mixer, name, name, mods));
    };
    const auto drag = [&](int index, int pixels) {
        const juce::Point<int> start(index * strip + 62, mixer.getHeight() * 2 / 3);
        constexpr int pressed = ModifierKeys::leftButtonModifier | ModifierKeys::shiftModifier;
        mixer.mouseDown(mixerMouse(mixer, start, start, pressed));
        mixer.mouseDrag(mixerMouse(mixer, start.translated(0, pixels / 2), start, pressed));
        mixer.mouseDrag(mixerMouse(mixer, start.translated(0, pixels), start, pressed));
        mixer.mouseUp(mixerMouse(mixer, start.translated(0, pixels), start, 0));
    };
    const auto shortcut = [&](int key, int other = 0) {
        requireLayout(studio.keyPressed(KeyPress(key, ModifierKeys::commandModifier | other, 0)), "missing project shortcut");
    };
    const auto recall = [&] {
        Session saved;
        shortcut('S');
        requireLayout(loadSession(sessionFile(source), saved).wasOk(), "could not reopen the trimmed project");
        for (size_t i = 0; i < source.tracks.size(); ++i)
            requireLayout(saved.tracks[i].automation == source.tracks[i].automation &&
                          saved.tracks[i].panAutomation == source.tracks[i].panAutomation,
                          "the trim changed an authored fader or pan point");
        requireLayout(saved.master == source.master && saved.tracks[3].gain == 0.f, "trim moved Master or unsilenced a fader");
        return saved;
    };
    const auto verifyGains = [&](const Session& saved, double subFactor, double otherFactor, double sawFactor) {
        const auto& tracks = saved.tracks;
        requireLayout(std::abs(tracks[0].gain - source.tracks[0].gain * subFactor) < 2.e-6 &&
                      std::abs(tracks[1].gain - source.tracks[1].gain * otherFactor) < 2.e-6 &&
                      std::abs(tracks[2].gain - source.tracks[2].gain * sawFactor) < 2.e-6,
                      "linked faders did not receive the same dB adjustment or moved an unselected channel");
    };
    select(0);
    select(2, ModifierKeys::commandModifier);
    select(3, ModifierKeys::commandModifier);
    drag(2, 50);
    const auto cut = std::pow(10., -3.25 / 20.);
    const auto trimmed = recall();
    verifyGains(trimmed, cut, 1., cut);
    checkTrimRender(source, trimmed, float(cut));
    shortcut('Z');
    verifyGains(recall(), 1., 1., 1.);
    shortcut('Z', ModifierKeys::shiftModifier);
    verifyGains(recall(), cut, 1., cut);

    // A scripted desktop smoke run may have no system display for the native dialog bounds.
    auto& displays = const_cast<Displays&>(Desktop::getInstance().getDisplays());
    const Rectangle<int> fixtureArea{0, 0, 1600, 1000};
    const bool syntheticDisplay = displays.getPrimaryDisplay() == nullptr;
    if (syntheticDisplay)
        displays.displays.add({true, fixtureArea, fixtureArea, {}, {}, {}, 1., 96., {}});
    const ScopeGuard restoreDisplay { [&] {
        if (syntheticDisplay && displays.displays.size() == 1 && displays.displays[0].totalArea == fixtureArea)
            displays.displays.clear();
    } };
    const juce::Point<int> readout(2 * strip + 167, mixer.getHeight() - 10);
    mixer.mouseDoubleClick(mixerMouse(mixer, readout, readout, ModifierKeys::leftButtonModifier, 2));
    Component::SafePointer<AlertWindow> dialog(dynamic_cast<AlertWindow*>(Component::getCurrentlyModalComponent()));
    const ScopeGuard closeDialog { [&] { if (dialog) { dialog->exitModalState(0); dialog->setVisible(false); } } };
    requireLayout(dialog && dialog->getName() == "Trim 3 channel levels", "linked readout did not open the shared trim");
    auto* amount = dialog->getTextEditor("amount");
    auto* apply = dialog->getButton("Apply trim");
    requireLayout(amount && amount->onTextChange && apply && apply->onClick && !apply->isEnabled(), "initial trim form state");
    amount->setText("+90 dB", false);
    amount->onTextChange();
    requireLayout(!apply->isEnabled(), "trim accepted an amount outside common headroom");
    amount->setText("+2.25 dB", false);
    amount->onTextChange();
    requireLayout(apply->isEnabled(), "trim refused a valid exact dB amount");
    apply->onClick();
    const auto exact = std::pow(10., -1. / 20.);
    verifyGains(recall(), exact, 1., exact);
    shortcut('Z');
    verifyGains(recall(), cut, 1., cut);

    select(2, ModifierKeys::commandModifier);
    requireLayout(mixer.keyPressed(KeyPress(KeyPress::downKey)), "linked keyboard trim was unavailable");
    verifyGains(recall(), cut * exact, 1., cut);

    select(0);
    select(2, ModifierKeys::shiftModifier);
    drag(0, -240);
    const auto sharedCeiling = std::pow(10., 6. / 20.) / double(source.tracks[1].gain);
    verifyGains(recall(), cut * exact * sharedCeiling, sharedCeiling, cut * sharedCeiling);
}

void checkMixerLayout()
{
    const auto temp = File(String::fromUTF8(std::filesystem::temp_directory_path().u8string().c_str()))
                          .getChildFile("UndercutMixer-" + Uuid().toString());
    Session source;
    source.folder = temp;
    source.name = "Mixer layout test";
    auto keys = makeTrack("midi", "Keys", 0);
    keys.inserts = { { "eq", {}, false } };
    keys.postFx = { { "compressor", {}, false } };
    source.tracks.push_back(std::move(keys));
    source.tracks.push_back(makeTrack("group", "Band mix", 1));
    const auto saved = saveSession(source);
    const ScopeGuard cleanup { [&] { temp.deleteRecursively(); } };
    requireLayout(saved.wasOk(), saved.getErrorMessage());

    // Preview mode uses this project and keeps the physical audio device closed.
    Studio studio(sessionFile(source), temp);
    studio.setVisible(true);
    auto& mixer = panel<Mixer>(studio);
    auto& arrangement = panel<Arrangement>(studio);
    auto& output = panel<ChannelOutput>(studio);
    int destination = 0;
    for (int item = 0; item < output.getNumItems(); ++item)
        if (output.getItemText(item) == "Band mix") destination = output.getItemId(item);
    requireLayout(destination > 0 && output.getText() == "Master", "selected channel output choices are incorrect");
    output.setSelectedId(destination, sendNotificationSync);
    requireLayout(output.getText() == "Band mix", "selected output did not reach Studio");
    requireLayout(studio.keyPressed(KeyPress('Z', ModifierKeys::commandModifier, 0)) && output.getText() == "Master",
                  "undo did not restore the main output");
    requireLayout(studio.keyPressed(KeyPress('Z', ModifierKeys::commandModifier | ModifierKeys::shiftModifier, 0))
                  && output.getText() == "Band mix", "redo did not recall the group route");
    for (const auto size : { juce::Point<int>(1360, 828), juce::Point<int>(920, 630) })
    {
        studio.setSize(size.x, size.y);
        for (const char* caption : {"Add track", "Sends", "Add bus", "Automation", "View"})
        {
            ui::Button* found = nullptr;
            for (auto* child : studio.getChildren())
                if (auto* button = dynamic_cast<ui::Button*>(child); button && button->getButtonText() == caption)
                    found = button;
            requireLayout(found && found->isVisible() && found->getWidth() >= found->preferredWidth(), caption);
            const auto measured = ui::buttonCaptionWidth(caption, ui::font(14.3f, true));
            const auto content = ui::iconCaptionLayout(found->getLocalBounds(), measured);
            const int left = content.glyph.getX(), right = found->getWidth() - content.caption.getRight();
            requireLayout(left >= 9 && std::abs(left - right) <= 1 && content.caption.getWidth() >= measured,
                          String(caption) + " needs balanced padding and room for the complete label");
        }
        auto* outputHit = studio.getComponentAt(output.getBounds().getCentre());
        requireLayout(output.isVisible() && output.isEnabled() && (outputHit == &output || output.isParentOf(outputHit)),
                      "selected output control was covered at the supported width");
        const auto dockBounds = mixer.getBounds();
        const auto timelineBounds = arrangement.getBounds();
        auto docked = [&]
        {
            requireLayout(mixer.isVisible() && arrangement.isVisible(), "docked mixer and arrangement must both be visible");
            requireLayout(mixer.getBounds() == dockBounds && arrangement.getBounds() == timelineBounds
                          && mixer.getY() >= arrangement.getBottom() && mixer.getHeight() > 0,
                          "docked mixer no longer occupies the area below the arrangement");
        };
        auto expanded = [&]
        {
            requireLayout(mixer.isVisible() && !arrangement.isVisible(), "expanded mixer did not replace the arrangement");
            requireLayout(mixer.getHeight() > dockBounds.getHeight() && mixer.getY() < dockBounds.getY(),
                          "expanded mixer did not gain workspace height");
        };
        docked();
        clickButton(studio, "Expand");
        expanded();
        clickButton(studio, "Minimize");
        requireLayout(!mixer.isVisible() && arrangement.isVisible()
                      && arrangement.getHeight() > timelineBounds.getHeight(), "Minimize did not reclaim the workspace for the arrangement");
        clickButton(studio, "Show mixer");
        docked();
        clickButton(studio, "Expand");
        expanded();
        clickButton(studio, "Dock mixer");
        docked();
        requireLayout(studio.keyPressed(KeyPress(KeyPress::F3Key)), "F3 was not handled");
        expanded();
        requireLayout(studio.keyPressed(KeyPress(KeyPress::escapeKey)), "Escape was not handled");
        docked();
        clickButton(studio, "Mix");
        expanded();
        requireLayout(studio.keyPressed(KeyPress(KeyPress::F3Key)), "F3 was not handled while expanded");
        docked();
    }
    checkMixerLevelTrim();
}
}
