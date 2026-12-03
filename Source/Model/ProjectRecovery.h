#pragma once

#include "Session.h"

namespace studio::projectRecovery
{
struct FileState
{
    juce::File file;
    juce::int64 bytes = -1;
    juce::Time modified;
    juce::uint64 identity = 0;

    static FileState capture(const juce::File&);
    bool present() const { return bytes > 0; }
    bool matchesDisk() const;
};

juce::File snapshotFile(const juce::File& baseline);
juce::Result stage(const Session&, const FileState& baseline, const juce::File& temporary);
juce::Result publish(const FileState& baseline, const FileState& previous, const juce::File& temporary);
juce::Result load(const FileState& baseline, const FileState& snapshot, Session&);
bool remove(const FileState& baseline, const FileState& snapshot);
}
