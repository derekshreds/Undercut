#pragma once

#include "BrandFonts.h"
#include <juce_gui_basics/juce_gui_basics.h>

namespace studio::arrangementGraphics
{
inline const auto ink = juce::Colour(0xff101216);
inline const auto panel = juce::Colour(0xff1a1c22);
inline const auto line = juce::Colour(0xff343740);
inline const auto text = juce::Colour(0xfff4f1eb);
inline const auto dim = juce::Colour(0xffaaaab6);
inline const auto accent = juce::Colour(0xffb8b1ff);

// Keep grid work proportional to visible pixels, even when fitting a long session.
inline int gridStride(double pixelsPerBeat)
{
    if (pixelsPerBeat >= 7.) return 1;
    int beats = 4;
    while (beats < 1048576 && beats * pixelsPerBeat < 18.) beats *= 2;
    return beats;
}

inline void label(juce::Graphics& g, const juce::String& s, juce::Rectangle<int> bounds,
                  float size, juce::Colour colour, bool bold = false,
                  juce::Justification align = juce::Justification::centredLeft)
{
    g.setColour(colour);
    g.setFont(brand::font(size, bold));
    g.drawText(s, bounds, align, true);
}

inline void metric(juce::Graphics& g, const juce::String& s, juce::Rectangle<int> bounds,
                   float size, juce::Colour colour, juce::Justification align = juce::Justification::centredLeft)
{
    g.setColour(colour);
    g.setFont(brand::mono(size));
    g.drawText(s, bounds, align, true);
}

enum class TrackGlyph { audio, drum, hats, bass, keys, pad, fxReturn, group, instrumentOutput };

inline TrackGlyph trackGlyphFor(const juce::String& name, const juce::String& type, const juce::String& instrument)
{
    if (type == "instrumentOutput") return TrackGlyph::instrumentOutput;
    if (type == "group") return TrackGlyph::group;
    if (type == "return") return TrackGlyph::fxReturn;
    if (type == "midi") return instrument == "pad" ? TrackGlyph::pad : TrackGlyph::keys;
    if (name.containsIgnoreCase("hat") || name.containsIgnoreCase("cymbal") || name.containsIgnoreCase("top loop"))
        return TrackGlyph::hats;
    if (name.containsIgnoreCase("kick") || name.containsIgnoreCase("snare") || name.containsIgnoreCase("drum"))
        return TrackGlyph::drum;
    if (name.containsIgnoreCase("bass")) return TrackGlyph::bass;
    return TrackGlyph::audio;
}

inline void trackGlyph(juce::Graphics& g, juce::Rectangle<float> bounds, TrackGlyph kind, juce::Colour pigment)
{
    juce::Graphics::ScopedSaveState save(g);
    g.addTransform(juce::AffineTransform::scale(bounds.getWidth() / 24.f, bounds.getHeight() / 24.f)
                   .translated(bounds.getX(), bounds.getY()));
    juce::Path p;
    auto stroke = [&](float width)
    {
        g.setColour(pigment);
        g.strokePath(p, juce::PathStrokeType(width, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
    };
    auto segment = [&](float x1, float y1, float x2, float y2) { p.startNewSubPath(x1, y1); p.lineTo(x2, y2); };
    switch (kind)
    {
        case TrackGlyph::instrumentOutput:
            segment(4.f,12.f,11.f,12.f);segment(11.f,6.f,11.f,18.f);
            segment(11.f,6.f,19.f,6.f);segment(11.f,18.f,19.f,18.f);
            p.addEllipse(18.f,3.5f,4.5f,4.5f);p.addEllipse(18.f,15.5f,4.5f,4.5f);stroke(1.65f);
            break;
        case TrackGlyph::group:
            for (float y : {5.f,12.f,19.f}) segment(3.f,y,12.f,y);
            segment(12.f,5.f,12.f,19.f); segment(12.f,12.f,21.f,12.f);
            stroke(1.7f);
            break;
        case TrackGlyph::fxReturn:
            segment(3,7,16,7); segment(16,7,16,16); segment(16,16,5,16); segment(5,16,9,12); segment(5,16,9,20); stroke(1.7f);
            break;
        case TrackGlyph::drum:
            p.addEllipse(2.5f, 5.5f, 19.f, 6.f);
            p.startNewSubPath(2.5f, 8.5f); p.lineTo(2.5f, 15.7f); p.cubicTo(3.f, 20.f, 21.f, 20.f, 21.5f, 15.7f); p.lineTo(21.5f, 8.5f);
            segment(6.f, 12.f, 7.3f, 16.4f); segment(11.5f, 12.6f, 10.f, 17.f); segment(17.5f, 12.f, 16.f, 16.5f);
            stroke(1.5f);
            break;
        case TrackGlyph::hats:
            p.startNewSubPath(2, 10); p.quadraticTo(8, 9.7f, 10, 7.9f); p.quadraticTo(12, 6.8f, 14, 7.9f); p.quadraticTo(16, 9.7f, 22, 10);
            p.startNewSubPath(2, 12.2f); p.quadraticTo(12, 14.5f, 22, 12.2f);
            segment(12, 4.f, 12, 7); segment(12, 14.5f, 12, 18); segment(12, 18, 8.4f, 20.4f); segment(12, 18, 15.6f, 20.4f);
            stroke(1.55f);
            break;
        case TrackGlyph::bass:
            p.startNewSubPath(1.5f, 13.f); p.cubicTo(4.2f, 13.f, 4.6f, 5.f, 8.f, 5.f);
            p.cubicTo(11.7f, 5.f, 11.8f, 18.8f, 15.8f, 18.8f); p.cubicTo(19.2f, 18.8f, 19.5f, 10.3f, 22.5f, 10.3f);
            stroke(1.9f);
            break;
        case TrackGlyph::keys:
            p.addRoundedRectangle(2, 4.8f, 20, 14.4f, 1.7f);
            for (int i = 1; i < 5; ++i) segment(2.f + i * 4.f, 12.f, 2.f + i * 4.f, 19.f);
            stroke(1.4f);
            for (float x : { 4.7f, 8.7f, 16.7f }) g.fillRoundedRectangle(x, 5.8f, 2.8f, 7.2f, .55f);
            break;
        case TrackGlyph::pad:
            for (int i = 0; i < 4; ++i)
            {
                auto tile = juce::Rectangle<float>(3.f + (i % 2) * 10, 3.f + (i / 2) * 10, 8, 8);
                g.setColour(pigment.withAlpha(i == 1 ? .7f : .2f)); g.fillRoundedRectangle(tile, 2.f);
                g.setColour(pigment); g.drawRoundedRectangle(tile, 2.f, 1.2f);
            }
            break;
        case TrackGlyph::audio:
            for (int i = 0; i < 7; ++i)
            {
                constexpr float heights[] { 2, 5, 8, 4, 6, 3, 1.5f };
                segment(2.5f + 3.2f * i, 12.f - heights[i], 2.5f + 3.2f * i, 12.f + heights[i]);
            }
            stroke(1.6f);
            break;
    }
}

inline void scrollbar(juce::ScrollBar& s)
{
    s.setColour(juce::ScrollBar::thumbColourId, juce::Colour(0xff545866));
    s.setColour(juce::ScrollBar::trackColourId, ink);
    s.setAutoHide(true);
}
}
