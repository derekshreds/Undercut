#include "../Source/Model/ClipGain.h"
#include "../Source/Model/Elastic.h"
#include "../Source/Model/Conductor.h"
#include "../Source/Model/Comp.h"
#include <juce_audio_formats/juce_audio_formats.h>
#include <filesystem>
#include <stdexcept>

namespace studio
{
namespace
{
using namespace juce;
namespace cg = clipGain;
void demand(bool yes, const String &why)
{
    if (!yes)
        throw std::runtime_error(("Clip gain: " + why).toStdString());
}
void ok(const Result &r)
{
    demand(r.wasOk(), r.getErrorMessage());
}
void near(double a, double b, const String &why, double tolerance = 2.e-11)
{
    demand(std::abs(a - b) <= tolerance, why + " actual=" + String(a, 15) + " expected=" + String(b, 15));
}
Clip region(double at = 0., double length = 4., double offset = 0.)
{
    Clip c;
    c.name = "Mallets";
    c.file = "Sources/Audio/Mallets.wav";
    c.beat = at;
    c.length = length;
    c.offset = offset;
    return c;
}
struct Temp
{
    File path{File(String::fromUTF8(std::filesystem::temp_directory_path().u8string().c_str()))
                  .getChildFile("Undercut-gain-" + Uuid().toString())};
    Temp()
    {
        ok(createLayout(path));
        WavAudioFormat wav;
        auto file = path.getChildFile(region().file);
        std::unique_ptr<OutputStream> out = file.createOutputStream();
        auto w = wav.createWriterFor(
            out, AudioFormatWriterOptions{}.withSampleRate(8000).withNumChannels(2).withBitsPerSample(24));
        demand(bool(w), "Cannot write source fixture");
        AudioBuffer<float> samples(2, 64000);
        for (int i = 0; i < 64000; ++i)
        {
            samples.setSample(0, i, float(.4 * std::sin(i * .013)));
            samples.setSample(1, i, float(.2 * std::cos(i * .023)));
        }
        demand(w->writeFromAudioSampleBuffer(samples, 0, 64000), "Write failed.");
    }
    ~Temp()
    {
        path.deleteRecursively();
    }
};
void laws()
{
    ConductorMap map(120.);
    auto c = region();
    demand(cg::isIdentity(c.gain) && !cg::hasSettings(c.gain), "Default stage");
    ok(cg::setTrim(c, -3.f));
    ok(cg::setNode(c, -1, 0, -12, GainInterpolation::linearDb, false, map));
    ok(cg::setNode(c, -1, 4, 6, GainInterpolation::hold, false, map));
    near(cg::gainAt(c, 2, map), std::pow(10., -6. / 20.), "Linear dB");
    ok(cg::setNode(c, 0, 0, -12, GainInterpolation::hold, false, map));
    near(cg::gainAt(c, 3.9999, map), std::pow(10., -15. / 20.), "Held point");
    near(cg::gainAt(c, 4, map), std::pow(10., 3. / 20.), "Exact new point");
    ok(cg::setNode(c, 0, 0, -12, GainInterpolation::smooth, false, map));
    near(cg::gainAt(c, 1, map), std::pow(10., (-15. + 18 * .15625) / 20.), "Smooth dB interpolation");
    ok(cg::setNode(c, 0, 0, -12, GainInterpolation::linearDb, true, map));
    near(cg::gainAt(c, 0, map), 0., "Muted endpoint");
    near(cg::gainAt(c, 2, map), .5 * std::pow(10., 3. / 20.), "Continuous ramp from true zero");
    ok(cg::setMuted(c, true));
    ok(cg::setPolarity(c, true));
    near(cg::gainAt(c, 2, map), 0., "Clip mute");
    ok(cg::setMuted(c, false));
    near(cg::gainAt(c, 2, map), -.5 * std::pow(10., 3. / 20.), "Polarity");
    ok(cg::setBypassed(c, true));
    near(cg::gainAt(c, 2, map), 1., "Original stage bypass");
    ok(cg::setBypassed(c, false));
    const auto before = c.gain;
    demand(cg::setNode(c, 1, 0, -4, GainInterpolation::smooth, false, map).failed() &&
               cg::setTrim(c, -111).failed() && c.gain == before,
           "Invalid edit changed state");
    for (auto law : {FadeLaw::linear, FadeLaw::equalPower, FadeLaw::smooth})
        for (int n = 0; n <= 100; ++n)
        {
            const double t = n * .01, a = cg::fadeLaw(law, t, true), b = cg::fadeLaw(law, t, false);
            near(law == FadeLaw::equalPower ? a * a + b * b : a + b, 1., "Complementary fade law");
        }
}
void ride()
{
    ConductorMap map(120.);
    auto c = region(1., 4., 2.);
    c.gain.rideNodes = {{0., -14, GainInterpolation::smooth, false},
                        {6., 11, GainInterpolation::linearDb, false},
                        {9., -13, GainInterpolation::smooth, true}};
    c.gain.nodes = {{0., -3, GainInterpolation::hold, false}, {6., -2, GainInterpolation::linearDb, false}};
    ok(cg::setTrim(c, 1.5f));
    ok(cg::setFade(c, true, .25, 1., FadeLaw::equalPower, map));
    const auto original = c.gain;
    std::vector<ClipGainNode> proposal{
        {2., 3, GainInterpolation::linearDb, false}, {3., -8, GainInterpolation::smooth, false}, {4., -2}};
    ok(cg::replaceVisibleRide(c, proposal, map));
    demand(c.gain.nodes == original.nodes && c.gain.fadeIn == original.fadeIn &&
               c.gain.trimDb == original.trimDb,
           "Writing ride touched manual gain/fade/trim");
    for (int i = 0; i < 11000; ++i)
    {
        double t = i * .001;
        double actual = cg::rideAt(c.gain, t);
        near(actual, t >= 2. && t < 4. ? cg::laneAt(proposal, t) : cg::rideAt(original, t),
             "Hidden smooth ride or replacement");
    }
    auto prior = c.gain;
    c.offset = 3.;
    c.length = 4.;
    ok(cg::replaceVisibleRide(c, {}, map));
    for (int i = 0; i < 11000; ++i)
    {
        double t = i * .001;
        near(cg::rideAt(c.gain, t), t >= 3 && t < 5 ? 1. : cg::rideAt(prior, t),
             "Clearing a second cropped window damaged retained ride");
    }
    c.offset = 7.;
    c.length = 1.;
    prior = c.gain;
    ok(cg::replaceVisibleRide(c, {{7., 4}}, map));
    for (int i = 0; i < 11000; ++i)
    {
        double t = i * .001;
        near(cg::rideAt(c.gain, t), t >= 7. && t < 7.5 ? cg::level(4) : cg::rideAt(prior, t),
             "Amplitude-domain hidden segment");
    }
    auto bad = c.gain;
    demand(cg::replaceVisibleRide(c, {{0., 12}}, map).failed() && c.gain == bad,
           "Out-of-window ride committed");
}
void splitAndWarp()
{
    Session s;
    s.bpm = 92;
    s.tempos = {{0, 92, true}, {7.5, 157, false}, {14, 74, false}};
    s.meters = {{2, 7, 8}};
    ConductorMap clock(s);
    auto c = region(1.14159, 8., .733333);
    ok(cg::setNode(c, -1, 0, -4, GainInterpolation::smooth, false, clock));
    ok(cg::setNode(c, -1, 8, 5, GainInterpolation::linearDb, false, clock));
    ok(cg::setFade(c, true, .1, 3.47, FadeLaw::smooth, clock));
    ok(cg::setFade(c, false, 5., 8., FadeLaw::equalPower, clock));
    Clip left, right;
    const double cut = 1.93877;
    ok(cg::split(c, cut, clock, left, right));
    demand(c.id == left.id && right.id != c.id && right.file == c.file && right.gain.sourceAnchor == c.offset,
           "Fractional split lost source anchor");
    for (int i = 0; i <= 3000; ++i)
    {
        double x = c.length * i / 3000.;
        near(cg::gainAt(c, x, clock),
             x < cut ? cg::gainAt(left, x, clock) : cg::gainAt(right, x - cut, clock),
             "Split changed source-anchored automation");
    }
    auto warped = c;
    ok(elastic::enable(warped, clock));
    const double source = elastic::sourceAt(warped, 2., clock);
    ok(elastic::insertMarker(warped, 2., source));
    ok(cg::setNode(warped, -1, 2., -11, GainInterpolation::smooth, false, clock));
    const auto stored = warped.gain.nodes;
    int index = 0;
    for (auto &m : warped.elastic.markers)
    {
        if (m.sourceSeconds == source)
            break;
        ++index;
    }
    ok(elastic::moveMarker(warped, index, 3.1, source));
    near(cg::nodeBeat(warped, 1, clock), 3.1, "Gain point failed to follow moved warp anchor");
    ok(elastic::fitBeats(warped, 4., clock));
    near(cg::nodeBeat(warped, 1, clock), 1.55, "Gain point failed to follow fitted source");
    demand(warped.gain.nodes == stored, "Changing a warp rewrote source gain nodes");
}
void pairAndPersistence()
{
    Temp temp;
    Session s;
    s.folder = temp.path;
    s.bpm = 120;
    s.tracks.push_back(makeTrack("audio", "Splice", 0));
    auto &t = s.tracks.front();
    auto a = region(1.125, 4., 1.);
    auto b = region(5.125, 3., 1.5);
    t.clips = {a, b};
    ConductorMap map(s);
    auto file = temp.path.getChildFile(a.file);
    MemoryBlock raw;
    demand(file.loadFileAsData(raw), "No source");
    ok(cg::crossfade(s, 0, 0, 1, 1.25, FadeLaw::equalPower));
    auto &left = t.clips[0];
    auto &right = t.clips[1];
    near(left.beat, a.beat, "Outgoing head moved");
    near(right.beat + right.length, b.beat + b.length, "Incoming tail moved");
    near(elastic::sourceAt(right, b.beat - right.beat, map), b.offset,
         "Extending incoming handle shifted its original material");
    const auto id = left.gain.fadeOut.pairId;
    demand(id.isNotEmpty() && id == right.gain.fadeIn.pairId, "Unlinked pair");
    auto checkPair = [&](double start, double length, FadeLaw law)
    {
        for (int i = 0; i <= 1000; ++i)
        {
            double beat = start + length * i / 1000.;
            double lo = cg::gainAt(t.clips[0], beat - t.clips[0].beat, map),
                   hi = cg::gainAt(t.clips[1], beat - t.clips[1].beat, map);
            near(law == FadeLaw::equalPower ? lo * lo + hi * hi : lo + hi, 1., "Pair not complementary");
        }
    };
    checkPair(right.beat, 1.25, FadeLaw::equalPower);
    const double start = right.beat + .12;
    ok(cg::setPairRange(t, id, start, start + .88, FadeLaw::smooth));
    checkPair(start, .88, FadeLaw::smooth);
    auto before = t.clips;
    demand(cg::setPairRange(t, id, 0, 100, FadeLaw::linear).failed() && left.gain == before[0].gain &&
               right.gain == before[1].gain,
           "Failed paired edit partially altered regions");
    auto original = left;
    Clip l, r;
    const double cut = start + .4 - original.beat;
    ok(cg::split(original, cut, map, l, r));
    t.clips[0] = l;
    t.clips.push_back(r);
    ok(cg::setPairRange(t, id, start, start + .7, FadeLaw::equalPower));
    for (int i = 0; i < 1000; ++i)
    {
        auto at = start + .7 * i / 1000.;
        auto &part = at < r.beat ? t.clips[0] : t.clips[2];
        double x = cg::gainAt(part, at - part.beat, map),
               y = cg::gainAt(t.clips[1], at - t.clips[1].beat, map);
        near(x * x + y * y, 1., "Split pair failed to retain its continuous phase");
    }
    t.clips[0].timeLocked = true;
    const double oldStart = t.clips[0].beat + cg::fadeRange(t.clips[0], false, map).getStart();
    s.bpm = 138;
    reprojectTimeLockedClips(s, map);
    near(t.clips[0].beat + cg::fadeRange(t.clips[0], false, ConductorMap(s)).getStart(), oldStart,
         "Time-lock broke shared musical crossfade");
    auto& measured=t.clips[1];
    measured.gain.rideNodes={{0,-8,GainInterpolation::smooth,false},{7,0,GainInterpolation::linearDb,true}};
    const ConductorMap changedMap(s);
    const auto midSource=elastic::sourceAt(measured,measured.length*.5,changedMap);
    ok(cg::replaceVisibleRide(measured,{{midSource,2.3,GainInterpolation::smooth,false}},changedMap));
    ok(cg::setNode(measured,-1,.25,-4.75f,GainInterpolation::hold,false,changedMap));
    ok(cg::setTrim(measured,1.5f));ok(cg::setPolarity(measured,true));
    ok(saveSession(s));
    auto manifest = sessionFile(s);
    auto bytes = manifest.loadFileAsString();
    demand(int(JSON::parse(bytes)["version"]) == 13, "Edited audio is not schema 13");
    Session reopen;
    ok(loadSession(manifest, reopen));
    demand(reopen.tracks[0].clips[0].gain.fadeOut.pairId == id &&
               reopen.tracks[0].clips[2].gain.sourceAnchor == r.gain.sourceAnchor,
           "Lost split or pair metadata on reopen");
    const auto& savedGain=reopen.tracks[0].clips[1].gain;
    for(int i=0;i<1000;++i){double t=i*.008;near(cg::gainAt(measured.gain,t,1.),cg::gainAt(savedGain,t,1.),"Persistent manual / shaped ride and polarity");}
    auto rawPart=t.clips[2];const auto anchor=rawPart.gain.sourceAnchor;
    ok(comp::addTake(rawPart,"Alternate",rawPart.file,0.,0.,1.,changedMap));
    near(rawPart.compOrigin,anchor,"First take insertion lost prior source sample anchor");
    MemoryBlock check;
    demand(file.loadFileAsData(check) && check == raw, "Gain edits modified source bytes");
    for (int i = 0; i < 5; ++i)
    {
        auto doc = JSON::parse(bytes);
        auto row = doc["tracks"][0]["clips"][0];
        auto g = row["gainStage"];
        if (i == 0)
            g.getDynamicObject()->setProperty("trimDb", 100.);
        if (i == 1)
            g["fadeOut"].getDynamicObject()->setProperty("pairId", "../escape");
        if (i == 2)
            g["fadeOut"].getDynamicObject()->setProperty("law", 14);
        if (i == 3)
            g.getDynamicObject()->setProperty("muted", "yes");
        if (i == 4)
            doc.getDynamicObject()->setProperty("version", 12);
        auto bad = temp.path.getChildFile("Bad.undercut");
        demand(bad.replaceWithText(JSON::toString(doc)), "Bad fixture");
        Session previous;
        previous.name = "Retained";
        demand(loadSession(bad, previous).failed() && previous.name == "Retained" && previous.tracks.empty(),
               "Invalid gain metadata partially replaced project");
    }
    t.clips = {region(0, 4, 6.), region(4, 4, 0.)};
    s.bpm = 120;
    auto saved = t.clips;
    demand(cg::crossfade(s, 0, 0, 1, 1., FadeLaw::linear).failed() && t.clips[0].gain == saved[0].gain &&
               t.clips[1].beat == 4.,
           "Missing handles caused a hidden move");
    ok(cg::crossfade(s, 0, 0, 1, 1., FadeLaw::linear, true));
    near(t.clips[1].beat, 3., "Explicit overlap move");
    checkPair(3., 1., FadeLaw::linear);
    cg::detachPairs(t, 1);
    demand(t.clips[1].gain.fadeIn.pairId.isEmpty() && t.clips[0].gain.fadeOut.pairId.isEmpty(),
           "Paired detachment left an orphan");
    t.clips = {a};
    ok(saveSession(s));
    demand(int(JSON::parse(manifest)["version"]) == 9, "A plain session should keep schema 9");
}
} // namespace
void checkClipGain()
{
    laws();
    ride();
    splitAndWarp();
    pairAndPersistence();
}
} // namespace studio
