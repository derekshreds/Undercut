#pragma once
#include "Conductor.h"
#include <cstdint>
#include <functional>
#include <optional>

namespace studio::lyria { struct PartTuningReview; }

namespace studio::samplerSlices
{
enum class Mode
{
    transients,
    grid,
    even
};
struct Options
{
    Mode mode = Mode::transients;
    double gridBeats = .5;
    int divisions = 16;
    float sensitivity = .5f;
};
struct Plan
{
    double rate = 0, startBeat = 0, endBeat = 0;
    int channels = 0;
    std::int64_t frames = 0;
    std::vector<std::int64_t> boundaries, transients; // Source frames relative to the first printed sample.
    juce::String sourceSHA256;
};
inline constexpr int maxSlices = 1024;
struct Layout
{
    int pads = 0, tracks = 0;
};
using Cancel = std::function<bool()>;
struct ChromaticLoop
{
    juce::Range<juce::int64> frames; // Absolute source frames in the prepared print.
    int crossfadeFrames = 0;
};
struct ChromaticSettings
{
    juce::Range<juce::int64> frames;
    int rootMidi = 60;
    double fineCents = 0.;
    std::optional<ChromaticLoop> loop;
};
inline constexpr int maxKitPads = 16;
struct PadSample
{
    juce::File printed;
    Plan plan;
    juce::Range<juce::int64> frames;
    juce::String name;
};
juce::Result inspectPrinted(const juce::File&, const ConductorMap&, double startBeat, double endBeat,
                             Plan&, const Cancel& = {});
juce::Result estimateChromaticPitch(const juce::File&, const Plan&, juce::Range<juce::int64>,
                                    lyria::PartTuningReview&, const Cancel& = {});
juce::Result findChromaticLoop(const juce::File&, const Plan&, juce::Range<juce::int64>, ChromaticLoop&,
                               const Cancel& = {});
juce::Result buildChromaticTrack(const juce::File&, const Plan&, const ChromaticSettings&,
                                 const juce::String& name, Track&, const Cancel& = {});
juce::Result renderChromaticNote(const juce::File& source, const Plan&, const ChromaticSettings&,
                                 int note, double outputRate, const juce::File& target, const Cancel& = {});
juce::Result buildPadKitTrack(const std::vector<PadSample>&, const juce::String& name, Track&,
                              const Cancel& = {});
juce::Result analyse(const juce::File &bounced, const ConductorMap &, double startBeat, double endBeat, Options,
                     Plan &, const Cancel & = {});
juce::Result setBoundaries(Plan &, std::vector<std::int64_t> sortedIncludingEndpoints);
juce::Result layout(const Plan &, Layout &);
juce::Result buildTracks(const juce::File &bounced, const ConductorMap &, const Plan &,
                         const juce::String &name, std::vector<Track> &out, const Cancel & = {});
} // namespace studio::samplerSlices
