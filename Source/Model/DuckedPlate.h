#pragma once

#include "FactorySound.h"

namespace studio::duckedPlate
{
inline PluginSlot patch(float mix = 100.f)
{
    return factorySound::patch("reverb", "Vocal plate", {{"predelay", 28}, {"decay", 1.7f}, {"size", 31},
        {"diffusion", 88}, {"bass", .76f}, {"air", .70f}, {"lowCross", 260}, {"highCross", 7000},
        {"motion", 17}, {"balance", 88}, {"width", 110}, {"mix", mix}, {"ducking", 14}, {"duckRelease", 240}});
}
}
