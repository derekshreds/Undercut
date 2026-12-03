#pragma once
#include "Conductor.h"
#include <optional>
#include <cmath>

namespace studio::timeline
{
inline juce::Range<double> bounds(double start, double end, double limit)
{
    const double a = juce::jlimit(0.0, limit - 1. / 960., std::isfinite(start) ? start : 0.);
    const double b = std::isfinite(end) && end >= 0 ? juce::jlimit(a + 1. / 960., limit, end) : limit;
    return {a, b};
}
inline juce::Range<double> bounds(const Session &s, bool loop, const ConductorMap &map)
{
    return bounds(loop ? s.loopStart : s.songStart, loop ? s.loopEnd : s.songEnd,
                  map.barStart(juce::jmax(1, s.bars)));
}
inline juce::Range<double> bounds(const Session &s, bool loop)
{
    return bounds(s, loop, ConductorMap(s));
}

inline double step(const Session &s)
{
    return s.snapGrid > 0 ? s.snapGrid * (s.tripletGrid ? 2. / 3. : 1.) : 0.;
}
inline double step(const Session &s, double beat, const ConductorMap &map)
{
    if (s.snapGrid == 4.)
        return map.barLengthAt(beat) * (s.tripletGrid ? 2. / 3. : 1.);
    return step(s);
}
inline double snap(const Session &s, double beat, bool bypass, const ConductorMap &map)
{
    beat = juce::jmax(0., beat);
    const double grid = step(s, beat, map);
    if (bypass || grid <= 0.)
        return beat;
    if (s.meters.empty() && s.initialNumerator == 4 && s.initialDenominator == 4 &&
        std::abs(4. / grid - std::round(4. / grid)) < 1.e-10)
        return std::round(beat / grid) * grid;
    const int bar = map.barAt(beat);
    const double start = map.barStart(bar), end = map.barStart(bar + 1);
    const double left = start + std::floor((beat - start) / grid) * grid;
    const double right = std::min(end, left + grid);
    return beat - left < right - beat ? left : right;
}
inline double snap(const Session &s, double beat, bool bypass = false)
{
    if (bypass || s.snapGrid <= 0)
        return juce::jmax(0., beat);
    return snap(s, beat, false, ConductorMap(s));
}
inline juce::String clockText(double wallSeconds)
{
    const auto ms = static_cast<juce::int64>(std::llround(juce::jmax(0., wallSeconds) * 1000.));
    const auto seconds = ms / 1000, minutes = seconds / 60;
    auto two = [](juce::int64 n) { return juce::String(n).paddedLeft('0', 2); };
    return (minutes >= 60 ? juce::String(minutes / 60) + ":" : juce::String()) + two(minutes % 60) + ":" +
           two(seconds % 60) + "." + juce::String(ms % 1000).paddedLeft('0', 3);
}
inline juce::String elapsed(double beat, double bpm)
{
    return clockText(beat * 60. / juce::jmax(1., bpm));
}
inline juce::String elapsed(double beat, const ConductorMap &map)
{
    return clockText(map.beatToSeconds(beat));
}
inline juce::String duration(double start, double end, const ConductorMap &map)
{
    return clockText(map.secondsBetween(start, end));
}
inline juce::String musical(double beat, const ConductorMap &map)
{
    beat = std::max(0., beat);
    const int bar = map.barAt(beat);
    const auto m = map.meterAt(beat);
    const int pulse = juce::jlimit(0, m.numerator - 1,
                                   int(std::floor((beat - map.barStart(bar)) * m.denominator / 4. + 1.e-9)));
    return juce::String(bar + 1).paddedLeft('0', 3) + "." + juce::String(pulse + 1).paddedLeft('0', 2);
}
inline juce::String musicalPosition(double beat, const ConductorMap &map)
{
    const auto tick = std::llround(std::max(0., beat) * 960.);
    const double quantized = tick / 960.;
    const int bar = map.barAt(quantized);
    const int ticksPerBeat = 3840 / map.meterAt(quantized).denominator;
    const auto within = tick - std::llround(map.barStart(bar) * 960.);
    return juce::String(bar + 1) + "." + juce::String(1 + int(within / ticksPerBeat)) + "." +
           juce::String(int(within % ticksPerBeat)).paddedLeft('0', 3);
}
inline std::optional<double> parseMusicalPosition(const juce::String &text, const ConductorMap &map)
{
    const auto value = text.trim();
    if (value.isEmpty() || value.startsWithChar('.') || value.endsWithChar('.') || value.contains(".."))
        return {};
    const auto fields = juce::StringArray::fromTokens(value, ".", {});
    if (fields.size() < 1 || fields.size() > 3)
        return {};
    for (const auto &f : fields)
        if (f.isEmpty() || f.length() > 8 || !f.containsOnly("0123456789"))
            return {};
    const int bar = fields[0].getIntValue() - 1;
    if (bar < 0 || bar > maxProjectBars)
        return {};
    const double start = map.barStart(bar);
    const auto meter = map.meterAt(start);
    const int pulse = fields.size() > 1 ? fields[1].getIntValue() - 1 : 0;
    const int tick = fields.size() > 2 ? fields[2].getIntValue() : 0, perPulse = 3840 / meter.denominator;
    if (pulse < 0 || pulse >= meter.numerator || tick >= perPulse)
        return {};
    const double result = start + (pulse * perPulse + tick) / 960.;
    return result < map.barStart(bar + 1) ? std::optional<double>{result} : std::nullopt;
}
inline juce::String musical(double beat)
{
    const auto ticks = static_cast<juce::int64>(std::floor(juce::jmax(0., beat) * 4. + 1.e-8));
    return juce::String(1 + ticks / 16).paddedLeft('0', 3) + "." +
           juce::String(1 + (ticks / 4) % 4).paddedLeft('0', 2);
}
} // namespace studio::timeline
