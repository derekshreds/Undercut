#pragma once

#include <initializer_list>

namespace studio::midiHarmony
{
inline const char* chordSuffix(int mask)
{
    struct Pattern
    {
        const char* suffix;
        std::initializer_list<int> steps;
    };
    const Pattern names[]{{"maj9", {0, 2, 4, 7, 11}}, {"m9", {0, 2, 3, 7, 10}}, {"9", {0, 2, 4, 7, 10}},
                          {"maj7", {0, 4, 7, 11}},    {"m7", {0, 3, 7, 10}},    {"7", {0, 4, 7, 10}},
                          {"m7b5", {0, 3, 6, 10}},    {"6", {0, 4, 7, 9}},      {"add9", {0, 2, 4, 7}},
                          {"sus4", {0, 5, 7}},        {"sus2", {0, 2, 7}},      {"", {0, 4, 7}},
                          {"m", {0, 3, 7}},           {"dim", {0, 3, 6}},       {"aug", {0, 4, 8}}};
    for (const auto& pattern : names)
    {
        int test = 0;
        for (const auto n : pattern.steps) test |= 1 << n;
        if (test == mask) return pattern.suffix;
    }
    return nullptr;
}
} // namespace studio::midiHarmony
