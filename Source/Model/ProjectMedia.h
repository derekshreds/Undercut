#pragma once
#include "Session.h"
#include <cstdint>
#include <functional>
#include <vector>

namespace studio::projectMedia
{
inline constexpr const char* indexName = "ProjectMedia.json";
enum class Status { verified, unindexed, missing, changed, unsafe };
struct Entry
{
    juce::String path, role, expectedSha256, actualSha256, detail;
    std::int64_t expectedBytes = -1, bytes = -1;
    bool playback = false, optional = false;
    Status status = Status::unindexed;
    juce::StringArray usedBy;
    bool current = false; // Direct reference in the open arrangement, including retained takes/artwork.
};
struct Audit
{
    juce::File project;
    juce::String manifestName;
    bool indexed = false;
    std::vector<Entry> entries;
    juce::StringArray warnings;
    juce::String indexFingerprint;
};
struct Match
{
    juce::String path;
    juce::File file;
    juce::String sha256;
    std::int64_t bytes = -1;
    bool exact = false;
};
struct LegacyTakeRecord
{
    juce::MemoryBlock bytes;
    bool rejected = false, previousRejected = false;
};
using Cancel = std::function<bool()>;
using Progress = std::function<void(const juce::String&, std::int64_t done, std::int64_t total)>;
juce::String statusName(Status);
bool portablePath(const juce::String& relative);
juce::Result resolvePath(const juce::File& project, const juce::String& relative, juce::File&);
// Recognize only the old inline rejection rewrite and return bytes proven against the recorded original.
juce::Result recoverLegacyTakeRecord(const juce::File& project, const Entry&, LegacyTakeRecord&);
juce::Result scan(const Session&, Audit&, const Cancel& = {}, const Progress& = {});
// Explicit checkpoint enrolls present unindexed files. Existing pins always survive missing or altered media.
juce::Result writeIndex(const Session&, const Audit&, const Cancel& = {}, const Progress& = {});
juce::var encodeIndex(const Audit&, bool includeOptional = true);
juce::Result writeIndexCopy(const Audit&, const juce::File& newOutput, bool includeOptional = true);
juce::Result search(const Audit&, const std::vector<juce::File>& roots, std::vector<Match>&,
                    const Cancel& = {}, const Progress& = {});
// Each verified original is installed atomically. Completed paths remain available in restored on cancellation.
juce::Result restoreExact(const Audit&, const std::vector<Match>& chosen, juce::StringArray& restored,
                          const Cancel& = {}, const Progress& = {});
// Collects a chosen legacy substitute under a fresh path, then publishes a separate session beside the original.
juce::Result recoverLegacy(const Session&, const Entry&, const juce::File& chosen, Session& newVersion,
                           const Cancel& = {}, const Progress& = {});
} // namespace studio::projectMedia
