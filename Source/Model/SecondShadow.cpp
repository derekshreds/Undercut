#include "SecondShadow.h"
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
constexpr auto collection = "Sources/Audio/Shadow kit";
constexpr double bpm = 128., beatSeconds = 60. / bpm, rate = 48000.;

struct Sample { const char* name; double seconds; };
constexpr Sample kick{"Pneumatic", .43}, palmA{"Palm A", .44}, palmB{"Palm B", .44},
    hatA{"Pedal A", .12}, hatB{"Pedal B", .12}, washer{"Washer B", .42},
    clip{"Rail clip", .33}, coil{"Late coil", .58};

Result writePercussion(const File& destination, Sample sample, bool soft)
{
    AudioBuffer<float> audio(2, roundToInt(sample.seconds * rate));
    constexpr double tau = MathConstants<double>::twoPi;
    uint32_t seed = soft ? 0x9374a215u : 0x11afc52bu;
    auto noise = [&] {
        seed ^= seed << 13;
        seed ^= seed >> 17;
        seed ^= seed << 5;
        return seed / 2147483648. - 1.;
    };
    std::array<double, 2> low{}, high{};
    for (int i = 0; i < audio.getNumSamples(); ++i)
    {
        const auto t = i / rate;
        const auto raw = noise();
        for (size_t ch = 0; ch < low.size(); ++ch)
        {
            const auto x = .82 * raw + .18 * noise();
            low[ch] += (.081 + .005 * ch) * (x - low[ch]);
            high[ch] += (.43 + .031 * ch) * (x - high[ch]);
            const auto ring = std::sin(tau * ((612. + 8. * ch) * t + 117. * t * t)) * std::exp(-t / .026) +
                .29 * std::sin(tau * (1226. - 13. * ch) * t) * std::exp(-t / .011) +
                .18 * std::sin(tau * (2314. + 17. * ch) * t) * std::exp(-t / .009);
            const auto chatter = .57 + .43 * std::pow(std::cos(tau * (19. + 3. * ch) * t), 2.);
            const auto air = (high[ch] - low[ch]) * std::exp(-t / (soft ? .143 : .031)) * chatter;
            const auto envelope = std::min(1., t / (soft ? .052 : .0011)) *
                std::min(1., (audio.getNumSamples() - i) / 197.);
            audio.setSample(int(ch), i, float(envelope * std::tanh(.87 * air + (soft ? .08 : .58) * ring)));
        }
    }
    audio.applyGain(.75f / audio.getMagnitude(0, audio.getNumSamples()));
    std::unique_ptr<OutputStream> file = destination.getChildFile(String(sample.name) + ".wav").createOutputStream();
    auto writer = WavAudioFormat().createWriterFor(file, AudioFormatWriterOptions().withSampleRate(rate)
        .withNumChannels(2).withBitsPerSample(24));
    return writer && writer->writeFromAudioSampleBuffer(audio, 0, audio.getNumSamples()) && writer->flush()
        ? Result::ok() : Result::fail("Could not write " + String(sample.name));
}

Track track(const char* type, const char* label, uint32_t ink, float gain, float pan = 0.f)
{
    auto result = makeTrack(type, label, 0);
    result.colour = Colour(ink);
    result.gain = gain;
    result.pan = pan;
    return result;
}

void hit(Track& t, Sample sample, double beat, float db, double fraction)
{
    Clip c;
    const auto seconds = sample.seconds * fraction;
    c.name = sample.name;
    c.file = String(collection) + "/" + sample.name + ".wav";
    c.beat = beat;
    c.length = seconds / beatSeconds;
    c.gain.trimDb = db;
    c.gain.fadeOut = {seconds - .007, seconds, FadeLaw::smooth, false, {}};
    t.clips.push_back(std::move(c));
}

void voice(Track& t, PluginSlot slot)
{
    t.instrument = slot.identifier;
    t.instrumentPlugin = std::move(slot);
}

bool labelMacro(PluginSlot& slot)
{
    auto processor = createBuiltin("vector");
    auto* synth = dynamic_cast<VectorSynth*>(processor.get());
    MemoryBlock state;
    if (!synth || !state.fromBase64Encoding(slot.state) || state.isEmpty())
        return false;
    synth->setStateInformation(state.getData(), int(state.getSize()));
    synth->setMacroName(0, "Pull the shadow");
    synth->getStateInformation(state);
    slot.state = state.toBase64Encoding();
    return true;
}

struct Chapter { const char* label; int from, to; uint32_t ink; };
constexpr Chapter form[]{
    {"Fade in the light", 0, 8, 0xff8ea499}, {"Parallel wall", 8, 24, 0xffab9d85}, {"The washout", 24, 32, 0xffa18fa9},
    {"Pull the shadow", 32, 56, 0xffca9979}, {"Second shadow", 56, 72, 0xff84a7b3}, {"Last reflection", 72, 80, 0xff8b99a8}};

Clip phrase(const Chapter& section)
{
    Clip c;
    c.name = section.label;
    c.beat = section.from * 4.;
    c.length = (section.to - section.from) * 4.;
    return c;
}

struct Step { double time, length; int shift; float velocity; };
constexpr Step grooveA[]{{.513,.302,0,.89f}, {.822,.142,0,.65f}, {1.614,.271,0,.85f}, {2.561,.288,0,.92f},
    {3.157,.166,0,.55f}, {3.563,.258,-2,.76f}};
constexpr Step grooveB[]{{.482,.297,0,.87f}, {1.274,.146,0,.64f}, {1.553,.263,0,.89f}, {2.291,.157,3,.72f},
    {2.602,.267,0,.94f}, {3.527,.283,0,.78f}};
constexpr Step spare[]{{.517,.301,0,.92f}, {1.559,.246,0,.79f}, {2.561,.325,0,.88f}};

template<size_t N>
void bassLine(Clip& floor, Clip& saw, const Step (&notes)[N], double at, double end, int root, bool broad)
{
    for (const auto& note : notes)
    {
        if (note.time >= end - .009)
            break;
        const auto duration = std::min(note.length, end - note.time);
        floor.notes.push_back({root + note.shift, at + note.time, duration, note.velocity});
        if (note.velocity > .71f)
            saw.notes.push_back({root + 12 + note.shift, at + note.time + .006,
                std::min(end - note.time - .006, duration * (broad ? 1.29 : .86)), .94f * note.velocity});
    }
}

constexpr std::array<std::array<int, 5>, 4> harmony{{
    {{54,57,61,64,68}}, {{50,54,57,61,64}}, {{57,61,64,68,71}}, {{52,59,64,66,69}}}};
void chord(Clip& c, double beat, int shape, double length, float velocity)
{
    constexpr size_t order[]{0, 2, 1, 4, 3};
    for (size_t i = 0; i < std::size(order); ++i)
        c.notes.push_back({harmony[size_t(shape)][order[i]], beat + .0125 * i,
                          length * (1. - .057 * i), velocity - .039f * i});
}

void throwAt(std::vector<Point>& lane, double beat, float amount)
{
    lane.insert(lane.end(), {{beat - .047, 0.f}, {beat - .006, amount}, {beat + .22, amount},
                             {beat + .306, 0.f}});
}
}

Result makeSecondShadow(const File& destination, Session& output)
{
    if (destination.exists() && (!destination.isDirectory() ||
        destination.getNumberOfChildFiles(File::findFilesAndDirectories)))
        return Result::fail("Choose an empty folder for Second Shadow.");
    if (auto r = createLayout(destination); r.failed()) return r;
    const auto kit = destination.getChildFile(collection);
    if (auto r = counterweight::printKit(kit); r.failed()) return r;
    for (const auto& sample : {clip, coil})
        if (auto r = writePercussion(kit, sample, sample.seconds > .5); r.failed()) return r;

    Session song;
    song.folder = destination;
    song.name = "Second Shadow";
    song.bpm = bpm;
    song.bars = 80;
    song.songEnd = 320.;
    song.loopStart = 128.;
    song.loopEnd = 160.;
    song.exportTailSeconds = 2.8;
    song.master = .95f;
    auto heel = track("audio", "Rubber heel", 0xffbc9180, .84f);
    auto palms = track("audio", "Short claps", 0xffbd9d8a, .47f);
    auto hats = track("audio", "Silver shutters", 0xff88a9a3, .53f, -.095f);
    auto rails = track("audio", "Rail clips", 0xffab94af, .62f, .05f);
    auto coilAir = track("audio", "Coil air", 0xff8aa1b8, .34f, -.11f);
    auto floor = track("midi", "F-sharp floor", 0xff7da58f, 1.47f);
    auto saw = track("midi", "Shadow saw", 0xffcd9878, 1.28f);
    auto keys = track("midi", "High window chords", 0xffad94c1, 1.05f);
    auto lamp = track("midi", "Window haze", 0xff8e9dad, .72f);
    auto drums = track("group", "Wall frame", 0xffb29685, .96f);
    auto bass = track("group", "Foundation", 0xff80a18a, 1.03f);
    auto ribbon = track("return", "Ribbon throw", 0xff88a1af, .90f);
    auto opposite = track("return", "Second wall", 0xffac91ad, .89f);
    auto plate = track("return", "Window plate", 0xff8da1bc, .94f);

    voice(floor, patch("vector", "Bass / Velvet Current", {{"oscAShape", 3}, {"oscATune", 0}, {"oscAUnison", 1},
        {"oscALevel", 100}, {"oscBLevel", 0}, {"layerBLevel", 0}, {"cutoff", 158}, {"resonance", 0}, {"envAmount", 0},
        {"ampAttack", 8}, {"ampDecay", 126}, {"ampSustain", 88}, {"ampRelease", 70},
        {"lfoPitch", 0}, {"lfoFilter", 0}, {"delayMix", 0}, {"output", -4.8f}}));
    voice(saw, patch("vector", "Motion / Accent Wings", {{"voiceMode", 1}, {"stackSub", 0}, {"stackWidth", 19},
        {"stackMix", 65}, {"stackDrive", 7.1f}, {"stackDetune", 25}, {"stackDetuneCurve", 0}, {"stackHarmonyDepth", 10},
        {"rippleWheelDepth", 0}, {"cutoff", 259}, {"resonance", 26}, {"envAmount", 21}, {"filterDecay", 174},
        {"filterSustain", 25}, {"ampAttack", 8.1f}, {"ampSustain", 63}, {"ampRelease", 159}, {"layerBLevel", 7},
        {"layerBCutoff", 534}, {"layerBResonance", 27}, {"layerBEnvAmount", 8.7f}, {"layerBFilterSlope", 1},
        {"layerBFilterDrive", 6.1f}, {"layerBFilterKeyTrack", 43}, {"layerBFilterEnvVelocity", 71}, {"layerBPhaseScatter", 33},
        {"layerBPitchDrift", 4}, {"oscCShape", 0}, {"oscCTune", 12}, {"oscCUnison", 7}, {"oscCDetune", 16},
        {"oscCWidth", 90}, {"oscCLevel", 85}, {"oscDLevel", 17}, {"oscDShape", 2}, {"oscDTune", 0},
        {"layerBAmpAttack", 13}, {"layerBAmpSustain", 76}, {"layerBAmpRelease", 166}, {"layerBNoise", 3.8f},
        {"layerBNoiseColour", 37}, {"macro1Curve", 26}, {"voiceLfoSync", 8}, {"voiceLfoAnchor", 1}, {"voiceLfoPhase", 75},
        {"route1MacroSource", 1}, {"route1Target", 0}, {"route1Depth", 51}, {"route2MacroSource", 1}, {"route2Target", 7},
        {"route2Depth", 71}, {"route3MacroSource", 1}, {"route3Target", 10}, {"route3Depth", 94},
        {"route4Source", 13}, {"route4Target", 7}, {"route4Depth", 14}, {"route5Source", 13}, {"route5Target", 10},
        {"route5Depth", 12}, {"lfoPitch", 0}, {"lfoFilter", 0}, {"delayMix", 0}, {"output", -6.9f}}));
    if (!labelMacro(saw.instrumentPlugin)) return Result::fail("Could not prepare Shadow saw.");
    voice(keys, patch("vector", "Bass / Velvet Current", {{"voiceModel", 0}, {"voiceMode", 0}, {"oscAShape", 0},
        {"oscATune", 0}, {"oscAUnison", 4}, {"oscALevel", 76}, {"oscADetune", 12}, {"oscAWidth", 76},
        {"oscBShape", 2}, {"oscBTune", 12}, {"oscBUnison", 2}, {"oscBLevel", 20}, {"layerBLevel", 0},
        {"cutoff", 639}, {"resonance", 27}, {"envAmount", 22}, {"layerAFilterEnvVelocity", 79}, {"layerAFilterDrive", 3.4f},
        {"layerAFilterKeyTrack", 37}, {"layerAPitchDrift", 4.2f}, {"layerAPhaseScatter", 27}, {"layerANoise", 4.0f},
        {"layerANoiseColour", 36}, {"filterAttack", 18}, {"filterDecay", 208}, {"filterSustain", 24},
        {"ampAttack", 26}, {"ampDecay", 295}, {"ampSustain", 28}, {"ampRelease", 319},
        {"lfoPitch", 0}, {"lfoFilter", 1.5f}, {"delayMix", 0}, {"output", -8.5f}}));
    voice(lamp, patch("vector", "Bass / Velvet Current", {{"voiceModel", 0}, {"voiceMode", 0}, {"oscAShape", 2},
        {"oscATune", 0}, {"oscALevel", 50}, {"oscAUnison", 3}, {"oscADetune", 8}, {"oscAWidth", 72},
        {"oscBLevel", 0}, {"layerBLevel", 0}, {"filterMode", 1}, {"cutoff", 802}, {"resonance", 29},
        {"layerANoise", 24}, {"layerANoiseColour", 32}, {"layerAPitchDrift", 5.1f}, {"ampAttack", 314},
        {"ampDecay", 544}, {"ampSustain", 51}, {"ampRelease", 531}, {"lfoPitch", 0},
        {"lfoFilter", 2.8f}, {"delayMix", 0}, {"output", -12.7f}}));

    heel.inserts = {patch("transient", "Tight Kick", {{"attack", 1.9f}, {"body", -5.1f}, {"mix", 67}})};
    rails.inserts = {patch("crusher", "Dusty percussion", {{"bits", 12}, {"rate", 11300}, {"tone", 4570}, {"mix", 12}})};
    keys.inserts = {patch("chorus", "Half-note sway", {{"depth", 2.7f}, {"lowCut", 346}, {"mix", 34},
        {"stereoPhase", 107}, {"stereoAlternate", 0}, {"spread", 0}, {"wetWidth", 125}})};
    coilAir.inserts = {patch("flanger", "Quarter relay", {{"depth", 1.5f}, {"feedback", 14}, {"mix", 22},
        {"stereoPhase", -96}, {"stereoAlternate", 0}, {"spread", 0}, {"wetLowCut", 281}})};
    drums.inserts = {patch("compressor", "", {{"threshold", -15}, {"ratio", 1.5f}, {"attack", 23}, {"release", 109},
        {"detectorMode", 1}, {"mix", 54}}), alloyColours::roundedDrums()};
    bass.inserts = {patch("pulse-duck", "Kick Room", {{"depth", 5.1f}, {"attack", 1.7f}, {"hold", 10},
        {"recovery", 171}, {"shape", 26}, {"threshold", -28}}), alloyColours::valveRail()};
    bass.inserts[0].sidechainTrackId = heel.id;
    ribbon.inserts = {patch("echo", "Dotted bounce", {{"sync", 1}, {"division", 4}, {"pingPong", 1}, {"firstSide", 1},
        {"swing", 65.1f}, {"feedback", 38}, {"lowCut", 316}, {"highCut", 4620}, {"duckSource", 1}, {"ducking", 7.1f},
        {"duckAttackMs", 24}, {"duckRelease", 194}, {"width", 100}, {"mix", 100}, {"diffusion", 56}})};
    ribbon.inserts[0].sidechainTrackId = heel.id;
    opposite.inserts = {patch("echo", "Dotted bounce", {{"dualClock", 1}, {"dualFree", 1}, {"leftTimeMs", 103},
        {"rightTimeMs", 171}, {"feedback", 35}, {"crossfeed", 81}, {"lowCut", 353}, {"highCut", 4470},
        {"width", 100}, {"mix", 100}})};
    plate.inserts = {patch("reverb", "Vocal plate", {{"predelay", 88}, {"preDelaySync", 3}, {"decay", 2.06f}, {"size", 37},
        {"diffusion", 86}, {"bass", .68f}, {"air", .63f}, {"lowCross", 362}, {"highCross", 6500}, {"motion", 15},
        {"balance", 79}, {"width", 106}, {"earlyPan", -17}, {"mix", 100}, {"ducking", 8.1f},
        {"duckRelease", 189}, {"duckSource", 1}, {"detectorHP", 142}})};
    plate.inserts[0].sidechainTrackId = heel.id;
    song.masterInserts = {patch("compressor", "", {{"threshold", -14}, {"ratio", 1.4f}, {"attack", 33}, {"release", 107},
        {"detectorMode", 1}, {"mix", 31}})};
    song.masterPostFx = {patch("limiter", "", {{"drive", 3.8f}, {"truePeak", 1}, {"ceiling", -1}, {"release", 104}, {"releaseMode", 1}})};
    for (const auto* t : {&floor, &saw, &keys, &lamp})
        if (t->instrumentPlugin.state.isEmpty()) return Result::fail("Could not prepare " + t->name);
    for (const auto* t : {&heel, &rails, &coilAir, &keys, &drums, &bass, &ribbon, &opposite, &plate})
        for (const auto& slot : t->inserts)
            if (slot.state.isEmpty()) return Result::fail("Could not prepare the effect on " + t->name);
    if (song.masterInserts[0].state.isEmpty() || song.masterPostFx[0].state.isEmpty())
        return Result::fail("Could not prepare the Second Shadow master.");

    for (auto* t : {&heel, &palms, &hats, &rails, &coilAir}) t->outputId = drums.id;
    floor.outputId = saw.outputId = bass.id;
    palms.sends.push_back({plate.id, .11f});
    keys.sends.push_back({plate.id, .35f});
    lamp.sends.push_back({plate.id, .52f});
    coilAir.sends.push_back({plate.id, .26f});
    hats.panAutomation = {{0., .4525f}, {128., .4525f}};
    std::vector<Point> ribbonThrows{{0., 0.f}}, oppositeThrows{{0., 0.f}};

    for (size_t index = 0; index < std::size(form); ++index)
    {
        const auto& section = form[index];
        song.sections.push_back({Uuid().toString(), section.label, section.from * 4., Colour(section.ink)});
        auto sub = phrase(section), edge = phrase(section), chordPart = phrase(section), haze = phrase(section);
        for (int bar = section.from; bar < section.to; ++bar)
        {
            const auto beat = bar * 4., local = (bar - section.from) * 4.;
            const bool gap = index == 2 && bar < 30, lift = index == 3 || index == 4;
            const bool last = bar == section.to - 1, exit = index == 5;
            if (!gap)
                for (int q = 0; q < (last ? 3 : 4); ++q)
                    hit(heel, kick, beat + q, q ? -.37f : 0.f, .64);
            if (bar >= 4 && bar < 77 && (!gap || bar % 3 == 0))
            {
                hit(palms, bar % 2 ? palmA : palmB, beat + 1.017, -2.8f, .60);
                if (!last) hit(palms, bar % 2 ? palmB : palmA, beat + 3.008, -2.2f, .67);
                if (lift && bar % 8 == 6) hit(palms, palmA, beat + 3.786, -15.8f, .28);
            }
            constexpr std::array<double, 9> ticks{.284,.538,.803,1.31,1.798,2.284,2.558,3.275,3.812};
            for (size_t i = 0; i < ticks.size(); ++i)
                if (!(bar < 5 && i % 2 == 0) && !(gap && i % 3 != 2) && !(exit && i > 5) &&
                    !(last && i > 6) && !(bar % 4 == 1 && i == 3))
                    hit(hats, (bar + i) % 2 ? hatA : hatB, beat + ticks[i] + .0017 * ((bar + i) % 3),
                        i % 3 == 2 ? -7.f : -12.f, .9);
            if (lift && !last)
            {
                hit(hats, washer, beat + (bar % 2 == 0 ? 1.571 : 3.553), -10.6f, .65);
                hats.panAutomation.push_back({beat + .61, bar % 2 == 0 ? .39f : .58f, Interpolation::bezier, .23f, .76f});
                hats.panAutomation.push_back({beat + 3.04, bar % 2 == 0 ? .59f : .41f, Interpolation::bezier, .21f, .72f});
            }
            if (bar >= 3 && !exit)
            {
                const auto accent = std::array<double, 3>{.813,1.814,2.311}[size_t(bar % 3)];
                hit(rails, clip, beat + accent, -6.5f, .69);
                if (lift || gap || bar % 2 == 1)
                {
                    const auto at = beat + (last ? 2.804 : 3.28);
                    hit(rails, clip, at, lift ? -4.6f : -8.f, .68);
                    throwAt(bar % 2 == 0 ? ribbonThrows : oppositeThrows, at, bar % 4 == 0 ? .63f : .49f);
                }
            }
            if (bar == 23 || bar == 31 || (gap && bar % 2 == 0) || (lift && bar % 4 == 3))
                hit(coilAir, coil, beat + (last ? 2.691 : .874), gap ? -6.6f : -11.2f, last ? .76 : 1.);
            if (!gap && bar >= 4 && bar < 77)
            {
                const int root = lift && bar % 16 == 14 ? 28 : bar % 16 == 7 ? 33 : 30;
                const auto stop = last ? 2.95 : 4.;
                if (last || index == 0 || exit || bar % 8 == 4) bassLine(sub, edge, spare, local, stop, root, lift);
                else if (bar % 2 == 0) bassLine(sub, edge, grooveA, local, stop, root, lift);
                else bassLine(sub, edge, grooveB, local, stop, root, lift);
            }
            if (bar >= 18 && bar < 76)
            {
                const int change = (bar / 2) % int(harmony.size());
                if (bar % 2 == 0 && (gap || lift || exit))
                    chord(chordPart, local + .816, change, gap ? 1.51 : .63, bar % 4 == 0 ? .75f : .58f);
                if ((lift && bar % 4 == 1) || (bar % 8 == 3 && index <= 2))
                    chord(chordPart, local + 2.316, change, gap ? .94 : .52, .66f);
            }
            if ((gap && bar % 3 == 1) || (lift && bar % 8 == 4))
                haze.notes.push_back({bar % 4 == 0 ? 68 : 64, local + .635, 2.32, .61f});
        }
        for (auto [t, c] : {std::pair{&floor, &sub}, std::pair{&saw, &edge}, std::pair{&keys, &chordPart},
                             std::pair{&lamp, &haze}})
            if (!c->notes.empty()) t->clips.push_back(std::move(*c));
    }
    hats.panAutomation.push_back({288., .4525f});
    rails.sends.push_back({ribbon.id, 0.f, false, true, std::move(ribbonThrows)});
    rails.sends.push_back({opposite.id, 0.f, false, true, std::move(oppositeThrows)});
    if (!factorySound::lane(saw, saw.instrumentPlugin, "macro1", {{0, 0}, {42, 0}, {65, 22}, {80, 39}, {95.8, 0},
           {127.9, 0}, {128, 18}, {140, 55, Interpolation::bezier, .2f, .73f}, {152, 93}, {159.8, 26},
           {176, 69}, {195, 89}, {207.9, 19}, {226, 74}, {243, 35}, {263, 80}, {287, 16}, {308, 0}, {320, 0}}) ||
        !factorySound::lane(saw, saw.instrumentPlugin, "stackDetuneCurve", {{0, 0}, {95, 0}, {128, -65}, {135, -48},
           {143, 12}, {151, 74}, {158, 42}, {160, -30}, {178, 49}, {195, -43}, {220, 65}, {244, -36}, {271, 45},
           {288, 0}, {320, 0}}))
        return Result::fail("Could not bind the Shadow saw motion.");

    song.tracks = {std::move(heel), std::move(palms), std::move(hats), std::move(rails), std::move(coilAir),
        std::move(floor), std::move(saw), std::move(keys), std::move(lamp), std::move(drums), std::move(bass),
        std::move(ribbon), std::move(opposite), std::move(plate)};
    const auto midi = destination.getChildFile("Sources/MIDI");
    if (auto r = exportMidiArrangement(song, midi.getChildFile("Second Shadow - score.mid")); r.failed()) return r;
    for (int index : {5, 6, 7, 8})
        if (auto r = exportMidi(song, index, midi.getChildFile(song.tracks[size_t(index)].name + ".mid")); r.failed()) return r;
    if (auto r = productionNotes::publish(song,
        "An 80-bar late-night tech-house mix at 128 BPM with a steady F-sharp floor, a changing unison saw and two reflection clocks.", {
        {"Keep the foundation", "The kick and the short floor notes stay in the center. Shutter hats move between their edges.",
         9, 16, {"Rubber heel", "F-sharp floor", "Silver shutters", "Foundation"}, "Foundation", 0, "recovery"},
        {"Two walls answer", "Even-bar rail hits feed a right-first swung delay. Odd bars feed two free clocks. Both sit behind the quieter dry hits.",
         17, 24, {"Rail clips", "Ribbon throw", "Second wall"}, "Ribbon throw", 0, "duckAttackMs"},
        {"Leave the room alone", "The kick makes space for the tight rolled chord. In its absence the keyed plate can finish the wash.",
         25, 32, {"High window chords", "Window haze", "Window plate"}, "Window plate", 0, "detectorHP"},
        {"Pull the shadow", "The macro opens another saw above the independent F-sharp floor. The detune curve changes how tightly its voices group.",
         33, 40, {"F-sharp floor", "Shadow saw", "Rubber heel", "Foundation"}, "Shadow saw", -1, "stackDetuneCurve"},
        {"Follow the shutter", "Hand-placed accent metallics swing across the field while the rhythm holds its kick pattern.",
         41, 56, {"Silver shutters", "Rubber heel", "Rail clips"}, "Silver shutters", 0, "track:pan"},
        {"Return to the light", "The softer chord tones keep their center. The separate chorus control moves the stereo reflections.",
         57, 72, {"High window chords", "Window plate", "Window haze"}, "High window chords", 0, "wetWidth"}
        }); r.failed()) return r;
    if (auto r = saveSession(song); r.failed()) return r;
    output = std::move(song);
    return Result::ok();
}
}
