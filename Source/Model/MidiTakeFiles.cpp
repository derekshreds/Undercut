#include "MidiTakeFiles.h"
#include "MidiFiles.h"
#include "MidiComp.h"
#include "Conductor.h"
#include "PublishFile.h"

namespace studio
{
juce::Result exportMidiTake(const Session &s, int track, int clip, const juce::String &id,
                            const juce::File &dest)
{
    using namespace juce;
    if (!isPositiveAndBelow(track, int(s.tracks.size())) ||
        !isPositiveAndBelow(clip, int(s.tracks[size_t(track)].clips.size())))
        return Result::fail("Choose an instrument clip.");
    const auto &c = s.tracks[size_t(track)].clips[size_t(clip)];
    if (c.midiComp.takes.empty())
        return Result::fail("This clip has no MIDI take folder.");
    const auto &takes = c.midiComp.takes;
    const auto found = std::find_if(takes.begin(), takes.end(), [&](const auto &t) { return t.id == id; });
    if (found == takes.end())
        return Result::fail("This take is unavailable.");
    Session copy = s;
    auto &t = copy.tracks[size_t(track)];
    const double start = std::max(0., c.beat - c.midiComp.viewStart + found->start);
    Clip performed;
    performed.name = found->name;
    performed.beat = start;
    performed.length = found->length;
    performed.notes = found->notes;
    performed.controls = found->controls;
    performed.midiTicksPerQuarter = found->ticksPerQuarter;
    // The standalone performance begins at its own source origin, regardless of the current clip view.
    t.name = found->name;
    t.clips = {std::move(performed)};
    copy.songStart = start;
    copy.songEnd = start + found->length;
    if (dest.exists())
        return Result::fail("Choose a new MIDI file. The existing performance was kept.");
    if (auto r = dest.getParentDirectory().createDirectory(); r.failed())
        return r;
    copy.bars = std::max(copy.bars, ConductorMap(copy).barsForEnd(start + found->length));
    TemporaryFile pending(dest);
    if (auto r =
            exportMidi(copy, track, pending.getFile(), juce::Range<double>{start, start + found->length});
        r.failed())
        return r;
    return publishNewFile(pending.getFile(), dest)
               ? Result::ok()
               : Result::fail("Could not publish the exported performance.");
}
} // namespace studio
