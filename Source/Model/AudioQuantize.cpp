#include "AudioQuantize.h"
#include "Conductor.h"
#include "Elastic.h"
#include "Groove.h"
#include <algorithm>
#include <cmath>

namespace studio::audioquant
{
namespace
{
struct PointPair
{
    double input, output;
};
constexpr double epsilon = 1.e-8;
} // namespace
juce::Result propose(const Session &session, const beatmap::Analysis &a, double strength,
                     const GrooveTemplate *grooveTemplate, Proposal &output)
{
    using juce::Result;
    if (!std::isfinite(strength) || strength < 0. || strength > 1.)
        return Result::fail("Timing strength must be between 0 and 100%.");
    if (!a.audioReference)
        return Result::fail("Select a recorded or generated audio clip to quantize.");
    const Clip *source = nullptr;
    if (auto r = beatmap::validateReference(session, a, source); r.failed())
        return r;
    if (a.markers.size() < 2 || !a.markers.front().enabled || !a.markers.back().enabled ||
        std::abs(a.markers.front().seconds) > epsilon ||
        std::abs(a.markers.back().seconds - a.duration) > epsilon ||
        std::abs(a.beats.getStart() - source->beat) > epsilon || a.beats.getLength() <= 0)
        return Result::fail("The reviewed clip boundaries must remain fixed.");
    if (grooveTemplate && !groove::valid(*grooveTemplate))
        return Result::fail("Choose a valid groove.");
    Proposal next;
    next.clip = *source;
    const ConductorMap map(session);
    std::vector<double> reviewed;
    for (size_t i = 1; i + 1 < a.markers.size(); ++i)
        if (a.markers[i].enabled)
            reviewed.push_back(a.markers[i].beat);
    const auto grooveTargets = grooveTemplate ? groove::timingTargets(map, *grooveTemplate, reviewed)
                                              : std::vector<std::optional<double>>{};
    std::vector<PointPair> displacement{{0., 0.}};
    const double start = source->beat, seconds = map.beatToSeconds(start);
    double originalSum = 0., remainingSum = 0.;
    size_t picked = 0;
    for (size_t i = 1; i + 1 < a.markers.size(); ++i)
    {
        const auto &m = a.markers[i];
        if (!m.enabled)
            continue;
        auto target = grooveTemplate ? grooveTargets[picked] : std::optional<double>(m.beat);
        ++picked;
        if (!target)
            continue;
        const double heard = map.secondsToBeat(seconds + m.seconds) - start, requested = *target - start;
        if (!std::isfinite(heard) || !std::isfinite(requested) ||
            heard <= displacement.back().input + epsilon || heard >= source->length - epsilon)
            return Result::fail("Reviewed attacks must stay in source order and inside the clip.");
        const double applied = heard + strength * (requested - heard);
        if (applied <= displacement.back().output + epsilon)
            return Result::fail(
                "Two reviewed attacks reach the same beat. Choose a finer grid or disable one marker.");
        displacement.push_back({heard, applied});
        const auto desiredSec = map.beatToSeconds(*target), newSec = map.beatToSeconds(start + applied);
        originalSum += std::pow((seconds + m.seconds - desiredSec) * 1000., 2);
        remainingSum += std::pow((newSec - desiredSec) * 1000., 2);
        next.largestMoveMs = std::max(next.largestMoveMs, std::abs(newSec - seconds - m.seconds) * 1000.);
        ++next.used;
    }
    const double newLength = source->length + strength * (a.beats.getLength() - source->length);
    if (newLength <= displacement.back().output + epsilon)
        return Result::fail("The last timing target crosses the end of the clip.");
    displacement.push_back({source->length, newLength});
    if (!next.used && std::abs(source->length - a.beats.getLength()) < epsilon)
        return Result::fail("Enable an interior attack, or choose a counted span.");
    if (next.used)
    {
        next.beforeRmsMs = std::sqrt(originalSum / next.used);
        next.afterRmsMs = std::sqrt(remainingSum / next.used);
    }
    if (strength == 0.)
    {
        output = std::move(next);
        return Result::ok();
    }
    if (std::none_of(displacement.begin(), displacement.end(),
                     [](const auto &p) { return std::abs(p.input - p.output) > 1.e-10; }))
    {
        output = std::move(next);
        return Result::ok();
    }
    if (auto r = elastic::enable(next.clip, map); r.failed())
        return r;
    std::vector<double> cuts;
    for (auto p : displacement)
        cuts.push_back(p.input);
    for (const auto &m : next.clip.elastic.markers)
    {
        const auto local = m.beat - next.clip.elastic.viewStart;
        if (local > epsilon && local < source->length - epsilon)
            cuts.push_back(local);
    }
    std::sort(cuts.begin(), cuts.end());
    cuts.erase(
        std::unique(cuts.begin(), cuts.end(), [](double a, double b) { return std::abs(a - b) < epsilon; }),
        cuts.end());
    std::vector<ElasticMarker> replacement;
    size_t piece = 0;
    for (size_t i = 0; i < cuts.size(); ++i)
    {
        const auto b = cuts[i];
        while (piece + 2 < displacement.size() && b >= displacement[piece + 1].input)
            ++piece;
        const auto l = displacement[piece], r = displacement[piece + 1];
        const double t = (b - l.input) / (r.input - l.input);
        const auto dest = l.output + (r.output - l.output) * t;
        replacement.push_back(
            {dest, elastic::sourceAt(next.clip, b, map),
             i + 1 < cuts.size() ? elastic::segmentRatio(next.clip, b, cuts[i + 1], map) : 1.});
    }
    if (auto r = elastic::replaceVisibleMarkers(next.clip, std::move(replacement), map); r.failed())
        return r;
    output = std::move(next);
    return Result::ok();
}
} // namespace studio::audioquant
