#include "../Source/UI/Studio.h"
#include "../Source/Engine/Render.h"
#include <climits>
#include <filesystem>
#include <stdexcept>

namespace studio
{
using namespace juce;
void withGeneratedAudioOutput(Engine &,
                              const std::function<void(const std::function<AudioBuffer<float>()> &)> &);
namespace
{
void require(bool ok, const String &text)
{
    if (!ok)
        throw std::runtime_error(("MIDI controller learn: " + text).toStdString());
}
template <class T, class P> T *findControl(Component &root, P pred)
{
    if (auto *w = dynamic_cast<T *>(&root); w && pred(*w))
        return w;
    for (auto *child : root.getChildren())
        if (auto *w = findControl<T>(*child, pred))
            return w;
    return nullptr;
}
void clickButton(Component &root, const String &name)
{
    auto *b = findControl<Button>(root, [&](const auto &widget) { return widget.getButtonText() == name; });
    require(b && b->isEnabled() && b->onClick, "Unavailable button " + name);
    b->onClick();
}
AudioBuffer<float> readWave(const File &file)
{
    WavAudioFormat wav;
    auto stream = file.createInputStream();
    std::unique_ptr<AudioFormatReader> r(stream ? wav.createReaderFor(stream.release(), true) : nullptr);
    require(r && r->lengthInSamples < INT_MAX, "Cannot read the controller performance WAV");
    AudioBuffer<float> audio(2, (int)r->lengthInSamples);
    require(r->read(&audio, 0, audio.getNumSamples(), 0, true, true),
            "Cannot decode the controller performance");
    return audio;
}
} // namespace
void checkMidiLearn(const File &vstFolder)
{
    const auto root = File(String::fromUTF8(std::filesystem::temp_directory_path().u8string().c_str()))
                          .getChildFile("Undercut-cc-" + Uuid().toString());
    ScopeGuard cleanup{[&] { root.deleteRecursively(); }};
    auto run = [&](bool external)
    {
        Session initial;
        initial.folder = root.getChildFile(external ? "VST3" : "Native");
        initial.bpm = 120;
        initial.bars = 2;
        initial.master = 1;
        initial.renderBits = 32;
        require(createLayout(initial.folder).wasOk(), "Cannot create fixture");
        auto t = makeTrack("audio", "Signal", 0);
        t.gain = 1;
        Clip c;
        c.length = 8;
        c.file = "Sources/Audio/Signal.wav";
        t.clips = {c};
        t.inserts = {{"eq"}};
        t.postFx = {{"eq"}};
        auto keys = makeTrack("midi", "Keyboard", 1);
        keys.armed = true;
        initial.tracks = {t, keys};
        {
            auto writer = openWav(initial.folder.getChildFile(c.file), 48000, 1, 24);
            AudioBuffer<float> dc(1, 192000);
            std::fill_n(dc.getWritePointer(0), dc.getNumSamples(), .25f);
            require(writer && writer->writeFromAudioSampleBuffer(dc, 0, dc.getNumSamples()),
                    "Cannot write calibration DC");
        }
        require(saveSession(initial).wasOk(), "Cannot save fixture");
        Studio studio(sessionFile(initial), initial.folder);
        if (external)
        {
            String id;
            for (auto d : studio.engine.scanPlugins(FileSearchPath(vstFolder.getFullPathName()), false))
                if (d.name == "Contour EQ" && File(d.fileOrIdentifier).isAChildOf(vstFolder))
                    id = d.createIdentifierString();
            require(id.isNotEmpty(), "Cannot find the supplied VST3 EQ");
            studio.session.tracks[0].inserts[0].identifier = id;
            require(studio.engine.setSession(studio.session).isEmpty(), "Cannot prepare external fixture");
        }
        withGeneratedAudioOutput(
            studio.engine,
            [&](const auto &block)
            {
                auto step = [&](int n)
                {
                    for (int i = 0; i < n; ++i)
                    {
                        block();
                        studio.captureTouches();
                    }
                };
                auto cc = [&](int ch, int number, int v)
                { studio.engine.sendMidiInput(MidiMessage::controllerEvent(ch, number, v)); };
                auto param = [&](int slot, const String &name)
                {
                    for (auto p : studio.engine.parameters(0, slot))
                        if (p.name == name)
                            return p;
                    throw std::runtime_error("Missing learned parameter");
                };
                auto edit = [&](int slot, ParameterInfo p)
                {
                    auto *ui = findControl<AudioProcessorEditor>(*studio.editor, [](auto &) { return true; });
                    require(ui != nullptr, "No native parameter editor");
                    return ui->processor.getParameters()[p.index];
                };
                auto target = [&]
                {
                    return findControl<ComboBox>(*studio.editor, [](const auto &b)
                                                 { return b.getTitle() == "MIDI controller target"; });
                };
                auto status = [&]
                {
                    return findControl<Label>(*studio.editor,
                                              [](const auto &l) { return l.getTitle() == "MIDI assignment"; })
                        ->getText();
                };
                studio.openEditor(0);
                auto info = param(0, "Output");
                auto *trim = edit(0, info);
                clickButton(*studio.editor, "Learn CC");
                require(status().containsIgnoreCase("plug-in"),
                        "Two-stage learning did not ask for the target");
                trim->beginChangeGesture();
                trim->setValueNotifyingHost(.6f);
                trim->endChangeGesture();
                studio.captureTouches();
                require(status().containsIgnoreCase("MIDI knob"),
                        "Manual editor movement did not identify the target");
                require(studio.engine.beginMidiRecording().isEmpty(),
                        "Cannot check learned-input passthrough");
                cc(4, 74, 4);
                cc(2, 11, 95);
                step(1);
                const auto captured = studio.engine.endMidiPerformance();
                require(captured.controls.size() == 1 && captured.controls[0].channel == 2 &&
                            captured.controls[0].number == 11,
                        "Learn consumed an unrelated message or leaked the assignment message into a clip");
                require(status().contains("Ch 4") && status().contains("CC 74"),
                        "Saved binding is not visible");
                require(std::abs(trim->getValue() - .6f) < .005f, "Learning moved the target");
                cc(4, 74, 17);
                step(1);
                require(std::abs(trim->getValue() - .6f) < .005f, "Remote knob jumped before pickup");
                cc(4, 74, 76);
                cc(4, 74, 100);
                step(1);
                require(std::abs(trim->getValue() - 100 / 127.f) < .006f,
                        "Crossing the pickup point failed to move the target");
                cc(3, 74, 8);
                step(1);
                require(std::abs(trim->getValue() - 100 / 127.f) < .006f,
                        "Another MIDI channel changed this assignment");
                auto duplicate = param(0, "Mid Q");
                target()->setSelectedId(duplicate.index + 1, sendNotificationSync);
                clickButton(*studio.editor, "Learn CC");
                cc(4, 74, 12);
                step(1);
                require(studio.session.tracks[0].inserts[0].midiBindings.size() == 1 &&
                            status().containsIgnoreCase("unavailable"),
                        "Learning a used CC silently stole the other binding");
                studio.closeEditor();
                require(studio.engine.beginMidiRecording().isEmpty(), "Cannot start controller capture");
                cc(4, 74, 100);
                cc(4, 74, 71);
                cc(8, 74, 88);
                step(1);
                auto second = studio.engine.endMidiPerformance();
                require(second.controls.size() == 1 && second.controls[0].channel == 8,
                        "Assigned or unassigned CC got routed twice");
                studio.engine.capturePluginState(studio.session);
                auto &track = studio.session.tracks[0];
                const auto identity = track.inserts[0].instanceId;
                track.postFx.push_back(std::move(track.inserts[0]));
                track.inserts = {{"limiter"}}; // Move the learned EQ behind a real lookahead stage.
                require(saveSession(studio.session).wasOk(), "Cannot save the mapped device move");
                Session reopened;
                require(loadSession(sessionFile(studio.session), reopened).wasOk(),
                        "Cannot reopen controller mapping");
                const int fx = postSlot(1);
                require(reopened.tracks[0].postFx[1].instanceId == identity &&
                            reopened.tracks[0].postFx[1].midiBindings[0].parameterId == info.id,
                        "Mapping did not follow instance+parameter to post-fader");
                studio.session = std::move(reopened);
                require(studio.engine.setSession(studio.session).isEmpty(), "Cannot rebuild recalled graph");
                const int latency = studio.engine.processingLatencySamples();
                require(latency > 0 && latency < 500,
                        "Expected real upstream lookahead for mapped parameter timing");
                auto &restored = studio.session.tracks[0];
                ParameterLane lane;
                lane.instanceId = identity;
                lane.parameterId = info.id;
                lane.parameterName = info.name;
                lane.parameterIndex = info.index;
                lane.initialValue = .6f;
                lane.points = {{0, .6f}, {8, .6f}};
                restored.parameterLanes = {lane};
                studio.engine.setParameterLanes(studio.session);
                studio.lastEdit = studio.session;
                studio.openEditor(fx);
                trim = edit(fx, info);
                require(status().contains("CC 74"), "Reopened editor did not show its assignment");
                cc(4, 74, 3);
                step(1);
                require(std::abs(trim->getValue() - .6f) < .005f, "Graph recreation lost pickup protection");
                for (bool latch : {false, true})
                {
                    studio.engine.seek(latch ? 2. : 0.);
                    auto *mode =
                        findControl<ComboBox>(*studio.editor, [](const auto &choice)
                                              { return choice.getTitle() == "Automation write mode"; });
                    mode->setSelectedId(latch ? 2 : 1, sendNotificationSync);
                    if (!studio.writeArmed)
                        clickButton(*studio.editor, "Write moves");
                    studio.engine.play();
                    const int startFrame = (int)std::llround(studio.engine.position() * 24000.);
                    std::vector<float> live;
                    live.reserve(256 * 84);
                    auto audio = [&](int blocks)
                    {
                        for (int n = 0; n < blocks; ++n)
                        {
                            auto data = block();
                            live.insert(live.end(), data.getReadPointer(0),
                                        data.getReadPointer(0) + data.getNumSamples());
                            studio.captureTouches();
                        }
                    };
                    audio(3);
                    cc(4, 74, 76);
                    audio(2);
                    cc(4, 74, 93);
                    audio(5);
                    cc(4, 74, 113);
                    audio(65);
                    const float expected = latch ? 113 / 127.f : .6f;
                    require(std::abs(trim->getValue() - expected) < .006f,
                            latch ? "Hardware latch returned early"
                                  : "Hardware touch did not release after inactivity");
                    studio.engine.stop();
                    studio.captureTouches();
                    require(restored.parameterLanes.size() == 1 &&
                                restored.parameterLanes[0].points.size() < 23,
                            "Hardware feedback created duplicate lanes or a stream of idle points");
                    juce::String diagnostic = "7-bit automation lost its holds (" +
                                              String(external ? "VST" : "Native") + " / " +
                                              String(latch ? "Latch" : "Touch") + ")";
                    for (const auto &node : restored.parameterLanes[0].points)
                        diagnostic += " " + String(node.beat, 4) + "/" + String(node.value, 4) + "/" +
                                      String((int)node.interpolation);
                    require(std::any_of(restored.parameterLanes[0].points.begin(),
                                        restored.parameterLanes[0].points.end(), [](auto &p)
                                        { return p.interpolation == Interpolation::hold && p.value > .85f; }),
                            diagnostic);
                    auto output =
                        initial.folder.getChildFile(latch ? "Mixdowns/Latch.wav" : "Mixdowns/Touch.wav");
                    require(studio.engine.exportAudio(studio.session, output).isEmpty(),
                            "Could not render the hardware write pass");
                    auto offline = readWave(output);
                    // Compare each delivered sample on the source clock, excluding startup of the lookahead
                    // stage.
                    double peak = 0;
                    size_t peakAt = 0;
                    for (size_t n = (size_t)latency + 128; n < live.size(); ++n)
                    {
                        const double delta = offline.getSample(0, startFrame + (int)n - latency) - live[n];
                        if (std::abs(delta) > peak)
                        {
                            peak = std::abs(delta);
                            peakAt = n;
                        }
                    }
                    require(peak < .002, "Offline hardware write differs from live samples at " +
                                             String((int)peakAt) + ", peak " + String(peak, 7) + " " +
                                             diagnostic);
                    for (int n : {650, 2010, 5200, 17800})
                        require(std::abs(live[(size_t)n] - offline.getSample(0, startFrame + n - latency)) <
                                    .003f,
                                "Rendered controller plateaux do not match live output");
                }
                clickButton(*studio.editor, "Unmap");
                require(restored.postFx[1].midiBindings.empty(),
                        "Unmap did not remove the stable assignment");
                require(studio.engine.beginMidiRecording().isEmpty(), "Cannot check unmap passthrough");
                cc(4, 74, 99);
                step(1);
                auto last = studio.engine.endMidiPerformance();
                require(last.controls.size() == 1 && last.controls[0].number == 74,
                        "Unmapped CC did not return to normal MIDI input");
            });
    };
    run(false);
    if (vstFolder != File{})
        run(true);
}
} // namespace studio
