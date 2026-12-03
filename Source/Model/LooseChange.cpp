#include "LooseChange.h"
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

constexpr double bpm = 125., sampleRate = 48000., secondsPerBeat = 60. / bpm;
constexpr auto kit = "Sources/Audio/Loose Change kit";
enum class Voice { kick, clap, hat, rim };
struct Hit { Voice voice; const char* name; double seconds; float peak; };
constexpr Hit shoe{Voice::kick, "Rubber thump", .229, .93f};
constexpr Hit hand{Voice::clap, "Palm snap", .202, .84f};
constexpr Hit wire{Voice::hat, "Wire brush", .179, .65f};
constexpr Hit pipe{Voice::rim, "Burred rim", .142, .74f};

double sine(double cycles) { return std::sin(MathConstants<double>::twoPi * cycles); }
double drop(double t, double time) { return std::exp(-t / time); }
double burst(double t, double after, double time) { return t < after ? 0. : drop(t - after, time); }

double drum(Voice voice, double t, double middle, double high)
{
    switch (voice)
    {
    case Voice::kick:
    {
        const double phase = 51.2 * t + 87. * .019 * (1. - drop(t, .019))
                           + 214. * .0021 * (1. - drop(t, .0021));
        return std::tanh(1.55 * sine(phase) * drop(t, .048)
                         + .26 * sine(2.017 * phase) * drop(t, .022)
                         + (.28 * middle + .30 * high) * drop(t, .0043));
    }
    case Voice::clap:
    {
        const auto taps = .82 * burst(t, 0., .009) + .54 * burst(t, .011, .009)
                        + .64 * burst(t, .025, .035);
        return std::tanh((.90 * middle + .55 * high) * taps
                         + .21 * sine(347. * t) * burst(t, .024, .026));
    }
    case Voice::hat:
        return (.72 * high + .35 * middle + .14 * sine(6117. * t)
                + .093 * sine(8723. * t)) * (.82 + .18 * sine(43. * t)) * drop(t, .034);
    case Voice::rim:
        return std::tanh((.59 * sine(712. * t) + .25 * sine(1517. * t) + .15 * sine(2259. * t))
                         * drop(t, .026) + (.41 * middle + .11 * high) * drop(t, .006));
    }
    return 0.;
}

Result writeKit(const File& directory)
{
    if (auto result = directory.createDirectory(); result.failed()) return result;
    for (const auto& sound : {shoe, hand, wire, pipe})
    {
        const auto frames = roundToInt(sampleRate * sound.seconds);
        AudioBuffer<float> audio(1, frames);
        Random random(int64(0xbe43f5a1) + int(sound.voice) * 17191);
        double low = 0., upper = 0.;
        for (int i = 0; i < frames; ++i)
        {
            const auto noise = 2. * double(random.nextFloat()) - 1.;
            low += .075 * (noise - low);
            upper += .48 * (noise - upper);
            const auto edge = std::min({1., i / 15., (frames - i - 1) / 100.});
            audio.setSample(0, i, float(edge * drum(sound.voice, i / sampleRate, upper - low, noise - upper)));
        }
        audio.applyGain(sound.peak / audio.getMagnitude(0, frames));
        std::unique_ptr<OutputStream> stream = directory.getChildFile(String(sound.name) + ".wav").createOutputStream();
        auto writer = WavAudioFormat().createWriterFor(stream, AudioFormatWriterOptions().withSampleRate(sampleRate)
            .withNumChannels(1).withBitsPerSample(24));
        if (!writer || !writer->writeFromAudioSampleBuffer(audio, 0, frames) || !writer->flush())
            return Result::fail("Could not write " + String(sound.name) + ".");
    }
    return Result::ok();
}

Track makeStrip(const char* type, const char* name, uint32 tint, float gain, float pan = 0.f)
{
    auto track = makeTrack(type, name, 0);
    track.colour = Colour(tint);
    track.gain = gain;
    track.pan = pan;
    return track;
}

void useInstrument(Track& track, PluginSlot slot)
{
    track.instrument = slot.identifier;
    track.instrumentPlugin = std::move(slot);
}

void strike(Track& track, const Hit& source, double at, float trim, double size = 1.)
{
    Clip clip;
    clip.name = source.name;
    clip.file = String(kit) + "/" + source.name + ".wav";
    clip.beat = at;
    const auto duration = source.seconds * size;
    clip.length = duration / secondsPerBeat;
    clip.gain.trimDb = trim;
    clip.gain.fadeOut = {duration - .007, duration, FadeLaw::smooth, false, {}};
    track.clips.push_back(std::move(clip));
}

struct BassNote { double start, length; int pitch; float velocity; };
constexpr BassNote opening[]{{.512,.351,30,.93f}, {1.306,.149,37,.70f},
                             {1.653,.263,30,.91f}, {2.522,.343,30,.88f}, {3.302,.183,33,.75f}};
constexpr BassNote answer[]{{.438,.421,30,.92f}, {1.282,.254,35,.81f}, {1.763,.166,32,.73f},
                            {2.224,.192,30,.85f}, {2.637,.655,28,.96f}, {3.565,.228,30,.83f}};
constexpr BassNote shortcut[]{{.512,.635,30,.93f}, {1.731,.167,33,.75f},
                              {2.522,.283,30,.89f}};
constexpr BassNote late[]{{.512,.402,30,.91f}, {1.303,.180,35,.72f}, {1.685,.214,32,.88f},
                          {2.438,.291,30,.90f}, {3.197,.576,28,.95f}};

struct Part { const char* name; int first, after; uint32 colour; };
constexpr Part sections[]{{"Off the kick", 0, 4, 0xff9c9780}, {"Hold the answer", 4, 8, 0xffaf8d70},
    {"Loose change", 8, 12, 0xffc0a070}, {"Back to the pocket", 12, 16, 0xff879d8e}};

Clip phrase(const Part& part)
{
    Clip clip;
    clip.name = part.name;
    clip.beat = part.first * 4.;
    clip.length = (part.after - part.first) * 4.;
    return clip;
}

template <size_t count>
void perform(Clip& low, Clip& body, const BassNote (&pattern)[count], double beat,
             int bar, double local, std::vector<Point>& openingEnvelope)
{
    for (const auto& note : pattern)
    {
        const auto at = beat + note.start;
        const bool pickup = note.velocity < .82f;
        const bool stretch = note.length > .49;
        const auto duration = note.length;
        body.notes.push_back({note.pitch, local + note.start, duration, note.velocity});
        if (!pickup || note.pitch <= 32)
            low.notes.push_back({std::min(note.pitch, 35), local + note.start + .008,
                                 duration - .026, note.velocity * .94f});
        const float start = pickup ? 12.f : 24.f;
        const auto crest = stretch ? (bar % 2 == 1 ? .73 : .53) : (pickup ? .35 : .52);
        const float peak = bar >= 8 && bar < 14 ? (stretch ? 88.f : 70.f) : (stretch ? 67.f : 52.f);
        const float colour = peak - (1.f - note.velocity) * (pickup ? 54.f : 24.f);
        openingEnvelope.insert(openingEnvelope.end(), {{at, start},
            {at + duration * (pickup ? .19 : .13), start + 5.f, Interpolation::bezier,
             pickup ? .33f : .19f, stretch ? .84f : .64f},
            {at + duration * crest, colour}, {at + duration * .87, colour * (stretch ? .84f : .64f)},
            {at + duration, 12.f}});
    }
}
}

juce::Result makeLooseChange(const File& folder, Session& result)
{
    if (folder.exists() && (!folder.isDirectory() || folder.getNumberOfChildFiles(File::findFilesAndDirectories) > 0))
        return Result::fail("Choose an empty folder for Loose Change.");
    if (auto status = createLayout(folder); status.failed()) return status;
    if (auto status = writeKit(folder.getChildFile(kit)); status.failed()) return status;

    Session song;
    song.name = "Loose Change";
    song.folder = folder;
    song.bpm = bpm;
    song.bars = 16;
    song.songEnd = 64.;
    song.loopStart = 32.;
    song.loopEnd = 48.;
    song.exportTailSeconds = .80;
    song.master = .96f;

    auto kick = makeStrip("audio", "Rubber kick", 0xffc9a278, .83f);
    auto palms = makeStrip("audio", "Dry hands", 0xffb99c83, .64f);
    auto hats = makeStrip("audio", "Wire brush", 0xffab9d89, .54f, -.095f);
    auto rim = makeStrip("audio", "Burred rim", 0xffa5a196, .56f, .23f);
    auto floor = makeStrip("midi", "Mono floor", 0xff7f9b89, 1.46f);
    auto hook = makeStrip("midi", "Low saw phrase", 0xffc5a87f, 1.65f);
    auto drums = makeStrip("group", "Drums", 0xffb0967f, 1.f);
    auto body = makeStrip("group", "Bass body", 0xffb7957a, 1.30f);
    useInstrument(floor, patch("vector", "Bass / Velvet Current", {{"voiceMode", 1}, {"oscAShape", 3},
        {"oscATune", 0}, {"oscAUnison", 1}, {"oscALevel", 96}, {"oscBLevel", 0}, {"layerBLevel", 0},
        {"cutoff", 148}, {"resonance", 0}, {"envAmount", 0}, {"ampAttack", 5.2f}, {"ampDecay", 170},
        {"ampSustain", 81}, {"ampRelease", 52}, {"delayMix", 0}, {"output", -7.3f}}));
    useInstrument(hook, patch("vector", "Bass / Low Ripple", {{"cutoff", 263}, {"stackPM", 29},
        {"macro1", 12}, {"output", -2.8f}}));

    palms.inserts = {patch("spectral-eq", "", {{"band1_enabled", 1}, {"band1_hz", 153}})};
    body.inserts = {patch("spectral-eq", "", {{"band1_enabled", 1}, {"band1_hz", 106},
        {"band8_enabled", 1}, {"band8_hz", 2100}}),
        patch("saturator", "Bass Density", {{"drive", 4.0f}, {"bias", 14}, {"tone", -3.5f}, {"mix", 74},
            {"match", 1}, {"bassProtect", 1}, {"bassCutoff", 126}, {"voicing", 1}, {"driveFocus", 1.8f},
            {"driveEnvelopeDepth", 0}, {"driveEnvelopeAttack", 27}, {"driveEnvelopeRelease", 94},
            {"driveEnvelopeSense", -26}})};
    floor.inserts = {patch("pulse-duck", "Kick Room", {{"depth", 5.0f}, {"attack", 1.8f},
        {"hold", 17}, {"recovery", 109}, {"shape", 37}, {"threshold", -28}, {"duckBelowHz", 148}})};
    floor.inserts[0].sidechainTrackId = kick.id;
    for (auto* track : {&kick, &palms, &hats, &rim}) track->outputId = drums.id;
    hook.outputId = body.id;
    song.masterInserts = {patch("compressor", "", {{"threshold", -17}, {"ratio", 1.46f}, {"attack", 25},
        {"release", 108}, {"keyHP", 65}, {"mix", 41}})};
    song.masterPostFx = {patch("limiter", "", {{"drive", 4.4f}, {"truePeak", 1}, {"ceiling", -1.2f},
        {"release", 108}})};
    if (floor.instrumentPlugin.state.isEmpty() || hook.instrumentPlugin.state.isEmpty() ||
        floor.inserts[0].state.isEmpty() || palms.inserts[0].state.isEmpty() ||
        body.inserts[0].state.isEmpty() || body.inserts[1].state.isEmpty() ||
        song.masterInserts[0].state.isEmpty() || song.masterPostFx[0].state.isEmpty())
        return Result::fail("Could not prepare the Loose Change bass, drums or mastering.");

    std::vector<Point> openingEnvelope{{0., 12}};
    for (const auto& part : sections)
    {
        song.sections.push_back({Uuid().toString(), part.name, part.first * 4., Colour(part.colour)});
        auto low = phrase(part), saw = phrase(part);
        for (int bar = part.first; bar < part.after; ++bar)
        {
            const auto beat = 4. * bar;
            const auto local = 4. * (bar - part.first);
            const bool turnaround = bar == 7 || bar == 15;
            const bool odd = (bar & 1) == 1;
            for (int step = 0; step < (turnaround ? 3 : 4); ++step)
                strike(kick, shoe, beat + step, step % 2 == 0 ? 0.f : -.64f, step == 3 ? .93 : 1.);
            strike(palms, hand, beat + 1.012, bar == 0 ? -5.7f : -3.0f);
            if (!turnaround) strike(palms, hand, beat + 3.018, -3.2f);
            if (odd && !turnaround && bar >= 5)
                strike(palms, hand, beat + 2.548, -16.9f, .47);
            for (const auto at : {.5, 1.5, 2.5, 3.5})
                if ((bar > 0 || at >= 1.5) && (!turnaround || at < 3.))
                    strike(hats, wire, beat + at + (at == 3.5 && odd ? .037 : 0.),
                           at == 1.5 ? -7.1f : -11.7f, at == 1.5 && bar >= 4 ? .90 : .56);
            if (bar >= 2 && !turnaround)
            {
                strike(rim, pipe, beat + (odd ? .803 : 2.286), odd ? -9.6f : -11.1f, .77);
                if (bar == 11) strike(rim, pipe, beat + 3.587, -12.2f, .68);
            }

            if (turnaround) perform(low, saw, shortcut, beat, bar, local, openingEnvelope);
            else if (bar == 11 || bar == 13) perform(low, saw, late, beat, bar, local, openingEnvelope);
            else if (odd) perform(low, saw, answer, beat, bar, local, openingEnvelope);
            else perform(low, saw, opening, beat, bar, local, openingEnvelope);
        }
        floor.clips.push_back(std::move(low));
        hook.clips.push_back(std::move(saw));
    }
    if (!lane(hook, hook.instrumentPlugin, "macro1", openingEnvelope) ||
        !lane(hook, hook.instrumentPlugin, "stackPM", {{0., 27}, {18., 31}, {29., 25}, {32., 34},
            {38., 31}, {42., 36}, {46., 30}, {50., 27}, {62., 26}}))
        return Result::fail("Could not write the low saw's changes.");

    song.tracks = {std::move(kick), std::move(palms), std::move(hats), std::move(rim), std::move(floor),
        std::move(hook), std::move(drums), std::move(body)};
    if (auto status = saveWorkingVersion(song, "Drive envelope parked"); status.failed()) return status;
    auto& upper = song.tracks.back();
    if (!lane(upper, upper.inserts[1], "driveEnvelopeDepth", {{0., 0}, {7., 0}, {10., 6.5f},
        {23., 7.3f}, {28., 0}, {32., 0}, {32.39, 11.45f}, {40., 11.8f}, {44., 11.f},
        {47.8, 8.5f}, {51., 5.2f}, {55., 5.2f}, {59., 0}}))
        return Result::fail("Could not write Alloy's Drive envelope depth.");

    const auto midi = folder.getChildFile("Sources/MIDI");
    if (auto status = exportMidiArrangement(song, midi.getChildFile("Loose Change - score.mid")); status.failed())
        return status;
    for (const auto index : {4, 5})
        if (auto status = exportMidi(song, index, midi.getChildFile(song.tracks[size_t(index)].name + ".mid")); status.failed())
            return status;
    if (auto status = productionNotes::publish(song,
        "A 16-bar bass-first club study. The dry kit marks the pocket. One low phrase answers with longer notes "
        "that push Alloy's Drive envelope harder than the short pickups.",
        {{"Give the kick its space", "The centered kick sets the beat before the first low F-sharp enters. "
          "The separate sine dips briefly from that kick and follows the heavier notes.",
          1, 4, {"Rubber kick", "Mono floor", "Low saw phrase"}, "Mono floor", 0, "depth"},
         {"Put the swing in the pickups", "The namesake bass phrase and rim lean into weak sixteenths. "
          "The primary kick stays on the quarter notes and the hats stay mostly straight.",
          1, 4, {"Rubber kick", "Wire brush", "Burred rim", "Low saw phrase"}, "Low saw phrase", -1, "clip:notes"},
         {"Leave a beat before the return", "The last kick and clap drop away before bar nine. "
          "The next bass note answers the returning downbeat instead of landing on it.",
          7, 9, {"Rubber kick", "Dry hands", "Low saw phrase"}, "Low saw phrase", -1, "clip:notes"},
         {"Let the long notes take the drive", "Alloy follows the changing bass level. "
          "Open Drive envelope parked in Previous saves to compare the same performance and static color.",
          9, 12, {"Low saw phrase", "Bass body", "Mono floor"}, "Bass body", 1, "driveEnvelopeDepth"},
         {"Close the bass after the fill", "The late reply shortens and the drive depth falls. "
          "Listen to the single dry kick and low phrase leave room at the end.",
          13, 16, {"Low saw phrase", "Bass body", "Rubber kick"}, "Bass body", 1, "driveEnvelopeDepth"}}); status.failed())
        return status;
    if (auto status = saveSession(song); status.failed()) return status;
    result = std::move(song);
    return Result::ok();
}
}
