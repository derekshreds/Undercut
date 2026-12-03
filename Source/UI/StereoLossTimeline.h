#pragma once
#include "../Engine/RenderAnalysis.h"
#include "Theme.h"

namespace studio
{
class StereoLossTimeline final : public juce::Component, public juce::SettableTooltipClient
{
  public:
    explicit StereoLossTimeline(const RenderReport &data) : report(data)
    {
        setTitle("Render review timeline");
        setWantsKeyboardFocus(true);
        setMouseCursor(juce::MouseCursor::CrosshairCursor);
        setTooltip("Click to hear a location. Left and Right step through the measured file. Return starts "
                   "audition.");
    }
    std::function<void(double)> onSeek;
    std::function<void()> onPlay;
    juce::String getTooltip() override
    {
        const auto x = float(getMouseXYRelative().x);
        if (const auto* hot = peakAt(x))
            return juce::String(seconds(*hot), 3) + " s   /   " +
                   report.channelMeasurements[size_t(hot->channel)].name + "   /   " +
                   juce::String(hot->dbtp, 2) + " dBTP";
        const double at = juce::jlimit(0., report.duration, time(x));
        if (!report.stereoImage || report.stereoImage->peakLoss.empty())
            return juce::String(at, 2) + " s";
        const auto &f = *report.stereoImage;
        const auto i = std::min(f.peakLoss.size() - 1, size_t(at * report.sampleRate / f.binFrames));
        auto display = [](float v)
        {
            if (v < 0)
                return juce::String("quiet");
            if (std::isinf(v))
                return juce::String("full null");
            return juce::String(v, 1) + " dB";
        };
        return juce::String(at, 2) + " s   /   Peak mono loss: full " + display(f.peakLoss[i][0]) +
               ", bass " + display(f.peakLoss[i][1]) + juce::String::fromUTF8(u8". Vertical scale 0–18 dB.");
    }
    void select(double start, double end)
    {
        selection = {start, end};
        repaint();
    }
    void setCursor(double seconds)
    {
        if (cursor != seconds)
        {
            cursor = seconds;
            repaint();
        }
    }
    void mouseDown(const juce::MouseEvent &e) override
    {
        grabKeyboardFocus();
        seekPixel(e.position.x);
    }
    void mouseDrag(const juce::MouseEvent &e) override
    {
        seekPixel(e.position.x);
    }
    bool keyPressed(const juce::KeyPress &k) override
    {
        if (k.getKeyCode() == juce::KeyPress::returnKey)
        {
            if (onPlay)
                onPlay();
            return true;
        }
        const double step = report.stereoImage ? report.stereoImage->binFrames / report.sampleRate : .1;
        if (k.getKeyCode() == juce::KeyPress::leftKey)
        {
            seek(cursor - step);
            return true;
        }
        if (k.getKeyCode() == juce::KeyPress::rightKey)
        {
            seek(cursor + step);
            return true;
        }
        return false;
    }
    void paint(juce::Graphics &g) override
    {
        using namespace juce;
        if (report.duration <= 0.)
            return;
        const auto box = plot();
        g.setColour(ui::panel);
        g.fillRoundedRectangle(getLocalBounds().toFloat(), 6);
        auto render = [&](const stereo::Report& measurement, int band, Rectangle<float> row, Colour tint)
        {
            g.setColour(ui::line);
            g.drawHorizontalLine(roundToInt(row.getBottom()), row.getX(), row.getRight());
            ui::label(g, band ? "Bass" : "Full", {8, int(row.getY()) - 1, 38, int(row.getHeight()) + 1}, 11,
                      ui::dim);
            g.setColour(ui::dim.withAlpha(.19f));
            g.drawHorizontalLine(roundToInt(row.getBottom() - row.getHeight() / 3.f), row.getX(),
                                 row.getRight());
            const auto dx = measurement.binFrames / report.sampleRate / report.duration * row.getWidth();
            Path path;
            bool active = false;
            for (size_t i = 0; i < measurement.peakLoss.size(); ++i)
            {
                const auto v = measurement.peakLoss[i][size_t(band)];
                const auto x = float(row.getX() + dx * i);
                if (v < 0)
                {
                    active = false;
                    continue;
                }
                const auto y = row.getBottom() - row.getHeight() * std::min(18.f, v) / 18.f;
                if (!active)
                    path.startNewSubPath(x, y);
                else
                    path.lineTo(x, y);
                active = true;
                path.lineTo(float(std::min(double(row.getRight()), x + dx)), y);
            }
            g.setColour(tint);
            g.strokePath(path, PathStrokeType(1.6f));
        };
        if (report.stereoImage)
        {
            auto rows = box;
            auto top = rows.removeFromTop(box.getHeight() * .5f);
            render(*report.stereoImage, 0, top.reduced(0, 2), ui::mint);
            render(*report.stereoImage, 1, rows.reduced(0, 2), ui::accent);
        }
        else
        {
            g.setColour(ui::line);
            g.drawHorizontalLine(roundToInt(box.getCentreY()), box.getX(), box.getRight());
            ui::label(g, "Peak", {8, int(box.getY()), 34, int(box.getHeight())}, 11, ui::dim);
        }
        for (int i = 0; i <= 2; ++i)
        {
            const auto secs = report.duration * i * .5;
            const auto label = String(int(secs) / 60) + ":" + String(int(secs) % 60).paddedLeft('0', 2);
            const float xpos = box.getX() + box.getWidth() * .5f * i;
            const int left = roundToInt(xpos) - (i == 0 ? 0 : i == 1 ? 26 : 52);
            ui::label(g, label, {left, getHeight() - 15, 52, 14}, 10, ui::dim, false,
                      i == 0   ? Justification::centredLeft
                      : i == 1 ? Justification::centred
                               : Justification::centredRight);
        }
        if (selection.getLength() > 0)
        {
            g.setColour(ui::mint.withAlpha(.1f));
            const auto left = pixel(selection.getStart());
            g.fillRect(box.withX(left).withWidth(pixel(selection.getEnd()) - left));
        }
        g.setColour(Colour(0xffe8aa61));
        for (const auto& hot : report.peakReview.hotspots)
        {
            const float here = pixel(seconds(hot));
            g.drawVerticalLine(roundToInt(here), box.getY(), box.getBottom());
            Path mark;
            mark.addTriangle(here-3.f, box.getY(), here+3.f, box.getY(), here, box.getY()+5.f);
            g.fillPath(mark);
        }
        if (cursor >= 0)
        {
            g.setColour(ui::text);
            g.drawVerticalLine(roundToInt(pixel(cursor)), box.getY(), box.getBottom());
        }
        g.setColour(hasKeyboardFocus(false) ? ui::accent : ui::line);
        g.drawRoundedRectangle(getLocalBounds().toFloat().reduced(.5f), 6, 1);
    }

  private:
    juce::Rectangle<float> plot() const
    {
        return getLocalBounds()
            .toFloat()
            .withTrimmedLeft(42)
            .withTrimmedRight(8)
            .withTrimmedBottom(13)
            .reduced(0, 4);
    }
    double time(float x) const
    {
        auto b = plot();
        return (x - b.getX()) * report.duration / std::max(1.f, b.getWidth());
    }
    float pixel(double at) const
    {
        const auto b = plot();
        return float(b.getX() + b.getWidth()*juce::jlimit(0., 1., at/report.duration));
    }
    double seconds(const RenderPeakPassage& hot) const { return hot.peakEighthFrame / (8.*report.sampleRate); }
    const RenderPeakPassage* peakAt(float x) const
    {
        const RenderPeakPassage* found = nullptr;
        float nearest = 4.f;
        for (const auto& hot : report.peakReview.hotspots)
        {
            const auto distance = std::abs(x - pixel(seconds(hot)));
            if (distance < nearest)
            {
                nearest = distance;
                found = &hot;
            }
        }
        return found;
    }
    void seekPixel(float x)
    {
        const auto* hot = peakAt(x);
        seek(hot ? seconds(*hot) : time(x));
    }
    void seek(double s)
    {
        if (onSeek)
            onSeek(juce::jlimit(0., report.duration, s));
    }
    const RenderReport &report;
    juce::Range<double> selection;
    double cursor = -1.;
};
} // namespace studio
