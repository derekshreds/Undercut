#pragma once
#include "Session.h"
#include <optional>

namespace studio::automation
{
struct CurvePreview
{
    enum class Kind { level, pan, sendLevel, sendBalance, parameter };
    Kind kind;
    juce::String trackId, targetId;
    const std::vector<Point>& points;
};
struct Address
{
    int track, slot;
};
const PluginSlot *device(const Session &, Address);
PluginSlot *device(Session &, Address);
std::optional<Address> locate(const Session &, const juce::String &trackId, const juce::String &instanceId);
std::vector<ParameterLane> &lanes(Session &, int track);
ParameterLane *findLane(Session &, int track, const juce::String &laneId);
void writePoint(ParameterLane &, double beat, float value, std::optional<double> overwriteFrom = {});
} // namespace studio::automation
