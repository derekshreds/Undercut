#include "Parallax.h"
#include "DiscreteSwitch.h"
#include "FrequencyFft.h"
#include <algorithm>
#include <cmath>
#include <complex>
#include <limits>
#include <vector>

namespace studio::parallax
{
using namespace juce;
String bandID(int i, const String &field)
{
    return "band" + String(i + 1) + field;
}
namespace
{
using Complex = std::complex<float>;
constexpr std::array<float, 3> initial{140, 850, 4200}, minimum{40, 100, 800}, maximum{1500, 9000, 18000};
constexpr std::array<const char *, 4> names{"Low", "Low mid", "High mid", "Air"};
struct Band
{
    float width = 100, pan = 0, generate = 0, recover = 0;
    bool bypass = false, solo = false;
};
struct Patch
{
    std::array<float, 3> cross = initial;
    std::array<Band, 4> band{Band{}, Band{}, Band{}, Band{}};
    float gain = 0;
    int monitor = 0;
    float bassSideGuard = 0.f;
};
struct Factory
{
    const char *name;
    Patch patch;
};
const std::array<Factory, 8> &presets()
{
    static const auto bank = []
    {
        std::array<Factory, 8> p{};
        p[0].name = "Neutral";
        p[1].name = "Master / Bass in focus";
        p[1].patch.cross = {115, 760, 4800};
        p[1].patch.band[0].width = 0;
        p[1].patch.band[1].width = 86;
        p[1].patch.band[2].width = 108;
        p[1].patch.band[3].width = 120;
        p[2].name = "Master / Air and space";
        p[2].patch.cross = {105, 1100, 5900};
        p[2].patch.band[0].width = 76;
        p[2].patch.band[2].width = 115;
        p[2].patch.band[3].width = 148;
        p[2].patch.gain = -.8f;
        p[3].name = "Mix / Center the lead";
        p[3].patch.cross = {145, 1050, 4400};
        p[3].patch.band[0].width = 64;
        p[3].patch.band[1].width = 80;
        p[3].patch.band[2].width = 63;
        p[3].patch.band[3].width = 117;
        p[4].name = "Mono / Room lift";
        p[4].patch.cross = {160, 720, 3600};
        p[4].patch.band[1].generate = 16;
        p[4].patch.band[2].generate = 33;
        p[4].patch.band[3].generate = 41;
        p[4].patch.gain = -1.f;
        p[5].name = "Mono / Wide upper air";
        p[5].patch.cross = {120, 1200, 5200};
        p[5].patch.band[2].generate = 44;
        p[5].patch.band[3].generate = 78;
        p[5].patch.gain = -1.5f;
        p[6].name = "Repair / Recover left bass";
        p[6].patch.cross = {125, 760, 4400};
        p[6].patch.band[0].width = 0;
        p[6].patch.band[0].recover = 100;
        p[7].name = "Creative / Reverse highs";
        p[7].patch.cross = {140, 1350, 3700};
        p[7].patch.band[0].width = 28;
        p[7].patch.band[2].width = 120;
        p[7].patch.band[3].width = -120;
        p[7].patch.gain = -1.f;
        return p;
    }();
    return bank;
}
std::unique_ptr<AudioParameterFloat> number(const String &id, const String &name, float lo, float hi,
                                            float def, float step, const String &unit, float midpoint = 0)
{
    NormalisableRange<float> range(lo, hi, step);
    if (midpoint > lo && midpoint < hi)
        range.setSkewForCentre(midpoint);
    // Only crossover frequencies use a skew. All signed imager controls have a true linear centre.
    return std::make_unique<AudioParameterFloat>(ParameterID{id, 1}, name, range, def,
                                                 AudioParameterFloatAttributes{}.withLabel(unit));
}
AudioProcessorValueTreeState::ParameterLayout layout()
{
    AudioProcessorValueTreeState::ParameterLayout l;
    auto splits = std::make_unique<AudioProcessorParameterGroup>("crossovers", "Crossovers", " / ");
    for (int i = 0; i < 3; ++i)
        splits->addChild(number("cross" + String(i + 1), "Crossover " + String(i + 1), minimum[i], maximum[i],
                                initial[i], 1, "Hz", initial[i]));
    l.add(std::move(splits));
    for (int i = 0; i < 4; ++i)
    {
        auto n = String(names[i]);
        auto group = std::make_unique<AudioProcessorParameterGroup>("region" + String(i + 1), n, " / ");
        group->addChild(number(bandID(i, "Width"), n + " width", -200, 200, 100, .1f, "%"));
        group->addChild(number(bandID(i, "Pan"), n + " pan", -100, 100, 0, .1f, "%"));
        group->addChild(number(bandID(i, "Generate"), n + " generated side", 0, 100, 0, .1f, "%"));
        group->addChild(number(bandID(i, "Recover"), n + " signed side recovery", -100, 100, 0, .1f, "%"));
        group->addChild(
            std::make_unique<DiscreteSwitch>(ParameterID{bandID(i, "Bypass"), 1}, n + " bypass", false));
        group->addChild(
            std::make_unique<DiscreteSwitch>(ParameterID{bandID(i, "Solo"), 1}, n + " solo", false));
        l.add(std::move(group));
    }
    l.add(number("outputDb", "Output trim", -18, 18, 0, .1f, "dB"));
    l.add(std::make_unique<AudioParameterChoice>(
        ParameterID{"monitor", 1}, "Monitor",
        StringArray{"Program", "Side", "Generated side", "Difference"}, 0));
    l.add(std::make_unique<AudioParameterFloat>(
        ParameterID{"bassSideGuard", 2}, "Bass side guard", NormalisableRange<float>{0.f,100.f,.1f},0.f,
        AudioParameterFloatAttributes{}.withLabel("%").withStringFromValueFunction([](float percent,int) {
            return percent == 0.f ? String("Off") : String(percent,1) + "%";
        })));
    return l;
}
struct Ref
{
    RangedAudioParameter *parameter = nullptr;
    std::atomic<float> *raw = nullptr;
    float unitsPerStep = 1;
    void bind(AudioProcessorValueTreeState &state, const String &id)
    {
        parameter = state.getParameter(id);
        raw = state.getRawParameterValue(id);
        unitsPerStep = 1.f / parameter->getNormalisableRange().interval;
    }
    float read() const noexcept
    {
        const float value = raw->load(std::memory_order_relaxed);
        // Hosts convert physical values to and from normalized float. Work on each parameter’s
        // declared physical grid so central detents and opaque state restores produce identical PCM.
        return std::round(value * unitsPerStep) / unitsPerStep;
    }
    void set(float v) const
    {
        const auto n = parameter->convertTo0to1(v);
        if (parameter->getValue() != n)
            parameter->setValueNotifyingHost(n);
    }
};
struct BandRefs
{
    Ref width, pan, generate, recover, bypass, solo;
};
float db(float amplitude)
{
    return Decibels::gainToDecibels(amplitude, -100.f);
}
float corr(double ll, double rr, double lr)
{
    return ll * rr > 1.e-24 ? float(std::clamp(lr / std::sqrt(ll * rr), -1., 1.)) : 0.f;
}
std::array<float, 3> ordered(std::array<float, 3> f, double rate)
{
    constexpr float gap = 1.1224620483f;
    float top = float(rate * .46);
    for (int i = 2; i >= 0; --i)
    {
        f[size_t(i)] = std::min(top, f[size_t(i)]);
        top = f[size_t(i)] / gap;
    }
    return f;
}
struct Coeff
{
    float width = 1, pan = 0, generate = 0, recover = 0;
    bool audible = true;
};
struct Weights
{
    std::array<float, 4> w{};
};
struct Energy
{
    double ll = 0, rr = 0, lr = 0;
};
int orderFor(double hz)
{
    return hz > 96000. ? 13 : hz > 48000. ? 12 : 11;
}
} // namespace

class Processor::Impl
{
  public:
    explicit Impl(AudioProcessorValueTreeState &state)
    {
        for (int i = 0; i < 3; ++i)
        {
            cross[i].bind(state, "cross" + String(i + 1));
            shownHz[i] = initial[i];
        }
        for (int i = 0; i < 4; ++i)
        {
            auto &p = bands[i];
            p.width.bind(state, bandID(i, "Width"));
            p.pan.bind(state, bandID(i, "Pan"));
            p.generate.bind(state, bandID(i, "Generate"));
            p.recover.bind(state, bandID(i, "Recover"));
            p.bypass.bind(state, bandID(i, "Bypass"));
            p.solo.bind(state, bandID(i, "Solo"));
            bandLevel[i] = -100.f;
        }
        gain.bind(state, "outputDb");
        listen.bind(state, "monitor");
        bassSideGuard.bind(state, "bassSideGuard");
        for (auto &a : peak)
            a = -100.f;
    }
    void prepare(double sampleRate)
    {
        rate = sampleRate;
        int order = orderFor(rate);
        length = 1 << order;
        hop = length / 4;
        windowLength = 3 * hop;
        ringMask = length * 2 - 1;
        splitFft = order >= 13;
        fft = std::make_unique<spectral::FrequencyFft>(splitFft ? order - 3 : order);
        if (splitFft)
        {
            chunks.resize(size_t(length));
            twiddles.resize(size_t(length));
            const int segment = length / 8;
            for (int lane = 0; lane < 8; ++lane)
                for (int k = 0; k < segment; ++k)
                    twiddles[size_t(lane * segment + k)] =
                        std::polar(1.f, float(-MathConstants<double>::twoPi * lane * k / length));
        }
        for (auto *v : {&historyL, &historyR})
            v->resize(size_t(length));
        for (auto *v : {&olaM, &olaS})
            v->resize(size_t(length * 2));
        for (auto *v : {&time, &spectrum, &processed})
            v->resize(size_t(length));
        windows.resize(size_t(windowLength));
        shapes.resize(size_t(length / 2 + 1));
        frequencyFourth.resize(shapes.size());
        phase.resize(shapes.size());
        for (int i = 0; i < windowLength; ++i)
            windows[size_t(i)] = float(std::sin(MathConstants<double>::pi * (i + .5) / windowLength));
        for (int k = 0; k <= length / 2; ++k)
        {
            double f = k * rate / length;
            double square = f * f;
            frequencyFourth[k] = float(square * square);
            // A frequency-dependent all-pass phase and 2.3 ms delay decorrelate the centre without adding
            // random state or changing its mono sum. Both absolute spectral endpoints remain real.
            const double a = MathConstants<double>::halfPi - 2. * std::atan(f / 540.) -
                             2. * std::atan(f / 2900.) - MathConstants<double>::twoPi * f * .0023;
            phase[k] = (k == 0 || k == length / 2) ? Complex{} : std::polar(1.f, float(a));
        }
        peakFall = float(std::exp(-1. / (.62 * rate)));
        correlDecay = std::exp(-1. / (.22 * rate));
        bandDecay = std::exp(-hop / (.16 * rate));
        guardAttack = -std::expm1(-hop / (.014 * rate));
        guardRelease = -std::expm1(-hop / (.085 * rate));
        scopeStride = std::max(1, int(std::lround(rate / 9600.)));
        trim.reset(rate, .015);
        difference.reset(rate, .015);
        reset();
    }
    void reset()
    {
        for (auto *v : {&historyL, &historyR, &olaM, &olaS})
            std::fill(v->begin(), v->end(), 0.f);
        at = 0;
        pos = 0;
        runningFrame = false;
        lastHz = {-1, -1, -1};
        trim.setCurrentAndTargetValue(Decibels::decibelsToGain(gain.read()));
        difference.setCurrentAndTargetValue(listen.read() == 3 ? 1.f : 0.f);
        globalEnergy = {};
        heldPeaks = {};
        averageEnergy = {};
        guardEnvelope = guardScale = 1.f;
        guardEnergy = {};
        frameGuard = false;
        scopeCount = scopeDecimate = 0;
        for (auto &v : peak)
            v.store(-100.f);
        overall.store(0.f);
        for (int i = 0; i < 4; ++i)
        {
            bandLevel[i].store(-100.f);
            bandCorr[i].store(0.f);
        }
        scopeValid.store(false, std::memory_order_release);
    }
    std::array<float, 3> crossValues() const
    {
        return ordered({cross[0].read(), cross[1].read(), cross[2].read()}, rate);
    }
    void beginFrame()
    {
        const auto hz = crossValues();
        const bool changed = hz != lastHz;
        if (changed)
        {
            lastHz = hz;
            for (int i = 0; i < 3; ++i)
            {
                const float x = hz[i] * hz[i];
                cutoffFourth[i] = x * x;
                shownHz[i].store(hz[i], std::memory_order_relaxed);
            }
        }
        needShape = changed || coldShapes;
        frameMeter = scopeRequested.load(std::memory_order_relaxed);
        frameMonitor = int(listen.read());
        bool solo = false;
        for (auto &b : bands)
            solo |= b.solo.read() >= .5f;
        bool changedTone = false;
        for (size_t i = 0; i < 4; ++i)
        {
            auto &c = coeff[i];
            auto &b = bands[i];
            c = {};
            if (b.bypass.read() < .5f)
            {
                const float width = b.width.read();
                c.width = std::abs(width - 100.f) < .0001f ? 1.f : width * .01f;
                c.pan = b.pan.read() * .01f;
                c.recover = b.recover.read() * .01f * std::max(0.f, 1.f - std::abs(c.width));
                c.generate = b.generate.read() * .01f;
            }
            c.audible = !solo || b.solo.read() >= .5f;
            changedTone |=
                !c.audible || c.width != 1.f || c.pan != 0.f || c.recover != 0.f || c.generate != 0.f;
        }
        const auto guardAmount = bassSideGuard.read() * .01f;
        frameGuard = guardAmount > 0.f && coeff[0].audible && bands[0].bypass.read() < .5f;
        if (!frameGuard) guardEnvelope = 1.f;
        guardScale = frameGuard ? 1.f + guardAmount * (guardEnvelope - 1.f) : 1.f;
        guardEnergy = {};
        runningFrame = changedTone || frameGuard || frameMeter || frameMonitor == 1 || frameMonitor == 2;
        if (!runningFrame)
        {
            coldShapes = true;
            return;
        }
        coldShapes = false;
        frameEnergy = {};
        if (splitFft)
            return;
        const int begin = int((at - windowLength) & (length - 1));
        for (int i = 0; i < windowLength; ++i)
        {
            int n = (begin + i) & (length - 1);
            float w = windows[i] * .5f;
            time[i] = {w * (historyL[n] + historyR[n]), w * (historyL[n] - historyR[n])};
        }
        std::fill(time.begin() + windowLength, time.end(), Complex{});
        fft->perform(time.data(), spectrum.data(), false);
    }
    void bins(int from, int to)
    {
        const Complex j{0, 1};
        for (int k = from; k < to; ++k)
        {
            if (needShape)
            {
                auto lp = [&](int i) { return cutoffFourth[i] / (cutoffFourth[i] + frequencyFourth[k]); };
                const float a = lp(0), b = lp(1), c = lp(2);
                shapes[k].w = {a, b - a, c - b, 1.f - c};
            }
            const int mirror = (length - k) & (length - 1);
            const auto a = spectrum[k], b = std::conj(spectrum[mirror]);
            const auto m = (a + b) * .5f, side = (a - b) * Complex(0, -.5f);
            // Accumulate changes around the untouched time-domain dry path. Unity coefficients generate
            // *exact* zero, independent of crossover movement and whether the scope editor is open.
            float cut = 0, sideDelta = 0, sideToMid = 0, midToSide = 0, generated = 0;
            for (int i = 0; i < 4; ++i)
            {
                const auto &c = coeff[i];
                float w = shapes[k].w[i];
                if (!c.audible)
                {
                    cut -= w;
                    sideDelta -= w;
                    continue;
                }
                const float remain = 1.f - std::abs(c.pan), g = remain * c.generate;
                const float d = remain * c.width - c.pan * c.recover;
                sideToMid += w * c.recover;
                const auto scaleSide = i == 0 ? guardScale : 1.f;
                if (scaleSide == 1.f)
                {
                    sideDelta += w * (d - 1.f);
                    midToSide -= w * c.pan;
                    generated += w * g;
                }
                else
                {
                    sideDelta += w * (scaleSide * d - 1.f);
                    midToSide -= w * (scaleSide * c.pan);
                    generated += w * (scaleSide * g);
                }
                const bool measureGuard = frameGuard && i == 0;
                if (frameMeter || measureGuard)
                {
                    const auto mid = w * (m + c.recover * side);
                    const auto rawSide = w * (d * side + (g * phase[k] - c.pan) * m);
                    const double scale = (k == 0 || k == length / 2) ? 1. : 2.;
                    if (measureGuard)
                    {
                        guardEnergy[0] += scale * std::norm(mid);
                        guardEnergy[1] += scale * std::norm(rawSide);
                    }
                    if (frameMeter)
                    {
                        const auto s = scaleSide == 1.f ? rawSide : scaleSide * rawSide;
                        const auto l = mid + s, r = mid - s;
                        frameEnergy[i].ll += scale * std::norm(l);
                        frameEnergy[i].rr += scale * std::norm(r);
                        frameEnergy[i].lr += scale * std::real(l * std::conj(r));
                    }
                }
            }
            const auto generatedSide = generated * phase[k] * m;
            auto dm = cut * m + sideToMid * side, ds = sideDelta * side + midToSide * m + generatedSide;
            if (frameMonitor == 1)
            {
                dm = side + ds - m;
                ds = -side;
            } // Listen to the modified Side through both speakers.
            if (frameMonitor == 2)
            {
                dm = generatedSide - m;
                ds = -side;
            }
            processed[k] = dm + j * ds;
            if (mirror != k)
                processed[mirror] = std::conj(dm) + j * std::conj(ds);
        }
    }
    void finishFrame()
    {
        if (frameGuard)
        {
            // Use the preceding complete spectrum for gain control. Overlap-add blends adjacent frame gains.
            const auto target = guardEnergy[1] > std::max(guardEnergy[0], 1.e-16)
                ? float(std::sqrt(guardEnergy[0] / guardEnergy[1])) : 1.f;
            if (std::abs(target - guardEnvelope) < 1.e-6f) guardEnvelope = target;
            else guardEnvelope += (target - guardEnvelope) * float(target < guardEnvelope ? guardAttack : guardRelease);
        }
        if (frameMeter)
            for (int i = 0; i < 4; ++i)
            {
                const auto &current = frameEnergy[i];
                auto &e = averageEnergy[i];
                e.ll = bandDecay * e.ll + (1. - bandDecay) * current.ll;
                e.rr = bandDecay * e.rr + (1. - bandDecay) * current.rr;
                e.lr = bandDecay * e.lr + (1. - bandDecay) * current.lr;
                const double mean = (e.ll + e.rr) / (double(length) * windowLength);
                bandLevel[i].store(db(float(std::sqrt(std::max(0., mean)))), std::memory_order_relaxed);
                bandCorr[i].store(corr(e.ll, e.rr, e.lr), std::memory_order_relaxed);
            }
    }
    void inverse()
    {
        fft->perform(processed.data(), time.data(), true);
        finishFrame();
    }
    void synthesis(int first, int last)
    {
        // Three square-root Hann overlaps sum to 3/2. Each frame's zero-padded fourth quarter
        // is processing time, so its first audible sample always arrives at exactly N frames.
        const auto start = at - pos + hop;
        for (int i = first; i < last; ++i)
        {
            const float w = windows[i] * (2.f / 3.f);
            const auto v = time[splitFft ? (i & 7) * (length / 8) + i / 8 : i];
            int dest = int((start + i) & ringMask);
            olaM[dest] += w * v.real();
            olaS[dest] += w * v.imag();
        }
    }
    // Eight decimated N/8 transforms and an eight-point butterfly exactly factor the full N-point
    // spectrum. The interleaved source remains available for one hop before the history ring wraps.
    template <bool inverseMode> static void butterfly(std::array<Complex, 8> &v) noexcept
    {
        std::swap(v[1], v[4]);
        std::swap(v[3], v[6]);
        for (int j = 0; j < 8; j += 2)
        {
            const auto a = v[j], b = v[j + 1];
            v[j] = a + b;
            v[j + 1] = a - b;
        }
        constexpr float sign = inverseMode ? 1.f : -1.f;
        for (int j = 0; j < 8; j += 4)
        {
            const auto a = v[j], b = v[j + 2], c = v[j + 1], t = v[j + 3];
            const Complex d{-sign * t.imag(), sign * t.real()};
            v[j] = a + b;
            v[j + 2] = a - b;
            v[j + 1] = c + d;
            v[j + 3] = c - d;
        }
        constexpr float h = .7071067811865475f;
        constexpr std::array<Complex, 4> rot{{{1, 0}, {h, sign * h}, {0, sign}, {-h, sign * h}}};
        for (int j = 0; j < 4; ++j)
        {
            const auto a = v[j], b = rot[j] * v[j + 4];
            v[j] = a + b;
            v[j + 4] = a - b;
        }
    }
    void gatherSplit(int first, int last)
    {
        const int begin = int((at - pos - windowLength) & (length - 1)), segment = length / 8;
        for (int i = first; i < last; ++i)
        {
            Complex sample{};
            if (i < windowLength)
            {
                const int n = (begin + i) & (length - 1);
                const float w = windows[i] * .5f;
                sample = {w * (historyL[n] + historyR[n]), w * (historyL[n] - historyR[n])};
            }
            chunks[size_t((i & 7) * segment + i / 8)] = sample;
        }
    }
    template <bool inverseMode> void combineSplit(int first, int last)
    {
        const int segment = length / 8;
        for (int k = first; k < last; ++k)
        {
            std::array<Complex, 8> v{};
            for (int j = 0; j < 8; ++j)
            {
                const size_t i = size_t(j * segment + k);
                if constexpr (inverseMode)
                    v[j] = processed[i];
                else
                    v[j] = time[i] * twiddles[i];
            }
            butterfly<inverseMode>(v);
            for (int j = 0; j < 8; ++j)
            {
                const size_t i = size_t(j * segment + k);
                if constexpr (inverseMode)
                    chunks[i] = .125f * v[j] * std::conj(twiddles[i]);
                else
                    spectrum[i] = v[j];
            }
        }
    }
    int splitEnd() const noexcept
    {
        const int quantum = hop / 8, stage = pos / quantum;
        if (stage == 1 || stage == 6)
        {
            const int slice = quantum / 8;
            return (pos / slice + 1) * slice;
        }
        return (stage + 1) * quantum;
    }
    void splitWork(int count)
    {
        const int quantum = hop / 8, stage = pos / quantum, offset = pos % quantum, segment = length / 8;
        auto part = [&](int total, int p) { return p * total / quantum; };
        if (stage == 0)
        {
            gatherSplit(part(length, offset), part(length, offset + count));
            return;
        }
        if (stage == 1 || stage == 6)
        {
            const int slice = quantum / 8;
            if (offset % slice == 0)
            {
                const int i = segment * (offset / slice);
                fft->perform(chunks.data() + i, time.data() + i, stage == 6);
            }
            return;
        }
        if (stage == 2)
        {
            combineSplit<false>(part(segment, offset), part(segment, offset + count));
            return;
        }
        if (stage == 3 || stage == 4)
        {
            const int p = pos - 3 * quantum, n = length / 2 + 1;
            bins(p * n / (quantum * 2), (p + count) * n / (quantum * 2));
            if (p + count == 2 * quantum)
                finishFrame();
            return;
        }
        if (stage == 5)
        {
            combineSplit<true>(part(segment, offset), part(segment, offset + count));
            return;
        }
        synthesis(part(windowLength, offset), part(windowLength, offset + count));
    }
    void scope(float l, float r)
    {
        if (++scopeDecimate < scopeStride)
            return;
        scopeDecimate = 0;
        scopeL[size_t(scopeCount)] = l;
        scopeR[size_t(scopeCount)] = r;
        if (++scopeCount < ScopeFrame::size)
            return;
        scopeCount = 0;
        scopeSequence.fetch_add(1, std::memory_order_acq_rel);
        for (size_t i = 0; i < scopeL.size(); ++i)
        {
            publishedL[i].store(scopeL[i], std::memory_order_relaxed);
            publishedR[i].store(scopeR[i], std::memory_order_relaxed);
        }
        scopeSequence.fetch_add(1, std::memory_order_release);
        scopeValid.store(true, std::memory_order_release);
    }
    void process(float *l, float *r, int n, bool monoInput, bool bypass)
    {
        trim.setTargetValue(Decibels::decibelsToGain(gain.read()));
        difference.setTargetValue(listen.read() == 3 ? 1.f : 0.f);
        bool meters = scopeRequested.load(std::memory_order_relaxed);
        if (!meters)
        {
            scopeCount = scopeDecimate = 0;
            scopeValid.store(false, std::memory_order_relaxed);
        }
        for (int offset = 0; offset < n;)
        {
            if (pos == 0)
                beginFrame();
            const bool second = pos >= hop / 2;
            const int end = splitFft && runningFrame ? splitEnd() : (second ? hop : hop / 2);
            const int count = std::min(n - offset, end - pos);
            if (runningFrame)
            {
                if (splitFft)
                    splitWork(count);
                else if (!second)
                    bins(pos * (length / 2 + 1) / (hop / 2), (pos + count) * (length / 2 + 1) / (hop / 2));
                else
                {
                    if (pos == hop / 2)
                        inverse();
                    synthesis((pos - hop / 2) * windowLength / (hop / 2),
                              (pos + count - hop / 2) * windowLength / (hop / 2));
                }
            }
            for (int t = 0; t < count; ++t)
            {
                int i = offset + t, idx = int(at & (length - 1)), outIdx = int(at & ringMask);
                const float a = l[i], b = monoInput ? a : r[i], dryL = historyL[idx], dryR = historyR[idx];
                historyL[idx] = a;
                historyR[idx] = b;
                const float dm = olaM[outIdx], ds = olaS[outIdx];
                olaM[outIdx] = olaS[outIdx] = 0.f;
                const float volume = trim.getNextValue(), diff = difference.getNextValue();
                float left = dryL, right = dryR;
                if (!bypass)
                {
                    left = (dryL + dm + ds) * volume - dryL * diff;
                    right = (dryR + dm - ds) * volume - dryR * diff;
                }
                if (!r)
                {
                    left = right = (left + right) * .5f;
                }
                l[i] = left;
                if (r)
                    r[i] = right;
                heldPeaks[0] = std::max(std::abs(left), heldPeaks[0] * peakFall);
                heldPeaks[1] = std::max(std::abs(right), heldPeaks[1] * peakFall);
                globalEnergy.ll = correlDecay * globalEnergy.ll + (1. - correlDecay) * double(left) * left;
                globalEnergy.rr = correlDecay * globalEnergy.rr + (1. - correlDecay) * double(right) * right;
                globalEnergy.lr = correlDecay * globalEnergy.lr + (1. - correlDecay) * double(left) * right;
                if (meters)
                    scope(left, right);
                ++at;
            }
            offset += count;
            pos += count;
            if (pos == hop)
                pos = 0;
        }
        peak[0].store(db(heldPeaks[0]), std::memory_order_relaxed);
        peak[1].store(db(heldPeaks[1]), std::memory_order_relaxed);
        overall.store(corr(globalEnergy.ll, globalEnergy.rr, globalEnergy.lr), std::memory_order_relaxed);
    }
    void apply(const Patch &p)
    {
        for (int i = 0; i < 3; ++i)
            cross[i].set(p.cross[i]);
        for (int i = 0; i < 4; ++i)
        {
            auto &b = bands[i];
            auto &f = p.band[i];
            b.width.set(f.width);
            b.pan.set(f.pan);
            b.generate.set(f.generate);
            b.recover.set(f.recover);
            b.bypass.set(f.bypass);
            b.solo.set(f.solo);
        }
        gain.set(p.gain);
        listen.set(float(p.monitor));
        bassSideGuard.set(p.bassSideGuard);
    }
    bool matches(const Patch &p) const
    {
        for (int i = 0; i < 3; ++i)
            if (std::abs(cross[i].read() - p.cross[i]) > .51f)
                return false;
        for (int i = 0; i < 4; ++i)
        {
            auto &b = bands[i];
            auto &f = p.band[i];
            if (std::abs(b.width.read() - f.width) > .051f || std::abs(b.pan.read() - f.pan) > .051f ||
                std::abs(b.generate.read() - f.generate) > .051f ||
                std::abs(b.recover.read() - f.recover) > .051f || (b.bypass.read() >= .5f) != f.bypass ||
                (b.solo.read() >= .5f) != f.solo)
                return false;
        }
        return std::abs(gain.read() - p.gain) < .051f && int(listen.read()) == p.monitor &&
               std::abs(bassSideGuard.read() - p.bassSideGuard) < .051f;
    }
    Ref gain, listen, bassSideGuard;
    std::array<Ref, 3> cross;
    std::array<BandRefs, 4> bands;
    std::atomic<int> program{0};
    double rate = 48000, correlDecay = 0, bandDecay = 0;
    double guardAttack = 0., guardRelease = 0.;
    std::array<double,2> guardEnergy{};
    float guardEnvelope = 1.f, guardScale = 1.f;
    bool frameGuard = false;
    int length = 0, hop = 0, windowLength = 0, ringMask = 0, pos = 0;
    std::int64_t at = 0;
    bool runningFrame = false, coldShapes = true, needShape = true, frameMeter = false;
    int frameMonitor = 0;
    std::array<Coeff, 4> coeff{};
    std::array<float, 3> lastHz{}, cutoffFourth{};
    std::vector<float> historyL, historyR, olaM, olaS, windows, frequencyFourth;
    std::vector<Complex> time, spectrum, processed, phase;
    std::vector<Weights> shapes;
    std::unique_ptr<spectral::FrequencyFft> fft;
    bool splitFft = false;
    std::vector<Complex> chunks, twiddles;
    SmoothedValue<float> trim, difference;
    std::array<float, 2> heldPeaks{};
    float peakFall = 0.f;
    Energy globalEnergy;
    std::array<Energy, 4> frameEnergy{}, averageEnergy{};
    std::array<std::atomic<float>, 4> bandLevel{}, bandCorr{};
    std::array<std::atomic<float>, 3> shownHz{};
    std::array<std::atomic<float>, 2> peak{};
    std::atomic<float> overall{0};
    std::atomic<bool> scopeRequested{false}, scopeValid{false};
    std::atomic<unsigned> scopeSequence{0};
    std::array<float, ScopeFrame::size> scopeL{}, scopeR{};
    std::array<std::atomic<float>, ScopeFrame::size> publishedL{}, publishedR{};
    int scopeCount = 0, scopeDecimate = 0, scopeStride = 1;
};
Processor::Processor()
    : AudioProcessor(BusesProperties()
                         .withInput("Input", AudioChannelSet::stereo(), true)
                         .withOutput("Output", AudioChannelSet::stereo(), true)),
      state(*this, nullptr, "PARALLAX", layout()), impl(std::make_unique<Impl>(state))
{
    setLatencySamples(2048);
}
Processor::~Processor() = default;
bool Processor::isBusesLayoutSupported(const BusesLayout &b) const
{
    auto in = b.getMainInputChannelSet(), out = b.getMainOutputChannelSet();
    return (in == AudioChannelSet::mono() || in == AudioChannelSet::stereo()) &&
           (out == AudioChannelSet::stereo() || (in == AudioChannelSet::mono() && out == in));
}
void Processor::prepareToPlay(double rate, int)
{
    if (!(rate >= 1000.) || !std::isfinite(rate))
        rate = 48000.;
    impl->prepare(rate);
    setLatencySamples(impl->length);
}
void Processor::reset()
{
    if (impl->length)
        impl->reset();
}
void Processor::releaseResources()
{
    reset();
}
void Processor::process(AudioBuffer<float> &b, bool bypass)
{
    ScopedNoDenormals quiet;
    if (b.getNumChannels() < 1 || b.getNumSamples() <= 0)
        return;
    if (!impl->length)
    {
        b.clear();
        return;
    }
    const bool stereo = getTotalNumOutputChannels() > 1 && b.getNumChannels() > 1;
    impl->process(b.getWritePointer(0), stereo ? b.getWritePointer(1) : nullptr, b.getNumSamples(),
                  getTotalNumInputChannels() == 1 || !stereo, bypass);
    for (int c = stereo ? 2 : 1; c < b.getNumChannels(); ++c)
        b.clear(c, 0, b.getNumSamples());
}
void Processor::processBlock(AudioBuffer<float> &b, MidiBuffer &)
{
    process(b, false);
}
void Processor::processBlockBypassed(AudioBuffer<float> &b, MidiBuffer &)
{
    process(b, true);
}
double Processor::getTailLengthSeconds() const
{
    return impl->windowLength / impl->rate;
}
int Processor::getNumPrograms()
{
    return int(presets().size());
}
int Processor::getCurrentProgram()
{
    return impl->program.load(std::memory_order_relaxed);
}
const String Processor::getProgramName(int i)
{
    return isPositiveAndBelow(i, getNumPrograms()) ? String(presets()[size_t(i)].name) : String{};
}
void Processor::setCurrentProgram(int i)
{
    if (!isPositiveAndBelow(i, getNumPrograms()))
        return;
    impl->apply(presets()[size_t(i)].patch);
    impl->program.store(i, std::memory_order_relaxed);
}
bool Processor::programIsEdited() const noexcept
{
    return !impl->matches(presets()[size_t(impl->program.load())].patch);
}
void Processor::getStateInformation(MemoryBlock &b)
{
    auto v = state.copyState();
    v.setProperty("program", getCurrentProgram(), nullptr);
    if (auto xml = v.createXml())
        copyXmlToBinary(*xml, b);
}
void Processor::setStateInformation(const void *data, int size)
{
    auto xml = getXmlFromBinary(data, size);
    if (!xml || !xml->hasTagName("PARALLAX"))
        return;
    auto v = ValueTree::fromXml(*xml);
    for (auto *p : getParameters())
        if (auto *id = dynamic_cast<AudioProcessorParameterWithID *>(p))
        {
            auto row = v.getChildWithProperty("id", id->paramID);
            if (!row.isValid() && id->paramID == "bassSideGuard")
            {
                row = ValueTree("PARAM");
                row.setProperty("id",id->paramID,nullptr);
                row.setProperty("value",0.f,nullptr);
                v.appendChild(row,nullptr);
            }
            if (!row.isValid())
                return;
            const String text = row["value"].toString().trim();
            auto characters = text.getCharPointer();
            const double value = CharacterFunctions::readDoubleValue(characters);
            auto *ranged = dynamic_cast<RangedAudioParameter *>(p);
            if (text.isEmpty() || !text.containsAnyOf("0123456789") || !characters.isEmpty() ||
                !std::isfinite(value) || !ranged)
                return;
            const auto range = ranged->getNormalisableRange();
            if (value < range.start - .001 || value > range.end + .001)
                return;
        }
    auto selected = jlimit(0, getNumPrograms() - 1, int(v.getProperty("program", 0)));
    state.replaceState(v);
    impl->program.store(selected, std::memory_order_relaxed);
}
AudioProcessorEditor *Processor::createEditor()
{
    return makeEditor(*this).release();
}
void Processor::getMeters(MeterFrame &m) const noexcept
{
    for (int i = 0; i < 3; ++i)
        m.crossoversHz[i] = impl->shownHz[i].load(std::memory_order_relaxed);
    for (int i = 0; i < 4; ++i)
    {
        m.bandDb[i] = impl->bandLevel[i].load(std::memory_order_relaxed);
        m.bandCorrelation[i] = impl->bandCorr[i].load(std::memory_order_relaxed);
    }
    m.peakDb = {impl->peak[0].load(std::memory_order_relaxed), impl->peak[1].load(std::memory_order_relaxed)};
    m.correlation = impl->overall.load(std::memory_order_relaxed);
}
void Processor::setScopeActive(bool yes) noexcept
{
    impl->scopeRequested.store(yes, std::memory_order_relaxed);
}
bool Processor::readScope(ScopeFrame &out) const noexcept
{
    if (!impl->scopeValid.load(std::memory_order_acquire) ||
        !impl->scopeRequested.load(std::memory_order_relaxed))
        return false;
    const unsigned start = impl->scopeSequence.load(std::memory_order_acquire);
    if (start & 1u)
        return false;
    ScopeFrame next;
    next.sequence = start;
    next.count = ScopeFrame::size;
    for (size_t i = 0; i < next.left.size(); ++i)
    {
        next.left[i] = impl->publishedL[i].load(std::memory_order_relaxed);
        next.right[i] = impl->publishedR[i].load(std::memory_order_relaxed);
    }
    std::atomic_thread_fence(std::memory_order_acquire);
    if (start != impl->scopeSequence.load(std::memory_order_relaxed))
        return false;
    out = next;
    return true;
}
} // namespace studio::parallax
