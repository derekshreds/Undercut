#pragma once

#include <juce_core/juce_core.h>
#include <optional>

namespace studio
{
struct AudioInputRoute
{
    static constexpr int maxChannels = 1024;
    int left = -1, right = -1;

    bool automatic() const noexcept { return left == -1 && right == -1; }
    bool stereo() const noexcept { return right >= 0; }
    bool valid() const noexcept
    {
        return automatic() || (left >= 0 && left < maxChannels && right >= -1 && right < maxChannels && left != right);
    }
    bool operator==(AudioInputRoute other) const noexcept { return left == other.left && right == other.right; }
    bool operator!=(AudioInputRoute other) const noexcept { return !(*this == other); }

    juce::String label() const
    {
        if (automatic()) return "Automatic input";
        if (!stereo()) return "Input " + juce::String(left + 1) + " mono";
        return "Inputs " + juce::String(left + 1) + " / " + juce::String(right + 1);
    }
};

inline juce::var encodeAudioInputRoute(AudioInputRoute route)
{
    juce::Array<juce::var> channels{route.left + 1};
    if (route.stereo()) channels.add(route.right + 1);
    return juce::var(std::move(channels));
}

inline std::optional<AudioInputRoute> decodeAudioInputRoute(const juce::var& value)
{
    const auto* channels = value.getArray();
    if (!channels || channels->isEmpty() || channels->size() > 2) return {};
    auto parse = [](const juce::var& channel) -> int
    {
        const auto n = juce::int64(channel);
        return (channel.isInt() || channel.isInt64()) && n >= 1 && n <= AudioInputRoute::maxChannels ? int(n - 1) : -2;
    };
    const AudioInputRoute route{parse(channels->getReference(0)), channels->size() == 2 ? parse(channels->getReference(1)) : -1};
    return route.valid() ? std::optional<AudioInputRoute>{route} : std::nullopt;
}
}
