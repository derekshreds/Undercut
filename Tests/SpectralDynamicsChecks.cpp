#include "../Plugins/SpectralDynamics.h"

#include <cmath>
#include <algorithm>
#include <complex>
#include <string>
#include <vector>
#include <iostream>
#include <stdexcept>

namespace studio
{
namespace
{
using namespace spectral;
using Samples = std::vector<float>;
constexpr double rate = 48000., tau = 6.283185307179586476925286766559;
constexpr double fundamental = 1125., neighbouring = 1687.5;

void requireSpectrum(bool condition, const char* why)
{
    if (!condition)
        throw std::runtime_error(std::string("Spectral dynamics: ") + why);
}
Samples tones(int count, double sampleRate, double a, double f, double b = 0, double g = 0, double phase = 0)
{
    Samples result(size_t(count), 0.f);
    for (int i = 0; i < count; ++i)
        result[size_t(i)] =
            float(a * std::sin(tau * f * i / sampleRate + phase) + b * std::sin(tau * g * i / sampleRate + .27));
    return result;
}
float maximumError(const Samples& a, const Samples& b)
{
    float maximum = 0;
    for (size_t i = 0; i < a.size(); ++i)
        maximum = std::max(maximum, std::abs(a[i] - b[i]));
    return maximum;
}
double component(const Samples& x, double f, double sampleRate, int at, int frames)
{
    std::complex<double> amplitude{};
    for (int i = at; i < at + frames; ++i)
        amplitude += double(x[size_t(i)]) * std::polar(1., -tau * f * double(i) / sampleRate);
    return 2. * std::abs(amplitude) / frames;
}
double db(double ratio) { return 20. * std::log10(std::max(1.e-16, ratio)); }

struct Print
{
    Samples l, r, dryL, dryR, keyL, keyR;
    int latency = 0;
    float level = 0, motion = 0;
    SpectralMotionFrame telemetry;
};
Print render(double sr, const Samples& input, const Samples& right, const Samples& auxL, const Samples& auxR,
             const SpectralDynamicsConfig& cfg, std::initializer_list<int> blocks = {128}, int watch = 0)
{
    SpectralDynamics dsp;
    dsp.prepare(sr);
    dsp.requestMotionBand(watch);
    Print out;
    out.latency = dsp.latency();
    out.l = input;
    out.r = right;
    const size_t total = input.size();
    for (auto* v : {&out.dryL, &out.dryR, &out.keyL, &out.keyR})
        v->resize(total);
    requireSpectrum(!dsp.readMotionFrame(out.telemetry), "meter starts without stale data");
    auto block = blocks.begin();
    for (size_t i = 0; i < total;)
    {
        const int count = int(std::min(total - i, size_t(*block++)));
        if (block == blocks.end())
            block = blocks.begin();
        dsp.process(out.l.data() + i, right.empty() ? nullptr : out.r.data() + i, count,
                    auxL.empty() ? nullptr : auxL.data() + i, auxR.empty() ? nullptr : auxR.data() + i, cfg,
                    out.dryL.data() + i, out.dryR.data() + i, out.keyL.data() + i, out.keyR.data() + i);
        i += size_t(count);
    }
    requireSpectrum(dsp.readMotionFrame(out.telemetry) && out.telemetry.band == watch, "selected band telemetry");
    out.level = dsp.bandDetectorDb(watch);
    out.motion = dsp.bandMotion(watch);
    dsp.requestMotionBand((watch + 1) % bandCount);
    requireSpectrum(!dsp.readMotionFrame(out.telemetry), "changing band invalidates prior telemetry");
    dsp.reset();
    requireSpectrum(!dsp.readMotionFrame(out.telemetry), "reset invalidates telemetry");
    return out;
}
SpectralDynamicsConfig preset()
{
    SpectralDynamicsConfig config;
    auto& b = config.bands[0];
    b.enabled = true;
    b.dynamic = true;
    b.shape = Shape::bell;
    b.hz = fundamental;
    b.range = -12;
    b.threshold = -27;
    b.q = .45f;
    b.attack = 1;
    b.release = 60;
    b.selectivity = 100;
    return config;
}
double change(const Print& p, double f, double sampleRate = rate)
{
    const int n = 8192, at = int(p.l.size()) - n;
    return db(component(p.l, f, sampleRate, at, n) / component(p.dryL, f, sampleRate, at, n));
}

void dryAndBins()
{
    for (const double sr : {44100., 48000., 96000., 192000.})
    {
        auto input = tones(32000, sr, .37, 787, .12, 7051, .47);
        auto r = tones(32000, sr, .19, 1600, .31, 1333, .81);
        input[0] = .73f;
        input[1] = -0.f;
        auto neutral = render(sr, input, r, {}, r, {}, {1, 13, 511, 7, 1025});
        requireSpectrum(neutral.latency == SpectralDynamics::latencyForRate(sr), "reported latency");
        auto cfg = preset();
        cfg.bypass = true;
        auto bypass = render(sr, input, r, {}, r, cfg, {75, 512});
        for (size_t i = 0; i < input.size(); ++i)
        {
            const auto pos = int(i) - neutral.latency;
            const float l = pos < 0 ? 0.f : input[size_t(pos)], right = pos < 0 ? 0.f : r[size_t(pos)];
            requireSpectrum(neutral.l[i] == l && neutral.r[i] == right && bypass.l[i] == l && bypass.r[i] == right,
                            "bit-exact dry and active bypass at declared latency");
            if (pos == 1)
                requireSpectrum(std::signbit(neutral.l[i]) && std::signbit(bypass.l[i]), "dry retains IEEE signed zero");
            requireSpectrum(bypass.dryL[i] == l && bypass.dryR[i] == right && bypass.keyR[i] == right,
                            "aligned dry, difference reference and physical external key");
        }
    }
    auto l = tones(65536, rate, .5, fundamental, .012, neighbouring),
         r = tones(65536, rate, .4, fundamental, .015, neighbouring, .63);
    auto cfg = preset();
    auto p = render(rate, l, r, {}, {}, cfg, {128});
    auto odd = render(rate, l, r, {}, {}, cfg, {11, 1, 37, 513, 777, 32, 9, 2048});
    requireSpectrum(maximumError(p.l, odd.l) == 0 && maximumError(p.r, odd.r) == 0,
                    "irregular segmentation changes sound");
    const double loud = change(p, fundamental), quiet = change(p, neighbouring);
    requireSpectrum(loud < -11.5 && loud > -12.05 && std::abs(quiet) < .01,
                    "within-region loud and quiet partial separation");
    requireSpectrum(std::abs(p.level - db(.5)) < .1 && p.motion < -11.9, "coherent-bin dBFS calibration and sign");
    const int near =
        int(std::lround(std::log(fundamental / 20.) / std::log(p.telemetry.maxHz / 20.) * (p.telemetry.size - 1)));
    requireSpectrum(
        *std::min_element(p.telemetry.gainDb.begin() + near - 1, p.telemetry.gainDb.begin() + near + 2) < -9.f,
        "motion frame resolves the audible local cut");
    cfg.bands[0].range = 9;
    const auto lift = render(rate, l, r, {}, {}, cfg);
    requireSpectrum(change(lift, fundamental) > 8.7 && std::abs(change(lift, neighbouring)) < .01,
                    "signed upward response");
    std::cout << "  spectral partials: strong " << loud << " dB, neighboring quiet " << quiet << " dB, lift "
              << change(lift, fundamental) << " dB, measured input " << p.level << " dBFS, segmentation null\n";
}

void keyAndPlacement()
{
    auto l = tones(49152, rate, .09, fundamental, .025, neighbouring), r = l,
         key = tones(49152, rate, .5, fundamental);
    auto cfg = preset();
    auto& b = cfg.bands[0];
    b.external = true;
    auto missing = render(rate, l, r, {}, {}, cfg);
    requireSpectrum(maximumError(missing.l, missing.dryL) == 0 && missing.level <= -119,
                    "unconnected external key remains silent");
    for (const auto route :
         {Placement::stereo, Placement::left, Placement::right, Placement::mid, Placement::side})
    {
        b.placement = route;
        auto p = render(rate, l, r, {}, key, cfg);
        double right =
            db(component(p.r, fundamental, rate, 40960, 8192) / component(p.dryR, fundamental, rate, 40960, 8192));
        const double left = change(p, fundamental);
        const bool changeL = route == Placement::stereo || route == Placement::left || route == Placement::mid;
        const bool changeR = route == Placement::stereo || route == Placement::right || route == Placement::mid;
        requireSpectrum(changeL ? left < -11.5 : std::abs(left) < .001,
                        "left projection using external physical right");
        requireSpectrum(changeR ? right < -11.5 : std::abs(right) < .001,
                        "right projection using external physical right");
        requireSpectrum(std::abs(change(p, neighbouring)) < .01, "external frequency locality");
    }
    for (auto& x : r)
        x = -x;
    b.placement = Placement::side;
    auto side = render(rate, l, r, key, {}, cfg);
    requireSpectrum(change(side, fundamental) < -11.5, "anti-phase side is processed");
    for (size_t i = 0; i < l.size(); ++i)
        requireSpectrum(std::abs(side.l[i] + side.r[i]) < 1.e-6, "side cannot leak into mid");
    b.placement = Placement::mid;
    auto mid = render(rate, l, r, key, {}, cfg);
    requireSpectrum(maximumError(mid.l, mid.dryL) < 2.e-6, "anti-phase signal outside mid projection");
    b.placement = Placement::side;
    auto mono = render(rate, l, {}, key, {}, cfg);
    requireSpectrum(maximumError(mono.l, mono.dryL) < 2.e-6, "mono side has no program");
    b.placement = Placement::left;
    b.shape = Shape::highPass;
    auto cut = render(rate, l, r, key, {}, cfg);
    requireSpectrum(maximumError(cut.l, cut.dryL) == 0, "pass shapes remain static only");
}

void independentRegionsAndRate()
{
    for (double sr : {44100., 48000., 96000., 192000.})
    {
        const int n = SpectralDynamics::latencyForRate(sr) * 4 / 5;
        const int count = 32 * n;
        const double f1 = sr * 48 / n, f2 = sr * 73 / n;
        auto l = tones(count, sr, .5, f1, .01, f2), r = tones(count, sr, .02, f1, .08, f2);
        auto key = tones(count, sr, .4, f2);
        auto cfg = preset();
        cfg.bands[0].placement = Placement::left;
        cfg.bands[0].hz = float(f1);
        cfg.bands[23] = cfg.bands[0];
        auto& second = cfg.bands[23];
        second.placement = Placement::right;
        second.hz = float(f2);
        second.external = true;
        second.range = 6;
        auto print = render(sr, l, r, {}, key, cfg, {3, 1027, 29, 64, 1}, 23);
        auto again = render(sr, l, r, {}, key, cfg, {256}, 23);
        requireSpectrum(maximumError(print.l, again.l) == 0 && maximumError(print.r, again.r) == 0,
                        "high-rate active stereo segmentation");
        auto gain = [&](const Samples& out, const Samples& dry, double hz)
        {
            return db(component(out, hz, sr, count - 4 * n, 4 * n) / component(dry, hz, sr, count - 4 * n, 4 * n));
        };
        requireSpectrum(
            std::abs(gain(print.l, print.dryL, f1) + 12) < .05 && std::abs(gain(print.l, print.dryL, f2)) < .01 &&
                std::abs(gain(print.r, print.dryR, f1)) < .01 && std::abs(gain(print.r, print.dryR, f2) - 6) < .05,
            "independent left local cut and right keyed boost in band 24 across sample rates");
        requireSpectrum(print.telemetry.band == 23 && print.motion > 5.95f, "band 24 publishes its own motion");
    }
}

void settingsAndReset()
{
    auto cfg = preset();
    cfg.bands[0].threshold = -54;
    cfg.bands[0].selectivity = 42;
    const int count = 49152;
    const auto src = tones(count, rate, .35, fundamental, .1, neighbouring);
    auto varied = [&](int maxBlock, bool interrupt)
    {
        SpectralDynamics d;
        d.prepare(rate);
        if (interrupt)
        {
            auto worn = src;
            auto temp = cfg;
            temp.bands[0].hz = 1700;
            d.process(worn.data(), nullptr, d.hopSize() + d.hopSize() / 2, nullptr, nullptr, temp);
            d.reset();
        }
        auto output = src;
        auto next = cfg;
        const int edits[] = {643, 4139, 15811, 23003, 27511, 35002, count};
        int at = 0;
        for (int i = 0; i < 7; ++i)
        {
            while (at < edits[i])
            {
                int n = std::min(maxBlock, edits[i] - at);
                d.process(output.data() + at, nullptr, n, nullptr, nullptr, next);
                at += n;
            }
            next.bands[0].hz = i % 2 ? float(neighbouring) : float(fundamental);
            next.bands[0].q = .5f + i;
            next.bands[0].range = i % 3 ? 6.f : -9.f;
            next.bands[0].dynamic = i != 3;
            next.relative[0] = i % 2 != 0;
        }
        return output;
    };
    auto reference = varied(128, false);
    requireSpectrum(maximumError(reference, varied(777, false)) == 0 &&
                        maximumError(reference, varied(17, true)) == 0,
                    "parameter edits, stale FFTs and reset obey the sample clock");
}

void motionAndOverlap()
{
    auto cfg = preset();
    auto& b = cfg.bands[0];
    b.threshold = -96;
    b.q = .1f;
    b.range = -12;
    Samples impulseTrain(65536, 0);
    for (size_t i = 0; i < impulseTrain.size(); i += 2048)
        impulseTrain[i] = .8f;
    auto absolute = render(rate, impulseTrain, impulseTrain, {}, {}, cfg);
    cfg.relative[0] = true;
    auto relative = render(rate, impulseTrain, impulseTrain, {}, {}, cfg);
    requireSpectrum(absolute.motion < -11 && std::abs(relative.motion) < .002f &&
                        maximumError(relative.l, relative.dryL) < 1.e-5,
                    "flat spectrum is protected by prominence gate");
    auto tone = tones(65536, rate, .5, fundamental);
    auto resonance = render(rate, tone, tone, {}, {}, cfg);
    requireSpectrum(change(resonance, fundamental) < -11.5, "relative mode retains isolated resonance reduction");
    cfg.relative[0] = false;
    b.external = true;
    b.hz = 6000;
    b.threshold = -40;
    auto source = tones(65536, rate, .1, 6234.375);
    auto key = tones(65536, rate, .8, 6000);
    b.selectivity = 100;
    auto focused = render(rate, source, source, key, {}, cfg);
    b.selectivity = 0;
    auto wide = render(rate, source, source, key, {}, cfg);
    const double narrowDb = change(focused, 6234.375), wideDb = change(wide, 6234.375);
    requireSpectrum(std::abs(narrowDb) < .02 && wideDb < -6, "selectivity spreads key action continuously");
    cfg = preset();
    for (int i = 0; i < bandCount; ++i)
    {
        auto& region = cfg.bands[size_t(i)];
        region = cfg.bands[0];
        region.placement = static_cast<Placement>(i % 5);
        region.range = 30;
        region.threshold = -60;
    }
    auto overlap = render(rate, tone, tone, {}, {}, cfg);
    const auto compounded = change(overlap, fundamental);
    requireSpectrum(compounded > 23.5 && compounded < 24.1, "24 overlapping boosts remain bounded");
    std::cout << "  spectral selectivity: neighboring keyed partial " << narrowDb << " / " << wideDb
              << " dB (focused/broad), relative flat-spectrum correction " << relative.motion
              << " dB, 24-band compound boost " << compounded << " dB\n";
}

void ballisticsAndShelves()
{
    auto cfg = preset();
    auto& b = cfg.bands[0];
    b.range = -12;
    b.threshold = -36;
    b.attack = 200;
    b.release = 400;
    b.external = true;
    Samples src = tones(131072, rate, .1, fundamental), key = tones(131072, rate, .7, fundamental);
    SpectralDynamics d;
    d.prepare(rate);
    const int hop = d.hopSize();
    float attack = 0, settled = 0, release = 0;
    for (int h = 0; h < 250; ++h)
    {
        int offset = h * hop;
        d.process(src.data() + offset, nullptr, hop, h < 160 ? key.data() + offset : nullptr, nullptr, cfg);
        if (h == 22)
            attack = d.bandMotion(0);
        if (h == 159)
            settled = d.bandMotion(0);
        if (h == 200)
            release = d.bandMotion(0);
    }
    requireSpectrum(attack < -6 && attack > -9 && settled < -11.9 && release < -3.4 && release > -4.8,
                    "hop ballistics follow millisecond attack/release parameters");
    auto low = tones(65536, rate, .25, 281.25, .25, 4500);
    cfg = preset();
    auto& shelf = cfg.bands[0];
    shelf.threshold = -50;
    shelf.q = 2;
    shelf.shape = Shape::lowShelf;
    auto lowShelf = render(rate, low, low, {}, {}, cfg);
    shelf.shape = Shape::highShelf;
    auto highShelf = render(rate, low, low, {}, {}, cfg);
    requireSpectrum(change(lowShelf, 281.25) < -11 && change(lowShelf, 4500) > -1 &&
                        change(highShelf, 281.25) > -1 && change(highShelf, 4500) < -11,
                    "independent opposing shelf regions");
    std::cout << "  spectral time constants: attack " << attack << " dB at 245 ms, held " << settled
              << " dB, release " << release << " dB at 437 ms\n";
}
} // namespace
void checkSpectralDynamics()
{
    dryAndBins();
    keyAndPlacement();
    independentRegionsAndRate();
    settingsAndReset();
    motionAndOverlap();
    ballisticsAndShelves();
}
} // namespace studio
