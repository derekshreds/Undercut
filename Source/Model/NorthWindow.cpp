#include "NorthWindow.h"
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
constexpr double bpm = 124., secondsPerBeat = 60. / bpm, rate = 48000.;
constexpr auto kit = "Sources/Audio/North Window kit";

enum class Voice { kick, wood, hat, clap, skin, intake };
struct Sample { Voice voice; const char* name; double seconds; float peak; bool stereo; };
constexpr Sample heel{Voice::kick, "Lacquer heel", .277, .93f, false};
constexpr Sample wood{Voice::wood, "Oak snap", .168, .77f, false};
constexpr Sample hat{Voice::hat, "Trailing brush", .247, .66f, true};
constexpr Sample clap{Voice::clap, "Pulled cloth", .255, .79f, true};
constexpr Sample skin{Voice::skin, "Leather drum", .243, .77f, false};
constexpr Sample intake{Voice::intake, "Reverse window tone", 1.378, .65f, true};

double osc(double turns) { return std::sin(MathConstants<double>::twoPi * turns); }
double fall(double t, double dur) { return std::exp(-t / dur); }
double hit(double t, double delay, double dur) { return t < delay ? 0. : fall(t - delay, dur); }

double sampleAt(Sample sample, double t, double side, double band, double high)
{
    switch (sample.voice)
    {
        case Voice::kick:
        {
            const auto phase = 47.2 * t + 117. * .017 * (1. - fall(t, .017))
                                       + 168. * .0031 * (1. - fall(t, .0031));
            return std::tanh(1.72 * osc(phase) * fall(t, .057) + .14 * osc(2.16 * phase) * fall(t, .023)
                           + (.27 * band + .22 * high) * fall(t, .0039));
        }
        case Voice::wood:
        {
            const auto phase = 414. * t + .879 * (1. - fall(t, .016));
            return std::tanh(.61 * osc(phase) * fall(t, .030) + .39 * osc(2.897 * phase) * fall(t, .011)
                           + (.61 * band + .23 * high) * fall(t, .0051));
        }
        case Voice::hat:
            return (.67 * high + .26 * band + .093 * osc((5523. + side * 35.) * t)
                    + .060 * osc((8127. - side * 43.) * t)) *
                   (.83 + .17 * osc((32. + side * 9.) * t)) * fall(t, .045 + side * .010);
        case Voice::clap:
        {
            const auto scrape = .58 * hit(t, 0., .007) + .31 * hit(t, .012 + side * .002, .006)
                              + .59 * hit(t, .030 - side * .004, .043);
            return std::tanh((.79 * band + .57 * high) * scrape
                           + .28 * osc((208. + side * 2.) * t) * hit(t, .018, .037));
        }
        case Voice::skin:
        {
            const auto phase = 217. * t + 1.29 * (1. - fall(t, .027));
            return std::tanh(.75 * osc(phase) * fall(t, .061) + .29 * osc(1.949 * phase) * fall(t, .031)
                           + (.34 * band + .25 * high) * fall(t, .0051));
        }
        case Voice::intake:
        {
            const auto left = sample.seconds - t;
            const auto phase = 391.9954 * left;
            const auto voice = .56 * osc(phase) + .24 * osc((1.5 + .0024 * side) * phase) +
                               .17 * osc((2.001 - .0018 * side) * phase) +
                               .052 * osc(3.01 * phase + .25 * osc(left * 4));
            return (.64 * voice + .28 * band + .15 * high) * fall(left, .286) *
                   (.88 + .12 * osc((6. + side * 1.5) * left));
        }
    }
    return 0.;
}

Result printKit(const File& directory)
{
    if (auto result = directory.createDirectory(); result.failed()) return result;
    for (auto sample : {heel, wood, hat, clap, skin, intake})
    {
        const auto frames = roundToInt(rate * sample.seconds);
        const auto channels = sample.stereo ? 2 : 1;
        AudioBuffer<float> audio(channels, frames);
        uint32_t seed = 0x8c277fedU ^ (0xa4635d85U * (uint32_t(sample.voice) + 1));
        const auto noise = [&] {
            seed ^= seed << 13;
            seed ^= seed >> 17;
            seed ^= seed << 5;
            return seed / 2147483648. - 1.;
        };
        std::array<double, 2> low{}, mid{}, high{};
        for (int i = 0; i < frames; ++i)
        {
            const auto shared = noise();
            const auto edge = std::min({1., i / 18., (frames - i) / 126.});
            for (int channel = 0; channel < channels; ++channel)
            {
                const auto sampleNoise = .61 * shared + .39 * noise();
                low[channel] += .039 * (sampleNoise - low[channel]);
                mid[channel] += .23 * (sampleNoise - mid[channel]);
                high[channel] += .59 * (sampleNoise - high[channel]);
                audio.setSample(channel, i, float(edge * sampleAt(sample, i / rate, channel * 2. - 1.,
                                                                  mid[channel] - low[channel], sampleNoise - high[channel])));
            }
        }
        audio.applyGain(sample.peak / audio.getMagnitude(0, frames));
        std::unique_ptr<OutputStream> output = directory.getChildFile(String(sample.name) + ".wav").createOutputStream();
        auto writer = WavAudioFormat().createWriterFor(output, AudioFormatWriterOptions().withSampleRate(rate)
            .withNumChannels(channels).withBitsPerSample(24));
        if (!writer || !writer->writeFromAudioSampleBuffer(audio, 0, frames) || !writer->flush())
            return Result::fail("Could not write " + String(sample.name) + ".");
    }
    return Result::ok();
}

Track makeStrip(const char* kind, const char* name, uint32_t colour, float gain, float pan = 0.f)
{
    auto track = makeTrack(kind, name, 0);
    track.colour = Colour(colour);
    track.gain = gain;
    track.pan = pan;
    return track;
}

void strike(Track& strip, const Sample& sample, double beat, float trim, double length = 1.)
{
    Clip clip;
    const auto duration = sample.seconds * length;
    clip.name = sample.name;
    clip.file = String(kit) + "/" + sample.name + ".wav";
    clip.beat = beat;
    clip.length = duration / secondsPerBeat;
    clip.gain.trimDb = trim;
    clip.gain.fadeOut = {duration - .009, duration, FadeLaw::smooth, false, {}};
    strip.clips.push_back(std::move(clip));
}

void instrument(Track& strip, PluginSlot slot)
{
    strip.instrument = slot.identifier;
    strip.instrumentPlugin = std::move(slot);
}

struct Part { const char* name; int first, after; uint32_t tint; };
constexpr Part parts[]{
    {"Brick and air", 0, 8, 0xff879b8c}, {"The trace appears", 8, 16, 0xffa69b81},
    {"First return", 16, 32, 0xffbd9a75}, {"Long exposure", 32, 40, 0xff8d94a6},
    {"Nothing but the tone", 40, 48, 0xffa194ad}, {"North window", 48, 64, 0xffdcb18a},
    {"Follow the high trace", 64, 80, 0xffba9eb4}, {"Lights go narrow", 80, 88, 0xffa2a78c},
    {"Leave the brick", 88, 100, 0xff839d91}};

Clip phrase(const Part& part)
{
    Clip clip;
    clip.name = part.name;
    clip.beat = 4. * part.first;
    clip.length = 4. * (part.after - part.first);
    return clip;
}

struct Note { double at, length; int pitch; float velocity; };
constexpr Note call[]{{.506,.301,66,.82f}, {1.043,.348,62,.74f}, {1.594,.642,59,.83f},
                      {2.653,.802,67,.91f}, {3.652,.244,66,.75f}};
constexpr Note answer[]{{.616,.303,64,.76f}, {1.337,.545,69,.87f}, {2.522,.784,62,.81f}, {3.639,.225,61,.70f}};
constexpr Note bassA[]{{.483,.393,0,.91f}, {1.576,.410,0,.83f}, {2.602,.189,0,.68f}, {3.324,.379,0,.87f}};
constexpr Note bassB[]{{.384,.407,0,.84f}, {1.547,.363,0,.91f}, {2.546,.303,0,.78f}, {3.285,.200,7,.66f}, {3.612,.193,0,.87f}};
constexpr Note bassLess[]{{.483,.328,0,.85f}, {1.576,.353,0,.88f}, {2.608,.333,0,.80f}};
constexpr std::array<int, 4> roots{35, 31, 26, 33};
constexpr std::array<int, 4> heldSawPitches{47, 50, 47, 52};
constexpr std::array<std::array<int, 4>, 4> chords{{
    {59, 66, 69, 74}, {55, 62, 66, 71}, {57, 64, 66, 74}, {57, 62, 66, 76}}};

template <size_t Count>
void writePattern(Clip& clip, const Note (&notes)[Count], double origin, int offset = 0,
                  float level = 1.f, double stretch = 1.)
{
    for (const auto& note : notes)
        clip.notes.push_back({note.pitch + offset, origin + stretch * note.at, stretch * note.length,
                              level * note.velocity});
}

void harmony(Clip& clip, int choice, double origin, double duration, float level)
{
    const auto& notes = chords[size_t(choice)];
    for (size_t i = 0; i < notes.size(); ++i)
    {
        const auto late = .017 * i;
        clip.notes.push_back({notes[i], origin + late, duration - late, level - .045f * float(i)});
    }
}
}

juce::Result makeNorthWindow(const juce::File& destination, Session& output)
{
    if (destination.exists() && (!destination.isDirectory() ||
        destination.getNumberOfChildFiles(File::findFilesAndDirectories) > 0))
        return Result::fail("Choose an empty folder for North Window.");
    if (auto status = createLayout(destination); status.failed()) return status;
    if (auto status = printKit(destination.getChildFile(kit)); status.failed()) return status;

    Session song;
    song.folder = destination;
    song.name = "North Window";
    song.bpm = bpm;
    song.bars = 100;
    song.songEnd = 400.;
    song.loopStart = 192.;
    song.loopEnd = 224.;
    song.exportTailSeconds = 2.75;
    song.master = .94f;

    auto kick = makeStrip("audio", "Lacquer foot", 0xffc9aa87, .82f);
    auto knocks = makeStrip("audio", "Oak knock", 0xffb59984, .63f, -.077f);
    auto hands = makeStrip("audio", "Cloth hands", 0xffbf9f97, .66f);
    auto brushes = makeStrip("audio", "Foil brush", 0xffa4a98b, .56f, .06f);
    auto spring = makeStrip("audio", "Leather answer", 0xff95a5a1, .62f, .10f);
    auto rise = makeStrip("audio", "Intake shadow", 0xffa79bb0, .47f);
    auto bass = makeStrip("midi", "Low bearings", 0xff8ca493, 1.40f);
    auto lead = makeStrip("midi", "Window hook", 0xffe2ac84, 1.39f);
    auto keys = makeStrip("midi", "Held light", 0xffc4a6be, .97f);
    auto drums = makeStrip("group", "Outer drum bus", 0xffb6aa8c, .97f);
    auto drive = makeStrip("group", "Hook and low end", 0xff94a892, .94f);
    auto echo = makeStrip("return", "Opposite ledge", 0xff8ea9bc, 1.05f);
    auto plate = makeStrip("return", "Glass room", 0xffa09fb9, 1.03f);

    instrument(bass, patch("vector", "Bass / Velvet Current", {{"voiceModel", 0}, {"voiceMode", 1},
        {"oscAShape", 3}, {"oscATune", 0}, {"oscAUnison", 1}, {"oscALevel", 100},
        {"oscBShape", 2}, {"oscBTune", 0}, {"oscBUnison", 1}, {"oscBLevel", 14},
        {"layerBLevel", 0}, {"cutoff", 174}, {"resonance", 0}, {"envAmount", 1},
        {"ampAttack", 4.1f}, {"ampDecay", 126}, {"ampSustain", 79}, {"ampRelease", 59},
        {"lfoPitch", 0}, {"lfoFilter", 0}, {"delayMix", 0}, {"output", -5.2f}}));
    instrument(lead, patch("vector", "Motion / Saw Current", {{"voiceMode", 0}, {"layerALevel", 0}, {"macro1", 0}}));
    instrument(keys, patch("vector", "Bass / Velvet Current", {{"voiceModel", 0}, {"voiceMode", 0},
        {"oscAShape", 2}, {"oscATune", 0}, {"oscAUnison", 3}, {"oscADetune", 10}, {"oscAWidth", 77}, {"oscALevel", 74},
        {"oscBShape", 0}, {"oscBTune", 12}, {"oscBUnison", 4}, {"oscBDetune", 15}, {"oscBWidth", 89}, {"oscBLevel", 24},
        {"layerBLevel", 0}, {"cutoff", 761}, {"resonance", 12}, {"envAmount", 22},
        {"layerAFilterDrive", 2.8f}, {"layerAFilterEnvVelocity", 28}, {"layerAPitchDrift", 3.2f},
        {"filterAttack", 42}, {"filterDecay", 671}, {"filterSustain", 23},
        {"ampAttack", 51}, {"ampDecay", 641}, {"ampSustain", 36}, {"ampRelease", 846},
        {"lfoPitch", 0}, {"lfoFilter", 0}, {"delayMix", 0}, {"output", -10.6f}}));

    kick.inserts = {patch("transient", "Tight Kick", {{"attack", 1.1f}, {"body", -1.7f}, {"mix", 60}})};
    brushes.inserts = {patch("pendulum", "Hat chase", {{"depth", 23}, {"anchor", 1}, {"anchorHz", 522}, {"swing", 65}})};
    keys.inserts = {patch("chorus", "Half-note sway", {{"depth", 3.1f}, {"lowCut", 369}, {"mix", 32},
        {"stereoPhase", 108}, {"stereoAlternate", 0}, {"wetWidth", 129}, {"wetWidthAnchor", 348}})};
    drums.inserts = {patch("compressor", "", {{"threshold", -17.7f}, {"ratio", 1.48f}, {"attack", 21},
        {"release", 107}, {"keyHP", 47}, {"detectorMode", 1}, {"mix", 29}})};
    drive.inserts = {patch("pulse-duck", "Kick Room", {{"depth", 6.8f}, {"attack", 2.6f},
        {"hold", 18}, {"recovery", 154}, {"shape", 41}, {"threshold", -28}, {"duckBelowHz", 182}})};
    echo.inserts = {patch("echo", "Dotted bounce", {{"sync", 1}, {"dualClock", 1}, {"dualFree", 0}, {"pingPong", 0},
        {"leftDivision", 3}, {"rightDivision", 5}, {"crossfeed", 90}, {"feedback", 35},
        {"lowCut", 442}, {"highCut", 5750}, {"width", 100}, {"mix", 100}, {"diffusion", 0},
        {"duckSource", 1}, {"ducking", 3.4f}, {"duckAttackMs", 11}, {"duckRelease", 131}, {"bassMonoHz", 0}})};
    plate.inserts = {patch("reverb", "Vocal plate", {{"predelay", 52}, {"decay", 2.16f}, {"size", 48}, {"diffusion", 86},
        {"bass", .43f}, {"air", .63f}, {"lowCross", 360}, {"highCross", 5310}, {"motion", 23},
        {"balance", 33}, {"width", 105}, {"earlyPan", 12}, {"lateWidth", 71}, {"mix", 100}, {"ducking", 5.2f},
        {"duckRelease", 215}, {"duckSource", 1}, {"detectorHP", 159}})};
    drive.inserts[0].sidechainTrackId = echo.inserts[0].sidechainTrackId = plate.inserts[0].sidechainTrackId = kick.id;
    song.masterInserts = {patch("compressor", "", {{"threshold", -15.4f}, {"ratio", 1.43f}, {"attack", 27},
        {"release", 113}, {"detectorMode", 1}, {"mix", 34}, {"keyLP", 1870}})};
    song.masterPostFx = {patch("limiter", "", {{"drive", 4.3f}, {"truePeak", 1}, {"ceiling", -1.15f},
        {"release", 112}, {"releaseMode", 1}, {"sustainRecovery", 2.9f}, {"transientRecovery", .58f}})};
    for (const auto* strip : {&bass, &lead, &keys})
        if (strip->instrumentPlugin.state.isEmpty()) return Result::fail("Could not prepare " + strip->name + ".");
    for (const auto* strip : {&kick, &brushes, &keys, &drums, &drive, &echo, &plate})
        for (const auto& effect : strip->inserts)
            if (effect.state.isEmpty()) return Result::fail("Could not prepare processing for " + strip->name + ".");
    if (song.masterInserts[0].state.isEmpty() || song.masterPostFx[0].state.isEmpty())
        return Result::fail("Could not prepare the North Window master.");

    for (auto* strip : {&kick, &knocks, &hands, &brushes, &spring, &rise}) strip->outputId = drums.id;
    bass.outputId = lead.outputId = drive.id;
    keys.sends.push_back({plate.id, .54f});
    lead.sends.push_back({plate.id, .13f});
    rise.sends.push_back({plate.id, .46f});
    spring.sends.push_back({plate.id, .09f});
    std::vector<sendThrows::Window> throws;
    std::vector<Point> openings{{0., 0.f}};
    std::vector<Point> delayBalance{{0., 0.f, Interpolation::hold}}, delayColour = delayBalance;
    std::vector<Point> delayDepth{{0., 35.f, Interpolation::hold}};
    std::vector<Point> roomWidth{{0, 71}, {73, 80}, {127, 111}, {151, 131}, {174, 148}, {191, 71}};
    std::vector<Point> roomDepth{{0, 33}, {120, 34}, {152, 69}, {175, 84}, {191, 33}};
    std::vector<Point> roomSend{{0, .13f}};

    for (size_t p = 0; p < std::size(parts); ++p)
    {
        const auto& part = parts[p];
        song.sections.push_back({Uuid().toString(), part.name, part.first * 4., Colour(part.tint)});
        auto floor = phrase(part), hook = phrase(part), held = phrase(part);
        for (int n = part.first; n < part.after; ++n)
        {
            const auto down = n * 4., bar = (n - part.first) * 4.;
            const bool breakdown = p == 3 || p == 4, mainDrop = p == 5 || p == 6;
            const bool odd = n % 2 == 1, final = n == part.after - 1, mixOut = p == 8;
            const int chord = n / 2 % 4;
            if (!breakdown || (p == 3 && n < 34))
                for (int step = 0; step < (final && !mixOut ? 3 : 4); ++step)
                    strike(kick, heel, down + step, step == 0 ? 0.f : -.37f, breakdown ? .63 : .94);
            if (n >= 2 && n < 96 && !breakdown)
            {
                strike(hands, clap, down + 1.023, mainDrop ? -3.3f : -5.7f);
                if (!final) strike(hands, clap, down + 3.034, -4.9f, .93);
                if (n % 4 == 1) strike(hands, clap, down + 2.843, -14.0f, .61);
            }
            constexpr double taps[][4]{{.284, 1.346, 2.317, 3.328}, {.866, 1.629, 2.806, 3.653}};
            if (n >= 3 && n < 96)
                for (int i = 0; i < 4; ++i)
                {
                    if ((breakdown && (i != 1 || odd)) || (final && i > 1) || (n < 7 && i % 2)) continue;
                    strike(knocks, wood, down + taps[odd ? 1 : 0][i],
                           breakdown ? -14.2f : (i % 2 ? -9.7f : -6.3f), i % 2 ? .66 : .91);
                }
            constexpr double shuffle[]{.287, .516, .845, 1.321, 1.546, 2.085, 2.520, 2.817, 3.303, 3.529, 3.833};
            for (size_t i = 0; i < std::size(shuffle); ++i)
            {
                if ((breakdown && (odd || i != 6)) || ((n < 6 || mixOut) && i % 3 != 1) ||
                    (final && i >= 8) || (odd && i == 5)) continue;
                const bool open = i == 1 || i == 4 || i == 6 || i == 9;
                strike(brushes, hat, down + shuffle[i] + .002 * ((n + i) % 4), open ? -6.4f : -12.3f, open ? .88 : .51);
            }
            if (n >= 8 && n < 92 && !breakdown && (odd || mainDrop))
            {
                strike(spring, skin, down + (odd ? .836 : 1.679), -7.8f, .86);
                if (mainDrop && n % 4 == 2) strike(spring, skin, down + 3.214, -12.2f, .66);
            }
            if ((final && !mixOut) || n == 38 || n == 45 || n == 59 || n == 71)
                strike(rise, intake, down + 1.104, breakdown ? -6.3f : -10.4f);
            if ((!breakdown || n < 34) && n >= 3 && n < 97)
            {
                if (n < 7 || final || mixOut) writePattern(floor, bassLess, bar, roots[size_t(chord)]);
                else if (odd) writePattern(floor, bassB, bar, roots[size_t(chord)]);
                else writePattern(floor, bassA, bar, roots[size_t(chord)]);
            }

            if ((p == 2 && n < 30) || (mainDrop && n % 4 < 2))
            {
                if (odd) writePattern(hook, answer, bar, 0, mainDrop ? 1.f : .85f);
                else writePattern(hook, call, bar, 0, mainDrop ? 1.f : .87f);
                if (p == 6 && n % 4 == 0)
                {
                    hook.notes.push_back({79, bar + 2.666, .552, .62f});
                    hook.notes.push_back({78, bar + 3.665, .201, .58f});
                }
                const auto opening = mainDrop ? (p == 6 ? 72.f : 65.f) : 50.f;
                if (!odd)
                    openings.insert(openings.end(), {{down + 2.49, 0}, {down + 2.68, 9},
                        {down + 3.121, opening, Interpolation::bezier, .37f, .69f}, {down + 3.42, opening},
                        {down + 3.76, 18}, {down + 3.98, 0}});
            }
            else if (mainDrop && n % 4 == 2)
            {
                const double at = down + .612;
                hook.notes.push_back({heldSawPitches[size_t(chord)], bar + .612, 6.82, .94f});
                openings.insert(openings.end(), {{at - .054, 0}, {at + .46, 0}, {at + 1.1, 15},
                    {at + 2.28, 65, Interpolation::bezier, .34f, .78f}, {at + 3.47, 100},
                    {at + 4.38, 91}, {at + 5.09, 100}, {at + 5.91, 86}, {at + 6.47, 9}, {at + 6.75, 0}});
                roomWidth.insert(roomWidth.end(), {{at, 71}, {at + 3.7, 77}, {at + 6.22, 147}, {at + 7.25, 146}});
                roomDepth.insert(roomDepth.end(), {{at, 33}, {at + 3.7, 38}, {at + 6.22, 89}, {at + 7.22, 88}});
                roomSend.insert(roomSend.end(), {{at - .1, .10f}, {at + 3.7, .15f}, {at + 6.1, .65f},
                    {at + 6.86, .60f}, {at + 7.36, .13f}});
            }
            else if ((p == 1 && n % 4 == 2) || (p == 7 && n == 81))
            {
                hook.notes.push_back({66, bar + .506, .311, .66f});
                hook.notes.push_back({62, bar + 1.043, .348, .61f});
                hook.notes.push_back({59, bar + 1.594, .622, .69f});
            }
            else if (breakdown && n % 4 == 0)
            {
                writePattern(hook, call, bar + .082, 0, .77f, 1.74);
                openings.insert(openings.end(), {{down + 4.45, 0}, {down + 4.72, 14},
                    {down + 5.54, 76, Interpolation::bezier, .33f, .77f}, {down + 6.01, 84},
                    {down + 6.83, 11}, {down + 7.51, 0}});
            }
            if ((breakdown && !odd) || ((mainDrop || p == 2) && !odd) || n == 13 || n == 81 || n == 83)
                harmony(held, chord, bar + (breakdown ? .296 : .936), breakdown ? 3.342 : 2.072,
                        breakdown ? .84f : .66f);
            if (mainDrop || (p == 2 && n < 30 && n % 4 == 2))
            {
                const auto at = down + (odd ? 2.746 : 2.846);
                const auto side = throws.size() % 2 == 0 ? 1.f : -1.f;
                const auto firstTap = side > 0 ? 1. / 3. : .75;
                const auto amount = mainDrop ? 1.f : .55f;
                throws.push_back({lead.id, {at, at + .162}});
                delayBalance.push_back({at - .16, side * amount * 69.f, Interpolation::hold});
                delayColour.push_back({at - .16, 0, Interpolation::hold});
                delayColour.push_back({at + firstTap + .20, side * amount * 66.f, Interpolation::hold});
                delayDepth.push_back({at - .16, mainDrop ? (n % 4 >= 2 ? 52.f : 44.f) : 35.f, Interpolation::hold});
            }
        }
        for (auto [strip, clip] : {std::pair{&bass, &floor}, std::pair{&lead, &hook}, std::pair{&keys, &held}})
            if (!clip->notes.empty())
            {
                std::stable_sort(clip->notes.begin(), clip->notes.end(),
                                 [](const auto& a, const auto& b) { return a.beat < b.beat; });
                strip->clips.push_back(std::move(*clip));
            }
    }
    roomWidth.push_back({334., 71.f});
    roomDepth.push_back({334., 33.f});
    lead.sends.front().automation = std::move(roomSend);
    if (!lane(plate, plate.inserts[0], "lateWidth", roomWidth) ||
        !lane(plate, plate.inserts[0], "balance", roomDepth) ||
        !lane(echo, echo.inserts[0], "feedback", delayDepth) ||
        !lane(echo, echo.inserts[0], "feedbackBalance", delayBalance) ||
        !lane(echo, echo.inserts[0], "feedbackToneSpread", delayColour))
        return Result::fail("Could not prepare the alternating ledges and wide room.");
    const auto echoId = echo.id;
    song.tracks = {std::move(kick), std::move(knocks), std::move(hands), std::move(brushes), std::move(spring),
        std::move(rise), std::move(bass), std::move(lead), std::move(keys), std::move(drums), std::move(drive),
        std::move(echo), std::move(plate)};
    bool added = false;
    if (auto status = sendThrows::write(song, throws, echoId, 0., .84f, added, -.98f); status.failed()) return status;
    if (auto status = saveWorkingVersion(song, "Closed window hook"); status.failed()) return status;
    auto& hook = song.tracks[7];
    if (!lane(hook, hook.instrumentPlugin, "macro1", openings))
        return Result::fail("Could not write the Window hook oscillator curve.");

    const auto midi = destination.getChildFile("Sources/MIDI");
    if (auto status = exportMidiArrangement(song, midi.getChildFile("North Window - score.mid")); status.failed())
        return status;
    for (const int index : {6, 7, 8})
        if (auto status = exportMidi(song, index, midi.getChildFile(song.tracks[size_t(index)].name + ".mid")); status.failed())
            return status;
    if (auto status = productionNotes::publish(song,
        "A 124 BPM progressive-house mix. The hook falls through three notes before a leap upward. "
        "The same phrase stretches through the breakdown and returns above the steady kick.",
        {{"Fall, hold and jump", "The F-sharp, D and B notes leave space before the longer G. The B-minor bass answers between the kick and hook.",
          49, 56, {"Window hook", "Low bearings", "Lacquer foot"}, "Window hook", -1, "macro1"},
         {"Stretch the same shape", "The same five pitches play at 1.74 times their drop spacing. The longer chord and room tail make the pause audible.",
          33, 40, {"Window hook", "Held light", "Glass room"}, "Glass room", 0, "lateWidth"},
         {"Open the saw across two bars", "The Open the saw macro opens both upper oscillators, filter and width through one held note. "
          "Compare Closed window hook in Previous saves. The separate Low bearings strip holds the sub underneath either mix.",
          49, 56, {"Window hook", "Low bearings"}, "Window hook", -1, "macro1"},
         {"Let the ledges answer", "The send starts the short left or longer right clock. Feedback Balance and Tone Spread give each answering trail a different side and color.",
          49, 56, {"Window hook", "Opposite ledge"}, "Opposite ledge", 0, "feedbackToneSpread"},
         {"Move from the front to the back", "The early reflections sit nearer the hook. As the held saw finishes, its plate send rises and the late tail spreads out behind it.",
          49, 56, {"Window hook", "Glass room"}, "Glass room", 0, "lateWidth"},
         {"One high reflection", "Only selected G and F-sharp notes acquire an octave double in the last return, then the hook leaves the rhythm section alone.",
          65, 72, {"Window hook", "Lacquer foot", "Foil brush"}, "Window hook", -1, "macro1"}}); status.failed())
        return status;
    if (auto status = saveSession(song); status.failed()) return status;
    output = std::move(song);
    return Result::ok();
}
}
