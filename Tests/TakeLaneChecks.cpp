#include "../Source/UI/TakeLaneEditor.h"
#include "../Source/Engine/CompCut.h"
#include <filesystem>
#include <stdexcept>

namespace studio
{
namespace
{
using namespace juce;
void expectLane(bool value, const String &message)
{
    if (!value)
        throw std::runtime_error(("Take lanes: " + message).toStdString());
}
void makeSource(const File &file, float amplitude, double pitch)
{
    file.getParentDirectory().createDirectory();
    std::unique_ptr<OutputStream> out = file.createOutputStream();
    auto writer = WavAudioFormat().createWriterFor(
        out, AudioFormatWriterOptions().withSampleRate(48000).withNumChannels(2).withBitsPerSample(24));
    expectLane(writer != nullptr, "could not create fixture");
    AudioBuffer<float> block(2, 512);
    for (int frame = 0; frame < 120000; frame += 512)
    {
        const int count = jmin(512, 120000 - frame);
        for (int n = 0; n < count; ++n)
        {
            double t = (frame + n) / 48000.;
            float signal = amplitude * float(std::sin(2. * MathConstants<double>::pi * pitch * t) *
                                             (.55 + .43 * std::cos(2. * MathConstants<double>::pi * 2. * t)));
            block.setSample(0, n, signal);
            block.setSample(1, n, .72f * signal);
        }
        expectLane(writer->writeFromAudioSampleBuffer(block, 0, count), "could not write fixture");
    }
}
template <class T> T &findControl(Component &root, const String &name)
{
    for (auto *ch : root.getChildren())
        if (auto *c = dynamic_cast<T *>(ch); c && c->getTitle() == name)
            return *c;
    throw std::runtime_error(("Missing take control: " + name).toStdString());
}
void dragLane(Component &component, juce::Point<float> from, juce::Point<float> to, int mods = 0)
{
    const auto time = Time::getCurrentTime();
    auto event = [&](juce::Point<float> p, int flags, bool moved) {
        return MouseEvent(Desktop::getInstance().getMainMouseSource(), p, ModifierKeys(flags), 1, 0, 0, 0, 0,
                          &component, &component, time, from, time, 1, moved);
    };
    component.mouseDown(event(from, mods | ModifierKeys::leftButtonModifier, false));
    component.mouseDrag(event(to, mods | ModifierKeys::leftButtonModifier, true));
    component.mouseUp(event(to, mods, true));
}
} // namespace
Session smoothTakeCutFixture(const File& folder)
{
    Session score;
    score.folder = folder;
    score.name = "Bass takes";
    score.bars = 3;
    score.bpm = 109.;
    score.tempos = {{0., 109., true}, {8., 138., false}};
    score.renderBits = 32;
    score.snapGrid = .25;
    expectLane(createLayout(folder).wasOk(), "Could not create the fixture media folders.");
    auto bass = makeTrack("audio", "Recorded bass", 0);
    Clip clip;
    clip.name = "Bass pass comp";
    clip.file = "Sources/Audio/Pass 1.wav";
    clip.beat = 2.;
    clip.length = 4.;
    clip.offset = .3125;
    clip.timeLocked = true;
    clip.crossfadeMs = 0.;
    const ConductorMap map(score);
    constexpr double cut = 1.8125;
    const auto stackCut = elastic::sourceAt(clip, cut, map);
    String alternate;
    expectLane(comp::addTake(clip, "Bass pass 2", "Sources/Audio/Pass 2.wav", -.25, .08, 2.6, map, &alternate).wasOk() &&
               comp::selectRange(clip, alternate, cut, 3.375, map).wasOk(), "Could not prepare the bass splice fixture.");
    const auto write = [&](const AudioTake& take, double phase) {
        auto stream = folder.getChildFile(take.file).createOutputStream();
        std::unique_ptr<OutputStream> sink(std::move(stream));
        auto writer = WavAudioFormat().createWriterFor(sink,
            AudioFormatWriterOptions().withSampleRate(48000.).withNumChannels(2).withBitsPerSample(32));
        expectLane(writer != nullptr, "Could not write a take fixture.");
        AudioBuffer<float> pcm(2, 153600);
        for (int i = 0; i < pcm.getNumSamples(); ++i)
        {
            const auto stackTime = i / 48000. + take.start - take.offset;
            const auto angle = (stackTime - stackCut) * 47. * MathConstants<double>::twoPi + phase;
            pcm.setSample(0, i, float(.45 * std::sin(angle)));
            pcm.setSample(1, i, float(.39 * std::sin(angle + .03)));
        }
        expectLane(writer->writeFromAudioSampleBuffer(pcm, 0, pcm.getNumSamples()), "Could not write bass take samples.");
    };
    write(clip.takes.front(), 0.);
    write(clip.takes.back(), 1.42);
    bass.clips = {clip};
    score.tracks = {bass};
    const auto saved = saveSession(score);
    expectLane(saved.wasOk(), saved.getErrorMessage());
    return score;
}

void checkSmoothTakeCut(const File& tmp)
{
    auto score = smoothTakeCutFixture(tmp);
    const ConductorMap map(score);
    const auto& clip = score.tracks.front().clips.front();
    const auto visible = comp::visibleRanges(clip, map);
    expectLane(visible.size() == 3, "The bass comp lost its two splices.");
    const auto old = visible[1].startBeat;
    const auto before = sessionSnapshotDigest(score);
    AudioFormatManager formats;
    formats.registerBasicFormats();
    double proposed = 0.;
    expectLane(compCut::find(clip, map, score.folder, formats, visible[0], visible[1], proposed).wasOk(),
               "Could not find the smooth bass splice.");
    const auto shift = map.secondsBetween(clip.beat + old, clip.beat + proposed);
    const auto crossing = (MathConstants<double>::halfPi - .71 - .015) / (47. * MathConstants<double>::twoPi);
    expectLane(std::abs(shift - crossing) < .00020 && sessionSnapshotDigest(score) == before,
               "The phase match misread a source offset or the conductor, or edited the clip during analysis.");
    auto faded = clip;
    faded.crossfadeMs = 5.;
    expectLane(compCut::find(faded, map, score.folder, formats, visible[0], visible[1], proposed).wasOk() &&
               std::abs(map.secondsBetween(clip.beat + old, clip.beat + proposed) - crossing) < .00024,
               "The matching window did not respect the existing crossfade.");

    auto noHandles = clip;
    noHandles.takes.back().start = elastic::sourceAt(clip, old, map);
    expectLane(compCut::find(noHandles, map, score.folder, formats, visible[0], visible[1], proposed).failed() && proposed == old,
               "An incomplete take proposed a cut outside its available handles.");
    auto matching = clip;
    matching.takes.back().file = matching.takes.front().file;
    matching.takes.back().offset = matching.takes.back().start;
    expectLane(compCut::find(matching, map, score.folder, formats, visible[0], visible[1], proposed).failed() && proposed == old,
               "Identical waveforms produced an unnecessary edit.");
    auto pitched = clip;
    expectLane(elastic::setPitch(pitched, 1.).wasOk() &&
               compCut::find(pitched, map, score.folder, formats, visible[0], visible[1], proposed).failed() && proposed == old,
               "Unpitched analysis was offered for a pitch-shifted comp.");
    auto warped = clip;
    expectLane(elastic::enable(warped, map).wasOk() &&
               compCut::find(warped, map, score.folder, formats, visible[0], visible[1], proposed).failed() && proposed == old,
               "Source-domain analysis was offered for a warped comp.");
}

void checkTakeLanes()
{
    using namespace juce;
    const auto dir = File(String::fromUTF8(std::filesystem::temp_directory_path().u8string().c_str()))
                         .getChildFile("Undercut-Takes-" + Uuid().toString());
    const ScopeGuard cleanup{[&] { dir.deleteRecursively(); }};
    checkSmoothTakeCut(dir.getChildFile("Smooth cuts"));
    Session s;
    s.folder = dir.getChildFile("Session");
    s.bpm = 120;
    s.snapGrid = .25;
    expectLane(createLayout(s.folder).wasOk(), "project setup failed");
    auto t = makeTrack("audio", "Lead vocal", 0);
    Clip original;
    original.name = "Lead phrase";
    original.file = "Sources/Audio/Original.wav";
    original.beat = 4.;
    original.length = 4.;
    original.offset = .125;
    t.clips.push_back(original);
    s.tracks.push_back(t);
    makeSource(s.folder.getChildFile(original.file), .13f, 220.);
    const auto imported = dir.getChildFile("Other/Double.wav");
    makeSource(imported, .62f, 277.);
    const auto bytes = imported.getSize();
    String other;
    expectLane(importAlignedTake(s, t.id, original.id, imported, &other).wasOk(), "aligned import failed");
    auto current = [&]() -> Clip & { return s.tracks.front().clips.front(); };
    const auto first = current().takes.front().id;
    expectLane(current().takes.size() == 2 && current().takes[1].file.startsWith("Sources/Takes/") &&
                   s.folder.getChildFile(current().takes[1].file).getSize() == bytes &&
                   current().takes[1].start == .125 && current().file == original.file &&
                   current().compRanges.empty(),
               "import changed current comp or did not align/copy the external source");
    expectLane(importAlignedTake(s, t.id, original.id, dir.getChildFile("Absent.wav")).failed() &&
                   current().takes.size() == 2,
               "invalid file changed stack");
    const auto passName = String::fromUTF8("Lead vocal, double-tracked final chorus · Pass 12");
    current().takes[1].name = passName;
    s.tracks.front().waveformScale=2.f;
    TakeLaneEditor editor(s, t.id, original.id);
    editor.setVisible(true);
    editor.setSize(840, 470);
    ComboBox* magnification=nullptr;
    for(auto* child : editor.getChildren())
        if(auto* box=dynamic_cast<ComboBox*>(child);box && box->getTitle()=="Waveform magnification")magnification=box;
    expectLane(magnification && magnification->getSelectedId()==2000,"Take lanes did not inherit the track waveform size");
    int viewEdits=0;editor.onDisplayChange=[&]{++viewEdits;};
    const auto gain=s.tracks.front().gain;
    magnification->setSelectedId(4000,sendNotificationSync);
    expectLane(viewEdits==1 && s.tracks.front().waveformScale==4.f && s.tracks.front().gain==gain && current().compRanges.empty(),
               "Waveform magnification changed audio gain or the comp");
    editor.setSize(590,310);
    auto* hit=editor.getComponentAt(magnification->getBounds().getCentre());
    expectLane(magnification->getWidth()>=80 && hit && (hit==magnification || magnification->isParentOf(hit)),
               "Compact waveform magnification is unavailable");
    editor.setSize(840,470);
    Session last = s;
    std::vector<Session> past, future;
    int edits = 0;
    editor.onChange = [&] {
        past.push_back(last);
        last = s;
        future.clear();
        ++edits;
    };
    editor.onUndoRedo = [&](bool redo) {
        auto &pop = redo ? future : past;
        auto &push = redo ? past : future;
        if (pop.empty())
            return;
        push.push_back(s);
        s = pop.back();
        pop.pop_back();
        last = s;
        editor.refresh();
    };
    auto &picker = findControl<ComboBox>(editor, "Selected take");
    auto &use = findControl<Button>(editor, "Use selected take");
    auto &preview = findControl<Button>(editor, "Audition selected take");
    ScrollBar *bar = nullptr;
    for (auto *child : editor.getChildren())
        if (auto *scroll = dynamic_cast<ScrollBar *>(child); scroll && !scroll->isVertical())
            bar = scroll;
    expectLane(bar && picker.getNumItems() == 2, "wave lanes did not expose both performances");
    auto x = [&](double beat) { return float(bar->getX() + beat * bar->getWidth() / 4.); };
    const float y = float(53 + 39 + 25 + 60 + 5 + 62 + 30);
    dragLane(editor, {x(.93), y}, {x(2.54), y});
    auto ranges = comp::visibleRanges(current(), s.bpm);
    expectLane(edits == 1 && ranges.size() == 3 && ranges[0].takeId == first && ranges[1].takeId == other &&
                   ranges[1].startBeat == 1. && ranges[1].endBeat == 2.5 && ranges[2].takeId == first,
               "swiping a phrase failed shared snap, source selection or a single commit");
    expectLane(picker.getText().startsWith("02   Pass 12 / ") && picker.getTooltip().contains(passName) &&
                   current().takes[1].name == passName,
               "compact pass label or complete source name was lost");
    const float compY = 147.f;
    dragLane(editor, {x(1.), compY}, {x(.74), compY});
    ranges = comp::visibleRanges(current(), s.bpm);
    expectLane(edits == 2 && ranges[1].startBeat == .75, "could not move a comp boundary");
    expectLane(editor.keyPressed(KeyPress('Z', ModifierKeys::commandModifier, 0)) &&
                   comp::visibleRanges(current(), s.bpm)[1].startBeat == 1.,
               "undo failed");
    expectLane(
        editor.keyPressed(KeyPress('Z', ModifierKeys::commandModifier | ModifierKeys::shiftModifier, 0)) &&
            comp::visibleRanges(current(), s.bpm)[1].startBeat == .75,
        "redo failed");
    auto &start = findControl<TextEditor>(editor, "Comp range start in clip beats");
    auto &end = findControl<TextEditor>(editor, "Comp range end in clip beats");
    start.setText("2.125");
    end.setText("3.375");
    picker.setSelectedId(2, sendNotificationSync);
    findControl<Button>(editor, "Use selected take for beat range").onClick();
    expectLane(std::abs(comp::visibleRanges(current(), s.bpm)[1].endBeat - 3.375) < 1e-8,
               "typed time selection lost sub-grid precision");
    int previewRequests = 0;
    editor.beginAudition = [&]() -> AudioDeviceManager * {
        ++previewRequests;
        return nullptr;
    };
    const int beforeAudition = edits;
    preview.onClick();
    expectLane(previewRequests == 1 && edits == beforeAudition, "audition changed the comp");
    use.onClick();
    ranges = comp::visibleRanges(current(), s.bpm);
    expectLane(ranges.size() == 1 && ranges[0].takeId == other, "Use take failed");
    auto &fade = findControl<Slider>(editor, "Comp crossfade in milliseconds");
    fade.setValue(73.5, sendNotificationSync);
    expectLane(saveSession(s).wasOk(), "save failed");
    Session restored;
    expectLane(loadSession(sessionFile(s), restored).wasOk(), "reopen failed");
    const auto &reopened = restored.tracks[0].clips[0];
    expectLane(reopened.id == original.id && reopened.takes.size() == 2 && reopened.crossfadeMs == 73.5 &&
                   comp::activeTake(reopened, 1, restored.bpm) &&
                   comp::activeTake(reopened, 1, restored.bpm)->id == other,
               "reopened source/selection/fade changed");
    editor.setSize(590, 310);
    for (auto *b : {&use, &preview, &findControl<Button>(editor, "Use selected take for beat range")})
    {
        const auto *hit = editor.getComponentAt(b->getBounds().getCentre());
        expectLane(hit == b || b->isParentOf(hit), "covered control at minimum size");
    }
    const auto id = s.tracks.front().clips.front().id;
    s.tracks.front().clips.clear();
    editor.refresh();
    expectLane(!editor.valid() && importAlignedTake(s, t.id, id, imported).failed(),
               "stale editor retargeted after a clip was removed");
}
} // namespace studio
