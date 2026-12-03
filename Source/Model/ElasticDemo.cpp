#include "ElasticDemo.h"
#include "Conductor.h"
#include "Elastic.h"
#include "MidiFiles.h"
#include "Groove.h"
#include <array>

namespace studio
{
namespace
{
using namespace juce;
constexpr double sourceTempo = 92., section = 12.;
constexpr int keyChange = 3;
double recordingTime(double beat)
{
    return beat * 60. / sourceTempo;
}

Result splitMapped(Track &track, const Clip &full, const ConductorMap &map)
{
    auto slices = track.clips;
    if (slices.size() != 3)
        return Result::fail("Expected the three recorded phrases.");
    for (int i = 0; i < 3; ++i)
    {
        auto part = full;
        if (i)
            if (auto r = elastic::trimLeft(part, i * section, map); r.failed())
                return r;
        part.length = section;
        part.name = slices[size_t(i)].name;
        part.id = slices[size_t(i)].id;
        if (auto r = elastic::validate(part); r.failed())
            return r;
        slices[size_t(i)] = std::move(part);
    }
    track.clips = std::move(slices);
    return Result::ok();
}
} // namespace
juce::Result makeElasticEdit(Session &s, const Track &originalNotation)
{
    using namespace juce;
    s.name = "Porcelain Room - Elastic edit";
    s.tracks[0].inserts.clear();
    s.tracks[0].parameterLanes.clear();
    for (auto &c : s.tracks[0].clips)
        c.file = "Sources/References/Mallets - clean.wav";
    Clip brushPulses;
    brushPulses.length = 3.;
    std::set<int> selected;
    for (int eighth = 0; eighth < 6; ++eighth)
    {
        selected.insert(eighth);
        brushPulses.notes.push_back({42, eighth * .5 + (eighth % 2 ? .016 : 0.), .09,
                                     eighth == 3 ? .9f : (eighth % 2 ? .35f : .52f)});
    }
    GrooveTemplate feel;
    if (auto r = groove::capture(s, brushPulses, selected, .5, 1, "Porcelain brush", feel); r.failed())
        return r;
    s.grooves.push_back(feel);
    const auto grooveFolder = s.folder.getChildFile("Grooves");
    if (auto r = grooveFolder.createDirectory(); r.failed())
        return r;
    if (auto r = groove::save(feel, grooveFolder.getChildFile("Porcelain brush.undercutgroove")); r.failed())
        return r;
    auto original = s;
    original.manifestName = "Recorded timing.undercut";
    if (auto r = saveSession(original); r.failed())
        return r;
    const ConductorMap recorded(s);
    Clip mallets = s.tracks[0].clips.front();
    mallets.length = 36;
    Clip brushes = s.tracks[3].clips.front();
    brushes.length = 36;
    if (auto r = elastic::enable(mallets, recorded); r.failed())
        return r;
    if (auto r = elastic::enable(brushes, recorded); r.failed())
        return r;
    const std::array<std::pair<double, double>, 9> accents{{{0, 0},
                                                            {6, 6},
                                                            {12, 12},
                                                            {12.625, 12.75},
                                                            {13.875, 13.75},
                                                            {15.33, 15.25},
                                                            {18, 18},
                                                            {24, 24},
                                                            {36, 36}}};
    std::vector<ElasticMarker> anchors;
    for (auto [target, source] : accents)
        anchors.push_back({target, recordingTime(source), 1.});
    if (auto r = elastic::setMarkers(mallets, std::move(anchors)); r.failed())
        return r;
    s.bpm = 106;
    s.tempos = {{6, 106, true}, {16, 122, false}, {21, 122, true}, {30, 92, false}, {33, 100, false}};
    s.conductorView = 1;
    if (auto r = validateConductor(s); r.failed())
        return r;
    const ConductorMap clock(s);
    if (auto r = splitMapped(s.tracks[3], brushes, clock); r.failed())
        return r;
    if (auto r = splitMapped(s.tracks[0], mallets, clock); r.failed())
        return r;
    auto fitted = s;
    fitted.manifestName = "Follow tempo - original key.undercut";
    if (auto r = saveSession(fitted); r.failed())
        return r;
    auto free = original;
    free.bpm = s.bpm;
    free.tempos = s.tempos;
    free.conductorView = 1;
    // Let the recordings run uninterrupted so the drift is audible at their natural speed.
    for (int t : {0, 3})
    {
        auto c = free.tracks[size_t(t)].clips.front();
        c.length = 36.;
        free.tracks[size_t(t)].clips = {std::move(c)};
    }
    free.manifestName = "Free running in new tempo.undercut";
    if (auto r = saveSession(free); r.failed())
        return r;
    if (auto r = elastic::setPitch(mallets, keyChange, clock); r.failed())
        return r;
    if (auto r = splitMapped(s.tracks[0], mallets, clock); r.failed())
        return r;
    for (int t : {1, 2})
        for (auto &c : s.tracks[size_t(t)].clips)
            for (auto &note : c.notes)
                note.pitch += keyChange;
    const auto midi = s.folder.getChildFile("Sources/MIDI");
    for (int i : {1, 2})
        if (auto r = exportMidi(s, i, midi.getChildFile(s.tracks[size_t(i)].name + " - elastic edit.mid"));
            r.failed())
            return r;
    Session notation = s;
    notation.tracks = {originalNotation};
    for (auto &note : notation.tracks.front().clips.front().notes)
    {
        const auto begin = elastic::localBeatAt(mallets, recordingTime(note.beat), clock);
        const auto end = elastic::localBeatAt(mallets, recordingTime(note.beat + note.length), clock);
        note.beat = begin;
        note.length = end - begin;
        note.pitch += keyChange;
    }
    if (auto r = exportMidi(notation, 0, midi.getChildFile("Porcelain performance - elastic edit.mid"));
        r.failed())
        return r;
    return saveSession(s);
}
} // namespace studio
