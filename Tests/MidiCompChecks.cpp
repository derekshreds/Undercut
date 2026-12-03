#include "../Source/Model/MidiComp.h"
#include "../Source/Model/MidiExpression.h"
#include "../Source/Engine/MidiTakeCompare.h"
#include <filesystem>
#include <stdexcept>

namespace studio
{
namespace
{
using namespace juce;
void verify(bool ok, const String &s)
{
    if (!ok)
        throw std::runtime_error(("MIDI take comp: " + s).toStdString());
}
void require(const Result &r)
{
    verify(r.wasOk(), r.getErrorMessage());
}
bool near(double a, double b)
{
    return std::abs(a - b) < 1.e-9;
}
String signature(const Clip &c)
{
    return JSON::toString(midiComp::encode(c), true, 17);
}
void compareCompRange()
{
    Session song;
    song.bars = 4;
    auto track = makeTrack("midi", "Saw", 0);
    Clip original;
    original.beat = 4.;
    original.length = 8.;
    original.notes = {{29, .5, .5, .8f}, {32, 3., .5, .75f}, {36, 6.5, .25, .8f}};
    require(midiComp::create(original));
    MidiTake answer;
    answer.name = "Alternate answer";
    answer.start = 2.;
    answer.length = 4.;
    answer.notes = {{34, .75, .6, .9f}};
    answer.controls = {{MidiControlType::cc, 1, 11, 98, 1.}};
    const auto take = answer.id;
    require(midiComp::addTake(original, std::move(answer)));
    track.clips.push_back(original);
    song.tracks = {track, makeTrack("audio", "Kick", 1)};
    auto clip = [](auto& s) -> auto& { return s.tracks[0].clips[0]; };
    MidiCompPair pair;
    verify(prepareMidiCompPair(song, track.id, original.id, take, {1., 6.}, AudioCompContext::mix, pair).failed(),
           "MIDI comparison accepted a range beyond the chosen take");
    require(prepareMidiCompPair(song, track.id, original.id, take, {2., 6.}, AudioCompContext::track, pair));
    verify(pair.renderTrack == 0, "Track comparison did not isolate the instrument");
    require(prepareMidiCompPair(song, track.id, original.id, take, {2., 6.}, AudioCompContext::mix, pair));
    verify(pair.renderTrack < 0 && pair.beats == Range<double>(6., 10.) && pair.takeName == "Alternate answer" &&
           pair.first.exportTailSeconds == 0. && pair.second.exportTailSeconds == 0. &&
           signature(clip(pair.first)) == signature(original) && signature(clip(song)) == signature(original),
           "MIDI range comparison moved the shared window or altered the current comp");
    const auto& edited = clip(pair.second);
    verify(edited.notes.size() == 3 && edited.notes[0].pitch == 29 && edited.notes[1].pitch == 34 &&
           edited.notes[2].pitch == 36 && std::any_of(edited.controls.begin(), edited.controls.end(), [](const auto& cc) {
               return cc.number == 11 && cc.value == 98 && cc.beat == 3.;
           }), "MIDI comparison changed notes outside the range or missed the selected expression");
    auto staleMix = song;
    staleMix.tracks[1].gain *= .9f;
    verify(applyMidiCompPair(staleMix, pair).failed() && signature(clip(staleMix)) == signature(original),
           "A changed backing fader accepted an earlier MIDI comparison");
    auto stalePerformance = song;
    clip(stalePerformance).notes[0].pitch += 1;
    verify(applyMidiCompPair(stalePerformance, pair).failed(), "An intervening note edit accepted an earlier comparison");
    require(applyMidiCompPair(song, pair));
    verify(midiComp::sameVisiblePerformance(clip(song), edited) && signature(clip(song)) == signature(edited) &&
           clip(song).midiComp.takes.size() == 2 && song.loopStart != pair.beats.getStart(),
           "The applied MIDI comp differed from B or altered source takes or arrangement range");
}
MidiControl cc(int channel, int controller, int value, double beat)
{
    return {MidiControlType::cc, channel, controller, value, beat};
}
Clip fixture()
{
    Clip c;
    c.name = "Original line";
    c.file = "Sources/MIDI/Performance.mid";
    c.length = 8;
    c.beat = 3.;
    c.midiTicksPerQuarter = 960;
    c.notes = {{60, 0, .5, .75f, 2, .3f}, {62, 1., 4., .65f, 2, .4f}, {67, 5., 2., .83f, 4, .35f}};
    c.controls = {cc(1, 101, 0, 0),   cc(1, 100, 6, 0),  cc(1, 6, 3, 0),
                  cc(1, 64, 127, .1), cc(2, 1, 93, 1.5), {MidiControlType::pitchBend, 2, 0, 10240, 1.75},
                  cc(1, 64, 0, 4.5)};
    require(midiComp::create(c));
    return c;
}
MidiTake alternate()
{
    MidiTake t;
    t.name = "Cycle pass 2";
    t.file = "Sources/Recordings/Take.mid";
    t.start = 1.;
    t.length = 5.;
    t.sourcePass = 2;
    t.sourceTrack = 0;
    t.sourceStartBeat = 9.;
    t.ticksPerQuarter = 960;
    t.notes = {{72, 0, .55, .84f, 2, .6f}, {74, .9, 2.8, .52f, 3, .45f}, {80, 4., 1., .65f, 4, .2f}};
    t.controls = {cc(1, 101, 0, 0),
                  cc(1, 100, 6, 0),
                  cc(1, 6, 3, 0),
                  cc(1, 64, 127, .1),
                  cc(3, 101, 0, .25),
                  cc(3, 100, 0, .25),
                  cc(3, 6, 12, .25),
                  cc(3, 38, 25, .25),
                  cc(3, 1, 77, .6),
                  {MidiControlType::pitchBend, 3, 0, 12345, .7},
                  {MidiControlType::channelPressure, 3, 0, 83, .8},
                  {MidiControlType::polyPressure, 3, 74, 97, .95},
                  cc(1, 64, 0, 3.)};
    return t;
}
bool at(const MidiTimeline::Event &e, double b)
{
    return near(e.beat, b);
}
bool hasNote(const Clip &c, int pitch, int ch, double start, double length, bool carry = false)
{
    return std::any_of(c.notes.begin(), c.notes.end(),
                       [&](auto &n)
                       {
                           return n.pitch == pitch && n.channel == ch && near(n.beat, start) &&
                                  near(n.length, length) && n.pedalCarry == carry;
                       });
}
struct Temp
{
    File folder{File(String::fromUTF8(std::filesystem::temp_directory_path().u8string().c_str()))
                    .getChildFile("Undercut-midi-comp-" + Uuid().toString())};
    ~Temp()
    {
        folder.deleteRecursively();
    }
};
void phrases()
{
    auto c = fixture();
    auto original = c.midiComp.takes.front();
    auto pass = alternate();
    const String selected = pass.id;
    require(midiComp::addTake(c, pass));
    verify(c.notes.size() == 3 && c.controls.size() == 7, "Adding an unused lane changed the original.");
    require(midiComp::selectRange(c, selected, 2., 4.));
    require(midiComp::validate(c));
    auto windows = midiComp::visibleRanges(c);
    verify(windows.size() == 3 && windows[0].takeId == original.id && windows[1].takeId == selected &&
               near(windows[1].start, 2) && near(windows[1].end, 4),
           "Wrong phrase boundaries");
    verify(hasNote(c, 62, 2, 1., 1.) && hasNote(c, 74, 3, 2., 2.) && hasNote(c, 72, 2, 2., 2., true),
           "A cut dropped the incoming physical or pedal-latched voice.");
    verify(std::none_of(c.notes.begin(), c.notes.end(), [](const Note &n) { return n.pitch == 80; }),
           "An unselected tail sounded");
    MidiTimeline line;
    line.build({c});
    const auto &events = line.events();
    const double splice = c.beat + 2.;
    auto index = [&](auto test)
    {
        for (size_t i = 0; i < events.size(); ++i)
            if (at(events[i], splice) && test(events[i].message))
                return int(i);
        return -1;
    };
    int off = index([](auto &m) { return m.isNoteOff() && m.getNoteNumber() == 62; });
    int lift =
        index([](auto &m)
              { return m.isControllerOfType(64) && m.getChannel() == 1 && m.getControllerValue() == 0; });
    int hold =
        index([](auto &m)
              { return m.isControllerOfType(64) && m.getChannel() == 1 && m.getControllerValue() == 127; });
    int on = index([](auto &m) { return m.isNoteOn() && m.getNoteNumber() == 72; });
    int release = index([](auto &m) { return m.isNoteOff() && m.getNoteNumber() == 72; });
    verify(off >= 0 && off < lift && lift < hold && hold < on && on < release,
           "Old note/pedal release, new pedal, carried On/Off order at splice");
    verify(
        index([](auto &m)
              { return m.isPitchWheel() && m.getChannel() == 3 && m.getPitchWheelValue() == 12345; }) >= 0 &&
            index(
                [](auto &m)
                { return m.isControllerOfType(6) && m.getChannel() == 3 && m.getControllerValue() == 12; }) >=
                0 &&
            index(
                [](auto &m)
                {
                    return m.isChannelPressure() && m.getChannel() == 3 && m.getChannelPressureValue() == 83;
                }) >= 0 &&
            index([](auto &m)
                  { return m.isAftertouch() && m.getChannel() == 3 && m.getAfterTouchValue() == 97; }) >= 0,
        "Lost per-channel expression or RPN sensitivity at splice.");
    MidiBuffer chase;
    line.chase(chase, 6500, 1000.);
    bool sounded72 = false, sounded60 = false;
    for (auto m : chase)
    {
        auto e = m.getMessage();
        if (e.isNoteOn())
        {
            sounded72 |= e.getNoteNumber() == 72;
            sounded60 |= e.getNoteNumber() == 60;
        }
    }
    verify(sounded72 && !sounded60, "Seek crossed an old take's sustain boundary.");
    const auto archive = JSON::toString(midiComp::encode(c)["takes"]);
    require(midiComp::moveBoundary(c, 2., 2.375));
    require(midiComp::moveBoundary(c, 2.375, 2.));
    verify(archive == JSON::toString(midiComp::encode(c)["takes"]),
           "Dragging boundaries rewrote source events.");
    auto left = c, right = c;
    require(midiComp::slice(c, 0., 3., left));
    require(midiComp::slice(c, 3., 8., right));
    right.id = Uuid().toString();
    verify(right.midiComp.takes.size() == 2 && right.midiComp.takes[1].id == selected &&
               right.midiComp.takes[1].file == pass.file && near(right.midiComp.viewStart, 3.) &&
               near(right.beat, c.beat + 3.) && near(right.length, 5.),
           "Split lost the parent stack or placed the right half incorrectly.");
    auto sliced = midiComp::visibleRanges(right);
    verify(sliced.size() == 2 && sliced.front().takeId == selected && near(sliced.front().end, 1.),
           "Right crop lost phrase/material origin.");
    verify(hasNote(right, 72, 2, 0., 1., true) && hasNote(right, 74, 3, 0., 1.),
           "Split failed to chase a held voice.");
    require(midiComp::selectWhole(right, selected));
    auto w = midiComp::visibleRanges(right);
    verify(w.size() == 2 && w[0].takeId == selected && near(w[0].end, 3.) && w[1].takeId == original.id,
           "Selecting a partial take overwrote uncovered source.");
    auto before = signature(right);
    verify(midiComp::selectRange(right, selected, 4., 5.).failed() && signature(right) == before,
           "Uncovered swipe mutated stack.");
    auto bad = pass;
    bad.id = Uuid().toString();
    bad.file = "../outside.mid";
    verify(midiComp::addTake(right, bad).failed() && signature(right) == before,
           "Unsafe take path mutated stack.");
}
void editing()
{
    auto c = fixture();
    auto t = alternate();
    require(midiComp::addTake(c, t));
    require(midiComp::selectRange(c, t.id, 2., 4.));
    const auto first = c.midiComp.takes.front();
    c.notes.push_back({95, .75, .125, .7f, 6, .3f});
    require(midiComp::commitEdits(c));
    verify(c.midiComp.takes.size() == 4 && c.midiComp.takes[2].name == "Comp before edits" &&
               c.midiComp.takes.back().edited,
           "An edit failed to retain the original hybrid comp and occupied take lanes.");
    auto id = c.midiComp.takes.back().id;
    c.notes.back().velocity = .48f;
    require(midiComp::commitEdits(c));
    verify(c.midiComp.takes.size() == 4 && c.midiComp.takes.back().id == id,
           "Every piano edit duplicated the working take.");
    require(midiComp::selectWhole(c, first.id));
    verify(c.notes.size() == first.notes.size(), "Could not return to original.");
    require(midiComp::selectWhole(c, id));
    verify(hasNote(c, 95, 6, .75, .125), "Edited comp was lost after changing takes.");
    auto unchecked = c;
    unchecked.notes.push_back({97, 1., .2, .5f, 6});
    require(midiComp::selectWhole(unchecked, first.id));
    require(midiComp::selectWhole(unchecked, id));
    verify(hasNote(unchecked, 97, 6, 1., .2),
           "Swiping after an uncommitted piano edit silently lost the working performance.");
    auto bad = c;
    bad.midiComp.ranges.push_back({"unknown", 1, 2});
    verify(midiComp::validate(bad).failed(), "Dangling source accepted.");
    bad = c;
    bad.notes.front().pitch = 123;
    verify(midiComp::validate(bad).failed(), "Inconsistent flattened cache accepted.");
}
void persist()
{
    Temp temp;
    Session s;
    s.folder = temp.folder;
    s.tracks.push_back(makeTrack("midi", "Expression", 0));
    auto c = fixture();
    auto take = alternate();
    require(midiComp::addTake(c, take));
    require(midiComp::selectRange(c, take.id, 2., 4.));
    s.tracks[0].clips.push_back(c);
    require(saveSession(s));
    auto manifest = sessionFile(s);
    auto bytes = manifest.loadFileAsString();
    verify(int(JSON::parse(bytes)["version"]) == 12, "Missing required MIDI-folder schema");
    Session loaded;
    require(loadSession(manifest, loaded));
    auto &result = loaded.tracks[0].clips[0];
    verify(loaded.cycleMidiTakes && result.midiComp.takes[1].id == take.id &&
               result.midiComp.takes[1].sourcePass == 2 && result.midiComp.takes[1].sourceStartBeat == 9 &&
               result.midiComp.takes[1].sourceTrack == 0 && result.midiComp.takes[1].ticksPerQuarter == 960,
           "Lost take provenance or preference");
    require(midiComp::validate(result));
    verify(hasNote(result, 72, 2, 2., 2., true), "Carry metadata lost on disk.");
    for (int n = 0; n < 8; ++n)
    {
        auto doc = JSON::parse(bytes);
        auto row = doc["tracks"][0]["clips"][0];
        auto stack = row["midiComp"];
        if (n == 0)
            stack["ranges"].getArray()->getReference(0).getArray()->set(0, "unknown");
        if (n == 1)
            stack["takes"][1].getDynamicObject()->setProperty("id", stack["takes"][0]["id"]);
        if (n == 2)
            stack["takes"][1].getDynamicObject()->setProperty("file", "Sources/../escape.mid");
        if (n == 3)
            stack["takes"][1]["notes"][0].getArray()->set(2, -1);
        if (n == 4)
            stack["takes"][1]["controls"][0].getArray()->set(0, 99);
        if (n == 5)
            doc.getDynamicObject()->setProperty("version", 11);
        if (n == 6)
            row["notes"][0].getDynamicObject()->setProperty("pitch", 109);
        if (n == 7)
            doc.getDynamicObject()->setProperty("cycleMidiTakes", "yes");
        auto file = temp.folder.getChildFile("Invalid.undercut");
        verify(file.replaceWithText(JSON::toString(doc)), "Could not write bad fixture");
        Session earlier;
        earlier.name = "Retained";
        verify(loadSession(file, earlier).failed() && earlier.name == "Retained" && earlier.tracks.empty(),
               "Invalid manifest partially replaced the project");
    }
    auto plain = JSON::parse(bytes);
    plain.getDynamicObject()->setProperty("version", 11);
    plain.getDynamicObject()->removeProperty("cycleMidiTakes");
    plain["tracks"][0].getDynamicObject()->setProperty("clips", Array<var>{});
    const auto file = temp.folder.getChildFile("Older.undercut");
    verify(file.replaceWithText(JSON::toString(plain)), "Cannot create legacy fixture.");
    Session old;
    require(loadSession(file, old));
    verify(!old.cycleMidiTakes && Session{}.cycleMidiTakes, "Historical cycle behavior changed.");
}
void sostenutoHandoff()
{
    Clip owner;
    owner.length = 6;
    owner.notes = {{55, 0, .8, .8f, 4, .4f}, {57, 1., .15, .9f, 4, .5f}};
    owner.controls = {cc(4, 66, 127, .2), cc(4, 66, 0, 5.)};
    require(midiComp::create(owner));
    MidiTake alt;
    alt.length = 6;
    alt.name = "Other";
    alt.notes = {{71, .1, .7, .8f, 4, .5f}, {73, .8, .1, .7f, 4, .3f}, {75, .15, 2.7, .9f, 4, .1f}};
    alt.controls = {cc(4, 66, 127, .3), cc(4, 66, 0, 4.5)};
    require(midiComp::addTake(owner, alt));
    require(midiComp::selectRange(owner, alt.id, 2., 4.));
    MidiTimeline line;
    line.build({owner});
    std::vector<String> order;
    for (const auto &e : line.events())
        if (near(e.beat, 2.))
        {
            auto &m = e.message;
            if (m.isControllerOfType(66))
                order.push_back(m.getControllerValue() ? "down" : "up");
            if (m.isNoteOn())
                order.push_back("on" + String(m.getNoteNumber()));
            if (m.isNoteOff())
                order.push_back("off" + String(m.getNoteNumber()));
        }
    auto where = [&](const String &s)
    {
        auto it = std::find(order.begin(), order.end(), s);
        return it == order.end() ? -1 : int(it - order.begin());
    };
    verify(where("up") >= 0 && where("up") < where("on71") && where("on71") < where("down") &&
               where("on75") < where("down") && where("down") < where("off71") && where("on73") == -1,
           "Sostenuto captured an ineligible note or recaptured a key after the pedal.");
    MidiBuffer chase;
    line.chase(chase, 3500, 1000.);
    order.clear();
    for (auto info : chase)
    {
        auto m = info.getMessage();
        if (m.isControllerOfType(66) && m.getControllerValue() > 63)
            order.push_back("down");
        if (m.isNoteOn())
            order.push_back("on" + String(m.getNoteNumber()));
        if (m.isNoteOff())
            order.push_back("off" + String(m.getNoteNumber()));
    }
    verify(where("on71") >= 0 && where("on71") < where("down") && where("down") < where("off71") &&
               where("on55") == -1 && where("on57") == -1 && where("on73") == -1,
           "Seeking in a sostenuto comp leaked or lost voices.");
    auto rendered = owner;
    require(midiComp::decode(midiComp::encode(owner), rendered));
    require(midiComp::validate(rendered));
    Clip outside;
    outside.length = 8;
    outside.notes = {{98, 0., 7., .65f, 12}};
    MidiTimeline oldLine;
    oldLine.build({owner, outside});
    auto next = owner;
    require(midiComp::selectWhole(next, next.midiComp.takes[0].id));
    MidiTimeline newLine;
    newLine.build({next, outside});
    auto hot = newLine.prepareReconciliation(oldLine, oldLine);
    MidiBuffer actions;
    hot(oldLine, actions, 3500, 1000.);
    order.clear();
    for (auto info : actions)
    {
        auto m = info.getMessage();
        verify(m.getChannel() != 12, "A sostenuto edit perturbed an unrelated held voice.");
        if (m.isControllerOfType(66))
            order.push_back(m.getControllerValue() ? "down" : "up");
        if (m.isNoteOn())
            order.push_back("on" + String(m.getNoteNumber()));
        if (m.isNoteOff())
            order.push_back("off" + String(m.getNoteNumber()));
    }
    verify(where("up") >= 0 && where("up") < where("on55") && where("on55") < where("down") &&
               where("down") < where("off55"),
           "Live MIDI take switch failed to rearm precisely the incoming sostenuto latch.");
    Clip upper;
    upper.length = 4;
    upper.notes = {{64, 0, .7, .5f, 15, .3f}, {65, 1., .2, .5f, 15, .4f}};
    upper.controls = {cc(16, 101, 0, 0), cc(16, 100, 6, 0), cc(16, 6, 3, 0), cc(16, 66, 127, .2),
                      cc(16, 66, 0, 3)};
    Clip slice;
    require(midiComp::slice(upper, 2., 3., slice));
    verify(slice.notes.size() == 1 && slice.notes[0].pitch == 64 && slice.notes[0].sostenutoCapture &&
               slice.notes[0].pedalCarry,
           "Upper MPE manager sostenuto should retain only the member voice held at press.");
}

void batch()
{
    auto c = fixture();
    c.midiComp = {};
    std::vector<Clip> slices;
    require(midiComp::slicePerformance(c, {{0, 2}, {2, 4}, {4, 6}}, slices));
    verify(slices.size() == 3 && hasNote(slices[1], 60, 2, 0., 2., true) && hasNote(slices[1], 62, 2, 0., 2.),
           "Batch capture slice lost manager-pedal voice or held note.");
    const auto id = slices.front().id;
    verify(midiComp::slicePerformance(c, {{0, 2}, {2, 4}}, slices, 1).failed() && slices.size() == 3,
           "Expanded pass budget must fail atomically.");
    verify(midiComp::slicePerformance(c, {{0, 2}, {4, 9}}, slices).failed() && slices.size() == 3 &&
               slices.front().id == id,
           "Invalid batch partially replaced valid results.");
}
} // namespace
void checkMidiComp()
{
    compareCompRange();
    phrases();
    editing();
    persist();
    batch();
    sostenutoHandoff();
}
} // namespace studio
