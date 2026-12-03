#include "SoftRelay.h"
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
constexpr double bpm = 130., secondsPerBeat = 60. / bpm, rate = 48000.;
constexpr auto kit = "Sources/Audio/Soft Relay kit";

enum class Voice { foot, brush, wood, hat, gate, rise };
struct Sample { Voice voice; const char* name; double seconds; float peak; };
constexpr Sample foot{Voice::foot, "Soft rubber kick", .252, .92f};
constexpr Sample brush{Voice::brush, "Canvas slap", .236, .75f};
constexpr Sample wood{Voice::wood, "Damped wood", .167, .80f};
constexpr Sample hat{Voice::hat, "Fine mesh", .192, .68f};
constexpr Sample gate{Voice::gate, "Steel gate", .124, .71f};
constexpr Sample rise{Voice::rise, "Vent rising", .937, .52f};

double sine(double cycles) { return std::sin(MathConstants<double>::twoPi * cycles); }
double fall(double t, double time) { return std::exp(-t / time); }
double tap(double t, double at, double time) { return t < at ? 0. : fall(t - at, time); }

double synthesize(const Sample& sample, double t, double side, double band, double top)
{
    switch (sample.voice)
    {
        case Voice::foot:
        {
            const auto phase = 47.8 * t + 115. * .017 * (1. - fall(t, .017))
                                       + 170. * .0025 * (1. - fall(t, .0025));
            return std::tanh(1.88 * sine(phase) * fall(t, .051)
                           + .18 * sine(phase * 2.) * fall(t, .031)
                           + (.28 * band + .18 * top) * fall(t, .0035));
        }
        case Voice::brush:
        {
            const auto scrape = .46 * tap(t, 0., .008) + .31 * tap(t, .011 + .002 * side, .006)
                              + .51 * tap(t, .026 - .005 * side, .037);
            return std::tanh((.88 * band + .43 * top) * scrape
                           + .24 * sine((187. + 3. * side) * t) * tap(t, .018, .041));
        }
        case Voice::wood:
        {
            const auto bend = 274. * t + 134. * .018 * (1. - fall(t, .018));
            return std::tanh(.74 * sine(bend) * fall(t, .040) + .31 * sine(2.79 * bend) * fall(t, .016)
                           + (.42 * band + .23 * top) * fall(t, .0045));
        }
        case Voice::hat:
            return (.74 * top + .23 * band + .11 * sine((6113. + 53. * side) * t)
                    + .071 * sine((8399. + 37. * side) * t)) *
                   fall(t, .035 + .007 * side) * (.89 + .11 * sine((39. - side * 8.) * t));
        case Voice::gate:
            return std::tanh((.52 * sine(887. * t) + .36 * sine(1461. * t) + .23 * sine(2429. * t)) *
                                 fall(t, .022) + (.72 * band + .37 * top) * fall(t, .008));
        case Voice::rise:
        {
            const auto remains = sample.seconds - t;
            return (.64 * band + .29 * top + .16 * sine((117. + 17. * side) * t + 226. * t * t)) *
                   fall(remains, .244) * (.88 + .12 * sine((19. + side * 3.) * t));
        }
    }
    return 0.;
}

Result printKit(const File& directory)
{
    if (auto result = directory.createDirectory(); result.failed()) return result;
    for (auto sample : {foot, brush, wood, hat, gate, rise})
    {
        const auto channels = sample.voice == Voice::foot || sample.voice == Voice::gate || sample.voice == Voice::wood
                            ? 1 : 2;
        const auto frames = roundToInt(rate * sample.seconds);
        AudioBuffer<float> buffer(channels, frames);
        uint32_t random = 0xe7b2c341u ^ (0x14c33391u * (uint32_t(sample.voice) + 1));
        const auto noise = [&] {
            random ^= random << 13;
            random ^= random >> 17;
            random ^= random << 5;
            return double(random) / 2147483648. - 1.;
        };
        std::array<double, 2> low{}, mid{}, high{};
        for (int i = 0; i < frames; ++i)
        {
            const auto center = noise();
            const auto fade = std::min({1., i / 16., (frames - i) / 106.});
            for (int ch = 0; ch < channels; ++ch)
            {
                const auto input = .59 * center + .41 * noise();
                low[ch] += .034 * (input - low[ch]);
                mid[ch] += .25 * (input - mid[ch]);
                high[ch] += .65 * (input - high[ch]);
                buffer.setSample(ch, i, float(fade * synthesize(sample, i / rate, ch * 2. - 1.,
                                                               mid[ch] - low[ch], input - high[ch])));
            }
        }
        buffer.applyGain(sample.peak / buffer.getMagnitude(0, frames));
        std::unique_ptr<OutputStream> file = directory.getChildFile(String(sample.name) + ".wav").createOutputStream();
        auto writer = WavAudioFormat().createWriterFor(file, AudioFormatWriterOptions().withSampleRate(rate)
            .withNumChannels(channels).withBitsPerSample(24));
        if (!writer || !writer->writeFromAudioSampleBuffer(buffer, 0, frames) || !writer->flush())
            return Result::fail("Could not print " + String(sample.name) + ".");
    }
    return Result::ok();
}

Track channel(const char* type, const char* name, uint32_t colour, float gain, float pan = 0.f)
{
    auto track = makeTrack(type, name, 0);
    track.colour = Colour(colour);
    track.gain = gain;
    track.pan = pan;
    return track;
}

void placeHit(Track& track, Sample sample, double beat, float trim, double length = 1.)
{
    Clip clip;
    const auto seconds = length * sample.seconds;
    clip.name = sample.name;
    clip.file = String(kit) + "/" + sample.name + ".wav";
    clip.beat = beat;
    clip.length = seconds / secondsPerBeat;
    clip.gain.trimDb = trim;
    clip.gain.fadeOut = {seconds - .008, seconds, FadeLaw::smooth, false, {}};
    track.clips.push_back(std::move(clip));
}

void instrument(Track& track, PluginSlot slot)
{
    track.instrument = slot.identifier;
    track.instrumentPlugin = std::move(slot);
}

struct Section { const char* name; int start, end; uint32_t colour; };
constexpr Section sections[]{
    {"Through the grille", 0, 8, 0xff81958f}, {"First contact", 8, 20, 0xffa89172},
    {"Hands meet the mesh", 20, 28, 0xffb59872}, {"The bare circuit", 28, 36, 0xff828d9e},
    {"Soft relay", 36, 52, 0xffdba583}, {"The answer moves", 52, 64, 0xffb99dab},
    {"Leave one light on", 64, 72, 0xff91a496}, {"Tracks fade to mono", 72, 80, 0xff849798}};

struct Note { double beat, length; int pitch; float velocity; };
constexpr Note floorPulse[]{{.417,.309,27,.89f}, {1.573,.464,27,.83f}, {2.659,.247,27,.91f}, {3.560,.342,27,.78f}};
constexpr Note floorTurn[]{{.331,.487,27,.90f}, {1.806,.160,34,.66f}, {2.503,.498,27,.91f}, {3.322,.207,25,.74f}};
constexpr Note floorRest[]{{.417,.367,27,.86f}, {1.573,.361,27,.79f}, {2.659,.306,27,.87f}};
constexpr Note call[]{{.283,.328,51,.82f}, {.806,.182,58,.70f}, {1.645,.369,63,.89f}, {3.145,.349,61,.81f}};
constexpr Note reply[]{{.540,.427,58,.81f}, {1.366,.309,65,.71f}, {2.184,.455,63,.90f}, {2.824,.176,60,.71f}};
constexpr Note turn[]{{.208,.404,51,.87f}, {1.073,.210,58,.80f}, {1.790,.401,66,.92f}, {3.410,.314,65,.76f}};
constexpr Note bare[]{{.283,.460,51,.66f}, {1.645,.501,63,.72f}, {3.145,.360,61,.62f}};

Clip phrase(const Section& section)
{
    Clip clip;
    clip.name = section.name;
    clip.beat = section.start * 4.;
    clip.length = (section.end - section.start) * 4.;
    return clip;
}

template <size_t Count>
void addPattern(Clip& clip, const Note (&pattern)[Count], double beat, float velocity = 1.f)
{
    for (const auto& note : pattern)
        clip.notes.push_back({note.pitch, beat + note.beat, note.length, velocity * note.velocity});
}

void addVoicing(Clip& clip, double at, double length, int harmony, float velocity)
{
    constexpr std::array<std::array<int, 3>, 4> shapes{{
        {63, 70, 77}, {66, 72, 75}, {61, 65, 70}, {60, 68, 75}}};
    for (size_t i = 0; i < shapes[0].size(); ++i)
    {
        const auto late = i * .014;
        clip.notes.push_back({shapes[size_t(harmony)][i], at + late, length - late, velocity - .05f * float(i)});
    }
}
}

juce::Result makeSoftRelay(const juce::File& destination, Session& output)
{
    if (destination.exists() && (!destination.isDirectory() ||
        destination.getNumberOfChildFiles(File::findFilesAndDirectories) > 0))
        return Result::fail("Choose an empty folder for Soft Relay.");
    if (auto status = createLayout(destination); status.failed()) return status;
    if (auto status = printKit(destination.getChildFile(kit)); status.failed()) return status;

    Session song;
    song.folder = destination;
    song.name = "Soft Relay";
    song.bpm = bpm;
    song.bars = 80;
    song.songEnd = 320.;
    song.loopStart = 144.;
    song.loopEnd = 176.;
    song.exportTailSeconds = 2.65;
    song.master = .94f;

    auto kick = channel("audio", "Rubber foot", 0xffcbb18e, .84f);
    auto hands = channel("audio", "Canvas hands", 0xffbf9893, .65f);
    auto blocks = channel("audio", "Wood pocket", 0xffae9579, .65f, -.07f);
    auto mesh = channel("audio", "Mesh air", 0xffa9b091, .56f, .07f);
    auto relay = channel("audio", "Gate ticks", 0xff88a3b7, .67f);
    auto sift = channel("audio", "Vent intake", 0xff9b95ac, .45f);
    auto floor = channel("midi", "E-flat floor", 0xff92aa97, 1.32f);
    auto hook = channel("midi", "Relay teeth", 0xffe1ac8c, 1.17f);
    auto chord = channel("midi", "Soft answers", 0xffc6a2c2, .96f);
    auto drums = channel("group", "Close drums", 0xffbdb38d, .96f);
    auto low = channel("group", "Drive bus", 0xff9cae95, .90f);
    auto delay = channel("return", "Crossed clocks", 0xff81a9b4, .86f);
    auto space = channel("return", "Blue chamber", 0xffa2a0b8, .85f);

    instrument(floor, patch("vector", "Bass / Velvet Current", {{"voiceModel", 0}, {"voiceMode", 1},
        {"oscAShape", 3}, {"oscATune", 0}, {"oscAUnison", 1}, {"oscALevel", 100},
        {"oscBShape", 2}, {"oscBTune", 0}, {"oscBUnison", 1}, {"oscBLevel", 16},
        {"layerBLevel", 0}, {"cutoff", 156}, {"resonance", 0}, {"envAmount", 1},
        {"ampAttack", 4}, {"ampDecay", 122}, {"ampSustain", 81}, {"ampRelease", 59},
        {"lfoPitch", 0}, {"lfoFilter", 0}, {"delayMix", 0}, {"output", -5.0f}}));
    instrument(hook, patch("vector", "Motion / Ripple Saw", {{"voiceModel", 1}, {"voiceMode", 1},
        {"oscAShape", 2}, {"oscATune", 0}, {"oscAUnison", 3}, {"oscADetune", 9},
        {"oscAWidth", 22}, {"oscALevel", 82}, {"oscBShape", 0}, {"oscBTune", 12},
        {"oscBUnison", 4}, {"oscBDetune", 15}, {"oscBWidth", 32}, {"oscBLevel", 6},
        {"stackMix", 28}, {"stackSub", 0}, {"stackWidth", 27}, {"stackDetune", 21},
        {"stackPhase", 27}, {"stackDrive", 4.7f}, {"stackPM", 18}, {"stackRatio", 2},
        {"cutoff", 385}, {"resonance", 11}, {"envAmount", 21}, {"filterAttack", 4},
        {"filterDecay", 187}, {"filterSustain", 13}, {"ampAttack", 8}, {"ampDecay", 234},
        {"ampSustain", 33}, {"ampRelease", 132}, {"layerBLevel", 12}, {"layerBCutoff", 690},
        {"layerBFilterPoleMorph", 20}, {"oscCShape", 2}, {"oscCTune", 12}, {"oscCLevel", 67},
        {"oscCUnison", 3}, {"oscDLevel", 8}, {"delayMix", 0}, {"lfoPitch", 0}, {"lfoFilter", 0},
        {"rippleSaw", 0}, {"rippleWheelDepth", 0}, {"macro1", 0}, {"macro1Curve", 0},
        {"route1MacroSource", 1}, {"route1TextureTarget", 1}, {"route1Depth", 78},
        {"route2MacroSource", 1}, {"route2TextureTarget", 2}, {"route2Depth", 72}, {"output", -10.1f}}));
    instrument(chord, patch("vector", "Bass / Velvet Current", {{"voiceModel", 0}, {"voiceMode", 0},
        {"oscAShape", 2}, {"oscATune", 0}, {"oscAUnison", 3}, {"oscAWidth", 69}, {"oscADetune", 7},
        {"oscALevel", 78}, {"oscBShape", 0}, {"oscBTune", 12}, {"oscBUnison", 3},
        {"oscBWidth", 83}, {"oscBLevel", 23}, {"layerBLevel", 0}, {"cutoff", 778},
        {"layerAFilterDrive", 2.6f}, {"layerAFilterEnvVelocity", 41}, {"resonance", 11},
        {"envAmount", 24}, {"filterAttack", 27}, {"filterDecay", 413}, {"filterSustain", 17},
        {"ampAttack", 24}, {"ampDecay", 419}, {"ampSustain", 28}, {"ampRelease", 610},
        {"lfoPitch", 0}, {"lfoFilter", 0}, {"delayMix", 0}, {"output", -10.4f}}));

    kick.inserts = {patch("transient", "Tight Kick", {{"attack", .9f}, {"body", -1.1f}, {"mix", 58}})};
    mesh.inserts = {patch("pendulum", "Hat chase", {{"depth", 21}, {"anchor", 1}, {"anchorHz", 612}, {"swing", 62}})};
    drums.inserts = {patch("compressor", "", {{"threshold", -17.1f}, {"ratio", 1.38f}, {"attack", 19},
        {"release", 127}, {"keyHP", 47}, {"detectorMode", 1}, {"mix", 28}})};
    low.inserts = {patch("pulse-duck", "Kick Room", {{"depth", 7.4f}, {"attack", 2.4f}, {"hold", 18},
        {"recovery", 163}, {"shape", 46}, {"threshold", -28}, {"duckBelowHz", 188}})};
    delay.inserts = {patch("echo", "Dotted bounce", {{"sync", 1}, {"dualClock", 1}, {"dualFree", 0},
        {"leftDivision", 3}, {"rightDivision", 5}, {"crossfeed", 93}, {"pingPong", 0},
        {"feedback", 42}, {"lowCut", 433}, {"highCut", 5490}, {"width", 100}, {"mix", 100},
        {"diffusion", 0}, {"duckSource", 1}, {"ducking", 3.8f}, {"duckAttackMs", 12},
        {"duckRelease", 126}, {"bassMonoHz", 229}})};
    space.inserts = {patch("reverb", "Vocal plate", {{"predelay", 45}, {"decay", 1.54f},
        {"size", 39}, {"diffusion", 89}, {"bass", .45f}, {"air", .64f}, {"lowCross", 350},
        {"highCross", 5100}, {"motion", 18}, {"balance", 59}, {"width", 96}, {"earlyPan", -19},
        {"lateWidth", 69}, {"mix", 100}, {"ducking", 4.7f},
        {"duckRelease", 224}, {"duckSource", 1}, {"detectorHP", 154}}),
        patch("chorus", "Half-note sway", {{"depth", 3.5f}, {"lowCut", 330}, {"mix", 38},
            {"stereoPhase", 111}, {"stereoAlternate", 0}, {"spread", 50}, {"wetWidth", 129},
            {"wetWidthAnchor", 372}})};
    low.inserts.front().sidechainTrackId = delay.inserts.front().sidechainTrackId =
        space.inserts.front().sidechainTrackId = kick.id;
    song.masterInserts = {patch("compressor", "", {{"threshold", -15.0f}, {"ratio", 1.46f},
        {"attack", 26}, {"release", 115}, {"detectorMode", 1}, {"mix", 35}, {"keyLP", 1890}})};
    song.masterPostFx = {patch("limiter", "", {{"drive", 4.6f}, {"truePeak", 1}, {"ceiling", -1.16f},
        {"release", 110}, {"releaseMode", 1}, {"sustainRecovery", 2.6f}, {"transientRecovery", .57f}})};
    for (const auto* track : {&floor, &hook, &chord})
        if (track->instrumentPlugin.state.isEmpty()) return Result::fail("Could not prepare " + track->name + ".");
    for (const auto* track : {&kick, &mesh, &drums, &low, &delay, &space})
        for (const auto& effect : track->inserts)
            if (effect.state.isEmpty()) return Result::fail("Could not prepare processing for " + track->name + ".");
    if (song.masterInserts[0].state.isEmpty() || song.masterPostFx[0].state.isEmpty())
        return Result::fail("Could not prepare the Soft Relay master.");

    for (auto* track : {&kick, &hands, &blocks, &mesh, &relay, &sift}) track->outputId = drums.id;
    floor.outputId = hook.outputId = low.id;
    chord.sends.push_back({space.id, .54f});
    sift.sends.push_back({space.id, .43f});
    hook.sends.push_back({space.id, .075f});
    std::vector<sendThrows::Window> throws;

    for (size_t part = 0; part < std::size(sections); ++part)
    {
        const auto& section = sections[part];
        song.sections.push_back({Uuid().toString(), section.name, section.start * 4., Colour(section.colour)});
        auto bass = phrase(section), motif = phrase(section), answer = phrase(section);
        for (int n = section.start; n < section.end; ++n)
        {
            const auto down = 4. * n, bar = 4. * (n - section.start);
            const bool bridge = part == 3, drop = part == 4 || part == 5;
            const bool last = n == section.end - 1, nearEnd = n >= 76;
            if (!bridge)
                for (int beat = 0; beat < (last && part < 7 ? 3 : 4); ++beat)
                    placeHit(kick, foot, down + beat, beat == 0 ? 0.f : -.33f, .94);
            if (n >= 2 && !bridge && !nearEnd)
            {
                placeHit(hands, brush, down + 1.021, drop ? -3.0f : -6.9f);
                if (!last) placeHit(hands, brush, down + 3.037, -4.8f, .88);
                if (n % 4 == 2) placeHit(hands, brush, down + 2.841, -13.8f, .54);
            }
            constexpr double woodPatterns[][4]{{.344, 1.312, 2.237, 3.321}, {.820, 1.549, 2.804, 3.586},
                                               {.290, 1.811, 2.320, 3.749}};
            if (n >= 2 && !nearEnd)
                for (int i = 0; i < 4; ++i)
                {
                    if ((bridge && i != 0) || (n < 6 && i % 2) || (last && i > 1)) continue;
                    placeHit(blocks, wood, down + woodPatterns[n % 3][i],
                             bridge ? -15.3f : (i % 2 ? -9.7f : -6.4f), i % 2 ? .67 : .86);
                }
            constexpr double hats[]{.293, .514, .831, 1.304, 1.526, 2.077, 2.512, 2.833, 3.311, 3.529, 3.810};
            for (size_t i = 0; i < std::size(hats); ++i)
            {
                if ((bridge && (n % 2 || i != 6)) || (n < 6 && i % 3 != 1) ||
                    (nearEnd && i % 3 != 1) || (last && i >= 8)) continue;
                const bool accent = i == 1 || i == 4 || i == 6 || i == 9;
                placeHit(mesh, hat, down + hats[i] + .0019 * ((n + i) % 5), accent ? -7.1f : -12.2f,
                         accent ? .94 : .49);
            }
            if (drop || (n >= 8 && n < 72 && (n % 4 == 3 || n == 31)))
            {
                const auto at = down + (n % 3 == 1 ? 2.433 : 2.689);
                placeHit(relay, gate, at, drop ? -4.3f : -9.4f);
                throws.push_back({relay.id, {at - .027, at + .242}});
            }
            if ((last && part < 7) || n == 32 || n == 43 || n == 59)
                placeHit(sift, rise, down + 1.882, bridge ? -5.7f : -9.1f);
            if (!bridge && n >= 3 && n < 78)
            {
                if (n < 7 || last || n >= 72) addPattern(bass, floorRest, bar);
                else if (n % 3 == 2) addPattern(bass, floorTurn, bar);
                else addPattern(bass, floorPulse, bar);
            }
            if (drop)
            {
                const auto& pattern = n % 3 == 0 ? call : (n % 3 == 1 ? reply : turn);
                addPattern(motif, pattern, bar);
            }
            else if ((n >= 11 && n < 28 && n % 3 != 1) || n == 28 || n == 33 || n == 35 ||
                     (part == 6 && n % 3 == 0))
                addPattern(motif, bare, bar, bridge ? .84f : .95f);
            if ((bridge && n % 2 == 0) || (drop && (n % 3 == 2 || n % 8 == 3)) ||
                n == 15 || n == 23 || n == 66)
                addVoicing(answer, bar + (bridge ? .765 : .931), bridge ? 1.93 : .58,
                           (n / 2) % 4, bridge ? .78f : .61f);
        }
        for (auto [strip, clip] : {std::pair{&floor, &bass}, std::pair{&hook, &motif}, std::pair{&chord, &answer}})
            if (!clip->notes.empty()) strip->clips.push_back(std::move(*clip));
    }
    if (!lane(hook, hook.instrumentPlugin, "rippleSaw", {{0, 0}, {52, 0}, {77, 26}, {108, 29}, {139, 4},
              {144, 10}, {150, 29}, {158, 61}, {170, 76}, {177, 63}, {184, 21},
              {197, 68}, {209, 37}, {225, 69}, {247, 47}, {260, 17}, {287, 0}}) ||
        !lane(space, space.inserts[0], "lateWidth", {{0, 71}, {108, 72}, {118, 131}, {139, 86}, {144, 72},
              {155, 88}, {173, 143}, {183, 96}, {208, 130}, {236, 138}, {253, 92}, {280, 72}}) ||
        !lane(space, space.inserts[1], "mix", {{0, 29}, {114, 39}, {140, 29}, {144, 28}, {157, 35},
              {174, 52}, {182, 30}, {217, 50}, {247, 37}, {279, 29}}))
        return Result::fail("Could not prepare the Soft Relay envelopes.");
    const auto delayId = delay.id;
    song.tracks = {std::move(kick), std::move(hands), std::move(blocks), std::move(mesh), std::move(relay),
        std::move(sift), std::move(floor), std::move(hook), std::move(chord), std::move(drums),
        std::move(low), std::move(delay), std::move(space)};
    bool routed = false;
    if (auto status = sendThrows::write(song, throws, delayId, 0., .72f, routed, -.97f); status.failed())
        return status;
    if (auto status = saveWorkingVersion(song, "Before opening the relay"); status.failed()) return status;
    auto& lead = song.tracks[7];
    if (!lane(lead, lead.instrumentPlugin, "macro1", {{0, 0}, {100, 0}, {112, 13}, {132, 0},
              {144, 6}, {150, 14}, {158, 64, Interpolation::bezier, .34f, .71f}, {168, 87}, {175, 96},
              {182, 56}, {189, 26}, {201, 93}, {212, 26}, {226, 81}, {245, 95}, {260, 26}, {288, 0}}))
        return Result::fail("Could not prepare Relay teeth Macro 1 automation.");

    const auto midi = destination.getChildFile("Sources/MIDI");
    if (auto status = exportMidiArrangement(song, midi.getChildFile("Soft Relay - score.mid")); status.failed())
        return status;
    for (const int index : {6, 7, 8})
        if (auto status = exportMidi(song, index, midi.getChildFile(song.tracks[size_t(index)].name + ".mid"));
            status.failed()) return status;
    if (auto status = productionNotes::publish(song,
        "A 130 BPM minimal-techno mix. The three-bar Relay teeth phrase crosses the kick's four-bar groups "
        "and makes room for swung wood and short stereo replies.",
        {{"Stay under the kick", "The separate E-flat floor holds the low center. The kick only ducks the low band of Drive bus.",
          37, 44, {"Rubber foot", "E-flat floor", "Drive bus"}, "Drive bus", 0, "duckBelowHz"},
         {"Write across the bar line", "Hear the three parts of the phrase cycle against the steady kick. "
          "The soft hits on Wood pocket deliberately arrive between the straight sixteenths.",
          37, 44, {"Rubber foot", "Wood pocket", "Relay teeth"}, "Relay teeth", -1, "rippleSaw"},
         {"Open the relay", "Macro 1 raises Osc B and spreads Layer A unison independently of Ripple Saw. "
          "Compare Before opening the relay in Previous saves to hear the same notes with the Macro parked.",
          37, 44, {"Relay teeth", "E-flat floor"}, "Relay teeth", -1, "macro1"},
         {"Trade short and long clocks", "A gate tap starts in the left eighth-triplet or the right dotted-eighth clock, "
          "depending on its send balance. Crossfeed carries the reply to the opposite speaker.",
          37, 44, {"Gate ticks", "Crossed clocks"}, "Crossed clocks", 0, "leftDivision"},
         {"Move the chamber behind the answer", "The chord tail opens into a tempo-locked chorus after the plate. "
          "The kick detector clears the first hit before the tail blooms.",
          37, 44, {"Soft answers", "Blue chamber"}, "Blue chamber", 0, "lateWidth"}}); status.failed())
        return status;
    if (auto status = saveSession(song); status.failed()) return status;
    output = std::move(song);
    return Result::ok();
}
}
