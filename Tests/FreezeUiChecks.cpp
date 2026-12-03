#include "../Source/UI/Arrangement.h"
#include "../Source/UI/AutomationEnvelope.h"
#include "../Source/UI/Mixer.h"
#include "../Source/UI/Rack.h"
#include "../Source/UI/TimelineRuler.h"
#include <filesystem>
#include <juce_audio_formats/juce_audio_formats.h>
#include <stdexcept>

namespace studio
{
namespace
{
using namespace juce;
void requireUI(bool pass, const String &message)
{
    if (!pass)
        throw std::runtime_error(("Freeze UI: " + message).toStdString());
}
template <typename T> T *child(Component &c, const String &name = {})
{
    if (auto *p = dynamic_cast<T *>(&c); p && (name.isEmpty() || p->getTitle() == name || p->getName() == name))
        return p;
    for (auto *k : c.getChildren())
        if (auto *p = child<T>(*k, name))
            return p;
    return nullptr;
}
template <typename T> T &control(Component &c, const String &name)
{
    auto *p = child<T>(c, name);
    requireUI(p, "Missing " + name);
    return *p;
}
std::function<void()> findAction(const PopupMenu &m, const String &name)
{
    PopupMenu::MenuItemIterator it(m, true);
    while (it.next())
        if (it.getItem().text == name)
            return it.getItem().action;
    return {};
}
MouseEvent mouse(Component &c, float x, float y, float downX, int modifiers, bool moved = false)
{
    auto now = Time::getCurrentTime();
    return {Desktop::getInstance().getMainMouseSource(),
            {x, y},
            ModifierKeys(modifiers),
            1,
            0,
            0,
            0,
            0,
            &c,
            &c,
            now,
            {downX, y},
            now,
            1,
            moved};
}
void tap(Component &c, int x, int y)
{
    c.mouseDown(mouse(c, float(x), float(y), float(x), ModifierKeys::leftButtonModifier));
    c.mouseUp(mouse(c, float(x), float(y), float(x), 0));
}
void sourceWave(File file, int rate, int frames)
{
    requireUI(file.getParentDirectory().createDirectory().wasOk(), "Cannot create print directory");
    std::unique_ptr<OutputStream> out = file.createOutputStream();
    auto w = WavAudioFormat().createWriterFor(
        out, AudioFormatWriterOptions()
                 .withSampleRate(rate)
                 .withNumChannels(2)
                 .withBitsPerSample(32)
                 .withSampleFormat(AudioFormatWriterOptions::SampleFormat::floatingPoint));
    AudioBuffer<float> audio(2, frames);
    audio.clear();
    for (int i = rate / 2; i < rate * 3 / 2; ++i)
    {
        const float phase = float(MathConstants<double>::twoPi * 250. * i / rate);
        audio.setSample(0, i, .82f * std::sin(phase));
        audio.setSample(1, i, .52f * std::cos(phase));
    }
    requireUI(w && w->writeFromAudioSampleBuffer(audio, 0, frames), "Cannot write print");
}
ParameterLane parameterLane(const PluginSlot &fx, const String &device)
{
    ParameterLane l;
    l.instanceId = fx.instanceId;
    l.parameterId = "gain";
    l.parameterName = "Gain";
    l.deviceName = device;
    l.points = {{0, .55f}, {8, .4f}};
    return l;
}
} // namespace
void checkFreezeUi()
{
    using namespace juce;
    const File root = File(String::fromUTF8(std::filesystem::temp_directory_path().u8string().c_str()))
                          .getChildFile("Undercut-freeze-view-" + Uuid().toString());
    ScopeGuard cleanup{[&] { root.deleteRecursively(); }};
    Session s;
    s.folder = root;
    s.bpm = 120;
    s.bars = 8;
    s.master = 1.f;
    requireUI(createLayout(root).wasOk(), "Temporary layout");
    auto t = makeTrack("midi", "Reed line", 0);
    t.instrument = "synth";
    t.rowHeight = 96;
    Clip c;
    c.name = "Evening phrase";
    c.beat = 0;
    c.length = 8;
    c.notes = {{61, .25, .5, .75f}};
    t.clips = {c};
    t.inserts = {{"eq"}, {"compressor"}};
    t.postFx = {{"limiter"}};
    t.parameterLanes = {parameterLane(t.inserts[0], "Contour EQ"),
                        parameterLane(t.inserts[1], "Press Compressor")};
    s.tracks = {t, makeTrack("audio", "Return cue", 1)};
    TrackFreeze print;
    auto state = freeze::makeState(s, 0, 1, 48000, 24000, 96000, print);
    requireUI(state.wasOk(), state.getErrorMessage());
    sourceWave(root.getChildFile(print.mainFile), 48000, 96000);
    sourceWave(root.getChildFile(print.keyFile), 48000, 96000);
    auto sealed = freeze::sealMedia(root, print);
    requireUI(sealed.wasOk(), sealed.getErrorMessage());
    s.tracks[0].freeze = print;
    // Verify checked menu actions track identities across reorder and reject a replaced device prefix.
    Component anchor;
    Session menuSession = s;
    menuSession.tracks[0].freeze.reset();
    int invoked = -1, depth = -1, actionCount = 0;
    FreezeAction last = FreezeAction::cancel;
    FreezeCommand send = [&](int track, int n, FreezeAction a) {
        invoked = track;
        depth = n;
        last = a;
        ++actionCount;
    };
    PopupMenu initial;
    freezeui::Progress idle;
    freezeui::menuItems(initial, anchor, menuSession, 0, idle, send);
    auto instrument = findAction(initial, "Freeze instrument");
    requireUI(bool(instrument), "No source-only choice");
    auto first = findAction(initial, "1.  Contour EQ");
    requireUI(bool(first), "No stage freeze choice");
    std::swap(menuSession.tracks[0], menuSession.tracks[1]);
    first();
    requireUI(invoked == 1 && depth == 1 && last == FreezeAction::freeze,
              "Stage popup addressed the wrong reordered channel");
    menuSession.tracks[1].inserts[0].instanceId = Uuid().toString();
    first();
    requireUI(actionCount == 1, "Old menu froze a replaced processor");
    instrument();
    requireUI(invoked == 1 && depth == 0, "Instrument-only choice did not use zero prefix");
    PopupMenu active;
    freezeui::menuItems(active, anchor, s, 0, idle, send);
    for (auto text : {"Thaw original track", "Refresh frozen audio", "Add print as muted audio track",
                      "Show freeze files", "Previous freeze prints..."})
        requireUI(bool(findAction(active, text)), String("Missing frozen action ") + text);
    findAction(active, "Add print as muted audio track")();
    requireUI(last == FreezeAction::keepAudio, "Wrong retained audio action");
    freezeui::Progress work;
    work.set(s, 0, .42);
    PopupMenu busy;
    freezeui::menuItems(busy, anchor, s, 0, work, send);
    auto cancel = findAction(busy, "Cancel freeze");
    requireUI(cancel && !findAction(busy, "Thaw original track"), "Stale busy menu");
    cancel();
    requireUI(last == FreezeAction::cancel, "Cancel not connected");

    Engine engine;
    Arrangement arrange(s);
    Mixer mixer(s, engine);
    Rack rack(s, engine);
    arrange.onFreeze = send;
    mixer.onFreeze = send;
    rack.onFreeze = send;
    arrange.setSize(960, 460);
    arrange.setConductorVisible(false);
    arrange.setPixelsPerBeat(64);
    arrange.refresh();
    arrange.selectTrack(0);
    auto &canvas = *control<Button>(arrange, "Show conductor lane").getParentComponent();
    const int header = jlimit(158, 178, roundToInt(canvas.getWidth() * .165));
    const int y = TimelineRuler::height + 32;
    canvas.mouseDown(
        mouse(canvas, float(header + 128), float(y), float(header + 128), ModifierKeys::leftButtonModifier));
    canvas.mouseDrag(mouse(canvas, float(header + 192), float(y), float(header + 128),
                           ModifierKeys::leftButtonModifier, true));
    canvas.mouseUp(mouse(canvas, float(header + 192), float(y), float(header + 128), 0, true));
    canvas.keyPressed(KeyPress(KeyPress::deleteKey));
    canvas.keyPressed(KeyPress('D', ModifierKeys::commandModifier, 0));
    requireUI(s.tracks[0].clips.size() == 1 && s.tracks[0].clips[0].beat == 0 &&
                  s.tracks[0].clips[0].length == 8,
              "Frozen source clips were editable");
    arrange.setFreezeProgress(0, .42);
    auto &preparing = control<Button>(arrange, "Cancel freeze of Reed line");
    requireUI(preparing.getButtonText() == "42%", "Missing freeze progress");
    arrange.setFreezeProgress(-1, 0);
    requireUI(control<Button>(arrange, "Manage freeze for Reed line").getButtonText() == "Frozen",
              "Missing active freeze state");
    // The tone occupies source seconds 0.5..1.5, starting at project second 0.5. It belongs at beats 2..4.
    auto ink = [&](const Image &image, int x0) {
        int pixels = 0;
        for (int x = x0; x < x0 + 12; ++x)
            for (int py = TimelineRuler::height + 24; py < TimelineRuler::height + 38; ++py)
            {
                auto v = image.getPixelAt(x, py);
                if (v.getBlue() > 145 && v.getGreen() > 140 && int(v.getBlue()) - v.getRed() > 12)
                    ++pixels;
            }
        return pixels;
    };
    bool correct = false;
    const double limit = Time::getMillisecondCounterHiRes() + 3500;
    while (!correct && Time::getMillisecondCounterHiRes() < limit)
    {
        auto img = arrange.createComponentSnapshot(arrange.getLocalBounds(), true);
        correct = ink(img, header + int(3. * arrange.pixelsPerBeat())) > 45 &&
                  ink(img, header + int(1.25 * arrange.pixelsPerBeat())) < 8;
        if (!correct)
        {
            Thread::sleep(20);
            Timer::callPendingTimersSynchronously();
        }
    }
    requireUI(correct, "Timeline did not draw the real frozen waveform at the stored sample offset");
    arrange.setAutomationVisible(true);
    arrange.setAutomationTarget(0, s.tracks[0].parameterLanes[0].id);
    auto &envelope = control<AutomationEnvelope>(arrange, "Automation envelope");
    auto &read = control<Button>(envelope, "Automation read");
    requireUI(!read.isEnabled(), "Frozen automation read toggle remained writable");
    const auto n = s.tracks[0].parameterLanes[0].points.size();
    tap(envelope, header + 123, envelope.getHeight() - 12);
    requireUI(s.tracks[0].parameterLanes[0].points.size() == n, "Frozen automation curve accepted a point");
    arrange.setAutomationTarget(0, s.tracks[0].parameterLanes[1].id);
    requireUI(read.isEnabled(), "A live suffix lost its automation control");
    tap(envelope, header + 123, envelope.getHeight() - 12);
    requireUI(s.tracks[0].parameterLanes[1].points.size() == 3, "Live suffix envelope did not accept a point");

    rack.setSize(270, 820);
    rack.setTrack(0);
    int opened = 999;
    rack.onOpen = [&](int slot) { opened = slot; };
    auto &printed = control<Button>(rack, "Frozen device Contour EQ");
    requireUI(printed.isVisible(), "Baked card invisible");
    requireUI(!control<Button>(printed, "Automate Contour EQ").isVisible(),
              "Frozen device exposed editable automation");
    auto &suffix = control<Button>(rack, "Open Press Compressor");
    suffix.onClick();
    requireUI(opened == 1, "Live pre-fader editor inaccessible");
    auto &post = control<Button>(rack, "Open Beacon Limiter");
    post.onClick();
    requireUI(opened == postSlot(0), "Post-fader editor inaccessible");
    mixer.setSize(960, 620);
    mixer.setSelection(0);
    int mixChanges = 0;
    mixer.onMix = [&] { ++mixChanges; };
    const float gain = s.tracks[0].gain;
    requireUI(mixer.keyPressed(KeyPress(KeyPress::downKey)) && s.tracks[0].gain < gain && mixChanges == 1,
              "Frozen channel fader locked");
    s.tracks[0].freeze.reset();
    rack.setTrack(0);
    arrange.refresh();
    requireUI(child<Button>(rack, "Open Contour EQ") != nullptr, "Thaw did not restore the insert card");
    PopupMenu history;
    freezeui::menuItems(history, anchor, s, 0, idle, send);
    requireUI(bool(findAction(history, "Previous freeze prints...")),
              "Retained history inaccessible after thaw");
}
} // namespace studio
