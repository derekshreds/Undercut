#pragma once

#include "FactorySound.h"

namespace studio::rmsGlue
{
inline PluginSlot patch()
{
    return factorySound::patch("compressor", "Studio compression", {{"threshold", -18}, {"ratio", 2}, {"attack", 24},
        {"release", 130}, {"makeup", 0}, {"mix", 100}, {"keyHP", 75}, {"knee", 8}, {"detectorMode", 1}});
}
}
