#pragma once
#include "../Model/Session.h"
namespace studio::lyria
{
inline constexpr int maxScoreCharacters = 7200;
// A local, editable text description. A loop uses the non-muted MIDI tracks; a clip selection is explicit.
juce::String scoreGuide(const Session &, int trackIndex, int clipIndex, bool useLoop);
juce::String sectionScoreGuide(const Session&,const juce::String& sectionId);
struct PartScoreSource
{
    juce::String trackId, clipId, sourceSHA256;
};
struct PartScoreDraft
{
    juce::String text;
    PartScoreSource source;
};
juce::Result partScoreGuide(const Session&, juce::Range<double> target, const juce::String& trackId,
                            const juce::String& clipId, PartScoreDraft&);

inline constexpr int maxHarmonyCharacters = 4800;
struct HarmonyGuide
{
    juce::String text;
    juce::var evidence;
};
juce::Result harmonyGuide(const Session&, const juce::String& trackId, const juce::String& clipId,
                          const juce::String& sectionId, HarmonyGuide&);
juce::var encodeHarmonyGuide(const HarmonyGuide&);
HarmonyGuide decodeHarmonyGuide(const juce::var&);
} // namespace studio::lyria
