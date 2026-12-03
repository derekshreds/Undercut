#pragma once
#include "FactorySound.h"

namespace studio::keyedDuck
{
inline juce::Result insertKickRoom(Session& session, int destination, const juce::String& source, int& slot)
{
    if (source.isEmpty() || !juce::isPositiveAndBelow(destination, int(session.tracks.size())) ||
        source == session.tracks[size_t(destination)].id ||
        !canSidechainFrom(session, destination, source))
        return juce::Result::fail("Choose a different channel that can feed this sidechain.");

    auto effect = factorySound::patch("pulse-duck", "Kick Room", {{"depth", 6.8f}, {"duckBelowHz", 145.f}});
    if (effect.state.isEmpty())
        return juce::Result::fail("Could not prepare the Kick Room insert.");
    effect.sidechainTrackId = source;
    auto& inserts = session.tracks[size_t(destination)].inserts;
    inserts.push_back(std::move(effect));
    slot = int(inserts.size()) - 1;
    return juce::Result::ok();
}
}
