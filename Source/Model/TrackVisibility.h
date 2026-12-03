#pragma once

#include "Session.h"
#include <map>

namespace studio::trackVisibility
{
// The arranger follows the output tree only. Sends and sidechains are separate
// paths, and never hide a track.
class Rows final
{
  public:
    Rows() = default;
    explicit Rows(const Session& session) : lanes(session.tracks.size())
    {
        std::map<juce::String, int> groups;
        for (int i = 0; i < int(session.tracks.size()); ++i)
            if (const auto& track = session.tracks[size_t(i)]; track.type == "group") groups.emplace(track.id, i);
        for (size_t i = 0; i < lanes.size(); ++i)
        {
            const auto group = groups.find(session.tracks[i].outputId);
            if (group == groups.end() || group->second == int(i)) continue;
            lanes[i].parent = group->second;
            lanes[size_t(group->second)].hasInputs = true;
        }

        // Walk each group chain once. The outer folded ancestor is the visible
        // row to focus when more than one ancestor is folded.
        std::vector<char> marked(lanes.size());
        std::vector<int> chain;
        for (int index = 0; index < int(lanes.size()); ++index)
        {
            for (int at = index; at >= 0 && marked[size_t(at)] == 0; at = lanes[size_t(at)].parent)
            {
                marked[size_t(at)] = 1;
                chain.push_back(at);
            }
            while (!chain.empty())
            {
                const auto at = size_t(chain.back());
                chain.pop_back();
                auto& lane = lanes[at];
                const auto parent = lane.parent;
                if (parent >= 0 && marked[size_t(parent)] == 2)
                    lane.hiddenBy = lanes[size_t(parent)].hiddenBy >= 0 ? lanes[size_t(parent)].hiddenBy
                        : session.tracks[size_t(parent)].groupInputsFolded ? parent : -1;
                marked[at] = 2;
            }
        }
    }

    bool visible(int index) const { return valid(index) && lanes[size_t(index)].hiddenBy < 0; }
    int visibleIndex(int index) const
    {
        if (!valid(index)) return -1;
        const auto hiddenBy = lanes[size_t(index)].hiddenBy;
        return hiddenBy >= 0 ? hiddenBy : index;
    }
    bool hasInputs(int index) const { return valid(index) && lanes[size_t(index)].hasInputs; }
    void reveal(Session& session, int index) const
    {
        if (!valid(index) || lanes.size() != session.tracks.size()) return;
        auto parent = lanes[size_t(index)].parent;
        for (size_t i = 0; parent >= 0 && i < lanes.size(); ++i)
        {
            session.tracks[size_t(parent)].groupInputsFolded = false;
            parent = lanes[size_t(parent)].parent;
        }
    }

  private:
    struct Lane { int parent = -1, hiddenBy = -1; bool hasInputs = false; };
    bool valid(int index) const { return juce::isPositiveAndBelow(index, int(lanes.size())); }
    std::vector<Lane> lanes;
};

inline void restoreFolds(Session& session, const Session& snapshot)
{
    std::map<juce::String, bool> saved;
    for (const auto& track : snapshot.tracks)
        if (track.type == "group") saved.emplace(track.id, track.groupInputsFolded);
    for (auto& track : session.tracks)
        if (track.type == "group")
            if (const auto found = saved.find(track.id); found != saved.end()) track.groupInputsFolded = found->second;
}
} // namespace studio::trackVisibility
