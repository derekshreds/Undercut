#include "MeterRoom.h"
#include "AlloyColours.h"
#include "CounterweightKit.h"
#include "MidiFiles.h"
#include "ProductionNotes.h"
#include "VectorSynth.h"
#include <array>
#include <cmath>

namespace studio
{
namespace
{
using namespace juce;
using factorySound::patch;
constexpr double bpm = 130., secondsPerBeat = 60. / bpm, rate = 48000.;
constexpr auto mediaFolder = "Sources/Audio/Meter kit";
struct Sample { const char* name; double length; };
constexpr Sample kick{"Pneumatic", .43}, palmA{"Palm A", .44}, palmB{"Palm B", .44},
    closedA{"Pedal A", .12}, closedB{"Pedal B", .12}, openHat{"Washer B", .42},
    slate{"Slate knock", .24}, chain{"Gate chain", .38}, hiss{"Valve hiss", .64};

struct Profile
{
    Sample sample;
    std::array<double, 3> modes;
    double ring, high, fall, flutter, volume;
    uint32_t seed;
};
constexpr Profile profiles[]{
    {slate, {433., 1181., 2351.}, .047, .42, .028, 0., .76, 0x41c3225bu},
    {chain, {1069., 1510., 2717.}, .031, .49, .068, 39., .71, 0x73df01b9u},
    {hiss, {630., 885., 1779.}, .095, .45, .11, 15., .63, 0x179b6aa3u}};

Result printPercussion(const File& dir, const Profile& voice)
{
    AudioBuffer<float> block(2, roundToInt(voice.sample.length * rate));
    constexpr auto tau = MathConstants<double>::twoPi;
    auto state = voice.seed;
    auto noise = [&] {
        state ^= state << 13;
        state ^= state >> 17;
        state ^= state << 5;
        return state / 2147483648. - 1.;
    };
    std::array<double, 2> bass{}, top{};
    for (int i = 0; i < block.getNumSamples(); ++i)
    {
        const auto t = i / rate;
        const double common = noise();
        for (int channel = 0; channel < 2; ++channel)
        {
            const auto index = size_t(channel);
            const double raw = common * .8 + noise() * .2;
            bass[index] += (.072 + .007 * index) * (raw - bass[index]);
            top[index] += voice.high * (raw - top[index]);
            const auto pulse = voice.flutter == 0. ? 1. :
                .38 + .62 * std::pow(.5 + .5 * std::cos(tau * voice.flutter * t + .19 * index), 2.);
            double body = 0.;
            for (size_t m = 0; m < voice.modes.size(); ++m)
                body += std::sin(tau * (voice.modes[m] + (2. * m + 1.) * index) * t) *
                        std::exp(-t * (1. + .64 * m) / voice.ring) / (1. + 1.9 * m);
            const auto rise = voice.sample.length > .5 ? std::min(1., t / .038) : std::min(1., t / .0009);
            const auto fade = jmin(1., (block.getNumSamples() - i) / 192.);
            const auto grit = (top[index] - bass[index]) * std::exp(-t / voice.fall) * pulse;
            const auto resonances = voice.sample.length > .5 ? .12 : .60;
            block.setSample(channel, i, float(rise * fade * std::tanh(resonances * body + .72 * grit)));
        }
    }
    block.applyGain(float(voice.volume / block.getMagnitude(0, block.getNumSamples())));
    auto stream = std::unique_ptr<OutputStream>(
        dir.getChildFile(String(voice.sample.name) + ".wav").createOutputStream());
    auto writer = WavAudioFormat().createWriterFor(stream, AudioFormatWriterOptions().withSampleRate(rate)
        .withNumChannels(2).withBitsPerSample(24));
    return writer && writer->writeFromAudioSampleBuffer(block, 0, block.getNumSamples()) && writer->flush()
        ? Result::ok() : Result::fail("Could not write " + String(voice.sample.name));
}

Track strip(const char* type, const char* label, uint32_t colour, float gain, float pan = 0.f)
{
    auto result = makeTrack(type, label, 0);
    result.colour = Colour(colour);
    result.gain = gain;
    result.pan = pan;
    return result;
}

void hit(Track& track, Sample sample, double beat, float gain, double fraction = 1.)
{
    Clip clip;
    const auto seconds = sample.length * fraction;
    clip.name = sample.name;
    clip.file = String(mediaFolder) + "/" + sample.name + ".wav";
    clip.beat = beat;
    clip.length = seconds / secondsPerBeat;
    clip.gain.trimDb = gain;
    clip.gain.fadeOut.start = seconds - .007;
    clip.gain.fadeOut.end = seconds;
    track.clips.push_back(std::move(clip));
}

void instrument(Track& t, PluginSlot slot)
{
    t.instrument = slot.identifier;
    t.instrumentPlugin = std::move(slot);
}

bool nameOpeningMacro(PluginSlot& slot)
{
    auto p = createBuiltin("vector");
    auto* synth = dynamic_cast<VectorSynth*>(p.get());
    MemoryBlock state;
    if (!synth || !state.fromBase64Encoding(slot.state) || state.isEmpty())
        return false;
    synth->setStateInformation(state.getData(), int(state.getSize()));
    synth->setMacroName(0, "Open the valve");
    synth->getStateInformation(state);
    slot.state = state.toBase64Encoding();
    return true;
}

struct Section { const char* name; int first, end; uint32_t colour; };
constexpr Section sections[]{
    {"Dry entry", 0, 8, 0xff879893}, {"Meter pulse", 8, 24, 0xff8fa68b},
    {"Pressure recess", 24, 32, 0xffa194ae}, {"Open valve", 32, 48, 0xffc69575},
    {"Second circuit", 48, 64, 0xff85a7b3}, {"Out through the wall", 64, 72, 0xff89949c}};

Clip phrase(const Section& section)
{
    Clip clip;
    clip.name = section.name;
    clip.beat = section.first * 4.;
    clip.length = (section.end - section.first) * 4.;
    return clip;
}

struct Step { double at, length; int shift; float velocity; bool edge; };
constexpr Step opening[]{{.267,.163,0,.58f,false}, {.527,.319,0,.86f,true}, {1.556,.266,0,.90f,true},
    {2.564,.285,0,.82f,true}, {3.264,.163,0,.58f,false}, {3.53,.237,-2,.73f,true}};
constexpr Step turning[]{{.509,.292,0,.88f,true}, {.805,.122,0,.63f,false}, {1.344,.145,0,.62f,false},
    {1.591,.245,0,.86f,true}, {2.522,.28,0,.91f,true}, {3.244,.161,3,.74f,true}, {3.764,.135,7,.67f,false}};
constexpr Step spare[]{{.513,.27,0,.90f,true}, {1.57,.165,0,.69f,false}, {2.531,.309,0,.91f,true}};

template<size_t N>
void bassPhrase(Clip& bottom, Clip& valve, const Step (&steps)[N], double start, double limit,
                int root, bool extended)
{
    for (const auto& note : steps)
    {
        if (note.at >= limit)
            break;
        const int pitch = root + note.shift;
        const auto duration = std::min(note.length, limit - note.at);
        bottom.notes.push_back({pitch, start + note.at, duration, note.velocity});
        if (note.edge && (note.shift == 0 || extended))
            valve.notes.push_back({pitch + 12, start + note.at + .006, duration * (extended ? 1.19 : .86),
                                   note.velocity * .95f});
    }
}

void chord(Clip& track, double beat, const std::array<int, 4>& pitches, double length, float velocity)
{
    constexpr std::array<int, 4> order{0, 2, 1, 3};
    for (size_t n = 0; n < pitches.size(); ++n)
        track.notes.push_back({pitches[size_t(order[n])], beat + n * .014, length * (1. - n * .065),
                               velocity - float(n) * .047f});
}

PluginSlot echo(bool right)
{
    return patch("echo", "Dotted bounce", {{"timeMs", 230.77f}, {"sync", 1}, {"division", 4}, {"pingPong", 1},
        {"dualClock", 0}, {"firstSide", right ? 1.f : 0.f}, {"swing", 66}, {"feedback", 39}, {"lowCut", 322},
        {"highCut", 3920}, {"ducking", 4.8f}, {"duckRelease", 184}, {"width", 100}, {"mix", 100}});
}

void throwAt(std::vector<Point>& lane, double beat, float level, double span)
{
    lane.insert(lane.end(), {{beat - .052, 0.f}, {beat - .007, level}, {beat + span, level},
        {beat + span + .063, 0.f}});
}
}

Result makeMeterRoom(const File& folder, Session& output)
{
    if (folder.exists() && (!folder.isDirectory() || folder.getNumberOfChildFiles(File::findFilesAndDirectories)))
        return Result::fail("Choose an empty folder for Meter Room.");
    if (auto r = createLayout(folder); r.failed())
        return r;
    const auto media = folder.getChildFile(mediaFolder);
    if (auto r = counterweight::printKit(media); r.failed())
        return r;
    for (const auto& profile : profiles)
        if (auto r = printPercussion(media, profile); r.failed())
            return r;

    Session song;
    song.name = "Meter Room";
    song.folder = folder;
    song.bpm = bpm;
    song.bars = 72;
    song.songEnd = 288.;
    song.loopStart = 128.;
    song.loopEnd = 160.;
    song.exportTailSeconds = 2.7;
    song.master = .95f;

    auto heel = strip("audio", "Heel", 0xffbb8a7a, .85f);
    auto palms = strip("audio", "Palm pair", 0xffaf8b80, .49f);
    auto hats = strip("audio", "Shutter hats", 0xff8aa9a7, .53f, -.09f);
    auto knocks = strip("audio", "Slate knocks", 0xffa48ba7, .66f, .04f);
    auto air = strip("audio", "Valve breath", 0xff8b9cba, .33f, -.14f);
    auto bottom = strip("midi", "G floor", 0xff88a390, 1.47f);
    auto valve = strip("midi", "Valve saw", 0xffd29f70, 1.25f);
    auto keys = strip("midi", "Meter chords", 0xffa795c4, 1.02f, .06f);
    auto overtone = strip("midi", "Overtone", 0xffa0b0bd, .71f);
    auto drum = strip("group", "Dry pressure", 0xffae807b, .94f);
    auto bass = strip("group", "Low pressure", 0xff809e88, 1.01f);
    auto a = strip("return", "Leftward throw", 0xff739eae, .81f);
    auto b = strip("return", "Rightward throw", 0xffa485b2, .81f);
    auto plate = strip("return", "Wall reflections", 0xff8594b7, .94f);

    instrument(bottom, patch("vector", "Bass / Velvet Current", {{"oscAShape", 3}, {"oscATune", 0},
        {"oscAUnison", 1}, {"oscALevel", 100}, {"oscBLevel", 0}, {"layerBLevel", 0}, {"cutoff", 156},
        {"resonance", 0}, {"envAmount", 0}, {"ampAttack", 10}, {"ampDecay", 121}, {"ampSustain", 86},
        {"ampRelease", 72}, {"lfoPitch", 0}, {"lfoFilter", 0}, {"delayMix", 0}, {"output", -4.6f}}));
    instrument(valve, patch("vector", "Motion / Accent Wings", {{"voiceMode", 1}, {"cutoff", 241},
        {"resonance", 22}, {"envAmount", 17}, {"filterAttack", 3.8f}, {"filterDecay", 128}, {"filterSustain", 21},
        {"ampAttack", 8.5f}, {"ampSustain", 59}, {"ampRelease", 145}, {"stackMix", 63}, {"stackDrive", 6.7f},
        {"stackSub", 0}, {"stackDetune", 11}, {"stackWidth", 14}, {"stackHarmonyDepth", 7}, {"rippleWheelDepth", 0},
        {"layerBLevel", 9}, {"layerBCutoff", 432}, {"layerBResonance", 22}, {"layerBEnvAmount", 5.2f},
        {"layerBFilterSlope", 1}, {"layerBFilterKeyTrack", 58}, {"layerBPitchDrift", 6.3f},
        {"oscCShape", 0}, {"oscCTune", 12}, {"oscCUnison", 7}, {"oscCWidth", 92}, {"oscCDetune", 16},
        {"oscCLevel", 86}, {"oscDShape", 2}, {"oscDTune", 0}, {"oscDLevel", 21}, {"layerBNoise", 4},
        {"layerBNoiseColour", 36}, {"layerBAmpAttack", 15}, {"layerBAmpSustain", 72}, {"layerBAmpRelease", 194},
        {"macro1Curve", 35}, {"voiceLfoSync", 8}, {"voiceLfoAnchor", 1}, {"voiceLfoPhase", 50},
        {"route1MacroSource", 1}, {"route1Target", 0}, {"route1Depth", 44},
        {"route2MacroSource", 1}, {"route2Target", 7}, {"route2Depth", 69},
        {"route3MacroSource", 1}, {"route3Target", 10}, {"route3Depth", 97},
        {"route4Source", 13}, {"route4Target", 7}, {"route4Depth", 12},
        {"route5Source", 13}, {"route5Target", 10}, {"route5Depth", 14},
        {"lfoPitch", 0}, {"lfoFilter", 0}, {"delayMix", 0}, {"output", -6.8f}}));
    if (!nameOpeningMacro(valve.instrumentPlugin))
        return Result::fail("Could not prepare the Valve saw patch.");
    instrument(keys, patch("vector", "Stack / Slow Bloom", {{"oscAShape", 0}, {"oscBShape", 2},
        {"oscBTune", 0}, {"oscBLevel", 23}, {"stackSub", 0}, {"stackDrive", 4.2f}, {"stackMix", 47},
        {"stackDetune", 9}, {"stackWidth", 33}, {"stackPM", 5}, {"cutoff", 492}, {"resonance", 28},
        {"envAmount", 19}, {"filterAttack", 9}, {"filterDecay", 122}, {"filterSustain", 14},
        {"ampAttack", 18}, {"ampDecay", 182}, {"ampSustain", 24}, {"ampRelease", 240},
        {"layerAPitchDrift", 4.3f}, {"layerAFilterKeyTrack", 33}, {"layerANoise", 4.2f},
        {"layerANoiseColour", 26}, {"lfoFilter", 1.7f}, {"lfoPitch", 0}, {"delayMix", 0}, {"output", -8.3f}}));
    instrument(overtone, patch("vector", "Bass / Velvet Current", {{"oscAShape", 2}, {"oscATune", 0},
        {"oscALevel", 53}, {"oscAUnison", 3}, {"oscADetune", 8}, {"oscAWidth", 59}, {"oscBLevel", 0},
        {"layerBLevel", 0}, {"filterMode", 1}, {"cutoff", 667}, {"resonance", 38}, {"envAmount", 11},
        {"layerANoise", 17}, {"layerANoiseColour", 27}, {"layerAPitchDrift", 5.8f}, {"ampAttack", 284},
        {"ampDecay", 473}, {"ampSustain", 46}, {"ampRelease", 480}, {"lfoPitch", 0}, {"lfoFilter", 2.4f},
        {"delayMix", 0}, {"output", -12.f}}));

    heel.inserts = {patch("transient", "Tight Kick", {{"attack", 2}, {"body", -5.3f}, {"mix", 68}})};
    knocks.inserts = {patch("crusher", "Dusty percussion", {{"bits", 12}, {"rate", 12200}, {"drive", 1.5f},
        {"tone", 6100}, {"mix", 12}, {"smooth", 33}})};
    air.inserts = {patch("flanger", "Quarter relay", {{"depth", 1.3f}, {"feedback", 16}, {"mix", 24},
        {"stereoPhase", -99}, {"stereoAlternate", 0}, {"spread", 0}})};
    keys.inserts = {patch("chorus", "Half-note sway", {{"depth", 2.7f}, {"stereoPhase", 112},
        {"stereoAlternate", 0}, {"spread", 0}, {"lowCut", 300}, {"tone", 6600}, {"mix", 28}})};
    drum.inserts = {patch("compressor", "", {{"threshold", -15}, {"ratio", 1.48f}, {"attack", 22},
        {"release", 112}, {"detectorMode", 1}, {"mix", 51}}), alloyColours::roundedDrums()};
    bass.inserts = {patch("pulse-duck", "Kick Room", {{"depth", 4.8f}, {"attack", 1.7f}, {"hold", 9},
        {"recovery", 157}, {"shape", 30}, {"threshold", -27}}), alloyColours::valveRail()};
    bass.inserts[0].sidechainTrackId = heel.id;
    a.inserts = {echo(false)};
    b.inserts = {echo(true)};
    plate.inserts = {patch("reverb", "Vocal plate", {{"predelay", 77}, {"preDelaySync", 4}, {"decay", 1.63f},
        {"size", 37}, {"diffusion", 87}, {"bass", .64f}, {"air", .69f}, {"lowCross", 380}, {"highCross", 6700},
        {"motion", 14}, {"balance", 77}, {"width", 113}, {"mix", 100}, {"ducking", 7}, {"duckRelease", 187}})};
    song.masterInserts = {patch("compressor", "", {{"threshold", -14}, {"ratio", 1.36f}, {"attack", 31},
        {"release", 105}, {"detectorMode", 1}, {"mix", 32}})};
    song.masterPostFx = {patch("limiter", "", {{"drive", 3.4f}, {"truePeak", 1}, {"ceiling", -1}, {"release", 104}})};
    for (const auto* t : {&bottom, &valve, &keys, &overtone})
        if (t->instrumentPlugin.state.isEmpty())
            return Result::fail("Could not prepare the instrument on " + t->name);
    for (const auto* t : {&heel, &knocks, &air, &keys, &drum, &bass, &a, &b, &plate})
        for (const auto& fx : t->inserts)
            if (fx.state.isEmpty())
                return Result::fail("Could not prepare the effect on " + t->name);
    if (song.masterInserts[0].state.isEmpty() || song.masterPostFx[0].state.isEmpty())
        return Result::fail("Could not prepare the Meter Room master.");

    for (auto* t : {&heel, &palms, &hats, &knocks, &air})
        t->outputId = drum.id;
    bottom.outputId = valve.outputId = bass.id;
    palms.sends.push_back({plate.id, .105f});
    keys.sends.push_back({plate.id, .36f});
    overtone.sends.push_back({plate.id, .51f});
    air.sends.push_back({plate.id, .26f});
    std::vector<Point> leftThrows{{0., 0.f}}, rightThrows{{0., 0.f}};
    hats.panAutomation = {{0, .455f}, {128, .455f}};

    for (size_t s = 0; s < std::size(sections); ++s)
    {
        const auto& section = sections[s];
        song.sections.push_back({Uuid().toString(), section.name, section.first * 4., Colour(section.colour)});
        auto subPart = phrase(section), sawPart = phrase(section), keysPart = phrase(section), airPart = phrase(section);
        for (int bar = section.first; bar < section.end; ++bar)
        {
            const auto beat = 4. * bar, local = 4. * (bar - section.first);
            const bool last = bar == section.end - 1, recess = s == 2, drop = s == 3 || s == 4, exit = s == 5;
            const bool skipBottom = (recess && bar < 28) || bar < 3 || bar >= 68;
            if (!recess || bar >= 29)
                for (int q = 0; q < (last || bar == 30 ? 3 : 4); ++q)
                    hit(heel, kick, beat + q, q ? -.32f : 0.f, .64);

            if (bar >= 4 && bar < 69 && (!recess || bar % 2 == 1))
            {
                hit(palms, bar % 2 ? palmA : palmB, beat + 1.013, -3.2f, .58);
                if (!last)
                    hit(palms, bar % 2 ? palmB : palmA, beat + 3.021, -1.9f, .67);
                if (drop && bar % 4 == 2)
                    hit(palms, palmA, beat + 3.754, -17.f, .34);
            }
            constexpr std::array<double, 8> ticks{.283, .518, .798, 1.308, 1.773, 2.553, 3.277, 3.794};
            for (size_t n = 0; n < ticks.size(); ++n)
            {
                if ((bar < 4 && n % 2 == 1) || (recess && bar < 28 && n != 2 && n != 7) ||
                    (last && n > 5) || (exit && n > 4) || (bar % 4 == 1 && n == 3))
                    continue;
                const auto accent = ((n % 4 == 2) || n == 7) ? -6.2f : -12.8f;
                hit(hats, (bar + n) % 2 ? closedA : closedB, beat + ticks[n] + .0024 * ((bar + n) % 3),
                    accent - .38f * (bar % 3), .91);
            }
            if (drop && !last)
            {
                hit(hats, openHat, beat + (bar % 2 == 0 ? 1.575 : 3.582), -11.f, .61);
                hats.panAutomation.push_back({beat + .62, bar % 2 == 0 ? .41f : .58f, Interpolation::bezier, .21f, .74f});
                hats.panAutomation.push_back({beat + 3.04, bar % 2 == 0 ? .60f : .42f, Interpolation::bezier, .24f, .77f});
            }
            if (bar > 1 && !exit)
            {
                const auto response = beat + (bar % 2 == 0 ? .798 : 1.817);
                hit(knocks, slate, response, -4.7f, .78);
                if (s == 1 || drop)
                    hit(knocks, chain, beat + 2.832, -9.3f, .59);
                if ((bar >= 15 && bar % 2 == 1) || drop || recess)
                {
                    const auto accent = beat + (last ? 2.43 : 3.259);
                    hit(knocks, bar % 2 == 0 ? slate : chain, accent, drop ? -3.5f : -6.5f, .68);
                    const float amount = last ? .71f : bar % 4 >= 2 ? .48f : .61f;
                    throwAt(bar % 2 == 0 ? leftThrows : rightThrows, accent, amount, .27);
                }
            }
            if (bar == 7 || bar == 23 || recess || (drop && bar % 4 == 3))
                hit(air, hiss, beat + (last ? 2.653 : .979), recess ? -5.f : -11.3f, last ? .76 : 1.);

            if (!skipBottom)
            {
                const auto stop = last ? 2.97 : 4.;
                const int root = drop && bar % 16 == 14 ? 29 : bar % 16 == 7 ? 34 : 31;
                if (last || s == 0 || s == 2 || exit || bar % 8 == 4)
                    bassPhrase(subPart, sawPart, spare, local, stop, root, false);
                else if (bar % 2 == 0)
                    bassPhrase(subPart, sawPart, opening, local, stop, root, drop);
                else
                    bassPhrase(subPart, sawPart, turning, local, stop, root, drop);
            }
            if (bar >= 12 && bar < 66)
            {
                if (bar % 4 == 0 && bar >= 24)
                    chord(keysPart, local + .819, {55, 58, 62, 69}, recess ? .84 : .46, .67f);
                if (bar % 4 == 2)
                    chord(keysPart, local + 2.33, {53, 57, 60, 67}, drop ? .53 : .37, .63f);
                if (drop && bar % 8 == 7 && !last)
                    chord(keysPart, local + 3.184, {53, 58, 65, 72}, .47, .59f);
            }
            if ((recess && bar % 2 == 0) || (drop && bar % 8 == 5))
            {
                airPart.notes.push_back({bar % 4 == 0 ? 67 : 62, local + .54, 2.3, .63f});
                if (bar % 4 == 2)
                    airPart.notes.push_back({69, local + .635, 1.62, .44f});
            }
        }
        for (auto [track, part] : {std::pair{&bottom, &subPart}, std::pair{&valve, &sawPart},
                                  std::pair{&keys, &keysPart}, std::pair{&overtone, &airPart}})
            if (!part->notes.empty())
                track->clips.push_back(std::move(*part));
    }
    hats.panAutomation.push_back({256, .455f});
    // The two clocks keep their original tails while adjacent bars choose opposing first speakers.
    knocks.sends.push_back({a.id, 0.f, false, true, std::move(leftThrows)});
    knocks.sends.push_back({b.id, 0.f, false, true, std::move(rightThrows)});
    if (!factorySound::lane(valve, valve.instrumentPlugin, "macro1", {
            {0, 0}, {35, 0}, {63, 29}, {80, 39}, {95.3, 8}, {96, 0}, {127.99, 0}, {128, 16},
            {136, 41, Interpolation::bezier, .18f, .62f}, {148, 76}, {154, 91}, {159.78, 12},
            {172, 39}, {187, 64}, {192, 13}, {206, 72}, {219, 83}, {223.72, 10}, {232, 34},
            {244, 61}, {253, 46}, {256, 8}, {267, 0}, {288, 0}}) ||
        !factorySound::lane(knocks, knocks.inserts[0], "mix", {{0, 12}, {96, 17}, {111, 23},
            {127.99, 21}, {128, 12}, {182, 15}, {221, 21}, {224, 12}, {288, 12}}))
        return Result::fail("Could not prepare the Meter Room automation.");

    song.tracks = {std::move(heel), std::move(palms), std::move(hats), std::move(knocks), std::move(air),
        std::move(bottom), std::move(valve), std::move(keys), std::move(overtone), std::move(drum),
        std::move(bass), std::move(a), std::move(b), std::move(plate)};
    const auto midi = folder.getChildFile("Sources/MIDI");
    if (auto r = exportMidiArrangement(song, midi.getChildFile("Meter Room - score.mid")); r.failed())
        return r;
    for (int track : {5, 6, 7, 8})
        if (auto r = exportMidi(song, track, midi.getChildFile(song.tracks[size_t(track)].name + ".mid")); r.failed())
            return r;
    if (auto r = productionNotes::publish(song,
        "A 72-bar dub tech-house arrangement at 130 BPM with a centered G floor, hand-timed slate, and two groups of echoes that start on opposite speakers.", {
        {"Quarter-note floor", "The kick and the G floor stay centered. The offbeat push comes from short bass notes and the little gap before the open hat.",
         9, 16, {"Heel", "G floor", "Shutter hats", "Low pressure"}, "Low pressure", 0, "recovery"},
        {"Tarnish the slate", "A little Grain Crusher sits in parallel with the original percussion. The wet tone is rolled off so the rim stays physical in the top end.",
         17, 24, {"Slate knocks", "Palm pair", "Dry pressure"}, "Slate knocks", 0, "mix"},
        {"Echoes across the recess", "On alternating bars the slate hands off to a different return. Both use swung ping-pong, and the right return starts with its short interval on the right.",
         25, 32, {"Slate knocks", "Leftward throw", "Rightward throw", "Overtone"}, "Rightward throw", 0, "firstSide"},
        {"Open the valve", "Follow the macro as the short mid-bass turns into a raspy moving saw. The wider layer has pitch drift. The separate G floor holds the pitch and center.",
         33, 40, {"G floor", "Valve saw", "Heel", "Low pressure"}, "Valve saw", -1, "macro1"},
        {"Farther from the wall", "The triplet pre-delay opens a gap after each pitched chord and the little breath. The chorus and flanger give each side a different sweep.",
         49, 56, {"Meter chords", "Valve breath", "Wall reflections"}, "Wall reflections", 0, "preDelaySync"},
        {"Print the exit", "The hats and chords thin out. The stereo returns keep ringing after the last drum, with the master limiter catching the highest transients.",
         57, 72, {"Shutter hats", "Meter chords", "Wall reflections"}, "Meter chords", 0, "stereoPhase"}
        }); r.failed())
        return r;
    if (auto r = saveSession(song); r.failed())
        return r;
    output = std::move(song);
    return Result::ok();
}
}
