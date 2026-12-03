#include "DubstepDrums.h"
#include "PublishFile.h"
#include <array>
#include <cmath>
#include <juce_audio_formats/juce_audio_formats.h>
#include <vector>

namespace studio
{
namespace
{
using namespace juce;
constexpr int rate = 48000;
constexpr double tempo = 145., quarter = 60. / tempo, tau = MathConstants<double>::twoPi, finish = 72 * 4.;
const String directory = "Sources/Audio/Umbra Circuit Drums/";
enum Voice
{
    kick,
    softKick,
    snare,
    clap,
    ghost,
    hat,
    openHat,
    shaker,
    metal,
    lowTom,
    highTom,
    crash,
    rise,
    inhale,
    voices
};
struct Description
{
    const char *name;
    double seconds;
};
const std::array<Description, voices> kit{{{"Anchor kick", .29},
                                           {"Shadow kick", .20},
                                           {"Arc snare", .44},
                                           {"Relay clap", .29},
                                           {"Ghost rim", .13},
                                           {"Closed alloy", .092},
                                           {"Open alloy", .32},
                                           {"Sand shaker", .16},
                                           {"Rail strike", .24},
                                           {"Floor tom F", .38},
                                           {"Rack tom C", .30},
                                           {"Fracture impact", 2.18},
                                           {"Voltage rise", 16 * quarter},
                                           {"Reverse room", 2 * quarter}}};
enum Lane
{
    kickLane,
    snareLane,
    hatsLane,
    percLane,
    fxLane
};
using Lanes = std::array<Track, 5>;
double attack(double t, double length) { return std::min(1., t / length); }
double decay(double t, double length) { return std::exp(-t / length); }
double sine(double cycles) { return std::sin(tau * cycles); }
double pitchFall(double t, double root, double extra, double time)
{
    return sine(root * t + extra * time * (-std::expm1(-t / time)));
}
struct Air
{
    uint32_t state;
    double low = 0, mid = 0, high = 0;
    explicit Air(uint32_t seed) : state(seed) {}
    void step()
    {
        state ^= state << 13;
        state ^= state >> 17;
        state ^= state << 5;
        const double x = double(state) / 2147483648. - 1.;
        low += .104 * (x - low);
        mid += .37 * (x - mid);
        high += .725 * (x - high);
    }
    double band() const { return mid - low; }
    double fizz() const { return high - mid; }
};
double metalTone(double t)
{
    return .34 * sine(4123. * t + 1.81 * sine(1731. * t)) + .25 * sine(6233. * t + .97 * sine(2089. * t)) +
           .17 * sine(7823. * t) + .11 * sine(9281. * t);
}
double burst(double t, double at, double length)
{
    return t < at ? 0. : attack(t - at, .00075) * decay(t - at, length);
}
AudioBuffer<float> synthesize(Voice voice)
{
    const auto duration = kit[size_t(voice)].seconds;
    const int n = roundToInt(duration * rate);
    AudioBuffer<float> out(2, n);
    Air centre(0x73b2a19u + unsigned(voice) * 71491u), left(0x193bd31u + unsigned(voice) * 137u),
        right(0x7b119bfu + unsigned(voice) * 127u);
    double sweepLow[2]{};
    for (int i = 0; i < n; ++i)
    {
        centre.step();
        left.step();
        right.step();
        const double t = double(i) / rate, u = t / duration;
        double m = 0., s = 0.;
        switch (voice)
        {
        case kick:
        case softKick:
        {
            const bool hard = voice == kick;
            // Integral of two falling frequency components. The settled tail lands on F1.
            const double cyc =
                43.6535 * t + (hard ? 4.56 : 2.79) * (-std::expm1(-t / .027)) + .50 * (-std::expm1(-t / .0029));
            const double body = sine(cyc) * decay(t, hard ? .073 : .058);
            m = attack(t, .0007) *
                std::tanh((hard ? 1.59 : 1.18) * body + .14 * sine(2. * cyc + .08) * decay(t, .031) +
                          (.25 * centre.fizz() + .12 * sine(1370. * t)) * decay(t, .0048));
            break;
        }
        case snare:
        case clap:
        case ghost:
        {
            const bool hit = voice == snare, tap = voice == ghost;
            const double skin = (hit   ? .88
                                 : tap ? .62
                                       : .17) *
                                pitchFall(t, tap ? 341. : 197., hit ? 123. : 72., .011) *
                                decay(t, tap ? .022 : .070);
            const double wire = .67 * burst(t, 0, .031) + .46 * burst(t, .007, .016) + .64 * burst(t, .017, .026) +
                                .86 * burst(t, .026, hit ? .080 : .059);
            const double noise = (.76 * centre.band() + 1.10 * centre.fizz()) * wire * (tap ? .55 : 1.45);
            m = skin + noise + .19 * sine((tap ? 879. : 419.) * t) * decay(t, .024);
            s = (left.fizz() - right.fizz() + .57 * (left.band() - right.band())) * wire *
                (tap   ? .08
                 : hit ? .26
                       : .48);
            break;
        }
        case hat:
        case openHat:
        case shaker:
        {
            const bool open = voice == openHat, shake = voice == shaker;
            const double env = attack(t, shake ? .018 : .00065) * decay(t, shake ? .041 : open ? .092 : .019);
            m = env * (.86 * centre.fizz() + .25 * centre.band() + (.4 * (shake ? .11 : 1.)) * metalTone(t));
            s = env * (left.fizz() - right.fizz()) * (shake ? .70 : .32);
            break;
        }
        case metal:
        {
            const double col = .6 * sine(1046.5 * t + 2.7 * decay(t, .028) * sine(713 * t)) +
                               .30 * sine(2519.6 * t) + .15 * sine(3487.1 * t);
            m = attack(t, .0013) * decay(t, .042) * (col + .67 * centre.fizz());
            s = .12 * sine(2511.7 * t) * decay(t, .093);
            break;
        }
        case lowTom:
        case highTom:
        {
            const double hz = voice == lowTom ? 87.307 : 130.813;
            m = attack(t, .0016) *
                (pitchFall(t, hz, .55 * hz, .027) * decay(t, .101) + .24 * sine(hz * 2.47 * t) * decay(t, .045) +
                 .35 * centre.band() * decay(t, .019));
            s = .08 * sine(hz * 1.981 * t) * decay(t, .065);
            break;
        }
        case crash:
        {
            const double initial = attack(t, .0014), tail = decay(t, .39);
            m = initial * tail * (.73 * centre.fizz() + .48 * centre.band() + .18 * metalTone(t)) +
                .12 * pitchFall(t, 87.307, 81., .032) * decay(t, .14);
            s = initial * decay(t, .49) * (.46 * (left.band() - right.band()) + .49 * (left.fizz() - right.fizz()));
            break;
        }
        case rise:
        case inhale:
        {
            const bool longRise = voice == rise;
            // A band-pass opens as the snare build intensifies; F and C partials stay behind the noise.
            const double sweep = std::pow(u, longRise ? 2.1 : 1.6), cut = 210. + sweep * (longRise ? 9700. : 6900.);
            const double coefficient = -std::expm1(-tau * cut / rate);
            const double noise[]{centre.band() + .9 * centre.fizz(),
                                 left.band() - right.band() + left.fizz() - right.fizz()};
            for (int ch = 0; ch < 2; ++ch)
                sweepLow[ch] += coefficient * (noise[ch] - sweepLow[ch]);
            const double amp = sweep * (.91 + .09 * sine((longRise ? 16. : 2.) * (2. * u + 2. * u * u)));
            m = amp * (1.37 * sweepLow[0] + .082 * sine(349.228 * t) + .037 * sine(523.251 * t));
            s = amp * .50 * sweepLow[1];
            break;
        }
        default:
            break;
        }
        const double ends =
            attack(t, .00035) * std::min(1., double(n - i - 1) / (rate * (voice == rise ? .045 : .009)));
        out.setSample(0, i, float(ends * (m + s)));
        out.setSample(1, i, float(ends * (m - s)));
    }
    const float max = out.getMagnitude(0, n);
    if (max > 0)
        out.applyGain(.89f / max);
    return out;
}
bool writeKit(const File &folder)
{
    WavAudioFormat wav;
    for (int i = 0; i < voices; ++i)
    {
        const auto f = folder.getChildFile(String(kit[size_t(i)].name) + ".wav");
        std::unique_ptr<OutputStream> stream = f.createOutputStream();
        if (!stream)
            return false;
        auto w = wav.createWriterFor(
            stream, AudioFormatWriterOptions().withNumChannels(2).withSampleRate(rate).withBitsPerSample(24));
        const auto audio = synthesize(Voice(i));
        if (!w || !w->writeFromAudioSampleBuffer(audio, 0, audio.getNumSamples()) || !w->flush())
            return false;
    }
    return true;
}
void hit(Lanes &lanes, Lane lane, Voice v, double beat, double db = 0, double gate = 1.e6)
{
    if (beat < 0 || beat >= finish)
        return;
    const auto &sample = kit[size_t(v)];
    Clip c;
    c.name = sample.name;
    c.file = directory + c.name + ".wav";
    c.beat = beat;
    c.length = std::min({sample.seconds / quarter, gate, finish - beat});
    if (c.length <= 0.)
        return;
    c.gain.trimDb = float(db);
    if (c.length * quarter < sample.seconds - .001)
    {
        const double end = c.length * quarter;
        c.gain.fadeOut = {std::max(0., end - .007), end, FadeLaw::smooth, false, {}};
    }
    lanes[size_t(lane)].clips.push_back(std::move(c));
}
void top(Lanes &l, int bar, bool second, bool lean = false)
{
    const double start = 4. * bar;
    for (int n = 0; n < 8; ++n)
    {
        if (lean && n % 2 == 0)
            continue;
        if ((bar % 8 == 7 && n >= 6) || (second && bar % 8 == 2 && n == 3))
            continue;
        const bool opens = (n == 3 && bar % 2 == 0) || (n == 7 && bar % 4 == 1);
        const double slip = n % 2 ? .009 : 0.;
        const double trim = n % 2 == 0 ? -4.5 : opens ? -2.2 : -1.4;
        hit(l, hatsLane, opens ? openHat : hat, start + n * .5 + slip, trim + (bar % 3) * .42, opens ? .40 : 1.);
    }
    if (bar % 4 == 0)
        hit(l, hatsLane, hat, start + 3.755, -9.2);
    if (second && bar % 4 == 1)
    {
        hit(l, hatsLane, hat, start + 1.75, -6.7);
        hit(l, percLane, shaker, start + 2.76, -4);
    }
    if (bar % 8 == 5)
        for (int j = 0; j < 3; ++j)
            hit(l, hatsLane, hat, start + 3.5 + j / 6., -10. + j * 1.8, .15);
}
void fill(Lanes &l, int bar, bool strong)
{
    const double b = 4. * bar;
    hit(l, snareLane, ghost, b + 2.76, -6.);
    hit(l, percLane, highTom, b + 3.02, strong ? -1.3 : -3.9);
    hit(l, percLane, lowTom, b + 3.51, strong ? -.9 : -4.5);
    if (strong)
    {
        hit(l, snareLane, ghost, b + 3.27, -6.8);
        hit(l, snareLane, clap, b + 3.76, -3.2, .20);
    }
}
void drop(Lanes &l, int bar, bool second)
{
    const int phrase = (bar - (second ? 48 : 16)) % 16;
    const double b = 4. * bar;
    hit(l, kickLane, kick, b, second ? .25 : 0);
    switch (phrase % 4)
    {
    case 0:
        if (second)
            hit(l, kickLane, kick, b + .75, -2.2);
        else
            hit(l, kickLane, kick, b + 1.5, -1.);
        hit(l, kickLane, kick, b + (second ? 2.75 : 3.25), -1.6);
        break;
    case 1:
        hit(l, kickLane, kick, b + 1.5, -1.4);
        hit(l, kickLane, kick, b + 3., -.9);
        break;
    case 2:
        hit(l, kickLane, kick, b + 1.25, -2.2);
        hit(l, kickLane, kick, b + (second ? 2.75 : 3.5), -1.2);
        break;
    default:
        hit(l, kickLane, kick, b + 1.5, -1.0);
        break;
    }
    hit(l, snareLane, snare, b + 2., phrase % 4 == 3 ? .32 : 0.);
    if (second && phrase % 4 == 2)
        hit(l, snareLane, clap, b + 2.017, -7.9);
    if (phrase % 4 == 1)
        hit(l, snareLane, ghost, b + 1.756, -11.);
    if (phrase % 8 == 2)
        hit(l, snareLane, ghost, b + 3.258, -10.);
    top(l, bar, second, phrase == 8 || phrase == 9);
    if (phrase % 4 == 0)
        hit(l, percLane, metal, b + 2.755, second ? -2.9 : -4.);
    if (phrase % 4 == 1)
        hit(l, percLane, shaker, b + .77, -5.7);
    if (phrase % 4 == 2 && second)
        hit(l, percLane, highTom, b + 3.76, -3.8);
    if (phrase % 4 == 3)
        fill(l, bar, phrase % 8 == 7);
    if (phrase == 0 || phrase == 8)
        hit(l, fxLane, crash, b, phrase == 0 ? 0. : -4.);
    if (phrase == 6 || phrase == 14)
        hit(l, fxLane, inhale, b + 2., -5.2);
}
void build(Lanes &l, int bar, bool second)
{
    const int i = bar - (second ? 40 : 8);
    const double b = 4. * bar;
    if (i < 7)
    {
        hit(l, kickLane, i < 2 ? softKick : kick, b, -2.5 + i * .27);
        if (i % 2 == 0)
            hit(l, kickLane, softKick, b + 1.5, -3.);
        if (second && i >= 3)
            hit(l, kickLane, kick, b + 3., -2.5);
        for (int k = 0; k < 8; ++k)
        {
            if (i < 3 && k % 2 == 0)
                continue;
            hit(l, hatsLane, k % 4 == 3 ? shaker : hat, b + .5 * k + (k % 2 ? .012 : 0.),
                -8. + i * .55 + (k % 2) * 1.2);
        }
        const double spacing = i < 3 ? 2. : i < 5 ? 1. : .5;
        for (double k = 0; k < 4.; k += spacing)
        {
            const bool main = k == 2.;
            hit(l, snareLane,
                main    ? snare
                : i < 5 ? ghost
                        : clap,
                b + k, main ? -4. + i * .3 : -12. + .8 * i + (std::floor(k) == k ? 0. : 1.1), spacing * .93);
        }
        if (i >= 5)
            for (int j = 0; j < 3; ++j)
                hit(l, percLane, metal, b + 3. + j / 3., -9. + j * .9, .3);
    }
    else
    {
        hit(l, kickLane, kick, b, -1.1);
        for (int j = 0; j < 11; ++j)
        {
            const double onset = second ? j * .25 : j < 4 ? j * .5 : 2. + (j - 4) * .125;
            hit(l, snareLane, j % 4 == 0 ? snare : clap, b + onset, -8. + j * .63,
                second  ? .205
                : j < 4 ? .40
                        : .115);
        }
        hit(l, snareLane, ghost, b + 2.89, -4.2, .18);
    }
    // End the build before the downbeat. The following kick and bass arrive in open space.
    if (i == 4)
        hit(l, fxLane, rise, b, second ? -.7 : -2.0, 15.1);
}
void sketch(Lanes &l)
{
    for (int bar = 0; bar < 72; ++bar)
    {
        const double b = 4. * bar;
        if ((bar >= 16 && bar < 32) || (bar >= 48 && bar < 64))
        {
            drop(l, bar, bar >= 48);
            continue;
        }
        if ((bar >= 8 && bar < 16) || (bar >= 40 && bar < 48))
        {
            build(l, bar, bar >= 40);
            continue;
        }
        if (bar < 8)
        {
            if (bar == 0)
                hit(l, fxLane, crash, b, -9.5);
            if (bar >= 2)
                hit(l, kickLane, softKick, b, bar < 4 ? -6. : -3.);
            if (bar >= 4 && bar % 2 == 1)
                hit(l, kickLane, kick, b + 3.25, -4.);
            if (bar >= 2)
                hit(l, snareLane, bar < 4 ? ghost : clap, b + 2. + (bar < 4 ? .023 : .005), bar < 4 ? -8. : -5.);
            for (int j = 0; j < 4; ++j)
                if (bar >= 4 || j % 2 == 1)
                    hit(l, hatsLane, bar % 2 ? hat : shaker, b + j + .51, -11. + bar * .6);
            if (bar == 6)
                hit(l, fxLane, inhale, b + 2, -7.);
            if (bar == 7)
                fill(l, bar, false);
        }
        else if (bar < 40)
        {
            const int i = bar - 32;
            if (i == 0)
                hit(l, fxLane, crash, b, -5.);
            if (i == 1 || i == 3 || i >= 5)
                hit(l, snareLane, ghost, b + 2.024, -6.5);
            if (i % 2 == 0)
                hit(l, percLane, metal, b + 1.52, -8.5);
            if (i >= 4)
            {
                hit(l, kickLane, softKick, b, -4.1);
                hit(l, hatsLane, shaker, b + .52, -7.);
                hit(l, hatsLane, hat, b + 2.515, -9.);
            }
            if (i == 7)
            {
                hit(l, percLane, lowTom, b + 3., -6.);
                hit(l, fxLane, inhale, b + 2., -7.);
            }
        }
        else
        {
            const int i = bar - 64;
            if (i == 0)
                hit(l, fxLane, crash, b, -4.);
            if (i <= 6)
                hit(l, kickLane, i < 4 ? kick : softKick, b, -1. - .6 * i);
            if (i < 3)
                hit(l, kickLane, softKick, b + 1.5, -3.9);
            if (i < 6)
                hit(l, snareLane, i < 4 ? snare : ghost, b + 2., -2. - .75 * i);
            if (i < 4)
                top(l, bar, false, true);
            else if (i < 7)
                hit(l, hatsLane, shaker, b + 2.51, -9. - i * .4);
            if (i == 3)
                hit(l, percLane, lowTom, b + 3.5, -4.);
            if (i == 7)
            {
                hit(l, percLane, metal, b, -7.);
                hit(l, fxLane, crash, b, -11.);
            }
        }
    }
}
} // namespace
bool addDubstepDrums(Session &session)
{
    const auto final = session.folder.getChildFile(directory.dropLastCharacters(1));
    if (final.exists() || final.getParentDirectory().createDirectory().failed())
        return false;
    auto staging = final.getSiblingFile(".umbra-drums-" + juce::Uuid().toString());
    if (staging.createDirectory().failed())
        return false;
    juce::ScopeGuard cleanup{[&]
                             {
                                 if (staging.exists())
                                     staging.deleteRecursively();
                             }};
    Lanes lanes;
    const char *names[]{"Kick", "Snare", "Hats", "Percussion", "Transitions"};
    const float db[]{-4.5f, -6.7f, -15.3f, -13.6f, -16.3f};
    for (size_t i = 0; i < lanes.size(); ++i)
    {
        lanes[i] = makeTrack("audio", names[i], int(session.tracks.size() + i));
        lanes[i].gain = juce::Decibels::decibelsToGain(db[i]);
    }
    sketch(lanes);
    for (auto &l : lanes)
        std::stable_sort(l.clips.begin(), l.clips.end(),
                         [](const auto &a, const auto &b) { return a.beat < b.beat; });
    session.tracks.reserve(session.tracks.size() + lanes.size());
    if (!writeKit(staging) || !publishNewFile(staging, final))
        return false;
    for (auto &t : lanes)
        session.tracks.push_back(std::move(t));
    return true;
}
} // namespace studio
