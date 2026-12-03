#include "../Source/Engine/Engine.h"
#include "../Source/Model/MidiExpression.h"
#include "../Source/UI/MidiEditor.h"
#include <filesystem>
#include <stdexcept>
namespace studio
{
void withGeneratedMidiOutput(Engine &, const std::function<void(const std::function<void()> &)> &);
namespace
{
using namespace juce;
void need(bool condition, const String &why)
{
    if (!condition)
        throw std::runtime_error(("MIDI performance: " + why).toStdString());
}
template <class T> T &child(Component &parent, const String &title)
{
    for (auto *c : parent.getChildren())
        if (auto *p = dynamic_cast<T *>(c); p && p->getTitle() == title)
            return *p;
    throw std::runtime_error(("Missing control " + title).toStdString());
}
void drag(Component &c, juce::Point<float> a, juce::Point<float> b, int mods = 0)
{
    auto t = Time::getCurrentTime();
    auto event = [&](juce::Point<float> p, int m, bool move) {
        return MouseEvent(Desktop::getInstance().getMainMouseSource(), p, ModifierKeys(m), 1, 0, 0, 0, 0, &c,
                          &c, t, a, t, 1, move);
    };
    c.mouseDown(event(a, mods | ModifierKeys::leftButtonModifier, false));
    if (a != b)
        c.mouseDrag(event(b, mods | ModifierKeys::leftButtonModifier, true));
    c.mouseUp(event(b, mods, a != b));
}
void noteSendWindows()
{
    Session song;
    auto track = makeTrack("midi", "Saw", 0);
    Clip clip;
    clip.beat = 8.;
    clip.length = 4.;
    clip.notes = {{31, .5, .25, .8f, 2}, {32, 1.75, .5, .8f, 9}, {31, 3.75, .5, .8f, 2}};
    track.clips.push_back(clip);
    song.tracks.push_back(track);
    MidiEditor roll(song, track.id, 0, [] {}, [] {}, [](double) {});
    roll.setVisible(true);
    std::vector<sendThrows::Window> chosen;
    roll.setSendThrowCallback([&](std::vector<sendThrows::Window> windows) { chosen = std::move(windows); });
    auto &button = child<Button>(roll, "Write send throw from selected notes");
    need(!button.isEnabled(), "FX throw was enabled without selected notes");
    auto &showAll = child<Button>(roll, "Show notes on all channels");
    showAll.setToggleState(false, dontSendNotification);
    showAll.onClick();
    for (auto* component : roll.getChildren())
        if (auto *lane = dynamic_cast<MidiPerformanceLane*>(component); lane && lane->isVisible())
            lane->keyPressed(KeyPress('A', ModifierKeys::commandModifier, 0));
    roll.setSize(530, 300);
    need(button.isEnabled() && roll.getComponentAt(button.getBounds().getCentre()) == &button,
         "Selected-note FX throw was unavailable in the compact piano roll");
    button.onClick();
    need(chosen.size() == 2 && chosen[0].track == track.id && chosen[1].track == track.id &&
         chosen[0].beats == Range<double>(8.5, 8.75) && chosen[1].beats == Range<double>(11.75, 12.),
         "FX throw included a hidden channel or missed the clip boundary or arrangement offset");
}
void noteReferences()
{
    Session song;
    auto melody = makeTrack("midi", "Saw hook", 0);
    auto bass = makeTrack("midi", "Bass", 1);
    auto file = makeTrack("audio", "Drums", 2);
    bass.mute = true; // A guide track is still visible when selected as reference.
    Clip target;
    target.beat = 8.;
    target.length = 8.;
    target.notes = {{58, 1., .5, .8f}};
    Clip early;
    early.beat = 6.;
    early.length = 4.;
    early.notes = {{31, 1.5, 2., .8f}, {34, 3.5, 2., .8f}, {37, 4., .5, .8f}};
    Clip late;
    late.beat = 14.;
    late.length = 6.;
    late.notes = {{53, 1.5, 2., .8f}};
    late.notes[0].soundingLimit = 1.75;
    melody.clips = {target};
    bass.clips = {early, late};
    file.clips = {early};
    song.tracks = {melody, bass, file};
    const StringArray references{melody.id, bass.id, file.id, "deleted-track"};
    const auto projected = midiReferenceNotes::project(song, melody.id, target, references);
    need(projected.size() == 1 && projected[0].name == "Bass" && projected[0].notes.size() == 3,
         "Reference notes included the edited track or non-MIDI clips, or dropped the muted guide");
    const auto &notes = projected[0].notes;
    need(notes[0].pitch == 31 && notes[0].beats == Range<double>(0., 1.5) &&
         notes[1].pitch == 34 && notes[1].beats == Range<double>(1.5, 2.) &&
         notes[2].pitch == 53 && notes[2].beats == Range<double>(7.5, 7.75),
         "Reference note lost a held start, clip trim or explicit comp end");
    int edits = 0;
    MidiEditor editor(song, melody.id, 0, [&] { ++edits; }, [] {}, [](double) {});
    editor.setSize(530, 300);
    editor.setVisible(true);
    editor.setReferenceContext({references, {}});
    auto& button = child<Button>(editor, "Piano-roll reference notes");
    need(button.isVisible() && editor.getComponentAt(button.getBounds().getCentre()) == &button &&
         button.getButtonText() == "References (1)" && edits == 0 && song.tracks[0].clips[0].notes.size() == 1 &&
         song.tracks[1].clips[0].notes.size() == 3,
         "The compact reference control counted invalid tracks, overlapped controls or edited the arrangement");
}
void chordReferences()
{
    using namespace midiReferenceNotes;
    Layer keys{"Keys", Colours::orange, {
        {50, {0., 1.}}, {53, {.02, 1.}}, {57, {.04, 1.}}, {60, {.06, 1.}}, {62, {.06, 1.}},
        {50, {1., 2.}}, {55, {1., 2.}}, {59, {1., 2.}}, {65, {1., 2.}},
        {50, {2., 2.5}}, {57, {2., 2.5}}
    }};
    const auto guide = chords(keys);
    need(guide.size() == 2 && guide[0].beats == Range<double>(.06, 1.) && guide[0].name.contains("Dm7") &&
         guide[0].notes.contains("D3") && guide[0].notes.contains("D4") &&
         guide[1].beats == Range<double>(1., 2.) && guide[1].name == "G7/D",
         "The chord guide mislabeled a strum, inversion, octave doubling or two-note figure");
}
void noteArticulation()
{
    Clip c;
    c.length = 4.;
    c.notes = {{60, .2, .8, .73f, 2, .27f}, {64, .2, .5, .6f, 2},
               {60, 1.4, .32, .8f, 2}, {60, .9, .19, .7f, 9}, {67, 2.4, .5, .72f, 2},
               {67, 0, .1, .6f, 2, .21f, true}};
    c.controls = {{MidiControlType::polyPressure, 2, 60, 73, .60}, {MidiControlType::cc, 2, 11, 62, .55}};
    const auto before = c;
    need(midi::articulate(c, {0, 1, 5}, midi::LengthEdit::gate, 50.), "Gate did not scale the selected chord");
    need(c.notes[0].beat == .2 && c.notes[0].length == .4 && c.notes[1].length == .25 &&
         c.notes[2].length == .32 && c.notes[5].length == .1 && c.notes[0].releaseVelocity == .27f &&
         std::abs(c.controls[0].beat - .4) < 1.e-8 && c.controls[1].beat == .55,
         "Gate moved note starts, other notes, pedals or unlinked expression");
    auto longGate = before;
    need(midi::articulate(longGate, {0}, midi::LengthEdit::gate, 400.) &&
         std::abs(longGate.notes[0].beat + longGate.notes[0].length - 1.4) < 1.e-8,
         "Gate overran a retrigger on the same channel and key");
    auto legato = before;
    legato.notes[1].soundingLimit = .91;
    need(midi::articulate(legato, {0, 1, 4}, midi::LengthEdit::legato) &&
         std::abs(legato.notes[0].length - 1.2) < 1.e-8 && std::abs(legato.notes[1].length - .71) < 1.e-8 &&
         legato.notes[4].length == .5 && legato.notes[3].length == .19 &&
         std::abs(legato.controls.back().beat - .8) < 1.e-8,
         "Legato lost a chord grouping, channel boundary, clipped note limit or linked pressure");
    need(!midi::articulate(legato, {0}, midi::LengthEdit::gate, 100.) &&
         !midi::articulate(legato, {0}, midi::LengthEdit::gate, std::numeric_limits<double>::quiet_NaN()),
         "A no-op or malformed gate created an edit");

    Session s;
    auto track = makeTrack("midi", "Compact articulation", 0);
    track.clips.push_back(legato);
    s.tracks.push_back(track);
    MidiEditor roll(s, track.id, 0, [] {}, [] {}, [](double) {});
    roll.setSize(530, 300);
    roll.setVisible(true);
    auto &length = child<Button>(roll, "Note length tools");
    auto &scale = child<Button>(roll, "Edit piano-roll scale guide");
    need(length.isEnabled() && roll.getComponentAt(length.getBounds().getCentre()) == &length &&
         !length.getBounds().intersects(scale.getBounds()) && scale.getWidth() > 35,
         "Note length or scale control is obscured in the compact piano roll");
}
void noteStretchTiming()
{
    Clip source;
    source.beat = 36.3719;
    source.length = 4.;
    source.notes = {{41, .38126, .27, .82f, 3, .27f}, {43, 1.11837, .3625, .72f, 3, .34f},
                    {41, .721, .14, .59f, 9, .11f}};
    source.notes[1].soundingLimit = 1.5837;
    source.controls = {{MidiControlType::cc, 1, 101, 0, .012}, {MidiControlType::cc, 1, 100, 6, .012},
                       {MidiControlType::cc, 1, 6, 3, .012}, {MidiControlType::pitchBend, 3, 0, 8826, .4217},
                       {MidiControlType::channelPressure, 3, 0, 57, .4705}, {MidiControlType::polyPressure, 3, 41, 81, .5301},
                       {MidiControlType::cc, 3, 11, 55, .57}, {MidiControlType::pitchBend, 9, 0, 9131, .791},
                       {MidiControlType::cc, 3, 74, 97, 1.3225}};
    const auto before = source;
    const auto at = [&](double beat, double factor) { return before.notes.front().beat + (beat - before.notes.front().beat) * factor; };
    const std::set<int> selection{0, 1};
    bool changed = false;
    auto stretched = source;
    need(midi::stretchTiming(stretched, selection, 162.5, changed).wasOk() && changed &&
         stretched.beat == source.beat && stretched.length == source.length && stretched.notes.size() == 3,
         "phrase stretch failed or changed the clip window");
    for (size_t i = 0; i < 2; ++i)
    {
        const auto& a = stretched.notes[i];
        const auto& b = source.notes[i];
        need(std::abs(a.beat - at(b.beat, 1.625)) < 1.e-11 && std::abs(a.length - b.length * 1.625) < 1.e-11 &&
             a.pitch == b.pitch && a.channel == b.channel && a.velocity == b.velocity && a.releaseVelocity == b.releaseVelocity,
             "stretch lost exact off-grid placement, release velocity, or channel and pitch");
    }
    need(stretched.notes[2].beat == source.notes[2].beat && stretched.notes[2].length == source.notes[2].length &&
         std::abs(stretched.notes[1].soundingLimit - at(source.notes[1].soundingLimit, 1.625)) < 1.e-11,
         "stretch moved an unselected note or lost the sounding limit");
    for (size_t i = 0; i < source.controls.size(); ++i)
    {
        const auto& old = source.controls[i];
        const double expected = (i >= 3 && i <= 5) || i == 8 ? at(old.beat, 1.625) : old.beat;
        need(std::any_of(stretched.controls.begin(), stretched.controls.end(), [&](const auto& c) {
                 return c.type == old.type && c.channel == old.channel && c.number == old.number &&
                        c.value == old.value && std::abs(c.beat - expected) < 1.e-11;
             }), "a selected note lost its MPE or poly pressure, or a channel-wide control moved");
    }

    auto blocked = source;
    blocked.notes.push_back({45, 1.61, .20, .7f, 3});
    const auto blockedBefore = blocked;
    need(midi::stretchTiming(blocked, selection, 162.5, changed).failed() && !changed &&
         midiComp::sameVisiblePerformance(blocked, blockedBefore), "ambiguous MPE ownership committed part of an edit");
    auto outside = source;
    outside.notes[1].beat = 3.;
    outside.notes[1].soundingLimit = -1.;
    const auto outsideBefore = outside;
    need(midi::stretchTiming(outside, selection, 200., changed).failed() && !changed &&
         midiComp::sameVisiblePerformance(outside, outsideBefore), "a stretch past the clip end committed part of an edit");
    need(midi::stretchTiming(source, selection, 100., changed).wasOk() && !changed &&
         midiComp::sameVisiblePerformance(source, before), "a 100% stretch created a redundant edit");

    need(midiComp::create(source).wasOk(), "could not create the original editable take");
    MidiTake alternate;
    alternate.name = "Alternate ending";
    alternate.length = 4.;
    alternate.notes = {{46, 3.4, .3, .78f, 9, .3f}};
    String alternateId;
    need(midiComp::addTake(source, alternate, &alternateId).wasOk() &&
         midiComp::selectRange(source, alternateId, 3.25, 4.).wasOk(), "could not create the hybrid comp");
    const auto oldComp = source;
    std::set<int> compSelection;
    for (size_t i = 0; i < source.notes.size(); ++i)
        if (source.notes[i].channel == 3) compSelection.insert(int(i));
    const auto result = midi::stretchTiming(source, compSelection, 50., changed);
    need(result.wasOk() && changed && source.midiComp.takes.size() == 4 &&
         source.midiComp.takes[0].id == oldComp.midiComp.takes[0].id &&
         source.midiComp.takes[1].id == alternateId && source.midiComp.takes.back().edited &&
         std::any_of(source.notes.begin(), source.notes.end(), [](const auto& note) { return note.channel == 9 && note.pitch == 46; }) &&
         midiComp::validate(source).wasOk(), "stretch replaced a recorded take or lost the comp ending: " + result.getErrorMessage());
    const auto beforeEdit = source.midiComp.takes[2].id;
    need(midiComp::selectWhole(source, beforeEdit).wasOk() && midiComp::sameVisiblePerformance(source, oldComp),
         "the pre-edit hybrid comp was not recoverable");
}
void noteRepeats()
{
    Clip source;
    source.beat = 37.11111;
    source.length = 4.;
    source.notes = {{41, .38126, .95, .82f, 3, .27f}, {41, .42, .6, .41f, 9, .15f}};
    source.controls = {{MidiControlType::polyPressure, 3, 41, 76, .703},
                       {MidiControlType::cc, 3, 11, 48, 1.12},
                       {MidiControlType::pitchBend, 9, 0, 8432, 1.61}};
    need(midiComp::create(source).wasOk(), "could not prepare editable source take");
    const auto& original = source.notes.front();
    auto take = source;
    std::set<int> selected{0};
    need(midi::repeatWithinNotes(take, selected, 3).wasOk() && selected == std::set<int>{0, 1, 2} &&
             take.notes.size() == 4 && take.length == source.length && take.id == source.id &&
             take.notes.back().channel == 9 && take.notes.back().beat == source.notes.back().beat &&
             take.midiComp.takes.size() == 2 && take.midiComp.takes.front().id == source.midiComp.takes.front().id &&
             take.midiComp.takes.front().notes.size() == source.notes.size() && midiComp::validate(take).wasOk(),
         "repeats changed the clip, hidden channel or source take");
    for (int i = 0; i < 3; ++i)
    {
        const auto& hit = take.notes[size_t(i)];
        need(std::abs(hit.beat - (original.beat + original.length * i / 3.)) < 1.e-10 &&
                 std::abs(hit.length - original.length / 3.) < 1.e-10 && hit.pitch == original.pitch &&
                 hit.channel == original.channel && hit.velocity == original.velocity &&
                 hit.releaseVelocity == original.releaseVelocity,
             "repeat lost thirds, velocity or note identity");
    }
    need(take.controls.size() == source.controls.size() &&
             std::equal(take.controls.begin(), take.controls.end(), source.controls.begin(),
                 [](const MidiControl& a, const MidiControl& b) {
                     return a.type == b.type && a.beat == b.beat && a.channel == b.channel &&
                            a.number == b.number && a.value == b.value && a.restoreSostenuto == b.restoreSostenuto;
                 }),
         "a repeated note moved or duplicated pressure, pitch bend or channel CC");

    MidiTimeline timeline;
    timeline.build({take});
    constexpr double framesPerBeat = 24000.;
    const auto base = int64(std::floor(take.beat * framesPerBeat));
    MidiBuffer played;
    timeline.render(played, base, 48000, framesPerBeat, false);
    std::vector<std::pair<int, bool>> edges;
    for (const auto item : played)
    {
        const auto msg = item.getMessage();
        if (msg.getChannel() == original.channel && (msg.isNoteOn() || msg.isNoteOff()) &&
            msg.getNoteNumber() == original.pitch)
            edges.emplace_back(item.samplePosition, msg.isNoteOn());
    }
    std::vector<std::pair<int, bool>> wanted;
    for (int i = 0; i < 3; ++i)
    {
        const auto frame = [&](int part) {
            return int(std::llround((take.beat + original.beat + original.length * part / 3.) * framesPerBeat) - base);
        };
        wanted.emplace_back(frame(i), true);
        wanted.emplace_back(frame(i + 1), false);
    }
    need(edges == wanted, "playback did not send the old note off before each repeated attack");
    auto blocked = source;
    auto overlap = original;
    overlap.beat += .4;
    blocked.notes.push_back(overlap);
    selected = {0};
    need(midi::repeatWithinNotes(blocked, selected, 4).failed() && blocked.notes.size() == 3 && selected == std::set<int>{0},
         "repeats partially edited overlapping notes");
    blocked = source;
    blocked.notes[0].pedalCarry = true;
    need(midi::repeatWithinNotes(blocked, selected, 2).failed() && blocked.notes.size() == 2 &&
             blocked.notes[0].pedalCarry && selected == std::set<int>{0},
         "repeats changed a held note entering a take boundary");

    Session song;
    auto track = makeTrack("midi", "Bass repeats", 0);
    track.clips.push_back(source);
    song.tracks.push_back(track);
    int edits = 0;
    std::optional<Clip> history;
    MidiEditor roll(song, track.id, 0, [&] { ++edits; history = source; }, [] {}, [](double) {}, [&](bool redo) {
        if (redo || !history) return;
        song.tracks[0].clips[0] = std::move(*history);
        history.reset();
    });
    roll.setSize(530, 300);
    roll.setVisible(true);
    const auto repeat = KeyPress('B', ModifierKeys::commandModifier, 0);
    need(!roll.keyPressed(repeat) && edits == 0, "shortcut edited the clip without a selected note");
    child<ComboBox>(roll, "Edit MIDI channel").setSelectedId(3, sendNotificationSync);
    auto& channels = child<Button>(roll, "Show notes on all channels");
    channels.setToggleState(false, dontSendNotification);
    channels.onClick();
    roll.keyPressed(KeyPress('A', ModifierKeys::commandModifier, 0));
    auto& length = child<Button>(roll, "Note length tools");
    need(length.isEnabled() && roll.getComponentAt(length.getBounds().getCentre()) == &length,
         "the repeat menu is inaccessible in the compact piano roll");
    need(roll.keyPressed(repeat) && edits == 1 && song.tracks[0].clips[0].notes.size() == 3 &&
             song.tracks[0].clips[0].notes.back().channel == 9,
         "the shortcut failed to repeat only the selected note as one edit");
    roll.keyPressed(KeyPress('Z', ModifierKeys::commandModifier, 0));
    need(!history && midiComp::sameVisiblePerformance(song.tracks[0].clips[0], source) &&
             song.tracks[0].clips[0].midiComp.takes.size() == 1,
         "one undo did not restore the original notes and take");
}

void remapVelocityRange()
{
    Session song;
    song.folder = File(String::fromUTF8(std::filesystem::temp_directory_path().u8string().c_str()))
        .getChildFile("Undercut velocity remap-" + Uuid().toString());
    ScopeGuard cleanup{[&] { song.folder.deleteRecursively(); }};
    auto channel = makeTrack("midi", "Chromatic sampler", 0);
    Clip original;
    original.notes = {{36, 0., .25, 32.f / 127.f, 3, .2f},
                      {38, .75, .625, 64.f / 127.f, 3, .35f},
                      {36, 1.5, .375, 96.f / 127.f, 3, .44f},
                      {42, 1.5, .125, 118.f / 127.f, 9, .6f}};
    original.controls = {{MidiControlType::polyPressure, 3, 38, 68, 1.},
                         {MidiControlType::cc, 9, 1, 71, 1.25}};
    channel.clips.push_back(original);
    song.tracks.push_back(channel);
    int edits = 0;
    std::optional<Clip> history;
    auto& clip = song.tracks.front().clips.front();
    MidiEditor roll(song, channel.id, 0, [&] { ++edits; history = original; }, [] {}, [](double) {},
                    [&](bool redo) { if (!redo && history) clip = std::move(*std::exchange(history, {})); });
    roll.setSize(530, 300);
    roll.setVisible(true);
    auto& lane = child<MidiPerformanceLane>(roll, "MIDI performance lane");
    auto& range = child<Button>(lane, "Remap selected note velocity range");
    need(!range.isEnabled(), "velocity range was enabled without a selection");
    child<ComboBox>(roll, "Edit MIDI channel").setSelectedId(3, sendNotificationSync);
    auto& all = child<Button>(roll, "Show notes on all channels");
    all.setToggleState(false, dontSendNotification);
    all.onClick();
    lane.keyPressed(KeyPress('A', ModifierKeys::commandModifier, 0));
    need(range.isEnabled() && range.isVisible() && range.onClick &&
             lane.getComponentAt(range.getBounds().getCentre()) == &range,
         "velocity range is unreachable at the compact piano-roll size");
    range.onClick();
    Component::SafePointer<AlertWindow> form(dynamic_cast<AlertWindow*>(Component::getCurrentlyModalComponent()));
    need(form && form->getTextEditorContents("minimum") == "32" && form->getTextEditorContents("maximum") == "96",
         "velocity range included a hidden channel or omitted the authored endpoints");
    ScopeGuard dismiss{[&] { if (form) { form->exitModalState(0); form->setVisible(false); } }};
    auto* apply = form->getButton("Apply");
    need(apply && apply->onClick, "the velocity range form cannot be applied");
    form->getTextEditor("minimum")->setText("100");
    form->getTextEditor("maximum")->setText("20");
    apply->onClick();
    need(midiComp::sameVisiblePerformance(clip, original) && edits == 0 && form->isCurrentlyModal(),
         "an invalid range committed or dismissed the input fields");
    form->getTextEditor("minimum")->setText("38");
    form->getTextEditor("maximum")->setText("92");
    apply->onClick();
    const auto value = [&](int i) { return roundToInt(clip.notes[size_t(i)].velocity * 127.f); };
    need(edits == 1 && value(0) == 38 && value(1) == 65 && value(2) == 92 && value(3) == 118,
         "range remap lost a relative accent or edited a hidden channel");
    auto expected = original;
    for (int i = 0; i < 3; ++i)
        expected.notes[size_t(i)].velocity = value(i) / 127.f;
    need(midiComp::sameVisiblePerformance(clip, expected), "range remap changed timing or MIDI expression");
    Session reopened;
    need(saveSession(song).wasOk() && loadSession(sessionFile(song), reopened).wasOk() &&
             midiComp::sameVisiblePerformance(reopened.tracks.front().clips.front(), expected),
         "the saved notes lost their velocity range");
    lane.keyPressed(KeyPress('Z', ModifierKeys::commandModifier, 0));
    need(!history && midiComp::sameVisiblePerformance(clip, original), "one undo did not restore the original accents");
    child<ComboBox>(lane, "Performance lane").setSelectedId(2, sendNotificationSync);
    need(!range.isVisible(), "release velocity showed the attack range command");
}

void swapPadRows()
{
    Clip original;
    original.beat = 8.125;
    original.length = 8.;
    original.notes = {{36, .25, .5, .82f, 3, .28f}, {36, 2.125, .375, .63f, 3, .31f},
                      {38, 1.25, .5, .91f, 3, .13f}, {36, .125, .6, .37f, 9, .23f},
                      {38, .75, .375, .68f, 9, .44f}};
    original.notes[1].soundingLimit = 3.5;
    original.controls = {{MidiControlType::polyPressure, 3, 36, 79, .125},
                         {MidiControlType::polyPressure, 3, 38, 21, .125},
                         {MidiControlType::cc, 3, 36, 67, .125},
                         {MidiControlType::polyPressure, 9, 36, 69, .5},
                         {MidiControlType::polyPressure, 3, 36, 86, 2.25},
                         {MidiControlType::pitchBend, 3, 0, 8772, 2.5}};
    need(midiComp::create(original).wasOk(), "could not prepare the editable pad take");

    auto exchange = [](Clip& c, int a, int b, int channel = 3) {
        for (auto& n : c.notes)
            if (n.channel == channel && (n.pitch == a || n.pitch == b))
                n.pitch = n.pitch == a ? b : a;
        for (auto& m : c.controls)
            if (m.channel == channel && m.type == MidiControlType::polyPressure && (m.number == a || m.number == b))
                m.number = m.number == a ? b : a;
    };
    auto swapped = original;
    exchange(swapped, 36, 38);
    auto moved = swapped;
    exchange(moved, 38, 40);
    auto bothExpected = swapped;
    exchange(bothExpected, 36, 38, 9);
    auto both = original;
    need(midiEdit::swapPitchRows(both, 36, 38, {3, 9}).wasOk() && midiComp::sameVisiblePerformance(both, bothExpected),
         "complete row exchange lost a represented MIDI channel");

    auto invalid = original;
    need(midiEdit::swapPitchRows(invalid, 35, 36, {3}).failed() &&
             midiEdit::swapPitchRows(invalid, 36, 36, {3}).failed() &&
             midiComp::sameVisiblePerformance(invalid, original),
         "an empty or identical row changed the performance");

    Session song;
    auto track = makeTrack("midi", "Pad patterns", 0);
    track.clips.push_back(original);
    song.tracks.push_back(track);
    auto& live = song.tracks.front().clips.front();
    auto last = live;
    std::vector<Clip> history;
    MidiEditor roll(song, track.id, 0, [&] { history.push_back(last); last = live; }, [] {}, [](double) {}, [&](bool redo) {
        if (redo || history.empty()) return;
        live = std::move(history.back());
        history.pop_back();
        last = live;
    });
    roll.setSize(530, 300);
    roll.setVisible(true);
    child<ComboBox>(roll, "Edit MIDI channel").setSelectedId(3, sendNotificationSync);
    auto& channels = child<Button>(roll, "Show notes on all channels");
    channels.setToggleState(false, dontSendNotification);
    channels.onClick();
    ScrollBar *h = nullptr, *v = nullptr;
    for (auto* control : roll.getChildren())
        if (auto* bar = dynamic_cast<ScrollBar*>(control))
            (bar->isVertical() ? v : h) = bar;
    need(h && v, "piano roll lost its note axes");
    const auto height = v->getMaximumRangeLimit() / 128.;
    v->setCurrentRangeStart((127. - 41.) * height);
    const auto y = [&](int pitch) {
        return float(v->getY() + (127. - pitch + .5) * height - v->getCurrentRangeStart());
    };
    const auto key = [&](int pitch) { return juce::Point<float>(8.f, y(pitch)); };
    const auto note = [&](double beat, int pitch) {
        const auto zoom = h->getRangeLimit().getLength() / live.length;
        return juce::Point<float>(float(h->getX() + beat * zoom - h->getCurrentRangeStart()) + 2.f, y(pitch));
    };
    int starts = 0, releases = 0;
    roll.onAuditionNote = [&](const String&, int, int channel, float) -> std::uint64_t {
        need(channel == 3, "pad preview used a hidden channel");
        return std::uint64_t(++starts);
    };
    roll.onReleaseAudition = [&](auto token) { need(token != 0, "pad preview lost its token"); ++releases; };
    const int shift = ModifierKeys::shiftModifier, swap = shift | ModifierKeys::commandModifier;
    drag(roll, note(.25, 36), note(.25, 36));
    drag(roll, note(1.25, 38), note(1.25, 38), shift);
    drag(roll, key(40), key(40), swap);
    need(history.empty() && starts == 1 && releases == 1,
         "grid Shift-click or mixed-pitch rejection changed: edits " + String(int(history.size())) +
             ", previews " + String(starts) + ", releases " + String(releases));
    drag(roll, key(36), key(36), shift);
    need(history.empty() && starts == 1, "row selection changed notes or triggered a preview");
    drag(roll, key(38), key(38));
    need(starts == 2 && releases == 2 && history.empty(), "ordinary keyboard note preview changed");
    drag(roll, key(38), key(38), swap);
    need(history.size() == 1 && midiComp::sameVisiblePerformance(live, swapped) && midiComp::validate(live).wasOk() &&
             live.midiComp.takes.size() == 2 && live.midiComp.takes.front().id == original.midiComp.takes.front().id &&
             live.midiComp.takes.front().notes[0].pitch == 36 && starts == 2,
         "row swap changed timings, pressure ordering, another channel, or the original MIDI take");
    drag(roll, key(40), key(40), swap);
    need(history.size() == 2 && midiComp::sameVisiblePerformance(live, moved),
         "the selected pad pattern could not move to an empty key in one edit");
    roll.keyPressed(KeyPress('Z', ModifierKeys::commandModifier, 0));
    need(history.size() == 1 && midiComp::sameVisiblePerformance(live, swapped), "one Undo did not restore the prior pad rows");
    roll.keyPressed(KeyPress('Z', ModifierKeys::commandModifier, 0));
    need(history.empty() && midiComp::sameVisiblePerformance(live, original) && live.midiComp.takes.size() == 1,
         "one row-swap Undo did not restore the original comp and expression");
}

void pressureFollowsNotes()
{
    Session s;
    s.snapGrid = .25;
    auto t = makeTrack("midi", "Pressure keys", 0);
    Clip c;
    c.length = 12.;
    c.notes = {{60, .2, 2., .42f, 2, .31f},
               {60, 1.1, 1., .61f, 2, .19f},
               {67, 2.3, .6, .76f, 2, .25f},
               {60, .4, 2., .81f, 9, .1f}};
    c.controls = {{MidiControlType::polyPressure, 2, 60, 17, .3},
                  {MidiControlType::polyPressure, 2, 60, 45, 1.14},
                  {MidiControlType::polyPressure, 2, 60, 78, 2.18},
                  {MidiControlType::polyPressure, 9, 60, 37, 1.25},
                  {MidiControlType::cc, 2, 11, 67, 1.4},
                  {MidiControlType::polyPressure, 2, 67, 99, 2.4}};
    t.clips.push_back(c);
    s.tracks.push_back(t);
    int edits = 0;
    MidiEditor roll(s, t.id, 0, [&] { ++edits; }, [] {}, [](double) {});
    roll.setSize(840, 650);
    auto &clip = s.tracks[0].clips[0];
    ScrollBar *h = nullptr, *v = nullptr;
    for (auto *ch : roll.getChildren())
        if (auto *b = dynamic_cast<ScrollBar *>(ch))
            (b->isVertical() ? v : h) = b;
    const double stride = v->getMaximumRangeLimit() / 128., zoom = h->getRangeLimit().getLength() / clip.length;
    v->setCurrentRangeStart((127 - 73) * stride);
    auto p = [&](double beat, int pitch) {
        return juce::Point<float>(float(h->getX() + beat * zoom - h->getCurrentRangeStart()),
                                  float(v->getY() + (127 - pitch + .5) * stride - v->getCurrentRangeStart()));
    };
    auto event = [&](int ch, int key, int value, double beat) {
        return std::any_of(clip.controls.begin(), clip.controls.end(), [&](const auto &e) {
            return e.type == MidiControlType::polyPressure && e.channel == ch && e.number == key &&
                   e.value == value && std::abs(e.beat - beat) < .0001;
        });
    };
    auto a = p(.2 + 2. / zoom, 60), b = p(2.3 + 2. / zoom, 67);
    drag(roll, a, a);
    drag(roll, b, b, ModifierKeys::shiftModifier);
    drag(roll, a, a.translated(float(zoom * .5), float(-2 * stride)), ModifierKeys::altModifier);
    need(edits == 1 && clip.notes[0].pitch == 62 && clip.notes[2].pitch == 69 && event(2, 62, 17, .80) &&
             event(2, 62, 78, 2.68) && event(2, 69, 99, 2.90) && event(2, 60, 45, 1.14) &&
             event(9, 60, 37, 1.25),
         "poly pressure did not follow group move/transpose or overlapping-key ownership");
    roll.keyPressed(KeyPress('Q'));
    need(event(2, 62, 17, .85) && event(2, 69, 99, 2.85) && event(2, 60, 45, 1.14),
         "quantize lost relative pressure timing");
    auto &ch = child<ComboBox>(roll, "Edit MIDI channel");
    ch.setSelectedId(106, sendNotificationSync);
    need(event(6, 62, 17, .85) && event(6, 69, 99, 2.85) && clip.notes[0].releaseVelocity == .31f,
         "channel reassignment lost note expression or release velocity");
    roll.keyPressed(KeyPress('C', ModifierKeys::commandModifier, 0));
    roll.keyPressed(KeyPress('D', ModifierKeys::commandModifier, 0));
    need(clip.notes.size() == 6 && clip.notes[4].channel == 6 && clip.notes[4].releaseVelocity == .31f &&
             event(6, 62, 17, clip.notes[4].beat + .1) && event(6, 69, 99, clip.notes[5].beat + .1),
         "Duplicate omitted linked expression");
    roll.keyPressed(KeyPress(KeyPress::deleteKey));
    need(clip.notes.size() == 4 && clip.controls.size() == 6, "deleting duplicated notes left pressure behind");
    auto cursor = juce::Point<float>(float(h->getX() + 6 * zoom), float(v->getY() - 8));
    drag(roll, cursor, cursor);
    roll.keyPressed(KeyPress('V', ModifierKeys::commandModifier, 0));
    need(clip.notes.size() == 6 && std::abs(clip.notes[4].beat - 6.) < .01 && event(6, 62, 17, 6.1) &&
             event(6, 69, 99, clip.notes[5].beat + .1),
         "paste did not use cursor or preserve note pressure");
    need(std::count_if(clip.controls.begin(), clip.controls.end(),
                       [](auto e) { return e.type == MidiControlType::cc; }) == 1,
         "note copy duplicated channel-wide automation");
}
void liveControllerKeys()
{
    Session song;
    auto track = makeTrack("midi", "Controller keys", 0);
    Clip clip;
    clip.length = 4.;
    clip.notes = {{62, 0., 1., .7f, 3}};
    track.clips = {clip};
    song.tracks = {track};
    int edits = 0;
    MidiEditor roll(song, track.id, 0, [&] { ++edits; }, [] {}, [](double) {});
    roll.setSize(760, 510);
    roll.setVisible(true);
    roll.setAuditionEnabled(false);
    roll.revealNote(0., 61);
    ScrollBar *vertical = nullptr;
    for (auto *component : roll.getChildren())
        if (auto *bar = dynamic_cast<ScrollBar *>(component); bar && bar->isVertical())
            vertical = bar;
    need(vertical != nullptr, "Piano-roll pitch scrollbar unavailable");
    const auto rowHeight = vertical->getMaximumRangeLimit() / 128.;
    auto snapshot = [&] { return roll.createComponentSnapshot({0, 0, 64, roll.getHeight()}); };
    const auto idle = snapshot();
    auto lit = [&](int pitch) {
        const auto current = snapshot();
        const int y = roundToInt(vertical->getY() + (127 - pitch + .5) * rowHeight -
                                 vertical->getCurrentRangeStart());
        for (int x = 2; x < 62; ++x)
            if (current.getPixelAt(x, y) != idle.getPixelAt(x, y))
                return true;
        return false;
    };
    auto &showAll = child<Button>(roll, "Show notes on all channels");
    child<ComboBox>(roll, "Edit MIDI channel").setSelectedId(3, sendNotificationSync);
    auto show = [&](bool all) {
        showAll.setToggleState(all, dontSendNotification);
        showAll.onClick();
    };

    Engine engine(false);
    withGeneratedMidiOutput(engine, [&](const auto &block) {
        need(engine.setSession(song).isEmpty(), "Could not load the controller key fixture");
        auto refresh = [&] { roll.refreshLiveMidiKeys([&](int channel) { return engine.liveMidiKeys(channel); }); };
        auto press = [&](int channel, int pitch) { engine.sendMidiInput(MidiMessage::noteOn(channel, pitch, uint8(91))); };
        press(3, 60);
        press(9, 60);
        press(9, 61);
        block();
        refresh();
        need(!engine.playing() && lit(60) && lit(61) && !lit(62),
             "Stopped input did not light the played white and black keys on an unarmed clip");
        show(false);
        refresh();
        need(lit(60) && !lit(61), "Focused-channel view showed another channel's MIDI key");
        Thread::sleep(100); // Let the minimum flash expire while the incoming notes remain held.
        engine.sendMidiInput(MidiMessage::noteOn(3, 60, uint8(0)));
        block();
        refresh();
        need(!lit(60) && engine.liveMidiKeys().test(60), "Zero-velocity release cleared a note on another channel");
        show(true);
        refresh();
        need(lit(60) && lit(61), "Show all lost the held notes on another channel");
        engine.sendMidiInput(MidiMessage::controllerEvent(9, 123, 0));
        block();
        refresh();
        need(!lit(60) && !lit(61), "All Notes Off left a controller key lit");

        engine.play();
        press(3, 60);
        engine.sendMidiInput(MidiMessage::noteOff(3, 60));
        block();
        need(engine.playing() && engine.position() > 0. && engine.liveMidiKeys().test(60),
             "A quick controller tap disappeared while playing");
        refresh();
        need(lit(60) && !lit(62), "Playback missed a controller tap or treated an authored note as live input");
        Thread::sleep(100);
        refresh();
        need(!lit(60) && edits == 0 && song.tracks[0].clips[0].notes.size() == 1 && !song.tracks[0].armed,
             "Released key stayed lit or the input indicator edited the clip or its routing");
    });
}
void targetedPreviewGestures()
{
    Session s;
    auto armed = makeTrack("midi", "Armed input", 0);
    armed.armed = true;
    auto edited = makeTrack("midi", "Edited instrument", 1);
    Clip material;
    material.length = 16.;
    material.notes = {{66, 1., 1., .43f, 7, .15f}};
    edited.clips.push_back(material);
    s.tracks = {armed, edited};
    struct Heard
    {
        int pitch, channel;
        float velocity;
        std::uint64_t token;
    };
    std::vector<Heard> starts;
    std::vector<std::uint64_t> ends;
    std::uint64_t held = 0;
    int edits = 0;
    bool playing = false;
    auto editor = std::make_unique<MidiEditor>(
        s, edited.id, 0,
        [&] {
            need(held == 0, "MIDI edit committed with an audition voice still held");
            ++edits;
        },
        [] {}, [](double) {});
    editor->setSize(760, 510);
    editor->setVisible(true);
    editor->onAuditionNote = [&](const String &owner, int pitch, int channel, float velocity) -> std::uint64_t {
        need(owner == edited.id && !playing && !held,
             "Preview used the armed channel, started during transport, or overlapped a prior token");
        held = 100 + starts.size();
        starts.push_back({pitch, channel, velocity, held});
        return held;
    };
    editor->onReleaseAudition = [&](std::uint64_t token) {
        need(held && held == token, "Released an unrelated audition token");
        ends.push_back(token);
        held = 0;
    };
    editor->isPlaying = [&] { return playing; };
    auto &toggle = child<Button>(*editor, "Audition piano-roll notes");
    child<ComboBox>(*editor, "Edit MIDI channel").setSelectedId(4, sendNotificationSync);
    ScrollBar *h = nullptr;
    ScrollBar *v = nullptr;
    for (auto *c : editor->getChildren())
        if (auto *b = dynamic_cast<ScrollBar *>(c))
            (b->isVertical() ? v : h) = b;
    const auto height = v->getMaximumRangeLimit() / 128.;
    v->setCurrentRangeStart((127 - 74) * height);
    auto pos = [&](int pitch, double beat) {
        return juce::Point<float>(beat < 0
                                      ? 28.f
                                      : float(h->getX() + beat * h->getMaximumRangeLimit() / material.length -
                                              h->getCurrentRangeStart()),
                                  float(v->getY() + (127 - pitch + .5) * height - v->getCurrentRangeStart()));
    };
    auto ev = [&](juce::Point<float> p, juce::Point<float> start, int mods, bool move = false) {
        auto now = Time::getCurrentTime();
        return MouseEvent(Desktop::getInstance().getMainMouseSource(), p, ModifierKeys(mods), 1, 0, 0, 0, 0,
                          editor.get(), editor.get(), now, start, now, 1, move);
    };
    const int left = ModifierKeys::leftButtonModifier;
    auto a = pos(65, -1), b = pos(67, -1);
    editor->mouseDown(ev(a, a, left));
    need(held && starts.back().pitch == 65 && starts.back().channel == 4,
         "Piano keyboard did not audition the selected channel");
    editor->mouseDrag(ev(a.translated(4, 0), a, left, true));
    need(starts.size() == 1, "Horizontal pointer jitter retriggered the same key");
    editor->mouseDrag(ev(b, a, left, true));
    need(starts.size() == 2 && ends.size() == 1 && starts.back().pitch == 67,
         "Dragging between keys did not release and retrigger");
    editor->mouseUp(ev(b, a, 0, true));
    need(!held && starts.size() == ends.size() && edits == 0, "Gutter audition changed the clip");
    a = pos(69, 3.);
    editor->mouseDown(ev(a, a, left));
    need(held && starts.back().pitch == 69 && starts.back().channel == 4,
         "New-note preview used the wrong pitch or channel");
    editor->mouseUp(ev(a, a, 0));
    need(edits == 1 && s.tracks[1].clips[0].notes.back().channel == 4,
         "Drawing a note did not finish one edit");
    a = pos(66, 1.07);
    b = a.translated(0, float(-2 * height));
    editor->mouseDown(ev(a, a, left));
    need(held && starts.back().pitch == 66 && starts.back().channel == 7 &&
             std::abs(starts.back().velocity - .43f) < 1e-6,
         "Existing note lost its authored channel or velocity");
    editor->mouseDrag(ev(b, a, left, true));
    need(held && starts.back().pitch == 68 && starts.back().channel == 7,
         "Moved note failed to audition its new pitch");
    editor->mouseUp(ev(b, a, 0, true));
    need(!held && edits == 2 && s.tracks[1].clips[0].notes[0].pitch == 68,
         "Move did not preserve the edit lifecycle");
    a = pos(65, -1);
    editor->mouseDown(ev(a, a, left));
    toggle.setToggleState(false, dontSendNotification);
    toggle.onClick();
    need(!held, "Toggle off left the current voice sounding");
    const auto count = starts.size();
    drag(*editor, a, b);
    need(starts.size() == count, "Disabled audition leaked notes");
    editor->setAuditionEnabled(true);
    playing = true;
    drag(*editor, a, a);
    need(starts.size() == count, "Running transport triggered a preview");
    playing = false;
    editor->mouseDown(ev(a, a, left));
    editor->focusLost(Component::focusChangedDirectly);
    need(!held, "Focus loss did not release preview");
    editor->mouseDown(ev(a, a, left));
    playing = true;
    editor->position(3.);
    need(!held, "Transport start left a held voice");
    playing = false;
    editor->mouseDown(ev(a, a, left));
    editor->setVisible(false);
    need(!held, "Hidden editor left a held voice");
    editor->setVisible(true);
    editor->mouseDown(ev(a, a, left));
    editor.reset();
    need(!held && ends.size() == starts.size() && s.tracks[0].armed && !s.tracks[1].armed,
         "Destruction changed arming or left a held token");
}
} // namespace
void checkMidiPerformance()
{
    using namespace juce;
    noteSendWindows();
    noteReferences();
    chordReferences();
    noteArticulation();
    noteStretchTiming();
    noteRepeats();
    remapVelocityRange();
    swapPadRows();
    pressureFollowsNotes();
    liveControllerKeys();
    targetedPreviewGestures();
    Session s;
    auto track = makeTrack("midi", "Keys", 0);
    Clip data;
    data.beat = .125;
    data.length = 16.;
    data.notes = {{30, 0., 1., .3f, 3},   {67, 1., 1., .35f, 3},  {72, 2., .75, .55f, 3},
                  {72, 2., .75, .41f, 9}, {127, 8., .5, .65f, 9}, {0, 9., .5, .8f, 3}};
    data.controls = {{MidiControlType::cc, 9, 1, 13, 1.5}, {MidiControlType::cc, 3, 11, 106, 0.}};
    track.clips.push_back(data);
    s.tracks.push_back(track);
    int commits = 0;
    Session last = s;
    std::vector<Session> past, future;
    MidiEditor *editor = nullptr;
    auto current = [&]() -> Clip & { return s.tracks.front().clips[0]; };
    MidiEditor roll(
        s, track.id, 0,
        [&] {
            past.push_back(last);
            future.clear();
            last = s;
            ++commits;
        },
        [] {}, [](double) {},
        [&](bool redo) {
            auto &pop = redo ? future : past;
            auto &push = redo ? past : future;
            if (pop.empty())
                return;
            push.push_back(s);
            s = pop.back();
            pop.pop_back();
            last = s;
            editor->refreshGrid();
        });
    editor = &roll;
    roll.setVisible(true);
    roll.setSize(980, 620);
    auto &lane = child<MidiPerformanceLane>(roll, "MIDI performance lane");
    auto &kind = child<ComboBox>(lane, "Performance lane");
    auto &tool = child<ComboBox>(lane, "Performance editing tool");
    auto &value = child<TextEditor>(lane, "Selected MIDI value");
    auto &key = child<ComboBox>(lane, "Poly pressure key");
    auto &channel = child<ComboBox>(roll, "Edit MIDI channel");
    auto &all = child<Button>(roll, "Show notes on all channels");
    ScrollBar *h = nullptr;
    ScrollBar *v = nullptr;
    for (auto *c : roll.getChildren())
        if (auto *bar = dynamic_cast<ScrollBar *>(c))
            (bar->isVertical() ? v : h) = bar;
    need(h && v, "missing axes");
    auto point = [&](double time, double amount) {
        return juce::Point<float>(float(h->getX() + time * (h->getRangeLimit().getLength() / current().length) -
                                        h->getCurrentRangeStart()),
                                  float(39. + (1. - amount) * (lane.getHeight() - 47.)));
    };
    channel.setSelectedId(3, sendNotificationSync);
    all.setToggleState(false, sendNotificationSync);
    all.onClick();
    kind.setSelectedId(101, sendNotificationSync);
    tool.setSelectedId(3, sendNotificationSync);
    drag(lane, point(1., .1), point(3., .95), ModifierKeys::altModifier);
    std::vector<MidiControl> wheel;
    for (auto e : current().controls)
        if (e.channel == 3 && e.type == MidiControlType::cc && e.number == 1)
            wheel.push_back(e);
    need(commits == 1 && wheel.size() > 8 && wheel.front().value < 24 && wheel.back().value > 110 &&
             wheel.front().beat >= .99 && wheel.back().beat <= 3.01,
         "wheel ramp was not emitted as timed changes");
    for (size_t i = 1; i < wheel.size(); ++i)
        need(wheel[i].beat > wheel[i - 1].beat && wheel[i].value >= wheel[i - 1].value, "ramp order");
    auto find = [&](MidiControlType type, int ch, int n, int val) {
        return std::any_of(current().controls.begin(), current().controls.end(), [&](auto e) {
            return e.type == type && e.channel == ch && e.number == n && e.value == val;
        });
    };
    need(find(MidiControlType::cc, 9, 1, 13) && find(MidiControlType::cc, 3, 11, 106),
         "ramp affected another channel or lane");
    lane.keyPressed(KeyPress('Z', ModifierKeys::commandModifier, 0));
    need(current().controls.size() == 2, "gesture undo did not restore once");
    lane.keyPressed(KeyPress('Z', ModifierKeys::commandModifier | ModifierKeys::shiftModifier, 0));
    need(current().controls.size() == wheel.size() + 2, "redo lost MIDI ramp");
    tool.setSelectedId(1, sendNotificationSync);
    kind.setSelectedId(3, sendNotificationSync);
    auto at = point(4., .8);
    drag(lane, at, at, ModifierKeys::altModifier);
    value.setText("-3217");
    value.onReturnKey();
    need(find(MidiControlType::pitchBend, 3, 0, 4975), "exact signed bend lost 14-bit precision");
    tool.setSelectedId(2, sendNotificationSync);
    drag(lane, point(4., 4975. / 16383), point(4.5, 4975. / 16383), ModifierKeys::altModifier);
    need(std::any_of(current().controls.begin(), current().controls.end(),
                     [](const MidiControl &e) {
                         return e.type == MidiControlType::pitchBend && e.channel == 3 && e.value == 4975 &&
                                std::abs(e.beat - 4.5) < .001;
                     }),
         "moving the selected pitch-bend node lost time or precision");
    tool.setSelectedId(1, sendNotificationSync);
    kind.setSelectedId(5, sendNotificationSync);
    key.setSelectedId(72 + 1, sendNotificationSync);
    at = point(5., .6);
    drag(lane, at, at);
    value.setText("103");
    value.onReturnKey();
    need(find(MidiControlType::polyPressure, 3, 72, 103), "poly pressure pitch/channel");
    kind.setSelectedId(4, sendNotificationSync);
    at = point(5.5, .5);
    drag(lane, at, at);
    value.setText("67");
    value.onReturnKey();
    need(find(MidiControlType::channelPressure, 3, 0, 67), "channel pressure missing");
    kind.setSelectedId(164, sendNotificationSync);
    at = point(0, .99);
    drag(lane, at, at);
    value.setText("127");
    value.onReturnKey();
    need(find(MidiControlType::cc, 3, 64, 127), "sustain");
    kind.setSelectedId(183, sendNotificationSync);
    at = point(1., .8);
    drag(lane, at, at);
    value.setText("89");
    value.onReturnKey();
    need(find(MidiControlType::cc, 3, 83, 89), "arbitrary controller was not accessible");
    lane.keyPressed(KeyPress(KeyPress::deleteKey));
    need(!find(MidiControlType::cc, 3, 83, 89), "selected event delete");
    kind.setSelectedId(1, sendNotificationSync);
    tool.setSelectedId(3, sendNotificationSync);
    const auto other = current().notes[3].velocity;
    drag(lane, point(.75, .1), point(2.25, .9), ModifierKeys::altModifier);
    need(current().notes[2].velocity > current().notes[1].velocity && current().notes[3].velocity == other,
         "velocity ramp changed wrong channel");
    const float before1 = current().notes[1].velocity, before2 = current().notes[2].velocity;
    tool.setSelectedId(2, sendNotificationSync);
    lane.keyPressed(KeyPress('A', ModifierKeys::commandModifier, 0));
    drag(lane, point(2., before2), point(2., before2 * .5f), ModifierKeys::altModifier);
    need(std::abs(current().notes[1].velocity - before1 * .5f) < .012 &&
             std::abs(current().notes[2].velocity - before2 * .5f) < .012 &&
             current().notes[3].velocity == other,
         "proportional velocity scaling flattened the phrase");
    kind.setSelectedId(2, sendNotificationSync);
    tool.setSelectedId(1, sendNotificationSync);
    auto n = point(2., .48);
    drag(lane, n, n);
    need(current().notes[2].releaseVelocity > .4f && current().notes[3].releaseVelocity == 0,
         "note release velocity");
    // Editing a later RPN selector must preserve the original same-tick selector/data/null sequence.
    const std::vector<MidiControl> originalRpn{{MidiControlType::cc, 3, 101, 0, 0},
                                               {MidiControlType::cc, 3, 100, 0, 0},
                                               {MidiControlType::cc, 3, 6, 12, 0},
                                               {MidiControlType::cc, 3, 101, 127, 0},
                                               {MidiControlType::cc, 3, 100, 127, 0}};
    for (const auto &e : originalRpn)
        current().controls.push_back(e);
    kind.setSelectedId(201, sendNotificationSync);
    tool.setSelectedId(1, sendNotificationSync);
    auto selectorPoint = point(7., .2);
    drag(lane, selectorPoint, selectorPoint);
    std::vector<std::pair<int, int>> selectors;
    for (const auto &e : current().controls)
        if (e.beat == 0 && e.channel == 3 && e.type == MidiControlType::cc &&
            (e.number == 101 || e.number == 100 || e.number == 6))
            selectors.emplace_back(e.number, e.value);
    need(selectors == std::vector<std::pair<int, int>>{{101, 0}, {100, 0}, {6, 12}, {101, 127}, {100, 127}},
         "editing a controller reordered earlier same-tick RPN messages");
    const auto old = h->getRangeLimit().getLength();
    child<Button>(roll, "Zoom in in time").onClick();
    need(h->getRangeLimit().getLength() > old, "horizontal zoom ineffective");
    h->setCurrentRangeStart(h->getMaximumRangeLimit());
    need(h->getCurrentRangeStart() > 0, "could not scroll long clip");
    child<Button>(roll, "Fit MIDI clip").onClick();
    need(h->getCurrentRangeStart() == 0, "fit did not return to clip start");
    v->setCurrentRangeStart(0);
    need(v->getCurrentRangeStart() == 0, "highest pitch unreachable");
    v->setCurrentRangeStart(v->getMaximumRangeLimit());
    need(std::abs(v->getCurrentRange().getEnd() - v->getMaximumRangeLimit()) < 1., "lowest pitch unreachable");
    for (auto sz : {juce::Point<int>(530, 300), juce::Point<int>(590, 350), juce::Point<int>(920, 580),
                    juce::Point<int>(1100, 690)})
    {
        roll.setSize(sz.x, sz.y);
        auto &groove = child<Button>(roll, "Groove quantization");
        auto *hitGroove = roll.getComponentAt(groove.getBounds().getCentre());
        need(groove.isShowing() == roll.isShowing() && groove.isEnabled() && hitGroove == &groove,
             "Groove button occluded");
        kind.setSelectedId(5, sendNotificationSync);
        for (auto *c : std::initializer_list<Component *>{&kind, &tool, &key, &value})
        {
            auto *hit = lane.getComponentAt(c->getBounds().getCentre());
            need(c->isVisible() && c->getWidth() > 0 && (hit == c || c->isParentOf(hit)),
                 "obscured lane control at supported size");
        }
    }
    auto &toggle = child<Button>(lane, "Toggle second performance lane");
    auto &second = child<MidiPerformanceLane>(roll, "Second MIDI performance lane");
    toggle.onClick();
    need(second.isVisible() && second.getY() == lane.getBottom(),
         "second lane did not open below the primary lane");
    auto &secondKind = child<ComboBox>(second, "Performance lane");
    need(secondKind.getSelectedId() == 101 && kind.getSelectedId() == 5,
         "two open lanes did not retain independent targets");
    child<Button>(second, "Close second performance lane").onClick();
    need(!second.isVisible(), "second lane did not close");
    MidiTimeline scheduled;
    scheduled.build(s.tracks.front().clips);
    auto messages = scheduled.events();
    auto contains = [&](std::function<bool(const MidiMessage &)> match) {
        return std::any_of(messages.begin(), messages.end(), [&](const auto &ev) { return match(ev.message); });
    };
    need(contains([](const MidiMessage &m) {
             return m.getChannel() == 3 && m.isPitchWheel() && m.getPitchWheelValue() == 4975;
         }) &&
             contains([](const MidiMessage &m) {
                 return m.getChannel() == 3 && m.isAftertouch() && m.getNoteNumber() == 72 &&
                        m.getAfterTouchValue() == 103;
             }),
         "editor data did not enter playback schedule");
    current().length = 16384.;
    roll.refreshGrid();
    h->setCurrentRangeStart(h->getMaximumRangeLimit());
    kind.setSelectedId(111, sendNotificationSync);
    tool.setSelectedId(1, sendNotificationSync);
    auto distant = point(16382., .7);
    drag(lane, distant, distant, ModifierKeys::altModifier);
    need(std::any_of(current().controls.begin(), current().controls.end(),
                     [](const auto &e) {
                         return e.type == MidiControlType::cc && e.number == 11 &&
                                std::abs(e.beat - 16382.) < .03;
                     }),
         "a far-scrolled controller edit lost alignment with the note timeline");
}
} // namespace studio
