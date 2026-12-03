#pragma once

#include "../Model/MidiHarmony.h"
#include "../Model/Session.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <juce_audio_basics/juce_audio_basics.h>

namespace studio::midiReferenceNotes
{
struct Region
{
    int pitch;
    juce::Range<double> beats;
};

struct Layer
{
    juce::String name;
    juce::Colour colour;
    std::vector<Region> notes;
};

struct Selection
{
    juce::StringArray tracks;
    juce::String harmonyTrack;
};

struct ChordSpan
{
    juce::Range<double> beats;
    juce::String name, notes;
};

inline bool canReference(const Track& candidate, const juce::String& edited)
{
    return candidate.type == "midi" && candidate.id != edited;
}

inline std::vector<Layer> project(const Session& session, const juce::String& edited, const Clip& active,
                                  const juce::StringArray& tracks)
{
    if (tracks.isEmpty() || active.length <= 0. || !std::isfinite(active.beat) || !std::isfinite(active.length)) return {};
    std::vector<Layer> layers;
    const double end = active.beat + active.length;
    for (const auto& track : session.tracks)
    {
        if (!canReference(track, edited) || !tracks.contains(track.id)) continue;
        Layer layer{track.name, track.colour, {}};
        for (const auto& clip : track.clips)
        {
            if (!std::isfinite(clip.beat) || !std::isfinite(clip.length) || clip.length <= 0.) continue;
            const auto clipEnd = clip.beat + clip.length;
            if (clipEnd <= active.beat || clip.beat >= end) continue;
            for (const auto& note : clip.notes)
            {
                if (!juce::isPositiveAndBelow(note.pitch, 128) || !(note.velocity > 0.f) ||
                    note.channel < 1 || note.channel > 16 || !std::isfinite(note.beat) || !std::isfinite(note.length)) continue;
                const double first = std::max(active.beat, clip.beat + std::max(0., note.beat));
                double last = std::min({end, clipEnd, clip.beat + note.beat + note.length});
                if (note.soundingLimit >= 0.) last = std::min(last, clip.beat + note.soundingLimit);
                if (last > first)
                    layer.notes.push_back({note.pitch, {first - active.beat, last - active.beat}});
            }
        }
        if (!layer.notes.empty()) layers.push_back(std::move(layer));
    }
    return layers;
}

inline std::vector<ChordSpan> chords(const Layer& layer)
{
    struct Edge { double beat; int pitch, count; };
    std::vector<Edge> edges;
    edges.reserve(layer.notes.size() * 2);
    for (const auto& note : layer.notes)
    {
        if (!juce::isPositiveAndBelow(note.pitch, 128) || note.beats.isEmpty()) continue;
        edges.push_back({note.beats.getStart(), note.pitch, 1});
        edges.push_back({note.beats.getEnd(), note.pitch, -1});
    }
    std::sort(edges.begin(), edges.end(), [](const auto& a, const auto& b) { return a.beat < b.beat; });

    std::vector<ChordSpan> result;
    std::array<int, 128> held{};
    const auto pitchClass = [](int pitch) { return juce::MidiMessage::getMidiNoteName(pitch, true, false, 4); };
    for (size_t i = 0; i < edges.size();)
    {
        const auto start = edges[i].beat;
        do { held[size_t(edges[i].pitch)] += edges[i].count; ++i; }
        while (i < edges.size() && edges[i].beat <= start + 1.e-10);
        if (i == edges.size()) break;
        const juce::Range<double> beats(start, edges[i].beat);
        if (beats.getLength() < 1. / 12.) continue; // Leave the quick individual attacks of a strum unlabeled.

        int lowest = -1, mask = 0;
        juce::StringArray pitches;
        for (int n = 0; n < int(held.size()); ++n)
            if (held[size_t(n)] > 0)
            {
                if (lowest < 0) lowest = n;
                mask |= 1 << (n % 12);
                pitches.add(juce::MidiMessage::getMidiNoteName(n, true, true, 4));
            }
        juce::StringArray classes, candidates;
        for (int root = 0; root < 12; ++root)
        {
            if ((mask & (1 << root)) == 0) continue;
            classes.add(pitchClass(root));
            const auto rotated = ((mask >> root) | (mask << (12 - root))) & 4095;
            if (const auto* suffix = midiHarmony::chordSuffix(rotated))
                candidates.add(pitchClass(root) + suffix + (root == lowest % 12 ? juce::String{} : "/" + pitchClass(lowest)));
        }
        if (classes.size() < 3) continue;
        const auto name = candidates.isEmpty() ? classes.joinIntoString(" ") : candidates.joinIntoString(" or ");
        const auto notes = pitches.joinIntoString(" ");
        if (!result.empty() && result.back().beats.getEnd() == start && result.back().notes == notes)
            result.back().beats.setEnd(beats.getEnd());
        else
            result.push_back({beats, name, notes});
    }
    return result;
}
} // namespace studio::midiReferenceNotes
