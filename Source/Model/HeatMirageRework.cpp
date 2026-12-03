#include "HeatMirageRework.h"
#include "FactorySound.h"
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
constexpr double tempo = 126., beatSeconds = 60. / tempo, rate = 48000.;
constexpr double tau = MathConstants<double>::twoPi;
constexpr auto media = "Sources/Audio/Heat Mirage - Club Mix";

enum Sound { kick, clap, hat, openHat, shaker, rim, tom, metal, scrape, darkAir };
struct OneShot { const char* name; Sound sound; double seconds; float peak; };
constexpr OneShot kit[]{{"Club kick", kick, .337, .93f}, {"Dry palms", clap, .23, .86f},
    {"Closed brass", hat, .092, .77f}, {"Open brass", openHat, .24, .72f},
    {"Brush grain", shaker, .104, .70f}, {"Soft rim", rim, .107, .77f},
    {"Low skin", tom, .197, .75f}, {"Rail hat", metal, .117, .69f},
    {"Dust scrape", scrape, .287, .74f}, {"Dark air", darkAir, 4. * beatSeconds, .72f}};

double noise(std::uint32_t& state)
{
    state ^= state << 13;
    state ^= state >> 17;
    state ^= state << 5;
    return double(state) / 2147483648. - 1.;
}

Result printKit(const File& folder)
{
    if (auto r = folder.createDirectory(); r.failed()) return r;
    for (const auto& one : kit)
    {
        AudioBuffer<float> data(2, roundToInt(one.seconds * rate));
        std::array<double, 2> low{}, band{};
        std::uint32_t seed = 0x359bac13u + 782443u * unsigned(one.sound);
        double kickPhase = 0., tomPhase = 0.;
        for (int i = 0; i < data.getNumSamples(); ++i)
        {
            const auto t = i / rate;
            const auto x = t / one.seconds;
            kickPhase += tau * (49. + 102. * std::exp(-t * 143.) + 28. * std::exp(-t * 44.)) / rate;
            tomPhase += tau * (181. + 52. * std::exp(-t * 53.)) / rate;
            const auto shared = noise(seed);
            for (int ch = 0; ch < 2; ++ch)
            {
                const auto n = .77 * shared + .23 * noise(seed);
                low[size_t(ch)] += .109 * (n - low[size_t(ch)]);
                band[size_t(ch)] += .50 * (n - low[size_t(ch)] - band[size_t(ch)]);
                const auto filtered = band[size_t(ch)];
                double value = 0.;
                switch (one.sound)
                {
                case kick:
                    value = std::sin(kickPhase) * std::exp(-t * 12.8) +
                            .17 * std::sin(kickPhase * 2. + .4) * std::exp(-t * 25.) +
                            .135 * std::sin(tau * 1460. * t) * std::exp(-t * 338.);
                    value = std::tanh(value * 1.17);
                    break;
                case clap:
                {
                    double envelope = .38 * std::exp(-t * 23.);
                    for (const auto offset : {0., .0105, .0238})
                        if (t >= offset) envelope += std::exp(-(t - offset) * (offset == .0238 ? 75. : 205.));
                    value = envelope * (.94 * filtered + .13 * std::sin(tau * (823. + 6. * ch) * t) * std::exp(-t * 32.));
                    break;
                }
                case hat:
                case openHat:
                case metal:
                {
                    const auto scrapeTone = std::sin(tau * (4741. + 21. * ch) * t +
                                            .71 * std::sin(tau * 6917. * t)) +
                                            .59 * std::sin(tau * 6329. * t + .46 * std::sin(tau * 2503. * t));
                    const double decay = one.sound == openHat ? 19. : one.sound == metal ? 55. : 73.;
                    value = std::exp(-t * decay) * (.67 * (n - low[size_t(ch)]) + .24 * scrapeTone);
                    break;
                }
                case shaker:
                    value = (std::exp(-std::pow((t - .016) * 110., 2.)) + .41 * std::exp(-std::pow((t - .043) * 85., 2.))) *
                            (.77 * filtered + .31 * (n - low[size_t(ch)]));
                    break;
                case rim:
                    value = .78 * std::sin(tau * 657. * t) * std::exp(-t * 128.) +
                            .45 * std::sin(tau * (1517. + 5. * ch) * t) * std::exp(-t * 202.) +
                            filtered * std::exp(-t * 186.) * .52;
                    break;
                case tom:
                    value = std::sin(tomPhase) * std::exp(-t * 45.) +
                            .20 * std::sin(tomPhase * 2.37 + .6) * std::exp(-t * 69.) + .11 * filtered * std::exp(-t * 200.);
                    break;
                case scrape:
                    value = (filtered * .76 + .14 * std::sin(tau * (734. * t + 118. * t * t) + ch * .2)) *
                            std::exp(-t * 15.) * (.72 + .28 * std::cos(tau * 41. * t));
                    break;
                case darkAir:
                    value = x * x * (.42 * low[size_t(ch)] + .19 * filtered +
                                   .043 * std::sin(tau * (278. * t + 83. * t * t) + ch * .45));
                    break;
                }
                const double fade = std::min(1., i / (one.sound == kick ? 14. : 21.)) *
                                    std::min(1., (data.getNumSamples() - i) / 200.);
                data.setSample(ch, i, float(value * fade));
            }
        }
        data.applyGain(one.peak / std::max(data.getMagnitude(0, data.getNumSamples()),
                                           data.getMagnitude(1, data.getNumSamples())));
        auto out = folder.getChildFile(String(one.name) + ".wav").createOutputStream();
        std::unique_ptr<OutputStream> stream(std::move(out));
        auto writer = WavAudioFormat().createWriterFor(stream, AudioFormatWriterOptions().withSampleRate(rate)
            .withNumChannels(2).withBitsPerSample(24));
        if (!writer || !writer->writeFromAudioSampleBuffer(data, 0, data.getNumSamples()) || !writer->flush())
            return Result::fail("Could not print " + String(one.name));
    }
    return Result::ok();
}

Track make(const char* type, const char* name, uint32 tint, float gain, float pan = 0.f)
{
    auto t = makeTrack(type, name, 0);
    t.colour = Colour(tint);
    t.gain = gain;
    t.pan = pan;
    return t;
}

void hit(Track& track, Sound sound, double at, float trim, double fraction = 1.)
{
    const auto& one = kit[size_t(sound)];
    const double seconds = one.seconds * fraction;
    Clip c;
    c.name = one.name;
    c.file = String(media) + "/" + one.name + ".wav";
    c.beat = at;
    c.length = seconds / beatSeconds;
    c.gain.trimDb = trim;
    c.gain.fadeOut.start = std::max(0., seconds - .010);
    c.gain.fadeOut.end = seconds;
    track.clips.push_back(std::move(c));
}

enum Part { door, piston, swerve, blackout, returnGroove, stagger, exitGroove };
struct Section { const char* label; int bars; uint32 tint; };
constexpr Section shape[] {{"Door groove", 16, 0xff608c98}, {"Piston", 16, 0xffbd876e}, {"Swerve", 16, 0xff7a88b0},
                           {"Black room", 8, 0xff977a8e}, {"Back in", 16, 0xffdcab80}, {"Stagger", 16, 0xff9aa1bc},
                           {"After hours", 16, 0xff80a497}};
struct BassHit { int step; double length; int transpose; float velocity; };
constexpr BassHit pocketA[]{{2,.28,0,.92f}, {5,.15,0,.67f}, {7,.14,0,.58f}, {10,.28,0,.91f}, {13,.19,0,.71f}, {15,.15,-2,.57f}};
constexpr BassHit pocketB[]{{2,.20,0,.88f}, {3,.16,0,.63f}, {6,.34,0,.94f}, {9,.14,0,.64f}, {10,.24,0,.83f}, {14,.30,3,.77f}};
constexpr BassHit pocketC[]{{2,.25,0,.9f}, {5,.16,0,.68f}, {6,.19,0,.85f}, {10,.36,0,.94f}, {12,.13,0,.46f}, {14,.26,-2,.73f}};
constexpr BassHit pocketSparse[]{{2,.33,0,.87f}, {6,.26,0,.80f}, {10,.25,0,.86f}, {13,.18,0,.62f}};

double position(int step, double swing) { return .25 * step + ((step & 1) ? swing : 0.); }

template<size_t Count>
void bass(Clip& sub, Clip& body, const BassHit (&pattern)[Count], double start, int anchor, double stop = 4.)
{
    for (const auto& n : pattern)
    {
        const auto at = position(n.step, .037);
        if (at >= stop) break;
        const auto duration = std::min(n.length, stop - at);
        sub.notes.push_back({anchor + n.transpose, start + at, duration, n.velocity});
        body.notes.push_back({anchor + n.transpose + 12, start + at + .006,
                              std::max(.012, duration * .84 - .006), n.velocity});
    }
}

void putInstrument(Track& track, PluginSlot slot)
{
    track.instrument = slot.identifier;
    track.instrumentPlugin = std::move(slot);
}

bool optionalEffect(Track& track, PluginSlot slot)
{
    if (slot.state.isEmpty()) return false;
    track.inserts.push_back(std::move(slot));
    return true;
}
}

Result makeHeatMirageRework(const File& folder, Session& output)
{
    if (folder.exists() && (!folder.isDirectory() || folder.getNumberOfChildFiles(File::findFilesAndDirectories) > 0))
        return Result::fail("Choose an empty folder for Heat Mirage - Club Mix.");
    if (auto r = createLayout(folder); r.failed()) return r;
    if (auto r = printKit(folder.getChildFile(media)); r.failed()) return r;

    Session s;
    s.name = "Heat Mirage - Club Mix";
    s.folder = folder;
    s.bpm = tempo;
    s.bars = 104;
    s.songEnd = 416.;
    s.loopStart = 224.;
    s.loopEnd = 288.;
    s.exportTailSeconds = 3.0;
    s.master = .97f;
    auto kickTrack = make("audio", "Club kick", 0xffe79b82, .77f);
    auto clapTrack = make("audio", "Dry palms", 0xffd19a96, .55f);
    auto hats = make("audio", "Pocket hats", 0xff9ebdcc, .29f, -.08f);
    auto brushes = make("audio", "Brush pocket", 0xffa6adc5, .36f, .24f);
    auto steps = make("audio", "Rim and skin", 0xffe0ae89, .61f, -.19f);
    auto rails = make("audio", "Ghost rails", 0xffa5bdb9, .34f, .19f);
    auto dust = make("audio", "Dust replies", 0xffb38fa7, .68f, -.11f);
    auto air = make("audio", "Dark air", 0xff9ea7b6, .53f);
    auto sub = make("midi", "E sub", 0xff92beab, 1.42f);
    auto body = make("midi", "Rolling body", 0xff70bd99, 1.34f);
    auto stabs = make("midi", "Window stabs", 0xffd0aa88, .79f);
    auto drums = make("group", "Drum pocket", 0xffc3a28c, .94f);
    auto lows = make("group", "Low end", 0xff8eac99, 1.56f);
    auto texture = make("group", "Textures", 0xffada0ba, 1.02f);
    auto room = make("return", "Short room", 0xff9da0bd, .68f);
    auto dub = make("return", "Dub return", 0xff9f9aba, .77f);

    putInstrument(sub, patch("vector", "Bass / Velvet Current", {{"oscAShape", 3}, {"oscATune", 0},
        {"oscAUnison", 1}, {"oscALevel", 99}, {"oscBLevel", 0}, {"layerBLevel", 0}, {"cutoff", 185},
        {"resonance", 0}, {"envAmount", 0}, {"ampAttack", 6}, {"ampDecay", 155}, {"ampSustain", 84},
        {"ampRelease", 66}, {"lfoPitch", 0}, {"lfoFilter", 0}, {"delayMix", 0}, {"output", -3.7f}}));
    putInstrument(body, patch("vector", "Stack / Rubber Relay", {{"oscAShape", 2}, {"oscALevel", 78},
        {"stackMix", 69}, {"stackDetune", 4.8f}, {"stackWidth", 0}, {"stackPM", 11}, {"stackSub", 5},
        {"stackDrive", 7.3f}, {"cutoff", 225}, {"resonance", 36}, {"envAmount", 22}, {"ampAttack", 5},
        {"ampDecay", 158}, {"ampSustain", 51}, {"ampRelease", 63}, {"filterDecay", 136}, {"delayMix", 0},
        {"output", -4.8f}}));
    putInstrument(stabs, patch("vector", "Stack / Slow Bloom", {{"oscAShape", 0}, {"oscBShape", 2}, {"oscBTune", 0},
        {"oscBLevel", 29}, {"stackMix", 72}, {"stackDetune", 9.6f}, {"stackWidth", 44}, {"stackSub", 0},
        {"stackPM", 0}, {"stackDrive", 3.6f}, {"cutoff", 508}, {"resonance", 22}, {"envAmount", 12},
        {"ampAttack", 9}, {"ampDecay", 222}, {"ampSustain", 19}, {"ampRelease", 189}, {"filterAttack", 5},
        {"filterDecay", 173}, {"lfoPitch", .7f}, {"lfoFilter", .8f}, {"delayMix", 0}, {"output", -5.4f}}));
    for (const auto* t : {&sub, &body, &stabs})
        if (t->instrumentPlugin.state.isEmpty()) return Result::fail("Could not prepare " + t->name);

    const bool useChorus = optionalEffect(stabs, patch("chorus", "", {{"rate", .27f}, {"depth", 1.8f}, {"time", 15},
        {"spread", 70}, {"lowCut", 220}, {"tone", 4800}, {"mix", 23}, {"trim", 0}}));
    const bool useFlanger = optionalEffect(rails, patch("flanger", "", {{"rate", .18f}, {"depth", 1.5f}, {"time", 2.7f},
        {"spread", 60}, {"feedback", 26}, {"polarity", 0}, {"mix", 19}, {"trim", 0}}));
    const bool useCrusher = optionalEffect(dust, patch("crusher", "", {{"bits", 10}, {"rate", 9500}, {"drive", 2},
        {"tone", 4100}, {"mix", 23}, {"trim", 0}, {"smooth", 20}}));
    const bool useEcho = optionalEffect(dub, patch("echo", "Dotted bounce", {{"feedback", 26}, {"lowCut", 220},
        {"highCut", 3800}, {"width", 76}, {"mix", 100}}));
    room.inserts = {patch("reverb", "Vocal plate", {{"decay", .48f}, {"size", 24}, {"mix", 100}})};
    if (room.inserts.front().state.isEmpty()) return Result::fail("Could not prepare the drum room.");
    body.inserts = {patch("eq", "", {{"bass", -8}, {"bassHz", 86}, {"mid", 1.3f}, {"midHz", 239}})};
    stabs.postFx = {patch("parallax", "", {{"cross1", 170}, {"band1Width", 0}})};
    if (stabs.postFx.front().state.isEmpty()) return Result::fail("Could not center the stab lows.");
    lows.inserts = {patch("compressor", "", {{"threshold", -22}, {"ratio", 2.8f}, {"attack", 3}, {"release", 101}, {"mix", 70}})};
    lows.inserts.front().sidechainTrackId = kickTrack.id;
    drums.inserts = {patch("compressor", "", {{"threshold", -19}, {"ratio", 1.52f}, {"attack", 17}, {"release", 93}, {"mix", 36}})};
    for (auto* t : {&kickTrack, &clapTrack, &hats, &brushes, &steps, &rails}) t->outputId = drums.id;
    for (auto* t : {&sub, &body}) t->outputId = lows.id;
    for (auto* t : {&stabs, &dust, &air}) t->outputId = texture.id;

    std::vector<Point> bassCut, stabCut, flangerMix, dubSend{{0., .0f}};
    int offset = 0;
    for (int i = 0; i < int(std::size(shape)); ++i)
    {
        const auto part = Part(i);
        const auto& section = shape[i];
        SongSection marker;
        marker.name = section.label;
        marker.beat = 4. * offset;
        marker.colour = Colour(section.tint);
        s.sections.push_back(marker);
        Clip low, mid, harmony;
        for (auto* c : {&low, &mid, &harmony})
        {
            c->name = section.label;
            c->beat = 4. * offset;
            c->length = 4. * section.bars;
        }
        for (int bar = 0; bar < section.bars; ++bar)
        {
            const double at = 4. * bar;
            const double beat = 4. * (offset + bar);
            const bool gap = (part == swerve || part == blackout || part == stagger) && bar + 1 == section.bars;
            const bool full = part != blackout && (part != exitGroove || bar < 14);
            const bool bassOn = (part != door || bar >= 4) && part != blackout && (part != exitGroove || bar < 9);
            const int beats = gap ? 3 : 4;
            if (full)
                for (int p = 0; p < beats; ++p) hit(kickTrack, kick, beat + p, p == 0 ? 0.f : -.45f);
            if (part == blackout && bar >= 4)
            {
                hit(steps, tom, beat, -4.8f);
                hit(steps, tom, beat + 2.5, -8.f);
            }
            if (full && (part != door || bar >= 2))
            {
                hit(clapTrack, clap, beat + 1.011 + .0015 * (bar % 3), -1.2f);
                if (!gap) hit(clapTrack, clap, beat + 3.014, -.15f);
                if (bar % 8 == 5 && !gap) hit(clapTrack, clap, beat + 3.795, -17.f, .40);
            }
            if ((part != blackout || bar >= 4) && (part != exitGroove || bar < 13))
            {
                for (auto [step, level] : std::array<std::pair<int, float>, 8>{{{1,-9.f},{3,-5.2f},{5,-9.8f},{7,-4.6f},
                                                                               {9,-8.1f},{11,-5.1f},{13,-8.9f},{15,-6.4f}}})
                    if ((!gap || step < 12) && (step != 5 || bar % 4 != 1))
                        hit(hats, hat, beat + position(step, .048), level + .35f * (bar % 3), .85);
                if (full && part != door && (part != swerve || bar >= 4))
                    for (int p = 0; p < beats; ++p)
                        if (p != 2 || bar % 4 != 2)
                            hit(hats, openHat, beat + p + .504, p == 3 ? -.8f : -2.5f, p == 3 ? .87 : .64);
            }
            if ((part != exitGroove || bar < 15) && (part != blackout || bar >= 4))
            {
                constexpr int shuffles[]{1, 4, 7, 10, 11, 14, 15};
                for (const int step : shuffles)
                    if ((!gap || step < 12) && (step != 1 || bar % 2 == 0))
                        hit(brushes, shaker, beat + position(step, .053) + .0015 * ((bar + step) % 5),
                            (step % 2 ? -3.f : -7.f) - .45f * ((bar + step) % 3));
            }
            if (full)
            {
                hit(steps, rim, beat + position(bar % 2 == 0 ? 3 : 7, .042), -3.4f);
                if (!gap) hit(steps, rim, beat + (bar % 2 == 0 ? 2.25 : 3.28), -6.7f);
                if (bar % 4 == 2 || (part == returnGroove && bar % 4 == 0))
                    hit(steps, tom, beat + 2.285, -5.3f, .84);
            }
            const bool railPass = (part == swerve && bar >= 8) || (part == stagger && bar < 8);
            if (railPass)
            {
                hit(rails, metal, beat + 1.278, -3.6f);
                hit(rails, metal, beat + 2.778, -7.1f);
                if (bar % 4 == 3 && !gap) hit(rails, metal, beat + 3.764, -3.5f);
            }
            const bool reply = (bar % 8 == 3 && (part == piston || part == swerve || part == returnGroove || part == stagger)) ||
                               (part == blackout && (bar == 1 || bar == 5));
            if (reply)
            {
                hit(dust, scrape, beat + 3.295, part == blackout ? -5.9f : -3.8f);
                if (!useEcho) hit(dust, scrape, beat + 3.81, -18.f, .61);
                dubSend.insert(dubSend.end(), {{beat + 3.17, 0.f}, {beat + 3.28, .49f}, {beat + 3.7, .49f}, {beat + 3.98, 0.f}});
            }
            if ((part == blackout && (bar == 0 || bar == 7)) || (bar + 1 == section.bars && i < int(std::size(shape)) - 1))
                hit(air, darkAir, beat, part == blackout ? -3.7f : -9.6f);

            if (bassOn)
            {
                const int anchor = part == returnGroove && bar % 8 == 7 ? 31 : part == stagger && bar % 8 == 5 ? 26 : 28;
                const double end = gap ? 3. : 4.;
                if ((part == door && bar < 9) || part == exitGroove || (part == swerve && bar < 4))
                    bass(low, mid, pocketSparse, at, anchor, end);
                else if ((part == returnGroove || part == stagger) && bar % 4 == 0)
                    bass(low, mid, pocketC, at, anchor, end);
                else if (bar % 2 == 0) bass(low, mid, pocketA, at, anchor, end);
                else bass(low, mid, pocketB, at, anchor, end);
            }
            const bool stabPass = (part == piston && bar >= 8) || part == swerve ||
                                  (part == returnGroove && bar >= 4) || part == stagger || (part == blackout && bar < 5);
            if (stabPass && !gap && (bar % 4 == 0 || bar % 4 == 2))
            {
                const auto onset = at + (bar % 4 == 0 ? 1.304 : 2.80);
                const bool breakVoice = part == blackout;
                harmony.notes.push_back({52, onset, breakVoice ? 1.83 : .37, .68f});
                harmony.notes.push_back({55, onset + .017, breakVoice ? 1.76 : .35, .60f});
                harmony.notes.push_back({bar % 8 == 0 ? 59 : 57, onset + .025, breakVoice ? 1.72 : .33, .53f});
            }

            const float lowCut = part == door ? 152.f + 2.8f * bar : part == exitGroove ? 187.f :
                                 part == returnGroove ? 271.f : part == swerve && bar < 4 ? 157.f : 223.f;
            bassCut.push_back({beat, lowCut});
            bassCut.push_back({beat + 2.5, lowCut * (bar % 4 == 2 ? 1.43f : 1.14f), Interpolation::bezier, .17f, .78f});
            stabCut.push_back({beat, part == blackout ? 387.f + 31.f * bar : part == returnGroove ? 688.f : 518.f});
            if (railPass) flangerMix.push_back({beat, bar % 4 == 3 ? 32.f : 15.f});
        }
        if (!low.notes.empty()) sub.clips.push_back(std::move(low));
        if (!mid.notes.empty()) body.clips.push_back(std::move(mid));
        if (!harmony.notes.empty()) stabs.clips.push_back(std::move(harmony));
        offset += section.bars;
    }

    clapTrack.sends.push_back({room.id, .13f});
    steps.sends.push_back({room.id, .18f});
    rails.sends.push_back({room.id, .12f});
    stabs.sends.push_back({room.id, .095f});
    if (useEcho) dust.sends.push_back({dub.id, 0.f, false, true, std::move(dubSend)});
    if (!(factorySound::lane(body, body.instrumentPlugin, "cutoff", bassCut) &&
          factorySound::lane(stabs, stabs.instrumentPlugin, "cutoff", stabCut)))
        return Result::fail("Could not bind Club Mix filter automation.");
    if (useFlanger && !factorySound::lane(rails, rails.inserts.front(), "mix", flangerMix))
        return Result::fail("Could not bind the flanged fill.");
    stabs.automation = {{0., .79f}, {183., .79f}, {192., .985f}, {220., .88f}, {224., .79f},
                         {344., .77f}, {376., .46f}, {416., 0.f}};
    s.masterInserts = {patch("compressor", "", {{"threshold", -14}, {"ratio", 1.43f}, {"attack", 26}, {"release", 105}, {"mix", 40}})};
    s.masterPostFx = {patch("limiter", "", {{"drive", 4.8f}, {"truePeak", 1}, {"ceiling", -1}, {"release", 102}})};
    s.tracks = {std::move(kickTrack), std::move(clapTrack), std::move(hats), std::move(brushes), std::move(steps),
        std::move(rails), std::move(sub), std::move(body), std::move(stabs), std::move(dust), std::move(air),
        std::move(drums), std::move(lows), std::move(texture), std::move(room)};
    if (useEcho) s.tracks.push_back(std::move(dub));
    const auto midi = folder.getChildFile("Sources/MIDI");
    if (auto r = exportMidiArrangement(s, midi.getChildFile("Heat Mirage - Club Mix - score.mid")); r.failed()) return r;
    for (const int i : {6, 7, 8})
        if (auto r = exportMidi(s, i, midi.getChildFile(s.tracks[size_t(i)].name + ".mid")); r.failed()) return r;
    std::vector<productionNotes::Lesson> lessons{
        {"Build the pocket", "The kick stays straight. Brush and rim transients land a little late, with gaps for the sixteenth-note bass pickups. Solo the three layers to hear how they lock.",
         17, 24, {"Club kick", "Brush pocket", "Rim and skin", "Rolling body"}, "Rolling body", -1, "cutoff"},
        {"Keep the low end in two layers", "E sub carries the low note. Rolling body adds a shorter filtered tone an octave up. The kick keys the Low end compressor while the cutoff lane adds accents to the mid layer.",
         25, 32, {"Club kick", "E sub", "Rolling body"}, "Low end", 0, "threshold"},
        {"Room on the backbeat", "Dry palms and the rim send to a short Halo room. The kick stays dry. Listen to the clap decay in the gaps and change the room's decay to hear how the space affects the groove.",
         33, 40, {"Dry palms", "Rim and skin", "Short room"}, "Short room", 0, "decay"},
        {"Leave the chord in the pocket", "Window stabs only answer selected bars. The low voicing stays below the cymbals, and a centered low band keeps the texture from spreading onto the kick.",
         49, 56, {"Window stabs", "Dark air", "Rim and skin"}, "Window stabs", -1, "cutoff"}
    };
    if (useChorus) lessons.push_back({"Widen a quiet stab", "A slow chorus colors Window stabs while the following Parallax stage keeps the lower band centered. Raise the chorus mix and compare its edges against the straight drums.",
        33, 48, {"Window stabs", "Club kick", "Pocket hats"}, "Window stabs", 0, "mix"});
    if (useFlanger) lessons.push_back({"Flange the answer", "The flanger sits on Ghost rails, a short metal answer. Its mix opens on the ends of phrases while the main hats retain their timing and tone.",
        41, 48, {"Ghost rails", "Pocket hats", "Rim and skin"}, "Ghost rails", 0, "mix"});
    if (useCrusher) lessons.push_back({"Short, dirty turnaround", "Only the short scrape goes through the crusher. Its limited wet blend and tone keep the ghost hit textured behind the kick and bass.",
        57, 64, {"Dust replies", "Rolling body", "Club kick"}, "Dust replies", 0, "bits"});
    if (useEcho) lessons.push_back({"Dub reply between phrases", "A written send feeds the filtered echo around the scrape replies. Listen for dotted-eighth repeats alternating left and right while the kick stays dry and centered.",
        57, 72, {"Dust replies", "Dub return", "Pocket hats"}, "Dub return", 0, "feedback"});
    if (auto r = productionNotes::publish(s,
        "A 126 BPM tech-house club arrangement. The drum pocket and two-layer bass carry an E pedal, with short dark stabs and effect replies between phrases.", lessons); r.failed()) return r;
    if (auto r = saveSession(s); r.failed()) return r;
    output = std::move(s);
    return Result::ok();
}
}
