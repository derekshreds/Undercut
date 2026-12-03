#include "../Source/UI/GrooveMenu.h"
#include "../Source/Model/MidiFiles.h"
#include <filesystem>
#include <stdexcept>
namespace studio
{
namespace
{
using namespace juce;
void check(bool pass, const String &msg)
{
    if (!pass)
        throw std::runtime_error(("Groove: " + msg).toStdString());
}
void near(double a, double b, double eps, const char *msg)
{
    check(std::abs(a - b) < eps, String(msg) + " actual=" + String(a, 6) + " expected=" + String(b, 6));
}
template <class T> T &control(Component &parent, const String &title)
{
    for (auto *c : parent.getChildren())
        if (c->getTitle() == title)
            if (auto *q = dynamic_cast<T *>(c))
                return *q;
    throw std::runtime_error("Absent groove control " + title.toStdString());
}
void shapeAndAccents()
{
    Clip c;
    c.beat = .125;
    c.length = 8;
    c.name = "Brushes";
    // Each chord supplies one onset and its strongest velocity. Each repeated pulse then has equal weight.
    c.notes = {{42, .395, .12, .8f}, {54, .405, .18, .58f}, {44, .895, .2, .4f},  {42, 4.415, .12, .9f},
               {54, 4.43, .18, .6f}, {55, 4.44, .2, .55f},  {44, 4.885, .2, .44f}};
    std::set<int> selection{0, 1, 2, 3, 4, 5, 6};
    GrooveTemplate pattern;
    check(groove::capture(c, selection, .5, 1, "Brush accent", pattern).wasOk(), "capture failed");
    check(pattern.slots.size() == 8 && pattern.slots[1].active && pattern.slots[2].active &&
              !pattern.slots[0].active,
          "bar phase or missing pulse");
    near(pattern.slots[1].offset, .06, 1.e-6, "median timing");
    near(pattern.slots[1].velocity, .85, 1.e-6, "velocity accent");
    near(pattern.slots[2].offset, .03, 1.e-6, "quiet pulse timing");
    Clip dest;
    dest.beat = .125;
    dest.length = 4;
    dest.notes = {{60, .375, .4, .5f, 2, .73f},
                  {64, .39, .4, .4f, 3, .58f},
                  {67, .875, .5, .5f, 4, .39f},
                  {62, 1.375, .2, .7f}};
    auto edits = groove::changes(dest, {0, 1, 2, 3}, pattern, 1, 1);
    check(edits.size() == 3, "missing groove cells must leave target pulses alone");
    near(edits[0].start, .405, 1.e-6, "full-strength timing");
    near(edits[1].start - edits[0].start, .015, 1.e-8, "strum spread");
    near(edits[1].velocity / edits[0].velocity, .8, 1.e-6, "chord velocity ratio");
    auto half = groove::changes(dest, {0, 1, 2}, pattern, .5f, 0);
    near(half[0].start, .39, 1.e-6, "half timing");
    near(half[1].velocity, .4, 1.e-6, "unchanged dynamics");
    auto swing = groove::swing(.5, 62.5);
    auto shift = groove::changes(dest, {0, 1}, swing, 1, 0);
    near(shift[0].start, .5, 1.e-6, "62.5 percent swing with an off-grid clip");
    auto late = dest;
    auto wide = groove::swing(.5, 75);
    for (const auto &v : groove::changes(late, {0, 1}, wide, 1, 0))
        late.notes[size_t(v.index)].beat = v.start;
    check(groove::changes(late, {0, 1}, wide, 1, 0).empty(), "Repeated swing split an already swung chord");
    auto loud = dest;
    loud.notes[0].velocity = .95f;
    loud.notes[2].velocity = .75f;
    for (const auto &q : groove::changes(loud, {0, 2}, pattern, 0, 1))
        loud.notes[size_t(q.index)].velocity = q.velocity;
    near(loud.notes[0].velocity + loud.notes[2].velocity, 1.7, 1.e-5, "clipped accent normalization");
    check(groove::changes(loud, {0, 2}, pattern, 0, 1).empty(), "Repeated full-strength accents drift");
    check(groove::changes(dest, {0, 1}, swing, 0, 0).empty(), "zero strength changed the performance");
}
void meterPatterns(const File &folder)
{
    Session s;
    s.bpm = 84.;
    s.initialNumerator = 7;
    s.initialDenominator = 8;
    s.meters = {{1, 5, 8, 1.25}, {2, 3, 4, 0}};
    s.tempos = {{0., 84, true}, {4., 168, false}};
    const ConductorMap map(s);
    near(map.barStart(1), 1.25, 1.e-10, "pickup boundary");
    near(map.barStart(2), 3.75, 1.e-10, "changed bar boundary");
    Clip source;
    source.length = 8;
    for (const auto x : {.002, .008, .60, 1.05, 1.258, 1.85, 3.25})
        source.notes.push_back({60, x, .14, .7f});
    std::set<int> all{0, 1, 2, 3, 4, 5, 6};
    GrooveTemplate mixed;
    check(groove::capture(s, source, all, .5, 2, "Pickup and five", mixed).wasOk(), "mixed-meter capture");
    check(mixed.bars.size() == 2 && mixed.slots.size() == 8 && mixed.bars[0].numerator == 7 &&
              mixed.bars[1].numerator == 5,
          "period did not retain source meters and partial cell");
    near(mixed.bars[0].beats, 1.25, 1.e-8, "stored pickup length");
    near(mixed.bars[1].beats, 2.5, 1.e-8, "stored second bar");
    near(mixed.slots[2].offset, .2, 1.e-6, "fractional last cell displacement");
    near(mixed.slots[3].offset, .016, 1.e-6, "second bar downbeat");
    GrooveTemplate five;
    check(groove::capture(s, source, {4, 5, 6}, .5, 1, "Five", five).wasOk() && five.slots.size() == 5 &&
              five.bars[0].numerator == 5,
          "first selected bar capture");
    GrooveTemplate fromOdd;
    check(groove::capture(s, source, {4, 5, 6}, .5, 2, "Five then three", fromOdd).wasOk() &&
              fromOdd.barPhase == 1 && fromOdd.slots.size() == 11,
          "two bars starting on odd-indexed measure");
    auto p = groove::preview(s, 0, mixed);
    check(p.cells.size() == 8 && p.cells[3].downbeat && p.meter.contains("7/8") && p.meter.contains("5/8"),
          "meter-aware chart");
    near(p.cells[2].beat, 1., 1.e-8, "display partial cell");
    near(p.cells[2].shift, .05, 1.e-7, "display partial offset");
    near(p.cells[2].shiftMs, 1000. * (map.beatToSeconds(1.05) - map.beatToSeconds(1.)), .0001,
         "ramp-aware ms readout");

    Clip target;
    target.beat = .125;
    target.length = 6;
    for (auto beat : {1., 1.25, 1.75, 1.765, 2.25, 3.25, 3.75, 4.25})
        target.notes.push_back({63, beat - target.beat, .16, .6f});
    const auto mixedEdits = groove::changes(s, target, {0, 1, 2, 3}, mixed, 1, 0);
    check(mixedEdits.size() == 4, "partial/mixed source application");
    near(mixedEdits[0].start + target.beat, 1.05, 1.e-7, "last pickup cell applies its actual width");
    near(mixedEdits[1].start + target.beat, 1.258, 1.e-7, "encoded next downbeat");
    near(mixedEdits[2].start + target.beat, 1.85, 1.e-7, "stored second-bar slot");
    near(mixedEdits[3].start - mixedEdits[2].start, .015, 1.e-8, "captured groove preserves strum");
    auto swing = groove::swing(.5, 75.f);
    auto selected = std::set<int>{0, 1, 2, 3, 4, 5, 6, 7};
    auto edits = groove::changes(s, target, selected, swing, 1, 0);
    check(edits.size() == 3 && edits[0].index == 2 && edits[1].index == 3 && edits[2].index == 7,
          "bar-local swing parity");
    near(edits[0].start + target.beat, 2., 1.e-8, "offbeat in 5/8");
    near(edits[1].start - edits[0].start, .015, 1.e-8, "strum relative spacing");
    near(edits[2].start + target.beat, 4.5, 1.e-8, "offbeat after meter change");
    for (const auto &e : edits)
        target.notes[size_t(e.index)].beat = e.start;
    check(groove::changes(s, target, selected, swing, 1, 0).empty(),
          "odd-meter swing changed on second application");

    Session odd;
    odd.initialNumerator = 7;
    odd.initialDenominator = 8;
    Clip triplets;
    triplets.length = 9;
    for (double t : {0., 3.5, 4., 7., 7.5})
        triplets.notes.push_back({64, t, .17, .8f});
    auto uneven = groove::changes(odd, triplets, {0, 1, 2, 3, 4}, swing, 1, 0);
    check(uneven.size() == 2 && uneven[0].index == 2 && uneven[1].index == 4, "7/8 barlines must restart swing");
    near(uneven[0].start, 4.25, 1.e-8, "second 7/8 bar offbeat");
    GrooveTemplate partial;
    check(groove::capture(odd, triplets, {0, 1, 2, 3, 4}, 1. / 3, 1, "Odd triplet", partial).wasOk() &&
              partial.slots.size() == 11,
          "7/8 triplet partial cell");
    auto portable = folder.getChildFile("Mixed pickup.undercutgroove");
    check(groove::save(mixed, portable).wasOk(), "v2 export");
    auto json = JSON::parse(portable);
    check(int(json["version"]) == 2, "portable groove version");
    GrooveTemplate loaded;
    check(groove::load(portable, loaded).wasOk() && loaded.slots.size() == 8 && loaded.bars.size() == 2,
          "v2 reload");
    auto round = groove::preview(s, 0, loaded);
    near(round.cells[2].shift, p.cells[2].shift, 1.e-9, "file preserved timing");
    Session uniform;
    GrooveTemplate base;
    check(groove::capture(uniform, source, all, .5, 1, "Old groove", base).wasOk(), "legacy setup");
    auto encoded = groove::encode(base);
    encoded.getDynamicObject()->removeProperty("bars");
    encoded.getDynamicObject()->removeProperty("barPhase");
    encoded.getDynamicObject()->setProperty("format", "Undercut groove");
    encoded.getDynamicObject()->setProperty("version", 1);
    const auto v1 = folder.getChildFile("Old 4-4.undercutgroove");
    check(v1.replaceWithText(JSON::toString(encoded)) && groove::load(v1, loaded).wasOk(), "portable v1 import");
    check(loaded.bars.size() == 1 && loaded.bars[0].beats == 4 && loaded.barPhase == 0, "v1 4/4 interpretation");
    auto old = groove::changes(uniform, source, all, loaded, 1, 1),
         modern = groove::changes(uniform, source, all, base, 1, 1);
    check(old.size() == modern.size(), "v1 edit count");
    for (size_t i = 0; i < old.size(); ++i)
        check(old[i].index == modern[i].index && old[i].start == modern[i].start &&
                  old[i].velocity == modern[i].velocity,
              "v1 timing or accent changed");
    auto invalid = groove::encode(mixed);
    invalid["bars"].getArray()->getReference(0).getDynamicObject()->setProperty("beats", 0);
    check(groove::decode(invalid, loaded).failed(), "corrupt v2 bar accepted");

    s.folder = folder.getChildFile("Meter-aware project");
    check(createLayout(s.folder).wasOk(), "mixed project");
    s.grooves = {fromOdd, mixed};
    auto saved = saveSession(s);
    check(saved.wasOk(), "session v2 pattern save: " + saved.getErrorMessage());
    Session read;
    check(loadSession(sessionFile(s), read).wasOk() && read.grooves.size() == 2 &&
              read.grooves[0].barPhase == 1 && read.grooves[1].bars[0].beats == 1.25,
          "project lost bar shape/phase");
}

} // namespace
void checkGroove()
{
    shapeAndAccents();
    Session s;
    s.folder = File(String::fromUTF8(std::filesystem::temp_directory_path().u8string().c_str()))
                   .getChildFile("Undercut-groove-" + Uuid().toString());
    const ScopeGuard cleanup{[&] { s.folder.deleteRecursively(); }};
    check(createLayout(s.folder).wasOk(), "project layout");
    meterPatterns(s.folder);
    s.snapGrid = .5;
    auto t = makeTrack("midi", "Selected", 0);
    Clip c;
    c.name = "Pocket";
    c.length = 4;
    c.notes = {{60, 0, .48, .8f, 2, .7f}, {66, .58, .32, .4f, 3, .6f}};
    t.clips.push_back(c);
    s.tracks.push_back(t);
    auto &clip = s.tracks[0].clips[0];
    Component owner;
    std::set<int> notes{0, 1};
    int commits = 0;
    GroovePanel panel(owner, s, [&] { return &clip; }, [&] { return notes; }, [&] { ++commits; });
    control<ComboBox>(panel, "Groove subdivision").setSelectedId(1, sendNotificationSync);
    control<Button>(panel, "Capture timing and accents").onClick();
    check(commits == 1 && s.grooves.size() == 1, "capture must make a single undo checkpoint");
    const auto id = s.grooves[0].id;
    clip.notes[1].beat = .5;
    clip.controls = {{MidiControlType::polyPressure, 3, 66, 90, .60}, {MidiControlType::cc, 3, 1, 62, .60}};
    control<Slider>(panel, "Timing strength").setValue(50, sendNotificationSync);
    control<Button>(panel, "Apply groove to selected notes").onClick();
    check(commits == 2, "apply must make one undo checkpoint");
    near(clip.notes[1].beat, .54, 1.e-6, "native apply");
    for (const auto &e : clip.controls)
        near(e.beat, e.type == MidiControlType::polyPressure ? .64 : .60, 1.e-6,
             "linked pressure vs independent CC");
    near(clip.notes[1].releaseVelocity, .6, 1.e-6, "release velocity changed");
    check(clip.notes[1].channel == 3, "note channel lost");
    check(saveSession(s).wasOk(), "save pool");
    Session reopened;
    check(loadSession(sessionFile(s), reopened).wasOk(), "load pool");
    check(reopened.grooves.size() == 1 && reopened.grooves[0].id == id,
          "groove template ID failed to roundtrip");
    near(reopened.grooves[0].slots[1].offset, .16, 1.e-6, "template offset changed on reopen");
    auto path = s.folder.getChildFile("Grooves/Pocket.undercutgroove");
    check(groove::save(reopened.grooves[0], path).wasOk() && groove::save(reopened.grooves[0], path).failed(),
          "non-destructive groove export");
    GrooveTemplate imported;
    check(groove::load(path, imported).wasOk() && groove::addToPool(reopened, imported) == id &&
              reopened.grooves.size() == 1,
          "portable groove duplicated");
    imported.slots[1].offset = -.13f;
    check(groove::addToPool(reopened, imported) != id && reopened.grooves.size() == 2,
          "conflicting groove overwrote its original");
    check(groove::addToPool(reopened, imported) == reopened.grooves.back().id && reopened.grooves.size() == 2,
          "Modified groove variant duplicated on a second import");
    auto smf = s.folder.getChildFile("Sources/MIDI/Pocket.mid");
    check(exportMidi(s, 0, smf).wasOk(), "groove MIDI export");
    control<Button>(panel, "Remove selected groove").onClick();
    check(s.grooves.empty() && commits == 3, "delete groove");
}
} // namespace studio
