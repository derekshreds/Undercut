#include "../Source/Engine/Engine.h"
#include "../Source/Model/AutomationCurve.h"
#include "../Source/Model/SectionAutomation.h"
#include "../Source/UI/AutomationEnvelope.h"
#include <juce_audio_formats/juce_audio_formats.h>
#include <filesystem>
#include <stdexcept>

namespace studio
{
namespace
{
using namespace juce;
void require(bool ok, const String &why)
{
    if (!ok)
        throw std::runtime_error(("Automation curve: " + why).toStdString());
}
void done(Result r)
{
    require(r.wasOk(), r.getErrorMessage());
}
void done(const String &r)
{
    require(r.isEmpty(), r);
}
void near(double a, double b, double eps, const String &what)
{
    require(std::abs(a - b) <= eps, what + " expected " + String(b, 8) + " actual " + String(a, 8));
}
constexpr int rate = 48000, spb = 24000;
struct Project
{
    File folder = File(String::fromUTF8(std::filesystem::temp_directory_path().u8string().c_str()))
                      .getChildFile("Undercut-curves-" + Uuid().toString());
    Project()
    {
        done(createLayout(folder));
    }
    ~Project()
    {
        folder.deleteRecursively();
    }
};
AudioBuffer<float> bounce(Engine &e, const Session &s, int stem, bool loop = false)
{
    auto f = s.folder.getChildFile("Mixdowns").getNonexistentChildFile("test", ".wav");
    done(e.exportAudio(s, f, stem, loop));
    WavAudioFormat wav;
    std::unique_ptr<AudioFormatReader> reader(wav.createReaderFor(f.createInputStream().release(), true));
    require(reader && reader->usesFloatingPointData, "floating-point bounce missing");
    AudioBuffer<float> b(2, int(reader->lengthInSamples));
    require(reader->read(&b, 0, b.getNumSamples(), 0, true, true), "cannot read bounce");
    return b;
}
std::vector<Point> shape()
{
    return {{0., .2f, Interpolation::bezier, 0.f, 1.f},
            {1., 1.f, Interpolation::hold},
            {1.5, .4f, Interpolation::bezier, 1.f, 1.f},
            {2.5, .8f}};
}
double reference(double beat)
{
    if (beat < 1.)
        return .2 + .8 * beat * beat * (3. - 2. * beat);
    if (beat < 1.5)
        return 1.;
    if (beat < 2.5)
        return .4 + .4 * (1. - std::pow(1. - (beat - 1.5), 3.));
    return .8;
}
void curveDelivery(const File &vstFolder)
{
    Project project;
    Session s;
    s.folder = project.folder;
    s.bpm = 120;
    s.bars = 1;
    s.renderBits = 32;
    s.master = 1;
    Track t = makeTrack("audio", "Calibrated source", 0);
    t.gain = 1;
    Clip clip;
    clip.file = "Sources/Audio/Constant.wav";
    clip.beat = 0;
    clip.length = 4;
    t.clips.push_back(clip);
    AudioBuffer<float> constant(2, spb * 4);
    for (int c = 0; c < 2; ++c)
        std::fill_n(constant.getWritePointer(c), constant.getNumSamples(), .2f);
    std::unique_ptr<OutputStream> os = s.folder.getChildFile(clip.file).createOutputStream();
    auto writer = WavAudioFormat().createWriterFor(
        os, AudioFormatWriterOptions()
                .withNumChannels(2)
                .withSampleRate(rate)
                .withBitsPerSample(32)
                .withSampleFormat(AudioFormatWriterOptions::SampleFormat::floatingPoint));
    require(writer && writer->writeFromAudioSampleBuffer(constant, 0, constant.getNumSamples()),
            "calibration source");
    writer.reset();
    t.automation = shape();
    s.tracks.push_back(t);
    Engine e;
    auto verify = [&](const AudioBuffer<float> &b, int origin, int channel = 0) {
        for (int i = 0; i < b.getNumSamples(); ++i)
        {
            const double expected = .2 * reference(double(i + origin) / spb);
            if (std::abs(b.getSample(channel, i) - expected) > 3.e-6)
                near(b.getSample(channel, i), expected, 3.e-6, "render sample " + String(i + origin));
        }
    };
    auto volume = bounce(e, s, 0);
    verify(volume, 0);
    auto bus = makeTrack("return", "Parallel return", 1);
    bus.gain = 1;
    s.tracks[0].automation.clear();
    s.tracks[0].sends.push_back({bus.id, 0.f, false, true, shape()});
    s.tracks.push_back(bus);
    verify(bounce(e, s, 1), 0, 1);
    s.tracks[0].inserts.push_back({"eq"});
    ParameterLane lane;
    lane.initialValue = .6f;
    lane.instanceId = s.tracks[0].inserts[0].instanceId;
    lane.parameterId = "trim";
    lane.parameterName = "Output";
    lane.deviceName = "Contour EQ";
    lane.points = shape();
    s.tracks[0].parameterLanes.push_back(lane);
    done(saveSession(s));
    Session recalled;
    done(loadSession(sessionFile(s), recalled));
    require(recalled.tracks[0].parameterLanes[0].points == shape() &&
                recalled.tracks[0].sends[0].automation == shape(),
            "serialized handles or hold did not survive");
    recalled.tracks[0].inserts.insert(recalled.tracks[0].inserts.begin(), PluginSlot{"limiter"});
    auto gain = bounce(e, recalled, 0);
    for (int i = 0; i < gain.getNumSamples(); i += 32)
    {
        auto db = std::round((-18. + 30. * reference(double(i) / spb)) * 10.) * .1;
        near(gain.getSample(0, i), .2 * Decibels::decibelsToGain(db), .0007, "plugin trim at " + String(i));
    }
    // Compare the exact curved prefix before a tail-hold to the independently (fully) rendered song.
    recalled.loopStart = .18;
    recalled.loopEnd = .69;
    recalled.exportTailSeconds = .16;
    auto cropped = bounce(e, recalled, -1, true);
    recalled.exportTailSeconds = 0;
    auto whole = bounce(e, recalled, -1);
    const int start = roundToInt(.18 * spb), count = roundToInt(.69 * spb) - start;
    require(cropped.getNumSamples() == count + 7680, "tail length");
    for (int i = 0; i < count; ++i)
        near(cropped.getSample(0, i), whole.getSample(0, start + i), 2.e-6,
             "curved prefix changed at " + String(i));
    if (vstFolder != File{})
    {
        const auto bundles = vstFolder.findChildFiles(File::findFilesAndDirectories, true, "Contour EQ.vst3");
        require(!bundles.isEmpty(), "Missing external EQ.");
        auto found = e.scanPlugins(FileSearchPath(bundles[0].getParentDirectory().getFullPathName()), false);
        String identifier;
        for (const auto &item : found)
            if (item.name == "Contour EQ" && File(item.fileOrIdentifier).isAChildOf(vstFolder))
                identifier = item.createIdentifierString();
        require(identifier.isNotEmpty(), "Cannot discover external EQ");
        recalled.tracks[0].inserts[1].identifier = identifier;
        done(e.setSession(recalled));
        auto &automationLane = recalled.tracks[0].parameterLanes[0];
        bool bound = false;
        for (const auto &item : e.parameters(0, 1))
            if (item.name == "Output")
            {
                automationLane.parameterId = item.id;
                automationLane.parameterIndex = item.index;
                bound = true;
                break;
            }
        require(bound, "External trim unavailable");
        const auto external = bounce(e, recalled, 0);
        double difference = 0;
        for (int j = 0; j < gain.getNumSamples(); ++j)
            difference =
                std::max(difference, std::abs(double(gain.getSample(0, j)) - external.getSample(0, j)));
        near(difference, 0., .00012, "Hosted versus native curved trim through compensated insert");
    }
}
MouseEvent mouse(Component &c, juce::Point<float> p, juce::Point<float> start, int flags, bool moved = false)
{
    auto now = Time::getCurrentTime();
    return {Desktop::getInstance().getMainMouseSource(),
            p,
            ModifierKeys(flags),
            1,
            0,
            0,
            0,
            0,
            &c,
            &c,
            now,
            start,
            now,
            1,
            moved};
}
void editCurves()
{
    Session s;
    s.tracks.push_back(makeTrack("audio", "Voice", 0));
    s.snapGrid = 0;
    auto &v = s.tracks[0].automation;
    v = {{0, .25f}, {4, 1.f}};
    Arrangement arrangement(s);
    AutomationEnvelope env(s, arrangement);
    env.setSize(720, 140);
    env.setTimeline(140, 710, 110., 0., 6.);
    env.setTarget(0, {});
    int commits = 0;
    arrangement.onMixChange = [&] { ++commits; };
    auto *shapes = dynamic_cast<ComboBox *>(env.findChildWithID("curveShape"));
    require(shapes, "No curve shape chooser");
    auto pos = [](double beat, double value) {
        return juce::Point<float>(float(140 + beat * 110.), float(131. - 91. * value / 1.25));
    };
    const int left = ModifierKeys::leftButtonModifier;
    auto p = pos(0., .25);
    env.mouseDown(mouse(env, p, p, left));
    env.mouseUp(mouse(env, p, p, 0));
    shapes->setSelectedId(5, sendNotificationSync);
    require(v[0].interpolation == Interpolation::bezier && v[0].handle1 == 0 && v[0].handle2 == 1 &&
                commits == 1,
            "S-curve UI edit");
    p = pos(4. / 3., .25);
    auto to = pos(4. / 3., .6);
    env.mouseDown(mouse(env, p, p, left));
    env.mouseDrag(mouse(env, to, p, left, true));
    env.mouseUp(mouse(env, to, p, 0, true));
    require(v.size() == 2 && v[0].handle1 > .38 && v[0].handle1 < .55 && commits == 2,
            "dragging tangent changed points or failed to commit");
    shapes->setSelectedId(2, sendNotificationSync);
    require(v[0].interpolation == Interpolation::hold, "step selection");
}
void mirrorPanRange()
{
    auto original = makeTrack("audio", "Pins", 0);
    original.pan = -.23f;
    original.panAutomation = {{.62, .14f, Interpolation::bezier, -.45f, 1.39f},
                              {2.7, .77f, Interpolation::hold, 0.f, 1.f, .65f},
                              {3.6, .21f, Interpolation::bezier, .12f, .79f},
                              {5.2, .70f, Interpolation::linear},
                              {6.1, .57f}};
    const Range<double> loop{1.22, 4.91};
    auto mirrored = original;
    done(sectionAutomation::mirrorPan(mirrored, loop));
    require(mirrored.pan == original.pan, "The static pan changed");
    auto compare = [&](const Track& edit, bool flip) {
        auto at = [&](double beat) {
            const auto expected = automation::panAt(original, beat);
            near(automation::panAt(edit, beat), flip && loop.contains(beat) ? -expected : expected, 3.e-6,
                 "Pan mirror at " + String(beat, 7));
        };
        for (int i = 0; i < 1800; ++i)
            at(double(i) / 216.);
        for (double beat : {loop.getStart(), 2.7, 3.6, loop.getEnd()})
            at(beat);
    };
    compare(mirrored, true);
    done(sectionAutomation::mirrorPan(mirrored, loop));
    compare(mirrored, false);

    auto constant = makeTrack("audio", "Static", 0);
    require(sectionAutomation::mirrorPan(constant, loop).failed() && constant.panAutomation.empty(),
            "Mirroring a centered track changed its envelope");
    constant.pan = .4f;
    done(sectionAutomation::mirrorPan(constant, {0., 2.}));
    near(automation::panAt(constant, 0.), -.4, 1.e-7, "Static pan at the loop head");
    near(automation::panAt(constant, 2.), .4, 1.e-7, "Static pan at the loop end");
}
} // namespace
void checkAutomationCurves(const juce::File &vstFolder)
{
    const Point initial{1., .12f, Interpolation::bezier, .93f, .21f};
    const Point end{7., .82f};
    for (double t : {.001, .15, .5, .87, .999})
    {
        auto a = initial;
        auto b = automation::split(a, end, 1. + 6. * t);
        for (int i = 0; i <= 100; ++i)
        {
            const double x = i / 100.;
            const double actual = x <= t ? automation::value(a, b.value, x / t)
                                         : automation::value(b, end.value, (x - t) / (1. - t));
            near(actual, automation::value(initial, end.value, x), 2.e-7, "subdivision");
        }
    }
    curveDelivery(vstFolder);
    editCurves();
    mirrorPanRange();
}
} // namespace studio
