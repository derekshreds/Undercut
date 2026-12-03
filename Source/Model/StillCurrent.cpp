#include "StillCurrent.h"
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
using factorySound::patch;
constexpr double bpm = 132., secondsPerBeat = 60. / bpm, rate = 48000.;
constexpr double tau = MathConstants<double>::twoPi;
constexpr auto kitPath = "Sources/Audio/Current kit";

enum class Voice { kick, rim, hat, ride, plate, air };
struct Sample { Voice voice; const char* name; double seconds; float peak; };
constexpr Sample foot{Voice::kick, "Recessed kick", .253, .92f};
constexpr Sample rim{Voice::rim, "Split rim", .163, .78f};
constexpr Sample hat{Voice::hat, "Close filament", .119, .65f};
constexpr Sample ride{Voice::ride, "Open filament", .369, .71f};
constexpr Sample plate{Voice::plate, "Hinge tap", .223, .76f};
constexpr Sample air{Voice::air, "Intake shift", 1.190, .52f};

double decay(double t, double length) { return std::exp(-t / length); }

double sampleAt(const Sample& sample, double t, double side, double band, double high)
{
    switch (sample.voice)
    {
        case Voice::kick:
        {
            const auto cycles = 43.5 * t + 124. * .0128 * (1. - decay(t, .0128))
                                          + 233. * .0024 * (1. - decay(t, .0024));
            const auto body = 1.8 * std::sin(tau * cycles) * decay(t, .046);
            return std::tanh(body + .25 * band * decay(t, .007) + .11 * high * decay(t, .0016));
        }
        case Voice::rim:
        {
            const auto resonator = .73 * std::sin(tau * (263. + 2. * side) * t)
                                 + .42 * std::sin(tau * (691. - 3. * side) * t);
            const auto ghost = t >= .013 ? .34 * decay(t - .013, .016) : 0.;
            return std::tanh(resonator * decay(t, .024) + (.68 * decay(t, .006) + ghost) * band);
        }
        case Voice::hat:
        case Voice::ride:
        {
            const auto span = sample.voice == Voice::hat ? .014 : .094;
            const auto partials = .105 * std::sin(tau * (5631. + side * 13.) * t)
                                + .088 * std::sin(tau * (7819. - side * 21.) * t);
            const auto tremor = .83 + .17 * std::cos(tau * (34. + side * 3.) * t);
            return (.76 * high + .24 * band + partials) * decay(t, span) * tremor;
        }
        case Voice::plate:
        {
            const auto ringing = .7 * std::sin(tau * (823. + 5. * side) * t)
                               + .39 * std::sin(tau * (1373. - 7. * side) * t)
                               + .24 * std::sin(tau * (2089. + 11. * side) * t);
            return std::tanh(ringing * decay(t, .033) + (.4 * band + .25 * high) * decay(t, .006));
        }
        case Voice::air:
        {
            const auto until = sample.seconds - t;
            const auto stir = .32 * std::sin(tau * (284. * until + 89. * until * until))
                            + .09 * std::sin(tau * ((618. + side * 5.) * until + 51. * until * until));
            return (stir + .54 * band + .17 * high) * decay(until, .40);
        }
    }
    return 0.;
}

Result printSample(const File& folder, const Sample& sample)
{
    const int channels = sample.voice == Voice::kick ? 1 : 2;
    AudioBuffer<float> audio(channels, roundToInt(sample.seconds * rate));
    auto seed = 0x68f743acu + 0x8919u * uint32_t(sample.voice);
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
        const auto shared = noise();
        const auto window = std::min({1., t / .00045, (audio.getNumSamples() - i) / 132.});
        for (int ch = 0; ch < channels; ++ch)
        {
            const auto input = .83 * shared + .17 * noise();
            low[ch] += .027 * (input - low[ch]);
            mid[ch] += .23 * (input - mid[ch]);
            high[ch] += .61 * (input - high[ch]);
            audio.setSample(ch, i, float(window * sampleAt(sample, t, 2. * ch - 1., mid[ch] - low[ch], input - high[ch])));
        }
    }
    audio.applyGain(sample.peak / audio.getMagnitude(0, audio.getNumSamples()));
    std::unique_ptr<OutputStream> file = folder.getChildFile(String(sample.name) + ".wav").createOutputStream();
    auto writer = WavAudioFormat().createWriterFor(file, AudioFormatWriterOptions().withSampleRate(rate)
        .withNumChannels(channels).withBitsPerSample(24));
    return writer && writer->writeFromAudioSampleBuffer(audio, 0, audio.getNumSamples()) && writer->flush()
        ? Result::ok() : Result::fail("Could not write the Still Current sample " + String(sample.name) + ".");
}

Track channel(const char* type, const char* name, uint32_t color, float gain, float pan = 0.f)
{
    auto track = makeTrack(type, name, 0);
    track.colour = Colour(color);
    track.gain = gain;
    track.pan = pan;
    return track;
}

void hit(Track& track, const Sample& sample, double beat, float db, double fraction = 1.)
{
    Clip clip;
    const auto seconds = sample.seconds * fraction;
    clip.name = sample.name;
    clip.file = String(kitPath) + "/" + sample.name + ".wav";
    clip.beat = beat;
    clip.length = seconds / secondsPerBeat;
    clip.gain.trimDb = db;
    clip.gain.fadeOut = {seconds - .009, seconds, FadeLaw::smooth, false, {}};
    track.clips.push_back(std::move(clip));
}

void instrument(Track& track, PluginSlot slot)
{
    track.instrument = slot.identifier;
    track.instrumentPlugin = std::move(slot);
}

struct Section { const char* name; int start, end; uint32_t color; };
constexpr Section sections[]{
    {"Tread", 0, 8, 0xffb6a37f}, {"Sodium light", 8, 20, 0xff7b9e9d},
    {"Gap in the line", 20, 24, 0xffa99aaf}, {"Load returns", 24, 40, 0xffce947c},
    {"Double pulse", 40, 56, 0xff9eae87}, {"Dry passage", 56, 64, 0xff8697a6}};

Clip phrase(const Section& section)
{
    Clip clip;
    clip.name = section.name;
    clip.beat = section.start * 4.;
    clip.length = (section.end - section.start) * 4.;
    return clip;
}

struct Note { double beat, duration; int interval; float accent; };
constexpr Note mainLow[]{{.369,.375,0,.92f}, {1.550,.324,0,.85f}, {2.310,.177,0,.67f}, {2.674,.255,0,.92f}, {3.569,.287,0,.78f}};
constexpr Note pickupLow[]{{.542,.350,0,.88f}, {1.368,.232,0,.85f}, {2.549,.329,0,.93f}, {3.306,.180,7,.63f}, {3.594,.182,-2,.80f}};
constexpr Note spareLow[]{{.392,.376,0,.89f}, {1.557,.333,0,.86f}, {2.563,.331,0,.90f}, {3.551,.280,0,.74f}};
constexpr Note mainSignal[]{{.274,.490,0,.83f}, {1.765,.401,0,.64f}, {2.317,.520,0,.88f}, {3.571,.199,10,.71f}};
constexpr Note pickupSignal[]{{.211,.312,0,.71f}, {1.542,.436,0,.84f}, {2.800,.188,7,.66f}, {3.297,.387,3,.81f}};
constexpr Note quietSignal[]{{.555,.332,0,.74f}, {2.555,.558,0,.85f}};

template<std::size_t count>
void writeNotes(Clip& clip, const Note (&notes)[count], double origin, int root, double stop = 4., float accent = 1.f)
{
    for (const auto& note : notes)
        if (note.beat < stop)
            clip.notes.push_back({root + note.interval, origin + note.beat,
                                  std::min(note.duration, stop - note.beat), note.accent * accent});
}

void writeChord(Clip& clip, double beat, bool open, double length)
{
    const std::array<int, 4> notes = open ? std::array<int, 4>{55, 60, 64, 71} : std::array<int, 4>{57, 62, 64, 67};
    for (size_t i = 0; i < notes.size(); ++i)
    {
        const auto offset = .013 * double(i);
        clip.notes.push_back({notes[i], beat + offset, length - offset, .72f - .051f * float(i)});
    }
}
}

juce::Result makeStillCurrent(const juce::File& destination, Session& output, bool study)
{
    if (destination.exists() && (!destination.isDirectory() || destination.getNumberOfChildFiles(File::findFilesAndDirectories)))
        return Result::fail("Choose an empty folder for Still Current.");
    if (auto result = createLayout(destination); result.failed()) return result;
    const auto kit = destination.getChildFile(kitPath);
    if (auto result = kit.createDirectory(); result.failed()) return result;
    for (auto sample : {foot, rim, hat, ride, plate, air})
        if (auto result = printSample(kit, sample); result.failed()) return result;

    Session song;
    song.folder = destination;
    song.name = study ? "Still Current - Key and Space" : "Still Current";
    song.loopEnabled = study;
    song.bpm = bpm;
    song.bars = 64;
    song.songEnd = 256.;
    song.loopStart = 96.;
    song.loopEnd = 128.;
    song.exportTailSeconds = 2.35;
    song.master = .96f;
    auto kickTrack = channel("audio", "Ground kick", 0xffb59877, .83f);
    auto rims = channel("audio", "Rim lattice", 0xffa99483, .53f, .065f);
    auto hats = channel("audio", "Filaments", 0xff7f9f9f, .67f, -.04f);
    auto hinge = channel("audio", "Hinge taps", 0xffa1a8b6, .48f);
    auto breath = channel("audio", "Intake", 0xff8499a4, .32f);
    auto sub = channel("midi", "A floor", 0xff91aa87, 1.43f);
    auto signal = channel("midi", "Induction saw", 0xffc58e79, 1.11f);
    auto chords = channel("midi", "Tunnel chords", 0xffb19ab2, .86f);
    auto drumBus = channel("group", "Drum chassis", 0xffbca284, .97f);
    auto current = channel("group", "Current bus", 0xff91aa87, .95f);
    auto echoes = channel("return", "Offset replies", 0xff81a2b2, .92f);
    auto room = channel("return", "Intake chamber", 0xff8ea3a9, .84f);

    instrument(sub, patch("vector", "Bass / Velvet Current", {{"voiceModel", 0}, {"voiceMode", 1},
        {"oscAShape", 3}, {"oscATune", 0}, {"oscAUnison", 1}, {"oscALevel", 100},
        {"oscBShape", 2}, {"oscBTune", 0}, {"oscBUnison", 1}, {"oscBLevel", 6.3f},
        {"layerBLevel", 0}, {"cutoff", 172}, {"resonance", 0}, {"envAmount", 0},
        {"ampAttack", 6.3f}, {"ampDecay", 111}, {"ampSustain", 88}, {"ampRelease", 62},
        {"lfoPitch", 0}, {"lfoFilter", 0}, {"delayMix", 0}, {"output", -4.8f}}));
    instrument(signal, patch("vector", "Motion / Ripple Saw", {{"voiceModel", 1}, {"voiceMode", 1},
        {"stackWidth", 29}, {"stackMix", 57}, {"stackDrive", 6.4f}, {"stackSub", 0}, {"stackPM", 12},
        {"stackRatio", 3}, {"stackDetune", 13}, {"stackDetuneCurve", -23}, {"stackPhase", 23},
        {"cutoff", 361}, {"resonance", 23}, {"envAmount", 15}, {"filterAttack", 5},
        {"filterDecay", 162}, {"filterSustain", 24}, {"ampAttack", 7.3f}, {"ampDecay", 201},
        {"ampSustain", 52}, {"ampRelease", 122}, {"layerBLevel", 21}, {"layerBCutoff", 689},
        {"layerBResonance", 18}, {"layerBEnvAmount", 7}, {"layerBFilterSlope", 1},
        {"layerBFilterDrive", 3.4f}, {"layerBFilterKeyTrack", 31}, {"layerBPitchDrift", 3.7f},
        {"oscCShape", 0}, {"oscCTune", 12}, {"oscCUnison", 5}, {"oscCDetune", 10},
        {"oscCWidth", 82}, {"oscCLevel", 84}, {"oscDLevel", 9}, {"layerBNoise", 3.9f}, {"layerBNoiseColour", 39},
        {"rippleSaw", 0}, {"rippleWheelDepth", 0}, {"delayMix", 0}, {"output", -9.6f}}));
    instrument(chords, patch("vector", "Bass / Velvet Current", {{"voiceModel", 0}, {"voiceMode", 0},
        {"oscAShape", 2}, {"oscATune", 0}, {"oscAUnison", 3}, {"oscALevel", 81}, {"oscADetune", 8}, {"oscAWidth", 39},
        {"oscBShape", 0}, {"oscBTune", 12}, {"oscBUnison", 4}, {"oscBLevel", 25}, {"oscBDetune", 19}, {"oscBWidth", 65},
        {"layerBLevel", 0}, {"cutoff", 876}, {"resonance", 18}, {"envAmount", 14}, {"layerAFilterEnvVelocity", 68},
        {"layerAFilterDrive", 3.3f}, {"layerAFilterKeyTrack", 27}, {"layerAPitchDrift", 3.8f},
        {"layerAPhaseScatter", 21}, {"layerANoise", 6.2f}, {"layerANoiseColour", 33},
        {"filterAttack", 24}, {"filterDecay", 241}, {"filterSustain", 31}, {"ampAttack", 14},
        {"ampDecay", 289}, {"ampSustain", 30}, {"ampRelease", 334},
        {"lfoPitch", 0}, {"lfoFilter", 0}, {"delayMix", 0}, {"output", -10.6f}}));

    kickTrack.inserts = {patch("transient", "Tight Kick", {{"attack", 1.3f}, {"body", -2.4f}, {"mix", 51}})};
    rims.inserts = {patch("crusher", "Dusty percussion", {{"bits", 13}, {"rate", 15600}, {"tone", 5550}, {"mix", 13}})};
    hats.inserts = {patch("pendulum", "Hat chase", {{"depth", 24}, {"anchor", 1}, {"anchorHz", 420}, {"swing", 59}})};
    breath.inserts = {patch("flanger", "Quarter relay", {{"depth", 1.3f}, {"feedback", 24}, {"mix", 25},
        {"stereoPhase", -117}, {"stereoAlternate", 0}, {"spread", 0}, {"wetLowCut", 443}})};
    chords.inserts = {patch("chorus", "Half-note sway", {{"depth", 3.6f}, {"lowCut", 207}, {"mix", 35},
        {"stereoPhase", 107}, {"stereoAlternate", 0}, {"spread", 58}, {"wetWidth", 126}, {"wetWidthAnchor", 283}})};
    drumBus.inserts = {patch("compressor", "", {{"threshold", -16}, {"ratio", 1.74f}, {"attack", 22},
        {"release", 96}, {"detectorMode", 1}, {"mix", 38}}),
        patch("saturator", "Drum Weight", {{"voicing", 1}, {"drive", 8.4f}, {"bias", 0}, {"tone", -.9f}, {"mix", 26}, {"match", 1}})};
    current.inserts = {patch("pulse-duck", "Kick Room", {{"depth", 8.8f}, {"attack", 2.3f},
        {"hold", 21}, {"recovery", 172}, {"shape", 35}, {"threshold", -28}, {"duckBelowHz", 163}})};
    current.inserts.front().sidechainTrackId = kickTrack.id;
    echoes.inserts = {patch("echo", "Dotted bounce", {{"dualClock", 1}, {"dualFree", 1}, {"pingPong", 0},
        {"leftTimeMs", 124}, {"rightTimeMs", 178}, {"crossfeed", 87}, {"feedback", 42},
        {"lowCut", 237}, {"highCut", 6030}, {"width", 100}, {"mix", 100}, {"diffusion", 0},
        {"duckSource", 1}, {"ducking", 5.0f}, {"duckAttackMs", 11}, {"duckRelease", 192}, {"bassMonoHz", 171}})};
    echoes.inserts.front().sidechainTrackId = kickTrack.id;
    room.inserts = {patch("reverb", "Vocal plate", {{"predelay", 51}, {"decay", 1.38f}, {"size", 36}, {"diffusion", 78},
        {"bass", .48f}, {"air", .63f}, {"lowCross", 379}, {"highCross", 4970},
        {"motion", 17}, {"balance", 61}, {"width", 115}, {"earlyPan", 12}, {"mix", 100},
        {"ducking", study ? 0.f : 5.4f}, {"duckRelease", 193}, {"duckSource", 1}, {"detectorHP", 159}})};
    room.inserts.front().sidechainTrackId = kickTrack.id;
    song.masterInserts = {patch("compressor", "", {{"threshold", -13.9f}, {"ratio", 1.5f}, {"attack", 33},
        {"release", 113}, {"detectorMode", 1}, {"mix", 34}})};
    song.masterPostFx = {patch("limiter", "", {{"drive", 4.2f}, {"truePeak", 1}, {"ceiling", -1.05f},
        {"release", 108}, {"releaseMode", 1}, {"sustainRecovery", 2.8f}})};
    for (const auto* part : {&sub, &signal, &chords})
        if (part->instrumentPlugin.state.isEmpty()) return Result::fail("Could not prepare " + part->name + ".");
    for (const auto* strip : {&kickTrack, &rims, &hats, &breath, &chords, &drumBus, &current, &echoes, &room})
        for (const auto& effect : strip->inserts)
            if (effect.state.isEmpty()) return Result::fail("Could not prepare the processing on " + strip->name + ".");
    if (song.masterInserts.front().state.isEmpty() || song.masterPostFx.front().state.isEmpty())
        return Result::fail("Could not prepare the Still Current master.");

    for (auto* track : {&kickTrack, &rims, &hats, &hinge, &breath}) track->outputId = drumBus.id;
    sub.outputId = signal.outputId = current.id;
    chords.sends.push_back({room.id, .49f});
    breath.sends.push_back({room.id, .28f});
    rims.sends.push_back({room.id, .125f});
    signal.sends.push_back({room.id, .095f});
    std::vector<sendThrows::Window> throws;

    for (size_t section = 0; section < std::size(sections); ++section)
    {
        const auto& part = sections[section];
        song.sections.push_back({Uuid().toString(), part.name, part.start * 4., Colour(part.color)});
        auto floorClip = phrase(part), sawClip = phrase(part), chordClip = phrase(part);
        for (int bar = part.start; bar < part.end; ++bar)
        {
            const auto beat = bar * 4., local = (bar - part.start) * 4.;
            const bool even = bar % 2 == 0;
            const bool gap = section == 2;
            const bool drop = section == 3 || section == 4;
            const bool end = bar == part.end - 1;
            if (!gap)
                for (int step = 0; step < (end && section != 5 ? 3 : 4); ++step)
                    hit(kickTrack, foot, beat + step, step == 0 ? 0.f : -.46f, .92);
            if (bar >= 2 && bar < 62 && (!gap || even))
                hit(rims, rim, beat + (even ? 1.079 : .804), gap ? -12.4f : -4.8f, .81);
            if (bar >= 4 && !gap && !end)
                hit(rims, rim, beat + (even ? 3.309 : 2.795), -9.0f, .59);
            if (drop && !even)
                hit(rims, rim, beat + 3.749, -13.8f, .44);
            static constexpr double ticks[]{.286, .562, 1.316, 1.809, 2.294, 2.566, 3.311, 3.800};
            for (size_t i = 0; i < std::size(ticks); ++i)
            {
                if ((bar < 3 && (i % 3)) || (gap && i % 3 != 1) || (end && i > 5) ||
                    (section == 5 && bar > 60 && i % 2) || (!even && i == 4))
                    continue;
                const auto tap = beat + ticks[i] + .0018 * ((bar + int(i)) % 4);
                hit(hats, hat, tap, i % 3 == 0 ? -6.4f : -9.3f, .86);
            }
            if (!gap && bar >= 6 && bar < 61 && (!even || bar % 8 == 4) && !end)
                hit(hats, ride, beat + (even ? 2.546 : 1.550), -9.8f, .79);
            if (drop || (bar >= 4 && bar < 60 && bar % 4 == 3))
            {
                const auto position = beat + (end ? 2.728 : 3.083);
                hit(hinge, plate, position, drop ? -4.4f : -7.0f, .89);
                throws.push_back({hinge.id, {position - .023, position + .237}});
                if (drop && bar % 8 == 5)
                    hit(hinge, plate, beat + .817, -12.6f, .61);
            }
            if (bar == 7 || bar == 19 || bar == 23 || bar == 39 || bar == 55 || bar == 21)
                hit(breath, air, beat + 1.210, gap ? -7.2f : -10.0f, .91);
            if (!gap && bar >= 2 && bar < 62)
            {
                const auto stop = end ? 3.05 : 4.;
                const int anchor = drop && bar % 8 == 7 ? 31 : 33;
                if (bar < 8 || end || bar % 8 == 4 || section == 5) writeNotes(floorClip, spareLow, local, anchor, stop);
                else if (even) writeNotes(floorClip, mainLow, local, anchor, stop);
                else writeNotes(floorClip, pickupLow, local, anchor, stop);
                if (drop && even) writeNotes(sawClip, mainSignal, local, anchor + 12, stop);
                else if (drop) writeNotes(sawClip, pickupSignal, local, anchor + 12, stop);
                else if (bar >= 6 && bar < 59 && (!even || end)) writeNotes(sawClip, quietSignal, local, anchor + 12, stop, .79f);
            }
            if ((gap && (bar == 20 || bar == 22)) || (drop && bar % 4 == 1) || bar == 15 || bar == 18)
                writeChord(chordClip, local + (gap ? .821 : 2.119), (bar / 2) % 2 == 0, gap ? 1.436 : .659);
        }
        for (auto [track, clip] : {std::pair{&sub, &floorClip}, std::pair{&signal, &sawClip}, std::pair{&chords, &chordClip}})
            if (!clip->notes.empty()) track->clips.push_back(std::move(*clip));
    }
    if (!factorySound::lane(signal, signal.instrumentPlugin, "rippleSaw",
          {{0, 0}, {29, 0}, {42, 11}, {59, 27}, {77, 41}, {80, 15}, {95.8, 0}, {96, 18},
           {108, 31, Interpolation::bezier, .29f, .73f}, {120, 93}, {127.9, 41}, {141, 71}, {153, 91},
           {159.7, 24}, {174, 64}, {188, 79}, {202, 91}, {221, 33}, {235, 15}, {246, 0}}) ||
        !factorySound::lane(signal, signal.instrumentPlugin, "layerBFilterPoleMorph",
          {{0, 0}, {80, 0}, {96, 16}, {112, 33}, {123, 93}, {137, 64}, {153, 88}, {160, 15},
           {179, 63}, {200, 89}, {219, 22}, {239, 0}}) ||
        !factorySound::lane(room, room.inserts.front(), "lateWidth",
          {{0, 85}, {75, 72}, {80, 119}, {93, 143}, {96, 65}, {108, 87}, {123, 146},
           {137, 122}, {153, 147}, {160, 72}, {200, 143}, {224, 63}, {254, 48}}))
        return Result::fail("Could not prepare the Still Current motion lanes.");
    const auto echoId = echoes.id;
    song.tracks = {std::move(kickTrack), std::move(rims), std::move(hats), std::move(hinge), std::move(breath),
        std::move(sub), std::move(signal), std::move(chords), std::move(drumBus), std::move(current),
        std::move(echoes), std::move(room)};
    bool added = false;
    if (auto result = sendThrows::write(song, throws, echoId, 0., .62f, added, .92f); result.failed()) return result;
    if (study)
    {
        auto& chamber = song.tracks[11];
        auto press = patch("compressor", "", {{"threshold", -33.5f}, {"ratio", 4.6f}, {"attack", 4.4f},
            {"release", 130}, {"mix", 89}, {"keyHP", 24}, {"keyLP", 520}});
        if (press.state.isEmpty()) return Result::fail("Could not prepare the chamber compressor.");
        press.sidechainTrackId = song.tracks[8].id;
        chamber.inserts.push_back(std::move(press));

        auto rail = channel("return", "Side rail", 0xff98aab9, .83f);
        rail.inserts = {patch("flanger", "Quarter relay", {{"depth", 3.5f}, {"time", 6.2f}, {"feedback", -62},
            {"mix", 100}, {"trim", -1.5f}, {"stereoPhase", -137}, {"stereoAlternate", 0},
            {"spread", 0}, {"wetLowCut", 455}})};
        if (rail.inserts.front().state.isEmpty() ||
            !factorySound::lane(rail, rail.inserts.front(), "crossFeedback",
              {{0, 0}, {96, 27}, {108, 66, Interpolation::bezier, .26f, .79f},
               {118, 92}, {127, 80}, {128, 42}, {144, 0}}))
            return Result::fail("Could not prepare the Side rail return.");
        const auto railId = rail.id;
        song.tracks.push_back(std::move(rail));
        if (auto result = sendThrows::write(song, throws, railId, 0., .42f, added, -.69f); result.failed())
            return result;
    }

    const auto midi = destination.getChildFile("Sources/MIDI");
    if (auto result = exportMidiArrangement(song, midi.getChildFile("Still Current - score.mid")); result.failed()) return result;
    for (int index : {5, 6, 7})
        if (auto result = exportMidi(song, index, midi.getChildFile(song.tracks[size_t(index)].name + ".mid")); result.failed()) return result;
    std::vector<productionNotes::Lesson> lessons{
         {"Leave a pocket for the foot", "The short centered kick clears space before the A floor enters. The dry kick ducks the Current bus below the cutoff so the higher saw can keep moving.",
          25, 32, {"Ground kick", "A floor", "Induction saw", "Current bus"}, "Current bus", 0, "duckBelowHz"},
         {"Follow the delayed ghost", "Rim and hat notes land late against the straight kick. Pendulum moves the upper edge of the hat with a swung cycle.",
          9, 16, {"Ground kick", "Rim lattice", "Filaments"}, "Filaments", 0, "swing"},
         {"Pull the walls apart", "The thin chord shadow holds through the break. Late width moves the room tail while its initial reflections keep their position.",
          21, 24, {"Tunnel chords", "Intake", "Intake chamber"}, "Intake chamber", 0, "lateWidth"},
         {"Wind up the saw", "Ripple Saw changes the fold and stereo opening above the separate A floor. Layer B also moves toward a shallower slope.",
          25, 32, {"Induction saw", "A floor", "Ground kick"}, "Induction saw", -1, "rippleSaw"},
         {"Answer from the other speaker", "The Hinge taps alternate their starting side. Two offset delays trade a cross-fed answer, timed at 124 and 178 milliseconds.",
          25, 32, {"Hinge taps", "Offset replies"}, "Offset replies", 0, "rightTimeMs"},
         {"Give the next track room", "The last phrase pares away the chords and saw so the shuffle reads clearly over the dry pulse.",
          57, 64, {"Ground kick", "A floor", "Filaments", "Induction saw"}, "Induction saw", -1, "rippleSaw"}};
    if (study)
    {
        lessons[2] = {"Key the chamber from the drums", "The drum chassis keys Press after the wet plate. A 520 Hz low-pass leans the detector toward the kick and rim body as the hats shuffle over it.",
                      25, 32, {"Drum chassis", "Filaments", "Intake chamber"}, "Intake chamber", 1, "keyLP"};
        lessons.back() = {"Cross the flanger feedback", "The Hinge taps feed a short Side rail return. Its automation feeds more of each wet tap to the opposite channel as the drop grows.",
                          25, 32, {"Hinge taps", "Side rail"}, "Side rail", 0, "crossFeedback"};
    }
    const auto summary = study
        ? "An eight-bar minimal-techno mix study with a filtered compressor key and a flanger that feeds back across the stereo field."
        : "A 64-bar minimal-techno cut at 132 BPM. A dry, compact kick and an independent A sub carry shuffling rim and hat accents. The induction saw brightens and widens through its late entrance.";
    if (auto result = productionNotes::publish(song, summary, lessons); result.failed())
        return result;
    if (auto result = saveSession(song); result.failed()) return result;
    output = std::move(song);
    return Result::ok();
}
}
