#pragma once

#include "DeliveryTruePeak.h"
#include "RenderAnalysis.h"
#include "../Model/PublishFile.h"
#include <cmath>

namespace studio::codecPreview
{
struct Receipt
{
    RenderReport decoded;
    float inputPeakDbtp = LoudnessMeter::unavailable, decodedPeakDbtp = LoudnessMeter::unavailable;
    float inputLufs = LoudnessMeter::unavailable;
    int nominalKbps = 0;

    juce::String summary() const
    {
        using juce::String;
        const auto level = [](float value, const char* unit) {
            return std::isfinite(value) ? String(value, 2) + " " + unit : String("Unavailable");
        };
        String text = "Vorbis " + String(nominalKbps) + " kbps quality (variable bitrate)\n";
        text += "Original   " + level(inputLufs, "LUFS") + "   /   " + level(inputPeakDbtp, "dBTP") + "\n";
        text += "Decoded   " + level(decoded.loudness.integrated, "LUFS") + "   /   " +
            level(decodedPeakDbtp, "dBTP") + "\n";
        if (std::isfinite(inputPeakDbtp) && std::isfinite(decodedPeakDbtp))
        {
            const auto rise = decodedPeakDbtp - inputPeakDbtp;
            text += "Peak change   " + String(rise < 0.f ? "" : "+") + String(rise, 2) + " dB\n";
        }
        if (decodedPeakDbtp > 0.f)
            text += "The decoded preview exceeds 0 dBTP. Leave more headroom for this codec.";
        else if (decodedPeakDbtp > -1.f)
            text += juce::String::fromUTF8(u8"The decoded preview exceeds −1 dBTP.");
        else
            text += juce::String::fromUTF8(u8"The decoded preview stays at or below −1 dBTP.");
        return text;
    }
};

inline bool available(const RenderReport& report)
{
#if JUCE_USE_OGGVORBIS
    return (report.channels == 1 || report.channels == 2) && std::isfinite(report.sampleRate) &&
        report.sampleRate >= 8000. && report.sampleRate <= 192000. &&
        std::floor(report.sampleRate) == report.sampleRate &&
        juce::OggVorbisAudioFormat().getPossibleSampleRates().contains(int(report.sampleRate));
#else
    juce::ignoreUnused(report);
    return false;
#endif
}

inline bool unchanged(const RenderReport& report)
{
    return report.file.existsAsFile() && report.file.getSize() == report.fileBytes &&
        report.file.getLastModificationTime().toMilliseconds() == report.modifiedMillis;
}

inline juce::Result write(const RenderReport& original, const juce::File& destination, int nominalKbps,
                          Receipt& out, const AnalysisCancel& cancelled = {}, const AnalysisProgress& progress = {})
{
    using namespace juce;
#if JUCE_USE_OGGVORBIS
    if (!available(original) || original.frames <= 0)
        return Result::fail("Choose a mono or stereo render at a sample rate supported by Vorbis.");
    if (!destination.hasFileExtension("ogg") || destination.exists() || destination.isSymbolicLink())
        return Result::fail("Choose a new .ogg file for the codec preview.");
    if (!unchanged(original))
        return Result::fail("The source changed. Analyze the finished render again.");

    AudioFormatManager formats;
    formats.registerBasicFormats();
    std::unique_ptr<AudioFormatReader> reader(formats.createReaderFor(original.file));
    if (!reader || int(reader->numChannels) != original.channels ||
        reader->lengthInSamples != original.frames || reader->sampleRate != original.sampleRate)
        return Result::fail("The source format changed. Analyze the finished render again.");
    OggVorbisAudioFormat vorbis;
    const auto quality = vorbis.getQualityOptions().indexOf(String(nominalKbps) + " kbps");
    if (quality < 0)
        return Result::fail("Choose an available Vorbis quality.");
    if (auto made = destination.getParentDirectory().createDirectory(); made.failed())
        return made;

    TemporaryFile pending(destination);
    std::unique_ptr<OutputStream> stream(pending.getFile().createOutputStream());
    if (!stream)
        return Result::fail("Could not create the preview beside the source render.");
    auto encoder = vorbis.createWriterFor(stream, AudioFormatWriterOptions().withSampleRate(original.sampleRate)
        .withNumChannels(original.channels).withBitsPerSample(32).withQualityOptionIndex(quality));
    if (!encoder)
        return Result::fail("Could not open the Vorbis encoder.");
    constexpr int block = 4096;
    AudioBuffer<float> audio(original.channels, block);
    const auto right = original.channels == 2 ? 1 : 0;
    masterDelivery::DeliveryTruePeak sourcePeak, previewPeak;
    const auto stop = [&cancelled] { return cancelled && cancelled(); };
    for (int64 first = 0; first < original.frames;)
    {
        if (stop()) return Result::fail("Codec preview canceled.");
        const int count = int(std::min<int64>(block, original.frames - first));
        if (!reader->read(audio.getArrayOfWritePointers(), original.channels, first, count))
            return Result::fail("Could not decode the source render.");
        for (int channel = 0; channel < original.channels; ++channel)
            for (int i = 0; i < count; ++i)
            {
                const auto x = audio.getSample(channel, i);
                if (!std::isfinite(x) || std::abs(x) > 1.f)
                    return Result::fail("The source contains samples beyond full scale. Lower the master before encoding a preview.");
            }
        sourcePeak.push(audio.getReadPointer(0), audio.getReadPointer(right), count);
        if (!encoder->writeFromAudioSampleBuffer(audio, 0, count))
            return Result::fail("Could not encode the preview.");
        first += count;
        if (progress) progress(.48*double(first)/original.frames);
    }
    // The encoder writes its end-of-stream packet on destruction.
    encoder.reset();
    if (stop()) return Result::fail("Codec preview canceled.");
    auto previewInput = pending.getFile().createInputStream();
    reader.reset(previewInput ? vorbis.createReaderFor(previewInput.release(), true) : nullptr);
    if (!reader || reader->sampleRate != original.sampleRate || int(reader->numChannels) != original.channels ||
        reader->lengthInSamples != original.frames)
        return Result::fail("The decoded preview did not preserve the source duration, rate and channel count.");

    RenderReport decoded;
    auto meter = std::make_unique<LoudnessMeter>();
    const auto measured = analysisDetail::measure(pending.getFile(), *reader, original.frames, false, *meter,
        decoded, cancelled, [&](double fraction) { if (progress) progress(.48 + .22*fraction); });
    if (measured.failed()) return measured;
    for (int64 first = 0; first < original.frames;)
    {
        if (stop()) return Result::fail("Codec preview canceled.");
        const int count = int(std::min<int64>(block, original.frames - first));
        if (!reader->read(audio.getArrayOfWritePointers(), original.channels, first, count))
            return Result::fail("Could not recheck the decoded preview.");
        previewPeak.push(audio.getReadPointer(0), audio.getReadPointer(right), count);
        first += count;
        if (progress) progress(.70 + .30*double(first)/original.frames);
    }
    reader.reset();
    const auto dbtp = [](float peak, const RenderReport& report) {
        const auto measuredPeak = peak > 0.f ? 20.f*std::log10(peak) : LoudnessMeter::unavailable;
        return std::max({measuredPeak, report.truePeakDbTP[0], report.truePeakDbTP[1]});
    };
    const auto before = dbtp(sourcePeak.finish(), original);
    const auto after = dbtp(previewPeak.finish(), decoded);
    if (stop()) return Result::fail("Codec preview canceled.");
    if (!unchanged(original)) return Result::fail("The source changed during encoding. Measure it again.");
    if (!publishNewFile(pending.getFile(), destination))
        return Result::fail("The preview destination is no longer available as a new file.");
    decoded.file = destination;
    out = {std::move(decoded), before, after, original.loudness.integrated, nominalKbps};
    return Result::ok();
#else
    ignoreUnused(original, destination, nominalKbps, out, cancelled, progress);
    return Result::fail("Vorbis is unavailable in this build.");
#endif
}
} // namespace studio::codecPreview
