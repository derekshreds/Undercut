#include "ShaftLight.h"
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
constexpr double bpm = 126., beatSeconds = 60. / bpm, rate = 48000.;
constexpr auto mediaFolder = "Sources/Audio/Shaft kit";
struct Sample { const char* title; double duration; };
constexpr Sample kick{"Pneumatic", .43}, clA{"Palm A", .44}, clB{"Palm B", .44}, hatA{"Pedal A", .12},
    hatB{"Pedal B", .12}, slat{"Spring slat", .26}, rush{"Air over steel", .63}, openHat{"Washer B", .42};

Result printTexture(const File& dir, const Sample& source, bool breathed)
{
    AudioBuffer<float> audio(2, roundToInt(rate * source.duration));
    uint32_t state = breathed ? 0x9a4674e1u : 0x550d129bu;
    constexpr double tau = MathConstants<double>::twoPi;
    auto noise = [&] {
        state ^= state << 13;
        state ^= state >> 17;
        state ^= state << 5;
        return state / 2147483648. - 1.;
    };
    std::array<double, 2> low{}, high{};
    for (int i = 0; i < audio.getNumSamples(); ++i)
    {
        const auto t = i / rate;
        const auto shared = noise();
        for (size_t ch = 0; ch < low.size(); ++ch)
        {
            const double in = .84 * shared + .16 * noise();
            low[ch] += (.086 + .005 * ch) * (in - low[ch]);
            high[ch] += (.45 + .03 * ch) * (in - high[ch]);
            const auto flutter = .57 + .43 * std::pow(std::cos(tau * (24. + 1.2 * ch) * t), 2.);
            const auto air = (high[ch] - low[ch]) * std::exp(-t / (breathed ? .143 : .023)) * flutter;
            const auto resonant = .61 * std::sin(tau * ((417. + 6. * ch) * t + 99. * t * t)) * std::exp(-t / .029) +
                                  .23 * std::sin(tau * (1089. - 13. * ch) * t) * std::exp(-t / .012) +
                                  .12 * std::sin(tau * (1919. + 7. * ch) * t) * std::exp(-t / .009);
            const auto rise = std::min(1., t / (breathed ? .041 : .0013));
            const auto end = std::min(1., (audio.getNumSamples() - i) / 180.);
            audio.setSample(int(ch), i, float(rise * end * std::tanh(air * .89 + resonant * (breathed ? .15 : .73))));
        }
    }
    audio.applyGain(.74f / audio.getMagnitude(0, audio.getNumSamples()));
    std::unique_ptr<OutputStream> stream = dir.getChildFile(String(source.title) + ".wav").createOutputStream();
    auto writer = WavAudioFormat().createWriterFor(stream, AudioFormatWriterOptions().withSampleRate(rate)
        .withNumChannels(2).withBitsPerSample(24));
    return writer && writer->writeFromAudioSampleBuffer(audio, 0, audio.getNumSamples()) && writer->flush()
        ? Result::ok() : Result::fail("Could not write " + String(source.title));
}

Track strip(const char* type, const char* name, uint32_t colour, float gain, float pan = 0.f)
{
    auto t = makeTrack(type, name, 0);
    t.colour = Colour(colour);
    t.gain = gain;
    t.pan = pan;
    return t;
}

void hit(Track& t, Sample sample, double beat, float trim, double fraction)
{
    Clip c;
    const auto duration = sample.duration * fraction;
    c.name = sample.title;
    c.file = String(mediaFolder) + "/" + sample.title + ".wav";
    c.beat = beat;
    c.length = duration / beatSeconds;
    c.gain.trimDb = trim;
    c.gain.fadeOut = {duration - .007, duration, FadeLaw::smooth, false, {}};
    t.clips.push_back(std::move(c));
}

void voice(Track& t, PluginSlot slot)
{
    t.instrument = slot.identifier;
    t.instrumentPlugin = std::move(slot);
}

bool nameMacro(PluginSlot& slot)
{
    auto processor = createBuiltin("vector");
    auto* synth = dynamic_cast<VectorSynth*>(processor.get());
    MemoryBlock state;
    if (!synth || !state.fromBase64Encoding(slot.state) || state.isEmpty())
        return false;
    synth->setStateInformation(state.getData(), int(state.getSize()));
    synth->setMacroName(0, "Open the shaft");
    synth->getStateInformation(state);
    slot.state = state.toBase64Encoding();
    return true;
}

struct Section { const char* label; int begin, end; uint32_t colour; };
constexpr Section form[]{
    {"Source", 0, 8, 0xff91a49c}, {"Ground approach", 8, 20, 0xffac9d87}, {"Shaft shadows", 20, 32, 0xff9c8fae},
    {"Open the shaft", 32, 52, 0xffce9a76}, {"Crosslight", 52, 68, 0xff85a3b3}, {"Blackout", 68, 76, 0xff8798a8}};

Clip phrase(const Section& s)
{
    Clip c;
    c.name = s.label;
    c.beat = s.begin * 4.;
    c.length = (s.end - s.begin) * 4.;
    return c;
}

struct Step { double at, len; int transpose; float velocity; };
constexpr Step pumpA[]{{.521,.294,0,.90f}, {.809,.155,0,.53f}, {1.622,.276,0,.85f}, {2.557,.299,0,.91f},
    {3.228,.163,0,.56f}, {3.552,.269,-2,.79f}};
constexpr Step pumpB[]{{.484,.301,0,.89f}, {1.276,.146,0,.62f}, {1.558,.271,0,.85f}, {2.299,.174,3,.71f},
    {2.59,.27,0,.92f}, {3.568,.271,0,.79f}};
constexpr Step spare[]{{.532,.293,0,.91f}, {1.576,.221,0,.78f}, {2.542,.322,0,.90f}};

template<size_t N>
void bassline(Clip& floor, Clip& saw, const Step (&notes)[N], double at, double limit, int root, bool open)
{
    for (auto step : notes)
    {
        if (step.at >= limit - .008)
            break;
        const auto duration = std::min(step.len, limit - step.at);
        floor.notes.push_back({root + step.transpose, at + step.at, duration, step.velocity});
        if (step.velocity > .7f)
            saw.notes.push_back({root + 12 + step.transpose, at + step.at + .007,
                std::min(duration * (open ? 1.25 : .83), limit - step.at - .007), .93f * step.velocity});
    }
}

constexpr std::array<std::array<int, 5>, 4> harmony{{
    {{59,62,66,69,73}}, {{55,59,62,66,69}}, {{50,54,57,61,64}}, {{54,61,64,66,71}}}};
void chord(Clip& c, double at, int row, double duration, float velocity)
{
    constexpr size_t order[]{0, 2, 1, 4, 3};
    for (size_t i = 0; i < std::size(order); ++i)
        c.notes.push_back({harmony[size_t(row)][order[i]], at + .014 * i, duration * (1. - .054 * i),
                           velocity - .043f * i});
}

void throwAt(std::vector<Point>& line, double start, float gain)
{
    line.insert(line.end(), {{start - .042, 0.f}, {start - .006, gain}, {start + .23, gain}, {start + .331, 0.f}});
}
}

Result makeShaftLight(const File& folder, Session& output)
{
    if (folder.exists() && (!folder.isDirectory() || folder.getNumberOfChildFiles(File::findFilesAndDirectories)))
        return Result::fail("Choose an empty folder for Shaft Light.");
    if (auto r = createLayout(folder); r.failed()) return r;
    const auto kit = folder.getChildFile(mediaFolder);
    if (auto r = counterweight::printKit(kit); r.failed()) return r;
    for (const auto& sample : {slat, rush})
        if (auto r = printTexture(kit, sample, sample.duration > .5); r.failed()) return r;

    Session song;
    song.folder = folder;
    song.name = "Shaft Light";
    song.bpm = bpm;
    song.bars = 76;
    song.songEnd = 304.;
    song.loopStart = 128.;
    song.loopEnd = 160.;
    song.exportTailSeconds = 2.75;
    song.master = .96f;

    auto heel = strip("audio", "Shaft kick", 0xffbb9081, .84f);
    auto hands = strip("audio", "Offset palms", 0xffbaa18a, .47f);
    auto hats = strip("audio", "Steel tabs", 0xff86a6a0, .54f, -.09f);
    auto springs = strip("audio", "Spring slats", 0xffaa93b0, .62f, .045f);
    auto breaths = strip("audio", "Air rush", 0xff87a1b9, .35f, -.127f);
    auto floor = strip("midi", "B floor", 0xff7ba58d, 1.48f);
    auto saw = strip("midi", "Shaft saw", 0xffce9875, 1.26f);
    auto keys = strip("midi", "Crosslight chords", 0xffa994c1, 1.04f);
    auto overhead = strip("midi", "Lamp hum", 0xff8d9db0, .70f);
    auto drums = strip("group", "Ground bus", 0xffb19486, .96f);
    auto bass = strip("group", "Lower rail", 0xff80a08b, 1.04f);
    auto swing = strip("return", "Slat departures", 0xff86a1b0, .88f);
    auto right = strip("return", "Opposite wall", 0xffa78fad, .89f);
    auto plate = strip("return", "Crosslight plate", 0xff8da0bd, .93f);

    voice(floor, patch("vector", "Bass / Velvet Current", {{"oscAShape", 3}, {"oscATune", 0}, {"oscAUnison", 1},
        {"oscALevel", 100}, {"oscBLevel", 0}, {"layerBLevel", 0}, {"cutoff", 164}, {"resonance", 0}, {"envAmount", 0},
        {"ampAttack", 8.6f}, {"ampDecay", 125}, {"ampSustain", 88}, {"ampRelease", 69},
        {"lfoPitch", 0}, {"lfoFilter", 0}, {"delayMix", 0}, {"output", -5.1f}}));
    voice(saw, patch("vector", "Motion / Accent Wings", {{"voiceMode", 1}, {"stackSub", 0}, {"stackWidth", 16},
        {"stackMix", 62}, {"stackDrive", 6.9f}, {"stackDetune", 13}, {"stackHarmonyDepth", 14}, {"rippleWheelDepth", 0},
        {"cutoff", 244}, {"resonance", 25}, {"envAmount", 17}, {"filterDecay", 153}, {"filterSustain", 22},
        {"ampAttack", 7.4f}, {"ampSustain", 62}, {"ampRelease", 147}, {"layerBLevel", 9}, {"layerBCutoff", 502},
        {"layerBResonance", 25}, {"layerBEnvAmount", 14.2f}, {"layerBFilterEnvVelocity", 89},
        {"layerBFilterSlope", 1}, {"layerBFilterDrive", 6.4f}, {"layerBFilterKeyTrack", 46}, {"layerBPhaseScatter", 34},
        {"layerBPitchDrift", 4.1f}, {"oscCShape", 0}, {"oscCTune", 12}, {"oscCUnison", 7}, {"oscCDetune", 17},
        {"oscCWidth", 88}, {"oscCLevel", 85}, {"oscDShape", 2}, {"oscDTune", 0}, {"oscDLevel", 16},
        {"layerBAmpAttack", 14}, {"layerBAmpSustain", 75}, {"layerBAmpRelease", 166}, {"layerBNoise", 3.7f},
        {"layerBNoiseColour", 35}, {"macro1Curve", 27}, {"voiceLfoSync", 8}, {"voiceLfoAnchor", 1}, {"voiceLfoPhase", 96},
        {"route1MacroSource", 1}, {"route1Target", 0}, {"route1Depth", 46}, {"route2MacroSource", 1}, {"route2Target", 7},
        {"route2Depth", 72}, {"route3MacroSource", 1}, {"route3Target", 10}, {"route3Depth", 96},
        {"route4Source", 13}, {"route4Target", 7}, {"route4Depth", 14}, {"route5Source", 13}, {"route5Target", 10},
        {"route5Depth", 12}, {"lfoPitch", 0}, {"lfoFilter", 0}, {"delayMix", 0}, {"output", -6.9f}}));
    if (!nameMacro(saw.instrumentPlugin)) return Result::fail("Could not prepare Shaft saw.");
    voice(keys, patch("vector", "Bass / Velvet Current", {{"voiceModel", 0}, {"voiceMode", 0}, {"oscAShape", 0},
        {"oscATune", 0}, {"oscAUnison", 4}, {"oscALevel", 76}, {"oscADetune", 12}, {"oscAWidth", 72},
        {"oscBShape", 2}, {"oscBTune", 12}, {"oscBLevel", 20}, {"oscBUnison", 2}, {"layerBLevel", 0},
        {"cutoff", 645}, {"resonance", 28}, {"envAmount", 26}, {"layerAFilterEnvVelocity", 86}, {"layerAFilterDrive", 3.6f},
        {"layerAFilterKeyTrack", 36}, {"layerAPitchDrift", 4.3f}, {"layerAPhaseScatter", 24}, {"layerANoise", 3.7f},
        {"layerANoiseColour", 34}, {"filterAttack", 17}, {"filterDecay", 202}, {"filterSustain", 23},
        {"ampAttack", 28}, {"ampDecay", 279}, {"ampSustain", 29}, {"ampRelease", 312}, {"lfoPitch", 0},
        {"lfoFilter", 1.4f}, {"delayMix", 0}, {"output", -8.6f}}));
    voice(overhead, patch("vector", "Bass / Velvet Current", {{"voiceModel", 0}, {"voiceMode", 0}, {"oscAShape", 2},
        {"oscATune", 0}, {"oscAUnison", 3}, {"oscALevel", 50}, {"oscADetune", 8}, {"oscAWidth", 72},
        {"oscBLevel", 0}, {"layerBLevel", 0}, {"filterMode", 1}, {"cutoff", 826}, {"resonance", 31},
        {"layerANoise", 23}, {"layerANoiseColour", 32}, {"layerAPitchDrift", 5.4f}, {"ampAttack", 323},
        {"ampDecay", 547}, {"ampSustain", 49}, {"ampRelease", 544}, {"lfoPitch", 0},
        {"lfoFilter", 2.6f}, {"delayMix", 0}, {"output", -12.4f}}));

    heel.inserts = {patch("transient", "Tight Kick", {{"attack", 1.6f}, {"body", -5.2f}, {"mix", 66}})};
    springs.inserts = {patch("crusher", "Dusty percussion", {{"bits", 12}, {"rate", 10900}, {"tone", 4620}, {"mix", 13}})};
    keys.inserts = {patch("chorus", "Half-note sway", {{"depth", 2.8f}, {"lowCut", 341}, {"mix", 33},
        {"stereoPhase", 104}, {"stereoAlternate", 0}, {"spread", 0}, {"wetWidth", 126}})};
    breaths.inserts = {patch("flanger", "Quarter relay", {{"depth", 1.41f}, {"feedback", 16}, {"mix", 24},
        {"stereoPhase", -96}, {"stereoAlternate", 0}, {"spread", 0}, {"wetLowCut", 293}})};
    drums.inserts = {patch("compressor", "", {{"threshold", -15}, {"ratio", 1.5f}, {"attack", 22}, {"release", 109},
        {"detectorMode", 1}, {"mix", 53}}), alloyColours::roundedDrums()};
    bass.inserts = {patch("pulse-duck", "Kick Room", {{"depth", 5.3f}, {"attack", 1.6f}, {"hold", 10},
        {"recovery", 172}, {"shape", 25}, {"threshold", -28}}), alloyColours::valveRail()};
    bass.inserts[0].sidechainTrackId = heel.id;
    swing.inserts = {patch("echo", "Dotted bounce", {{"sync", 1}, {"division", 4}, {"pingPong", 1}, {"swing", 64.7f},
        {"feedback", 39}, {"lowCut", 325}, {"highCut", 4720}, {"ducking", 6.8f}, {"duckRelease", 201},
        {"duckSource", 1}, {"width", 100}, {"mix", 100}, {"diffusion", 54}})};
    swing.inserts[0].sidechainTrackId = heel.id;
    right.inserts = {patch("echo", "Dotted bounce", {{"sync", 1}, {"division", 4}, {"pingPong", 1}, {"firstSide", 1},
        {"swing", 63.4f}, {"feedback", 32}, {"lowCut", 356}, {"highCut", 4360}, {"width", 100}, {"mix", 100}})};
    plate.inserts = {patch("reverb", "Vocal plate", {{"predelay", 89}, {"preDelaySync", 3}, {"decay", 1.86f},
        {"size", 39}, {"diffusion", 86}, {"bass", .67f}, {"air", .64f}, {"lowCross", 357}, {"highCross", 6500},
        {"motion", 15}, {"balance", 77}, {"width", 108}, {"earlyPan", 19}, {"mix", 100}, {"ducking", 7.9f},
        {"duckRelease", 181}, {"duckSource", 1}})};
    plate.inserts[0].sidechainTrackId = heel.id;
    song.masterInserts = {patch("compressor", "", {{"threshold", -14}, {"ratio", 1.4f}, {"attack", 33},
        {"release", 110}, {"detectorMode", 1}, {"mix", 30}})};
    song.masterPostFx = {patch("limiter", "", {{"drive", 4.2f}, {"truePeak", 1}, {"ceiling", -1}, {"release", 106},
        {"releaseMode", 1}})};
    for (const auto* t : {&floor, &saw, &keys, &overhead})
        if (t->instrumentPlugin.state.isEmpty()) return Result::fail("Could not prepare " + t->name);
    for (const auto* t : {&heel, &springs, &keys, &breaths, &drums, &bass, &swing, &right, &plate})
        for (const auto& slot : t->inserts)
            if (slot.state.isEmpty()) return Result::fail("Could not prepare the effect on " + t->name);
    if (song.masterInserts[0].state.isEmpty() || song.masterPostFx[0].state.isEmpty())
        return Result::fail("Could not prepare the Shaft Light master.");

    for (auto* t : {&heel, &hands, &hats, &springs, &breaths}) t->outputId = drums.id;
    floor.outputId = saw.outputId = bass.id;
    hands.sends.push_back({plate.id, .103f});
    keys.sends.push_back({plate.id, .38f});
    overhead.sends.push_back({plate.id, .51f});
    breaths.sends.push_back({plate.id, .27f});
    std::vector<Point> leftThrows{{0., 0.f}}, rightThrows{{0., 0.f}};
    hats.panAutomation = {{0., .455f}, {128., .455f}};

    for (size_t section = 0; section < std::size(form); ++section)
    {
        const auto& part = form[section];
        song.sections.push_back({Uuid().toString(), part.label, part.begin * 4., Colour(part.colour)});
        auto low = phrase(part), lift = phrase(part), chords = phrase(part), pad = phrase(part);
        for (int bar = part.begin; bar < part.end; ++bar)
        {
            const auto at = bar * 4., local = (bar - part.begin) * 4.;
            const bool gap = section == 2 && bar >= 22 && bar < 30, open = section == 3 || section == 4;
            const bool last = bar == part.end - 1, exit = section == 5;
            if (!gap)
                for (int beat = 0; beat < (last ? 3 : 4); ++beat)
                    hit(heel, kick, at + beat, beat ? -.37f : 0.f, .63);
            if (bar >= 4 && bar < 72 && (!gap || bar % 4 == 1))
            {
                hit(hands, bar % 2 ? clA : clB, at + 1.015, -2.9f, .58);
                if (!last) hit(hands, bar % 2 ? clB : clA, at + 3.008, -2.2f, .68);
                if (open && bar % 8 == 5) hit(hands, clA, at + 3.794, -16.1f, .31);
            }
            constexpr std::array<double, 9> ticks{.282,.538,.799,1.318,1.804,2.283,2.559,3.278,3.802};
            for (size_t i = 0; i < ticks.size(); ++i)
                if (!(bar < 5 && i % 2 == 0) && !(gap && i % 3 != 2) && !(exit && i > 5) &&
                    !(last && i > 6) && !(bar % 4 == 1 && i == 3))
                    hit(hats, (bar + i) % 2 ? hatA : hatB, at + ticks[i] + .0017 * ((bar + i) % 3),
                        i % 3 == 2 ? -7.4f : -12.5f, .90);
            if (open && !last)
            {
                hit(hats, openHat, at + (bar % 2 == 0 ? 1.562 : 3.52), -10.9f, .65);
                hats.panAutomation.push_back({at + .63, bar % 2 == 0 ? .40f : .58f, Interpolation::bezier, .21f, .72f});
                hats.panAutomation.push_back({at + 3.08, bar % 2 == 0 ? .60f : .41f, Interpolation::bezier, .21f, .74f});
            }
            if (bar >= 3 && !exit)
            {
                const auto accent = std::array<double, 3>{.814, 1.815, 2.296}[size_t(bar % 3)];
                hit(springs, slat, at + accent, -6.7f, .72);
                if (open || gap || bar % 2 == 1)
                {
                    const auto slice = at + (last ? 2.778 : 3.289);
                    hit(springs, slat, slice, open ? -4.5f : -8.4f, .68);
                    throwAt(bar % 2 == 0 ? leftThrows : rightThrows, slice, bar % 4 == 1 ? .66f : .53f);
                }
            }
            if (bar == 19 || bar == 31 || (gap && bar % 2 == 0) || (open && bar % 4 == 3))
                hit(breaths, rush, at + (last ? 2.72 : .872), gap ? -6.8f : -11.2f, last ? .75 : 1.);
            if (!gap && bar >= 4 && bar < 73)
            {
                const auto root = open && bar % 16 == 14 ? 30 : bar % 16 == 7 ? 33 : 35;
                const auto limit = last ? 2.96 : 4.;
                if (last || section == 0 || exit || bar % 8 == 4)
                    bassline(low, lift, spare, local, limit, root, open);
                else if (bar % 2 == 0) bassline(low, lift, pumpA, local, limit, root, open);
                else bassline(low, lift, pumpB, local, limit, root, open);
            }
            if (bar >= 17 && bar < 71)
            {
                const int change = (bar / 2) % int(harmony.size());
                if (bar % 2 == 0 && (gap || open || exit))
                    chord(chords, local + .813, change, gap ? 1.48 : .64, bar % 4 == 0 ? .78f : .59f);
                if ((open && bar % 4 == 1) || (bar % 8 == 3 && section <= 2))
                    chord(chords, local + 2.321, change, gap ? .93 : .53, .65f);
            }
            if ((gap && bar % 3 == 1) || (open && bar % 8 == 4))
                pad.notes.push_back({bar % 4 == 0 ? 66 : 61, local + .626, 2.29, .60f});
        }
        for (auto [t, c] : {std::pair{&floor, &low}, std::pair{&saw, &lift}, std::pair{&keys, &chords},
                             std::pair{&overhead, &pad}})
            if (!c->notes.empty()) t->clips.push_back(std::move(*c));
    }
    hats.panAutomation.push_back({272., .455f});
    springs.sends.push_back({swing.id, 0.f, false, true, std::move(leftThrows)});
    springs.sends.push_back({right.id, 0.f, false, true, std::move(rightThrows)});
    if (!factorySound::lane(saw, saw.instrumentPlugin, "macro1", {{0, 0}, {39, 0}, {61, 21}, {79.8, 0},
        {127.9, 0}, {128, 13}, {139, 50, Interpolation::bezier, .19f, .72f}, {152, 94},
        {159.8, 26}, {177, 63}, {192, 79}, {207.8, 17}, {221, 70}, {243, 84}, {267, 39}, {277, 15},
        {289, 0}, {304, 0}}))
        return Result::fail("Could not bind the Shaft saw opening.");

    song.tracks = {std::move(heel), std::move(hands), std::move(hats), std::move(springs), std::move(breaths),
        std::move(floor), std::move(saw), std::move(keys), std::move(overhead), std::move(drums), std::move(bass),
        std::move(swing), std::move(right), std::move(plate)};
    const auto midi = folder.getChildFile("Sources/MIDI");
    if (auto r = exportMidiArrangement(song, midi.getChildFile("Shaft Light - score.mid")); r.failed()) return r;
    for (int index : {5, 6, 7, 8})
        if (auto r = exportMidi(song, index, midi.getChildFile(song.tracks[size_t(index)].name + ".mid")); r.failed()) return r;
    if (auto r = productionNotes::publish(song,
        "A 76-bar progressive tech-house mix at 126 BPM. Short accents drive the filter over a steady B floor, with echoes on opposing sides.", {
        {"Find the pocket", "The center follows the heel and the short B notes. The in-between slat and hat hits pull against that grid.",
         9, 16, {"Shaft kick", "B floor", "Steel tabs", "Lower rail"}, "Lower rail", 0, "recovery"},
        {"Light between the repeats", juce::String::fromUTF8(u8"The slats trade between left-first and right-first ping-pong. The left return’s key eases out from each kick."),
         13, 20, {"Spring slats", "Slat departures", "Opposite wall"}, "Slat departures", 0, "duckSource"},
        {"Cross the gap", "The kick drops away. The plate breathes out around the ruled chord voicings while the lamp tone rises.",
         21, 32, {"Crosslight chords", "Lamp hum", "Crosslight plate"}, "Crosslight plate", 0, "earlyPan"},
        {"Open the shaft", "The macro brings in the saturated upper saw. Harder notes drive more filter envelope, and the B floor keeps its own part.",
         33, 40, {"B floor", "Shaft saw", "Shaft kick", "Lower rail"}, "Shaft saw", -1, "layerBFilterEnvVelocity"},
        {"Accent the chords", "Soft and hard notes give the same patch different depths of sweep before the chorus. Open the 45% envelope response session to compare.",
         41, 52, {"Crosslight chords", "Crosslight plate"}, "Crosslight chords", -1, "layerAFilterEnvVelocity"},
        {"Let the master recover", "The denser drums hit Beacon between quiet gaps. Open Beacon in Master Post FX for its release control.",
         53, 68, {"Ground bus", "Lower rail", "Slat departures"}, "", -1, ""}
        }); r.failed()) return r;
    if (auto r = saveSession(song); r.failed()) return r;
    output = std::move(song);
    return Result::ok();
}
}
