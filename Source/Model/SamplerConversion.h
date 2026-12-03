#pragma once
#include "SamplerSlices.h"
#include "Session.h"

namespace studio::samplerConversion
{
inline constexpr auto chromaticReceiptFile = "Instrument.json";
inline constexpr auto chromaticReceiptFormat = "Undercut chromatic instrument";
inline constexpr auto kitReceiptFile = "Kit.json";
inline constexpr auto kitReceiptFormat = "Undercut Meridian pad kit";
inline constexpr auto maxKitPads = samplerSlices::maxKitPads;
inline constexpr int firstKitNote = 36;
struct Source
{
    juce::String name,trackId,clipId;
    Session clock;
    Clip clip;
    std::uint64_t fingerprint=0;
};
struct PadInput
{
    Source source;
    juce::File printed;
    samplerSlices::Plan plan;
    juce::Range<juce::int64> frames;
    juce::String name;
};
juce::Result fromClip(const Session&,int track,int clip,Source&);
juce::Result fromTake(const Session&,const juce::File& localAudio,const juce::String& name,double beat,Source&);
juce::Result print(const Source&,const juce::File& fresh,const samplerSlices::Cancel& = {});
using samplerSlices::estimateChromaticPitch;
juce::Result insertChromatic(Session&, const Source&, const juce::File& printed, const samplerSlices::Plan&,
                             const samplerSlices::ChromaticSettings&, int& firstNew, juce::File& collection,
                             const samplerSlices::Cancel& = {});
juce::Result insertPadKit(Session&, const juce::String& kitName, const std::vector<PadInput>&,
                          int& firstNew, juce::File& collection, const samplerSlices::Cancel& = {});
// Publish project-local audio, score and slice boundaries. Install the tracks only after all files are ready.
juce::Result insert(Session& current,const Source&,const juce::File& printed,const samplerSlices::Plan&,
                    std::vector<Track> pages,bool muteOriginal,int& firstNew,juce::File& collection);
}
