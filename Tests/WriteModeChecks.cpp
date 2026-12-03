#include "../Source/UI/Studio.h"
#include "../Source/Engine/Render.h"
#include <filesystem>
#include <stdexcept>

namespace studio
{
void withGeneratedMidiOutput(Engine &, const std::function<void(const std::function<void()> &)> &);
namespace
{
using namespace juce;
void expect(bool ok, const String &why)
{
    if (!ok)
        throw std::runtime_error(("Automation write modes: " + why).toStdString());
}
template <typename T, typename Pred> T *widget(Component &root, Pred pred)
{
    if (auto *item = dynamic_cast<T *>(&root); item && pred(*item))
        return item;
    for (auto *child : root.getChildren())
        if (auto *found = widget<T>(*child, pred))
            return found;
    return nullptr;
}
float curve(const ParameterLane &lane, double time)
{
    auto right = std::upper_bound(lane.points.begin(), lane.points.end(), time,
                                  [](double t, const auto &p) { return t < p.beat; });
    Point seed{0, lane.initialValue};
    const auto &left = right == lane.points.begin() ? seed : *(right - 1);
    if (right == lane.points.end() || right->beat <= left.beat)
        return left.value;
    return automation::value(left, right->value, (time - left.beat) / (right->beat - left.beat));
}
void near(float a, float b, const String &what, float tolerance = .004f)
{
    expect(std::abs(a - b) < tolerance, what + " (" + String(a, 5) + " vs " + String(b, 5) + ")");
}
} // namespace

void checkWriteModes(const File &vstFolder)
{
    auto dir = File(String::fromUTF8(std::filesystem::temp_directory_path().u8string().c_str()))
                   .getChildFile("Undercut-write-" + Uuid().toString());
    ScopeGuard cleanup{[&] { dir.deleteRecursively(); }};
    Session setup;
    setup.folder = dir;
    setup.bpm = 120;
    setup.bars = 2;
    setup.master = 1;
    setup.renderBits = 32;
    expect(createLayout(dir).wasOk(), "Could not create fixture");
    auto osc = makeTrack("audio", "Tone", 0);
    osc.gain = 1;
    osc.inserts.push_back({"eq"});
    Clip c;
    c.file = "Sources/Audio/DC.wav";
    c.length = 8;
    osc.clips = {c};
    setup.tracks = {osc};
    const int hz = 48000;
    {
        auto writer = openWav(dir.getChildFile(c.file), hz, 1, 24);
        AudioBuffer<float> dc(1, hz * 4);
        dc.clear();
        std::fill_n(dc.getWritePointer(0), dc.getNumSamples(), .25f);
        expect(writer && writer->writeFromAudioSampleBuffer(dc, 0, dc.getNumSamples()),
               "Could not generate calibration tone");
    }
    expect(saveSession(setup).wasOk(), "Cannot save UI fixture");
    auto run = [&](bool external)
    {
        Studio studio(sessionFile(setup), dir);
        if (external)
        {
            String id;
            for (const auto &description :
                 studio.engine.scanPlugins(FileSearchPath(vstFolder.getFullPathName()), false))
                if (description.name == "Contour EQ" &&
                    File(description.fileOrIdentifier).isAChildOf(vstFolder))
                    id = description.createIdentifierString();
            expect(id.isNotEmpty(), "Supplied Contour EQ VST3 is missing");
            studio.session.tracks[0].inserts[0].identifier = id;
            expect(studio.engine.setSession(studio.session).isEmpty(), "Could not prepare external EQ");
        }
        auto descriptor = [&](String name)
        {
            for (const auto &p : studio.engine.parameters(0, 0))
                if (p.name == name)
                    return p;
            throw std::runtime_error(("Missing EQ parameter " + name).toStdString());
        };
        auto trim = descriptor("Output"), frequency = descriptor("Low frequency");
        auto &track = studio.session.tracks[0];
        for (const auto &info : {trim, frequency})
        {
            ParameterLane lane;
            lane.instanceId = track.inserts[0].instanceId;
            lane.parameterId = info.id;
            lane.parameterIndex = info.index;
            lane.parameterName = info.name;
            lane.initialValue = .36f;
            lane.points = {
                {0, .35f, Interpolation::bezier, .83f, .17f}, {4, .78f, Interpolation::hold}, {6, .49f}};
            track.parameterLanes.push_back(std::move(lane));
        }
        studio.engine.setParameterLanes(studio.session);
        studio.lastEdit = studio.session;
        const auto original = track.parameterLanes;
        withGeneratedMidiOutput(
            studio.engine,
            [&](const auto &block)
            {
                auto open = [&](bool latch)
                {
                    studio.openEditor(0);
                    expect(studio.editor != nullptr, "Normal device editor did not open");
                    auto *choice = widget<ComboBox>(*studio.editor, [](const auto &box)
                                                    { return box.getTitle() == "Automation write mode"; });
                    auto *arm = widget<Button>(*studio.editor, [](const auto &b)
                                               { return b.getButtonText() == "Write moves"; });
                    expect(choice && arm && arm->onClick, "Write toolbar is missing");
                    choice->setSelectedId(latch ? 2 : 1, sendNotificationSync);
                    arm->onClick();
                    auto *ui =
                        widget<AudioProcessorEditor>(*studio.editor, [](const auto &) { return true; });
                    expect(ui != nullptr, "Missing processor editor");
                    return ui->processor.getParameters();
                };
                auto params = open(true);
                auto *gain = params[trim.index];
                auto *freq = params[frequency.index];
                studio.engine.seek(.5);
                studio.engine.play();
                auto advance = [&](int blocks)
                {
                    for (int i = 0; i < blocks; ++i)
                    {
                        block();
                        studio.captureTouches();
                    }
                };
                advance(12);
                double punchIn = studio.engine.position();
                gain->beginChangeGesture();
                gain->setValueNotifyingHost(.8f);
                gain->endChangeGesture();
                for (int i = 0; i < 20; ++i)
                    block(); // No UI timer has drained the gesture yet.
                near(gain->getValue(), .8f, "Background read overtook the released latch before the UI poll");
                studio.captureTouches();
                freq->beginChangeGesture();
                freq->setValueNotifyingHost(.22f);
                freq->endChangeGesture();
                advance(18);
                const auto second = freq->getValue();
                near(second, .22f, "Second control failed to latch", .006f);
                advance(26);
                near(gain->getValue(), .8f, "Moving another parameter released the first latch");
                near(freq->getValue(), second, "Second latch drifted");
                Engine::MasterSamples live;
                expect(studio.engine.readMasterSamples(live), "Missing live audio");
                const float amplitude = .25f * Decibels::decibelsToGain(6.f);
                near(live.mono.back(), amplitude, "Live output did not follow the latched trim", .002f);
                const double heldAt = studio.engine.position() - .02;
                expect(track.parameterLanes[0].points.size() < 12 &&
                           track.parameterLanes[1].points.size() < 12,
                       "Holding two controls generated a point on every UI tick");
                studio.session.tracks[0].name = "Concurrent track rename";
                studio.checkpoint();
                const size_t depth = studio.undoStack.size();
                studio.engine.stop();
                studio.captureTouches();
                expect(studio.undoStack.size() == depth + 1,
                       "The two-control latch did not form one undo step");
                const double punchOut = studio.engine.position();
                for (double at : {.05, punchIn - .02, punchOut + .02, 3.8, 4.5, 6.3})
                    near(curve(track.parameterLanes[0], at), curve(original[0], at),
                         "Punch changed untouched cubic/hold data", .00005f);
                near(curve(track.parameterLanes[0], heldAt), .8f, "Saved lane lost latch plateau");
                auto wav = dir.getChildFile(external ? "Mixdowns/External.wav" : "Mixdowns/Native.wav");
                expect(studio.engine.exportAudio(studio.session, wav).isEmpty(),
                       "Cannot render written automation");
                WavAudioFormat format;
                std::unique_ptr<AudioFormatReader> reader(
                    format.createReaderFor(wav.createInputStream().release(), true));
                AudioBuffer<float> sample(2, 1);
                expect(reader && reader->read(&sample, 0, 1, std::llround(heldAt * 24000), true, true),
                       "Could not read held section");
                near(sample.getSample(0, 0), amplitude,
                     "Offline rendering differs from the latched live signal", .002f);
                studio.undo();
                expect(studio.session.tracks[0].name == "Concurrent track rename",
                       "Undo of a write pass reverted an unrelated edit");
                const auto &undone = studio.session.tracks[0].parameterLanes;
                expect(undone.size() == 2 && undone[0].points == original[0].points &&
                           undone[1].points == original[1].points,
                       "Undo did not restore both original curves");
                // Rebind after the normal undo operation rebuilds the editor and graph.
                params = open(false);
                gain = params[trim.index];
                studio.engine.seek(.7);
                studio.engine.play();
                advance(5);
                const double touchIn = studio.engine.position();
                gain->beginChangeGesture();
                gain->setValueNotifyingHost(.19f);
                advance(14);
                near(gain->getValue(), .19f, "Touch did not pass the physical gesture through");
                gain->endChangeGesture();
                advance(1);
                double returned = studio.engine.position();
                near(gain->getValue(), curve(original[0], returned - .001),
                     "Touch failed to resume Read after release", .008f);
                auto &written = studio.session.tracks[0].parameterLanes[0];
                near(curve(written, touchIn + .04), .19f, "Touch punch failed to record the held section");
                near(curve(written, returned + .12), curve(original[0], returned + .12),
                     "Touch release altered the future shape", .00005f);
                studio.engine.stop();
                studio.captureTouches();
                auto *choice = widget<ComboBox>(*studio.editor, [](const auto &b)
                                                { return b.getTitle() == "Automation write mode"; });
                choice->setSelectedId(2, sendNotificationSync);
                studio.engine.seek(.2);
                studio.engine.play();
                gain->beginChangeGesture();
                gain->setValueNotifyingHost(.88f);
                gain->endChangeGesture();
                advance(4);
                studio.engine.seek(3.1);
                advance(1);
                near(gain->getValue(), curve(original[0], 3.1),
                     "Seeking forward carried a latch to a different phrase", .008f);
                near(curve(studio.session.tracks[0].parameterLanes[0], 1.8), curve(original[0], 1.8),
                     "Seek blanketed automation between sections", .00005f);
                studio.engine.stop();
                studio.captureTouches();
                studio.session.loopStart = 2;
                studio.session.loopEnd = 2.25;
                studio.session.loopEnabled = true;
                studio.engine.setRanges(studio.session);
                studio.engine.seek(2.12);
                studio.engine.play();
                gain->beginChangeGesture();
                gain->setValueNotifyingHost(.12f);
                gain->endChangeGesture();
                advance(16);
                near(gain->getValue(), curve(original[0], studio.engine.position()),
                     "Loop wrap failed to release latch", .012f);
                gain->beginChangeGesture();
                gain->setValueNotifyingHost(.91f);
                gain->endChangeGesture();
                advance(2);
                auto *disarm = widget<Button>(*studio.editor,
                                              [](const auto &b) { return b.getButtonText() == "Writing"; });
                disarm->onClick();
                advance(2);
                expect(!studio.writeArmed && gain->getValue() < .85f,
                       "Disarming left the processor in Latch");
                studio.closeEditor();
                studio.engine.stop();
                if (!external)
                {
                    auto &instrument = studio.session.tracks[0];
                    instrument.type = "midi";
                    instrument.instrument = "synth";
                    instrument.clips.clear();
                    expect(studio.engine.setSession(studio.session).isEmpty(),
                           "Could not load the discrete write fixture");
                    studio.openEditor(-1);
                    auto *arm = widget<Button>(*studio.editor, [](const auto &b)
                                               { return b.getButtonText() == "Write moves"; });
                    arm->onClick();
                    auto *ui =
                        widget<AudioProcessorEditor>(*studio.editor, [](const auto &) { return true; });
                    auto list = studio.engine.parameters(0, -1);
                    auto sw = std::find_if(list.begin(), list.end(),
                                           [](const auto &p) { return p.id == "bandlimit"; });
                    expect(sw != list.end() && sw->discrete, "Boolean parameter descriptor was not discrete");
                    auto *value = ui->processor.getParameters()[sw->index];
                    value->beginChangeGesture();
                    value->setValueNotifyingHost(0.f);
                    value->endChangeGesture();
                    studio.captureTouches();
                    const auto &lane = studio.session.tracks[0].parameterLanes.back();
                    expect(lane.discrete && !lane.points.empty() &&
                               lane.points[0].interpolation == Interpolation::hold,
                           "New switch automation defaulted to a ramp");
                }
            });
    };
    run(false);
    if (vstFolder != File{})
        run(true);
}
void checkWriteModes()
{
    checkWriteModes(juce::File{});
}
} // namespace studio
