#include "TakeScore.h"
#include "ScoreGuide.h"
#include "../Model/MidiComp.h"
#include "../Model/Conductor.h"

namespace studio::lyria
{
juce::Result takeScore(const Session &s, int track, int clip, const juce::String &id, TakeScore &out)
{
    using namespace juce;
    if (!isPositiveAndBelow(track, int(s.tracks.size())) ||
        !isPositiveAndBelow(clip, int(s.tracks[size_t(track)].clips.size())))
        return Result::fail("Choose a MIDI clip.");
    const auto &c = s.tracks[size_t(track)].clips[size_t(clip)];
    auto t = std::find_if(c.midiComp.takes.begin(), c.midiComp.takes.end(),
                          [&](const auto &source) { return source.id == id; });
    if (t == c.midiComp.takes.end())
        return Result::fail("Choose a saved MIDI take.");
    const double from = std::max(0., t->start - c.midiComp.viewStart),
                 to = std::min(c.length, t->start + t->length - c.midiComp.viewStart);
    if (to <= from)
        return Result::fail("The selected performance is outside this clip view.");
    Session performed = s;
    auto &selected = performed.tracks[size_t(track)].clips[size_t(clip)];
    if (auto r = midiComp::selectRange(selected, id, from, to); r.failed())
        return r;
    Clip visible;
    if (auto r = midiComp::slice(selected, from, to, visible); r.failed())
        return r;
    visible.name = t->name;
    selected = std::move(visible);
    TakeScore drafted;
    drafted.name = t->name;
    drafted.bpm = ConductorMap(s).tempoAt(selected.beat);
    drafted.text = scoreGuide(performed, track, clip, false);
    if (drafted.text.isEmpty())
        return Result::fail("This take has no visible MIDI performance to describe.");
    int minimum = 128, maximum = -1;
    for (const auto &note : t->notes)
    {
        const double release = t->start - c.midiComp.viewStart + note.beat + note.length;
        if (release < from || release > to)
            continue;
        const int velocity = juce::jlimit(0, 127, juce::roundToInt(note.releaseVelocity * 127.f));
        minimum = std::min(minimum, velocity);
        maximum = std::max(maximum, velocity);
    }
    if (maximum > 0)
    {
        const String line = "Key release velocity " + String(minimum) +
                            (minimum == maximum ? String{} : " to " + String(maximum)) + " of 127.\n";
        const auto newline = drafted.text.indexOfChar('\n');
        const int split = newline < 0 ? 0 : newline + 1;
        drafted.text = drafted.text.substring(0, split) + line + drafted.text.substring(split);
        if (drafted.text.length() > maxScoreCharacters)
        {
            const int limit = drafted.text.substring(0, maxScoreCharacters - 4).lastIndexOfChar('\n');
            drafted.text = drafted.text.substring(0, limit > 0 ? limit : maxScoreCharacters - 4) + "\n...";
        }
    }
    out = std::move(drafted);
    return Result::ok();
}
} // namespace studio::lyria
