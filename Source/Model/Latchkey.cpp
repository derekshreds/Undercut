#include "Latchkey.h"
#include "FactorySound.h"
#include "MidiFiles.h"
#include "ProductionNotes.h"
#include "SendThrows.h"
#include <juce_audio_formats/juce_audio_formats.h>
#include <algorithm>
#include <array>
#include <cmath>

namespace studio
{
namespace
{
using namespace juce;
using factorySound::lane;
using factorySound::patch;

constexpr double bpm = 128., rate = 48000., beatSeconds = 60. / bpm;
constexpr auto kit = "Sources/Audio/Latchkey kit";

enum class Voice { kick, clap, hat, rim, intake };
struct Sample { Voice voice; const char* title; double seconds; float peak; };
constexpr Sample heel{Voice::kick, "Rubber heel", .229, .94f};
constexpr Sample hand{Voice::clap, "Close palms", .183, .84f};
constexpr Sample brush{Voice::hat, "Bent brush", .184, .62f};
constexpr Sample strike{Voice::rim, "Latch plate", .149, .76f};
constexpr Sample air{Voice::intake, "Door draw", 1.08, .52f};

double sine(double phase) { return std::sin(MathConstants<double>::twoPi * phase); }
double decay(double time, double period) { return std::exp(-time / period); }
double pulse(double time, double start, double period) { return time < start ? 0. : decay(time - start, period); }

double sound(const Sample& sample, double time, double middle, double high)
{
    switch (sample.voice)
    {
    case Voice::kick:
    {
        const auto phase = 51.3 * time + 108. * .013 * (1. - decay(time, .013))
                                        + 227. * .0023 * (1. - decay(time, .0023));
        return std::tanh(1.66 * sine(phase) * decay(time, .048) +
                         .28 * sine(2.04 * phase) * decay(time, .026) +
                         (.31 * middle + .24 * high) * decay(time, .0042));
    }
    case Voice::clap:
    {
        const auto roll = .87 * pulse(time, 0., .009) + .49 * pulse(time, .016, .009)
                         + .44 * pulse(time, .031, .031);
        return std::tanh((.87 * middle + .44 * high) * roll +
                         .16 * sine(293. * time) * pulse(time, .029, .026));
    }
    case Voice::hat:
        return (.65 * high + .34 * middle + .12 * sine(6113. * time) + .057 * sine(9317. * time))
               * (.83 + .17 * sine(49. * time)) * decay(time, .027);
    case Voice::rim:
        return std::tanh(.57 * sine(592. * time) * decay(time, .036) +
                         .29 * sine(1087. * time) * decay(time, .017) +
                         .22 * sine(1642. * time) * decay(time, .010) +
                         .14 * sine(2389. * time) * decay(time, .008) + .31 * middle * decay(time, .005));
    case Voice::intake:
    {
        const auto left = sample.seconds - time;
        return (.47 * middle + .22 * high + .21 * sine(146. * left + 67. * left * left))
               * decay(left, .173) * (.81 + .19 * sine(19. * time));
    }
    }
    return 0.;
}

Result makeKit(const File& directory)
{
    if (auto status = directory.createDirectory(); status.failed()) return status;
    for (const auto& sample : {heel, hand, brush, strike, air})
    {
        const int frames = roundToInt(rate * sample.seconds);
        AudioBuffer<float> audio(1, frames);
        Random random(int64(0x7f02a9d1) + 26171 * int(sample.voice));
        double floor = 0., body = 0.;
        for (int i = 0; i < frames; ++i)
        {
            const auto noise = 2. * random.nextFloat() - 1.;
            floor += .073 * (noise - floor);
            body += .46 * (noise - body);
            const auto edge = std::min({1., i / 18., (frames - i - 1) / 111.});
            audio.setSample(0, i, float(edge * sound(sample, i / rate, body - floor, noise - body)));
        }
        audio.applyGain(sample.peak / audio.getMagnitude(0, frames));
        std::unique_ptr<OutputStream> stream = directory.getChildFile(String(sample.title) + ".wav").createOutputStream();
        auto writer = WavAudioFormat().createWriterFor(stream, AudioFormatWriterOptions().withSampleRate(rate)
            .withNumChannels(1).withBitsPerSample(24));
        if (!writer || !writer->writeFromAudioSampleBuffer(audio, 0, frames) || !writer->flush())
            return Result::fail("Could not write " + String(sample.title) + ".");
    }
    return Result::ok();
}

Track strip(const char* type, const char* title, uint32 colour, float gain, float pan = 0.f)
{
    auto track = makeTrack(type, title, 0);
    track.colour = Colour(colour);
    track.gain = gain;
    track.pan = pan;
    return track;
}

void place(Track& track, const Sample& sample, double at, float trim, double gate = 1.)
{
    Clip clip;
    clip.name = sample.title;
    clip.file = String(kit) + "/" + sample.title + ".wav";
    clip.beat = at;
    const auto seconds = sample.seconds * gate;
    clip.length = seconds / beatSeconds;
    clip.gain.trimDb = trim;
    clip.gain.fadeOut = {seconds - .009, seconds, FadeLaw::smooth, false, {}};
    track.clips.push_back(std::move(clip));
}

void instrument(Track& track, PluginSlot slot)
{
    track.instrument = slot.identifier;
    track.instrumentPlugin = std::move(slot);
}

enum class Part { intro, groove, lean, break_, jump, rebuild, drop, final_, exit };
struct Section { Part part; const char* name; int first, after; uint32 colour; };
constexpr Section form[]{
    {Part::intro, "Entry", 0, 8, 0xff7c897e}, {Part::groove, "Hands on the latch", 8, 20, 0xffa6987c},
    {Part::lean, "Lean in", 20, 36, 0xffad9a72}, {Part::break_, "Door held", 36, 44, 0xff829099},
    {Part::jump, "Step through", 44, 52, 0xffa49c79}, {Part::rebuild, "Back wall", 52, 64, 0xffaa8a80},
    {Part::drop, "Latchkey", 64, 80, 0xffc7a174}, {Part::final_, "Half light", 80, 92, 0xff9f9298},
    {Part::exit, "Exit", 92, 104, 0xff889187}};

Clip phrase(const Section& section)
{
    Clip clip;
    clip.name = section.name;
    clip.beat = section.first * 4.;
    clip.length = (section.after - section.first) * 4.;
    return clip;
}

struct NoteBeat { double at, held; int pitch; float velocity; };
constexpr NoteBeat call[]{{.414,.267,31,.96f}, {.857,.144,34,.73f}, {1.615,.378,38,.91f},
                         {2.962,.482,31,.93f}};
constexpr NoteBeat earlyCall[]{{.414,.267,31,.91f}, {.857,.144,34,.69f}, {1.615,.310,38,.84f}};
constexpr NoteBeat relative[]{{.414,.371,27,.92f}, {.857,.151,31,.68f}, {1.615,.382,34,.90f},
                             {2.962,.461,31,.89f}};
constexpr NoteBeat repeatedEnd[]{{.482,.428,38,.95f}, {1.279,.183,33,.74f}, {1.771,.169,36,.80f},
                                {2.543,.448,38,.92f}, {3.535,.238,38,.83f}};
constexpr NoteBeat cadence[]{{.482,.428,38,.95f}, {1.279,.183,33,.74f}, {1.771,.169,36,.80f},
                            {2.543,.448,38,.92f}, {3.342,.326,30,.89f}, {3.626,.256,31,.96f}};
constexpr NoteBeat finalCadence[]{{.482,.422,38,.95f}, {1.279,.183,36,.82f}, {1.771,.169,33,.76f},
                                 {2.543,.375,38,.91f}, {3.339,.326,30,.90f}, {3.626,.257,31,.96f}};
constexpr NoteBeat lowFirst[]{{.441,.245,31,.95f}, {1.647,.316,31,.86f}, {2.991,.372,31,.93f}};
constexpr NoteBeat lowExit[]{{.476,.385,31,.84f}, {2.543,.330,31,.80f}};
constexpr std::array<int, 4> roots{31, 31, 27, 38};
constexpr std::array<std::array<int, 3>, 4> voicings{{
    {55, 58, 62}, {55, 58, 62}, {55, 58, 63}, {54, 57, 60}}};

template <size_t n>
void play(Clip& clip, const NoteBeat (&notes)[n], double offset, float touch = 1.f)
{
    for (const auto& note : notes)
        clip.notes.push_back({note.pitch, offset + note.at, note.held, note.velocity * touch});
}

void pedal(Clip& clip, int harmony, double offset)
{
    const int root = roots[size_t(harmony)];
    for (const auto& note : lowFirst)
        clip.notes.push_back({root, offset + note.at, note.held, note.velocity});
}

void chord(Clip& clip, int harmony, double offset, double length, float gain)
{
    const auto& voicing = voicings[size_t(harmony)];
    for (size_t i = 0; i < voicing.size(); ++i)
    {
        const auto lag = .016 * double(i);
        clip.notes.push_back({voicing[i], offset + .664 + lag, length - lag, gain - .032f * float(i)});
    }
}

void tuneEcho(std::vector<Point>& pan, std::vector<Point>& tone, const std::vector<sendThrows::Window>& gates)
{
    for (size_t i = 0; i < gates.size(); ++i)
    {
        const auto when = gates[i].beats.getStart();
        const auto side = i % 2 ? 1.f : -1.f;
        pan.push_back({when - .11, side * 68.f, Interpolation::hold});
        tone.push_back({when - .11, 0, Interpolation::hold});
        tone.push_back({when + .94, side * 51.f, Interpolation::hold});
    }
}
}

juce::Result makeLatchkey(const File& folder, Session& result)
{
    if (folder.exists() && (!folder.isDirectory() || folder.getNumberOfChildFiles(File::findFilesAndDirectories) > 0))
        return Result::fail("Choose an empty folder for Latchkey.");
    if (auto status = createLayout(folder); status.failed()) return status;
    if (auto status = makeKit(folder.getChildFile(kit)); status.failed()) return status;

    Session song;
    song.name = "Latchkey";
    song.folder = folder;
    song.bpm = bpm;
    song.bars = 104;
    song.songEnd = 416.;
    song.loopStart = 256.;
    song.loopEnd = 272.;
    song.exportTailSeconds = 2.5;
    song.master = .95f;

    auto kick = strip("audio", "Heel kick", 0xffbf9d7e, .83f);
    auto clap = strip("audio", "Dry palms", 0xffb8977b, .62f);
    auto hats = strip("audio", "Bent hats", 0xffad9b85, .54f, -.14f);
    auto rim = strip("audio", "Latch rim", 0xffb3a08d, .69f, .12f);
    auto reverse = strip("audio", "Door air", 0xff8d9a9c, .52f);
    auto sub = strip("midi", "G floor", 0xff7f9b88, 1.42f);
    auto lead = strip("midi", "Low question", 0xffd0a079, 1.66f);
    auto keys = strip("midi", "Muted chords", 0xff8e9a9b, 1.34f);
    auto drums = strip("group", "Close drums", 0xffb49e83, .96f);
    auto bass = strip("group", "Bass body", 0xffad9980, 1.21f);
    auto echo = strip("return", "Back wall echo", 0xff8999aa, 1.26f);

    instrument(sub, patch("vector", "Bass / Velvet Current", {{"voiceMode", 1}, {"oscAShape", 3},
        {"oscATune", 0}, {"oscAUnison", 1}, {"oscALevel", 97}, {"oscBLevel", 0}, {"layerBLevel", 0},
        {"cutoff", 152}, {"resonance", 0}, {"envAmount", 0}, {"ampAttack", 4.4f}, {"ampDecay", 164},
        {"ampSustain", 82}, {"ampRelease", 49}, {"delayMix", 0}, {"output", -7.6f}}));
    instrument(lead, patch("vector", "Stack / Folded Wire", {{"voiceMode", 2}, {"glideMode", 0}, {"glideTime", 99},
        {"glideCurve", -41}, {"legatoRetrigger", 1}, {"stackWidth", 28}, {"stackPM", 30}, {"stackDrive", 10.2f},
        {"cutoff", 251}, {"resonance", 41}, {"envAmount", 35}, {"ampAttack", 4.6f}, {"ampDecay", 219},
        {"ampSustain", 57}, {"ampRelease", 82}, {"filterAttack", 5.0f}, {"filterDecay", 169},
        {"filterSustain", 12}, {"delayMix", 0}, {"output", -4.5f}}));
    instrument(keys, patch("vector", "Pad / Frozen Signal", {{"voiceMode", 0}, {"oscAShape", 2},
        {"oscATune", 0}, {"oscAUnison", 1}, {"oscALevel", 92}, {"oscBShape", 3}, {"oscBTune", 12},
        {"oscBUnison", 1}, {"oscBLevel", 15}, {"layerBLevel", 0}, {"filterMode", 0}, {"cutoff", 557},
        {"resonance", 7}, {"envAmount", 8}, {"ampAttack", 19}, {"ampDecay", 313}, {"ampSustain", 42},
        {"ampRelease", 186}, {"lfoFilter", 0}, {"lfoPitch", 0}, {"delayMix", 0}, {"output", -4.5f}}));
    clap.inserts = {patch("spectral-eq", "", {{"band1_enabled", 1}, {"band1_hz", 167}})};
    sub.inserts = {patch("pulse-duck", "Kick Room", {{"depth", 4.6f}, {"attack", 1.9f},
        {"hold", 17}, {"recovery", 109}, {"shape", 38}, {"threshold", -28}, {"duckBelowHz", 155}})};
    sub.inserts[0].sidechainTrackId = kick.id;
    bass.inserts = {patch("spectral-eq", "", {{"band1_enabled", 1}, {"band1_hz", 100},
        {"band3_hz", 236}, {"band3_q", .81f}, {"band3_gain", 1.65f}, {"band8_enabled", 1}, {"band8_hz", 2070}})};
    drums.inserts = {patch("compressor", "", {{"threshold", -17.8f}, {"ratio", 1.43f}, {"attack", 23},
        {"release", 111}, {"keyHP", 68}, {"mix", 31}})};
    echo.inserts = {patch("echo", "Dub dusk", {{"sync", 1}, {"dualClock", 1}, {"dualFree", 0}, {"pingPong", 0},
        {"leftDivision", 2}, {"rightDivision", 5}, {"crossfeed", 86}, {"feedback", 47},
        {"lowCut", 552}, {"highCut", 3020}, {"width", 100}, {"mix", 100}, {"diffusion", 0},
        {"duckSource", 1}, {"ducking", 3.9f}, {"duckRelease", 107}, {"duckAttackMs", 9}, {"bassMonoHz", 0}})};
    echo.inserts[0].sidechainTrackId = kick.id;
    song.masterInserts = {patch("compressor", "", {{"threshold", -17.1f}, {"ratio", 1.47f}, {"attack", 26},
        {"release", 122}, {"keyHP", 61}, {"mix", 40}})};
    song.masterPostFx = {patch("limiter", "", {{"drive", 4.0f}, {"truePeak", 1}, {"ceiling", -1.2f}, {"release", 119}})};
    if (sub.instrumentPlugin.state.isEmpty() || lead.instrumentPlugin.state.isEmpty() || keys.instrumentPlugin.state.isEmpty())
        return Result::fail("Could not prepare the Latchkey bass voices.");
    for (const auto* track : {&clap, &sub, &bass, &drums, &echo})
        for (const auto& item : track->inserts)
            if (item.state.isEmpty()) return Result::fail("Could not prepare " + track->name + ".");
    if (song.masterInserts[0].state.isEmpty() || song.masterPostFx[0].state.isEmpty())
        return Result::fail("Could not prepare the Latchkey master.");

    for (auto* track : {&kick, &clap, &hats, &rim}) track->outputId = drums.id;
    lead.outputId = bass.id;
    std::vector<sendThrows::Window> gates;
    std::vector<Point> shape{{0, 10.2f}};
    for (const auto& section : form)
    {
        song.sections.push_back({Uuid().toString(), section.name, section.first * 4., Colour(section.colour)});
        auto floor = phrase(section), melody = phrase(section), harmonies = phrase(section);
        for (int bar = section.first; bar < section.after; ++bar)
        {
            const auto beat = 4. * bar;
            const auto local = 4. * (bar - section.first);
            const auto harmony = bar % 4;
            const bool odd = (bar & 1) != 0, last = bar == section.after - 1;
            const bool break_ = section.part == Part::break_;
            const bool end = section.part == Part::exit;
            const bool drop = section.part == Part::drop;
            const bool sparse = bar < 4 || bar >= 100;
            if (!break_)
                for (int step = 0; step < (last && !end && !drop ? 3 : 4); ++step)
                    place(kick, heel, beat + step, step % 2 ? -.57f : 0.f);
            if (!break_ && bar >= 2 && bar < 102)
            {
                place(clap, hand, beat + 1.017, drop ? -2.7f : -3.9f);
                if (bar == 44) place(clap, hand, beat + 2.789, -9.8f, .61);
                if (!last) place(clap, hand, beat + 3.026, -3.5f, .89);
            }
            if (!break_ && bar > 1)
                for (const double at : {.5, 1.5, 2.5, 3.5})
                    if ((!last || at < 3.) && (!sparse || at == 1.5 || at == 3.5))
                        place(hats, brush, beat + at + (at == 3.5 && odd ? .032 : 0.),
                              at == 1.5 ? -6.7f : -11.5f, at == 1.5 && !sparse ? .94 : .56);
            if (bar >= 6 && bar < 98 && !break_)
            {
                const auto first = beat + (harmony == 3 ? 1.076 : 2.286);
                const auto second = beat + (harmony == 3 ? 3.174 : 2.786);
                place(rim, strike, first, harmony == 3 ? -12.1f : -9.4f, .67);
                place(rim, strike, second, drop ? -4.8f : -7.8f, .94);
                if (bar >= 52 && bar < 90 && (drop || bar % 4 == 3))
                    gates.push_back({rim.id, {second + .008, second + .143}});
            }
            if (last && !end)
                place(reverse, air, beat + (break_ ? .911 : 1.45), break_ ? -5.8f : -10.3f, .93);
            if (break_)
            {
                if (bar % 4 == 0)
                {
                    melody.notes.push_back({31, local + 1.387, .96, .61f});
                    melody.notes.push_back({34, local + 2.949, .226, .58f});
                    if (bar == 40) chord(harmonies, 0, local, 1.98, .34f);
                }
                if (bar % 4 == 2) melody.notes.push_back({38, local + .835, 1.118, .65f});
                continue;
            }
            if (bar >= 4 && bar < 98)
            {
                if (end || bar < 8) play(floor, lowExit, local, .79f);
                else pedal(floor, harmony, local);
            }
            if (bar < 6 || bar >= 98) continue;
            if (bar < 8 || end)
                play(melody, earlyCall, local, .75f);
            else if (harmony < 2)
                play(melody, call, local, drop ? 1.f : .94f);
            else if (harmony == 2)
                play(melody, relative, local, drop ? 1.f : .92f);
            else if (section.part == Part::final_)
                play(melody, finalCadence, local);
            else if (bar < 20 || (section.part == Part::jump && bar < 48))
                play(melody, repeatedEnd, local, .91f);
            else
                play(melody, cadence, local, drop ? 1.f : .92f);

            if (bar >= 12 && !end && !(section.part == Part::jump && bar < 48))
                chord(harmonies, harmony, local, harmony == 3 ? 2.14 : 1.34, drop ? .72f : .59f);

            if (!end && bar >= 20)
                shape.insert(shape.end(), {{beat + 1.50, 9.2f},
                    {beat + 1.78, drop ? 12.8f : 11.1f, Interpolation::bezier, .32f, .63f},
                    {beat + 2.17, 10.f}, {beat + 2.79, 9.1f}, {beat + 3.08, drop ? 14.1f : 12.6f},
                    {beat + 3.56, harmony == 3 ? 12.5f : 11.2f}, {beat + 3.93, 9.6f}});
        }
        if (!floor.notes.empty()) sub.clips.push_back(std::move(floor));
        if (!melody.notes.empty()) lead.clips.push_back(std::move(melody));
        if (!harmonies.notes.empty()) keys.clips.push_back(std::move(harmonies));
    }

    std::vector<Point> balance{{0, 0, Interpolation::hold}}, tone = balance;
    tuneEcho(balance, tone, gates);
    if (!lane(lead, lead.instrumentPlugin, "cutoff", {{0, 196}, {27, 211}, {65, 259}, {96, 333}, {141, 210},
            {149, 231}, {167, 321}, {176, 252}, {207, 237}, {224, 301}, {251, 225}, {256, 322},
            {269, 379}, {289, 328}, {315, 409}, {336, 297}, {359, 336}, {378, 213}, {412, 182}}) ||
        !lane(lead, lead.instrumentPlugin, "stackPM", {{0, 24}, {62, 31}, {112, 37}, {153, 24}, {180, 30},
            {232, 35}, {255, 26}, {258, 38}, {302, 43}, {334, 36}, {380, 23}}) ||
        !lane(lead, lead.instrumentPlugin, "stackDrive", shape) ||
        !lane(echo, echo.inserts[0], "feedbackBalance", balance) ||
        !lane(echo, echo.inserts[0], "feedbackToneSpread", tone))
        return Result::fail("Could not write the bass and echo movement.");

    const auto echoId = echo.id;
    constexpr size_t melodicTrack = 6, harmonicTrack = 7, rimTrack = 3;
    song.tracks = {std::move(kick), std::move(clap), std::move(hats), std::move(rim), std::move(reverse),
                   std::move(sub), std::move(lead), std::move(keys), std::move(drums), std::move(bass), std::move(echo)};
    bool added = false;
    if (auto status = sendThrows::write(song, gates, echoId, 0., .89f, added, -.98f); status.failed()) return status;

    auto earlier = song;
    auto& line = earlier.tracks[melodicTrack];
    const auto focus = std::find_if(line.clips.begin(), line.clips.end(),
                                   [](const auto& clip) { return clip.beat == 256.; });
    if (focus == line.clips.end())
        return Result::fail("The Latchkey drop clip is missing.");
    auto firstBar = std::find_if(focus->notes.begin(), focus->notes.end(), [](const auto& note) { return note.beat >= 12.; });
    auto afterBar = std::find_if(firstBar, focus->notes.end(), [](const auto& note) { return note.beat >= 16.; });
    const auto at = focus->notes.erase(firstBar, afterBar);
    Clip repeated;
    play(repeated, repeatedEnd, 12.);
    focus->notes.insert(at, repeated.notes.begin(), repeated.notes.end());
    if (auto status = saveWorkingVersion(earlier, "Repeated ending"); status.failed()) return status;

    auto dry = song;
    dry.tracks[rimTrack].sends.clear();
    if (auto status = saveWorkingVersion(dry, "Dry rim"); status.failed()) return status;

    const auto midi = folder.getChildFile("Sources/MIDI");
    if (auto status = exportMidiArrangement(song, midi.getChildFile("Latchkey - score.mid")); status.failed())
        return status;
    for (const int index : {5, int(melodicTrack), int(harmonicTrack)})
        if (auto status = exportMidi(song, index, midi.getChildFile(song.tracks[size_t(index)].name + ".mid")); status.failed())
            return status;
    if (auto status = productionNotes::publish(song,
        "A 128 BPM bass-led club track. The low G question repeats before the bass moves through E-flat and D. "
        "A short F-sharp and G pickup brings the four-bar phrase back around. The metal rim answers in the gaps.",
        {{"Leave the rim its pocket", "The bass starts G, B-flat and D, then leaves enough air for the paired rim. "
          "The two strikes have different weights and land away from the kick.",
          9, 16, {"Low question", "Latch rim", "Heel kick"}, "Low question", -1, "clip:notes"},
         {"Resolve the four bars", "The first two bars repeat over G minor. The three quiet notes then outline "
          "E-flat and D7 while the sub moves with the roots. F-sharp pulls back up to G.",
          21, 32, {"Low question", "G floor", "Muted chords"}, "Muted chords", -1, "clip:notes"},
         {"Keep a fragment when the drums drop", "The kick and sub leave together. A few slower notes from the question "
          "move to unfamiliar positions before the pulse comes back.",
          37, 44, {"Low question", "Heel kick", "G floor"}, "Low question", -1, "clip:notes"},
         {"Send one rim to the back wall", "Only the selected second rim goes into Echo. The left and right clocks "
          "have different lengths. Compare Dry rim in Previous saves.",
          65, 68, {"Latch rim", "Back wall echo", "Low question"}, "Back wall echo", 0, "feedbackToneSpread"},
         {"Change the pickup in the same groove", "The fourth bar reaches F-sharp and G before the next downbeat. "
          "Compare Repeated ending with the same kick, sub and chord voice underneath.",
          65, 68, {"Low question", "G floor", "Muted chords"}, "Low question", -1, "clip:notes"},
         {"Make the last run leaner", "The bass answers from a lower register, then leaves the dry kit enough room "
          "for the DJ mix out.", 89, 104, {"Low question", "Heel kick", "Bent hats"}, "Low question", -1, "clip:notes"}});
        status.failed())
        return status;
    if (auto status = saveSession(song); status.failed()) return status;
    result = std::move(song);
    return Result::ok();
}
}
