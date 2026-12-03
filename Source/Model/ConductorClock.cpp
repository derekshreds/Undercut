#include "ConductorClock.h"
#include <algorithm>
#include <cmath>
namespace studio
{
namespace
{
double barLength(const MeterEvent &m) noexcept
{
    return 4. * m.numerator / m.denominator;
}
bool validBpm(double bpm)
{
    return std::isfinite(bpm) && bpm >= minimumTempo && bpm <= maximumTempo;
}
double secondsIn(double beats, double bpm, double slope) noexcept
{
    return slope == 0 ? beats * 60. / bpm : 60. * std::log1p(beats * slope / bpm) / slope;
}
} // namespace
bool validMeter(int n, int d) noexcept
{
    return n >= 1 && n <= 32 && d >= 1 && d <= 64 && (d & (d - 1)) == 0;
}
ConductorMap::ConductorMap(double bpm) : initialTempo(validBpm(bpm) ? bpm : 120.)
{
}
ConductorMap::ConductorMap(double bpm, int numerator, int denominator, const std::vector<TempoEvent> &tempos,
                           const std::vector<MeterEvent> &meters)
    : ConductorMap(bpm)
{
    if (validMeter(numerator, denominator))
        firstMeter = {0, numerator, denominator};
    if (!tempos.empty())
    {
        tempoSpans.reserve(tempos.size() + 1);
        tempoSpans.push_back({0, 0, initialTempo, 0, initialTempo});
        bool ramp = false;
        for (const auto &p : tempos)
        {
            if (!validBpm(p.bpm) || !std::isfinite(p.beat))
                continue;
            auto &prev = tempoSpans.back();
            if (p.beat == 0 && prev.beat == 0)
            {
                ramp = p.rampToNext;
                continue;
            }
            if (p.beat <= prev.beat)
                continue;
            const double width = p.beat - prev.beat;
            const double incoming = ramp ? (validBpm(p.incomingBpm) ? p.incomingBpm : p.bpm) : prev.bpm;
            prev.slope = ramp ? (incoming - prev.bpm) / width : 0.;
            const double start = prev.seconds + secondsIn(width, prev.bpm, prev.slope);
            tempoSpans.push_back({p.beat, start, p.bpm, 0, incoming});
            ramp = p.rampToNext;
            if (p.bpm != initialTempo || incoming != initialTempo)
                constant = false;
        }
    }
    if (!meters.empty())
    {
        meterSpans.reserve(meters.size() + 1);
        meterSpans.push_back({firstMeter, 0, barLength(firstMeter)});
        for (const auto &m : meters)
        {
            const auto &prev = meterSpans.back();
            if (m.bar <= prev.meter.bar || !validMeter(m.numerator, m.denominator))
                continue;
            const double start = prev.beat + (m.bar - prev.meter.bar - 1) * prev.length +
                                 (m.precedingBarBeats > 0 ? m.precedingBarBeats : prev.length);
            meterSpans.push_back({m, start, barLength(m)});
        }
    }
}
const ConductorMap::TempoSpan *ConductorMap::tempoSpan(double beat) const noexcept
{
    auto p = std::upper_bound(tempoSpans.begin(), tempoSpans.end(), beat,
                              [](double t, const auto &q) { return t < q.beat; });
    return p == tempoSpans.begin() ? nullptr : &*std::prev(p);
}
const ConductorMap::MeterSpan *ConductorMap::meterSpan(double beat) const noexcept
{
    auto p = std::upper_bound(meterSpans.begin(), meterSpans.end(), beat,
                              [](double t, const auto &q) { return t < q.beat; });
    return p == meterSpans.begin() ? nullptr : &*std::prev(p);
}
double ConductorMap::beatToSeconds(double beat) const noexcept
{
    if (!constant)
        if (auto *p = tempoSpan(beat))
            return p->seconds + secondsIn(beat - p->beat, p->bpm, p->slope);
    return beat * 60. / initialTempo;
}
double ConductorMap::secondsToBeat(double seconds) const noexcept
{
    if (!constant && seconds >= 0)
    {
        auto it = std::upper_bound(tempoSpans.begin(), tempoSpans.end(), seconds,
                                   [](double t, const auto &q) { return t < q.seconds; });
        if (it != tempoSpans.begin())
        {
            const auto &p = *std::prev(it);
            const auto dt = seconds - p.seconds;
            return p.beat +
                   (p.slope == 0 ? dt * p.bpm / 60. : p.bpm * std::expm1(dt * p.slope / 60.) / p.slope);
        }
    }
    return seconds * initialTempo / 60.;
}
std::int64_t ConductorMap::beatToFrame(double beat, double rate) const noexcept
{
    if (!(rate > 0.) || !std::isfinite(rate) || !std::isfinite(beat))
        return 0;
    return std::llround(constant ? beat * (rate * 60. / initialTempo) : beatToSeconds(beat) * rate);
}
double ConductorMap::frameToBeat(std::int64_t frame, double rate) const noexcept
{
    if (!(rate > 0.) || !std::isfinite(rate))
        return 0.;
    return constant ? frame / (rate * 60. / initialTempo) : secondsToBeat(frame / rate);
}
double ConductorMap::secondsBetween(double begin, double end) const noexcept
{
    return constant ? (end - begin) * 60. / initialTempo : beatToSeconds(end) - beatToSeconds(begin);
}
double ConductorMap::beatAfterSeconds(double begin, double seconds) const noexcept
{
    return constant ? begin + seconds * initialTempo / 60. : secondsToBeat(beatToSeconds(begin) + seconds);
}
double ConductorMap::tempoAt(double beat) const noexcept
{
    if (!constant)
        if (auto *p = tempoSpan(beat))
            return p->bpm + (beat - p->beat) * p->slope;
    return initialTempo;
}
double ConductorMap::tempoBefore(double beat) const noexcept
{
    if (!constant)
        if (const auto* p = tempoSpan(beat))
            return beat == p->beat ? p->incoming : p->bpm + (beat - p->beat) * p->slope;
    return initialTempo;
}
bool ConductorMap::isRampingAt(double beat) const noexcept
{
    if (!constant)
        if (auto *p = tempoSpan(beat))
            return p->slope != 0;
    return false;
}
double ConductorMap::nextTempoBeat(double beat) const noexcept
{
    auto p = std::upper_bound(tempoSpans.begin(), tempoSpans.end(), beat,
                              [](double t, const auto &q) { return t < q.beat; });
    return p == tempoSpans.end() ? std::numeric_limits<double>::infinity() : p->beat;
}
double ConductorMap::nextMeterBeat(double beat) const noexcept
{
    auto p = std::upper_bound(meterSpans.begin(), meterSpans.end(), beat,
                              [](double t, const auto &q) { return t < q.beat; });
    return p == meterSpans.end() ? std::numeric_limits<double>::infinity() : p->beat;
}
MeterEvent ConductorMap::meterAt(double beat) const noexcept
{
    if (auto *p = meterSpan(beat))
        return p->meter;
    return firstMeter;
}
double ConductorMap::barLengthAt(double beat) const noexcept
{
    if (meterSpans.empty())
        return barLength(firstMeter);
    const int bar = barAt(beat);
    return barStart(bar + 1) - barStart(bar);
}
double ConductorMap::barStart(int bar) const noexcept
{
    auto p = std::upper_bound(meterSpans.begin(), meterSpans.end(), bar,
                              [](int t, const auto &q) { return t < q.meter.bar; });
    if (p == meterSpans.begin())
        return double(bar) * barLength(firstMeter);
    const auto &q = *std::prev(p);
    return q.beat + (bar - q.meter.bar) * q.length;
}
int ConductorMap::barAt(double beat) const noexcept
{
    if (!std::isfinite(beat))
        return 0;
    const auto *p = meterSpan(beat);
    const double n = p ? p->meter.bar + std::floor((beat - p->beat) / p->length)
                       : std::floor(beat / barLength(firstMeter));
    return int(std::clamp(n, 0., double(std::numeric_limits<int>::max() - 1)));
}
int ConductorMap::barsForEnd(double end) const noexcept
{
    const int bar = barAt(end);
    return std::max(1, bar + (end > barStart(bar) + 1.e-10 ? 1 : 0));
}
} // namespace studio
