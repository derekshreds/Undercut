#include "../Plugins/Meridian.h"
#include <cmath>
#include <stdexcept>

namespace studio
{
namespace
{
using namespace juce;
using meridian::Processor;
void requirePad(bool ok, const String &why)
{
    if (!ok)
        throw std::runtime_error(("Meridian editor: " + why).toStdString());
}
template <class T> T *findPart(Component &parent, const String &title)
{
    if (auto *p = dynamic_cast<T *>(&parent); p && parent.getTitle() == title)
        return p;
    for (auto *child : parent.getChildren())
        if (auto *p = findPart<T>(*child, title))
            return p;
    return nullptr;
}
template <class T> T &part(Component &parent, const String &title)
{
    auto *c = findPart<T>(parent, title);
    requirePad(c, "Missing " + title);
    return *c;
}
void hit(Component &ed, Component &c)
{
    auto r = ed.getLocalArea(&c, c.getLocalBounds());
    auto *top = ed.getComponentAt(r.getCentre());
    requirePad(c.isShowing() && ed.getLocalBounds().contains(r) && (top == &c || (top && c.isParentOf(top))),
               "Hidden or covered " + c.getTitle());
}
void press(Component &ed, const String &title)
{
    auto &b = part<Button>(ed, title);
    hit(ed, b);
    requirePad(b.isEnabled() && bool(b.onClick), "Inactive " + title);
    b.onClick();
}
MouseEvent pointer(Component &c, juce::Point<float> at, juce::Point<float> from, int mods, bool moved)
{
    auto time = Time::getCurrentTime();
    return {Desktop::getInstance().getMainMouseSource(),
            at,
            ModifierKeys(mods),
            1,
            0,
            0,
            0,
            0,
            &c,
            &c,
            time,
            from,
            time,
            1,
            moved};
}
void drag(Component &c, juce::Point<float> a, juce::Point<float> b, std::function<void()> beforeRelease = {})
{
    c.mouseDown(pointer(c, a, a, ModifierKeys::leftButtonModifier, false));
    c.mouseDrag(pointer(c, b, a, ModifierKeys::leftButtonModifier, true));
    if (beforeRelease)
        beforeRelease();
    c.mouseUp(pointer(c, b, a, 0, true));
}
void tick()
{
    Thread::sleep(12);
    Timer::callPendingTimersSynchronously();
}
template <class F> void wait(const String &why, F predicate)
{
    double end = Time::getMillisecondCounterHiRes() + 4000.;
    while (!predicate() && Time::getMillisecondCounterHiRes() < end)
        tick();
    requirePad(predicate(), why);
}
std::shared_ptr<const meridian::Sample> tone(String name, float hz)
{
    auto s = std::make_shared<meridian::Sample>();
    s->name = name;
    s->sampleRate = 48000;
    s->pcm.setSize(2, 9600);
    for (int i = 0; i < s->pcm.getNumSamples(); ++i)
    {
        float v = float(std::sin(MathConstants<double>::twoPi * hz * i / 48000.));
        s->pcm.setSample(0, i, .45f * v);
        s->pcm.setSample(1, i, .14f * v);
    }
    return s;
}
float audio(Processor &p, int blocks)
{
    MidiBuffer midi;
    AudioBuffer<float> io(jmax(2, p.getTotalNumOutputChannels()), 128);
    float peak = 0;
    for (int i = 0; i < blocks; ++i)
    {
        io.clear();
        p.processBlock(io, midi);
        peak = jmax(peak, io.getMagnitude(0, 128));
    }
    return peak;
}
void writeAudio(const File &f, AudioFormat &format, const meridian::Sample &sample)
{
    auto stream = std::unique_ptr<OutputStream>(f.createOutputStream().release());
    auto writer = format.createWriterFor(
        stream,
        AudioFormatWriterOptions().withNumChannels(2).withSampleRate(sample.sampleRate).withBitsPerSample(24));
    requirePad(writer && writer->writeFromAudioSampleBuffer(sample.pcm, 0, sample.pcm.getNumSamples()),
               "Local sample fixture");
}
float physical(Processor &p, const String &id)
{
    return *p.state.getRawParameterValue(id);
}
} // namespace
void checkMeridianUi()
{
    using namespace juce;
    using namespace meridian;
    Processor p;
    p.setRateAndBufferSizeDetails(48000, 128);
    p.prepareToPlay(48000, 128);
    auto a = tone("Velvet low", 217.f), b = tone("Glass high A", 409.f), d = tone("Glass high B", 719.f);
    auto kit = *p.snapshot();
    kit.pads[0].name = "Velvet glass";
    kit.pads[0].layers = {{a, 1, 63, 0, -1}, {b, 64, 127, 0, -1}, {d, 64, 127, 0, -1}};
    kit.pads[15].layers.clear();
    requirePad(p.setKit(std::move(kit)).wasOk(), "Controlled round-robin kit");
    PadSettings settings;
    settings.velocity = 0;
    settings.gate = true;
    settings.release = 2;
    p.setPadSettings(0, settings);
    p.setUiSelection(0, 1);
    std::unique_ptr<AudioProcessorEditor> ed(p.createEditor());
    DocumentWindow window("Meridian checks", Colours::black, DocumentWindow::closeButton);
    window.setUsingNativeTitleBar(true);
    window.setContentNonOwned(ed.get(), false);
    window.setVisible(true);
    const auto parameter = [&](const String &field)
    { return p.state.getParameter(padID(0, field))->getName(120); };
    for (auto size : {juce::Point<int>{724, 492}, juce::Point<int>{950, 600}})
    {
        window.setContentComponentSize(size.x, size.y);
        for (auto title :
             {"Pad 01 Velvet glass", "Selected sample layer", "Show velocity and round-robin map",
              "Show MIDI keyboard setup", "Sample trim start", "Sample trim end", "Trim position units",
              "Audition velocity", "Add Meridian sample layers", "Meridian master gain"})
            hit(*ed, part<Component>(*ed, title));
        for (auto field : {"gain", "pan", "tune", "attack", "decay", "sustain", "release", "velocity", "gate",
                           "reverse", "choke", "output"})
            hit(*ed, part<Component>(*ed, parameter(field)));
    }
    auto &pan = part<Slider>(*ed, parameter("pan"));
    pan.setValue(-27.5, sendNotificationSync);
    requirePad(std::abs(physical(p, padID(0, "pan")) + 27.5) < .06, "Pad parameter attachment");
    requirePad(ed->getControlParameterIndex(pan) == p.state.getParameter(padID(0, "pan"))->getParameterIndex(),
               "Host parameter lookup");
    auto &output = part<ComboBox>(*ed, parameter("output"));
    output.setSelectedId(3, sendNotificationSync);
    requirePad(physical(p, padID(0, "output")) == 2, "Pad auxiliary routing");
    output.setSelectedId(1, sendNotificationSync);
    auto &choke = part<ComboBox>(*ed, parameter("choke"));
    choke.setSelectedId(4, sendNotificationSync);
    requirePad(physical(p, padID(0, "choke")) == 3, "Choke group");
    auto &reverse = part<Button>(*ed, parameter("reverse"));
    reverse.setToggleState(true, sendNotificationSync);
    requirePad(physical(p, padID(0, "reverse")) > .5, "Reverse attachment");
    reverse.setToggleState(false, sendNotificationSync);
    auto &velocity = part<Slider>(*ed, "Audition velocity");
    auto &tile = part<Component>(*ed, "Pad 01 Velvet glass");
    auto play = [&](int v)
    {
        velocity.setValue(v, sendNotificationSync);
        auto pt = tile.getLocalBounds().getCentre().toFloat();
        tile.mouseDown(pointer(tile, pt, pt, ModifierKeys::leftButtonModifier, false));
        requirePad(audio(p, 8) > .005f, "Native pad output silent");
        int index = p.meter(0).layer;
        tile.mouseUp(pointer(tile, pt, pt, 0, false));
        audio(p, 9);
        return index;
    };
    requirePad(play(37) == 0, "Soft hit did not choose its layer");
    int one = play(104), two = play(104);
    requirePad(one != two && one >= 1 && two >= 1, "Two matching hard layers did not alternate");
    part<ComboBox>(*ed, "Selected sample layer").setSelectedId(2, sendNotificationSync);
    part<ComboBox>(*ed, "Trim position units").setSelectedId(1, sendNotificationSync);
    auto &f = part<TextEditor>(*ed, "Sample trim start");
    auto &e = part<TextEditor>(*ed, "Sample trim end");
    f.setText("640", false);
    e.setText("7040", false);
    e.onReturnKey();
    auto current = [&]() { return p.snapshot()->pads[0].layers[1]; };
    requirePad(current().startFrame == 640 && current().endFrame == 7040, "Exact sample-frame trim");
    auto &wave = part<Component>(*ed, "Meridian sample waveform");
    auto width = wave.getWidth() - 31.f;
    float x = 22 + width * 640 / 9600.f, y = 8.f;
    auto before = p.revision();
    drag(wave, {x + 5, y}, {22 + width * 1500 / 9600.f, y},
         [&] { requirePad(p.revision() == before, "Waveform drag modified the saved kit before release"); });
    requirePad(current().startFrame > 1400 && current().startFrame < 1600 && p.revision() == before + 1,
               "Drag IN flag did not commit once");
    press(*ed, "Show velocity and round-robin map");
    auto &lo = part<TextEditor>(*ed, "Layer minimum velocity");
    auto &hi = part<TextEditor>(*ed, "Layer maximum velocity");
    lo.setText("80", false);
    hi.setText("119", false);
    hi.onReturnKey();
    requirePad(current().velocityLow == 80 && current().velocityHigh == 119, "Editable velocity interval");
    auto &map = part<Component>(*ed, "Meridian velocity map");
    hit(*ed, map);
    press(*ed, "Show MIDI keyboard setup");
    auto &mode = part<ComboBox>(*ed, "Sampler keyboard mode");
    mode.setSelectedId(2, sendNotificationSync);
    tick();
    auto &src = part<ComboBox>(*ed, "Chromatic source pad");
    src.setSelectedId(1, sendNotificationSync);
    auto &root = part<Slider>(*ed, "Chromatic root note");
    root.setValue(64, sendNotificationSync);
    auto &keys = part<Component>(*ed, "Meridian playable keyboard");
    hit(*ed, keys);
    auto pt = juce::Point<float>(keys.getWidth() * .32f, keys.getHeight() * .86f);
    keys.mouseDown(pointer(keys, pt, pt, ModifierKeys::leftButtonModifier, false));
    requirePad(audio(p, 10) > .001f && p.meter(0).layer >= 0, "Real chromatic keyboard audition");
    keys.mouseUp(pointer(keys, pt, pt, 0, false));
    requirePad(physical(p, "keyboardMode") == 1 && physical(p, "rootNote") == 64 && physical(p, "sourcePad") == 0,
               "Chromatic routing bindings");
    press(*ed, "Show sample waveform");
    auto folder =
        File::getSpecialLocation(File::tempDirectory).getChildFile("Undercut-Meridian-" + Uuid().toString());
    requirePad(folder.createDirectory().wasOk(), "Temporary sample folder");
    ScopeGuard clean{[&] { folder.deleteRecursively(); }};
    WavAudioFormat wav;
    AiffAudioFormat aif;
    auto fileA = folder.getChildFile("Silent glass A.wav"), fileB = folder.getChildFile("Silent glass B.aif");
    writeAudio(fileA, wav, *a);
    writeAudio(fileB, aif, *b);
    auto bytesA = fileA.getSize(), bytesB = fileB.getSize();
    auto &target = part<Component>(*ed, "Pad 16 " + p.snapshot()->pads[15].name);
    auto *drop = dynamic_cast<FileDragAndDropTarget *>(&target);
    requirePad(drop && drop->isInterestedInFileDrag({fileA.getFullPathName(), fileB.getFullPathName()}),
               "Pad file target");
    before = p.revision();
    drop->filesDropped({fileA.getFullPathName(), fileB.getFullPathName()}, 4, 4);
    wait("Async WAV/AIFF batch", [&] { return p.snapshot()->pads[15].layers.size() == 2; });
    requirePad(p.revision() == before + 1 && p.uiPad() == 15 && p.uiLayer() == 1,
               "Batch import publication or selected target");
    requirePad(fileA.getSize() == bytesA && fileB.getSize() == bytesB, "Source files changed during import");
    auto bad = folder.getChildFile("Unreadable.wav");
    bad.replaceWithText("fixture");
    before = p.revision();
    drop->filesDropped({fileA.getFullPathName(), bad.getFullPathName()}, 4, 4);
    wait("Reject invalid sample batch", [&] { return !part<Button>(*ed, "Cancel sample import").isVisible(); });
    requirePad(p.revision() == before && p.snapshot()->pads[15].layers.size() == 2,
               "Partially published failed sample batch");
    MemoryBlock state;
    p.getStateInformation(state);
    Processor revived;
    revived.setStateInformation(state.getData(), int(state.getSize()));
    requirePad(revived.snapshot()->pads[15].layers.size() == 2 &&
                   revived.snapshot()->pads[15].layers[1].sample->pcm.getNumSamples() == b->pcm.getNumSamples() &&
                   physical(revived, "rootNote") == 64,
               "New processor lost embedded layers or MIDI routing");
    window.clearContentComponent();
    ed.reset();
    ed.reset(p.createEditor());
    window.setContentNonOwned(ed.get(), false);
    requirePad(p.uiPad() == 15 && part<ComboBox>(*ed, "Selected sample layer").getSelectedId() == 2,
               "Reopening editor lost local pad or layer selection");
    window.clearContentComponent();
    ed.reset();
}
} // namespace studio
