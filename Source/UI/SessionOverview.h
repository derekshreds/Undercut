#pragma once

#include "../Model/Conductor.h"
#include "Theme.h"

namespace studio
{
// A full-song navigator remains available when the timeline is zoomed or the mixer is in focus.
class SessionOverview final : public juce::Component, public juce::SettableTooltipClient
{
  public:
    explicit SessionOverview(Session &source) : session(source),beats(ConductorMap(source).barStart(source.bars))
    {
        setName("Song overview");
        setTooltip("Song overview. Click or drag to seek anywhere in the arrangement.");
        setMouseCursor(juce::MouseCursor::PointingHandCursor);
    }
    std::function<void(double)> onSeek;
    void setLength(double value){if(value!=beats){beats=juce::jmax(.0001,value);repaint();}}
    void setPlayhead(double value)
    {
        if (beat != value)
        {
            beat = value;
            repaint();
        }
    }
    void paint(juce::Graphics &g) override
    {
        using namespace juce;
        auto area = getLocalBounds().toFloat().reduced(.5f);
        g.setColour(Colour(0xff191b23));
        g.fillRoundedRectangle(area, 5);
        g.setColour(ui::line);
        g.drawRoundedRectangle(area, 5, 1);
        auto rail = area.reduced(7, 4);
        const size_t lanes = std::min<size_t>(6, session.tracks.size());
        if (lanes)
        {
            auto h = rail.getHeight() / lanes;
            for (size_t i = 0; i < session.tracks.size(); ++i)
            {
                const auto &track = session.tracks[i];
                const size_t lane = i * lanes / session.tracks.size();
                g.setColour(track.colour.withAlpha(track.mute ? .18f : .75f));
                for (const auto &clip : track.clips)
                {
                    auto x = rail.getX() + float(clip.beat / beats) * rail.getWidth();
                    auto w = jmin(rail.getRight() - x, float(clip.length / beats) * rail.getWidth() - .8f);
                    if (w > 0)
                        g.fillRoundedRectangle(x, rail.getY() + h * lane, jmax(1.f, w), jmax(1.25f, h - 1.f),
                                               .7f);
                }
            }
        }
        auto x = rail.getX() + float(jlimit(0., 1., beat / beats)) * rail.getWidth();
        g.setColour(Colour(0xffefecff));
        g.drawLine(x, area.getY() + 1, x, area.getBottom() - 1, 1.4f);
    }
    void mouseDown(const juce::MouseEvent &e) override
    {
        seek(e.position.x);
    }
    void mouseDrag(const juce::MouseEvent &e) override
    {
        seek(e.position.x);
    }

  private:
    void seek(float x)
    {
        auto value = juce::jlimit(0.f, 1.f, (x - 7.f) / juce::jmax(1.f, float(getWidth()) - 14.f));
        if (onSeek)
            onSeek(value * beats);
    }
    Session &session;
    double beats=32.,beat = 0;
};
} // namespace studio
