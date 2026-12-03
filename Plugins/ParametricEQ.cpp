#include "DiscreteSwitch.h"
#include "ParametricEQ.h"
#include "SpectralDynamics.h"
#include "ParametricLinear.h"
#include <algorithm>
#include <cmath>
#include <complex>

namespace studio::spectral
{
namespace
{
constexpr double pi = juce::MathConstants<double>::pi;
constexpr std::array<float, legacyBandCount> centres { 30, 85, 230, 620, 1650, 3850, 9000, 16500 };
constexpr std::array<Shape, legacyBandCount> shapes { Shape::highPass, Shape::lowShelf, Shape::bell, Shape::bell,
                                               Shape::bell, Shape::bell, Shape::highShelf, Shape::lowPass };

juce::NormalisableRange<float> logRange(float minimum, float maximum)
{
    return { minimum, maximum,
             [](float low, float high, float x) { return low * std::pow(high / low, x); },
             [](float low, float high, float value) { return std::log(value / low) / std::log(high / low); } };
}

juce::AudioProcessorValueTreeState::ParameterLayout makeLayout()
{
    using namespace juce;
    AudioProcessorValueTreeState::ParameterLayout layout;
    const auto types = shapeNames();
    const auto addFilter = [&](int i, int version) {
        const auto b = defaultBand(i);
        const auto prefix = "Band " + String(i + 1) + " ";
        const auto id = [i, version](const char *field) {
            return ParameterID(parameterID(i, field), version);
        };
        layout.add(std::make_unique<studio::DiscreteSwitch>(id("enabled"), prefix + "enabled", b.enabled));
        layout.add(
            std::make_unique<AudioParameterChoice>(id("shape"), prefix + "shape", types, int(b.shape)));
        layout.add(std::make_unique<AudioParameterFloat>(id("hz"), prefix + "frequency", logRange(20, 20000),
                                                         b.hz,
                                                         AudioParameterFloatAttributes().withLabel("Hz")));
        layout.add(std::make_unique<AudioParameterFloat>(id("gain"), prefix + "gain",
                                                         NormalisableRange<float>(-24, 24, .01f), b.gain,
                                                         AudioParameterFloatAttributes().withLabel("dB")));
        layout.add(std::make_unique<AudioParameterFloat>(id("q"), prefix + "Q", logRange(.2f, 12.f), b.q));
    };
    for (int i = 0; i < legacyBandCount; ++i)
        addFilter(i, 1);
    layout.add(std::make_unique<AudioParameterFloat>(ParameterID("output", 1), "Output trim",
                                                     NormalisableRange<float>(-24, 18, .01f), 0.f,
                                                     AudioParameterFloatAttributes().withLabel("dB")));
    // Append controls after the original 41 parameters: both their IDs and
    // their list positions are part of older hosts' automation contracts.
    const auto addDynamics = [&](int i, int version) {
        const auto defaults = defaultBand(i);
        const auto prefix = "Band " + String(i + 1) + " ";
        const auto id = [i, version](const char *field) {
            return ParameterID(parameterID(i, field), version);
        };
        layout.add(std::make_unique<AudioParameterChoice>(id("placement"), prefix + "placement",
                                                          placementNames(), 0));
        layout.add(std::make_unique<studio::DiscreteSwitch>(id("dynamic"), prefix + "dynamics", false));
        layout.add(std::make_unique<AudioParameterFloat>(
            id("threshold"), prefix + "threshold", NormalisableRange<float>(-72.f, 0.f, .1f),
            defaults.threshold, AudioParameterFloatAttributes().withLabel("dBFS")));
        layout.add(std::make_unique<AudioParameterFloat>(
            id("range"), prefix + "dynamic range", NormalisableRange<float>(-18.f, 18.f, .1f), defaults.range,
            AudioParameterFloatAttributes().withLabel("dB")));
        layout.add(std::make_unique<AudioParameterFloat>(id("attack"), prefix + "attack",
                                                         logRange(1.f, 250.f), defaults.attack,
                                                         AudioParameterFloatAttributes().withLabel("ms")));
        layout.add(std::make_unique<AudioParameterFloat>(id("release"), prefix + "release",
                                                         logRange(10.f, 2000.f), defaults.release,
                                                         AudioParameterFloatAttributes().withLabel("ms")));
        layout.add(std::make_unique<AudioParameterChoice>(id("key"), prefix + "detector source",
                                                          StringArray{"Internal", "External"}, 0));
    };
    for (int i = 0; i < legacyBandCount; ++i)
        addDynamics(i, 2);
    layout.add(std::make_unique<AudioParameterChoice>(
        ParameterID("phaseMode", 3), "Phase mode", StringArray{"Minimum phase", "Linear phase"}, 0,
        AudioParameterChoiceAttributes().withAutomatable(false)));
    layout.add(
        std::make_unique<AudioParameterChoice>(ParameterID("linearResolution", 4), "Linear phase resolution",
                                               StringArray{"Standard", "High", "Maximum"}, 0,
                                               AudioParameterChoiceAttributes().withAutomatable(false)));
    // Some hosts store automation by list position. Keep all 99 original positions fixed.
    for (int i = legacyBandCount; i < bandCount; ++i)
    {
        addFilter(i, 5);
        addDynamics(i, 5);
    }
    // Keep all original 291 parameter positions, including the two phase controls.
    layout.add(std::make_unique<AudioParameterChoice>(ParameterID("frequencyProcessing", 6),
                                                      "Frequency processing", StringArray{"Off", "On"}, 0,
                                                      AudioParameterChoiceAttributes().withAutomatable(false)));
    for (int i = 0; i < bandCount; ++i)
        layout.add(std::make_unique<AudioParameterChoice>(ParameterID(parameterID(i, "spectral"), 6),
                                                          "Band " + String(i + 1) + " processing",
                                                          StringArray{"Broadband", "Per frequency"}, 0));
    for (int i = 0; i < bandCount; ++i)
        layout.add(std::make_unique<AudioParameterFloat>(
            ParameterID(parameterID(i, "selectivity"), 6), "Band " + String(i + 1) + " selectivity",
            NormalisableRange<float>(0.f, 100.f, .1f), 65.f, AudioParameterFloatAttributes().withLabel("%")));
    for (int i = 0; i < bandCount; ++i)
        layout.add(std::make_unique<AudioParameterChoice>(ParameterID(parameterID(i, "relative"), 6),
                                                          "Band " + String(i + 1) + " frequency detector",
                                                          StringArray{"Absolute", "Relative"}, 0));
    return layout;
}

// The two integrators implement a topology-preserving state-variable filter.
// Each response uses the same states. Mixing its direct, band-pass and low-pass
// outputs permits continuous transitions between all five shapes.
struct Design
{
    double g = 1, k = 1, direct = 1, band = 0, low = 0;
};

Design design(const Band& b, double rate) noexcept
{
    const auto hz = juce::jlimit(1., rate * .475, double(b.hz));
    auto g = std::tan(pi * hz / rate);
    const auto k = 1. / juce::jlimit(.2, 12., double(b.q));
    const auto a = std::pow(10., double(b.gain) / 40.);
    if (!b.enabled) return { g, k, 1., 0., 0. };
    switch (b.shape)
    {
        case Shape::highPass:  return { g, k, 1., -k, -1. };
        case Shape::lowShelf:  return { g / std::sqrt(a), k, 1., k * (a - 1.), a * a - 1. };
        case Shape::bell:      return { g, k / a, 1., (k / a) * (a * a - 1.), 0. };
        case Shape::highShelf: return { g * std::sqrt(a), k, a * a, k * (1. - a) * a, 1. - a * a };
        case Shape::lowPass:   return { g, k, 0., 0., 1. };
    }
    return {};
}

struct Coefficients
{
    std::array<double, 6> v { 1, 0, 0, 1, 0, 0 };
    explicit Coefficients(const Design& d)
    {
        const double a1 = 1. / (1. + d.g * (d.g + d.k));
        v = { a1, d.g * a1, d.g * d.g * a1, d.direct, d.band, d.low };
    }
    Coefficients() = default;
};

struct Filter
{
    Coefficients current, target, increment;
    int remaining = 0;
    double ic1[2] {}, ic2[2] {};

    void set(const Design& d, int samples, bool snap)
    {
        target = Coefficients(d);
        remaining = snap ? 0 : juce::jmax(1, samples);
        if (snap) current = target;
        else for (size_t i = 0; i < current.v.size(); ++i)
            increment.v[i] = (target.v[i] - current.v[i]) / remaining;
    }
    void advance() noexcept
    {
        if (remaining <= 0) return;
        for (size_t j = 0; j < current.v.size(); ++j) current.v[j] += increment.v[j];
        if (--remaining == 0) current = target;
    }

    float sample(double x, int channel) noexcept
    {
        const auto& c = current.v;
        const auto v3 = x - ic2[channel];
        const auto v1 = c[0] * ic1[channel] + c[1] * v3;
        const auto v2 = ic2[channel] + c[1] * ic1[channel] + c[2] * v3;
        ic1[channel] = 2. * v1 - ic1[channel];
        ic2[channel] = 2. * v2 - ic2[channel];
        return float(c[3] * x + c[4] * v1 + c[5] * v2);
    }
};

// Filter the physical channels independently and project only the wet-minus-dry
// signal. This is equivalent to a matched M/S encode, filter, and decode, and
// keeps filter memory continuous when a host automates the placement.
std::array<float, 4> projection(Placement p) noexcept
{
    switch (p)
    {
        case Placement::left:  return {1, 0, 0, 1};
        case Placement::right: return {0, 0, 1, 0};
        case Placement::mid:   return {.5f, .5f, .5f, 1};
        case Placement::side:  return {.5f, -.5f, .5f, 0};
        default:               return {1, 0, 1, 1};
    }
}

struct ListeningFilter
{
    Filter region;
    std::array<juce::SmoothedValue<float>,4> matrix;
    Band saved{};
    void isolate(detail::MonitorFade::Stereo& signal,bool stereo,int count,const Band& b,double rate,int ramp,bool start) noexcept
    {
        if(start)region={};
        if(start || saved.shape!=b.shape || saved.hz!=b.hz || saved.q!=b.q)
        {
            const auto g=std::tan(pi*std::clamp(double(b.hz),1.,rate*.475)/rate);
            const auto k=1./std::clamp(double(b.q),.2,12.);
            Design d{g,k,0,k,0};
            if(b.shape==Shape::highPass || b.shape==Shape::lowShelf)d={g,k,0,0,1};
            if(b.shape==Shape::lowPass || b.shape==Shape::highShelf)d={g,k,1,-k,-1};
            region.set(d,ramp,start);
        }
        if(start || saved.placement!=b.placement)
        {
            const auto weights=projection(b.placement);
            for(size_t k=0;k<matrix.size();++k)
                if(start){matrix[k].reset(rate,.012);matrix[k].setCurrentAndTargetValue(weights[k]);}
                else matrix[k].setTargetValue(weights[k]);
        }
        saved=b;
        for(int i=0;i<count;++i)
        {
            region.advance();
            const float l=region.sample(signal[0][(size_t)i],0);
            const float ll=matrix[0].getNextValue(),cross=matrix[1].getNextValue();
            const float rr=matrix[2].getNextValue(),mono=matrix[3].getNextValue();
            if(stereo)
            {
                const float r=region.sample(signal[1][(size_t)i],1);
                signal[0][(size_t)i]=ll*l+cross*r;signal[1][(size_t)i]=rr*r+cross*l;
            }
            else signal[0][(size_t)i]=mono*l;
        }
    }
};

struct BandEngine
{
    Filter audio, detector;
    Band settings;
    std::array<juce::SmoothedValue<float>, 4> matrix;
    int quantum = 24, collected = 0;
    double sampleRate = 48000., sums[2] {}, power = 0, rmsPole = 0, attackPole = 0, releasePole = 0;
    float movement = 0, level = -120;
    bool measuring = false,dormant=false;
    bool louderRight=false;
    float keyBlend=0,blendPole=1;


    void configure(const Band& b, double rate, int ramp, bool reset)
    {
        if (!reset && settings == b) return;
        sampleRate = rate;
        quantum = std::max(1, int(std::lround(rate * .0005)));
        const bool active = b.enabled && b.dynamic && !isCut(b.shape);
        const bool newDetector = reset || b.external != settings.external || active != measuring;
        if (newDetector)
        {
            detector = {}; collected = 0; sums[0] = sums[1] = power = 0;
            louderRight=false;keyBlend=0;blendPole=float(1.-std::exp(-1./(.003*rate)));
            movement = 0; level = -120;
        }
        if (reset || settings.placement != b.placement)
        {
            const auto weights = projection(b.placement);
            for (size_t k = 0; k < matrix.size(); ++k)
            {
                if (reset) { matrix[k].reset(rate, .012); matrix[k].setCurrentAndTargetValue(weights[k]); }
                else matrix[k].setTargetValue(weights[k]);
            }
        }
        const bool tuning = reset || settings.hz != b.hz || settings.q != b.q || settings.shape != b.shape;
        if (active && (newDetector || tuning))
        {
            const double g = std::tan(pi * std::clamp(double(b.hz), 1., rate * .475) / rate);
            const double k = b.shape == Shape::bell ? 1. / std::clamp(double(b.q), .2, 12.) : std::sqrt(2.);
            Design d {g, k, 0, k, 0};   // unity-gain bandpass at the bell centre
            if (b.shape == Shape::lowShelf) d = {g, k, 0, 0, 1};
            if (b.shape == Shape::highShelf) d = {g, k, 1, -k, -1};
            detector.set(d, ramp, newDetector);
        }
        if (active)
        {
            const auto blockTime = quantum / rate;
            rmsPole = std::exp(-blockTime / .008);
            attackPole = std::exp(-blockTime / (.001 * b.attack));
            releasePole = std::exp(-blockTime / (.001 * b.release));
        }
        if (tuning || newDetector || settings.gain != b.gain || settings.enabled != b.enabled)
        {
            auto target = b; target.gain += active ? movement : 0;
            audio.set(design(target, rate), ramp, reset);
        }
        settings = b; measuring = active;
    }

    void detect(float left, float right, bool hasRight,float* listenL,float* listenR) noexcept
    {
        detector.advance();
        const auto l = detector.sample(left, 0);
        const auto r = hasRight ? detector.sample(right, 1) : l;
        double a = l, b = r;
        if (!settings.external)
        {
            switch (settings.placement)
            {
                case Placement::left:  b = a; break;
                case Placement::right: a = b = hasRight ? r : 0; break;
                case Placement::mid:   a = b = (l + r) * .5; break;
                case Placement::side:  a = b = (l - r) * .5; break;
                default: break;
            }
        }
        if(listenL)
        {
            if(settings.external)
            {
                if(!listenR && hasRight)
                {
                    keyBlend+=blendPole*((louderRight?1.f:0.f)-keyBlend);
                    *listenL=l+keyBlend*(r-l);
                }
                else *listenL=l;
                if(listenR)*listenR=r;
            }
            else
            {
                *listenL=(float)a;
                if(listenR)
                {
                    if(settings.placement==Placement::right)*listenL=0;
                    *listenR=settings.placement==Placement::left?0.f:settings.placement==Placement::side?-(float)b:(float)b;
                }
            }
        }
        sums[0] += a * a; sums[1] += b * b;
        if (++collected < quantum) return;
        if(listenL && !listenR && settings.external && hasRight)
        {
            if(sums[1]>1.1*sums[0])louderRight=true;
            else if(sums[0]>1.1*sums[1])louderRight=false;
        }
        const double energy = std::max(sums[0], sums[1]) / collected;
        power = energy + rmsPole * (power - energy);
        level = float(10. * std::log10(std::max(1.e-12, power)));
        const auto over = std::max(0.f, level - settings.threshold);
        const auto target = std::copysign(std::min(over, std::abs(settings.range)), settings.range);
        const double pole = std::abs(target) > std::abs(movement) ? attackPole : releasePole;
        const auto next = float(target + pole * (movement - target));
        if (std::abs(next - movement) > .00001f || (target == 0 && movement != 0))
        {
            movement = std::abs(next - target) < .0001f ? target : next;
            auto bnd = settings; bnd.gain += movement;
            audio.set(design(bnd, sampleRate), std::max(quantum, audio.remaining), false);
        }
        collected = 0; sums[0] = sums[1] = 0;
    }

    void process(float* l, float* r, int n, const float* keyL, const float* keyR,float* cueL=nullptr,float* cueR=nullptr) noexcept
    {
        if (!measuring && settings.placement == Placement::stereo && !matrix[0].isSmoothing()
            && !matrix[1].isSmoothing() && !matrix[2].isSmoothing() && !matrix[3].isSmoothing())
        {
            for (int i = 0; i < n; ++i)
            {
                audio.advance(); l[i] = audio.sample(l[i], 0);
                if (r) r[i] = audio.sample(r[i], 1);
            }
            return;
        }
        for (int i = 0; i < n; ++i)
        {
            const float dryL = l[i], dryR = r ? r[i] : 0.f;
            if (measuring)
            {
                if (settings.external) detect(keyL ? keyL[i] : 0.f, keyR ? keyR[i] : 0.f, keyR != nullptr,cueL?cueL+i:nullptr,cueR?cueR+i:nullptr);
                else detect(dryL,dryR,r!=nullptr,cueL?cueL+i:nullptr,cueR?cueR+i:nullptr);
            }
            audio.advance();
            const float dl = audio.sample(dryL, 0) - dryL;
            const float ll = matrix[0].getNextValue(), cross = matrix[1].getNextValue();
            const float rr = matrix[2].getNextValue(), mono = matrix[3].getNextValue();
            if (r)
            {
                const float dr = audio.sample(dryR, 1) - dryR;
                l[i] = dryL + ll * dl + cross * dr;
                r[i] = dryR + rr * dr + cross * dl;
            }
            else l[i] = dryL + mono * dl;
        }
    }
};

struct Controls
{
    std::atomic<float> *enabled, *shape, *hz, *gain, *q, *placement, *dynamic, *external, *threshold, *range, *attack, *release, *spectral, *relative, *selectivity;
    Band read() const noexcept
    {
        constexpr auto order = std::memory_order_relaxed;
        return { enabled->load(order) >= .5f, Shape(juce::jlimit(0, 4, juce::roundToInt(shape->load(order)))),
                 hz->load(order), gain->load(order), q->load(order),
                 Placement(juce::jlimit(0, 4, juce::roundToInt(placement->load(order)))),
                 dynamic->load(order) >= .5f, external->load(order) >= .5f, threshold->load(order),
                 range->load(order), attack->load(order), release->load(order),spectral->load(order)>=.5f,relative->load(order)>=.5f,selectivity->load(order) };
    }
};
}

juce::String parameterID(int band, const char* field) { return "band" + juce::String(band + 1) + "_" + field; }
juce::StringArray placementNames() { return { "Stereo", "Left", "Right", "Mid", "Side" }; }
juce::StringArray shapeNames() { return { "High-pass", "Low shelf", "Bell", "High shelf", "Low-pass" }; }
Band defaultBand(int i)
{
    if (!juce::isPositiveAndBelow(i, legacyBandCount))
        return { false, Shape::bell, 1000.f, 0.f, 1.f };
    return { !isCut(shapes[size_t(i)]), shapes[size_t(i)], centres[size_t(i)], 0.f,
             shapes[size_t(i)] == Shape::bell ? 1.f : float(std::sqrt(.5)) };
}

namespace
{
using Complex = std::complex<double>;
Complex transfer(const Band& b, double hz, double rate) noexcept
{
    if (!b.enabled || (!isCut(b.shape) && std::abs(b.gain) < 1.e-7f)) return {1., 0.};
    const auto d = design(b, rate);
    const double w = std::tan(pi * juce::jlimit(0., .499 * rate, hz) / rate) / d.g;
    const Complex den(1. - w * w, d.k * w);
    return (d.direct * den + Complex(d.low, d.band * w)) / den;
}
float magnitudeDb(Complex z) { return float(10. * std::log10(std::max(1.e-18, std::norm(z)))); }
}

float responseDb(const Band& b, double hz, double rate) noexcept { return magnitudeDb(transfer(b, hz, rate)); }

namespace
{
std::array<Complex, 2> stereoTransfer(const std::array<Band, bandCount>& bands, double hz, double rate,
                                      bool midSide, bool linearPhase) noexcept
{
    // Cascading the 2x2 transfer matrices preserves cross terms when a session
    // mixes L/R and M/S placements. The graph shows direct transfer in each axis.
    Complex a = 1., b = 0., c = 0., d = 1.;
    for (const auto& band : bands)
    {
        auto h = transfer(band, hz, rate);
        if (linearPhase)
            h = std::abs(h);
        if (h == Complex(1.))
            continue;
        auto weights = projection(band.placement);
        const Complex delta = h - 1., ll = 1. + delta * double(weights[0]), lr = delta * double(weights[1]),
                      rr = 1. + delta * double(weights[2]);
        const auto na = ll * a + lr * c, nb = ll * b + lr * d;
        c = lr * a + rr * c;
        d = lr * b + rr * d;
        a = na;
        b = nb;
    }
    if (midSide)
        return {.5 * (a + b + c + d), .5 * (a - b - c + d)};
    return {a, d};
}

// Real DFT of the actual tapered symmetric window. Interpolating the designed
// frequency samples through it predicts the audible finite-aperture response.
double cosineSum(int first, int last, double angle) noexcept
{
    const int count = last - first + 1;
    const double den = std::sin(.5 * angle);
    return std::abs(den) < 1.e-12 ? double(count)
                                  : std::cos(.5 * (first + last) * angle) * std::sin(.5 * count * angle) / den;
}
double windowTransform(double angle, int radius) noexcept
{
    const int flat = 3 * radius / 4;
    const double beta = 4. * pi / radius;
    return 1. + 2. * cosineSum(1, flat, angle) + cosineSum(flat + 1, radius, angle) -
           .5 * (cosineSum(flat + 1, radius, angle + beta) + cosineSum(flat + 1, radius, angle - beta));
}
} // namespace
std::array<float, 2> stereoResponseDb(const std::array<Band, bandCount>& bands, double hz, double rate, bool ms,
                                      bool linear) noexcept
{
    const auto response = stereoTransfer(bands, hz, rate, ms, linear);
    return {magnitudeDb(response[0]), magnitudeDb(response[1])};
}
std::array<float, 2> linearCurveDb(const std::array<Band, bandCount>& bands, double hz, double rate, bool ms,
                                   int latency, int taps) noexcept
{
    if (latency <= 0 || taps < 3 || rate <= 0.)
        return stereoResponseDb(bands, hz, rate, ms, true);
    const int size = 2 * latency, radius = (taps - 1) / 2;
    const double centre = hz * size / rate;
    // Above 100 bins even the narrowest supported Q spans several design bins.
    // Limit the extra display work to the bass frequencies where it is visible.
    if (centre >= 100.)
        return stereoResponseDb(bands, hz, rate, ms, true);
    const int closest = juce::roundToInt(centre);
    std::array<double, 2> sum{};
    double weightSum = 0.;
    for (int k = closest - 24; k <= closest + 24; ++k)
    {
        const auto weight = windowTransform(2. * pi * (centre - k) / size, radius) / size;
        const auto bin = stereoTransfer(bands, std::abs(k) * rate / size, rate, ms, true);
        sum[0] += weight * bin[0].real();
        sum[1] += weight * bin[1].real();
        weightSum += weight;
    }
    return {magnitudeDb(sum[0] / weightSum), magnitudeDb(sum[1] / weightSum)};
}

namespace
{
// The STFT supplies original programme and key aligned to its own output. When
// a linear EQ follows it, retain those four planes over the additional FIR
// delay. This storage is prepared only for a combined tier, off the callback.
struct FrequencyCueDelay
{
    std::vector<std::array<float, 4>> history;
    size_t head = 0, valid = 0;
    void prepare(int delay)
    {
        history.resize(size_t(delay));
        reset();
    }
    void reset() noexcept { head = valid = 0; }
    void align(std::array<std::array<float, detail::MonitorFade::capacity>, 4> &taps, int n) noexcept
    {
        const auto size = history.size();
        if (!size)
            return;
        for (int i = 0; i < n; ++i)
        {
            auto &cell = history[head];
            for (size_t ch = 0; ch < 4; ++ch)
            {
                auto &sample = taps[ch][size_t(i)];
                const float old = valid >= size ? cell[ch] : 0.f;
                cell[ch] = sample;
                sample = old;
            }
            valid = std::min(size, valid + 1);
            if (++head == size)
                head = 0;
        }
    }
};
struct FrequencyStage
{
    SpectralDynamics dynamics;
    double rate = 0.;
    SpectralDynamicsConfig settings;
    std::array<std::array<float, detail::MonitorFade::capacity>, 4> aligned{};
    float keyMix = 0;
    double keyEnergy[2]{};
    void reset()
    {
        dynamics.reset();
        keyMix = 0;
        keyEnergy[0] = keyEnergy[1] = 0.;
    }
    void listen(detail::MonitorFade::Stereo &target, int n, bool stereo, bool useKey, int keyChannels) noexcept
    {
        const auto which = useKey ? 2u : 0u;
        if (!stereo && useKey && keyChannels == 2)
        {
            // A mono monitor can only present one physical key channel. Follow
            // its louder energy with a short crossfade; opposing stereo keys
            // do not disappear into an unconditional mono sum.
            const float pole = float(1. - std::exp(-1. / (.003 * rate)));
            for (int i = 0; i < n; ++i)
            {
                const float a = aligned[2][size_t(i)], b = aligned[3][size_t(i)];
                keyEnergy[0] += pole * (double(a) * a - keyEnergy[0]);
                keyEnergy[1] += pole * (double(b) * b - keyEnergy[1]);
                keyMix += pole * ((keyEnergy[1] > keyEnergy[0] ? 1.f : 0.f) - keyMix);
                target[0][size_t(i)] = a + keyMix * (b - a);
            }
            return;
        }
        std::copy_n(aligned[which].data(), n, target[0].data());
        if (stereo)
            std::copy_n(aligned[which + 1].data(), n, target[1].data());
    }
};
constexpr int firMask = 3, frequencyBit = 4;
} // namespace
struct Processor::Impl
{
    detail::MonitorFade monitor;
    ListeningFilter listeningFilter;
    std::array<Controls, bandCount> controls {};
    std::array<BandEngine, bandCount> filters {};
    std::array<std::atomic<float>, bandCount> motion {}, detectorMeters {};
    std::atomic<int> keyChannels { 0 };
    std::atomic<float>* trim = nullptr;
    juce::SmoothedValue<float> output;
    float lastTrim = 0;
    double rate = 48000;
    int ramp = 576;

    struct Tier
    {
        std::unique_ptr<LinearPhaseEQ> engine;
        std::unique_ptr<FrequencyCueDelay> frequencyCues;
        double rate = 0.;
    };
    std::array<Tier, 3> tiers;
    std::unique_ptr<FrequencyStage> frequency;
    std::atomic<float>* frequencyParameter=nullptr;
    std::atomic<int> requestedMotionBand{-1},frequencyDelay{0};
    std::atomic<bool> requestedFrequency{false};
    bool renderingFrequency=false;
    std::recursive_mutex setupMutex;
    bool hostPrepared = false;
    LinearSettings settings{};
    std::array<Band, bandCount> cached{};
    bool settingsReady = false;
    int renderingStage = 0;
    std::atomic<float>* phaseMode = nullptr;
    std::atomic<float>* resolution = nullptr;
    std::atomic<bool> requestedLinear{false}, restoringState{false};
    std::atomic<size_t> activeBytes{0};
    std::atomic<int> requestedResolution{0}, activeStage{0};
    std::atomic<int> linearDelay{0}, taps{0}, hop{0}, controlHop{0};

    const LinearSettings& snapshot() noexcept
    {
        for(int i=0;i<bandCount;++i)
        {
            const auto idx=size_t(i);
            const auto b=controls[idx].read();
            auto& previous=cached[idx];
            if(settingsReady&&b.enabled==previous.enabled&&b.shape==previous.shape&&b.hz==previous.hz&&b.gain==previous.gain
               &&b.q==previous.q&&b.placement==previous.placement) continue;
            if (!b.enabled && i >= legacyBandCount)
            {
                settings[idx] = {};
                previous = b;
                continue;
            }
            auto target=b;
            if(std::abs(target.gain)<1.e-5f)target.gain=0.f;
            const auto d=design(target,rate);
            settings[idx]={d.g,d.k,d.direct,d.band,d.low,b.placement};
            previous=b;
        }
        settingsReady=true;
        return settings;
    }

    std::atomic<int> displayRate { 48000 };
    analysisDetail::SpectrumCapture spectrum;
};

Processor::Processor()
    : AudioProcessor(BusesProperties().withInput("Input", juce::AudioChannelSet::stereo(), true)
                                      .withInput("Sidechain", juce::AudioChannelSet::stereo(), false)
                                      .withOutput("Output", juce::AudioChannelSet::stereo(), true)),
      parameters(*this, nullptr, "SpectralEQ", makeLayout()), impl(std::make_unique<Impl>())
{
    for (int i = 0; i < bandCount; ++i)
    {
        auto raw = [&](const char* control) { return parameters.getRawParameterValue(parameterID(i, control)); };
        impl->controls[size_t(i)] = { raw("enabled"), raw("shape"), raw("hz"), raw("gain"), raw("q"),
                                      raw("placement"), raw("dynamic"), raw("key"), raw("threshold"), raw("range"), raw("attack"), raw("release"),raw("spectral"),raw("relative"),raw("selectivity") };
    }
    impl->trim = parameters.getRawParameterValue("output");
    impl->phaseMode = parameters.getRawParameterValue("phaseMode");
    impl->resolution = parameters.getRawParameterValue("linearResolution");
    impl->frequencyParameter=parameters.getRawParameterValue("frequencyProcessing");
    parameters.addParameterListener("frequencyProcessing",this);
    parameters.addParameterListener("phaseMode", this);
    parameters.addParameterListener("linearResolution", this);
    reset();
}
Processor::~Processor()
{
    parameters.removeParameterListener("frequencyProcessing",this);
    parameters.removeParameterListener("phaseMode", this);
    parameters.removeParameterListener("linearResolution", this);
    cancelPendingUpdate();
}

bool Processor::linearPhaseEnabled() const noexcept
{
    return (impl->activeStage.load(std::memory_order_acquire) & firMask) != 0;
}
bool Processor::frequencyProcessingEnabled() const noexcept
{
    return (impl->activeStage.load(std::memory_order_acquire) & frequencyBit) != 0;
}
int Processor::frequencyLatencySamples() const noexcept
{
    return frequencyProcessingEnabled() ? impl->frequencyDelay.load(std::memory_order_relaxed) : 0;
}
void Processor::requestMotionBand(int band) noexcept
{
    impl->requestedMotionBand.store(juce::isPositiveAndBelow(band, bandCount) ? band : -1,
                                    std::memory_order_release);
}
bool Processor::readMotionFrame(SpectralMotionFrame &frame) const noexcept
{
    return frequencyProcessingEnabled() && impl->frequency->dynamics.readMotionFrame(frame) &&
           frame.band == impl->requestedMotionBand.load(std::memory_order_acquire);
}
double Processor::getTailLengthSeconds() const
{
    const auto rate = std::max(1., currentRate());
    return (linearPhaseEnabled() ? std::max(.3, double(linearPhaseTaps()) / rate) : .3) +
           2. * frequencyLatencySamples() / rate;
}
int Processor::linearPhaseTaps() const noexcept
{
    return impl->taps.load(std::memory_order_relaxed);
}
size_t Processor::linearActiveBytes() const noexcept
{
    return impl->activeBytes.load(std::memory_order_relaxed);
}
int Processor::linearPhaseHop() const noexcept
{
    return impl->hop.load(std::memory_order_relaxed);
}
int Processor::linearAutomationHop() const noexcept
{
    return impl->controlHop.load(std::memory_order_relaxed);
}
unsigned Processor::lateLinearKernels() const noexcept
{
    int stage = impl->activeStage.load(std::memory_order_acquire) & firMask;
    return stage ? impl->tiers[size_t(stage - 1)].engine->missedDeadlines() : 0u;
}
void Processor::parameterChanged(const juce::String &id, float value)
{
    if (id == "frequencyProcessing")
        impl->requestedFrequency.store(value >= .5f, std::memory_order_release);
    else if (id == "phaseMode")
        impl->requestedLinear.store(value >= .5f, std::memory_order_release);
    else
        impl->requestedResolution.store(std::clamp(juce::roundToInt(value), 0, 2), std::memory_order_release);
    if (impl->restoringState.load(std::memory_order_acquire))
        return;
    auto *mm = juce::MessageManager::getInstanceWithoutCreating();
    if (mm && mm->isThisTheMessageThread())
        publishPhaseMode();
    else if (mm)
        triggerAsyncUpdate();
}
void Processor::handleAsyncUpdate()
{
    publishPhaseMode();
}
void Processor::publishPhaseMode()
{
    std::lock_guard<std::recursive_mutex> guard(impl->setupMutex);
    const bool enabled = impl->requestedLinear.load(std::memory_order_acquire) && impl->hostPrepared;
    const int tier = impl->requestedResolution.load(std::memory_order_acquire);
    const bool spectral = impl->hostPrepared && impl->requestedFrequency.load(std::memory_order_acquire);
    const int next = (enabled ? tier + 1 : 0) | (spectral ? frequencyBit : 0);
    if (spectral)
    {
        if (!impl->frequency)
            impl->frequency = std::make_unique<FrequencyStage>();
        auto &stage = *impl->frequency;
        if (stage.rate != impl->rate)
        {
            stage.dynamics.prepare(impl->rate);
            stage.rate = impl->rate;
        }
        impl->frequencyDelay.store(stage.dynamics.latency(), std::memory_order_relaxed);
    }
    size_t activeBytes = 0;
    if (enabled)
    {
        auto &context = impl->tiers[size_t(tier)];
        // Stable, separately owned contexts allow a live callback to finish
        // on the previous tier while the new plan is prepared off that thread.
        if (!context.engine)
            context.engine = std::make_unique<LinearPhaseEQ>();
        if (context.rate != impl->rate)
        {
            LinearSettings initial;
            for (int i = 0; i < bandCount; ++i)
            {
                auto b = band(i);
                if (std::abs(b.gain) < 1.e-5f)
                    b.gain = 0;
                const auto d = design(b, impl->rate);
                initial[size_t(i)] = {d.g, d.k, d.direct, d.band, d.low, b.placement};
            }
            context.engine->prepare(impl->rate, initial, getMainBusNumOutputChannels() == 1, tier);
            context.rate = impl->rate;
        }
        impl->linearDelay.store(context.engine->latency(), std::memory_order_release);
        impl->taps.store(context.engine->taps());
        impl->hop.store(context.engine->partitionHop());
        impl->controlHop.store(context.engine->controlHop());
        activeBytes = context.engine->storageBytes();
        if (spectral)
        {
            if (!context.frequencyCues)
                context.frequencyCues = std::make_unique<FrequencyCueDelay>();
            if (context.frequencyCues->history.size() != size_t(context.engine->latency()))
                context.frequencyCues->prepare(context.engine->latency());
        }
        context.engine->setActive(true);
    }
    else
    {
        impl->taps.store(0);
        impl->hop.store(0);
        impl->controlHop.store(0);
    }
    impl->activeBytes.store(activeBytes, std::memory_order_relaxed);
    const auto old = impl->activeStage.load(std::memory_order_acquire);
    setLatencySamples((enabled ? impl->linearDelay.load(std::memory_order_acquire) : 0) +
                      (spectral ? impl->frequencyDelay.load(std::memory_order_relaxed) : 0));
    impl->activeStage.store(next, std::memory_order_release);
    if ((old & firMask) && (old & firMask) != (next & firMask))
        impl->tiers[size_t((old & firMask) - 1)].engine->setActive(false);
}

bool Processor::isBusesLayoutSupported(const BusesLayout &layout) const
{
    const auto out = layout.getMainOutputChannelSet();
    const auto aux = layout.inputBuses.size() > 1 ? layout.inputBuses[1] : juce::AudioChannelSet::disabled();
    return out == layout.getMainInputChannelSet() && (out == juce::AudioChannelSet::mono() || out == juce::AudioChannelSet::stereo())
           && (aux.isDisabled() || aux == juce::AudioChannelSet::mono() || aux == juce::AudioChannelSet::stereo());
}
Band Processor::band(int i) const noexcept { return impl->controls[size_t(i)].read(); }
float Processor::trimDb() const noexcept { return impl->trim->load(std::memory_order_relaxed); }
double Processor::currentRate() const noexcept { return impl->displayRate.load(std::memory_order_relaxed); }
float Processor::gainMotion(int i) const noexcept { return impl->motion[size_t(i)].load(std::memory_order_relaxed); }
float Processor::detectorDb(int i) const noexcept { return impl->detectorMeters[size_t(i)].load(std::memory_order_relaxed); }
int Processor::externalChannels() const noexcept { return impl->keyChannels.load(std::memory_order_relaxed); }
void Processor::setMonitor(MonitorMode mode,int bandIndex) noexcept
{
    if(mode!=MonitorMode::off && mode!=MonitorMode::band && mode!=MonitorMode::detector && mode!=MonitorMode::difference)mode=MonitorMode::off;
    impl->monitor.request(mode,std::clamp(bandIndex,0,bandCount-1));
}
MonitorMode Processor::monitorMode() const noexcept {return impl->monitor.requestedMode();}
int Processor::monitorBand() const noexcept {return impl->monitor.requestedBand();}
void Processor::enableAnalyser(bool enabled) { impl->spectrum.enable(enabled); }
void Processor::releaseAnalyser() { impl->spectrum.enable(false); }
bool Processor::takeSpectrum(SpectrumFrame& frame) { return impl->spectrum.take(frame); }

void Processor::prepareToPlay(double sr, int)
{
    std::lock_guard<std::recursive_mutex> guard(impl->setupMutex);
    impl->hostPrepared = true;
    impl->rate = std::isfinite(sr) && sr > 0 ? std::clamp(sr, 1000., 768000.) : 48000.;
    impl->monitor.prepare(impl->rate);
    impl->keyChannels.store(getChannelCountOfBus(true, 1), std::memory_order_relaxed);
    impl->displayRate.store(juce::roundToInt(impl->rate), std::memory_order_relaxed);
    impl->ramp = juce::jmax(1, juce::roundToInt(.012 * impl->rate));
    impl->settingsReady = false;
    const int tier = std::clamp(juce::roundToInt(impl->resolution->load()), 0, 2);
    impl->requestedResolution.store(tier, std::memory_order_release);
    impl->requestedFrequency.store(impl->frequencyParameter->load() >= .5f, std::memory_order_release);
    if (impl->phaseMode->load() >= .5f)
        impl->tiers[size_t(tier)].rate = 0.;
    impl->requestedLinear.store(impl->phaseMode->load() >= .5f, std::memory_order_release);
    publishPhaseMode();
    reset();
}
void Processor::reset()
{
    impl->monitor.reset();
    for (int i = 0; i < bandCount; ++i)
    {
        auto &f = impl->filters[size_t(i)];
        f = {};
        auto b = band(i);
        if (b.spectral)
            b.dynamic = false;
        f.configure(b, impl->rate, impl->ramp, true);
        impl->motion[size_t(i)].store(0.f, std::memory_order_relaxed);
        impl->detectorMeters[size_t(i)].store(-120.f, std::memory_order_relaxed);
    }
    impl->lastTrim = trimDb();
    if ((linearPhaseEnabled() || frequencyProcessingEnabled()) && std::abs(impl->lastTrim) < 1.e-5f)
        impl->lastTrim = 0.f;
    impl->output.reset(impl->rate, .012);
    impl->output.setCurrentAndTargetValue(juce::Decibels::decibelsToGain(impl->lastTrim));
    impl->spectrum.reset();
    impl->settingsReady = false;
    const auto stage = impl->activeStage.load(std::memory_order_acquire);
    impl->renderingStage = stage & firMask;
    impl->renderingFrequency = (stage & frequencyBit) != 0;
    if (impl->renderingFrequency)
    {
        impl->frequency->reset();
        if (impl->renderingStage)
            impl->tiers[size_t(impl->renderingStage - 1)].frequencyCues->reset();
    }
    if (impl->renderingStage)
        impl->tiers[size_t(impl->renderingStage - 1)].engine->reset(
            juce::Decibels::decibelsToGain(impl->lastTrim));
}
void Processor::processBlock(juce::AudioBuffer<float> &audio, juce::MidiBuffer &)
{
    processAudio(audio, false);
}
void Processor::processBlockBypassed(juce::AudioBuffer<float> &audio, juce::MidiBuffer &)
{
    processAudio(audio, true);
}
void Processor::processAudio(juce::AudioBuffer<float> &audio, bool bypass)
{
    juce::ScopedNoDenormals quiet;
    if (audio.getNumChannels() == 0 || audio.getNumSamples() == 0)
        return;
    auto &monitor = impl->monitor;
    const bool permitted = !bypass && !isNonRealtime();
    const int state = impl->activeStage.load(std::memory_order_acquire);
    if ((impl->renderingStage | (impl->renderingFrequency ? frequencyBit : 0)) != state)
        reset();
    const auto monitorRequest = monitor.snapshot();
    if ((impl->renderingFrequency || (permitted && monitor.pending(monitorRequest))) &&
        audio.getNumSamples() > detail::MonitorFade::capacity)
    {
        for (int start = 0; start < audio.getNumSamples(); start += detail::MonitorFade::capacity)
        {
            const int n = std::min(detail::MonitorFade::capacity, audio.getNumSamples() - start);
            juce::AudioBuffer<float> slice(audio.getArrayOfWritePointers(), std::min(4, audio.getNumChannels()),
                                           start, n);
            processAudio(slice, bypass);
        }
        return;
    }
    const int main = std::min(getChannelCountOfBus(false, 0), audio.getNumChannels());
    if (main <= 0)
        return;
    float *left = audio.getWritePointer(0);
    float *right = main > 1 ? audio.getWritePointer(1) : nullptr;
    const int aux = getChannelCountOfBus(true, 1);
    const int offset = aux > 0 ? getChannelIndexInProcessBlockBuffer(true, 1, 0) : audio.getNumChannels();
    const int available = std::clamp(audio.getNumChannels() - offset, 0, aux);
    impl->keyChannels.store(available, std::memory_order_relaxed);
    const float *keyL = available > 0 ? audio.getReadPointer(offset) : nullptr;
    const float *keyR = available > 1 ? audio.getReadPointer(offset + 1) : nullptr;
    const int count = audio.getNumSamples();
    const bool listen = monitor.begin(permitted, monitorRequest);
    float *tapL = listen ? monitor.signal[0].data() : nullptr,
          *tapR = listen && right ? monitor.signal[1].data() : nullptr;
    const auto mode = monitor.mode();
    const auto selected = monitor.band();
    const auto selectedBand = listen ? band(selected) : Band{};
    const bool spectralDetector = listen && mode == MonitorMode::detector && selectedBand.spectral;
    const bool detectorActive = selectedBand.enabled && selectedBand.dynamic && !isCut(selectedBand.shape) &&
                                (selectedBand.spectral ? impl->renderingFrequency : !impl->renderingStage);
    const int firDelay =
        impl->renderingStage ? impl->tiers[size_t(impl->renderingStage - 1)].engine->latency() : 0;
    const int totalDelay = firDelay + (impl->renderingFrequency ? impl->frequency->dynamics.latency() : 0);
    const bool capturing = impl->spectrum.begin(left, right, keyL, keyR, count, impl->rate, totalDelay);
    if (listen && mode == MonitorMode::detector)
    {
        const int signature =
            int(selectedBand.placement) + 8 * (int(selectedBand.external) + 2 * available +
                                               8 * int(detectorActive) + 16 * int(selectedBand.spectral));
        monitor.detectorRoute(signature);
        std::fill_n(tapL, count, 0.f);
        if (tapR)
            std::fill_n(tapR, count, 0.f);
    }
    else if (listen && !impl->renderingStage && !impl->renderingFrequency)
    {
        std::copy_n(left, count, tapL);
        if (tapR)
            std::copy_n(right, count, tapR);
    }
    if (impl->renderingFrequency)
    {
        auto &stage = *impl->frequency;
        for (int i = 0; i < bandCount; ++i)
        {
            auto &b = stage.settings.bands[size_t(i)];
            b = band(i);
            stage.settings.relative[size_t(i)] = b.relative;
            b.dynamic = b.dynamic && b.spectral;
        }
        stage.settings.bypass = bypass;
        stage.dynamics.requestMotionBand(impl->requestedMotionBand.load(std::memory_order_acquire));
        auto &t = stage.aligned;
        stage.dynamics.process(left, right, count, keyL, keyR, stage.settings, t[0].data(), t[1].data(),
                               t[2].data(), t[3].data());
        if (impl->renderingStage)
            impl->tiers[size_t(impl->renderingStage - 1)].frequencyCues->align(t, count);
        else
        {
            // At this point the legacy dynamic detector's programme is also delayed by the STFT.
            keyL = available > 0 ? t[2].data() : nullptr;
            keyR = available > 1 ? t[3].data() : nullptr;
        }
        if (listen && (mode != MonitorMode::detector ||
                       (spectralDetector && detectorActive && (!selectedBand.external || available > 0))))
            stage.listen(monitor.signal, count, right != nullptr, spectralDetector && selectedBand.external,
                         available);
        for (int i = 0; i < bandCount; ++i)
        {
            const auto &b = stage.settings.bands[size_t(i)];
            if (!b.spectral && !impl->renderingStage)
                continue; // Its broadband follower publishes below.
            const bool active = b.spectral && b.enabled && b.dynamic && !isCut(b.shape) && !bypass &&
                                (!b.external || available > 0);
            impl->motion[size_t(i)].store(active ? stage.dynamics.bandMotion(i) : 0.f,
                                          std::memory_order_relaxed);
            impl->detectorMeters[size_t(i)].store(active ? stage.dynamics.bandDetectorDb(i) : -120.f,
                                                  std::memory_order_relaxed);
        }
    }
    const auto audition = [&] {
        if (!listen)
            return;
        if (mode == MonitorMode::band ||
            (spectralDetector && detectorActive && (!selectedBand.external || available > 0)))
        {
            auto region = selectedBand;
            // The per-bin external detector links the physical key channels. Internal
            // listening follows the band placement, including signed mid/side.
            if (spectralDetector && region.external)
                region.placement = Placement::stereo;
            impl->listeningFilter.isolate(monitor.signal, right != nullptr, count, region, impl->rate,
                                          impl->ramp, monitor.justEntered());
        }
        monitor.mixOutput(left, right, count);
    };
    const float rawTrim = trimDb();
    const float requestedTrim =
        (impl->renderingStage || impl->renderingFrequency) && std::abs(rawTrim) < 1.e-5f ? 0.f : rawTrim;
    if (requestedTrim != impl->lastTrim)
    {
        impl->lastTrim = requestedTrim;
        impl->output.setTargetValue(juce::Decibels::decibelsToGain(requestedTrim));
    }
    if (impl->renderingStage)
    {
        const auto &controls = impl->snapshot();
        impl->tiers[size_t(impl->renderingStage - 1)].engine->process(
            left, right, count, controls, impl->output, bypass, isNonRealtime(),
            (impl->renderingFrequency || mode == MonitorMode::detector) ? nullptr : tapL,
            (impl->renderingFrequency || mode == MonitorMode::detector) ? nullptr : tapR);
        if (capturing)
            impl->spectrum.end(left, right, count);
        audition();
        return;
    }
    if (bypass)
    {
        if (capturing)
            impl->spectrum.end(left, right, count);
        return;
    }
    for (int i = 0; i < bandCount; ++i)
    {
        auto &f = impl->filters[size_t(i)];
        if (i >= legacyBandCount && !f.settings.enabled && !f.audio.remaining &&
            impl->controls[(size_t)i].enabled->load(std::memory_order_relaxed) < .5f)
        {
            if (!f.dormant)
            {
                std::fill_n(f.audio.ic1, 2, 0.);
                std::fill_n(f.audio.ic2, 2, 0.);
                f.dormant = true;
            }
            continue;
        }
        f.dormant = false;
        auto b = band(i);
        if (b.spectral)
            b.dynamic = false; // Static shaping stays active even if its frequency detector is disarmed.
        f.configure(b, impl->rate, impl->ramp, false);
        const bool tap = listen && mode == MonitorMode::detector && !spectralDetector && i == selected;
        f.process(left, right, count, keyL, keyR, tap ? tapL : nullptr, tap ? tapR : nullptr);
        if (!b.spectral || !impl->renderingFrequency)
        {
            impl->motion[size_t(i)].store(f.movement, std::memory_order_relaxed);
            impl->detectorMeters[size_t(i)].store(f.level, std::memory_order_relaxed);
        }
    }
    for (int i = 0; i < count; ++i)
    {
        float gain = impl->output.getNextValue();
        left[i] *= gain;
        if (right)
            right[i] *= gain;
    }
    if (capturing)
        impl->spectrum.end(left, right, count);
    audition();
}
namespace
{
struct FactoryProgram
{
    const char *name;
    int focus;
};
constexpr FactoryProgram programmes[]{{"Neutral", 3},
                                      {"Vocal de-ess", 5},
                                      {"Bass control", 1},
                                      {"Stereo air", 6},
                                      {"Lead pocket / External key", 8},
                                      {"Overhead sheen", 5},
                                      {"Master / Center weight", 1},
                                      {"Keys / Tame the bell", 9},
                                      {"Spectral / Vocal resonance",8},
                                      {"Spectral / Voice-keyed pocket",8},
                                      {"Spectral / Overhead detail",11}};
template <typename Set> void configureProgram(int index, Set &&set)
{
    if (index == 1)
    {
        set(5, "hz", 6800);
        set(5, "q", 2.1f);
        set(5, "dynamic", 1);
        set(5, "threshold", -36);
        set(5, "range", -6);
        set(5, "attack", 3);
        set(5, "release", 90);
    }
    else if (index == 2)
    {
        set(1, "placement", float(int(Placement::mid)));
        set(1, "hz", 120);
        set(1, "dynamic", 1);
        set(1, "threshold", -26);
        set(1, "range", -4);
        set(1, "attack", 30);
        set(1, "release", 220);
    }
    else if (index == 3)
    {
        set(6, "placement", float(int(Placement::side)));
        set(6, "hz", 9200);
        set(6, "gain", 2);
        set(6, "dynamic", 1);
        set(6, "threshold", -32);
        set(6, "range", -3);
        set(6, "attack", 8);
        set(6, "release", 180);
    }
    else if (index == 4)
    {
        // A shared A4 partial in the Reed lead and Lantern pad prints from Tidal.
        set(8, "enabled", 1);
        set(8, "hz", 441.45f);
        set(8, "q", 1.4f);
        set(8, "dynamic", 1);
        set(8, "key", 1);
        set(8, "threshold", -40.2f);
        set(8, "range", -4);
    }
    else if (index == 5)
    {
        set(0, "enabled", 1);
        set(0, "hz", 45);
        set(5, "hz", 7900);
        set(5, "q", 2.6f);
        set(5, "dynamic", 1);
        set(5, "range", -3.5f);
        set(5, "threshold", -30);
        set(5, "attack", 4);
        set(5, "release", 110);
        set(6, "hz", 12500);
        set(6, "gain", .8f);
    }
    else if (index == 6)
    {
        set(1, "hz", 108);
        set(1, "gain", .6f);
        set(1, "placement", int(Placement::mid));
        set(8, "enabled", 1);
        set(8, "shape", int(Shape::lowShelf));
        set(8, "hz", 125);
        set(8, "q", .707f);
        set(8, "gain", -1.4f);
        set(8, "placement", int(Placement::side));
        set(6, "hz", 11000);
        set(6, "gain", .55f);
    }
    else if (index == 7)
    {
        set(3, "hz", 270);
        set(3, "q", 1.25f);
        set(3, "gain", -1.2f);
        set(9, "enabled", 1);
        set(9, "hz", 2700);
        set(9, "q", 2.8f);
        set(9, "dynamic", 1);
        set(9, "threshold", -32);
        set(9, "range", -3);
        set(9, "attack", 8);
        set(9, "release", 145);
    }
    else if (index >= 8 && index <= 10)
    {
        const int i = programmes[index].focus;
        set(i, "enabled", 1);
        set(i, "dynamic", 1);
        set(i, "spectral", 1);
        set(i, "shape", float(index == 10 ? Shape::highShelf : Shape::bell));
        set(i, "hz", index == 8 ? 1860.f : index == 9 ? 1570.f : 6400.f);
        set(i, "q", index == 8 ? .90f : index == 9 ? .56f : .71f);
        set(i, "threshold", index == 8 ? -47.f : index == 9 ? -38.f : -42.f);
        set(i, "range", index == 8 ? -7.f : index == 9 ? -5.f : -4.5f);
        set(i, "attack", index == 8 ? 9.f : index == 9 ? 15.f : 4.f);
        set(i, "release", index == 8 ? 115.f : index == 9 ? 165.f : 88.f);
        set(i, "selectivity", index == 8 ? 82.f : index == 9 ? 69.f : 58.f);
        set(i, "relative", index == 8 ? 1.f : 0.f);
        set(i, "key", index == 9 ? 1.f : 0.f);
    }
}
} // namespace
int Processor::getNumPrograms()
{
    return int(std::size(programmes));
}
int Processor::programFocus() const noexcept
{
    return programmes[std::clamp(program.load(std::memory_order_relaxed), 0, int(std::size(programmes)) - 1)]
        .focus;
}
const juce::String Processor::getProgramName(int index)
{
    return juce::isPositiveAndBelow(index, getNumPrograms()) ? programmes[index].name : juce::String{};
}
std::vector<float> Processor::factoryValues(int index) const
{
    std::vector<float> values;
    values.reserve(size_t(getParameters().size()));
    for (auto *p : getParameters())
        values.push_back(p->getDefaultValue());
    if (index >= 8 && index < int(std::size(programmes)))
        values[size_t(parameters.getParameter("frequencyProcessing")->getParameterIndex())] = 1.f;
    configureProgram(index, [&](int bandIndex, const char *field, float physical) {
        if (auto *p = parameters.getParameter(parameterID(bandIndex, field)))
            values[size_t(p->getParameterIndex())] = p->convertTo0to1(physical);
    });
    return values;
}
void Processor::setCurrentProgram(int index)
{
    if (!juce::isPositiveAndBelow(index, getNumPrograms()))
        return;
    setMonitor(MonitorMode::off);
    const auto *phaseParameter = parameters.getParameter("phaseMode");
    const auto *resolutionParameter = parameters.getParameter("linearResolution");
    auto *frequencyParameter = parameters.getParameter("frequencyProcessing");
    for (auto *p : getParameters())
        if (p != phaseParameter && p != resolutionParameter && p != frequencyParameter)
            p->setValueNotifyingHost(p->getDefaultValue());
    auto set = [&](int band, const char *field, float value) {
        if (auto *p = parameters.getParameter(parameterID(band, field)))
            p->setValueNotifyingHost(p->convertTo0to1(value));
    };
    configureProgram(index, set);
    frequencyParameter->setValueNotifyingHost(index >= 8 ? 1.f : 0.f);
    program.store(index, std::memory_order_relaxed);
    auto view = editorView();
    view.selected = programFocus();
    view.dynamics = band(view.selected).dynamic;
    rememberEditorView(view);
    restoredViews.fetch_add(1, std::memory_order_release);
}

EditorView Processor::editorView() const
{
    const juce::ScopedLock guard(viewLock);
    return savedView;
}

void Processor::rememberEditorView(EditorView view)
{
    view.range = std::clamp(view.range, 1, 4);
    view.channel = std::clamp(view.channel, 1, 5);
    view.traces = std::clamp(view.traces, 0, 7);
    view.selected = std::clamp(view.selected, 0, bandCount - 1);
    view.width = std::clamp(view.width, 720, 1500);
    view.height = std::clamp(view.height, 450, 900);
    const juce::ScopedLock guard(viewLock);
    savedView = view;
}

void Processor::getStateInformation(juce::MemoryBlock &bytes)
{
    auto tree = parameters.copyState();
    tree.setProperty("program", getCurrentProgram(), nullptr);
    const auto view = editorView();
    tree.setProperty("viewRange", view.range, nullptr);
    tree.setProperty("viewChannel", view.channel, nullptr);
    tree.setProperty("viewTraces", view.traces, nullptr);
    tree.setProperty("viewBand", view.selected, nullptr);
    tree.setProperty("viewWidth", view.width, nullptr);
    tree.setProperty("viewHeight", view.height, nullptr);
    tree.setProperty("viewDynamics", view.dynamics, nullptr);
    if (auto xml = tree.createXml())
        copyXmlToBinary(*xml, bytes);
}
void Processor::setStateInformation(const void *bytes, int length)
{
    if (auto xml = getXmlFromBinary(bytes, length);
        xml && xml->hasTagName(parameters.state.getType().toString()))
    {
        setMonitor(MonitorMode::off);
        auto tree = juce::ValueTree::fromXml(*xml);
        EditorView view;
        if (tree.hasProperty("viewRange"))
        {
            view.range = int(tree.getProperty("viewRange", view.range));
            view.channel = int(tree.getProperty("viewChannel", view.channel));
            view.traces = int(tree.getProperty("viewTraces", view.traces));
            view.selected = int(tree.getProperty("viewBand", view.selected));
            view.width = int(tree.getProperty("viewWidth", view.width));
            view.height = int(tree.getProperty("viewHeight", view.height));
            view.dynamics = bool(tree.getProperty("viewDynamics", view.dynamics));
        }
        rememberEditorView(view);
        // A static-only preset loaded over an edited dynamic instance must
        // restore the new controls to their factory values.
        for (auto *p : getParameters())
            if (auto *parameter = dynamic_cast<juce::RangedAudioParameter *>(p);
                parameter && !tree.getChildWithProperty("id", parameter->paramID).isValid())
            {
                juce::ValueTree missing("PARAM");
                missing.setProperty("id", parameter->paramID, nullptr);
                missing.setProperty("value", parameter->convertFrom0to1(parameter->getDefaultValue()),
                                    nullptr);
                tree.addChild(missing, -1, nullptr);
            }
        impl->restoringState.store(true, std::memory_order_release);
        parameters.replaceState(tree);
        impl->restoringState.store(false, std::memory_order_release);
        impl->requestedResolution.store(std::clamp(juce::roundToInt(impl->resolution->load()),0,2),std::memory_order_release);
        impl->requestedFrequency.store(impl->frequencyParameter->load()>=.5f,std::memory_order_release);
        parameterChanged("phaseMode", impl->phaseMode->load());
        program.store(juce::jlimit(0, getNumPrograms() - 1, int(tree.getProperty("program", 0))),
                      std::memory_order_relaxed);
        restoredViews.fetch_add(1, std::memory_order_release);
    }
}
} // namespace studio::spectral
namespace studio
{
std::unique_ptr<juce::AudioProcessor> createParametricEQ()
{
    return std::make_unique<spectral::Processor>();
}
} // namespace studio
