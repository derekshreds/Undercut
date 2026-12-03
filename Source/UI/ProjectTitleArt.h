#pragma once
#include "BrandFonts.h"
#include "UndercutMark.h"
#include <juce_graphics/juce_graphics.h>

namespace studio::projectTitle
{
// Stock projects retain their own cover as the background texture. A collected custom cover
// and the photographic Undercut cover each use their own original colours and subject.
inline bool stockCover(const juce::String &path)
{
    return path == "builtin:after-hours" || path == "Artwork/Glass Current.jpg" ||
           path == "Artwork/Porcelain Room.jpg" || path == "Artwork/Chromatic Transit.jpg";
}
inline bool undercutCover(const juce::String &path)
{
    return path.replaceCharacter('\\', '/')
        .fromLastOccurrenceOf("/", false, false)
        .equalsIgnoreCase("Umbra Circuit.jpg");
}
inline const juce::Image &glass()
{
    static const auto image = []
    {
        int size = 0;
        auto *bytes = StudioArtwork::getNamedResource("UmbraCircuit_jpg", size);
        if (bytes == nullptr || size <= 0)
            return juce::Image{};
        auto original = juce::ImageFileFormat::loadFrom(bytes, size);
        if (!original.isValid())
            return juce::Image{};
        const int width = juce::jmin(640, original.getWidth());
        auto scaled = original.rescaled(
            width, juce::jmax(1, juce::roundToInt(width * double(original.getHeight()) / original.getWidth())),
            juce::Graphics::highResamplingQuality);
        juce::Image result(juce::Image::ARGB, scaled.getWidth(), scaled.getHeight(), true);
        juce::Image::BitmapData in(scaled, juce::Image::BitmapData::readOnly),
            out(result, juce::Image::BitmapData::writeOnly);
        for (int x = 0; x < out.width; ++x)
        {
            const float amount = juce::jlimit(0.f, 1.f, x / (width * .32f));
            const float opacity = amount * amount * (3.f - 2.f * amount);
            for (int y = 0; y < out.height; ++y)
                out.setPixelColour(x, y, in.getPixelColour(x, y).withAlpha(opacity));
        }
        return result;
    }();
    return image;
}
inline void paint(juce::Graphics &g, juce::Rectangle<int> area, const juce::Image &cover,
                  const juce::String &artPath, const juce::String &name, bool edited,bool hasGuide=false)
{
    using namespace juce;
    if (area.isEmpty() || !g.clipRegionIntersects(area))
        return;
    Graphics::ScopedSaveState save(g);
    const auto r = area.toFloat();
    const float w = r.getWidth(), h = r.getHeight(), x = r.getX(), y = r.getY();
    Path outline;
    outline.addRoundedRectangle(r, 9);
    g.reduceClipRegion(outline);
    g.setGradientFill(
        ColourGradient(Colour(0xff10282b), x, y, Colour(0xff061219), r.getRight(), r.getBottom(), false));
    g.fillRect(r);
    g.setImageResamplingQuality(Graphics::highResamplingQuality);
    const bool stock = stockCover(artPath);
    const bool branded = undercutCover(artPath);
    if (cover.isValid())
    {
        g.setColour(Colours::white.withAlpha(stock ? .84f : 1.f));
        if (stock)
            g.drawImage(cover, r, RectanglePlacement::fillDestination);
        else
        {
            // Fit the full panoramic composition on the right. Square and portrait covers
            // have a separate crop window, preserving more height than a full-width banner crop.
            const Colour matte(0xff0c1e23);
            g.setColour(matte);
            g.fillRect(r);
            g.setColour(Colours::white);
            const float aspect = float(cover.getWidth()) / float(cover.getHeight());
            const float imageWidth = jlimit(w * .56f, w, aspect * h);
            const Rectangle<float> focal(r.getRight() - imageWidth, y, imageWidth, h);
            g.drawImage(cover, focal, RectanglePlacement::fillDestination);
            if (focal.getX() > x + 1)
            {
                const auto join = focal.withWidth(jmin(focal.getWidth() * .25f, 32.f));
                g.setGradientFill(
                    ColourGradient(matte, join.getX(), y, matte.withAlpha(0.f), join.getRight(), y, false));
                g.fillRect(join);
            }
        }
    }
    if (stock || !cover.isValid())
    {
        const auto &material = glass();
        if (material.isValid())
        {
            const float width = h * float(material.getWidth()) / float(material.getHeight());
            g.setColour(Colours::white);
            g.drawImage(material, {r.getRight() - width, y, width, h}, RectanglePlacement::stretchToFit);
        }
        else
        {
            brand::drawUndercutMark(g, {r.getRight() - h * 1.22f, y - h * .08f, h * 1.18f, h * 1.17f});
        }
    }
    const int inset = area.getWidth() < 285 ? 13 : 17;
    const int reserve = jlimit(55, 112, roundToInt(jmin(w * .31f, h * 1.42f)));
    const int textWidth = jmax(36, area.getWidth() - inset - reserve);
    const bool compact = h < 72.f;
    float size = compact ? 23.f : 28.f;
    const float minimum = compact ? 18.5f : 22.f;
    while (size > minimum && GlyphArrangement::getStringWidth(brand::font(size, true), name) > textWidth)
        size -= .5f;
    const bool multiline = GlyphArrangement::getStringWidth(brand::font(size, true), name) > textWidth;
    const int separator = name.indexOf(" - ");
    const bool edition = multiline && separator > 0 && separator + 3 < name.length();
    const String first = edition ? name.substring(0, separator) : name;
    const String second = edition ? name.substring(separator + 3) : String();
    const int top = area.getY() + (compact ? 5 : 8);
    const int titleTop = top + (compact ? 16 : 18);
    Rectangle<int> title(area.getX() + inset, titleTop, textWidth,
                         area.getBottom() - titleTop - (compact ? 6 : 8));
    if (multiline)
        size = jmin(compact ? 17.5f : 20.f, float(title.getHeight()) * .48f);
    if (edition)
    {
        size = compact ? 19.5f : 22.5f;
        while (size > 16.f && GlyphArrangement::getStringWidth(brand::font(size, true), first) > textWidth)
            size -= .5f;
    }
    const auto font = brand::font(size, true);
    const auto variantFont = brand::font(compact ? 12.f : 13.f);
    const float used =
        edition     ? jmin(float(textWidth), jmax(GlyphArrangement::getStringWidth(font, first),
                                                  GlyphArrangement::getStringWidth(variantFont, second) + 9.f))
        : multiline ? float(textWidth)
                    : jmin(float(textWidth), GlyphArrangement::getStringWidth(font, name));
    const float coverage = jlimit(.38f, .84f, (inset + used + 8.f) / w);
    Colour shade = branded || !cover.isValid() ? Colour(0xff091b20) : Colour(0xff0b1a20);
    ColourGradient veil(shade.withAlpha(.94f), x, y, shade.withAlpha(0.f), r.getRight(), y, false);
    veil.addColour(coverage * .55f, shade.withAlpha(.84f));
    veil.addColour(coverage, shade.withAlpha(.73f));
    veil.addColour(jmin(.97f, coverage + (1.f - coverage) * .52f), shade.withAlpha(.24f));
    g.setGradientFill(veil);
    g.fillRect(r);
    g.setColour(Colour(0xffa4c6c0));
    g.setFont(brand::font(compact ? 11.f : 12.f, true));
    auto header = Rectangle<int>(title.getX(), top, textWidth, compact ? 15 : 17);
    const auto label=hasGuide?String::fromUTF8("Production notes  ↗"):String("Project");
    g.drawText(label,header,Justification::centredLeft);
    if (edited)
    {
        const float labelX =
            title.getX() + GlyphArrangement::getStringWidth(g.getCurrentFont(), label) + 9.f;
        g.setColour(Colour(0xffecbb88));
        g.fillEllipse(labelX, header.getCentreY() - 2.f, 4.f, 4.f);
        g.drawText("Edited", header.withLeft(roundToInt(labelX) + 9), Justification::centredLeft);
    }
    g.setFont(font);
    g.setColour(Colour(0xfff3f7f1));
    if (edition)
    {
        auto lines = title;
        auto variant = lines.removeFromBottom(compact ? 15 : 17);
        g.drawFittedText(first, lines, Justification::centredLeft, 1, 1.f);
        g.setFont(variantFont);
        g.setColour(Colour(0xffb6ccc7));
        g.drawFittedText(second, variant, Justification::centredLeft, 1, 1.f);
    }
    else
        g.drawFittedText(name, title, Justification::centredLeft, multiline ? 2 : 1, 1.f);
    g.setColour(Colour(0xff7be2c8).withAlpha(.22f));
    g.drawRoundedRectangle(r.reduced(.5f), 9.f, 1.f);
}
} // namespace studio::projectTitle
