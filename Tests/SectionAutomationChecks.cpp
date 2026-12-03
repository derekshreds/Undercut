#include "../Source/Engine/Render.h"
#include "../Source/Model/AutomationCurve.h"
#include "../Source/Model/Conductor.h"
#include "../Source/Model/SectionAutomation.h"
#include <filesystem>
#include <juce_audio_formats/juce_audio_formats.h>
#include <stdexcept>

namespace studio
{
namespace
{
using namespace juce;
using sectionAutomation::Span;
using Curve = std::vector<Point>;
void expect(bool ok, const String &why)
{
    if (!ok)
        throw std::runtime_error(("Section automation: " + why).toStdString());
}
void passed(Result r) { expect(r.wasOk(), r.getErrorMessage()); }
// Independent Bernstein evaluation, including the clamp used by overshooting authored control pairs.
double sample(const Curve &points, double beat, float initial, bool holdInitial)
{
    auto it = std::upper_bound(points.begin(), points.end(), beat,
                               [](double b, const Point &p) { return b < p.beat; });
    if (it == points.end())
        return points.empty() ? initial : points.back().value;
    Point a = it == points.begin()
                  ? Point{0, initial, holdInitial ? Interpolation::hold : Interpolation::linear}
                  : *(it - 1);
    if (a.interpolation == Interpolation::hold || it->beat <= a.beat)
        return a.value;
    const double t = (beat - a.beat) / (it->beat - a.beat), u = 1 - t;
    double progress = t;
    if (a.interpolation == Interpolation::bezier)
        progress = std::clamp(t * t * t + 3 * u * t * t * a.handle2 + 3 * u * u * t * a.handle1, 0., 1.);
    const double end = it->incomingValue >= 0 ? it->incomingValue : it->value;
    return a.value + progress * (end - a.value);
}
void compare(const Curve &source, const Curve &dest, const std::vector<Span> &order, float initial, bool hold,
             double tolerance = 9.e-7)
{
    for (const auto &span : order)
        for (int i = 0; i < 2048; ++i)
        {
            const double local = i * (span.sourceEnd - span.sourceStart) / 2048.;
            const auto original = sample(source, span.sourceStart + local, initial, hold);
            const auto revised = sample(dest, span.destinationStart + local, initial, hold);
            if (std::abs(original - revised) > tolerance)
                expect(false, "source " + String(span.sourceStart + local, 9) + " mapped to " +
                                  String(span.destinationStart + local, 9) +
                                  " original=" + String(original, 9) + " actual=" + String(revised, 9));
        }
}
void signalFile(const File &f, int rate)
{
    auto out = f.createOutputStream();
    std::unique_ptr<OutputStream> stream(std::move(out));
    WavAudioFormat wav;
    auto w = wav.createWriterFor(
        stream, AudioFormatWriterOptions().withNumChannels(2).withSampleRate(rate).withBitsPerSample(24));
    expect(bool(w), "test PCM writer");
    AudioBuffer<float> block(2, 2048);
    for (int i = 0; i < block.getNumSamples(); ++i)
    {
        block.setSample(0, i, .25f);
        block.setSample(1, i, -.125f);
    }
    for (int count = rate * 5; count > 0; count -= block.getNumSamples())
        expect(w->writeFromAudioSampleBuffer(block, 0, std::min(count, block.getNumSamples())),
               "test PCM write");
}
std::vector<float> render(const Session &s, int rate, int samples)
{
    AudioFormatManager fm;
    fm.registerBasicFormats();
    AudioPluginFormatManager pm;
    KnownPluginList keys;
    RenderGraph graph(s, fm, pm, keys, rate, 256, true);
    std::vector<float> data(size_t(samples), 0.f);
    AudioBuffer<float> block(2, 256);
    int k = 0;
    const int sizes[]{111, 32, 247, 9, 128};
    for (int i = 0; i < samples;)
    {
        const int n = std::min(samples - i, sizes[k++ % 5]);
        block.clear();
        graph.render(block, i, n, true, nullptr, i == 0);
        std::copy_n(block.getReadPointer(0), n, data.begin() + i);
        i += n;
    }
    return data;
}
} // namespace
void checkSectionAutomation()
{
    using namespace juce;
    namespace sec = sectionAutomation;
    Session original;
    original.bpm = 120;
    original.master = 1;
    original.tracks.push_back(makeTrack("audio", "Constant source", 0));
    original.tracks.push_back(makeTrack("return", "Dry receive", 1));
    auto &t = original.tracks.front();
    t.gain = 1.f;
    // Deliberately non-monotone and clipped both above and below the two endpoint values.
    const Curve shaped{{.48, .19f, Interpolation::bezier, 3.8f, -3.1f},
                       {3.5, .88f, Interpolation::hold},
                       {4.125, .32f, Interpolation::linear},
                       {6.5, .72f, Interpolation::bezier, .2f, .84f},
                       {8., .41f}};
    {
        constexpr double first = 1.234375, last = 5.875;
        constexpr float low = .17f, high = .93f, initial = .09f;
        auto ramp = shaped;
        passed(sec::writeRamp(ramp, initial, Interpolation::linear, 1.f,
                              {last, high}, {first, low}, sec::RampShape::easeIn));
        auto verify = [&](double beat) {
            const auto t = (beat - first) / (last - first);
            const auto expected = (t >= 0. && t < 1.) ? low + (high - low) * t * t * t
                                                       : sample(shaped, beat, initial, false);
            expect(std::abs(sample(ramp, beat, initial, false) - expected) < 1.5e-6,
                   "a reverse drag shaped or cropped the wrong beats at " + String(beat, 9));
        };
        for (int i = 0; i < 8192; ++i) verify(double(i) / 791.);
        for (const auto beat : {first - 1.e-7, first, last - 1.e-7, last}) verify(beat);
        const auto before = ramp;
        expect(sec::writeRamp(ramp, initial, Interpolation::linear, 1.f, {1., .2f}, {1., .4f},
                              sec::RampShape::sCurve).failed() && ramp == before,
               "a zero-length ramp changed the curve");
        expect(sec::writeRamp(ramp, initial, Interpolation::linear, 1.f, {1., .2f}, {2., 1.2f},
                              sec::RampShape::sCurve).failed() && ramp == before,
               "an invalid ramp value changed the curve");
        Curve empty;
        passed(sec::writeRamp(empty, initial, Interpolation::linear, 1.f,
                              {1., .8f}, {2., .2f}, sec::RampShape::sCurve));
        expect(std::abs(sample(empty, .999, initial, false) - initial) < 1.e-7 &&
                   std::abs(sample(empty, 1.5, initial, false) - .5) < 1.e-7 &&
                   std::abs(sample(empty, 2., initial, false) - initial) < 1.e-7,
               "a descending ramp on an empty lane lost its static value or midpoint");
    }
    {
        const Range<double> source{1.4375, 4.375}, destination{5.1875, 9.96875};
        constexpr float initial = .09f;
        std::vector<sec::Fragment> copied, fitted;
        passed(sec::captureFragments(shaped, initial, Interpolation::linear, 1.f, {source}, source.getStart(), copied));
        passed(sec::fitFragments(copied, source.getLength(), destination, fitted));
        Curve pasted;
        passed(sec::overlayFragments(shaped, initial, Interpolation::linear, 1.f, fitted, 0., pasted));
        auto verify = [&](double at) {
            const auto from = destination.contains(at) ? source.getStart() + source.getLength() *
                (at - destination.getStart()) / destination.getLength() : at;
            expect(std::abs(sample(pasted, at, initial, false) - sample(shaped, from, initial, false)) < 1.5e-6,
                   "fitted automation distorted a point or changed a value outside its window at " + String(at, 9));
        };
        for (int i = 0; i < 8192; ++i) verify(i / 731.);
        for (auto at : {destination.getStart() - 1.e-7, destination.getStart(), destination.getEnd() - 1.e-7,
                        destination.getEnd()}) verify(at);

        const Curve stepped{{.25, .22f, Interpolation::hold}, {1.5, .77f, Interpolation::hold},
                            {2.3125, .43f, Interpolation::hold}, {5.25, .55f, Interpolation::hold},
                            {7.5, .31f, Interpolation::hold}};
        const Range<double> motif{.625, 3.125}, shorter{5.0625, 5.84375};
        passed(sec::captureFragments(stepped, .09f, Interpolation::hold, 1.f, {motif}, motif.getStart(), copied));
        passed(sec::fitFragments(copied, motif.getLength(), shorter, fitted));
        passed(sec::overlayFragments(stepped, .09f, Interpolation::hold, 1.f, fitted, 0., pasted));
        const auto jump = shorter.getStart() + (1.5 - motif.getStart()) / motif.getLength() * shorter.getLength();
        const auto next = shorter.getStart() + (2.3125 - motif.getStart()) / motif.getLength() * shorter.getLength();
        expect(sample(pasted, shorter.getStart() - 1.e-7, .09f, true) == .43f &&
               sample(pasted, shorter.getStart(), .09f, true) == .22f &&
               sample(pasted, jump - 1.e-7, .09f, true) == .22f && sample(pasted, jump, .09f, true) == .77f &&
               sample(pasted, next - 1.e-7, .09f, true) == .77f && sample(pasted, next, .09f, true) == .43f &&
               sample(pasted, shorter.getEnd() - 1.e-7, .09f, true) == .43f &&
               sample(pasted, shorter.getEnd(), .09f, true) == .55f,
               "fitting a stepped motif blurred a jump or rounded its handoff to the original lane");

        const std::vector<sec::Fragment> dense{{{0., 1.}, {{0., .5f}, {.5, .6f}, {.500000002, .7f}, {1., .9f}}}};
        const auto retained = fitted.front().points;
        expect(sec::fitFragments(dense, 1., {5., 5.002}, fitted).failed() && fitted.front().points == retained,
               "a destination with too little resolution partially collapsed the copied automation");
    }
    {
        const Range<double> range{1.375, 6.875};
        auto gain = shaped;
        auto parameter = shaped;
        constexpr double trimDb = -4.;
        const auto factor = std::pow(10., trimDb / 20.);
        passed(sec::trimRange(gain, shaped.front().value, Interpolation::hold, 4.f, range,
                             sec::TrimUnit::decibels, trimDb));
        passed(sec::trimRange(parameter, .09f, Interpolation::linear, 1.f, range,
                             sec::TrimUnit::normalized, .1));
        auto check = [&](double beat) {
            const auto oldGain = sample(shaped, beat, shaped.front().value, true);
            const auto oldParameter = sample(shaped, beat, .09f, false);
            expect(std::abs(sample(gain, beat, shaped.front().value, true) -
                            oldGain * (range.contains(beat) ? factor : 1.)) < 1.5e-6 &&
                       std::abs(sample(parameter, beat, .09f, false) -
                                (oldParameter + (range.contains(beat) ? .1 : 0.))) < 1.5e-6,
                   "manual trim changed the curve shape or a value outside the range at beat " + String(beat, 9));
        };
        for (int i = 0; i < 8192; ++i) check(double(i) / 791.);
        for (auto beat : {0., range.getStart() - 1.e-7, range.getStart(), 3.5, 4.125, 6.5,
                          range.getEnd() - 1.e-7, range.getEnd(), 8.})
            check(beat);
        const auto before = parameter;
        expect(sec::trimRange(parameter, .09f, Interpolation::linear, 1.f, range,
                              sec::TrimUnit::normalized, .9).failed() && parameter == before,
               "out-of-range trim partially changed a lane");
        passed(sec::trimRange(parameter, .09f, Interpolation::linear, 1.f, range, sec::TrimUnit::normalized, 0.));
        expect(parameter == before, "zero trim created redundant automation points");
        Curve empty;
        passed(sec::trimRange(empty, .4f, Interpolation::linear, 1.f, {1., 2.}, sec::TrimUnit::normalized, -.1));
        expect(std::abs(sample(empty, .999, .4f, false) - .4) < 1.e-7 &&
                   std::abs(sample(empty, 1., .4f, false) - .3) < 1.e-7 &&
                   std::abs(sample(empty, 2., .4f, false) - .4) < 1.e-7,
               "trim on an empty lane lost either the static setting or its temporary offset");
    }
    t.automation = shaped;
    t.pan = -.43f;
    t.panAutomation = shaped;
    t.sends.push_back({original.tracks[1].id, .22f, true, true, shaped});
    PluginSlot fx;
    fx.identifier = "eq";
    t.inserts.push_back(fx);
    ParameterLane lane;
    lane.instanceId = fx.instanceId;
    lane.parameterId = "trim";
    lane.parameterIndex = 7;
    lane.initialValue = .09f;
    lane.points = shaped;
    t.parameterLanes.push_back(lane);
    PluginSlot masterFx;
    masterFx.identifier = "eq";
    original.masterPostFx.push_back(masterFx);
    lane.instanceId = masterFx.instanceId;
    lane.discrete = true;
    lane.enabled = false;
    lane.id = Uuid().toString();
    original.masterParameterLanes.push_back(lane);
    const std::vector<Span> order{{2.37, 5., 0.}, {0., 2.37, 2.63}, {5., 6.38, 5.}, {4.125, 6.5, 6.38}};
    auto edited = original;
    passed(sec::splice(original, order, edited));
    const auto &a = edited.tracks.front();
    expect(sec::usesIncoming(edited) && !sec::usesIncoming(original), "one-sided endpoints");
    compare(shaped, a.automation, order, shaped.front().value, true);
    compare(shaped, a.panAutomation, order, automation::panToUnit(t.pan), false);
    compare(shaped, a.sends.front().automation, order, .22f, false);
    compare(shaped, a.parameterLanes.front().points, order, .09f, false);
    compare(shaped, edited.masterParameterLanes.front().points, order, .09f, true);
    expect(!edited.masterParameterLanes.front().enabled && a.parameterLanes[0].id == t.parameterLanes[0].id &&
               a.inserts[0].instanceId == t.inserts[0].instanceId,
           "lane identity, state or bypass changed");
    auto unchanged = a.automation;
    expect(sec::splice(original, {{1, 2, 0}, {0, 1, 2}}, edited).failed() &&
               unchanged == edited.tracks.front().automation,
           "invalid gap partially rewrote the arrangement");
    // Recut a curve that already has one-sided limits and turnarounds.
    const std::vector<Span> again{{1.64, 3.82, 0}, {5.61, 7.2, 2.18}, {0, 1.11, 3.77}};
    auto second = edited;
    passed(sec::splice(edited, again, second));
    compare(edited.tracks.front().automation, second.tracks.front().automation, again,
            edited.tracks.front().automation.front().value, true);
    compare(edited.tracks.front().panAutomation, second.tracks.front().panAutomation, again,
            automation::panToUnit(t.pan), false);
    const auto dir = File(String::fromUTF8(std::filesystem::temp_directory_path().u8string().c_str()))
                         .getChildFile("Undercut section curves " + Uuid().toString());
    ScopeGuard cleanup{[&] { dir.deleteRecursively(); }};
    edited.folder = dir;
    auto legacy = edited;
    legacy.manifestName = "Legacy curves.undercut";
    legacy.tracks.front().panAutomation.clear();
    passed(saveSession(legacy));
    const auto oldManifest = JSON::parse(sessionFile(legacy));
    expect(int(oldManifest["version"]) == 15 && !oldManifest["tracks"].getArray()->getReference(0).hasProperty("panAutomation"),
           "curve-free sessions received new Pan format data");
    passed(saveSession(edited));
    expect(int(JSON::parse(sessionFile(edited))["version"]) == 19, "pan automation lost its schema version");
    Session restored;
    passed(loadSession(sessionFile(edited), restored));
    compare(shaped, restored.tracks.front().automation, order, shaped.front().value, true);
    compare(shaped, restored.tracks.front().panAutomation, order, automation::panToUnit(t.pan), false);
    auto damaged = JSON::parse(sessionFile(edited));
    auto first = damaged["tracks"].getArray()->getReference(0);
    auto point = first["automation"].getArray()->getReference(0);
    point.getDynamicObject()->setProperty("arrival", -12.);
    const auto bad = dir.getChildFile("Invalid.undercut");
    expect(bad.replaceWithText(JSON::toString(damaged)), "broken fixture");
    const auto retained = restored.tracks.front().automation;
    expect(loadSession(bad, restored).failed() && retained == restored.tracks.front().automation,
           "invalid endpoint published partially loaded session");
    // Use a constant reference waveform, so oscillator history and clip content cannot mask a gain error.
    const std::vector<Span> windows{{2.375, 4.125, 0.}, {0., 2.375, 1.75}, {4.125, 6.5, 4.125}};
    for (int rate : {44100, 48000, 96000})
    {
        Session s;
        s.folder = dir;
        s.master = 1.f;
        s.bpm = 120.;
        auto track = makeTrack("audio", "Gain reference", 0);
        track.gain = 1.;
        track.automation = shaped;
        auto f = dir.getChildFile("Constant " + String(rate) + ".wav");
        signalFile(f, rate);
        Clip clip;
        clip.name = "Voltage";
        clip.file = f.getFileName();
        clip.length = 9.;
        track.clips.push_back(clip);
        s.tracks.push_back(track);
        auto moved = s;
        passed(sec::splice(s, windows, moved));
        const int end = int(std::llround(6.5 * rate * .5)) + 8;
        auto pcm = render(moved, rate, end), reference = render(s, rate, end);
        expect(*std::max_element(pcm.begin(), pcm.end()) > .15f, "reference gain render was silent");
        const Range<double> trim{1.25, 4.5};
        auto trimmed = s;
        passed(sec::trimRange(trimmed.tracks[0].automation, shaped.front().value, Interpolation::hold, 4.f, trim,
                             sec::TrimUnit::decibels, 20. * std::log10(.5)));
        const auto trimmedPCM = render(trimmed, rate, end);
        const ConductorMap trimClock(trimmed);
        const auto firstTrim = trimClock.beatToFrame(trim.getStart(), rate);
        const auto lastTrim = trimClock.beatToFrame(trim.getEnd(), rate);
        for (int i = 0; i < end; ++i)
        {
            const auto expected = reference[size_t(i)] * (i >= firstTrim && i < lastTrim ? .5f : 1.f);
            // Reprojected cubic subdivision markers can round to the nearest sample. At rates
            // where both trim boundaries are exact, check those boundary samples too.
            if ((rate != 44100 || (i != firstTrim && i != lastTrim)) &&
                std::abs(trimmedPCM[size_t(i)] - expected) >= 2.e-5f)
                expect(false, "rendered gain trim at " + String(rate) + " Hz, frame " + String(i) +
                             ", expected " + String(expected, 8) + ", got " + String(trimmedPCM[size_t(i)], 8));
        }
        const auto clock = ConductorMap(moved);
        // A source marker and its translated destination can independently round by half a frame.
        for (const auto &span : windows)
        {
            const int sourceStart = int(clock.beatToFrame(span.sourceStart, rate));
            const int start = int(clock.beatToFrame(span.destinationStart, rate));
            const int stop =
                int(clock.beatToFrame(span.destinationStart + span.sourceEnd - span.sourceStart, rate));
            for (int i = start; i < stop; ++i)
            {
                const auto j = sourceStart + i - start;
                if (i < 10 || j < 10)
                    continue;
                // At a discontinuity only the frame selected by the destination's own rounding is
                // authoritative.
                double b = span.sourceStart + 2. * (i - start) / rate;
                bool check = true;
                for (const auto &p : shaped)
                    if (std::abs(b - p.beat) < 4. / rate)
                        check = false;
                if (check && std::abs(pcm[size_t(i)] - reference[size_t(j)]) > 9.e-5f)
                    expect(false, "render diverged at " + String(rate) + " Hz / frame " + String(i));
            }
            if (start > 0)
            {
                const auto expected = float(.25 * sample(shaped, span.sourceStart, shaped.front().value, true));
                expect(std::abs(pcm[size_t(start)] - expected) < 3.e-5f,
                       "right-hand value at splice frame " + String(start));
                const auto &prior = windows[size_t(&span - windows.data() - 1)];
                const auto before =
                    float(.25 * sample(shaped, prior.sourceEnd - 2. / rate, shaped.front().value, true));
                expect(std::abs(pcm[size_t(start - 1)] - before) < 5.e-5f,
                       "left-hand value before splice frame " + String(start));
            }
        }
        // A variable conductor evaluates at musical position, independently of the hardware rate.
        Session wet = s;
        wet.tracks[0].gain = 0;
        wet.tracks[0].automation.clear();
        auto ret = makeTrack("return", "Envelope return", 1);
        ret.gain = 1.f;
        wet.tracks[0].sends.push_back({ret.id, .22f, true, true, shaped});
        wet.tracks.push_back(std::move(ret));
        auto mapped = wet;
        mapped.tempos = {{0, 158, true}, {3.25, 103, true}, {6, 170, false}};
        passed(sec::splice(wet, windows, mapped));
        const ConductorMap conductor(mapped);
        const auto rendered = render(mapped, rate, int(conductor.beatToFrame(6.5, rate)) + 4);
        for (const auto &span : windows)
        {
            const auto start = conductor.beatToFrame(span.destinationStart, rate);
            const auto stop =
                conductor.beatToFrame(span.destinationStart + span.sourceEnd - span.sourceStart, rate);
            for (auto f = start; f < stop; ++f)
            {
                if (f < 12)
                    continue;
                const auto beat = span.sourceStart +
                                  (f == start ? 0. : conductor.frameToBeat(f, rate) - span.destinationStart);
                bool exact = true;
                for (const auto &q : shaped)
                    if (std::abs(beat - q.beat) < 5. / rate)
                        exact = false;
                if (exact)
                {
                    const auto ideal = .25 * sample(shaped, beat, .22f, false);
                    if (std::abs(rendered[size_t(f)] - ideal) > 9.e-5)
                        expect(false, "pre-fader return under tempo ramp at " + String(rate) + " Hz / frame " +
                                          String(f) + " heard " + String(rendered[size_t(f)], 9) +
                                          " expected " + String(ideal, 9));
                }
            }
        }
    }
}
} // namespace studio
