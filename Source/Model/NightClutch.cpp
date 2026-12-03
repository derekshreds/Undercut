#include "NightClutch.h"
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
constexpr double bpm = 127., beatSeconds = 60. / bpm, rate = 48000.;
constexpr auto kitPath = "Sources/Audio/Clutch kit";
struct Sample { const char* label; double seconds; };
constexpr Sample kick{"Pneumatic", .43}, palmA{"Palm A", .44}, palmB{"Palm B", .44}, fineA{"Pedal A", .12},
    fineB{"Pedal B", .12}, openHat{"Washer A", .42}, zip{"Copper zip", .33}, valve{"Hydraulic hiss", .56};

Result printTexture(const File& folder, Sample sample, bool airy)
{
    AudioBuffer<float> pcm(2, roundToInt(sample.seconds * rate));
    constexpr double tau = MathConstants<double>::twoPi;
    uint32_t seed = airy ? 0xa16312fdu : 0xcec9a1e7u;
    auto noise = [&] {
        seed ^= seed << 13;
        seed ^= seed >> 17;
        seed ^= seed << 5;
        return seed / 2147483648. - 1.;
    };
    std::array<double, 2> lo{}, hi{};
    for (int n = 0; n < pcm.getNumSamples(); ++n)
    {
        const auto t = n / rate;
        const auto common = noise();
        for (size_t ch = 0; ch < lo.size(); ++ch)
        {
            const auto input = .84 * common + .16 * noise();
            lo[ch] += (.085 + .0045 * ch) * (input - lo[ch]);
            hi[ch] += (.49 + .033 * ch) * (input - hi[ch]);
            const auto teeth = .68 * std::sin(tau * ((598. + 7. * ch) * t + 189. * t * t)) * std::exp(-t / .024) +
                .24 * std::sin(tau * ((1471. - 8. * ch) * t + 663. * t * t)) * std::exp(-t / .014);
            const auto pulse = .55 + .45 * std::pow(std::cos(tau * (29. + ch) * t), 2.);
            const auto air = (hi[ch] - lo[ch]) * std::exp(-t / (airy ? .133 : .026)) * pulse;
            const auto rise = std::min(1., t / (airy ? .033 : .0011));
            const auto end = std::min(1., (pcm.getNumSamples() - n) / 174.);
            pcm.setSample(int(ch), n, float(rise * end * std::tanh(air * .9 + teeth * (airy ? .13 : .63))));
        }
    }
    pcm.applyGain(.75f / pcm.getMagnitude(0, pcm.getNumSamples()));
    std::unique_ptr<OutputStream> out = folder.getChildFile(String(sample.label) + ".wav").createOutputStream();
    auto writer = WavAudioFormat().createWriterFor(out, AudioFormatWriterOptions().withSampleRate(rate)
        .withNumChannels(2).withBitsPerSample(24));
    return writer && writer->writeFromAudioSampleBuffer(pcm, 0, pcm.getNumSamples()) && writer->flush()
        ? Result::ok() : Result::fail("Could not write " + String(sample.label));
}

Track strip(const char* type, const char* name, uint32_t colour, float gain, float pan = 0.f)
{
    auto t = makeTrack(type, name, 0);
    t.colour = Colour(colour);
    t.gain = gain;
    t.pan = pan;
    return t;
}

void hit(Track& track, Sample sample, double at, float db, double fraction)
{
    Clip c;
    const auto time = sample.seconds * fraction;
    c.name = sample.label;
    c.file = String(kitPath) + "/" + sample.label + ".wav";
    c.beat = at;
    c.length = time / beatSeconds;
    c.gain.trimDb = db;
    c.gain.fadeOut = {time - .007, time, FadeLaw::smooth, false, {}};
    track.clips.push_back(std::move(c));
}

void voice(Track& track, PluginSlot slot)
{
    track.instrument = slot.identifier;
    track.instrumentPlugin = std::move(slot);
}

bool labelMacro(PluginSlot& slot)
{
    auto instance = createBuiltin("vector");
    auto* instrument = dynamic_cast<VectorSynth*>(instance.get());
    MemoryBlock data;
    if (!instrument || !data.fromBase64Encoding(slot.state) || data.isEmpty())
        return false;
    instrument->setStateInformation(data.getData(), int(data.getSize()));
    instrument->setMacroName(0, "Pull through");
    instrument->getStateInformation(data);
    slot.state = data.toBase64Encoding();
    return true;
}

struct Section { const char* name; int first, end; uint32_t colour; };
constexpr Section form[]{
    {"Ignition", 0, 8, 0xff91a49a}, {"Off the heel", 8, 24, 0xffada28e}, {"The wash", 24, 32, 0xff9d8fa8},
    {"Pull through", 32, 56, 0xffc39476}, {"Slip point", 56, 72, 0xff81a6b3}, {"Disengage", 72, 80, 0xff8c9aab}};

Clip phrase(const Section& s)
{
    Clip c;
    c.name = s.name;
    c.beat = s.first * 4.;
    c.length = (s.end - s.first) * 4.;
    return c;
}

struct Step { double at, len; int offset; float velocity; };
constexpr Step lineA[]{{.518,.287,0,.91f}, {.801,.158,0,.63f}, {1.612,.271,0,.87f}, {2.564,.284,0,.92f},
    {3.176,.165,0,.58f}, {3.543,.282,-2,.79f}};
constexpr Step lineB[]{{.485,.293,0,.87f}, {1.262,.14,0,.62f}, {1.566,.259,0,.85f}, {2.287,.163,3,.72f},
    {2.565,.269,0,.93f}, {3.572,.277,0,.81f}};
constexpr Step lineC[]{{.531,.305,0,.91f}, {1.586,.214,0,.77f}, {2.527,.319,0,.91f}};

template<size_t N>
void writeLine(Clip& body, Clip& grip, const Step (&pattern)[N], double at, double stop, int root, bool lift)
{
    for (const auto& step : pattern)
    {
        if (step.at >= stop - .008)
            break;
        const auto length = std::min(step.len, stop - step.at);
        body.notes.push_back({root + step.offset, at + step.at, length, step.velocity});
        if (step.velocity > .73f)
            grip.notes.push_back({root + 12 + step.offset, at + step.at + .007,
                                  std::min(stop - step.at - .007, length * (lift ? 1.21 : .84)), .94f * step.velocity});
    }
}

constexpr std::array<std::array<int, 5>, 4> chords{{
    {{56,59,63,66,70}}, {{52,56,59,63,66}}, {{47,54,58,61,63}}, {{54,61,63,68,71}}}};
void strikeChord(Clip& c, double beat, int index, double length, float velocity)
{
    constexpr size_t order[]{0, 2, 1, 4, 3};
    for (size_t i = 0; i < std::size(order); ++i)
        c.notes.push_back({chords[size_t(index)][order[i]], beat + .015 * i, length * (1. - .059 * i),
                           velocity - .047f * i});
}

void throwAt(std::vector<Point>& line, double at, float amount, double length)
{
    line.insert(line.end(), {{at - .061, 0.f}, {at - .006, amount}, {at + length, amount}, {at + length + .057, 0.f}});
}
}

Result makeNightClutch(const File& destination, Session& output)
{
    if (destination.exists() && (!destination.isDirectory() ||
        destination.getNumberOfChildFiles(File::findFilesAndDirectories)))
        return Result::fail("Choose an empty folder for Night Clutch.");
    if (auto r = createLayout(destination); r.failed()) return r;
    const auto kit = destination.getChildFile(kitPath);
    if (auto r = counterweight::printKit(kit); r.failed()) return r;
    for (const auto& sample : {zip, valve})
        if (auto r = printTexture(kit, sample, sample.seconds > .5); r.failed()) return r;

    Session song;
    song.folder = destination;
    song.name = "Night Clutch";
    song.bpm = bpm;
    song.bars = 80;
    song.songEnd = 320.;
    song.loopStart = 128.;
    song.loopEnd = 160.;
    song.exportTailSeconds = 2.65;
    song.master = .96f;

    auto heels = strip("audio", "Clutch kick", 0xffbf9482, .83f);
    auto palms = strip("audio", "Short palms", 0xffb79a86, .48f);
    auto metal = strip("audio", "Rotor teeth", 0xff85aaa3, .54f, -.081f);
    auto copper = strip("audio", "Copper zips", 0xffab94b0, .62f, .055f);
    auto hiss = strip("audio", "Hydraulic air", 0xff89a2b7, .34f, -.10f);
    auto sub = strip("midi", "A-flat floor", 0xff7ca68f, 1.46f);
    auto saw = strip("midi", "Clutch saw", 0xffd29a76, 1.26f);
    auto key = strip("midi", "Night chords", 0xffaa96c3, 1.06f);
    auto air = strip("midi", "Headlight wash", 0xff8c9db4, .72f);
    auto drum = strip("group", "Drum housing", 0xffaf9689, .97f);
    auto bass = strip("group", "Drive housing", 0xff84a28d, 1.04f);
    auto bounce = strip("return", "Copper bounce", 0xff849fb3, .89f);
    auto split = strip("return", "Opposite reflections", 0xffae92ad, .89f);
    auto plate = strip("return", "Night plate", 0xff8aa0bc, .94f);

    voice(sub, patch("vector", "Bass / Velvet Current", {{"oscAShape", 3}, {"oscATune", 0}, {"oscAUnison", 1},
        {"oscALevel", 100}, {"oscBLevel", 0}, {"layerBLevel", 0}, {"cutoff", 147}, {"resonance", 0}, {"envAmount", 0},
        {"ampAttack", 9}, {"ampDecay", 127}, {"ampSustain", 88}, {"ampRelease", 70},
        {"lfoPitch", 0}, {"lfoFilter", 0}, {"delayMix", 0}, {"output", -4.7f}}));
    voice(saw, patch("vector", "Motion / Accent Wings", {{"voiceMode", 1}, {"stackSub", 0}, {"stackWidth", 16},
        {"stackMix", 62}, {"stackDrive", 7.1f}, {"stackDetune", 14}, {"stackHarmonyDepth", 12},
        {"rippleWheelDepth", 0}, {"cutoff", 221}, {"resonance", 25}, {"envAmount", 18},
        {"filterDecay", 142}, {"filterSustain", 20}, {"ampAttack", 7.8f}, {"ampSustain", 61}, {"ampRelease", 149},
        {"layerBLevel", 8}, {"layerBCutoff", 541}, {"layerBResonance", 25}, {"layerBEnvAmount", 7.3f},
        {"layerBFilterSlope", 1}, {"layerBFilterKeyTrack", 52}, {"layerBFilterDrive", 7.3f},
        {"layerBPhaseScatter", 36}, {"layerBPitchDrift", 4.6f}, {"oscCShape", 0}, {"oscCTune", 12},
        {"oscCUnison", 7}, {"oscCDetune", 18}, {"oscCWidth", 89}, {"oscCLevel", 83}, {"oscDShape", 2},
        {"oscDTune", 0}, {"oscDLevel", 17}, {"layerBNoise", 4}, {"layerBNoiseColour", 33},
        {"layerBAmpAttack", 13}, {"layerBAmpSustain", 77}, {"layerBAmpRelease", 180}, {"macro1Curve", 30},
        {"voiceLfoSync", 8}, {"voiceLfoAnchor", 1}, {"voiceLfoPhase", 78},
        {"route1MacroSource", 1}, {"route1Target", 0}, {"route1Depth", 45}, {"route2MacroSource", 1},
        {"route2Target", 7}, {"route2Depth", 71}, {"route3MacroSource", 1}, {"route3Target", 10}, {"route3Depth", 95},
        {"route4Source", 13}, {"route4Target", 7}, {"route4Depth", 13}, {"route5Source", 13}, {"route5Target", 10},
        {"route5Depth", 12}, {"lfoPitch", 0}, {"lfoFilter", 0}, {"delayMix", 0}, {"output", -6.7f}}));
    if (!labelMacro(saw.instrumentPlugin)) return Result::fail("Could not prepare Clutch saw.");
    voice(key, patch("vector", "Bass / Velvet Current", {{"voiceModel", 0}, {"voiceMode", 0}, {"oscAShape", 0},
        {"oscATune", 0}, {"oscALevel", 74}, {"oscAUnison", 4}, {"oscADetune", 12}, {"oscAWidth", 70},
        {"oscBShape", 2}, {"oscBTune", 12}, {"oscBLevel", 19}, {"oscBUnison", 2}, {"layerBLevel", 0},
        {"cutoff", 611}, {"resonance", 27}, {"envAmount", 18}, {"filterAttack", 18}, {"filterDecay", 207},
        {"filterSustain", 24}, {"ampAttack", 24}, {"ampDecay", 290}, {"ampSustain", 32}, {"ampRelease", 318},
        {"layerAFilterDrive", 4.4f}, {"layerAFilterKeyTrack", 39}, {"layerAPitchDrift", 4.1f},
        {"layerAPhaseScatter", 29}, {"layerANoise", 3.9f}, {"layerANoiseColour", 36}, {"lfoPitch", 0},
        {"lfoFilter", 1.6f}, {"delayMix", 0}, {"output", -8.8f}}));
    voice(air, patch("vector", "Bass / Velvet Current", {{"voiceModel", 0}, {"voiceMode", 0}, {"oscAShape", 2},
        {"oscATune", 0}, {"oscALevel", 50}, {"oscAUnison", 4}, {"oscADetune", 9}, {"oscAWidth", 77},
        {"oscBLevel", 0}, {"layerBLevel", 0}, {"cutoff", 724}, {"filterMode", 1}, {"resonance", 29},
        {"layerANoise", 27}, {"layerANoiseColour", 31}, {"layerAPitchDrift", 5.7f}, {"ampAttack", 283},
        {"ampDecay", 546}, {"ampSustain", 46}, {"ampRelease", 562}, {"lfoPitch", 0},
        {"lfoFilter", 2.9f}, {"delayMix", 0}, {"output", -12.9f}}));

    heels.inserts = {patch("transient", "Tight Kick", {{"attack", 2.1f}, {"body", -5.2f}, {"mix", 67}})};
    copper.inserts = {patch("crusher", "Dusty percussion", {{"bits", 12}, {"rate", 11400}, {"tone", 4870}, {"mix", 14}})};
    key.inserts = {patch("chorus", "Half-note sway", {{"depth", 2.8f}, {"lowCut", 338}, {"mix", 34},
        {"stereoPhase", 106}, {"stereoAlternate", 0}, {"spread", 0}, {"wetWidth", 124}})};
    hiss.inserts = {patch("flanger", "Quarter relay", {{"depth", 1.4f}, {"feedback", 14}, {"mix", 23},
        {"stereoPhase", -98}, {"stereoAlternate", 0}, {"spread", 0}, {"wetLowCut", 285}})};
    drum.inserts = {patch("compressor", "", {{"threshold", -15}, {"ratio", 1.5f}, {"attack", 23},
        {"release", 110}, {"detectorMode", 1}, {"mix", 51}}), alloyColours::roundedDrums()};
    bass.inserts = {patch("pulse-duck", "Kick Room", {{"depth", 5.1f}, {"attack", 1.7f}, {"hold", 10},
        {"recovery", 161}, {"shape", 27}, {"threshold", -28}}), alloyColours::valveRail()};
    bass.inserts[0].sidechainTrackId = heels.id;
    bounce.inserts = {patch("echo", "Dotted bounce", {{"sync", 1}, {"division", 4}, {"pingPong", 1}, {"swing", 66.5f},
        {"feedback", 39}, {"lowCut", 318}, {"highCut", 4680}, {"ducking", 4.9f}, {"duckRelease", 201},
        {"width", 100}, {"mix", 100}, {"diffusion", 64}})};
    split.inserts = {patch("echo", "Dotted bounce", {{"dualClock", 1}, {"dualFree", 1}, {"leftTimeMs", 99},
        {"rightTimeMs", 161}, {"feedback", 37}, {"crossfeed", 84}, {"lowCut", 366}, {"highCut", 4450},
        {"ducking", 4.1f}, {"width", 100}, {"mix", 100}})};
    plate.inserts = {patch("reverb", "Vocal plate", {{"predelay", 89}, {"preDelaySync", 3}, {"decay", 1.94f},
        {"size", 37}, {"diffusion", 87}, {"bass", .69f}, {"air", .63f}, {"lowCross", 361}, {"highCross", 6580},
        {"motion", 15}, {"balance", 76}, {"width", 108}, {"earlyPan", -21}, {"mix", 100}, {"ducking", 9},
        {"duckRelease", 241}})};
    song.masterInserts = {patch("compressor", "", {{"threshold", -14}, {"ratio", 1.4f}, {"attack", 33},
        {"release", 106}, {"detectorMode", 1}, {"mix", 31}})};
    song.masterPostFx = {patch("limiter", "", {{"drive", 3.7f}, {"truePeak", 1}, {"ceiling", -1}, {"release", 102}})};
    for (const auto* t : {&sub, &saw, &key, &air})
        if (t->instrumentPlugin.state.isEmpty()) return Result::fail("Could not prepare " + t->name);
    for (const auto* t : {&heels, &copper, &hiss, &key, &drum, &bass, &bounce, &split, &plate})
        for (const auto& slot : t->inserts)
            if (slot.state.isEmpty()) return Result::fail("Could not prepare an effect on " + t->name);
    if (song.masterInserts[0].state.isEmpty() || song.masterPostFx[0].state.isEmpty())
        return Result::fail("Could not prepare the Night Clutch master.");

    for (auto* t : {&heels, &palms, &metal, &copper, &hiss}) t->outputId = drum.id;
    sub.outputId = saw.outputId = bass.id;
    palms.sends.push_back({plate.id, .108f});
    key.sends.push_back({plate.id, .36f});
    air.sends.push_back({plate.id, .52f});
    hiss.sends.push_back({plate.id, .28f});
    std::vector<Point> swung{{0., 0.f}}, divided{{0., 0.f}};
    metal.panAutomation = {{0., .46f}, {128., .46f}};

    for (size_t section = 0; section < std::size(form); ++section)
    {
        const auto& chapter = form[section];
        song.sections.push_back({Uuid().toString(), chapter.name, chapter.first * 4., Colour(chapter.colour)});
        auto bottom = phrase(chapter), driven = phrase(chapter), harmony = phrase(chapter), pad = phrase(chapter);
        for (int bar = chapter.first; bar < chapter.end; ++bar)
        {
            const auto at = bar * 4., local = (bar - chapter.first) * 4.;
            const bool gap = section == 2 && bar < 30, lift = section == 3 || section == 4;
            const bool last = bar == chapter.end - 1, exit = section == 5;
            if (!gap)
                for (int q = 0; q < (last ? 3 : 4); ++q)
                    hit(heels, kick, at + q, q ? -.34f : 0.f, .63);
            if (bar >= 4 && bar < 77 && (!gap || bar % 3 == 0))
            {
                hit(palms, bar % 2 ? palmA : palmB, at + 1.016, -2.8f, .60);
                if (!last) hit(palms, bar % 2 ? palmB : palmA, at + 3.009, -2.1f, .67);
                if (lift && bar % 8 == 5) hit(palms, palmA, at + 3.813, -16.f, .29);
            }
            constexpr std::array<double, 9> teeth{.286,.537,.797,1.314,1.808,2.278,2.557,3.286,3.789};
            for (size_t i = 0; i < teeth.size(); ++i)
                if (!(bar < 5 && i % 2 == 0) && !(gap && i % 3 != 2) && !(exit && i > 5) &&
                    !(last && i > 6) && !(bar % 4 == 1 && i == 3))
                    hit(metal, (bar + i) % 2 ? fineA : fineB, at + teeth[i] + .002 * ((bar + i) % 3),
                        i % 3 == 2 ? -6.9f : -12.5f, .89);
            if (lift && !last)
            {
                hit(metal, openHat, at + (bar % 2 == 0 ? 1.581 : 3.557), -10.5f, .66);
                metal.panAutomation.push_back({at + .631, bar % 2 == 0 ? .41f : .59f, Interpolation::bezier, .20f, .72f});
                metal.panAutomation.push_back({at + 2.99, bar % 2 == 0 ? .58f : .40f, Interpolation::bezier, .22f, .74f});
            }
            if (bar >= 3 && !exit)
            {
                const auto phase = std::array<double, 3>{.824, 1.827, 2.313}[size_t(bar % 3)];
                hit(copper, zip, at + phase, -6.4f, .67);
                if (lift || gap || bar % 2 == 1)
                {
                    const auto touch = at + (last ? 2.794 : 3.284);
                    hit(copper, zip, touch, lift ? -4.8f : -8.0f, .71);
                    throwAt(bar % 2 == 0 ? swung : divided, touch, bar % 4 == 0 ? .64f : .48f, .24);
                }
            }
            if (bar == 23 || bar == 31 || (gap && bar % 2 == 0) || (lift && bar % 4 == 3))
                hit(hiss, valve, at + (last ? 2.675 : .881), gap ? -7.0f : -11.2f, last ? .81 : 1.);
            if (!gap && bar >= 4 && bar < 77)
            {
                const auto root = lift && bar % 16 == 14 ? 30 : bar % 16 == 7 ? 35 : 32;
                const auto stop = last ? 2.97 : 4.;
                if (last || section == 0 || exit || bar % 8 == 4)
                    writeLine(bottom, driven, lineC, local, stop, root, lift);
                else if (bar % 2 == 0)
                    writeLine(bottom, driven, lineA, local, stop, root, lift);
                else
                    writeLine(bottom, driven, lineB, local, stop, root, lift);
            }
            if (bar >= 18 && bar < 75)
            {
                const int change = (bar / 2) % int(chords.size());
                if (bar % 2 == 0 && (gap || lift || exit))
                    strikeChord(harmony, local + .822, change, gap ? 1.57 : .61, .69f);
                if ((lift && bar % 4 == 1) || (bar % 8 == 3 && section <= 2))
                    strikeChord(harmony, local + 2.328, change, gap ? .94 : .48, .61f);
            }
            if ((gap && bar % 3 == 1) || (lift && bar % 8 == 4))
                pad.notes.push_back({bar % 4 == 0 ? 66 : 63, local + .638, 2.43, .61f});
        }
        for (auto [track, part] : {std::pair{&sub, &bottom}, std::pair{&saw, &driven}, std::pair{&key, &harmony},
                                   std::pair{&air, &pad}})
            if (!part->notes.empty()) track->clips.push_back(std::move(*part));
    }
    metal.panAutomation.push_back({288., .46f});
    copper.sends.push_back({bounce.id, 0.f, false, true, std::move(swung)});
    copper.sends.push_back({split.id, 0.f, false, true, std::move(divided)});
    if (!factorySound::lane(saw, saw.instrumentPlugin, "macro1", {{0, 0}, {41, 0}, {62, 22}, {81, 39},
        {95.8, 0}, {127.9, 0}, {128, 15}, {140, 47, Interpolation::bezier, .21f, .71f}, {153, 92},
        {159.8, 29}, {177, 72}, {195, 90}, {199.7, 29}, {212, 78}, {224, 15}, {243, 65}, {262, 81},
        {287, 18}, {306, 0}, {320, 0}}))
        return Result::fail("Could not bind the Clutch saw macro.");

    song.tracks = {std::move(heels), std::move(palms), std::move(metal), std::move(copper), std::move(hiss),
        std::move(sub), std::move(saw), std::move(key), std::move(air), std::move(drum), std::move(bass),
        std::move(bounce), std::move(split), std::move(plate)};
    const auto midi = destination.getChildFile("Sources/MIDI");
    if (auto r = exportMidiArrangement(song, midi.getChildFile("Night Clutch - score.mid")); r.failed()) return r;
    for (int index : {5, 6, 7, 8})
        if (auto r = exportMidi(song, index, midi.getChildFile(song.tracks[size_t(index)].name + ".mid")); r.failed()) return r;
    if (auto r = productionNotes::publish(song,
        "An 80-bar late-night tech-house mix at 127 BPM with a stable A-flat floor, a rising driven saw and a pair of copper reflections.", {
        {"The heel and the floor", "The kick stays on the quarter while the floor slides around it. The bus follows a kick sidechain with a short hold.",
         9, 16, {"Clutch kick", "A-flat floor", "Rotor teeth", "Drive housing"}, "Drive housing", 0, "hold"},
        {"Copper behind the beat", "Even-bar copper throws land in a swung ping-pong return. Hear how the diffuse tail fills the space behind the taps.",
         17, 24, {"Copper zips", "Copper bounce", "Opposite reflections"}, "Copper bounce", 0, "diffusion"},
        {"The wash opens", "The chords carry most of the room during the kick break. The reverb's first reflections sit just left of the centered chords.",
         25, 32, {"Night chords", "Headlight wash", "Night plate"}, "Night plate", 0, "earlyPan"},
        {"Pull through the drop", "The filter opens as the wider saw arrives. Drive warms the upper filter while the independent sub keeps its note.",
         33, 40, {"A-flat floor", "Clutch saw", "Clutch kick", "Drive housing"}, "Clutch saw", -1, "layerBFilterDrive"},
        {"Different distances", "Two free millisecond clocks on the second return let higher percussion reach the left and right speakers at different times.",
         41, 56, {"Copper zips", "Opposite reflections", "Hydraulic air"}, "Opposite reflections", 0, "dualFree"},
        {"Rotor sweep", "The hat pan work continues as the bass relaxes. The chord chorus keeps the dry stereo image in place as it widens its output.",
         57, 72, {"Rotor teeth", "Night chords", "Night plate"}, "Night chords", 0, "wetWidth"}
        }); r.failed())
        return r;
    if (auto r = saveSession(song); r.failed()) return r;
    output = std::move(song);
    return Result::ok();
}
}
