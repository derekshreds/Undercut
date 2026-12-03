#include "../Source/Engine/Render.h"
#include "../Source/UI/Studio.h"
#include "../Source/Model/MidiExpression.h"
#include <cmath>
#include <stdexcept>

namespace studio
{
namespace
{
using namespace juce;
using Frame = std::int64_t;
constexpr double rate = 48000., scale = 24000.;
constexpr int block = 128;
void expect(bool ok, const String &what)
{
    if (!ok)
        throw std::runtime_error(("Hot MIDI edit: " + what).toStdString());
}
std::vector<MidiMessage> changes(const Clip &before, const Clip &after, Frame at)
{
    MidiTimeline old, next;
    old.build({before});
    next.build({after});
    MidiBuffer out;
    auto compare = next.prepareReconciliation(old, old);
    compare(old, out, at, scale);
    std::vector<MidiMessage> result;
    for (const auto m : out)
    {
        expect(m.samplePosition == 0, "non-boundary edit");
        result.push_back(m.getMessage());
    }
    return result;
}
Clip clip()
{
    Clip c;
    c.length = 8.;
    c.notes = {{60, 0, 4, .7f, 2}, {67, .5, 1, .8f, 3}};
    c.controls = {{MidiControlType::channelPressure, 2, 0, 44, .25},
                  {MidiControlType::polyPressure, 2, 60, 30, .75}};
    return c;
}
void modelChecks()
{
    const auto base = clip();
    auto edit = base;
    edit.notes.push_back({78, 5, 1, .6f, 2});
    expect(changes(base, edit, 24000).empty(), "future note retriggered a sounding voice");
    edit = base;
    edit.notes[0].length = 5;
    expect(changes(base, edit, 24000).empty(), "future duration retriggered a sounding voice");
    edit = base;
    edit.notes.erase(edit.notes.begin());
    auto diff = changes(base, edit, 24000);
    expect(diff.size() == 1 && diff[0].isNoteOff() && diff[0].getNoteNumber() == 60 && diff[0].getChannel() == 2,
           "current note deletion");
    edit = base;
    edit.controls[0].value = 79;
    diff = changes(base, edit, 24000);
    expect(diff.size() == 1 && diff[0].isChannelPressure() && diff[0].getChannelPressureValue() == 79,
           "pressure edit disturbed notes");
    edit = base;
    edit.controls.clear();
    diff = changes(base, edit, 24000);
    expect(diff.size() == 2 && diff[0].isChannelPressure() && diff[0].getChannelPressureValue() == 0 &&
               diff[1].isAftertouch() && diff[1].getAfterTouchValue() == 0,
           "removed expression stuck");
    edit = base;
    edit.notes.push_back({72, .8, 1, .55f, 5});
    diff = changes(base, edit, 24000);
    expect(diff.size() == 1 && diff[0].isNoteOn() && diff[0].getChannel() == 5,
           "edited note spanning cursor was not chased");
    edit = base;
    edit.notes.push_back({72, .1, .2, .55f, 5});
    expect(changes(base, edit, 24000).empty(), "past note unexpectedly sounded");
    edit = base;
    edit.notes.push_back({72, 1., .3, .55f, 5});
    expect(changes(base, edit, 24000).empty(), "boundary note doubled ahead of its scheduled attack");
    edit = base;
    edit.notes[0].length = 1.;
    expect(changes(edit, base, 24000).empty(), "extending a boundary release disturbed the held key");
    edit = base;
    edit.notes[1].channel = 5;
    diff = changes(base, edit, 24000);
    expect(diff.size() == 2 && diff[0].isNoteOff() && diff[0].getChannel() == 3 && diff[1].isNoteOn() &&
               diff[1].getChannel() == 5,
           "channel remap left old voice or missed new voice");

    Clip pedal;
    pedal.length = 6;
    pedal.notes = {{60, 0, .4, .7f, 2}, {63, 0, .4, .75f, 2}, {67, 0, 3, .5f, 2}, {72, 0, 3, .5f, 3}};
    pedal.controls = {{MidiControlType::cc, 2, 64, 127, .1}, {MidiControlType::cc, 2, 64, 0, 2.}};
    edit = pedal;
    edit.notes.erase(edit.notes.begin());
    diff = changes(pedal, edit, 24000);
    expect(diff.size() == 4 && diff[0].isSustainPedalOff() && diff[1].isSustainPedalOn() && diff[2].isNoteOn() &&
               diff[2].getNoteNumber() == 63 && diff[3].isNoteOff() && diff[3].getNoteNumber() == 63,
           "selectively releasing a latched note did not preserve the other keys");
    edit = pedal;
    edit.notes[2].length = .5;
    diff = changes(pedal, edit, 24000);
    expect(diff.size() == 1 && diff[0].isNoteOff() && diff[0].getNoteNumber() == 67,
           "pedal handoff retriggered release");
    Clip zone = pedal;
    zone.controls = {{MidiControlType::cc, 1, 100, 6, 0},
                     {MidiControlType::cc, 1, 101, 0, 0},
                     {MidiControlType::cc, 1, 6, 3, 0},
                     {MidiControlType::cc, 1, 64, 127, .1},
                     {MidiControlType::cc, 1, 64, 0, 2}};
    zone.notes.push_back({70, 0, .4, .6f, 3});
    edit = zone;
    edit.notes.erase(edit.notes.begin());
    diff = changes(zone, edit, 24000);
    expect(diff.size() == 6 && diff[0].isSustainPedalOff() && diff[0].getChannel() == 1 &&
               diff[1].isSustainPedalOn() && diff[2].getNoteNumber() == 63 && diff[4].getNoteNumber() == 70,
           "manager pedal did not restore surviving latched members");
    Clip rpn;
    rpn.length = 4;
    rpn.controls = {{MidiControlType::cc, 2, 101, 0, 0},
                    {MidiControlType::cc, 2, 100, 0, 0},
                    {MidiControlType::cc, 2, 6, 24, .1}};
    edit = rpn;
    edit.controls.back().value = 12;
    diff = changes(rpn, edit, 24000);
    expect(diff.size() == 6 && diff[2].isControllerOfType(6) && diff[2].getControllerValue() == 12 &&
               diff[4].isControllerOfType(101) && diff[5].isControllerOfType(100),
           "RPN edit or selector restoration");
}
Session song(const String &external = {})
{
    Session s;
    s.bpm = 120;
    s.bars = 4;
    auto t = makeTrack("midi", "Held note", 0);
    t.instrument = "vector";
    t.instrumentPlugin.identifier = external.isEmpty() ? String("vector") : external;
    t.clips = {clip()};
    t.gain = .7f;
    auto other = makeTrack("midi", "Separate instrument", 1);
    other.instrument = "synth";
    other.instrumentPlugin.identifier = "synth";
    Clip hit;
    hit.length = 4;
    hit.notes = {{42, 0, .04f, .6f}};
    other.clips = {hit};
    auto room = makeTrack("return", "Reverb tail", 2);
    PluginSlot halo;
    halo.identifier = "reverb";
    room.inserts = {halo};
    other.sends.push_back({room.id, .75f, false, true});
    s.tracks = {t, other, room};
    return s;
}
} // namespace
void liveConductorSequences(AudioPluginFormatManager &formats, const KnownPluginList &known,
                            const String &external)
{
    const auto base = song(external);
    auto changed = base;
    changed.tempos = {{1.75, 90, false}, {3., 90, true}, {4., 132, false}};
    changed.meters = {{1, 7, 8, 0.}};
    auto source = base;
    source.tracks[0].clips[0].notes.push_back({79, 2.25, .45, .85f, 2});
    changed.tracks = source.tracks;
    AudioFormatManager files;
    files.registerBasicFormats();
    RenderGraph live(source, files, formats, known, rate, block, false),
        reference(changed, files, formats, known, rate, block, false);
    expect(live.errors.isEmpty() && reference.errors.isEmpty(), "tempo test devices");
    auto *synth = live.processor(0, -1);
    auto *tail = live.processor(2, 0);
    std::unique_ptr<AudioProcessorEditor> editor(synth->createEditorIfNeeded());
    AudioBuffer<float> a(2, block), b(2, block);
    float peak = 0, difference = 0;
    for (Frame f = 0; f < 86016; f += block)
    {
        if (f == 8192)
        {
            auto map = live.prepareConductor(changed, rate, block);
            expect(bool(map), "future conductor rejected");
            expect(map(f, true) == f, "future edit moved current sample");
            expect(synth == live.processor(0, -1) && tail == live.processor(2, 0) &&
                       editor.get() == synth->getActiveEditor(),
                   "conductor replaced a processor/editor");
        }
        live.render(a, f, block, true, nullptr, f == 0);
        reference.render(b, f, block, true, nullptr, f == 0);
        for (int ch = 0; ch < 2; ++ch)
            for (int i = 0; i < block; ++i)
            {
                difference = std::max(difference, std::abs(a.getSample(ch, i) - b.getSample(ch, i)));
                peak = std::max(peak, std::abs(a.getSample(ch, i)));
            }
    }
    expect(peak > .015 && difference < 2.e-6f,
           "future tempo/meter changed sound, tails or releases vs uninterrupted reference " +
               String(difference, 8));
    editor.reset();

    // Rebasing a past tempo change moves the transport's sample address, but not
    // the oscillator phase or envelope of an already-held note. Author the equivalent
    // future Note Off explicitly in the old clock to get an independent reference.
    auto held = song(external);
    held.tracks.resize(1);
    held.tracks[0].clips[0].controls.clear();
    auto &notes = held.tracks[0].clips[0].notes;
    notes = {{60, .125, 1.875, .75f, 2}};
    constexpr Frame cursor = 24576;
    const double beat = cursor / scale;
    auto slower = held;
    slower.bpm = 60; // Same score beat now lies at frame 49,152.
    auto authored = held;
    authored.tracks[0].clips[0].notes[0].length = (cursor + (2. - beat) * 48000.) / scale - .125;
    RenderGraph rebased(held, files, formats, known, rate, block, false),
        score(authored, files, formats, known, rate, block, false);
    Frame offset = 0;
    float rebaseError = 0;
    for (Frame f = 0; f < 86016; f += block)
    {
        if (f == cursor)
        {
            auto removed = held;
            removed.tracks[0].clips[0].notes.clear();
            auto remove = rebased.prepareMidiTrack(removed, removed.tracks[0].id, rate, block);
            expect(bool(remove), "pending clip edit");
            remove(f, true);
            auto change = rebased.prepareConductor(slower, rate, block);
            expect(bool(change), "past tempo edit");
            auto next = change(f, true);
            // A second map/MIDI swap before a render must still compare with the original sounding state.
            auto back = rebased.prepareConductor(held, rate, block);
            next = back(next, true);
            auto finalMap = rebased.prepareConductor(slower, rate, block);
            next = finalMap(next, true);
            auto update = rebased.prepareMidiTrack(slower, slower.tracks[0].id, rate, block);
            update(next, true);
            expect(next == 2 * cursor, "historical rebase missed the musical playhead");
            offset = next - f;
        }
        rebased.render(a, f + offset, block, true, nullptr, f == 0);
        score.render(b, f, block, true, nullptr, f == 0);
        for (int ch = 0; ch < 2; ++ch)
            for (int i = 0; i < block; ++i)
                rebaseError = std::max(rebaseError, std::abs(a.getSample(ch, i) - b.getSample(ch, i)));
    }
    expect(rebaseError < 2.e-6f,
           "past rebase disrupted held note or missed its new release " + String(rebaseError, 8));
    auto chord = held;
    chord.tracks[0].clips[0].notes = {{60, 0, 4, .75f, 1}, {64, 0, 4, .75f, 1}, {67, 0, 4, .75f, 1}};
    auto rit = chord;
    rit.bpm = 60;
    auto stepped = chord;
    stepped.tempos = {{beat, 60, false}};
    RenderGraph arp(chord, files, formats, known, rate, block, false),
        sounding(stepped, files, formats, known, rate, block, false);
    arp.processor(0, -1)->setCurrentProgram(22);
    sounding.processor(0, -1)->setCurrentProgram(22);
    float arpError = 0;
    offset = 0;
    for (Frame f = 0; f < 108032; f += block)
    {
        if (f == cursor)
        {
            auto commit = arp.prepareConductor(rit, rate, block);
            offset = commit(f, true) - f;
        }
        arp.render(a, f + offset, block, true, nullptr, f == 0);
        sounding.render(b, f, block, true, nullptr, f == 0);
        for (int c = 0; c < 2; ++c)
            for (int i = 0; i < block; ++i)
                arpError = std::max(arpError, std::abs(a.getSample(c, i) - b.getSample(c, i)));
    }
    expect(arpError < 2.e-6f, "arpeggiator restarted on a continuous musical cursor " + String(arpError, 8));
}

void checkMidiHotGraph(AudioPluginFormatManager &plugins, const KnownPluginList &known, const String &external)
{
    liveConductorSequences(plugins, known, external);
    auto a = song(external), b = a;
    // The control graph is fully prepared with the new future note before playback.
    Note future{78, 2., .5, .8f, 2};
    b.tracks[0].clips[0].notes.push_back(future);
    auto expected = b;
    expected.tracks[0].clips[0].controls.push_back({MidiControlType::channelPressure, 2, 0, 79, 16384. / scale});
    AudioFormatManager files;
    files.registerBasicFormats();
    RenderGraph live(a, files, plugins, known, rate, block, false),
        control(expected, files, plugins, known, rate, block, false);
    expect(live.errors.isEmpty() && control.errors.isEmpty(), "graph failed to load " + live.errors);
    auto *instrument = live.processor(0, -1);
    auto *other = live.processor(1, -1);
    auto *reverb = live.processor(2, 0);
    expect(instrument && other && reverb, "test processors missing");
    instrument->setCurrentProgram(18);
    control.processor(0, -1)->setCurrentProgram(18);
    std::unique_ptr<AudioProcessorEditor> editor(instrument->createEditorIfNeeded());
    expect(bool(editor), "instrument editor failed to open");
    AudioBuffer<float> x(2, block), y(2, block);
    float error = 0, level = 0, changeEnergy = 0;
    auto apply = [&](const Session &revised, Frame at) {
        auto commit = live.prepareMidiTrack(revised, a.tracks[0].id, rate, block);
        expect(bool(commit), "MIDI timeline update rejected");
        commit(at, true);
        expect(instrument == live.processor(0, -1) && other == live.processor(1, -1) &&
                   reverb == live.processor(2, 0) && editor.get() == instrument->getActiveEditor(),
               "processor or editor was replaced");
    };
    for (int frame = 0; frame < 65024; frame += block)
    {
        if (frame == 8192)
            apply(b, frame);
        if (frame == 12288)
        {
            auto removed = b;
            removed.tracks[0].clips[0].notes.erase(removed.tracks[0].clips[0].notes.begin());
            apply(removed, frame);
            apply(b, frame); // undo before the next callback must emit no spurious pair
        }
        if (frame == 16384)
        {
            b.tracks[0].clips[0].controls[0].value = 79;
            apply(b, frame);
        }
        if (frame == 53248)
        {
            auto removed = b;
            removed.tracks[0].clips[0].notes.erase(removed.tracks[0].clips[0].notes.begin());
            apply(removed, frame);
        }
        live.render(x, frame, block, true, nullptr, frame == 0);
        control.render(y, frame, block, true, nullptr, frame == 0);
        for (int c = 0; c < 2; ++c)
            for (int i = 0; i < block; ++i)
            {
                float d = std::abs(x.getSample(c, i) - y.getSample(c, i));
                if (frame < 53248)
                    error = std::max(error, d);
                else
                    changeEnergy += d;
            }
        level = std::max(level, x.getMagnitude(0, block));
    }
    expect(level > .01f && error < 2.e-6f,
           "held sound/reverb differed from uninterrupted reference " + String(error, 8));
    expect(changeEnergy > 1.f, "deleting the active note was inaudible");
    auto wrong = b;
    wrong.tracks[0].instrumentPlugin.identifier = "pad";
    expect(!live.prepareMidiTrack(wrong, wrong.tracks[0].id, rate, block),
           "instrument replacement accepted as MIDI-only");
    wrong = b;
    wrong.tracks[2].inserts.clear();
    expect(!live.prepareMidiTrack(wrong, wrong.tracks[0].id, rate, block),
           "unrelated routing topology was ignored");
    editor.reset();
}
void checkMidiHotStudio()
{
    const auto folder =
        File::getSpecialLocation(File::tempDirectory).getChildFile("UndercutMidiEdit-" + Uuid().toString());
    struct Cleanup
    {
        File folder;
        ~Cleanup()
        {
            folder.deleteRecursively();
        }
    } cleanup{folder};
    auto session = song();
    session.folder = folder;
    expect(createLayout(folder).wasOk() && saveSession(session).wasOk(), "UI fixture");
    Studio window(folder.getChildFile("Session.undercut"), folder);
    window.select(1);
    window.openEditor(-1);
    auto *device = window.editor.get();
    expect(device != nullptr, "independent device window");
    const auto id = window.session.tracks[0].id;
    auto &notes = window.session.tracks[0].clips[0].notes;
    const auto size = notes.size();
    notes.push_back({78, 5, .5, .65f});
    window.arrangement.onMidiPerformanceChange(id);
    expect(window.editor.get() == device && !window.undoStack.empty() &&
               window.undoStack.back().midiTrackId == id,
           "ordinary piano-roll commit rebuilt the studio");
    window.undo(false);
    expect(window.editor.get() == device && window.session.tracks[0].clips[0].notes.size() == size,
           "UI undo replaced an unrelated editor");
    window.undo(true);
    expect(window.editor.get() == device && window.session.tracks[0].clips[0].notes.size() == size + 1,
           "UI redo did not restore notes in place");
}
void withGeneratedAudioOutput(Engine &, const std::function<void(const std::function<AudioBuffer<float>()> &)> &);
void conductorAuditionAndWrite()
{
    Engine engine;
    auto s = song();
    s.tracks.resize(1);
    s.tracks[0].clips.clear();
    s.tracks[0].inserts = {{"eq"}};
    expect(engine.setSession(s).isEmpty(), "conductor controller setup");
    auto params = engine.parameters(0, 0);
    auto target = std::find_if(params.begin(), params.end(), [](const auto &p) { return p.name == "Output"; });
    expect(target != params.end(), "controller parameter");
    const auto id = target->id;
    s.tracks[0].inserts[0].midiBindings = {{target->id, target->name, target->index, 2, 21}};
    auto changed = s;
    changed.tempos = {{1.75, 88, false}};
    changed.initialNumerator = 3;
    changed.initialDenominator = 4;
    withGeneratedAudioOutput(engine, [&](const auto &cycle) {
        expect(engine.setSession(s).isEmpty(), "bound conductor setup");
        auto token = engine.beginNoteAudition(s.tracks[0].id, 64, 2, .8f);
        expect(token > 0, "preview failed");
        for (int i = 0; i < 20; ++i)
            cycle();
        expect(engine.setConductor(changed), "stopped conductor edit");
        AudioBuffer<float> playing;
        for (int i = 0; i < 110; ++i)
            playing = cycle();
        expect(playing.getRMSLevel(0, 0, playing.getNumSamples()) > .002,
               "clock commit interrupted held stopped preview");
        engine.endNoteAudition(token);
        for (int i = 0; i < 480; ++i)
            playing = cycle();
        expect(playing.getMagnitude(0, playing.getNumSamples()) < .001,
               "preview token no longer released its key after conductor edit");
        engine.watchParameters(0, 0);
        engine.setAutomationWriteMode(AutomationWriteMode::touch);
        engine.play();
        auto previous = engine.parameters(0, 0);
        auto p = std::find_if(previous.begin(), previous.end(), [&](const auto &x) { return x.id == id; });
        const int pickup = roundToInt(p->value * 127.);
        auto send = [&](int value) {
            engine.sendMidiInput(MidiMessage::controllerEvent(2, 21, value));
            cycle();
        };
        send(pickup);
        send(pickup > 60 ? pickup - 10 : pickup + 10);
        auto first = engine.drainParameterTouches();
        expect(std::any_of(first.begin(), first.end(),
                           [](const auto &t) { return t.rolling && t.hardware && t.gestureStart; }),
               "hardware gesture did not start");
        expect(engine.setConductor(s), "rolling conductor edit");
        auto between = engine.drainParameterTouches();
        expect(
            std::none_of(between.begin(), between.end(), [](const auto &t) { return t.passEnd || t.gestureEnd; }),
            "conductor ended a live CC punch");
        send(pickup > 60 ? pickup - 18 : pickup + 18);
        auto next = engine.drainParameterTouches();
        expect(std::any_of(next.begin(), next.end(),
                           [](const auto &t) {
                               return t.rolling && t.hardware && !t.gestureStart && !t.gestureEnd && !t.passEnd;
                           }),
               "CC write gesture failed to continue");
        engine.stop();
        engine.clearParameterWatch();
    });
}

void checkMidiHotEdits()
{
    modelChecks();
    checkMidiHotStudio();
    conductorAuditionAndWrite();
    AudioPluginFormatManager formats;
    KnownPluginList known;
    checkMidiHotGraph(formats, known, {});
    auto s = song();
    Engine e;
    expect(e.setSession(s).isEmpty(), "host graph setup");
    auto editor = e.createEditor(0, -1);
    expect(bool(editor), "Engine editor creation");
    s.tracks[0].clips[0].notes.push_back({71, 3, .5f, .8f});
    expect(e.updateMidiTrack(s, s.tracks[0].id) && editor->getAudioProcessor()->getActiveEditor() == editor.get(),
           "Engine entry replaced the instrument");
}
} // namespace studio
