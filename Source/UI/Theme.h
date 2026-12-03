#pragma once
#include "BrandFonts.h"
#include <juce_gui_basics/juce_gui_basics.h>

namespace studio::ui
{
using namespace juce;
inline const Colour bg{0xff101116}, panel{0xff1a1c23}, raised{0xff282b35}, line{0xff343741}, text{0xfff3f3fa},
    dim{0xffb8bac9}, quiet{0xff969aaf}, accent{0xffb8b1ff}, pink{0xffff7e94}, mint{0xff53d8ba};
inline Font font(float size, bool bold = false)
{
    return brand::font(size, bold);
}
inline void label(Graphics &g, String value, Rectangle<int> r, float size, Colour c, bool strong = false,
                  Justification j = Justification::centredLeft)
{
    g.setColour(c);
    g.setFont(font(size, strong));
    g.drawFittedText(value, r, j, 1, 0.76f);
}
inline void eyebrow(Graphics &g, String value, Rectangle<int> r)
{
    g.setColour(quiet);
    g.setFont(brand::font(12.1f, true).withExtraKerningFactor(0.012f));
    g.drawText(value, r, Justification::centredLeft);
}
enum class Icon
{
    none,
    logo,
    caret,
    folder,
    save,
    exportFile,
    settings,
    play,
    pause,
    stop,
    record,
    rewind,
    loop,
    add,
    autoLine,
    piano,
    mixer,
    minus,
    speaker,
    metronome,
    plug,
    power,
    trash,
    wave,
    arrow,
    headphones,
    arrange,
    expand,
    collapse,
    artwork,
    importFile
};
inline void icon(Graphics &g, Icon kind, Rectangle<float> bounds, Colour colour)
{
    Path p;
    bool fill = false;
    auto lineTo = [&](float x, float y, float x2, float y2)
    {
        p.startNewSubPath(x, y);
        p.lineTo(x2, y2);
    };
    auto box = [&](float x, float y, float w, float h) { p.addRoundedRectangle(x, y, w, h, 1.4f); };
    switch (kind)
    {
    case Icon::logo:
        p.startNewSubPath(1, 14);
        p.lineTo(5.5f, 5);
        p.quadraticTo(6.1f, 4.1f, 6.5f, 5.3f);
        p.lineTo(9.3f, 15.1f);
        p.quadraticTo(9.7f, 16.3f, 10.2f, 15.2f);
        p.lineTo(15.0f, 5.3f);
        p.quadraticTo(15.6f, 4.1f, 16.f, 5.3f);
        p.lineTo(19.1f, 15.3f);
        break;
    case Icon::arrange:
        box(2, 3, 9, 3);
        box(5, 9, 13, 3);
        box(2, 15, 8, 2);
        fill = true;
        break;
    case Icon::expand:
        p.startNewSubPath(3, 9);
        p.lineTo(3, 3);
        p.lineTo(9, 3);
        p.startNewSubPath(17, 11);
        p.lineTo(17, 17);
        p.lineTo(11, 17);
        lineTo(3, 3, 9, 9);
        lineTo(11, 11, 17, 17);
        break;
    case Icon::collapse:
        p.startNewSubPath(4, 7);
        p.lineTo(10, 13);
        p.lineTo(16, 7);
        break;
    case Icon::artwork:
        box(2, 2, 16, 16);
        p.startNewSubPath(3, 15);
        p.lineTo(8, 9);
        p.lineTo(12, 13);
        p.lineTo(15, 10);
        p.lineTo(17, 13);
        break;
    case Icon::importFile:
        p.startNewSubPath(3, 13);
        p.lineTo(3, 17);
        p.lineTo(17, 17);
        p.lineTo(17, 13);
        lineTo(10, 2, 10, 12);
        p.startNewSubPath(6, 8);
        p.lineTo(10, 12);
        p.lineTo(14, 8);
        break;
    case Icon::caret:
        p.startNewSubPath(5, 8);
        p.lineTo(10, 13);
        p.lineTo(15, 8);
        break;
    case Icon::folder:
        p.startNewSubPath(2, 5);
        p.lineTo(8, 5);
        p.lineTo(10, 7);
        p.lineTo(18, 7);
        p.lineTo(18, 16);
        p.lineTo(2, 16);
        p.closeSubPath();
        break;
    case Icon::save:
        box(3, 2, 14, 16);
        box(6, 3, 7, 5);
        box(6, 12, 8, 6);
        break;
    case Icon::exportFile:
        lineTo(10, 13, 10, 2);
        p.startNewSubPath(6, 6);
        p.lineTo(10, 2);
        p.lineTo(14, 6);
        p.startNewSubPath(3, 12);
        p.lineTo(3, 17);
        p.lineTo(17, 17);
        p.lineTo(17, 12);
        break;
    case Icon::settings:
        for (int i = 0; i < 3; ++i)
        {
            float y = 4.f + i * 6;
            float x = i % 2 ? 13 : 7;
            lineTo(2, y, x - 2, y);
            lineTo(x + 2, y, 18, y);
            p.addEllipse(x - 2, y - 2, 4, 4);
        }
        break;
    case Icon::play:
        p.addTriangle(5, 2, 18, 10, 5, 18);
        fill = true;
        break;
    case Icon::pause:
        box(4, 3, 4, 14);
        box(12, 3, 4, 14);
        fill = true;
        break;
    case Icon::stop:
        box(4, 4, 12, 12);
        fill = true;
        break;
    case Icon::record:
        p.addEllipse(3, 3, 14, 14);
        fill = true;
        break;
    case Icon::rewind:
        lineTo(3, 4, 3, 16);
        p.addTriangle(15, 4, 6, 10, 15, 16);
        break;
    case Icon::loop:
        p.startNewSubPath(3, 9);
        p.lineTo(3, 6);
        p.lineTo(16, 6);
        p.lineTo(13, 3);
        p.startNewSubPath(17, 11);
        p.lineTo(17, 15);
        p.lineTo(4, 15);
        p.lineTo(7, 18);
        break;
    case Icon::add:
        lineTo(10, 4, 10, 16);
        lineTo(4, 10, 16, 10);
        break;
    case Icon::minus:
        lineTo(4, 10, 16, 10);
        break;
    case Icon::autoLine:
        lineTo(3, 14, 9, 7);
        lineTo(9, 7, 17, 11);
        for (auto q : {juce::Point<float>(3, 14), juce::Point<float>(9, 7), juce::Point<float>(17, 11)})
            p.addEllipse(q.x - 1.3f, q.y - 1.3f, 2.6f, 2.6f);
        break;
    case Icon::piano:
        box(2, 4, 16, 12);
        lineTo(7, 4, 7, 16);
        lineTo(12, 4, 12, 16);
        break;
    case Icon::mixer:
        for (int i = 0; i < 3; ++i)
        {
            float x = 4 + i * 6;
            lineTo(x, 2, x, 18);
            box(x - 2, 5 + i * 2, 4, 3);
        }
        break;
    case Icon::headphones:
        p.startNewSubPath(3,12);p.lineTo(3,10);p.cubicTo(3,0,17,0,17,10);p.lineTo(17,12);
        box(2.7f,10.5f,3.8f,6.1f);box(13.5f,10.5f,3.8f,6.1f);break;
    case Icon::speaker:
        p.startNewSubPath(3, 8);
        p.lineTo(7, 8);
        p.lineTo(12, 4);
        p.lineTo(12, 16);
        p.lineTo(7, 12);
        p.lineTo(3, 12);
        p.closeSubPath();
        p.addArc(10, 4, 8, 12, 0.6f, 2.55f, true);
        break;
    case Icon::metronome:
        p.startNewSubPath(4, 17);
        p.lineTo(7, 3);
        p.lineTo(11, 3);
        p.lineTo(15, 17);
        p.closeSubPath();
        lineTo(9, 13, 16, 5);
        break;
    case Icon::plug:
        box(4, 6, 12, 9);
        lineTo(7, 2, 7, 6);
        lineTo(13, 2, 13, 6);
        lineTo(10, 15, 10, 19);
        break;
    case Icon::power:
        p.addCentredArc(10, 10, 7, 7, 0, .63f, 5.65f, true);
        lineTo(10, 2, 10, 10);
        break;
    case Icon::trash:
        box(5, 6, 10, 11);
        lineTo(3, 5, 17, 5);
        lineTo(8, 2, 12, 2);
        break;
    case Icon::wave:
        for (int i = 0; i < 6; ++i)
        {
            float x = 2 + 3 * i, h = (i % 3 == 0 ? 3.f : i % 3 == 1 ? 6.f : 4.f);
            lineTo(x, 10 - h, x, 10 + h);
        }
        break;
    case Icon::arrow:
        lineTo(4, 10, 16, 10);
        p.startNewSubPath(11, 5);
        p.lineTo(16, 10);
        p.lineTo(11, 15);
        break;
    default:
        return;
    }
    auto transform = AffineTransform::scale(bounds.getWidth() / 20.f, bounds.getHeight() / 20.f)
                         .translated(bounds.getX(), bounds.getY());
    g.setColour(colour);
    if (fill)
        g.fillPath(p, transform);
    else
        g.strokePath(
            p,
            PathStrokeType(kind == Icon::logo ? 2.5f : 1.6f, PathStrokeType::curved, PathStrokeType::rounded),
            transform);
}
// Place the glyph and its caption as a single centred group. Both the layout
// and the painter measure the exact bundled font used to draw the caption.
struct ButtonContent
{
    Rectangle<int> glyph, caption;
};
inline int buttonCaptionWidth(const String& caption, const Font& face)
{
    return roundToInt(std::ceil(GlyphArrangement::getStringWidth(face, caption)));
}
inline ButtonContent iconCaptionLayout(Rectangle<int> bounds, int captionWidth,
                                        int glyphSize = 15, int gap = 6, int padding = 9)
{
    auto available = bounds.reduced(jmin(padding, bounds.getWidth() / 2), 0);
    auto group = available.withSizeKeepingCentre(jmin(available.getWidth(), glyphSize + gap + captionWidth),
                                                 available.getHeight());
    const auto iconBox = group.removeFromLeft(glyphSize);
    group.removeFromLeft(gap);
    return {iconBox.withSizeKeepingCentre(iconBox.getWidth(), jmin(iconBox.getHeight(), glyphSize)), group};
}
class Button final : public juce::Button
{
  public:
    Button(String caption, Icon glyph = Icon::none) : juce::Button(caption), glyph(glyph)
    {
        setMouseCursor(MouseCursor::PointingHandCursor);
    }
    std::function<void()> onContext;
    void mouseDown(const MouseEvent& event) override
    {
        contextClick = isEnabled() && event.mods.isPopupMenu() && bool(onContext);
        if (contextClick) { onContext(); return; }
        juce::Button::mouseDown(event);
    }
    void mouseUp(const MouseEvent& event) override
    {
        if (contextClick) { contextClick=false; return; }
        juce::Button::mouseUp(event);
    }
    Icon glyph;
    bool primary = false, active = false, bare = false, tab = false, circle = false;
  private:
    bool contextClick=false;
  public:
    Colour ink = ui::text;
    int preferredWidth() const
    {
        const auto width = buttonCaptionWidth(getButtonText(), font(14.3f, true));
        return (glyph == Icon::none ? 18 : 39) + width;
    }
    void paintButton(Graphics &g, bool hover, bool down) override
    {
        auto b = getLocalBounds().toFloat().reduced(.6f);
        const bool hasText = getButtonText().isNotEmpty();
        const float radius = circle ? b.getHeight() * .5f : tab ? 6.f : 7.f;
        auto base = primary ? accent : active ? Colour(0xff3b384e) : raised;
        if (down)
            base = base.darker(.13f);
        else if (hover)
            base = base.brighter(.10f);
        if (!bare || hover || active || primary)
        {
            if (primary)
            {
                ColourGradient surface(base.brighter(.07f), b.getX(), b.getY(), base.darker(.07f),
                                       b.getRight(), b.getBottom(), false);
                g.setGradientFill(surface);
            }
            else
                g.setColour(base);
            g.fillRoundedRectangle(b, radius);
            if (!bare && !tab && !primary)
            {
                g.setColour(line.brighter(.11f));
                g.drawRoundedRectangle(b, radius, 1);
            }
            if (primary || active)
            {
                g.setColour(Colours::white.withAlpha(.10f));
                g.drawRoundedRectangle(b, radius, 1);
            }
        }
        Colour fg = primary ? Colour(0xff17132c) : active ? Colour(0xffe0dbff) : ink;
        if (!isEnabled())
            fg = quiet.withAlpha(.49f);
        if (hasText && glyph != Icon::none)
        {
            const auto width = buttonCaptionWidth(getButtonText(), font(14.3f, true));
            const auto content = iconCaptionLayout(getLocalBounds(), width);
            icon(g, glyph, content.glyph.toFloat(), fg);
            label(g, getButtonText(), content.caption, 14.3f, fg, true, Justification::centred);
        }
        else if (hasText)
            label(g, getButtonText(), getLocalBounds().reduced(3, 0), 14.3f, fg, true, Justification::centred);
        else if (glyph != Icon::none)
        {
            const float size = primary ? 18.f : 16.f;
            icon(g, glyph, b.withSizeKeepingCentre(size, size), fg);
        }
        if (hasKeyboardFocus(false))
        {
            g.setColour(accent);
            g.drawRoundedRectangle(b.reduced(1.5f), radius, 1.2f);
        }
    }
};
class Theme final : public LookAndFeel_V4
{
  public:
    Theme()
    {
        setDefaultSansSerifTypeface(brand::regularFace());
        setColour(ResizableWindow::backgroundColourId, bg);
        setColour(PopupMenu::backgroundColourId, panel);
        setColour(PopupMenu::textColourId, text);
        setColour(PopupMenu::highlightedBackgroundColourId, raised.brighter(.12f));
        setColour(PopupMenu::highlightedTextColourId, accent);
        setColour(PopupMenu::headerTextColourId, quiet);
        setColour(AlertWindow::backgroundColourId, panel);
        setColour(AlertWindow::textColourId, text);
        setColour(TextEditor::backgroundColourId, bg);
        setColour(TextEditor::textColourId, text);
        setColour(TextButton::buttonColourId, raised);
        setColour(TextButton::textColourOffId, text);
        setColour(ComboBox::backgroundColourId, raised);
        setColour(Slider::thumbColourId, accent);
        setColour(Slider::trackColourId, accent);
        setColour(ScrollBar::thumbColourId, line.brighter(.25f));
    }
};
} // namespace studio::ui
