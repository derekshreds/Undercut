#pragma once

#include "../Engine/LoudnessMeter.h"
#include "BrandFonts.h"
#include <juce_gui_basics/juce_gui_basics.h>
#include <cmath>

namespace studio
{
class LoudnessPanel final : public juce::Component, public juce::TooltipClient
{
public:
    std::function<void()> onReset;

    LoudnessPanel()
    {
        setTitle("Master loudness");
        reset.setButtonText("Reset");
        reset.setTitle("Reset program loudness");
        reset.setTooltip("Start a new loudness measurement");
        reset.setColour(juce::TextButton::buttonColourId, juce::Colour(0xff292d38));
        reset.setColour(juce::TextButton::textColourOffId, juce::Colour(0xffe5e4eb));
        reset.onClick = [this] { if (onReset) onReset(); setReading({}); };
        addAndMakeVisible(reset);
    }
    void setReading(const LoudnessMeter::Reading& next)
    {
        reading = next;
        const std::array<float, 4> values {next.momentary, next.shortTerm, next.integrated, next.loudnessRange};
        const bool preliminary = std::isfinite(next.loudnessRange) && next.seconds < 60.;
        bool changed = preliminary != provisional;
        provisional = preliminary;
        for (size_t i = 0; i < values.size(); ++i)
        {
            const auto v = std::isfinite(values[i]) ? juce::roundToInt(values[i] * 10.f) : noValue;
            changed = changed || numbers[i] != v; numbers[i] = v;
        }
        if (changed) repaint();
    }
    void resized() override { reset.setBounds(juce::jmax(0, getWidth() - 45), 1, 44, 20); }
    void paint(juce::Graphics& g) override
    {
        using namespace juce;
        const Colour paper(0xffeeedf4), label(0xffaeb5c2), line(0xff373c46);
        auto text = [&](String value, Rectangle<int> r, Font f, Colour c, Justification j)
        { g.setColour(c); g.setFont(f); g.drawText(value, r, j, true); };
        text("Loudness", {0,0,72,22}, brand::font(13.5f, true), paper, Justification::centredLeft);
        text("LUFS", {70,0,37,22}, brand::mono(10.4f), label, Justification::centredLeft);
        const auto area = getLocalBounds().withTrimmedTop(24);
        g.setColour(Colour(0xff171a21)); g.fillRoundedRectangle(area.toFloat(), 3.f);
        const bool narrow=area.getWidth()<260;
        const char* names[] {"Momentary", "Short-term", "Integrated", "LRA (LU)"};
        const char* compact[] {"M", "S", "I", "LRA (LU)"};
        for (int i = 0; i < 4; ++i)
        {
            const auto x = area.getX() + area.getWidth() * i / 4;
            Rectangle<int> cell(x, area.getY(), area.getX() + area.getWidth()*(i+1)/4 - x, area.getHeight());
            if (i) { g.setColour(line); g.drawVerticalLine(x, float(cell.getY()+4), float(cell.getBottom()-4)); }
            text(narrow ? compact[i] : names[i], cell.removeFromTop(16), brand::font(10.6f), label, Justification::centred);
            auto n = numbers[size_t(i)];
            auto display = n == noValue ? String::fromUTF8("—") : String(n * .1, 1);
            if (i == 3 && provisional) display = "~" + display;
            text(display, cell,
                 brand::mono(narrow ? 13.8f : 15.7f), i == 2 ? Colour(0xffc7c0ff) : paper, Justification::centred);
        }
    }
    juce::String getTooltip() override
    {
        if (getMouseXYRelative().y < 23) return "Stereo K-weighted master loudness, measured before the metronome.";
        const int column = juce::jlimit(0, 3, getMouseXYRelative().x * 4 / juce::jmax(1, getWidth()));
        if (column < 2)
        {
            juce::String info = column == 0 ? "Momentary loudness over the last 400 ms"
                                            : "Short-term loudness over the last 3 seconds";
            const auto maximum = column == 0 ? reading.maximumMomentary : reading.maximumShortTerm;
            if (std::isfinite(maximum)) info += ", maximum " + juce::String(maximum, 1) + " LUFS";
            return info;
        }
        if (column == 3)
        {
            if (!std::isfinite(reading.loudnessRange)) return "Loudness range requires a complete 3 s window above the gate.";
            juce::String info = provisional ? "Provisional loudness range (under 60 s)." : "Program loudness range.";
            return info + " Gated 10th/95th levels: " + juce::String(reading.rangeLow,1) + " / "
                  + juce::String(reading.rangeHigh,1) + " LUFS.";
        }
        auto info = "Gated program loudness over " + juce::String(reading.seconds, 1) + " s";
        if (std::isfinite(reading.relativeGate)) info += ", gate " + juce::String(reading.relativeGate, 1) + " LUFS";
        return info;
    }
private:
    static constexpr int noValue = std::numeric_limits<int>::min();
    LoudnessMeter::Reading reading;
    std::array<int, 4> numbers {noValue, noValue, noValue, noValue};
    bool provisional = false;
    juce::TextButton reset;
};
}
