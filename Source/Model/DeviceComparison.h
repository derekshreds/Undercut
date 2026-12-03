#pragma once
#include "Session.h"
#include "../Engine/PresetInterchange.h"

namespace studio::deviceComparison
{
inline bool validState(const juce::String& state)
{
    const auto dot = state.indexOfChar('.');
    if (dot <= 0 || dot > 9) return false;
    const auto prefix = state.substring(0, dot);
    if (!prefix.containsOnly("0123456789")) return false;
    const auto bytes = prefix.getLargeIntValue();
    const auto encoded = state.substring(dot + 1);
    return bytes > 0 && std::uint64_t(bytes) <= presets::maxPresetBytes &&
           encoded.length() == (bytes * 8 + 5) / 6 &&
           encoded.containsOnly(".ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+");
}

inline juce::Result store(PluginSlot& slot)
{
    if (!validState(slot.state))
        return juce::Result::fail("This effect did not provide a valid state within the 64 MiB preset limit.");
    slot.settingsA = slot.state;
    return juce::Result::ok();
}

inline juce::Result swap(PluginSlot& slot)
{
    if (!validState(slot.settingsA))
        return juce::Result::fail("Store settings in A before swapping.");
    if (!validState(slot.state))
        return juce::Result::fail("This effect did not provide a valid current state.");
    std::swap(slot.settingsA, slot.state);
    return juce::Result::ok();
}

inline juce::Result applyCaptured(PluginSlot& slot, const juce::String& identifier, const juce::String& classId,
                                 const juce::String& state)
{
    if (identifier.isEmpty() || slot.identifier != identifier || !slot.classId.equalsIgnoreCase(classId))
        return juce::Result::fail("The captured settings belong to a different effect.");
    if (!validState(state))
        return juce::Result::fail("The captured effect settings are unavailable.");
    slot.state = state;
    return juce::Result::ok();
}
}
