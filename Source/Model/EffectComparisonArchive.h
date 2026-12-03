#pragma once
#include <juce_core/juce_core.h>
#include <array>
#include <vector>

namespace studio::effectComparisonArchive
{
inline constexpr auto directory = "Comparisons/Effect settings";
struct Entry
{
    juce::File receipt;
    juce::String title, trackId, instanceId, context, deviceIdentifier, classId;
    juce::Time saved;
    juce::Range<double> beats, seconds;
    double rate = 0.;
    int version = 1;
    std::array<juce::String, 2> settingsSha256, printSha256;
    std::array<juce::File, 2> prints, settingsFiles;
    std::array<juce::String, 2> settings;
};

juce::Result save(const juce::File& project, Entry input, Entry& saved);
juce::Result describe(const juce::File& project, const juce::File& receipt, Entry&);
juce::Result reopen(const juce::File& project, const juce::File& receipt, Entry&);
std::vector<Entry> library(const juce::File& project);
}
