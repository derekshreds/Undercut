#include "../Source/Model/Comp.h"
#include "../Source/Model/Conductor.h"
#include "../Source/Model/Elastic.h"
#include <cmath>
#include <filesystem>
#include <limits>
#include <stdexcept>

namespace studio
{
namespace
{
void require(bool ok, const juce::String &message)
{
    if (!ok)
        throw std::runtime_error(("Elastic clip: " + message).toStdString());
}
void ok(const juce::Result &result)
{
    require(result.wasOk(), result.getErrorMessage());
}
void near(double actual, double expected, const char *message)
{
    require(std::abs(actual - expected) < 2.e-9, juce::String(message) + " (" + juce::String(actual, 14) +
                                                     ", expected " + juce::String(expected, 14) + ")");
}
juce::String signature(const Clip &c)
{
    return juce::JSON::toString(elastic::encode(c), true, 17) + "/" + c.id + "/" + c.file + "/" +
           juce::String(c.beat, 14) + "/" + juce::String(c.length, 14) + "/" + juce::String(c.offset, 14);
}
struct Project
{
    juce::File folder{
        juce::File(juce::String::fromUTF8(std::filesystem::temp_directory_path().u8string().c_str()))
            .getChildFile("Undercut-elastic-" + juce::Uuid().toString())};
    ~Project()
    {
        folder.deleteRecursively();
    }
};
Clip source()
{
    Clip c;
    c.file = "Sources/Audio/Original.wav";
    c.name = "Original";
    c.beat = 1.25;
    c.length = 7.5;
    c.offset = .375;
    return c;
}
void originalWindowAndPitch()
{
    ConductorMap ramp(80., 7, 8, {{0., 80., true}, {3., 128., false}, {5., 142., true}, {10., 52., false}},
                      {{1, 3, 4, 1.5}, {3, 5, 8}});
    Clip c = source();
    c.timeLocked = true;
    const auto original = c;
    ok(elastic::setPitch(c, -7., ramp));
    require(!c.elastic.enabled && c.timeLocked && c.elastic.markers.empty(), "Pitch changed warp or lock.");
    for (int n = 0; n <= 1024; ++n)
    {
        const auto b = c.length * n / 1024.;
        near(elastic::sourceAt(c, b, ramp), c.offset + ramp.secondsBetween(c.beat, c.beat + b),
             "Pitch-only raw timing");
    }
    ok(elastic::enable(c, ramp));
    require(c.elastic.enabled && !c.timeLocked && c.elastic.pitchSemitones == -7.,
            "Enabling warp lost pitch or retained the elapsed-time lock.");
    require(c.elastic.markers.size() == 4, "Captured ramp should use exact tempo segment boundaries.");
    for (int n = 0; n <= 4096; ++n)
    {
        const double b = c.length * n / 4096., s = c.offset + ramp.secondsBetween(c.beat, c.beat + b);
        near(elastic::sourceAt(c, b, ramp), s, "Enabled warp must reproduce the original ramp");
        near(elastic::localBeatAt(c, s, ramp), b, "Inverse ramp mapping");
    }
    ConductorMap revised(108.);
    for (int n = 0; n < 25; ++n)
    {
        const double b = c.length * n / 24.;
        near(elastic::sourceAt(c, b, revised), elastic::sourceAt(c, b, ramp),
             "Warp must follow the musical positions after a tempo edit");
    }
    const auto before = c;
    const double insertion = 1.375, s = elastic::sourceAt(c, insertion, ramp);
    ok(elastic::insertMarker(c, insertion, s));
    for (int n = -32; n <= 256; ++n)
    {
        const double b = c.length * n / 240.;
        near(elastic::sourceAt(c, b, ramp), elastic::sourceAt(before, b, ramp),
             "Neutral insertion altered ramp or its tangent");
        near(elastic::localBeatAt(c, elastic::sourceAt(c, b, ramp), ramp), b, "Ramp inverse/extrapolation");
    }
    near(elastic::segmentRatio(before, .5, 1.25, ramp),
         ramp.tempoAt(c.beat + 1.25) / ramp.tempoAt(c.beat + .5), "Analytic subsegment tempo ratio");
    ok(elastic::removeMarker(c, 1));
    near(elastic::sourceAt(c, 1.13, ramp), elastic::sourceAt(before, 1.13, ramp),
         "Removed neutral insertion");
    ok(elastic::disable(c, ramp));
    require(!c.elastic.enabled && c.elastic.pitchSemitones == -7. && c.file == original.file,
            "Disabling warp discarded pitch or source.");
    near(c.length, original.length, "Disabling original map must restore duration");
    ok(elastic::setPitch(c, 0., ramp));
    require(!elastic::hasSettings(c), "Resetting neutral state left stale warp material.");
}
void editsAndComp()
{
    ConductorMap map(120.);
    auto c = source();
    c.beat = 3.;
    c.length = 8.;
    c.offset = .5;
    juce::String id;
    ok(comp::addTake(c, "take two", "Sources/Audio/Take2.wav", 0., .125, 7., map, &id));
    const auto takeIds = c.takes;
    ok(elastic::enable(c, map));
    ok(elastic::setPitch(c, 3., map));
    ok(elastic::insertMarker(c, 4., 1.5));
    ok(comp::selectRange(c, id, 3., 5., map));
    near(c.compRanges[0].start, 1.25, "Comp starts in absolute stack seconds");
    near(c.compRanges[0].end, 2.25, "Comp ends in absolute stack seconds");
    require(comp::activeTake(c, 3.1, map)->id == id && comp::activeTake(c, 5.1, 120.)->id == takeIds[0].id,
            "Active take disagrees with the warp map.");
    Clip right = c, left = c;
    right.id = juce::Uuid().toString();
    const double cut = 3.375;
    ok(elastic::trimLeft(right, cut, map));
    left.length = cut;
    near(right.offset, elastic::sourceAt(c, cut, map), "Split source offset");
    near(right.beat - right.elastic.viewStart, c.beat - c.elastic.viewStart, "Split DSP origin");
    require(right.elastic.markers.size() == c.elastic.markers.size() && right.elastic.pitchSemitones == 3. &&
                right.file == c.file && right.id != c.id && left.id == c.id && right.takes[1].id == id &&
                right.takes[0].id == c.takes[0].id && right.compOrigin == c.compOrigin,
            "Split lost hidden material or take identity.");
    for (int i = 0; i < 300; ++i)
    {
        const auto x = right.length * i / 300.;
        near(elastic::sourceAt(right, x, map), elastic::sourceAt(c, x + cut, map), "Split source path");
    }
    auto visible = comp::visibleRanges(right, map);
    require(visible.size() == 2 && visible.front().takeId == id,
            "Warped right take lane shows wrong splices.");
    near(visible.front().endBeat, 5. - cut, "Visible splice position after split");
    auto copy = right;
    copy.beat += 8.;
    copy.id = juce::Uuid().toString();
    near(elastic::sourceAt(copy, 1.25, map), elastic::sourceAt(right, 1.25, map),
         "Duplicate should retain authored position and pitch.");
    ok(elastic::trimLeft(right, -.375, map));
    right.length = 3.; // visible [3,6] of the parent, with material on both sides
    const double pre = elastic::sourceAt(right, -1., map), post = elastic::sourceAt(right, 4., map);
    const auto start = elastic::sourceAt(right, 0., map), end = elastic::sourceAt(right, right.length, map);
    ok(elastic::replaceVisibleMarkers(right, {{0., start}, {1.5, 1.75}, {4., end}}, map));
    near(right.length, 4., "New quantized visible duration");
    near(elastic::sourceAt(right, -1., map), pre, "Replacement changed hidden prefix");
    near(elastic::sourceAt(right, 5., map), post, "Replacement changed hidden suffix");
    near(elastic::sourceAt(right, 1.5, map), 1.75, "Replacement failed to anchor the source");
    ok(elastic::fitBeats(right, 2., map));
    near(elastic::sourceAt(right, .75, map), 1.75, "Fit should scale existing landmarks");
    near(elastic::sourceAt(right, 3., map), post, "Fit changed hidden suffix");
    ok(elastic::fitBpm(right, 90., map));
    near(right.length, (end - start) * 1.5, "Source tempo fit");
    near(elastic::sourceAt(right, right.length * .8, map), start + .8 * (end - start),
         "Fit source tempo must make source seconds uniform");
    const auto stamp = signature(right);
    require(
        elastic::fitBeats(right, -1, map).failed() && elastic::setPitch(right, 24.1).failed() &&
            elastic::moveMarker(right, 0, 1., 1.).failed() && elastic::removeMarker(right, 0).failed() &&
            elastic::setMarkers(right, {{0., .3}, {1., .3}}).failed() &&
            elastic::insertMarker(right, .2, std::numeric_limits<double>::quiet_NaN()).failed() &&
            elastic::replaceVisibleMarkers(right, {{0., start + .1}, {right.length, end}}, map).failed() &&
            elastic::trimLeft(right, -1000., map).failed() && signature(right) == stamp,
        "A failed edit changed the clip.");
    auto invalid = right;
    invalid.timeLocked = true;
    require(elastic::validate(invalid).failed(), "Conflicting time locks were accepted.");
    ok(elastic::disable(right, map));
    near(right.length, (end - start) * 2., "Disabling warp should preserve visible source window");
    require(right.takes[1].id == id && right.elastic.pitchSemitones == 3.,
            "Disabling changed takes or pitch.");
}
void persistence()
{
    Project p;
    Session s;
    s.folder = p.folder;
    s.tracks.push_back(makeTrack("audio", "Guitar", 0));
    s.tracks.front().clips.push_back(source());
    auto &c = s.tracks.front().clips.front();
    ConductorMap map(s);
    ok(saveSession(s));
    const auto file = sessionFile(s);
    require((int)juce::JSON::parse(file)["version"] == 9,
            "A legacy session should remain readable by older hosts.");
    Session loaded;
    ok(loadSession(file, loaded));
    require(!elastic::hasSettings(loaded.tracks[0].clips[0]), "A legacy clip acquired elastic processing.");
    ok(elastic::enable(c, map));
    ok(elastic::setPitch(c, 5., map));
    ok(elastic::insertMarker(c, 3., 1.7));
    ok(elastic::trimLeft(c, .375, map));
    ok(saveSession(s));
    const auto bytes = file.loadFileAsString();
    require((int)juce::JSON::parse(file)["version"] == 10, "A warped manifest must declare version 10.");
    ok(loadSession(file, loaded));
    const auto &d = loaded.tracks[0].clips[0];
    require(d.id == c.id && d.file == c.file && d.elastic.markers.size() == c.elastic.markers.size() &&
                d.elastic.pitchSemitones == 5. && d.elastic.viewStart == .375,
            "Manifest did not preserve lineage, source, anchors or pitch.");
    for (int n = 0; n < 512; ++n)
        near(elastic::sourceAt(d, d.length * n / 512., map), elastic::sourceAt(c, c.length * n / 512., map),
             "Round-trip curve");
    for (int scenario = 0; scenario < 8; ++scenario)
    {
        auto doc = juce::JSON::parse(bytes);
        auto row = doc["tracks"][0]["clips"][0];
        auto e = row["elastic"];
        if (scenario == 0)
            e["markers"][1].getDynamicObject()->setProperty("sourceSeconds", 0.);
        if (scenario == 1)
            e["markers"][1].getDynamicObject()->setProperty("beat", 0.);
        if (scenario == 2)
            e.getDynamicObject()->setProperty("viewStart", 1e6);
        if (scenario == 3)
            e.getDynamicObject()->setProperty("pitchSemitones", "five");
        if (scenario == 4)
            row.getDynamicObject()->setProperty("timeLocked", true);
        if (scenario == 5)
            row.getDynamicObject()->setProperty("offset", 0.);
        if (scenario == 6)
            e["markers"][0].getDynamicObject()->setProperty("tempoRatioToNext", 0.);
        if (scenario == 7)
            doc.getDynamicObject()->setProperty("version", 9);
        const auto bad = p.folder.getChildFile("rejected.undercut");
        require(bad.replaceWithText(juce::JSON::toString(doc)), "Couldn't create malformed fixture.");
        Session previous;
        previous.name = "Untouched";
        require(loadSession(bad, previous).failed() && previous.name == "Untouched" &&
                    previous.tracks.empty(),
                "Malformed elastic manifest partially replaced the current project.");
    }
    c.elastic.markers[1].beat = c.elastic.markers[0].beat;
    require(saveSession(s).failed() && file.loadFileAsString() == bytes,
            "Failed save changed the last valid manifest.");
}
void sourceSlip()
{
    ConductorMap ramp(120., 4, 4, {{0., 120., true}, {12., 94., false}}, {});
    auto plain = source();
    plain.timeLocked = true;
    plain.gain.fadeIn = {0., .125, FadeLaw::equalPower, true, {}};
    plain.gain.fadeOut = {1.75, 1.9, FadeLaw::smooth, false, {}};
    const auto original = plain;
    ok(elastic::slipSource(plain, .020, ramp, {0., 30.}));
    require(plain.id == original.id && plain.beat == original.beat && plain.length == original.length &&
                plain.timeLocked && plain.file == original.file && plain.gain == original.gain,
            "A source slip changed the timeline, source identity, lock or gain envelope.");
    near(elastic::sourceAt(plain, 2., ramp), elastic::sourceAt(original, 2., ramp) + .020,
         "A source slip must shift by source seconds across a tempo ramp");
    ok(elastic::slipSource(plain, -.020, ramp, {0., 30.}));
    near(plain.offset, original.offset, "Equal opposite slips restore the head");
    const auto unchanged = signature(plain);
    require(elastic::slipSource(plain, -.4, ramp, {0., 30.}).failed() &&
                elastic::slipSource(plain, 1., ramp, {0., 2.}).failed() &&
                elastic::slipSource(plain, std::numeric_limits<double>::infinity(), ramp, {0., 30.}).failed() &&
                signature(plain) == unchanged,
            "An out-of-range slip modified a clip.");

    ConductorMap map(120.);
    auto warped = source();
    juce::String take;
    ok(comp::addTake(warped, "Alternate", "Sources/Audio/Alternate.wav", 0., .25, 8., map, &take));
    ok(elastic::enable(warped, map));
    ok(elastic::insertMarker(warped, 4., 2.05));
    ok(elastic::setPitch(warped, -3., map));
    ok(comp::selectRange(warped, take, 3., 4.5, map));
    ok(elastic::trimLeft(warped, 1.5, map));
    warped.length = 4.;
    auto before = warped;
    ok(elastic::slipSource(warped, .08, map, {0., 20.}));
    auto e = warped;
    e.elastic.viewStart = before.elastic.viewStart;
    require(juce::JSON::toString(elastic::encode(e), true, 17) ==
                juce::JSON::toString(elastic::encode(before), true, 17),
            "Warp slip rewrote the material anchors or pitch.");
    near(warped.offset, before.offset + .08, "Warp slip shifts the source head by milliseconds");
    require(warped.beat == before.beat && warped.length == before.length && warped.id == before.id &&
                warped.takes.back().id == before.takes.back().id && warped.compOrigin == before.compOrigin &&
                warped.compRanges.front().start == before.compRanges.front().start,
            "Warp slip changed the clip timeline or the comp stack.");
    require(elastic::slipSource(warped, 3., map, {0., 20.}).failed(),
            "Warp slip escaped the authored material.");
    ok(elastic::slipSource(warped, -.08, map, {0., 20.}));
    near(warped.elastic.viewStart, before.elastic.viewStart, "Equal opposite slips restore the warped view");
}
} // namespace
void checkElasticModel()
{
    originalWindowAndPitch();
    editsAndComp();
    persistence();
    sourceSlip();
}
} // namespace studio
