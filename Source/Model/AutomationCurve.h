#pragma once
#include "Session.h"
#include <algorithm>
#include <cmath>

namespace studio::automation
{
inline float arrival(const Point& right) noexcept
{
    return right.incomingValue >= 0.f ? right.incomingValue : right.value;
}

// Time runs uniformly along the cubic. The two editable controls are fractions of the
// difference between the endpoints, so dragging or rescaling a point keeps the curve bounded.
inline double progress(const Point &left, double t) noexcept
{
    if (t <= 0)
        return 0.;
    if (t >= 1)
        return 1.;
    switch (left.interpolation)
    {
    case Interpolation::hold:
        return 0.;
    case Interpolation::bezier: {
        const double u = 1. - t;
        return juce::jlimit(0., 1., t * (3. * u * (u * left.handle1 + t * left.handle2) + t * t));
    }
    default:
        return t;
    }
}

inline float value(const Point &left, float right, double t) noexcept
{
    return left.value + float(progress(left, t)) * (right - left.value);
}

inline float panToUnit(float pan) noexcept
{
    return .5f * (juce::jlimit(-1.f, 1.f, std::isfinite(pan) ? pan : 0.f) + 1.f);
}

inline float panFromUnit(float balance) noexcept
{
    return 2.f * juce::jlimit(0.f, 1.f, balance) - 1.f;
}

inline float panAt(const Track& track, double beat) noexcept
{
    const auto& points = track.panAutomation;
    if (points.empty())
        return juce::jlimit(-1.f, 1.f, std::isfinite(track.pan) ? track.pan : 0.f);
    const Point seed{0., panToUnit(track.pan)};
    if (!(beat >= 0.)) return panFromUnit(seed.value);
    const auto right = std::upper_bound(points.begin(), points.end(), beat,
                                       [](double at, const Point& p) { return at < p.beat; });
    const auto& left = right == points.begin() ? seed : *(right - 1);
    if (right == points.end()) return panFromUnit(left.value);
    return panFromUnit(value(left, arrival(*right), (beat - left.beat) / (right->beat - left.beat)));
}

// Subdivide the curve with de Casteljau. Used both when inserting an on-curve point
// and when the export tail holds a curve at a section marker halfway through a bend.
inline Point split(Point &left, const Point &right, double beat) noexcept
{
    const double t = juce::jlimit(0., 1., (beat - left.beat) / (right.beat - left.beat));
    Point cut{beat, value(left, arrival(right), t), left.interpolation, left.handle1, left.handle2};
    if (left.interpolation != Interpolation::bezier || t <= 0. || t >= 1.)
        return cut;
    auto lerp = [t](double a, double b) { return a + t * (b - a); };
    const double p01 = lerp(0., left.handle1), p12 = lerp(left.handle1, left.handle2),
                 p23 = lerp(left.handle2, 1.);
    const double p012 = lerp(p01, p12), p123 = lerp(p12, p23), p = lerp(p012, p123);
    auto portion = [](double a, double b) { return b > 0 ? float(a / b) : 0.f; };
    left.handle1 = portion(p01, p);
    left.handle2 = portion(p012, p);
    cut.handle1 = portion(p123 - p, 1. - p);
    cut.handle2 = portion(p23 - p, 1. - p);
    return cut;
}
} // namespace studio::automation
