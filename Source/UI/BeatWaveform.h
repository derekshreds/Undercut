#pragma once
#include "../Model/Conductor.h"
#include "../Model/Elastic.h"
#include <juce_audio_utils/juce_audio_utils.h>

namespace studio
{
// A thumbnail draws affine time. Split at tempo events and subdivide ramps until the
// time error at the middle of a visible piece is below one quarter of a screen pixel.
template <class BeatAt>
void drawBeatWaveform(juce::Graphics &g, juce::AudioThumbnail &wave, juce::Rectangle<int> area, int channel,
                      float gain, const ConductorMap &map, double clipBeat, double sourceOffset, BeatAt beatAt)
{
    const auto visible = g.getClipBounds().getIntersection(area);
    if (visible.isEmpty())
        return;
    const auto anchor = map.beatToSeconds(clipBeat);
    for (int x = visible.getX(); x < visible.getRight();)
    {
        const double first = beatAt(x), last = beatAt(visible.getRight());
        if (!(last > first))
            return;
        int end = visible.getRight();
        const double event = map.nextTempoBeat(first);
        if (event < last)
            end = juce::jlimit(x + 1, end,
                               x + int(std::ceil((event - first) / (last - first) * (end - x) - 1.e-8)));
        const double a = map.beatToSeconds(first);
        double b = map.beatToSeconds(beatAt(end));
        if (map.isRampingAt(first))
            while (end - x > 2)
            {
                const double mid = map.beatToSeconds((first + beatAt(end)) * .5);
                if (std::abs(mid - (a + b) * .5) * (end - x) <= .25 * (b - a))
                    break;
                end = x + (end - x + 1) / 2;
                b = map.beatToSeconds(beatAt(end));
            }
        const double t0 = std::max(0., sourceOffset + a - anchor), t1 = std::max(0., sourceOffset + b - anchor);
        if (t1 > t0)
            wave.drawChannel(g, area.withLeft(x).withRight(end), t0, t1, channel, gain);
        x = end;
    }
}
// Map project beats to raw take/file time. The source envelope follows the same warp curve
// as the renderer, including a captured conductor ramp between two material anchors.
template <class BeatAt>
void drawClipWaveform(juce::Graphics &g, juce::AudioThumbnail &wave, juce::Rectangle<int> area, int channel,
                      float gain, const ConductorMap &map, const Clip &clip, double fileMinusStack,
                      BeatAt beatAt)
{
    if (!clip.elastic.enabled)
    {
        drawBeatWaveform(g, wave, area, channel, gain, map, clip.beat, fileMinusStack + clip.offset, beatAt);
        return;
    }
    const auto visible = g.getClipBounds().getIntersection(area);
    const auto &marks = clip.elastic.markers;
    const auto material = [&](int x) { return beatAt(x) - clip.beat + clip.elastic.viewStart; };
    const auto source = [&](double beat) { return fileMinusStack + elastic::mapSourceAt(clip.elastic, beat); };
    for (int x = visible.getX(); x < visible.getRight();)
    {
        const double start = material(x), last = material(visible.getRight());
        if (!(last > start))
            break;
        int end = visible.getRight();
        auto it = std::upper_bound(marks.begin(), marks.end(), start,
                                   [](double t, const ElasticMarker &m) { return t < m.beat; });
        if (it != marks.end() && it->beat < last)
            end = juce::jlimit(x + 1, end,
                               x + int(std::ceil((it->beat - start) / (last - start) * (end - x) - 1.e-8)));
        const double a = source(start);
        double b = source(material(end));
        if (it != marks.begin() && std::abs(std::prev(it)->tempoRatioToNext - 1.) > 1.e-8)
            while (end - x > 2)
            {
                const double mid = source((start + material(end)) * .5);
                if (std::abs(mid - .5 * (a + b)) * (end - x) <= .25 * (b - a))
                    break;
                end = x + (end - x + 1) / 2;
                b = source(material(end));
            }
        if (b > std::max(0., a))
            wave.drawChannel(g, area.withLeft(x).withRight(end), std::max(0., a), b, channel, gain);
        x = end;
    }
}
} // namespace studio
