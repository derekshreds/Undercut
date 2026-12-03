#pragma once

#include <array>
#include <cstddef>
#include <initializer_list>

namespace studio::midiScale
{
inline constexpr std::array<const char*, 12> roots{
    "C", "C# / Db", "D", "D# / Eb", "E", "F", "F# / Gb", "G", "G# / Ab", "A", "A# / Bb", "B"
};

constexpr unsigned pitchMask(std::initializer_list<unsigned> intervals)
{
    unsigned mask = 0;
    for (const auto interval : intervals) mask |= 1u << interval;
    return mask;
}

struct Mode { const char* name; unsigned pitches; };
inline constexpr std::array<Mode, 8> modes{{
    {"Off", 0xfff},
    {"Major", pitchMask({0, 2, 4, 5, 7, 9, 11})},
    {"Natural minor", pitchMask({0, 2, 3, 5, 7, 8, 10})},
    {"Harmonic minor", pitchMask({0, 2, 3, 5, 7, 8, 11})},
    {"Dorian", pitchMask({0, 2, 3, 5, 7, 9, 10})},
    {"Mixolydian", pitchMask({0, 2, 4, 5, 7, 9, 10})},
    {"Major pentatonic", pitchMask({0, 2, 4, 7, 9})},
    {"Minor pentatonic", pitchMask({0, 3, 5, 7, 10})},
}};

struct Guide
{
    int root = 0, mode = 0;
    bool snap = false;

    bool enabled() const noexcept { return mode > 0 && mode < int(modes.size()); }
    bool contains(int pitch) const noexcept
    {
        if (pitch < 0 || pitch > 127) return false;
        return !enabled() || (modes[std::size_t(mode)].pitches & (1u << ((pitch - root + 12) % 12))) != 0;
    }
    bool isRoot(int pitch) const noexcept { return pitch % 12 == root; }
    int entryPitch(int pitch, bool bypass) const noexcept
    {
        if (!enabled() || !snap || bypass || contains(pitch)) return pitch;
        // Search across octave boundaries while keeping notes inside the MIDI range.
        for (int distance = 1; distance < 12; ++distance)
        {
            if (contains(pitch - distance)) return pitch - distance;
            if (contains(pitch + distance)) return pitch + distance;
        }
        return pitch;
    }
};
}
