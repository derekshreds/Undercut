#include "AudioCapture.h"
#include "../Model/PublishFile.h"
#include <juce_audio_formats/juce_audio_formats.h>
#include <cmath>

namespace studio
{
using namespace juce;
std::int64_t AudioCapture::passCount() const noexcept
{
    if (!cycle || loopIn < 0 || loopOut <= loopIn || startFrame < loopIn || startFrame >= loopOut ||
        compensation < 0 || frames <= compensation)
        return 0;
    const auto remaining = usableFrames() - (loopOut - startFrame);
    return remaining > 0 ? 2 + (remaining - 1) / (loopOut - loopIn) : 1;
}
std::int64_t AudioCapture::selectedCount() const noexcept
{
    const auto count = passCount();
    const auto end = lastPass ? lastPass : count;
    return firstPass >= 1 && end <= count && firstPass <= end ? end - firstPass + 1 : 0;
}
std::vector<CapturePass> AudioCapture::passes() const
{
    std::vector<CapturePass> result;
    const auto count = selectedCount();
    if (count < 1 || count > maxPassesPerImport)
        return result;
    result.reserve(size_t(count));
    const auto period = loopOut - loopIn;
    for (std::int64_t i = 0; i < count; ++i)
    {
        const auto number = firstPass + i;
        const auto fileStart = number == 1 ? std::int64_t(compensation)
                                           : compensation + (loopOut - startFrame) + (number - 2) * period;
        const auto offset = number == 1 ? startFrame - loopIn : 0;
        result.push_back({fileStart, std::min(frames - fileStart, period - offset), offset, number});
    }
    return result;
}
File captureReceipt(const File &wav)
{
    return wav.withFileExtension(".capture.json");
}
Result writeCaptureReceipt(const File &wav, const AudioCapture &c, bool finished)
{
    auto info = std::make_unique<DynamicObject>();
    info->setProperty("format", "Undercut cycle recording");
    info->setProperty("version", 2);
    info->setProperty("startBeat", c.startBeat >= 0 ? c.startBeat : c.startFrame / c.samplesPerBeat);
    info->setProperty("loopStartBeat", c.loopStartBeat >= 0 ? c.loopStartBeat : c.loopIn / c.samplesPerBeat);
    info->setProperty("source", wav.getFileName());
    info->setProperty("sampleRate", c.sampleRate);
    info->setProperty("samplesPerBeat", c.samplesPerBeat);
    info->setProperty("startFrame", int64(c.startFrame));
    info->setProperty("loopIn", int64(c.loopIn));
    info->setProperty("loopOut", int64(c.loopOut));
    info->setProperty("compensationFrames", c.compensation);
    info->setProperty("frames", int64(c.frames));
    info->setProperty("finished", finished);
    if (c.punch) info->setProperty("punch", true);
    if (!c.audioInput.automatic()) info->setProperty("audioInputChannels", encodeAudioInputRoute(c.audioInput));
    if (c.alignedFrames) info->setProperty("alignedFrames", int64(*c.alignedFrames));
    StagingFile staged(captureReceipt(wav));
    if (!staged.getFile().replaceWithText(JSON::toString(var(info.release()), false) + "\n") ||
        !staged.overwriteTargetFileWithTemporary())
        return Result::fail("Could not write the loop recording receipt beside " + wav.getFileName());
    return Result::ok();
}
Result readCaptureReceipt(const File &wav, AudioCapture &result)
{
    const auto receipt = captureReceipt(wav);
    if (!wav.existsAsFile() || !receipt.existsAsFile() || receipt.getSize() > 65536)
        return Result::fail("Select a recorded WAV with its adjacent .capture.json file.");
    const auto v = JSON::parse(receipt);
    const int version = int(v.getProperty("version", 0));
    if (v.getProperty("format", {}).toString() != "Undercut cycle recording" || (version != 1 && version != 2) ||
        v.getProperty("source", {}).toString() != wav.getFileName())
        return Result::fail("The capture receipt and WAV do not match.");
    WavAudioFormat format;
    auto file = wav.createInputStream();
    std::unique_ptr<AudioFormatReader> reader(file ? format.createReaderFor(file.release(), true) : nullptr);
    if (!reader || reader->lengthInSamples < 1 || reader->numChannels < 1 || reader->numChannels > 2)
        return Result::fail("The recorded WAV contains no readable audio.");
    AudioCapture c;
    if (v.hasProperty("audioInputChannels"))
    {
        const auto route = decodeAudioInputRoute(v["audioInputChannels"]);
        if (!route || reader->numChannels != unsigned(route->stereo() ? 2 : 1))
            return Result::fail("The capture receipt contains an invalid recording input assignment.");
        c.audioInput = *route;
    }
    c.cycle = true;
    c.frames = reader->lengthInSamples;
    if (v.hasProperty("alignedFrames"))
    {
        const auto frames = v["alignedFrames"];
        const auto limit = int64(frames);
        if ((!frames.isInt() && !frames.isInt64()) || limit < 0 || limit > c.frames)
            return Result::fail("The capture receipt has an invalid shared recording span.");
        c.alignedFrames = limit;
        c.frames = limit;
    }
    c.sampleRate = reader->sampleRate;
    c.startFrame = int64(v.getProperty("startFrame", -1));
    c.loopIn = int64(v.getProperty("loopIn", -1));
    c.loopOut = int64(v.getProperty("loopOut", -1));
    c.compensation = int(v.getProperty("compensationFrames", -1));
    c.samplesPerBeat = double(v.getProperty("samplesPerBeat", 0.0));
    if (!std::isfinite(c.sampleRate) || c.sampleRate < 1 ||
        c.sampleRate != double(v.getProperty("sampleRate", 0.0)) || !std::isfinite(c.samplesPerBeat) ||
        c.samplesPerBeat < 1 || c.compensation < 0 || c.loopIn < 0 || c.startFrame < c.loopIn ||
        c.startFrame >= c.loopOut || c.loopOut > INT64_MAX / 4)
        return Result::fail("The capture receipt contains an invalid recording clock.");
    if (v.hasProperty("punch"))
    {
        if (!v["punch"].isBool()) return Result::fail("The capture receipt has an invalid punch mode.");
        c.punch = bool(v["punch"]);
        if (c.punch && (c.startFrame != c.loopIn || c.frames > c.loopOut - c.loopIn + c.compensation))
            return Result::fail("The capture receipt exceeds its punch range.");
    }
    if (version == 2)
    {
        c.startBeat = double(v.getProperty("startBeat", -1.));
        c.loopStartBeat = double(v.getProperty("loopStartBeat", -1.));
        if (!std::isfinite(c.startBeat) || !std::isfinite(c.loopStartBeat) || c.loopStartBeat < 0 ||
            c.startBeat < c.loopStartBeat)
            return Result::fail("The capture receipt contains invalid musical anchors.");
    }
    else
    {
        c.startBeat = c.startFrame / c.samplesPerBeat;
        c.loopStartBeat = c.loopIn / c.samplesPerBeat;
    }
    result = c;
    return Result::ok();
}
} // namespace studio
