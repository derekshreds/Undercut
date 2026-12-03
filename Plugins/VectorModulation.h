#pragma once
#include <juce_audio_processors/juce_audio_processors.h>
#include <cmath>

namespace studio::vectorMod
{
constexpr int slots = 8;
constexpr int macros = 4;
enum Source
{
    off,
    wheel,
    pressure,
    polyPressure,
    slide,
    velocity,
    keyPosition,
    pitchBend,
    ampA,
    filterA,
    ampB,
    filterB,
    lfo1,
    lfo2,
    random,
    sourceCount
};
enum class SourceShape { original, positiveHalf, negativeHalf, rectified };

inline bool isBipolarSource(int source) noexcept
{
    return source == keyPosition || source == pitchBend || source == lfo1 ||
           source == lfo2 || source == random;
}

inline juce::StringArray sourceShapes()
{
    return {"Original", "Positive half", "Negative half", "Rectified"};
}

inline float shapeSource(float value, SourceShape shape) noexcept
{
    switch (shape)
    {
        case SourceShape::positiveHalf: return juce::jmax(0.f, value);
        case SourceShape::negativeHalf: return juce::jmin(0.f, value);
        case SourceShape::rectified: return std::abs(value);
        default: return value;
    }
}
enum Target
{
    cutoff,
    pitch,
    finePitch,
    gain,
    pan,
    resonance,
    oscillator2Pitch,
    targetCount
};
enum OscillatorTarget
{
    oscillator2Level = targetCount,
    unisonWidth,
    modulationTargetCount
};
constexpr int oscillatorTargetCount = modulationTargetCount - targetCount;
constexpr int legacyDestinationCount = 2 * targetCount;

inline juce::StringArray sources()
{
    return {"Off",
            "Mod wheel",
            "Channel pressure",
            "Poly pressure",
            "Timbre (CC74)",
            "Velocity",
            "Key position",
            "Pitch bend",
            "A amp envelope",
            "A filter envelope",
            "B amp envelope",
            "B filter envelope",
            "LFO 1",
            "Voice LFO 2",
            "Note random"};
}
inline juce::StringArray macroSources()
{
    return {"Off", "Macro 1", "Macro 2", "Macro 3", "Macro 4"};
}
inline juce::String macroId(int index)
{
    return "macro" + juce::String(index + 1);
}
inline juce::String macroCurveId(int index)
{
    return macroId(index) + "Curve";
}
inline float macroResponse(float value, float curve) noexcept
{
    if (curve == 0.f || value == 0.f || value == 1.f)
        return value;
    const auto scale = std::exp2(-.03f * curve);
    return value / (value + (1.f - value) * scale);
}
inline juce::StringArray destinations()
{
    juce::StringArray names;
    for (auto layer : {"A", "B"})
        for (auto target : {"Cutoff", "Pitch", "Fine pitch", "Gain", "Pan", "Resonance", "Osc 2 pitch"})
            names.add(juce::String(layer) + "  /  " + target);
    return names;
}
inline juce::StringArray oscillatorDestinations()
{
    return {"A  /  Osc 2 level", "A  /  Unison width", "B  /  Osc 2 level", "B  /  Unison width"};
}
inline juce::StringArray oscillatorDestinationChoices()
{
    auto names = oscillatorDestinations();
    names.insert(0, "Use original destination");
    return names;
}
inline juce::StringArray allDestinations()
{
    auto names = destinations();
    names.addArray(oscillatorDestinations());
    return names;
}
inline juce::String id(int slot, const char *field)
{
    return "route" + juce::String(slot + 1) + field;
}
inline juce::String range(int target, float percent)
{
    if (std::abs(percent) < .05f)
        percent = 0;
    if (target >= legacyDestinationCount)
        return (percent > 0 ? "+" : "") + juce::String(percent, 1) + " pp";
    const auto t = static_cast<Target>(target % targetCount);
    const float full = t == cutoff ? 48.f : t == pitch || t == oscillator2Pitch ? 12.f : t == gain ? 24.f : 100.f;
    const auto unit = t == cutoff || t == pitch || t == oscillator2Pitch ? " st"
                      : t == gain                                        ? " dB"
                      : t == finePitch                                   ? " ct"
                                                                         : "%";
    return (percent > 0 ? "+" : "") + juce::String(percent * full * .01f, 1) + unit;
}
} // namespace studio::vectorMod
