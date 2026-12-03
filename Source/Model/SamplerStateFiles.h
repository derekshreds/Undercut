#pragma once
#include <juce_core/juce_core.h>
#include <memory>
#include <vector>

namespace studio
{
struct Session;
struct SamplerStateRef
{
    juce::String sha256;
    int bytes = 0;
    std::vector<juce::String> parts;
};
namespace samplerFiles
{
constexpr int blockBytes=256*1024;
juce::String pathFor(const juce::String& hash);
juce::Result decodeRef(const juce::var&, std::shared_ptr<const SamplerStateRef>&);
juce::var encodeRef(const SamplerStateRef&);
juce::Result read(const juce::File& project,const SamplerStateRef&,juce::MemoryBlock& bytes);
// Writes immutable PCM/state pages and replaces large in-memory state only in the supplied disk copy.
juce::Result collect(Session& diskCopy,const juce::File& project);
void hydrate(Session&,const juce::File& project);
void inlineAvailable(Session&);
}
}
