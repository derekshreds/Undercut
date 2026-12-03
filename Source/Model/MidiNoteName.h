#pragma once

#include <juce_audio_basics/juce_audio_basics.h>
#include <optional>

namespace studio
{
inline std::optional<int> parseMidiNoteName(const juce::String& input)
{
    const auto name = input.trim().replace(juce::String::fromUTF8(u8"♯"), "#")
        .replace(juce::String::fromUTF8(u8"♭"), "b");
    for (int note = 0; note < 128; ++note)
        if (name.equalsIgnoreCase(juce::MidiMessage::getMidiNoteName(note, true, true, 4)) ||
            name.equalsIgnoreCase(juce::MidiMessage::getMidiNoteName(note, false, true, 4)))
            return note;
    return {};
}
} // namespace studio
