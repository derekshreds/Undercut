#pragma once

#include "../Model/AudioInputRoute.h"
#include <vector>

namespace studio
{
struct AudioInputDeviceMap
{
    void prepare(const juce::BigInteger& enabled, int portCount)
    {
        ordinals.assign(size_t(juce::jmax(portCount, enabled.getHighestBit() + 1)), -1);
        activeCount = 0;
        for (int port = enabled.findNextSetBit(0); port >= 0; port = enabled.findNextSetBit(port + 1))
            ordinals[size_t(port)] = activeCount++;
    }

    int ordinal(int port) const noexcept
    {
        return juce::isPositiveAndBelow(port, int(ordinals.size())) ? ordinals[size_t(port)] : -1;
    }

    std::vector<int> ordinals;
    int activeCount = 0;
};

struct AudioInputPlanes
{
    const float* left = nullptr;
    const float* right = nullptr;
    int count() const noexcept { return left ? (right ? 2 : 1) : 0; }
    AudioInputPlanes stereoSlice(int offset) const noexcept
    {
        return left ? AudioInputPlanes{left + offset, (right ? right : left) + offset} : AudioInputPlanes{};
    }
};

class AudioInputBlock
{
  public:
    AudioInputBlock(const AudioInputDeviceMap& map, const float* const* inputs, int count) noexcept
        : channels(map), data(inputs), size(count)
    {
        for (int i = 0; data && i < size && !automatic.right; ++i)
        {
            if (!automatic.left) automatic.left = data[i];
            else automatic.right = data[i];
        }
    }

    AudioInputPlanes select(AudioInputRoute route) const noexcept
    {
        if (route.automatic()) return automatic;
        const auto* left = physical(route.left);
        const auto* right = physical(route.right);
        return left && (!route.stereo() || right) ? AudioInputPlanes{left, right} : AudioInputPlanes{};
    }

  private:
    const float* physical(int port) const noexcept
    {
        const int packed = channels.ordinal(port);
        if (!data || packed < 0) return nullptr;
        // JUCE's device manager forwards one plane per enabled physical port,
        // packed in device order. Never substitute a different port on mismatch.
        return size == channels.activeCount ? data[packed] : nullptr;
    }

    const AudioInputDeviceMap& channels;
    const float* const* data;
    int size;
    AudioInputPlanes automatic;
};
}
