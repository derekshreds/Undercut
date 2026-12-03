#pragma once

#include "../Model/StemBatch.h"
#include "Render.h"
#include "RenderIntegrity.h"

namespace studio
{
// One offline graph renders every feed. No plug-in is reinstantiated between the WAVs in a delivery.
class MasterFeedWriters
{
  public:
    juce::String open(StemBatch &batch, int rate, int bits, int block)
    {
        if (!batch.isMasterSet() || batch.size() == 0)
            return "Choose a master-input stem set.";
        slots.resize(size_t(batch.track(batch.size() - 1) + 1), -1);
        files.resize(size_t(batch.size()));
        silence.setSize(2, block);
        silence.clear();
        for (int i = 0; i < batch.size(); ++i)
        {
            const auto path = batch.wav(i);
            auto &file = files[size_t(i)];
            file.name = path.getFileName();
            file.writer = openWav(path, rate, 2, bits);
            if (!file.writer)
                return "Cannot open " + path.getFileName() + " for the stem set.";
            slots[size_t(batch.track(i))] = i;
        }
        return {};
    }
    void region(int offset, int count)
    {
        first = offset;
        length = count;
    }
    void append(int track, const juce::AudioBuffer<float> &buf, bool audible)
    {
        if (!length || issue.isNotEmpty())
            return;
        if (!juce::isPositiveAndBelow(track, int(slots.size())) || slots[size_t(track)] < 0)
        {
            issue = "A master input stem is missing from the delivery.";
            return;
        }
        auto &file = files[size_t(slots[size_t(track)])];
        const auto &channel = audible ? buf : silence;
        if (audible && !renderIntegrity::hasFiniteSamples(channel, first, length))
        {
            issue = "Non-finite audio in the master input stem " + file.name + ".";
            return;
        }
        file.peak = std::max(file.peak, channel.getMagnitude(first, length));
        if (!file.writer->writeFromAudioSampleBuffer(channel, first, length))
        {
            issue = "Writing a master input stem failed. Check free disk space.";
            return;
        }
        file.frames += length;
    }
    const juce::String& error() const noexcept
    {
        return issue;
    }
    juce::String finish(StemBatch &batch, std::int64_t expectedFrames, float preMasterPeak)
    {
        for (int i = 0; i < batch.size(); ++i)
        {
            auto &file = files[size_t(i)];
            if (file.frames != expectedFrames || !file.writer->flush())
                return "A master input stem could not be completed.";
            file.writer.reset();
            batch.setPeak(i, file.peak);
        }
        batch.setPremasterPeak(preMasterPeak);
        return {};
    }

  private:
    struct FileState
    {
        juce::String name;
        std::unique_ptr<juce::AudioFormatWriter> writer;
        std::int64_t frames = 0;
        float peak = 0;
    };
    std::vector<int> slots;
    std::vector<FileState> files;
    juce::AudioBuffer<float> silence;
    int first = 0, length = 0;
    juce::String issue;
};
} // namespace studio
