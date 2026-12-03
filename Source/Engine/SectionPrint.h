#pragma once
#include "../Model/Session.h"
#include <unordered_map>

namespace studio::sectionPrint
{
struct Region
{
    SongSection section;
    double startBeat=0., endBeat=0.;
    std::int64_t firstFrame=0, endFrame=0; // Relative to the exported master. Final region owns the tail.
};
std::vector<Region> regions(const Session&, bool loop);
std::unordered_map<juce::String,juce::String> waveCues(const Session&, bool loop);

class Batch
{
public:
    juce::Result begin(const Session&, bool loop, const juce::File& newFolder);
    juce::File masterFile() const {return staging.getChildFile("Continuous master.wav");}
    juce::Result finish();
    ~Batch();
private:
    juce::File staging, destination;
    juce::String project;
    std::vector<Region> cuts;
    int rate=0, bits=0;
    std::int64_t tail=0;
    JUCE_DECLARE_NON_COPYABLE(Batch)
public:
    Batch() = default;
};
}
