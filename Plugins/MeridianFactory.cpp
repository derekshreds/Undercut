// Original, versioned factory recordings. Generated once on the control thread and shared by every kit instance.
#include "Meridian.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

namespace studio::meridian
{
namespace
{
constexpr double rate = 48000., tau = 6.2831853071795864769;
enum Sound
{
    kick,
    rim,
    snare,
    clap,
    ghost,
    tomLow,
    closed,
    shaker,
    foot,
    tomHigh,
    open,
    crash,
    note1,
    note2,
    note3,
    note4
};
constexpr const char *kitNames[]{"Umbra Circuit", "Glass Arcade", "Copper Steps"};
constexpr const char *labels[3][16]{
    {"Anchor kick", "Ghost rim", "Arc snare", "Relay clap", "Split wire", "Floor tom F", "Closed alloy",
     "Sand shaker", "Alloy pedal", "Rack tom C", "Open alloy", "Fracture crash", "Rail bell", "Vowel chip",
     "Low laser", "Cold impact"},
    {"Rubber kick", "Block edge", "Salt snare", "Arcade clap", "Brush ghost", "Blue floor", "Shut foil", "Cabasa",
     "Foil pedal", "Quartz tom", "Open foil", "Shimmer splash", "Glass D", "Glass F", "Glass A", "Glass C"},
    {"Foot drum", "Oak rim", "Brush skin", "Hand clap", "Soft drag", "Clay drum", "Closed brass", "Seed pod",
     "Brass pedal", "Small clay", "Open brass", "Chain ride", "Copper D", "Copper F", "Copper G", "Copper A"}};
constexpr double lengths[]{.34, .13, .42, .29, .16, .43, .10, .21, .15, .34, .35, 1.12, .72, .64, .62, .79};
constexpr float gains[]{-.7f,  -5.8f, -2.1f, -4.5f, -6.5f, -4.3f, -8.2f, -8.8f,
                        -8.4f, -4.7f, -7.1f, -8.1f, -4.7f, -4.7f, -5.3f, -5.3f};
constexpr float pans[]{0,    -.14f, 0,    .03f,  .13f,  -.13f, -.13f, .23f,
                       .16f, .17f,  .16f, -.12f, -.10f, .14f,  -.07f, .12f};
double env(double t, double fall) { return std::exp(-t / fall); }
double strike(double t, double when, double fall)
{
    const double u = t - when;
    return u < 0 ? 0. : std::min(1., u / .00075) * env(u, fall);
}
struct Noise
{
    uint32_t seed;
    double low = 0, middle = 0, top = 0;
    void advance()
    {
        seed ^= seed << 13;
        seed ^= seed >> 17;
        seed ^= seed << 5;
        double n = double(seed) / 2147483648. - 1.;
        low += .09 * (n - low);
        middle += .38 * (n - middle);
        top += .84 * (n - top);
    }
    double band() const { return middle - low; }
    double air() const { return top - middle; }
};
struct Partial
{
    double x = 0, y = 0, c = 1, s = 0;
    void start(double hz, double seconds, double amplitude, double phase = 0.)
    {
        const double decay = std::exp(-1. / (rate * seconds)), angle = tau * hz / rate;
        c = decay * std::cos(angle);
        s = decay * std::sin(angle);
        x = amplitude * std::cos(phase);
        y = amplitude * std::sin(phase);
    }
    double tick()
    {
        const double value = y;
        const double nx = x * c - y * s;
        y = x * s + y * c;
        x = nx;
        return value;
    }
};
struct Modes
{
    std::array<Partial, 5> p;
    void start(double root, const std::array<double, 5> &ratios, const std::array<double, 5> &times,
               double timeScale, double brightness, double phase)
    {
        constexpr double amplitudes[]{1., .49, .315, .205, .123};
        for (size_t i = 0; i < p.size(); ++i)
        {
            const double hz = root * ratios[i];
            p[i].start(hz, times[i] * timeScale,
                       hz < .44 * rate ? amplitudes[i] * std::pow(brightness, double(i)) : 0., phase * double(i));
        }
    }
    double tick()
    {
        double y = 0;
        for (auto &a : p)
            y += a.tick();
        return y;
    }
};
std::shared_ptr<const Sample> record(int kit, int sound, int hard, int alternate)
{
    auto sample = std::make_shared<Sample>();
    sample->name =
        juce::String(labels[kit][sound]) + (hard ? " / struck " : " / brushed ") + (alternate ? "B" : "A");
    sample->sampleRate = rate;
    const bool stereo =
        sound == snare || sound == clap || sound == shaker || sound == open || sound == crash || sound >= note1;
    const double velocity = hard ? 1. : .55;
    const double variant = alternate ? 1.021 : .987, life = (kit == 2   ? 1.16
                                                             : kit == 1 ? .85
                                                                        : 1.) *
                                                            (hard ? 1. : .88) * (alternate ? 1.05 : .98);
    const int frames = int(std::ceil(lengths[sound] * life * rate)), channels = stereo ? 2 : 1;
    sample->pcm.setSize(channels, frames);
    auto *l = sample->pcm.getWritePointer(0);
    auto *r = stereo ? sample->pcm.getWritePointer(1) : nullptr;
    const uint32_t salt = 701u * uint32_t(kit + 1) + 91u * uint32_t(sound + 1) + 31u * uint32_t(hard + 1) +
                          11u * uint32_t(alternate + 1);
    Noise noise{0x51b075u + salt * 3301u}, side{0xa82c5fu + salt * 5297u};
    Modes m;
    Partial room;
    double sweepHz = 0, sweepStep = 1., phase = 0;
    const double fundamental = (kit == 0 ? 43.65 : kit == 1 ? 51.91 : 64.5) * (1. + .003 * (alternate ? 1. : -1.));
    if (sound == kick)
    {
        m.start(kit == 2 ? 670. : 1350., {1, 1.43, 2.31, 3.87, 5.23}, {.007, .005, .004, .004, .003}, life,
                velocity * .8, .3 * alternate);
        sweepHz = (kit == 0 ? 254. : kit == 1 ? 183. : 115.) * (hard ? 1. : .63) * variant;
        sweepStep = env(1. / rate, (kit == 0 ? .020 : kit == 1 ? .016 : .029) * life);
    }
    else if (sound == snare || sound == clap || sound == ghost || sound == rim || sound == tomLow ||
             sound == tomHigh)
    {
        double root = sound == rim       ? 810.
                      : sound == tomLow  ? 95.
                      : sound == tomHigh ? 150.
                      : sound == ghost   ? 281.
                                         : 196.;
        if (kit == 1)
            root *= 1.20;
        if (kit == 2)
            root *= .83;
        const bool tom = sound == tomLow || sound == tomHigh;
        m.start(root * variant, {1., 1.53, 2.41, 3.33, 4.81},
                tom ? std::array<double, 5>{.145, .083, .056, .034, .021}
                    : std::array<double, 5>{.063, .041, .026, .016, .011},
                life, hard ? .86 : .57, .09 + .15 * alternate);
        room.start(root * 1.017, .073 * life, .18, .19 * alternate);
        sweepHz = (tom ? .39 : .65) * root * velocity;
        sweepStep = env(1. / rate, .015 * life);
    }
    else if (sound <= crash)
    {
        const bool cymbal = sound == crash, wide = sound == open || cymbal;
        double root = (kit == 0 ? 3683. : kit == 1 ? 4217. : 2868.) * variant;
        m.start(root, {1., 1.421, 1.619, 2.041, 2.719}, {.071, .053, .039, .029, .023},
                life * (cymbal ? 5.1
                        : wide ? 2.2
                               : .62),
                hard ? 1.07 : .65, .37 * alternate);
        room.start(root * 1.6833, (cymbal ? .30 : wide ? .12 : .023) * life, .4, alternate ? .7 : -.3);
    }
    else
    {
        const int dMajorish[]{74, 77, 81, 84}, copperNotes[]{62, 65, 67, 69}, umbraPitches[]{68, 72, 53, 41};
        const int pitch = (kit == 0 ? umbraPitches : kit == 1 ? dMajorish : copperNotes)[sound - note1];
        const double hz = 440. * std::exp2((pitch - 69.) / 12.) * (alternate ? 1.0013 : .999);
        const std::array<double, 5> ratios = kit == 1   ? std::array<double, 5>{1., 2.002, 3.01, 4.17, 5.43}
                                             : kit == 2 ? std::array<double, 5>{1., 1.998, 3.018, 4.25, 6.84}
                                                        : std::array<double, 5>{1., 2.015, 2.98, 5.5, 7.13};
        m.start(hz, ratios, {.165, .115, .075, .045, .032}, life * (kit == 2 ? 1.3 : 1.), hard ? .97 : .58,
                .07 + .2 * alternate);
        room.start(hz * 1.0092, .148 * life, .36, alternate ? .28 : .12);
        sweepHz = hard ? 32. : 11.;
        sweepStep = env(1. / rate, .027);
    }
    double peak = 0;
    for (int i = 0; i < frames; ++i)
    {
        const double t = i / rate;
        noise.advance();
        if (stereo)
            side.advance();
        const double modal = m.tick();
        double body = 0., width = 0.;
        if (sound == kick)
        {
            phase += tau * (fundamental + sweepHz) / rate;
            sweepHz *= sweepStep;
            const double skin = std::sin(phase) * env(t, (kit == 2 ? .089 : kit == 1 ? .067 : .077) * life);
            const double tap = env(t, (alternate ? .0041 : .0029) * life) * velocity;
            body = std::tanh((kit == 0   ? 1.54
                              : kit == 1 ? 1.32
                                         : 1.05) *
                                 skin +
                             modal * (kit == 2 ? .093 : .17) * velocity +
                             tap * (.31 * noise.band() + .35 * noise.air())) +
                   .10 * std::sin(2. * phase + .13) * env(t, .035);
        }
        else if (sound == snare || sound == clap || sound == ghost || sound == rim)
        {
            const double offset = alternate ? .0021 : 0.;
            const double wire =
                .65 * strike(t, 0, .022 * life) + .32 * strike(t, .007 + offset, .016 * life) +
                (sound == ghost ? .36 : .68) * strike(t, .015 + offset, .032 * life) +
                (sound == rim ? 0. : .62) * strike(t, .025 + 2 * offset, (kit == 2 ? .092 : .061) * life);
            const double amount = sound == snare ? 1.42 : sound == clap ? 1.82 : sound == ghost ? .80 : .33;
            const double tone = sound == clap ? .23 : sound == rim ? .75 : .94;
            body = modal * tone +
                   amount * wire * ((kit == 2 ? 1.45 : .94) * noise.band() + velocity * 1.38 * noise.air());
            if (sound == snare)
            {
                phase += tau * (185. * variant + sweepHz) / rate;
                sweepHz *= sweepStep;
                body += .21 * std::sin(phase) * env(t, .048 * life);
            }
            width = stereo ? wire * amount * (sound == clap ? .49 : .25) * (side.band() + .9 * side.air()) +
                                 .12 * room.tick()
                           : 0.;
        }
        else if (sound == tomLow || sound == tomHigh)
        {
            const double root = (sound == tomLow ? 95. : 150.) * (kit == 0 ? 1. : kit == 1 ? 1.20 : .83);
            phase += tau * (root + sweepHz) / rate;
            sweepHz *= sweepStep;
            body = .68 * std::sin(phase) * env(t, .115 * life) + .39 * modal +
                   velocity * .34 * noise.band() * env(t, .015);
        }
        else if (sound <= crash)
        {
            const bool cymbal = sound == crash, wide = sound == open, shake = sound == shaker;
            const double decay = (cymbal ? .35 : wide ? .102 : shake ? .049 : sound == foot ? .037 : .019) * life;
            const double rise = shake ? (kit == 2 ? .015 : .009) : .0006;
            const double air = (1. - env(t, rise)) * env(t, decay);
            const double grain = shake ? (.72 + .28 * std::sin(tau * (83. + 11. * alternate) * t)) : 1.;
            body = (sound == shaker ? .075
                    : cymbal        ? .25
                                    : .21) *
                       modal +
                   air * grain * (.55 * noise.band() + 1.45 * noise.air());
            width = stereo ? air * grain * (.26 * side.band() + .59 * side.air()) + .18 * room.tick() : 0.;
        }
        else
        {
            body = .77 * modal + .33 * velocity * env(t, .011) * (noise.band() + .52 * noise.air());
            width = .30 * room.tick();
            if (kit == 0 && sound == note3)
            {
                phase += tau * (47. + sweepHz * 7.) / rate;
                sweepHz *= sweepStep;
                body += .58 * std::sin(phase) * env(t, .11);
            }
            if (kit == 0 && sound == note4)
            {
                body += .47 * noise.band() * env(t, .20);
                width += .26 * side.band() * env(t, .23);
            }
        }
        const double edge =
            std::min(1., t / (sound == rim ? .00025 : .00065)) * std::min(1., (frames - 1 - i) / (.008 * rate));
        l[i] = float(edge * (body + width));
        if (r)
            r[i] = float(edge * (body - width));
        peak = std::max(peak, double(std::abs(l[i])));
        if (r)
            peak = std::max(peak, double(std::abs(r[i])));
    }
    if (peak > 0)
        sample->pcm.applyGain(float((hard ? .91 : .79) / peak));
    return sample;
}
Factory build(int kit)
{
    Factory f;
    f.kit.name = kitNames[kit];
    f.masterGain = -3.f;
    for (int p = 0; p < 16; ++p)
    {
        auto &pad = f.kit.pads[size_t(p)];
        pad.name = labels[kit][p];
        auto &settings = f.settings[size_t(p)];
        settings.gain = gains[p];
        settings.pan = 100.f*pans[p];
        settings.velocity = 72.f;
        settings.choke = p == closed || p == foot || p == open ? 1 : 0;
        settings.release = p >= note1 ? 82.f : 37.f;
        for (int hard = 0; hard < 2; ++hard)
            for (int rr = 0; rr < 2; ++rr)
            {
                Layer layer;
                layer.sample = record(kit, p, hard, rr);
                layer.velocityLow = hard ? 80 : 1;
                layer.velocityHigh = hard ? 127 : 79;
                pad.layers.push_back(std::move(layer));
            }
    }
    return f;
}
} // namespace
const std::vector<Factory> &factoryKits()
{
    static const auto kits = []
    {
        std::vector<Factory> result;
        result.reserve(3);
        for (int i = 0; i < 3; ++i)
            result.push_back(build(i));
        return result;
    }();
    return kits;
}
} // namespace studio::meridian
