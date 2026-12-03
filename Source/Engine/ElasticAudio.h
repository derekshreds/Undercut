#pragma once
#include "../Model/Session.h"
#include <functional>
#include <map>
#include <memory>
namespace juce
{
class MemoryMappedAudioFormatReader;
}
namespace studio::elasticAudio
{
using Cancel = std::function<bool()>;
struct Asset
{
    juce::File file, sourceFile;
    double originSeconds = 0;
    std::shared_ptr<juce::MemoryMappedAudioFormatReader> audio, source;
};
// Scoped to one fresh graph/export transaction. Shared source media are
// byte-verified once, even when dozens of clips reference the same take.
struct SourceHashes
{
    struct Receipt
    {
        juce::int64 bytes;
        juce::Time modified;
        juce::uint64 id;
        juce::String digest;
    };
    std::map<juce::String, Receipt> files;
};
struct Snapshot
{
    struct SourceStamp
    {
        juce::File file;
        juce::int64 bytes = 0;
        juce::Time modified;
        juce::uint64 id = 0;
    };
    struct Entry
    {
        juce::String recipe;
        Asset asset;
        std::vector<SourceStamp> sources;
    };
    std::map<juce::String, Entry> entries;
    const Asset* find(const Session&, const Clip&) const;
    void remember(const Session&, const Clip&, const Asset&);
};
bool needsPreparation(const Clip&, const ConductorMap&);
juce::Result sourceBounds(const Session&, const Clip&, juce::Range<double>&);
juce::Result prepare(const Session&, const ConductorMap&, const Clip&, Asset&, const Cancel& cancel = {},
                     SourceHashes* hashes = nullptr);
juce::Result prepareTransient(const Session&, const ConductorMap&, const Clip&, Asset&, const juce::File& cacheDirectory,
                              const Cancel& cancel = {}, SourceHashes* hashes = nullptr);
juce::Result prepareRate(Asset&, double, const Cancel& cancel = {});
juce::Result stage(const Session&, const Cancel& cancel = {}, Snapshot* snapshot = nullptr,
                   double deviceRate = 0);
juce::Result stage(const Session&, const Cancel&, Snapshot*, double deviceRate, const juce::File& cacheDirectory);
} // namespace studio::elasticAudio
