#pragma once

#include "MidiNoteSelection.h"
#include "MidiComp.h"
#include "MidiExpression.h"
#include <array>
#include <cmath>
#include <limits>

namespace studio::midi
{
enum class LengthEdit { gate, legato };

inline bool articulate(Clip &clip, const std::set<int> &selection, LengthEdit edit, double percent = 100.)
{
    if (!std::isfinite(clip.length) || clip.length <= 0. || selection.empty() ||
        (edit == LengthEdit::gate && (!std::isfinite(percent) || percent < 1. || percent > 400. || percent == 100.)))
        return false;

    std::array<std::vector<double>, 16> channelStarts;
    std::map<std::pair<int, int>, std::vector<double>> keyStarts;
    if (edit == LengthEdit::legato || percent > 100.)
    {
        for (const auto &note : clip.notes)
        {
            if (note.pedalCarry || note.channel < 1 || note.channel > 16 || !std::isfinite(note.beat)) continue;
            if (edit == LengthEdit::legato) channelStarts[size_t(note.channel - 1)].push_back(note.beat);
            else keyStarts[{note.channel, note.pitch}].push_back(note.beat);
        }
        for (auto &starts : channelStarts) std::sort(starts.begin(), starts.end());
        for (auto &entry : keyStarts) std::sort(entry.second.begin(), entry.second.end());
    }
    const auto nextStart = [](const std::vector<double> &starts, double from) -> std::optional<double> {
        const auto next = std::upper_bound(starts.begin(), starts.end(), from + 1.e-8);
        return next == starts.end() ? std::nullopt : std::optional<double>(*next);
    };

    std::set<int> changed;
    std::map<size_t, double> lengths;
    for (const int i : selection)
    {
        if (!juce::isPositiveAndBelow(i, int(clip.notes.size()))) continue;
        const auto &note = clip.notes[size_t(i)];
        if (note.pedalCarry || note.channel < 1 || note.channel > 16 || !std::isfinite(note.beat) ||
            !std::isfinite(note.length) || note.beat < 0. || note.length <= 0.) continue;
        double limit = clip.length;
        if (note.soundingLimit >= 0.) limit = std::min(limit, note.soundingLimit);
        const auto room = limit - note.beat;
        if (room <= 0.) continue;

        double length = note.length * percent / 100.;
        if (edit == LengthEdit::legato)
        {
            const auto following = nextStart(channelStarts[size_t(note.channel - 1)], note.beat);
            if (!following) continue;
            length = *following - note.beat;
        }
        else if (percent > 100.)
        {
            if (auto key = keyStarts.find({note.channel, note.pitch}); key != keyStarts.end())
                if (const auto following = nextStart(key->second, note.beat))
                    length = std::min(length, std::max(note.length, *following - note.beat));
        }
        length = std::clamp(length, std::min({.001, note.length, room}), room);
        if (std::abs(length - note.length) <= 1.e-10) continue;
        changed.insert(i);
        lengths.emplace(size_t(i), length);
    }
    if (changed.empty()) return false;

    auto pressure = midiEdit::pressureFor(clip, changed);
    for (auto &point : pressure)
        point.localBeat *= lengths.at(point.note) / clip.notes[point.note].length;
    for (const auto &[note, length] : lengths) clip.notes[note].length = length;
    midiEdit::followNotes(clip, pressure);
    return true;
}

inline juce::Result repeatWithinNotes(Clip& clip, std::set<int>& selection, int count)
{
    using juce::Result;
    if (selection.empty() || count < 2 || count > 4)
        return Result::fail("Select notes and choose two, three or four repeats.");
    const auto maxNotes = size_t(std::numeric_limits<int>::max());
    if (!std::isfinite(clip.beat) || !std::isfinite(clip.length) || clip.length <= 0. ||
        clip.notes.size() > maxNotes || selection.size() > (maxNotes - clip.notes.size()) / size_t(count - 1))
        return Result::fail("This clip cannot hold the repeated notes.");

    using Key = std::pair<int, int>;
    struct Attack
    {
        double start, end;
        bool selected;
    };
    std::map<Key, std::vector<Attack>> keys;
    constexpr double tolerance = 1.e-10;
    for (const int index : selection)
    {
        if (!juce::isPositiveAndBelow(index, int(clip.notes.size())))
            return Result::fail("The selected notes changed.");
        const auto& note = clip.notes[size_t(index)];
        const auto end = note.beat + note.length;
        if (!std::isfinite(note.beat) || !std::isfinite(end) || note.beat < 0. || end > clip.length + tolerance ||
            (note.soundingLimit >= 0. && note.soundingLimit < end - tolerance) ||
            note.pedalCarry || note.sostenutoCapture || note.channel < 1 || note.channel > 16 ||
            note.pitch < 0 || note.pitch > 127 || !std::isfinite(note.velocity) || note.velocity <= 0.f)
            return Result::fail("Select complete note attacks inside the clip.");
        if (note.length / count < 1. / 960. - tolerance)
            return Result::fail("A selected note is too short for that many repeats.");
        keys.try_emplace(Key{note.channel, note.pitch});
    }
    for (size_t i = 0; i < clip.notes.size(); ++i)
    {
        const auto& note = clip.notes[i];
        auto key = keys.find({note.channel, note.pitch});
        if (key == keys.end() || note.beat >= clip.length || !(note.velocity > 0.f)) continue;
        const auto end = std::min(clip.length, note.beat + note.length);
        if (end > note.beat) key->second.push_back({note.beat, end, selection.count(int(i)) != 0});
    }
    for (auto& entry : keys)
    {
        auto& attacks = entry.second;
        std::sort(attacks.begin(), attacks.end(), [](const auto& a, const auto& b) { return a.start < b.start; });
        double priorEnd = -1.;
        for (size_t i = 0; i < attacks.size(); ++i)
        {
            const auto& attack = attacks[i];
            const auto nextStart = i + 1 < attacks.size() ? attacks[i + 1].start : clip.length;
            if (attack.selected && (attack.start < priorEnd - tolerance || nextStart < attack.end - tolerance))
                return Result::fail("Separate overlapping notes on the same channel and pitch before repeating them.");
            priorEnd = std::max(priorEnd, attack.end);
        }
    }

    auto edited = clip;
    edited.notes.clear();
    edited.notes.reserve(clip.notes.size() + selection.size() * size_t(count - 1));
    std::set<int> repeated;
    for (size_t i = 0; i < clip.notes.size(); ++i)
    {
        const auto& note = clip.notes[i];
        if (selection.count(int(i)) == 0)
        {
            edited.notes.push_back(note);
            continue;
        }
        auto at = [&](int part) { return note.beat + note.length * (double(part) / count); };
        for (int part = 0; part < count; ++part)
        {
            auto hit = note;
            hit.beat = at(part);
            // Match the scheduler's absolute beat arithmetic so an off and the next on
            // share the same time, even for triplets away from beat zero.
            hit.length = (clip.beat + at(part + 1)) - (clip.beat + hit.beat);
            repeated.insert(int(edited.notes.size()));
            edited.notes.push_back(hit);
        }
    }
    // Per-key pressure and channel controls keep their original absolute MIDI times.
    if (auto result = midiComp::commitEdits(edited); result.failed()) return result;
    clip = std::move(edited);
    selection = std::move(repeated);
    return Result::ok();
}

namespace detail
{
struct ExpressionOwner
{
    size_t note;
    int zone = 0, bendRange = 0;
    bool operator==(const ExpressionOwner& other) const noexcept
    {
        return note == other.note && zone == other.zone && bendRange == other.bendRange;
    }
};
using ExpressionLinks = std::map<size_t, ExpressionOwner>;

inline bool hasMpeConfiguration(const Clip& clip)
{
    // Configuration received on either MPE master channel identifies the member channels.
    // Without it the bend, slide and channel pressure are regular channel-wide controls.
    return std::any_of(clip.controls.begin(), clip.controls.end(), [](const auto& event) {
            return event.type == MidiControlType::cc && event.number == 6 && (event.channel == 1 || event.channel == 16);
        });
}

inline juce::Result selectedMpeExpression(const Clip& clip, const std::set<int>& selection, ExpressionLinks& links)
{
    using juce::Result;
    if (!hasMpeConfiguration(clip)) return Result::ok();

    const auto endOf = [](const Note& note) {
        return note.soundingLimit < 0. ? note.beat + note.length : std::min(note.beat + note.length, note.soundingLimit);
    };
    struct Gate { size_t index; double latestEnd; };
    std::array<std::vector<Gate>, 16> gates;
    std::array<bool, 16> affected{};
    for (const auto index : selection) affected[size_t(clip.notes[size_t(index)].channel - 1)] = true;
    for (size_t i = 0; i < clip.notes.size(); ++i)
    {
        const auto& note = clip.notes[i];
        if (note.channel < 1 || note.channel > 16 || !affected[size_t(note.channel - 1)] ||
            !std::isfinite(note.beat) || !std::isfinite(endOf(note)) || note.length <= 0. || note.velocity <= 0.f)
            continue;
        gates[size_t(note.channel - 1)].push_back({i, 0.});
    }
    for (auto& channel : gates)
    {
        std::stable_sort(channel.begin(), channel.end(), [&](auto a, auto b) {
            return clip.notes[a.index].beat < clip.notes[b.index].beat;
        });
        double end = -1.;
        for (auto& gate : channel)
        {
            end = std::max(end, endOf(clip.notes[gate.index]));
            gate.latestEnd = end;
        }
    }

    std::vector<size_t> order;
    order.reserve(clip.controls.size());
    for (size_t i = 0; i < clip.controls.size(); ++i)
        if (validMidiControl(clip.controls[i])) order.push_back(i);
    std::stable_sort(order.begin(), order.end(), [&](auto a, auto b) { return clip.controls[a].beat < clip.controls[b].beat; });
    juce::MPEZoneLayout layout;
    for (const auto index : order)
    {
        const auto& event = clip.controls[index];
        if (event.type == MidiControlType::cc) layout.processNextMidiEvent(midiMessage(event));
        if (event.type != MidiControlType::pitchBend && event.type != MidiControlType::channelPressure &&
            !(event.type == MidiControlType::cc && event.number == 74)) continue;
        auto zone = layout.getLowerZone();
        if (!zone.isUsingChannelAsMemberChannel(event.channel)) zone = layout.getUpperZone();
        if (!zone.isUsingChannelAsMemberChannel(event.channel)) continue;
        const auto& channel = gates[size_t(event.channel - 1)];
        auto next = std::upper_bound(channel.begin(), channel.end(), event.beat,
            [&](double at, const Gate& gate) { return at < clip.notes[gate.index].beat; });
        std::optional<size_t> owner;
        int sounding = 0;
        while (next != channel.begin())
        {
            const auto& gate = *--next;
            if (gate.latestEnd <= event.beat) break;
            if (endOf(clip.notes[gate.index]) <= event.beat) continue;
            ++sounding;
            if (selection.count(int(gate.index)) != 0) owner = gate.index;
        }
        if (!owner) continue;
        if (sounding != 1) return Result::fail("An MPE member channel shares expression between overlapping notes.");
        links.emplace(index, ExpressionOwner{*owner, zone.getMasterChannel(), zone.perNotePitchbendRange});
    }
    return Result::ok();
}

inline juce::Result selectedExpression(const Clip& clip, const std::set<int>& selection, ExpressionLinks& links)
{
    for (const auto& pressure : midiEdit::pressureFor(clip, selection))
        links.emplace(pressure.event, ExpressionOwner{pressure.note});
    return selectedMpeExpression(clip, selection, links);
}

inline std::array<std::set<double>, 16> unselectedNoteStarts(const Clip& clip, const std::set<int>& selection,
                                                            const ExpressionLinks& expression)
{
    std::array<std::set<double>, 16> starts;
    if (std::any_of(expression.begin(), expression.end(), [](const auto& item) { return item.second.zone != 0; }))
        for (size_t index = 0; index < clip.notes.size(); ++index)
        {
            const auto& note = clip.notes[index];
            if (selection.count(int(index)) == 0 && std::isfinite(note.beat) && note.channel >= 1 && note.channel <= 16)
                starts[size_t(note.channel - 1)].insert(note.beat);
        }
    return starts;
}

inline bool crossesAttack(const std::set<double>& starts, double from, double to)
{
    if (from == to) return false;
    const auto next = starts.lower_bound(std::min(from, to));
    return next != starts.end() && *next <= std::max(from, to);
}
} // namespace detail

inline juce::Result moveNotes(Clip& clip, const std::set<int>& selection, double beats, int semitones)
{
    using juce::Result;
    if (selection.empty() || !std::isfinite(beats) ||
        std::any_of(selection.begin(), selection.end(), [&](int index) {
            if (!juce::isPositiveAndBelow(index, int(clip.notes.size()))) return true;
            const auto& note = clip.notes[size_t(index)];
            return note.channel < 1 || note.channel > 16;
        }))
        return Result::fail("The selected notes changed.");

    const auto pressure = midiEdit::pressureFor(clip, selection);
    const auto move = [&](std::vector<Note>& notes) {
        for (int index : selection)
        {
            auto& note = notes[size_t(index)];
            note.beat += beats;
            note.pitch += semitones;
            if (beats != 0. && note.soundingLimit >= 0.)
                note.soundingLimit = std::min(note.soundingLimit + beats, clip.length);
        }
    };
    if (beats == 0. || !detail::hasMpeConfiguration(clip))
    {
        move(clip.notes);
        midiEdit::followNotes(clip, pressure);
        return Result::ok();
    }

    detail::ExpressionLinks source;
    if (auto result = detail::selectedMpeExpression(clip, selection, source); result.failed()) return result;
    const auto unselectedStarts = detail::unselectedNoteStarts(clip, selection, source);
    Clip edited;
    edited.notes = clip.notes;
    edited.controls = clip.controls;
    move(edited.notes);
    for (const auto& [index, owner] : source)
    {
        auto& event = edited.controls[index];
        const auto at = edited.notes[owner.note].beat + (event.beat - clip.notes[owner.note].beat);
        if (detail::crossesAttack(unselectedStarts[size_t(event.channel - 1)], event.beat, at))
            return Result::fail("Moving these notes would carry MPE expression across an unselected note.");
        event.beat = at;
    }
    detail::ExpressionLinks destination;
    if (auto result = detail::selectedMpeExpression(edited, selection, destination); result.failed()) return result;
    if (source != destination)
        return Result::fail("Moving these notes would change which note owns MPE expression.");

    midiEdit::followNotes(edited, pressure);
    if (!source.empty() && pressure.empty())
        std::stable_sort(edited.controls.begin(), edited.controls.end(), [](const auto& a, const auto& b) {
            return a.beat < b.beat;
        });
    clip.notes = std::move(edited.notes);
    clip.controls = std::move(edited.controls);
    return Result::ok();
}

inline juce::Result stretchTiming(Clip& clip, const std::set<int>& selection, double percent, bool& changed)
{
    using juce::Result;
    changed = false;
    if (selection.empty() || clip.notes.size() > size_t(std::numeric_limits<int>::max()))
        return Result::fail("Select notes in the current clip.");
    if (!std::isfinite(percent) || percent < 25. || percent > 400.)
        return Result::fail("Enter a stretch from 25% to 400%.");
    if (!std::isfinite(clip.beat) || !std::isfinite(clip.length) || clip.length <= 0.)
        return Result::fail("The MIDI clip has an invalid duration.");
    if (percent == 100.) return Result::ok();

    constexpr double tolerance = 1.e-10;
    double anchor = clip.length;
    for (const auto index : selection)
    {
        if (!juce::isPositiveAndBelow(index, int(clip.notes.size())))
            return Result::fail("The selected notes changed.");
        const auto& note = clip.notes[size_t(index)];
        const auto end = note.beat + note.length;
        if (!std::isfinite(note.beat) || !std::isfinite(end) || note.beat < 0. || note.length <= 0. ||
            end > clip.length + tolerance || note.channel < 1 || note.channel > 16 || note.pitch < 0 || note.pitch > 127 ||
            note.pedalCarry || note.sostenutoCapture || !std::isfinite(note.soundingLimit) ||
            (note.soundingLimit >= 0. && (note.soundingLimit < end - tolerance || note.soundingLimit > clip.length + tolerance)))
            return Result::fail("Select complete note attacks inside the clip.");
        anchor = std::min(anchor, note.beat);
    }

    const auto stretch = [&](double beat) { return anchor + (beat - anchor) * percent / 100.; };
    detail::ExpressionLinks expression;
    if (auto result = detail::selectedExpression(clip, selection, expression); result.failed()) return result;
    auto edited = clip;
    for (const auto index : selection)
    {
        auto& note = edited.notes[size_t(index)];
        const auto start = stretch(note.beat), end = stretch(note.beat + note.length);
        const auto limit = note.soundingLimit < 0. ? -1. : stretch(note.soundingLimit);
        if (end > clip.length + tolerance)
            return Result::fail("The stretched notes would extend past the clip end.");
        note.beat = start;
        note.length = (clip.beat + std::min(end, clip.length)) - (clip.beat + start);
        if (note.length <= 0.) return Result::fail("A stretched note would be too short to play.");
        // A comp may carry a later pedal safety limit from its original splice.
        // It can extend to the clip boundary when the physical gate still fits.
        note.soundingLimit = std::min(limit, clip.length);
    }
    const auto unselectedStarts = detail::unselectedNoteStarts(clip, selection, expression);
    for (const auto& [index, owner] : expression)
    {
        auto& event = edited.controls[index];
        const auto time = stretch(event.beat);
        if (owner.zone != 0 && detail::crossesAttack(unselectedStarts[size_t(event.channel - 1)], event.beat, time))
            return Result::fail("Stretching would move MPE expression across an unselected note.");
        event.beat = time;
    }
    detail::ExpressionLinks destination;
    if (auto result = detail::selectedExpression(edited, selection, destination); result.failed()) return result;
    if (expression != destination)
        return Result::fail("The stretched notes would change which note owns pressure or MPE expression.");
    if (!expression.empty())
        std::stable_sort(edited.controls.begin(), edited.controls.end(), [](const auto& a, const auto& b) { return a.beat < b.beat; });
    if (midiComp::sameVisiblePerformance(edited, clip)) return Result::ok();
    if (auto result = midiComp::commitEdits(edited, "Stretched comp"); result.failed()) return result;
    clip = std::move(edited);
    changed = true;
    return Result::ok();
}
}
