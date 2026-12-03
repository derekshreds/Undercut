#pragma once

#include <juce_core/juce_core.h>
#include <cstring>
#include <optional>

namespace studio::waveExtent
{
struct DataChunk
{
    juce::int64 offset = 0, bytes = 0;
};

// A format reader can accept a WAV header whose declared PCM extends past EOF.
// Check the payload before admitting a file to a mapped or decoded audio path.
inline juce::Result locateData(juce::InputStream& input, DataChunk& output)
{
    const auto length = input.getTotalLength();
    char header[12]{};
    if (!input.setPosition(0) || input.read(header, 12) != 12 ||
        std::memcmp(header + 8, "WAVE", 4) != 0)
        return juce::Result::fail("Invalid WAV header.");
    const bool rf64 = std::memcmp(header, "RF64", 4) == 0;
    if (!rf64 && std::memcmp(header, "RIFF", 4) != 0)
        return juce::Result::fail("Unsupported WAV container.");

    const auto riffSize = juce::ByteOrder::littleEndianInt(header + 4);
    auto scanEnd = rf64 ? length : juce::jmin(length, juce::int64(riffSize) + 8);
    juce::int64 data64 = -1;
    std::optional<DataChunk> data;
    while (input.getPosition() <= length - 8 && input.getPosition() < scanEnd)
    {
        char chunk[8]{};
        if (input.read(chunk, 8) != 8)
            break;
        const bool isData = std::memcmp(chunk, "data", 4) == 0;
        const auto start = input.getPosition();
        const auto declared = juce::ByteOrder::littleEndianInt(chunk + 4);
        const auto bytes = rf64 && isData ? data64 : juce::int64(declared);
        if (bytes < 0 || bytes > length - start)
            return juce::Result::fail("Incomplete WAV audio data.");
        if (isData)
            data = DataChunk{start, bytes};
        if (rf64 && std::memcmp(chunk, "ds64", 4) == 0 && bytes >= 28)
        {
            const auto size64 = input.readInt64();
            if (size64 < 4)
                return juce::Result::fail("Invalid RF64 container size.");
            scanEnd = size64 >= length - 8 ? length : size64 + 8;
            data64 = input.readInt64();
        }
        if ((bytes & 1) > length - start - bytes || !input.setPosition(start + bytes + (bytes & 1)))
            break;
    }
    if (!data)
        return juce::Result::fail("Incomplete WAV audio data.");
    output = *data;
    return juce::Result::ok();
}

inline bool isWavePath(const juce::File& file)
{
    return file.hasFileExtension("wav;wave;bwf");
}

inline juce::Result verify(const juce::File& file)
{
    juce::FileInputStream stream(file);
    DataChunk data;
    const auto result = stream.openedOk() ? locateData(stream, data) : juce::Result::fail("Could not read WAV audio.");
    return result.failed() ? juce::Result::fail(result.getErrorMessage() + " " + file.getFileName()) : result;
}
}
