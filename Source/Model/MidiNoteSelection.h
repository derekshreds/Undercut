#pragma once
#include "MidiComp.h"
#include "Session.h"
#include <map>
#include <set>

namespace studio::midiEdit
{
inline juce::Result swapPitchRows(Clip& clip, int source, int target, const std::set<int>& channels)
{
    using juce::Result;
    if (source < 0 || source > 127 || target < 0 || target > 127 || source == target || channels.empty() ||
        *channels.begin() < 1 || *channels.rbegin() > 16)
        return Result::fail("Choose two different note rows in the same clip.");
    if (std::none_of(clip.notes.begin(), clip.notes.end(), [&](const auto& note) {
            return note.pitch == source && channels.count(note.channel) != 0;
        }))
        return Result::fail("The source note row is empty.");

    auto edited = clip;
    auto exchange = [&](int& pitch, int channel) {
        if (channels.count(channel) == 0) return;
        if (pitch == source) pitch = target;
        else if (pitch == target) pitch = source;
    };
    for (auto& note : edited.notes)
        exchange(note.pitch, note.channel);
    // Poly pressure is addressed to an entire MIDI key, including events
    // before the first attack. Preserve order and swap both keys' histories.
    for (auto& event : edited.controls)
        if (event.type == MidiControlType::polyPressure)
            exchange(event.number, event.channel);
    if (auto result = midiComp::commitEdits(edited); result.failed()) return result;
    clip = std::move(edited);
    return Result::ok();
}

struct LinkedPressure
{
    size_t event, note;
    double localBeat;
};
inline std::vector<LinkedPressure> pressureFor(const Clip &clip, const std::set<int> &selected)
{
    std::vector<LinkedPressure> result;
    if (selected.empty() || std::none_of(clip.controls.begin(), clip.controls.end(),
                                         [](const auto &e) { return e.type == MidiControlType::polyPressure; }))
        return result;
    // MIDI poly pressure has a channel and key, but no note ID. The latest sounding onset owns it.
    // An equal-onset tie belongs to the later item in the clip's note order.
    struct Interval
    {
        size_t note;
        double latestEnd;
    };
    using Key = std::pair<int, int>;
    std::map<Key, std::vector<Interval>> notes;
    for (int i : selected)
        if (juce::isPositiveAndBelow(i, int(clip.notes.size())))
        {
            const auto &n = clip.notes[size_t(i)];
            notes[{n.channel, n.pitch}];
        }
    for (size_t i = 0; i < clip.notes.size(); ++i)
    {
        const auto &n = clip.notes[i];
        auto key = notes.find({n.channel, n.pitch});
        if (key != notes.end())
            key->second.push_back({i, 0.});
    }
    for (auto &[key, list] : notes)
    {
        std::stable_sort(list.begin(), list.end(),
                         [&](auto a, auto b) { return clip.notes[a.note].beat < clip.notes[b.note].beat; });
        double end = -1.;
        for (auto &i : list)
        {
            const auto &n = clip.notes[i.note];
            end = std::max(end, n.beat + n.length);
            i.latestEnd = end;
        }
    }
    for (size_t i = 0; i < clip.controls.size(); ++i)
    {
        const auto &e = clip.controls[i];
        if (e.type != MidiControlType::polyPressure)
            continue;
        const auto key = notes.find({e.channel, e.number});
        if (key == notes.end())
            continue;
        const auto &list = key->second;
        auto up = std::upper_bound(list.begin(), list.end(), e.beat,
                                   [&](double t, const Interval &v) { return t < clip.notes[v.note].beat; });
        while (up != list.begin())
        {
            const auto item = *--up;
            if (item.latestEnd <= e.beat)
                break;
            const auto &n = clip.notes[item.note];
            if (e.beat >= n.beat + n.length)
                continue;
            if (selected.count(int(item.note)))
                result.push_back({i, item.note, e.beat - n.beat});
            break;
        }
    }
    return result;
}
inline void followNotes(Clip &clip, const std::vector<LinkedPressure> &points)
{
    for (auto p : points)
    {
        if (p.note >= clip.notes.size() || p.event >= clip.controls.size())
            continue;
        const auto &n = clip.notes[p.note];
        auto &e = clip.controls[p.event];
        e.number = n.pitch;
        e.channel = n.channel;
        e.beat = n.beat + std::clamp(p.localBeat, 0., std::max(0., n.length - std::min(1.e-7, n.length * .01)));
    }
    if (!points.empty())
        std::stable_sort(clip.controls.begin(), clip.controls.end(),
                         [](const auto &a, const auto &b) { return a.beat < b.beat; });
}
struct NoteCopy
{
    std::vector<Note> notes;
    std::vector<MidiControl> pressure;
    double first = 0., duration = 0.;
};
inline NoteCopy copyNotes(const Clip &clip, const std::set<int> &selection)
{
    NoteCopy copy;
    double end = 0.;
    for (int i : selection)
    {
        if (!juce::isPositiveAndBelow(i, int(clip.notes.size())))
            continue;
        const auto &n = clip.notes[size_t(i)];
        copy.first = copy.notes.empty() ? n.beat : std::min(copy.first, n.beat);
        end = std::max(end, n.beat + n.length);
        copy.notes.push_back(n);
    }
    for (auto &n : copy.notes)
        n.beat -= copy.first;
    for (auto link : pressureFor(clip, selection))
    {
        auto e = clip.controls[link.event];
        e.beat -= copy.first;
        copy.pressure.push_back(e);
    }
    copy.duration = end - copy.first;
    return copy;
}
// MIDI notes and poly pressure travel together between piano-roll windows in this application.
inline NoteCopy &clipboard()
{
    static NoteCopy selection;
    return selection;
}
} // namespace studio::midiEdit
