#pragma once
#include "../Model/AutomationCurve.h"
#include <algorithm>
#include <cmath>
#include <vector>

namespace studio::automation
{
// Carries only manual moves. The advancing endpoint is calculated from the transport, so a
// minute-long latch at a constant value costs the same number of points as a short hold.
struct Punch
{
    std::vector<Point> original, moves;
    float initial = 0;
    double start = 0;
    Interpolation motionShape = Interpolation::linear;

    void begin(const ParameterLane &lane, double beat, float value, bool discrete = false)
    {
        motionShape = discrete ? Interpolation::hold : Interpolation::linear;
        original = lane.points;
        initial = lane.initialValue;
        start = beat;
        moves = {{beat, value, motionShape}};
    }
    void move(double beat, float value)
    {
        beat = std::max(start, beat);
        if (!moves.empty() && beat <= moves.back().beat + 1.e-10)
        {
            moves.back().value = value;
            return;
        }
        if (moves.size() > 1 && value == moves.back().value && value == moves[moves.size() - 2].value)
            moves.back().beat = beat;
        else
            moves.push_back({beat, value, motionShape});
    }
    void write(ParameterLane &lane, double end) const
    {
        if (moves.empty())
            return;
        constexpr double edge = 1. / 960.;
        auto prefix = original;
        if (start > 0)
        {
            const auto guard = knot(prefix, std::max(0., start - edge));
            prefix.resize(guard + 1);
            prefix.back().interpolation = motionShape;
        }
        else
            prefix.clear();
        prefix.insert(prefix.end(), moves.begin(), moves.end());
        const float last = moves.back().value;
        if (!original.empty())
        {
            // Read resumes exactly at punch-out, with at most a one-tick transition. If the
            // release and last sampled movement coincide, reserve one tick for that movement.
            const double out = std::max(end, moves.back().beat + edge);
            if (out - edge > prefix.back().beat + 1.e-10)
                prefix.push_back({out - edge, last, motionShape});
            auto suffix = original;
            const auto back = knot(suffix, out);
            prefix.insert(prefix.end(), suffix.begin() + (std::ptrdiff_t)back, suffix.end());
        }
        else if (end > prefix.back().beat + 1.e-10 && last != initial)
            prefix.push_back({end, last, motionShape});
        lane.points = std::move(prefix);
        lane.enabled = true;
    }

  private:
    size_t knot(std::vector<Point> &points, double beat) const
    {
        auto right = std::lower_bound(points.begin(), points.end(), beat,
                                      [](const Point &p, double t) { return p.beat < t; });
        const size_t at = (size_t)(right - points.begin());
        if (right != points.end() && std::abs(right->beat - beat) < 1.e-10)
            return at;
        Point origin{0., initial};
        auto &left = right == points.begin() ? origin : *(right - 1);
        Point cut{beat, left.value};
        if (right != points.end())
            cut = automation::split(left, *right, beat);
        points.insert(right, cut);
        return at;
    }
};
} // namespace studio::automation
