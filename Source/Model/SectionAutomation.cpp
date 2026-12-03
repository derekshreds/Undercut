#include "SectionAutomation.h"
#include "AutomationCurve.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <map>

namespace studio::sectionAutomation
{
namespace
{
using Points = std::vector<Point>;
constexpr size_t maxPoints = 1'000'000;
constexpr double tolerance = 1.e-11;
bool sameBeat(double a, double b) noexcept
{
    return std::abs(a - b) <= std::max(tolerance, 4. * std::numeric_limits<double>::epsilon() *
                                                      std::max(std::abs(a), std::abs(b)));
}
// A Bézier can turn around inside the segment, or run into a clipped plateau. At those points its
// normalized endpoint representation changes. Subdivide there before cropping either edge.
struct Cubic
{
    explicit Cubic(const Point &p)
        : a(1. + 3. * (double(p.handle1) - double(p.handle2))), b(3. * (p.handle2 - 2. * p.handle1)),
          c(3. * p.handle1)
    {
    }
    double a, b, c;
    double at(double t) const noexcept { return ((a * t + b) * t + c) * t; }
    double slope(double t) const noexcept { return (3. * a * t + 2. * b) * t + c; }
    void extrema(std::vector<double> &cuts, double low, double high) const
    {
        auto add = [&](double t)
        {
            if (t > low + tolerance && t < high - tolerance)
                cuts.push_back(t);
        };
        const auto d = 4 * b * b - 12 * a * c;
        if (std::abs(a) < 1.e-14)
        {
            if (std::abs(b) > 1.e-14)
                add(-c / (2 * b));
            return;
        }
        if (d > 0)
        {
            const auto q = -b - std::copysign(std::sqrt(d) * .5, b);
            add(q / (3 * a));
            if (q != 0)
                add(c / q);
        }
    }
    double crossing(double lo, double hi, double level) const
    {
        const bool rising = at(lo) < at(hi);
        for (int i = 0; i < 50; ++i)
        {
            const double mid = (lo + hi) * .5;
            if ((at(mid) < level) == rising)
                lo = mid;
            else
                hi = mid;
        }
        return (lo + hi) * .5;
    }
};
float at(const Point &p, const Point &q, double t)
{
    if (t <= 0 || p.interpolation == Interpolation::hold)
        return p.value;
    if (t >= 1)
        return automation::arrival(q);
    return automation::value(p, automation::arrival(q), t);
}
class Builder
{
  public:
    Points out;
    bool overflow = false;
    void edge(Point p)
    {
        if (!out.empty() && sameBeat(p.beat, out.back().beat))
        {
            const auto before = automation::arrival(out.back());
            p.incomingValue = before == p.value ? -1.f : before;
            out.back() = p;
        }
        else if (out.size() < maxPoints)
            out.push_back(p);
        else
            overflow = true;
    }
    void segment(const Point &p, const Point &q, double low, double high, double target)
    {
        const double width = q.beat - p.beat;
        const double lo = std::clamp((low - p.beat) / width, 0., 1.);
        const double hi = std::clamp((high - p.beat) / width, 0., 1.);
        Point begin{target, at(p, q, lo), p.interpolation, p.handle1, p.handle2};
        if (p.interpolation != Interpolation::bezier || (lo == 0. && hi == 1.))
        {
            edge(begin);
            edge({target + high - low, at(p, q, hi)});
            return;
        }
        const Cubic poly(p);
        std::vector<double> turns{lo, hi};
        poly.extrema(turns, lo, hi);
        std::sort(turns.begin(), turns.end());
        auto cuts = turns;
        for (size_t n = 1; n < turns.size(); ++n)
        {
            const auto first = turns[n - 1], last = turns[n];
            const double left = poly.at(first), right = poly.at(last);
            for (double level : {0., 1.})
                if (std::min(left, right) < level && std::max(left, right) > level)
                    cuts.push_back(poly.crossing(first, last, level));
        }
        std::sort(cuts.begin(), cuts.end());
        for (size_t n = 1; n < cuts.size(); ++n)
        {
            const auto first = cuts[n - 1], last = cuts[n];
            if (last <= first)
                continue;
            const double p0 = std::clamp(poly.at(first), 0., 1.), p3 = std::clamp(poly.at(last), 0., 1.);
            Point origin{target + (first - lo) * width, at(p, q, first), Interpolation::hold};
            const auto delta = p3 - p0;
            if (std::abs(delta) > 1.e-12)
            {
                origin.interpolation = Interpolation::bezier;
                origin.handle1 = float(std::clamp(poly.slope(first) * (last - first) / (3. * delta), -4., 4.));
                origin.handle2 =
                    float(std::clamp(1. - poly.slope(last) * (last - first) / (3. * delta), -4., 4.));
            }
            edge(origin);
            edge({target + (last - lo) * width, at(p, q, last)});
        }
    }
    void add(const Points &points, const Span &span, float initial, Interpolation firstShape)
    {
        auto next = std::upper_bound(points.begin(), points.end(), span.sourceStart,
                                     [](double beat, const Point &p) { return beat < p.beat; });
        double pos = span.sourceStart;
        while (pos < span.sourceEnd && !overflow)
        {
            const double target = span.destinationStart + (pos - span.sourceStart);
            if (next == points.end())
            {
                const float level = points.back().value;
                edge({target, level, Interpolation::hold});
                edge({span.destinationStart + (span.sourceEnd - span.sourceStart), level});
                break;
            }
            const Point left = next == points.begin() ? Point{0., initial, firstShape} : *(next - 1);
            const double end = std::min(span.sourceEnd, next->beat);
            if (end > pos)
                segment(left, *next, pos, end, target);
            pos = end;
            if (pos == next->beat)
                ++next;
        }
    }
};
struct Work
{
    Points *target;
    Points data;
};
bool validPoints(const Points &p, float limit)
{
    double before = -1.;
    for (const auto &x : p)
    {
        auto bounded = [&](float v) { return std::isfinite(v) && v >= 0.f && v <= limit; };
        if (!std::isfinite(x.beat) || x.beat < 0 || x.beat > maxProjectQuarterNotes || x.beat < before ||
            !bounded(x.value) || (x.incomingValue != -1.f && !bounded(x.incomingValue)) ||
            !std::isfinite(x.handle1) || !std::isfinite(x.handle2) || std::abs(x.handle1) > 4 ||
            std::abs(x.handle2) > 4)
            return false;
        before = x.beat;
    }
    return true;
}
bool incoming(const Points &p) noexcept
{
    return std::any_of(p.begin(), p.end(), [](const Point &x) { return x.incomingValue >= 0.f; });
}
} // namespace
namespace
{
template <class Predicate> bool anyCurve(const Session &s, Predicate test) noexcept
{
    auto parameters = [&](const std::vector<ParameterLane> &list)
    { return std::any_of(list.begin(), list.end(), [&](const auto &lane) { return test(lane.points, 1.f); }); };
    if (parameters(s.masterParameterLanes))
        return true;
    for (const auto &t : s.tracks)
    {
        if (test(t.automation, 4.f) || test(t.panAutomation, 1.f) || parameters(t.parameterLanes))
            return true;
        for (const auto &send : t.sends)
            if (test(send.automation, 2.f) || test(send.balanceAutomation, 1.f))
                return true;
    }
    return false;
}
} // namespace
bool usesIncoming(const Session &s) noexcept
{
    return anyCurve(s, [](const Points &p, float) { return incoming(p); });
}
bool validIncoming(const Session &s) noexcept
{
    return !anyCurve(s,
                     [](const Points &p, float limit)
                     {
                         return std::any_of(p.begin(), p.end(),
                                            [limit](const Point &point)
                                            {
                                                const float v = point.incomingValue;
                                                return v != -1.f && (!std::isfinite(v) || v < 0 || v > limit);
                                            });
                     });
}
bool validPanAutomation(const Session &s) noexcept
{
    return std::all_of(s.tracks.begin(), s.tracks.end(), [](const Track& track) {
        return track.panAutomation.size() <= maxPoints && validPoints(track.panAutomation, 1.f);
    });
}
bool validSendBalance(const Session& s) noexcept
{
    return std::all_of(s.tracks.begin(), s.tracks.end(), [](const Track& track) {
        return std::all_of(track.sends.begin(), track.sends.end(), [](const Send& send) {
            return send.balance >= -1.f && send.balance <= 1.f &&
                   send.balanceAutomation.size() <= maxPoints && validPoints(send.balanceAutomation, 1.f);
        });
    });
}
juce::Result mirrorPan(Track &track, juce::Range<double> span)
{
    using juce::Result;
    const auto start = span.getStart(), end = span.getEnd();
    if (!std::isfinite(start) || !std::isfinite(end) || start < 0. || end > maxProjectQuarterNotes ||
        end - start < 1. / 960. - tolerance || !validPoints(track.panAutomation, 1.f))
        return Result::fail("Choose a valid pan range of at least one tick.");

    const auto initial = automation::panToUnit(track.pan);
    const Points baseline{{0., initial, Interpolation::hold}};
    const auto &before = track.panAutomation.empty() ? baseline : track.panAutomation;
    Builder reflected;
    reflected.add(before, {start, end, start}, initial, Interpolation::linear);
    if (reflected.overflow)
        return Result::fail("The mirrored pan envelope would have too many points.");
    if (std::none_of(reflected.out.begin(), reflected.out.end(), [](const Point &point) {
            return point.value != .5f || automation::arrival(point) != .5f;
        }))
        return Result::fail("Pan is centered throughout this loop.");

    Builder result;
    if (start > 0.)
        result.add(before, {0., start, 0.}, initial, Interpolation::linear);
    for (auto point : reflected.out)
    {
        point.value = 1.f - point.value;
        if (point.incomingValue >= 0.f)
            point.incomingValue = 1.f - point.incomingValue;
        result.edge(point);
    }
    const auto last = std::max(end, before.back().beat);
    if (end < last)
        result.add(before, {end, last, end}, initial, Interpolation::linear);
    // The frame at the right loop marker resumes the unmirrored envelope.
    result.edge({last, before.back().value, Interpolation::hold});
    if (result.overflow)
        return Result::fail("The mirrored pan envelope would have too many points.");
    track.panAutomation = std::move(result.out);
    return Result::ok();
}
namespace
{
juce::Result writeWindows(Points& points, float initial, std::vector<juce::Range<double>> windows,
                          float first, float second, float maximum)
{
    using juce::Result;
    const auto inRange = [maximum](float v) { return v >= 0.f && v <= maximum; };
    if (!inRange(initial) || !inRange(first) || !inRange(second) || !validPoints(points, maximum) || windows.empty())
        return Result::fail("The send automation or throw setting is invalid.");
    for (auto range : windows)
        if (!std::isfinite(range.getStart()) || !std::isfinite(range.getEnd()) || range.getStart() < 0. ||
            range.getEnd() > maxProjectQuarterNotes || range.getLength() < 1. / 960. - tolerance)
            return Result::fail("The throw needs a valid span of at least one tick.");

    std::sort(windows.begin(), windows.end(), [](auto a, auto b) { return a.getStart() < b.getStart(); });
    std::vector<juce::Range<double>> merged;
    for (auto range : windows)
        if (!merged.empty() && range.getStart() <= merged.back().getEnd())
            merged.back() = merged.back().getUnionWith(range);
        else merged.push_back(range);

    const Points baseline{{0., initial, Interpolation::hold}};
    const auto &old = points.empty() ? baseline : points;
    auto oldAt = [&](double beat) {
        const auto next = std::upper_bound(old.begin(), old.end(), beat, [](double b, const Point &p) { return b < p.beat; });
        const Point previous = next == old.begin() ? Point{0., initial} : *(next - 1);
        if (next == old.end() || beat == previous.beat) return previous.value;
        return automation::value(previous, automation::arrival(*next), (beat - previous.beat) / (next->beat - previous.beat));
    };

    Builder result;
    double cursor = 0.;
    for (auto range : merged)
    {
        const double start = range.getStart(), end = range.getEnd();
        if (cursor < start) result.add(old, {cursor, start, cursor}, initial, Interpolation::linear);
        const auto edge = std::min(1. / 64., range.getLength() / 4.);
        result.edge({start, oldAt(start), Interpolation::linear});
        result.edge({start + edge, first, Interpolation::hold});
        result.edge({end - edge, first, Interpolation::linear});
        result.edge({end, oldAt(end)});
        cursor = end;
        std::swap(first, second);
    }
    const auto final = std::max(cursor, old.back().beat);
    if (cursor < final) result.add(old, {cursor, final, cursor}, initial, Interpolation::linear);
    result.edge({final, oldAt(final), Interpolation::hold});
    if (result.overflow) return Result::fail("The edited automation would have too many points.");
    points = std::move(result.out);
    return Result::ok();
}
}

juce::Result writeSendWindows(Points& points, float initial, std::vector<juce::Range<double>> windows, float gain)
{
    return writeWindows(points, initial, std::move(windows), gain, gain, 2.f);
}

juce::Result writeSendBalanceWindows(Points& points, float initial, std::vector<juce::Range<double>> windows, float first)
{
    return writeWindows(points, initial, std::move(windows), first, 1.f - first, 1.f);
}

juce::Result captureFragments(const Points &points, float initial, Interpolation firstShape, float limit,
                              const std::vector<juce::Range<double>> &ranges, double anchor, std::vector<Fragment> &out)
{
    using juce::Result;
    if (!std::isfinite(anchor) || anchor < 0. || !std::isfinite(initial) || initial < 0.f || initial > limit ||
        !validPoints(points, limit))
        return Result::fail("The source automation curve is invalid.");
    std::vector<Fragment> fragments;
    if (!points.empty())
    {
        double previousEnd = anchor;
        size_t total = 0;
        for (const auto range : ranges)
        {
            const auto start = range.getStart(), end = range.getEnd();
            if (!std::isfinite(start) || !std::isfinite(end) || start < previousEnd ||
                end > maxProjectQuarterNotes || end <= start)
                return Result::fail("The copied clips have invalid automation bounds.");
            const juce::Range<double> relative(start - anchor, end - anchor);
            Builder crop;
            crop.add(points, {start, end, relative.getStart()}, initial, firstShape);
            if (crop.overflow || crop.out.size() < 2 || crop.out.size() > maxPoints - total)
                return Result::fail("The copied automation has too many points or is shorter than its timeline resolution.");
            crop.out.front().beat = relative.getStart();
            crop.out.back().beat = relative.getEnd();
            total += crop.out.size();
            fragments.push_back({relative, std::move(crop.out)});
            previousEnd = end;
        }
    }
    out = std::move(fragments);
    return Result::ok();
}

juce::Result overlayFragments(const Points &points, float initial, Interpolation firstShape, float limit,
                              const std::vector<Fragment> &fragments, double destination, Points &out)
{
    using juce::Result;
    if (!std::isfinite(destination) || destination < 0. || !std::isfinite(initial) || initial < 0.f ||
        initial > limit || !validPoints(points, limit))
        return Result::fail("The destination automation curve is invalid.");
    if (fragments.empty())
    {
        out = points;
        return Result::ok();
    }
    const Points baseline{{0., initial, Interpolation::hold}};
    const auto &existing = points.empty() ? baseline : points;
    Builder result;
    double cursor = 0.;
    for (const auto &fragment : fragments)
    {
        const auto start = destination + fragment.relativeBeats.getStart();
        const auto end = destination + fragment.relativeBeats.getEnd();
        if (!std::isfinite(start) || !std::isfinite(end) || start < cursor || end > maxProjectQuarterNotes ||
            end <= start || fragment.points.size() < 2 || !validPoints(fragment.points, limit) ||
            fragment.points.front().beat != fragment.relativeBeats.getStart() ||
            fragment.points.back().beat != fragment.relativeBeats.getEnd())
            return Result::fail("The pasted clips have invalid automation bounds.");
        if (cursor < start)
            result.add(existing, {cursor, start, cursor}, initial, firstShape);
        for (auto point : fragment.points)
        {
            point.beat += destination;
            result.edge(point);
        }
        if (result.overflow) return Result::fail("The pasted automation would have too many points.");
        cursor = end;
    }
    const auto last = std::max(cursor, existing.back().beat);
    if (cursor < last) result.add(existing, {cursor, last, cursor}, initial, firstShape);
    // The first beat after the pasted audio resumes the original destination curve.
    result.edge({last, existing.back().value, Interpolation::hold});
    if (result.overflow) return Result::fail("The pasted automation would have too many points.");
    out = std::move(result.out);
    return Result::ok();
}

juce::Result fitFragments(const std::vector<Fragment>& copied, double copiedLength, juce::Range<double> destination,
                          std::vector<Fragment>& out)
{
    using juce::Result;
    const auto first = destination.getStart(), end = destination.getEnd();
    if (copied.empty() || !std::isfinite(copiedLength) || copiedLength <= 0. ||
        !std::isfinite(first) || !std::isfinite(end) || first < 0. || end > maxProjectQuarterNotes ||
        destination.getLength() < 1. / 960. - tolerance)
        return Result::fail("Choose an automation destination at least one tick long inside the arrangement.");

    const auto at = [&](double beat) {
        if (beat == copiedLength) return end;
        return first + (beat / copiedLength) * destination.getLength();
    };
    std::vector<Fragment> fitted;
    fitted.reserve(copied.size());
    double sourceCursor = 0., fittedCursor = first;
    for (const auto& phrase : copied)
    {
        const auto start = phrase.relativeBeats.getStart(), finish = phrase.relativeBeats.getEnd();
        if (!std::isfinite(start) || !std::isfinite(finish) || start < sourceCursor || finish > copiedLength ||
            finish <= start || phrase.points.size() < 2 || phrase.points.front().beat != start ||
            phrase.points.back().beat != finish)
            return Result::fail("The copied automation range is invalid.");
        Fragment next{{at(start), at(finish)}, {}};
        if (start > sourceCursor && sameBeat(next.relativeBeats.getStart(), fittedCursor))
            return Result::fail("This range is too short to retain the copied automation timing.");
        next.points.reserve(phrase.points.size());
        for (auto point : phrase.points)
        {
            if (!std::isfinite(point.beat) || point.beat < start || point.beat > finish)
                return Result::fail("A copied automation point is outside its range.");
            point.beat = at(point.beat);
            if (!next.points.empty() && (point.beat < next.points.back().beat || sameBeat(point.beat, next.points.back().beat)))
                return Result::fail("This range is too short to retain the copied automation timing.");
            next.points.push_back(point);
        }
        sourceCursor = finish;
        fittedCursor = next.relativeBeats.getEnd();
        fitted.push_back(std::move(next));
    }
    out = std::move(fitted);
    return Result::ok();
}

Point rampStart(Point point, RampShape shape) noexcept
{
    Point start{point.beat, point.value};
    switch (shape)
    {
        case RampShape::linear:  break;
        case RampShape::easeIn:  start.interpolation = Interpolation::bezier; start.handle1 = 0.f; start.handle2 = 0.f; break;
        case RampShape::easeOut: start.interpolation = Interpolation::bezier; start.handle1 = 1.f; start.handle2 = 1.f; break;
        case RampShape::sCurve:  start.interpolation = Interpolation::bezier; start.handle1 = 0.f; start.handle2 = 1.f; break;
    }
    return start;
}

juce::Result writeRamp(Points& points, float initial, Interpolation firstShape, float limit,
                       Point first, Point last, RampShape shape)
{
    using juce::Result;
    if (first.beat > last.beat) std::swap(first, last);
    if (!std::isfinite(first.beat) || !std::isfinite(last.beat) || first.beat < 0. ||
        last.beat > maxProjectQuarterNotes || last.beat - first.beat < 1. / 960. - tolerance)
        return Result::fail("Draw an automation ramp at least one tick long inside the arrangement.");
    if (!std::isfinite(first.value) || !std::isfinite(last.value) || !std::isfinite(limit) || limit <= 0.f ||
        first.value < 0.f || first.value > limit || last.value < 0.f || last.value > limit)
        return Result::fail("The ramp endpoints exceed the lane limits.");
    const Fragment ramp{{first.beat, last.beat}, {rampStart(first, shape), {last.beat, last.value}}};
    return overlayFragments(points, initial, firstShape, limit, {ramp}, 0., points);
}

juce::Result moveFragments(const Points& points, float initial, Interpolation firstShape, float limit,
                           const std::vector<Fragment>& fragments, double source, double destination, bool discrete,
                           Points& out)
{
    using juce::Result;
    if (!std::isfinite(source) || source < 0. || !validPoints(points, limit))
        return Result::fail("The source automation curve is invalid.");
    auto valueAtEdge = [&](double beat, bool incoming) {
        const auto next = incoming
            ? std::lower_bound(points.begin(), points.end(), beat, [](const Point& point, double position) {
                  return point.beat < position;
              })
            : std::upper_bound(points.begin(), points.end(), beat, [](double position, const Point& point) {
                  return position < point.beat;
              });
        const auto previous = next == points.begin() ? Point{0., initial, firstShape} : *(next - 1);
        if (next == points.end() || beat <= previous.beat) return previous.value;
        return at(previous, *next, (beat - previous.beat) / (next->beat - previous.beat));
    };

    // Read both edge values from the old curve before replacing its interior.
    // This keeps steps and continuous segments outside the two moved windows.
    std::vector<Fragment> joins;
    joins.reserve(fragments.size());
    for (const auto& fragment : fragments)
    {
        const auto range = fragment.relativeBeats;
        const auto first = range.getStart(), last = range.getEnd();
        if (!std::isfinite(first) || !std::isfinite(last))
            return Result::fail("The automation move range is invalid.");
        joins.push_back({range, {{first, valueAtEdge(source + first, true),
                                  discrete ? Interpolation::hold : Interpolation::linear},
                                 {last, valueAtEdge(source + last, false)}}});
    }
    Points cleared;
    if (auto result = overlayFragments(points, initial, firstShape, limit, joins, source, cleared); result.failed())
        return result;
    return overlayFragments(cleared, initial, firstShape, limit, fragments, destination, out);
}

juce::Result trimRange(Points& points, float initial, Interpolation firstShape, float limit,
                       juce::Range<double> range, TrimUnit unit, double amount)
{
    using juce::Result;
    if (!std::isfinite(range.getStart()) || !std::isfinite(range.getEnd()) || range.getStart() < 0. ||
        range.getEnd() > maxProjectQuarterNotes || range.getLength() < 1. / 960. - tolerance)
        return Result::fail("Choose an automation range at least one tick long.");
    if (!std::isfinite(amount) || !std::isfinite(limit) || limit <= 0.f)
        return Result::fail("Enter a valid trim amount.");
    if (amount == 0.) return Result::ok();

    const auto gain = unit == TrimUnit::decibels ? std::pow(10., amount / 20.) : 1.;
    const auto offset = unit == TrimUnit::normalized ? amount : 0.;
    if (!std::isfinite(gain) || gain <= 0.)
        return Result::fail("Enter a smaller trim amount.");
    const Points baseline{{0., initial, Interpolation::hold}};
    const auto& original = points.empty() ? baseline : points;
    std::vector<Fragment> fragments;
    if (auto result = captureFragments(original, initial, firstShape, limit, {range}, 0., fragments); result.failed())
        return result;

    bool changed = false;
    const auto adjust = [&](float& value) {
        const auto adjusted = value * gain + offset;
        if (adjusted < 0. || adjusted > limit) return false;
        const auto next = float(adjusted);
        changed |= next != value;
        value = next;
        return true;
    };
    for (auto& point : fragments.front().points)
        if (!adjust(point.value) || (point.incomingValue >= 0.f && !adjust(point.incomingValue)))
            return Result::fail("The trim would exceed the lane limits. Enter a smaller amount.");

    if (!changed) return Result::ok();
    return overlayFragments(original, initial, firstShape, limit, fragments, 0., points);
}

juce::Result splice(const Session &source, const std::vector<Span> &requested, Session &edited)
{
    using juce::Result;
    if (requested.empty())
        return Result::fail("Choose at least one section.");
    double destination = 0.;
    std::vector<Span> spans;
    for (const auto &span : requested)
    {
        if (!std::isfinite(span.sourceStart) || !std::isfinite(span.sourceEnd) ||
            !std::isfinite(span.destinationStart) || span.sourceStart < 0 ||
            span.sourceEnd > maxProjectQuarterNotes || span.sourceEnd <= span.sourceStart ||
            !sameBeat(span.destinationStart, destination))
            return Result::fail("Invalid section automation span.");
        if (!spans.empty() && spans.back().sourceEnd == span.sourceStart)
            spans.back().sourceEnd = span.sourceEnd;
        else
            spans.push_back(span);
        destination += span.sourceEnd - span.sourceStart;
        if (destination > maxProjectQuarterNotes)
            return Result::fail("Section automation exceeds the project limit.");
    }
    std::vector<Work> updates;
    size_t total = 0;
    bool valid = true;
    auto curve = [&](const Points &original, Points &target, float initial, Interpolation shape, float limit)
    {
        if (!valid)
            return;
        if (!validPoints(original, limit))
        {
            valid = false;
            return;
        }
        Builder b;
        if (!original.empty())
            for (const auto &span : spans)
            {
                b.add(original, span, initial, shape);
                if (b.overflow || b.out.size() > maxPoints - total)
                {
                    valid = false;
                    return;
                }
            }
        if (!original.empty())
        {
            // A point exactly at the final marker owns the render tail, while its incoming value
            // continues to own the last sample inside the copied phrase.
            const auto end = spans.back().sourceEnd;
            const auto after = std::upper_bound(original.begin(), original.end(), end,
                                                [](double pos, const Point &pt) { return pos < pt.beat; });
            if (after != original.begin() && (after - 1)->beat == end)
                b.edge({destination, (after - 1)->value, Interpolation::hold});
        }
        total += b.out.size();
        updates.push_back({&target, std::move(b.out)});
    };
    auto parameters = [&](const std::vector<ParameterLane> &before, std::vector<ParameterLane> &after)
    {
        for (const auto &p : before)
        {
            auto i = std::find_if(after.begin(), after.end(), [&](const auto &d) { return d.id == p.id; });
            if (i == after.end())
            {
                valid = false;
                return;
            }
            curve(p.points, i->points, p.initialValue, p.discrete ? Interpolation::hold : Interpolation::linear,
                  1.f);
        }
    };
    parameters(source.masterParameterLanes, edited.masterParameterLanes);
    for (const auto &t : source.tracks)
    {
        auto it = std::find_if(edited.tracks.begin(), edited.tracks.end(),
                               [&](const Track &candidate) { return candidate.id == t.id; });
        if (it == edited.tracks.end())
            return Result::fail("The destination is missing an automated channel.");
        curve(t.automation, it->automation, t.automation.empty() ? 1.f : t.automation.front().value,
              Interpolation::hold, 4.f);
        curve(t.panAutomation, it->panAutomation, automation::panToUnit(t.pan), Interpolation::linear, 1.f);
        for (const auto &s : t.sends)
        {
            auto dest = std::find_if(it->sends.begin(), it->sends.end(),
                                     [&](const Send &send) { return send.targetId == s.targetId; });
            if (dest == it->sends.end())
                return Result::fail("The destination is missing an automated send.");
            curve(s.automation, dest->automation, s.gain, Interpolation::linear, 2.f);
            curve(s.balanceAutomation, dest->balanceAutomation, automation::panToUnit(s.balance),
                  Interpolation::linear, 1.f);
        }
        parameters(t.parameterLanes, it->parameterLanes);
    }
    if (!valid)
        return Result::fail("Invalid, missing or oversized section automation curve.");
    for (auto &w : updates)
        w.target->swap(w.data);
    return Result::ok();
}
} // namespace studio::sectionAutomation
