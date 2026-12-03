#include "../Source/UI/Arrangement.h"
#include "../Source/UI/ClipGainEditor.h"
#include "../Source/UI/ClipGainTimeline.h"
#include "../Source/UI/TimelineRuler.h"
#include <stdexcept>

namespace studio
{
namespace
{
using namespace juce;
void check(bool ok, const String &why)
{
    if (!ok)
        throw std::runtime_error(("Clip gain UI: " + why).toStdString());
}
template <class T> T *find(Component &root, const String &title)
{
    if (auto *c = dynamic_cast<T *>(&root); c && (c->getTitle() == title || c->getName() == title))
        return c;
    for (auto *child : root.getChildren())
        if (auto *c = find<T>(*child, title))
            return c;
    return nullptr;
}
template <class T> T &item(Component &root, const String &title)
{
    auto *c = find<T>(root, title);
    check(c, "Missing " + title);
    return *c;
}
void click(Component &root, const String &title)
{
    auto &b = item<Button>(root, title);
    check(b.isShowing() && b.isEnabled() && bool(b.onClick), "Unavailable " + title);
    if (b.getClickingTogglesState())
        b.setToggleState(!b.getToggleState(), dontSendNotification);
    b.onClick();
}
MouseEvent pointer(Component &root, juce::Point<float> at, juce::Point<float> start, int mods, int count,
                   bool moved)
{
    const auto now = Time::getCurrentTime();
    return {Desktop::getInstance().getMainMouseSource(),
            at,
            ModifierKeys(mods),
            1,
            0,
            0,
            0,
            0,
            &root,
            &root,
            now,
            start,
            now,
            count,
            moved};
}
void drag(Component &c, juce::Point<float> from, juce::Point<float> to, std::function<void()> beforeUp = {},
          int flags = 0, bool release = true)
{
    c.mouseDown(pointer(c, from, from, ModifierKeys::leftButtonModifier | flags, 1, false));
    c.mouseDrag(pointer(c, to, from, ModifierKeys::leftButtonModifier | flags, 1, true));
    if (beforeUp)
        beforeUp();
    if (release)
        c.mouseUp(pointer(c, to, from, flags, 1, true));
}
struct Fixture
{
    File folder =
        File::getSpecialLocation(File::tempDirectory).getChildFile("Undercut-clip-gain-ui-" + Uuid().toString());
    Session s;
    Fixture()
    {
        check(folder.createDirectory().wasOk(), "Create isolated project");
        s.folder = folder;
        s.bpm = 120;
        s.snapGrid = .25;
        auto t = makeTrack("audio", "Close vocal", 0);
        Clip a;
        a.name = "First phrase";
        a.file = "Sources/Studio.wav";
        a.beat = 4.;
        a.length = 8;
        Clip b = a;
        b.id = Uuid().toString();
        b.name = "Answer";
        b.beat = 10;
        b.length = 6;
        t.clips = {a, b};
        s.tracks.push_back(t);
        auto f = folder.getChildFile(a.file);
        check(f.getParentDirectory().createDirectory().wasOk(), "Fixture source directory");
        auto out = std::unique_ptr<OutputStream>(f.createOutputStream().release());
        auto writer = WavAudioFormat().createWriterFor(
            out, AudioFormatWriterOptions().withSampleRate(48000).withNumChannels(2).withBitsPerSample(24));
        check(bool(writer), "Fixture stereo writer");
        AudioBuffer<float> io(2, 512);
        for (int i = 0; i < 48000 * 5; i += 512)
        {
            int n = jmin(512, 48000 * 5 - i);
            for (int k = 0; k < n; ++k)
            {
                double time = (i + k) / 48000.;
                auto env = .35 + .42 * std::pow(std::sin(2.7 * time), 2.);
                io.setSample(0, k, float(env * std::sin(time * 507.)));
                io.setSample(1, k, float(.32 * env * std::sin(time * 701.)));
            }
            check(writer->writeFromAudioSampleBuffer(io, 0, n), "Fixture PCM");
        }
    }
    ~Fixture() { folder.deleteRecursively(); }
};
struct History
{
    Session &s;
    int previews = 0, commits = 0, cancels = 0;
    std::vector<ClipGainEdit> live;
    std::vector<Session> previous;
    Result apply(const String &track, const std::vector<ClipGainEdit> &e, ClipGainPhase phase)
    {
        check(s.tracks[0].id == track, "Wrong source track");
        if (phase == ClipGainPhase::cancel)
        {
            ++cancels;
            live.clear();
            return Result::ok();
        }
        auto locate = [&](auto &id) -> Clip &
        {
            for (auto &c : s.tracks[0].clips)
                if (c.id == id)
                    return c;
            throw std::runtime_error("Missing edit target");
        };
        for (auto &v : e)
            check(locate(v.clipId).gain == v.before, "Gesture did not retain its authored baseline");
        if (phase == ClipGainPhase::preview)
        {
            ++previews;
            live = e;
        }
        else
        {
            ++commits;
            previous.push_back(s);
            for (auto &edit : e)
                locate(edit.clipId).gain = edit.after;
            live.clear();
        }
        return Result::ok();
    }
};
void tick()
{
    Thread::sleep(15);
    Timer::callPendingTimersSynchronously();
}
} // namespace
void checkClipGainWindow()
{
    Fixture f;
    auto &s = f.s;
    auto current = [&]() -> Clip & { return s.tracks[0].clips[0]; };
    auto &c = current();
    const auto id = c.id;
    History h{s};
    ClipGainEditor ed(s, s.tracks[0].id, id);
    ed.onEdit = [&](auto &tr, auto &e, auto phase) { return h.apply(tr, e, phase); };
    bool matched = false;
    ed.onMatch = [&] { matched = true; };
    ed.onCrossfade = [](auto &, auto &, auto &, double, FadeLaw, bool) { return Result::ok(); };
    ed.onPlay = [](double) {};
    ed.onUndo = [&](bool)
    {
        if (!h.previous.empty())
        {
            s = h.previous.back();
            h.previous.pop_back();
            ed.refresh();
        }
    };
    DocumentWindow w("Clip gain checks", Colours::black, DocumentWindow::closeButton);
    w.setUsingNativeTitleBar(true);
    w.setContentNonOwned(&ed, false);
    w.setVisible(true);
    for (auto size : {juce::Point<int>{684, 454}, juce::Point<int>{944, 573}})
    {
        w.setContentComponentSize(size.x, size.y);
        ed.refresh();
        for (auto name :
             {"Clip trim in decibels", "Clip gain envelope layer", "Clip waveform magnification",
              "Clip gain ruler", "Audition original clip level", "Match clip levels", "Crossfade two audio clips",
              "Selected clip fade", "Clip fade shape", "Clip fade duration in milliseconds"})
        {
            auto &v = item<Component>(ed, name);
            auto b = v.getBounds();
            auto *hit = ed.getComponentAt(b.getCentre());
            check(v.isShowing() && ed.getLocalBounds().contains(b) && (hit == &v || (hit && v.isParentOf(hit))),
                  String(name) + " clipped or covered");
        }
    }
    auto &waveformRegion = item<Component>(ed, "Clip stereo waveform");
    auto paintedSamples = [&]
    {
        auto im = ed.createComponentSnapshot(waveformRegion.getBounds(), true, 1.f);
        std::array<int, 2> sides{};
        for (int y = 7; y < im.getHeight() - 4; ++y)
            for (int x = 8; x < im.getWidth() - 8; ++x)
            {
                const auto p = im.getPixelAt(x, y);
                if (p.getGreen() > 125 && p.getGreen() > p.getRed() + 22 && p.getGreen() > p.getBlue() + 8)
                    ++sides[size_t(y >= im.getHeight() / 2)];
            }
        return sides;
    };
    std::array<int, 2> widths{};
    const auto deadline = Time::getMillisecondCounterHiRes() + 2000.;
    do
    {
        ed.refresh();
        widths = paintedSamples();
        if (widths[0] > 3000 && widths[1] > 300)
            break;
        tick();
    } while (Time::getMillisecondCounterHiRes() < deadline);
    check(widths[0] > 3000 && widths[1] > 300 && widths[0] > 1.6 * widths[1],
          "Stereo waveform did not reflect the independently stronger left signal");
    auto &trim = item<Slider>(ed, "Clip trim in decibels");
    trim.setValue(-6., sendNotificationSync);
    check(std::abs(current().gain.trimDb + 6) < .001 && h.commits == 1, "Keyboard trim commit");
    click(ed, "Invert clip polarity");
    check(current().gain.inverted, "Polarity");
    click(ed, "Mute audio clip");
    check(current().gain.muted, "Mute");
    auto silent = paintedSamples();
    check(silent[0] < widths[0] / 4 && silent[1] < widths[1] / 2,
          "Muted waveform still displayed a full-strength edited signal");
    click(ed, "Mute audio clip");
    click(ed, "Bypass clip gain and fades");
    check(current().gain.bypassed, "Persistent bypass");
    click(ed, "Bypass clip gain and fades");
    auto before = current().gain;
    const int originalCommits = h.commits;
    click(ed, "Audition original clip level");
    check(!h.live.empty() && h.live[0].after.bypassed && current().gain == before, "A/B changed authored source");
    ed.cancelPreview();
    check(h.live.empty() && h.commits == originalCommits && current().gain == before,
          "Closing A/B changed history");
    auto graph = item<Component>(ed, "Clip gain envelope graph").getBounds();
    auto wave = item<Component>(ed, "Clip stereo waveform").getBounds();
    check(wave.getHeight() > 90 && graph.getHeight() > 75, "Graph viewport unavailable");
    auto x = [&](double local) { return float(graph.getX() + local / current().length * graph.getWidth()); };
    auto y = [&](float db) { return graph.getY() + 6.f + (12.f - db) * (graph.getHeight() - 12) / 36.f; };
    auto dbl = [&](double b, float db)
    {
        juce::Point<float> p{x(b), y(db)};
        ed.mouseDoubleClick(pointer(ed, p, p, ModifierKeys::leftButtonModifier, 2, false));
    };
    dbl(2., -9.f);
    dbl(5., 3.f);
    check(current().gain.nodes.size() == 2, "Add manual nodes");
    const auto old = current().gain;
    const int prior = h.commits;
    drag(ed, {x(2), y(-9)}, {x(3), y(-3)},
         [&]
         {
             check(h.commits == prior && current().gain == old && !h.live.empty(), "Committed before pointer-up");
         });
    check(h.commits == prior + 1 && std::abs(clipGain::nodeBeat(current(), 0, ConductorMap(s)) - 3.) < .01 &&
              std::abs(current().gain.nodes[0].db + 3.) < .7,
          "Single node movement");
    auto &value = item<TextEditor>(ed, "Clip envelope point gain");
    value.setText("-inf", false);
    value.onReturnKey();
    check(current().gain.nodes[0].muted, "True zero entry");
    auto &form = item<ComboBox>(ed, "Clip node interpolation");
    form.setSelectedId(3, sendNotificationSync);
    check(current().gain.nodes[0].curve == GainInterpolation::smooth && current().gain.nodes[0].muted,
          "Smooth curve or silence lost");
    value.setText("-4.25", false);
    value.onReturnKey();
    auto unchanged = current().gain.nodes;
    auto &lane = item<ComboBox>(ed, "Clip gain envelope layer");
    lane.setSelectedId(2, sendNotificationSync);
    dbl(1., 3.);
    check(current().gain.nodes == unchanged && current().gain.rideNodes.size() == 1, "Independent ride");
    auto &ruler = item<ComboBox>(ed, "Clip gain ruler");
    ruler.setSelectedId(2, sendNotificationSync);
    auto &when = item<TextEditor>(ed, "Clip envelope point position");
    when.setText("0:03.125", false);
    when.onReturnKey();
    check(std::abs(clipGain::nodeBeat(current(), 0, ConductorMap(s), true) - 2.25) < .0001,
          "Elapsed point entry");
    click(ed, "Remove clip envelope point");
    check(current().gain.rideNodes.empty() && current().gain.nodes == unchanged, "Remove only selected lane");
    auto &duration = item<TextEditor>(ed, "Clip fade duration in milliseconds");
    duration.setText("125", false);
    duration.onReturnKey();
    auto r = clipGain::fadeRange(current(), true, ConductorMap(s));
    check(std::abs(r.getEnd() - .25) < .00001, "Fade milliseconds");
    auto &law = item<ComboBox>(ed, "Clip fade shape");
    law.setSelectedId(2, sendNotificationSync);
    check(current().gain.fadeIn.law == FadeLaw::equalPower, "Fade law");
    click(ed, "Match clip levels");
    check(matched, "Match workflow");
    check(clipGain::crossfade(s, 0, 0, 1, 1., FadeLaw::equalPower).wasOk(), "Link two clips");
    ed.refresh();
    auto &side = item<ComboBox>(ed, "Selected clip fade");
    side.setSelectedId(2, sendNotificationSync);
    const auto outgoing = clipGain::fadeRange(current(), false, ConductorMap(s));
    auto pairId = current().gain.fadeOut.pairId;
    check(pairId.isNotEmpty() && s.tracks[0].clips[1].gain.fadeIn.pairId == pairId, "Paired ID");
    const int linkedCommits = h.commits;
    duration.setText("250", false);
    duration.onReturnKey();
    check(h.commits == linkedCommits + 1 &&
              (std::abs(clipGain::fadeRange(current(), false, ConductorMap(s)).getLength() - .5) < .00001),
          "Linked duration through native editor");
    check(std::abs(clipGain::fadeRange(s.tracks[0].clips[1], true, ConductorMap(s)).getLength() - .5) < .00001,
          "Second linked handle missing");
    auto authored = current().gain;
    int count = h.commits;
    auto fadeRange = clipGain::fadeRange(current(), false, ConductorMap(s));
    juce::Point<float> handle{x(fadeRange.getStart()), float(wave.getY() + 9)};
    drag(
        ed, handle, {x(fadeRange.getStart() + .1), handle.y},
        [&] { ed.keyPressed(KeyPress(KeyPress::escapeKey)); }, ModifierKeys::altModifier, false);
    check(current().gain == authored && h.commits == count && h.live.empty(),
          "Escape failed to restore paired audition");
    ed.keyPressed(KeyPress('Z', ModifierKeys::commandModifier, 0));
    check(std::abs(clipGain::fadeRange(current(), false, ConductorMap(s)).getLength() - outgoing.getLength()) <
                  .00001 &&
              std::abs(clipGain::fadeRange(s.tracks[0].clips[1], true, ConductorMap(s)).getLength() -
                       outgoing.getLength()) < .00001,
          "One Undo did not restore both linked sides");
    for (int i = 0; i < 8; ++i)
        tick();
    auto im = ed.createComponentSnapshot(ed.getLocalBounds());
    check(im.isValid(), "Native waveform snapshot");
    struct RenderRequest
    {
        File dest;
        std::function<void(String)> finish;
    };
    std::vector<RenderRequest> jobs;
    ed.onRenderSource =
        [&](const String &tr, const String &ci, const File &dest, std::function<void(String)> done)
    {
        check(tr == s.tracks[0].id && ci == id, "Wrong prepared-source render target");
        jobs.push_back({dest, std::move(done)});
    };
    check(elastic::enable(current(), ConductorMap(s)).wasOk(), "Create warp fixture");
    ed.refresh();
    check(jobs.size() == 1, "No prepared waveform request");
    check(elastic::setPitch(current(), 2., ConductorMap(s)).wasOk(), "Change pitched source");
    ed.refresh();
    check(jobs.size() == 2, "New pitch did not invalidate the old waveform request");
    const auto stored = s.folder.getChildFile(current().file);
    check(stored.copyFileTo(jobs[0].dest), "Write superseded preview");
    jobs[0].finish({});
    ed.createComponentSnapshot(ed.getLocalBounds());
    check(waveformRegion.getDescription().startsWith("Mapped source"),
          "Stale source print replaced the current mapped waveform");
    check(stored.copyFileTo(jobs[1].dest), "Write current preview");
    jobs[1].finish({});
    const auto ready = Time::getMillisecondCounterHiRes() + 2500.;
    do
    {
        ed.refresh();
        ed.createComponentSnapshot(ed.getLocalBounds());
        if (waveformRegion.getDescription().startsWith("Prepared clip"))
            break;
        tick();
    } while (Time::getMillisecondCounterHiRes() < ready);
    check(waveformRegion.getDescription().startsWith("Prepared clip") && jobs.size() == 2,
          "Prepared audio did not replace mapped waveform");
    trim.setValue(-2.5, sendNotificationSync);
    check(jobs.size() == 2, "A gain-only edit reprinted the audio source");
    ed.onRenderSource = {};
    w.clearContentComponent();
}
void checkClipGainUi()
{
    checkClipGainWindow();
    Fixture f;
    auto &s = f.s;
    History history{s};
    Arrangement a(s);
    a.onClipGainEdit = [&](auto &tr, auto &batch, auto phase) { return history.apply(tr, batch, phase); };
    a.canEditTakes = [] { return true; };
    DocumentWindow window("Timeline clip gain", Colours::black, DocumentWindow::closeButton);
    window.setContentNonOwned(&a, false);
    window.setContentComponentSize(920, 368);
    window.setVisible(true);
    a.fitSong();
    a.setPixelsPerBeat(40);
    auto *canvas = a.getChildComponent(0);
    check(canvas, "Timeline canvas");
    auto *hs = static_cast<ScrollBar *>(nullptr);
    for (auto *ch : canvas->getChildren())
        if (auto *scroll = dynamic_cast<ScrollBar *>(ch); scroll && !scroll->isVertical())
            hs = scroll;
    check(hs, "Horizontal ruler");
    const int left = hs->getX(), rowY = TimelineRuler::height, clipX = left + int(4 * a.pixelsPerBeat());
    const float ppb = a.pixelsPerBeat();
    juce::Point<float> body{float(clipX + 30), float(rowY + 24)};
    canvas->mouseDown(pointer(*canvas, body, body, ModifierKeys::leftButtonModifier, 1, false));
    canvas->mouseUp(pointer(*canvas, body, body, 0, 1, false));
    check(a.selectedClipIndex() == 0, "Select timeline region");
    int rowH = s.tracks[0].rowHeight > 0 ? s.tracks[0].rowHeight : 64;
    // Fix the track's display height to address its public header gesture geometry independently of
    // fit-to-window.
    s.tracks[0].rowHeight = rowH;
    a.refresh();
    a.setPixelsPerBeat(ppb);
    auto geometry = clipGainUi::handles(s.tracks[0].clips[0], {0, rowY, 920, rowH}, left, hs->getRight(),
                                        ConductorMap(s), [&](double b) { return float(left + b * ppb); });
    auto grip = geometry.trim.getCentre();
    drag(*canvas, grip, grip.translated(0, -18),
         [&]
         {
             check(history.previews > 0 && history.commits == 0 && s.tracks[0].clips[0].gain.trimDb == 0,
                   "Timeline gain preview");
         });
    check(history.commits == 1 && s.tracks[0].clips[0].gain.trimDb > 3.5, "Timeline trim commit");
    auto fade = geometry.in.getCentre();
    drag(*canvas, fade, {float(clipX + ppb), fade.y});
    check(history.commits == 2 &&
              std::abs(clipGain::fadeRange(s.tracks[0].clips[0], true, ConductorMap(s)).getEnd() - 1.) < .01,
          "Direct fade handle");
    const auto firstGain = s.tracks[0].clips[0].gain;
    auto centre = juce::Point<float>{float(clipX + ppb * 2), float(rowY + 37)};
    drag(*canvas, centre, centre.translated(ppb * .5f, 0));
    check(std::abs(s.tracks[0].clips[0].beat - 4.5) < .01 && s.tracks[0].clips[0].gain.trimDb == firstGain.trimDb,
          "Normal clip movement was intercepted by a gain grip");
    const auto endX = float(left + 16 * ppb - 3);
    juce::Point<float> edge{endX, float(rowY + 30)};
    drag(*canvas, edge, edge.translated(ppb, 0));
    check(std::abs(s.tracks[0].clips[1].length - 7.) < .01, "Normal right-edge length change was intercepted");
    auto saved = s.tracks[0].clips[0].gain;
    s.tracks[0].freeze = TrackFreeze{};
    a.refresh();
    drag(*canvas, grip, grip.translated(0, -15));
    check(history.commits == 2 && s.tracks[0].clips[0].gain == saved, "Frozen clip gain edited");
    window.clearContentComponent();
}
} // namespace studio
