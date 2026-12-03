#pragma once
#include <StudioFontData.h>
#include <juce_graphics/juce_graphics.h>

namespace studio::brand
{
inline juce::Typeface::Ptr regularFace()
{
    static const auto face = juce::Typeface::createSystemTypefaceFor(StudioFontData::InterRegular_ttf,
                                                                     StudioFontData::InterRegular_ttfSize);
    return face;
}
inline juce::Font font(float size, bool emphasis = false)
{
    static const auto medium = juce::Typeface::createSystemTypefaceFor(StudioFontData::InterMedium_ttf,
                                                                       StudioFontData::InterMedium_ttfSize);
    static const auto display = juce::Typeface::createSystemTypefaceFor(
        StudioFontData::InterDisplaySemiBold_ttf, StudioFontData::InterDisplaySemiBold_ttfSize);
    auto face = emphasis ? (size >= 17.f ? display : medium) : regularFace();
    auto f = juce::Font(juce::FontOptions(face).withHeight(juce::jmax(10.2f, size) * 1.065f));
    return size >= 19.f ? f.withExtraKerningFactor(-.025f) : f;
}
inline juce::Font mono(float size)
{
    static const auto face = juce::Typeface::createSystemTypefaceFor(
        StudioFontData::IBMPlexMonoRegular_ttf, StudioFontData::IBMPlexMonoRegular_ttfSize);
    return juce::Font(juce::FontOptions(face).withHeight(juce::jmax(9.8f, size) * 1.085f));
}
} // namespace studio::brand
