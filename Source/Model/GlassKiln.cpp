#include "GlassKiln.h"
#include "FactorySound.h"
#include "MidiFiles.h"
#include "ProductionNotes.h"
#include "SendThrows.h"
#include "VectorSynth.h"
#include <juce_audio_formats/juce_audio_formats.h>
#include <array>
#include <cmath>

namespace studio
{
namespace
{
using namespace juce;
using factorySound::patch;
constexpr double bpm = 126., beatSeconds = 60. / bpm, rate = 48000.;
constexpr double turn = MathConstants<double>::twoPi;
constexpr auto kitPath = "Sources/Audio/Kiln kit";

enum Piece { heel, hand, pin, brush, shell, slat, lift };
struct Sample { Piece piece; const char* name; double duration; float peak; };
constexpr Sample drum{heel, "Tamped kick", .35, .94f}, backbeat{hand, "Double palm", .26, .80f},
    tick{pin, "Closed pin", .099, .65f}, open{brush, "Sifted hat", .271, .74f},
    wood{shell, "Wood click", .215, .73f}, glass{slat, "Ceramic slat", .252, .77f},
    inhale{lift, "Reverse kiln air", 1.055, .62f};

double decay(double t, double seconds) { return std::exp(-t / seconds); }

double sampleAt(Piece piece, double t, double side, double low, double band, double high)
{
    switch (piece)
    {
        case heel:
        {
            const double phase = 48.6 * t + 110. * .015 * (1. - decay(t, .015))
                                           + 196. * .0034 * (1. - decay(t, .0034));
            return std::tanh(1.55 * std::sin(turn * phase) * decay(t, .067)
                           + .21 * band * decay(t, .009) + .065 * high * decay(t, .0028));
        }
        case hand:
        {
            auto strike = [t](double delay, double time) { return t >= delay ? decay(t - delay, time) : 0.; };
            const double snap = .82 * strike(0., .011) + .66 * strike(.008, .009) + strike(.021, .039);
            const double body = .31 * std::sin(turn * (183. + side * 3.) * t)
                              + .17 * std::sin(turn * 427. * t);
            return std::tanh(.7 * snap * band + body * decay(t, .046) + .17 * high * snap);
        }
        case pin:
            return (.88 * high + .19 * std::sin(turn * (3164. + 35. * side) * t)) * decay(t, .0115);
        case brush:
            return (.48 * high + .31 * band + .12 * std::sin(turn * (3643. + 23. * side) * t))
                * decay(t, .072) * (.9 + .1 * std::cos(turn * (31. - side * 4.) * t));
        case shell:
            return std::tanh((.9 * std::sin(turn * (249. * t + 169. * .011 * (1. - decay(t, .011))))
                + .32 * std::sin(turn * (681. + 6. * side) * t)) * decay(t, .024)
                + (.88 * band + .12 * low) * decay(t, .006));
        case slat:
            return std::tanh((.76 * std::sin(turn * (579. + 4. * side) * t)
                + .38 * std::sin(turn * (956. - 7. * side) * t)) * decay(t, .032)
                + (.31 * high + .25 * std::sin(turn * 1633. * t)) * decay(t, .012));
        case lift:
        {
            const double w = inhale.duration - t;
            const double swell = std::min(1., t / .27) * decay(w, .34);
            return swell * (.57 * band + .12 * high + .28 * std::sin(turn * (153. * w + 44. * w * w))
                + .095 * std::sin(turn * ((389. + 8. * side) * w + 88. * w * w)));
        }
    }
    return 0.;
}

Result printSample(const File& folder, Sample sample)
{
    const int channels = sample.piece == heel ? 1 : 2;
    AudioBuffer<float> audio(channels, roundToInt(sample.duration * rate));
    uint32_t seed = 0x6ec80343u + uint32_t(sample.piece) * 0x23bdu;
    auto noise = [&] {
        seed ^= seed << 13;
        seed ^= seed >> 17;
        seed ^= seed << 5;
        return seed / 2147483648. - 1.;
    };
    std::array<double, 2> low{}, mid{}, high{};
    for (int i = 0; i < audio.getNumSamples(); ++i)
    {
        const auto t = i / rate;
        const auto common = noise();
        const auto edge = std::min({1., t / .00053, (audio.getNumSamples() - i) / 113.});
        for (int ch = 0; ch < channels; ++ch)
        {
            const double side = 2. * ch - 1.;
            const double input = .82 * common + .18 * noise();
            low[ch] += .038 * (input - low[ch]);
            mid[ch] += .27 * (input - mid[ch]);
            high[ch] += .59 * (input - high[ch]);
            audio.setSample(ch, i, float(edge * sampleAt(sample.piece, t, side, low[ch],
                mid[ch] - low[ch], input - high[ch])));
        }
    }
    audio.applyGain(sample.peak / audio.getMagnitude(0, audio.getNumSamples()));
    std::unique_ptr<OutputStream> file = folder.getChildFile(String(sample.name) + ".wav").createOutputStream();
    auto writer = WavAudioFormat().createWriterFor(file, AudioFormatWriterOptions().withSampleRate(rate)
        .withNumChannels(channels).withBitsPerSample(24));
    return writer && writer->writeFromAudioSampleBuffer(audio, 0, audio.getNumSamples()) && writer->flush()
        ? Result::ok() : Result::fail("Could not write " + String(sample.name));
}

Track channel(const char* type, const char* name, uint32_t tint, float gain, float pan = 0.f)
{
    auto track = makeTrack(type, name, 0);
    track.colour = Colour(tint);
    track.gain = gain;
    track.pan = pan;
    return track;
}

void hit(Track& track, Sample sample, double beat, float db, double fraction = 1.)
{
    Clip clip;
    const auto seconds = sample.duration * fraction;
    clip.name = sample.name;
    clip.file = String(kitPath) + "/" + sample.name + ".wav";
    clip.beat = beat;
    clip.length = seconds / beatSeconds;
    clip.gain.trimDb = db;
    clip.gain.fadeOut = {seconds - .009, seconds, FadeLaw::smooth, false, {}};
    track.clips.push_back(std::move(clip));
}

void voice(Track& track, PluginSlot slot)
{
    track.instrument = slot.identifier;
    track.instrumentPlugin = std::move(slot);
}

bool nameMacro(PluginSlot& slot)
{
    auto processor = createBuiltin("vector");
    auto* synth = dynamic_cast<VectorSynth*>(processor.get());
    MemoryBlock state;
    if (!synth || !state.fromBase64Encoding(slot.state) || state.isEmpty())
        return false;
    synth->setStateInformation(state.getData(), int(state.getSize()));
    synth->setMacroName(0, "Open the kiln");
    synth->getStateInformation(state);
    slot.state = state.toBase64Encoding();
    return true;
}

struct Chapter { const char* name; int first, end; uint32_t tint; };
constexpr Chapter chapters[]{
    {"First heat", 0, 8, 0xffae9a75}, {"Cycle the pins", 8, 24, 0xff83a3a3},
    {"Skin of the glass", 24, 32, 0xffad95ae}, {"Open the kiln", 32, 48, 0xffd19775},
    {"Light from the other side", 48, 72, 0xff8caa82}, {"Leave it turning", 72, 80, 0xff899ea6}
};

Clip phrase(const Chapter& chapter)
{
    Clip clip;
    clip.name = chapter.name;
    clip.beat = chapter.first * 4.;
    clip.length = (chapter.end - chapter.first) * 4.;
    return clip;
}

struct Step { double beat, length; int interval; float velocity; };
constexpr Step tread[]{{.524,.328,0,.91f}, {1.276,.149,0,.59f}, {1.561,.273,0,.83f},
    {2.559,.334,0,.92f}, {3.313,.176,3,.69f}, {3.603,.218,0,.75f}};
constexpr Step answer[]{{.532,.291,0,.87f}, {1.488,.264,0,.85f}, {2.298,.148,0,.62f},
    {2.571,.278,0,.91f}, {3.556,.288,-2,.76f}};
constexpr Step spare[]{{.524,.321,0,.83f}, {1.559,.278,0,.78f}, {2.56,.314,0,.86f}};
constexpr Step teeth[]{{.812,.185,0,.73f}, {1.863,.175,7,.66f}, {2.57,.333,5,.87f},
    {3.32,.184,3,.73f}};
constexpr Step sparks[]{{.557,.233,0,.83f}, {1.56,.219,0,.73f}, {2.302,.359,10,.85f},
    {3.558,.271,7,.78f}};
constexpr Step hook[]{{.547,.325,0,.83f}, {1.581,.158,0,.68f}, {2.56,.329,7,.89f},
    {3.326,.212,2,.70f}, {3.593,.277,3,.76f}};

template<size_t N>
void addSteps(Clip& clip, const Step (&pattern)[N], double at, double end, int root)
{
    for (const auto& step : pattern)
    {
        if (step.beat >= end - .01) break;
        clip.notes.push_back({root + step.interval, at + step.beat,
                              std::min(end - step.beat, step.length), step.velocity});
    }
}

void chord(Clip& clip, double beat, int shape, double length, float accent)
{
    static constexpr int notes[4][4]{{55, 62, 64, 66}, {55, 59, 62, 66},
                                     {54, 60, 64, 67}, {52, 59, 62, 66}};
    for (const auto& [index, offset] : std::array<std::pair<int, double>, 4>{{{0,0.}, {2,.012}, {1,.029}, {3,.045}}})
        clip.notes.push_back({notes[shape][index], beat + offset, length - offset, accent - .043f * index});
}

void cast(std::vector<Point>& lane, double beat, float gain)
{
    lane.insert(lane.end(), {{beat - .035, 0.f}, {beat - .004, gain}, {beat + .135, gain},
                             {beat + .277, 0.f}});
}
}

Result makeGlassKiln(const File& destination, Session& output, bool stereoStudy)
{
    if (destination.exists() && (!destination.isDirectory() || destination.getNumberOfChildFiles(File::findFilesAndDirectories)))
        return Result::fail("Choose an empty folder for Glass Kiln.");
    if (auto result = createLayout(destination); result.failed()) return result;
    const auto kit = destination.getChildFile(kitPath);
    if (auto result = kit.createDirectory(); result.failed()) return result;
    for (auto sample : {drum, backbeat, tick, open, wood, glass, inhale})
        if (auto result = printSample(kit, sample); result.failed()) return result;

    Session song;
    song.folder = destination;
    song.name = stereoStudy ? "Glass Kiln - Stereo Moves" : "Glass Kiln";
    song.loopEnabled = stereoStudy;
    song.bpm = bpm;
    song.bars = 80;
    song.songEnd = 320.;
    song.loopStart = 128.;
    song.loopEnd = 160.;
    song.exportTailSeconds = 2.4;
    song.master = .96f;
    auto kick = channel("audio", "Tamped kick", 0xffc1a37a, .82f);
    auto palms = channel("audio", "Double palms", 0xffb59a82, .49f);
    auto hats = channel("audio", "Sifting hats", 0xff8caeaa, .63f, -.07f);
    auto rim = channel("audio", "Wood offbeats", 0xffa9ad83, .46f, .09f);
    auto castings = channel("audio", "Clay answers", 0xff9ea9bc, .49f, .025f);
    auto air = channel("audio", "Kiln air", 0xff8ca3a8, .30f);
    auto root = channel("midi", "E floor", 0xff80aa92, 1.46f);
    auto saw = channel("midi", "Molten saw", 0xffd59b7e, 1.07f);
    auto keys = channel("midi", "Cooling keys", 0xffae95b8, 1.f);
    auto drumBus = channel("group", "Dry drums", 0xffb1997f, .96f);
    auto bassBus = channel("group", "Low rail", 0xff829783, .96f);
    auto left = channel("return", "Left-first echo", 0xff819fa8, .90f);
    auto right = channel("return", "Right-first echo", 0xffa992ad, .89f);
    auto room = channel("return", "Short reflection", 0xff7a9da0, .84f);

    voice(root, patch("vector", "Bass / Velvet Current", {{"voiceModel", 0}, {"voiceMode", 1}, {"oscAShape", 3},
        {"oscATune", 0}, {"oscAUnison", 1}, {"oscALevel", 100}, {"oscBShape", 2}, {"oscBTune", 0},
        {"oscBUnison", 1}, {"oscBLevel", 4.6f}, {"layerBLevel", 0}, {"cutoff", 164}, {"resonance", 0}, {"envAmount", 0},
        {"ampAttack", 7.4f}, {"ampDecay", 118}, {"ampSustain", 85}, {"ampRelease", 57}, {"lfoPitch", 0},
        {"lfoFilter", 0}, {"delayMix", 0}, {"output", -4.4f}}));
    voice(saw, patch("vector", "Motion / Accent Wings", {{"voiceModel", 1}, {"voiceMode", 1}, {"stackSub", 0},
        {"stackWidth", 22}, {"stackMix", 54}, {"stackDrive", 7.7f}, {"stackDetune", 17}, {"stackDetuneCurve", -15},
        {"stackHarmonyDepth", 8}, {"stackPhase", 29}, {"stackPM", 19}, {"stackRatio", 3}, {"rippleWheelDepth", 0},
        {"cutoff", 244}, {"resonance", 33}, {"envAmount", 23}, {"filterAttack", 7}, {"filterDecay", 147},
        {"filterSustain", 26}, {"ampAttack", 4.6f}, {"ampDecay", 209}, {"ampSustain", 49}, {"ampRelease", 133},
        {"layerBLevel", stereoStudy ? 26.f : 7.f}, {"layerBCutoff", 607}, {"layerBResonance", 22}, {"layerBEnvAmount", 7.1f},
        {"layerBFilterSlope", 1}, {"layerBFilterDrive", 4.8f}, {"layerBFilterKeyTrack", 38},
        {"layerBFilterEnvVelocity", 59}, {"layerBPhaseScatter", 19}, {"layerBPitchDrift", 3},
        {"oscCShape", 0}, {"oscCTune", 12}, {"oscCUnison", 5}, {"oscCDetune", 13}, {"oscCWidth", 85},
        {"oscCLevel", 84}, {"oscDLevel", 12}, {"oscDShape", 2}, {"oscDTune", 0}, {"layerBAmpAttack", 16},
        {"layerBAmpSustain", 57}, {"layerBAmpRelease", 131}, {"layerBNoise", 4.7f}, {"layerBNoiseColour", 42},
        {"macro1Curve", 17}, {"voiceLfoSync", 9}, {"voiceLfoAnchor", 1}, {"voiceLfoPhase", 47},
        {"route1MacroSource", 1}, {"route1Target", 0}, {"route1Depth", 68},
        {"route2MacroSource", 1}, {"route2Target", 7}, {"route2Depth", 69},
        {"route3MacroSource", 1}, {"route3Target", 10}, {"route3Depth", 85},
        {"route4Source", 13}, {"route4Target", 7}, {"route4Depth", 16},
        {"route5Source", 13}, {"route5Target", 10}, {"route5Depth", 10},
        {"lfoPitch", 0}, {"lfoFilter", 0}, {"delayMix", 0}, {"output", -8.2f}}));
    voice(keys, patch("vector", "Bass / Velvet Current", {{"voiceModel", 0}, {"voiceMode", 0}, {"oscAShape", 2},
        {"oscATune", 0}, {"oscAUnison", 3}, {"oscALevel", 87}, {"oscADetune", 7}, {"oscAWidth", 46},
        {"oscBShape", 0}, {"oscBTune", 12}, {"oscBUnison", 4}, {"oscBLevel", 23}, {"oscBDetune", 14},
        {"oscBWidth", 62}, {"layerBLevel", 0}, {"cutoff", 781}, {"resonance", 19}, {"envAmount", 18},
        {"layerAFilterEnvVelocity", 77}, {"layerAFilterDrive", 4.2f}, {"layerAFilterKeyTrack", 29},
        {"layerAPitchDrift", 3.7f}, {"layerAPhaseScatter", 18}, {"layerANoise", 7.4f}, {"layerANoiseColour", 38},
        {"filterAttack", 21}, {"filterDecay", 182}, {"filterSustain", 27}, {"ampAttack", 13}, {"ampDecay", 280},
        {"ampSustain", 24}, {"ampRelease", 325}, {"lfoPitch", 0}, {"lfoFilter", 0}, {"delayMix", 0}, {"output", -10.9f}}));
    if (!nameMacro(saw.instrumentPlugin)) return Result::fail("Could not prepare Molten saw.");

    kick.inserts = {patch("transient", "Tight Kick", {{"attack", 1.6f}, {"body", -3.8f}, {"mix", 58}})};
    hats.inserts = {patch("pendulum", "Hat chase", {{"depth", 19}, {"anchor", 1}, {"anchorHz", 280}, {"swing", 59}})};
    rim.inserts = {patch("crusher", "Dusty percussion", {{"bits", 12}, {"rate", 13700}, {"tone", 4870}, {"mix", 12}})};
    air.inserts = {patch("flanger", "Quarter relay", {{"depth", 1.6f}, {"feedback", 19}, {"mix", 23},
        {"stereoPhase", -108}, {"stereoAlternate", 0}, {"spread", 0}, {"wetLowCut", 410}})};
    keys.inserts = {patch("chorus", "Half-note sway", {{"depth", 2.9f}, {"lowCut", 151}, {"mix", 37},
        {"stereoPhase", 124}, {"stereoAlternate", 0}, {"spread", 53}, {"wetWidth", 135}, {"wetWidthAnchor", 260}})};
    drumBus.inserts = {patch("compressor", "", {{"threshold", -15}, {"ratio", 1.7f}, {"attack", 19},
        {"release", 91}, {"detectorMode", 1}, {"mix", 38}}),
        patch("saturator", "Drum Weight", {{"voicing", 1}, {"drive", 9}, {"bias", 0}, {"tone", -.8f}, {"mix", 27}, {"match", 1}})};
    bassBus.inserts = {patch("pulse-duck", "Kick Room", {{"depth", 4.7f}, {"attack", 2.1f}, {"hold", 8},
        {"recovery", 152}, {"shape", 28}, {"threshold", -29}})};
    bassBus.inserts.front().sidechainTrackId = kick.id;
    left.inserts = {patch("echo", "Dotted bounce", {{"sync", 1}, {"division", 4}, {"pingPong", 1}, {"firstSide", 0},
        {"swing", 64.2f}, {"feedback", 37}, {"lowCut", 195}, {"highCut", 4680}, {"duckSource", 1}, {"ducking", 5.2f},
        {"duckAttackMs", 15}, {"duckRelease", 176}, {"width", 100}, {"mix", 100}, {"diffusion", 23}, {"bassMonoHz", 235}})};
    right.inserts = {patch("echo", "Dotted bounce", {{"sync", 1}, {"division", 4}, {"pingPong", 1}, {"firstSide", 1},
        {"swing", 61.3f}, {"feedback", 42}, {"lowCut", 195}, {"highCut", 5590}, {"duckSource", 1}, {"ducking", 5.2f},
        {"duckAttackMs", 15}, {"duckRelease", 176}, {"width", 100}, {"mix", 100}, {"diffusion", 34}, {"bassMonoHz", 235}})};
    left.inserts.front().sidechainTrackId = right.inserts.front().sidechainTrackId = kick.id;
    room.inserts = {patch("reverb", "Vocal plate", {{"predelay", 42}, {"decay", 1.04f}, {"size", 33},
        {"diffusion", 78}, {"bass", .56f}, {"air", .68f}, {"lowCross", 409}, {"highCross", 5630},
        {"motion", 16}, {"balance", stereoStudy ? 64.f : 36.f}, {"width", 111}, {"earlyPan", -11}, {"mix", 100},
        {"ducking", 7}, {"duckRelease", 176}, {"duckSource", 1}, {"detectorHP", 163}})};
    room.inserts.front().sidechainTrackId = kick.id;
    song.masterInserts = {patch("compressor", "", {{"threshold", -13.5f}, {"ratio", 1.55f}, {"attack", 31},
        {"release", 102}, {"detectorMode", 1}, {"mix", 37}})};
    song.masterPostFx = {patch("limiter", "", {{"drive", 4.1f}, {"truePeak", 1}, {"ceiling", -1.05f},
        {"release", 111}, {"releaseMode", 1}})};
    for (const auto* part : {&root, &saw, &keys})
        if (part->instrumentPlugin.state.isEmpty()) return Result::fail("Could not prepare " + part->name);
    for (const auto* track : {&kick, &hats, &rim, &air, &keys, &drumBus, &bassBus, &left, &right, &room})
        for (const auto& insert : track->inserts)
            if (insert.state.isEmpty()) return Result::fail("Could not prepare the effect on " + track->name);
    if (song.masterInserts.front().state.isEmpty() || song.masterPostFx.front().state.isEmpty())
        return Result::fail("Could not prepare the Glass Kiln master.");

    for (auto* track : {&kick, &palms, &hats, &rim, &castings, &air}) track->outputId = drumBus.id;
    root.outputId = saw.outputId = bassBus.id;
    palms.sends.push_back({room.id, .08f});
    keys.sends.push_back({room.id, .63f});
    air.sends.push_back({room.id, .33f});
    saw.sends.push_back({room.id, .025f});
    std::vector<Point> leftSends{{0., 0.f}}, rightSends{{0., 0.f}}, roomBalance{{0., .5f}};
    std::vector<sendThrows::Window> stereoThrows;

    for (size_t section = 0; section < std::size(chapters); ++section)
    {
        const auto& chapter = chapters[section];
        song.sections.push_back({Uuid().toString(), chapter.name, chapter.first * 4., Colour(chapter.tint)});
        auto low = phrase(chapter), molten = phrase(chapter), cooling = phrase(chapter);
        for (int bar = chapter.first; bar < chapter.end; ++bar)
        {
            const auto beat = bar * 4., local = (bar - chapter.first) * 4.;
            const bool still = section == 2 && bar < 30;
            const bool drop = section == 3 || section == 4;
            const bool exit = section == 5;
            const bool stop = bar == chapter.end - 1;
            const bool leftTurn = bar % 2 == 0;
            if (!still)
                for (int q = 0; q < (stop && !exit ? 3 : 4); ++q)
                    hit(kick, drum, beat + q, q == 0 ? 0.f : -.4f, .88);
            if (bar >= 2 && bar < 77 && (!still || bar == 28))
            {
                hit(palms, backbeat, beat + 1.019, -3.6f, .89);
                if (!stop) hit(palms, backbeat, beat + 3.011, -2.3f);
                if (drop && bar % 4 == 2) hit(palms, backbeat, beat + 3.759, -16.f, .48);
            }
            constexpr double chatter[]{.276, .543, .809, 1.286, 1.799, 2.291, 2.558, 3.294, 3.784};
            for (size_t i = 0; i < std::size(chatter); ++i)
            {
                if ((bar < 4 && i % 3 != 1) || (still && i % 3 != 2) || (stop && i > 6) ||
                    (exit && bar > 75 && i % 2 == 0) || (!leftTurn && i == 5))
                    continue;
                const auto offset = .0018 * ((bar + i) % 4);
                hit(hats, tick, beat + chatter[i] + offset, i % 3 == 2 ? -5.2f : -9.1f);
            }
            if ((drop || (bar >= 10 && leftTurn && !still)) && !stop)
                hit(hats, open, beat + (leftTurn ? 2.539 : 1.54), -9.8f, .81);
            if (bar >= 2 && bar < 78 && !still)
            {
                const auto delay = leftTurn ? .793 : 1.316;
                hit(rim, wood, beat + delay, -5.2f, .86);
                if (!stop) hit(rim, wood, beat + (leftTurn ? 2.308 : 3.079), -8.7f, .64);
                if (drop && bar % 4 == 1) hit(rim, wood, beat + 2.765, -12.8f, .61);
            }
            if ((bar >= 6 && bar < 75) && (drop || bar % 4 >= 2 || still))
            {
                const auto gesture = beat + (stop ? 2.821 : 3.173);
                hit(castings, glass, gesture, drop ? -4.4f : -7.4f, .94);
                if (stereoStudy && bar >= 32 && bar < 40)
                    stereoThrows.push_back({castings.id, {gesture - .027, gesture + .238}});
                else
                    cast(leftTurn ? leftSends : rightSends, gesture, leftTurn ? .65f : .66f);
                if (drop && bar % 8 == 5) hit(castings, glass, beat + .742, -15.f, .54);
            }
            if (bar == 7 || bar == 23 || bar == 31 || bar == 47 || bar == 63 || (still && bar % 2 == 1))
                hit(air, inhale, beat + (stop ? 1.65 : 1.449), still ? -3.9f : -8.9f);
            if (bar >= 2 && bar < 77 && !still)
            {
                const int note = bar % 16 == 15 && drop ? 33 : 28;
                const auto end = stop && !exit ? 2.94 : 4.;
                if (bar < 8 || stop || exit || bar % 8 == 4) addSteps(low, spare, local, end, note);
                else if (leftTurn) addSteps(low, tread, local, end, note);
                else addSteps(low, answer, local, end, note);
                if (drop && leftTurn) addSteps(molten, hook, local, end, note + 12);
                else if (drop || (bar >= 12 && bar % 4 == 3 && !exit)) addSteps(molten, sparks, local, end, note + 12);
                else if (bar >= 6 && (!leftTurn || exit)) addSteps(molten, teeth, local, end, note + 12);
            }
            if ((still && leftTurn) || (drop && !leftTurn) || (bar >= 16 && bar < 24 && bar % 4 == 2))
            {
                const auto colour = (bar / 2) % 4;
                const auto start = local + (still ? .779 : 1.811);
                chord(cooling, start, colour, still ? 1.18 : .684, still ? .78f : .63f);
                if (still && bar % 4 == 2) chord(cooling, local + 2.53, (colour + 1) % 4, .66, .60f);
                const auto entry = beat + (still ? .779 : 1.811);
                const bool favourLeft = (bar / 2) % 2 == 0;
                roomBalance.insert(roomBalance.end(), {{entry - .14, .5f},
                    {entry - .04, favourLeft ? .08f : .94f}, {entry + .26, favourLeft ? .11f : .91f},
                    {entry + 1.02, favourLeft ? .72f : .29f}, {entry + 1.45, .5f}});
            }
        }
        for (auto [track, clip] : {std::pair{&root, &low}, std::pair{&saw, &molten}, std::pair{&keys, &cooling}})
            if (!clip->notes.empty()) track->clips.push_back(std::move(*clip));
    }
    castings.sends.push_back({left.id, 0.f, false, true, std::move(leftSends)});
    castings.sends.push_back({right.id, 0.f, false, true, std::move(rightSends)});
    keys.sends.front().balanceAutomation = std::move(roomBalance);
    if (!factorySound::lane(saw, saw.instrumentPlugin, "macro1",
        {{0, 0}, {25, 0}, {40, 17}, {65, 26}, {88, 42}, {95.8, 3}, {119.7, 14}, {128, 17},
         {143.5, 64, Interpolation::bezier, .34f, .69f}, {152.5, 96}, {159.8, 34},
         {175, 64}, {186, 78}, {191.9, 26}, {204, 61}, {218, 88}, {223.8, 19}, {237, 64},
         {251, 81}, {255.8, 20}, {267, 76}, {282, 56}, {289, 28}, {307, 0}, {320, 0}}) ||
        !factorySound::lane(saw, saw.instrumentPlugin, "stackDetuneCurve",
        {{0, -15}, {96, -19}, {128, -47}, {143, 18}, {151, 61}, {159, 43}, {174, -20}, {185, 53},
         {201, -44}, {218, 64}, {235, -14}, {251, 59}, {265, -23}, {286, 13}, {307, -15}, {320, -15}}))
        return Result::fail("Could not bind the Molten saw motion.");

    song.tracks = {std::move(kick), std::move(palms), std::move(hats), std::move(rim), std::move(castings),
        std::move(air), std::move(root), std::move(saw), std::move(keys), std::move(drumBus), std::move(bassBus),
        std::move(left), std::move(right), std::move(room)};
    if (stereoStudy)
    {
        auto& lead = song.tracks[7];
        auto& shortRoom = song.tracks[13];
        if (!factorySound::lane(lead, lead.instrumentPlugin, "layerBFilterPoleMorph",
              {{0, 0}, {128, 0}, {133, 20}, {143, 57, Interpolation::bezier, .29f, .72f},
               {153, 98}, {158, 91}, {161, 18}, {165, 0}}) ||
            !factorySound::lane(shortRoom, shortRoom.inserts.front(), "lateWidth",
              {{0, 100}, {128, 49}, {133, 40}, {142, 141, Interpolation::bezier, .24f, .76f},
               {151, 149}, {157, 125}, {160, 100}}))
            return Result::fail("Could not prepare the filter morph and late width lanes.");
        auto offset = channel("return", "Offset echo", 0xff89adb2, .90f);
        offset.inserts = {patch("echo", "Dotted bounce", {{"dualClock", 1}, {"dualFree", 1}, {"pingPong", 0},
            {"leftTimeMs", 103}, {"rightTimeMs", 171}, {"crossfeed", 88}, {"feedback", 39},
            {"lowCut", 191}, {"highCut", 5210}, {"width", 100}, {"mix", 100}, {"diffusion", 0},
            {"duckSource", 1}, {"ducking", 4.3f}, {"duckAttackMs", 16}, {"duckRelease", 179}, {"bassMonoHz", 178}})};
        if (offset.inserts.front().state.isEmpty())
            return Result::fail("Could not prepare Offset echo.");
        offset.inserts.front().sidechainTrackId = song.tracks.front().id;
        const auto id = offset.id;
        song.tracks.push_back(std::move(offset));
        bool routeAdded = false;
        if (auto result = sendThrows::write(song, stereoThrows, id, 0., .56f, routeAdded, -.96f); result.failed())
            return result;
    }
    const auto midi = destination.getChildFile("Sources/MIDI");
    if (auto result = exportMidiArrangement(song, midi.getChildFile("Glass Kiln - score.mid")); result.failed()) return result;
    for (int index : {6, 7, 8})
        if (auto result = exportMidi(song, index, midi.getChildFile(song.tracks[size_t(index)].name + ".mid")); result.failed()) return result;
    std::vector<productionNotes::Lesson> lessons{
        {"A low note and a dry heel", "Hear how the first bass note appears behind the mono kick. The dry kick also keys the bass bus recovery.",
         3, 8, {"Tamped kick", "E floor", "Low rail"}, "Low rail", 0, "recovery"},
        {"The wood lands between", "The wood clicks use different pickup positions in even and odd bars. Sifting hats add a quieter shuffle while Pendulum moves their upper edge.",
         9, 16, {"Tamped kick", "Sifting hats", "Wood offbeats"}, "Sifting hats", 0, "swing"},
        {"A room with no heel", "Orbit widens the upper wet signal on the cooling chords. Their Short reflection send moves across the speakers independently of their dry pan.",
         25, 30, {"Cooling keys", "Kiln air", "Short reflection"}, "Cooling keys", 0, "wetWidthAnchor"},
        {"Open the kiln", "The molten line moves independently of the E floor. Its Open the kiln lane changes filter, unison and layer level through the same notes.",
         33, 40, {"Molten saw", "E floor", "Tamped kick"}, "Molten saw", -1, "macro1"},
        {"Start on the other speaker", "Successive clay hits go to different Echo returns. Each starts on a different speaker and swings toward the other. Bass mono centers the bottom of each wet repeat.",
         33, 40, {"Clay answers", "Left-first echo", "Right-first echo"}, "Right-first echo", 0, "firstSide"},
        {"A quieter handoff", "The last pocket keeps the heel, pulls out the wide notes and lets the saw cool down over its shorter answers.",
         73, 78, {"Molten saw", "Tamped kick", "E floor"}, "Molten saw", -1, "stackDetuneCurve"}
    };
    if (stereoStudy)
    {
        lessons[2] = {"Move the late room", "The Late width envelope opens the tail while the early reflections stay in place.",
                      33, 40, {"Cooling keys", "Short reflection"}, "Short reflection", 0, "lateWidth"};
        lessons[3] = {"Open the saw filter", "Layer B starts at 24 dB per octave. Slope morph opens the cutoff toward 12 dB as the saw rises above the E floor.",
                      33, 40, {"Molten saw", "E floor"}, "Molten saw", -1, "layerBFilterPoleMorph"};
        lessons[4] = {"Throw into two clocks", "Alternating send balance feeds Offset echo. The left and right times begin 103 and 171 ms after the hit, and feedback crosses between them.",
                      33, 40, {"Clay answers", "Offset echo"}, "Offset echo", 0, "leftTimeMs"};
    }
    const auto summary = stereoStudy
        ? "An eight-bar study in alternating send balance, stereo reverb tails and an opening saw filter."
        : "An 80-bar minimal tech-house track at 126 BPM. A dry, shuffling drum pocket carries an E bass and a widening saw. The clay answers alternate speakers.";
    if (auto result = productionNotes::publish(song, summary, lessons); result.failed()) return result;
    if (auto result = saveSession(song); result.failed()) return result;
    output = std::move(song);
    return Result::ok();
}
}
