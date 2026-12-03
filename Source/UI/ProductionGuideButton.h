#pragma once
#include "Theme.h"
namespace studio
{
class ProductionGuideButton final:public juce::Button
{
public:
    ProductionGuideButton():Button("Production notes")
    {
        setTitle("Open this song's production notes");
        setTooltip("Explore the arrangement, hear the layers and find the controls that shape this song.");
        setMouseCursor(juce::MouseCursor::PointingHandCursor);
        setWantsKeyboardFocus(true);
    }
    void paintButton(juce::Graphics& g,bool hover,bool down)override
    {
        if(!hover&&!down&&!hasKeyboardFocus(false))return;
        g.setColour(ui::mint.withAlpha(down?.86f:.60f));
        g.drawRoundedRectangle(getLocalBounds().toFloat().reduced(1.4f),8.f,1.4f);
    }
};
}
