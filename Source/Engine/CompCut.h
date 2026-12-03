#pragma once

#include "../Model/Comp.h"
#include "../Model/Elastic.h"
#include <juce_audio_formats/juce_audio_formats.h>
#include <algorithm>
#include <cmath>
#include <limits>

namespace studio::compCut
{
inline bool supports(const Clip& clip)
{
    return !clip.elastic.enabled && clip.elastic.pitchSemitones == 0.;
}

struct Source
{
    const AudioTake& take;
    std::unique_ptr<juce::AudioFormatReader> reader;
    juce::AudioBuffer<float> audio;
    juce::int64 firstFrame = 0;

    juce::Result open(const juce::File& folder, juce::AudioFormatManager& formats)
    {
        const auto file = folder.getChildFile(take.file);
        if (file.isAChildOf(folder)) reader.reset(formats.createReaderFor(file));
        if (!reader || reader->lengthInSamples < 2 || reader->numChannels == 0 ||
            !(reader->sampleRate >= 4000. && reader->sampleRate <= 768000.))
            return juce::Result::fail("Could not read the take audio for this cut.");
        return juce::Result::ok();
    }

    double start() const
    {
        // Match the physical source frame boundary used by RenderGraph for a take.
        return take.start + std::ceil(take.offset * reader->sampleRate - 1.e-7) / reader->sampleRate - take.offset;
    }

    double end() const
    {
        const auto last = take.length < 0. ? double(reader->lengthInSamples) :
            std::min(double(reader->lengthInSamples), std::ceil((take.offset + take.length) * reader->sampleRate - 1.e-7));
        // Interpolation needs the last real source sample.
        return std::min(take.length < 0. ? std::numeric_limits<double>::infinity() : take.start + take.length,
                        take.start + (last - 1.) / reader->sampleRate - take.offset);
    }

    double frameAt(double stackTime) const { return (stackTime - take.start + take.offset) * reader->sampleRate; }

    bool read(double from, double to)
    {
        firstFrame = std::max<juce::int64>(0, juce::int64(std::floor(frameAt(from))));
        const auto last = std::min(reader->lengthInSamples - 1, juce::int64(std::ceil(frameAt(to))));
        const auto count = last - firstFrame + 1;
        if (count < 2 || count > 150000) return false;
        audio.setSize(int(std::min(2u, reader->numChannels)), int(count));
        return reader->read(&audio, 0, int(count), firstFrame, true, true);
    }

    double at(double stackTime, int channel) const
    {
        const auto frame = std::clamp(frameAt(stackTime) - double(firstFrame), 0., double(audio.getNumSamples() - 1));
        const auto i = std::min(int(frame), audio.getNumSamples() - 2);
        const auto* data = audio.getReadPointer(std::min(channel, audio.getNumChannels() - 1));
        const auto a = double(data[i]), b = double(data[i + 1]);
        return a + (frame - i) * (b - a);
    }
};

inline juce::Result find(const Clip& clip, const ConductorMap& map, const juce::File& folder,
                         juce::AudioFormatManager& formats, const comp::VisibleRange& outgoing,
                         const comp::VisibleRange& incoming, double& matchedBeat)
{
    using juce::Result;
    matchedBeat = incoming.startBeat;
    if (!supports(clip)) return Result::fail("Turn off Warp and clip pitch before matching a cut.");
    const auto locate = [&](const auto& id) {
        return std::find_if(clip.takes.begin(), clip.takes.end(), [&](const auto& take) { return take.id == id; });
    };
    const auto left = locate(outgoing.takeId), right = locate(incoming.takeId);
    if (left == clip.takes.end() || right == clip.takes.end() || left == right)
        return Result::fail("Choose a cut between two takes.");
    Source a{*left, {}, {}}, b{*right, {}, {}};
    if (auto result = a.open(folder, formats); result.failed()) return result;
    if (auto result = b.open(folder, formats); result.failed()) return result;

    constexpr double reach = .012, slopeStep = .00015;
    // Listen around the cut even if the comp's fade length is zero.
    const auto heard = std::max(.00075, clip.crossfadeMs * .0005);
    const auto padding = heard + slopeStep;
    const auto original = elastic::sourceAt(clip, incoming.startBeat, map);
    const auto low = std::max({original - reach, a.start() + padding, b.start() + padding,
                               elastic::sourceAt(clip, outgoing.startBeat + 1. / 960., map)});
    const auto high = std::min({original + reach, a.end() - padding, b.end() - padding,
                               elastic::sourceAt(clip, incoming.endBeat - 1. / 960., map)});
    if (!(low <= original && original <= high && low < high))
        return Result::fail("Both takes need shared audio on either side of the cut.");
    if (!a.read(low - padding, high + padding) || !b.read(low - padding, high + padding))
        return Result::fail("Could not read both sides of the take cut.");

    const auto mismatch = [&](double time) {
        double score = 0.;
        for (int ch = 0; ch < 2; ++ch)
            for (int i = -5; i <= 5; ++i)
            {
                const auto t = time + heard * i / 5.;
                const auto delta = [&](double at) { return a.at(at, ch) - b.at(at, ch); };
                const auto level = delta(t), slope = delta(t + slopeStep) - delta(t - slopeStep);
                score += (1. - .14 * std::abs(i)) * (level * level + .25 * slope * slope);
            }
        return score;
    };
    const auto before = mismatch(original);
    if (!std::isfinite(before) || before < 1.e-10)
        return Result::fail("The current cut already matches closely.");

    double position = original, best = before;
    for (int frame = int(std::ceil((low - original) * 48000.)); frame <= int(std::floor((high - original) * 48000.)); ++frame)
    {
        const auto offset = frame / 48000.;
        const auto cost = mismatch(original + offset) + before * .12 * std::abs(offset) / reach;
        if (cost < best)
        {
            best = cost;
            position = original + offset;
        }
    }
    if (best > .85 * before)
        return Result::fail("No closer waveform match was found within 12 ms.");

    matchedBeat = elastic::localBeatAt(clip, position, map);
    return Result::ok();
}
} // namespace studio::compCut
