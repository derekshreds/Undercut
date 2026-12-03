#pragma once

#include "FactorySound.h"

namespace studio::alloyColours
{
inline PluginSlot valveRail()
{
    return factorySound::patch("saturator", "Bass Density", {{"voicing", 2}, {"drive", 11}, {"bias", 0},
        {"tone", -1.8f}, {"mix", 48}, {"match", 1}, {"trim", 0}, {"bassProtect", 1}, {"bassCutoff", 145}});
}
inline PluginSlot roundedDrums()
{
    return factorySound::patch("saturator", "Drum Weight", {{"voicing", 1}, {"drive", 8}, {"bias", 0},
        {"tone", -1.2f}, {"mix", 42}, {"match", 1}, {"trim", 0}});
}
}
