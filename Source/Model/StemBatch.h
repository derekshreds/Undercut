#pragma once
#include "PublishFile.h"
#include "Session.h"
#include "StemManifest.h"
#include "Timeline.h"
#include <numeric>

namespace studio
{
// Render an entire aligned stem set into a private sibling directory. Reveal the set only after
// all its WAVs and their track map are complete. An existing user destination always wins a race.
class StemBatch
{
  public:
    StemBatch() = default;
    juce::Result begin(const Session &session, juce::File finalDirectory, bool masterFeeds, bool loop)
    {
        destination = std::move(finalDirectory);
        masterSet = masterFeeds;
        if (destination == juce::File{} || destination.exists())
            return juce::Result::fail("Choose a new directory for the stem set.");
        if (masterFeeds)
            tracks = masterFeedTracks(session);
        else
        {
            tracks.resize(session.tracks.size());
            std::iota(tracks.begin(), tracks.end(), 0);
        }
        if (tracks.empty())
            return juce::Result::fail("This project has no channels to export.");
        if (auto made = destination.getParentDirectory().createDirectory(); made.failed())
            return made;
        staging = destination.getSiblingFile(".pending-stems-" + juce::Uuid().toString());
        if (auto made = staging.createDirectory(); made.failed())
            return made;
        auto info = std::make_unique<juce::DynamicObject>();
        auto range = timeline::bounds(session, loop);
        info->setProperty("project", session.name);
        info->setProperty("stemSet", masterFeeds ? "master-feeds" : "channels");
        const ConductorMap clock(session);
        info->setProperty("bpm",clock.tempoAt(range.getStart()));
        info->setProperty("conductor",conductorSettings(session));
        info->setProperty("initialBpm",session.bpm);
        info->setProperty("rangeStartSeconds",clock.beatToSeconds(range.getStart()));
        info->setProperty("rangeEndSeconds",clock.beatToSeconds(range.getEnd()));
        info->setProperty("rangeStartBeat", range.getStart());
        info->setProperty("rangeEndBeat", range.getEnd());
        info->setProperty("tailSeconds", session.exportTailSeconds);
        info->setProperty("sampleRate", session.renderRate);
        info->setProperty("bitDepth", session.renderBits);
        info->setProperty("masterProcessingIncluded", false);
        juce::Array<juce::var> map;
        for (int index : tracks)
        {
            const auto &track = session.tracks[size_t(index)];
            auto name = juce::File::createLegalFileName(track.name).trim().substring(0, 100);
            const auto filename = juce::String(index + 1).paddedLeft('0', 2) + " " +
                                  (name.isEmpty() ? "Channel" : name) + ".wav";
            names.add(filename);
            auto entry = std::make_unique<juce::DynamicObject>();
            entry->setProperty("index", index + 1);
            entry->setProperty("id", track.id);
            entry->setProperty("name", track.name);
            entry->setProperty("type", track.type);
            entry->setProperty("outputId", track.outputId);
            entry->setProperty("file", filename);
            map.add(juce::var(entry.release()));
        }
        info->setProperty("tracks", map);
        if (masterSet)
            info->setProperty("preMasterReference", "Reference/Pre-master.wav");
        manifest = juce::var(info.release());
        return juce::Result::ok();
    }
    ~StemBatch()
    {
        if (staging != juce::File{} && staging.isDirectory())
            staging.deleteRecursively();
    }
    int size() const
    {
        return int(tracks.size());
    }
    int track(int i) const
    {
        return tracks.at(size_t(i));
    }
    juce::File wav(int i) const
    {
        return staging.getChildFile(names[i]);
    }
    bool isMasterSet() const
    {
        return masterSet;
    }
    juce::File reference() const
    {
        return staging.getChildFile("Reference/Pre-master.wav");
    }
    void setPeak(int i, float peak)
    {
        auto entries = manifest.getProperty("tracks", {});
        if (auto *entry = entries[i].getDynamicObject())
            entry->setProperty("samplePeakLinear", peak);
    }
    void setPremasterPeak(float peak)
    {
        auto *info = manifest.getDynamicObject();
        info->setProperty("preMasterSamplePeakLinear", peak);
        info->setProperty("sameRenderPass", true);
    }
    juce::Result publish(const std::function<bool()>& cancel = {})
    {
        for (const auto &name : names)
            if (staging.getChildFile(name).getSize() <= 44)
                return juce::Result::fail("A required stem is missing: " + name);
        if (masterSet && reference().getSize() <= 44)
            return juce::Result::fail("Missing pre-master reference print.");
        auto entries = manifest.getProperty("tracks", {});
        for (int index = 0; index < size(); ++index)
        {
            stemManifest::AudioIdentity identity;
            if (auto result = stemManifest::fingerprint(wav(index), identity, cancel); result.failed()) return result;
            stemManifest::writeIdentity(*entries[index].getDynamicObject(), identity);
        }
        auto& document = *manifest.getDynamicObject();
        document.setProperty(stemManifest::identityVersion, 1);
        if (masterSet)
        {
            stemManifest::AudioIdentity identity;
            if (auto result = stemManifest::fingerprint(reference(), identity, cancel); result.failed()) return result;
            juce::DynamicObject::Ptr entry = new juce::DynamicObject;
            stemManifest::writeIdentity(*entry, identity);
            document.setProperty("referenceAudio", juce::var(entry.get()));
        }
        if (cancel && cancel()) return juce::Result::fail("Stem export canceled.");
        if (!staging.getChildFile("Stems.json").replaceWithText(juce::JSON::toString(manifest, false) + "\n"))
            return juce::Result::fail("Could not write the stem set's track map.");
        if (cancel && cancel()) return juce::Result::fail("Stem export canceled.");
        if (!publishNewFile(staging, destination))
            return juce::Result::fail("Could not publish the completed stem set at the new path.");
        staging = juce::File{};
        return juce::Result::ok();
    }

  private:
    juce::File destination, staging;
    std::vector<int> tracks;
    juce::StringArray names;
    juce::var manifest;
    bool masterSet = false;
    JUCE_DECLARE_NON_COPYABLE(StemBatch)
};
} // namespace studio
