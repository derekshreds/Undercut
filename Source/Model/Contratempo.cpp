#include "Contratempo.h"
#include "FactorySound.h"
#include "MidiFiles.h"
#include "ProductionNotes.h"
#include <DivisionAssets.h>
#include <array>
#include <cmath>
#include <juce_audio_formats/juce_audio_formats.h>

namespace studio
{
namespace
{
using namespace juce;
using factorySound::patch;
constexpr double tempo = 124., quarter = 60. / tempo;
constexpr std::array<int, 9> bars{0, 8, 24, 40, 48, 56, 72, 80, 88};
constexpr const char *names[]{"Poeira",   "Pulso",       "Peso",      "Respiro",
                              "Suspenso", "Contratempo", "Eco baixo", "Saida"};
Track midi(const char *name, const char *id, PluginSlot sound, uint32 colour, float gain)
{
    auto t = makeTrack("midi", name, 0);
    t.instrument = id;
    t.instrumentPlugin = std::move(sound);
    t.colour = Colour(colour);
    t.gain = gain;
    return t;
}
void note(Clip &c, int pitch, double start, double length, float velocity)
{
    if (start >= 0. && start < c.length && length > 0)
        c.notes.push_back({pitch, start, std::min(length, c.length - start), velocity, 1, .38f});
}
double swing(int bar, int pulse) { return .008 + (.009 * std::sin((bar * 17 + pulse * 23) * 1.83)); }
bool pulse(int bar, int beat)
{
    if (bar >= 40 && bar < 48)
        return bar == 40 && beat == 0;
    if (bar >= 48 && bar < 52)
        return false;
    if (bar == 55)
        return beat < 2;
    if (bar == 39 || bar == 71)
        return beat < 3;
    if (bar == 87)
        return beat == 0;
    return true;
}
int centre(int local) { return local % 8 == 6 ? -2 : local % 8 == 7 ? -5 : 0; }
struct Authentic
{
    const char *name;
    double duration = 0;
};
Result collect(const File &project, std::array<Authentic, 4> &hits)
{
    auto dir = project.getChildFile("Sources/Audio/Contratempo");
    if (auto r = dir.createDirectory(); r.failed())
        return r;
    MemoryInputStream memory(DivisionAssets::LongDivisionAssets_zip, DivisionAssets::LongDivisionAssets_zipSize,
                             false);
    ZipFile zip(memory);
    auto install = [&](const String &name)
    {
        auto index = zip.getIndexOfFileName("Sources/Audio/Long Division/" + name);
        if (index < 0)
            return Result::fail("Could not find the recorded percussion for Contratempo.");
        std::unique_ptr<InputStream> source(zip.createStreamForEntry(index));
        auto output = dir.getChildFile(name).createOutputStream();
        if (!source || !output ||
            output->writeFromInputStream(*source, -1) != zip.getEntry(index)->uncompressedSize)
            return Result::fail("Could not collect " + name);
        output->flush();
        return output->getStatus();
    };
    AudioFormatManager formats;
    formats.registerBasicFormats();
    for (auto &h : hits)
    {
        const auto name = String(h.name) + ".flac";
        if (auto r = install(name); r.failed())
            return r;
        std::unique_ptr<AudioFormatReader> reader(formats.createReaderFor(dir.getChildFile(name)));
        if (!reader)
            return Result::fail("Could not read " + name);
        h.duration = reader->lengthInSamples / reader->sampleRate;
    }
    if (auto r = install("CC0.txt"); r.failed())
        return r;
    return install("Credits.txt");
}
void hit(Track &t, const Authentic &sample, double b, double gainDb, double maxBeats = 2.)
{
    Clip c;
    c.name = sample.name;
    c.file = "Sources/Audio/Contratempo/" + c.name + ".flac";
    c.beat = b;
    c.length = std::min(sample.duration / quarter, maxBeats);
    c.gain.trimDb = float(gainDb);
    if (c.length * quarter < sample.duration - .001)
    {
        double end = c.length * quarter;
        c.gain.fadeOut = {std::max(0., end - .006), end, FadeLaw::smooth, false, {}};
    }
    t.clips.push_back(std::move(c));
}
void bend(Clip &c, double beat, int value)
{
    if (beat >= 0. && beat < c.length)
        c.controls.push_back({MidiControlType::pitchBend, 1, 0, value, beat});
}
void rise(std::vector<Point> &lane, double beat, float floor, float top, double crest, bool answer)
{
    // Each cycle explicitly closes at the next kick and reaches full weight near the offbeat.
    lane.push_back({beat, floor, Interpolation::bezier, .02f, .33f});
    lane.push_back({beat + .16, answer ? .42f : .23f, Interpolation::bezier, .10f, .96f});
    lane.push_back({beat + crest, top, Interpolation::bezier, .21f, .82f});
    lane.push_back({beat + .80, top * (answer ? .84f : .93f), Interpolation::linear});
    lane.push_back({beat + .968, floor + .045f, Interpolation::linear});
}
void bassPhrase(Clip &sub, Clip &mid, int bar, int section, double at, std::vector<Point> &subGain,
                std::vector<Point> &midGain, std::vector<Point> &filter, std::vector<Point> &attacks,
                std::vector<Point> &sustain)
{
    const int rel = bar - bars[size_t(section)], phrase = rel % 8, shift = centre(rel);
    const bool entrance = section == 0, softBreak = section == 3 || section == 4,
               returning = section == 5 || section == 6, out = section == 7;
    if ((entrance && rel < 4) || (out && rel >= 5))
        return;
    if (softBreak && bar >= 42 && bar < 47)
        return;
    const double b = 4. * bar;
    if (softBreak && bar < 52)
    {
        if (bar % 2 == 0)
        {
            note(sub, 31 + shift, at + .19, 2.8, .68f);
            note(mid, 43 + shift, at + .32, 2.3, .66f);
            subGain.push_back({b, .20f});
            subGain.push_back({b + 1.35, .72f});
            subGain.push_back({b + 3.3, .13f});
            midGain.push_back({b, .11f});
            midGain.push_back({b + 1.45, .73f});
            midGain.push_back({b + 2.9, .12f});
            filter.push_back({b, 174});
            filter.push_back({b + 1.62, 450});
            filter.push_back({b + 3.22, 188});
            attacks.push_back({b, 128});
            sustain.push_back({b, 47});
        }
        return;
    }
    for (int beat = 0; beat < 4; ++beat)
    {
        const bool hasKick = pulse(bar, beat),
                   answer = returning && ((phrase == 1 && beat == 2) || (phrase == 5 && beat == 3));
        if ((bar == 55 && beat >= 2) || (bar == 39 && beat == 3) || (out && beat % 2 == 1))
            continue;
        const bool gap = (phrase == 3 && beat == 1) || (phrase == 7 && beat == 2) ||
                         (section == 6 && phrase % 4 == 0 && beat == 3);
        if (gap)
            continue;
        const double tick = b + beat, local = at + beat;
        const float force = entrance ? .77f : out ? .80f : softBreak ? .68f : 1.f;
        const double crest = .50 + ((phrase + beat) % 3) * .033;
        rise(subGain, tick, hasKick ? .075f : .27f, force * .96f, crest + .015, answer);
        rise(midGain, tick, hasKick ? .11f : .31f, force * (returning ? 1.09f : 1.f), crest, answer);
        int subRoot = 31 + ((phrase == 7 && beat >= 2) ? -5 : shift);
        note(sub, subRoot, local + .041, .85, float(.90 * force));
        const int mainRoot = 43 + shift;
        const int degree = returning && beat == 3 && phrase % 4 == 2 ? 7 : (phrase == 3 && beat == 3 ? 3 : 0);
        const double on = .079 + ((beat + phrase) % 3) * .019 + swing(bar, beat);
        const double duration = answer ? .52
                                       : (beat == 3 && phrase % 4 == 1 ? .49
                                          : beat == 1 && phrase == 0   ? .56
                                                                       : .70);
        const float v = float(force * (.84 + .035 * ((beat + phrase) % 4)));
        note(mid, mainRoot + degree, local + on, duration, v);
        const int attack = softBreak ? 59 : returning ? 24 + (phrase % 3) * 7 : 35 + (beat % 3) * 9;
        attacks.push_back({tick, float(attack), Interpolation::hold});
        sustain.push_back({tick, float(answer ? 75 : beat % 2 ? 59 : 67), Interpolation::hold});
        const float shut = returning ? 208.f : section == 2 ? 183.f : 142.f;
        const float open = returning      ? 1040.f + 80.f * (phrase % 3)
                           : section == 2 ? 791.f
                           : softBreak    ? 520.f
                                          : 630.f;
        filter.push_back({tick, shut, Interpolation::bezier, .05f, .54f});
        filter.push_back({tick + .47, open, Interpolation::bezier, .21f, .89f});
        filter.push_back({tick + .87, shut * 1.16f});
        if (answer || (!softBreak && !entrance && phrase % 4 == 1 && beat == 3))
        {
            const int to = mainRoot + (answer ? 7 : 3);
            note(mid, to, local + on + duration - .035, .193, v * .77f); // actual overlapping-key glide
        }
        if (!softBreak && phrase == 7 && beat == 3)
        {
            bend(mid, local + on, 8192);
            bend(mid, local + .49, 7550);
            bend(mid, local + .68, 5270);
            bend(mid, local + .85, 8192);
        }
    }
}
} // namespace
Result makeContratempo(const File &project, Session &destination)
{
    if (project.exists() &&
        (!project.isDirectory() || project.getNumberOfChildFiles(File::findFilesAndDirectories)))
        return Result::fail("Choose an empty folder for Contratempo.");
    Session s;
    s.folder = project;
    s.name = "Contratempo";
    s.bars = 88;
    s.bpm = tempo;
    s.master = .94f;
    s.songEnd = 352;
    s.loopStart = 224;
    s.loopEnd = 256;
    s.renderRate = 48000;
    s.renderBits = 24;
    s.exportTailSeconds = 2.;
    s.measureMixdown = true;
    if (auto r = createLayout(project); r.failed())
        return r;
    std::array<Authentic, 4> percussion{{{"Close hat A"}, {"Close hat B"}, {"Loose hat"}, {"Clap A"}}};
    if (auto r = collect(project, percussion); r.failed())
        return r;
    auto kick = midi("Dry kick", "meridian", patch("meridian", "Umbra Circuit"), 0xffc18d72, .83f);
    auto rim = midi("Clay and rim", "meridian", patch("meridian", "Copper Steps"), 0xffb4b57e, .75f);
    auto sub = midi(
        "Low pressure", "vector",
        patch(
            "vector", "",
            {{"oscAShape", 3},   {"oscALevel", 98},          {"oscAUnison", 1}, {"oscAWidth", 0}, {"oscBShape", 2},
             {"oscBTune", 0},    {"oscBLevel", 16},          {"oscBUnison", 1}, {"oscBWidth", 0}, {"filterMode", 0},
             {"cutoff", 1250},   {"resonance", 4},           {"envAmount", 0},  {"ampAttack", 7}, {"ampDecay", 240},
             {"ampSustain", 91}, {"ampRelease", 40},         {"voiceMode", 1},  {"lfoPitch", 0},  {"lfoFilter", 0},
             {"delayMix", 0},    {"oscillatorBandwidth", 1}, {"output", -.8f}}),
        0xff6bc6a7, 1.71f);
    auto mid = midi(
        "Rubber bass", "vector",
        patch(
            "vector", "",
            {{"oscAShape", 0},         {"oscALevel", 82},       {"oscAUnison", 1},       {"oscAWidth", 0},
             {"oscBShape", 1},         {"oscBTune", 0},         {"oscBLevel", 27},       {"oscBUnison", 1},
             {"oscBWidth", 0},         {"filterMode", 0},       {"cutoff", 215},         {"resonance", 46},
             {"envAmount", 9},         {"filterAttack", 18},    {"filterDecay", 215},    {"filterSustain", 28},
             {"filterRelease", 82},    {"ampAttack", 37},       {"ampDecay", 205},       {"ampSustain", 64},
             {"ampRelease", 63},       {"voiceMode", 2},        {"glideTime", 93},       {"glideMode", 0},
             {"lfoPitch", 0},          {"lfoFilter", 0},        {"delayMix", 0},         {"oscillatorBandwidth", 1},
             {"layerBLevel", 21},      {"oscCShape", 2},        {"oscCTune", 12},        {"oscCLevel", 80},
             {"oscCUnison", 1},        {"oscCWidth", 0},        {"oscDLevel", 0},        {"layerBFilterMode", 1},
             {"layerBCutoff", 708},    {"layerBResonance", 38}, {"layerBEnvAmount", -5}, {"layerBAmpAttack", 8},
             {"layerBAmpRelease", 52}, {"output", -1.8f}}),
        0xff8c9dd8, 1.62f);
    mid.inserts = {patch("eq", "",
                         {{"bass", -8.4f},
                          {"bassHz", 94},
                          {"mid", 1.9f},
                          {"midHz", 420},
                          {"q", .89f},
                          {"air", -1.7f},
                          {"airHz", 3900}})};
    auto skin = makeTrack("audio", "Room metal", 3);
    skin.colour = Colour(0xffe0b879);
    skin.gain = .50f;
    auto haze = midi(
        "Concrete air", "pad",
        patch("pad", "Pad / Winter Window",
              {{"tone", 640}, {"attack", 510}, {"release", 1260}, {"level", -11.5f}, {"blend", 17}, {"detune", 5}}),
        0xffa4a9b7, .74f);
    haze.inserts = {patch("eq", "", {{"bass", -15}, {"bassHz", 265}})};
    auto bassBus = makeTrack("group", "Pressure", 0), topBus = makeTrack("group", "Drums", 0),
         room = makeTrack("return", "Service tunnel", 0);
    bassBus.colour = Colour(0xff6fbb9a);
    topBus.colour = Colour(0xffcc9d80);
    room.colour = Colour(0xffada1c7);
    sub.outputId = mid.outputId = bassBus.id;
    kick.outputId = rim.outputId = skin.outputId = topBus.id;
    bassBus.inserts = {patch("compressor", "",
                             {{"threshold", -13}, {"ratio", 1.7f}, {"attack", 28}, {"release", 129}, {"mix", 48}})};
    topBus.inserts = {patch(
        "compressor", "", {{"threshold", -15.8f}, {"ratio", 2.1f}, {"attack", 18}, {"release", 78}, {"mix", 49}})};
    room.inserts = {
        patch("reverb", "Near reflections", {{"decay", 1.37f}, {"predelay", 44}, {"balance", 49}, {"air", .46f}})};
    room.postFx = {patch("eq", "", {{"bass", -16}, {"bassHz", 250}, {"air", -4.1f}, {"airHz", 5100}})};
    room.gain = .74f;
    rim.sends = {{room.id,
                  .16f,
                  false,
                  true,
                  {{0, .12f},
                   {124, .12f},
                   {127.2, .49f},
                   {129, .11f},
                   {156, .11f},
                   {159.4, .58f},
                   {161, .30f},
                   {221, .45f},
                   {224, .12f},
                   {281, .12f},
                   {287, .44f},
                   {289, .11f},
                   {352, .17f}}}};
    skin.sends = {{room.id, .075f, false, true, {}}};
    haze.sends = {{room.id, .28f, false, true, {}}};
    std::vector<Point> filters, attacks, sustains;
    for (int section = 0; section < 8; ++section)
    {
        SongSection m;
        m.name = names[section];
        m.beat = bars[section] * 4.;
        m.colour = Colour::fromHSV(.095f + .087f * section, .43f, .86f, 1.f);
        s.sections.push_back(m);
        std::array<Clip, 5> parts;
        for (auto &c : parts)
        {
            c.name = names[section];
            c.beat = m.beat;
            c.length = 4. * (bars[section + 1] - bars[section]);
        }
        for (int bar = bars[section]; bar < bars[section + 1]; ++bar)
        {
            const int local = bar - bars[section], phrase = local % 8;
            const double abs = bar * 4., at = local * 4.;
            for (int j = 0; j < 4; ++j)
                if (pulse(bar, j))
                    note(parts[0], 36, at + j, .19f, float(j == 0 ? .98 : j == 2 ? .93 : .90));
            if ((section == 2 || section == 5 || section == 6) && phrase == 7 && bar != 39 && bar != 71)
                note(parts[0], 36, at + 3.75, .16, .55f);
            if (section == 1 || section == 2 || section == 5 || section == 6)
            {
                // A three-note rim figure crosses two beats and answers with a lower skin.
                if (phrase % 2 == 0)
                {
                    note(parts[1], 37, at + .76 + swing(bar, 1), .15, .67f);
                    note(parts[1], 41, at + 2.27, .22, .61f);
                }
                else
                {
                    note(parts[1], 45, at + 1.77, .19, .67f);
                    if (phrase % 4 == 3)
                        note(parts[1], 37, at + 3.26, .13, .50f);
                }
                if (section == 5 && phrase % 4 == 3)
                {
                    note(parts[1], 41, at + 3.52, .15, .66f);
                    note(parts[1], 45, at + 3.78, .14, .58f);
                }
            }
            else if (section == 3 && local % 2 == 1)
                note(parts[1], 41, at + 2.52, .36, .69f);
            else if (section == 4 && local > 3)
                note(parts[1], 37, at + 2.75, .18, .58f);
            if ((bar >= 3 && bar < 40) || (bar >= 47 && bar < 55) || (bar >= 56 && bar < 85))
            {
                for (int j = 0; j < 4; ++j)
                {
                    if ((bar < 8 || section == 4 || section == 7) && j % 2 == 0)
                        continue;
                    if ((bar == 39 || bar == 71) && j >= 2)
                        continue;
                    bool loose = (section == 5 || section == 6) && j == 3 && phrase % 2 == 0;
                    hit(skin, percussion[loose ? 2 : (bar + j) % 2], abs + j + .51 + swing(bar, j),
                        loose   ? -7.
                        : j % 2 ? -9.6
                                : -12.,
                        loose ? .44 : .32);
                }
                if ((section == 1 && phrase % 2 == 1) || section == 2 || section == 5 || section == 6)
                    hit(skin, percussion[3], abs + 3.023, -5.6 + (phrase % 3) * .5, .78);
            }
            if ((section == 3 || section == 4) && local % 2 == 0)
            {
                int root = section == 3 ? 43 : 41;
                for (int i : {10, 14, 19})
                    note(parts[4], root + i, at + .23 + .039 * (i % 4), local == 6 ? 3.76 : 5.72,
                         .50f + .012f * (i % 5));
            }
            bassPhrase(parts[2], parts[3], bar, section, at, sub.automation, mid.automation, filters, attacks,
                       sustains);
        }
        const std::array<Track *, 5> channels{&kick, &rim, &sub, &mid, &haze};
        for (size_t i = 0; i < channels.size(); ++i)
            if (!parts[i].notes.empty())
                channels[i]->clips.push_back(std::move(parts[i]));
    }
    if (!factorySound::lane(mid, mid.instrumentPlugin, "cutoff", filters) ||
        !factorySound::lane(mid, mid.instrumentPlugin, "ampAttack", attacks) ||
        !factorySound::lane(mid, mid.instrumentPlugin, "ampSustain", sustains))
        return Result::fail("Could not bind the Contratempo bass performance controls.");
    SectionOrder radio;
    radio.name = "Curto";
    for (int i : {0, 2, 3, 4, 5, 7})
        radio.sections.push_back(s.sections[i].id);
    s.sectionOrders = {radio};
    s.masterPostFx = {
        patch("limiter", "", {{"ceiling", -1.05f}, {"drive", 7.0f}, {"release", 104}, {"truePeak", 1}})};
    s.tracks = {std::move(mid),  std::move(sub),     std::move(kick),   std::move(rim), std::move(skin),
                std::move(haze), std::move(bassBus), std::move(topBus), std::move(room)};
    for (int i = 0; i < int(s.tracks.size()); ++i)
    {
        const auto &t = s.tracks[size_t(i)];
        if (t.type == "midi")
        {
            if (t.instrumentPlugin.state.isEmpty())
                return Result::fail("Missing original patch on " + t.name);
            if (auto r = exportMidi(s, i, project.getChildFile("Sources/MIDI/" + t.name + ".mid")); r.failed())
                return r;
        }
        for (auto *fx : {&t.inserts, &t.postFx})
            for (auto &p : *fx)
                if (p.state.isEmpty())
                    return Result::fail("Missing processing on " + t.name);
    }
    if (s.masterPostFx[0].state.isEmpty())
        return Result::fail("Could not prepare the Contratempo master strip.");
    const std::vector<productionNotes::Lesson> chapters{
        {"A dry reference",
         "The kick marks straight quarters while two hat recordings alternate on the half beat. Listen to the tiny "
         "timing differences, then move one hat closer to the grid and compare.",
         5,
         8,
         {"Dry kick", "Room metal", "Low pressure"},
         "Room metal",
         -1,
         {}},
        {"Weight between kicks",
         "Open the Low pressure volume lane. Each cycle stays low for the kick attack, reaches its crest just past "
         "the half beat and closes before the next kick. Try easing one dip while the kick plays.",
         9,
         16,
         {"Dry kick", "Low pressure", "Rubber bass"},
         "Low pressure",
         -1,
         {}},
        {"A vowel in the bass",
         "A resonant saw and a higher band-pass layer open toward each offbeat. The filter and the fader move "
         "together; hold the cutoff steady for one bar to hear their separate jobs.",
         25,
         32,
         {"Rubber bass", "Low pressure", "Dry kick"},
         "Rubber bass",
         -1,
         "cutoff"},
        {"Let the room speak",
         "The dry pulse recedes and long, low chord voicings occupy the space between the skin hits. Solo the "
         "return with Concrete air, then shorten the room decay for a pass.",
         41,
         48,
         {"Concrete air", "Clay and rim", "Service tunnel"},
         "Service tunnel",
         0,
         "decay"},
        {"The return has a different stride",
         "The second drop uses shorter envelope attacks and occasional overlapping notes. The glide connects the "
         "upper answer while the sub stays on its root. Compare a return bar to the first drop before moving an "
         "attack point.",
         57,
         64,
         {"Rubber bass", "Low pressure", "Dry kick", "Room metal"},
         "Rubber bass",
         -1,
         "ampAttack"},
        {"Strip the groove",
         "The final bars remove answers and then remove the bass. Listen for the damping change at the end of a "
         "note; lengthen one note in the piano roll and listen to how much room remains for the kick.",
         81,
         88,
         {"Low pressure", "Rubber bass", "Dry kick", "Room metal"},
         "Rubber bass",
         -1,
         "ampSustain"}};
    if (auto r = productionNotes::publish(
            s,
            "At 124 BPM the G-minor bass moves into the spaces around the kick. Two editable bass voices, "
            "restrained acoustic metal and curved fader moves carry the arrangement.",
            chapters);
        r.failed())
        return r;
    if (auto r = saveSession(s); r.failed())
        return r;
    destination = std::move(s);
    return Result::ok();
}
} // namespace studio
