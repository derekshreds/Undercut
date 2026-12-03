#include "PressureLock.h"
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
constexpr double bpm = 128., secondsPerBeat = 60. / bpm, rate = 48000.;
constexpr auto media = "Sources/Audio/Pressure kit";
struct Sample { const char* name; double seconds; };
constexpr Sample kick{"Pneumatic", .43}, closedA{"Pedal A", .12}, closedB{"Pedal B", .12},
    openHat{"Washer A", .42}, palms{"Palm B", .44}, joint{"Ceramic joint", .28}, valve{"Pressure leak", .66};

Result renderStrike(const File& dir, Sample sample, bool air)
{
    AudioBuffer<float> block(2, roundToInt(sample.seconds * rate));
    constexpr auto tau = MathConstants<double>::twoPi;
    uint32_t seed = air ? 0x2a68f1bdu : 0xb92f8e57u;
    auto noise = [&] {
        seed ^= seed << 13;
        seed ^= seed >> 17;
        seed ^= seed << 5;
        return seed / 2147483648. - 1.;
    };
    std::array<double, 2> bass{}, treble{};
    for (int frame = 0; frame < block.getNumSamples(); ++frame)
    {
        const auto t = frame / rate;
        const auto common = noise();
        for (size_t ch = 0; ch < bass.size(); ++ch)
        {
            const auto wave = common * .78 + noise() * .22;
            bass[ch] += (.073 + .005 * ch) * (wave - bass[ch]);
            treble[ch] += (.46 + .033 * ch) * (wave - treble[ch]);
            const auto burst = (treble[ch] - bass[ch]) * std::exp(-t / (air ? .15 : .016));
            const auto ring = std::sin(tau * (473. + 8. * ch) * t) * std::exp(-t / .024) +
                .39 * std::sin(tau * (1217. - 11. * ch) * t) * std::exp(-t / .015) +
                .17 * std::sin(tau * (2197. + 17. * ch) * t) * std::exp(-t / .008);
            const auto flutter = .68 + .32 * std::cos(tau * (22. + ch) * t);
            const auto envelope = std::min(1., t / (air ? .046 : .0011)) *
                                  std::min(1., (block.getNumSamples() - frame) / 180.);
            const auto signal = air ? burst * flutter + .075 * ring : .52 * ring + .91 * burst;
            block.setSample(int(ch), frame, float(envelope * std::tanh(signal)));
        }
    }
    block.applyGain(.74f / block.getMagnitude(0, block.getNumSamples()));
    std::unique_ptr<OutputStream> stream = dir.getChildFile(String(sample.name) + ".wav").createOutputStream();
    auto writer = WavAudioFormat().createWriterFor(stream, AudioFormatWriterOptions().withSampleRate(rate)
        .withNumChannels(2).withBitsPerSample(24));
    return writer && writer->writeFromAudioSampleBuffer(block, 0, block.getNumSamples()) && writer->flush()
        ? Result::ok() : Result::fail("Could not write " + String(sample.name));
}

Track strip(const char* type, const char* label, uint32_t colour, float gain, float pan = 0.f)
{
    auto t = makeTrack(type, label, 0);
    t.colour = Colour(colour);
    t.gain = gain;
    t.pan = pan;
    return t;
}

void hit(Track& t, Sample sample, double at, float gain, double fraction)
{
    Clip c;
    const auto seconds = sample.seconds * fraction;
    c.name = sample.name;
    c.file = String(media) + "/" + sample.name + ".wav";
    c.beat = at;
    c.length = seconds / secondsPerBeat;
    c.gain.trimDb = gain;
    c.gain.fadeOut = {seconds - .007, seconds, FadeLaw::smooth, false, {}};
    t.clips.push_back(std::move(c));
}

void setVoice(Track& t, PluginSlot state)
{
    t.instrument = state.identifier;
    t.instrumentPlugin = std::move(state);
}

bool nameMacro(PluginSlot& state)
{
    const auto processor = createBuiltin("vector");
    auto* synth = dynamic_cast<VectorSynth*>(processor.get());
    MemoryBlock bytes;
    if (!synth || !bytes.fromBase64Encoding(state.state) || bytes.isEmpty())
        return false;
    synth->setStateInformation(bytes.getData(), int(bytes.getSize()));
    synth->setMacroName(0, "Reach");
    synth->getStateInformation(bytes);
    state.state = bytes.toBase64Encoding();
    return true;
}

struct Section { const char* name; int first, end; uint32_t colour; };
constexpr Section sections[]{
    {"Intake", 0, 8, 0xff829e98}, {"Room tone", 8, 24, 0xff9e9984}, {"Under pressure", 24, 40, 0xffa38eb1},
    {"Reach", 40, 64, 0xffc69878}, {"Second rise", 64, 80, 0xff82a9b5}, {"Let go", 80, 88, 0xff8b98a7}};

Clip phrase(const Section& s)
{
    Clip c;
    c.name = s.name;
    c.beat = s.first * 4.;
    c.length = (s.end - s.first) * 4.;
    return c;
}

struct NoteHit { double beat, length; int offset; float velocity; };
constexpr NoteHit pocketA[]{{.515,.296,0,.88f}, {.822,.146,0,.67f}, {1.638,.251,0,.87f},
    {2.535,.315,0,.90f}, {3.157,.176,0,.62f}, {3.574,.254,0,.80f}};
constexpr NoteHit pocketB[]{{.486,.31,0,.91f}, {1.281,.15,0,.66f}, {1.572,.29,0,.86f},
    {2.28,.161,3,.65f}, {2.568,.265,0,.89f}, {3.533,.228,-2,.72f}};
constexpr NoteHit pocketC[]{{.535,.32,0,.86f}, {1.556,.233,0,.76f}, {2.553,.347,0,.88f}};

template<size_t N>
void bassline(Clip& floor, Clip& saw, const NoteHit (&pattern)[N], double at, double limit, int root, bool lift)
{
    for (const auto& step : pattern)
    {
        if (step.beat >= limit)
            break;
        const auto length = std::min(step.length, limit - step.beat);
        floor.notes.push_back({root + step.offset, at + step.beat, length, step.velocity});
        if (step.velocity > .72f)
            saw.notes.push_back({root + step.offset + 12, at + step.beat + .005,
                                 std::min(lift ? length * 1.22 : length * .81, limit - step.beat),
                                 step.velocity * .93f});
    }
}

constexpr std::array<std::array<int, 5>, 4> changes{{
    {{53, 56, 63, 67, 72}}, {{49, 56, 60, 63, 65}}, {{56, 60, 65, 68, 75}}, {{51, 58, 65, 70, 72}}}};
void chord(Clip& part, double beat, int harmony, double duration)
{
    constexpr size_t roll[]{0, 2, 1, 4, 3};
    for (size_t n = 0; n < std::size(roll); ++n)
        part.notes.push_back({changes[size_t(harmony)][roll[n]], beat + n * .013,
                              duration * (1. - n * .049), .68f - n * .044f});
}

PluginSlot throwDelay(bool right)
{
    return patch("echo", "Dotted bounce", {{"timeMs", 234.38f}, {"sync", 1}, {"division", 4}, {"pingPong", 1},
        {"firstSide", right ? 1.f : 0.f}, {"swing", 63.5f}, {"feedback", 39}, {"lowCut", 313},
        {"highCut", 4780}, {"ducking", 3.7f}, {"duckRelease", 194}, {"width", 100}, {"mix", 100}});
}

void sendThrow(std::vector<Point>& points, double at, float level)
{
    points.insert(points.end(), {{at - .047, 0.f}, {at - .004, level}, {at + .24, level}, {at + .32, 0.f}});
}
}

Result makePressureLock(const File& destination, Session& output)
{
    if (destination.exists() && (!destination.isDirectory() ||
        destination.getNumberOfChildFiles(File::findFilesAndDirectories)))
        return Result::fail("Choose an empty folder for Pressure Lock.");
    if (auto r = createLayout(destination); r.failed())
        return r;
    const auto kit = destination.getChildFile(media);
    if (auto r = counterweight::printKit(kit); r.failed())
        return r;
    for (auto sample : {joint, valve})
        if (auto r = renderStrike(kit, sample, sample.seconds > .5); r.failed())
            return r;

    Session s;
    s.folder = destination;
    s.name = "Pressure Lock";
    s.bpm = bpm;
    s.bars = 88;
    s.songEnd = 352.;
    s.loopStart = 160.;
    s.loopEnd = 192.;
    s.exportTailSeconds = 2.85;
    s.master = .95f;

    auto heel = strip("audio", "Pressure kick", 0xffb49180, .83f);
    auto clap = strip("audio", "Closed palms", 0xffc2958c, .47f);
    auto hats = strip("audio", "Tin ribs", 0xff8fa99c, .53f, -.11f);
    auto rolls = strip("audio", "Ceramic joints", 0xffa9a08a, .60f, .04f);
    auto vents = strip("audio", "Bleed valve", 0xff879ab2, .36f, -.12f);
    auto bottom = strip("midi", "F floor", 0xff78a795, 1.45f);
    auto reach = strip("midi", "Reach saw", 0xffd39e73, 1.31f);
    auto keys = strip("midi", "Airlock chords", 0xffa190c7, 1.02f);
    auto light = strip("midi", "Overhead tone", 0xff90a2bf, .69f);
    auto drum = strip("group", "Frame", 0xffaa9081, .97f);
    auto bass = strip("group", "Seal", 0xff809c83, 1.04f);
    auto left = strip("return", "West reflection", 0xff7c9ead, .83f);
    auto right = strip("return", "East reflection", 0xffb288ab, .83f);
    auto plate = strip("return", "Airlock plate", 0xff8196ad, .91f);

    setVoice(bottom, patch("vector", "Bass / Velvet Current", {{"oscAShape", 3}, {"oscATune", 0},
        {"oscAUnison", 1}, {"oscALevel", 100}, {"oscBLevel", 0}, {"layerBLevel", 0}, {"cutoff", 151},
        {"resonance", 0}, {"envAmount", 0}, {"ampAttack", 8}, {"ampDecay", 127}, {"ampSustain", 89},
        {"ampRelease", 68}, {"lfoPitch", 0}, {"lfoFilter", 0}, {"delayMix", 0}, {"output", -4.6f}}));
    setVoice(reach, patch("vector", "Motion / Accent Wings", {{"voiceMode", 1}, {"cutoff", 205},
        {"resonance", 28}, {"envAmount", 15}, {"filterAttack", 5.2f}, {"filterDecay", 153}, {"filterSustain", 27},
        {"ampAttack", 7}, {"ampSustain", 62}, {"ampRelease", 121}, {"stackMix", 65}, {"stackDrive", 6.8f},
        {"stackSub", 0}, {"stackDetune", 12}, {"stackWidth", 16}, {"stackHarmonyDepth", 14}, {"rippleWheelDepth", 0},
        {"layerBLevel", 7}, {"layerBCutoff", 472}, {"layerBResonance", 23}, {"layerBEnvAmount", 4.1f},
        {"layerBFilterSlope", 1}, {"layerBFilterKeyTrack", 43}, {"layerBPitchDrift", 5.2f}, {"layerBPhaseScatter", 45},
        {"oscCShape", 0}, {"oscCTune", 12}, {"oscCUnison", 7}, {"oscCDetune", 17}, {"oscCWidth", 90},
        {"oscCLevel", 84}, {"oscDShape", 2}, {"oscDTune", 0}, {"oscDLevel", 18}, {"layerBNoise", 4.2f},
        {"layerBNoiseColour", 38}, {"layerBAmpAttack", 17}, {"layerBAmpSustain", 79}, {"layerBAmpRelease", 158},
        {"macro1Curve", 23}, {"voiceLfoSync", 8}, {"voiceLfoAnchor", 1}, {"voiceLfoPhase", 112},
        {"route1MacroSource", 1}, {"route1Target", 0}, {"route1Depth", 48},
        {"route2MacroSource", 1}, {"route2Target", 7}, {"route2Depth", 73},
        {"route3MacroSource", 1}, {"route3Target", 10}, {"route3Depth", 96},
        {"route4Source", 13}, {"route4Target", 7}, {"route4Depth", 14},
        {"route5Source", 13}, {"route5Target", 10}, {"route5Depth", 9},
        {"lfoPitch", 0}, {"lfoFilter", 0}, {"delayMix", 0}, {"output", -6.6f}}));
    if (!nameMacro(reach.instrumentPlugin))
        return Result::fail("Could not prepare the Reach saw.");
    setVoice(keys, patch("vector", "Bass / Velvet Current", {{"voiceModel", 0}, {"voiceMode", 0},
        {"oscAShape", 0}, {"oscATune", 0}, {"oscALevel", 73}, {"oscAUnison", 3}, {"oscAWidth", 61},
        {"oscADetune", 11}, {"oscBShape", 2}, {"oscBTune", 12}, {"oscBLevel", 21}, {"oscBUnison", 2},
        {"layerBLevel", 0}, {"cutoff", 568}, {"resonance", 25}, {"envAmount", 18}, {"filterAttack", 19},
        {"filterDecay", 212}, {"filterSustain", 26}, {"ampAttack", 23}, {"ampDecay", 233}, {"ampSustain", 31},
        {"ampRelease", 265}, {"layerAPhaseScatter", 31}, {"layerAPitchDrift", 3.4f}, {"layerAFilterKeyTrack", 55},
        {"layerANoise", 4.1f}, {"layerANoiseColour", 38}, {"lfoPitch", 0}, {"lfoFilter", 1.4f}, {"delayMix", 0},
        {"output", -8.4f}}));
    setVoice(light, patch("vector", "Bass / Velvet Current", {{"voiceModel", 0}, {"voiceMode", 0}, {"oscAShape", 2},
        {"oscATune", 0}, {"oscALevel", 46}, {"oscAUnison", 4}, {"oscAWidth", 78}, {"oscADetune", 9},
        {"oscBLevel", 0}, {"layerBLevel", 0}, {"filterMode", 1}, {"cutoff", 813}, {"resonance", 24},
        {"layerANoise", 17}, {"layerANoiseColour", 29}, {"layerAPitchDrift", 4.3f}, {"layerAPhaseScatter", 22},
        {"ampAttack", 325}, {"ampDecay", 711}, {"ampSustain", 55}, {"ampRelease", 612},
        {"lfoPitch", 0}, {"lfoFilter", 3.1f}, {"delayMix", 0}, {"output", -13.f}}));

    heel.inserts = {patch("transient", "Tight Kick", {{"attack", 2.2f}, {"body", -5}, {"mix", 69}})};
    rolls.inserts = {patch("crusher", "Dusty percussion", {{"bits", 12}, {"rate", 10700}, {"tone", 4850},
        {"mix", 15}, {"smooth", 41}})};
    vents.inserts = {patch("flanger", "Quarter relay", {{"depth", 1.8f}, {"feedback", 17}, {"mix", 26},
        {"stereoPhase", -92}, {"stereoAlternate", 0}, {"spread", 0}, {"wetLowCut", 245}})};
    keys.inserts = {patch("chorus", "Half-note sway", {{"depth", 2.8f}, {"stereoPhase", 108}, {"stereoAlternate", 0},
        {"spread", 0}, {"lowCut", 330}, {"tone", 6900}, {"mix", 37}, {"wetWidth", 100}})};
    drum.inserts = {patch("compressor", "", {{"threshold", -15}, {"ratio", 1.5f}, {"attack", 23}, {"release", 106},
        {"detectorMode", 1}, {"mix", 52}}), alloyColours::roundedDrums()};
    bass.inserts = {patch("pulse-duck", "Kick Room", {{"depth", 5.1f}, {"attack", 1.6f}, {"hold", 10}, {"recovery", 171},
        {"shape", 25}, {"threshold", -28}}), alloyColours::valveRail()};
    bass.inserts[0].sidechainTrackId = heel.id;
    left.inserts = {throwDelay(false)};
    right.inserts = {throwDelay(true)};
    plate.inserts = {patch("reverb", "Vocal plate", {{"predelay", 88}, {"preDelaySync", 3}, {"decay", 2.18f},
        {"size", 42}, {"diffusion", 88}, {"bass", .69f}, {"air", .64f}, {"lowCross", 389}, {"highCross", 6300},
        {"motion", 16}, {"balance", 82}, {"width", 112}, {"mix", 100}, {"ducking", 9.8f}, {"duckRelease", 253}})};
    s.masterInserts = {patch("compressor", "", {{"threshold", -14}, {"ratio", 1.4f}, {"attack", 34},
        {"release", 108}, {"detectorMode", 1}, {"mix", 30}})};
    s.masterPostFx = {patch("limiter", "", {{"drive", 3.7f}, {"truePeak", 1}, {"ceiling", -1}, {"release", 104}})};
    for (const auto* t : {&bottom, &reach, &keys, &light})
        if (t->instrumentPlugin.state.isEmpty())
            return Result::fail("Could not prepare " + t->name);
    for (const auto* t : {&heel, &rolls, &vents, &keys, &drum, &bass, &left, &right, &plate})
        for (const auto& fx : t->inserts)
            if (fx.state.isEmpty())
                return Result::fail("Could not prepare the effect on " + t->name);
    if (s.masterInserts[0].state.isEmpty() || s.masterPostFx[0].state.isEmpty())
        return Result::fail("Could not prepare the Pressure Lock master.");

    for (auto* t : {&heel, &clap, &hats, &rolls, &vents})
        t->outputId = drum.id;
    bottom.outputId = reach.outputId = bass.id;
    clap.sends.push_back({plate.id, .105f});
    keys.sends.push_back({plate.id, .34f});
    light.sends.push_back({plate.id, .54f});
    vents.sends.push_back({plate.id, .27f});
    std::vector<Point> west{{0., 0.f}}, east{{0., 0.f}};
    hats.panAutomation = {{0., .445f}, {160., .445f}};

    for (size_t section = 0; section < std::size(sections); ++section)
    {
        const auto& form = sections[section];
        s.sections.push_back({Uuid().toString(), form.name, form.first * 4., Colour(form.colour)});
        auto floor = phrase(form), saw = phrase(form), harmony = phrase(form), air = phrase(form);
        for (int bar = form.first; bar < form.end; ++bar)
        {
            const auto beat = 4. * bar, local = 4. * (bar - form.first);
            const bool gap = section == 2 && bar >= 27 && bar < 38;
            const bool peak = section == 3 || section == 4, last = bar == form.end - 1, exit = section == 5;
            if (!gap)
                for (int q = 0; q < (last ? 3 : 4); ++q)
                    hit(heel, kick, beat + q, q ? -.35f : 0.f, .65);
            if (bar >= 4 && bar < 83 && (!gap || bar % 4 == 1))
            {
                hit(clap, palms, beat + 1.018, -2.8f, .59);
                if (!last)
                    hit(clap, palms, beat + 3.014, -2.1f, .69);
                if (peak && bar % 4 == 2)
                    hit(clap, palms, beat + 3.777, -16.4f, .34);
            }
            constexpr double ticks[]{.283, .565, .796, 1.308, 1.795, 2.286, 2.556, 3.282, 3.781};
            for (size_t n = 0; n < std::size(ticks); ++n)
                if (!(bar < 5 && n % 2 == 0) && !(gap && n % 3 != 2) && !(exit && n > 5) &&
                    !(last && n > 6) && !(bar % 4 == 1 && n == 1))
                    hit(hats, (bar + n) % 2 ? closedA : closedB, beat + ticks[n] + .0019 * ((bar + n) % 3),
                        n % 3 == 1 ? -7.6f : -12.3f, .91);
            if (peak && !last)
            {
                hit(hats, openHat, beat + (bar % 2 == 0 ? 1.582 : 3.583), -10.4f, .67);
                hats.panAutomation.push_back({beat + .481, bar % 2 == 0 ? .39f : .57f, Interpolation::bezier, .22f, .73f});
                hats.panAutomation.push_back({beat + 3.11, bar % 2 == 0 ? .58f : .40f, Interpolation::bezier, .20f, .79f});
            }
            if (bar > 2 && !exit)
            {
                hit(rolls, joint, beat + (bar % 2 == 0 ? .801 : 1.828), -5.6f, .72);
                if (bar % 2 == 1 || gap || peak)
                {
                    const auto at = beat + (last ? 2.795 : 3.263);
                    hit(rolls, joint, at, peak ? -4.1f : -8.2f, .68);
                    sendThrow(bar % 2 == 0 ? west : east, at, bar % 4 == 1 ? .67f : .49f);
                }
            }
            if (bar == 23 || bar == 39 || (gap && bar % 2 == 0) || (peak && bar % 4 == 3))
                hit(vents, valve, beat + (last ? 2.71 : .873), gap ? -6.f : -10.4f, last ? .75 : 1.);
            if (!gap && bar >= 4 && bar < 85)
            {
                const int root = bar % 16 == 15 && peak ? 36 : bar % 8 == 6 && section >= 2 ? 27 : 29;
                const auto end = last ? 2.98 : 4.;
                if (last || section == 0 || exit || bar % 8 == 0)
                    bassline(floor, saw, pocketC, local, end, root, peak);
                else if (bar % 2 == 0)
                    bassline(floor, saw, pocketA, local, end, root, peak);
                else
                    bassline(floor, saw, pocketB, local, end, root, peak);
            }
            if (bar >= 19 && bar < 82)
            {
                const int change = (bar / 2) % int(changes.size());
                if (bar % 2 == 0 && (gap || peak || exit))
                    chord(harmony, local + .81, change, gap ? 1.54 : .68);
                if ((bar % 4 == 1 && peak) || (bar % 8 == 3 && bar < 40))
                    chord(harmony, local + 2.34, change, gap ? .88 : .48);
            }
            if ((gap && bar % 4 == 1) || (peak && bar % 8 == 4))
                air.notes.push_back({bar % 8 == 1 ? 67 : 60, local + .67, 2.25, .58f});
        }
        for (auto [t, part] : {std::pair{&bottom, &floor}, std::pair{&reach, &saw}, std::pair{&keys, &harmony},
                               std::pair{&light, &air}})
            if (!part->notes.empty())
                t->clips.push_back(std::move(*part));
    }
    hats.panAutomation.push_back({320., .445f});
    rolls.sends.push_back({left.id, 0.f, false, true, std::move(west)});
    rolls.sends.push_back({right.id, 0.f, false, true, std::move(east)});
    if (!factorySound::lane(reach, reach.instrumentPlugin, "macro1", {
           {0, 0}, {43, 0}, {64, 24}, {91, 39}, {103, 0}, {156, 0}, {160, 13},
           {166, 29, Interpolation::bezier, .2f, .69f}, {177, 67}, {186, 91}, {191.8, 27},
           {210, 76}, {219, 91}, {223.9, 22}, {238, 53}, {252, 76}, {255.9, 13}, {267, 33},
           {284, 72}, {302, 54}, {316, 19}, {332, 0}, {352, 0}}) ||
        !factorySound::lane(keys, keys.inserts[0], "wetWidth", {{0, 100}, {139, 85}, {158, 95}, {164, 105},
           {173, 124}, {185, 139}, {192, 135}, {216, 132}, {248, 115}, {278, 135}, {319, 100}, {352, 100}}))
        return Result::fail("Could not bind the Pressure Lock automation.");

    s.tracks = {std::move(heel), std::move(clap), std::move(hats), std::move(rolls), std::move(vents), std::move(bottom),
        std::move(reach), std::move(keys), std::move(light), std::move(drum), std::move(bass), std::move(left),
        std::move(right), std::move(plate)};
    const auto midi = destination.getChildFile("Sources/MIDI");
    if (auto r = exportMidiArrangement(s, midi.getChildFile("Pressure Lock - score.mid")); r.failed())
        return r;
    for (int track : {5, 6, 7, 8})
        if (auto r = exportMidi(s, track, midi.getChildFile(s.tracks[size_t(track)].name + ".mid")); r.failed())
            return r;
    if (auto r = productionNotes::publish(s,
        "An 88-bar progressive tech-house arrangement in F minor at 128 BPM with a slow widening saw and short alternating ceramic reflections.", {
        {"An independent floor", "The steady kick keys the Seal bus while short F notes shift around its downbeats.",
         9, 16, {"Pressure kick", "F floor", "Tin ribs", "Seal"}, "Seal", 0, "recovery"},
        {"Ceramic reflections", "The hand-timed second strike trades sides on the two returns. Swing keeps the second repeat later than the first.",
         17, 24, {"Ceramic joints", "West reflection", "East reflection"}, "East reflection", 0, "firstSide"},
        {"The room empties", "The short plate predelay lets the notes speak first as the kick drops out and the slow chords turn.",
         25, 40, {"Bleed valve", "Airlock chords", "Overhead tone", "Airlock plate"}, "Airlock plate", 0, "preDelaySync"},
        {"Reach through the drop", "The Reach macro opens the filter and second saw layer behind the short bass. Modulation follows the beat while the F floor stays centered.",
         41, 48, {"Pressure kick", "F floor", "Reach saw", "Seal"}, "Reach saw", -1, "macro1"},
        {"Spread the chord reflections", "Orbit's wet width rides on the chord track. The stereo sweep grows around the stable center.",
         49, 64, {"Airlock chords", "Airlock plate", "East reflection"}, "Airlock chords", 0, "wetWidth"},
        {"Change the attack", "Classic starts on the Airlock chords vary with Phase scatter. Compare the fixed-start project to hear the difference under the same chord timing.",
         65, 80, {"Reach saw", "Airlock chords", "Airlock plate"}, "Airlock chords", -1, "layerAPhaseScatter"}
        }); r.failed())
        return r;
    if (auto r = saveSession(s); r.failed())
        return r;
    output = std::move(s);
    return Result::ok();
}
}
