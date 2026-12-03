#include "MidiConductor.h"
#include "SectionMidi.h"
#include <algorithm>
#include <cmath>
#include <map>
namespace studio::midiClock
{
using namespace juce;
namespace
{
constexpr auto tag = "@Undercut/Conductor/1 ";
constexpr auto joinedTag = "@Undercut/Conductor/2 ";
struct Meta
{
    int us = 0, numerator = 0, denominator = 0;
};
using Events = std::map<std::int64_t, Meta>;
String fingerprint(short division, const Events &events)
{
    // Detect stale native curve data after another sequencer edits the portable tempo steps.
    std::uint64_t hash = 14695981039346656037ull;
    auto feed = [&](std::uint64_t x) {
        for (int i = 0; i < 8; ++i)
        {
            hash ^= x & 255;
            hash *= 1099511628211ull;
            x >>= 8;
        }
    };
    feed(static_cast<unsigned short>(division));
    for (const auto &[tick, m] : events)
    {
        feed(tick);
        feed(m.us);
        feed(m.numerator);
        feed(m.denominator);
    }
    return String::toHexString(static_cast<int64>(hash));
}
struct MeterBuilder
{
    Session &session;
    double anchor = 0, length = 4;
    int bar = 0;
    void add(double beat, int n, int d)
    {
        if (beat == 0)
        {
            session.initialNumerator = n;
            session.initialDenominator = d;
            length = 4. * n / d;
            return;
        }
        const double span = beat - anchor, units = span / length;
        const int whole = int(std::floor(units));
        const auto remainder = span - whole * length;
        const int nearest = roundToInt(units);
        const bool aligned = std::abs(span - nearest * length) < 1.e-9;
        bar += aligned ? nearest : whole + 1;
        session.meters.push_back({bar, n, d, aligned ? 0. : remainder});
        anchor = beat;
        length = 4. * n / d;
    }
};
Session slice(const Session &source, const ConductorMap &original, double begin, double end)
{
    Session reduced;
    reduced.bpm = original.tempoAt(begin);
    if (original.isRampingAt(begin))
        reduced.tempos.push_back({0, reduced.bpm, true});
    for (const auto &p : source.tempos)
        if (p.beat > begin && p.beat <= end)
            reduced.tempos.push_back({p.beat - begin, p.bpm, p.rampToNext && p.beat < end, p.incomingBpm});
    if (!reduced.tempos.empty() && reduced.tempos.back().rampToNext)
        reduced.tempos.push_back({end - begin, original.tempoAt(end), false});
    MeterBuilder build{reduced};
    auto first = original.meterAt(begin);
    build.add(0, first.numerator, first.denominator);
    const auto bar = original.barAt(begin);
    const double nextBar = original.barStart(bar + 1);
    // A range that begins mid-measure becomes a short first bar. Include implicit ends of
    // shortened source bars as well, even if the two signatures happen to be identical.
    if (begin > original.barStart(bar) + 1.e-10 && nextBar <= end)
    {
        auto m = original.meterAt(nextBar);
        build.add(nextBar - begin, m.numerator, m.denominator);
    }
    for (const auto &m : source.meters)
    {
        const double beat = original.barStart(m.bar);
        if (beat > begin && beat <= end && beat - begin > build.anchor + 1.e-10)
            build.add(beat - begin, m.numerator, m.denominator);
    }
    return reduced;
}
} // namespace
double secondsPerSmpteTick(short division) noexcept
{
    if (division >= 0)
        return 0;
    const auto bits = static_cast<unsigned short>(division);
    const int code = 256 - (bits >> 8), sub = bits & 255;
    if (sub == 0 || (code != 24 && code != 25 && code != 29 && code != 30))
        return 0.;
    return 1. / ((code == 29 ? 30000. / 1001. : double(code)) * sub);
}
Result read(const MidiFile &file, Session &destination, bool requireEvents)
{
    Events events;
    String native;
    for (int t = file.getNumTracks(); --t >= 0;)
        for (const auto *item : *file.getTrack(t))
        {
            const auto &m = item->message;
            const auto tick = std::llround(m.getTimeStamp());
            if (m.isTempoMetaEvent())
            {
                const int us = int(std::llround(m.getTempoSecondsPerQuarterNote() * 1.e6));
                if (!us)
                    return Result::fail("The MIDI file contains a zero tempo.");
                events[tick].us = us;
            }
            else if (m.isTimeSignatureMetaEvent())
            {
                if (m.getMetaEventLength() < 4 || m.getMetaEventData()[1] > 6)
                    return Result::fail("This MIDI file uses an unsupported time signature.");
                int n, d;
                m.getTimeSignatureInfo(n, d);
                if (!validMeter(n, d))
                    return Result::fail("This MIDI file uses an unsupported time signature.");
                events[tick].numerator = n;
                events[tick].denominator = d;
            }
            else if (tick == 0 && m.isTextMetaEvent() && m.getMetaEventType() == 1 &&
                     m.getMetaEventLength() <= 2 * 1024 * 1024)
            {
                auto text = m.getTextFromTextMetaEvent();
                if (text.startsWith(joinedTag))native=text.substring(int(std::strlen(joinedTag)));
                else if (text.startsWith(tag))
                    native = text.substring(int(std::strlen(tag)));
            }
        }
    if (events.empty() && requireEvents)
        return Result::fail("This MIDI file contains no tempo or time-signature events.");
    const auto division = file.getTimeFormat();
    const double smpte = secondsPerSmpteTick(division);
    if (division == 0 || (division < 0 && smpte <= 0))
        return Result::fail("Unsupported MIDI time division.");
    Session result;
    result.bpm = 120.;
    bool exact = false;
    if (native.isNotEmpty())
    {
        const auto json = JSON::parse(native);
        if (json["standardEvents"].toString() == fingerprint(division, events))
        {
            result.bpm = double(json.getProperty("bpm", 0.));
            exact = readConductorSettings(json["map"], result).wasOk();
        }
    }
    if (!exact)
    {
        result = Session{};
        result.bpm = 120.;
        MeterBuilder meters{result};
        double beat = 0, bpm = 120.;
        std::int64_t priorTick = 0;
        for (const auto &[tick, event] : events)
        {
            beat = division > 0 ? double(tick) / division : beat + (tick - priorTick) * smpte * bpm / 60.;
            priorTick = tick;
            if (!std::isfinite(beat) || beat > maxProjectQuarterNotes)
                return Result::fail("The MIDI conductor exceeds the supported project duration.");
            if (event.numerator)
                meters.add(beat, event.numerator, event.denominator);
            if (event.us)
            {
                if (event.us < roundToInt(60000000. / maximumTempo) ||
                    event.us > roundToInt(60000000. / minimumTempo))
                    return Result::fail("The MIDI tempo exceeds the supported 4 to 999 BPM range.");
                bpm = jlimit(minimumTempo, maximumTempo, 60000000. / event.us);
                if (tick == 0)
                    result.bpm = bpm;
                else
                    result.tempos.push_back({beat, bpm, false});
            }
        }
        if (auto r = validateConductor(result); r.failed())
            return r;
    }
    destination.bpm = result.bpm;
    destination.initialNumerator = result.initialNumerator;
    destination.initialDenominator = result.initialDenominator;
    destination.tempos = std::move(result.tempos);
    destination.meters = std::move(result.meters);
    return Result::ok();
}
int resolutionFor(const Session &s, double start, double end, int base, int cap)
{
    base = std::clamp(base, 1, cap);
    const ConductorMap map(s);
    if (map.isConstantTempo() && s.meters.empty())
        return base;
    struct Landmark
    {
        double beat, cost;
    };
    std::vector<Landmark> relevant{{start, 60. / map.tempoAt(start)}, {end, 60. / map.tempoAt(end)}};
    for (const auto &p : s.tempos)
    {
        if (p.beat <= start || p.beat >= end)
            continue;
        const double before = map.tempoBefore(p.beat);
        const double jump = 60. * std::abs(1. / before - 1. / p.bpm);
        if (jump > 1.e-12)
            relevant.push_back({p.beat, jump});
    }
    for (const auto &m : s.meters)
    {
        double beat = map.barStart(m.bar);
        if (beat > start && beat < end)
            relevant.push_back({beat, 60. / map.tempoAt(beat)});
    }
    // For a smooth ramp, the largest deviation from a duration-preserving constant
    // tempo over one tick is bounded by max(|d²seconds/dbeat²|) * tickWidth² / 8.
    double curvature = 0.;
    for (double x = start; x < end;)
    {
        const double y = std::min(end, map.nextTempoBeat(x));
        if (map.isRampingAt(x) && y > x)
        {
            const double left = map.tempoAt(x), right = map.tempoBefore(y);
            const double slow = std::min(left, right);
            curvature = std::max(curvature, 60. * std::abs(right - left) / ((y - x) * slow * slow * 8.));
        }
        if (y <= x)
            break;
        x = y;
    }
    // Preserve the track's native timing division while resolving slow, off-grid jumps. At
    // SMF's maximum PPQN, some between-tick detail can only be kept by the exact native map.
    double best = std::numeric_limits<double>::infinity();
    int selected = base;
    for (int ppq = base; ppq <= cap; ppq += base)
    {
        double error = curvature / (double(ppq) * ppq);
        for (const auto &e : relevant)
            error = std::max(error, std::abs(e.beat - std::round(e.beat * ppq) / ppq) * e.cost);
        if (error < best)
        {
            best = error;
            selected = ppq;
        }
        if (error <= .000060)
            break;
    }
    return selected;
}
void write(MidiMessageSequence &seq, const Session &s, std::int64_t first, std::int64_t last, int ppq)
{
    const ConductorMap map(s);
    const double begin = double(first) / ppq, end = double(last) / ppq;
    sectionMidi::write(seq,s,first,last,ppq);
    auto crop = slice(s, map, begin, end);
    const ConductorMap local(crop);
    Events events;
    const auto length = last - first;
    events[0].numerator = crop.initialNumerator;
    events[0].denominator = crop.initialDenominator;
    for (const auto &m : crop.meters)
    {
        auto &e = events[std::llround(local.barStart(m.bar) * ppq)];
        e.numerator = m.numerator;
        e.denominator = m.denominator;
    }
    std::vector<std::int64_t> edges{0};
    for (const auto &p : crop.tempos)
    {
        const double pos = p.beat * ppq;
        for (auto k : {std::int64_t(std::floor(pos)), std::int64_t(std::ceil(pos))})
            if (k > 0 && k < length)
                edges.push_back(k);
    }
    edges.push_back(length);
    std::sort(edges.begin(), edges.end());
    edges.erase(std::unique(edges.begin(), edges.end()), edges.end());
    if (local.isConstantTempo())
        events[0].us = roundToInt(60000000. / crop.bpm);
    else
    {
        double encodedSeconds = 0;
        int previousUs = 0;
        auto writeSpan = [&](auto &&self, std::int64_t a, std::int64_t b) -> void {
            if (b <= a)
                return;
            const double x = double(a) / ppq, y = double(b) / ppq;
            const double t0 = local.beatToSeconds(x), t1 = local.beatToSeconds(y);
            const auto mid = a + (b - a) / 2;
            double probe = double(mid) / ppq;
            const double b0 = local.tempoAt(x), b1 = local.tempoBefore(y);
            if (std::abs(b1 - b0) > 1.e-7 && local.isRampingAt(x))
            {
                const double extremum = x + (60. * (y - x) / (t1 - t0) - b0) * (y - x) / (b1 - b0);
                probe = std::clamp(extremum, x, y);
            }
            const double chord = t0 + (probe - x) * (t1 - t0) / (y - x);
            if (mid > a && ((y - x) > 128. || std::abs(local.beatToSeconds(probe) - chord) > .000060))
            {
                self(self, a, mid);
                self(self, mid, b);
                return;
            }
            const double mean = std::clamp(1.e6 * (t1 - t0) / (y - x), 1., double(0xffffff));
            const double corrected = 1.e6 * (t1 - encodedSeconds) / (y - x);
            const int us = roundToInt(std::clamp(corrected, std::floor(mean), std::ceil(mean)));
            if (previousUs != us)
            {
                events[a].us = us;
                previousUs = us;
            }
            encodedSeconds += (y - x) * us * 1.e-6;
        };
        for (size_t i = 1; i < edges.size(); ++i)
            writeSpan(writeSpan, edges[i - 1], edges[i]);
        // Carry the true exit tempo to any music appended beyond the exported range.
        events[length].us = roundToInt(60000000. / local.tempoAt(double(length) / ppq));
    }
    for (const auto &[tick, e] : events)
    {
        if (e.us)
        {
            auto m = MidiMessage::tempoMetaEvent(e.us);
            m.setTimeStamp(double(tick));
            seq.addEvent(m);
        }
        if (e.numerator)
        {
            auto m = MidiMessage::timeSignatureMetaEvent(e.numerator, e.denominator);
            m.setTimeStamp(double(tick));
            seq.addEvent(m);
        }
    }
    // Standard MIDI hosts read the tempo and signature events above. An ordinary text
    // meta-event additionally restores Undercut's continuous ramps and partial bars on roundtrip.
    if (!crop.tempos.empty() || !crop.meters.empty())
    {
        auto doc = std::make_unique<DynamicObject>();
        doc->setProperty("standardEvents", fingerprint(short(ppq), events));
        doc->setProperty("bpm", crop.bpm);
        doc->setProperty("map", conductorSettings(crop));
        const bool joined=std::any_of(crop.tempos.begin(),crop.tempos.end(),[](const auto& t){return t.incomingBpm>0.;});
        auto text = String(joined?joinedTag:tag) + JSON::toString(var(doc.release()), true, 17);
        if (text.getNumBytesAsUTF8() <= 2 * 1024 * 1024)
            seq.addEvent(MidiMessage::textMetaEvent(1, text));
    }
}
} // namespace studio::midiClock
