#pragma once
#include "Session.h"
#include <array>
#include <set>

namespace studio::midiMap
{
template <class S, class F> void devices(S &session, F visit)
{
    const auto bus = [&](int track, auto &inserts, auto &post)
    {
        for (size_t i = 0; i < inserts.size(); ++i)
            visit(track, (int)i, inserts[i]);
        for (size_t i = 0; i < post.size(); ++i)
            visit(track, postSlot((int)i), post[i]);
    };
    for (size_t i = 0; i < session.tracks.size(); ++i)
    {
        auto &track = session.tracks[i];
        if (track.type == "midi")
            visit((int)i, -1, track.instrumentPlugin);
        bus((int)i, track.inserts, track.postFx);
    }
    bus(-1, session.masterInserts, session.masterPostFx);
}
inline bool matches(const MidiBinding &binding, const juce::String &id, int index, const juce::String &name)
{
    return binding.parameterId.isNotEmpty()
               ? binding.parameterId == id
               : binding.parameterIndex == index && binding.parameterName == name;
}
inline juce::Result validate(const Session &session)
{
    std::array<bool, 16 * 128> used{};
    auto result = juce::Result::ok();
    devices(session,
            [&](int, int, const PluginSlot &device)
            {
                std::set<juce::String> params;
                for (const auto &binding : device.midiBindings)
                {
                    const auto identity =
                        binding.parameterId.isNotEmpty()
                            ? binding.parameterId
                            : juce::String(binding.parameterIndex) + "/" + binding.parameterName;
                    if (binding.channel < 1 || binding.channel > 16 || binding.cc < 0 || binding.cc >= 120 ||
                        (binding.parameterId.isEmpty() &&
                         (binding.parameterIndex < 0 || binding.parameterName.isEmpty())) ||
                        !params.insert(identity).second)
                    {
                        result =
                            juce::Result::fail("The project contains an invalid MIDI controller assignment.");
                        return;
                    }
                    const auto input = (size_t)((binding.channel - 1) * 128 + binding.cc);
                    if (used[input])
                    {
                        result =
                            juce::Result::fail("One MIDI controller is assigned to more than one parameter.");
                        return;
                    }
                    used[input] = true;
                }
            });
    return result;
}
} // namespace studio::midiMap
