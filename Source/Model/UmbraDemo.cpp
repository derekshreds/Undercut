#include "UmbraDemo.h"
#include "DubstepBass.h"
#include "ChannelRack.h"
#include "SectionMarkers.h"
#include "DubstepDrums.h"
#include "FactorySound.h"
#include "MidiFiles.h"
#include <StudioArtwork.h>
#include <array>

namespace studio
{
namespace
{
using namespace juce;
using factorySound::patch;
constexpr int sectionBars[]{0, 8, 16, 32, 40, 48, 64, 72};
constexpr const char* sectionNames[]{"Cold glass", "Ignition", "Drop I", "Weightless", "Second ascent", "Drop II", "Afterglow"};
// Two-bar harmonic rhythm. The voicings share common tones across Fm9, Dbmaj7, Abadd9 and Eb6.
constexpr int voicings[][4]{{56,60,63,67}, {53,56,60,65}, {55,58,60,63}, {55,58,63,72}};
constexpr int hook[][4]{{77,72,80,79},{77,72,75,72},{75,72,70,68},{70,75,79,77}};

Track voice(const char* name, const char* device, const char* preset, uint32 colour, float gain)
{
    auto t = makeTrack("midi", name, 0);
    t.colour = Colour(colour);
    t.instrument = device;
    t.instrumentPlugin = patch(device, preset);
    t.gain = gain;
    return t;
}

void addHarmony(Session& s, const Track& room, const Track& music)
{
    auto pad = voice("Umbra chords", "pad", "Pad / Wide Horizon", 0xff50d6c1, .68f);
    auto bells = voice("Glass signal", "vector", "Pluck / Glass Beads", 0xffa7a6ff, .78f);
    auto lead = voice("Arc response", "synth", "Lead / Hollow Reed", 0xffed94b9, .72f);
    lead.pan = -.09f;
    bells.pan = .12f;
    for (int section = 0; section < 7; ++section)
    {
        Clip chordClip, bellClip, leadClip;
        for (auto* clip : {&chordClip, &bellClip, &leadClip})
        {
            clip->name = sectionNames[section];
            clip->beat = sectionBars[section] * 4.;
            clip->length = (sectionBars[section+1] - sectionBars[section]) * 4.;
        }
        const bool drop = section == 2 || section == 5;
        const bool build = section == 1 || section == 4;
        const bool breakdown = section == 3;
        for (int bar = sectionBars[section]; bar < sectionBars[section+1]; ++bar)
        {
            const auto local = bar - sectionBars[section];
            const double at = local * 4.;
            const int shape = (local / 2) % 4;
            const auto& chord = voicings[shape];
            const auto& motif = hook[shape];
            const bool last = bar + 1 == sectionBars[section+1];
            // Leave the drop downbeat and the pre-drop inhalation to drums and bass.
            if (!drop && local % 2 == 0)
                for (int i = 0; i < 4; ++i)
                {
                    const int pitch = chord[i] + (breakdown && i == 3 ? 12 : 0);
                    const double sustain = build && local == 6 ? 3.55 : section == 6 && local == 6 ? 5.25 : 7.48;
                    chordClip.notes.push_back({pitch, at + .018*i, sustain - .018*i, .53f + .035f*i});
                }
            if (drop && local % 4 == 2)
                for (int i = 1; i < 4; ++i)
                    chordClip.notes.push_back({voicings[0][i], at + 1.5 + .008*i, section == 5 ? .45 : .78, .57f});
            if (!drop)
            {
                constexpr double offsets[]{.5, 1.25, 2.75, 3.5};
                for (int k = 0; k < 4; ++k)
                {
                    if ((bar == 0 && k < 2) || (section == 6 && (local > 6 || k > 1))
                        || (last && build && k > 0) || (!build && local % 2 && k == 1)) continue;
                    const int step = (k + (local % 2 ? 2 : 0)) % 4;
                    bellClip.notes.push_back({motif[step] + (breakdown && local == 4 ? 12 : 0),
                                              at + offsets[k], k == 2 ? .48 : .22, k == 2 ? .86f : .63f});
                }
                if (breakdown || (build && local >= 4 && !last))
                {
                    leadClip.notes.push_back({motif[0]-12, at + .04, local % 2 ? 1.45 : 2.65, .7f});
                    leadClip.notes.push_back({motif[local % 2 ? 3 : 2]-12, at + 3., .73, .58f});
                }
            }
            else
            {
                // The first drop answers the bass at the end of each pair. In the second
                // the reply climbs, then breaks into a short three-against-two cadence.
                if (local % 2 == 1)
                {
                    const int top = section == 2 ? 77 : 84;
                    leadClip.notes.push_back({top,at + 2.52,.33,.80f});
                    leadClip.notes.push_back({top - (local % 4 == 3 ? 5 : 2),at + 3.25,.47,.69f});
                }
                if (local % 4 == 3)
                    for (int k = 0; k < 3; ++k)
                        bellClip.notes.push_back({hook[0][(k + local/4)%4], at + 3. + k/3., .15, .68f-.09f*k});
            }
        }
        for (auto pair : {std::pair<Track*,Clip*>{&pad,&chordClip},{&bells,&bellClip},{&lead,&leadClip}})
            if (!pair.second->notes.empty()) pair.first->clips.push_back(std::move(*pair.second));
    }
    pad.inserts = {patch("eq","",{{"bass",-8.f},{"bassHz",220.f}})};
    bells.sends.push_back({room.id,.18f,false,true,{{0,.21f},{63,.28f},{64,.08f},{128,.32f},{189,.39f},{192,.10f},{256,.25f},{284,.42f}}});
    lead.sends.push_back({room.id,.12f,false,true});
    for (auto* t : {&pad,&bells,&lead})
    {
        t->outputId = music.id;
        s.tracks.push_back(std::move(*t));
    }
}
} // namespace

juce::Result makeUmbraDemo(const juce::File& directory, Session& destination, bool arrangementEdition)
{
    using namespace juce;
    if (directory.exists() && (!directory.isDirectory() || directory.getNumberOfChildFiles(File::findFilesAndDirectories) > 0))
        return Result::fail("Choose an empty folder for Umbra Circuit.");
    Session s;
    s.folder = directory;
    s.name = "Umbra Circuit";
    s.bpm = 145.;
    s.bars = 72;
    const uint32 colours[]{0xff53d6bf,0xffe4af62,0xffbd97f7,0xff70b5ed,0xffe79ac2,0xffad8dec,0xff66c6b0};
    for (int i = 0; i < 7; ++i)
    {
        SongSection marker;
        marker.beat = sectionBars[i] * 4.;
        marker.name = sectionNames[i];
        marker.colour = Colour(colours[i]);
        s.sections.push_back(std::move(marker));
    }
    SectionOrder single, extended;
    single.name = "Radio edit";
    for (int i : {0,2,5,6}) single.sections.push_back(s.sections[size_t(i)].id);
    extended.name = "Double drop";
    for (int i : {0,1,2,3,4,5,2,6}) extended.sections.push_back(s.sections[size_t(i)].id);
    s.sectionOrders = {std::move(single),std::move(extended)};
    s.songEnd = 288.;
    s.loopStart = 64.;
    s.loopEnd = 128.;
    s.exportTailSeconds = 2.4;
    s.master = .94f;
    s.measureMixdown = true;
    s.artwork = "Artwork/Umbra Circuit.jpg";
    if (auto r = createLayout(directory); r.failed()) return r;
    const auto cover = directory.getChildFile(s.artwork);
    if (auto r = cover.getParentDirectory().createDirectory(); r.failed()) return r;
    if (!cover.replaceWithData(StudioArtwork::UmbraCircuit_jpg, StudioArtwork::UmbraCircuit_jpgSize))
        return Result::fail("Could not write the Umbra Circuit cover.");
    auto drums = makeTrack("group", "Drum bus", 0);
    auto bass = makeTrack("group", "Bass bus", 1);
    auto music = makeTrack("group", "Melody bus", 2);
    auto room = makeTrack("return", "Glass chamber", 3);
    room.gain = .70f;
    room.inserts = {patch("reverb", "Studio chamber")};
    drums.inserts = {patch("compressor","",{{"threshold",-15.f},{"ratio",2.f},{"attack",22.f},{"release",86.f},{"mix",65.f}})};
    if (!addDubstepDrums(s) || s.tracks.empty()) return Result::fail("Could not create the Umbra Circuit drum session.");
    const String kick = s.tracks.front().id;
    for (auto& t : s.tracks) t.outputId = drums.id;
    const size_t bassStart = s.tracks.size();
    addDubstepBass(s);
    for (size_t i = bassStart; i < s.tracks.size(); ++i) s.tracks[i].outputId = bass.id;
    bass.inserts = {patch("compressor","",{{"threshold",-18.f},{"ratio",3.f},{"attack",2.f},{"release",74.f},{"mix",65.f}})};
    bass.inserts.front().sidechainTrackId = kick;
    addHarmony(s, room, music);
    auto& pad = s.tracks[s.tracks.size()-3];
    if (!factorySound::lane(pad, pad.instrumentPlugin, "tone",
            {{0,650},{28,2300},{56,5200},{64,950},{128,800},{152,3500},{184,6600},{192,1150},{256,2300},{286,580}}))
        return Result::fail("Could not bind the Drift Pad filter automation.");
    // Show the score at the top of the arrangement. Group and sidechain routing use stable IDs.
    std::rotate(s.tracks.begin(), s.tracks.end() - 3, s.tracks.end());
    for (auto* t : {&drums,&bass,&music,&room}) s.tracks.push_back(std::move(*t));
    s.masterPostFx = {patch("limiter","",{{"ceiling",-1.f},{"drive",6.f},{"truePeak",1.f},{"release",100.f}})};
    if (s.masterPostFx.front().state.isEmpty()) return Result::fail("Could not set up the mastering limiter.");
    for (size_t i = 0; i < s.tracks.size(); ++i)
    {
        const auto& t = s.tracks[i];
        for (auto* chain : {&t.inserts,&t.postFx})
            for (const auto& fx : *chain)
                if (fx.state.isEmpty()) return Result::fail("Missing effect settings on " + t.name);
        if (t.name == "Vowel motor" || t.name == "Wire reese" || t.name == "Glass chamber")
        {
            channelRack::Preset strip; File stored;
            if (auto r = channelRack::capture(s, int(i), t.name, strip); r.failed()) return r;
            if (auto r = channelRack::store(directory, strip, stored); r.failed()) return r;
        }
        if (t.type != "midi") continue;
        if (t.instrumentPlugin.state.isEmpty()) return Result::fail("Missing instrument settings on " + t.name);
        auto midi = directory.getChildFile("Sources/MIDI").getChildFile(t.name + ".mid");
        if (auto r = exportMidi(s, int(i), midi); r.failed()) return r;
    }
    if (arrangementEdition)
    {
        for(const auto& plan:s.sectionOrders)
        {
            Session version;
            if (auto r=sectionMarkers::publishVersion(s,plan.sections,plan.name,version);r.failed())return r;
        }
    }
    if (auto r = saveSession(s); r.failed()) return r;
    destination = std::move(s);
    return Result::ok();
}
}
