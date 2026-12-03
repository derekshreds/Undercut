#pragma once

#include "../Model/AutomationCurve.h"
#include "../Model/AutomationText.h"

namespace studio::panAutomationUI
{
inline constexpr auto laneId = "track:pan";

inline juce::String format(float normalized)
{
    const auto pan = automation::panFromUnit(normalized) * 100.f;
    if (std::abs(pan) < .05f) return "Center";
    return juce::String(pan < 0.f ? "L " : "R ") +
           juce::String(std::abs(pan), 1).trimCharactersAtEnd("0").trimCharactersAtEnd(".") + "%";
}

inline std::optional<float> parse(juce::String text)
{
    auto value = automation::cleanNumber(std::move(text)).toLowerCase();
    if (value == "center" || value == "centre" || value == "c") return .5f;
    const auto direction = value.startsWithChar('l') ? -1 : value.startsWithChar('r') ? 1 : 0;
    if (direction != 0) value = value.substring(1).trimStart();
    const auto amount = automation::quantity(value);
    if (!amount || (amount->unit.isNotEmpty() && amount->unit != "%") || std::abs(amount->value) > 100. ||
        (direction != 0 && amount->value < 0.)) return {};
    return automation::panToUnit(float(amount->value * (direction == 0 ? .01 : .01 * direction)));
}
}
