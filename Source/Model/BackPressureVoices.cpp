#include "BackPressureVoices.h"
#include "../Engine/PresetInterchange.h"
#include "Meridian.h"
#include "PublishFile.h"
#include <array>
#include <cmath>

namespace studio::pressure
{
namespace
{
using namespace juce;
constexpr double rate = 48000., tau = 6.2831853071795864769;
double sat(double x) { return std::tanh(x); }
double hz(double n) { return 440. * std::exp2((n - 69.) / 12.); }
double fall(double t, double time) { return std::exp(-t / time); }
double onset(double t, double time) { return 1. - fall(t, time); }
double smooth(double x)
{
    x = std::clamp(x, 0., 1.);
    return x * x * (3. - 2. * x);
}
struct Noise
{
    uint32_t seed;
    double lo = 0, mid = 0, hi = 0;
    double next()
    {
        seed ^= seed << 13;
        seed ^= seed >> 17;
        seed ^= seed << 5;
        return double(seed) / 2147483648. - 1.;
    }
    void step()
    {
        double n = next();
        lo += .11 * (n - lo);
        mid += .39 * (n - mid);
        hi += .82 * (n - hi);
    }
    double grain() const { return mid - lo; }
    double air() const { return hi - mid; }
};
struct Pole
{
    double s1 = 0, s2 = 0;
    double low(double in, double g, double damping)
    {
        const double v1 = (s1 + g * (in - s2)) / (1. + g * (g + damping)), v2 = s2 + g * v1;
        s1 = 2. * v1 - s1;
        s2 = 2. * v2 - s2;
        return v2;
    }
};
double blep(double phase, double step)
{
    if (phase < step)
    {
        double x = phase / step;
        return 2 * x - x * x - 1;
    }
    if (phase > 1. - step)
    {
        double x = (phase - 1.) / step;
        return x * x + 2 * x + 1.;
    }
    return 0.;
}
double saw(double p, double step) { return 2. * p - 1. - blep(p, step); }
double burst(double t, double at, double decay)
{
    return t <= at ? 0. : onset(t - at, .0005) * fall(t - at, decay);
}
constexpr int pitches[]{29, 32, 36, 27, 31, 34, 41, 24, 29, 29, 32, 36};
constexpr const char *bassKeys[]{"F",       "Ab",    "C",       "Eb",        "G",        "Bb",
                                 "Upper F", "Low C", "Scoop F", "Clipped F", "Scoop Ab", "Clipped C"};
AudioBuffer<float> bass(Bank type, int key, bool hard, int variation)
{
    const bool pm = type == Bank::phaseBass, clipped = key == 9 || key == 11;
    const int n = int(rate * (clipped ? .38 : .83));
    AudioBuffer<float> data(1, n);
    auto *samples = data.getWritePointer(0);
    Pole filter, back;
    double phi = .013 + .016 * variation, phi2 = .122 + .021 * variation, dcIn = 0, dcOut = 0, level = 0;
    const double h = hard ? 1. : .64, root = hz(pitches[key]), os = rate * 2., subStep = root / os;
    const double modFall = std::exp(-1. / (os * (hard ? .155 : .123))),
                 vcaFall = std::exp(-1. / (os * (clipped ? .105 : .40)));
    double transient = 1., tail = 1., filterGain = 0;
    for (int i = 0; i < n; ++i)
    {
        double sum = 0;
        for (int j = 0; j < 2; ++j)
        {
            const double t = (double(i) * 2 + j) / os;
            const double bend = key == 8 || key == 10 ? (-3.1 * fall(t, .052)) : .52 * fall(t, .020);
            const double step =
                subStep * std::exp2((bend + .027 * std::sin(tau * (3.9 * t + .15 * variation))) / 12.);
            phi += step;
            if (phi >= 1.)
                phi -= 1.;
            phi2 += step * (1. + (variation ? .00163 : -.00117));
            if (phi2 >= 1.)
                phi2 -= 1.;
            const double p = tau * phi, triangle = 4. * std::abs(phi - .5) - 1.;
            double y = 0;
            if (pm)
            {
                // The ratio-2 carrier receives a curved first-harmonic modulation envelope. Its lower
                // sideband reinforces the fundamental without using a second MIDI note or oscillator patch.
                const double arch = onset(t, hard ? .036 : .053) * transient;
                const double index = .20 + h * (1.95 * arch + .38 * fall(t, .016));
                const double mod = std::sin(p + .18 * transient * std::sin(3 * p + .17));
                const double carrier = std::sin(2 * p + index * mod + .13 * transient * std::sin(3 * p + .13));
                y = sat((1.16 + .39 * arch) *
                        (.51 * std::sin(p - .10) + .77 * carrier + .17 * std::sin(3 * p + .32 * mod)));
                y = .87 * y + .13 * triangle;
            }
            else
            {
                // A pulse carves a hollow edge into the detuned pair. Two nonlinear oversampled
                // filter stages open after the transient and close back into the body of the note.
                const double duty = .46 + .035 * std::sin(tau * (.37 + 1.2 * t));
                const double off = phi - duty + 1.;
                const double shifted = off - std::floor(off);
                const double pulse = (phi < duty ? 1. : -1.) + blep(phi, step) - blep(shifted, step);
                const double high = 2. * phi2 - std::floor(2. * phi2);
                const double wave =
                    .66 * saw(phi, step) + .36 * saw(high, 2 * step) + .16 * pulse + .15 * std::sin(p);
                const double opening = onset(t, hard ? .044 : .059) * fall(t, hard ? .177 : .136);
                const double cutoff = (168. + root * .68) + (hard ? 1200. : 710.) * opening + 65. * fall(t, .021);
                const double g = std::tan((tau * .5) * cutoff / os);
                double z = filter.low(sat(1.87 * wave), g, .71);
                z = back.low(sat(1.36 * z), g * 1.23, 1.52);
                y = .87 * sat(1.27 * z) + .13 * std::sin(p);
            }
            const double attack = onset(t, pm ? (hard ? .010 : .019) : (clipped ? .010 : .017));
            const double decay = clipped ? tail : (.47 + .53 * tail);
            y *= attack * decay;
            level += (std::abs(y) - level) * (std::abs(y) > level ? .0017 : .00018);
            filterGain += (std::min(1., .65 / std::max(.0001, level)) - filterGain) * (t < .001 ? .06 : .0022);
            y *= filterGain;
            const double dc = y - dcIn + .99948 * dcOut;
            dcIn = y;
            dcOut = dc;
            sum += dc;
            transient *= modFall;
            tail *= vcaFall;
        }
        samples[i] = float(.5 * sum * std::min(1., double(n - 1 - i) / 600.));
    }
    const float peak = data.getMagnitude(0, n);
    if (peak > 0)
        data.applyGain((hard ? .87f : .72f) / peak);
    return data;
}
constexpr const char *drums[]{"Piston kick", "Heel tap",      "Folded clap",   "Thumb cone",
                              "Dry metal",   "Open metal",    "Bottle rim",    "Low rim",
                              "Seed beads",  "Brushed shell", "Cracked plate", "Spring tail"};
constexpr double lengths[]{.355, .16, .34, .274, .116, .345, .167, .284, .212, .16, .55, .65};
AudioBuffer<float> drum(int key, bool hard, int variation)
{
    const bool wide = key == 2 || key == 5 || key == 8 || key >= 10;
    const int n = int(std::ceil(rate * lengths[key] * (variation ? 1.032 : .978)));
    AudioBuffer<float> audio(wide ? 2 : 1, n);
    Noise mid{uint32_t(0x7ae1283u + 4691u * (4 * key + 2 * int(hard) + variation))},
        side{uint32_t(0xff6a173u + 1741u * (4 * key + 2 * int(hard) + variation))};
    const double power = hard ? 1. : .65, shift = variation ? 1.018 : .984,
                 base = key == 3    ? 166.
                        : key == 6  ? 617.
                        : key == 7  ? 124.
                        : key == 11 ? 172.
                                    : 223.;
    std::array<double, 8> phases{}, energies{}, losses{}, rates{};
    constexpr double inharmonic[]{1., 1.594, 2.137, 2.297, 2.644, 2.916, 3.156, 3.50};
    const bool alloy = key == 4 || key == 5 || key == 10;
    double f0 = alloy ? (key == 10 ? 1940. : 3170.) : base;
    for (size_t k = 0; k < phases.size(); ++k)
    {
        phases[k] = .21 + .33 * k + .063 * variation;
        energies[k] = std::pow(power, double(k) * .35) / (1. + .77 * k);
        rates[k] = tau * f0 * inharmonic[k] * shift / rate;
        losses[k] = std::exp(-1. / (rate *
                                    (alloy      ? (key == 4   ? .055
                                                   : key == 5 ? .12
                                                              : .245)
                                     : key == 7 ? .082
                                                : .049) /
                                    (1 + .14 * k)));
    }
    double phase = 0, squeeze = 0;
    for (int i = 0; i < n; ++i)
    {
        const double t = i / rate;
        mid.step();
        side.step();
        double y = 0, w = 0, modal = 0;
        if (key != 0 && key != 1)
            for (size_t k = 0; k < phases.size(); ++k)
            {
                modal += std::sin(phases[k]) * energies[k];
                phases[k] += rates[k] * (1. + (alloy ? .0004 : .042) * fall(t, .022));
                energies[k] *= losses[k];
            }
        if (key == 0 || key == 1)
        {
            const double drumHz = key == 0 ? 49. : 63.,
                         pitch = drumHz + (hard ? 174. : 117.) * shift * fall(t, .023) + 602. * fall(t, .0017);
            phase += tau * pitch / rate;
            const double membrane = std::sin(phase + .085 * fall(t, .048) * std::sin(2 * phase));
            const double skin = sat((hard ? 1.5 : 1.18) * membrane * fall(t, key == 0 ? .081 : .040));
            y = skin + .12 * std::sin(2 * phase + .2) * fall(t, .035) +
                ((hard ? .60 : .3) * mid.air() + .32 * mid.grain()) * fall(t, .0043);
        }
        else if (key == 2 || key == 9)
        {
            const double gap = variation ? .0092 : .0078;
            const double wire = burst(t, 0, .019) + .75 * burst(t, gap, .011) + .88 * burst(t, gap * 2.4, .032) +
                                .76 * burst(t, gap * 3.3, .070);
            y = .17 * modal + (1.32 * mid.grain() + 1.57 * power * mid.air()) * wire;
            w = .53 * wire * (side.air() + .76 * side.grain());
        }
        else if (alloy)
        {
            const double tail = fall(t, key == 4 ? .023 : key == 5 ? .128 : .160);
            y = .25 * modal + tail * (1.31 * mid.air() + .28 * mid.grain());
            w = .32 * tail * (side.air() + .6 * side.grain());
        }
        else if (key == 8)
        {
            const double shake = onset(t, .009) * fall(t, .051);
            const double contact = mid.next() > .986 ? (hard ? .58 : .38) : 0.;
            squeeze = squeeze * .976 + contact;
            y = shake * (.37 + squeeze) * (mid.air() + mid.grain());
            w = shake * .35 * (side.air() + side.grain());
        }
        else if (key == 11)
        {
            phase += tau * (130. + 110. * fall(t, .13) + 13. * std::sin(tau * 7.9 * t) * fall(t, .28)) / rate;
            y = .54 * std::sin(phase + .63 * std::sin(phase * 2.7) * fall(t, .085)) * fall(t, .128) + .33 * modal;
            w = .20 * fall(t, .135) * side.grain();
        }
        else
            y = .69 * modal + power * .32 * (mid.grain() + .6 * mid.air()) * fall(t, .013);
        const double edge = smooth(t / .001) * std::min(1., double(n - 1 - i) / 330.);
        audio.setSample(0, i, float((y + w) * edge));
        if (wide)
            audio.setSample(1, i, float((y - w) * edge));
    }
    const float peak = audio.getMagnitude(0, n);
    if (peak > 0)
        audio.applyGain((hard ? .90f : .75f) / peak);
    return audio;
}
const char *title(Bank which)
{
    return which == Bank::phaseBass ? "Pneumatic FM" : which == Bank::sawBass ? "Rubber teeth" : "Piston and wire";
}
} // namespace
Result resonatorRoom(const File &dest, double seconds)
{
    struct Tube
    {
        std::vector<double> line;
        int cursor = 0;
        double memory = 0;
        explicit Tube(double pitch) : line(size_t(std::ceil(rate / pitch)) + 5, 0.) {}
        double sound(double pitch, double force, double damping)
        {
            const double pos = cursor + double(line.size()) - rate / pitch;
            const int at = int(std::floor(pos));
            const double fraction = pos - std::floor(pos);
            const auto n = int(line.size());
            const double tap = line[size_t(at % n)] * (1. - fraction) + line[size_t((at + 1) % n)] * fraction;
            memory += damping * (tap - memory);
            line[size_t(cursor)] = sat(.984 * memory + force);
            if (++cursor == n)
                cursor = 0;
            return tap;
        }
    };
    if (dest.exists())
        return Result::fail("Choose a new resonator recording.");
    const int n = int(std::llround(seconds * rate));
    AudioBuffer<float> recording(2, n);
    const std::array<double, 3> pitches{hz(41), hz(48), hz(44)};
    std::array<Tube, 3> tubes{Tube(pitches[0] * .97), Tube(pitches[1] * .97), Tube(pitches[2] * .97)};
    Noise grain{0x89e423u}, wall{0x1ae3d75u};
    double drift = 0., peak = 0.;
    std::vector<double> room(791, 0.);
    size_t cursor = 0;
    for (int i = 0; i < n; ++i)
    {
        const double t = i / rate, u = double(i) / n;
        grain.step();
        wall.step();
        drift += .0004 * (grain.grain() - drift);
        const double bow = smooth(u * 6.) * (1. - smooth((u - .77) / .23)) *
                           (.40 + .60 * smooth(std::sin(tau * (u * 1.4 - .13)) * .5 + .5));
        const double pulse = .55 + .45 * std::sin(tau * (3.1 * t + .12 * std::sin(.83 * t)));
        double centre = 0, side = 0;
        for (int k = 0; k < 3; ++k)
        {
            double rub = .045 * (grain.grain() + .4 * wall.grain()) +
                         .012 * std::sin(tau * (pitches[k] * t * .503)) * (.4 + pulse);
            double y = tubes[k].sound(pitches[k] * (1. + .0029 * std::sin(.82 * t + k) + drift * .13), rub * bow,
                                      .63 - .10 * k);
            centre += y * (k == 0 ? 1. : .72);
            side += k == 1 ? .28 * y : k == 2 ? -.22 * y : 0.;
        }
        const double reflected = room[cursor];
        room[cursor] = .56 * centre + .30 * reflected;
        if (++cursor == room.size())
            cursor = 0;
        const double fade = smooth(t / .19) * std::min(1., (n - 1 - i) / (.38 * rate));
        recording.setSample(0, i, float((centre + side + .13 * reflected) * fade));
        recording.setSample(1, i, float((centre - side + .20 * reflected) * fade));
        peak = std::max(
            {peak, double(std::abs(recording.getSample(0, i))), double(std::abs(recording.getSample(1, i)))});
    }
    if (peak > 0.)
        recording.applyGain(float(.61 / peak));
    std::unique_ptr<OutputStream> stream = dest.createOutputStream();
    auto w = WavAudioFormat().createWriterFor(
        stream, AudioFormatWriterOptions().withNumChannels(2).withSampleRate(rate).withBitsPerSample(24));
    if (!w || !w->writeFromAudioSampleBuffer(recording, 0, n) || !w->flush())
        return Result::fail("Could not preserve the rubbed-tube source.");
    return Result::ok();
}
Result instrument(const File &project, Bank which, PluginSlot &slot)
{
    const bool percussion = which == Bank::drums;
    const int channels = percussion ? 2 : 1;
    const int pads = 12;
    meridian::Kit kit;
    kit.name = title(which);
    struct Cut
    {
        int pad, lo, hi, start, end;
    };
    std::vector<Cut> cuts;
    std::vector<AudioBuffer<float>> shots;
    int cursor = 0;
    for (int p = 0; p < pads; ++p)
        for (int layer = 0; layer < 2; ++layer)
            for (int rr = 0; rr < 2; ++rr)
            {
                auto shot = percussion ? drum(p, layer != 0, rr) : bass(which, p, layer != 0, rr);
                cuts.push_back({p, layer ? 79 : 1, layer ? 127 : 78, cursor, cursor + shot.getNumSamples()});
                cursor += shot.getNumSamples();
                shots.push_back(std::move(shot));
            }
    AudioBuffer<float> tape(channels, cursor);
    tape.clear();
    cursor = 0;
    for (const auto &shot : shots)
    {
        for (int c = 0; c < channels; ++c)
            tape.copyFrom(c, cursor, shot, std::min(c, shot.getNumChannels() - 1), 0, shot.getNumSamples());
        cursor += shot.getNumSamples();
    }
    const auto file = project.getChildFile("Sources/Audio/" + kit.name + ".wav");
    auto stream = file.createOutputStream();
    if (!stream)
        return Result::fail("Could not create the original sampler source.");
    std::unique_ptr<OutputStream> output = std::move(stream);
    auto writer = WavAudioFormat().createWriterFor(
        output, AudioFormatWriterOptions().withSampleRate(rate).withNumChannels(channels).withBitsPerSample(24));
    if (!writer || !writer->writeFromAudioSampleBuffer(tape, 0, tape.getNumSamples()) || !writer->flush())
        return Result::fail("Could not write " + file.getFileName());
    writer.reset();
    shots.clear();
    tape.setSize(0, 0);
    std::shared_ptr<const meridian::Sample> source;
    if (auto r = meridian::Processor::readSample(file, source); r.failed())
        return r;
    for (const auto &cut : cuts)
    {
        auto &p = kit.pads[size_t(cut.pad)];
        p.name = percussion ? drums[cut.pad] : bassKeys[cut.pad];
        p.layers.push_back({source, cut.lo, cut.hi, cut.start, cut.end});
    }
    meridian::Processor player;
    if (auto r = player.setKit(std::move(kit)); r.failed())
        return r;
    constexpr float db[]{-.65f, -5.5f, -1.8f, -4.6f, -7.8f, -7.2f, -5.6f, -5.f, -8.f, -6.3f, -8.2f, -6.3f};
    for (int p = 0; p < pads; ++p)
    {
        meridian::PadSettings settings;
        settings.gate = !percussion;
        settings.velocity = percussion ? 76.f : 70.f;
        settings.attack = percussion ? 0.f : 1.5f;
        settings.release = percussion ? 36.f : which == Bank::phaseBass ? 44.f : 57.f;
        settings.choke = percussion ? (p == 4 || p == 5 ? 1 : 0) : 2;
        settings.gain = percussion ? db[p] : -1.6f;
        settings.pan = percussion ? (p == 4 ? -15.f : p == 5 ? 18.f : p == 8 ? 23.f : p == 7 ? -19.f : 0.f) : 0.f;
        player.setPadSettings(p, settings);
    }
    MemoryBlock state;
    player.getStateInformation(state);
    if (state.getSize() == 0)
        return Result::fail("Could not store the original bank.");
    slot.identifier = "meridian";
    slot.state = state.toBase64Encoding();
    return Result::ok();
}
} // namespace studio::pressure
