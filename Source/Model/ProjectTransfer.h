#pragma once
#include "ProjectMedia.h"
#include "../Engine/Engine.h"

namespace studio::projectTransfer
{
struct OpeningReview
{
    juce::StringArray unavailableDevices, recoveryEntries;
    bool incomplete = false;
};
juce::Result reviewOpening(const juce::File& archive, const juce::Array<juce::PluginDescription>& catalog,
                           OpeningReview&, const projectMedia::Cancel& = {}, const projectMedia::Progress& = {});
juce::Result pack(const Session&, const std::vector<ProjectDevice>&, const juce::File& newArchive,
                  bool includeExports = true, bool allowMissing = false,
                  const projectMedia::Cancel& = {}, const projectMedia::Progress& = {});
juce::Result unpack(const juce::File& archive, const juce::File& newFolder, juce::File& manifest,
                    const projectMedia::Cancel& = {}, const projectMedia::Progress& = {});
juce::Result copyProject(const Session& snapshot, const juce::File& newFolder, juce::File& manifest,
                         const projectMedia::Cancel& = {}, const projectMedia::Progress& = {});
juce::Result verify(const juce::File& archive);
}
