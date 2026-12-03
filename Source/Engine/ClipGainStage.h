#pragma once
#include "../Model/ClipGain.h"
#include "../Model/Conductor.h"
#include "../Model/Elastic.h"
#include <algorithm>
#include <cmath>
#include <memory>
#include <vector>

namespace studio::gainRender
{
using Frame = std::int64_t;
struct Shape
{
    ClipGain gain;
    bool uniform = false, neutral = false, needsMaterial = false;
    float scale = 1;
    double trim = 1.;
    explicit Shape(const ClipGain &state) : gain(state)
    {
        trim = (gain.inverted ? -1. : 1.) * clipGain::level(gain.trimDb);
        neutral = clipGain::isIdentity(gain);
        uniform = neutral || gain.muted ||
                  (gain.nodes.empty() && gain.rideNodes.empty() && gain.fadeIn.end <= gain.fadeIn.start &&
                   gain.fadeOut.end <= gain.fadeOut.start);
        if (uniform)
            scale = float(clipGain::gainAt(gain, 0., 0.));
        needsMaterial = (gain.fadeIn.timeline && gain.fadeIn.end > gain.fadeIn.start) ||
                        (gain.fadeOut.timeline && gain.fadeOut.end > gain.fadeOut.start);
    }
};

// All source slices belonging to one clip share a single output gain stage.
// Only the small gain shape is exchanged during a live edit.
struct Stage
{
    struct Member
    {
        size_t index;
        Frame latestEnd;
    };
    juce::String id, file;
    std::vector<AudioTake> takes;
    std::vector<CompRange> ranges;
    double compOrigin = 0, crossfadeMs = 0;
    double beat = 0, length = 0, offset = 0, sourceIntercept = 0, sourceAnchor = -1;
    ElasticSettings warp;
    std::shared_ptr<const Shape> shape;
    std::vector<Member> members;
    Frame begin = 0, end = 0, lastEnd = -1, slewStart = -1;
    std::uint64_t lastToken = 0, lastEpoch = 0, slewEpoch = 0;
    int slewFrames = 1;
    float lastGain = 1, slewFrom = 1;

    explicit Stage(const Clip &clip)
        : id(clip.id), file(clip.file), takes(clip.takes), ranges(clip.compRanges), compOrigin(clip.compOrigin),
          crossfadeMs(clip.crossfadeMs), beat(clip.beat), length(clip.length), offset(clip.offset),
          sourceAnchor(clip.gain.sourceAnchor), warp(clip.elastic), shape(std::make_shared<Shape>(clip.gain))
    {
    }
    void prepare(const ConductorMap &map, double rate, Frame first, Frame last)
    {
        begin = first;
        end = last;
        sourceIntercept = offset - map.beatToSeconds(beat);
        slewFrames = std::max(1, int(std::lround(.005 * rate)));
        slewStart = lastEnd = -1;
        lastToken = 0;
    }
    bool geometryMatches(const Clip &c) const noexcept
    {
        if (file != c.file || compOrigin != c.compOrigin || crossfadeMs != c.crossfadeMs ||
            takes.size() != c.takes.size() || ranges.size() != c.compRanges.size())
            return false;
        if (!std::equal(takes.begin(), takes.end(), c.takes.begin(),
                        [](const auto &a, const auto &b)
                        {
                            return a.id == b.id && a.file == b.file && a.start == b.start &&
                                   a.offset == b.offset && a.length == b.length;
                        }))
            return false;
        if (!std::equal(ranges.begin(), ranges.end(), c.compRanges.begin(), [](const auto &a, const auto &b)
                        { return a.takeId == b.takeId && a.start == b.start && a.end == b.end; }))
            return false;
        if (beat != c.beat || length != c.length || offset != c.offset ||
            (sourceAnchor >= 0 ? sourceAnchor : offset) !=
                (c.gain.sourceAnchor >= 0 ? c.gain.sourceAnchor : c.offset) ||
            warp.enabled != c.elastic.enabled || warp.viewStart != c.elastic.viewStart ||
            warp.pitchSemitones != c.elastic.pitchSemitones || warp.markers.size() != c.elastic.markers.size())
            return false;
        return std::equal(warp.markers.begin(), warp.markers.end(), c.elastic.markers.begin(),
                          [](const auto &a, const auto &b)
                          {
                              return a.beat == b.beat && a.sourceSeconds == b.sourceSeconds &&
                                     a.tempoRatioToNext == b.tempoRatioToNext;
                          });
    }
    void exchange(std::shared_ptr<const Shape> &next, Frame cursor, std::uint64_t epoch, bool rolling) noexcept
    {
        const bool hearing = rolling && begin < cursor && cursor < end &&
                             (shape->neutral || (lastEnd == cursor && lastEpoch == epoch));
        // A second drag update may arrive before the first 5 ms transition
        // finishes. Continue from the coefficient actually emitted on the preceding
        // sample.
        slewFrom = lastEnd == cursor && lastEpoch == epoch ? lastGain : 1.f;
        slewStart = hearing ? cursor : -1;
        slewEpoch = epoch;
        shape.swap(next);
    }
    bool transitioning(Frame at, std::uint64_t epoch) const noexcept
    {
        return slewStart >= 0 && slewEpoch == epoch && at >= slewStart && at < slewStart + slewFrames;
    }
    // Cursors are local to one monotone render span. A seek or loop starts a new
    // span and needs at most one binary lookup per lane, independent of node count.
    struct Cursor
    {
        size_t node = 0, ride = 0;
        bool first = true;
        double lane(const std::vector<ClipGainNode> &nodes, size_t &next, double seconds) const noexcept
        {
            if (nodes.empty())
                return 1.;
            if (first || (next + 1 < nodes.size() && nodes[next + 1].sourceSeconds <= seconds))
                next =
                    size_t(std::upper_bound(nodes.begin(), nodes.end(), seconds, [](double time, const auto &node)
                                            { return time < node.sourceSeconds; }) -
                           nodes.begin());
            else if (next < nodes.size() && nodes[next].sourceSeconds <= seconds)
                ++next;
            return clipGain::laneAtIndex(nodes, next, seconds);
        }
    };
    float value(Frame frame, double projectBeat, double rate, Cursor &cursor) const noexcept
    {
        if (shape->uniform)
            return shape->scale;
        const double local = projectBeat - beat;
        const double source = warp.enabled ? elastic::mapSourceAt(warp, warp.viewStart + local)
                                           : double(frame) / rate + sourceIntercept;
        const auto &gain = shape->gain;
        const auto manual = cursor.lane(gain.nodes, cursor.node, source);
        const auto ride = cursor.lane(gain.rideNodes, cursor.ride, source);
        cursor.first = false;
        const double material = gain.viewStart + local;
        return float(shape->trim * manual * ride * clipGain::fadeAt(gain.fadeIn, true, source, material) *
                     clipGain::fadeAt(gain.fadeOut, false, source, material));
    }
};
} // namespace studio::gainRender
