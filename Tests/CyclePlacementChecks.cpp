#include "../Source/Model/CycleRecording.h"
#include "../Source/Engine/AudioCapture.h"
#include "../Source/Engine/Render.h"
#include "../Source/Model/Comp.h"
#include "../Source/Model/Elastic.h"
#include <filesystem>
#include <stdexcept>

namespace studio
{
namespace
{
using namespace juce;
constexpr double rate = 48000, bpm = 120, spb = rate * 60 / bpm;
using Audio = AudioBuffer<float>;
void expect(bool ok, const String &why)
{
    if (!ok)
        throw std::runtime_error(("Cycle placement: " + why).toStdString());
}
void ok(const Result &result)
{
    expect(result.wasOk(), result.getErrorMessage());
}
double beat(double frame)
{
    return frame / spb;
}
struct Project
{
    File root = File(String::fromUTF8(std::filesystem::temp_directory_path().u8string().c_str()))
                    .getChildFile("UndercutCapture-" + Uuid().toString());
    Session s;
    Project()
    {
        s.folder = root;
        s.bpm = bpm;
        s.master = 1;
        s.tracks.push_back(makeTrack("audio", "Input", 0));
        s.tracks.front().gain = 1;
        ok(createLayout(root));
    }
    ~Project()
    {
        root.deleteRecursively();
    }
};
void wave(const File &file, int frames, const std::function<float(int, int)> &value)
{
    Audio audio(2, frames);
    for (int ch = 0; ch < 2; ++ch)
        for (int i = 0; i < frames; ++i)
            audio.setSample(ch, i, value(ch, i));
    auto writer = openWav(file, rate, 2, 24);
    expect(writer && writer->writeFromAudioSampleBuffer(audio, 0, frames), "Could not create a source WAV");
}
Audio render(const Session &session, int start, int frames)
{
    AudioFormatManager fm;
    fm.registerBasicFormats();
    AudioPluginFormatManager pm;
    KnownPluginList kl;
    RenderGraph graph(session, fm, pm, kl, rate, 237, true);
    expect(graph.errors.isEmpty(), graph.errors);
    Audio out(2, frames);
    for (int i = 0; i < frames;)
    {
        int n = std::min(237, frames - i);
        Audio view(out.getArrayOfWritePointers(), 2, i, n);
        graph.render(view, start + i, n, true);
        i += n;
    }
    return out;
}
void equalSamples(const Audio &a, const Audio &b, int at, int count, const String &why)
{
    for (int ch = 0; ch < 2; ++ch)
        for (int i = at; i < at + count; ++i)
            if (std::abs(a.getSample(ch, i) - b.getSample(ch, i)) > 4.e-6f)
                expect(false, why + " at frame " + String(i) + " channel " + String(ch));
}
AudioCapture capture(int begin, int end, int offset, int frames)
{
    AudioCapture c;
    c.cycle = true;
    c.loopIn = begin;
    c.loopOut = end;
    c.startFrame = begin + offset;
    c.frames = frames;
    c.sampleRate = rate;
    c.samplesPerBeat = spb;
    c.compensation = 19;
    return c;
}
float rawSample(int ch, int frame)
{
    return (ch == 0 ? .25f : -.25f) + float(frame % 377 - 188) / 1024.f;
}
void recording(Project &p, const File &f, const AudioCapture &c)
{
    wave(f, (int)c.frames, rawSample);
    ok(writeCaptureReceipt(f, c, true));
}
void selectiveRecovery()
{
    Project p;
    const auto wav = p.root.getChildFile("Sources/Recordings/Selected.wav");
    auto c = capture(1000, 2000, 200, 19 + 800 + 4000 + 300);
    recording(p, wav, c);
    expect(c.passCount() == 6, "Total recorded pass count");
    int index = -1;
    c.firstPass = 3;
    c.lastPass = 4;
    ok(placeCycleRecording(p.s, 0, wav, c, index));
    auto checkName = [&](int i, int number) {
        return p.s.tracks[0].clips[0].takes.at(size_t(i)).name.endsWith("Pass " + String(number));
    };
    expect(p.s.tracks[0].clips[0].takes.size() == 2 && checkName(0, 3) && checkName(1, 4),
           "Selected pass numbers lost their original identity");
    const auto savedId = p.s.tracks[0].clips[0].takes[1].id;
    c.firstPass = 4;
    c.lastPass = 5;
    ok(placeCycleRecording(p.s, 0, wav, c, index));
    expect(p.s.tracks[0].clips[0].takes.size() == 3 && p.s.tracks[0].clips[0].takes[1].id == savedId &&
               checkName(2, 5),
           "Overlapping recovery range duplicated an existing take");
    c.frames = 30000000;
    c.loopIn = 0;
    c.loopOut = 10;
    c.startFrame = 0;
    c.compensation = 0;
    c.firstPass = 1;
    c.lastPass = 0;
    expect(c.passCount() == 3000000 && c.passes().empty(), "Excessive receipt eagerly allocated all passes");
    c.firstPass = 2999998;
    c.lastPass = 3000000;
    auto tail = c.passes();
    expect(tail.size() == 3 && tail[0].fileStart == 29999970 && tail[2].number == 3000000,
           "Direct selection near the end of a long capture");
}

void emptyAndPartial()
{
    Project p;
    const auto wav = p.root.getChildFile("Sources/Recordings/Verse.wav");
    auto c = capture(5000, 9000, 800, 19 + 3200 + 4000 + 4000 + 500);
    recording(p, wav, c);
    const auto receipt = captureReceipt(wav).loadFileAsString();
    int index = -1;
    ok(placeCycleRecording(p.s, 0, wav, c, index));
    expect(index == 0 && p.s.tracks[0].clips.size() == 1,
           "Empty loop did not create exactly one full folder");
    auto &clip = p.s.tracks[0].clips[0];
    expect(std::abs(clip.beat - beat(5000)) < 1.e-12 && std::abs(clip.length - beat(4000)) < 1.e-12 &&
               clip.takes.size() == 4 && clip.file == clip.takes[0].file,
           "Initial, full and final passes were not retained");
    expect(comp::activeTake(clip, beat(100), bpm)->id == clip.takes[2].id &&
               comp::activeTake(clip, beat(3000), bpm)->id == clip.takes[2].id,
           "A short trailing pass replaced the last complete pass");
    const auto out = render(p.s, 5000, 4000);
    for (int ch = 0; ch < 2; ++ch)
        for (int i : {570, 1679, 2881})
            expect(out.getSample(ch, i) == rawSample(ch, 19 + 3200 + 4000 + i),
                   "Latency-trimmed file offset is wrong");
    ok(saveSession(p.s));
    Session restored;
    ok(loadSession(sessionFile(p.s), restored));
    expect(restored.tracks[0].clips[0].takes[2].id == clip.takes[2].id, "Reopen lost a recorded pass");
    const auto history = savedVersions(restored).size();
    AudioCapture recovered;
    ok(readCaptureReceipt(wav, recovered));
    ok(placeCycleRecording(restored, 0, wav, recovered, index));
    expect(restored.tracks[0].clips[0].takes.size() == 4 && savedVersions(restored).size() == history &&
               captureReceipt(wav).loadFileAsString() == receipt,
           "Retrying receipt recovery duplicated or rewrote a recording");
    auto bad = c;
    bad.frames += 80000;
    expect(placeCycleRecording(restored, 0, wav, bad, index).failed() &&
               restored.tracks[0].clips[0].takes.size() == 4,
           "Truncated source modified the working stack");

    Project partial;
    c = capture(5000, 9000, 3100, 19 + 900 + 1200);
    auto second = partial.root.getChildFile("Sources/Recordings/Ends.wav");
    recording(partial, second, c);
    ok(placeCycleRecording(partial.s, 0, second, c, index));
    auto &takes = partial.s.tracks[0].clips[0];
    expect(comp::activeTake(takes, beat(250), bpm)->id == takes.takes[1].id &&
               comp::activeTake(takes, beat(3400), bpm)->id == takes.takes[0].id &&
               comp::activeTake(takes, beat(2100), bpm) == nullptr,
           "Partial passes filled unrecorded parts of an empty loop");
}
void containing()
{
    Project p;
    auto wav = p.root.getChildFile("Sources/Recordings/Run.wav");
    const auto c = capture(4200, 11200, 6000, 19 + 1000 + 2100);
    recording(p, wav, c);
    auto &clips = p.s.tracks[0].clips;
    Clip original;
    original.beat = beat(1200);
    original.length = beat(14300);
    original.offset = 333 / rate;
    original.file = "Sources/Audio/Old.wav";
    original.name = "Lead";
    wave(p.root.getChildFile(original.file), 20000, [](int, int) { return .125f; });
    wave(p.root.getChildFile("Sources/Audio/Edit.wav"), 20000, [](int, int) { return .5f; });
    String alt;
    ok(comp::addTake(original, "Old pickup", "Sources/Audio/Edit.wav", 0, 0, -1, bpm, &alt));
    ok(comp::selectRange(original, alt, beat(400), beat(13500), bpm));
    clips.push_back(original);
    int index = -1;
    ok(placeCycleRecording(p.s, 0, wav, c, index));
    expect(index == 0 && clips.size() == 1 && clips[0].id == original.id && clips[0].takes.size() == 4 &&
               clips[0].takes[1].id == alt,
           "A containing comp was consolidated or lost its prior alternates");
    auto at = [&](int absoluteSample)
    { return comp::activeTake(clips[0], beat(absoluteSample) - clips[0].beat, bpm)->id; };
    expect(at(2100) == alt && at(5200) == clips[0].takes[3].id && at(8700) == alt &&
               at(10800) == clips[0].takes[2].id && at(13000) == alt,
           "Partial passes changed an untouched prior selection");
}
Session overlapping(Project &p)
{
    auto s = p.s;
    auto &t = s.tracks[0];
    Clip a;
    a.beat = beat(240.37);
    a.length = beat(17500);
    a.offset = .42 / rate;
    a.name = "Comped lead";
    a.file = "Sources/Audio/A.wav";
    wave(p.root.getChildFile(a.file), 22500,
         [](int ch, int i) { return (ch == 0 ? .7f : -.4f) + float(i % 127) / 8192.f; });
    wave(p.root.getChildFile("Sources/Audio/Pickup.wav"), 22500,
         [](int ch, int i) { return (ch == 0 ? .8f : -.5f) + float(i % 97) / 4096.f; });
    String alt;
    ok(comp::addTake(a, "Original alternate", "Sources/Audio/Pickup.wav", 0, 501 / rate, -1, bpm, &alt));
    ok(comp::selectRange(a, alt, beat(4200), beat(10100), bpm));
    Clip b;
    b.beat = beat(6200.32);
    b.length = beat(11100);
    b.offset = 37.73 / rate;
    b.name = "Doubling";
    b.file = "Sources/Audio/B.wav";
    wave(p.root.getChildFile(b.file), 22000,
         [](int ch, int i) { return (ch == 0 ? .65f : .3f) + float(i % 193) / 4096.f; });
    t.clips = {a, b};
    return s;
}
void consolidate()
{
    Project p;
    auto s = overlapping(p);
    auto &t = s.tracks[0];
    t.gain = .41f;
    t.pan = -.2f;
    t.automation = {{0, .75f}, {1, .22f}};
    t.inserts.push_back({"eq"});
    s.master = .81f;
    ok(saveSession(s));
    const auto saved = sessionFile(s).loadFileAsString();
    t.name = "Unsaved edit";
    const auto before = s;
    const auto reference = render(s, 0, 19000);
    const auto c = capture(5000, 15000, 0, 19 + 10000);
    auto raw = p.root.getChildFile("Sources/Recordings/Compound.wav");
    recording(p, raw, c);
    int index = -1;
    ok(placeCycleRecording(s, 0, raw, c, index));
    expect(savedVersions(s).size() == 1 && sessionFile(s).loadFileAsString() == saved,
           "Working edit replaced the existing manifest");
    auto &folder = t.clips[(size_t)index];
    expect(t.clips.size() == 4 && folder.takes.size() == 2 &&
               folder.file.startsWith("Sources/Recordings/Prior edit "),
           "Consolidation lost the spanning clip's tails or a second overlapping tail");
    expect(comp::activeTake(folder, beat(3900), bpm)->id == folder.takes[1].id,
           "Recorded full pass was not selected");
    const auto recorded = render(s, 0, 19000);
    equalSamples(reference, recorded, 0, 5000, "Cycle placement changed the preceding edit");
    equalSamples(reference, recorded, 15000, 4000, "Cycle placement shifted the following audio");
    auto baseline = s;
    auto &baselineClip = baseline.tracks[0].clips[(size_t)index];
    ok(comp::selectWhole(baselineClip, baselineClip.takes[0].id, bpm));
    equalSamples(reference, render(baseline, 0, 19000), 0, 19000,
                 "Prior edited sum or mixer processing was printed incorrectly");
    WavAudioFormat fmt;
    std::unique_ptr<AudioFormatReader> reader(
        fmt.createReaderFor(p.root.getChildFile(folder.file).createInputStream().release(), true));
    expect(reader && reader->usesFloatingPointData && reader->sampleRate == rate &&
               reader->bitsPerSample == 32,
           "Compound baseline failed to preserve float headroom");
    Audio hot(2, 512);
    expect(reader->read(&hot, 0, 512, (int)std::llround(folder.offset * rate) + 3000, true, true) &&
               hot.getMagnitude(0, 0, 512) > 1.4f,
           "Compound baseline clipped its over-unity overlap or baked the channel gain");
    Session undo;
    ok(restoreVersionAsCopy(s, savedVersions(s)[0], undo));
    expect(undo.tracks[0].name == "Unsaved edit" && undo.tracks[0].clips.size() == 2 &&
               undo.tracks[0].clips[0].takes[1].id == before.tracks[0].clips[0].takes[1].id &&
               sessionFile(s).loadFileAsString() == saved,
           "Working version omitted unsaved edits or altered the live manifest");
    equalSamples(reference, render(undo, 0, 19000), 0, 19000,
                 "Undo/recovery failed to restore the source edit");
    ok(saveSession(s));
    Session again;
    ok(loadSession(sessionFile(s), again));
    equalSamples(recorded, render(again, 0, 19000), 0, 19000, "Reopening changed the recorded comp");
}
void rollback()
{
    Project p;
    auto s = overlapping(p);
    auto &clips = s.tracks[0].clips;
    const auto c = capture(5000, 15000, 0, 19 + 10000);
    auto raw = p.root.getChildFile("Sources/Recordings/Survives.wav");
    recording(p, raw, c);
    expect(p.root.getChildFile("Versions").replaceWithText("Cannot create a directory here"),
           "Could not create failure fixture");
    int index = -1;
    expect(placeCycleRecording(s, 0, raw, c, index).failed(),
           "Placement succeeded without a recovery revision");
    expect(index == -1 && clips.size() == 2 && clips[0].takes.size() == 2 && raw.existsAsFile() &&
               p.root.getChildFile("Sources/Recordings")
                       .findChildFiles(File::findFiles, false, "*.wav")
                       .size() == 1,
           "Failed placement left a half-created take folder, baseline WAV or missing raw capture");
}
void recordOverElastic()
{
    Project p;
    const ConductorMap map(bpm);
    Clip c;
    c.beat = beat(1000.);
    c.length = beat(34000.);
    c.file = "Sources/Audio/Original.wav";
    wave(p.root.getChildFile(c.file), 36000, [](int ch, int i) {
        return float(.35 * std::sin(2. * juce::MathConstants<double>::pi * (ch ? 440. : 330.) * i / rate));
    });
    ok(elastic::enable(c, map));
    ok(elastic::insertMarker(c, beat(14000.), 10000. / rate));
    ok(elastic::setPitch(c, 4., map));
    p.s.tracks[0].clips.push_back(c);
    const auto before=render(p.s,0,36000);
    const auto recordingInfo=capture(10000,22000,0,12000+19);
    const auto raw=p.root.getChildFile("Sources/Recordings/New.wav");
    recording(p,raw,recordingInfo);
    int index=-1;
    ok(placeCycleRecording(p.s,0,raw,recordingInfo,index));
    auto& clips=p.s.tracks[0].clips;
    expect(clips.size()==3 && index==2 && clips[0].id==c.id && clips[1].id!=c.id &&
           clips[0].elastic.enabled && clips[1].elastic.enabled && !elastic::hasSettings(clips[2]),
           "A new loop pass inherited the previous performance's warp or lost the surrounding source.");
    expect(clips[1].elastic.markers.size()==c.elastic.markers.size() && clips[1].elastic.pitchSemitones==4.,
           "Recording through a warp lost the right half's synthesis context.");
    const auto after=render(p.s,0,36000);
    equalSamples(before,after,0,10000,"Recording over elastic audio changed the left sibling");
    equalSamples(before,after,22000,14000,"Recording over elastic audio changed the right sibling");
    for(int ch=0;ch<2;++ch)
        for(int frame : {10500,17111,21500})
            expect(std::abs(after.getSample(ch,frame)-rawSample(ch,frame-10000+19))<1.e-6f,
                   "Recorded pass inherited prior pitch or time processing.");
    ok(comp::selectWhole(clips[2],clips[2].takes[0].id,map));
    equalSamples(before,render(p.s,0,36000),0,36000,"Prior elastic material did not recall as heard");
}
} // namespace
void checkCyclePlacement()
{
    selectiveRecovery();
    emptyAndPartial();
    containing();
    consolidate();
    recordOverElastic();
    rollback();
}
} // namespace studio
