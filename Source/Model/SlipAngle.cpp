#include "SlipAngle.h"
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
constexpr double bpm = 127, secondsPerBeat = 60. / bpm, rate = 48000.;
constexpr double circle = MathConstants<double>::twoPi;
constexpr auto kit = "Sources/Audio/Slip Angle kit";

enum class Voice { kick, palm, skin, dust, skid, suction };
struct Sample { Voice voice; const char* name; double seconds; float peak; };
constexpr Sample kick{Voice::kick, "Rubber heel", .273, .94f}, palm{Voice::palm, "Low hand", .201, .72f},
    skin{Voice::skin, "Pitch drum", .246, .77f}, dust{Voice::dust, "Bristle hat", .156, .64f},
    skid{Voice::skid, "Asymmetric shell", .231, .76f}, air{Voice::suction, "Trailing air", .661, .55f};

double tail(double t, double seconds) { return std::exp(-t / seconds); }
double hit(double t, double at, double seconds) { return t >= at ? tail(t - at, seconds) : 0.; }
double osc(double cycles) { return std::sin(circle * cycles); }
double source(const Sample& sample, double t, int channel, double band, double high)
{
    switch (sample.voice)
    {
    case Voice::kick:
    {
        const auto phase = 50.8 * t + 72. * .021 * (1. - tail(t, .021)) + 185. * .003 * (1. - tail(t, .003));
        return std::tanh(1.4 * osc(phase) * tail(t, .058) + .20 * osc(phase * 2) * tail(t, .025)
                       + (.26 * band + .14 * high) * tail(t, .005));
    }
    case Voice::palm:
    {
        const auto snap = .50 * hit(t, 0, .009) + .45 * hit(t, .013 + .002 * channel, .008) + hit(t, .027, .033);
        return std::tanh((.75 * band + .38 * high) * snap + .23 * osc(184. * t) * hit(t, .018, .048));
    }
    case Voice::skin:
    {
        const auto phase = 211. * t + 213. * .026 * (1 - tail(t, .026));
        return std::tanh(.79 * osc(phase) * tail(t, .051) + .47 * osc(2.11 * phase) * tail(t, .021)
                        + .35 * high * tail(t, .004));
    }
    case Voice::dust:
        return (high + .23 * band + .14 * osc((5867. + channel * 53.) * t) +
                .045 * osc((8399. - channel * 18.) * t)) * tail(t, .027 + channel * .005) *
               (.88 + .12 * osc((63. + channel * 25.) * t));
    case Voice::skid:
    {
        // A short blow on one edge and a delayed answering scrape on the other give the two detectors independent work.
        const auto body = (.61 * osc((721. + channel * 17.) * t) + .39 * osc((1795. - channel * 19.) * t)) *
                          hit(t, channel ? .014 : 0., channel ? .064 : .023);
        const auto edge = (channel ? .62 : .96) * hit(t, channel ? .029 : 0., channel ? .030 : .0055);
        return std::tanh(body + (.58 * high + .49 * band) * edge + (channel ? .21 : .035) * band * tail(t, .105));
    }
    case Voice::suction:
        return (.55 * band + .17 * high + .21 * osc((203. + 9. * channel) * t + 117. * t * t)) *
               std::sin(MathConstants<double>::pi * std::min(1., t / sample.seconds)) *
               tail(sample.seconds - t, .23);
    }
    return 0.;
}

Result printKit(const File& folder)
{
    if (auto status = folder.createDirectory(); status.failed()) return status;
    for (const auto sample : {kick, palm, skin, dust, skid, air})
    {
        const int channels = sample.voice == Voice::kick || sample.voice == Voice::skin ? 1 : 2;
        const auto frames = roundToInt(sample.seconds * rate);
        AudioBuffer<float> buffer(channels, frames);
        uint32_t state = 0x91dc47e1u ^ (0x56b7d3afu * (uint32_t(sample.voice) + 1));
        const auto noise = [&] {
            state ^= state << 13;
            state ^= state >> 17;
            state ^= state << 5;
            return double(state) / 2147483648. - 1.;
        };
        std::array<double, 2> low{}, middle{}, top{};
        for (int i = 0; i < frames; ++i)
        {
            const auto common = noise();
            const auto fade = std::min({1., i / 19., (frames - i) / 118.});
            for (int ch = 0; ch < channels; ++ch)
            {
                const auto value = .49 * common + .51 * noise();
                low[ch] += .049 * (value - low[ch]);
                middle[ch] += .241 * (value - middle[ch]);
                top[ch] += .56 * (value - top[ch]);
                buffer.setSample(ch, i, float(fade * source(sample, i / rate, ch, middle[ch] - low[ch],
                                                           value - top[ch])));
            }
        }
        buffer.applyGain(sample.peak / buffer.getMagnitude(0, frames));
        std::unique_ptr<OutputStream> stream = folder.getChildFile(String(sample.name) + ".wav").createOutputStream();
        auto writer = WavAudioFormat().createWriterFor(stream, AudioFormatWriterOptions().withSampleRate(rate)
            .withNumChannels(channels).withBitsPerSample(24));
        if (!writer || !writer->writeFromAudioSampleBuffer(buffer, 0, frames) || !writer->flush())
            return Result::fail("Could not print " + String(sample.name) + ".");
    }
    return Result::ok();
}

Track channel(const char* type, const char* name, uint32_t tint, float gain, float pan = 0.f)
{
    auto track = makeTrack(type, name, 0);
    track.colour = Colour(tint);
    track.gain = gain;
    track.pan = pan;
    return track;
}

void strike(Track& track, Sample sample, double at, float level, double slice = 1.)
{
    Clip clip;
    const auto duration = sample.seconds * slice;
    clip.name = sample.name;
    clip.file = String(kit) + "/" + sample.name + ".wav";
    clip.beat = at;
    clip.length = duration / secondsPerBeat;
    clip.gain.trimDb = level;
    clip.gain.fadeOut = {duration - .008, duration, FadeLaw::smooth, false, {}};
    track.clips.push_back(std::move(clip));
}

void instrument(Track& track, PluginSlot slot)
{
    track.instrument = slot.identifier;
    track.instrumentPlugin = std::move(slot);
}

struct Section { const char* name; int start, end; uint32_t tint; };
constexpr Section sections[]{
    {"Trailing edge", 0, 8, 0xff8d9b91}, {"Three small impacts", 8, 20, 0xffa69a7e},
    {"The lane narrows", 20, 28, 0xffa28896}, {"Hands off the throttle", 28, 32, 0xff8799ac},
    {"Slip angle", 32, 48, 0xffcf9970}, {"Outer shoulder", 48, 56, 0xffa399bb},
    {"Line up the exit", 56, 64, 0xff879d8f}};

Clip phrase(const Section& section)
{
    Clip clip;
    clip.name = section.name;
    clip.beat = 4. * section.start;
    clip.length = 4. * (section.end - section.start);
    return clip;
}

struct Note { double at, duration; int step; float velocity; };
constexpr Note inside[]{{.353,.281,0,.93f}, {.731,.147,0,.71f}, {1.314,.460,0,.91f},
                        {2.586,.214,0,.86f}, {3.296,.332,0,.90f}, {3.747,.166,0,.64f}};
constexpr Note outside[]{{.209,.335,0,.90f}, {.876,.243,0,.79f}, {1.618,.254,0,.89f},
                         {2.233,.476,0,.92f}, {3.108,.216,0,.72f}, {3.603,.286,0,.85f}};
constexpr Note lowTurn[]{{.437,.593,0,.90f}, {1.557,.394,0,.87f}, {2.657,.319,0,.81f},
                         {3.413,.497,0,.85f}};
constexpr Note upStroke[]{{.321,.334,0,.76f}, {1.338,.416,7,.72f}, {2.772,.416,3,.80f}, {3.630,.228,0,.75f}};
constexpr Note upReply[]{{.681,.315,0,.83f}, {1.732,.266,3,.69f}, {2.334,.347,10,.78f}, {3.286,.332,7,.77f}};

template <std::size_t count>
void addNotes(Clip& clip, const Note (&pattern)[count], double bar, int base, double end, float velocity = 1.f)
{
    for (const auto& note : pattern)
        if (note.at < end)
            clip.notes.push_back({base + note.step, bar + note.at, std::min(end - note.at, note.duration),
                                  note.velocity * velocity});
}

void addChord(Clip& clip, double start, double length, int variant, float velocity)
{
    constexpr std::array<std::array<int, 4>, 4> voicings{{
        {50, 57, 64, 65}, {50, 55, 60, 65}, {48, 55, 62, 64}, {53, 60, 65, 69}}};
    for (size_t i = 0; i < 4; ++i)
    {
        const auto delay = double(i) * .016;
        clip.notes.push_back({voicings[size_t(variant)][i], start + delay, length - delay,
                              velocity - .048f * float(i)});
    }
}
}

juce::Result makeSlipAngle(const juce::File& destination, Session& output, bool widthDesk)
{
    if (destination.exists() && (!destination.isDirectory() ||
        destination.getNumberOfChildFiles(File::findFilesAndDirectories) > 0))
        return Result::fail("Choose an empty folder for Slip Angle.");
    if (auto status = createLayout(destination); status.failed()) return status;
    if (auto status = printKit(destination.getChildFile(kit)); status.failed()) return status;

    Session song;
    song.folder = destination;
    song.name = widthDesk ? "Slip Angle - Width Desk" : "Slip Angle";
    song.bpm = bpm;
    song.bars = 64;
    song.songEnd = 256.;
    song.loopStart = 128.;
    song.loopEnd = 160.;
    song.loopEnabled = widthDesk;
    song.exportTailSeconds = 2.45;
    song.master = .95f;
    auto foot = channel("audio", "Heel kick", 0xffc29d79, .86f);
    auto clap = channel("audio", "Low hands", 0xffbb9d92, .64f);
    auto conga = channel("audio", "Inside drum", 0xffb9a789, .55f, .072f);
    auto hat = channel("audio", "Bristle hats", 0xff9ca77c, .60f, -.10f);
    auto shell = channel("audio", "Skid shells", 0xff8aa2b6, .63f);
    auto breath = channel("audio", "Wake", 0xff8c9ca5, .36f);
    auto floor = channel("midi", "D floor", 0xff8baa90, 1.36f);
    auto saw = channel("midi", "Corner saw", 0xffcb9977, 1.15f);
    auto chords = channel("midi", "Glass chords", 0xffae9ab9, .85f);
    auto drums = channel("group", "Tarmac", 0xffbbb18b, .98f);
    auto drive = channel("group", "Traction bus", 0xff94a48a, .94f);
    auto echo = channel("return", "Wing mirrors", 0xff87aab6, .92f);
    auto room = channel("return", "Shoulder plate", 0xff9ba8a0, .83f);

    instrument(floor, patch("vector", "Bass / Velvet Current", {{"voiceModel", 0}, {"voiceMode", 1},
        {"oscAShape", 3}, {"oscATune", 0}, {"oscAUnison", 1}, {"oscALevel", 100},
        {"oscBShape", 2}, {"oscBTune", 0}, {"oscBUnison", 1}, {"oscBLevel", 14.7f},
        {"layerBLevel", 0}, {"cutoff", 181}, {"resonance", 0}, {"envAmount", 0},
        {"ampAttack", 4.2f}, {"ampDecay", 117}, {"ampSustain", 85}, {"ampRelease", 62},
        {"lfoPitch", 0}, {"lfoFilter", 0}, {"delayMix", 0}, {"output", -5.3f}}));
    instrument(saw, patch("vector", "Motion / Ripple Saw", {{"voiceModel", 1}, {"voiceMode", 1},
        {"stackWidth", 43}, {"stackMix", 55}, {"stackDrive", 6.8f}, {"stackSub", 0}, {"stackPM", 6},
        {"stackRatio", 3}, {"stackDetune", 23}, {"stackDetuneCurve", -13}, {"stackPhase", 27},
        {"cutoff", 314}, {"resonance", 17}, {"envAmount", 30}, {"filterAttack", 8.1f}, {"filterDecay", 227},
        {"filterSustain", 18}, {"ampAttack", 10}, {"ampDecay", 289}, {"ampSustain", 42}, {"ampRelease", 121},
        {"layerBLevel", 24}, {"layerBCutoff", 677}, {"layerBResonance", 18}, {"layerBEnvAmount", 14},
        {"layerBFilterSlope", 1}, {"layerBFilterDrive", 2.9f}, {"layerBFilterKeyTrack", 26},
        {"layerBPitchDrift", 5.5f}, {"oscCShape", 0}, {"oscCTune", 12}, {"oscCUnison", 6},
        {"oscCDetune", 15}, {"oscCWidth", 79}, {"oscCLevel", 82}, {"oscDLevel", 12}, {"layerBNoise", 5.1f},
        {"layerBNoiseColour", 44}, {"rippleSaw", 0}, {"rippleWheelDepth", 0}, {"delayMix", 0}, {"output", -10.4f}}));
    instrument(chords, patch("vector", "Bass / Velvet Current", {{"voiceModel", 0}, {"voiceMode", 0},
        {"oscAShape", 2}, {"oscATune", 0}, {"oscAUnison", 3}, {"oscALevel", 72}, {"oscADetune", 9}, {"oscAWidth", 50},
        {"oscBShape", 0}, {"oscBTune", 12}, {"oscBUnison", 5}, {"oscBLevel", 29}, {"oscBDetune", 13}, {"oscBWidth", 87},
        {"layerBLevel", 0}, {"cutoff", 843}, {"resonance", 15}, {"envAmount", 23}, {"layerAFilterEnvVelocity", 55},
        {"layerAFilterDrive", 2.4f}, {"layerAFilterKeyTrack", 31}, {"layerAPitchDrift", 3.3f}, {"layerANoise", 3.9f},
        {"filterAttack", 18}, {"filterDecay", 407}, {"filterSustain", 16},
        {"ampAttack", 17}, {"ampDecay", 305}, {"ampSustain", 26}, {"ampRelease", 640}, {"lfoPitch", 0},
        {"lfoFilter", 0}, {"delayMix", 0}, {"output", -10.3f}}));

    foot.inserts = {patch("transient", "Tight Kick", {{"attack", 1.1f}, {"body", -.9f}, {"mix", 62}})};
    const auto shapeShell = [](float linking) {
        return patch("transient", "", {{"attack", 7.4f}, {"body", -5.1f}, {"mix", 92},
                                      {"detectorHP", 181}, {"stereoLink", linking}});
    };
    shell.inserts = {shapeShell(12)};
    shell.inserts.front().settingsA = shapeShell(100).state;
    if (shell.inserts.front().settingsA.isEmpty()) return Result::fail("Could not prepare the Skid shells comparison.");
    hat.inserts = {patch("pendulum", "Hat chase", {{"depth", 26}, {"anchor", 1}, {"anchorHz", 570}, {"swing", 64}})};
    breath.inserts = {patch("flanger", "Quarter relay", {{"depth", 1.4f}, {"time", 4.7f}, {"feedback", -29},
        {"mix", 30}, {"stereoPhase", -93}, {"stereoAlternate", 0}, {"spread", 0},
        {"wetLowCut", 490}, {"crossFeedback", 58}})};
    chords.inserts = {patch("chorus", "Half-note sway", {{"depth", 2.9f}, {"lowCut", 289}, {"mix", 34},
        {"stereoPhase", 103}, {"stereoAlternate", 0}, {"spread", 61}, {"wetWidth", 132}, {"wetWidthAnchor", 299}})};
    drums.inserts = {patch("compressor", "", {{"threshold", -17.8f}, {"ratio", 1.55f}, {"attack", 21},
        {"release", 98}, {"detectorMode", 1}, {"mix", 32}, {"keyHP", 42}, {"keyLP", 1860}})};
    drive.inserts = {patch("pulse-duck", "Kick Room", {{"depth", 7.8f}, {"attack", 2.0f},
        {"hold", 16}, {"recovery", 151}, {"shape", 37}, {"threshold", -29}, {"duckBelowHz", 177}})};
    drive.inserts.front().sidechainTrackId = foot.id;
    echo.inserts = {patch("echo", "Dotted bounce", {{"dualClock", 1}, {"dualFree", 1}, {"pingPong", 0},
        {"leftTimeMs", 104}, {"rightTimeMs", 158}, {"crossfeed", 89}, {"feedback", 39}, {"lowCut", 302},
        {"highCut", 5980}, {"width", 100}, {"mix", 100}, {"diffusion", 0}, {"duckSource", 1},
        {"ducking", 4.4f}, {"duckAttackMs", 11}, {"duckRelease", 164}, {"bassMonoHz", 197}})};
    echo.inserts.front().sidechainTrackId = foot.id;
    room.inserts = {patch("reverb", "Vocal plate", {{"predelay", 39}, {"decay", 1.33f}, {"size", 33}, {"diffusion", 83},
        {"bass", .42f}, {"air", .67f}, {"lowCross", 341}, {"highCross", 5120}, {"motion", 18},
        {"balance", 57}, {"width", 112}, {"earlyPan", 16}, {"mix", 100}, {"ducking", 5.3f},
        {"duckRelease", 201}, {"duckSource", 1}, {"detectorHP", 153}})};
    room.inserts.front().sidechainTrackId = foot.id;
    song.masterInserts = {patch("compressor", "", {{"threshold", -14.5f}, {"ratio", 1.43f}, {"attack", 25},
        {"release", 118}, {"detectorMode", 1}, {"mix", 31}, {"keyLP", 1930}})};
    song.masterPostFx = {patch("limiter", "", {{"drive", 4.2f}, {"truePeak", 1}, {"ceiling", -1.08f},
        {"release", 108}, {"releaseMode", 1}, {"sustainRecovery", 2.7f}, {"transientRecovery", .51f}})};
    for (const auto* track : {&floor, &saw, &chords})
        if (track->instrumentPlugin.state.isEmpty()) return Result::fail("Could not prepare " + track->name + ".");
    for (const auto* track : {&foot, &shell, &hat, &breath, &chords, &drums, &drive, &echo, &room})
        for (const auto& effect : track->inserts)
            if (effect.state.isEmpty()) return Result::fail("Could not prepare processing for " + track->name + ".");
    if (song.masterInserts[0].state.isEmpty() || song.masterPostFx[0].state.isEmpty())
        return Result::fail("Could not prepare the Slip Angle master.");

    for (auto* track : {&foot, &clap, &conga, &hat, &shell, &breath}) track->outputId = drums.id;
    floor.outputId = saw.outputId = drive.id;
    clap.sends.push_back({room.id, .105f});
    chords.sends.push_back({room.id, .51f});
    breath.sends.push_back({room.id, .28f});
    saw.sends.push_back({room.id, .083f});
    std::vector<sendThrows::Window> throws;

    for (size_t part = 0; part < std::size(sections); ++part)
    {
        const auto& section = sections[part];
        song.sections.push_back({Uuid().toString(), section.name, section.start * 4., Colour(section.tint)});
        auto low = phrase(section), high = phrase(section), harmony = phrase(section);
        for (int n = section.start; n < section.end; ++n)
        {
            const auto bar = n * 4., local = (n - section.start) * 4.;
            const bool odd = n % 2 == 1, final = n == section.end - 1;
            const bool breakBar = part == 3, drop = part == 4 || part == 5;
            if (!breakBar)
                for (int step = 0; step < (final && part != 6 ? 3 : 4); ++step)
                    strike(foot, kick, bar + step, step == 0 ? 0.f : -.42f, .89);
            if (n >= 2 && !breakBar)
            {
                strike(clap, palm, bar + 1.019, drop ? -3.1f : -5.4f);
                if (!final) strike(clap, palm, bar + 3.033, -4.6f, .91);
                if (n % 8 == 1) strike(clap, palm, bar + 2.827, -13.9f, .66);
            }
            constexpr double insideDrum[]{.826, 1.644, 2.226, 3.472};
            constexpr double outsideDrum[]{.436, 1.299, 2.581, 3.231};
            if (n >= 1 && n < 62)
                for (size_t i = 0; i < std::size(insideDrum); ++i)
                {
                    if ((breakBar && i != 1) || (final && i > 1) || (n < 8 && i % 2)) continue;
                    const auto beat = (odd ? outsideDrum : insideDrum)[i];
                    strike(conga, skin, bar + beat, breakBar ? -13.6f : i % 2 ? -9.3f : -6.7f,
                           i % 3 == 0 ? .86 : .63);
                }
            constexpr double cushions[]{.303, .548, .921, 1.251, 1.687, 2.294, 2.546, 3.312, 3.828};
            for (size_t i = 0; i < std::size(cushions); ++i)
            {
                if ((breakBar && i % 3 != 1) || (n < 4 && i % 3 != 1) || (final && i > 5) || (odd && i == 3))
                    continue;
                strike(hat, dust, bar + cushions[i] + .0024 * ((n + i) % 4), i % 3 == 1 ? -6.2f : -10.3f,
                       i % 3 == 1 ? .94 : .61);
            }
            if (drop || (!breakBar && n >= 7 && n < 60 && n % 4 == 3))
            {
                const auto position = bar + (final ? 2.591 : 2.719);
                strike(shell, skid, position, drop ? -4.0f : -7.7f, .92);
                throws.push_back({shell.id, {position - .032, position + .238}});
                if (drop && n % 4 == 2) strike(shell, skid, bar + 1.438, -13.2f, .62);
            }
            if (final || (breakBar && odd) || (drop && n % 8 == 6))
                strike(breath, air, bar + 1.576, breakBar ? -6.1f : -11.9f);
            if (!breakBar && n >= 3 && n < 62)
            {
                const auto end = final ? 2.93 : 4.;
                const int note = drop && n % 8 == 6 ? 29 : drop && n % 8 == 7 ? 24 : 26;
                if (n < 7 || final || part == 6) addNotes(low, lowTurn, local, note, end);
                else if (odd) addNotes(low, outside, local, note, end);
                else addNotes(low, inside, local, note, end);
                if (drop && odd) addNotes(high, upReply, local, note + 12, end);
                else if (drop || (n >= 14 && n % 4 == 3 && part < 6))
                    addNotes(high, upStroke, local, note + 12, end, drop ? 1.f : .76f);
            }
            if ((breakBar && !odd) || (drop && n % 4 == 1) || n == 15 || n == 22)
                addChord(harmony, local + (breakBar ? .703 : .946), breakBar ? 1.643 : .704,
                         (n / 2) % 4, breakBar ? .75f : .59f);
            if (part == 5 && n % 4 == 3) addChord(harmony, local + 2.574, .78, 3, .61f);
        }
        for (auto [str, clip] : {std::pair{&floor, &low}, std::pair{&saw, &high}, std::pair{&chords, &harmony}})
            if (!clip->notes.empty()) str->clips.push_back(std::move(*clip));
    }
    if (!lane(saw, saw.instrumentPlugin, "rippleSaw", {{0, 0}, {54, 0}, {67, 28}, {95, 39}, {112, 36},
              {127, 0}, {128, 16}, {139, 64, Interpolation::bezier, .32f, .76f}, {151, 97}, {157, 89},
              {165, 26}, {182, 84}, {194, 53}, {209, 94}, {225, 52}, {240, 4}, {248, 0}}) ||
        !lane(saw, saw.instrumentPlugin, "layerBFilterPoleMorph", {{0, 0}, {115, 0}, {128, 17}, {137, 29},
              {149, 88}, {156, 94}, {163, 25}, {182, 90}, {192, 42}, {210, 89}, {228, 37}, {247, 0}}) ||
        !lane(room, room.inserts.front(), "lateWidth", {{0, 80}, {112, 109}, {126, 146}, {128, 70},
              {139, 83}, {153, 142}, {164, 95}, {182, 118}, {209, 145}, {225, 92}, {256, 70}}))
        return Result::fail("Could not prepare the Slip Angle automation.");
    const auto echoId = echo.id;
    song.tracks = {std::move(foot), std::move(clap), std::move(conga), std::move(hat), std::move(shell),
        std::move(breath), std::move(floor), std::move(saw), std::move(chords), std::move(drums), std::move(drive),
        std::move(echo), std::move(room)};
    bool added = false;
    if (auto status = sendThrows::write(song, throws, echoId, 0., .64f, added, -.96f); status.failed()) return status;

    if (widthDesk)
    {
        if (auto status = saveWorkingVersion(song, "Width at full spread"); status.failed()) return status;
        auto& corner = song.tracks[7];
        if (!lane(corner, corner.instrumentPlugin, "stereoKeyTrack",
                  {{0, 0}, {120, 0}, {127.96, 94}, {137, 92, Interpolation::bezier, .32f, .76f},
                   {148, 98}, {156, 94}, {162, 90}, {180, 84}, {230, 50}, {248, 0}}))
            return Result::fail("Could not prepare the Corner saw stereo key tracking.");
    }

    const auto midi = destination.getChildFile("Sources/MIDI");
    if (auto status = exportMidiArrangement(song, midi.getChildFile("Slip Angle - score.mid")); status.failed()) return status;
    for (const int index : {6, 7, 8})
        if (auto status = exportMidi(song, index, midi.getChildFile(song.tracks[size_t(index)].name + ".mid")); status.failed())
            return status;
    if (auto status = productionNotes::publish(song,
        widthDesk ? "An eight-bar stereo study at 127 BPM. The existing D floor holds the center while the Corner saw follows its played keys."
                  : "A rolling house mix at 127 BPM. Six synthesized percussion sources turn around a centered D bass while the saw rises through the drop.",
        {{"Leave room for the D", "The short heel hits and a separately performed D floor hold the center. The kick opens space below the Traction crossover.",
          33, 40, {"Heel kick", "D floor", "Traction bus"}, "Traction bus", 0, "duckBelowHz"},
         {"Let each shell edge speak", "Crest applies independent transient gain to the shell's hard edge and delayed scrape. Increase Stereo link to make those gains follow one another.",
          33, 40, {"Skid shells"}, "Skid shells", 0, "stereoLink"},
         {"Float the break", "The chords leave room for a short air swell. The centered beat returns under the plate's already widening tail.",
          29, 32, {"Glass chords", "Wake", "Shoulder plate"}, "Shoulder plate", 0, "lateWidth"},
         {widthDesk ? "Spread the upper notes" : "Open the corner",
          widthDesk ? "Stereo key tracking draws the lower stabs toward the center and leaves the C3 accents at their written width. Compare with Width at full spread in Previous saves."
                    : juce::String::fromUTF8(u8"The saw rises above the preserved D floor. Ripple Saw and Layer B’s filter morph follow the same written notes."),
          33, 40, {"Corner saw", "D floor"}, "Corner saw", -1, widthDesk ? "stereoKeyTrack" : "rippleSaw"},
         {"Trade mirror taps", "Alternating send balance makes each shell start from the other speaker. The two independent clocks answer through crossfeed.",
          33, 40, {"Skid shells", "Wing mirrors"}, "Wing mirrors", 0, "rightTimeMs"},
         {"Recover the shuffle", "The exit thins out the saw and lets the pitched drum and brushed hats define the pocket.",
          57, 62, {"Inside drum", "Bristle hats", "D floor"}, "Bristle hats", 0, "swing"}}); status.failed())
        return status;
    if (auto status = saveSession(song); status.failed()) return status;
    output = std::move(song);
    return Result::ok();
}
}
