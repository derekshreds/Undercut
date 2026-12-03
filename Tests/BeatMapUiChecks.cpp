#include "../Source/Engine/Engine.h"
#include "../Source/Model/Conductor.h"
#include "../Source/UI/BeatMapWindow.h"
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
void expect(bool value, const String &why)
{
    if (!value)
        throw std::runtime_error(("Beat mapping desk: " + why).toStdString());
}
template <class T> T *findControl(Component &root, const String &title)
{
    if (auto *c = dynamic_cast<T *>(&root); c && c->getTitle() == title)
        return c;
    for (auto *child : root.getChildren())
        if (auto *c = findControl<T>(*child, title))
            return c;
    return nullptr;
}
template <class T> T &control(Component &root, const String &title)
{
    auto *c = findControl<T>(root, title);
    expect(c != nullptr, "Missing " + title);
    return *c;
}
void push(Component &root, const String &title)
{
    auto &button = control<Button>(root, title);
    expect(button.isEnabled() && button.isShowing() && button.getHeight() >= 22 && button.onClick,
           title + " is unavailable at " + root.getLocalBounds().toString() + " (button " +
               button.getBounds().toString() + ", enabled " + String(int(button.isEnabled())) + ", showing " +
               String(int(button.isShowing())) + ")");
    if (button.getClickingTogglesState())
        button.setToggleState(!button.getToggleState(), dontSendNotification);
    button.onClick();
}
void sizeDesk(BeatMapWindow &desk, int width, int height)
{
    desk.setContentComponentSize(width, height);
    auto &panel = *desk.getContentComponent();
    if (panel.getWidth() != width || panel.getHeight() != height)
    {
        // A detached Cocoa peer can clamp the frame despite the requested client size.
        // Keep the visible window and test the exact client layout without resizing its peer.
        desk.setContentOwned(&panel, false);
        panel.setSize(width, height);
    }
    expect(panel.getWidth() == width && panel.getHeight() == height,
           "Could not size the test desk to " + String(width) + " x " + String(height) +
               " (actual " + panel.getLocalBounds().toString() + ")");
}
void waitFor(const juce::String &stage, const std::function<bool()> &predicate)
{
    const double deadline = Time::getMillisecondCounterHiRes() + 6000.;
    while (!predicate() && Time::getMillisecondCounterHiRes() < deadline)
    {
        Thread::sleep(6);
        Timer::callPendingTimersSynchronously();
    }
    expect(predicate(), "Timed out " + stage);
}
Session makePerformance(const File &folder, bool regular = false)
{
    Session s;
    s.folder = folder;
    s.name = "Copper room";
    s.bpm = 120.;
    s.bars = 4;
    expect(createLayout(folder).wasOk(), "Could not prepare temporary fixture");
    auto track = makeTrack("audio", "Live percussion", 0);
    Clip clip;
    clip.name = regular ? "Copper room / straight eight" : "Copper room / loose eight";
    clip.file = "Sources/Audio/Copper room.wav";
    clip.length = 8;
    constexpr int rate = 48000;
    AudioBuffer<float> data(2, rate * 4);
    data.clear();
    // A hand-played two-bar rhythm with a missed downbeat and a ghost hit between pulses.
    constexpr double onsets[] = {0., .461, 1.032, 1.557, .716, 2.523, 3.116, 3.536};
    for (int hit = 0; hit < 8; ++hit)
    {
        const double measured = regular ? .012 + .5 * hit + .006 * std::sin(double(hit)) : onsets[hit];
        const int start = roundToInt(measured * rate);
        for (int i = 0; i < jmin(rate / 3, data.getNumSamples() - start); ++i)
        {
            const double t = double(i) / rate;
            double body = std::sin(MathConstants<double>::twoPi * (!regular && hit % 2 ? 174. : 73.) * t +
                                   1.8 * (1. - std::exp(-36. * t)));
            double rim = std::sin(MathConstants<double>::twoPi * 728. * t) *
                         std::cos(MathConstants<double>::twoPi * 389. * t);
            float a = float((!regular && hit == 4 ? .24 : .78) * std::min(1., t * 2300.) *
                            (.8 * std::exp(-t * (!regular && hit % 2 ? 22. : 13.)) * body +
                             .38 * std::exp(-t * 76.) * rim));
            const float fade = std::min(1.f, float(rate / 3 - i - 1) / 512.f);
            data.addSample(0, start + i, fade * a);
            data.addSample(1, start + i, fade * float(.83 * a + .08 * std::exp(-t * 32.) * rim));
        }
    }
    std::unique_ptr<OutputStream> out = folder.getChildFile(clip.file).createOutputStream();
    auto writer = WavAudioFormat().createWriterFor(
        out, AudioFormatWriterOptions().withSampleRate(rate).withBitsPerSample(24).withNumChannels(2));
    expect(writer && writer->writeFromAudioSampleBuffer(data, 0, data.getNumSamples()),
           "Could not write performance");
    writer.reset();
    track.clips.push_back(clip);
    s.tracks.push_back(track);
    return s;
}
void moveMarker(Component &desk, float from, float to)
{
    const auto now = Time::getCurrentTime();
    juce::Point<float> start{from, 143.f}, end{to, 143.f};
    auto event = [&](juce::Point<float> point, bool moved) {
        return MouseEvent{Desktop::getInstance().getMainMouseSource(),
                          point,
                          ModifierKeys(ModifierKeys::leftButtonModifier),
                          1,
                          0,
                          0,
                          0,
                          0,
                          &desk,
                          &desk,
                          now,
                          start,
                          now,
                          1,
                          moved};
    };
    desk.mouseDown(event(start, false));
    desk.mouseDrag(event(end, true));
    desk.mouseUp(event(end, true));
}
void capture(Component &c, const File &target)
{
    auto image = c.createComponentSnapshot(c.getLocalBounds(), true, 1.5f);
    auto out = target.createOutputStream();
    expect(out && out->setPosition(0) && out->truncate().wasOk() &&
               PNGImageFormat().writeImageToStream(image, *out),
           "Could not write desktop render");
}
struct SpanPopover
{
    juce::Component::SafePointer<juce::CallOutBox> box;
    explicit SpanPopover(juce::Component &desk)
    {
        push(desk, "Fit performance span");
        box = dynamic_cast<juce::CallOutBox *>(juce::Component::getCurrentlyModalComponent());
        expect(box != nullptr, "No count editor appeared");
    }
    ~SpanPopover()
    {
        if (box)
        {
            box->exitModalState(0);
            box->setVisible(false);
        }
    }
};
} // namespace

void exerciseBeatMapUi(const juce::File &captureFolder)
{
    using namespace juce;
    auto temp = File(String::fromUTF8(std::filesystem::temp_directory_path().u8string().c_str()))
                    .getChildFile("Undercut-beat-desk-" + Uuid().toString());
    ScopeGuard clean{[&] { temp.deleteRecursively(); }};
    auto s = makePerformance(temp);
    const auto wav = s.folder.getChildFile(s.tracks.front().clips.front().file);
    auto render = [&](const File &target, const std::function<void(String)> &complete) {
        complete(wav.copyFileTo(target) ? String{} : "Could not copy local performance");
    };
    Engine engine;
    withGeneratedAudioOutput(engine, [&](const auto &audio) {
        int commits = 0, starts = 0;
        beatmap::Analysis published;
        BeatMapWindow desk(
            s, 0, 0, engine.devices(), render,
            [&](const beatmap::Analysis &a) {
                ++commits;
                published = a;
                return beatmap::apply(s, a);
            },
            [&] {
                ++starts;
                return true;
            });
        sizeDesk(desk, 970, 604);
        auto &panel = *desk.getContentComponent();
        auto &table = control<ListBox>(panel, "Beat markers");
        auto &time = control<TextEditor>(panel, "Marker time in seconds");
        auto &beat = control<TextEditor>(panel, "Marker musical position");
        auto &enable = control<Button>(panel, "Enable selected beat marker");
        auto &accept = control<Button>(panel, "Apply beat map");
        auto &play = control<Button>(panel, "Play reference");
        auto &interval = control<ComboBox>(panel, "Pulse interval in quarter notes");
        waitFor("preparing the original pulse analysis", [&] {
            return table.getListBoxModel()->getNumRows() == 9 && accept.isEnabled() && play.isEnabled();
        });
        interval.setSelectedId(4, sendNotificationSync);
        waitFor("analyzing half-note pulses",
                [&] { return table.getListBoxModel()->getNumRows() == 5 && accept.isEnabled(); });
        interval.setSelectedId(3, sendNotificationSync);
        waitFor("reanalysing quarter-note pulses",
                [&] { return table.getListBoxModel()->getNumRows() == 9 && accept.isEnabled(); });
        table.selectRow(2);
        const double detected = time.getText().getDoubleValue();
        expect(std::abs(detected - 1.032) < .016, "Wrong transient at the third pulse");
        time.setText("1.095", false);
        beat.setText("1.3.120", false);
        push(panel, "Set marker position");
        expect(enable.getToggleState() && beat.getText() == "1.3.120", "Musical anchor edit failed");
        push(panel, "Enable selected beat marker");
        expect(!enable.getToggleState(), "Disabled marker still active");
        push(panel, "Undo beat-map edit");
        expect(enable.getToggleState(), "Undo failed to restore marker");
        push(panel, "Redo beat-map edit");
        expect(!enable.getToggleState(), "Redo failed to restore mute");
        push(panel, "Enable selected beat marker");
        push(panel, "Reset beat markers");
        expect(std::abs(time.getText().getDoubleValue() - detected) < .00001, "Reset left an edit");
        push(panel, "Undo beat-map edit");
        expect(std::abs(time.getText().getDoubleValue() - 1.095) < .00001, "Reset was not undoable");

        sizeDesk(desk, 970, 604);
        const float left = 26.f, width = panel.getWidth() - 2 * left;
        moveMarker(panel, left + 1.095f * width / 4, left + float(detected) * width / 4 + 3);
        expect(std::abs(time.getText().getDoubleValue() - detected) < .00001,
               "Waveform drag missed its nearest candidate");
        push(panel, "Zoom in on waveform");
        push(panel, "Zoom out of waveform");
        push(panel, "Fit waveform");
        table.selectRow(1);
        table.selectRow(2);
        push(panel, "Audition beat clicks");
        push(panel, "Play reference");
        expect(starts == 1 && play.getButtonText() == "Stop", "Audition did not open");
        float peak = 0;
        for (int i = 0; i < 16; ++i)
        {
            auto block = audio();
            peak = jmax(peak, block.getMagnitude(0, 0, block.getNumSamples()));
        }
        expect(peak > .015f, "Synthetic reference output was silent");
        const int before = table.getSelectedRow();
        push(panel, "Tap next beat");
        expect(table.getSelectedRow() == before + 1, "Tapping did not assign and advance");
        // Complete the short reference on the generated device before stopping.
        waitFor("finishing the synthetic device preview", [&] {
            if (play.getButtonText() == "Play")
                return true;
            for (int i = 0; i < 12; ++i)
                audio();
            return false;
        });
        table.selectRow(before);
        const double tapped = time.getText().getDoubleValue();
        expect(tapped > detected + .04 && tapped < detected + .14,
               "Tap did not use sample-clock playback time");
        expect(s.tempos.empty() && commits == 0, "Provisional markers mutated the project");
        if (captureFolder != File{})
        {
            expect(captureFolder.createDirectory().wasOk(), "Cannot create capture folder");
            capture(panel, captureFolder.getChildFile("beat-map-desktop.png"));
        }
        sizeDesk(desk, 650, 430);
        for (const auto &title :
             {"Set marker position", "Tap next beat", "Apply beat map", "Cancel beat mapping"})
        {
            auto &field = control<Button>(panel, title);
            expect(field.getHeight() >= 22 && field.getWidth() >= 48 &&
                       panel.getLocalBounds().contains(field.getBounds()) &&
                       panel.getComponentAt(field.getBounds().getCentre()) == &field,
                   "Compact hit target " + String(title));
        }
        if (captureFolder != File{})
            capture(panel, captureFolder.getChildFile("beat-map-compact.png"));
        push(panel, "Apply beat map");
        expect(commits == 1 && !desk.isVisible() &&
                   published.markers[size_t(before)].origin == beatmap::Origin::manual,
               "Apply did not publish the manual anchor once");
        expect(std::abs(ConductorMap(s).beatToSeconds(published.markers[size_t(before)].beat) - tapped) <
                   .00001,
               "Published project does not hit the tapped time");

        // The original 4-second performance occupies ten quarter notes at 150 BPM. Its
        // musical phrasing spans eight, with a later clip that must retain its score address.
        auto countedSource = makePerformance(temp.getChildFile("Wrong clock"), true);
        countedSource.bpm = 150.;
        auto &reference = countedSource.tracks[0].clips[0];
        reference.length = 10.;
        reference.beat = 4.;
        auto later = reference;
        later.id = Uuid().toString();
        later.name = "Following region";
        later.beat = 16.;
        later.length = 1.;
        countedSource.tracks[0].clips.push_back(later);
        const ConductorMap originalMap(countedSource);
        const auto originalEnd = originalMap.beatToSeconds(14.), originalLater = originalMap.beatToSeconds(16.);
        auto countedRender = [&](const File &target, const std::function<void(String)> &done) {
            done(countedSource.folder.getChildFile(countedSource.tracks[0].clips[0].file).copyFileTo(target)
                     ? String{}
                     : "Copy failed");
        };
        int countedCommits = 0;
        auto applyCount = [&](const beatmap::Analysis &a) {
            expect(a.intervals == 8 && a.sourceBeats.getLength() == 10, "Wrong counted proposal");
            ++countedCommits;
            return beatmap::apply(countedSource, a);
        };
        for (bool applyNow : {false, true})
        {
            BeatMapWindow counted(countedSource, 0, 0, engine.devices(), countedRender, applyCount);
            sizeDesk(counted, 650, 430);
            auto &view = *counted.getContentComponent();
            auto &button = control<Button>(view, "Fit performance span");
            auto &summary = control<Label>(view, "Beat mapping timing preview");
            auto &tableRows = control<ListBox>(view, "Beat markers");
            waitFor("reading the original ten-quarter interval",
                    [&] { return button.isEnabled() && tableRows.getListBoxModel()->getNumRows() == 11; });
            expect(button.getWidth() >= 76 && view.getComponentAt(button.getBounds().getCentre()) == &button,
                   "Inaccessible compact span button");
            {
                SpanPopover form(view);
                auto &n = control<TextEditor>(*form.box, "Number of pulse intervals");
                control<ComboBox>(*form.box, "Beat span mode").setSelectedId(2, sendNotificationSync);
                n.setText("7", false);
                push(*form.box, "Cancel beat span");
            }
            expect(button.getButtonText() == "Fit span..." && tableRows.getListBoxModel()->getNumRows() == 11,
                   "Dismissed count changed the proposal");
            {
                SpanPopover form(view);
                auto &n = control<TextEditor>(*form.box, "Number of pulse intervals");
                control<ComboBox>(*form.box, "Beat span mode").setSelectedId(2, sendNotificationSync);
                if (!applyNow)
                {
                    auto &suggestion = control<Button>(*form.box, "Use detected pulse count");
                    expect(suggestion.isEnabled(),
                           "Clear eight-pulse performance produced no detected-count choice");
                    push(*form.box, "Use detected pulse count");
                    expect(n.getText() == "8", "Incorrect detected pulse count " + n.getText());
                    push(*form.box, "Play reference for counting");
                    Thread::sleep(75);
                    for (int warm = 0; warm < 8; ++warm)
                    {
                        audio();
                        Thread::sleep(3);
                    }
                    push(*form.box, "Tap to measure pulse count");
                    for (int tap = 0; tap < 2; ++tap)
                    {
                        for (int block = 0; block < 94; ++block)
                        {
                            audio();
                            Thread::sleep(3);
                        }
                        push(*form.box, "Tap to measure pulse count");
                    }
                    expect(n.getText() == "8",
                           "Tapped pulse count " + n.getText() + " / " +
                               control<Label>(*form.box, "Span estimate").getText() + " / " +
                               control<Button>(*form.box, "Play reference for counting").getButtonText());
                }
                else
                {
                    n.setText("8", false);
                    n.onTextChange();
                    expect(control<Label>(*form.box, "Span estimate").getText().contains("120.00 BPM"),
                           "Typed pulse preview did not update");
                }
                if (captureFolder != File{} && applyNow)
                    capture(view, captureFolder.getChildFile("beat-map-span-editor.png"));
                push(*form.box, "Preview beat span");
            }
            waitFor("fitting eight counted pulses",
                    [&] { return button.isEnabled() && tableRows.getListBoxModel()->getNumRows() == 9; });
            expect(summary.getText().contains("120 BPM") && summary.getText().contains("+0.8 s") &&
                       summary.getText().contains("4.1.000"),
                   "Missing counted span/average tempo/downstream shift: " + summary.getText());
            expect(countedCommits == 0 && countedSource.tempos.empty() &&
                       countedSource.tracks[0].clips[0].length == 10,
                   "Count preview changed the source");
            if (applyNow)
            {
                if (captureFolder != File{})
                    capture(view, captureFolder.getChildFile("beat-map-counted.png"));
                push(view, "Apply beat map");
                ConductorMap now(countedSource);
                const auto &clips = countedSource.tracks[0].clips;
                expect(countedCommits == 1 && clips[0].beat == 4. && clips[0].length == 8. &&
                           clips[1].beat == 16. && std::abs(now.beatToSeconds(12.) - originalEnd) < .00001 &&
                           std::abs(now.beatToSeconds(16.) - originalLater - .8) < .00001,
                       "Counted commit misplaced source / following clip");
            }
            else
            {
                SpanPopover form(view);
                control<ComboBox>(*form.box, "Beat span mode").setSelectedId(1, sendNotificationSync);
                push(*form.box, "Preview beat span");
                waitFor("restoring the fixed span",
                        [&] { return button.isEnabled() && tableRows.getListBoxModel()->getNumRows() == 11; });
                push(view, "Cancel beat mapping");
                expect(countedCommits == 0 && countedSource.tempos.empty() &&
                           countedSource.tracks[0].clips[0].length == 10,
                       "Cancel changed the clock");
            }
        }

        std::function<void(String)> delayed;
        File cache;
        {
            BeatMapWindow cancelled(
                s, 0, 0, engine.devices(),
                [&](const File &p, std::function<void(String)> done) {
                    cache = p;
                    delayed = std::move(done);
                },
                [&](const auto &) {
                    ++commits;
                    return Result::ok();
                });
            expect(cache != File{} && bool(delayed), "No pending media render");
            push(*cancelled.getContentComponent(), "Cancel beat mapping");
            expect(!cancelled.isVisible() && commits == 1, "Cancel published a map");
        }
        expect(wav.copyFileTo(cache), "Delayed render path disappeared");
        delayed({});
        delayed = {};
        expect(!cache.existsAsFile(), "Canceled reference cache was retained");
    });
}
void checkBeatMapUi()
{
    exerciseBeatMapUi({});
}
} // namespace studio
