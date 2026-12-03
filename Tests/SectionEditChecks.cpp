#include "../Source/Engine/Engine.h"
#include "../Source/Engine/Render.h"
#include "../Source/Model/ClipGain.h"
#include "../Source/Model/Comp.h"
#include "../Source/Model/Conductor.h"
#include "../Source/Model/Elastic.h"
#include "../Source/Model/MidiComp.h"
#include "../Source/Model/MidiConductor.h"
#include "../Source/Model/MidiExpression.h"
#include "../Source/Model/SectionEdit.h"
#include "../Source/Model/SectionMarkers.h"
#include "../Source/Model/AutomationCurve.h"
#include <filesystem>
#include <iostream>
#include <set>

namespace studio
{
namespace
{
using namespace juce;
void requireEdit(bool value, const String &why)
{
    if (!value)
        throw std::runtime_error(("Arranger: " + why).toStdString());
}
void accepted(Result r) { requireEdit(r.wasOk(), r.getErrorMessage()); }
void accepted(const String &s) { requireEdit(s.isEmpty(), s); }
void close(double a, double b, const String &why, double tolerance = 1.e-8)
{
    requireEdit(std::abs(a - b) < tolerance, why + " / " + String(a, 12) + " vs " + String(b, 12));
}
struct Area
{
    File f = File(String::fromUTF8(std::filesystem::temp_directory_path().u8string().c_str()))
                 .getChildFile("Undercut-arrangement-" + Uuid().toString());
    Area() { accepted(createLayout(f)); }
    ~Area() { f.deleteRecursively(); }
};
SongSection section(String id, double b)
{
    SongSection m;
    m.id = id;
    m.name = id;
    m.beat = b;
    return m;
}
void clockAndTakes(const File &dir)
{
    Session s;
    s.folder = dir;
    s.bars = 4;
    s.bpm = 96;
    s.tempos = {{0, 96, true}, {10, 176, false}, {11, 80, true}, {14, 140, false}};
    s.meters = {{2, 7, 8, 3}};
    s.sections = {section("A", 0), section("B", 3), section("C", 7.75), section("D", 11.5)};
    const ConductorMap before(s);
    close(before.barStart(4), 14., "fixture end");
    s.loopEnabled = true;
    s.loopStart = 3.2;
    s.loopEnd = 7.2;
    s.sectionOrders = {{"alt", "Alternate", {"B", "A"}}};
    auto audio = makeTrack("audio", "Window", 0);
    Clip raw;
    raw.beat = .2;
    raw.length = 13.6;
    raw.name = "Raw";
    raw.file = "Sources/Audio/One.wav";
    raw.offset = .15;
    raw.timeLocked = true;
    accepted(clipGain::setTrim(raw, -1.2f));
    accepted(clipGain::setNode(raw, -1, .3, -10, GainInterpolation::smooth, false, before));
    accepted(clipGain::setNode(raw, -1, 7.8, 3, GainInterpolation::hold, false, before));
    accepted(clipGain::setFade(raw, true, 0, .65, FadeLaw::equalPower, before));
    audio.clips.push_back(raw);
    Clip stack = raw;
    stack.timeLocked = false;
    stack.id = Uuid().toString();
    stack.name = "Warped comp";
    String take;
    accepted(comp::addTake(stack, "Second", "Sources/Audio/Two.wav", 0, .2, 12, before, &take));
    accepted(comp::selectRange(stack, take, 2., 7.5, before));
    accepted(elastic::fitBeats(stack, 13.6, before));
    accepted(elastic::setPitch(stack, 2, before));
    audio.clips.push_back(stack);
    auto midi = makeTrack("midi", "Melody", 1);
    Clip phrase;
    phrase.name = "Phrase";
    phrase.beat = .1;
    phrase.length = 13.;
    phrase.notes = {{62, .05, 1, .8f, 3, .43f}, {69, .5, 4.1, .71f, 3, .56f}, {70, 7.5, .62, .3f, 7, .3f}};
    phrase.controls = {{MidiControlType::cc, 3, 64, 127, .3},
                       {MidiControlType::pitchBend, 3, 0, 13333, .8},
                       {MidiControlType::cc, 3, 64, 0, 5.},
                       {MidiControlType::channelPressure, 3, 0, 32, 8.}};
    accepted(midiComp::create(phrase));
    midi.clips.push_back(phrase);
    auto group = makeTrack("group", "Instruments", 2);
    audio.outputId = group.id;
    audio.inserts = {{"eq"}};
    audio.postFx = {{"compressor"}};
    audio.automation = {{0, .2f}, {3, .9f}, {9, .46f}};
    s.tracks = {audio, midi, group};
    Session identity;
    accepted(arrangeSections(s, {"A", "B", "C", "D"}, identity));
    requireEdit(identity.sectionOrders.size() == 1 && identity.tracks[1].clips[0].id == phrase.id &&
                    identity.tracks[0].clips.size() == 2,
                "identity preserved authored clip boundaries and running orders");
    Session moved;
    accepted(moveSectionHere(s, "C", SectionMove::earlier, moved));
    const ConductorMap movedClock(moved);
    requireEdit(sessionFile(moved) == sessionFile(s) && moved.name == s.name && moved.sections.size() == 4 &&
                    moved.sections[0].id == "A" && moved.sections[1].id == "C" && moved.sections[2].id == "B" &&
                    moved.sections[3].id == "D" && moved.sectionOrders.front().id == s.sectionOrders.front().id &&
                    moved.sectionOrders.front().sections == s.sectionOrders.front().sections,
                "moving a section changed the project, marker identity or saved orders");
    close(moved.sections[1].beat, 3., "moved section start");
    close(moved.sections[2].beat, 6.75, "neighbor follows the moved section");
    close(moved.sections[3].beat, 11.5, "unaffected section start");
    close(movedClock.barStart(moved.bars), 14., "unchanged whole arrangement duration in beats");
    close(moved.loopStart, 6.95, "the contained loop follows its original section");
    close(moved.loopEnd, 10.95, "the contained loop keeps its duration");
    for (const auto offset : {0.001, .25, 1.625, 3.5})
    {
        close(movedClock.tempoAt(3. + offset), before.tempoAt(7.75 + offset), "tempo moves with the section");
        close(movedClock.secondsBetween(3., 3. + offset), before.secondsBetween(7.75, 7.75 + offset),
              "the moved tempo ramp preserves elapsed time");
        const auto sourceMeter = before.meterAt(7.75 + offset), movedMeter = movedClock.meterAt(3. + offset);
        requireEdit(sourceMeter.numerator == movedMeter.numerator && sourceMeter.denominator == movedMeter.denominator,
                    "the moved section lost its local meter");
    }
    const auto savedMove = sessionSnapshotDigest(moved);
    requireEdit(moveSectionHere(s, "A", SectionMove::earlier, moved).failed() && sessionSnapshotDigest(moved) == savedMove,
                "a missing neighbor partially wrote the output");
    auto outside = s;
    outside.tracks[0].automation.push_back({14.5, .3f});
    requireEdit(moveSectionHere(outside, "C", SectionMove::earlier, moved).failed() && sessionSnapshotDigest(moved) == savedMove,
                "a hidden automation tail was removed or the output changed");
    auto frozen = s;
    frozen.tracks[0].freeze = TrackFreeze{};
    requireEdit(moveSectionHere(frozen, "C", SectionMove::earlier, moved).failed() && sessionSnapshotDigest(moved) == savedMove,
                "a frozen track allowed an in-place move");
    auto straddled = s;
    straddled.loopStart = 2.5;
    straddled.loopEnd = 4.;
    Session preserved;
    accepted(moveSectionHere(straddled, "C", SectionMove::earlier, preserved));
    requireEdit(preserved.loopStart == straddled.loopStart && preserved.loopEnd == straddled.loopEnd &&
                    preserved.loopEnabled == straddled.loopEnabled,
                "a locator range split by the move should keep its complete original window");
    const std::vector<String> order{"B", "B", "D", "A", "C"};
    Session out;
    accepted(arrangeSections(s, order, out));
    requireEdit(s.sections.size() == 4 && s.sectionOrders.size() == 1 && out.sectionOrders.empty(),
                "source remains independent");
    requireEdit(out.tracks[0].outputId == group.id &&
                    out.tracks[0].inserts[0].instanceId == audio.inserts[0].instanceId &&
                    out.tracks[0].postFx[0].instanceId == audio.postFx[0].instanceId,
                "unchanged routing and devices");
    const ConductorMap after(out);
    double maxTime = 0;
    std::set<String> ids;
    for (size_t k = 0; k < order.size(); ++k)
    {
        auto src = sectionMarkers::range(s, order[k]);
        const double dest = out.sections[k].beat;
        requireEdit(ids.insert(out.sections[k].id).second && out.sections[k].name == order[k],
                    "independent repeated markers");
        for (int j = 0; j < 173; ++j)
        {
            const double delta = src.getLength() * j / 173., b = src.getStart() + delta;
            maxTime = std::max(maxTime, std::abs(before.secondsBetween(src.getStart(), b) -
                                                 after.secondsBetween(dest, dest + delta)));
            close(after.tempoAt(dest + delta), before.tempoAt(b), "interval BPM");
            auto m1 = before.meterAt(b), m2 = after.meterAt(dest + delta);
            requireEdit(m1.numerator == m2.numerator && m1.denominator == m2.denominator,
                        "moved short-bar signature");
            for (auto &original : audio.clips)
            {
                if (b <= original.beat || b >= original.beat + original.length)
                    continue;
                const auto &clips = out.tracks[0].clips;
                auto found = std::find_if(clips.begin(), clips.end(),
                                          [&](const Clip &c)
                                          {
                                              return c.name == original.name && c.beat <= dest + delta &&
                                                     c.beat + c.length > dest + delta;
                                          });
                requireEdit(found != clips.end(), "missing audio region");
                close(elastic::sourceAt(*found, dest + delta - found->beat, after),
                      elastic::sourceAt(original, b - original.beat, before), "sample/stack-time mapping");
                close(clipGain::gainAt(*found, dest + delta - found->beat, after),
                      clipGain::gainAt(original, b - original.beat, before), "clip-level automation mapping");
                requireEdit(found->timeLocked == original.timeLocked &&
                                found->takes.size() == original.takes.size(),
                            "retained clip/take lineage");
            }
        }
        if (k + 1 == order.size())
            close(after.barStart(out.bars), dest + src.getLength(), "true final short bar");
    }
    requireEdit(maxTime < 1.e-11, "wall clock across slices");
    close(out.loopStart, .2, "loop head");
    close(out.loopEnd, 4.2, "loop tail");
    close(after.tempoBefore(4.75), before.tempoBefore(7.75), "incoming ramp BPM");
    close(after.tempoAt(4.75), before.tempoAt(3.), "new beat-side BPM");
    requireEdit(!after.isConstantTempo(), "coincident right-hand BPM does not hide incoming ramp");
    for (auto &t : out.tracks)
    {
        std::set<String> clipIds;
        for (auto &c : t.clips)
            requireEdit(clipIds.insert(c.id).second, "unique repeated clips");
    }
    const auto &first = out.tracks[1].clips[0];
    requireEdit(!first.midiComp.takes.empty() && first.midiComp.takes[0].id == phrase.midiComp.takes[0].id,
                "original MIDI take lineage");
    requireEdit(std::any_of(first.notes.begin(), first.notes.end(),
                            [](const auto &n) { return n.pitch == 62 && n.channel == 3 && n.pedalCarry; }),
                "sustained note replay");
    requireEdit(
        std::any_of(
            first.controls.begin(), first.controls.end(), [](const auto &c)
            { return c.type == MidiControlType::pitchBend && c.value == 13333 && c.channel == 3 && c.beat == 0; }),
        "14-bit expression chase");
    accepted(saveSession(out));
    Session saved;
    accepted(loadSession(sessionFile(out), saved));
    close(ConductorMap(saved).tempoBefore(4.75), after.tempoBefore(4.75), "saved incoming BPM");
    constexpr int ppq = 960;
    MidiMessageSequence seq;
    midiClock::write(seq, out, 0, roundToInt(after.barStart(out.bars) * ppq), ppq);
    MidiFile file;
    file.setTicksPerQuarterNote(ppq);
    file.addTrack(seq);
    Session imported;
    accepted(midiClock::read(file, imported, true));
    const ConductorMap exact(imported);
    close(exact.tempoBefore(4.75), after.tempoBefore(4.75), "SMF exact native ramp");
    MidiMessageSequence standard;
    for (auto *e : seq)
        if (e->message.isTempoMetaEvent() || e->message.isTimeSignatureMetaEvent())
            standard.addEvent(e->message);
    MidiFile portableFile;
    portableFile.setTicksPerQuarterNote(ppq);
    portableFile.addTrack(standard);
    Session portable;
    accepted(midiClock::read(portableFile, portable, true));
    const ConductorMap approximation(portable);
    for (int j = 0; j < 300; ++j)
    {
        const double p = j * after.barStart(out.bars) / 300.;
        close(approximation.beatToSeconds(p), after.beatToSeconds(p), "portable SMF stepped timing", .00012);
    }
    Session only;
    accepted(arrangeSections(s, {"A"}, only));
    requireEdit(!only.loopEnabled, "removed loop disarmed");
    Session originalFrozen = s;
    originalFrozen.tracks[0].freeze = TrackFreeze{};
    Session sentinel;
    sentinel.name = "Unchanged";
    Session thawedIdentity;
    accepted(
        arrangeSections(originalFrozen, {"A", "B", "C", "D"}, thawedIdentity, FrozenSectionPolicy::thawInCopy));
    requireEdit(!thawedIdentity.tracks[0].freeze && originalFrozen.tracks[0].freeze &&
                    thawedIdentity.sectionOrders.size() == originalFrozen.sectionOrders.size(),
                "explicit thaw on identity preserves the original and plans");
    requireEdit(arrangeSections(originalFrozen, order, originalFrozen, FrozenSectionPolicy::thawInCopy).failed() &&
                    originalFrozen.tracks[0].freeze,
                "refuse destructive aliasing");
    requireEdit(arrangeSections(originalFrozen, order, sentinel).failed() && sentinel.name == "Unchanged",
                "reject frozen by default, atomic on failure");
    accepted(arrangeSections(originalFrozen, order, sentinel, FrozenSectionPolicy::thawInCopy));
    requireEdit(originalFrozen.tracks[0].freeze && !sentinel.tracks[0].freeze &&
                    sentinel.tracks[0].inserts[0].instanceId == audio.inserts[0].instanceId,
                "explicit thaw only in copy");
    requireEdit(arrangeSections(s, {"missing"}, sentinel).failed(), "unknown section guard");
    std::cout << "Section conductor / time-locked / warped comp wall-time peak error " << maxTime << " seconds.\n";
}
void continuous()
{
    Session s;
    s.bars = 4;
    s.sections = {section("A", 0), section("B", 4), section("C", 8), section("D", 12)};
    auto empty = s;
    empty.initialNumerator = 1;
    empty.initialDenominator = 4;
    reprojectTimeLockedClips(empty, ConductorMap(s));
    requireEdit(empty.bars == 13 && sectionMarkers::validate(empty).wasOk(),
                "shorter meter retains markers in an otherwise empty arrangement");
    auto t = makeTrack("midi", "Legato", 0);
    Clip phrase;
    phrase.beat = 3;
    phrase.length = 7;
    phrase.notes = {{60, 0, 6.8, .8f}};
    t.clips = {phrase};
    s.tracks = {t};
    Session r;
    accepted(arrangeSections(s, {"B", "C", "A"}, r));
    const auto &clips = r.tracks[0].clips;
    requireEdit(clips.size() == 2 && clips[0].beat == 0 && clips[0].length == 6,
                "adjacent B and C kept as one sustained clip");
    const auto n = clips[0].notes.front();
    close(n.length, 5.8, "continuous note has no retrigger at internal section edge");
}
void sharedExpression()
{
    Session source;
    source.bars = 3;
    source.sections = {section("One", 0), section("Two", 3.), section("Three", 6.)};
    auto track = makeTrack("midi", "Overlapping controllers", 0);
    Clip melody;
    melody.name = "Keys";
    melody.length = 8;
    melody.notes = {{56, 0, .8, .86f, 4, .62f}};
    melody.controls = {{MidiControlType::cc, 4, 74, 100, 2.5}, {MidiControlType::cc, 4, 74, 44, 4.}};
    Clip expression;
    expression.name = "Pedals";
    expression.length = 9;
    expression.controls = {{MidiControlType::cc, 4, 64, 127, .5},
                           {MidiControlType::cc, 4, 74, 60, 1.},
                           {MidiControlType::cc, 4, 64, 0, 5.}};
    track.clips = {melody, expression};
    source.tracks = {track};
    Session edited;
    accepted(arrangeSections(source, {"Two", "Two", "Three"}, edited));
    MidiTimeline timeline;
    timeline.build(edited.tracks[0].clips);
    for (double beat : {.1, 3.1})
    {
        auto states = timeline.controlsBefore(beat, false);
        requireEdit(std::any_of(states.begin(), states.end(),
                                [](const auto &c) { return c.channel == 4 && c.number == 74 && c.value == 100; }),
                    "latest shared control retained at repeat");
        const auto notes = timeline.notesInRange(beat, beat + .1);
        requireEdit(std::any_of(notes.begin(), notes.end(),
                                [](const auto &n)
                                {
                                    return n.pedalCarry && n.channel == 4 && n.pitch == 56 &&
                                           std::abs(n.releaseVelocity - .62f) < .0001;
                                }),
                    "voice latched by a different MIDI region");
    }
    auto caught = source;
    caught.tracks[0].clips[0].notes = {{65, .1, 6., .77f, 4, .58f}};
    caught.tracks[0].clips[1].controls = {{MidiControlType::cc, 4, 66, 127, .5},
                                          {MidiControlType::cc, 4, 66, 0, 7.}};
    accepted(midiComp::create(caught.tracks[0].clips[0]));
    Session newCatch;
    accepted(arrangeSections(caught, {"Two"}, newCatch));
    MidiTimeline reLatch;
    reLatch.build(newCatch.tracks[0].clips);
    const auto captured = reLatch.notesInRange(.25, .6);
    requireEdit(captured.size() == 1 && captured.front().sostenutoCapture &&
                    newCatch.tracks[0].clips.front().midiComp.takes.size() >= 1,
                "sostenuto caught in another region keeps original note and raw takes");
    auto states = timeline.controlsBefore(4.2, false);
    requireEdit(std::any_of(states.begin(), states.end(),
                            [](const auto &c) { return c.channel == 4 && c.number == 74 && c.value == 44; }),
                "shared CC owner resumed subsequent authored movement");
}
void audible(const File &folder)
{
    auto f = folder.getChildFile("Sources/Audio/Source.wav");
    auto writer = openWav(f, 48000, 2, 32);
    requireEdit(bool(writer), "reference source");
    AudioBuffer<float> scratch(2, 512);
    for (int base = 0; base < 4 * 48000; base += 512)
    {
        int count = std::min(512, 4 * 48000 - base);
        for (int i = 0; i < count; ++i)
        {
            double at = double(base + i) / 48000.;
            float v = float(.27 * std::sin(2. * MathConstants<double>::pi * (190 * at + 27 * at * at)) +
                            .08 * std::cos(3814. * at));
            scratch.setSample(0, i, v);
            scratch.setSample(1, i, -.61f * v);
        }
        requireEdit(writer->writeFromAudioSampleBuffer(scratch, 0, count), "fixture write");
    }
    writer.reset();
    Session s;
    s.folder = folder;
    s.bpm = 120;
    s.bars = 2;
    s.master = 1;
    s.renderBits = 32;
    s.sections = {section("A", 0), section("B", 1.25), section("C", 3.5), section("D", 6.)};
    auto t = makeTrack("audio", "Source", 0);
    t.gain = 1;
    Clip c;
    c.name = "audio";
    c.beat = 0;
    c.length = 8;
    c.file = "Sources/Audio/Source.wav";
    accepted(clipGain::setNode(c, -1, .5, -6, GainInterpolation::smooth, false, ConductorMap(s)));
    accepted(clipGain::setNode(c, -1, 6., 1.5, GainInterpolation::linearDb, false, ConductorMap(s)));
    t.clips = {c};
    s.tracks = {t};
    Engine e(false);
    std::vector<String> order{"C", "B", "C", "D", "A"};
    Session result;
    accepted(arrangeSections(s, order, result));
    File old = folder.getChildFile("Mixdowns/Before.wav"), now = folder.getChildFile("Mixdowns/Arranged.wav");
    accepted(e.exportAudio(s, old));
    accepted(e.exportAudio(result, now));
    AudioFormatManager fm;
    fm.registerBasicFormats();
    std::unique_ptr<AudioFormatReader> a(fm.createReaderFor(old)), b(fm.createReaderFor(now));
    requireEdit(a && b, "encoded source and arrangement");
    ConductorMap src(s), dst(result);
    double peak = 0.0;
    for (size_t i = 0; i < order.size(); ++i)
    {
        auto part = sectionMarkers::range(s, order[i]);
        const auto head = src.beatToFrame(part.getStart(), 48000), end = src.beatToFrame(part.getEnd(), 48000),
                   at = dst.beatToFrame(result.sections[i].beat, 48000);
        AudioBuffer<float> x(2, 1024), y(2, 1024);
        for (int64 j = 0; j < end - head; j += 1024)
        {
            int n = int(std::min<int64>(1024, end - head - j));
            requireEdit(a->read(&x, 0, n, head + j, true, true) && b->read(&y, 0, n, at + j, true, true),
                        "section audio read");
            for (int ch = 0; ch < 2; ++ch)
                for (int k = 0; k < n; ++k)
                    peak = std::max(peak, std::abs(double(x.getSample(ch, k)) - y.getSample(ch, k)));
        }
    }
    requireEdit(peak < 2.e-7, "directly rearranged PCM crop parity");
    std::cout << "Repeated PCM passage peak residual " << peak << ".\n";
    auto live = s;
    live.tracks[0].inserts = {{"eq"}};
    TrackFreeze print;
    accepted(e.freezeTrack(live, live.tracks[0].id, 1, 48000, .1, print));
    auto baked = live;
    baked.tracks[0].freeze = print;
    const auto media = folder.getChildFile(print.mainFile);
    requireEdit(media.existsAsFile() && folder.getChildFile(print.keyFile).existsAsFile(),
                "both frozen source taps exist");
    const auto originalSize = media.getSize();
    Session thawed, expected;
    accepted(arrangeSections(baked, order, thawed, FrozenSectionPolicy::thawInCopy));
    accepted(arrangeSections(live, order, expected));
    requireEdit(!thawed.tracks[0].freeze && baked.tracks[0].freeze &&
                    baked.tracks[0].freeze->mainSha256 == print.mainSha256 && media.getSize() == originalSize,
                "preserved real frozen project and print");
    auto thawedFile = folder.getChildFile("Mixdowns/Thawed rearrangement.wav"),
         liveFile = folder.getChildFile("Mixdowns/Live rearrangement.wav");
    accepted(e.exportAudio(thawed, thawedFile));
    accepted(e.exportAudio(expected, liveFile));
    std::unique_ptr<AudioFormatReader> tf(fm.createReaderFor(thawedFile)), lf(fm.createReaderFor(liveFile));
    requireEdit(tf && lf && tf->lengthInSamples == lf->lengthInSamples, "thawed print dimensions");
    for (int64 f = 0; f < tf->lengthInSamples; f += 512)
    {
        int n = int(std::min<int64>(512, tf->lengthInSamples - f));
        AudioBuffer<float> x(2, 512), y(2, 512);
        tf->read(&x, 0, n, f, true, true);
        lf->read(&y, 0, n, f, true, true);
        for (int ch = 0; ch < 2; ++ch)
            requireEdit(std::equal(x.getReadPointer(ch), x.getReadPointer(ch) + n, y.getReadPointer(ch)),
                        "thaw-in-copy live graph PCM equality");
    }
}
void loopTimeEdits(const File &dir)
{
    Session s;
    s.folder = dir.getChildFile("Loop time edit");
    s.bars = 3;
    s.bpm = 96.;
    s.tempos = {{0., 96, true}, {6., 150, false}, {8., 104, false}};
    s.sections = {section("Intro", 0.), section("Hook", 4.), section("End", 8.)};
    s.sectionOrders = {{"order", "Alternate", {"End", "Hook", "Intro", "End"}},
                       {"deleted", "Hook only", {"Hook"}}};
    s.loopStart = 2.5;
    s.loopEnd = 6.25;
    s.loopEnabled = true;
    auto midi = makeTrack("midi", "Performance", 0);
    Clip notes;
    notes.beat = 1.4;
    notes.length = 8.;
    notes.notes = {{48, .1, .4, .7f}, {52, 2.25, .5, .8f}, {55, 5.2, .31, .6f}};
    midi.clips = {notes};
    midi.automation = {{0., .29f, Interpolation::bezier, .22f, .83f}, {10., 1.1f}};
    s.tracks = {midi};
    accepted(saveSession(s));
    const auto originalFile = sessionFile(s), repeatPath = s.folder.getChildFile("Loop repeated.undercut");
    const auto originalText = originalFile.loadFileAsString();
    Session repeated, removed;
    accepted(sectionMarkers::publishLoopVersion(s, LoopTimeEdit::repeat, "Loop repeated", repeated, repeatPath));
    accepted(arrangeLoopTime(s, LoopTimeEdit::remove, removed));
    requireEdit(originalText == originalFile.loadFileAsString() && repeatPath.existsAsFile(),
                "loop repeat replaced the source instead of publishing its sibling");
    ConductorMap before(s), twice(repeated), shortened(removed);
    close(twice.barStart(repeated.bars), 15.75, "repeated beat extent");
    close(shortened.barStart(removed.bars), 8.25, "shortened beat extent");
    close(twice.beatToSeconds(10.) - twice.beatToSeconds(6.25), before.secondsBetween(2.5, 6.25),
          "repeated ramp duration");
    close(shortened.beatToSeconds(3.5) - shortened.beatToSeconds(2.5), before.secondsBetween(6.25, 7.25),
          "tempo after removed time");
    requireEdit(repeated.loopEnabled && repeated.loopStart == 6.25 && repeated.loopEnd == 10. && !removed.loopEnabled,
                "resulting loop handles follow the copied time");
    requireEdit(repeated.tracks.front().clips.size() == 2 && removed.tracks.front().clips.size() == 2 &&
                repeated.tracks.front().clips[1].id != repeated.tracks.front().clips[0].id,
                "time edit lost editable clip pieces");
    requireEdit(std::count_if(repeated.sections.begin(), repeated.sections.end(), [](const auto &marker) {
                    return marker.name == "Hook";
                }) == 2, "repeating loop time lost a named section");

    auto at = [](const auto &curve, double beat) {
        auto it = std::upper_bound(curve.begin(), curve.end(), beat, [](double b, const Point &point) { return b < point.beat; });
        const auto &left = *std::prev(it);
        return it == curve.end() ? left.value : automation::value(left, automation::arrival(*it),
                                                               (beat - left.beat) / (it->beat - left.beat));
    };
    for (auto pos : {2.51, 3.2, 4.415, 5.1, 6.245})
        close(at(repeated.tracks[0].automation, 6.25 + pos - 2.5), at(s.tracks[0].automation, pos),
              "repeated automation shape", 1.e-5);
    close(at(removed.tracks[0].automation, 2.8), at(s.tracks[0].automation, 6.55),
          "automation after removed time", 1.e-5);
    Session current;
    const auto unchanged = sessionSnapshotDigest(s);
    accepted(arrangeLoopTimeHere(s, LoopTimeEdit::remove, current));
    requireEdit(current.folder == s.folder && current.manifestName == s.manifestName && current.name == s.name &&
                    current.sections.size() == 2 && current.sections[0].id == "Intro" &&
                    current.sections[1].id == "End" && current.sections[1].beat == 4.25 &&
                    current.sectionOrders.size() == 1 && current.sectionOrders[0].id == "order" &&
                    current.sectionOrders[0].name == "Alternate" &&
                    current.sectionOrders[0].sections == std::vector<String>{"End", "Intro", "End"} &&
                    current.tempos.size() == removed.tempos.size() &&
                    current.tracks[0].automation == removed.tracks[0].automation &&
                    sessionSnapshotDigest(s) == unchanged && originalFile.loadFileAsString() == originalText,
                "in-place planning changed the project identity, retained order, conductor or source");
    auto frozen = s;
    frozen.tracks.front().freeze.emplace();
    const auto prior = sessionSnapshotDigest(current);
    requireEdit(arrangeLoopTimeHere(frozen, LoopTimeEdit::remove, current).failed() && sessionSnapshotDigest(current) == prior,
                "in-place plan modified a frozen project or replaced the prior candidate");
    auto whole = s;
    whole.loopStart = 0.; whole.loopEnd = -1.;
    requireEdit(arrangeLoopTime(whole, LoopTimeEdit::remove, removed).failed() && removed.tracks.size() == s.tracks.size() &&
                    arrangeLoopTimeHere(whole, LoopTimeEdit::remove, current).failed() && sessionSnapshotDigest(current) == prior,
                "removing the whole arrangement changed the prior output");
    auto head = s;
    head.loopStart = 0.;
    head.loopEnd = 5.;
    accepted(arrangeLoopTimeHere(head, LoopTimeEdit::remove, current));
    requireEdit(current.sections.size() == 2 && current.sections[0].id == "Hook" && current.sections[0].beat == 0. &&
                    current.sections[1].id == "End" && current.sections[1].beat == 3. &&
                    current.sectionOrders.size() == 2 && current.sectionOrders[0].sections == std::vector<String>{"End", "Hook", "End"},
                "Removing the introduction did not preserve the still-audible section at the new beat zero.");

    auto grouped = s;
    grouped.sections = {section("Intro", 0.), section("Loop In", 2.5), section("Hook", 4.),
                        section("Loop Out", 6.25), section("End", 8.)};
    grouped.sectionOrders[0].sections = {"Loop Out", "Hook", "Intro", "Loop In", "End", "Hook"};
    const auto groupId = Uuid().toString();
    auto addGrouped = [&](double beat, const String& trackName) {
        auto t = makeTrack("midi", trackName, int(grouped.tracks.size()));
        Clip c;
        c.beat = beat;
        c.length = .5;
        c.clipGroupId = groupId;
        t.clips.push_back(c);
        grouped.tracks.push_back(std::move(t));
    };
    addGrouped(7.5, "Tail first in track order");
    addGrouped(3., "A");
    addGrouped(5., "B");
    const auto originalGrouped = sessionSnapshotDigest(grouped);
    accepted(arrangeLoopTimeHere(grouped, LoopTimeEdit::repeat, current));
    requireEdit(current.folder == grouped.folder && current.manifestName == grouped.manifestName &&
                    current.name == grouped.name && current.sections.size() == 7 &&
                    current.sections[1].id == "Loop In" && current.sections[1].beat == 2.5 &&
                    current.sections[3].id != "Loop In" && current.sections[3].name == grouped.sections[1].name &&
                    current.sections[3].beat == 6.25 && current.sections[4].id != "Hook" &&
                    current.sections[4].name == grouped.sections[2].name && current.sections[4].beat == 7.75 &&
                    current.sections[5].id == "Loop Out" && current.sections[5].beat == 10. &&
                    current.sections[6].id == "End" && current.sections[6].beat == 11.75 &&
                    current.sectionOrders.size() == grouped.sectionOrders.size() &&
                    current.sectionOrders[0].id == grouped.sectionOrders[0].id &&
                    current.sectionOrders[0].name == grouped.sectionOrders[0].name &&
                    current.sectionOrders[0].sections == grouped.sectionOrders[0].sections &&
                    current.sectionOrders[1].sections == grouped.sectionOrders[1].sections,
                "In-place repetition changed the original markers, copied Loop Out, or retargeted a running order.");
    const auto& tail = current.tracks[1].clips.front();
    const auto& a = current.tracks[2].clips;
    const auto& b = current.tracks[3].clips;
    requireEdit(tail.beat == 11.25 && tail.clipGroupId == groupId && a.size() == 2 && b.size() == 2 &&
                    a.front().clipGroupId == groupId && b.front().clipGroupId == groupId &&
                    a.back().clipGroupId.isNotEmpty() && a.back().clipGroupId != groupId &&
                    a.back().clipGroupId == b.back().clipGroupId &&
                    sessionSnapshotDigest(grouped) == originalGrouped && originalFile.loadFileAsString() == originalText,
                "The repeated clip group remained linked to the original shifted tail or changed the source.");
    requireEdit(current.loopEnabled && current.loopStart == 6.25 && current.loopEnd == 10. &&
                    current.tracks.front().automation == repeated.tracks.front().automation,
                "The repeated span did not inherit the original automation and new loop bounds.");
}
} // namespace
void checkSectionEdits()
{
    Area area;
    clockAndTakes(area.f);
    continuous();
    sharedExpression();
    audible(area.f);
    loopTimeEdits(area.f);
}
} // namespace studio
