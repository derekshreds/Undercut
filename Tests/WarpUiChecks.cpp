#include "../Source/Engine/Engine.h"
#include "../Source/Model/Comp.h"
#include "../Source/Model/Elastic.h"
#include "../Source/Model/Timeline.h"
#include "../Source/UI/Arrangement.h"
#include "../Source/UI/BeatWaveform.h"
#include "../Source/UI/TimelineRuler.h"
#include "../Source/UI/WarpWindow.h"
#include <filesystem>
#include <juce_audio_formats/juce_audio_formats.h>
#include <stdexcept>

namespace studio
{
void withGeneratedAudioOutput(Engine &,
                              const std::function<void(const std::function<juce::AudioBuffer<float>()> &)> &);
namespace
{
using namespace juce;
void verifyWarp(bool ok, const String &message)
{
    if (!ok)
        throw std::runtime_error(("Elastic UI: " + message).toStdString());
}
template <class T> T *findWarp(Component &c, const String &name)
{
    if (auto *p = dynamic_cast<T *>(&c); p && (name.isEmpty() || p->getTitle() == name || p->getName() == name))
        return p;
    for (auto *ch : c.getChildren())
        if (auto *p = findWarp<T>(*ch, name))
            return p;
    return nullptr;
}
template <class T> T &control(Component &c, const String &name)
{
    auto *p = findWarp<T>(c, name);
    verifyWarp(p != nullptr, "Missing " + name);
    return *p;
}
void push(Component &c, const String &name)
{
    auto &b = control<Button>(c, name);
    verifyWarp(b.isEnabled() && b.isShowing() && bool(b.onClick), "Cannot press " + name);
    if (b.getClickingTogglesState())
        b.setToggleState(!b.getToggleState(), dontSendNotification);
    b.onClick();
}
void waitFor(const String &stage, const std::function<bool()> &done)
{
    const auto end = Time::getMillisecondCounterHiRes() + 12000.;
    while (!done() && Time::getMillisecondCounterHiRes() < end)
    {
        Thread::sleep(5);
        Timer::callPendingTimersSynchronously();
    }
    verifyWarp(done(), "Timed out " + stage);
}
MouseEvent evt(Component &c, juce::Point<float> p, juce::Point<float> origin, int mods, int count, bool dragged)
{
    const auto now = Time::getCurrentTime();
    return {Desktop::getInstance().getMainMouseSource(),
            p,
            ModifierKeys(mods),
            1.f,
            0,
            0,
            0,
            0,
            &c,
            &c,
            now,
            origin,
            now,
            count,
            dragged};
}
void gesture(Component &c, juce::Point<float> a, juce::Point<float> z, int mods = 0, int clicks = 1)
{
    const int held = mods | ModifierKeys::leftButtonModifier;
    c.mouseDown(evt(c, a, a, held, clicks, false));
    if (clicks == 2)
        c.mouseDoubleClick(evt(c, a, a, held, clicks, false));
    if (z != a)
        c.mouseDrag(evt(c, z, a, held, clicks, true));
    c.mouseUp(evt(c, z, a, mods, clicks, z != a));
}
void clickAt(Component &c, juce::Point<float> p, int mods = 0, int clicks = 1)
{
    gesture(c, p, p, mods, clicks);
}
juce::Point<float> lanePos(Component &c, double unit)
{
    return {float(8. + unit * (c.getWidth() - 16)), float(c.getHeight() * .62)};
}
void shot(Component &c, const File &path)
{
    auto im = c.createComponentSnapshot(c.getLocalBounds(), true, 1.5f);
    auto o = path.createOutputStream();
    verifyWarp(o && o->setPosition(0) && o->truncate().wasOk() && PNGImageFormat().writeImageToStream(im, *o),
               "Snapshot failed");
}
Session takeFixture(const File &folder)
{
    Session s;
    s.folder = folder;
    s.name = "Shallow water";
    s.bpm = 120.;
    s.bars = 4;
    s.snapGrid = .25;
    s.master = 1;
    verifyWarp(createLayout(folder).wasOk(), "Could not make disposable project");
    auto t = makeTrack("audio", "Marimba room", 0);
    t.gain = 1;
    t.colour = Colour(0xff66cab9);
    Clip c;
    c.name = "Hand-played mallets";
    c.file = "Sources/Recordings/Room.wav";
    c.length = 8.;
    c.beat = 4.;
    constexpr int rate = 48000;
    for (int take = 0; take < 2; ++take)
    {
        const auto file = folder.getChildFile(take ? "Sources/Generations/Glass.wav" : c.file);
        std::unique_ptr<OutputStream> out = file.createOutputStream();
        auto w = WavAudioFormat().createWriterFor(
            out, AudioFormatWriterOptions().withSampleRate(rate).withNumChannels(2).withBitsPerSample(24));
        AudioBuffer<float> audio(2, 4 * rate);
        audio.clear();
        int hit = 0;
        for (double sec : {.024, .469, 1.045, 1.578, 2.048, 2.552, 3.094, 3.522})
        {
            int pos = roundToInt(rate * sec), n = jmin(rate / 3, audio.getNumSamples() - pos);
            for (int i = 0; i < n; ++i)
            {
                double time = double(i) / rate;
                double hz = (take ? 246. : 163.) * std::exp2((hit % 4) / 12.);
                double env = std::min(1., i / 35.) * std::exp(-time * (10 + hit % 3 * 3)) *
                             std::min(1., (n - i - 1) / 144.);
                float a = float(.64 * env *
                                (.82 * std::sin(MathConstants<double>::twoPi * hz * time) +
                                 .18 * std::sin(MathConstants<double>::twoPi * hz * 2.7 * time)));
                audio.setSample(0, pos + i, a);
                audio.setSample(
                    1, pos + i,
                    float(.78 * a + .06 * env * std::sin(MathConstants<double>::twoPi * hz * 1.012 * time)));
            }
            ++hit;
        }
        verifyWarp(w && w->writeFromAudioSampleBuffer(audio, 0, audio.getNumSamples()),
                   "Cannot write two takes");
    }
    String alt;
    verifyWarp(
        comp::addTake(c, "Glass", "Sources/Generations/Glass.wav", 0, 0, 4., ConductorMap(s), &alt).wasOk(),
        "Register comp");
    verifyWarp(comp::selectRange(c, alt, 4., 7., ConductorMap(s)).wasOk(), "Select comp phrase");
    t.clips = {c};
    s.tracks = {t};
    return s;
}
void checkWarpedEnvelope()
{
    // A half-second pulse is anchored to local beat 2. The unwarped location would be beat 1.
    Session fixture;
    fixture.bpm = 120.;
    ConductorMap map(fixture);
    Clip c;
    c.file = "Sources/Audio/Pulse.wav";
    c.length = 4.;
    verifyWarp(elastic::enable(c, map).wasOk() && elastic::insertMarker(c, 2., .5).wasOk(),
               "Set visual test anchor");
    AudioFormatManager formats;
    AudioThumbnailCache cache(1);
    AudioThumbnail thumb(16, formats, cache);
    AudioBuffer<float> pulse(1, 96000);
    pulse.clear();
    for (int i = 24000; i < 25920; ++i)
        pulse.setSample(0, i, (i % 16) < 8 ? .85f : -.85f);
    thumb.reset(1, 48000., 96000);
    thumb.addBlock(0, pulse, 0, pulse.getNumSamples());
    Image image(Image::ARGB, 400, 60, true);
    {
        // End the context before reading pixels: on Windows a Direct2D image receives the drawing only then.
        Graphics g(image);
        g.setColour(Colours::white);
        drawClipWaveform(g, thumb, image.getBounds(), 0, 1.f, map, c, 0., [](int x) { return x / 100.; });
    }
    auto raised = [&](int start) {
        int count = 0;
        for (int x = start; x < start + 9; ++x)
            for (int y = 0; y < 21; ++y)
                if (image.getPixelAt(x, y).getAlpha() > 64)
                    ++count;
        return count;
    };
    verifyWarp(raised(199) > 40 && raised(98) == 0, "Warped waveform was drawn at the old source position");
}
void checkArrangement(Session s)
{
    Arrangement a(s);
    a.setSize(960, 420);
    a.setVisible(true);
    a.selectTrack(0);
    a.setConductorVisible(false);
    a.setPixelsPerBeat(48);
    auto &header = control<Button>(a, "Show conductor lane");
    auto &cv = *header.getParentComponent();
    const int indent = jlimit(158, 178, roundToInt(cv.getWidth() * .165)), y = TimelineRuler::height + 18;
    const float scale = a.pixelsPerBeat();
    auto pos = [&](double beat) { return juce::Point<float>(float(indent + beat * scale), float(y)); };
    int opened = 0, commits = 0;
    Clip staged;
    const auto original = s.tracks[0].clips[0];
    a.onEditWarp = [&] { ++opened; };
    clickAt(cv, pos(6.), ModifierKeys::shiftModifier, 2);
    verifyWarp(opened == 1, "Shift-double-click did not open the selected audio clip");
    a.onStretchClip = [&](int t, int c, const Clip &previous, const Clip &proposal) {
        verifyWarp(t == 0 && c == 0 && previous.id == original.id &&
                       s.tracks[0].clips[0].length == original.length,
                   "Stretch changed the underlying clip before asynchronous commit");
        staged = proposal;
        ++commits;
    };
    gesture(cv, pos(12.) - juce::Point<float>(2, 0), pos(14.) - juce::Point<float>(2, 0),
            ModifierKeys::commandModifier);
    verifyWarp(commits == 1 && staged.elastic.enabled && std::abs(staged.length - 10.) < 1e-7,
               "Cmd/Ctrl-right-edge stretch did not preserve the full source while changing duration");
    verifyWarp(std::abs(elastic::sourceAt(staged, 10., ConductorMap(s)) - 4.) < 1e-8,
               "Stretch changed source endpoint");
    s.tracks[0].clips[0] = staged;
    a.onStretchClip = [&](int t, int index, const Clip &before, const Clip &after) {
        verifyWarp(t == 0 && index == 0 && s.tracks[0].clips[0].beat == before.beat &&
                       s.tracks[0].clips[0].length == before.length,
                   "Elastic drag published before preparation");
        staged = after;
        ++commits;
    };
    a.refresh();
    gesture(cv, pos(14.) - juce::Point<float>(2, 0), pos(13.) - juce::Point<float>(2, 0));
    verifyWarp(commits == 2 && std::abs(staged.length - 9.) < 1.e-8 &&
                   staged.elastic.markers.back().beat == 10.,
               "Ordinary trim of warped audio did not stage a cropped view");
    s.tempos = {{0., 120, true}, {6., 88, false}};
    auto pitched = original;
    verifyWarp(elastic::setPitch(pitched, 4., ConductorMap(s)).wasOk(), "Pitch-only fixture");
    s.tracks[0].clips[0] = pitched;
    a.refresh();
    gesture(cv, pos(7.), pos(10.));
    verifyWarp(commits == 3 && std::abs(staged.beat - 7.) < 1.e-8 && staged.length == pitched.length &&
                   staged.elastic.pitchSemitones == 4. && !staged.elastic.enabled,
               "Ordinary pitch-only move across a tempo ramp did not use the staging path");
    s.tracks[0].clips[0] = original;
    a.refresh();
    gesture(cv, pos(7.), pos(8.));
    verifyWarp(commits == 3 && std::abs(s.tracks[0].clips[0].beat - 5.) < 1.e-8,
               "Ordinary raw audio stopped using its normal move path");
}
} // namespace

void exerciseWarpUi(const juce::File &captures)
{
    using namespace juce;
    auto folder = File(String::fromUTF8(std::filesystem::temp_directory_path().u8string().c_str()))
                      .getChildFile("Undercut-elastic-ui-" + Uuid().toString());
    ScopeGuard clean{[&] { folder.deleteRecursively(); }};
    auto s = takeFixture(folder);
    checkWarpedEnvelope();
    checkArrangement(s);
    const ConductorMap map(s);
    const auto original = s.tracks.front().clips.front();
    Engine device;
    {
        auto cropped = s;
        auto &clip = cropped.tracks.front().clips.front();
        clip.length = 4.;
        Clip applied;
        WarpWindow slipDesk(cropped, 0, 0, device.devices(), {}, [&](const Clip &, const Clip &edit) {
            applied = edit;
            return Result::ok();
        });
        slipDesk.setContentComponentSize(650, 415);
        auto &panel = *slipDesk.getContentComponent();
        auto &value = control<TextEditor>(panel, "Source slip in milliseconds");
        auto &apply = control<Button>(panel, "Apply warp edit");
        value.setText("-30", false);
        push(panel, "Slip source window");
        verifyWarp(!apply.isEnabled(), "Source slip moved before the beginning of the take stack");
        value.setText("+25 ms", false);
        push(panel, "Slip source window");
        verifyWarp(apply.isEnabled(), "Valid slip did not stage an edit");
        push(panel, "Undo draft warp edit");
        verifyWarp(!apply.isEnabled(), "Undo did not restore the original source window");
        push(panel, "Redo draft warp edit");
        push(panel, "Apply warp edit");
        verifyWarp(applied.beat == clip.beat && applied.length == clip.length && applied.id == clip.id &&
                       applied.takes.back().id == clip.takes.back().id &&
                       std::abs(applied.offset - clip.offset - .025) < 1.e-8,
                   "Source slip commit moved the clip or edited its take stack");
    }
    withGeneratedAudioOutput(device, [&](const auto &block) {
        int commits = 0, renders = 0, begins = 0, aborts = 0;
        Clip requested, accepted;
        Engine offline;
        auto render = [&](const Clip &c, const File &file, const std::function<void(String)> &done) {
            ++renders;
            requested = c;
            auto print = s;
            print.tracks[0].clips = {c};
            print.master = 1;
            print.songStart = c.beat;
            print.songEnd = c.beat + c.length;
            print.renderRate = 48000;
            print.renderBits = 32;
            print.exportTailSeconds = 0.;
            auto error = offline.exportAudio(print, file, 0);
            if (error.isEmpty())
            {
                std::unique_ptr<AudioFormatReader> wave(
                    WavAudioFormat().createReaderFor(file.createInputStream().release(), true));
                const auto expected =
                    map.beatToFrame(c.beat + c.length, 48000) - map.beatToFrame(c.beat, 48000);
                verifyWarp(wave && wave->lengthInSamples == expected,
                           "Rendered audition duration disagreed with draft timing");
            }
            done(error);
        };
        WarpWindow desk(
            s, 0, 0, device.devices(), render,
            [&](const Clip &base, const Clip &edit) {
                verifyWarp(base.id == original.id, "Stale owner ID");
                accepted = edit;
                ++commits;
                return Result::ok();
            },
            [&] {
                ++begins;
                return true;
            });
        auto &p = *desk.getContentComponent();
        desk.setContentComponentSize(950, 568);
        auto &source = control<Component>(p, "Source waveform");
        auto &grid = control<Component>(p, "Warped beat waveform");
        auto &anchorTime = control<TextEditor>(p, "Warp marker source seconds");
        auto &anchorBeat = control<TextEditor>(p, "Warp marker musical position");
        auto &follow = control<Button>(p, "Follow project tempo");
        auto &accept = control<Button>(p, "Apply warp edit");
        int quantize = 0;
        desk.setQuantizeAction([&] { ++quantize; });
        push(p, "Quantize audio timing");
        verifyWarp(quantize == 1 && !accept.isEnabled(), "Unexpected empty/quantize state");
        waitFor("detecting real attacks", [&] {
            return control<Button>(p, "Snap source to transients").getDescription().getIntValue() > 0;
        });
        auto &magnification = control<ComboBox>(p, "Warp waveform magnification");
        magnification.setSelectedId(2, sendNotificationSync);
        verifyWarp(!accept.isEnabled(), "Visual magnification created a project edit");
        push(p, "Follow project tempo");
        verifyWarp(follow.getToggleState() && !control<Button>(p, "Quantize audio timing").isEnabled(),
                   "Tempo follow proposal");
        clickAt(source, lanePos(source, 1.066 / 4.), 0, 2);
        const double detected = anchorTime.getText().getDoubleValue();
        verifyWarp(std::abs(detected - 1.045) < .009,
                   "Source handle missed independently known attack, got " + String(detected, 5));
        verifyWarp(anchorBeat.getText() == timeline::musicalPosition(6., map),
                   "New anchor did not snap to the project's quarter grid");
        gesture(grid, lanePos(grid, 2. / 8.), lanePos(grid, 3.41 / 8.));
        verifyWarp(anchorBeat.getText() == timeline::musicalPosition(7.5, map) &&
                       std::abs(anchorTime.getText().getDoubleValue() - detected) < 1e-7,
                   "Beat move/snap changed source time");
        push(p, "Undo draft warp edit");
        clickAt(grid, lanePos(grid, 2. / 8.));
        verifyWarp(anchorBeat.getText() == timeline::musicalPosition(6., map),
                   "A single undo did not reverse the drag");
        push(p, "Redo draft warp edit");
        clickAt(grid, lanePos(grid, 3.5 / 8.));
        gesture(source, lanePos(source, detected / 4.), lanePos(source, 1.382 / 4.), ModifierKeys::altModifier);
        verifyWarp(std::abs(anchorTime.getText().getDoubleValue() - 1.382) < .001,
                   "Free source drag was snapped");
        anchorTime.setText("1.4875", false);
        anchorBeat.setText(timeline::musicalPosition(7.125, map), false);
        push(p, "Set exact warp marker");
        verifyWarp(std::abs(anchorTime.getText().getDoubleValue() - 1.4875) < 1.e-6 &&
                       anchorBeat.getText() == timeline::musicalPosition(7.125, map),
                   "Exact anchor entry");
        auto &transpose = control<Slider>(p, "Clip transpose in semitones");
        transpose.setValue(3.5, sendNotificationSync);
        auto &length = control<TextEditor>(p, "Fit clip duration or source tempo");
        auto &units = control<ComboBox>(p, "Warp fit units");
        units.setSelectedId(2, sendNotificationSync);
        length.setText("150", false);
        push(p, "Fit source to musical length");
        units.setSelectedId(1, sendNotificationSync);
        verifyWarp(std::abs(length.getText().getDoubleValue() - 10.) < 1.e-6,
                   "Fit source tempo did not calculate ten quarter notes");
        push(p, "Zoom in on warp");
        push(p, "Fit whole clip");
        // Two independent additional anchors also produce easily visible source/beat correspondence.
        clickAt(grid, lanePos(grid, .54), ModifierKeys::altModifier, 2);
        auto n = anchorTime.getText().getDoubleValue();
        verifyWarp(n > 1.6 && n < 2.6, "Second marker not visible");
        anchorBeat.setText(timeline::musicalPosition(10.25, map), false);
        push(p, "Set exact warp marker");
        clickAt(grid, lanePos(grid, .80), ModifierKeys::altModifier, 2);
        anchorBeat.setText(timeline::musicalPosition(11.5, map), false);
        push(p, "Set exact warp marker");
        clickAt(grid, lanePos(grid, .625));
        if (captures != File{})
        {
            captures.createDirectory();
            shot(p, captures.getChildFile("warp-desktop.png"));
        }
        desk.setContentComponentSize(650, 415);
        for (auto name : {"Apply warp edit", "Add warp marker", "Set exact warp marker",
                          "Fit source to musical length", "Follow project tempo"})
        {
            auto &b = control<Button>(p, name);
            verifyWarp(b.isShowing() && b.getHeight() >= 20 && b.getWidth() >= 24 &&
                           p.getComponentAt(b.getBounds().getCentre()) == &b,
                       "Compact target " + String(name));
        }
        // The compact editor must support the same real graph hit/drag path.
        gesture(grid, lanePos(grid, .625), lanePos(grid, .60), ModifierKeys::altModifier);
        verifyWarp(anchorBeat.getText() == timeline::musicalPosition(10., map),
                   "Compact target drag did not move its marker");
        if (captures != File{})
            shot(p, captures.getChildFile("warp-compact.png"));
        push(p, "Remove warp marker");
        push(p, "Undo draft warp edit");
        verifyWarp(!s.tracks[0].clips[0].elastic.enabled && commits == 0, "Draft edit changed the session");
        clickAt(source, lanePos(source, .01));
        push(p, "Audition elastic clip");
        float peak = 0;
        waitFor("auditioning the actual local print", [&] {
            for (int i = 0; i < 8; ++i)
            {
                auto b = block();
                peak = jmax(peak, b.getMagnitude(0, 0, b.getNumSamples()));
            }
            return peak > .01f;
        });
        verifyWarp(begins > 0 && renders == 1 && requested.elastic.enabled &&
                       std::abs(requested.elastic.pitchSemitones - 3.5) < .00001 &&
                       std::abs(requested.length - 10.) < 1.e-7,
                   "Preview draft: begins " + String(begins) + ", renders " + String(renders) + ", warp " +
                       String(int(requested.elastic.enabled)) + ", pitch " +
                       String(requested.elastic.pitchSemitones, 9) + ", beats " + String(requested.length, 9));
        // Run the generated output until EOF to avoid waiting for a physical device callback.
        waitFor("ending edited audition", [&] {
            for (int i = 0; i < 24; ++i)
                block();
            return control<Button>(p, "Audition elastic clip").getButtonText() == "Audition";
        });
        waitFor("real rendered destination waveform",
                [&] { return grid.getDescription().startsWith("Rendered audio"); });
        if (captures != File{})
        {
            desk.setContentComponentSize(950, 568);
            shot(p, captures.getChildFile("warp-rendered-desktop.png"));
            desk.setContentComponentSize(650, 415);
            shot(p, captures.getChildFile("warp-rendered-compact.png"));
        }
        clickAt(grid, lanePos(grid, .60));
        auto priorSeconds = anchorTime.getText().getDoubleValue();
        anchorTime.setText(String(priorSeconds + .01, 6), false);
        push(p, "Set exact warp marker");
        verifyWarp(grid.getDescription().startsWith("Mapped envelope"),
                   "Moving an anchor retained the preceding audio print");
        push(p, "Undo draft warp edit");
        push(p, "Audition elastic clip");
        waitFor("new rendered destination after anchor undo", [&] {
            for (int i = 0; i < 8; ++i)
                block();
            return grid.getDescription().startsWith("Rendered audio");
        });
        waitFor("ending refreshed audition", [&] {
            for (int i = 0; i < 24; ++i)
                block();
            return control<Button>(p, "Audition elastic clip").getButtonText() == "Audition";
        });
        transpose.setValue(4., sendNotificationSync);
        verifyWarp(grid.getDescription().startsWith("Mapped envelope"),
                   "Pitch edit retained a stale rendered waveform");
        push(p, "Undo draft warp edit");
        verifyWarp(std::abs(transpose.getValue() - 3.5) < .00001 &&
                       grid.getDescription().startsWith("Mapped envelope"),
                   "Undo presented obsolete audio as current");
        auto &version = control<ComboBox>(p, "Audition version");
        version.setSelectedId(2, sendNotificationSync);
        clickAt(source, lanePos(source, .02));
        push(p, "Audition elastic clip");
        verifyWarp(renders == 3 && !requested.elastic.enabled && std::abs(requested.length - 8.) < 1e-7,
                   "Saved-version audition rendered the edited clip");
        waitFor("ending saved audition", [&] {
            for (int i = 0; i < 24; ++i)
                block();
            return control<Button>(p, "Audition elastic clip").getButtonText() == "Audition";
        });
        std::function<void(Result)> finish;
        desk.setApplyAsync(
            [&](const Clip &base, const Clip &edited, std::function<void(Result)> cb) {
                verifyWarp(base.id == original.id, "Wrong async source");
                accepted = edited;
                finish = std::move(cb);
            },
            [&] { ++aborts; });
        push(p, "Apply warp edit");
        verifyWarp(!accept.isEnabled() && desk.isVisible() &&
                       control<Button>(p, "Cancel warp edit").isEnabled(),
                   "Async Apply failed to hold the editor");
        finish(Result::fail("Fixture retry"));
        waitFor("recovering after canceled preparation", [&] { return accept.isEnabled(); });
        push(p, "Apply warp edit");
        verifyWarp(accepted.elastic.markers.size() == 5 && accepted.takes.size() == 2 &&
                       accepted.compRanges.size() == original.compRanges.size(),
                   "Proposed warp lost take or anchor data");
        finish(Result::ok());
        waitFor("closing accepted proposal", [&] { return !desk.isVisible(); });
        verifyWarp(aborts == 0, "Successful apply was canceled");

        WarpWindow rejected(s, 0, 0, device.devices(), render, {});
        verifyWarp(rejected.setDraftClip(accepted), "Could not preview supplied quantize proposal");
        std::function<void(Result)> delayed;
        rejected.setApplyAsync([&](const Clip &, const Clip &, auto cb) { delayed = cb; }, [&] { ++aborts; });
        push(*rejected.getContentComponent(), "Apply warp edit");
        push(*rejected.getContentComponent(), "Cancel warp edit");
        delayed(Result::ok());
        verifyWarp(aborts == 1 && !rejected.isVisible() && s.tracks[0].clips[0].length == original.length,
                   "Cancel did not invalidate staging");
    });
}
void checkWarpUi()
{
    exerciseWarpUi({});
}
} // namespace studio
