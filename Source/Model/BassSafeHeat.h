#pragma once

#include "FactorySound.h"

namespace studio::bassSafeHeat
{
inline PluginSlot patch()
{
    return factorySound::patch("saturator", "Drum Weight", {{"drive", 12}, {"bias", -11}, {"tone", -1.4f},
        {"mix", 58}, {"match", 1}, {"trim", 0}, {"bassProtect", 1}, {"bassCutoff", 155}});
}
}
