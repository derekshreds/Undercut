#pragma once

#include "InstrumentOutputs.h"
#include "MidiBindings.h"
#include "PartFit.h"
#include <algorithm>
#include <iterator>
#include <map>

namespace studio::trackDuplicate
{
inline bool available(const Track& track) noexcept
{
    return track.type == "audio" || track.type == "midi";
}

namespace detail
{
using Ids = std::map<juce::String, juce::String>;

inline juce::String newId(const juce::String& original, Ids& ids)
{
    auto [entry, inserted] = ids.try_emplace(original);
    if (inserted) entry->second = juce::Uuid().toString();
    return entry->second;
}

inline void followCopy(juce::String& original, const Ids& copies)
{
    if (const auto found = copies.find(original); found != copies.end()) original = found->second;
}

template <class Take, class Range>
void copyTakeIds(std::vector<Take>& takes, std::vector<Range>& ranges)
{
    Ids copies;
    for (auto& take : takes) take.id = newId(take.id, copies);
    for (auto& range : ranges) followCopy(range.takeId, copies);
}

inline juce::String uniqueName(juce::String base, juce::StringArray& names)
{
    auto name = base;
    for (int number = 2; names.contains(name, true); ++number)
        name = base + " " + juce::String(number);
    names.add(name);
    return name;
}
}

// Build a new layout without editing the source session or creating duplicate project media.
inline juce::Result make(const Session& original, const juce::String& trackId, bool includePerformance,
                         Session& draft, juce::String& newTrackId)
{
    using namespace juce;
    const auto source = std::find_if(original.tracks.begin(), original.tracks.end(),
                                     [&](const auto& track) { return track.id == trackId; });
    if (source == original.tracks.end() || !available(*source))
        return Result::fail("Select an audio or instrument track to duplicate.");

    const int index = int(source - original.tracks.begin());
    auto indices = instrumentOutputs::children(original, trackId);
    indices.insert(indices.begin(), index);
    detail::Ids tracks, groups;
    std::map<String, int> groupSizes;
    for (const int member : indices)
    {
        const auto& track = original.tracks[size_t(member)];
        detail::newId(track.id, tracks);
        for (const auto& clip : track.clips)
            if (clip.clipGroupId.isNotEmpty()) ++groupSizes[clip.clipGroupId];
    }
    StringArray names;
    for (const auto& track : original.tracks) names.add(track.name);
    const auto copyName = detail::uniqueName(source->name + " copy", names);
    std::vector<Track> copies;
    copies.reserve(indices.size());
    for (const int member : indices)
    {
        auto track = original.tracks[size_t(member)];
        detail::followCopy(track.id, tracks);
        detail::followCopy(track.instrumentSourceId, tracks);
        detail::followCopy(track.outputId, tracks);
        if (member == index) track.name = copyName;
        else
        {
            const auto prefix = source->name + " / ";
            const auto label = track.name.startsWith(prefix) ? copyName + " / " + track.name.substring(prefix.length())
                                                              : track.name + " copy";
            track.name = detail::uniqueName(label, names);
        }
        track.armed = track.solo = false;
        track.freeze.reset();

        detail::Ids devices;
        auto copyDevice = [&](PluginSlot& plugin) {
            plugin.instanceId = detail::newId(plugin.instanceId, devices);
            detail::followCopy(plugin.sidechainTrackId, tracks);
            plugin.midiBindings.clear(); // An external CC has one owner per project.
        };
        copyDevice(track.instrumentPlugin);
        for (auto& device : track.inserts) copyDevice(device);
        for (auto& device : track.postFx) copyDevice(device);

        for (auto& send : track.sends) detail::followCopy(send.targetId, tracks);
        if (includePerformance)
        {
            track.mute = true;
            detail::Ids fades;
            for (auto& clip : track.clips)
            {
                clip.id = Uuid().toString();
                partFit::rebindPlacement(clip);
                if (clip.clipGroupId.isNotEmpty())
                    clip.clipGroupId = groupSizes[clip.clipGroupId] > 1 ? detail::newId(clip.clipGroupId, groups) : String{};
                for (auto* fade : {&clip.gain.fadeIn, &clip.gain.fadeOut})
                    if (fade->pairId.isNotEmpty()) fade->pairId = detail::newId(fade->pairId, fades);
                detail::copyTakeIds(clip.takes, clip.compRanges);
                detail::copyTakeIds(clip.midiComp.takes, clip.midiComp.ranges);
            }
            for (auto& lane : track.parameterLanes)
            {
                lane.id = Uuid().toString();
                lane.instanceId = detail::newId(lane.instanceId, devices);
            }
        }
        else
        {
            track.clips.clear();
            track.automation.clear();
            track.panAutomation.clear();
            track.parameterLanes.clear();
            for (auto& send : track.sends)
            {
                send.automation.clear();
                send.balanceAutomation.clear();
            }
        }
        copies.push_back(std::move(track));
    }

    auto changed = original;
    auto position = changed.tracks.begin() + index + 1;
    while (position != changed.tracks.end() && position->instrumentSourceId == trackId) ++position;
    changed.tracks.insert(position, std::make_move_iterator(copies.begin()), std::make_move_iterator(copies.end()));
    std::vector<int> renderOrder;
    if (auto valid = channelRenderOrder(changed, renderOrder); valid.failed()) return valid;
    if (auto valid = midiMap::validate(changed); valid.failed()) return valid;
    newTrackId = tracks.at(trackId);
    draft = std::move(changed);
    return Result::ok();
}
}
