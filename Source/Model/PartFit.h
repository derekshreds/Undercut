#pragma once

#include "Session.h"
#include "Elastic.h"
#include <algorithm>
#include <cmath>
#include <utility>

namespace studio::partFit
{
// Return the authored anchors in backing-map coordinates. Slice edits leave
// that map intact and move only its visible window.
inline std::optional<std::vector<PartFitAnchor>> backingAnchors(const Clip& clip)
{
    if (!clip.partFit || !clip.elastic.enabled || clip.timeLocked ||
        !clip.takes.empty() || !clip.compRanges.empty()) return {};
    const auto& fit = *clip.partFit;
    const auto& marks = clip.elastic.markers;
    const auto near = [](double a, double b) { return std::abs(a - b) < 1.e-9; };
    constexpr double beatTolerance = 1.e-8;
    if (fit.clipId.isEmpty() || fit.source != clip.file || marks.size() < 2 ||
        !std::isfinite(clip.beat) || !std::isfinite(clip.beat + clip.length) || clip.beat < 0. || clip.length <= 0. ||
        std::abs(marks.back().beat - fit.destination.getLength()) >= beatTolerance || !near(marks.front().beat, 0.) ||
        !std::isfinite(fit.sampleRate) || fit.sampleRate <= 0. || fit.frames.getStart() < 0 ||
        fit.frames.isEmpty() || fit.frames.getEnd() > fit.sourceFrames ||
        !near(marks.front().sourceSeconds, fit.frames.getStart() / fit.sampleRate) ||
        !near(marks.back().sourceSeconds, fit.frames.getEnd() / fit.sampleRate)) return {};

    auto anchors = fit.anchors;
    double previousBeat = 0.;
    auto previousFrame = fit.frames.getStart();
    for (auto& anchor : anchors)
    {
        const double local = anchor.projectBeat - fit.destination.getStart();
        if (!std::isfinite(local) || local <= previousBeat || local >= marks.back().beat ||
            anchor.sourceFrame <= previousFrame || anchor.sourceFrame >= fit.frames.getEnd()) return {};
        auto point = std::lower_bound(marks.begin(), marks.end(), local - beatTolerance,
                                      [](const auto& marker, double beat) { return marker.beat < beat; });
        while (point != marks.end() && point->beat <= local + beatTolerance &&
               !near(point->sourceSeconds, anchor.sourceFrame / fit.sampleRate)) ++point;
        if (point == marks.end() || point->beat > local + beatTolerance) return {};
        anchor.projectBeat = point->beat;
        previousBeat = local;
        previousFrame = anchor.sourceFrame;
    }
    return anchors;
}

inline std::optional<PartFitMetadata> atPlacement(const Clip& clip)
{
    if (clip.elastic.viewStart != 0. || clip.elastic.markers.empty() ||
        std::abs(clip.elastic.markers.back().beat - clip.length) >= 1.e-9 ||
        std::abs(clip.offset - clip.elastic.markers.front().sourceSeconds) >= 1.e-9) return {};
    const auto local = backingAnchors(clip);
    if (!local) return {};
    auto bound = *clip.partFit;
    bound.clipId = clip.id;
    bound.destination = {clip.beat, clip.beat + clip.length};
    bound.pitchSemitones = clip.elastic.pitchSemitones;
    if (clip.beat != clip.partFit->destination.getStart())
        for (size_t i = 0; i < bound.anchors.size(); ++i)
            bound.anchors[i].projectBeat = clip.beat + (*local)[i].projectBeat;
    return bound;
}

inline std::optional<PartFitMetadata> visibleFit(const Clip& clip, const ConductorMap& clock)
{
    if (auto complete = atPlacement(clip)) return complete;
    if (elastic::validate(clip).failed()) return {};
    auto local = backingAnchors(clip);
    if (!local) return {};
    auto visible = *clip.partFit;
    const auto viewStart = clip.elastic.viewStart;
    const auto viewEnd = viewStart + clip.length;
    const double first = elastic::sourceAt(clip, 0., clock) * visible.sampleRate;
    const double last = elastic::sourceAt(clip, clip.length, clock) * visible.sampleRate;
    if (!std::isfinite(first) || !std::isfinite(last) || first < 0. || last <= first ||
        last > double(visible.sourceFrames) + 1.e-7) return {};
    // The editor uses whole frames while the current warp keeps its fractional cuts.
    const auto startFrame = std::max(visible.frames.getStart(), juce::int64(std::floor(first + 1.e-7)));
    const auto endFrame = std::min(visible.frames.getEnd(), juce::int64(std::ceil(last - 1.e-7)));
    if (endFrame <= startFrame) return {};
    visible.clipId = clip.id;
    visible.destination = {clip.beat, clip.beat + clip.length};
    visible.pitchSemitones = clip.elastic.pitchSemitones;
    visible.frames = {startFrame, endFrame};
    visible.anchors.clear();
    for (auto anchor : *local)
        if (anchor.projectBeat > viewStart && anchor.projectBeat < viewEnd &&
            anchor.sourceFrame > startFrame && anchor.sourceFrame < endFrame)
        {
            anchor.projectBeat = clip.beat + (anchor.projectBeat - viewStart);
            visible.anchors.push_back(anchor);
        }
    return visible;
}

inline void rebindPlacement(Clip& clip)
{
    if (auto bound = atPlacement(clip)) clip.partFit = std::move(bound);
}
}
