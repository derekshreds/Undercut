#pragma once
#include <juce_audio_processors/juce_audio_processors.h>
#include <algorithm>
#include <cmath>

namespace studio::vectorClock
{
inline juce::StringArray divisions()
{
    return {"Free", "1/32", "1/16 T", "1/16", "1/8 T", "1/8", "1/8 D", "1/4 T", "1/4", "1/4 D", "1/2", "1 bar"};
}

struct Clock
{
    static constexpr int barDivision = 11;
    double bpm = 120., beat = 0., bar = 0., barLength = 4., nextBeat = 0., beatsPerSample = 0., slope = 0.;
    int numerator = 4, denominator = 4, lastFrames = 0;
    bool valid = false, rolling = false, grid = false, discontinuity = false, meterChanged = false;
    juce::Optional<int64_t> nextSample;

    double period(int division) const noexcept
    {
        constexpr double fixed[]{0., .125, 1. / 6., .25, 1. / 3., .5, .75, 2. / 3., 1., 1.5, 2.};
        return division == barDivision ? barLength : fixed[std::clamp(division, 0, 10)];
    }
    double beatAt(double offset) const noexcept
    {
        if (slope == 0.)
            return beat + offset * beatsPerSample;
        return beat + bpm * std::expm1(offset * beatsPerSample * slope / bpm) / slope;
    }
    // Invert the local ramp only within this block. A far-future event can
    // outlive a falling ramp; it will be recalculated from the next host PPQ.
    int64_t sampleAt(double target, int frames) const noexcept
    {
        const double delta = target - beat;
        if (slope == 0.)
            return int64_t(std::llround(delta / beatsPerSample));
        if (target > beatAt(frames + 1))
            return frames + 1;
        if (target < beatAt(-1))
            return -1;
        return int64_t(std::llround(std::log1p(delta * slope / bpm) * bpm / (slope * beatsPerSample)));
    }
    double barAt(double ppq) const noexcept
    {
        return bar + barLength * std::floor((ppq - bar + .5 * beatsPerSample) / barLength);
    }
    bool oddGrid() const noexcept
    {
        return grid && (numerator != 4 || denominator != 4);
    }
    void update(const juce::Optional<juce::AudioPlayHead::PositionInfo> &position, int frames, double rate)
    {
        const auto oldBpm = bpm, oldBeat = beat, oldBar = bar, oldLength = barLength;
        const auto ppq = position ? position->getPpqPosition() : juce::Optional<double>{};
        const auto tempo = position ? position->getBpm() : juce::Optional<double>{};
        const auto sample = position ? position->getTimeInSamples() : juce::Optional<int64_t>{};
        const auto sig =
            position ? position->getTimeSignature() : juce::Optional<juce::AudioPlayHead::TimeSignature>{};
        const auto downbeat = position ? position->getPpqPositionOfLastBarStart() : juce::Optional<double>{};
        const bool playing = position && position->getIsPlaying();
        const bool locked = playing && ppq && std::isfinite(*ppq) && std::abs(*ppq) < 1.e10;
        if (tempo && std::isfinite(*tempo) && *tempo > 0)
            bpm = std::clamp(*tempo, 1., 999.);
        const int top = sig && sig->numerator > 0 ? std::min(64, sig->numerator) : 4;
        const int bottom = sig && sig->denominator > 0 ? std::min(64, sig->denominator) : 4;
        meterChanged = valid && locked && grid && (top != numerator || bottom != denominator);
        numerator = top;
        denominator = bottom;
        barLength = 4. * top / bottom;
        beat = locked ? *ppq : nextBeat;
        beatsPerSample = bpm / (60. * rate);
        slope = 0.;
        const auto spent = lastFrames / (60. * rate);
        const auto travelled = beat - oldBeat, oldAdvance = spent * oldBpm, newAdvance = spent * bpm;
        const double tolerance = std::max(.00000001, 4 * std::max(bpm, oldBpm) / (60. * rate));
        // A continuous tempo change advances somewhere between its two endpoint
        // rates. Comparing only to the old rate mistakes ramps for transport seeks.
        const bool ppqJump = grid && locked &&
                             (travelled < std::min(oldAdvance, newAdvance) - tolerance ||
                              travelled > std::max(oldAdvance, newAdvance) + tolerance);
        // A host may rebase its project sample address on a conductor edit while
        // advancing continuously in musical time. PPQ is authoritative when supplied.
        discontinuity =
            valid && (playing != rolling || (rolling && playing &&
                                             ((!locked && sample && nextSample && *sample != *nextSample) ||
                                              ppqJump || grid != locked)));
        if (valid && locked && grid && !discontinuity && spent > 0 && std::abs(bpm - oldBpm) > 1.e-7)
        {
            const auto k = std::log(bpm / oldBpm) / spent;
            const auto rampAdvance = (bpm - oldBpm) / k;
            if (std::abs(travelled - rampAdvance) < std::abs(travelled - oldAdvance) &&
                std::abs(travelled - rampAdvance) < tolerance && std::abs(k * frames / (60. * rate)) < .5)
                slope = k;
        }
        const bool oldGrid = grid;
        grid = locked;
        rolling = playing;
        bar = locked && downbeat && std::isfinite(*downbeat) && *downbeat <= beat + tolerance &&
                      beat - *downbeat < barLength + tolerance
                  ? *downbeat
                  : barLength * std::floor(beat / barLength);
        if (valid && oldGrid && locked && !discontinuity && bar != oldBar)
        {
            const auto bars = (bar - oldBar) / oldLength;
            if (std::abs(bars - std::round(bars)) * oldLength > tolerance)
                meterChanged = true;
        }
        nextSample = {};
        if (sample && *sample <= std::numeric_limits<int64_t>::max() - frames)
            nextSample = *sample + frames;
        nextBeat = beatAt(frames);
        lastFrames = frames;
        valid = true;
    }
};
} // namespace studio::vectorClock
