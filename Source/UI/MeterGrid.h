#pragma once
#include "../Model/Timeline.h"
#include <cmath>

namespace studio::meterGrid
{
// Visit only visible numbered bars and denominator pulses. At distant zoom levels, retain
// each meter change as an anchor rather than stepping through every bar in a long project.
template <class Draw> void pulses(const ConductorMap &map, double from, double to, double pixels, Draw draw)
{
    if (!(to >= 0 && to >= from && pixels > 0))
        return;
    from = std::max(0., from);
    int bar = map.barAt(from), lastBar = map.barAt(to);
    while (bar <= lastBar)
    {
        const auto start = map.barStart(bar);
        const auto meter = map.meterAt(start);
        const double unit = 4. / meter.denominator, length = unit * meter.numerator;
        const auto change = map.nextMeterBeat(start);
        const int end =
            std::isfinite(change) ? std::min(lastBar + 1, std::max(bar + 1, map.barAt(change))) : lastBar + 1;
        int stride = 1;
        while (stride < 65536 && stride * length * pixels < 8.)
            stride *= 2;
        int first = bar;
        if (stride > 1)
        {
            int phase = (bar - meter.bar) % stride;
            if (phase > 0)
                first += stride - phase;
        }
        for (int n = first; n < end; n += stride)
        {
            const double t = map.barStart(n);
            const double barEnd = map.barStart(n + 1);
            if (t >= from - 1.e-8 && t <= to + 1.e-8)
                draw(t, n, 0, unit, length * stride);
            if (stride == 1 && unit * pixels >= 7.)
                for (int k = std::max(1, int(std::ceil((from - t) / unit - 1.e-8)));
                     k < meter.numerator && t + k * unit < barEnd - 1.e-8 && t + k * unit <= to + 1.e-8; ++k)
                    draw(t + unit * k, n, k, unit, length);
        }
        bar = end;
    }
}
template <class Draw>
void subdivisions(const ConductorMap &map, double from, double to, double step, double pixels, Draw draw)
{
    if (!(to >= 0 && to >= from && step > 0 && step * pixels >= 6.))
        return;
    from = std::max(0., from);
    for (int bar = map.barAt(from), last = map.barAt(to); bar <= last; ++bar)
    {
        const double begin = map.barStart(bar), end = map.barStart(bar + 1);
        for (auto i = std::max<int64_t>(0, int64_t(std::ceil((from - begin) / step - 1.e-8)));; ++i)
        {
            const auto t = begin + i * step;
            if (t >= end - 1.e-8 || t > to + 1.e-8)
                break;
            draw(t);
        }
    }
}
inline double snapWithin(const Session &s, const ConductorMap &map, double value, double low, double high,
                         bool bypass)
{
    value = std::clamp(value, low, high);
    if (bypass || s.snapGrid <= 0)
        return value;
    auto result = timeline::snap(s, value, false, map);
    if (result >= low && result <= high)
        return result;
    const auto edge = result < low ? low : high;
    const int bar = map.barAt(edge);
    const double start = map.barStart(bar), end = map.barStart(bar + 1), step = timeline::step(s, edge, map);
    auto snapped = start + (result < low ? std::ceil((edge - start) / step - 1.e-9)
                                         : std::floor((edge - start) / step + 1.e-9)) *
                               step;
    snapped = std::clamp(snapped, start, end);
    return snapped >= low && snapped <= high ? snapped : value;
}

} // namespace studio::meterGrid
