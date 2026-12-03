#include "../Source/UI/ConductorLane.h"
#include "../Source/UI/MeterGrid.h"
#include "../Source/UI/Studio.h"
#include <filesystem>
#include <stdexcept>
namespace studio
{
namespace
{
using namespace juce;
void checkUI(bool result, const String &reason)
{
    if (!result)
        throw std::runtime_error(("Conductor UI: " + reason).toStdString());
}
template <class T> T *child(Component &c, const String &title = {})
{
    if (auto *p = dynamic_cast<T *>(&c); p && (title.isEmpty() || p->getTitle() == title))
        return p;
    for (auto *ch : c.getChildren())
        if (auto *p = child<T>(*ch, title))
            return p;
    return nullptr;
}
template <class T> T &control(Component &c, const String &title)
{
    auto *p = child<T>(c, title);
    checkUI(p != nullptr, "Missing " + title);
    return *p;
}
void button(Component &c, const String &name)
{
    auto &b = control<Button>(c, name);
    checkUI(b.isEnabled() && b.isVisible() && bool(b.onClick), name + " disabled");
    b.onClick();
}
struct Form
{
    Component::SafePointer<CallOutBox> box;
    Form()
    {
        box = dynamic_cast<CallOutBox *>(Component::getCurrentlyModalComponent());
        checkUI(box != nullptr, "No native conductor inspector");
    }
    ~Form()
    {
        if (box)
        {
            box->exitModalState(0);
            box->setVisible(false);
        }
    }
    void text(const String &name, const String &val)
    {
        control<TextEditor>(*box, name).setText(val, false);
    }
    void choose(const String &name, int id)
    {
        control<ComboBox>(*box, name).setSelectedId(id, dontSendNotification);
    }
    void apply()
    {
        button(*box, "Apply conductor event");
    }
};
} // namespace
void checkConductorUi()
{
    using namespace juce;
    File root = File(String::fromUTF8(std::filesystem::temp_directory_path().u8string().c_str()))
                    .getChildFile("Undercut-conductor-ui-" + Uuid().toString());
    ScopeGuard clean{[&] { root.deleteRecursively(); }};
    Session base;
    base.name = "Conductor check";
    base.folder = root;
    base.bpm = 96;
    base.bars = 8;
    checkUI(createLayout(root).wasOk(), "Cannot create fixture");
    auto audio = makeTrack("audio", "Locked dialogue", 0);
    Clip clip;
    clip.name = "Line";
    clip.file = "Sources/Audio/Line.wav";
    clip.beat = 4;
    clip.length = 2;
    clip.timeLocked = true;
    audio.clips.push_back(clip);
    std::unique_ptr<OutputStream> output = root.getChildFile(clip.file).createOutputStream();
    auto writer = WavAudioFormat().createWriterFor(
        output, AudioFormatWriterOptions().withSampleRate(48000).withNumChannels(1).withBitsPerSample(16));
    AudioBuffer<float> buf(1, 48000);
    buf.clear();
    checkUI(writer && writer->writeFromAudioSampleBuffer(buf, 0, 48000), "Cannot write fixture");
    writer.reset();
    base.tracks.push_back(audio);
    checkUI(saveSession(base).wasOk(), "Save fixture");
    Studio studio(sessionFile(base), root);
    studio.setSize(1120, 740);
    studio.setVisible(true);
    auto *arrange = child<Arrangement>(studio);
    checkUI(arrange, "No arrangement");
    button(studio, "Show conductor lane");
    auto &lane = control<ConductorLane>(studio, "Conductor lane");
    checkUI(lane.isVisible(), "Header did not reveal lane");
    auto saved = [&]() {
        studio.keyPressed(KeyPress('S', ModifierKeys::commandModifier, 0));
        Session r;
        auto result = loadSession(sessionFile(base), r);
        checkUI(result.wasOk(), result.getErrorMessage());
        return r;
    };
    button(lane, "Add tempo event");
    {
        Form f;
        f.text("Tempo musical position", "3.1.000");
        f.text("Tempo BPM", "144");
        f.choose("Tempo transition", 1);
        f.apply();
    }
    control<ComboBox>(lane, "Conductor events").setSelectedId(1, sendNotificationSync);
    button(lane, "Edit conductor event");
    {
        Form f;
        f.choose("Tempo transition", 2);
        f.apply();
    }
    auto ramp = saved();
    checkUI(ramp.tempos.size() == 2 && ramp.tempos[0].beat == 0 && ramp.tempos[0].rampToNext &&
                ramp.tempos[1].beat == 8 && ramp.tempos[1].bpm == 144,
            "Wrong ramp or endpoint");
    auto &locked = ramp.tracks[0].clips[0];
    ConductorMap timing(ramp);
    checkUI(locked.timeLocked && std::abs(timing.beatToSeconds(locked.beat) - 2.5) < 1.e-8 &&
                std::abs(timing.beatToSeconds(locked.beat + locked.length) - 3.75) < 1.e-8,
            "Locked audio shifted on tempo edit");
    button(lane, "Add time signature event");
    {
        Form f;
        f.text("Meter start bar", "4");
        f.choose("Meter numerator", 7);
        f.choose("Meter denominator", 8);
        f.apply();
    }
    button(lane, "Add time signature event");
    {
        Form f;
        f.text("Meter start bar", "7");
        f.choose("Meter numerator", 3);
        f.choose("Meter denominator", 4);
        f.text("Preceding bar length in quarter notes", "1.5");
        f.apply();
    }
    auto meter = saved();
    ConductorMap m(meter);
    checkUI(meter.meters.size() == 2 && m.meterAt(12).denominator == 8 && m.barStart(4) == 15.5 &&
                m.barStart(6) == 20.5 && timeline::musicalPosition(16.5, m) == "5.3.000",
            "Meter/pickup not applied at named bars");
    button(lane, "Remove conductor event");
    checkUI(saved().meters.size() == 1, "Remove meter failed");
    studio.keyPressed(KeyPress('Z', ModifierKeys::commandModifier, 0));
    checkUI(saved().meters.size() == 2, "Removing a meter took more than one undo step");
    studio.keyPressed(KeyPress('Z', ModifierKeys::commandModifier | ModifierKeys::shiftModifier, 0));
    checkUI(saved().meters.size() == 1, "Redo did not restore removal");
    studio.keyPressed(KeyPress('Z', ModifierKeys::commandModifier, 0));
    arrange->onSeek(16.5);
    auto &clock = control<TransportClock>(studio, "Position in bars and beats");
    clock.onClick();
    checkUI(clock.getDescription() == timeline::elapsed(16.5, m), "Elapsed transport clock ignored tempo ramp");
    clock.onClick();
    checkUI(clock.getDescription() == "005.03" &&
                control<Button>(studio, "Edit current time signature").getButtonText() == "7/8",
            "Musical transport readout ignored meter: " + clock.getDescription() + " / " +
                control<Button>(studio, "Edit current time signature").getButtonText());
    Session again = saved();
    checkUI(again.meters.size() == 2 && again.tempos[0].rampToNext, "Roundtrip lost conductor");
    for (auto size : {juce::Point<int>{920, 630}, juce::Point<int>{1360, 828}})
    {
        studio.setSize(size.x, size.y);
        for (auto *b : std::initializer_list<Component *>{&control<Button>(studio, "Show conductor lane"),
                                                          &control<Button>(lane, "Add tempo event"),
                                                          &control<Button>(lane, "Add time signature event"),
                                                          &control<Button>(lane, "Edit conductor event")})
        {
            auto *hit = studio.getComponentAt(studio.getLocalPoint(b, b->getLocalBounds().getCentre()));
            checkUI(hit == b || b->isParentOf(hit), "Covered conductor control");
        }
    }
    std::vector<double> bars, pulses;
    meterGrid::pulses(m, 12., 20.5, 120.,
                      [&](double b, int, int sub, double, double) { (sub == 0 ? bars : pulses).push_back(b); });
    checkUI(bars == std::vector<double>({12., 15.5, 19., 20.5}) &&
                std::find(pulses.begin(), pulses.end(), 16.5) != pulses.end(),
            "Ruler pulse/boundary grid mismatch");
}
} // namespace studio
