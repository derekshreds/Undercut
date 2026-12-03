#include "HeatMirage.h"
#include "CounterweightKit.h"
#include "FactorySound.h"
#include "MidiFiles.h"
#include "ProductionNotes.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

namespace studio
{
namespace
{
using namespace juce;
using factorySound::patch;
constexpr double tempo = 127., quarter = 60. / tempo, sampleRate = 48000.;
constexpr auto media = "Sources/Audio/Heat Mirage";
enum Part { entry, firstHook, filter, secondHook, breakdown, lift, returnHook, outro };
struct Section { const char* name; int bars; uint32 colour; };
constexpr Section form[]{{"Blue hour", 8, 0xff79b7ce}, {"Refraction", 16, 0xfff29f78}, {"Negative", 8, 0xff82a6b9},
                         {"Gleam", 16, 0xffd2a772}, {"Float", 16, 0xff92a6d0}, {"Whiteout", 8, 0xffd4b1b7},
                         {"Heat Mirage", 24, 0xffeb9a8e}, {"Afterlight", 8, 0xff9fb5b3}};
struct Harmony { int bass; std::array<int, 4> chord; int answer; };
constexpr Harmony primary[]{{40, {55, 59, 62, 66}, 71}, {36, {55, 59, 62, 64}, 69},
                            {43, {55, 57, 59, 66}, 74}, {38, {54, 57, 62, 64}, 69}};
constexpr Harmony firstReturn[]{{40, {55, 59, 62, 66}, 71}, {35, {54, 59, 62, 66}, 69},
                                {36, {55, 59, 62, 64}, 76}, {38, {54, 57, 62, 64}, 74}};
struct PhraseNote { double at, length; int delta, velocity; };
constexpr PhraseNote up[]{{.5, .54, 0, 118}, {1.25, .27, 0, 91}, {1.76, .19, 12, 70}, {2.5, .57, 0, 115},
                          {3.27, .23, 7, 97}, {3.75, .18, 0, 82}};
constexpr PhraseNote down[]{{.5, .66, 0, 119}, {1.53, .30, 0, 94}, {2.25, .16, 7, 81}, {2.51, .65, 0, 117},
                            {3.5, .39, 0, 103}};
constexpr PhraseNote filtered[]{{.5, .73, 0, 116}, {1.76, .19, 7, 91}, {2.5, .74, 0, 111}};
constexpr PhraseNote question[]{{.75, .52, 0, 98}, {1.5, .47, 3, 94}, {2.25, .88, 7, 115}, {3.5, .31, 5, 88}};
constexpr PhraseNote answer[]{{.25, .79, 3, 102}, {1.75, .42, 2, 87}, {2.5, .87, 0, 107}};
constexpr PhraseNote liftAnswer[]{{.5, .55, 7, 108}, {1.25, .29, 10, 96}, {2., .91, 12, 114}, {3.25, .42, 7, 97}};

template<size_t Count>
void phrase(Clip& clip, const PhraseNote (&pattern)[Count], double bar, int root, double stop = 4.)
{
    for (const auto& note : pattern)
        if (note.at < stop)
            clip.notes.push_back({root + note.delta, bar + note.at, std::min(note.length, stop - note.at), note.velocity / 127.f});
}

Track make(const char* type, const char* name, uint32 tint, float gain)
{
    auto t = makeTrack(type, name, 0);
    t.colour = Colour(tint);
    t.gain = gain;
    return t;
}

Result writeAudio(const File& file, const AudioBuffer<float>& samples)
{
    std::unique_ptr<OutputStream> out = file.createOutputStream();
    auto writer = WavAudioFormat().createWriterFor(out, AudioFormatWriterOptions().withSampleRate(sampleRate)
        .withNumChannels(2).withBitsPerSample(24));
    return writer && writer->writeFromAudioSampleBuffer(samples, 0, samples.getNumSamples()) && writer->flush()
        ? Result::ok() : Result::fail("Could not write " + file.getFileName());
}

Result printOriginalSounds(const File& folder)
{
    if (auto result = counterweight::printKit(folder); result.failed()) return result;
    const auto tau = MathConstants<double>::twoPi;
    AudioBuffer<float> kick(2, roundToInt(sampleRate * .43));
    double phase = 0.;
    for (int i = 0; i < kick.getNumSamples(); ++i)
    {
        const auto t = i / sampleRate;
        phase += tau * (49. + 113. * std::exp(-t * 116.) + 17. * std::exp(-t * 38.)) / sampleRate;
        const auto body = std::sin(phase) + .20 * std::exp(-t * 13.) * std::sin(phase * 2. + .65);
        const auto transient = .13 * std::sin(tau * 1230. * t) * std::exp(-t * 230.);
        const auto edge = std::min(1., (kick.getNumSamples() - i) / 720.) * std::min(1., i / 19.);
        const float value = float(edge * std::tanh(.98 * (std::exp(-t * 12.) * body + transient)));
        kick.setSample(0, i, value);
        kick.setSample(1, i, value);
    }
    kick.applyGain(.93f / kick.getMagnitude(0, kick.getNumSamples()));
    if (auto result = writeAudio(folder.getChildFile("Thermal kick.wav"), kick); result.failed()) return result;

    AudioBuffer<float> sweep(2, roundToInt(quarter * 4. * sampleRate));
    std::array<double, 2> lo{}, smooth{}, carrier{};
    std::uint32_t state = 0xb2c62987u;
    for (int i = 0; i < sweep.getNumSamples(); ++i)
    {
        const auto x = double(i) / (sweep.getNumSamples() - 1);
        for (int ch = 0; ch < 2; ++ch)
        {
            state ^= state << 13; state ^= state >> 17; state ^= state << 5;
            const auto noise = double(state) / 2147483648. - 1.;
            lo[ch] += .028 * (noise - lo[ch]);
            const auto coeff = .022 + .45 * x * x;
            smooth[ch] += coeff * (noise - lo[ch] - smooth[ch]);
            carrier[ch] += tau * (286. + 520. * x * x + ch * 5.) / sampleRate;
            const auto edge = std::min(1., (sweep.getNumSamples() - i) / 240.);
            sweep.setSample(ch, i, float(edge * x * x * (.70 * smooth[ch] + .06 * std::sin(carrier[ch]))));
        }
    }
    return writeAudio(folder.getChildFile("Rising air.wav"), sweep);
}

void hit(Track& track, const char* name, double beat, double seconds, float trim, double fade = .012)
{
    Clip clip;
    clip.name = name;
    clip.file = String(media) + "/" + name + ".wav";
    clip.beat = beat;
    clip.length = seconds / quarter;
    clip.gain.trimDb = trim;
    clip.gain.fadeOut.start = std::max(0., seconds - fade);
    clip.gain.fadeOut.end = seconds;
    track.clips.push_back(std::move(clip));
}

void percussion(Part part, int bar, int local, int bars, Track& kick, Track& clap, Track& hats, Track& ticks,
                Track& air)
{
    const auto at = 4. * bar;
    const bool full = part != breakdown && (part != lift || local >= 4) && (part != outro || local < 5);
    const bool breakBeforeDrop = local + 1 == bars && (part == lift || part == filter || part == secondHook);
    if (full)
    {
        for (int beat = 0; beat < (breakBeforeDrop ? 2 : 4); ++beat)
            hit(kick, "Thermal kick", at + beat, .413, beat == 0 ? 0.f : -.6f);
        if (part != entry || local >= 2)
        {
            hit(clap, local % 2 ? "Palm B" : "Palm A", at + 1.011, .32, local % 4 == 1 ? -.4f : -1.7f);
            if (!breakBeforeDrop) hit(clap, "Palm B", at + 3.008, .36, -.8f);
        }
    }
    if (part == breakdown && local >= 8 && local < 14 && local % 2 == 0)
        hit(kick, "Thermal kick", at, .35, -16.f + local * .48f, .036);
    if (full && (part != entry || local >= 1))
        for (int beat = 0; beat < (breakBeforeDrop ? 2 : 4); ++beat)
        {
            const bool open = part != filter && (beat == 3 || ((local + beat) % 4 == 1 && part >= firstHook));
            hit(hats, open ? "Washer B" : "Pedal A", at + beat + .504, open ? .24 : .092,
                beat % 2 ? -1.6f : -3.4f, open ? .052 : .017);
        }
    if ((part == secondHook || part == returnHook) && !breakBeforeDrop)
    {
        hit(ticks, "Rim", at + .777, .104, -8.f + float(local % 3));
        if (local % 2 == 0) hit(ticks, "Hinge", at + 2.276, .11, -7.5f);
        if (local % 4 == 3) hit(ticks, "Pedal B", at + 3.778, .084, -9.f);
    }
    if (part == lift && local >= 2)
    {
        const double spacing = local < 6 ? .5 : .25;
        for (double beat = 0.; beat < (breakBeforeDrop ? 2. : 4.); beat += spacing)
            hit(ticks, "Palm A", at + beat, .072, -19.f + (local - 2) * 1.7f + float(beat) * .8f, .021);
    }
    if (local + 1 == bars && (part == entry || part == secondHook || part == lift || part == returnHook))
        hit(air, "Rising air", at, 4. * quarter, part == lift ? 0.f : -4.f, .008);
}

void instrument(Track& track, PluginSlot slot)
{
    track.instrument = slot.identifier;
    track.instrumentPlugin = std::move(slot);
}
}

Result makeHeatMirage(const File& folder, Session& output)
{
    if (folder.exists() && (!folder.isDirectory() || folder.getNumberOfChildFiles(File::findFilesAndDirectories) > 0))
        return Result::fail("Choose an empty folder for Heat Mirage.");
    if (auto result = createLayout(folder); result.failed()) return result;
    if (auto result = printOriginalSounds(folder.getChildFile(media)); result.failed()) return result;

    Session s;
    s.name = "Heat Mirage";
    s.folder = folder;
    s.bpm = tempo;
    s.bars = 104;
    s.songEnd = 416.;
    s.loopStart = 288.;
    s.loopEnd = 352.;
    s.exportTailSeconds = 3.2;
    s.master = .96f;
    auto bass = make("midi", "Underflow", 0xff7dc3ad, 1.27f);
    auto lead = make("midi", "Mirage saw", 0xffefa98b, 1.07f);
    auto pad = make("midi", "Soft focus", 0xffa1afd9, .37f);
    auto pluck = make("midi", "Prism reply", 0xffd9b183, .42f);
    auto ripple = make("midi", "Ripple lift", 0xffe39baf, .72f);
    auto kick = make("audio", "Thermal kick", 0xffefa78b, .72f);
    auto clap = make("audio", "Palms", 0xffc69ca5, .53f);
    auto hats = make("audio", "Air and metal", 0xff9ebdcc, .31f);
    auto ticks = make("audio", "Late accents", 0xffcb9e88, .31f);
    auto air = make("audio", "Pressure rises", 0xffa4b6ca, .43f);
    auto drums = make("group", "Drum bus", 0xffd7a28b, .87f);
    auto low = make("group", "Low bus", 0xff7dc3ad, 1.42f);
    auto voices = make("group", "Synth bus", 0xffb7add3, 1.38f);
    auto chamber = make("return", "Glass room", 0xffaaa2bb, .72f);
    instrument(bass, patch("vector", "Stack / Rubber Relay", {{"cutoff", 215}, {"ampRelease", 47}, {"stackPM", 22}, {"delayMix", 0}}));
    instrument(lead, patch("vector", "Stack / Aurora Ceiling", {{"stackDetune", 14.1f}, {"stackWidth", 78}, {"stackSub", 1},
        {"stackDrive", 4.7f}, {"cutoff", 1850}, {"ampAttack", 5}, {"ampRelease", 128}, {"delayMix", 10}, {"delayTime", float(750. * quarter)}}));
    instrument(pad, patch("vector", "Stack / Slow Bloom", {{"stackMix", 54}, {"stackDetune", 17.4f}, {"stackWidth", 78},
        {"stackSub", 0}, {"stackPM", 0}, {"stackDrive", 2.1f}, {"oscillatorBandwidth", 1}, {"layerALevel", 86},
        {"oscALevel", 73}, {"oscBLevel", 0}, {"layerBLevel", 57}, {"oscCShape", 1}, {"oscCLevel", 53},
        {"oscCUnison", 3}, {"oscCDetune", 16}, {"oscCWidth", 99}, {"oscCPulseWidth", 42}, {"oscCPwmDepth", 14},
        {"oscDShape", 2}, {"oscDTune", 12}, {"oscDLevel", 19}, {"layerBAmpAttack", 300}, {"layerBAmpRelease", 870},
        {"layerBCutoff", 3100}, {"voiceLfoRate", .38f}, {"cutoff", 2130}, {"ampAttack", 108}, {"ampRelease", 630},
        {"delayMix", 6}, {"output", -1.7f}}));
    instrument(pluck, patch("vector", "Stack / Folded Wire", {{"stackPM", 17}, {"stackDrive", 2.8f}, {"stackSub", 0},
        {"cutoff", 2950}, {"ampAttack", 8}, {"ampDecay", 335}, {"ampSustain", 26}, {"ampRelease", 261},
        {"delayMix", 16}, {"delayFeedback", 31}, {"delayTime", float(750. * quarter)}}));
    instrument(ripple, patch("vector", "Motion / Ripple Saw"));
    for (const auto* channel : {&bass, &lead, &pad, &pluck, &ripple})
        if (channel->instrumentPlugin.state.isEmpty()) return Result::fail("Could not prepare " + channel->name);

    std::vector<Point> bassCut, bassBody, leadCut, padAir, throws{{0., .10f}};
    int from = 0;
    for (int partIndex = 0; partIndex < int(std::size(form)); ++partIndex)
    {
        const auto part = Part(partIndex);
        const auto& section = form[partIndex];
        SongSection marker;
        marker.name = section.name;
        marker.beat = 4. * from;
        marker.colour = Colour(section.colour);
        s.sections.push_back(std::move(marker));
        Clip b, l, p, a;
        for (auto* clip : {&b, &l, &p, &a})
        {
            clip->name = section.name;
            clip->beat = 4. * from;
            clip->length = 4. * section.bars;
        }
        for (int bar = 0; bar < section.bars; ++bar)
        {
            const auto at = 4. * bar;
            const auto absolute = 4. * (from + bar);
            const auto& chord = (part == returnHook && bar >= 8 ? firstReturn : primary)[(bar / 2) % 4];
            const bool stop = bar + 1 == section.bars && (part == lift || part == filter || part == secondHook);
            percussion(part, from + bar, bar, section.bars, kick, clap, hats, ticks, air);
            const bool fullBass = part != breakdown && (part != entry || bar >= 3) &&
                                  (part != lift || bar >= 4) && (part != outro || bar < 5);
            if (fullBass)
            {
                if (part == filter || part == entry || part == outro) phrase(b, filtered, at, chord.bass, stop ? 2. : 4.);
                else if (bar % 2 == 0) phrase(b, up, at, chord.bass, stop ? 2. : 4.);
                else phrase(b, down, at, chord.bass, stop ? 2. : 4.);
            }
            const bool fullLead = part == firstHook || part == secondHook || part == returnHook;
            if (fullLead)
            {
                if (part == returnHook && bar % 8 == 3) phrase(l, liftAnswer, at, 64);
                else if (bar % 4 == 0 || bar % 4 == 2) phrase(l, question, at, 64);
                else if (bar % 4 == 1 || part != firstHook) phrase(l, answer, at, 64, stop ? 2. : 4.);
            }
            else if (part == breakdown && bar % 2 == 0)
            {
                l.notes.push_back({bar % 4 == 0 ? 67 : 66, at + 1.5, 2.15, .55f});
                l.notes.push_back({64, at + 4.75, 2.36, .58f});
            }
            else if ((part == lift || part == entry) && bar % 4 == 3)
                phrase(l, answer, at, 64, 2.);

            const bool padPlays = part == breakdown || part == lift || part == secondHook ||
                                  (part == returnHook && bar >= 4 && bar < 20) || (part == entry && bar >= 4) ||
                                  (part == outro && bar == 6);
            if (padPlays && bar % 2 == 0)
            {
                const auto& voicing = part == outro ? primary[0].chord : chord.chord;
                for (size_t voice = 0; voice < chord.chord.size(); ++voice)
                {
                    const auto start = at + .06 * voice;
                    const auto length = (part == breakdown || part == outro ? 7.55 : 3.32) - .06 * voice;
                    p.notes.push_back({voicing[voice], start, length, .45f + .035f * float(voice)});
                }
            }
            if (part == secondHook || part == returnHook || part == breakdown)
            {
                if (bar % 4 == 1) a.notes.push_back({chord.answer, at + 3.21, .39, .7f});
                if (bar % 4 == 3 && !stop)
                {
                    a.notes.push_back({chord.answer + 5, at + .72, .41, .71f});
                    a.notes.push_back({chord.answer, at + 2.76, .47, .64f});
                }
            }

            const float bassHz = part == returnHook ? 310.f : part == filter ? 164.f : part == lift ? 170.f + 22.f * bar : 218.f;
            bassCut.push_back({absolute, bassHz});
            bassCut.push_back({absolute + 2.5, bassHz * (bar % 4 == 3 ? 1.80f : 1.27f)});
            bassBody.push_back({absolute, part == returnHook ? 30.f + 2.5f * (bar % 4) : 20.f});
            const float leadHz = part == breakdown ? 1280.f + 40.f * bar : part == returnHook ? 2900.f + 150.f * (bar % 4) : 2030.f;
            leadCut.push_back({absolute, leadHz});
            leadCut.push_back({absolute + 2.25, leadHz * (bar % 4 == 0 ? 1.48f : .81f), Interpolation::bezier, .18f, .86f});
            padAir.push_back({absolute, part == breakdown ? 2200.f + 186.f * bar : part == returnHook ? 4950.f : 3410.f});
        }
        for (auto item : {std::pair<Track*, Clip*>{&bass, &b}, {&lead, &l}, {&pad, &p}, {&pluck, &a}})
            if (!item.second->notes.empty()) item.first->clips.push_back(std::move(*item.second));
        from += section.bars;
        const auto end = 4. * from;
        throws.insert(throws.end(), {{end - 3.5, .10f}, {end - .74, part == secondHook ? .49f : .34f}, {end, .10f}});
    }

    Clip liftSweep;
    liftSweep.name = "Bass into rippling saw";
    liftSweep.beat = 256.;
    liftSweep.length = 16.;
    liftSweep.notes.push_back({40, .5, 14.95, .89f});
    ripple.clips.push_back(std::move(liftSweep));
    const std::vector<Point> sweep{{0., 0.f}, {256., 0.f, Interpolation::hold}, {260., 0.f, Interpolation::bezier, .19f, .77f},
                                   {266., 67.f, Interpolation::bezier, .24f, .88f}, {270., 100.f}, {274., 100.f}};
    for (auto* t : {&kick, &clap, &hats, &ticks}) t->outputId = drums.id;
    for (auto* t : {&lead, &pad, &pluck, &air, &ripple}) t->outputId = voices.id;
    bass.outputId = low.id;
    hats.pan = -.13f;
    ticks.pan = .24f;
    pluck.pan = .12f;
    lead.inserts = {patch("eq", "", {{"bass", -13}, {"bassHz", 185}, {"mid", -1.8f}, {"midHz", 3180}})};
    pad.inserts = {patch("eq", "", {{"bass", -15}, {"bassHz", 245}, {"air", -1.7f}, {"airHz", 6800}})};
    drums.inserts = {patch("compressor", "", {{"threshold", -16}, {"ratio", 1.75f}, {"attack", 24}, {"release", 92}, {"mix", 56}})};
    low.inserts = {patch("compressor", "", {{"threshold", -21}, {"ratio", 3.1f}, {"attack", 2.3f}, {"release", 104}, {"mix", 70}})};
    voices.inserts = {patch("compressor", "", {{"threshold", -17.5f}, {"ratio", 2.8f}, {"attack", 6}, {"release", 127}, {"mix", 59}})};
    voices.postFx = {patch("parallax", "", {{"cross1", 155}, {"band1Width", 0}})};
    if (voices.postFx.front().state.isEmpty()) return Result::fail("Could not prepare Heat Mirage's synth imaging.");
    low.inserts.front().sidechainTrackId = kick.id;
    voices.inserts.front().sidechainTrackId = kick.id;
    chamber.inserts = {patch("reverb", "Vocal plate")};
    lead.sends.push_back({chamber.id, .10f, false, true, throws});
    pluck.sends.push_back({chamber.id, .26f});
    ripple.sends.push_back({chamber.id, .15f});
    pad.sends.push_back({chamber.id, .23f});
    clap.sends.push_back({chamber.id, .068f});
    pad.automation = {{0., .37f}, {186., .37f}, {192., .76f}, {222., .97f}, {251., .81f}, {270., .51f},
                      {288., .36f}, {408., .36f}, {416., .025f}};
    lead.automation = {{0., .60f}, {32., 1.13f}, {184., 1.13f}, {192., .64f}, {248., .68f},
                       {288., 1.21f}, {388., .86f}};
    if (!(factorySound::lane(bass, bass.instrumentPlugin, "cutoff", bassCut) &&
          factorySound::lane(bass, bass.instrumentPlugin, "stackPM", bassBody) &&
          factorySound::lane(lead, lead.instrumentPlugin, "cutoff", leadCut) &&
          factorySound::lane(pad, pad.instrumentPlugin, "layerBCutoff", padAir) &&
          factorySound::lane(ripple, ripple.instrumentPlugin, "rippleSaw", sweep)))
        return Result::fail("Could not bind Heat Mirage's synth controls.");
    s.masterInserts = {patch("compressor", "", {{"threshold", -13}, {"ratio", 1.5f}, {"attack", 28}, {"release", 125}, {"mix", 44}})};
    s.masterPostFx = {patch("limiter", "", {{"drive", 5.2f}, {"truePeak", 1}, {"ceiling", -1}, {"release", 108}})};
    s.tracks = {std::move(bass), std::move(lead), std::move(kick), std::move(clap), std::move(hats), std::move(ticks),
                std::move(pad), std::move(pluck), std::move(air), std::move(ripple), std::move(drums), std::move(low),
                std::move(voices), std::move(chamber)};
    const auto midi = folder.getChildFile("Sources/MIDI");
    if (auto result = exportMidiArrangement(s, midi.getChildFile("Heat Mirage - score.mid")); result.failed()) return result;
    for (const int i : {0, 1, 6, 7, 9})
        if (auto result = exportMidi(s, i, midi.getChildFile(s.tracks[size_t(i)].name + ".mid")); result.failed()) return result;
    if (auto result = productionNotes::publish(s,
        "A 127 BPM progressive house track in E minor. The saw melody answers a rolling bass line, then the arrangement opens into a slower layer of pulse-width motion.", {
        {"Bass against the kick", "The first bass note comes on the offbeat. A quiet octave pickup pushes into the next long low note. Watch the cutoff lane around the ends of phrases.",
         9, 16, {"Thermal kick", "Underflow"}, "Underflow", -1, "cutoff"},
        {"Leave room for an answer", "The saw reaches B, glances off A, and returns lower in the second bar. The fourth bar leaves an opening for the electronic glass reply. Listen to the send swell at the cut into Float.",
         33, 48, {"Mirage saw", "Prism reply", "Glass room"}, "Mirage saw", -1, "cutoff"},
        {"Open the chord slowly", "The center saw supports the chord while the wide pulse layer arrives later. Change Osc C PWM depth or the layer level to hear the source of its motion.",
         49, 64, {"Soft focus", "Mirage saw"}, "Soft focus", -1, "oscCPwmDepth"},
        {"Turn a bass note into a saw", "The lift holds one E while Ripple Saw opens the filter, spreads the stack and introduces a rhythmic pulse in the upper harmonics. Edit its automation curve to move the point where the ripple arrives.",
         65, 69, {"Ripple lift", "Soft focus", "Glass room"}, "Ripple lift", -1, "rippleSaw"},
        {"A drop that changes the bass", "The return brings back the E minor hook. Its second pass moves through B and C underneath the same melody. Listen for the offbeat pulse under the short octave lift.",
         73, 88, {"Thermal kick", "Underflow", "Mirage saw"}, "Underflow", -1, "stackPM"}
        }); result.failed()) return result;
    if (auto result = saveSession(s); result.failed()) return result;
    output = std::move(s);
    return Result::ok();
}
}
