#pragma once
#include "RenderAnalysis.h"
#include <cctype>
#include <optional>

namespace studio::analysisDetail
{
struct FileLayout
{
    juce::String name;
    std::array<LoudnessMeter::Channel, 8> order{};
    std::vector<RenderChannel> channels;
};

inline juce::Result flacMask(const juce::File &f, std::optional<unsigned> &mask)
{
    using namespace juce;
    FileInputStream in(f);
    auto malformed = [] { return Result::fail("Invalid channel-description metadata in the FLAC render."); };
    unsigned char beginning[10]{};
    if (!in.openedOk() || in.read(beginning, 10) != 10)
        return malformed();
    juce::int64 marker = 0;
    if (!std::memcmp(beginning, "ID3", 3))
    {
        for (int i = 6; i < 10; ++i)
        {
            if (beginning[i] & 128)
                return malformed();
            marker = marker * 128 + beginning[i];
        }
        marker += 10 + (beginning[3] == 4 && (beginning[5] & 16) ? 10 : 0);
    }
    char signature[4];
    if (marker > in.getTotalLength() - 4 || !in.setPosition(marker) || in.read(signature, 4) != 4 ||
        std::memcmp(signature, "fLaC", 4) != 0)
        return Result::fail("Cannot establish a native FLAC speaker layout for this render.");
    constexpr char tag[] = "WAVEFORMATEXTENSIBLE_CHANNEL_MASK=";
    constexpr int keySize = int(sizeof(tag) - 1);
    bool last = false;
    while (!last)
    {
        unsigned char header[4];
        if (in.read(header, 4) != 4)
            return malformed();
        last = (header[0] & 128) != 0;
        const auto size = int64(header[1]) * 65536 + int64(header[2]) * 256 + header[3];
        if (size > in.getTotalLength() - in.getPosition())
            return malformed();
        const auto end = in.getPosition() + size;
        if ((header[0] & 127) == 4)
        {
            auto length = [&](uint32 &value)
            {
                if (in.getPosition() + 4 > end)
                    return false;
                unsigned char b[4];
                if (in.read(b, 4) != 4)
                    return false;
                value = uint32(b[0]) | (uint32(b[1]) << 8) | (uint32(b[2]) << 16) | (uint32(b[3]) << 24);
                return true;
            };
            uint32 vendor = 0, entries = 0;
            if (!length(vendor) || vendor > end - in.getPosition() ||
                !in.setPosition(in.getPosition() + vendor) || !length(entries) ||
                entries > uint64((end - in.getPosition()) / 4))
                return malformed();
            for (uint32 i = 0; i < entries; ++i)
            {
                uint32 bytes = 0;
                if (!length(bytes) || bytes > end - in.getPosition())
                    return malformed();
                const auto next = in.getPosition() + bytes;
                if (bytes >= keySize)
                {
                    std::array<unsigned char, keySize> prefix{};
                    if (in.read(prefix.data(), keySize) != keySize)
                        return malformed();
                    bool match = true;
                    for (int j = 0; j < keySize; ++j)
                        if (std::toupper(prefix[size_t(j)]) != tag[j])
                        {
                            match = false;
                            break;
                        }
                    if (match)
                    {
                        auto remaining = bytes - keySize;
                        if (remaining < 3 || remaining > 64)
                            return malformed();
                        std::array<unsigned char, 64> value{};
                        if (in.read(value.data(), int(remaining)) != int(remaining) || value[0] != '0' ||
                            std::toupper(value[1]) != 'X')
                            return malformed();
                        uint64 bits = 0;
                        for (size_t j = 2; j < remaining; ++j)
                        {
                            int digit = std::toupper(value[j]);
                            if (digit >= '0' && digit <= '9')
                                digit -= '0';
                            else if (digit >= 'A' && digit <= 'F')
                                digit = digit - 'A' + 10;
                            else
                                return malformed();
                            bits = bits * 16 + unsigned(digit);
                            if (bits > 0xffffffffULL)
                                return malformed();
                        }
                        if (mask && *mask != unsigned(bits))
                            return malformed();
                        mask = unsigned(bits);
                    }
                }
                if (!in.setPosition(next))
                    return malformed();
            }
        }
        if (!in.setPosition(end))
            return malformed();
    }
    return Result::ok();
}

inline int unlabelledPcmCount(const juce::File &file, const juce::AudioFormatReader &reader)
{
    const auto count = reader.numChannels;
    if ((count != 5 && count != 6 && count != 8) || !reader.getFormatName().startsWithIgnoreCase("WAV") ||
        !std::isfinite(reader.sampleRate) || reader.sampleRate < 4000 || reader.sampleRate > 768000 ||
        reader.lengthInSamples <= 0 || reader.bitsPerSample == 0 || reader.bitsPerSample > 32)
        return 0;
    // JUCE can return a canonical layout from channel count when no encoded
    // WAVEFORMATEXTENSIBLE speaker mask exists. Read the decoder's raw mask.
    if (reader.metadataValues.containsKey("ChannelMask") &&
        reader.metadataValues.getValue("ChannelMask", {}).getLargeIntValue() != 0)
        return 0;
    const auto frameBytes = juce::int64(count) * ((reader.bitsPerSample + 7) / 8);
    return reader.lengthInSamples <= file.getSize() / frameBytes ? int(count) : 0;
}

inline juce::Result describeLayout(const juce::File &file, juce::AudioFormatReader &reader, FileLayout &result,
                                   AnalysisLayoutHint hint = AnalysisLayoutHint::declared)
{
    using namespace juce;
    using Role = LoudnessMeter::Channel;
    result = {};
    const auto count = reader.numChannels;
    if (count != 1 && count != 2 && count != 5 && count != 6 && count != 8)
        return Result::fail("Supported program layouts are mono, stereo, 5.0, 5.1 and conventional 7.1.");
    auto add = [&](Role role, const char *name, const char *code)
    {
        result.order[result.channels.size()] = role;
        RenderChannel channel;
        channel.name = name;
        channel.abbreviation = code;
        result.channels.push_back(std::move(channel));
    };
    const auto decoder = reader.getFormatName();
    std::optional<unsigned> mask;
    const bool wav = decoder.startsWithIgnoreCase("WAV"), flac = decoder.containsIgnoreCase("FLAC");
    if (wav && reader.metadataValues.containsKey("ChannelMask"))
        mask = unsigned(reader.metadataValues.getValue("ChannelMask", {}).getLargeIntValue());
    juce::String explicitOrder;
    if (hint != AnalysisLayoutHint::declared)
    {
        const int eligible = unlabelledPcmCount(file, reader);
        if (eligible == 0)
            return Result::fail("An explicit order is available only for an unlabeled surround PCM WAV. Use "
                                "the file's declared layout.");
        switch (hint)
        {
        case AnalysisLayoutHint::fiveLRCLsRs:
            if (eligible == 5)
            {
                mask = 0x37;
                explicitOrder = "L/R/C/Ls/Rs";
            }
            break;
        case AnalysisLayoutHint::sixLRCLfeLsRs:
            if (eligible == 6)
            {
                mask = 0x3f;
                explicitOrder = "L/R/C/LFE/Ls/Rs";
            }
            break;
        case AnalysisLayoutHint::eightLRCLfeBLBRSlSr:
            if (eligible == 8)
            {
                mask = 0x63f;
                explicitOrder = "L/R/C/LFE/BL/BR/SL/SR";
            }
            break;
        default:
            break;
        }
        if (explicitOrder.isEmpty())
            return Result::fail("The chosen speaker order does not match this WAV's channel count.");
    }
    if (flac)
    {
        if (auto status = flacMask(file, mask); status.failed())
            return status;
        // RFC 9639 section 9.1.3 specifies the decoded order. Section 8.6.2
        // permits an explicit mask override, including a discrete/unknown map.
        if (!mask)
            mask = count == 1 ? 0x4u : count == 2 ? 0x3u : count == 5 ? 0x37u : count == 6 ? 0x3fu : 0x63fu;
    }
    if (count <= 2)
    {
        if (mask && *mask != 0 &&
            ((count == 1 && *mask != 0x4 && *mask != 0x1) || (count == 2 && *mask != 0x3)))
            return Result::fail("This file declares nonstandard mono/stereo speaker roles.");
        if (flac && mask && *mask == 0)
            return Result::fail("The FLAC channel mask declares discrete, unmapped channels.");
        if (count == 1)
        {
            result.name = "Mono";
            add(Role::centre, "Mono", "M");
        }
        else
        {
            result.name = "Stereo";
            add(Role::left, "Left", "L");
            add(Role::right, "Right", "R");
        }
        return Result::ok();
    }
    if (!mask || *mask == 0)
        return Result::fail(
            wav ? "This surround WAV has no speaker positions. Choose its documented channel order to analyze "
                  "it."
                : "Surround measurement needs a channel-mapped WAV or a FLAC with a defined speaker layout.");
    const auto bits = *mask;
    const bool back = bits == 0x37 || bits == 0x3f;
    const bool side = bits == 0x607 || bits == 0x60f;
    const bool seven = bits == 0x63f;
    const bool lfe = (bits & 8u) != 0;
    if ((!back && !side && !seven) || count != unsigned(3 + (lfe ? 1 : 0) + (seven ? 4 : 2)))
        return Result::fail("This speaker map is outside the supported 5.0, 5.1 and standard 7.1 layouts.");
    result.name = seven ? "7.1" : lfe ? "5.1" : "5.0";
    if (explicitOrder.isNotEmpty())
        result.name += " (explicit " + explicitOrder + ")";
    add(Role::left, "Front left", "L");
    add(Role::right, "Front right", "R");
    add(Role::centre, "Center", "C");
    if (lfe)
        add(Role::lfe, "Low-frequency effects", "LFE");
    // WAVE and native FLAC use ascending mask-bit order: a 7.1 rear pair
    // precedes the side pair. In a five-speaker bed BL/BR are its only surrounds.
    if (seven)
    {
        add(Role::leftRear, "Left rear", "Lrs");
        add(Role::rightRear, "Right rear", "Rrs");
    }
    add(Role::leftSurround, seven ? "Left side" : "Left surround", seven ? "Lss" : "Ls");
    add(Role::rightSurround, seven ? "Right side" : "Right surround", seven ? "Rss" : "Rs");
    return Result::ok();
}
} // namespace studio::analysisDetail
