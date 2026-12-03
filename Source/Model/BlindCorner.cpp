#include "BlindCorner.h"
#include "DuckedPlate.h"
#include "GrooveEcho.h"
#include "MidiFiles.h"
#include "ProductionNotes.h"
#include "VectorSynth.h"
#include <array>
#include <cmath>
#include <cstdint>
#include <juce_audio_formats/juce_audio_formats.h>

namespace studio
{
namespace
{
using namespace juce;
using factorySound::patch;
constexpr double bpm = 130., beatSeconds = 60. / bpm, rate = 48000.;
constexpr double tau = MathConstants<double>::twoPi;
constexpr auto media = "Sources/Audio/Blind Corner";

enum Sound { sole, clap, chalk, lid, shell, skin, hiss, valve, count };
struct Voice { const char* name; double length; float peak; bool stereo; };
constexpr Voice voices[count]{
    {"Rubber sole", .293, .95f, false}, {"Dust clap", .228, .88f, true},
    {"Dry chalk", .121, .71f, true}, {"Drawn lid", .273, .70f, true},
    {"Ceramic strike", .110, .78f, false}, {"Bent skin", .164, .82f, false},
    {"Gate breath", .208, .72f, true}, {"Valve close", .128, .75f, true}
};

double noise(uint32_t& state)
{
    state ^= state << 13;
    state ^= state >> 17;
    state ^= state << 5;
    return state / 2147483648. - 1.;
}

double pulse(double t, double attack, double release)
{
    return t <= 0. ? 0. : std::min(1., t / attack) * std::exp(-t / release);
}

double percussion(Sound sound, double t, double mid, double edge, double ch)
{
    auto mode = [t, ch](double hz, double decay, double stereoOffset = 0.) {
        return std::sin(tau * (hz + ch * stereoOffset) * t) * std::exp(-t / decay);
    };
    switch (sound)
    {
        case sole:
        {
            const double phase = tau * (49.3 * t - 1.88 * std::expm1(-t / .027) - 1.06 * std::expm1(-t / .0042));
            const double body = std::sin(phase) * (.89 * std::exp(-t / .068) + .21 * std::exp(-t / .021));
            return std::tanh(1.38 * (body + .16 * mode(1143., .0038) + .13 * edge * std::exp(-t / .005)));
        }
        case clap:
        {
            const double bursts = pulse(t, .001, .007) + .74 * pulse(t - .0101 - .0006 * ch, .001, .007) +
                .62 * pulse(t - .0204, .001, .008) + .51 * pulse(t - .0287 + .0012 * ch, .0016, .049);
            return bursts * (.79 * mid + .34 * edge) + .056 * mode(871., .029, 12.);
        }
        case chalk:
            return (pulse(t, .010, .021) + .37 * pulse(t - .028, .006, .014)) *
                (.57 * edge + .37 * mid + .11 * mode(8300., .023, 110.));
        case lid:
            return pulse(t, .0019, .069) * (.72 * edge + .25 * mid + .14 * mode(6180., .083, 37.) +
                .08 * std::sin(tau * 4401. * t + .5 * std::sin(tau * 2184. * t)));
        case shell:
            return .52 * mode(614., .020) + .25 * mode(1452., .016) + .16 * mode(2429., .009) +
                .23 * edge * std::exp(-t / .008);
        case skin:
        {
            const double phase = tau * (154.9 * t - .74 * std::expm1(-t / .018));
            return .66 * std::sin(phase) * std::exp(-t / .031) + .22 * mode(241., .025) +
                .21 * mid * std::exp(-t / .007);
        }
        case hiss:
            return (pulse(t, .023, .045) + .36 * pulse(t - .060, .016, .025)) *
                (.58 * mid + .42 * edge) * (.81 + .19 * std::sin(tau * 31. * t + ch * .7));
        case valve:
            return pulse(t, .0015, .026) * (.61 * mid + .35 * mode(978., .050, 17.) +
                .33 * mode(1619., .031, 37.) + .23 * edge);
        default:
            return 0.;
    }
}

Result makeKit(const File& folder)
{
    if (auto result = folder.createDirectory(); result.failed()) return result;
    for (int instrument = 0; instrument < count; ++instrument)
    {
        const auto& info = voices[instrument];
        AudioBuffer<float> audio(info.stereo ? 2 : 1, roundToInt(rate * info.length));
        uint32_t seed = 0xc86c3e55u + uint32_t(instrument) * 1422811u;
        std::array<double, 2> base{}, body{}, top{};
        for (int i = 0; i < audio.getNumSamples(); ++i)
        {
            const auto common = noise(seed);
            for (int c = 0; c < audio.getNumChannels(); ++c)
            {
                const auto input = .72 * common + .28 * noise(seed);
                base[size_t(c)] += .052 * (input - base[size_t(c)]);
                body[size_t(c)] += .25 * (input - body[size_t(c)]);
                top[size_t(c)] += .73 * (input - top[size_t(c)]);
                const auto mid = body[size_t(c)] - base[size_t(c)];
                const auto edge = top[size_t(c)] - body[size_t(c)];
                const auto fade = std::min(1., i / 23.) * std::min(1., (audio.getNumSamples() - i) / 197.);
                const auto value = percussion(Sound(instrument), i / rate, mid, edge, info.stereo ? c - .5 : 0.);
                audio.setSample(c, i, float(fade * value));
            }
        }
        audio.applyGain(info.peak / audio.getMagnitude(0, audio.getNumSamples()));
        std::unique_ptr<OutputStream> stream = folder.getChildFile(String(info.name) + ".wav").createOutputStream();
        auto writer = WavAudioFormat().createWriterFor(stream, AudioFormatWriterOptions().withSampleRate(rate)
            .withNumChannels(audio.getNumChannels()).withBitsPerSample(24));
        if (!writer || !writer->writeFromAudioSampleBuffer(audio, 0, audio.getNumSamples()) || !writer->flush())
            return Result::fail("Could not collect " + String(info.name));
    }
    return Result::ok();
}

Track strip(const char* type, const char* name, uint32_t ink, float gain, float pan = 0.f)
{
    auto track = makeTrack(type, name, 0);
    track.colour = Colour(ink);
    track.gain = gain;
    track.pan = pan;
    return track;
}

void hit(Track& track, Sound sound, double beat, float db, double length = 1.)
{
    const auto& info = voices[sound];
    const auto seconds = info.length * length;
    Clip clip;
    clip.name = info.name;
    clip.file = String(media) + "/" + info.name + ".wav";
    clip.beat = beat;
    clip.length = seconds / beatSeconds;
    clip.gain.trimDb = db;
    clip.gain.fadeOut.start = seconds - .007;
    clip.gain.fadeOut.end = seconds;
    track.clips.push_back(std::move(clip));
}

struct Part { const char* name; int firstBar, lastBar; uint32_t colour; };
constexpr Part parts[]{
    {"Door check", 0, 8, 0xff8294a8}, {"First pass", 8, 24, 0xff8da88a},
    {"Concrete break", 24, 32, 0xff9a8d9e}, {"Open floor", 32, 48, 0xffcc997f},
    {"Inside corner", 48, 56, 0xffa5a290}, {"Exit", 56, 64, 0xff6e9296}
};

Clip phrase(const Part& part)
{
    Clip clip;
    clip.name = part.name;
    clip.beat = part.firstBar * 4.;
    clip.length = (part.lastBar - part.firstBar) * 4.;
    return clip;
}

struct NoteHit { double beat, length; int semitones; float velocity; };
constexpr NoteHit rollA[]{{.504, .245, 0, .88f}, {1.275, .142, 0, .60f},
    {1.526, .28, 0, .83f}, {2.544, .25, 0, .89f}, {3.299, .17, 0, .64f}, {3.56, .22, -2, .73f}};
constexpr NoteHit rollB[]{{.505, .306, 0, .88f}, {.821, .119, 0, .58f}, {1.541, .226, 0, .89f},
    {2.282, .158, 0, .69f}, {2.549, .218, 0, .75f}, {3.537, .257, 0, .84f}};
constexpr NoteHit halfRoll[]{{.513, .31, 0, .85f}, {1.518, .258, 0, .74f}, {2.53, .33, 0, .87f}};

template <size_t N>
void addBass(Clip& floor, Clip& ripple, const NoteHit (&pattern)[N], double at, int bar, bool broad, double end)
{
    for (size_t i = 0; i < N && pattern[i].beat < end; ++i)
    {
        const auto& r = pattern[i];
        const auto note = 31 + r.semitones + (bar % 8 == 6 && i == N - 1 ? 3 : 0);
        const auto length = std::min(r.length, end - r.beat);
        floor.notes.push_back({note, at + r.beat, length, r.velocity});
        if (broad || r.velocity > .73f)
            ripple.notes.push_back({note + 12, at + r.beat + .006, length * .82, r.velocity});
    }
}

void chord(Clip& clip, double at, std::array<int, 3> keys, float level, double length)
{
    for (size_t k = 0; k < keys.size(); ++k)
        clip.notes.push_back({keys[k], at + .012 * k, length * (1. - .07 * k), level - .045f * float(k)});
}

bool nameSawMacro(PluginSlot& slot)
{
    MemoryBlock state;
    if (!state.fromBase64Encoding(slot.state) || state.isEmpty()) return false;
    auto device = createBuiltin(slot.identifier);
    auto* vector = dynamic_cast<VectorSynth*>(device.get());
    if (vector == nullptr) return false;
    vector->setStateInformation(state.getData(), int(state.getSize()));
    vector->setMacroName(0, "Saw lift");
    vector->getStateInformation(state);
    slot.state = state.toBase64Encoding();
    return true;
}
}

Result makeBlindCorner(const File& folder, Session& result)
{
    if (folder.exists() && (!folder.isDirectory() || folder.getNumberOfChildFiles(File::findFilesAndDirectories)))
        return Result::fail("Choose an empty folder for Blind Corner.");
    if (auto status = createLayout(folder); status.failed()) return status;
    if (auto status = makeKit(folder.getChildFile(media)); status.failed()) return status;

    Session s;
    s.name = "Blind Corner";
    s.folder = folder;
    s.bpm = bpm;
    s.bars = 64;
    s.songEnd = 256.;
    s.loopStart = 128.;
    s.loopEnd = 160.;
    s.exportTailSeconds = 2.4;
    s.master = .97f;

    auto kick = strip("audio", "Rubber kick", 0xffc99082, .84f);
    auto slap = strip("audio", "Clap and pickup", 0xffbe9086, .52f);
    auto hats = strip("audio", "Chalk and lid", 0xff97b2b0, .57f, -.11f);
    auto hand = strip("audio", "Ceramic and skin", 0xffa9b18b, .57f, .15f);
    auto breath = strip("audio", "Gate breaths", 0xffaaa3bb, .72f, -.07f);
    auto reply = strip("audio", "Valve replies", 0xff88a3bf, .60f, .15f);
    auto floor = strip("midi", "G floor", 0xff88af99, 1.40f);
    auto ripple = strip("midi", "Rubber bass", 0xff93b68e, 1.18f);
    auto stab = strip("midi", "Grain chords", 0xffc4a477, .75f);
    auto drums = strip("group", "Drum bus", 0xffa88a84, .96f);
    auto bass = strip("group", "Bass bus", 0xff8e9c8d, 1.06f);
    auto plate = strip("return", "Concrete plate", 0xff928ead, 1.28f);
    auto echo = strip("return", "Afterimage", 0xff91a6c7, 1.05f);
    auto setInstrument = [](Track& track, PluginSlot slot) {
        track.instrument = slot.identifier;
        track.instrumentPlugin = std::move(slot);
    };
    setInstrument(floor, patch("vector", "Bass / Velvet Current", {{"oscAShape", 3}, {"oscATune", 0},
        {"oscALevel", 100}, {"oscAUnison", 1}, {"oscBLevel", 0}, {"layerBLevel", 0}, {"cutoff", 151},
        {"resonance", 0}, {"envAmount", 0}, {"ampAttack", 6.5f}, {"ampDecay", 142}, {"ampSustain", 84},
        {"ampRelease", 76}, {"delayMix", 0}, {"lfoFilter", 0}, {"lfoPitch", 0}, {"output", -4.5f}}));
    setInstrument(ripple, patch("vector", "Motion / Accent Wings", {{"voiceMode", 1}, {"cutoff", 206},
        {"envAmount", 15}, {"resonance", 22}, {"ampAttack", 4.2f}, {"ampDecay", 174}, {"ampSustain", 58},
        {"ampRelease", 94}, {"filterAttack", 7}, {"filterDecay", 158}, {"filterSustain", 25},
        {"stackMix", 80}, {"stackWidth", 9}, {"stackSub", 3}, {"stackDetune", 15}, {"stackDrive", 7.1f},
        {"stackHarmonyDepth", 12}, {"rippleWheelDepth", 0}, {"layerBLevel", 5}, {"layerBCutoff", 294},
        {"layerBResonance", 14}, {"layerBEnvAmount", 0}, {"oscCShape", 0}, {"oscCTune", 12}, {"oscCUnison", 7},
        {"oscCDetune", 24}, {"oscCWidth", 97}, {"oscCLevel", 74}, {"oscDLevel", 0},
        {"layerBAmpAttack", 8}, {"layerBAmpSustain", 70}, {"layerBAmpRelease", 137}, {"voiceLfoSync", 5},
        {"route1MacroSource", 1}, {"route1Target", 0}, {"route1Depth", 42},
        {"route2MacroSource", 1}, {"route2Target", 7}, {"route2Depth", 78},
        {"route3MacroSource", 1}, {"route3Target", 10}, {"route3Depth", 100},
        {"route4Source", 13}, {"route4Target", 7}, {"route4Depth", 9.5f},
        {"route5Source", 13}, {"route5Target", 10}, {"route5Depth", 12},
        {"delayMix", 0}, {"lfoPitch", 0}, {"lfoFilter", 0}, {"output", -5.2f}}));
    if (!nameSawMacro(ripple.instrumentPlugin)) return Result::fail("Could not name the Saw lift macro.");
    setInstrument(stab, patch("vector", "Stack / Slow Bloom", {{"oscAShape", 0}, {"oscBShape", 2},
        {"oscBTune", 12}, {"oscBLevel", 15}, {"stackMix", 66}, {"stackSub", 0}, {"stackWidth", 29},
        {"stackDetune", 13}, {"stackPM", 12}, {"stackDrive", 4.3f}, {"cutoff", 511}, {"resonance", 25},
        {"envAmount", 8}, {"ampAttack", 14}, {"ampDecay", 206}, {"ampSustain", 28}, {"ampRelease", 168},
        {"filterAttack", 7}, {"filterDecay", 204}, {"lfoPitch", 0}, {"lfoFilter", 0}, {"delayMix", 0}, {"output", -8}}));

    kick.inserts = {patch("transient", "Tight Kick", {{"attack", 1.6f}, {"body", -3.4f}, {"mix", 67}})};
    hats.inserts = {patch("pendulum", "Hat chase", {{"depth", 49}, {"center", -5}})};
    drums.inserts = {patch("compressor", "", {{"threshold", -15}, {"ratio", 1.55f}, {"attack", 22}, {"release", 105}, {"mix", 38}})};
    bass.inserts = {patch("pulse-duck", "Kick Room", {{"depth", 5.2f}, {"attack", 1.1f}, {"hold", 8},
        {"recovery", 193}, {"shape", 14}, {"threshold", -27}})};
    bass.inserts.front().sidechainTrackId = kick.id;
    stab.inserts = {patch("chorus", "Half-note sway", {{"depth", 3.2f}, {"lowCut", 350}, {"mix", 33}})};
    plate.inserts = {duckedPlate::patch()};
    echo.inserts = {grooveEcho::pocketSwing()};
    s.masterInserts = {patch("compressor", "", {{"threshold", -14}, {"ratio", 1.35f}, {"attack", 30}, {"release", 112}, {"mix", 28}})};
    s.masterPostFx = {patch("limiter", "", {{"drive", 4.f}, {"truePeak", 1}, {"ceiling", -1}, {"release", 96}})};
    for (const auto* track : {&floor, &ripple, &stab})
        if (track->instrumentPlugin.state.isEmpty()) return Result::fail("Could not build " + track->name);
    for (const auto* track : {&kick, &hats, &drums, &bass, &stab, &plate, &echo})
        if (track->inserts.front().state.isEmpty()) return Result::fail("Could not build " + track->name);
    if (s.masterInserts.front().state.isEmpty() || s.masterPostFx.front().state.isEmpty())
        return Result::fail("Could not set the Blind Corner master chain.");

    for (auto* track : {&kick, &slap, &hats, &hand}) track->outputId = drums.id;
    floor.outputId = ripple.outputId = bass.id;
    breath.sends.push_back({plate.id, .73f});
    stab.sends.push_back({plate.id, .51f});
    slap.sends.push_back({plate.id, .105f});
    std::vector<Point> throws{{0., 0.f}};
    for (size_t p = 0; p < std::size(parts); ++p)
    {
        const auto& part = parts[p];
        s.sections.push_back({Uuid().toString(), part.name, part.firstBar * 4., Colour(part.colour)});
        auto low = phrase(part), motion = phrase(part), chords = phrase(part);
        for (int bar = part.firstBar; bar < part.lastBar; ++bar)
        {
            const auto at = bar * 4.;
            const auto local = (bar - part.firstBar) * 4.;
            const bool intro = p == 0 && bar < 4;
            const bool gap = p == 2 && bar < 30;
            const bool outro = p == 5 && bar >= 60;
            const bool turnaround = (bar + 1) % 8 == 0;
            const bool hook = p == 3 || p == 4;
            if (!gap)
                for (int quarter = 0; quarter < (turnaround && p > 0 ? 3 : 4); ++quarter)
                    hit(kick, sole, at + quarter, quarter == 0 ? 0.f : -.28f);
            if (!intro && (!gap || bar % 2 != 0))
            {
                hit(slap, clap, at + 1.012 + .003 * (bar % 3), -1.9f);
                if (!turnaround) hit(slap, clap, at + 3.007, -.8f);
                if (bar % 8 == 5 && hook) hit(slap, clap, at + 3.811, -16.3f, .42);
            }
            if (!gap || bar % 2 == 0)
            {
                constexpr double chalkGrid[]{.272, .784, 1.296, 1.784, 2.308, 2.763, 3.288, 3.785};
                for (int i = 0; i < 8; ++i)
                {
                    if ((intro && i % 2 == 0) || (outro && i > 3) || (turnaround && i > 5) || (bar % 3 == 1 && i == 2))
                        continue;
                    const float accent = i % 3 == 1 ? -5.3f : -10.9f;
                    hit(hats, chalk, at + chalkGrid[i] + .0016 * ((i + bar) % 4), accent - .28f * (bar % 4), .83);
                }
                if (hook && !turnaround)
                    for (double step : {.502, 2.512, 3.504})
                        hit(hats, lid, at + step, step > 3. ? -5.1f : -7.8f, step > 3. ? .82 : .56);
            }
            if (!outro && (!intro || bar % 2 != 0))
            {
                hit(hand, shell, at + (bar % 2 == 0 ? 1.783 : .807), -4.6f);
                if (!turnaround) hit(hand, skin, at + (bar % 2 == 0 ? 2.273 : 3.309), -5.3f, .78);
                if (hook && bar % 4 == 2) hit(hand, skin, at + 1.539, -9.5f, .60);
            }
            if (hook && bar % 4 == 1)
            {
                hit(breath, hiss, at + .799, -5.7f);
                hit(breath, hiss, at + 2.275, -8.5f, .74);
                hit(breath, hiss, at + 2.696, -10.f, .61);
            }
            if ((gap && bar % 2 == 0) || turnaround)
            {
                const auto beat = at + (gap ? 1.775 : 2.817);
                hit(reply, valve, beat, gap ? -4.4f : -3.5f);
                throws.insert(throws.end(), {{beat - .045, 0.f}, {beat - .006, .63f}, {beat + .259, .63f}, {beat + .39, 0.f}});
            }
            if (!intro && !gap && !outro)
            {
                const auto end = turnaround ? 2.92 : 4.;
                if (!(hook || p == 1) || bar % 8 == 0) addBass(low, motion, halfRoll, local, bar, false, end);
                else if (bar % 2 == 0) addBass(low, motion, rollA, local, bar, true, end);
                else addBass(low, motion, rollB, local, bar, true, end);
            }
            if ((p == 1 && bar >= 16) || p == 2 || hook)
            {
                if (bar % 4 == 1) chord(chords, local + 1.785, {55, 58, 62}, .64f, gap ? .70 : .41);
                if (bar % 4 == 3) chord(chords, local + 2.273, {55, 60, 65}, .60f, .32);
                if (hook && bar % 8 == 6) chord(chords, local + 3.327, {58, 62, 65}, .51f, .31);
                if (gap && bar % 4 == 2) chord(chords, local + .846, {55, 57, 62}, .47f, .50);
            }
        }
        if (!low.notes.empty()) floor.clips.push_back(std::move(low));
        if (!motion.notes.empty()) ripple.clips.push_back(std::move(motion));
        if (!chords.notes.empty()) stab.clips.push_back(std::move(chords));
    }
    reply.sends.push_back({echo.id, 0.f, false, true, std::move(throws)});
    if (!factorySound::lane(ripple, ripple.instrumentPlugin, "macro1", {
        {0, 0}, {68, 0}, {82, 34, Interpolation::bezier, .22f, .68f}, {90, 9}, {96, 0}, {128, 0},
        {134, 17}, {141, 62, Interpolation::bezier, .21f, .72f}, {144, 16}, {152, 77}, {157, 90}, {160, 18},
        {176, 0}, {186, 84, Interpolation::bezier, .24f, .78f}, {191, 22}, {204, 29}, {212, 57}, {222, 0}, {256, 0}}))
        return Result::fail("Could not bind Blind Corner bass automation.");
    s.tracks = {std::move(kick), std::move(slap), std::move(hats), std::move(hand), std::move(breath),
        std::move(floor), std::move(ripple), std::move(stab), std::move(reply), std::move(drums), std::move(bass),
        std::move(plate), std::move(echo)};
    const auto midi = folder.getChildFile("Sources/MIDI");
    if (auto status = exportMidiArrangement(s, midi.getChildFile("Blind Corner - full score.mid")); status.failed()) return status;
    for (int track : {5, 6, 7})
        if (auto status = exportMidi(s, track, midi.getChildFile(s.tracks[size_t(track)].name + ".mid")); status.failed()) return status;
    if (auto status = productionNotes::publish(s,
        "A 130 BPM warehouse tool in G minor with a dry kick, shuffled hand percussion, clipped breaths and a saw that opens over its own sub.", {
        {"Lock the heel", "Listen for the chalk anticipations between quarter notes and the ceramic answer. The kick stays centered while the Pendulum moves the upper kit.",
            9, 16, {"Rubber kick", "Chalk and lid", "Ceramic and skin"}, "Chalk and lid", 0, "depth"},
        {"The pocket below", "The G floor keeps its own mono voice. Pulse Duck is keyed by the actual kick. Hear how the bass reenters on the offbeat after the kick passes.",
            17, 24, {"Rubber kick", "G floor", "Rubber bass", "Bass bus"}, "Bass bus", 0, "recovery"},
        {"The concrete break", "Dry valve knocks leave early and late echoes on different sides. The chord and clap share a plate, but the wet signal falls back during each attack.",
            25, 32, {"Clap and pickup", "Grain chords", "Concrete plate", "Valve replies", "Afterimage"}, "Afterimage", 0, "swing"},
        {"Open the saw", "Saw lift opens both mid-bass filters and raises the wide saw layer. Listen once with the kick and bass, then use Vector's Solo B and Mono to inspect the top of the patch.",
            33, 40, {"Rubber kick", "G floor", "Rubber bass"}, "Rubber bass", -1, "macro1"},
        {"Leave space for the breath", "The short breaths and grain chords duck their shared plate from its input. Turn Ducking down to hear more of the room during the dry hit. Restore it to hear the tail come into the gaps.",
            41, 48, {"Gate breaths", "Grain chords", "Concrete plate"}, "Concrete plate", 0, "ducking"},
        {"Clear the exit", "The second room of the song is percussion led. The harmony steps back before the kick and chalk hand the groove to another track.",
            49, 64, {"Rubber kick", "Chalk and lid", "Valve replies", "Afterimage"}, "Afterimage", 0, "feedback"}
        }); status.failed()) return status;
    if (auto status = saveSession(s); status.failed()) return status;
    result = std::move(s);
    return Result::ok();
}
}
