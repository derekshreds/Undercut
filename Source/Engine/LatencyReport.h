#pragma once
#include "../Model/Session.h"

namespace studio
{
struct DeviceDelay
{
    juce::String instanceId, name, keyId;
    int slot = 0, incoming = 0, processing = 0, inputWait = 0, keyWait = 0;
    bool bypass = false;
};
struct SendDelay
{
    juce::String targetId;
    int preWait = 0, postWait = 0;
};
struct ChannelDelay
{
    juce::String id, outputId;
    int input = 0, preFader = 0, output = 0, outputWait = 0;
    std::vector<DeviceDelay> devices;
    std::vector<SendDelay> sends;
};
struct LatencyReport
{
    double rate = 48000;
    int block = 0, total = 0;
    std::vector<ChannelDelay> channels; // Track order, followed by the master (empty ID).
    juce::var toJson(const Session &) const;
    juce::Result write(const Session &, const juce::File &) const;
};
using LatencySnapshot = std::shared_ptr<const LatencyReport>;
} // namespace studio
