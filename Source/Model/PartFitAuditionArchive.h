#pragma once

#include <juce_core/juce_core.h>
#include <array>
#include <optional>
#include <vector>

namespace studio::partFitAuditionArchive
{
inline constexpr auto directory = "Comparisons/Part fit auditions";
inline constexpr auto format = "Undercut part fit audition";

struct PlacedFit
{
    juce::String trackId, clipId, fingerprint;
    bool operator==(const PlacedFit& other) const noexcept
    {
        return trackId == other.trackId && clipId == other.clipId && fingerprint == other.fingerprint;
    }
    bool operator!=(const PlacedFit& other) const noexcept { return !(*this == other); }
};

struct Print
{
    juce::File file;
    juce::String label, sha256;
    juce::int64 bytes = 0;
    juce::uint64 fileId = 0;
    juce::Time modified;
    juce::var recipe;
    std::optional<PlacedFit> placed;
    bool matchesDisk() const;
};

struct Entry
{
    juce::File receipt;
    std::array<Print, 2> sides;
    juce::Range<double> seconds;
    juce::Time saved;
    juce::String destination;
    double rate = 0.;
    juce::int64 frames = 0;
};

bool isReceiptPath(const juce::String& relative);
juce::Result save(const juce::File& project, Entry input);
juce::Result describe(const juce::File& project, const juce::File& receipt, Entry&);
juce::Result reopen(const juce::File& project, const juce::File& receipt, Entry&);
std::vector<Entry> library(const juce::File& project);
} // namespace studio::partFitAuditionArchive
