#pragma once

#include "Theme.h"
#include <juce_audio_utils/juce_audio_utils.h>
#include <cmath>

namespace studio::samplerUI
{
using namespace juce;
using Frame = int64;
using Frames = Range<Frame>;

class SampleWaveform final : public Component, public SettableTooltipClient, private ChangeListener
{
  public:
    explicit SampleWaveform(AudioThumbnail& input) : audio(input)
    {
        setTitle("Chromatic sample waveform");
        audio.addChangeListener(this);
    }
    ~SampleWaveform() override { audio.removeChangeListener(this); }
    std::function<void(Frames)> onSelect;

    void setSource(Frame length, double sampleRate)
    {
        frames = length;
        rate = sampleRate;
        showAll();
    }
    void showAll() { visible = {0, frames}; repaint(); }
    void select(Frames next) { selected = next; repaint(); }
    void showSustainLoop(Frames next) { sustainLoop = next; repaint(); }
    void setCursor(Frame frame) { cursor = frame; repaint(); }

    void paint(Graphics& g) override
    {
        const auto area = getLocalBounds().reduced(8, 7);
        g.setColour(Colour(0xff10171e));
        g.fillRoundedRectangle(getLocalBounds().toFloat(), 7.f);
        if (visible.isEmpty() || rate <= 0.) return;
        const auto left = xFor(selected.getStart()), right = xFor(selected.getEnd());
        g.setColour(Colour(0xff244048));
        g.fillRect(area.getIntersection({left, area.getY(), right - left, area.getHeight()}));
        g.setColour(Colour(0xff91cdca));
        audio.drawChannels(g, area.reduced(0, 5), visible.getStart() / rate, visible.getEnd() / rate, .90f);
        if (!sustainLoop.isEmpty())
        {
            const int start = xFor(sustainLoop.getStart()), end = xFor(sustainLoop.getEnd());
            g.setColour(ui::accent.withAlpha(.26f));
            g.fillRect(area.getIntersection({start, area.getY(), end - start, area.getHeight()}));
            g.setColour(ui::accent);
            if (area.getX() <= start && start < area.getRight()) g.drawVerticalLine(start, float(area.getY()), float(area.getBottom()));
            if (area.getX() <= end && end < area.getRight()) g.drawVerticalLine(end, float(area.getY()), float(area.getBottom()));
        }
        g.setColour(ui::mint);
        for (const auto frame : {selected.getStart(), selected.getEnd()})
            if (frame >= visible.getStart() && frame <= visible.getEnd())
            {
                const int x = xFor(frame);
                g.drawVerticalLine(x, float(area.getY()), float(area.getBottom()));
                g.fillRect(x - 2, area.getY(), 5, 7);
            }
        if (visible.contains(cursor))
        {
            g.setColour(ui::pink);
            g.drawVerticalLine(xFor(cursor), float(area.getY()), float(area.getBottom()));
        }
    }
    void mouseDown(const MouseEvent& e) override
    {
        if (e.mods.isPopupMenu() || visible.isEmpty()) return;
        down = frameAt(e.x);
        const auto left = std::abs(e.x - xFor(selected.getStart()));
        const auto right = std::abs(e.x - xFor(selected.getEnd()));
        edge = left <= right && left <= 7 ? -1 : right <= 7 ? 1 : 0;
    }
    void mouseDrag(const MouseEvent& e) override
    {
        if (e.mods.isPopupMenu() || visible.isEmpty() || !onSelect) return;
        const auto frame = frameAt(e.x);
        auto next = selected;
        if (edge < 0) next.setStart(std::min(frame, selected.getEnd() - 1));
        else if (edge > 0) next.setEnd(std::max(frame, selected.getStart() + 1));
        else if (frame != down) next = {std::min(down, frame), std::max(down, frame)};
        if (next != selected) onSelect(next);
    }
    void mouseWheelMove(const MouseEvent& e, const MouseWheelDetails& wheel) override
    {
        if (visible.isEmpty()) return;
        const auto length = visible.getLength();
        auto span = length, start = visible.getStart();
        if (e.mods.isShiftDown() || std::abs(wheel.deltaX) > std::abs(wheel.deltaY))
            start -= Frame(std::llround(length * .7 * (wheel.deltaX != 0.f ? wheel.deltaX : wheel.deltaY)));
        else
        {
            const auto amount = std::clamp(double(wheel.deltaY), -2., 2.);
            span = std::clamp<Frame>(Frame(std::llround(length * std::exp(-2.5 * amount))), std::min<Frame>(64, frames), frames);
            const auto focus = frameAt(e.x);
            start = focus - Frame(std::llround(double(focus - start) * span / length));
        }
        start = std::clamp<Frame>(start, 0, frames - span);
        visible = {start, start + span};
        repaint();
    }

  private:
    void changeListenerCallback(ChangeBroadcaster*) override { repaint(); }
    int xFor(Frame point) const
    {
        const auto ratio = std::clamp(double(point - visible.getStart()) / visible.getLength(), -1., 2.);
        return 8 + roundToInt(ratio * jmax(1, getWidth() - 16));
    }
    Frame frameAt(int x) const
    {
        const double ratio = std::clamp(double(x - 8) / jmax(1, getWidth() - 16), 0., 1.);
        return visible.getStart() + Frame(std::llround(ratio * visible.getLength()));
    }
    AudioThumbnail& audio;
    Frame frames = 0, down = 0, cursor = -1;
    double rate = 0.;
    Frames visible, selected, sustainLoop;
    int edge = 0;
};
} // namespace studio::samplerUI
