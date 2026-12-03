#pragma once
#include "Session.h"

namespace studio::freeze
{
using Cancel = std::function<bool()>;

bool prefixMatches(const Track &) noexcept;
bool ownsSlot(const Track &, int slot) noexcept;
void thaw(Track &) noexcept;
juce::Result thaw(Session &, int trackIndex);
// Authored state only; safe to use on edit/refresh without accessing a media file.
juce::String fingerprint(const Session &, int trackIndex, int insertCount);
bool isStale(const Session &, int trackIndex);

// Worker operations. All return failure without partially replacing their output.
juce::Result makeState(const Session &, int trackIndex, int insertCount, int sampleRate,
                       std::int64_t startFrame, std::int64_t frames, TrackFreeze &, const Cancel & = {});
juce::Result checkSources(const juce::File &project, const TrackFreeze &, const Cancel & = {});
juce::Result sealStaged(const juce::File &stagingFolder, TrackFreeze &, const Cancel & = {});
juce::Result sealMedia(const juce::File &project, TrackFreeze &, const Cancel & = {});
juce::Result verifyMedia(const juce::File &project, const TrackFreeze &, const Cancel & = {});
// Resolves a project-relative freeze destination, also before its directory or file exists.
juce::Result resolveFile(const juce::File &project, const TrackFreeze &, bool key, juce::File &);
juce::Result validate(const Track &);
juce::String outputName(int bus,bool lead);
juce::Result resolveOutput(const juce::File& project,const TrackFreeze&,int bus,bool lead,juce::File&);
juce::String leadName(const TrackFreeze&,bool key);
juce::Result resolveLead(const juce::File& project,const TrackFreeze&,bool key,juce::File&);
juce::Result validateDescriptor(const TrackFreeze &);
juce::var encode(const TrackFreeze &);
juce::Result decode(const juce::var &, TrackFreeze &);
juce::Result decode(const juce::var &, Track &);
} // namespace studio::freeze
