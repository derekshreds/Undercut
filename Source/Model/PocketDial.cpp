#include "PocketDial.h"
#include "FactorySound.h"
#include "Meridian.h"
#include "MidiFiles.h"
#include "ProductionNotes.h"
#include "PublishFile.h"
#include <DivisionAssets.h>
#include <array>
#include <cmath>

namespace studio
{
namespace
{
using namespace juce;
using factorySound::patch;
constexpr int sr = 48000;
constexpr double bpm = 126., quarter = 60. / bpm, tau = 6.2831853071795864769;
constexpr std::array<int, 8> starts{0, 8, 24, 40, 56, 72, 88, 96};
constexpr std::array<const char *, 7> sectionNames{"Latch",       "Back pocket", "Dial tone", "Room tone",
                                                   "Return call", "Two steps",   "Exit"};
constexpr int bankNotes = 8;
constexpr const char *sourceName = "Sources/Audio/Handset and felt.wav";

struct Filters
{
    double y1 = 0, y2 = 0;
    double step(double x, double centre, double bw)
    {
        const double r = std::exp(-3.141592653589793 * bw / sr), theta = tau * centre / sr;
        double y = 2. * r * std::cos(theta) * y1 - r * r * y2 + (1. - r) * 2. * std::sin(theta) * x;
        y2 = y1;
        y1 = y;
        return y;
    }
};
struct Noise
{
    uint32_t value;
    double lp = 0;
    double next()
    {
        value ^= value << 13;
        value ^= value >> 17;
        value ^= value << 5;
        return double(value) / 2147483648. - 1.;
    }
    double breath()
    {
        const auto n = next();
        lp += .27 * (n - lp);
        return n - lp;
    }
};
int marker(int beat) { return int(std::llround(beat * quarter * sr)); }
double hz(int note) { return 440. * std::exp2((note - 69.) / 12.); }
double sinHz(double phase) { return std::sin(tau * phase); }
double smooth(double x)
{
    x = std::clamp(x, 0., 1.);
    return x * x * (3. - 2. * x);
}
// One eight-cell stereo recording. Pads keep references to exact source frames; a musician can inspect
// the original wave, change a cut, or replay its answer with different note lengths and dynamics.
Result sourceTape(const File &file)
{
    AudioBuffer<float> tape(2, marker(bankNotes));
    tape.clear();
    // Compact Hammond/Rhodes-like voicings in the tenor register, built from gently detuned, damped tines.
    constexpr int chords[3][4]{{50, 57, 60, 65}, {53, 57, 60, 64}, {48, 55, 58, 62}};
    for (int cell = 0; cell < bankNotes; ++cell)
    {
        const int a = marker(cell), n = marker(cell + 1) - a;
        const bool voice = cell < 3;
        std::array<Filters, 3> formants;
        Noise rng{uint32_t(17639u + cell * 314159u)};
        double phase = 0, old = 0, warmL = 0, warmR = 0;
        float peak = 0;
        for (int i = 0; i < n; ++i)
        {
            const double t = double(i) / sr;
            double l = 0, r = 0;
            if (voice)
            {
                // A glottal opening, filtered breath, moving mouth resonances and one soft consonant.
                // The three nonverbal syllables have different articulations and formant trajectories.
                double u = smooth((t - .012) / (.13 + .025 * cell)),
                       f = (cell == 0   ? 135.
                            : cell == 1 ? 148.
                                        : 116.) *
                           (1. + .046 * std::exp(-t / .052) - .068 * u + .0035 * sinHz(4.9 * t + .13 * cell));
                phase += f / sr;
                if (phase >= 1.)
                    phase -= 1.;
                const double glottis = phase < .48   ? .5 - .5 * std::cos(3.14159265358979 * phase / .48)
                                       : phase < .68 ? .5 + .5 * std::cos(3.14159265358979 * (phase - .48) / .20)
                                                     : 0.;
                const double puff = rng.breath(),
                             excitation = (glottis - old) * 22. + puff * (.010 + .065 * std::exp(-t / .019));
                old = glottis;
                constexpr double f1[]{490, 342, 540}, to1[]{315, 490, 380}, f2[]{1110, 1650, 990},
                    to2[]{820, 1380, 1240};
                const double syllable =
                    .83 * formants[0].step(excitation, f1[cell] + u * (to1[cell] - f1[cell]), 85.) +
                    .51 * formants[1].step(excitation, f2[cell] + u * (to2[cell] - f2[cell]), 141.) +
                    .22 * formants[2].step(excitation, 2260. + 95. * u, 201.);
                const double envelope =
                    smooth(t / .010) * (1. - smooth((t - (cell == 1 ? .072 : .130)) / (cell == 2 ? .16 : .10)));
                l = envelope * (syllable + .012 * puff) + .023 * puff * std::exp(-t / .019);
                r = l * (cell == 1 ? .93 : .98) + .01 * envelope * puff;
            }
            else if (cell <= 5)
            {
                double left = 0, right = 0;
                for (int j = 0; j < 4; ++j)
                {
                    double x = t - .0013 * j;
                    if (x <= 0)
                        continue;
                    double f = hz(chords[cell - 3][j]), ph = .13 * j + .04 * cell;
                    auto tine = [&](double p)
                    {
                        return sinHz(p + ph + .105 * std::exp(-x / .066) * sinHz(2. * p)) +
                               .24 * std::exp(-x / .098) * sinHz(1.997 * p + .3 * ph) +
                               .065 * std::exp(-x / .038) * sinHz(5.03 * p);
                    };
                    const double env = smooth(x / .006) * std::exp(-x / (.122 + .015 * j));
                    left += env * tine(f * x * (1. - .00065 * j));
                    right += env * tine(f * x * (1. + .00074 * j));
                }
                const double damp = 1. - smooth((t - .253) / .18);
                l = .47 * std::tanh(left * .55) * damp;
                r = .47 * std::tanh(right * .55) * damp;
            }
            else if (cell == 6)
            {
                const double noise = rng.breath();
                const double e = smooth(t / .093) * (1. - smooth((t - .145) / .22));
                l = e * (.26 * formants[0].step(noise, 950. + 3800. * smooth(t / .4), 600.) + .075 * noise);
                r = l + .025 * e * rng.breath();
            }
            else
            {
                const double impact = smooth(t / .0014) * std::exp(-t / .049);
                const double y = impact * (sinHz(185 * t + .31 * std::exp(-t / .018) * sinHz(343 * t)) +
                                           .28 * sinHz(603 * t) + .18 * rng.breath());
                l = y;
                r = .92 * y;
            }
            const double roll = voice ? .39 : .52;
            warmL += roll * (l - warmL);
            warmR += roll * (r - warmR);
            const double edge = std::min(1., double(n - 1 - i) / 240.);
            tape.setSample(0, a + i, float(warmL * edge));
            tape.setSample(1, a + i, float(warmR * edge));
            peak = std::max({peak, std::abs(tape.getSample(0, a + i)), std::abs(tape.getSample(1, a + i))});
        }
        if (peak > 0)
            tape.applyGain(a, n, (voice ? .71f : cell < 6 ? .77f : .49f) / peak);
    }
    // A few real-time-offset early reflections are printed into the original recording.
    for (int cell = 0; cell < bankNotes; ++cell)
    {
        const int a = marker(cell), b = marker(cell + 1);
        for (int i = b - 1; i >= a; --i)
            for (int ch = 0; ch < 2; ++ch)
            {
                const int lag = ch ? 547 : 373;
                if (i - lag >= a)
                    tape.addSample(ch, i, .13f * tape.getSample(1 - ch, i - lag));
                if (i - a < 16 || b - i < 96)
                    tape.setSample(ch, i,
                                   tape.getSample(ch, i) * float(std::min({1., (i - a) / 16., (b - i - 1) / 95.})));
            }
    }
    TemporaryFile pending(file);
    std::unique_ptr<OutputStream> out = pending.getFile().createOutputStream();
    if (!out)
        return Result::fail("Could not create the Pocket Dial sample.");
    auto w = WavAudioFormat().createWriterFor(
        out, AudioFormatWriterOptions().withNumChannels(2).withSampleRate(sr).withBitsPerSample(24));
    if (!w || !w->writeFromAudioSampleBuffer(tape, 0, tape.getNumSamples()) || !w->flush())
        return Result::fail("Could not finish the original sample.");
    w.reset();
    return publishNewFile(pending.getFile(), file) ? Result::ok()
                                                   : Result::fail("The sample destination is occupied.");
}
Result samplePatch(const File &f, PluginSlot &slot)
{
    std::shared_ptr<const meridian::Sample> sample;
    if (auto r = meridian::Processor::readSample(f, sample); r.failed())
        return r;
    meridian::Processor device;
    meridian::Kit kit;
    kit.name = "Handset and felt";
    const char *names[]{"Huh",     "Eh",      "Low breath",  "D minor nine", "F major seven",  "C nine",
                        "Air",     "Knuckle", "Huh low",     "Eh low",       "Breath reverse", "D minor short",
                        "F short", "C short", "Air reverse", "Knuckle down"};
    for (int i = 0; i < 16; ++i)
    {
        kit.pads[i].name = names[i];
        meridian::Layer layer;
        layer.sample = sample;
        layer.startFrame = marker(i % 8);
        layer.endFrame = marker(i % 8 + 1);
        kit.pads[i].layers.push_back(std::move(layer));
    }
    if (auto r = device.setKit(std::move(kit)); r.failed())
        return r;
    for (int i = 0; i < 16; ++i)
    {
        meridian::PadSettings p;
        p.velocity = 57;
        p.choke = i % 8 < 3 ? 2 : 0;
        p.gate = i % 8 >= 3 && i % 8 <= 5;
        p.attack = p.gate ? 2.8f : .8f;
        p.release = p.gate ? 61.f : 45.f;
        p.gain = i % 8 < 3 ? -3.8f : -2.5f;
        p.pan = i % 8 == 1 ? 13.f : i % 8 == 2 ? -11.f : 0.f;
        p.reverse = i == 10 || i == 14;
        p.tune = i == 8 ? -4.f : i == 9 ? -2.f : i == 15 ? -5.f : 0.f;
        device.setPadSettings(i, p);
    }
    MemoryBlock bytes;
    device.getStateInformation(bytes);
    if (bytes.getSize() == 0)
        return Result::fail("Could not store the sliced sampler instrument.");
    slot.identifier = "meridian";
    slot.state = bytes.toBase64Encoding();
    return Result::ok();
}
Result roomKit(const File &project, PluginSlot &saved)
{
    const auto folder = project.getChildFile("Sources/Audio/Room hands");
    if (auto r = folder.createDirectory(); r.failed())
        return r;
    MemoryInputStream memory(DivisionAssets::LongDivisionAssets_zip, DivisionAssets::LongDivisionAssets_zipSize,
                             false);
    ZipFile recordings(memory);
    auto collect = [&](const String &name)
    {
        const auto index = recordings.getIndexOfFileName("Sources/Audio/Long Division/" + name);
        if (index < 0)
            return Result::fail("A bundled room recording is missing: " + name);
        std::unique_ptr<InputStream> in(recordings.createStreamForEntry(index));
        auto out = folder.getChildFile(name).createOutputStream();
        if (!in || !out || out->writeFromInputStream(*in, -1) != recordings.getEntry(index)->uncompressedSize)
            return Result::fail("Could not collect " + name);
        out->flush();
        return out->getStatus();
    };
    for (const auto *name : {"Clap A.flac", "Clap B.flac", "Shaker down.flac", "Shaker up.flac", "Tambourine.flac",
                             "Cymbal rise.flac", "Credits.txt", "CC0.txt"})
        if (auto r = collect(name); r.failed())
            return r;
    meridian::Kit kit;
    kit.name = "Small room";
    auto layer = [&](int pad, const char *file)
    {
        std::shared_ptr<const meridian::Sample> s;
        if (auto r = meridian::Processor::readSample(folder.getChildFile(file), s); r.failed())
            return r;
        kit.pads[size_t(pad)].layers.push_back({s, 1, 127, 0, -1});
        return Result::ok();
    };
    const char *pads[]{"Room claps", "Shell shaker", "Tambourine", "Reverse cymbal"};
    for (int i = 0; i < 4; ++i)
        kit.pads[size_t(i)].name = pads[i];
    for (auto pair : std::initializer_list<std::pair<int, const char *>>{{0, "Clap A.flac"},
                                                                         {0, "Clap B.flac"},
                                                                         {1, "Shaker down.flac"},
                                                                         {1, "Shaker up.flac"},
                                                                         {2, "Tambourine.flac"},
                                                                         {3, "Cymbal rise.flac"}})
        if (auto r = layer(pair.first, pair.second); r.failed())
            return r;
    meridian::Processor player;
    if (auto r = player.setKit(std::move(kit)); r.failed())
        return r;
    const float gains[]{-2., -4.3, -7.8, -8.};
    for (int i = 0; i < 4; ++i)
    {
        meridian::PadSettings settings;
        settings.gain = gains[i];
        settings.pan = i == 1 ? 19.f : i == 2 ? -23.f : 0.f;
        settings.velocity = 90;
        player.setPadSettings(i, settings);
    }
    MemoryBlock state;
    player.getStateInformation(state);
    saved.identifier = "meridian";
    saved.state = state.toBase64Encoding();
    return state.getSize() ? Result::ok() : Result::fail("Could not store the room recordings.");
}
Track midi(String name, String device, PluginSlot state, uint32 colour, float gain)
{
    auto t = makeTrack("midi", name, 0);
    t.instrument = device;
    t.instrumentPlugin = std::move(state);
    t.colour = Colour(colour);
    t.gain = gain;
    return t;
}
void note(Clip &c, int pitch, double on, double length, float vel)
{
    if (on >= 0. && on < c.length && length > 0.)
        c.notes.push_back({pitch, on, std::min(c.length - on, length), vel, 1, .33f});
}
double late(int bar, int step)
{
    constexpr double jitter[]{.003, -.004, .001, .006, -.003, .002, -.001, .004};
    return (step % 2 ? .039 : 0.) + jitter[(bar * 3 + step) % 8];
}
struct BassNote
{
    int sixteenth, shift;
    float quarters, velocity;
};
constexpr BassNote grooveA[]{{2, 0, .29f, .95f},  {5, 0, .18f, .74f},  {7, -5, .22f, .85f},
                             {10, 0, .43f, .96f}, {13, 3, .14f, .71f}, {15, 0, .16f, .85f}};
constexpr BassNote grooveB[]{
    {1, 0, .34f, .88f}, {4, -5, .17f, .72f}, {6, 0, .32f, .94f}, {11, -2, .16f, .76f}, {14, 0, .40f, .94f}};
constexpr BassNote backA[]{{2, 0, .42f, .98f},  {5, 12, .12f, .56f}, {7, 0, .19f, .88f},
                           {9, -5, .24f, .76f}, {12, 0, .31f, .96f}, {15, -2, .15f, .74f}};
constexpr BassNote backB[]{{1, 0, .18f, .87f},  {3, 3, .17f, .67f},  {6, 0, .44f, .94f},
                           {10, 0, .23f, .86f}, {13, 5, .17f, .71f}, {15, 0, .18f, .81f}};
template <size_t N>
void bassLine(Clip &c, double b, int bar, const BassNote (&pattern)[N], int transpose, float shade)
{
    for (const auto &n : pattern)
    {
        const double at = b + .25 * n.sixteenth + late(bar, n.sixteenth);
        note(c, 38 + n.shift + transpose, at, n.quarters, n.velocity * shade);
    }
}
void pattern(std::array<Clip, 5> &p, int section, int bar)
{
    auto &kick = p[0];
    auto &kit = p[1];
    auto &bass = p[2];
    auto &voice = p[3];
    auto &chords = p[4];
    const int rel = bar - starts[section], phrase = rel % 8;
    const double b = 4. * rel;
    const bool breakdown = section == 3, returns = section == 4 || section == 5, entry = !section,
               outro = section == 6;
    const bool openFloor = (!breakdown || rel >= 12) && !(bar == 55);
    if (openFloor)
    {
        for (int j = 0; j < 4; ++j)
        {
            if ((bar == 39 || bar == 87) && j >= 3)
                continue;
            if (outro && rel == 7 && j > 0)
                continue;
            if (breakdown && rel < 14 && j % 2 == 1)
                continue;
            note(kick, 36, b + j, .20f, float((j == 0 ? .97 : j == 2 ? .935 : .905) * (breakdown ? .79 : 1.)));
        }
        if ((bar == 23 || bar == 71) && !outro)
            note(kick, 36, b + 3.765, .14f, .58f);
    }
    const bool clapBack = (!entry || bar >= 2) && (!breakdown || rel >= 8) && !(outro && rel >= 6);
    if (clapBack)
        for (int j : {1, 3})
        {
            if ((bar == 39 || bar == 55 || bar == 87) && j == 3)
                continue;
            note(kit, 39, b + j + .017 + (bar % 3) * .003, .25f,
                 float((j == 3 ? .91 : .84) * (breakdown ? .78 : 1.)));
            if ((section == 2 || returns) && phrase % 2 == 0)
                note(kit, 38, b + j + .001, .20f, j == 3 ? .57f : .51f);
        }
    if ((!breakdown || rel >= 5) && !(outro && rel >= 7))
    {
        for (int j = 0; j < 4; ++j)
        {
            if ((bar == 55 || bar == 39) && j >= 2)
                continue;
            const int accent = (j + bar) % 4;
            const bool openBeat = !entry && !breakdown && (j == 1 || (j == 3 && bar % 2 == 0));
            note(kit, openBeat ? 46 : 42, b + j + .504 + (accent == 1 ? .006 : 0.), .20f,
                 float((openBeat ? .75 : .65) + (accent == 0 ? .13 : -.035) * (breakdown ? .7 : 1.)));
            if ((returns || section == 2) && j % 2 == 0)
                note(kit, 44, b + j + .757 + late(bar, j * 4 + 3), .13f, .43f);
            if ((bar % 4 == 1 || bar % 4 == 2) && !breakdown && !entry && j == 2)
                note(kit, 42, b + 2.27 + late(bar, 9), .1f, .37f);
        }
        if ((bar % 2 == 0 || section == 5) && bar > 2 && !(outro && rel > 3))
        {
            note(kit, 43, b + .25 + late(bar, 1), .2, .48f);
            note(kit, 43, b + 1.75 + late(bar, 7), .14, .59f);
            if (!entry)
                note(kit, 43, b + 3.25 + late(bar, 13), .15, .45f);
        }
    }
    if (section == 2 || returns)
    {
        if (phrase == 1 || phrase == 5)
        {
            note(kit, 37, b + 1.785, .14, .46f);
            note(kit, 37, b + 3.29, .12, .64f);
        }
        if (phrase == 3)
        {
            note(kit, 41, b + 2.785, .22, .64f);
            note(kit, 45, b + 3.53, .16, .58f);
        }
        if (phrase == 7 && bar != 87)
            for (int q = 0; q < 4; ++q)
                note(kit, q == 3 ? 38 : 40, b + 3.50 + q * .11, .09, float(.38 + .10 * q));
        if (rel == 0 && section != 5)
            note(kit, 47, b, .67, .72f);
    }
    if (breakdown && rel == 15)
    {
        note(kit, 37, b + .1, .15, .48f);
        note(kit, 40, b + .75, .17, .55f);
        note(kit, 40, b + 1.5, .16, .67f);
        note(kit, 39, b + 2., .16, .73f);
    }
    if ((!entry || rel >= 4) && (!outro || rel < 4) && (!breakdown || rel == 0 || rel >= 13))
    {
        const bool simple = entry || outro || breakdown;
        // The last eighth ahead of a downbeat is left empty at the largest arrangement changes.
        if (simple)
        {
            note(bass, 38, b + .52, .54, .81f);
            if (bar != 55 && rel % 2 == 0)
                note(bass, 33, b + 2.77, .25, .65f);
        }
        else if (returns)
        {
            if (bar % 2 == 0)
                bassLine(bass, b, bar, backA, 0, 1.);
            else
                bassLine(bass, b, bar, backB, phrase == 7 ? -2 : 0, .96f);
        }
        else if (bar % 2 == 0)
            bassLine(bass, b, bar, grooveA, 0, 1.f);
        else
            bassLine(bass, b, bar, grooveB, phrase == 7 ? -2 : 0, .96f);
    }
    // The sampled mouth cuts form one short answer, with long spaces around it.
    if (section == 1 && (phrase == 3 || phrase == 7))
    {
        note(voice, 44, b + 2.77, .25, .70f);
        if (phrase == 7)
            note(voice, 37, b + 3.54, .28, .57f);
    }
    if (section == 2 || returns)
    {
        if (phrase % 4 == 0)
        {
            note(voice, 36, b + .79, .36, .90f);
            note(voice, 37, b + 1.54, .28, .72f);
        }
        if (phrase % 4 == 1)
        {
            note(voice, 38, b + 2.77, .33, .81f);
            if (returns)
                note(voice, 45, b + 3.54, .30, .63f);
        }
        if (phrase % 4 == 3)
        {
            note(voice, 44, b + .53, .38, .83f);
            if (phrase == 7)
                note(voice, 36, b + 2.79, .3, .69f);
        }
        if (returns && phrase == 6)
            note(voice, 46, b + 3.24, .52, .61f);
    }
    if (breakdown)
    {
        if (rel % 4 == 0)
            note(voice, 36, b + .12, .53, .83f);
        if (rel % 4 == 2)
            note(voice, 45, b + 2.51, .44, .66f);
        if (rel == 7 || rel == 15)
            note(voice, 50, b + 1.8, .86, .58f);
    }
    if (!entry && !outro)
    {
        const int st = phrase == 3 || phrase == 7 ? 5 : phrase == 2 || phrase == 6 ? 4 : 3;
        if (breakdown)
        {
            if (rel % 2 == 0)
                note(chords, 36 + st, b + .51, .62, .86f);
            if (rel % 4 == 3)
                note(chords, 39, b + 2.78, .49, .64f);
        }
        else
        {
            if (phrase % 4 == 0 || phrase % 4 == 2)
                note(chords, 36 + st, b + 1.75, .255, .84f);
            if (phrase % 4 == 1)
                note(chords, 36 + st, b + 3.50, .25, .72f);
            if (phrase % 4 == 3)
            {
                note(chords, 36 + st, b + .50, .26, .81f);
                if (returns)
                    note(chords, 47, b + 2.25, .15, .64f);
            }
        }
    }
}
} // namespace
Result makePocketDial(const File &directory, Session &destination)
{
    if (directory.exists() &&
        (!directory.isDirectory() || directory.getNumberOfChildFiles(File::findFilesAndDirectories) > 0))
        return Result::fail("Choose an empty folder for Pocket Dial.");
    Session s;
    s.name = "Pocket Dial";
    s.folder = directory;
    s.bpm = bpm;
    s.bars = 96;
    s.songEnd = 384;
    s.loopStart = 96;
    s.loopEnd = 128;
    s.exportTailSeconds = 2.2;
    s.measureMixdown = true;
    s.master = .95f;
    s.renderRate = 48000;
    s.renderBits = 24;
    if (auto r = createLayout(directory); r.failed())
        return r;
    auto raw = directory.getChildFile(sourceName);
    if (auto r = sourceTape(raw); r.failed())
        return r;
    PluginSlot slices;
    if (auto r = samplePatch(raw, slices); r.failed())
        return r;
    auto drumBus = makeTrack("group", "Floor", 0), musicBus = makeTrack("group", "Booth", 1),
         room = makeTrack("return", "Small hours", 2);
    drumBus.colour = Colour(0xff53c3b6);
    musicBus.colour = Colour(0xffae9fdf);
    room.colour = Colour(0xffbc94cf);
    room.gain = .61f;
    room.inserts = {
        patch("reverb", "Tight drum room", {{"decay", 1.19f}, {"predelay", 32}, {"air", .42f}, {"width", 108}})};
    room.postFx = {patch("eq", "", {{"bass", -13}, {"bassHz", 188}, {"air", -3.1f}, {"airHz", 5600}})};
    drumBus.inserts = {patch(
        "compressor", "", {{"threshold", -15.4f}, {"ratio", 2.2f}, {"attack", 24}, {"release", 112}, {"mix", 61}})};
    musicBus.postFx = {patch("eq", "", {{"mid", -.9f}, {"midHz", 480}, {"q", .85f}})};
    auto kick = midi("Floor kick", "meridian", patch("meridian", "Glass Arcade"), 0xffe39278, .81f);
    auto top = midi("Clap and shuffle", "meridian", patch("meridian", "Copper Steps"), 0xffe6b467, .80f);
    auto bass = midi("Pocket bass", "vector",
                     patch("vector", "Bass / Velvet Current", {{"oscAShape", 0},       {"oscALevel", 79},
                                                               {"oscAUnison", 1},      {"oscAWidth", 0},
                                                               {"oscBTune", -12},      {"oscBShape", 3},
                                                               {"oscBLevel", 68},      {"oscBUnison", 1},
                                                               {"oscBWidth", 0},       {"cutoff", 160},
                                                               {"resonance", 30},      {"envAmount", 24},
                                                               {"filterAttack", 3.3f}, {"filterDecay", 142},
                                                               {"filterSustain", 7},   {"filterRelease", 66},
                                                               {"ampAttack", 3.1f},    {"ampDecay", 205},
                                                               {"ampSustain", 61},     {"ampRelease", 42},
                                                               {"glideTime", 36},      {"voiceMode", 2},
                                                               {"lfoPitch", 0},        {"lfoFilter", 0},
                                                               {"delayMix", 0},        {"oscillatorBandwidth", 1},
                                                               {"output", -1.0f}}),
                     0xff78ba9a, 1.93f);
    auto vox = midi("Handset cuts", "meridian", slices, 0xffaa98d7, .84f);
    auto keys = midi("Felt stabs", "meridian", slices, 0xff7ea9c7, .91f);
    // Each strip owns its instrument instance and automation address, even when it starts with the same sampled
    // sound.
    keys.instrumentPlugin.instanceId = Uuid().toString();
    kick.outputId = top.outputId = drumBus.id;
    vox.outputId = keys.outputId = musicBus.id;
    bass.inserts = {patch("compressor", "",
                          {{"threshold", -21}, {"ratio", 2.8f}, {"attack", 3.5f}, {"release", 99}, {"mix", 59}})};
    bass.inserts[0].sidechainTrackId = kick.id;
    top.sends = {{room.id, .093f, false, true, {}}};
    keys.sends = {{room.id,
                   .13f,
                   false,
                   true,
                   {{0, .07f}, {150, .13f}, {160, .34f}, {216, .29f}, {224, .11f}, {354, .13f}, {384, .22f}}}};
    vox.sends = {{room.id,
                  .1f,
                  false,
                  true,
                  {{0, .075f},
                   {92, .075f},
                   {95.1, .51f},
                   {96, .08f},
                   {155.5, .08f},
                   {159.3, .68f},
                   {160, .36f},
                   {216, .31f},
                   {224, .08f},
                   {283, .08f},
                   {287.6, .51f},
                   {288, .09f},
                   {351, .09f},
                   {352, .41f},
                   {384, .16f}}}};
    if (!factorySound::lane(bass, bass.instrumentPlugin, "cutoff",
                            {{0, 107},
                             {32, 152},
                             {95, 198},
                             {96, 315},
                             {151, 278},
                             {159, 144},
                             {160, 87},
                             {209, 103},
                             {223, 166},
                             {224, 354},
                             {285, 305},
                             {288, 194},
                             {345, 245},
                             {352, 138},
                             {384, 90}}))
        return Result::fail("Could not bind the Pocket Dial bass filter.");
    for (int section = 0; section < 7; ++section)
    {
        SongSection marker;
        marker.beat = starts[section] * 4.;
        marker.name = sectionNames[section];
        marker.colour = Colour::fromHSV(.07f + .11f * section, .44f, .89f, 1.f);
        s.sections.push_back(marker);
        std::array<Clip, 5> parts;
        for (auto &x : parts)
        {
            x.name = sectionNames[section];
            x.beat = marker.beat;
            x.length = (starts[section + 1] - starts[section]) * 4.;
        }
        for (int bar = starts[section]; bar < starts[section + 1]; ++bar)
            pattern(parts, section, bar);
        const std::array<Track *, 5> tracks{&kick, &top, &bass, &vox, &keys};
        for (size_t i = 0; i < tracks.size(); ++i)
            if (!parts[i].notes.empty())
                tracks[i]->clips.push_back(std::move(parts[i]));
    }
    PluginSlot roomSamples;
    if (auto r = roomKit(directory, roomSamples); r.failed())
        return r;
    auto hands = midi("Room hands", "meridian", roomSamples, 0xffd29292, .64f);
    hands.outputId = drumBus.id;
    hands.sends = {{room.id, .082f, false, true, {}}};
    auto haze = midi("Wall reflections", "pad",
                     patch("pad", "Pad / Winter Window",
                           {{"tone", 730},
                            {"blend", 14},
                            {"detune", 4.3f},
                            {"attack", 380},
                            {"release", 1580},
                            {"level", -15.2f}}),
                     0xffaab19c, .58f);
    haze.outputId = musicBus.id;
    haze.sends = {{room.id, .19f, false, true, {}}};
    haze.inserts = {patch("eq", "", {{"bass", -13}, {"bassHz", 190}, {"mid", -.6f}, {"midHz", 820}})};
    for (int section = 0; section < 7; ++section)
    {
        Clip touch;
        touch.name = sectionNames[section];
        touch.beat = 4. * starts[section];
        touch.length = 4. * (starts[section + 1] - starts[section]);
        for (int bar = starts[section]; bar < starts[section + 1]; ++bar)
        {
            const int rel = bar - starts[section];
            const double b = 4. * rel;
            const bool returning = bar >= 56 && bar < 88;
            if ((bar >= 5 && bar < 40) || (bar >= 48 && bar < 55) || (bar >= 56 && bar < 92))
            {
                // Alternate two captured palms, with a small physical flam against the electronic clap.
                note(touch, 36, b + 1.034 + (bar % 4 == 2 ? .008 : 0.), .22f, bar % 2 ? .71f : .79f);
                if (bar != 39 && bar != 87)
                    note(touch, 36, b + 3.025 - (bar % 3) * .003, .23f, returning ? .88f : .78f);
            }
            if ((bar >= 12 && bar < 40) || (bar >= 46 && bar < 55) || (bar >= 56 && bar < 94))
            {
                for (int j = 0; j < 4; ++j)
                {
                    if (!returning && (j + bar) % 3 == 0)
                        continue;
                    note(touch, 37, b + j + .27 + late(bar, j * 4 + 1), .12f, .43f + .055f * ((j + bar) % 4));
                    if (returning && j % 2 == 0)
                        note(touch, 37, b + j + .77 + late(bar, j * 4 + 3), .14f, .61f);
                }
            }
            if (returning && bar % 2 == 1)
            {
                note(touch, 38, b + 1.51, .22, .78f);
                note(touch, 38, b + 3.52, .22, .64f);
            }
            if (bar == 38 || bar == 54 || bar == 86)
                note(touch, 39, b + .17, 7.5, bar == 54 ? .9f : .68f);
        }
        if (!touch.notes.empty())
            hands.clips.push_back(std::move(touch));
    }
    Clip light;
    light.name = "The room opens";
    light.beat = 40 * 4.;
    light.length = 16 * 4.;
    constexpr int harmonic[][4]{{53, 57, 60, 64}, {52, 57, 60, 65}, {53, 57, 58, 62}, {52, 55, 57, 62}};
    for (int i = 0; i < 4; ++i)
        for (int j = 0; j < 4; ++j)
            note(light, harmonic[i][j], i * 16. + .12 + .06 * j, i == 3 ? 11.4 : 14.7, .48f + .035f * j);
    haze.clips.push_back(std::move(light));
    if (!factorySound::lane(haze, haze.instrumentPlugin, "tone",
                            {{160, 440}, {176, 1050}, {198, 770}, {210, 1450}, {222, 510}}))
        return Result::fail("Could not recall the breakdown filter.");
    auto body =
        midi("Booth stabs", "vector",
             patch("vector", "Poly / Prism Drift",
                   {{"oscAShape", 0},      {"oscAUnison", 2},     {"oscADetune", 5},    {"oscAWidth", 49},
                    {"oscALevel", 80},     {"oscBShape", 2},      {"oscBTune", 0},      {"oscBLevel", 41},
                    {"oscBUnison", 1},     {"oscBWidth", 0},      {"filterMode", 0},    {"cutoff", 610},
                    {"resonance", 23},     {"envAmount", 12},     {"filterAttack", 11}, {"filterDecay", 170},
                    {"filterSustain", 10}, {"ampAttack", 8},      {"ampDecay", 180},    {"ampSustain", 51},
                    {"ampRelease", 101},   {"lfoPitch", 0},       {"lfoFilter", .32f},  {"lfoRate", .37f},
                    {"delayTime", 357},    {"delayFeedback", 26}, {"delayMix", 12},     {"oscillatorBandwidth", 1},
                    {"output", -2.5f}}),
             0xff8eabc5, 1.13f);
    body.outputId = musicBus.id;
    body.sends = {{room.id, .21f, false, true, {}}};
    body.inserts = {patch("eq", "", {{"bass", -12}, {"bassHz", 190}, {"air", -2}, {"airHz", 4600}})};
    constexpr int stabs[][3]{{53, 57, 60}, {52, 57, 65}, {53, 58, 62}, {52, 55, 62}};
    for (int section : {1, 2, 4, 5})
    {
        Clip line;
        line.name = sectionNames[section];
        line.beat = 4. * starts[section];
        line.length = 4. * (starts[section + 1] - starts[section]);
        for (int j = 0; j < starts[section + 1] - starts[section]; ++j)
        {
            int shape = j % 4;
            double at = 4. * j + ((shape % 2 == 0) ? 1.75 : shape == 1 ? 3.50 : .50);
            if (section == 1 && (j < 4 || j % 2))
                continue;
            for (int k = 0; k < 3; ++k)
                note(line, stabs[shape][k], at + .001 * k, shape == 3 ? .36 : .29, .72f + .045f * k);
            if (section >= 4 && j % 8 == 7)
                for (int k = 0; k < 3; ++k)
                    note(line, stabs[3][k], 4. * j + 2.75 + .001 * k, .18f, .63f + .03f * k);
        }
        body.clips.push_back(std::move(line));
    }
    if (!factorySound::lane(body, body.instrumentPlugin, "cutoff",
                            {{0, 540},
                             {32, 430},
                             {95, 620},
                             {96, 950},
                             {147, 1120},
                             {160, 480},
                             {216, 460},
                             {224, 1250},
                             {270, 870},
                             {288, 1030},
                             {351, 740},
                             {384, 410}}))
        return Result::fail("Could not recall the chord timbre.");
    SectionOrder radio;
    radio.name = "Short call";
    for (auto i : {0, 2, 3, 4, 6})
        radio.sections.push_back(s.sections[i].id);
    s.sectionOrders = {radio};
    s.tracks = {std::move(bass),    std::move(kick),     std::move(top),  std::move(vox),
                std::move(keys),    std::move(hands),    std::move(haze), std::move(body),
                std::move(drumBus), std::move(musicBus), std::move(room)};
    s.masterPostFx = {
        patch("limiter", "", {{"ceiling", -1.1f}, {"drive", 7.6f}, {"release", 105}, {"truePeak", 1}})};
    for (const auto &t : s.tracks)
    {
        if (t.type == "midi" && t.instrumentPlugin.state.isEmpty())
            return Result::fail("Could not initialize " + t.name + ".");
        for (const auto *chain : {&t.inserts, &t.postFx})
            for (const auto &fx : *chain)
                if (fx.state.isEmpty())
                    return Result::fail("Could not initialize " + t.name + " effects.");
    }
    if (s.masterPostFx[0].state.isEmpty())
        return Result::fail("Could not initialize Pocket Dial mastering.");
    for (int i = 0; i < 8; ++i)
        if (auto r = exportMidi(s, i, directory.getChildFile("Sources/MIDI/" + s.tracks[size_t(i)].name + ".mid"));
            r.failed())
            return r;
    const std::vector<productionNotes::Lesson> chapters{
        {"Where the clap lands",
         "The kick fixes the quarter note. The electronic clap arrives just behind beats two and four; the "
         "recorded palms enter later still. Solo the two drum strips and try moving one clap a few milliseconds "
         "earlier.",
         5,
         8,
         {"Floor kick", "Clap and shuffle", "Room hands"},
         "Clap and shuffle",
         -1,
         {}},
        {"The pocket answers",
         "The D bass plays between kick attacks, with shorter A and F pickups before returning home. Open the bass "
         "cutoff a little and listen for the second harmonic as well as the sub.",
         9,
         16,
         {"Floor kick", "Pocket bass"},
         "Pocket bass",
         -1,
         "cutoff"},
        {"Three pieces of one hook",
         "The breath cuts and damped tines come from different cells of the same original tape. The filtered saw "
         "chords give the short keys some body. Mute the saw layer for a pass, then restore it at the same fader "
         "setting.",
         25,
         32,
         {"Handset cuts", "Felt stabs", "Booth stabs"},
         "Booth stabs",
         -1,
         "cutoff"},
        {"An empty dance floor",
         "The bass and close kit drop out while a low sustained chord opens into the room. Follow the pad cutoff "
         "over these bars and try shortening its release to reveal the space between voices.",
         41,
         48,
         {"Wall reflections", "Handset cuts", "Felt stabs", "Small hours"},
         "Wall reflections",
         -1,
         "tone"},
        {"The raised answer",
         "The returning bass now reaches an octave up for a quick pickup. The real tambourine and claps sit behind "
         "it. Lower the sidechain mix a little to hear the difference between the played rests and the "
         "compressor's recovery.",
         57,
         64,
         {"Pocket bass", "Floor kick", "Room hands", "Clap and shuffle"},
         "Pocket bass",
         0,
         "mix"},
        {"Take the heat out",
         "The last section hands the groove back to the drums. The bass drops away before the last kick. Compare "
         "the last four bars with the first four, then try a slower bass-filter close into the exit.",
         89,
         96,
         {"Pocket bass", "Floor kick", "Clap and shuffle", "Room hands"},
         "Pocket bass",
         -1,
         "cutoff"}};
    if (auto r = productionNotes::publish(s,
                                          "A swung D-minor club groove built from a rounded mono bass, clipped "
                                          "chord stabs, cut-up breath and alternating room percussion.",
                                          chapters);
        r.failed())
        return r;
    if (auto r = saveSession(s); r.failed())
        return r;
    destination = std::move(s);
    return Result::ok();
}
} // namespace studio
