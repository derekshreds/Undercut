#pragma once
#include "ParametricEQ.h"
#include <cmath>

namespace studio::spectral
{
// A display of one band’s published spectral gain. Its ordinate is signed gain in dB (not signal level).
class SpectralGainDisplay
{
  public:
    bool poll(Processor &processor, int wantedBand)
    {
        bool changed = false;
        if (requested != wantedBand)
        {
            requested = wantedBand;
            processor.requestMotionBand(wantedBand);
            valid = false;
            strongest = 0;
            changed = true;
        }
        if (wantedBand < 0)
            return changed;
        SpectralMotionFrame latest{};
        if (!processor.readMotionFrame(latest) || latest.band != wantedBand || latest.minHz <= 0 ||
            latest.maxHz <= latest.minHz)
        {
            changed = changed || valid;
            valid = false;
            return changed;
        }
        if (valid && latest.sequence == frame.sequence)
            return changed;
        frame = latest;
        valid = true;
        strongest = 0;
        for (size_t i = 0; i < frame.gainDb.size(); ++i)
        {
            if (!std::isfinite(frame.gainDb[i]))
            {
                valid = false;
                return true;
            }
            if (std::abs(frame.gainDb[i]) > std::abs(frame.gainDb[strongest]))
                strongest = i;
        }
        return true;
    }
    bool available() const noexcept
    {
        return valid;
    }
    float peakGain() const noexcept
    {
        return valid ? frame.gainDb[strongest] : 0.f;
    }
    float peakHz() const noexcept
    {
        return valid ? frequency(strongest) : 0.f;
    }
    float gainAt(double hz) const noexcept
    {
        if (!valid || hz <= 0.)
            return 0.f;
        const auto where = juce::jlimit(0., double(frame.gainDb.size() - 1),
                                        std::log(hz / frame.minHz) / std::log(frame.maxHz / frame.minHz) *
                                            (frame.gainDb.size() - 1));
        const auto left = size_t(where), right = std::min(left + 1, frame.gainDb.size() - 1);
        return juce::jmap(float(where - left), frame.gainDb[left], frame.gainDb[right]);
    }
    template <class X, class Y> void paint(juce::Graphics &g, juce::Colour colour, X x, Y y) const
    {
        if (!valid || std::abs(peakGain()) < .025f)
            return;
        juce::Path line;
        float x0 = 0.f, lastX = 0.f;
        const float logStep = std::log(frame.maxHz / frame.minHz) / float(frame.gainDb.size() - 1);
        for (size_t i = 0; i < frame.gainDb.size(); ++i)
        {
            const auto px = x(frame.minHz * std::exp(logStep * float(i))), py = y(frame.gainDb[i]);
            if (i == 0)
            {
                line.startNewSubPath(px, py);
                x0 = px;
            }
            else
                line.lineTo(px, py);
            lastX = px;
        }
        auto fill = line;
        fill.lineTo(lastX, y(0.f));
        fill.lineTo(x0, y(0.f));
        fill.closeSubPath();
        g.setColour(colour.withAlpha(.23f));
        g.fillPath(fill);
        g.setColour(juce::Colour(0xff12141b).withAlpha(.85f));
        g.strokePath(line, juce::PathStrokeType(3.4f));
        g.setColour(colour);
        g.strokePath(line, juce::PathStrokeType(1.9f));
    }

  private:
    int requested = -1;
    bool valid = false;
    size_t strongest = 0;
    SpectralMotionFrame frame{};
    float frequency(size_t i) const noexcept
    {
        return frame.minHz * std::pow(frame.maxHz / frame.minHz, float(i) / float(frame.gainDb.size() - 1));
    }
};
} // namespace studio::spectral
