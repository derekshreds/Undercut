#pragma once
#include "../Model/Timeline.h"
#include "Theme.h"

namespace studio
{
class TransportClock final : public juce::Button
{
  public:
    TransportClock() : juce::Button("Position display")
    {
        setMouseCursor(juce::MouseCursor::PointingHandCursor);
        update(0, 120, false);
    }
    void update(double beat, double tempo, bool useTime)
    {
        update(beat,ConductorMap(tempo),useTime);
    }
    void update(double beat,const ConductorMap& map,bool useTime)
    {
        const auto newText = useTime ? timeline::elapsed(beat,map) : timeline::musical(std::round(beat*960.)/960.,map);
        if (text == newText && time == useTime)
            return;
        text = newText;setDescription(newText);
        time = useTime;
        setTitle(time ? "Position in elapsed time" : "Position in bars and beats");
        setTooltip(time ? "Click to display bars and beats" : "Click to display elapsed time");
        repaint();
    }
    void paintButton(juce::Graphics &g, bool hover, bool down) override
    {
        auto area = getLocalBounds();
        if (hover || down)
        {
            g.setColour(ui::raised);
            g.fillRoundedRectangle(area.toFloat(), 5);
        }
        area = area.reduced(3, 0);
        auto caption = area.removeFromTop(19);
        ui::eyebrow(g, time ? "Elapsed time" : "Bar / beat", caption);
        ui::icon(g, ui::Icon::caret,
                 juce::Rectangle<float>(10, 10).withCentre(
                     {caption.getX() + (time ? 74.f : 66.f), (float)caption.getCentreY()}),
                 ui::quiet);
        g.setColour(ui::text);
        g.setFont(brand::mono(time ? (text.length() > 9 ? 17.5f : 21.5f) : 24.f));
        g.drawFittedText(text, area, juce::Justification::centredLeft, 1, .92f);
    }

  private:
    juce::String text;
    bool time = false;
};
} // namespace studio
