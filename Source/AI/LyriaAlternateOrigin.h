#pragma once

#include <cmath>
#include <optional>
#include <juce_core/juce_core.h>

namespace studio::lyria
{
struct AlternateOrigin
{
    juce::String takeId, requestId, title, audioName, sha256;
    juce::int64 bytes = 0, sourceFrames = 0;
    double sampleRate = 0.;
    juce::Range<juce::int64> frames;
    juce::String takeRecordSHA256;
};

inline bool validAlternateOrigin(const AlternateOrigin& parent)
{
    auto safeId = [](const juce::String& id) {
        return id.isNotEmpty() && id.length() <= 128 &&
               id.containsOnly("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-_");
    };
    return safeId(parent.takeId) && safeId(parent.requestId) && parent.title.isNotEmpty() &&
        parent.title.length() <= 120 && !parent.title.containsAnyOf("\r\n\t") &&
        (parent.audioName == "source.wav" || parent.audioName == "source.mp3") &&
        parent.sha256.length() == 64 && parent.sha256.containsOnly("0123456789abcdef") &&
        (parent.takeRecordSHA256.isEmpty() ||
         (parent.takeRecordSHA256.length() == 64 && parent.takeRecordSHA256.containsOnly("0123456789abcdef"))) &&
        parent.bytes > 0 && std::isfinite(parent.sampleRate) && parent.sampleRate >= 4000. &&
        parent.sampleRate <= 768000. && parent.frames.getStart() >= 0 &&
        !parent.frames.isEmpty() && parent.frames.getEnd() <= parent.sourceFrames;
}

inline juce::String alternateParentPath(const AlternateOrigin& parent)
{
    return "Sources/Generations/" + parent.takeId + "/";
}

inline juce::Result decodeAlternateOrigin(const juce::var& brief, std::optional<AlternateOrigin>& out)
{
    const auto* metadata = brief.getDynamicObject();
    if (!metadata || !metadata->hasProperty("alternateOrigin"))
    {
        out.reset();
        return juce::Result::ok();
    }
    const auto value = brief["alternateOrigin"];
    const auto integer = [](const juce::var& v) { return v.isInt() || v.isInt64(); };
    const auto rate = value["sampleRate"];
    if (!value.isObject() || !value["takeId"].isString() || !value["requestId"].isString() ||
        !value["title"].isString() || !value["audio"].isString() || !value["sha256"].isString() ||
        !integer(value["bytes"]) || !integer(value["sourceFrames"]) || !integer(value["firstFrame"]) ||
        !integer(value["endFrame"]) || (!rate.isDouble() && !integer(rate)))
        return juce::Result::fail("Invalid alternate source metadata.");
    const auto first = juce::int64(value["firstFrame"]), end = juce::int64(value["endFrame"]);
    if (first < 0 || end <= first) return juce::Result::fail("Invalid alternate source range.");
    AlternateOrigin parent{value["takeId"].toString(), value["requestId"].toString(), value["title"].toString(),
        value["audio"].toString(), value["sha256"].toString(), juce::int64(value["bytes"]),
        juce::int64(value["sourceFrames"]), double(rate), {first, end}};
    if (value.hasProperty("takeRecordSHA256"))
    {
        const auto hash = value["takeRecordSHA256"];
        if (!hash.isString() || hash.toString().isEmpty())
            return juce::Result::fail("Invalid alternate parent take receipt.");
        parent.takeRecordSHA256 = hash.toString();
    }
    if (!validAlternateOrigin(parent)) return juce::Result::fail("Invalid alternate source metadata.");
    out = std::move(parent);
    return juce::Result::ok();
}
} // namespace studio::lyria
