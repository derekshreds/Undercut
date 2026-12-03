#pragma once
#include "../Model/ClipBatch.h"
#include "ClipLevels.h"

namespace studio::clipConsolidation
{
// Owns the new WAVs and the saved originals until the workstation accepts the edit.
class Batch final
{
public:
    explicit Batch(clipBatch::Print edit = clipBatch::Print::consolidate) : operation(edit) {}
    ~Batch();
    juce::Result prepare(const Session &, const clipBatch::Selection &, const clipLevels::Cancel & = {});
    juce::Result publish(const Session &current, Session &next, clipBatch::Selection &created);
    void keep() noexcept { committed = true; }

private:
    struct Source
    {
        juce::String id, recipe, group;
        std::uint64_t stamp = 0;
    };
    struct Lane
    {
        juce::String trackId, file;
        std::vector<Source> sources;
    };
    bool stillCurrent(const Session &) const;
    const clipBatch::Print operation;
    std::vector<Lane> lanes;
    juce::Range<double> span;
    juce::String groupId;
    juce::File project, staging, destination, version;
    bool ready = false, published = false, committed = false;
    JUCE_DECLARE_NON_COPYABLE(Batch)
};
}
