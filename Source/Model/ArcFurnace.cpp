#include "ArcFurnace.h"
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
constexpr double bpm = 126., secondsPerBeat = 60. / bpm, rate = 48000.;
constexpr double turn = MathConstants<double>::twoPi;
constexpr auto kit = "Sources/Audio/Furnace kit";

enum Piece { foot, hands, edge, wire, steel, vent };
struct Sample { Piece voice; const char* name; double length; float peak; };
constexpr Sample kick{foot, "Chamber kick", .232, .93f};
constexpr Sample clap{hands, "Sand clap", .185, .67f};
constexpr Sample rim{edge, "Knuckle rim", .104, .72f};
constexpr Sample hat{wire, "Brushed wire", .128, .68f};
constexpr Sample tap{steel, "Relay stroke", .173, .74f};
constexpr Sample breath{vent, "Air gate", .681, .47f};

double tail(double t, double time) { return std::exp(-t / time); }
double burst(double t, double start, double length) { return t >= start ? tail(t - start, length) : 0.; }

double voice(const Sample& sample, double t, double pan, double band, double high)
{
    const auto sin = [](double cycles) { return std::sin(turn * cycles); };
    switch (sample.voice)
    {
        case foot:
        {
            const auto cycles = 46.25 * t + 96. * .022 * (1. - tail(t, .022)) + 129. * .0032 * (1. - tail(t, .0032));
            const auto transient = .21 * band * tail(t, .010) + .13 * high * tail(t, .0025);
            return std::tanh(1.73 * sin(cycles) * tail(t, .049) + .14 * sin(2 * cycles) * tail(t, .023) + transient);
        }
        case hands:
        {
            const auto clusters = .63 * burst(t, 0., .007) + .65 * burst(t, .014 + .001 * pan, .007)
                                + .95 * burst(t, .026 - .001 * pan, .026);
            const auto skin = (.58 * band + .42 * high) * clusters;
            const auto body = .125 * sin((607. + 9. * pan) * t) * burst(t, .026, .022);
            return std::tanh(skin + body);
        }
        case edge:
            return .49 * sin((306. - 3. * pan) * t) * tail(t, .014)
                 + .31 * sin((791. + 5. * pan) * t) * tail(t, .009)
                 + .64 * band * tail(t, .0048);
        case wire:
            return (.77 * high + .16 * band + .085 * sin((7289. + 19. * pan) * t)
                 + .055 * sin((9724. - 32. * pan) * t)) * tail(t, .025) * (.85 + .15 * sin(77. * t));
        case steel:
            return std::tanh((.57 * sin((951. + 31. * pan) * t) + .33 * sin((1637. - 14. * pan) * t)
                + .20 * sin((2579. + 18. * pan) * t)) * tail(t, .025) + (.41 * band + .24 * high) * tail(t, .007));
        case vent:
        {
            const auto left = sample.length - t;
            return (.41 * band + .28 * high + .12 * sin(820. * t - 362. * t * t + pan * .39))
                 * std::sin(MathConstants<double>::pi * t / sample.length) * tail(left, .52);
        }
    }
    return 0.;
}

Result printKit(const File& folder)
{
    if (auto r = folder.createDirectory(); r.failed()) return r;
    for (const auto s : {kick, clap, rim, hat, tap, breath})
    {
        const int channels = s.voice == foot ? 1 : 2;
        const int count = roundToInt(s.length * rate);
        AudioBuffer<float> buffer(channels, count);
        auto seed = 0xb6e84329u ^ (0x09a7f6b3u * uint32_t(s.voice + 1));
        const auto noise = [&] {
            seed ^= seed << 13;
            seed ^= seed >> 17;
            seed ^= seed << 5;
            return seed * (1. / 2147483648.) - 1.;
        };
        std::array<double, 2> lo{}, mid{}, hi{};
        for (int frame = 0; frame < count; ++frame)
        {
            const double common = noise();
            const double left = std::min({1., frame / 27., (count - frame) / 97.});
            for (int ch = 0; ch < channels; ++ch)
            {
                const double x = .66 * common + .34 * noise();
                lo[ch] += .064 * (x - lo[ch]);
                mid[ch] += .29 * (x - mid[ch]);
                hi[ch] += .68 * (x - hi[ch]);
                buffer.setSample(ch, frame, float(left * voice(s, frame / rate, ch == 0 ? -1. : 1.,
                        mid[ch] - lo[ch], x - hi[ch])));
            }
        }
        buffer.applyGain(s.peak / buffer.getMagnitude(0, count));
        std::unique_ptr<OutputStream> stream = folder.getChildFile(String(s.name) + ".wav").createOutputStream();
        auto writer = WavAudioFormat().createWriterFor(stream, AudioFormatWriterOptions().withSampleRate(rate)
            .withNumChannels(channels).withBitsPerSample(24));
        if (!writer || !writer->writeFromAudioSampleBuffer(buffer, 0, count) || !writer->flush())
            return Result::fail("Could not write " + String(s.name) + ".");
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

void strike(Track& track, const Sample& sample, double beat, float db, double fraction = 1.)
{
    Clip c;
    const auto seconds = sample.length * fraction;
    c.name = sample.name;
    c.file = String(kit) + "/" + sample.name + ".wav";
    c.beat = beat;
    c.length = seconds / secondsPerBeat;
    c.gain.trimDb = db;
    c.gain.fadeOut = {seconds - .007, seconds, FadeLaw::smooth, false, {}};
    track.clips.push_back(std::move(c));
}

void synth(Track& track, PluginSlot slot)
{
    track.instrument = slot.identifier;
    track.instrumentPlugin = std::move(slot);
}

struct Part { const char* name; int first, last; uint32_t colour; };
constexpr Part parts[]{
    {"Pilot heat", 0, 8, 0xffa39987}, {"Steel sees light", 8, 20, 0xffb1a17f},
    {"Rising current", 20, 28, 0xffc58d73}, {"Air before ignition", 28, 32, 0xff928fa9},
    {"Arc catches", 32, 48, 0xffd3916a}, {"Wire still glowing", 48, 56, 0xffb19bb4},
    {"Shutdown groove", 56, 64, 0xff87a49a}};

Clip phrase(const Part& part)
{
    Clip c;
    c.name = part.name;
    c.beat = 4. * part.first;
    c.length = 4. * (part.last - part.first);
    return c;
}

struct Hit { double at, length; int interval; float velocity; };
constexpr Hit refrain[]{{.339,.427,0,.92f}, {1.539,.314,0,.87f}, {2.351,.162,0,.79f}, {2.684,.248,0,.93f}, {3.550,.311,0,.90f}};
constexpr Hit reply[]{{.550,.307,0,.86f}, {1.320,.235,0,.81f}, {1.789,.16,0,.61f}, {2.551,.370,0,.93f}, {3.310,.182,7,.67f}, {3.641,.192,0,.78f}};
constexpr Hit hold[]{{.382,.514,0,.82f}, {1.548,.405,0,.88f}, {2.569,.355,0,.90f}, {3.549,.355,0,.83f}};
constexpr Hit arc[]{{.549,.353,0,.78f}, {1.799,.224,0,.70f}, {2.583,.393,0,.87f}, {3.578,.24,7,.68f}};
constexpr Hit coil[]{{.315,.486,0,.83f}, {1.557,.262,0,.66f}, {2.834,.257,3,.74f}, {3.331,.345,10,.71f}};

template<std::size_t count>
void writePulse(Clip& c, const Hit (&pattern)[count], double beat, int pitch, double end)
{
    for (const auto& hit : pattern)
        if (hit.at < end)
            c.notes.push_back({pitch + hit.interval, beat + hit.at, std::min(end - hit.at, hit.length), hit.velocity});
}

void voiceChord(Clip& c, double start, double length, int variant, float velocity)
{
    constexpr std::array<std::array<int, 4>, 3> voices{{{54, 61, 64, 69}, {54, 59, 62, 69}, {52, 59, 62, 68}}};
    for (size_t i = 0; i < voices[0].size(); ++i)
    {
        const auto delay = double(i) * .022;
        c.notes.push_back({voices[size_t(variant)][i], start + delay, length - delay, velocity - float(i) * .048f});
    }
}
}

juce::Result makeArcFurnace(const juce::File& destination, Session& output, bool mastering)
{
    if (destination.exists() && (!destination.isDirectory() || destination.getNumberOfChildFiles(File::findFilesAndDirectories)))
        return Result::fail("Choose an empty folder for Arc Furnace.");
    if (auto r = createLayout(destination); r.failed()) return r;
    if (auto r = printKit(destination.getChildFile(kit)); r.failed()) return r;

    Session song;
    song.folder = destination;
    song.name = mastering ? "Arc Furnace - Mastering Desk" : "Arc Furnace";
    song.bpm = bpm;
    song.bars = 64;
    song.songEnd = 256.;
    song.loopStart = 128.;
    song.loopEnd = 160.;
    song.loopEnabled = mastering;
    song.exportTailSeconds = 2.6;
    song.master = .96f;
    auto foot = channel("audio", "Chamber kick", 0xffb59d85, .89f);
    auto hands = channel("audio", "Sand claps", 0xffbaa49b, .64f);
    auto edges = channel("audio", "Knuckle rim", 0xffc9a38b, .55f, .12f);
    auto wires = channel("audio", "Wire hats", 0xffa7ac8a, .59f, -.08f);
    auto relays = channel("audio", "Relay strokes", 0xff81a6ab, .49f);
    auto vent = channel("audio", "Air gate", 0xff8b9dab, .42f);
    auto floor = channel("midi", "F-sharp foot", 0xff8baa91, 1.37f);
    auto saw = channel("midi", "Arc saw", 0xffcca988, 1.14f);
    auto chord = channel("midi", "Tempered chords", 0xffad9db3, .90f);
    auto drum = channel("group", "Drum bed", 0xffbeae8a, .97f);
    auto bass = channel("group", "Induction bus", 0xff99a98c, .94f);
    auto echo = channel("return", "Split rail", 0xff8da9b8, .95f);
    auto room = channel("return", "Fume chamber", 0xff8ca7a3, .85f);
    auto rail = channel("return", "Hot rail", 0xffa49790, .55f);

    synth(floor, patch("vector", "Bass / Velvet Current", {{"voiceModel", 0}, {"voiceMode", 1},
        {"oscAShape", 3}, {"oscATune", 0}, {"oscAUnison", 1}, {"oscALevel", 100},
        {"oscBShape", 2}, {"oscBTune", 0}, {"oscBUnison", 1}, {"oscBLevel", 8.5f},
        {"layerBLevel", 0}, {"cutoff", 155}, {"resonance", 0}, {"envAmount", 0}, {"ampAttack", 5},
        {"ampDecay", 139}, {"ampSustain", 87}, {"ampRelease", 58}, {"lfoPitch", 0}, {"lfoFilter", 0},
        {"delayMix", 0}, {"output", -5.2f}}));
    synth(saw, patch("vector", "Motion / Ripple Saw", {{"voiceModel", 1}, {"voiceMode", 1},
        {"stackWidth", 36}, {"stackMix", 63}, {"stackDrive", 6.1f}, {"stackSub", 0}, {"stackPM", 9},
        {"stackRatio", 3}, {"stackDetune", 18}, {"stackDetuneCurve", -25}, {"stackPhase", 37},
        {"cutoff", 285}, {"resonance", 22}, {"envAmount", 24}, {"filterAttack", 4.2f},
        {"filterDecay", 206}, {"filterSustain", 17}, {"ampAttack", 8}, {"ampDecay", 241},
        {"ampSustain", 48}, {"ampRelease", 103}, {"layerBLevel", 21}, {"layerBCutoff", 637},
        {"layerBResonance", 19}, {"layerBEnvAmount", 11}, {"layerBFilterSlope", 1},
        {"layerBFilterDrive", 3.5f}, {"layerBFilterKeyTrack", 33}, {"layerBPitchDrift", 3.1f},
        {"oscCShape", 0}, {"oscCTune", 12}, {"oscCUnison", 4}, {"oscCDetune", 13}, {"oscCWidth", 69},
        {"oscCLevel", 86}, {"oscDLevel", 12}, {"layerBNoise", 2.9f}, {"layerBNoiseColour", 34},
        {"rippleSaw", 0}, {"rippleWheelDepth", 0}, {"delayMix", 0}, {"output", -10.7f}}));
    synth(chord, patch("vector", "Bass / Velvet Current", {{"voiceModel", 0}, {"voiceMode", 0},
        {"oscAShape", 2}, {"oscATune", 0}, {"oscAUnison", 3}, {"oscALevel", 73}, {"oscADetune", 12}, {"oscAWidth", 72},
        {"oscBShape", 0}, {"oscBTune", 12}, {"oscBUnison", 5}, {"oscBLevel", 23}, {"oscBDetune", 17}, {"oscBWidth", 84},
        {"layerBLevel", 0}, {"cutoff", 713}, {"resonance", 22}, {"envAmount", 19}, {"layerAFilterEnvVelocity", 62},
        {"layerAFilterDrive", 2.7f}, {"layerAFilterKeyTrack", 37}, {"layerAPitchDrift", 6.3f}, {"layerANoise", 5.9f},
        {"filterAttack", 31}, {"filterDecay", 296}, {"filterSustain", 21}, {"ampAttack", 19}, {"ampDecay", 352},
        {"ampSustain", 23}, {"ampRelease", 690}, {"lfoPitch", 0}, {"lfoFilter", 0}, {"delayMix", 0}, {"output", -9.4f}}));

    foot.inserts = {patch("transient", "Tight Kick", {{"attack", 1.5f}, {"body", -.7f}, {"mix", 62}})};
    wires.inserts = {patch("pendulum", "Hat chase", {{"depth", 21}, {"anchor", 1}, {"anchorHz", 430}, {"swing", 61}})};
    vent.inserts = {patch("flanger", "Quarter relay", {{"depth", 1.7f}, {"time", 5.9f}, {"feedback", -34},
        {"mix", 27}, {"stereoPhase", -109}, {"stereoAlternate", 0}, {"spread", 0}, {"wetLowCut", 442}, {"crossFeedback", 57}})};
    chord.inserts = {patch("chorus", "Half-note sway", {{"depth", 3.2f}, {"lowCut", 275}, {"mix", 32},
        {"stereoPhase", 76}, {"stereoAlternate", 0}, {"spread", 65}, {"wetWidth", 129}, {"wetWidthAnchor", 276}})};
    drum.inserts = {patch("compressor", "", {{"threshold", -17.4f}, {"ratio", 1.58f}, {"attack", 17.6f},
        {"release", 101}, {"detectorMode", 1}, {"mix", 37}, {"keyHP", 25}, {"keyLP", 1760}})};
    bass.inserts = {patch("pulse-duck", "Kick Room", {{"depth", 8.5f}, {"attack", 2.6f},
        {"hold", 19.4f}, {"recovery", 161}, {"shape", 32}, {"threshold", -28}, {"duckBelowHz", 164}})};
    bass.inserts[0].sidechainTrackId = foot.id;
    echo.inserts = {patch("echo", "Dotted bounce", {{"dualClock", 1}, {"dualFree", 1}, {"pingPong", 0},
        {"leftTimeMs", 112}, {"rightTimeMs", 169}, {"crossfeed", 90}, {"feedback", 41}, {"lowCut", 244},
        {"highCut", 5640}, {"width", 100}, {"mix", 100}, {"diffusion", 0}, {"duckSource", 1},
        {"ducking", 4.7f}, {"duckAttackMs", 9}, {"duckRelease", 174}, {"bassMonoHz", 193}})};
    echo.inserts[0].sidechainTrackId = foot.id;
    room.inserts = {patch("reverb", "Vocal plate", {{"predelay", 47}, {"decay", 1.48f}, {"size", 37}, {"diffusion", 80},
        {"bass", .48f}, {"air", .70f}, {"lowCross", 346}, {"highCross", 5060},
        {"motion", 16}, {"balance", 62}, {"width", 116}, {"earlyPan", -12}, {"mix", 100},
        {"ducking", 5.8f}, {"duckRelease", 202}, {"duckSource", 1}, {"detectorHP", 147}})};
    room.inserts[0].sidechainTrackId = foot.id;
    const auto railColour = [](float focus) {
        return patch("saturator", "", {{"drive", 14}, {"driveFocus", focus}, {"mix", 78}, {"match", 1}, {"trim", -1}});
    };
    rail.inserts = {patch("flanger", "Quarter relay", {{"depth", 2.4f}, {"time", 4.9f}, {"feedback", -42},
        {"mix", 100}, {"trim", -1}, {"stereoPhase", -123}, {"stereoAlternate", 0}, {"spread", 0},
        {"wetLowCut", 510}, {"crossFeedback", 79}}),
        railColour(9)};
    rail.inserts[1].settingsA = railColour(0).state;
    if (rail.inserts[1].settingsA.isEmpty()) return Result::fail("Could not prepare the Hot rail comparison.");
    song.masterInserts = {patch("compressor", "", {{"threshold", -14.4f}, {"ratio", 1.51f}, {"attack", 27},
        {"release", 119}, {"detectorMode", 1}, {"mix", 35}, {"keyLP", 1400}})};
    song.masterPostFx = {patch("limiter", "", {{"drive", 4.6f}, {"truePeak", 1}, {"ceiling", -1.04f},
        {"release", 115}, {"releaseMode", 1}, {"sustainRecovery", 2.8f}})};
    if (mastering)
    {
        const auto recovery = [](float transient) {
            return patch("limiter", "", {{"drive", 2.5f}, {"truePeak", 1}, {"ceiling", -1.04f},
                {"release", 105}, {"hold", 0}, {"releaseMode", 1}, {"sustainRecovery", 2.8f},
                {"transientRecovery", transient}});
        };
        auto beacon = recovery(.90f);
        beacon.settingsA = recovery(.35f).state;
        if (beacon.state.isEmpty() || beacon.settingsA.isEmpty())
            return Result::fail("Could not prepare the Beacon mastering comparison.");
        song.masterPostFx.front() = std::move(beacon);
    }
    for (const auto* track : {&floor, &saw, &chord})
        if (track->instrumentPlugin.state.isEmpty()) return Result::fail("Could not prepare " + track->name + ".");
    for (const auto* track : {&foot, &wires, &vent, &chord, &drum, &bass, &echo, &room, &rail})
        for (const auto& fx : track->inserts)
            if (fx.state.isEmpty()) return Result::fail("Could not prepare processing on " + track->name + ".");
    if (song.masterInserts.front().state.isEmpty() || song.masterPostFx.front().state.isEmpty())
        return Result::fail("Could not prepare the Arc Furnace master.");

    for (auto* track : {&foot, &hands, &edges, &wires, &relays, &vent})
        track->outputId = drum.id;
    floor.outputId = saw.outputId = bass.id;
    hands.sends.push_back({room.id, .105f});
    chord.sends.push_back({room.id, .49f});
    vent.sends.push_back({room.id, .31f});
    saw.sends.push_back({room.id, .092f});
    relays.sends.push_back({rail.id, .62f});
    vent.sends.push_back({rail.id, .22f});
    std::vector<sendThrows::Window> throwWindows;

    for (size_t block = 0; block < std::size(parts); ++block)
    {
        const auto& part = parts[block];
        song.sections.push_back({Uuid().toString(), part.name, part.first * 4., Colour(part.colour)});
        auto low = phrase(part), moving = phrase(part), colour = phrase(part);
        for (int bar = part.first; bar < part.last; ++bar)
        {
            const auto beat = 4. * bar, local = 4. * (bar - part.first);
            const bool odd = bar % 2 == 1, end = bar == part.last - 1, breakBar = block == 3;
            const bool hot = block == 4 || block == 5;
            if (!breakBar)
                for (int hit = 0; hit < (end && block < 6 ? 3 : 4); ++hit)
                    strike(foot, kick, beat + hit, hit % 2 ? -.49f : 0.f, .94);
            if (bar >= 2 && !breakBar)
            {
                strike(hands, clap, beat + 1.013, hot ? -4.0f : -5.5f, .88);
                if (!end) strike(hands, clap, beat + 3.021, hot ? -3.3f : -4.6f, .91);
                if (bar % 8 == 4) strike(hands, clap, beat + 2.784, -15.3f, .61);
            }
            if ((!breakBar && bar >= 1 && bar < 62) || bar == 29)
            {
                strike(edges, rim, beat + (odd ? .788 : 1.316), -6.0f, .92);
                if (!end) strike(edges, rim, beat + (odd ? 2.328 : 3.306), -8.4f, .71);
                if (hot && bar % 4 == 2) strike(edges, rim, beat + 2.805, -13.4f, .51);
            }
            constexpr double shuffles[]{.304, .566, .826, 1.309, 1.582, 2.312, 2.592, 3.319, 3.814};
            for (size_t i = 0; i < std::size(shuffles); ++i)
            {
                if ((breakBar && i % 3 != 1) || (bar < 4 && i % 2 == 0) || (end && i > 5) || (odd && i == 5))
                    continue;
                const auto offset = .0022 * ((i + size_t(bar)) % 4);
                strike(wires, hat, beat + shuffles[i] + offset, i % 3 ? -10.9f : -6.9f, i % 4 ? .62 : .89);
            }
            if (hot || (bar >= 7 && bar < 58 && bar % 4 == 3))
            {
                const auto start = beat + (end ? 2.802 : 2.903);
                strike(relays, tap, start, hot ? -4.5f : -7.f, .95);
                throwWindows.push_back({relays.id, {start - .035, start + .234}});
                if (hot && bar % 8 == 5) strike(relays, tap, beat + 1.271, -14.5f, .54);
            }
            if (end || (breakBar && odd) || (hot && bar % 8 == 6))
                strike(vent, breath, beat + 1.671, breakBar ? -5.4f : -11.0f);
            const int pitch = hot && bar % 8 == 7 ? 28 : hot && bar % 8 == 6 ? 35 : 30;
            if (!breakBar && bar >= 4 && bar < 62)
            {
                const auto stop = end ? 3.02 : 4.;
                if (end || bar % 8 == 4 || block == 6) writePulse(low, hold, local, pitch, stop);
                else if (odd) writePulse(low, reply, local, pitch, stop);
                else writePulse(low, refrain, local, pitch, stop);
                if (hot && odd) writePulse(moving, coil, local, pitch + 12, stop);
                else if (hot || (block == 2 && bar % 4 >= 2)) writePulse(moving, arc, local, pitch + 12, stop);
            }
            if (breakBar || (hot && bar % 4 != 0) || (bar >= 12 && bar % 4 == 3 && !end && block < 3))
                voiceChord(colour, local + (breakBar ? 1.384 : 2.123), breakBar ? 1.58 : .74,
                           bar % 8 >= 6 ? 2 : int(bar % 2), hot ? .65f : .75f);
        }
        for (auto [track, clip] : {std::pair{&floor, &low}, std::pair{&saw, &moving}, std::pair{&chord, &colour}})
            if (!clip->notes.empty()) track->clips.push_back(std::move(*clip));
    }
    if (!lane(saw, saw.instrumentPlugin, "rippleSaw",
         {{0, 0}, {78, 0}, {95, 28}, {107, 64}, {111.7, 18}, {128, 20},
          {138, 45, Interpolation::bezier, .29f, .74f}, {151, 97}, {159.8, 45}, {166, 73}, {176, 98},
          {190, 38}, {207, 91}, {223.5, 8}, {241, 0}}) ||
        !lane(saw, saw.instrumentPlugin, "layerBFilterPoleMorph",
         {{0, 0}, {95, 29}, {108, 79}, {111.7, 0}, {128, 0}, {139, 23}, {152, 88}, {158, 95},
          {170, 31}, {188, 83}, {197, 27}, {218, 83}, {233, 0}}) ||
        !lane(room, room.inserts.front(), "lateWidth",
         {{0, 67}, {84, 77}, {112, 101}, {120, 146}, {128, 46}, {136, 75}, {147, 129}, {155, 145},
          {166, 62}, {177, 107}, {200, 147}, {222, 100}, {250, 38}}))
        return Result::fail("Could not prepare the motion lanes.");

    const auto echoId = echo.id;
    song.tracks = {std::move(foot), std::move(hands), std::move(edges), std::move(wires), std::move(relays), std::move(vent),
        std::move(floor), std::move(saw), std::move(chord), std::move(drum), std::move(bass),
        std::move(echo), std::move(room), std::move(rail)};
    bool added = false;
    if (auto r = sendThrows::write(song, throwWindows, echoId, 0., .64f, added, .96f); r.failed()) return r;

    const auto midi = destination.getChildFile("Sources/MIDI");
    if (auto r = exportMidiArrangement(song, midi.getChildFile("Arc Furnace - score.mid")); r.failed()) return r;
    for (int index : {6, 7, 8})
        if (auto r = exportMidi(song, index, midi.getChildFile(song.tracks[size_t(index)].name + ".mid")); r.failed()) return r;
    std::vector<productionNotes::Lesson> lessons{
          {"Heat before the bass", "The small mono kick establishes the floor. The rim and hats hurry and hang back around it.",
           1, 8, {"Chamber kick", "Knuckle rim", "Wire hats"}, "Wire hats", 0, "swing"},
         {"Let the room hang", "The chord stabs collect a darker late plate during the break. The early taps keep their own position.",
           29, 32, {"Tempered chords", "Air gate", "Fume chamber"}, "Fume chamber", 0, "lateWidth"},
         {"Clear the bottom", "Low-only kick duck makes a pocket in the shared bass and saw bus while the independent F-sharp line takes the groove.",
           33, 40, {"Chamber kick", "F-sharp foot", "Arc saw", "Induction bus"}, "Induction bus", 0, "duckBelowHz"},
         {"Open the arc", "Layer B opens toward a shallower filter slope as the Ripple Saw lane widens and brightens its answer.",
           33, 40, {"Arc saw", "F-sharp foot"}, "Arc saw", -1, "rippleSaw"},
         {"Throw across the rails", "Entry channels alternate, while separate 112 and 169 millisecond clocks send the cross-fed reply to the other speaker.",
           33, 40, {"Relay strokes", "Split rail"}, "Split rail", 0, "rightTimeMs"},
         {"Heat the short return", "A separate rail catches the dry relays through crossing flanger feedback. Use Settings A/B on Alloy to swap its saved zero focus with the brighter active setting.",
           33, 40, {"Relay strokes", "Hot rail"}, "Hot rail", 1, "driveFocus"},
         {"Play out the groove", "The saw steps back and leaves room for the rolling bass, alternating echoes and swung hats.",
           53, 64, {"F-sharp foot", "Wire hats", "Split rail", "Arc saw"}, "Wire hats", 0, "swing"}};
    if (mastering)
    {
        lessons[0] = {"Hear the master in context", juce::String::fromUTF8(u8"Use Export → Compare loop mastering to hear both prints from the same performance at matching loudness."),
                       33, 40, {"Chamber kick", "F-sharp foot", "Arc saw", "Hot rail"}, {}, -1, {}};
        lessons.back() = {"Listen between the peaks", juce::String::fromUTF8(u8"On Beacon in the master’s Post FX, use Settings A/B to compare the saved 0.35× transient recovery with this mix’s 0.90×. Listen to how the groove comes back after the kick."),
                          33, 40, {"Chamber kick", "F-sharp foot", "Arc saw", "Split rail"}, {}, -1, {}};
    }
    const auto summary = mastering
        ? juce::String::fromUTF8(u8"An eight-bar mastering study with Arc Furnace’s original drop, an aligned pre-master audition and two Beacon transient recovery settings.")
        : "A 64-bar rolling tech-house track at 126 BPM. A short F-sharp bass follows the kick, while metallic throws and darker chord stabs widen into the drop.";
    if (auto r = productionNotes::publish(song, summary, lessons); r.failed())
        return r;
    if (auto r = saveSession(song); r.failed()) return r;
    output = std::move(song);
    return Result::ok();
}
}
