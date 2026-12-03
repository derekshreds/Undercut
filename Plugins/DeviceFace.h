#pragma once

#include "Processor.h"
#include <cmath>
#include <complex>
#include <optional>

namespace studio::devices::face
{
using Values = std::array<float, pressMaxReductionIndex + 1>;
using namespace juce;

struct Identity
{
    const char* name;
    const char* type;
    const char* display;
    Colour colour;
};

inline Identity identity(Kind kind)
{
    switch (kind)
    {
        case Kind::synth: return {"Ember", "Polyphonic synthesizer", "Oscillator shape", Colour(0xffff946c)};
        case Kind::pad: return {"Drift", "Stereo pad synthesizer", "Stereo oscillators", Colour(0xffbea3ff)};
        case Kind::eq: return {"Contour", "Three-band equalizer", "Frequency response", Colour(0xff62dcc6)};
        case Kind::compressor: return {"Press", "Stereo compressor", "Transfer curve", Colour(0xffffcb77)};
        case Kind::limiter: return {"Beacon", "Peak limiter", "Transfer curve", Colour(0xff79b9ff)};
    }
    return {};
}

inline std::optional<Kind> forId(String id)
{
    if (id.startsWith("builtin:")) id = id.substring(8);
    if (id == "synth") return Kind::synth;
    if (id == "pad") return Kind::pad;
    if (id == "eq") return Kind::eq;
    if (id == "compressor") return Kind::compressor;
    if (id == "limiter") return Kind::limiter;
    return std::nullopt;
}

inline String number(float value, int decimals = 1)
{
    if (std::abs(value) < 0.000001f) value = 0;
    return std::abs(value - std::round(value)) < 0.005 ? String(roundToInt(value)) : String(value, decimals);
}

inline String frequency(float hz)
{
    return hz < 1000.f ? number(hz, 0) + " Hz" : number(hz / 1000.f, 2) + " kHz";
}

struct Readout { String label, value; };

inline std::array<Readout, 2> readouts(Kind k, const Values& p)
{
    using Pair = std::array<Readout, 2>;
    switch (k)
    {
        case Kind::synth: return Pair {Readout{"Cutoff", frequency(p[0])}, Readout{"Detune", number(p[2]) + " ct"}};
        case Kind::pad: return Pair {Readout{"Attack", number(p[3]) + " ms"}, Readout{"Spread", number(p[2]) + " ct"}};
        case Kind::eq: return Pair {Readout{"Bell", frequency(p[3])}, Readout{"Gain", number(p[2]) + " dB"}};
        case Kind::compressor: return Pair {Readout{"Threshold", number(p[0]) + " dB"}, Readout{"Ratio", number(p[1]) + ":1"}};
        case Kind::limiter: return Pair {Readout{"Ceiling", number(p[1]) + " dB"}, Readout{"Release", number(p[2]) + " ms"}};
    }
    return {};
}

inline float transferDb(Kind kind, float input, const Values& p)
{
    if (kind == Kind::limiter) return std::min(input + p[0], p[1]);
    const float over = input - p[0], slope = 1.0f - 1.0f / p[1];
    const float knee = p[7], half = .5f * knee;
    float reduction = over >= half ? slope * over : over > -half ? slope * (over + half) * (over + half) / (2.f * knee) : 0.f;
    if (p[pressMaxReductionIndex] > 0.f) reduction = std::min(reduction, p[pressMaxReductionIndex]);
    float wet = p[5] * 0.01f;
    return input + Decibels::gainToDecibels(1.0f - wet + wet * Decibels::decibelsToGain(p[4] - reduction));
}

// A response or oscillator schematic driven by the device's present controls.
// This display has no transport clock or fabricated analyzer data.
inline void drawPlot(Graphics& g, Rectangle<float> bounds, Kind kind, const Values& values,
                     Colour pigment, double sampleRate, bool detailed = false)
{
    Graphics::ScopedSaveState clip(g);
    g.reduceClipRegion(bounds.toNearestInt());
    const auto frame = bounds.reduced(detailed ? 10.f : 4.f, detailed ? 6.f : 3.f);
    if (frame.isEmpty()) return;
    sampleRate = sampleRate > 1000. ? sampleRate : 48000.;
    const bool wave = kind == Kind::synth || kind == Kind::pad;
    const bool eq = kind == Kind::eq;
    const float w = frame.getWidth(), h = frame.getHeight(), x = frame.getX(), y = frame.getY();
    const auto yAt = [=](float value) { return y + h * jlimit(0.f, 1.f, 1.f - value); };
    g.setColour(Colour(0xffc4d0db).withAlpha(detailed ? .095f : .08f));
    auto gridX = [=, &g](float u) { g.drawVerticalLine(roundToInt(x + u * w), y, y + h); };
    for (int i = 0; i <= (detailed ? 8 : 4); ++i) gridX(float(i) / (detailed ? 8.f : 4.f));
    for (int i = 0; i <= 4; ++i) g.drawHorizontalLine(roundToInt(y + i * h / 4), x, x + w);

    const float maxHz = static_cast<float>(std::min(20000.0, sampleRate * .475));
    const double frequencyRatio = std::max(2.f, maxHz / 20.f);
    std::array<IIRCoefficients, 3> filters {};
    if (eq)
    {
        auto hz = [=](float f) { return std::min<double>(f, sampleRate * .475); };
        constexpr double shelfQ = .7071067811865476;
        filters = {IIRCoefficients::makeLowShelf(sampleRate, hz(values[1]), shelfQ, Decibels::decibelsToGain(values[0])),
                   IIRCoefficients::makePeakFilter(sampleRate, hz(values[3]), values[4], Decibels::decibelsToGain(values[2])),
                   IIRCoefficients::makeHighShelf(sampleRate, hz(values[6]), shelfQ, Decibels::decibelsToGain(values[5]))};
    }
    else if (!wave)
    {
        g.setColour(pigment.withAlpha(.24f));
        const float dash[] {2.f, 3.f};
        g.drawDashedLine(Line<float>(x, y + h, x + w, y), dash, 2, 1);
    }
    auto eqResponse = [&](float u) {
        double hz = 20. * std::pow(frequencyRatio, u);
        auto z = std::polar(1., -MathConstants<double>::twoPi * hz / sampleRate);
        auto z2 = z * z;
        double mag = 1.;
        for (const auto& f : filters)
        {
            const auto* c = f.coefficients;
            mag *= std::abs((double(c[0]) + double(c[1]) * z + double(c[2]) * z2)
                             / (1. + double(c[3]) * z + double(c[4]) * z2));
        }
        return static_cast<float>(Decibels::gainToDecibels(mag) + values[7]);
    };
    auto ordinate = [&](float u, bool second) {
        if (eq) return (eqResponse(u) + 24.f) / 48.f;
        if (!wave) return (transferDb(kind, u * 60.f - 54.f, values) + 54.f) / 60.f;
        double cycles = 2.15 * u * std::exp2((second ? 1. : -1.) * values[2] / 1200.)
                       + (second ? (kind == Kind::pad ? .24 : .09) : 0.);
        auto phase = cycles - std::floor(cycles);
        const double saw = 2. * phase - 1., blend = values[1] * .01;
        const double sub = std::sin(MathConstants<double>::pi * cycles);
        const double signal = kind == Kind::pad
            ? .75 * ((1. - blend) * std::sin(MathConstants<double>::twoPi * phase) + blend * saw) + .25 * sub
            : second ? .72 * saw + .28 * sub : (1. - blend) * saw + blend * (phase < .5 ? 1. : -1.);
        return .5f + .44f * static_cast<float>(signal);
    };
    auto trace = [&](bool secondary) {
        Path path;
        const int samples = jlimit(50, 420, roundToInt(w * 1.2f));
        for (int i = 0; i <= samples; ++i)
        {
            auto u = float(i) / samples;
            juce::Point<float> point(x + u * w, yAt(ordinate(u, secondary)));
            if (i == 0) path.startNewSubPath(point); else path.lineTo(point);
        }
        if (!secondary && !wave)
        {
            auto fill = path;
            fill.lineTo(x + w, y + h); fill.lineTo(x, y + h); fill.closeSubPath();
            ColourGradient gradient(pigment.withAlpha(.19f), x, y, pigment.withAlpha(.01f), x, y + h, false);
            g.setGradientFill(gradient); g.fillPath(fill);
        }
        g.setColour(secondary ? pigment.withAlpha(.33f) : pigment);
        g.strokePath(path, PathStrokeType(secondary ? 1.f : detailed ? 1.9f : 1.5f,
                                         PathStrokeType::curved, PathStrokeType::rounded));
    };
    if (wave) trace(true);
    trace(false);
    if (eq)
    {
        for (int index : {1, 3, 6})
        {
            float u = static_cast<float>(std::log(std::min(values[size_t(index)], maxHz) / 20.f) / std::log(frequencyRatio));
            float radius = detailed ? 3.f : 1.8f;
            g.setColour(Colour(0xff16191e)); g.fillEllipse(x + w * u - radius, yAt(ordinate(u, false)) - radius, 2 * radius, 2 * radius);
            g.setColour(pigment); g.drawEllipse(x + w * u - radius, yAt(ordinate(u, false)) - radius, 2 * radius, 2 * radius, 1.f);
        }
    }
}
}
