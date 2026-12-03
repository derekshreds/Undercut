#pragma once
#include "Render.h"
#include "../Model/Freeze.h"

namespace studio::freezeRender
{
struct Playback
{
    struct Stamp
    {
        juce::File file;
        juce::int64 bytes = 0;
        juce::Time modified;
        juce::uint64 id = 0;
    };
    struct OutputAudio
    {
        Stamp audioStamp,leadStamp;
        std::shared_ptr<juce::MemoryMappedAudioFormatReader> audio,lead;
    };
    std::map<int,OutputAudio> outputs;
    juce::File project;
    TrackFreeze receipt;
    Stamp mainStamp, keyStamp, mainLeadStamp, keyLeadStamp;
    std::shared_ptr<juce::MemoryMappedAudioFormatReader> main, key, mainLead, keyLead;
    bool matches(const juce::File&, const TrackFreeze&) const;
};
// sealed=true is used only immediately after atomic publication of the newly hashed files.
juce::Result open(const juce::File& project, const TrackFreeze&, bool sealed, std::shared_ptr<const Playback>&);
struct Plan
{
    TrackFreeze state;
    int index = -1, bars = 1;
};
juce::Result plan(const Session&, const juce::String& trackId, int insertCount, double rate, double tailSeconds,
                  Plan&, const freeze::Cancel&);
juce::Result build(const Session&, const Plan&, juce::AudioFormatManager&, juce::AudioPluginFormatManager&,
                   const juce::KnownPluginList&, std::unique_ptr<RenderGraph>&);
juce::Result write(const Session&, const Plan&, RenderGraph&, TrackFreeze&, const freeze::Cancel& cancel,
                   const std::function<void(float)>& progress = {});
} // namespace studio::freezeRender
