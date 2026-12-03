#include "EmptyLift.h"
#include "AlloyColours.h"
#include "CounterweightKit.h"
#include "DuckedPlate.h"
#include "GrooveEcho.h"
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
constexpr double tempo = 132., beatSeconds = 60. / tempo, rate = 48000.;
constexpr auto folder = "Sources/Audio/Lift kit";

struct Sample { const char* name; double seconds; };
constexpr Sample kickSound{"Pneumatic", .43}, palmA{"Palm A", .44}, palmB{"Palm B", .44},
    capA{"Pedal A", .12}, capB{"Pedal B", .12}, capLong{"Washer A", .42},
    strike{"Lever strike", .171}, brush{"Cable brush", .278};

Result writeCustom(const File& file, Sample source, bool brushed)
{
    AudioBuffer<float> sound(2, roundToInt(source.seconds * rate));
    constexpr auto tau = MathConstants<double>::twoPi;
    uint32_t state = brushed ? 0xd1fa5ec7u : 0xb1fa047bu;
    auto noise = [&] {
        state ^= state << 13;
        state ^= state >> 17;
        state ^= state << 5;
        return double(state) / 2147483648. - 1.;
    };
    std::array<double, 2> low{}, top{};
    for (int i = 0; i < sound.getNumSamples(); ++i)
    {
        const auto t = i / rate;
        const auto common = noise();
        for (int c = 0; c < 2; ++c)
        {
            const auto in = .82 * common + .18 * noise();
            low[size_t(c)] += .088 * (in - low[size_t(c)]);
            top[size_t(c)] += .57 * (in - top[size_t(c)]);
            const auto band = top[size_t(c)] - low[size_t(c)];
            const auto swell = std::exp(-std::pow((t - .028 - .002 * c) / .019, 2.)) +
                               .61 * std::exp(-std::pow((t - .059) / .029, 2.));
            const auto ring = std::sin(tau * (514. + 5. * c) * t) * std::exp(-t / .019) +
                              .52 * std::sin(tau * (1362. - 9. * c) * t) * std::exp(-t / .011) +
                              .24 * std::sin(tau * 2411. * t) * std::exp(-t / .008);
            const auto value = brushed ? swell * (.83 * band + .21 * low[size_t(c)]) + .09 * ring
                                       : .73 * ring + .34 * band * std::exp(-t / .0085);
            const auto fade = std::min(1., i / 25.) * std::min(1., (sound.getNumSamples() - i) / 201.);
            sound.setSample(c, i, float(value * fade));
        }
    }
    sound.applyGain(.77f / sound.getMagnitude(0, sound.getNumSamples()));
    std::unique_ptr<OutputStream> stream = file.createOutputStream();
    auto writer = WavAudioFormat().createWriterFor(stream, AudioFormatWriterOptions().withSampleRate(rate)
        .withNumChannels(2).withBitsPerSample(24));
    return writer && writer->writeFromAudioSampleBuffer(sound, 0, sound.getNumSamples()) && writer->flush()
        ? Result::ok() : Result::fail("Could not collect " + file.getFileName());
}

Track lane(const char* type, const char* name, uint32_t ink, float gain, float pan = 0.)
{
    auto track = makeTrack(type, name, 0);
    track.colour = Colour(ink);
    track.gain = gain;
    track.pan = pan;
    return track;
}

void hit(Track& track, Sample source, double at, float trim, double fraction = 1.)
{
    const auto seconds = source.seconds * fraction;
    Clip clip;
    clip.name = source.name;
    clip.file = String(folder) + "/" + source.name + ".wav";
    clip.beat = at;
    clip.length = seconds / beatSeconds;
    clip.gain.trimDb = trim;
    clip.gain.fadeOut.start = seconds - .007;
    clip.gain.fadeOut.end = seconds;
    track.clips.push_back(std::move(clip));
}

void voice(Track& target, PluginSlot slot)
{
    target.instrument = slot.identifier;
    target.instrumentPlugin = std::move(slot);
}

bool nameMacro(PluginSlot& slot)
{
    auto p = createBuiltin("vector");
    auto* vector = dynamic_cast<VectorSynth*>(p.get());
    MemoryBlock data;
    if (!vector || !data.fromBase64Encoding(slot.state) || data.isEmpty()) return false;
    vector->setStateInformation(data.getData(), int(data.getSize()));
    vector->setMacroName(0, "Unfold");
    vector->getStateInformation(data);
    slot.state = data.toBase64Encoding();
    return true;
}

struct Section { const char* name; int from, to; uint32_t colour; };
constexpr Section form[]{
    {"Floor", 0, 8, 0xff9ba5ad}, {"Transit", 8, 24, 0xff8d9c9c}, {"Outage", 24, 32, 0xff9791aa},
    {"Lift", 32, 56, 0xffb5977d}, {"Below", 56, 72, 0xff82a494}, {"Exit", 72, 80, 0xff8895a4}
};

Clip phrase(const Section& section)
{
    Clip result;
    result.name = section.name;
    result.beat = section.from * 4.;
    result.length = (section.to - section.from) * 4.;
    return result;
}

struct BassNote { double beat, length; int shift; float velocity; };
constexpr BassNote rollA[]{{.519,.29,0,.87f}, {1.275,.17,0,.62f}, {1.64,.217,0,.82f},
    {2.491,.31,0,.91f}, {3.264,.13,0,.66f}, {3.523,.24,-2,.75f}};
constexpr BassNote rollB[]{{.479,.245,0,.85f}, {.813,.149,0,.64f}, {1.535,.29,0,.87f},
    {2.345,.239,0,.83f}, {2.778,.155,3,.61f}, {3.551,.26,0,.80f}};
constexpr BassNote spare[]{{.517,.29,0,.91f}, {1.549,.239,0,.73f}, {2.542,.303,0,.82f}};

template<size_t N>
void bassLine(Clip& body, Clip& edge, const BassNote (&notes)[N], double at, double limit, bool extra)
{
    for (const auto& note : notes)
    {
        if (note.beat >= limit) break;
        const auto key = 26 + note.shift;
        const auto length = std::min(note.length, limit - note.beat);
        body.notes.push_back({key, at + note.beat, length, note.velocity});
        if (extra || note.velocity > .72f)
            edge.notes.push_back({key + 12, at + note.beat + .004, length * .85, note.velocity});
    }
}

void chord(Clip& part, double start, std::array<int, 3> keys, double length, float velocity)
{
    for (size_t i = 0; i < keys.size(); ++i)
        part.notes.push_back({keys[i], start + i * .011, length * (1. - i * .057), velocity - float(i) * .044f});
}
}

Result makeEmptyLift(const File& destination, Session& output)
{
    if (destination.exists() && (!destination.isDirectory() || destination.getNumberOfChildFiles(File::findFilesAndDirectories)))
        return Result::fail("Choose an empty folder for Empty Lift.");
    if (auto r = createLayout(destination); r.failed()) return r;
    const auto kit = destination.getChildFile(folder);
    if (auto r = counterweight::printKit(kit); r.failed()) return r;
    for (const auto sample : {strike, brush})
        if (auto r = writeCustom(kit.getChildFile(String(sample.name) + ".wav"), sample, sample.seconds > .2); r.failed()) return r;

    Session song;
    song.name = "Empty Lift";
    song.folder = destination;
    song.bpm = tempo;
    song.bars = 80;
    song.songEnd = 320.;
    song.loopStart = 128.;
    song.loopEnd = 160.;
    song.exportTailSeconds = 2.35;
    song.master = .96f;

    auto kick = lane("audio", "Heel", 0xffc99181, .81f);
    auto clap = lane("audio", "Dry palms", 0xffbca398, .50f);
    auto hats = lane("audio", "Ceiling metal", 0xff9bb0b6, .51f, -.12f);
    auto levers = lane("audio", "Levers", 0xffa1a786, .60f, .12f);
    auto brushTrack = lane("audio", "Cable brushes", 0xffa496ad, .58f, -.21f);
    auto sub = lane("midi", "D floor", 0xff8eaf9a, 1.52f);
    auto saw = lane("midi", "Relay bass", 0xff87b1a5, 1.25f);
    auto stabs = lane("midi", "Lacquer stabs", 0xffb9a285, .88f);
    auto air = lane("midi", "Pressure air", 0xff95a1b3, 1.21f);
    auto drumBus = lane("group", "Ceiling bus", 0xffbc9a91, .98f);
    auto bassBus = lane("group", "Lift rail", 0xff88a092, 1.11f);
    auto delay = lane("return", "Lever echoes", 0xff7e9db1, 1.06f);
    auto room = lane("return", "Concrete landing", 0xff9b92ad, 1.19f);

    voice(sub, patch("vector", "Bass / Velvet Current", {{"oscAShape", 3}, {"oscATune", 0}, {"oscAUnison", 1},
        {"oscALevel", 100}, {"oscBLevel", 0}, {"layerBLevel", 0}, {"cutoff", 137}, {"resonance", 0}, {"envAmount", 0},
        {"ampAttack", 7}, {"ampDecay", 151}, {"ampSustain", 87}, {"ampRelease", 85}, {"lfoPitch", 0},
        {"lfoFilter", 0}, {"delayMix", 0}, {"output", -4.3f}}));
    voice(saw, patch("vector", "Motion / Accent Wings", {{"voiceMode", 1}, {"cutoff", 213}, {"resonance", 24},
        {"envAmount", 15}, {"filterAttack", 7}, {"filterDecay", 176}, {"filterSustain", 19}, {"ampAttack", 5.9f},
        {"ampDecay", 183}, {"ampSustain", 61}, {"ampRelease", 112}, {"stackMix", 74}, {"stackDrive", 7.8f},
        {"stackWidth", 10}, {"stackDetune", 16}, {"stackSub", 1.6f}, {"stackHarmonyDepth", 10}, {"rippleWheelDepth", 0},
        {"layerBLevel", 6}, {"layerBCutoff", 415}, {"layerBResonance", 20}, {"layerBEnvAmount", 0}, {"layerBFilterSlope", 1},
        {"oscCShape", 0}, {"oscCTune", 12}, {"oscCUnison", 7}, {"oscCDetune", 22}, {"oscCWidth", 91}, {"oscCLevel", 81},
        {"oscDLevel", 0}, {"layerBNoise", 8}, {"layerBNoiseColour", 34}, {"layerBAmpAttack", 12}, {"layerBAmpSustain", 73},
        {"layerBAmpRelease", 130}, {"macro1Curve", 43}, {"voiceLfoSync", 8}, {"voiceLfoAnchor", 1}, {"voiceLfoPhase", 90},
        {"route1MacroSource", 1}, {"route1Target", 0}, {"route1Depth", 41}, {"route2MacroSource", 1}, {"route2Target", 7},
        {"route2Depth", 75}, {"route3MacroSource", 1}, {"route3Target", 10}, {"route3Depth", 95}, {"route4Source", 13},
        {"route4Target", 7}, {"route4Depth", 10}, {"route5Source", 13}, {"route5Target", 10}, {"route5Depth", 11},
        {"lfoFilter", 0}, {"lfoPitch", 0}, {"delayMix", 0}, {"output", -5.8f}}));
    if (!nameMacro(saw.instrumentPlugin)) return Result::fail("Could not name the Relay bass macro.");
    voice(stabs, patch("vector", "Stack / Slow Bloom", {{"oscAShape", 0}, {"oscBShape", 2}, {"oscBTune", 0},
        {"oscBLevel", 26}, {"stackSub", 0}, {"stackMix", 61}, {"stackPM", 11}, {"stackWidth", 44}, {"stackDetune", 12},
        {"stackDrive", 5.1f}, {"cutoff", 535}, {"resonance", 28}, {"envAmount", 12}, {"layerANoise", 5.7f},
        {"layerANoiseColour", 26}, {"ampAttack", 15}, {"ampDecay", 207}, {"ampSustain", 17}, {"ampRelease", 233},
        {"filterAttack", 11}, {"filterDecay", 156}, {"lfoPitch", 0}, {"lfoFilter", 1.1f}, {"delayMix", 0}, {"output", -8.4f}}));
    voice(air, patch("vector", "Bass / Velvet Current", {{"oscALevel", 0}, {"oscBLevel", 0}, {"layerBLevel", 0},
        {"layerANoise", 56}, {"layerANoiseColour", 33}, {"cutoff", 1034}, {"filterMode", 1}, {"resonance", 38},
        {"envAmount", 12}, {"filterAttack", 213}, {"filterDecay", 391}, {"ampAttack", 270}, {"ampDecay", 587},
        {"ampSustain", 40}, {"ampRelease", 316}, {"lfoPitch", 0}, {"lfoFilter", 2.27f}, {"delayMix", 0}, {"output", -1.7f}}));

    kick.inserts = {patch("transient", "Tight Kick", {{"attack", 1.9f}, {"body", -5.6f}, {"mix", 72}})};
    drumBus.inserts = {patch("compressor", "", {{"threshold", -15}, {"ratio", 1.44f}, {"attack", 24}, {"release", 109},
        {"detectorMode", 1}, {"mix", 52}}), alloyColours::roundedDrums()};
    bassBus.inserts = {patch("pulse-duck", "Kick Room", {{"depth", 5.2f}, {"attack", 1.3f}, {"hold", 12},
        {"recovery", 180}, {"shape", 14}, {"threshold", -27}}), alloyColours::valveRail()};
    bassBus.inserts[0].sidechainTrackId = kick.id;
    stabs.inserts = {patch("chorus", "Half-note sway", {{"depth", 3.4f}, {"lowCut", 308}, {"mix", 30},
        {"stereoAlternate", 0}, {"spread", 0}, {"stereoPhase", 90}, {"syncDivision", 8}, {"phaseLock", 1}})};
    delay.inserts = {grooveEcho::pocketSwing()};
    room.inserts = {duckedPlate::patch()};
    song.masterInserts = {patch("compressor", "", {{"threshold", -14}, {"ratio", 1.32f}, {"attack", 34}, {"release", 110}, {"mix", 31}})};
    song.masterPostFx = {patch("limiter", "", {{"drive", 4.1f}, {"truePeak", 1}, {"ceiling", -1}, {"release", 96}})};
    for (const auto* t : {&sub, &saw, &stabs, &air})
        if (t->instrumentPlugin.state.isEmpty()) return Result::fail("Could not prepare " + t->name);
    for (const auto* t : {&kick, &drumBus, &bassBus, &stabs, &delay, &room})
        for (const auto& fx : t->inserts)
            if (fx.state.isEmpty()) return Result::fail("Could not prepare " + t->name);
    if (song.masterInserts[0].state.isEmpty() || song.masterPostFx[0].state.isEmpty())
        return Result::fail("Could not prepare the Empty Lift master.");

    for (auto* t : {&kick, &clap, &hats, &levers, &brushTrack}) t->outputId = drumBus.id;
    sub.outputId = saw.outputId = bassBus.id;
    clap.sends.push_back({room.id, .12f});
    stabs.sends.push_back({room.id, .42f});
    air.sends.push_back({room.id, .60f});
    std::vector<Point> throws{{0., 0.f}};
    hats.panAutomation = {{0, .44f}, {128, .44f}};

    for (size_t section = 0; section < std::size(form); ++section)
    {
        const auto& row = form[section];
        song.sections.push_back({Uuid().toString(), row.name, row.from * 4., Colour(row.colour)});
        auto low = phrase(row), high = phrase(row), harmony = phrase(row), atmosphere = phrase(row);
        for (int bar = row.from; bar < row.to; ++bar)
        {
            const auto at = 4. * bar, here = 4. * (bar - row.from);
            const bool entry = bar < 4, fade = bar >= 76, gap = section == 2 && bar < 30;
            const bool groove = section == 3 || section == 4, last = bar == row.to - 1;
            if (!gap)
                for (int q = 0; q < (last ? 3 : 4); ++q)
                    hit(kick, kickSound, at + q, q == 0 ? 0.f : -.34f - .07f * (bar % 3), .68);
            if (!entry && (!gap || bar % 2))
            {
                hit(clap, bar % 2 ? palmA : palmB, at + 1.023, -2.4f, .60);
                if (!last) hit(clap, bar % 2 ? palmB : palmA, at + 3.007, -1.5f, .66);
                if (groove && bar % 8 == 5) hit(clap, palmB, at + 3.793, -15.4f, .32);
            }
            static constexpr double metal[]{.274, .512, .803, 1.288, 1.789, 2.271, 2.614, 3.284, 3.795};
            if (!gap || bar % 2 == 0)
                for (int i = 0; i < int(std::size(metal)); ++i)
                {
                    if ((entry && i % 2 == 0) || (fade && i > 4) || (last && i > 5) || (i == 1 && bar % 4 == 1)) continue;
                    const float accent = (i == 2 || i == 4 || i == 8) ? -5.8f : -10.9f;
                    hit(hats, (bar + i) % 2 ? capA : capB, at + metal[i] + .0019 * ((bar + i) % 4),
                        accent - .32f * (bar % 4), .84);
                }
            if (groove && !last)
            {
                if (bar % 2 == 0) hit(hats, capLong, at + 1.548, -8.2f, .52);
                if (bar % 4 != 2) hit(hats, capLong, at + 3.554, -9.6f, .60);
                hats.panAutomation.push_back({at + .51, bar % 2 ? .60f : .36f, Interpolation::bezier, .18f, .78f});
                hats.panAutomation.push_back({at + 2.92, bar % 2 ? .40f : .60f, Interpolation::bezier, .19f, .81f});
            }
            if (!fade && (!entry || bar % 2))
            {
                hit(levers, strike, at + (bar % 2 ? 1.785 : .788), -4.4f, .78);
                if (!last && bar % 4 >= 2) hit(levers, strike, at + 2.773, -8.1f, .63);
                if (!gap && bar % 2 == 1) hit(brushTrack, brush, at + 3.285, -5.2f, .75);
                if (groove && bar % 4 == 2) hit(brushTrack, brush, at + .807, -7.5f, .64);
            }
            if (last || (gap && bar % 2 == 0) || (groove && bar % 8 == 5))
            {
                const auto hitBeat = at + (last ? 2.814 : 3.294);
                hit(levers, strike, hitBeat, -4.6f);
                throws.insert(throws.end(), {{hitBeat - .04, 0.f}, {hitBeat - .006, .66f},
                    {hitBeat + .37, .66f}, {hitBeat + .52, 0.f}});
            }
            if (!entry && !gap && !fade)
            {
                const auto stop = last ? 2.87 : 4.;
                if (section == 0 || section == 2 || last || bar % 8 == 0) bassLine(low, high, spare, here, stop, false);
                else if (bar % 2) bassLine(low, high, rollB, here, stop, groove);
                else bassLine(low, high, rollA, here, stop, groove);
            }
            if ((groove || section == 2 || bar >= 17) && section < 5)
            {
                if (bar % 4 == 1) chord(harmony, here + 1.782, {50, 57, 65}, gap ? .83 : .39, .63f);
                if (bar % 4 == 3) chord(harmony, here + 2.28, {48, 57, 64}, gap ? .62 : .32, .54f);
                if (groove && bar % 8 == 6) chord(harmony, here + 3.315, {53, 57, 64}, .31, .51f);
            }
            if ((gap && bar % 2 == 0) || (groove && bar % 8 == 3))
                atmosphere.notes.push_back({57, here + .712, 2.08, .69f});
        }
        if (!low.notes.empty()) sub.clips.push_back(std::move(low));
        if (!high.notes.empty()) saw.clips.push_back(std::move(high));
        if (!harmony.notes.empty()) stabs.clips.push_back(std::move(harmony));
        if (!atmosphere.notes.empty()) air.clips.push_back(std::move(atmosphere));
    }
    hats.panAutomation.push_back({288, .44f});
    levers.sends.push_back({delay.id, 0.f, false, true, std::move(throws)});
    if (!factorySound::lane(saw, saw.instrumentPlugin, "macro1", {
        {0, 0}, {46, 0}, {74, 18}, {90, 32, Interpolation::bezier, .18f, .73f}, {96, 0}, {128, 0},
        {137, 24}, {148, 64, Interpolation::bezier, .26f, .80f}, {155, 88}, {159, 12}, {170, 0},
        {193, 33}, {210, 74}, {222, 85}, {224, 25}, {247, 50}, {261, 72}, {268, 18}, {287, 0}, {320, 0}}))
        return Result::fail("Could not bind the Relay bass performance.");
    song.tracks = {std::move(kick), std::move(clap), std::move(hats), std::move(levers), std::move(brushTrack),
        std::move(sub), std::move(saw), std::move(stabs), std::move(air), std::move(drumBus), std::move(bassBus),
        std::move(delay), std::move(room)};
    const auto midi = destination.getChildFile("Sources/MIDI");
    if (auto r = exportMidiArrangement(song, midi.getChildFile("Empty Lift - score.mid")); r.failed()) return r;
    for (int t : {5, 6, 7, 8})
        if (auto r = exportMidi(song, t, midi.getChildFile(song.tracks[size_t(t)].name + ".mid")); r.failed()) return r;
    if (auto r = productionNotes::publish(song,
        "An 80-bar minimal techno arrangement in D minor at 132 BPM. The weight sits in the centered floor while levers, brushed cable and a filtered saw trade the gaps.", {
        {"The floor", "The dry heel stays on the quarter note. The short metal hits move around it, and Rounded Alloy adds a little pressure to the drum bus.",
         5, 16, {"Heel", "Ceiling metal", "Ceiling bus"}, "Ceiling bus", 1, "voicing"},
        {"Keep the pressure low", "The kick keys Pulse Duck. The Valve curve colors the mid-bass on Lift rail, and Bass protect keeps the sub close to the dry path.",
         17, 24, {"Heel", "D floor", "Relay bass", "Lift rail"}, "Lift rail", 1, "voicing"},
        {"Outage", "The kick leaves for a few bars. Cable and levers answer a filtered breath, and the tempo-synced echo bounces across the gap.",
         25, 32, {"Pressure air", "Levers", "Lever echoes", "Concrete landing"}, "Lever echoes", 0, "swing"},
        {"Unfold the saw", "The Unfold macro brings in a wider second layer behind the narrow bass. Its steep filter keeps the saw dark at the start. The LFO follows the grid as the cutoff opens.",
         33, 40, {"D floor", "Relay bass", "Heel"}, "Relay bass", -1, "layerBFilterSlope"},
        {"Follow the metal", "Light hits on the right and left fill the space between the heel and the held low end. Use Show control to open the pan envelope on Ceiling metal.",
         41, 56, {"Ceiling metal", "Levers", "Lever echoes"}, "Ceiling metal", 0, "track:pan"},
        {"Below the landing", juce::String::fromUTF8(u8"The remaining chord is short and low. Offset the chorus’s right sweep to hear the shape move while the kick and bass stay centered."),
         57, 72, {"Lacquer stabs", "Concrete landing", "D floor"}, "Lacquer stabs", 0, "stereoPhase"}
        }); r.failed()) return r;
    if (auto r = saveSession(song); r.failed()) return r;
    output = std::move(song);
    return Result::ok();
}
}
