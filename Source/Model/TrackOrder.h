#pragma once

#include "Session.h"
#include <algorithm>
#include <optional>

namespace studio::trackOrder
{
inline int index(const Session& session, const juce::String& id)
{
    const auto track = std::find_if(session.tracks.begin(), session.tracks.end(),
                                   [&](const Track& item) { return item.id == id; });
    return track == session.tracks.end() ? -1 : int(track - session.tracks.begin());
}

struct Move
{
    int from, to;
};

// An empty destination means after the last track. All routing identities stay on their tracks.
inline std::optional<Move> before(const Session& session, const juce::String& source, const juce::String& destination)
{
    const int from = index(session, source);
    const int gap = destination.isEmpty() ? int(session.tracks.size()) : index(session, destination);
    if (from < 0 || gap < 0) return {};
    return Move{from, gap - (gap > from ? 1 : 0)};
}

inline void apply(Session& session, Move move)
{
    auto begin = session.tracks.begin();
    if (move.from < move.to) std::rotate(begin + move.from, begin + move.from + 1, begin + move.to + 1);
    else if (move.from > move.to) std::rotate(begin + move.to, begin + move.from, begin + move.from + 1);
}

inline std::optional<juce::String> step(const Session& session, int source, int amount)
{
    const int destination = source + amount, count = int(session.tracks.size());
    if ((amount != -1 && amount != 1) || !juce::isPositiveAndBelow(source, count) ||
        !juce::isPositiveAndBelow(destination, count)) return {};
    const int gap = destination + (amount > 0 ? 1 : 0);
    return gap < count ? session.tracks[size_t(gap)].id : juce::String{};
}
}
