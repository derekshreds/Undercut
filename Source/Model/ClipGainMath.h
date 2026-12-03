#pragma once
#include <algorithm>
#include <cmath>
#include <vector>

namespace studio
{
enum class GainInterpolation
{
    linearDb,
    hold,
    smooth
};
enum class FadeLaw
{
    linear,
    equalPower,
    smooth
};
struct ClipGainNode
{
    double sourceSeconds = 0;
    double db = 0;
    GainInterpolation curve = GainInterpolation::linearDb;
    bool muted = false;
    // A crop-boundary splice can have an independent incoming value and preserve the exact
    // subinterval of the previous smooth/zero-ended segment outside the edited window.
    bool hasIncoming = false;
    double incomingDb = 0;
    bool incomingMuted = false;
    double shapeStart = 0., shapeEnd = 1.;
    bool amplitude = false;
    bool boundary = false; // A computed point on a ramp to silence can be below the authored fader floor.
    bool operator==(const ClipGainNode &n) const noexcept
    {
        return sourceSeconds == n.sourceSeconds && db == n.db && curve == n.curve && muted == n.muted &&
               hasIncoming == n.hasIncoming && incomingDb == n.incomingDb &&
               incomingMuted == n.incomingMuted && shapeStart == n.shapeStart && shapeEnd == n.shapeEnd &&
               amplitude == n.amplitude && boundary == n.boundary;
    }
};
namespace clipGain
{
constexpr float minDb = -96.f, maxDb = 24.f;
inline double level(double db, bool silent = false) noexcept
{
    return silent ? 0. : db == 0. ? 1. : std::exp(db * .1151292546497022842);
}
inline double smooth(double t) noexcept
{
    return t * t * (3. - 2. * t);
}
inline double fadeLaw(FadeLaw law, double progress, bool rising) noexcept
{
    if (!(progress > 0.))
        return rising ? 0. : 1.;
    if (progress >= 1.)
        return rising ? 1. : 0.;
    const double t = rising ? progress : 1. - progress;
    if (law == FadeLaw::equalPower)
        return std::sin(1.57079632679489661923 * t);
    return law == FadeLaw::smooth ? smooth(t) : t;
}
// Each point owns its outgoing segment. Gain is held before the first and after the last point.
inline double laneAtIndex(const std::vector<ClipGainNode>& points,std::size_t nextIndex,double seconds) noexcept
{
    if(points.empty())return 1.;
    const auto next=points.begin()+static_cast<std::ptrdiff_t>(std::min(nextIndex,points.size()));
    if (next == points.begin())
    {
        auto &n = *next;
        return level(n.hasIncoming ? n.incomingDb : n.db, n.hasIncoming ? n.incomingMuted : n.muted);
    }
    const auto &a = *(next - 1);
    if (next == points.end() || seconds == a.sourceSeconds || a.curve == GainInterpolation::hold)
        return level(a.db, a.muted);
    const auto &b = *next;
    double t = (seconds - a.sourceSeconds) / (b.sourceSeconds - a.sourceSeconds);
    if (a.curve == GainInterpolation::smooth)
    {
        const double u = a.shapeStart, v = a.shapeEnd;
        // Factored differences avoid catastrophic cancellation for very short cropped cubic segments.
        const double at = u + t * (v - u);
        auto differenceFactor = [](double x, double y)
        {
            if (x + y > 1.)
            {
                x = 1. - x;
                y = 1. - y;
            } // Symmetry keeps the near-one derivative away from cancellation.
            return 3. * (x + y) - 2. * (x * x + x * y + y * y);
        };
        const auto denominator = differenceFactor(v, u);
        if (denominator > 0.)
            t = t * differenceFactor(at, u) / denominator;
    }
    const bool muted = b.hasIncoming ? b.incomingMuted : b.muted;
    const double db = b.hasIncoming ? b.incomingDb : b.db;
    if (a.amplitude || a.muted || muted)
    {
        const auto l = level(a.db, a.muted), r = level(db, muted);
        return l + (r - l) * t;
    }
    return level(a.db + (db - a.db) * t);
}
inline double laneAt(const std::vector<ClipGainNode>& points,double seconds) noexcept
{
    const auto next=std::upper_bound(points.begin(),points.end(),seconds,[](double t,const auto& n){return t<n.sourceSeconds;});
    return laneAtIndex(points,static_cast<std::size_t>(next-points.begin()),seconds);
}
} // namespace clipGain
} // namespace studio
