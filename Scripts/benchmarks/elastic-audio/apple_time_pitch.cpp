// Offline pull host for Apple's actual aufc/nutp, and Undercut's production finite-file stretch adapter.
// Interleaved little-endian float32 stereo on disk; deinterleaved Float32 at each processor.
#ifndef UNDERCUT_AUDIT_ADAPTER
#define UNDERCUT_AUDIT_ADAPTER "../../../Source/Engine/ElasticStretch.h"
#endif
#include UNDERCUT_AUDIT_ADAPTER
#include <AudioToolbox/AudioToolbox.h>
#include <fstream>
#include <iostream>
#include <iomanip>
#include <stdexcept>

using Channel = std::vector<float>;
using Stereo = std::array<Channel, 2>;
using Frame = std::int64_t;
void check(OSStatus status, const char *name)
{
    if (status)
        throw std::runtime_error(std::string(name) + " returned OSStatus " + std::to_string(status));
}
Stereo load(const char *path)
{
    std::ifstream f(path, std::ios::binary | std::ios::ate);
    auto bytes = f.tellg();
    if (!f || bytes <= 0 || bytes % 8)
        throw std::runtime_error("Invalid stereo f32 input");
    f.seekg(0);
    Channel data(size_t(bytes) / sizeof(float));
    f.read(reinterpret_cast<char *>(data.data()), bytes);
    if (!f)
        throw std::runtime_error("Short input read");
    Stereo out{Channel(data.size() / 2), Channel(data.size() / 2)};
    for (size_t n = 0; n < out[0].size(); ++n)
        for (int ch = 0; ch < 2; ++ch)
            out[ch][n] = data[n * 2 + ch];
    return out;
}
void save(const Stereo &s, const char *path)
{
    std::ofstream f(path, std::ios::binary);
    for (size_t n = 0; n < s[0].size(); ++n)
        for (auto &c : s)
            f.write(reinterpret_cast<const char *>(&c[n]), sizeof(float));
    if (!f)
        throw std::runtime_error("Could not write output");
}
struct Pull
{
    const Stereo &source;
    Frame cursor = 0;
    Stereo buffer;
};
OSStatus feed(void *opaque, AudioUnitRenderActionFlags *, const AudioTimeStamp *, UInt32, UInt32 count,
              AudioBufferList *list)
{
    auto &p = *static_cast<Pull *>(opaque);
    if (list->mNumberBuffers != 2)
        return kAudio_ParamError;
    for (int ch = 0; ch < 2; ++ch)
    {
        auto &block = list->mBuffers[ch];
        if (!block.mData)
        {
            p.buffer[ch].resize(count);
            block.mData = p.buffer[ch].data();
        }
        auto *samples = static_cast<float *>(block.mData);
        const auto available = std::clamp<Frame>(Frame(p.source[ch].size()) - p.cursor, 0, count);
        if (available)
            std::copy_n(p.source[ch].data() + p.cursor, available, samples);
        std::fill(samples + available, samples + count, 0.f);
        block.mDataByteSize = count * sizeof(float);
    }
    p.cursor += count;
    return noErr;
}
struct Instance
{
    AudioUnit unit = nullptr;
    ~Instance()
    {
        if (unit)
        {
            AudioUnitUninitialize(unit);
            AudioComponentInstanceDispose(unit);
        }
    }
};
double property(AudioUnit unit, AudioUnitPropertyID id)
{
    Float64 value = 0;
    UInt32 size = sizeof(value);
    const auto status = AudioUnitGetProperty(unit, id, kAudioUnitScope_Global, 0, &value, &size);
    if (status == kAudioUnitErr_InvalidProperty)
        return -1.;
    check(status, "Get AU latency/tail");
    return value;
}
float parameter(AudioUnit unit, AudioUnitParameterID id)
{
    float value = 0;
    check(AudioUnitGetParameter(unit, id, kAudioUnitScope_Global, 0, &value), "Get AU parameter");
    return value;
}
Stereo apple(const Stereo &source, double hz, double speed, double semitones, Frame wanted)
{
    AudioComponentDescription desc{kAudioUnitType_FormatConverter, kAudioUnitSubType_NewTimePitch,
                                   kAudioUnitManufacturer_Apple, 0, 0};
    auto component = AudioComponentFindNext(nullptr, &desc);
    if (!component)
        throw std::runtime_error("Apple AUNewTimePitch unavailable");
    UInt32 version = 0;
    check(AudioComponentGetVersion(component, &version), "Version");
    Instance au;
    check(AudioComponentInstanceNew(component, &au.unit), "Instantiate AU");
    AudioStreamBasicDescription io{};
    io.mSampleRate = hz;
    io.mFormatID = kAudioFormatLinearPCM;
    io.mFormatFlags = kAudioFormatFlagsNativeFloatPacked | kAudioFormatFlagIsNonInterleaved;
    io.mFramesPerPacket = 1;
    io.mChannelsPerFrame = 2;
    io.mBitsPerChannel = 32;
    io.mBytesPerPacket = io.mBytesPerFrame = 4;
    for (auto scope : {kAudioUnitScope_Input, kAudioUnitScope_Output})
        check(AudioUnitSetProperty(au.unit, kAudioUnitProperty_StreamFormat, scope, 0, &io, sizeof(io)),
              "Configure stereo format");
    Pull pull{source};
    AURenderCallbackStruct callback{feed, &pull};
    check(AudioUnitSetProperty(au.unit, kAudioUnitProperty_SetRenderCallback, kAudioUnitScope_Input, 0,
                               &callback, sizeof(callback)),
          "Install source");
    check(AudioUnitSetParameter(au.unit, kNewTimePitchParam_Rate, kAudioUnitScope_Global, 0, float(speed), 0),
          "Set rate");
    check(AudioUnitSetParameter(au.unit, kNewTimePitchParam_Pitch, kAudioUnitScope_Global, 0,
                                float(semitones * 100), 0),
          "Set cents");
    check(AudioUnitInitialize(au.unit), "Initialize AU");
    const auto latency = property(au.unit, kAudioUnitProperty_Latency);
    const auto tail = property(au.unit, kAudioUnitProperty_TailTime);
    const auto delay = Frame(std::llround(std::max(0., latency) * hz));
    // Produce extra zero-fed output so the measured first and last events remain visible before cropping.
    const auto total = wanted + delay + Frame(hz * .25);
    Stereo out{Channel(size_t(total)), Channel(size_t(total))};
    for (Frame at = 0; at < total;)
    {
        const auto n = UInt32(std::min<Frame>(512, total - at));
        struct
        {
            UInt32 count;
            AudioBuffer channels[2];
        } buffers{2, {{1, n * 4, out[0].data() + at}, {1, n * 4, out[1].data() + at}}};
        AudioTimeStamp t{};
        t.mFlags = kAudioTimeStampSampleTimeValid;
        t.mSampleTime = double(at);
        AudioUnitRenderActionFlags flags = 0;
        check(AudioUnitRender(au.unit, &flags, &t, 0, n, reinterpret_cast<AudioBufferList *>(&buffers)),
              "AU render");
        at += n;
    }
    std::cout << "{\"backend\":\"Apple AUNewTimePitch\",\"component\":\"aufc/nutp/appl\",\"version\":\""
              << (version >> 16) << "." << ((version >> 8) & 255) << "." << (version & 255)
              << "\",\"rate\":" << parameter(au.unit, kNewTimePitchParam_Rate)
              << ",\"cents\":" << parameter(au.unit, kNewTimePitchParam_Pitch)
              << ",\"smoothness\":" << parameter(au.unit, kNewTimePitchParam_Smoothness)
              << ",\"spectralCoherence\":" << parameter(au.unit, kNewTimePitchParam_EnableSpectralCoherence)
              << ",\"transientPreservation\":"
              << parameter(au.unit, kNewTimePitchParam_EnableTransientPreservation)
              << ",\"reportedLatencySeconds\":" << latency << ",\"reportedLatencyFrames\":" << delay
              << ",\"reportedTailSeconds\":" << tail << ",\"requestedClipFrames\":" << wanted
              << ",\"renderedFrames\":" << total << ",\"sourceFramesPulledIncludingPadding\":" << pull.cursor
              << "}\n";
    return out;
}
Stereo undercut(const Stereo &source, double hz, double semitones, Frame wanted)
{
    const auto count = Frame(source[0].size());
    Stereo out;
    if (count == wanted && semitones == 0.)
        out = source; // Actual graph uses the raw region for a neutral transform.
    else
    {
        auto message = studio::stretch::render(
            hz, 2, count, wanted, semitones, [&](double p) { return p * count / wanted; },
            [&](Frame at, int n, float *const *dst)
            {
                for (int ch = 0; ch < 2; ++ch)
                    std::copy_n(source[ch].data() + at, n, dst[ch]);
                return true;
            },
            [&](const float *const *src, int n)
            {
                for (int ch = 0; ch < 2; ++ch)
                    out[ch].insert(out[ch].end(), src[ch], src[ch] + n);
                return true;
            },
            [] { return false; });
        if (!message.empty())
            throw std::runtime_error(message);
    }
    std::cout << "{\"backend\":\"Undercut production stretch adapter\",\"graphNeutralPath\":"
              << (count == wanted && semitones == 0. ? "true" : "false")
              << ",\"requestedClipFrames\":" << wanted << ",\"renderedFrames\":" << out[0].size()
              << ",\"reportedLatencyFrames\":0}\n";
    return out;
}
int main(int argc, char **argv)
{
    try
    {
        if (argc != 7)
            throw std::runtime_error(
                "Usage: tool apple|undercut input.f32 output.f32 sampleHz playbackRate semitones");
        auto source = load(argv[2]);
        const double hz = std::stod(argv[4]), speed = std::stod(argv[5]), pitch = std::stod(argv[6]);
        if (hz <= 0 || speed <= 0)
            throw std::runtime_error("Invalid sample rate or speed");
        const auto wanted = Frame(std::llround(source[0].size() / speed));
        auto name = std::string(argv[1]);
        if (name != "apple" && name != "undercut")
            throw std::runtime_error("Unknown processor");
        std::cout << std::setprecision(12);
        auto output =
            name == "apple" ? apple(source, hz, speed, pitch, wanted) : undercut(source, hz, pitch, wanted);
        save(output, argv[3]);
        return 0;
    }
    catch (const std::exception &e)
    {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
