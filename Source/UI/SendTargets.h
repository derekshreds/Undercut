#pragma once
#include "../Model/Session.h"
#include <cmath>

namespace studio::sendsUI
{
inline Track *channel(Session &session, const juce::String &id)
{
    auto it =
        std::find_if(session.tracks.begin(), session.tracks.end(), [&](const Track &t) { return t.id == id; });
    return it == session.tracks.end() ? nullptr : &*it;
}
inline Send *route(Track *t, const juce::String &id)
{
    if (!t)
        return nullptr;
    auto it = std::find_if(t->sends.begin(), t->sends.end(), [&](const Send &s) { return s.targetId == id; });
    return it == t->sends.end() ? nullptr : &*it;
}
inline juce::Result planSharedSend(const Session& session, const juce::StringArray& sources,
                                   const juce::String& destination, juce::StringArray& missing)
{
    if (sources.size() < 2) return juce::Result::fail("Select two or more channels for a shared send.");
    juce::StringArray seen, next;
    for (const auto& id : sources)
    {
        const auto track = std::find_if(session.tracks.begin(), session.tracks.end(), [&](const Track& item) {
            return item.id == id;
        });
        if (id.isEmpty() || seen.contains(id) || track == session.tracks.end())
            return juce::Result::fail("A channel in the selection is unavailable.");
        seen.add(id);
        if (std::any_of(track->sends.begin(), track->sends.end(), [&](const Send& send) { return send.targetId == destination; }))
            continue;
        if (!canSendTo(session, id, destination))
            return juce::Result::fail("The return cannot receive a send from " + track->name + ".");
        next.add(id);
    }
    if (next.isEmpty()) return juce::Result::fail("Every selected channel already has a send to this return.");
    missing = std::move(next);
    return juce::Result::ok();
}

inline juce::Result addSharedSend(Session& session, const juce::StringArray& sources, const juce::String& destination,
                                  float gain, bool preFader, int& added)
{
    if (!std::isfinite(gain) || gain < 0.f || gain > 2.f) return juce::Result::fail("Choose a valid send gain.");
    juce::StringArray missing;
    if (auto planned = planSharedSend(session, sources, destination, missing); planned.failed()) return planned;
    for (const auto& id : missing)
        channel(session, id)->sends.push_back({destination, gain, preFader, true});
    added = missing.size();
    return juce::Result::ok();
}
inline juce::String laneId(const juce::String &target)
{
    return "send:" + target;
}
inline juce::String balanceLaneId(const juce::String& target)
{
    return "send-balance:" + target;
}
inline bool isBalanceLane(const juce::String& lane)
{
    return lane.startsWith("send-balance:");
}
inline Send *automationRoute(Track *track, const juce::String &lane)
{
    if (isBalanceLane(lane))
        return route(track, lane.fromFirstOccurrenceOf(":", false, false));
    return lane.startsWith("send:") ? route(track, lane.substring(5)) : nullptr;
}
} // namespace studio::sendsUI
