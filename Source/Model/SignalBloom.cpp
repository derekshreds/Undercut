#include "SignalBloom.h"
#include "FactorySound.h"
#include "MidiFiles.h"
#include "ProductionNotes.h"
#include "SendThrows.h"
#include <juce_audio_formats/juce_audio_formats.h>
#include <array>
#include <cmath>

namespace studio
{
namespace
{
using namespace juce;
using factorySound::lane;
using factorySound::patch;
constexpr double bpm = 126., secondsPerBeat = 60. / bpm, rate = 48000.;
constexpr auto kit = "Sources/Audio/Signal Bloom kit";

enum class Voice { kick, keys, hat, clap, pin, wave };
struct Sample { Voice voice; const char* title; double seconds; float peak; bool stereo; };
constexpr Sample felt{Voice::kick, "Felt beater", .287, .92f, false};
constexpr Sample keys{Voice::keys, "Thumbwood", .181, .72f, false};
constexpr Sample hat{Voice::hat, "Shaken foil", .246, .66f, true};
constexpr Sample clap{Voice::clap, "Palm on cloth", .221, .79f, true};
constexpr Sample pin{Voice::pin, "Porcelain pin", .117, .82f, false};
constexpr Sample wave{Voice::wave, "Pressure swell", 1.166, .57f, true};

double osc(double turns) { return std::sin(MathConstants<double>::twoPi * turns); }
double decay(double t, double time) { return std::exp(-t / time); }
double tail(double t, double at, double time) { return t < at ? 0. : decay(t - at, time); }

double material(Sample sample, double t, double stereo, double band, double high)
{
    switch (sample.voice)
    {
    case Voice::kick:
    {
        const auto phase = 48.6 * t + 101. * .019 * (1. - decay(t, .019))
                                   + 175. * .0033 * (1. - decay(t, .0033));
        return std::tanh(1.67 * osc(phase) * decay(t, .062) + .24 * osc(2.02 * phase) * decay(t, .031)
                       + (.31 * band + .18 * high) * decay(t, .0038));
    }
    case Voice::keys:
    {
        const auto phase = 347. * t + 153. * .008 * (1. - decay(t, .008));
        return std::tanh(.74 * osc(phase) * decay(t, .036) + .27 * osc(3.223 * phase) * decay(t, .018)
                       + (.38 * band + .32 * high) * decay(t, .004));
    }
    case Voice::hat:
        return (.56 * high + .25 * band + .092 * osc((6419. + stereo * 31.) * t)
                    + .066 * osc((7793. - stereo * 49.) * t)) *
               (.86 + .14 * osc((37. + stereo * 8.) * t)) * decay(t, .047 + stereo * .008);
    case Voice::clap:
    {
        const auto grain = .64 * tail(t, 0., .006) + .43 * tail(t, .013 + stereo * .002, .005)
                         + .48 * tail(t, .027 + stereo * .003, .043);
        return std::tanh((.85 * band + .55 * high) * grain +
                         .26 * osc((168. + stereo * 2.) * t) * tail(t, .027, .038));
    }
    case Voice::pin:
        return std::tanh((.47 * osc(758. * t) + .35 * osc(1889. * t) + .36 * osc(3533. * t)
                        + .19 * osc(4913. * t)) * decay(t, .018) +
                         (.62 * band + .31 * high) * decay(t, .007));
    case Voice::wave:
        return (.59 * band + .33 * high + .16 * osc((76. + stereo * 8.) * t + 114. * t * t)
                    + .066 * osc((533. - stereo * 11.) * t + 28. * t * t)) *
               decay(sample.seconds - t, .235) * (.89 + .11 * osc((17. + stereo * 4.) * t));
    }
    return 0.;
}

Result printKit(const File& directory)
{
    if (auto status = directory.createDirectory(); status.failed()) return status;
    for (auto sample : {felt, keys, hat, clap, pin, wave})
    {
        const int channels = sample.stereo ? 2 : 1;
        const auto frames = roundToInt(rate * sample.seconds);
        AudioBuffer<float> buffer(channels, frames);
        uint32_t seed = 0xc41f903du ^ (0x16d2923bu * (uint32_t(sample.voice) + 1));
        const auto random = [&] {
            seed ^= seed << 13;
            seed ^= seed >> 17;
            seed ^= seed << 5;
            return double(seed) / 2147483648. - 1.;
        };
        std::array<double, 2> low{}, middle{}, upper{};
        for (int i = 0; i < frames; ++i)
        {
            const auto linked = random();
            const auto edge = std::min({1., i / 17., (frames - i) / 127.});
            for (int channel = 0; channel < channels; ++channel)
            {
                const auto input = .65 * linked + .35 * random();
                low[channel] += .043 * (input - low[channel]);
                middle[channel] += .24 * (input - middle[channel]);
                upper[channel] += .59 * (input - upper[channel]);
                buffer.setSample(channel, i, float(edge * material(sample, i / rate, channel * 2. - 1.,
                                                                    middle[channel] - low[channel], input - upper[channel])));
            }
        }
        buffer.applyGain(sample.peak / buffer.getMagnitude(0, frames));
        std::unique_ptr<OutputStream> file = directory.getChildFile(String(sample.title) + ".wav").createOutputStream();
        auto writer = WavAudioFormat().createWriterFor(file, AudioFormatWriterOptions().withSampleRate(rate)
            .withNumChannels(channels).withBitsPerSample(24));
        if (!writer || !writer->writeFromAudioSampleBuffer(buffer, 0, frames) || !writer->flush())
            return Result::fail("Could not write " + String(sample.title) + ".");
    }
    return Result::ok();
}

Track makeStrip(const char* type, const char* name, uint32_t tint, float gain, float pan = 0.f)
{
    auto track = makeTrack(type, name, 0);
    track.colour = Colour(tint);
    track.gain = gain;
    track.pan = pan;
    return track;
}

void strike(Track& track, Sample sample, double at, float level, double length = 1.)
{
    Clip clip;
    const auto seconds = length * sample.seconds;
    clip.name = sample.title;
    clip.file = String(kit) + "/" + sample.title + ".wav";
    clip.beat = at;
    clip.length = seconds / secondsPerBeat;
    clip.gain.trimDb = level;
    clip.gain.fadeOut = {seconds - .009, seconds, FadeLaw::smooth, false, {}};
    track.clips.push_back(std::move(clip));
}

void instrument(Track& track, PluginSlot slot)
{
    track.instrument = slot.identifier;
    track.instrumentPlugin = std::move(slot);
}

struct Part { const char* name; int first, after; uint32_t tint; };
constexpr Part parts[]{
    {"Foot into the room", 0, 8, 0xff9aa78f}, {"First color", 8, 24, 0xffb3a580},
    {"Lose the floor", 24, 32, 0xff9390ac}, {"First bloom", 32, 48, 0xffce9a73},
    {"Fold in the edges", 48, 56, 0xff8497af}, {"Signal bloom", 56, 80, 0xffdfac89},
    {"Early shutters", 80, 88, 0xffa5a390}, {"Leave room to mix", 88, 96, 0xff8ea497}};
constexpr std::array<int, 4> roots{30, 26, 33, 28};
constexpr std::array<std::array<int, 4>, 4> voicings{{
    {66, 69, 73, 76}, {62, 69, 73, 80}, {64, 69, 73, 78}, {64, 68, 71, 78}}};

Clip phrase(const Part& part)
{
    Clip clip;
    clip.name = part.name;
    clip.beat = 4. * part.first;
    clip.length = 4. * (part.after - part.first);
    return clip;
}

struct Note { double beat, duration; int interval; float velocity; };
constexpr Note bassOn[]{{.516,.333,0,.88f}, {1.560,.420,0,.93f}, {2.410,.164,0,.69f}, {2.701,.263,0,.84f}, {3.573,.309,0,.83f}};
constexpr Note bassOff[]{{.437,.410,0,.88f}, {1.578,.328,0,.81f}, {2.641,.304,0,.92f}, {3.208,.148,7,.66f}, {3.558,.293,0,.81f}};
constexpr Note bassBare[]{{.516,.350,0,.87f}, {1.560,.360,0,.91f}, {2.701,.258,0,.82f}};
constexpr Note lowCall[]{{.667,.464,0,.79f}, {1.754,.516,12,.88f}, {3.153,.415,7,.78f}};
constexpr Note highCall[]{{.516,.437,0,.78f}, {1.793,.351,7,.85f}, {2.477,.497,12,.86f}};
constexpr std::array<int, 4> leadRoots{54, 54, 57, 56};

template <size_t Count>
void addNotes(Clip& clip, const Note (&notes)[Count], double origin, int root, float intensity = 1.f)
{
    for (const auto& note : notes)
        clip.notes.push_back({root + note.interval, origin + note.beat, note.duration, note.velocity * intensity});
}

void writeChord(Clip& clip, int harmony, double at, double duration, float level, bool descending)
{
    const auto& pitches = voicings[size_t(harmony)];
    for (size_t voice = 0; voice < pitches.size(); ++voice)
    {
        const auto roll = double(voice) * .021;
        const auto key = pitches[descending ? pitches.size() - 1 - voice : voice];
        clip.notes.push_back({key, at + roll, duration - roll, level - .048f * float(voice)});
    }
}
}

juce::Result makeSignalBloom(const juce::File& destination, Session& output)
{
    if (destination.exists() && (!destination.isDirectory() ||
        destination.getNumberOfChildFiles(File::findFilesAndDirectories) > 0))
        return Result::fail("Choose an empty folder for Signal Bloom.");
    if (auto status = createLayout(destination); status.failed()) return status;
    if (auto status = printKit(destination.getChildFile(kit)); status.failed()) return status;

    Session song;
    song.folder = destination;
    song.name = "Signal Bloom";
    song.bpm = bpm;
    song.bars = 96;
    song.songEnd = 384.;
    song.loopStart = 224.;
    song.loopEnd = 256.;
    song.exportTailSeconds = 2.6;
    song.master = .92f;

    auto kick = makeStrip("audio", "Felt foot", 0xffc69d83, .82f);
    auto hand = makeStrip("audio", "Cloth hands", 0xffbca090, .66f);
    auto wood = makeStrip("audio", "Low wood", 0xffa8a181, .64f, -.06f);
    auto foil = makeStrip("audio", "Foil shuffle", 0xffa1b291, .52f, .045f);
    auto porcelain = makeStrip("audio", "Bright pin", 0xff91a8bd, .59f);
    auto swell = makeStrip("audio", "Pressure wave", 0xffa297af, .42f);
    auto bass = makeStrip("midi", "Moving floor", 0xff97aa9a, 1.37f);
    auto ribbon = makeStrip("midi", "Ribbon saw", 0xffdfa485, .99f);
    auto chords = makeStrip("midi", "Canopy chords", 0xffc0a5bd, 1.18f);
    auto drums = makeStrip("group", "Drum rail", 0xffb7aa84, .94f);
    auto drive = makeStrip("group", "Bass and ribbon", 0xff97b19d, .94f);
    auto echo = makeStrip("return", "Glazed echoes", 0xff85a9bb, .88f);
    auto room = makeStrip("return", "Canopy room", 0xffa3a0b8, .84f);

    instrument(bass, patch("vector", "Bass / Velvet Current", {{"voiceModel", 0}, {"voiceMode", 1},
        {"oscAShape", 3}, {"oscATune", 0}, {"oscAUnison", 1}, {"oscALevel", 100},
        {"oscBShape", 2}, {"oscBTune", 0}, {"oscBUnison", 1}, {"oscBLevel", 13},
        {"layerBLevel", 0}, {"cutoff", 188}, {"resonance", 0}, {"envAmount", 0},
        {"ampAttack", 4.8f}, {"ampDecay", 132}, {"ampSustain", 76}, {"ampRelease", 62},
        {"lfoPitch", 0}, {"lfoFilter", 0}, {"delayMix", 0}, {"output", -5.4f}}));
    instrument(ribbon, patch("vector", "Motion / Ripple Saw", {{"voiceModel", 1}, {"voiceMode", 1},
        {"oscAShape", 2}, {"oscAUnison", 2}, {"oscADetune", 11}, {"oscAWidth", 43}, {"oscALevel", 78},
        {"oscBShape", 0}, {"oscBTune", 12}, {"oscBUnison", 4}, {"oscBDetune", 11}, {"oscBWidth", 85}, {"oscBLevel", 14},
        {"stackMix", 29}, {"stackWidth", 49}, {"stackDetune", 19}, {"stackDetuneCurve", 21},
        {"stackPhase", 32}, {"stackSub", 0}, {"stackDrive", 4.8f}, {"stackPM", 9}, {"stackRatio", 3},
        {"cutoff", 321}, {"resonance", 15}, {"envAmount", 23}, {"filterAttack", 9},
        {"filterDecay", 255}, {"filterSustain", 17}, {"ampAttack", 15}, {"ampDecay", 287},
        {"ampSustain", 42}, {"ampRelease", 154}, {"layerBLevel", 10}, {"layerBCutoff", 629},
        {"oscCShape", 0}, {"oscCTune", 12}, {"oscCUnison", 6}, {"oscCDetune", 15},
        {"oscCWidth", 81}, {"oscCLevel", 69}, {"oscDLevel", 0}, {"layerBFilterPoleMorph", 37},
        {"stereoKeyTrack", 58}, {"stereoKeyPivot", 53}, {"rippleSaw", 0}, {"rippleWheelDepth", 0},
        {"delayMix", 0}, {"output", -10.2f}}));
    instrument(chords, patch("vector", "Bass / Velvet Current", {{"voiceModel", 0}, {"voiceMode", 0},
        {"oscAShape", 2}, {"oscATune", 0}, {"oscAUnison", 3}, {"oscADetune", 10}, {"oscAWidth", 78},
        {"oscALevel", 73}, {"oscBShape", 0}, {"oscBTune", 12}, {"oscBUnison", 4}, {"oscBDetune", 14},
        {"oscBWidth", 89}, {"oscBLevel", 27}, {"layerBLevel", 0}, {"cutoff", 876}, {"resonance", 13},
        {"envAmount", 23}, {"layerAFilterDrive", 3.1f}, {"layerAFilterEnvVelocity", 24},
        {"layerAFilterKeyTrack", 21}, {"layerAPitchDrift", 4.1f}, {"layerANoise", 3},
        {"filterAttack", 42}, {"filterDecay", 581}, {"filterSustain", 19}, {"ampAttack", 29},
        {"ampDecay", 644}, {"ampSustain", 29}, {"ampRelease", 760}, {"lfoPitch", 0},
        {"lfoFilter", 0}, {"delayMix", 0}, {"output", -10.6f}}));
    kick.inserts = {patch("transient", "Tight Kick", {{"attack", 1.5f}, {"body", -1.9f}, {"mix", 53}})};
    foil.inserts = {patch("pendulum", "Hat chase", {{"depth", 24}, {"anchor", 1}, {"anchorHz", 585}, {"swing", 63}})};
    chords.inserts = {patch("chorus", "Half-note sway", {{"depth", 2.3f}, {"lowCut", 446}, {"mix", 24},
        {"stereoPhase", 114}, {"stereoAlternate", 0}, {"wetWidth", 131}, {"wetWidthAnchor", 341}})};
    drums.inserts = {patch("compressor", "", {{"threshold", -17.4f}, {"ratio", 1.41f}, {"attack", 22},
        {"release", 108}, {"keyHP", 46}, {"detectorMode", 1}, {"mix", 30}})};
    drive.inserts = {patch("pulse-duck", "Kick Room", {{"depth", 6.5f}, {"attack", 2.5f}, {"hold", 17},
        {"recovery", 166}, {"shape", 39}, {"threshold", -29}, {"duckBelowHz", 179}})};
    echo.inserts = {patch("crusher", "Dusty percussion", {{"bits", 12}, {"rate", 11200},
        {"drive", 1.4f}, {"tone", 5350}, {"mix", 25}, {"smooth", 36}}),
        patch("echo", "Dotted bounce", {{"sync", 1}, {"dualClock", 1}, {"dualFree", 0}, {"pingPong", 0},
            {"leftDivision", 4}, {"rightDivision", 6}, {"crossfeed", 80}, {"feedback", 57},
            {"lowCut", 377}, {"highCut", 4370}, {"width", 100}, {"mix", 100}, {"diffusion", 0},
            {"duckSource", 1}, {"ducking", 4}, {"duckAttackMs", 12}, {"duckRelease", 139}, {"bassMonoHz", 160}})};
    room.inserts = {patch("reverb", "Vocal plate", {{"predelay", 47}, {"decay", 1.79f},
        {"size", 46}, {"diffusion", 82}, {"bass", .49f}, {"air", .58f}, {"lowCross", 364},
        {"highCross", 5370}, {"motion", 27}, {"balance", 64}, {"width", 105}, {"earlyPan", -23},
        {"lateWidth", 78}, {"mix", 100}, {"ducking", 5.2f}, {"duckRelease", 209}, {"duckSource", 1}, {"detectorHP", 157}})};
    drive.inserts[0].sidechainTrackId = echo.inserts[1].sidechainTrackId = room.inserts[0].sidechainTrackId = kick.id;
    song.masterInserts = {patch("compressor", "", {{"threshold", -15.8f}, {"ratio", 1.46f}, {"attack", 24},
        {"release", 125}, {"detectorMode", 1}, {"mix", 31}, {"keyLP", 1790}})};
    song.masterPostFx = {patch("limiter", "", {{"drive", 4.4f}, {"truePeak", 1}, {"ceiling", -1.19f},
        {"release", 112}, {"releaseMode", 1}, {"sustainRecovery", 2.8f}, {"transientRecovery", .61f}})};
    for (const auto* strip : {&bass, &ribbon, &chords})
        if (strip->instrumentPlugin.state.isEmpty()) return Result::fail("Could not prepare " + strip->name + ".");
    for (const auto* strip : {&kick, &foil, &chords, &drums, &drive, &echo, &room})
        for (const auto& effect : strip->inserts)
            if (effect.state.isEmpty()) return Result::fail("Could not prepare processing for " + strip->name + ".");
    if (song.masterInserts[0].state.isEmpty() || song.masterPostFx[0].state.isEmpty())
        return Result::fail("Could not prepare the Signal Bloom master.");

    for (auto* strip : {&kick, &hand, &wood, &foil, &porcelain, &swell}) strip->outputId = drums.id;
    bass.outputId = ribbon.outputId = drive.id;
    chords.sends.push_back({room.id, .52f});
    ribbon.sends.push_back({room.id, .11f});
    hand.sends.push_back({room.id, .064f});
    swell.sends.push_back({room.id, .41f});
    std::vector<sendThrows::Window> throws;
    std::vector<Point> feedbackBalance{{0., 0.f, Interpolation::hold}};
    std::vector<Point> feedbackTone{{0., 0.f, Interpolation::hold}};

    for (size_t p = 0; p < std::size(parts); ++p)
    {
        const auto& part = parts[p];
        song.sections.push_back({Uuid().toString(), part.name, part.first * 4., Colour(part.tint)});
        auto floor = phrase(part), lead = phrase(part), harmony = phrase(part);
        for (int n = part.first; n < part.after; ++n)
        {
            const auto down = n * 4., local = (n - part.first) * 4.;
            const bool quiet = p == 2 || p == 4, wide = p == 3 || p == 5;
            const bool last = n == part.after - 1, odd = n % 2 == 1;
            const int change = n / 2 % 4;
            if (!quiet || (p == 4 && n < 51))
                for (int beat = 0; beat < (last && p < 7 ? 3 : 4); ++beat)
                    strike(kick, felt, down + beat, beat == 0 ? 0.f : -.37f, quiet ? .59 : .93);
            if (n >= 2 && n < 92 && !quiet)
            {
                strike(hand, clap, down + 1.022, wide ? -3.8f : -6.8f);
                if (!last) strike(hand, clap, down + 3.038, -5.6f, .93);
                if (n % 4 == 1) strike(hand, clap, down + 2.823, -14.6f, .61);
            }
            constexpr double woodHit[][4]{{.306, 1.674, 2.291, 3.362}, {.816, 1.358, 2.588, 3.804}};
            if (n >= 3 && n < 91)
                for (int i = 0; i < 4; ++i)
                {
                    if ((quiet && i != 2) || (last && i > 1) || (n < 7 && i % 2)) continue;
                    strike(wood, keys, down + woodHit[odd ? 1 : 0][i],
                           quiet ? -14.5f : (i % 2 ? -9.2f : -6.9f), i % 2 ? .62 : .85);
                }
            constexpr double foilAt[]{.292, .513, .832, 1.326, 1.543, 2.055, 2.521, 2.858, 3.278, 3.528, 3.831};
            for (size_t i = 0; i < std::size(foilAt); ++i)
            {
                if ((quiet && (i != 6 || odd)) || (n < 5 && i % 3 != 1) || (n >= 91 && i % 3 != 1) ||
                    (last && i >= 8) || (odd && i == 5)) continue;
                const bool open = i == 1 || i == 4 || i == 6 || i == 9;
                strike(foil, hat, down + foilAt[i] + .002 * ((n + i) % 4), open ? -6.5f : -12.1f, open ? .87 : .49);
            }
            if (wide || (n >= 11 && n < 87 && n % 4 == 3))
            {
                const auto at = down + (odd ? 2.595 : 2.439);
                strike(porcelain, pin, at, wide ? -4.5f : -8.9f);
                const auto direction = throws.size() % 2 == 0 ? 1.f : -1.f;
                const auto amount = wide ? 1.f : .62f;
                throws.push_back({porcelain.id, {at - .026, at + .245}});
                feedbackBalance.push_back({at - .17, amount * direction * 78.f, Interpolation::hold});
                const auto firstDelay = direction > 0.f ? .5 : 2. / 3.;
                feedbackTone.push_back({at - .17, 0.f, Interpolation::hold});
                feedbackTone.push_back({at + firstDelay + .30, amount * direction * 69.f, Interpolation::hold});
            }
            if ((last && p < 7) || n == 29 || n == 53 || n == 63 || n == 71)
                strike(swell, wave, down + 1.391, quiet ? -6.5f : -9.9f);
            if ((!quiet || (p == 4 && n < 50)) && n >= 3 && n < 94)
            {
                if (n < 7 || last || n >= 89) addNotes(floor, bassBare, local, roots[size_t(change)]);
                else if (odd) addNotes(floor, bassOff, local, roots[size_t(change)]);
                else addNotes(floor, bassOn, local, roots[size_t(change)]);
            }
            if (wide && !last)
            {
                if (odd) addNotes(lead, highCall, local, leadRoots[size_t(change)]);
                else addNotes(lead, lowCall, local, leadRoots[size_t(change)]);
            }
            else if ((n >= 13 && n < 21 && n % 4 == 3) || n == 30 || n == 52 || n == 54)
                addNotes(lead, lowCall, local, leadRoots[size_t(change)], .66f);
            if ((wide && !odd) || (quiet && !odd) || (n >= 9 && n < 24 && n % 4 == 1) || n == 81 || n == 83)
                writeChord(harmony, change, local + (quiet ? .432 : 1.092), quiet ? 2.88 : 1.59,
                           quiet ? .77f : .69f, change % 2 != 0);
            if (p == 5 && n % 4 == 3)
                writeChord(harmony, change, local + .383, .88, .61f, change % 2 == 0);
        }
        for (auto [strip, clip] : {std::pair{&bass, &floor}, std::pair{&ribbon, &lead}, std::pair{&chords, &harmony}})
            if (!clip->notes.empty()) strip->clips.push_back(std::move(*clip));
    }
    if (!lane(ribbon, ribbon.instrumentPlugin, "rippleSaw", {{0, 0}, {87, 10}, {121, 16}, {128, 24},
            {151, 76}, {172, 57}, {188, 24}, {207, 9}, {224, 27}, {236, 67}, {244, 92},
            {256, 87}, {269, 40}, {281, 88}, {295, 75}, {303, 29}, {318, 54}, {335, 4}}) ||
        !lane(room, room.inserts[0], "lateWidth", {{0, 78}, {88, 85}, {122, 124}, {128, 79}, {176, 120},
            {208, 92}, {224, 80}, {236, 111}, {252, 144}, {261, 102}, {281, 132}, {326, 85}}))
        return Result::fail("Could not prepare the Signal Bloom synth and room moves.");
    const auto echoId = echo.id;
    song.tracks = {std::move(kick), std::move(hand), std::move(wood), std::move(foil), std::move(porcelain),
        std::move(swell), std::move(bass), std::move(ribbon), std::move(chords), std::move(drums),
        std::move(drive), std::move(echo), std::move(room)};
    bool added = false;
    if (auto status = sendThrows::write(song, throws, echoId, 0., .78f, added, -.98f); status.failed()) return status;
    if (auto status = saveWorkingVersion(song, "Even feedback tails"); status.failed()) return status;
    auto& glazed = song.tracks[11];
    if (!lane(glazed, glazed.inserts[1], "feedbackBalance", feedbackBalance) ||
        !lane(glazed, glazed.inserts[1], "feedbackToneSpread", feedbackTone))
        return Result::fail("Could not prepare the moving echo feedback.");

    const auto midi = destination.getChildFile("Sources/MIDI");
    if (auto status = exportMidiArrangement(song, midi.getChildFile("Signal Bloom - score.mid")); status.failed())
        return status;
    for (int track : {6, 7, 8})
        if (auto status = exportMidi(song, track, midi.getChildFile(song.tracks[size_t(track)].name + ".mid"));
            status.failed()) return status;
    if (auto status = productionNotes::publish(song,
        "A progressive tech-house mix at 126 BPM. Four voiced chords build over a moving mono bass, "
        "while a small porcelain hit sends a chain of replies behind the next bar.",
        {{"Leave space on the floor", "Follow the four bass roots. The kick clears the bottom of the shared bass and saw bus.",
          57, 64, {"Felt foot", "Moving floor", "Bass and ribbon"}, "Bass and ribbon", 0, "duckBelowHz"},
         {"Roll the harmony", "Listen to how the chords stagger their attacks, then follow the Ribbon saw into the opening filter.",
          57, 64, {"Canopy chords", "Ribbon saw"}, "Ribbon saw", -1, "rippleSaw"},
         {"Color only the echoes", "Grain comes before Echo on the return. The source pin remains dry and sharp in Drum rail.",
          57, 64, {"Bright pin", "Glazed echoes"}, "Glazed echoes", 0, "mix"},
         {"Pass the tail to the other speaker",
          juce::String::fromUTF8(u8"The first repeat follows the pin’s send pan. Feedback Balance then moves its trail. "
                                "Written Tone Spread waits for the first tap and colors the decay. Compare Even feedback tails in Previous saves."),
          57, 64, {"Bright pin", "Glazed echoes"}, "Glazed echoes", 1, "feedbackBalance"},
         {"Let the canopy grow", "The plate tail widens across the answer while the dry kick clears space in its sidechain detector.",
          57, 64, {"Canopy chords", "Canopy room"}, "Canopy room", 0, "lateWidth"}}); status.failed())
        return status;
    if (auto status = saveSession(song); status.failed()) return status;
    output = std::move(song);
    return Result::ok();
}
}
