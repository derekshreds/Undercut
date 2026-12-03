#include "OffAxis.h"
#include "FactorySound.h"
#include "GrooveEcho.h"
#include "MidiFiles.h"
#include "ProductionNotes.h"
#include <algorithm>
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
constexpr double tempo = 127., secondsPerBeat = 60. / tempo, sampleRate = 48000.;
constexpr double tau = MathConstants<double>::twoPi;
constexpr auto media = "Sources/Audio/Off Axis";

enum Sound { kick, palm, cap, openCap, brushIn, brushOut, wood, skin, scrape, air };
struct Voice { const char* name; double seconds; float peak; };
constexpr Voice kit[] {
    {"Heel kick", .264, .94f}, {"Cotton clap", .192, .81f}, {"Cap tick", .081, .76f},
    {"Cap breath", .194, .75f}, {"Paper pull", .109, .76f}, {"Paper push", .088, .69f},
    {"Wood edge", .098, .74f}, {"Skin knock", .175, .74f}, {"Wire scrape", .239, .70f},
    {"Low draft", 3.5 * secondsPerBeat, .71f},
};

double noise(uint32_t& state)
{
    state ^= state << 13;
    state ^= state >> 17;
    state ^= state << 5;
    return double(state) / 2147483648. - 1.;
}

double bell(double t, double centre, double width)
{
    const auto position = (t - centre) / width;
    return std::exp(-position * position);
}

Result writeKit(const File& folder)
{
    if (auto result = folder.createDirectory(); result.failed()) return result;
    for (size_t index = 0; index < std::size(kit); ++index)
    {
        const auto sound = Sound(index);
        const auto& voice = kit[index];
        AudioBuffer<float> audio(2, roundToInt(sampleRate * voice.seconds));
        std::array<double, 2> slow{}, body{}, top{};
        uint32_t seed = 0xada4d149u + uint32_t(index) * 0x00958769u;
        double drumAngle = 0.;
        for (int i = 0; i < audio.getNumSamples(); ++i)
        {
            const double t = i / sampleRate;
            const auto shared = noise(seed);
            const double hz = sound == kick ? 52.6 + 92. * std::exp(-t * 162.) + 26. * std::exp(-t * 56.)
                                            : 172. + 57. * std::exp(-t * 60.);
            drumAngle += tau * hz / sampleRate;
            for (size_t channel = 0; channel < 2; ++channel)
            {
                const double difference = double(channel) - .5;
                const auto spread = sound == brushIn || sound == brushOut ? .44 : .21;
                const auto n = (1. - spread) * shared + spread * noise(seed);
                slow[channel] += .021 * (n - slow[channel]);
                body[channel] += .127 * (n - body[channel]);
                top[channel] += .61 * (n - top[channel]);
                const auto lo = body[channel] - slow[channel];
                const auto hi = top[channel] - body[channel];
                double y = 0.;
                switch (sound)
                {
                case kick:
                    y = std::sin(drumAngle) * std::exp(-t * 15.2) +
                        .17 * std::sin(2. * drumAngle + .39) * std::exp(-t * 34.) +
                        .092 * std::sin(tau * 1367. * t) * std::exp(-t * 291.);
                    y = std::tanh(1.23 * y);
                    break;
                case palm:
                {
                    double taps = .25 * std::exp(-t * 27.);
                    for (double offset : {0., .0087, .0175, .029})
                        if (t >= offset) taps += (offset > .02 ? .82 : .57) * std::exp(-(t - offset) * (offset > .02 ? 94. : 241.));
                    y = taps * (.65 * hi + .46 * lo) +
                        .11 * std::sin(tau * 819. * t + .3 * difference) * std::exp(-t * 68.);
                    break;
                }
                case cap:
                case openCap:
                {
                    const auto wire = std::sin(tau * (5543. + 9. * difference) * t + .58 * std::sin(tau * 3361. * t)) +
                                      .38 * std::sin(tau * 7249. * t + .17 * difference);
                    const auto envelope = std::exp(-t * (sound == cap ? 104. : 26.));
                    y = envelope * (.62 * hi + .12 * lo + .13 * wire);
                    break;
                }
                case brushIn:
                case brushOut:
                {
                    const bool pull = sound == brushIn;
                    const auto skin = bell(t, pull ? .0168 : .010, .0091) + .48 * bell(t, pull ? .040 : .031, .015);
                    const auto fibre = .61 * hi + .55 * lo + .045 * std::sin(tau * (2871. + 18. * difference) * t);
                    y = skin * fibre * (.89 + .11 * std::sin(tau * 67. * t));
                    break;
                }
                case wood:
                    y = .47 * std::sin(tau * 621. * t) * std::exp(-t * 104.) +
                        .31 * std::sin(tau * (1079. + 4. * difference) * t) * std::exp(-t * 170.) +
                        .15 * std::sin(tau * 2347. * t) * std::exp(-t * 233.) + .24 * hi * std::exp(-t * 192.);
                    break;
                case skin:
                    y = .72 * std::sin(drumAngle) * std::exp(-t * 47.) +
                        .18 * std::sin(1.53 * drumAngle + .34) * std::exp(-t * 75.) +
                        .14 * std::sin(2.39 * drumAngle) * std::exp(-t * 89.) + .20 * lo * std::exp(-t * 161.);
                    break;
                case scrape:
                    y = std::exp(-t * 14.) * (.82 * hi + .54 * lo + .18 * std::sin(tau * (486. * t + 231. * t * t) + .31 * difference)) *
                        (.73 + .27 * std::sin(tau * 43. * t));
                    break;
                case air:
                {
                    const auto x = t / voice.seconds;
                    y = std::sin(MathConstants<double>::pi * x) *
                        (.49 * slow[channel] + .22 * lo + .025 * std::sin(tau * (184. * t + 16. * t * t) + .6 * difference));
                    break;
                }
                }
                const auto fade = std::min(1., i / (sound == kick ? 14. : 24.)) *
                                  std::min(1., (audio.getNumSamples() - i) / 192.);
                audio.setSample(int(channel), i, float(y * fade));
            }
        }
        audio.applyGain(voice.peak / audio.getMagnitude(0, audio.getNumSamples()));
        std::unique_ptr<OutputStream> stream = folder.getChildFile(String(voice.name) + ".wav").createOutputStream();
        auto writer = WavAudioFormat().createWriterFor(stream, AudioFormatWriterOptions().withSampleRate(sampleRate)
                                                       .withNumChannels(2).withBitsPerSample(24));
        if (!writer || !writer->writeFromAudioSampleBuffer(audio, 0, audio.getNumSamples()) || !writer->flush())
            return Result::fail("Could not print " + String(voice.name));
    }
    return Result::ok();
}

Track channel(const char* type, const String& name, uint32_t tint, float gain, float pan = 0.f)
{
    auto track = makeTrack(type, name, 0);
    track.colour = Colour(tint);
    track.gain = gain;
    track.pan = pan;
    return track;
}

void hit(Track& track, Sound sound, double beat, float trim, double portion = 1.)
{
    const auto& voice = kit[size_t(sound)];
    const auto length = voice.seconds * portion;
    Clip clip;
    clip.name = voice.name;
    clip.file = String(media) + "/" + voice.name + ".wav";
    clip.beat = beat;
    clip.length = length / secondsPerBeat;
    clip.gain.trimDb = trim;
    clip.gain.fadeOut.start = std::max(0., length - .009);
    clip.gain.fadeOut.end = length;
    track.clips.push_back(std::move(clip));
}

void instrument(Track& track, PluginSlot slot)
{
    track.instrument = slot.identifier;
    track.instrumentPlugin = std::move(slot);
}

enum Part { load, lock, side, gap, pressure, offset, deck };
struct Passage { const char* name; int bars; uint32_t colour; };
constexpr Passage form[]{
    {"Load-in", 8, 0xff6b8e99}, {"Lock", 16, 0xffbca17f}, {"Side pull", 16, 0xff879bbf},
    {"Negative space", 8, 0xff777492}, {"Pressure return", 16, 0xffd09a80},
    {"Offset", 16, 0xff8cafaa}, {"Deck out", 16, 0xff818da5},
};
struct BassHit { double at, duration; int note; float velocity; };
constexpr BassHit pocketA[]{{.506, .34, 0, .89f}, {1.078, .17, 0, .55f}, {1.54, .28, 0, .76f},
                            {2.292, .36, 0, .81f}, {3.41, .26, 0, .78f}};
constexpr BassHit pocketB[]{{.515, .29, 0, .78f}, {.826, .14, 0, .56f}, {1.543, .31, 0, .90f},
                            {2.78, .23, 0, .66f}, {3.46, .25, -2, .75f}};
constexpr BassHit pocketC[]{{.502, .31, 0, .88f}, {1.30, .18, 0, .62f}, {1.56, .23, 0, .77f},
                            {2.23, .33, 0, .84f}, {2.78, .26, 3, .68f}, {3.55, .23, 0, .76f}};
constexpr BassHit sparse[]{{.506, .32, 0, .86f}, {1.543, .24, 0, .74f}, {2.512, .34, 0, .82f}};

template<size_t Count>
void addBass(Clip& low, Clip& body, const BassHit (&hits)[Count], double bar, bool holdBack, double limit)
{
    for (size_t i = 0; i < Count; ++i)
    {
        const auto& item = hits[i];
        if (item.at >= limit) break;
        const auto duration = std::min(item.duration, limit - item.at);
        const int note = 30 + item.note;
        low.notes.push_back({note, bar + item.at, duration, item.velocity});
        if (!holdBack || i % 2 == 0)
            body.notes.push_back({note + 12, bar + item.at + .005, duration * .93, item.velocity});
    }
}

Clip region(const Passage& part, int bar)
{
    Clip clip;
    clip.name = part.name;
    clip.beat = bar * 4.;
    clip.length = part.bars * 4.;
    return clip;
}
}

Result makeOffAxis(const File& folder, Session& output, bool swingEdit)
{
    if (folder.exists() && (!folder.isDirectory() || folder.getNumberOfChildFiles(File::findFilesAndDirectories) > 0))
        return Result::fail("Choose an empty folder for Off Axis.");
    if (auto r = createLayout(folder); r.failed()) return r;
    if (auto r = writeKit(folder.getChildFile(media)); r.failed()) return r;

    Session s;
    s.name = swingEdit ? "Off Axis - Swing edit" : "Off Axis";
    s.folder = folder;
    s.bpm = tempo;
    s.bars = 96;
    s.songEnd = 96 * 4.;
    s.loopStart = 224.;
    s.loopEnd = 256.;
    s.exportTailSeconds = 2.5;
    s.master = .97f;

    auto heel = channel("audio", "Heel kick", 0xffda987d, .79f);
    auto cotton = channel("audio", "Cotton clap", 0xffd2a79d, .52f);
    auto caps = channel("audio", "Caps", 0xff96b9c7, .39f, -.16f);
    auto paper = channel("audio", "Paper shuffle", 0xff9eacc9, .43f, .31f);
    auto skins = channel("audio", "Wood and skin", 0xffd5ae82, .53f, -.17f);
    auto wire = channel("audio", "Wire replies", 0xffb497ad, .55f, -.123f);
    auto draft = channel("audio", "Low draft", 0xff9e9bb9, .39f);
    const auto floorName = String::fromUTF8("F♯ floor");
    auto low = channel("midi", floorName, 0xff93c0a7, 1.43f);
    auto body = channel("midi", "Pressure bass", 0xff80b8a2, 1.27f);
    auto slate = channel("midi", "Slate chords", 0xffcba282, .86f);
    auto kitBus = channel("group", "Kit", 0xffa98a7e, .92f);
    auto lowBus = channel("group", "Floor bus", 0xff84a993, 1.10f);
    auto colours = channel("group", "Tone bus", 0xff9f8daa, .98f);
    auto room = channel("return", "Cloth room", 0xff9d9eb7, .72f);
    auto clocks = channel("return", swingEdit ? "Pocket swing" : "Side clocks", 0xff8aa9b8, swingEdit ? .84f : .79f);

    instrument(low, patch("vector", "Bass / Velvet Current", {{"oscAShape", 3}, {"oscATune", 0}, {"oscAUnison", 1},
        {"oscALevel", 100}, {"oscBLevel", 0}, {"layerBLevel", 0}, {"cutoff", 167}, {"resonance", 0},
        {"envAmount", 0}, {"ampAttack", 6}, {"ampDecay", 151}, {"ampSustain", 86}, {"ampRelease", 69},
        {"delayMix", 0}, {"lfoPitch", 0}, {"lfoFilter", 0}, {"output", -3.8f}}));
    instrument(body, patch("vector", "Motion / Accent Wings", {{"voiceMode", 1}, {"cutoff", 220},
        {"envAmount", 12}, {"resonance", 24}, {"ampAttack", 3.7f}, {"ampDecay", 182}, {"ampSustain", 66},
        {"ampRelease", 76}, {"filterAttack", 5}, {"filterDecay", 151}, {"filterSustain", 17}, {"stackMix", 81},
        {"stackSub", 15}, {"stackPhase", 21}, {"stackWidth", 0}, {"stackDetune", 17}, {"stackDrive", 6.2f},
        {"stackHarmonyDepth", 27}, {"rippleWheelDepth", 0}, {"layerBLevel", 7.2f}, {"layerBCutoff", 252},
        {"layerBResonance", 16}, {"layerBEnvAmount", 0}, {"oscCShape", 0}, {"oscCTune", 12},
        {"oscCUnison", 7}, {"oscCDetune", 21}, {"oscCWidth", 94}, {"oscCLevel", 84}, {"oscDLevel", 0},
        {"layerBAmpAttack", 10}, {"layerBAmpSustain", 77}, {"layerBAmpRelease", 112}, {"voiceLfoSync", 5},
        {"voiceLfoWave", 0}, {"route1MacroSource", 1}, {"route1Target", 0}, {"route1Depth", 32},
        {"route2MacroSource", 1}, {"route2Target", 7}, {"route2Depth", 79},
        {"route3MacroSource", 1}, {"route3Target", 10}, {"route3Depth", 100},
        {"route4Source", 13}, {"route4Target", 7}, {"route4Depth", 7.5f},
        {"route5Source", 13}, {"route5Target", 10}, {"route5Depth", 16},
        {"lfoPitch", 0}, {"lfoFilter", 0}, {"delayMix", 0}, {"output", -4.1f}}));
    instrument(slate, patch("vector", "Stack / Slow Bloom", {{"oscAShape", 0}, {"oscBShape", 2}, {"oscBTune", 0},
        {"oscBLevel", 29}, {"stackMix", 57}, {"stackDetune", 8.4f}, {"stackWidth", 33}, {"stackSub", 0},
        {"stackPM", 2}, {"stackDrive", 4}, {"cutoff", 398}, {"resonance", 17}, {"envAmount", 9},
        {"ampAttack", 13}, {"ampDecay", 235}, {"ampSustain", 24}, {"ampRelease", 195}, {"filterAttack", 9},
        {"filterDecay", 186}, {"lfoPitch", 0}, {"lfoFilter", 1.3f}, {"delayMix", 0}, {"output", -6.6f}}));

    heel.inserts = {patch("transient", "Tight Kick", {{"attack", 1.9f}, {"body", -3.4f}, {"mix", 73}})};
    lowBus.inserts = {patch("pulse-duck", "Kick Room", {{"depth", 4.8f}, {"attack", 1.1f}, {"hold", 12},
        {"recovery", 189}, {"shape", 15}, {"threshold", -28}})};
    lowBus.inserts.front().sidechainTrackId = heel.id;
    kitBus.inserts = {patch("compressor", "", {{"threshold", -17}, {"ratio", 1.52f}, {"attack", 18}, {"release", 105}, {"mix", 36}})};
    slate.inserts = {patch("chorus", "Half-note sway", {{"depth", 2.4f}, {"lowCut", 271}, {"tone", 4520}, {"mix", 20}})};
    slate.postFx = {patch("parallax", "", {{"cross1", 196}, {"band1Width", 0}})};
    room.inserts = {patch("reverb", "Vocal plate", {{"decay", .56f}, {"size", 25}, {"mix", 100}})};
    auto dual = patch("echo", "Dotted bounce", {{"dualClock", 1}, {"leftDivision", 4}, {"rightDivision", 5},
        {"crossfeed", 76}, {"feedback", 28}, {"lowCut", 255}, {"highCut", 3080}, {"width", 89}, {"mix", 100}});
    const bool splitClocks = dual.state.isNotEmpty();
    clocks.inserts = {swingEdit ? grooveEcho::pocketSwing() : splitClocks ? std::move(dual) :
        patch("echo", "Dotted bounce", {{"feedback", 28}, {"lowCut", 255}, {"highCut", 3080}, {"width", 89}, {"mix", 100}})};
    s.masterInserts = {patch("compressor", "", {{"threshold", -13}, {"ratio", 1.38f}, {"attack", 29}, {"release", 107}, {"mix", 37}})};
    s.masterPostFx = {patch("limiter", "", {{"drive", 4.1f}, {"truePeak", 1}, {"ceiling", -1}, {"release", 97}})};
    for (const auto* track : {&low, &body, &slate})
        if (track->instrumentPlugin.state.isEmpty()) return Result::fail("Could not load " + track->name);
    for (const auto* track : {&heel, &kitBus, &lowBus, &slate, &room, &clocks})
        if (track->inserts.front().state.isEmpty()) return Result::fail("Could not prepare " + track->name);
    if (slate.postFx.front().state.isEmpty() || s.masterInserts.front().state.isEmpty() ||
        s.masterPostFx.front().state.isEmpty())
        return Result::fail("Could not prepare Off Axis output processing.");

    for (auto* track : {&heel, &cotton, &caps, &paper, &skins}) track->outputId = kitBus.id;
    for (auto* track : {&low, &body}) track->outputId = lowBus.id;
    for (auto* track : {&wire, &draft, &slate}) track->outputId = colours.id;
    cotton.sends.push_back({room.id, .16f});
    skins.sends.push_back({room.id, .15f});
    slate.sends.push_back({room.id, .10f});

    std::vector<Point> echoSend{{0., 0.f}}, chordFilter;
    int firstBar = 0;
    for (size_t index = 0; index < std::size(form); ++index)
    {
        const auto part = Part(index);
        const auto& passage = form[index];
        SongSection section;
        section.name = passage.name;
        section.beat = firstBar * 4.;
        section.colour = Colour(passage.colour);
        s.sections.push_back(section);
        auto floorScore = region(passage, firstBar);
        auto bodyScore = region(passage, firstBar);
        auto chordScore = region(passage, firstBar);
        for (int local = 0; local < passage.bars; ++local)
        {
            const int bar = firstBar + local;
            const double at = 4. * bar;
            const double noteBar = local * 4.;
            const bool dropTail = (part == side || part == pressure || part == offset) && local == passage.bars - 1;
            const bool breakKick = part == gap && local < 6;
            const bool outgoing = part == deck && local >= 8;
            const bool sawLift = part == pressure && (local == 13 || local == 14);
            const bool bassHere = (part != load || local >= 4) && (part != gap || local >= 5) && !outgoing;
            const int kickCount = dropTail || (part == gap && local == 7) ? 3 : part == deck && local == 15 ? 1 : 4;
            if (!breakKick)
                for (int quarter = 0; quarter < kickCount; ++quarter)
                    hit(heel, kick, at + quarter, quarter == 0 ? 0.f : -.22f * (1 + (bar + quarter) % 3));

            if ((part != load || local >= 2) && (!breakKick || local == 3) && (part != deck || local < 13))
            {
                hit(cotton, palm, at + 1.009 + .0022 * (bar % 3), -1.9f + .33f * (bar % 4));
                if (!dropTail && !(part == gap && local < 6)) hit(cotton, palm, at + 3.016, -.35f);
                if (part == pressure && local % 8 == 5) hit(cotton, palm, at + 3.79, -16.f, .47);
            }

            if ((part != gap || local == 2 || local >= 5) && (part != deck || local < 15))
            {
                constexpr std::array<std::pair<double, float>, 6> closed{{
                    {.283, -8.9f}, {.783, -4.5f}, {1.782, -6.2f}, {2.288, -7.1f}, {2.785, -3.7f}, {3.785, -5.1f}}};
                for (size_t h = 0; h < closed.size(); ++h)
                {
                    const auto [step, trim] = closed[h];
                    if ((dropTail && step > 3.) || (h == 2 && bar % 4 == 1) || (outgoing && h % 2 == 0) ||
                        (sawLift && h == 4))
                        continue;
                    hit(caps, cap, at + step + .0014 * ((bar + int(h)) % 3), trim - .35f * (bar % 3), .84);
                }
                if (!breakKick && !outgoing && part != load)
                    for (int quarter : {0, 1, 2, 3})
                    {
                        if ((quarter == 1 && (bar % 2 == 0)) || (quarter == 2 && bar % 4 == 1) ||
                            (quarter == 3 && dropTail) || (sawLift && quarter >= 2))
                            continue;
                        hit(caps, openCap, at + quarter + .511, quarter == 3 ? -2.f : -4.2f, quarter == 3 ? .88 : .66);
                    }
            }

            if ((!breakKick || local >= 4) && (part != deck || local < 12))
            {
                constexpr double timing[]{.277, .754, 1.295, 1.784, 2.293, 2.757, 3.293, 3.791};
                for (int i = 0; i < 8; ++i)
                {
                    if ((i == 0 && bar % 2) || (i == 4 && bar % 4 == 2) || (i >= 6 && dropTail))
                        continue;
                    const float accent = i == 2 || i == 5 || i == 7 ? -2.4f : -7.6f;
                    hit(paper, (i + bar) % 3 ? brushIn : brushOut, at + timing[i] + .0021 * ((i + bar) % 4),
                        accent - .37f * (bar % 3));
                }
            }

            if (!breakKick && !outgoing)
            {
                hit(skins, wood, at + (bar % 2 ? 1.288 : .793), -4.3f);
                if (!dropTail) hit(skins, wood, at + (bar % 2 ? 3.31 : 2.279), -7.1f, .81);
                if (bar % 4 == 2 || (part == pressure && local % 4 == 0))
                    hit(skins, skin, at + (bar % 2 ? 2.257 : 2.79), -4.5f, .87);
            }
            else if (part == gap && (local == 0 || local == 2 || local == 4))
                hit(skins, skin, at + .754, -6.6f);

            const bool throwHere = ((part == side || part == offset) && local % 4 == 3) ||
                                   (part == pressure && local % 8 == 6) || (part == gap && (local == 1 || local == 5));
            const bool swingReply = swingEdit && part == pressure && local >= 9 && local % 2 == 1;
            if (throwHere || swingReply)
            {
                const auto beat = at + (swingReply ? (local % 4 == 1 ? 2.783 : 2.304) : dropTail ? 2.788 : 3.302);
                const auto amount = swingReply ? (local >= 13 ? .70f : .57f) : .53f;
                hit(wire, scrape, beat, swingReply ? (local >= 13 ? -5.1f : -7.2f) : part == gap ? -5.f : -3.4f,
                    swingReply ? .49 : 1.);
                echoSend.insert(echoSend.end(), {{beat - .13, 0.f}, {beat - .012, amount},
                    {beat + .40, amount}, {beat + .59, 0.f}});
            }
            if ((part == gap && (local == 0 || local == 4)) ||
                ((part == side || part == offset || part == pressure) && local == passage.bars - 1))
                hit(draft, air, at + .48, part == gap ? -8.1f : -13.6f, .9);

            if (bassHere)
            {
                const double limit = dropTail ? 2.95 : 4.;
                if (part == load || part == gap || part == deck)
                    addBass(floorScore, bodyScore, sparse, noteBar, part != deck, limit);
                else if (bar % 4 == 2 && (part == pressure || part == offset))
                    addBass(floorScore, bodyScore, pocketC, noteBar, false, limit);
                else if (bar % 2)
                    addBass(floorScore, bodyScore, pocketB, noteBar, false, limit);
                else
                    addBass(floorScore, bodyScore, pocketA, noteBar, false, limit);
            }

            const bool answer = (part == lock && local >= 4) || part == side ||
                                part == pressure || part == offset || (part == gap && local < 5);
            if (answer && (local % 4 == 1 || local % 4 == 3))
            {
                const double noteAt = noteBar + (part == gap ? .79 : local % 4 == 1 ? 1.78 : 2.76);
                const double length = part == gap ? .96 : .36;
                chordScore.notes.push_back({54, noteAt, length, .57f});
                chordScore.notes.push_back({57, noteAt + .019, length * .94, .51f});
                chordScore.notes.push_back({local % 8 == 3 ? 59 : 61, noteAt + .026, length * .89, .44f});
            }
            if (bar % 2 == 0)
            {
                const float cutoff = part == gap ? 316.f + 17.f * local : part == pressure ? 496.f : 419.f;
                chordFilter.push_back({at, cutoff});
                chordFilter.push_back({at + 4.65, cutoff * (bar % 4 == 2 ? 1.22f : 1.08f), Interpolation::bezier, .24f, .68f});
            }
        }
        if (part == pressure && !floorScore.notes.empty() && !bodyScore.notes.empty())
        {
            const auto linked = Uuid().toString();
            floorScore.clipGroupId = linked;
            bodyScore.clipGroupId = linked;
        }
        if (!floorScore.notes.empty()) low.clips.push_back(std::move(floorScore));
        if (!bodyScore.notes.empty()) body.clips.push_back(std::move(bodyScore));
        if (!chordScore.notes.empty()) slate.clips.push_back(std::move(chordScore));
        firstBar += passage.bars;
    }

    wire.sends.push_back({clocks.id, 0.f, false, true, std::move(echoSend)});
    const std::vector<Point> rise{
        {0,0}, {117,0}, {128,23,Interpolation::bezier,.22f,.68f}, {132,8}, {145,38}, {154,15}, {160,0},
        {192,0}, {207,0}, {220,31,Interpolation::bezier,.20f,.74f}, {223,0}, {225,0},
        {235,64,Interpolation::bezier,.24f,.79f}, {238,23}, {241,13},
        {249,89,Interpolation::bezier,.20f,.76f}, {251,89}, {255,0}, {282,0},
        {291,33,Interpolation::bezier,.20f,.69f}, {298,0}, {384,0}
    };
    if (!factorySound::lane(body, body.instrumentPlugin, "macro1", rise) ||
        !factorySound::lane(slate, slate.instrumentPlugin, "cutoff", chordFilter))
        return Result::fail("Could not bind Off Axis automation.");
    slate.automation = {{0, .86f}, {154, .86f}, {161, .98f}, {184, .84f}, {320, .75f}, {335, .46f}, {351, 0.f}};
    s.tracks = {std::move(heel), std::move(cotton), std::move(caps), std::move(paper),
        std::move(skins), std::move(low), std::move(body), std::move(slate), std::move(wire),
        std::move(draft), std::move(kitBus), std::move(lowBus), std::move(colours), std::move(room), std::move(clocks)};
    const auto scoreFolder = folder.getChildFile("Sources/MIDI");
    if (auto r = exportMidiArrangement(s, scoreFolder.getChildFile("Off Axis - complete score.mid")); r.failed()) return r;
    for (int index : {5, 6, 7})
        if (auto r = exportMidi(s, index, scoreFolder.getChildFile(s.tracks[size_t(index)].name + ".mid")); r.failed())
            return r;

    std::vector<productionNotes::Lesson> lessons{
        {"Kick and paper", "The heel lands straight while the two paper samples trade soft and hard strokes just behind the grid. Open Crest Transient on the kick and listen to how Body changes the space before the first bass note.",
         5, 12, {"Heel kick", "Paper shuffle", "Wood and skin", "Pressure bass"}, "Heel kick", 0, "body"},
        {String::fromUTF8("The F♯ pocket"), String::fromUTF8("F♯ floor holds the weight. Pressure bass lands just behind it an octave up, and the kick independently triggers Pulse Duck. Listen to the gain recover into the first offbeat before changing Recovery."),
         9, 24, {"Heel kick", floorName, "Pressure bass", "Floor bus"}, "Floor bus", 0, "recovery"},
        {"A low chord answer", "The three-note slate chord answers only selected bars. Orbit follows a half note while the following Parallax keeps its low band centered, leaving the hats and the middle of the mix clear.",
         25, 32, {"Slate chords", "Cloth room", "Caps"}, "Slate chords", 0, "mix"},
        {"Throw the wire across", splitClocks
            ? "The send follows individual wire scrapes. The left repeat arrives at an eighth note and the right at a dotted eighth. Cross-feedback carries selected tails across the stereo field."
            : "The send follows individual wire scrapes and opens into a dotted-eighth ping-pong. The filtered tail moves across the stereo field and leaves the kick dry.",
         33, 40, {"Wire replies", "Side clocks", "Caps"}, "Side clocks", 0, splitClocks ? "leftDivision" : "division"},
        {"Leave a hole", "The kick drops away while skin, low air and spare chords hold the pulse. The short room keeps the attacks close. The floor arrives before the full kit returns.",
         41, 48, {"Heel kick", "Wood and skin", "Low draft", "Slate chords", "Cloth room"}, "Cloth room", 0, "decay"},
        {"Feed the saw into the phrase", String::fromUTF8("Macro 1 opens Pressure bass across three Vector routes, two filter cutoffs and the wide saw layer's gain. The F♯ floor stays independent in the mix. Its matching Pressure return clip is linked to the mid-bass clip for arrangement edits. Listen to the sweep rise, recede and return on the last phrase."),
         53, 64, {"Pressure bass", floorName, "Heel kick", "Paper shuffle"}, "Pressure bass", -1, "macro1"},
        {"Hand back the deck", "The chord cutoff tightens the slate replies before the tonal layers leave. The closing bars keep a straight kick and a shrinking percussion pattern with room for an incoming mix.",
         77, 96, {"Slate chords", "Pressure bass", "Caps", "Heel kick"}, "Slate chords", -1, "cutoff"}
    };
    if (swingEdit)
        lessons[3] = {"Swing the wire", "In the last eight bars of Pressure return, short wire taps feed a fully wet Echo return. The first reply comes early on the left and the second lands later on the right. Try Swing at 50% and 66.7% while the kick and bass hold the same pocket.",
                       57, 64, {"Wire replies", "Pocket swing"}, "Pocket swing", 0, "swing"};
    if (auto r = productionNotes::publish(s,
        String::fromUTF8(swingEdit
            ? "A stereo swing edit of the original 127 BPM club arrangement in F♯. Short metallic taps throw across the speakers over the centered sub and widening saw lift. Start with Swing the wire."
            : "An original 127 BPM club arrangement in F♯. Start with the dry kick and paper groove, find the weight in the offbeat bass, then follow the side-clock replies and the short, widening saw lifts."),
        lessons); r.failed())
        return r;
    if (auto r = saveSession(s); r.failed()) return r;
    output = std::move(s);
    return Result::ok();
}
}
