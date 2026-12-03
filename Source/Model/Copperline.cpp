#include "Copperline.h"
#include "FactorySound.h"
#include "MidiFiles.h"
#include "ProductionNotes.h"
#include <juce_audio_formats/juce_audio_formats.h>
#include <algorithm>
#include <array>
#include <cmath>

namespace studio
{
namespace
{
using namespace juce;
using factorySound::lane;
using factorySound::patch;

constexpr double tempo = 124., rate = 48000., beatSeconds = 60. / tempo;
constexpr auto kit = "Sources/Audio/Copperline";
constexpr int lowFSharp = 30, highFSharp = 42, deadKey = 12;
constexpr std::array<int, 6> wirePitches{30, 33, 35, 37, 39, 40};

double decay(double time, double fall) { return std::exp(-time / fall); }
double sine(double cycles) { return std::sin(MathConstants<double>::twoPi * cycles); }
double hertz(int pitch) { return 440. * std::pow(2., double(pitch - 69) / 12.); }
String wireName(int pitch) { return pitch == highFSharp ? String("Octave pop") : "Thumb " + String(pitch); }

Result writeMono(const File& destination, AudioBuffer<float>& audio, float peak)
{
    const auto frames = audio.getNumSamples();
    const auto maximum = audio.getMagnitude(0, frames);
    if (maximum <= 0) return Result::fail("Cannot collect an empty Copperline source.");
    audio.applyGain(peak / maximum);
    std::unique_ptr<OutputStream> stream = destination.createOutputStream();
    auto writer = WavAudioFormat().createWriterFor(stream, AudioFormatWriterOptions().withSampleRate(rate)
        .withNumChannels(1).withBitsPerSample(24));
    if (!writer || !writer->writeFromAudioSampleBuffer(audio, 0, frames) || !writer->flush())
        return Result::fail("Could not write " + destination.getFileName() + ".");
    return Result::ok();
}

Result writeWire(const File& folder, int pitch)
{
    const bool pop = pitch == highFSharp;
    const auto length = pop ? .342 : .712;
    const auto frames = roundToInt(length * rate);
    const auto root = hertz(pitch);
    AudioBuffer<float> audio(1, frames);
    Random random(int64(0x896aef93) + pitch * 7001);
    struct Partial { double level, ratio, loss, strikeLoss; };
    std::array<Partial, 18> partials;
    const double pluck = pop ? .098 : .181, pickup = pop ? .718 : .761;
    for (size_t n = 0; n < partials.size(); ++n)
    {
        const auto h = double(n + 1);
        partials[n] = {std::sin(MathConstants<double>::pi * h * pluck) *
                            std::sin(MathConstants<double>::pi * h * pickup) / std::pow(h, pop ? .94 : 1.26),
                       h * std::sqrt(1. + .000041 * h * h),
                       (pop ? 6.1 : 3.4) + std::pow(h, 1.09) * (pop ? 2.34 : 2.62),
                       h <= 2 ? 0. : std::min(.37, .03 * h)};
    }
    double low = 0., mid = 0., phase = 0.;
    for (int i = 0; i < frames; ++i)
    {
        const auto time = i / rate;
        const auto noise = 2. * random.nextFloat() - 1.;
        low += .095 * (noise - low);
        mid += .41 * (noise - mid);
        phase += root * (1. + (pop ? .010 : .018) * decay(time, .012)) / rate;
        double modal = 0.;
        for (const auto& p : partials)
            modal += p.level * sine(phase * p.ratio + .043 * p.ratio) * std::exp(-time * p.loss)
                     * (1. + p.strikeLoss * decay(time, .015));
        const double contact = ((pop ? .26 : .16) * (mid - low) + .092 * (noise - mid)) *
                               (decay(time, .0073) + .24 * decay(time, .019));
        const auto fade = std::min({1., i / (pop ? 13. : 35.), (frames - i - 1) / 144.});
        audio.setSample(0, i, float(fade * std::tanh(1.37 * modal + contact)));
    }
    return writeMono(folder.getChildFile(wireName(pitch) + ".wav"), audio, pop ? .67f : .82f);
}

enum class Surface { kick, clap, hat, air };
struct Drum { Surface voice; const char* name; double seconds; float peak; };
constexpr Drum kickPrint{Surface::kick, "Copper heel", .238, .94f};
constexpr Drum clapPrint{Surface::clap, "Palm and wood", .204, .81f};
constexpr Drum hatPrint{Surface::hat, "Cut brass", .181, .65f};
constexpr Drum airPrint{Surface::air, "Wire draw", 1.03, .50f};

double percussion(const Drum& voice, double t, double band, double high)
{
    switch (voice.voice)
    {
    case Surface::kick:
    {
        const auto phase = 50.8 * t + 96. * .017 * (1. - decay(t, .017))
                                  + 232. * .0026 * (1. - decay(t, .0026));
        return std::tanh(1.63 * sine(phase) * decay(t, .051) +
                         .29 * sine(2.017 * phase) * decay(t, .023) +
                         (.35 * band + .20 * high) * decay(t, .0042));
    }
    case Surface::clap:
    {
        const auto tap = [t](double at, double time) { return t < at ? 0. : decay(t - at, time); };
        const auto shell = .93 * tap(0., .009) + .44 * tap(.013, .007) + .58 * tap(.028, .034);
        return std::tanh((.87 * band + .46 * high) * shell + .15 * sine(322 * t) * tap(.028, .027));
    }
    case Surface::hat:
        return (.67 * high + .27 * band + .10 * sine(5737 * t) + .075 * sine(8011 * t))
                * (.82 + .18 * sine(47 * t)) * decay(t, .032);
    case Surface::air:
        return (.52 * band + .23 * high + .17 * sine(185. * (voice.seconds - t) + 39. * t * t)) *
               decay(voice.seconds - t, .166) * (.79 + .21 * sine(21. * t));
    }
    return 0.;
}

Result writeKit(const File& folder)
{
    if (auto status = folder.createDirectory(); status.failed()) return status;
    for (const auto pitch : wirePitches)
        if (auto status = writeWire(folder, pitch); status.failed()) return status;
    if (auto status = writeWire(folder, highFSharp); status.failed()) return status;
    for (const auto& drum : {kickPrint, clapPrint, hatPrint, airPrint})
    {
        const auto frames = roundToInt(rate * drum.seconds);
        AudioBuffer<float> audio(1, frames);
        Random random(int64(0xa529a5b7) + 19687 * int(drum.voice));
        double low = 0., mid = 0.;
        for (int i = 0; i < frames; ++i)
        {
            const auto noise = 2. * random.nextFloat() - 1.;
            low += .069 * (noise - low);
            mid += .443 * (noise - mid);
            const auto gain = std::min({1., i / 17., (frames - i - 1) / 133.});
            audio.setSample(0, i, float(gain * percussion(drum, i / rate, mid - low, noise - mid)));
        }
        if (auto status = writeMono(folder.getChildFile(String(drum.name) + ".wav"), audio, drum.peak);
            status.failed()) return status;
    }
    return Result::ok();
}

Track strip(const char* kind, const char* name, uint32 tint, float gain, float pan = 0.f)
{
    auto track = makeTrack(kind, name, 0);
    track.colour = Colour(tint);
    track.gain = gain;
    track.pan = pan;
    return track;
}

void instrument(Track& track, PluginSlot slot)
{
    track.instrument = slot.identifier;
    track.instrumentPlugin = std::move(slot);
}

void place(Track& track, const String& name, double beat, double seconds, float gain)
{
    Clip clip;
    clip.name = name;
    clip.file = String(kit) + "/" + name + ".wav";
    clip.beat = beat;
    clip.length = seconds / beatSeconds;
    clip.gain.trimDb = gain;
    clip.gain.fadeOut = {std::max(0., seconds - .012), seconds, FadeLaw::smooth, false, {}};
    track.clips.push_back(std::move(clip));
}

enum class Part { intro, groove, lean, bare, rebuild, drop, answer, exit };
struct Section { Part part; const char* name; int first, after; uint32 tint; };
constexpr Section form[]{
    {Part::intro, "DJ entry", 0, 8, 0xff878e82}, {Part::groove, "Thumb and left hand", 8, 24, 0xffa89672},
    {Part::lean, "Stay on the floor", 24, 40, 0xffb29470}, {Part::bare, "Bare strings", 40, 48, 0xff8294a3},
    {Part::rebuild, "Set the heel", 48, 56, 0xff979c7f}, {Part::drop, "Copperline", 56, 72, 0xffc59a6e},
    {Part::answer, "Wire across the room", 72, 88, 0xffa88a93}, {Part::exit, "Mix out", 88, 104, 0xff829483}};

Clip phrase(const Section& section)
{
    Clip clip;
    clip.name = section.name;
    clip.beat = section.first * 4.;
    clip.length = (section.after - section.first) * 4.;
    return clip;
}

struct Attack { double beat, gate; int pitch; float touch; };
constexpr Attack question[]{{.419,.423,30,.94f}, {1.356,.153,33,.71f}, {1.818,.388,37,.89f},
                            {3.077,.545,30,.94f}};
constexpr Attack questionFragment[]{{.419,.423,30,.87f}, {1.356,.153,33,.64f}, {1.818,.305,37,.80f}};
constexpr Attack modalAnswer[]{{.447,.406,35,.91f}, {1.352,.244,39,.83f}, {1.822,.302,33,.81f},
                              {3.064,.682,30,.95f}};
constexpr Attack home[]{{.472,.418,30,.94f}, {1.303,.194,37,.82f}, {1.807,.194,33,.79f},
                       {2.746,.514,30,.95f}};
constexpr Attack homePop[]{{.472,.418,30,.94f}, {1.303,.194,37,.82f}, {1.807,.194,33,.79f},
                          {2.669,.227,40,.84f}, {3.188,.198,42,.97f}};
constexpr Attack laterAnswer[]{{.447,.406,35,.92f}, {1.352,.219,39,.84f}, {1.811,.278,37,.87f},
                              {3.062,.555,30,.95f}};
constexpr Attack foundation[]{{.447,.337,30,.94f}, {1.848,.285,30,.78f}, {3.109,.405,30,.91f}};
constexpr Attack sparseFoundation[]{{.476,.304,30,.81f}, {2.676,.319,30,.77f}};
constexpr std::array<std::array<int, 3>, 2> voicings{{{57, 61, 64}, {57, 59, 63}}};

template <size_t count>
void writeAttack(Clip& midi, Track& wire, Track& pops, const Attack (&notes)[count],
                 double local, double at, float scale = 1.f)
{
    for (const auto& hit : notes)
    {
        const bool pop = hit.pitch == highFSharp;
        const auto touch = hit.touch * scale;
        midi.notes.push_back({hit.pitch, local + hit.beat, hit.gate, pop ? touch * .55f : touch});
        const auto trim = 20.f * std::log10(0.18f + .82f * touch) + (pop ? -4.3f : -2.0f);
        place(pop ? pops : wire, wireName(hit.pitch), at + hit.beat, hit.gate * beatSeconds, trim);
    }
}

template <size_t count>
void writeMidi(Clip& midi, const Attack (&notes)[count], double local, float scale = 1.f)
{
    for (const auto& hit : notes)
        midi.notes.push_back({hit.pitch, local + hit.beat, hit.gate, hit.touch * scale});
}

void addStroke(Clip& clip, double local, double where, float touch)
{
    clip.notes.push_back({deadKey, local + where, .071, touch});
}

void harmony(Clip& clip, double local, bool dominant, float touch)
{
    const auto& notes = voicings[dominant ? 1u : 0u];
    for (size_t i = 0; i < notes.size(); ++i)
    {
        const auto lag = .018 * double(i);
        clip.notes.push_back({notes[i], local + .645 + lag, 1.476 - lag, touch - .028f * float(i)});
    }
}
}

juce::Result makeCopperline(const File& folder, Session& result)
{
    if (folder.exists() && (!folder.isDirectory() || folder.getNumberOfChildFiles(File::findFilesAndDirectories) > 0))
        return Result::fail("Choose an empty folder for Copperline.");
    if (auto status = createLayout(folder); status.failed()) return status;
    if (auto status = writeKit(folder.getChildFile(kit)); status.failed()) return status;
    Session song;
    song.name = "Copperline";
    song.folder = folder;
    song.bpm = tempo;
    song.bars = 104;
    song.songEnd = 416.;
    song.loopStart = 224.;
    song.loopEnd = 256.;
    song.exportTailSeconds = 2.45;
    song.master = .95f;

    auto kick = strip("audio", "Heel kick", 0xffbc9a77, .85f);
    auto clap = strip("audio", "Palms", 0xffb59283, .61f);
    auto hats = strip("audio", "Brass hats", 0xffaaa187, .55f, -.11f);
    auto air = strip("audio", "Draw noise", 0xff9199a7, .49f);
    auto sub = strip("midi", "F# floor", 0xff7d9b86, 1.37f);
    auto body = strip("midi", "Hammer line", 0xffc7a27d, 1.43f);
    auto wire = strip("audio", "Thumb strikes", 0xffb79b72, 1.14f);
    auto pops = strip("audio", "Octave pops", 0xffb08e75, .87f);
    auto mutes = strip("midi", "Dead strokes", 0xffa39384, 1.42f);
    auto keys = strip("midi", "Low chord stabs", 0xff879b9b, 1.09f);
    auto drums = strip("group", "Drum bed", 0xffb49a80, .95f);
    auto string = strip("group", "Wire body", 0xffb89879, 1.23f);

    instrument(sub, patch("vector", "Bass / Velvet Current", {{"voiceMode", 1}, {"oscAShape", 3},
        {"oscATune", 0}, {"oscAUnison", 1}, {"oscALevel", 96}, {"oscBLevel", 0}, {"layerBLevel", 0},
        {"cutoff", 151}, {"resonance", 0}, {"envAmount", 0}, {"ampAttack", 4.3f}, {"ampDecay", 162},
        {"ampSustain", 81}, {"ampRelease", 52}, {"delayMix", 0}, {"output", -7.6f}}));
    instrument(body, patch("vector", "Stack / Rubber Relay", {{"voiceMode", 1}, {"stackPM", 26}, {"stackWidth", 7},
        {"stackDrive", 10.6f}, {"cutoff", 279}, {"resonance", 46}, {"envAmount", 29}, {"ampRelease", 61},
        {"delayMix", 0}, {"output", -9.5f}}));
    instrument(mutes, patch("vector", "Stack / Rubber Relay", {{"deadNoteMode", 1}, {"deadNoteKey", deadKey},
        {"deadNoteDecay", 35}, {"deadNoteColor", 46}, {"deadNoteLevel", -5.5f}, {"delayMix", 0}, {"output", 0}}));
    instrument(keys, patch("vector", "Pad / Frozen Signal", {{"voiceMode", 0}, {"oscAShape", 2},
        {"oscAUnison", 1}, {"oscATune", 0}, {"oscALevel", 91}, {"oscBShape", 3}, {"oscBTune", 12},
        {"oscBUnison", 1}, {"oscBLevel", 17}, {"layerBLevel", 0}, {"filterMode", 0}, {"cutoff", 591},
        {"resonance", 8}, {"envAmount", 6}, {"ampAttack", 17}, {"ampDecay", 307}, {"ampSustain", 42},
        {"ampRelease", 143}, {"delayMix", 0}, {"lfoPitch", 0}, {"lfoFilter", 0}, {"output", -5.8f}}));
    sub.inserts = {patch("pulse-duck", "Kick Room", {{"depth", 4.2f}, {"attack", 1.8f},
        {"hold", 16}, {"recovery", 102}, {"shape", 39}, {"threshold", -29}, {"duckBelowHz", 145}})};
    sub.inserts[0].sidechainTrackId = kick.id;
    clap.inserts = {patch("spectral-eq", "", {{"band1_enabled", 1}, {"band1_hz", 163}})};
    mutes.inserts = {patch("spectral-eq", "", {{"band1_enabled", 1}, {"band1_hz", 228},
        {"band8_enabled", 1}, {"band8_hz", 2680}, {"output", 9.6f}})};
    string.inserts = {patch("spectral-eq", "", {{"band1_enabled", 1}, {"band1_hz", 88},
        {"band3_hz", 264}, {"band3_q", .75f}, {"band3_gain", 1.2f}, {"band8_enabled", 1}, {"band8_hz", 2370}}),
        patch("saturator", "Bass Density", {{"drive", 3.5f}, {"bias", 11}, {"tone", -3.0f},
            {"match", 1}, {"mix", 39}, {"bassProtect", 1}, {"bassCutoff", 126}, {"voicing", 1}})};
    drums.inserts = {patch("compressor", "", {{"threshold", -17.6f}, {"ratio", 1.41f},
        {"attack", 23}, {"release", 103}, {"keyHP", 71}, {"mix", 31}})};
    song.masterInserts = {patch("compressor", "", {{"threshold", -16.9f}, {"ratio", 1.45f},
        {"attack", 25}, {"release", 108}, {"keyHP", 69}, {"mix", 40}})};
    song.masterPostFx = {patch("limiter", "", {{"drive", 4.0f}, {"truePeak", 1}, {"ceiling", -1.2f}, {"release", 113}})};
    for (const auto* t : {&sub, &body, &keys, &mutes})
        if (t->instrumentPlugin.state.isEmpty()) return Result::fail("Could not prepare " + t->name + ".");
    for (const auto* t : {&sub, &clap, &mutes, &string, &drums})
        for (const auto& insert : t->inserts)
            if (insert.state.isEmpty()) return Result::fail("Could not prepare " + t->name + " processing.");
    if (song.masterInserts[0].state.isEmpty() || song.masterPostFx[0].state.isEmpty())
        return Result::fail("Could not prepare the Copperline master.");

    kick.outputId = clap.outputId = hats.outputId = drums.id;
    wire.outputId = pops.outputId = body.outputId = string.id;

    for (const auto& section : form)
    {
        song.sections.push_back({Uuid().toString(), section.name, section.first * 4., Colour(section.tint)});
        auto floor = phrase(section), notes = phrase(section), dead = phrase(section), chords = phrase(section);
        for (int bar = section.first; bar < section.after; ++bar)
        {
            const auto at = 4. * bar, local = 4. * (bar - section.first);
            const bool bare = section.part == Part::bare, last = bar == section.after - 1;
            const bool return_ = section.part == Part::drop || section.part == Part::answer;
            const bool exit = section.part == Part::exit, odd = (bar & 1) != 0;
            const int position = bar % 4;
            if (!bare)
                for (int i = 0; i < (last && !return_ && !exit ? 3 : 4); ++i)
                    place(kick, kickPrint.name, at + i, kickPrint.seconds, i % 2 == 0 ? 0.f : -.54f);
            if (!bare && bar >= 2 && bar < 102)
            {
                place(clap, clapPrint.name, at + 1.013, clapPrint.seconds, return_ ? -2.5f : -4.1f);
                if (bar == 48)
                    place(clap, clapPrint.name, at + 2.788, .109, -12.8f);
                if (!last) place(clap, clapPrint.name, at + 3.021, .187, -3.7f);
            }
            if (!bare && bar >= 4)
                for (const auto beat : {.5, 1.5, 2.5, 3.5})
                    if ((!last || beat < 3.) && (bar < 98 || beat == 1.5 || beat == 3.5))
                        place(hats, hatPrint.name, at + beat + (odd && beat == 3.5 ? .037 : 0.),
                              beat == 1.5 && !exit ? .170 : .101, beat == 1.5 ? -6.5f : -11.4f);
            if (last && !exit)
                place(air, airPrint.name, at + (bare ? 1.413 : .992), airPrint.seconds, bare ? -6.1f : -9.4f);
            if (!bare && bar >= 4 && bar < 96)
            {
                if (bar < 8 || exit || (last && section.part == Part::rebuild))
                    writeMidi(floor, sparseFoundation, local, .83f);
                else
                    writeMidi(floor, foundation, local);
            }
            if (bar < 6 || bar >= 96) continue;
            if (bar < 8 || exit || (bare && position == 2))
                writeAttack(notes, wire, pops, questionFragment, local, at, bare ? .71f : .80f);
            else if (position < 2)
                writeAttack(notes, wire, pops, question, local, at, bare ? .77f : 1.f);
            else if (position == 2)
            {
                if (section.part == Part::answer) writeAttack(notes, wire, pops, laterAnswer, local, at);
                else writeAttack(notes, wire, pops, modalAnswer, local, at);
            }
            else if ((bare || return_) && bar % 8 == 7)
                writeAttack(notes, wire, pops, homePop, local, at);
            else
                writeAttack(notes, wire, pops, home, local, at, bare ? .77f : 1.f);

            if (!exit && bar >= 8)
            {
                if (position < 2)
                {
                    addStroke(dead, local, 1.091, .45f);
                    addStroke(dead, local, 2.546, .63f);
                }
                else if (position == 2)
                    addStroke(dead, local, 2.728, .51f);
                else
                    addStroke(dead, local, 2.248, .46f);
            }
            if (bar >= 12 && !exit && (!bare || bar == 40 || bar == 46))
                harmony(chords, local, position == 2, bare ? .37f : (return_ ? .64f : .55f));
        }
        if (!floor.notes.empty()) sub.clips.push_back(std::move(floor));
        if (!notes.notes.empty()) body.clips.push_back(std::move(notes));
        if (!dead.notes.empty()) mutes.clips.push_back(std::move(dead));
        if (!chords.notes.empty()) keys.clips.push_back(std::move(chords));
    }
    if (!lane(body, body.instrumentPlugin, "cutoff", {{0., 206}, {25., 221}, {60., 248}, {112., 309}, {157., 241},
            {164., 193}, {189., 244}, {204., 271}, {224., 333}, {248., 282}, {265., 342},
            {286., 276}, {295., 309}, {338., 291}, {368., 227}, {416., 201}}))
        return Result::fail("Could not write the Hammer line tone.");

    constexpr size_t muteIndex = 8;
    song.tracks = {std::move(kick), std::move(clap), std::move(hats), std::move(air), std::move(sub),
        std::move(body), std::move(wire), std::move(pops), std::move(mutes), std::move(keys),
        std::move(drums), std::move(string)};
    auto parked = song;
    parked.tracks[muteIndex].mute = true;
    if (auto status = saveWorkingVersion(parked, "Dead strokes parked"); status.failed()) return status;

    const auto midi = folder.getChildFile("Sources/MIDI");
    if (auto status = exportMidiArrangement(song, midi.getChildFile("Copperline - score.mid")); status.failed())
        return status;
    for (const int index : {4, 5, int(muteIndex), 9})
        if (auto status = exportMidi(song, index, midi.getChildFile(song.tracks[size_t(index)].name + ".mid"));
            status.failed())
            return status;
    if (auto status = productionNotes::publish(song,
        "A 124 BPM bass-led house arrangement. A low F-sharp question repeats before B7 turns against its pedal. "
        "Original modeled string strikes and octave pops line up with the editable Hammer line.",
        {{"Hear the exact question twice", "The low thumb stroke leaves a gap. The shorter A rounds the corner "
          "into C-sharp. The second bar repeats the same notes and touch.",
          9, 16, {"Hammer line", "Thumb strikes", "F# floor", "Heel kick"}, "Hammer line", -1, "clip:notes"},
         {"Give the mute its own timing", "The quiet strokes move in the gaps after the high and low notes. "
          "The reserved key is an unpitched contact sound. Compare Dead strokes parked in Previous saves.",
          57, 64, {"Dead strokes", "Hammer line", "Heel kick"}, "Dead strokes", -1, "deadNoteLevel"},
         {"Turn B7 over the same floor", "The third bar adds B and D-sharp while the F-sharp foundation stays put. "
          "The muted chord voice moves one upper note by a semitone to guide the change.",
          25, 32, {"Low chord stabs", "Hammer line", "F# floor"}, "Low chord stabs", -1, "clip:notes"},
         {"Expose the strings", "The kick and separate sub stop. The shorter question and muted strokes still "
          "give the bass its pulse until the drums come back.",
          41, 48, {"Heel kick", "Thumb strikes", "Hammer line", "Dead strokes"}, "Hammer line", -1, "clip:notes"},
         {"Save the octave for the pickup", "The low string ends before the F-sharp pop. "
          "It arrives near the end of the eighth bar and points back to the next low note.",
          61, 64, {"Octave pops", "Hammer line", "F# floor"}, "Hammer line", -1, "clip:notes"},
         {"Let the hands make the outro", "The pitched answer gets shorter and gives way to a dry DJ exit.",
          89, 104, {"Thumb strikes", "Heel kick", "Brass hats"}, "Thumb strikes", -1, ""}}); status.failed())
        return status;
    if (auto status = saveSession(song); status.failed()) return status;
    result = std::move(song);
    return Result::ok();
}
}
