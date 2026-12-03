#pragma once
#include "../Model/ClipGain.h"
#include "ArrangementGraphics.h"
#include "BeatWaveform.h"

namespace studio::clipGainUi
{
enum class Grip
{
    none,
    fadeIn,
    fadeOut,
    trim
};
struct Handles
{
    juce::Rectangle<float> in, out, trim;
    Grip at(juce::Point<float> p) const
    {
        if (in.expanded(1).contains(p) && !in.isEmpty())
            return Grip::fadeIn;
        if (out.expanded(1).contains(p) && !out.isEmpty())
            return Grip::fadeOut;
        return trim.contains(p) ? Grip::trim : Grip::none;
    }
};
template <class X>
Handles handles(const Clip &c, juce::Rectangle<int> row, int viewportLeft, int viewportRight,
                const ConductorMap &map, X xAt)
{
    Handles h;
    const float a = xAt(c.beat), b = xAt(c.beat + c.length);
    const float l = juce::jmax(float(viewportLeft), a), r = juce::jmin(float(viewportRight), b);
    if (r - l < 24 || row.getHeight() < 31)
        return h;
    const int cap = row.getHeight() >= 62 ? 17 : row.getHeight() < 44 ? 12 : 15;
    const float y = float(row.getY() + 4 + cap);
    for (bool incoming : {true, false})
    {
        auto range = clipGain::fadeRange(c, incoming, map);
        float x = range.isEmpty() ? (incoming ? a + 7 : b - 7)
                                  : xAt(c.beat + (incoming ? range.getEnd() : range.getStart()));
        if (x < l - 1 || x > r + 1)
            continue;
        x = juce::jlimit(l + 4, r - 4, x);
        (incoming ? h.in : h.out) = {x - 4.5f, y, 9, 9};
    }
    if (r - l > 66 && row.getHeight() >= 43)
        h.trim = {l + 5, float(row.getBottom() - 19), 49.f, 13.f};
    return h;
}
inline void handlesPaint(juce::Graphics &g, const Handles &h, const Clip &c)
{
    const auto amber = juce::Colour(0xfff6b780), green = juce::Colour(0xff8be7c7);
    for (auto box : {h.in, h.out})
        if (!box.isEmpty())
        {
            auto a = box.getCentreX(), y = box.getY();
            juce::Path p;
            p.addTriangle(a - 4.2f, y + 1, a + 4.2f, y + 1, a, y + 7.4f);
            g.setColour(juce::Colour(0xff152027));
            g.strokePath(p, juce::PathStrokeType(2));
            g.setColour(amber);
            g.fillPath(p);
        }
    if (!h.trim.isEmpty())
    {
        g.setColour(juce::Colour(0xff152421).withAlpha(.93f));
        g.fillRoundedRectangle(h.trim, 3);
        g.setColour(green.withAlpha(.65f));
        g.drawRoundedRectangle(h.trim.reduced(.5f), 3, 1);
        auto db = c.gain.trimDb;
        auto label =
            (db > 0 ? "+" : "") + (std::abs(db) < .05f ? juce::String("0") : juce::String(db, 1)) + " dB";
        arrangementGraphics::metric(g, label, h.trim.toNearestInt(), 10, green, juce::Justification::centred);
    }
}
template <class BeatAt>
void waveform(juce::Graphics &g, juce::AudioThumbnail &thumb, juce::Rectangle<int> area, int ch, float display,
              const ConductorMap &map, const Clip &c, double fileMinusStack, BeatAt beatAt)
{
    const auto &s = c.gain;
    if (s.bypassed || (!s.muted && !s.inverted && s.nodes.empty() && s.rideNodes.empty() &&
                       s.fadeIn.end <= s.fadeIn.start && s.fadeOut.end <= s.fadeOut.start))
    {
        drawClipWaveform(g, thumb, area, ch, display * (s.bypassed ? 1.f : float(clipGain::level(s.trimDb))), map,
                         c, fileMinusStack, beatAt);
        return;
    }
    if (s.muted)
        return;
    auto visible = area.getIntersection(g.getClipBounds());
    const auto toY = [&](float amplitude)
    {
        return juce::jlimit(float(area.getY()), float(area.getBottom()),
                            area.getY() + area.getHeight() * .5f - amplitude * display * area.getHeight() * .5f);
    };
    juce::Path path;
    for (int x = visible.getX(); x < visible.getRight(); ++x)
    {
        const double a = beatAt(x) - c.beat, b = beatAt(x + 1) - c.beat, t = elastic::sourceAt(c, a, map),
                     end = elastic::sourceAt(c, b, map);
        float lo = 0, hi = 0;
        if (fileMinusStack + end <= 0 || fileMinusStack + t >= thumb.getTotalLength())
            continue;
        thumb.getApproximateMinMax(juce::jmax(0., fileMinusStack + t),
                                   juce::jmin(thumb.getTotalLength(), fileMinusStack + end), ch, lo, hi);
        const float gain = float(clipGain::gainAt(s, (t + end) * .5, (a + b) * .5 + s.viewStart));
        path.startNewSubPath(x + .5f, toY(lo * gain));
        path.lineTo(x + .5f, toY(hi * gain));
    }
    g.strokePath(path, juce::PathStrokeType(1.f));
}
template <class X, class BeatAt>
void fades(juce::Graphics &g, const Clip &c, juce::Rectangle<int> area, const ConductorMap &map, X xAt,
           BeatAt beatAt)
{
    if (c.gain.bypassed || area.isEmpty())
        return;
    for (bool incoming : {true, false})
    {
        auto r = clipGain::fadeRange(c, incoming, map);
        if (r.isEmpty())
            continue;
        auto &f = incoming ? c.gain.fadeIn : c.gain.fadeOut;
        const auto l = juce::jmax(float(area.getX()), xAt(c.beat + r.getStart())),
                   end = juce::jmin(float(area.getRight()), xAt(c.beat + r.getEnd()));
        if (end <= l)
            continue;
        juce::Path path;
        const int points = juce::jlimit(2, 48, int(std::ceil(end - l)));
        for (int i = 0; i <= points; ++i)
        {
            float x = l + (end - l) * i / points;
            const auto b = beatAt(x) - c.beat;
            const auto v = clipGain::fadeAt(f, incoming, elastic::sourceAt(c, b, map), b + c.gain.viewStart);
            float y = float(area.getBottom() - 1) - (area.getHeight() - 2) * float(v);
            if (!i)
                path.startNewSubPath(x, y);
            else
                path.lineTo(x, y);
        }
        auto fill = path;
        fill.lineTo(end, float(area.getY()));
        fill.lineTo(l, float(area.getY()));
        fill.closeSubPath();
        g.setColour(juce::Colour(0xff151b22).withAlpha(.48f));
        g.fillPath(fill);
        g.setColour(juce::Colour(f.pairId.isNotEmpty() ? 0xff92e3c5 : 0xffedb488).withAlpha(.92f));
        g.strokePath(path, juce::PathStrokeType(1.2f));
    }
}
} // namespace studio::clipGainUi
