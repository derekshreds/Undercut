#pragma once

#include "FactorySound.h"

namespace studio::anchoredSway
{
inline PluginSlot patch()
{
    return factorySound::patch("pendulum", "Quarter sway", {{"anchor", 1}, {"anchorHz", 170}, {"depth", 70}, {"trim", -1}});
}
}
