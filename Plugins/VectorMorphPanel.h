#pragma once
#include "../Source/UI/BrandFonts.h"
#include "VectorSynth.h"

namespace studio::vectorui
{
namespace morphLook
{
inline const juce::Colour background(0xff171d28), frame(0xff374152), text(0xffeff4fa), muted(0xffa8b6c9);
inline const std::array<juce::Colour, 4> pigment{juce::Colour(0xff50ddbf), juce::Colour(0xffffad80),
                                                 juce::Colour(0xff7fb8ff), juce::Colour(0xffc7a0ff)};
inline juce::String letter(int i)
{
    return juce::String::charToString(juce::juce_wchar('A' + i));
}
inline void label(juce::Graphics &g, const juce::String &s, juce::Rectangle<int> r, const juce::Font &font,
                  juce::Colour colour, juce::Justification justify = juce::Justification::centredLeft)
{
    g.setColour(colour);
    g.setFont(font);
    g.drawFittedText(s, r, justify, 1, .91f);
}
inline void commit(juce::RangedAudioParameter &p, float normal)
{
    normal = juce::jlimit(0.f, 1.f, normal);
    if (std::abs(p.getValue() - normal) < .000001f)
        return;
    p.beginChangeGesture();
    p.setValueNotifyingHost(normal);
    p.endChangeGesture();
}
} // namespace morphLook
class MorphPad final : public juce::Component, public juce::SettableTooltipClient
{
  public:
    explicit MorphPad(VectorSynth &synth)
        : instrument(synth), x(*synth.state.getParameter("morphX")), y(*synth.state.getParameter("morphY"))
    {
        setTitle("Timbre morph XY pad");
        setDescription("Horizontal X and vertical Y host automation. Arrow keys move one percent. Shift "
                       "moves one tenth of a percent.");
        setTooltip(
            "Drag to morph. Shift-drag for precision. Use the arrow keys for 1% steps or Shift for 0.1%.");
        setWantsKeyboardFocus(true);
        setMouseCursor(juce::MouseCursor::CrosshairCursor);
    }
    ~MorphPad() override
    {
        end();
    }
    void go(int c)
    {
        end();
        morphLook::commit(x, (c & 1) ? 1.f : 0.f);
        morphLook::commit(y, (c & 2) ? 1.f : 0.f);
        repaint();
    }
    void end()
    {
        if (!dragging)
            return;
        dragging = false;
        y.endChangeGesture();
        x.endChangeGesture();
    }
    void focusLost(FocusChangeType) override
    {
        end();
        repaint();
    }
    void focusGained(FocusChangeType) override
    {
        repaint();
    }
    void visibilityChanged() override
    {
        if (!isShowing())
            end();
    }
    bool keyPressed(const juce::KeyPress &key) override
    {
        const float n = key.getModifiers().isShiftDown() ? .001f : .01f;
        const auto code = key.getKeyCode();
        if (code == juce::KeyPress::leftKey || code == juce::KeyPress::rightKey)
            morphLook::commit(x, x.getValue() + (code == juce::KeyPress::leftKey ? -n : n));
        else if (code == juce::KeyPress::upKey || code == juce::KeyPress::downKey)
            morphLook::commit(y, y.getValue() + (code == juce::KeyPress::downKey ? -n : n));
        else
            return false;
        repaint();
        return true;
    }
    void mouseDown(const juce::MouseEvent &e) override
    {
        if (!e.mods.isLeftButtonDown())
            return;
        if (isShowing())
            grabKeyboardFocus();
        end();
        dragging = true;
        origin = e.position;
        old = {x.getValue(), y.getValue()};
        x.beginChangeGesture();
        y.beginChangeGesture();
        move(e);
    }
    void mouseDrag(const juce::MouseEvent &e) override
    {
        if (dragging)
            move(e);
    }
    void mouseUp(const juce::MouseEvent &) override
    {
        end();
    }
    void paint(juce::Graphics &g) override
    {
        using namespace juce;
        using namespace morphLook;
        const auto box = getLocalBounds().toFloat().reduced(.5f), field = area();
        const float px = x.getValue(), py = y.getValue();
        unsigned mask = 0;
        for (int c = 0; c < 4; ++c)
            if (instrument.hasMorphCorner(c))
                mask |= 1u << c;
        if (fieldImage.isNull() || mask != lastMask)
        {
            lastMask = mask;
            fieldImage = Image(Image::RGB, 128, 80, false);
            Image::BitmapData bmp(fieldImage, Image::BitmapData::writeOnly);
            for (int j = 0; j < bmp.height; ++j)
                for (int i = 0; i < bmp.width; ++i)
                {
                    const float u = i / float(bmp.width - 1), v = 1.f - j / float(bmp.height - 1);
                    const std::array<float, 4> w{(1 - u) * (1 - v), u * (1 - v), (1 - u) * v, u * v};
                    float r = 16, gain = 23, b = 31;
                    for (int c = 0; c < 4; ++c)
                    {
                        const float amount = w[size_t(c)] * w[size_t(c)] * (mask & (1u << c) ? .53f : .17f);
                        const auto col = pigment[size_t(c)];
                        r += amount * col.getRed();
                        gain += amount * col.getGreen();
                        b += amount * col.getBlue();
                    }
                    bmp.setPixelColour(i, j, Colour::fromRGB(uint8(r), uint8(gain), uint8(b)));
                }
        }
        g.setColour(Colour(0xff101722));
        g.fillRoundedRectangle(box, 7.f);
        {
            Graphics::ScopedSaveState scoped(g);
            Path clip;
            clip.addRoundedRectangle(box.reduced(1.f), 6.f);
            g.reduceClipRegion(clip);
            g.drawImage(fieldImage, box, RectanglePlacement::stretchToFit);
        }
        g.setColour(hasKeyboardFocus(false) ? text.withAlpha(.8f) : frame);
        g.drawRoundedRectangle(box, 7.f, hasKeyboardFocus(false) ? 1.7f : 1.f);
        for (int i = 0; i <= 4; ++i)
        {
            g.setColour(text.withAlpha(i == 2 ? .17f : .09f));
            float fx = field.getX() + i * field.getWidth() / 4.f,
                  fy = field.getY() + i * field.getHeight() / 4.f;
            g.drawLine(fx, field.getY(), fx, field.getBottom());
            g.drawLine(field.getX(), fy, field.getRight(), fy);
        }
        for (int c = 0; c < 4; ++c)
        {
            Point<float> pos{(c & 1) ? field.getRight() : field.getX(),
                             (c & 2) ? field.getY() : field.getBottom()};
            g.setColour(pigment[size_t(c)]);
            if (mask & (1u << c))
                g.fillEllipse(Rectangle<float>(7, 7).withCentre(pos));
            else
                g.drawEllipse(Rectangle<float>(7, 7).withCentre(pos), 1.4f);
            const int width = roundToInt(field.getWidth() * .40f);
            auto badge = Rectangle<int>((c & 1) ? roundToInt(pos.x) - width - 9 : roundToInt(pos.x) + 9,
                                        roundToInt(pos.y) + (c & 2 ? 2 : -21), width, 21);
            auto tag = letter(c);
            const auto scene = instrument.morphCornerName(c);
            if (scene.isNotEmpty())
                tag += "  " + scene;
            label(g, tag, badge, brand::font(13.f, true), pigment[size_t(c)],
                  (c & 1) ? Justification::centredRight : Justification::centredLeft);
        }
        const Point<float> point{field.getX() + px * field.getWidth(),
                                 field.getBottom() - py * field.getHeight()};
        g.setColour(text.withAlpha(.2f));
        g.drawLine(field.getX(), point.y, field.getRight(), point.y);
        g.drawLine(point.x, field.getY(), point.x, field.getBottom());
        g.setColour(Colours::black.withAlpha(.35f));
        g.fillEllipse(Rectangle<float>(23, 23).withCentre(point));
        g.setColour(text);
        g.drawEllipse(Rectangle<float>(19, 19).withCentre(point), 2.f);
        g.fillEllipse(Rectangle<float>(7, 7).withCentre(point));
    }

  private:
    juce::Rectangle<float> area() const
    {
        return getLocalBounds().toFloat().reduced(17.f, 16.f);
    }
    void move(const juce::MouseEvent &e)
    {
        auto box = area();
        const bool fine = e.mods.isShiftDown();
        const float a = fine ? old.x + (e.position.x - origin.x) / box.getWidth() * .1f
                             : (e.position.x - box.getX()) / box.getWidth();
        const float b = fine ? old.y - (e.position.y - origin.y) / box.getHeight() * .1f
                             : (box.getBottom() - e.position.y) / box.getHeight();
        x.setValueNotifyingHost(juce::jlimit(0.f, 1.f, a));
        y.setValueNotifyingHost(juce::jlimit(0.f, 1.f, b));
        repaint();
    }
    VectorSynth &instrument;
    juce::RangedAudioParameter &x, &y;
    juce::Image fieldImage;
    unsigned lastMask = 0;
    bool dragging = false;
    juce::Point<float> origin, old;
};
class CornerButton final : public juce::Button
{
  public:
    CornerButton(VectorSynth &p, int index)
        : Button("Select morph corner " + morphLook::letter(index)), synth(p), corner(index)
    {
        setTitle(getName());
        setTooltip("Select corner " + morphLook::letter(index) +
                   " for capture or editing. Selection keeps the current XY position.");
        setWantsKeyboardFocus(true);
        setMouseCursor(juce::MouseCursor::PointingHandCursor);
    }
    void paintButton(juce::Graphics &g, bool hover, bool down) override
    {
        using namespace juce;
        using namespace morphLook;
        const auto col = pigment[size_t(corner)];
        auto r = getLocalBounds().toFloat().reduced(.6f);
        const bool selected = getToggleState();
        g.setColour(selected        ? Colour(0xff222b37).interpolatedWith(col, .12f)
                    : down || hover ? Colour(0xff293343)
                                    : Colour(0xff202734));
        g.fillRoundedRectangle(r, 5);
        g.setColour(selected || hasKeyboardFocus(false) ? col : frame);
        g.drawRoundedRectangle(r, 5, selected ? 1.5f : 1.f);
        const auto badge = getLocalBounds().reduced(9, 7).removeFromLeft(28);
        g.setColour(col.withAlpha(selected ? .22f : .12f));
        g.fillRoundedRectangle(badge.toFloat(), 4);
        label(g, letter(corner), badge, brand::font(15.f, true), col, Justification::centred);
        auto name = synth.morphCornerName(corner);
        if (name.isEmpty())
            name = synth.hasMorphCorner(corner) ? "Stored tone" : "Live knobs";
        label(g, name, getLocalBounds().withTrimmedLeft(45).withTrimmedRight(7), brand::font(15.f, true),
              morphLook::text);
    }

  private:
    VectorSynth &synth;
    int corner;
};

class VectorMorphPanel final : public juce::Component, private juce::Timer
{
  public:
    explicit VectorMorphPanel(VectorSynth &p)
        : synth(p), pad(p), amount(*p.state.getParameter("morphMix")), axisX(*p.state.getParameter("morphX")),
          axisY(*p.state.getParameter("morphY"))
    {
        using namespace juce;
        setTitle("Timbre Atlas");
        addAndMakeVisible(pad);
        for (int i = 0; i < 4; ++i)
        {
            auto &b = corners[size_t(i)];
            b = std::make_unique<CornerButton>(p, i);
            b->onClick = [this, i] { choose(i); };
            addAndMakeVisible(*b);
        }
        auto setup = [&](TextButton &b, const String &title, const String &tip)
        {
            b.setTitle(title);
            b.setTooltip(tip);
            b.setWantsKeyboardFocus(true);
            b.setMouseCursor(MouseCursor::PointingHandCursor);
            addAndMakeVisible(b);
        };
        setup(go, "Go to morph corner",
              "Move both axes to the selected corner at full amount. Play a note to hear it.");
        setup(load, "Load morph corner into knobs",
              "Load this stored timbre into the synth's base controls, set amount to zero and open its tone "
              "controls.");
        setup(store, "Capture base knobs into corner",
              "Store the base levels, detune, stereo width, filters, envelopes, LFO depth and delay in this "
              "corner.");
        setup(clear, "Clear morph corner", "Clear this corner so it follows the live base knobs.");
        go.onClick = [this]
        {
            pending = Action::none;
            pad.go(selected);
            morphLook::commit(amount, 1.f);
            message = "Playing position set to corner " + morphLook::letter(selected) + ".";
            refresh();
        };
        load.onClick = [this] { act(Action::load); };
        store.onClick = [this] { act(Action::store); };
        clear.onClick = [this] { act(Action::clear); };
        name.setEditable(true, true, false);
        name.setTitle("Morph corner name");
        name.setTooltip("Click to rename this stored corner.");
        name.setFont(brand::font(14.5f, true));
        name.setColour(Label::textColourId, morphLook::text);
        name.setColour(Label::backgroundColourId, Colour(0xff101621));
        name.setColour(Label::outlineColourId, morphLook::frame);
        name.onTextChange = [this]
        {
            if (!syncing)
            {
                synth.nameMorphCorner(selected, name.getText());
                refresh();
            }
        };
        addAndMakeVisible(name);
        auto number = [&](Label &field, RangedAudioParameter &param, const String &title)
        {
            field.setTitle(title);
            field.setTooltip("Enter a percentage from 0 to 100.");
            field.setEditable(true, true, false);
            field.setJustificationType(Justification::centred);
            field.setFont(brand::mono(13.f));
            field.setColour(Label::textColourId, morphLook::text);
            field.setColour(Label::backgroundColourId, Colour(0xff101621));
            field.setColour(Label::outlineColourId, morphLook::frame);
            field.onTextChange = [this, &field, &param]
            {
                if (syncing)
                    return;
                auto str = field.getText().trim().trimCharactersAtEnd("%").trim();
                const auto digits =
                    (str.startsWithChar('+') || str.startsWithChar('-')) ? str.substring(1) : str;
                if (digits.containsOnly("0123456789.") && digits.containsAnyOf("0123456789") &&
                    digits.indexOfChar('.') == digits.lastIndexOfChar('.'))
                    morphLook::commit(param, float(str.getDoubleValue() * .01));
                refresh();
            };
            addAndMakeVisible(field);
        };
        number(xField, axisX, "Morph X percent");
        number(yField, axisY, "Morph Y percent");
        mix.setTitle("Morph amount");
        mix.setTooltip("Blend between live base knobs at zero and the four-corner field at 100%.");
        mix.setSliderStyle(Slider::LinearHorizontal);
        mix.setTextBoxStyle(Slider::TextBoxRight, false, 57, 23);
        mix.setColour(Slider::thumbColourId, morphLook::pigment[3]);
        mix.setColour(Slider::trackColourId, morphLook::pigment[3]);
        mix.setColour(Slider::textBoxTextColourId, morphLook::text);
        mix.setColour(Slider::textBoxBackgroundColourId, Colour(0xff101621));
        mix.setColour(Slider::textBoxOutlineColourId, morphLook::frame);
        addAndMakeVisible(mix);
        mixLink =
            std::make_unique<AudioProcessorValueTreeState::SliderAttachment>(synth.state, "morphMix", mix);
        mix.setTextValueSuffix("%");
        choose(0);
    }
    std::function<void()> onEditKnobs;
    bool editingCorner() const noexcept
    {
        return editing >= 0 && program == synth.getCurrentProgram() && comparisonSlot == synth.activeComparisonSlot();
    }
    juce::String editingLetter() const
    {
        return morphLook::letter(editing);
    }
    void visibilityChanged() override
    {
        if (isVisible())
        {
            refresh();
            startTimerHz(20);
        }
        else
        {
            stopTimer();
            pad.end();
            pending = Action::none;
        }
    }
    void resized() override
    {
        int split = leftWidth();
        auto r = getLocalBounds().withTrimmedLeft(split + 15).reduced(12, 0);
        const int first = r.getX(), w = r.getWidth(), half = (w - 6) / 2;
        pad.setBounds(14, 42, split - 19, 245);
        xField.setBounds(32, 298, 62, 24);
        yField.setBounds(123, 298, 62, 24);
        mix.setBounds(258, 298, split - 263, 24);
        for (int i = 0; i < 4; ++i)
            corners[size_t(i)]->setBounds(first + (i & 1) * (half + 6), 42 + (i < 2 ? 48 : 0), half, 42);
        name.setBounds(first + 52, 149, w - 52, 28);
        go.setBounds(first, 215, half, 30);
        load.setBounds(first + half + 6, 215, half, 30);
        store.setBounds(first, 253, half, 30);
        clear.setBounds(first + half + 6, 253, half, 30);
    }
    void paint(juce::Graphics &g) override
    {
        using namespace juce;
        using namespace morphLook;
        const int split = leftWidth(), r = split + 27;
        auto box = getLocalBounds().toFloat().reduced(.5f);
        g.setColour(background);
        g.fillRoundedRectangle(box, 7);
        g.setColour(frame);
        g.drawRoundedRectangle(box, 7, 1);
        g.drawVerticalLine(split + 7, 12.f, float(getHeight() - 12));
        label(g, "Timbre morph", {14, 4, split - 30, 36}, brand::font(22.f, true), text);
        label(g, "Corners", {r, 4, getWidth() - r - 16, 36}, brand::font(20.f, true), text);
        label(g, "X", {15, 297, 15, 26}, brand::mono(13.5f), muted);
        label(g, "Y", {106, 297, 15, 26}, brand::mono(13.5f), muted);
        label(g, "Amount", {198, 297, 61, 26}, brand::font(14.f, true), muted);
        label(g, "Name", {r, 149, 51, 28}, brand::font(14.f, true), muted);
        label(g,
              synth.hasMorphCorner(selected)
                  ? String("Stored filters   ") + synth.morphCornerSummary(selected)
                  : synth.morphCornerSummary(selected),
              {r, 181, getWidth() - r - 12, 23}, brand::mono(13.f), muted);
        const int col = (split - 28) / 3;
        const std::array<String, 3> captions{"Blended filter A", "Blended filter B", "Blended delay mix"};
        const std::array<String, 3> ids{"cutoff", "layerBCutoff", "delayMix"};
        for (int i = 0; i < 3; ++i)
        {
            auto val = synth.morphedValue(ids[size_t(i)]);
            auto unit = i == 2        ? String(val, 1) + "%"
                        : val >= 1000 ? String(val * .001f, 2) + " kHz"
                                      : String(val, 0) + " Hz";
            const int left = 15 + i * col;
            if (i)
            {
                g.setColour(frame);
                g.drawVerticalLine(left - 9, 337, 376);
            }
            label(g, captions[size_t(i)], {left, 335, col - 14, 17}, brand::font(12.5f, true), muted);
            label(g, unit, {left, 351, col - 14, 27}, brand::mono(18.5f), text);
        }
        g.setColour(frame);
        g.drawHorizontalLine(296, float(r), float(getWidth() - 12));
        auto status = message;
        if (status.isEmpty() && synth.hasMorphCorner(selected) && amount.getValue() == 0.f)
            status = "Raise Amount to hear the blend or choose Go to " + letter(selected) + ".";
        if (status.isEmpty())
            status = synth.hasMorphCorner(selected)
                         ? "Load a corner to edit its base knobs. Capture to save the edited timbre."
                         : "This corner follows the live knobs. Capture a timbre to make it independent.";
        g.setFont(brand::font(14.f));
        g.setColour(pending != Action::none ? pigment[1] : muted);
        g.drawFittedText(status, {r, 305, getWidth() - r - 15, 62}, Justification::topLeft, 3);
    }
    void refresh()
    {
        using namespace juce;
        if (program != synth.getCurrentProgram() || comparisonSlot != synth.activeComparisonSlot())
        {
            program = synth.getCurrentProgram();
            comparisonSlot = synth.activeComparisonSlot();
            editing = -1;
            pending = Action::none;
            message.clear();
        }
        if (pending != Action::none && Time::getMillisecondCounterHiRes() > expires)
        {
            pending = Action::none;
            message.clear();
        }
        const ScopedValueSetter<bool> lock(syncing, true);
        const bool has = synth.hasMorphCorner(selected);
        for (int i = 0; i < 4; ++i)
        {
            corners[size_t(i)]->setToggleState(i == selected, dontSendNotification);
            corners[size_t(i)]->repaint();
        }
        auto update = [](Label &l, const String &value)
        {
            if (!l.isBeingEdited() && l.getText() != value)
                l.setText(value, dontSendNotification);
        };
        update(xField, String(axisX.getValue() * 100.f, 2) + "%");
        update(yField, String(axisY.getValue() * 100.f, 2) + "%");
        update(name, has ? synth.morphCornerName(selected) : String("Live knobs"));
        name.setEnabled(has);
        const auto c = morphLook::letter(selected);
        go.setButtonText("Go to " + c);
        load.setButtonText(pending == Action::load ? "Confirm load" : "Load to knobs");
        store.setButtonText(pending == Action::store ? "Replace " + c : "Capture knobs");
        clear.setButtonText(pending == Action::clear ? "Confirm clear" : "Clear " + c);
        load.setEnabled(has);
        clear.setEnabled(has);
        pad.repaint();
        repaint();
    }

  private:
    enum class Action
    {
        none,
        load,
        store,
        clear
    };
    int leftWidth() const
    {
        return int(getWidth() * .57);
    }
    void timerCallback() override
    {
        refresh();
    }
    void choose(int i)
    {
        selected = i;
        pending = Action::none;
        message = editing == i ? "Editing " + morphLook::letter(i) +
                                     " with the base knobs. Capture to store your changes."
                               : juce::String{};
        refresh();
    }
    void act(Action action)
    {
        const auto c = morphLook::letter(selected);
        const bool stored = synth.hasMorphCorner(selected);
        if ((action == Action::clear || action == Action::load) && !stored)
            return;
        if (stored && (pending != action || juce::Time::getMillisecondCounterHiRes() > expires))
        {
            pending = action;
            expires = juce::Time::getMillisecondCounterHiRes() + 5500.;
            message = action == Action::load ? "Load " + c + " into the base knobs and listen at 0% amount?"
                      : action == Action::clear ? "Clear " + c + "? It will follow the live base knobs."
                                                : "Replace " + c + " with the current base knobs?";
            refresh();
            return;
        }
        pending = Action::none;
        if (action == Action::store)
        {
            synth.captureMorphCorner(selected);
            message = "Captured base timbre in " + c + ".";
            editing = -1;
        }
        if (action == Action::clear)
        {
            synth.clearMorphCorner(selected);
            message = "Corner " + c + " now follows the live knobs.";
            if (editing == selected)
                editing = -1;
        }
        if (action == Action::load && synth.recallMorphCorner(selected))
        {
            morphLook::commit(amount, 0.f);
            editing = selected;
            message = "Editing " + c + ". Return here and capture the new timbre.";
            refresh();
            if (onEditKnobs)
                onEditKnobs();
            return;
        }
        refresh();
    }
    VectorSynth &synth;
    MorphPad pad;
    juce::RangedAudioParameter &amount, &axisX, &axisY;
    std::array<std::unique_ptr<CornerButton>, 4> corners;
    juce::TextButton go, load, store, clear;
    juce::Label name, xField, yField;
    juce::Slider mix;
    std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment> mixLink;
    int selected = 0, editing = -1, program = -1, comparisonSlot = -1;
    bool syncing = false;
    Action pending = Action::none;
    double expires = 0.;
    juce::String message;
};
} // namespace studio::vectorui
