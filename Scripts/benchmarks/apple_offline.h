#pragma once
#include <AudioToolbox/AudioToolbox.h>
#include <juce_audio_processors/juce_audio_processors.h>
#include <iostream>
#include <vector>
#include <stdexcept>

// Offline, noninterleaved stereo AU rendering. No audio device is opened.
namespace apple_reference
{
using namespace juce;
constexpr int fs = 48000, block = 128;
using Stereo = std::array<std::vector<float>, 2>;
void require(bool ok, const char *message)
{
    if (!ok)
        throw std::runtime_error(message);
}
void check(OSStatus status, const char *where)
{
    if (status != noErr)
        throw std::runtime_error(std::string(where) + ": OSStatus " + std::to_string(status));
}
Stereo makeStereo(int length)
{
    return {std::vector<float>((size_t)length), std::vector<float>((size_t)length)};
}
struct Input
{
    const Stereo &signal;
};
OSStatus feed(void *context, AudioUnitRenderActionFlags *, const AudioTimeStamp *position, UInt32, UInt32 n,
              AudioBufferList *io)
{
    const auto &s = static_cast<Input *>(context)->signal;
    auto first = (int64_t)std::llround(position->mSampleTime);
    for (UInt32 c = 0; c < io->mNumberBuffers; ++c)
    {
        auto *out = (float *)io->mBuffers[c].mData;
        if (!out || c >= 2)
            return kAudio_ParamError;
        for (UInt32 j = 0; j < n; ++j)
        {
            auto i = first + j;
            out[j] = i >= 0 && (size_t)i < s[c].size() ? s[c][(size_t)i] : 0;
        }
        io->mBuffers[c].mDataByteSize = n * sizeof(float);
    }
    return noErr;
}
struct AU
{
    ::AudioUnit unit = nullptr;
    ~AU()
    {
        if (unit)
        {
            AudioUnitUninitialize(unit);
            AudioComponentInstanceDispose(unit);
        }
    }
};
template <typename Configure>
Stereo renderApple(const Stereo &in, OSType subType, const char *name, Configure configure)
{
    AudioComponentDescription d{kAudioUnitType_Effect, subType, kAudioUnitManufacturer_Apple, 0, 0};
    auto component = AudioComponentFindNext(nullptr, &d);
    require(component, "Apple reference audio unit is unavailable.");
    UInt32 v{};
    check(AudioComponentGetVersion(component, &v), "AU version");
    std::cout << name << " " << (v >> 16) << '.' << ((v >> 8) & 255) << '.' << (v & 255) << "\n";
    AU au;
    check(AudioComponentInstanceNew(component, &au.unit), "AU instantiate");
    AudioStreamBasicDescription format{};
    format.mSampleRate = fs;
    format.mFormatID = kAudioFormatLinearPCM;
    format.mFormatFlags = kAudioFormatFlagsNativeFloatPacked | kAudioFormatFlagIsNonInterleaved;
    format.mBytesPerPacket = format.mBytesPerFrame = 4;
    format.mFramesPerPacket = 1;
    format.mChannelsPerFrame = 2;
    format.mBitsPerChannel = 32;
    for (auto scope : {kAudioUnitScope_Input, kAudioUnitScope_Output})
        check(AudioUnitSetProperty(au.unit, kAudioUnitProperty_StreamFormat, scope, 0, &format,
                                   sizeof(format)),
              "AU float stream");
    Input input{in};
    AURenderCallbackStruct cb{feed, &input};
    check(AudioUnitSetProperty(au.unit, kAudioUnitProperty_SetRenderCallback, kAudioUnitScope_Input, 0, &cb,
                               sizeof(cb)),
          "AU input");
    configure(au.unit);
    check(AudioUnitInitialize(au.unit), "AU initialize");
    const int length = (int)in[0].size();
    auto out = makeStereo(length);
    for (int i = 0; i < length; i += block)
    {
        const UInt32 n = (UInt32)std::min(block, length - i);
        struct
        {
            UInt32 count;
            ::AudioBuffer buffers[2];
        } buf{2, {{1, n * 4, out[0].data() + i}, {1, n * 4, out[1].data() + i}}};
        AudioTimeStamp ts{};
        ts.mFlags = kAudioTimeStampSampleTimeValid;
        ts.mSampleTime = i;
        AudioUnitRenderActionFlags flags = 0;
        check(AudioUnitRender(au.unit, &flags, &ts, 0, n, (AudioBufferList *)&buf), "AU render");
    }
    return out;
}
} // namespace apple_reference
