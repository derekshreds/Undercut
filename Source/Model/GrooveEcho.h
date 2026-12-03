#pragma once

#include "FactorySound.h"

namespace studio::grooveEcho
{
inline PluginSlot pocketSwing(float mix = 100.f)
{
    return factorySound::patch("echo", "Dotted bounce", {{"timeMs", 236.22f}, {"sync", 1}, {"division", 4},
        {"pingPong", 1}, {"dualClock", 0}, {"swing", 66.7f}, {"feedback", 34}, {"lowCut", 190},
        {"highCut", 4200}, {"ducking", 4}, {"duckRelease", 210}, {"width", 100}, {"mix", mix}});
}
}
