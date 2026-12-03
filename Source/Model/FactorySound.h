#pragma once
#include "Session.h"
#include "Builtins.h"

namespace studio::factorySound
{
using namespace juce;
using Setting = std::pair<const char *, float>;
inline PluginSlot patch(const char *device, const char *programme, std::initializer_list<Setting> edits = {})
{
    PluginSlot slot;
    slot.identifier = device;
    auto p = createBuiltin(device);
    if (!p)
        return slot;
    if (*programme)
    {
        int i = 0;
        while (i < p->getNumPrograms() && p->getProgramName(i) != programme)
            ++i;
        if (i == p->getNumPrograms())
            return slot;
        p->setCurrentProgram(i);
    }
    for (auto [id, value] : edits)
    {
        RangedAudioParameter *parameter = nullptr;
        for (auto *item : p->getParameters())
            if (auto *ranged = dynamic_cast<RangedAudioParameter *>(item);
                ranged && ranged->getParameterID() == id)
            {
                parameter = ranged;
                break;
            }
        if (!parameter)
            return slot;
        parameter->setValueNotifyingHost(parameter->convertTo0to1(value));
    }
    MemoryBlock data;
    p->getStateInformation(data);
    slot.state = data.toBase64Encoding();
    return slot;
}
inline bool lane(Track &t, const PluginSlot &device, const char *id, const std::vector<Point> &authored)
{
    auto p = createBuiltin(device.identifier);
    if (!p || authored.empty())
        return false;
    for (auto *item : p->getParameters())
        if (auto *parameter = dynamic_cast<RangedAudioParameter *>(item);
            parameter && parameter->getParameterID() == id)
        {
            ParameterLane l;
            l.instanceId = device.instanceId;
            l.deviceName = p->getName();
            l.parameterId = id;
            l.parameterIndex = parameter->getParameterIndex();
            l.parameterName = parameter->getName(128);
            l.initialValue = parameter->convertTo0to1(authored.front().value);
            for (auto point : authored)
            {
                point.value = parameter->convertTo0to1(point.value);
                l.points.push_back(point);
            }
            t.parameterLanes.push_back(std::move(l));
            return true;
        }
    return false;
}
} // namespace studio::factorySound
