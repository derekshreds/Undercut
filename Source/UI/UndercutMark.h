#pragma once

#include <StudioArtwork.h>
#include <juce_gui_basics/juce_gui_basics.h>

namespace studio::brand
{
inline std::unique_ptr<juce::Drawable> loadArtwork(const char* bytes, int size)
{
    const auto xml = juce::parseXML(juce::String::fromUTF8(bytes, size));
    return xml ? juce::Drawable::createFromSVG(*xml) : nullptr;
}

inline void drawUndercutMark(juce::Graphics& g, juce::Rectangle<float> bounds)
{
    static const auto mark = loadArtwork(StudioArtwork::UndercutMark_svg, StudioArtwork::UndercutMark_svgSize);
    if (mark) mark->drawWithin(g, bounds, juce::RectanglePlacement::centred, 1.f);
}

inline void drawUndercutWordmark(juce::Graphics& g, juce::Rectangle<float> bounds)
{
    static const auto logo = loadArtwork(StudioArtwork::Undercut_svg, StudioArtwork::Undercut_svgSize);
    if (logo) logo->drawWithin(g, bounds, juce::RectanglePlacement::centred, 1.f);
}
}
