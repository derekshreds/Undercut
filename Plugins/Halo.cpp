#include "Halo.h"
#include "VectorClock.h"
#include <algorithm>
#include <cmath>
#include <limits>
#include <vector>

namespace studio::halo
{
using namespace juce;
const std::array<ControlSpec, count> controls{
    {{"predelay", "Pre-delay", "ms", 0, 250, .1f, 40},
     {"decay", "Decay", "s", .12f, 24, .01f, 2.4f},
     {"size", "Room size", "%", 0, 100, .1f, 50},
     {"diffusion", "Diffusion", "%", 0, 100, .1f, 50},
     {"bass", "Bass decay", "x", .25f, 2.5f, .01f, 1},
     {"air", "Treble decay", "x", .1f, 1.5f, .01f, .65f},
     {"lowCross", "Bass crossover", "Hz", 60, 900, 1, 240},
     {"highCross", "Treble crossover", "Hz", 1200, 16000, 1, 5100},
     {"motion", "Modulation", "%", 0, 100, .1f, 50},
     {"balance", "Late blend", "%", 0, 100, .1f, 50},
     {"width", "Stereo width", "%", 0, 150, .1f, 75},
     {"mix", "Wet mix", "%", 0, 100, .1f, 50},
     {"ducking", "Ducking", "dB", 0, 24, .1f, 8},
     {"duckRelease", "Duck release", "ms", 60, 1500, 1, 240},
     {"earlyPan", "Early reflection pan", "%", -100, 100, .1f, 0},
     {"detectorHP", "Detector high-pass", "Hz", 0, 500, 1, 100},
     {"preDelaySync", "Pre-delay sync", "", 0, float(preDelayDivisions.size() - 1), 1, 0},
     {"duckSource", "Duck source", "", 0, 1, 1, 0},
     {"lateWidth", "Late width", "%", 0, 150, .1f, 100},
     {"lateOrbitDepth", "Late orbit depth", "%", 0, 100, .1f, 0},
     {"lateOrbitPeriod", "Late orbit period", "", 0, float(lateOrbitPeriods.size() - 1), 1, 2},
     {"lateOrbitPhase", "Late orbit phase", "deg", 0, 360, .1f, 0},
     {"duckTarget", "Duck target", "", 0, 1, 1, 0},
     {"lateBassMono", "Late bass mono", "Hz", 0, 500, 1, 145},
     {"earlyWidth", "Early width", "%", 0, 150, .1f, 100},
     {"earlyTimingMs", "Early timing", "ms", -24, 24, .1f, 0}}};

namespace
{
constexpr int networkControls = mix + 1;
using Values = std::array<float, networkControls>;
constexpr float defaultDuckReleaseMs = 240.f;
constexpr float defaultEarlyWidth = 100.f;
constexpr float defaultLateWidth = 100.f;
constexpr int defaultOrbitPeriod = 2;
constexpr double maximumSyncedDelay = 2.;
constexpr double bypassFadeSeconds = .012;
constexpr std::array<double, preDelayDivisions.size()> preDelayQuarterBeats{
    0., 1. / 12., .125, .1875, 1. / 6., .25, .375, 1. / 3., .5, .75, 2. / 3., 1., 1.5};
struct Preset
{
    const char *name;
    std::array<float, lateWidth> v;
    float value(int index) const
    {
        if (index < lateWidth) return v[size_t(index)];
        if (index == lateWidth) return defaultLateWidth;
        if (index == earlyWidth) return defaultEarlyWidth;
        return index == lateOrbitPeriod ? float(defaultOrbitPeriod) : 0.f;
    }
};
constexpr Preset presets[]{{"Studio chamber", {18, 1.65f, 43, 83, .87f, .58f, 245, 5900, 12, 73, 100, 100, 0, defaultDuckReleaseMs}},
                           {"Tight drum room", {3, .42f, 14, 61, .76f, .43f, 180, 4400, 0, 38, 84, 100, 0, defaultDuckReleaseMs}},
                           {"Vocal plate", {47, 2.45f, 30, 100, .68f, .85f, 330, 7400, 25, 94, 108, 100, 0, defaultDuckReleaseMs}},
                           {"Piano recital", {12, 1.92f, 68, 88, 1.18f, .66f, 220, 6100, 5, 71, 97, 100, 0, defaultDuckReleaseMs}},
                           {"Velvet hall", {29, 3.8f, 86, 91, 1.21f, .5f, 270, 4700, 23, 87, 112, 100, 0, defaultDuckReleaseMs}},
                           {"Glass atrium", {9, 2.85f, 79, 63, .74f, 1.08f, 350, 5900, 3, 51, 122, 100, 0, defaultDuckReleaseMs}},
                           {"Orbiting pad", {72, 9.4f, 95, 96, 1.26f, .68f, 190, 5200, 81, 96, 128, 100, 0, defaultDuckReleaseMs}},
                           {"Near reflections", {0, .38f, 25, 40, .65f, .37f, 300, 3200, 0, 0, 92, 100, 0, defaultDuckReleaseMs}}};
AudioProcessorValueTreeState::ParameterLayout makeLayout()
{
    AudioProcessorValueTreeState::ParameterLayout layout;
    for (int i = 0; i < earlyPan; ++i)
    {
        const auto &s = controls[i];
        NormalisableRange<float> range(s.low, s.high, s.step);
        range.setSkewForCentre(s.centre);
        layout.add(
            std::make_unique<AudioParameterFloat>(ParameterID{s.id, i < networkControls ? 1 : 2}, s.label, range, presets[0].v[i],
                                                  AudioParameterFloatAttributes().withLabel(s.unit)));
    }
    StringArray divisions;
    for (const auto *division : preDelayDivisions)
        divisions.add(division);
    const auto &sync = controls[preDelaySync];
    layout.add(std::make_unique<AudioParameterChoice>(ParameterID{sync.id, 3}, sync.label, divisions, 0));
    const auto &pan = controls[earlyPan];
    // Snap from zero so floating-point rounding cannot move a centered legacy preset.
    NormalisableRange<float> panRange(pan.low, pan.high, {}, {}, [step = pan.step](float low, float high, float value)
        { return jlimit(low, high, std::round(value / step) * step); });
    panRange.interval = pan.step;
    layout.add(std::make_unique<AudioParameterFloat>(ParameterID{pan.id, 4}, pan.label,
        panRange, presets[0].v[earlyPan],
        AudioParameterFloatAttributes().withLabel(pan.unit)));
    const auto &source = controls[duckSource];
    layout.add(std::make_unique<AudioParameterChoice>(ParameterID{source.id, 5}, source.label,
        StringArray{duckSources[0], duckSources[1]}, 0));
    const auto &filter = controls[detectorHP];
    layout.add(std::make_unique<AudioParameterFloat>(ParameterID{filter.id, 6}, filter.label,
        NormalisableRange<float>{filter.low, filter.high, filter.step}, presets[0].v[detectorHP],
        AudioParameterFloatAttributes().withLabel(filter.unit).withStringFromValueFunction([](float hz, int)
        { return hz == 0.f ? String("Off") : String(roundToInt(hz)) + " Hz"; })));
    const auto &tail = controls[lateWidth];
    layout.add(std::make_unique<AudioParameterFloat>(ParameterID{tail.id, 7}, tail.label,
        NormalisableRange<float>{tail.low, tail.high, tail.step}, defaultLateWidth,
        AudioParameterFloatAttributes().withLabel(tail.unit)));
    const auto orbitalDial = [&](Control index) {
        const auto& dial = controls[index];
        layout.add(std::make_unique<AudioParameterFloat>(ParameterID{dial.id, 8}, dial.label,
            NormalisableRange<float>{dial.low, dial.high, dial.step}, 0.f,
            AudioParameterFloatAttributes().withLabel(dial.unit)));
    };
    orbitalDial(lateOrbitDepth);
    StringArray orbitPeriods;
    for (auto* period : lateOrbitPeriods) orbitPeriods.add(period);
    const auto& period = controls[lateOrbitPeriod];
    layout.add(std::make_unique<AudioParameterChoice>(ParameterID{period.id, 8}, period.label, orbitPeriods, defaultOrbitPeriod));
    orbitalDial(lateOrbitPhase);
    const auto& duckedField = controls[duckTarget];
    layout.add(std::make_unique<AudioParameterChoice>(ParameterID{duckedField.id,9},duckedField.label,
        StringArray{duckTargets[0],duckTargets[1]},0));
    const auto& anchor = controls[lateBassMono];
    NormalisableRange<float> anchorRange(anchor.low, anchor.high, anchor.step);
    anchorRange.setSkewForCentre(anchor.centre);
    layout.add(std::make_unique<AudioParameterFloat>(ParameterID{anchor.id, 10}, anchor.label, anchorRange, 0.f,
        AudioParameterFloatAttributes().withLabel(anchor.unit).withStringFromValueFunction([](float hz, int) {
            return hz <= 0.f ? String("Off") : String(roundToInt(hz)) + " Hz";
        })));
    const auto &early = controls[earlyWidth];
    layout.add(std::make_unique<AudioParameterFloat>(ParameterID{early.id, 11}, early.label,
        NormalisableRange<float>{early.low, early.high, early.step}, defaultEarlyWidth,
        AudioParameterFloatAttributes().withLabel(early.unit)));
    const auto& timing = controls[earlyTiming];
    NormalisableRange<float> timingRange(timing.low, timing.high, {}, {}, [step = timing.step](float low, float high, float value)
        { return jlimit(low, high, std::round(value / step) * step); });
    timingRange.interval = timing.step;
    layout.add(std::make_unique<AudioParameterFloat>(ParameterID{timing.id, 12}, timing.label, timingRange, 0.f,
        AudioParameterFloatAttributes().withLabel(timing.unit).withStringFromValueFunction([](float ms, int) {
            return ms == 0.f ? String("Off") : (ms > 0.f ? String("+") : String()) + String(ms, 1) + " ms";
        })));
    return layout;
}

// All read offsets are bounded at prepare time. The power-of-two buffer also handles the zero pre-delay
// tap.
struct Delay
{
    std::vector<float> data;
    unsigned mask{}, head{};
    void prepare(int maxDelay)
    {
        data.resize(size_t(nextPowerOfTwo(maxDelay + 3)));
        mask = unsigned(data.size() - 1);
        clear();
    }
    void clear()
    {
        std::fill(data.begin(), data.end(), 0.f);
        head = 0;
    }
    float read(float age) const noexcept
    {
        const auto whole = static_cast<unsigned>(age);
        const unsigned i = head - whole;
        const float a = data[i & mask];
        return a + (age - float(whole)) * (data[(i - 1) & mask] - a);
    }
    void write(float x)
    {
        data[head & mask] = x;
    }
    void advance()
    {
        ++head;
    }
};

// Crossfade between fixed tap locations. Moving a long delay head through programme material
// would repitch the tail. A new host gesture arriving mid-fade takes effect at the next pair.
struct TapChange
{
    float previous = 0, current = 0, progress = 1, increment = 1;
    void reset(float target, double sr)
    {
        current = previous = target;
        progress = 1;
        increment = float(1. / (.025 * sr));
    }
    bool advance(float target)
    {
        if (progress < 1.f)
            progress = std::min(1.f, progress + increment);
        if (progress < 1.f || target == current)
            return false;
        previous = current;
        current = target;
        progress = 0;
        return true;
    }
    float read(const Delay &delay, float from, float to) const
    {
        const float b = delay.read(to);
        if (progress >= 1.f)
            return b;
        const float a = delay.read(from);
        return a + progress * (b - a);
    }
};

struct Diffuser
{
    Delay line;
    int length{};
    float process(float x, float g)
    {
        auto tap = line.read(float(length));
        auto y = tap - g * x;
        line.write(x + g * y);
        line.advance();
        return y;
    }
};

using Lanes = std::array<float, 8>;
constexpr Lanes lengthsMs{22.43f, 28.19f, 31.79f, 37.07f, 41.11f, 46.91f, 53.03f, 59.59f};
constexpr float invRoot8 = .3535533905932738f;
// Independent, orthogonal injection and pickup vectors in an orthonormal feedback network.
constexpr Lanes inR{1, -1, 1, -1, 1, -1, 1, -1}, outL{1, 1, -1, -1, 1, 1, -1, -1},
    outR{1, -1, -1, 1, -1, 1, 1, -1};
void scatter(Lanes &v)
{
    for (int span : {1, 2, 4})
        for (int start = 0; start < 8; start += 2 * span)
            for (int n = start; n < start + span; ++n)
            {
                float a = v[n], b = v[n + span];
                v[n] = a + b;
                v[n + span] = a - b;
            }
}
constexpr float roomScale(float u)
{
    return .35f + .0125f * u;
}

struct Reflection
{
    float timeMs, gain;
    bool cross;
};
constexpr std::array<Reflection, 8> taps{{{4.1f, .43f, false},
                                          {6.8f, .32f, true},
                                          {9.7f, -.29f, false},
                                          {14.3f, .24f, false},
                                          {18.1f, -.20f, true},
                                          {23.3f, .16f, true},
                                          {32.9f, .13f, false},
                                          {42.3f, -.11f, true}}};

class LateOrbit
{
  public:
    using Position = Optional<AudioPlayHead::PositionInfo>;

    void reset(double sampleRate)
    {
        rate = sampleRate;
        amount.reset(rate, .025);
        amount.setCurrentAndTargetValue(0.f);
        offset.reset(rate, .025);
        offset.setCurrentAndTargetValue(0.f);
        clock = {};
        phase = 0.;
        previous = start = 0.f;
        length = jmax(1, roundToInt(.024 * rate));
        remaining = 0;
        division = defaultOrbitPeriod;
        running = false;
    }
    bool begin(const Position& position, int frames, float depth, int period, float degrees, bool initial)
    {
        if (initial)
        {
            amount.setCurrentAndTargetValue(depth);
            offset.setCurrentAndTargetValue(degrees / 360.f);
        }
        else
        {
            amount.setTargetValue(depth);
            const auto lastOffset = offset.getTargetValue();
            offset.setTargetValue(lastOffset + std::remainder(degrees / 360.f - lastOffset, 1.f));
        }
        if (depth == 0.f && amount.getCurrentValue() == 0.f && remaining == 0)
        {
            offset.setCurrentAndTargetValue(degrees / 360.f);
            if (running)
            {
                clock = {};
                phase = 0.;
                previous = 0.f;
                running = false;
            }
            return false;
        }

        const auto hadGrid = clock.grid;
        clock.update(position, frames, rate);
        const int bars = period >= 2 ? 1 << (period - 2) : 0;
        const double cycle = bars > 0 ? clock.barLength * bars : double(period + 1);
        if (clock.grid)
        {
            double origin = 0.;
            if (bars > 0)
            {
                const auto provided = position ? position->getBarCount() : Optional<int64_t>{};
                const auto ordinal = provided ? double(*provided)
                    : std::floor((clock.bar + .5 * clock.beatsPerSample) / clock.barLength);
                origin = clock.bar - std::fmod(ordinal, double(bars)) * clock.barLength;
            }
            const auto desired = (clock.beat - origin) / cycle;
            const auto aligned = desired - std::floor(desired);
            if (running && (!hadGrid || clock.discontinuity || period != division ||
                            (bars > 0 && clock.meterChanged) || std::abs(std::remainder(aligned - phase, 1.)) > .001))
            {
                start = remaining > 0 ? previous : amount.getCurrentValue() *
                    float(std::sin(MathConstants<double>::twoPi * (phase + offset.getCurrentValue())));
                remaining = length;
            }
            phase = aligned;
        }
        increment = clock.beatsPerSample / cycle;
        growth = 1.;
        if (clock.slope != 0.)
        {
            const auto exponent = clock.slope / (60. * rate);
            growth = std::exp(exponent);
            increment *= std::expm1(exponent) / exponent;
        }
        division = period;
        running = true;
        return true;
    }
    float next() noexcept
    {
        auto pan = amount.getNextValue() * float(std::sin(MathConstants<double>::twoPi * (phase + offset.getNextValue())));
        if (remaining > 0)
        {
            const float fade = 1.f - float(remaining--) / float(length);
            pan = start + fade * fade * (3.f - 2.f * fade) * (pan - start);
        }
        previous = pan;
        phase += increment;
        if (phase >= 1.) phase -= std::floor(phase);
        increment *= growth;
        return pan;
    }
  private:
    vectorClock::Clock clock;
    SmoothedValue<float> amount, offset;
    double rate = 48000., phase = 0., increment = 0., growth = 1.;
    float previous = 0.f, start = 0.f;
    int division = defaultOrbitPeriod, length = 1, remaining = 0;
    bool running = false;
};

class LateBassMono
{
public:
    void reset(double sampleRate)
    {
        rate = sampleRate;
        band = low = 0.;
        blend.reset(rate, .025);
        blend.setCurrentAndTargetValue(0.f);
        coefficient.reset(rate, .025);
    }

    bool begin(float frequency, bool initial)
    {
        const auto& spec = controls[lateBassMono];
        const auto hz = std::isfinite(frequency) ? jlimit(spec.low, spec.high, frequency) : 0.f;
        const bool enabled = hz >= spec.step;
        if (enabled)
        {
            const auto g = std::tan(MathConstants<double>::pi * jmin(.475, hz / rate));
            if (initial || blend.getCurrentValue() == 0.f)
                coefficient.setCurrentAndTargetValue(g);
            else
                coefficient.setTargetValue(g);
        }
        if (initial)
            blend.setCurrentAndTargetValue(enabled ? 1.f : 0.f);
        else
            blend.setTargetValue(enabled ? 1.f : 0.f);
        return enabled || blend.getCurrentValue() > 0.f;
    }

    float correction(float input) noexcept
    {
        const auto amount = blend.getNextValue();
        if (amount == 0.f)
        {
            band = low = 0.;
            return 0.f;
        }
        const auto g = coefficient.getNextValue();
        constexpr auto damping = MathConstants<double>::sqrt2;
        const auto high = (input - (g + damping) * band - low) / (1. + g * (g + damping));
        const auto bandNow = band + g * high;
        const auto lowNow = low + g * bandNow;
        band = bandNow + g * high;
        low = lowNow + g * bandNow;
        return float(amount * (high - input));
    }

private:
    double rate = 48000., band = 0., low = 0.;
    SmoothedValue<double> coefficient;
    SmoothedValue<float> blend;
};
} // namespace

struct Processor::Network
{
    std::array<Delay, 2> pre, early, earlyOffsets;
    std::array<std::array<Diffuser, 3>, 2> diffusion;
    std::array<Delay, 8> lines;
    Lanes low{}, high{}, base{}, midGain{}, lowGain{}, highGain{};
    std::array<double, 8> sinPhase{}, cosPhase{}, sinStep{}, cosStep{};
    std::array<SmoothedValue<float>, networkControls> smooth;
    Values previous{};
    SmoothedValue<float> duckDepth, duckReleasePole, earlyPosition, earlyStereoWidth, lateStereoWidth, keyFilterBlend,
        duckEarlyBypass, bypassWet;
    SmoothedValue<double> keyFilterPole;
    LateOrbit orbit;
    LateBassMono tailBass;
    std::array<double, 2> keyLow{};
    TapChange preMove, roomMove, earlyTimingMove;
    Lanes oldLength{}, newLength{};
    double rate = 48000;
    int tick = 0;
    float lowPole = 0, highPole = 0;
    float detector = 0.f, attenuated = 0.f, duckAttack = 0.f;
    bool prepared = false;
    bool firstBlock = true;

    float releasePole(float milliseconds) const noexcept
    {
        return float(std::exp(-2.302585092994046 / (.001 * milliseconds * rate)));
    }

    double filterPole(double hz) const noexcept
    {
        const auto g = std::tan(MathConstants<double>::pi * std::min(.475, hz / rate));
        return g / (1. + g);
    }

    float keyPeak(float left, float right) noexcept
    {
        left = std::isfinite(left) ? left : 0.f;
        right = std::isfinite(right) ? right : 0.f;
        const auto full = std::max(std::abs(left), std::abs(right));
        const auto pole = keyFilterPole.getNextValue();
        auto highPass = [pole](double input, double &low)
        {
            const auto delta = pole * (input - low);
            const auto high = input - (low + delta);
            low += 2. * delta;
            return std::abs(high);
        };
        const auto high = std::max(highPass(left, keyLow[0]), highPass(right, keyLow[1]));
        const auto blend = keyFilterBlend.getNextValue();
        if (blend == 0.f)
            return full;
        const auto filtered = float(std::min(double(std::numeric_limits<float>::max()), high));
        return blend == 1.f ? filtered : full + blend * (filtered - full);
    }

    void prepare(double sr)
    {
        rate = sr;
        for (auto &p : pre)
            p.prepare(int(std::ceil(maximumSyncedDelay * sr)));
        for (auto &e : early)
            e.prepare(int(std::ceil(.09 * sr)));
        for (auto& output : earlyOffsets)
            output.prepare(int(std::ceil(.001 * controls[earlyTiming].high * sr)));
        for (int c = 0; c < 2; ++c)
        {
            constexpr float times[2][3]{{2.37f, 4.71f, 8.17f}, {2.89f, 5.53f, 7.31f}};
            for (int i = 0; i < 3; ++i)
            {
                auto &d = diffusion[c][i];
                d.length = std::max(1, int(std::round(times[c][i] * sr * .001)));
                d.line.prepare(d.length);
            }
        }
        for (int i = 0; i < 8; ++i)
        {
            lines[i].prepare(int(.102 * sr) + 4);
            double step = MathConstants<double>::twoPi * (.173 + .0513 * i) / sr;
            sinStep[i] = std::sin(step);
            cosStep[i] = std::cos(step);
        }
        for (auto &s : smooth)
            s.reset(rate, .035);
        duckDepth.reset(rate, .020);
        duckReleasePole.reset(rate, .020);
        earlyPosition.reset(rate, .025);
        earlyStereoWidth.reset(rate, .025);
        lateStereoWidth.reset(rate, .025);
        keyFilterBlend.reset(rate, .025);
        keyFilterPole.reset(rate, .025);
        duckEarlyBypass.reset(rate,.025);
        bypassWet.reset(rate, bypassFadeSeconds);
        duckAttack = float(1. - std::exp(-1. / (.0035 * rate)));
        prepared = true;
    }

    void reset(const Processor &p)
    {
        for (auto &line : pre)
            line.clear();
        for (auto &line : early)
            line.clear();
        for (auto& line : earlyOffsets)
            line.clear();
        for (auto &line : lines)
            line.clear();
        for (auto &channel : diffusion)
            for (auto &d : channel)
                d.line.clear();
        low.fill(0);
        high.fill(0);
        previous.fill(-10000);
        preMove.reset(float(.001 * rate * p.value(preDelay)), rate);
        earlyTimingMove.reset(0.f, rate);
        roomMove.reset(roomScale(p.value(size)), rate);
        for (int i = 0; i < 8; ++i)
            oldLength[i] = newLength[i] =
                float(std::max(1., std::round(lengthsMs[i] * .001f * roomMove.current * rate)));
        tick = 0;
        for (int i = 0; i < networkControls; ++i)
            smooth[i].setCurrentAndTargetValue(p.value(Control(i)));
        detector = attenuated = 0.f;
        keyLow.fill(0.);
        duckDepth.setCurrentAndTargetValue(0.f);
        duckEarlyBypass.setCurrentAndTargetValue(0.f);
        duckReleasePole.setCurrentAndTargetValue(releasePole(defaultDuckReleaseMs));
        orbit.reset(rate);
        tailBass.reset(rate);
        firstBlock = true;
        for (int i = 0; i < 8; ++i)
        {
            sinPhase[i] = std::sin(i * 2.39996);
            cosPhase[i] = std::cos(i * 2.39996);
        }
    }

    void update(const Values &v)
    {
        if (v[decay] != previous[decay] || v[size] != previous[size] || v[bass] != previous[bass] ||
            v[air] != previous[air])
        {
            for (int i = 0; i < 8; ++i)
            {
                float seconds = lengthsMs[i] * .001f * roomScale(v[size]);
                base[i] = float(std::max(1., std::round(seconds * rate)));
                // Amplitude falls by 60 dB after RT60 seconds, regardless of the delay length.
                auto logGain = -6.90775528f * float(base[i] / rate) / v[decay];
                midGain[i] = std::exp(logGain);
                lowGain[i] = std::exp(logGain / v[bass]) / midGain[i] - 1.f;
                highGain[i] = std::exp(logGain / v[air]) / midGain[i] - 1.f;
            }
        }
        if (v[lowCross] != previous[lowCross])
            lowPole = float(filterPole(v[lowCross]));
        if (v[highCross] != previous[highCross])
            highPole = float(filterPole(v[highCross]));
        previous = v;
    }

    void process(AudioBuffer<float> &b, Processor &p, int channels, const std::array<const float *, 2> &key,
                 const LateOrbit::Position& transport, bool bypass)
    {
        if (!prepared)
            return;
        for (int i = 0; i < networkControls; ++i)
            smooth[i].setTargetValue(p.value(Control(i)));
        const auto requestedDuck = p.value(ducking);
        const auto bypassEarly = p.value(duckTarget) >= .5f ? 1.f : 0.f;
        const float depth = std::isfinite(requestedDuck) ? jlimit(0.f, 24.f, requestedDuck) : 0.f;
        const bool useDuck = depth > 0.f || duckDepth.getCurrentValue() > 0.f;
        if (useDuck && b.getNumSamples() > 0)
        {
            const auto requestedRelease = p.value(duckRelease);
            const auto milliseconds = std::isfinite(requestedRelease) ? jlimit(60.f, 1500.f, requestedRelease)
                                                                       : defaultDuckReleaseMs;
            // The control measures the time for 90% recovery of held reduction in dB.
            const auto release = releasePole(milliseconds);
            if (firstBlock)
            {
                duckDepth.setCurrentAndTargetValue(depth);
                duckReleasePole.setCurrentAndTargetValue(release);
            }
            else
            {
                duckDepth.setTargetValue(depth);
                duckReleasePole.setTargetValue(release);
            }
        }
        else if (!useDuck)
            detector = attenuated = 0.f;
        if (!useDuck || key[0] == nullptr)
            keyLow.fill(0.);
        const auto syncSeconds = p.syncedPreDelaySeconds();
        const float targetPre = syncSeconds > 0. ? float(rate * syncSeconds) : float(.001 * rate * p.value(preDelay));
        const auto timing = p.value(earlyTiming);
        const auto& timingRange = controls[earlyTiming];
        const auto targetEarlyTiming = channels > 1 && std::isfinite(timing)
            ? float(.001 * rate * jlimit(timingRange.low, timingRange.high, timing)) : 0.f;
        bool orbiting = false, anchoring = false;
        if (b.getNumSamples() > 0)
        {
            const auto active = bypass ? 0.f : 1.f;
            if (firstBlock) bypassWet.setCurrentAndTargetValue(active);
            else bypassWet.setTargetValue(active);
            if (channels > 1)
            {
                const auto safe = [&p](Control id, float fallback) {
                    const auto requested = p.value(id);
                    return std::isfinite(requested) ? jlimit(controls[id].low, controls[id].high, requested) : fallback;
                };
                orbiting = orbit.begin(transport, b.getNumSamples(), .01f * safe(lateOrbitDepth, 0.f),
                    roundToInt(safe(lateOrbitPeriod, float(defaultOrbitPeriod))), safe(lateOrbitPhase, 0.f), firstBlock);
                anchoring = tailBass.begin(p.value(lateBassMono), firstBlock);
            }
            const auto &filter = controls[detectorHP];
            const auto hz = p.value(detectorHP);
            const auto filtered = std::isfinite(hz) && hz >= filter.step;
            if (firstBlock)
            {
                keyFilterBlend.setCurrentAndTargetValue(filtered ? 1.f : 0.f);
                keyFilterPole.setCurrentAndTargetValue(filterPole(filtered ? hz : filter.centre));
            }
            else
            {
                keyFilterBlend.setTargetValue(filtered ? 1.f : 0.f);
                if (filtered)
                    keyFilterPole.setTargetValue(filterPole(hz));
            }
            if (!useDuck)
            {
                keyFilterBlend.skip(b.getNumSamples());
                keyFilterPole.skip(b.getNumSamples());
            }
            // The host first supplies BPM inside processing, while the delay lines are still empty.
            if (firstBlock && syncSeconds > 0.)
                preMove.reset(targetPre, rate);
            const auto request = p.value(earlyPan);
            const float position = std::isfinite(request) ? jlimit(-1.f, 1.f, request * .01f) : 0.f;
            const auto requestedEarlyWidth = p.value(earlyWidth);
            const float earlyScale = std::isfinite(requestedEarlyWidth) ? jlimit(0.f, 1.5f, requestedEarlyWidth * .01f) : 1.f;
            const auto requestedWidth = p.value(lateWidth);
            const float tailScale = std::isfinite(requestedWidth) ? jlimit(0.f, 1.5f, requestedWidth * .01f) : 1.f;
            if (firstBlock)
            {
                earlyPosition.setCurrentAndTargetValue(position);
                earlyStereoWidth.setCurrentAndTargetValue(earlyScale);
                earlyTimingMove.reset(targetEarlyTiming, rate);
                lateStereoWidth.setCurrentAndTargetValue(tailScale);
                duckEarlyBypass.setCurrentAndTargetValue(bypassEarly);
            }
            else
            {
                earlyPosition.setTargetValue(position);
                earlyStereoWidth.setTargetValue(earlyScale);
                lateStereoWidth.setTargetValue(tailScale);
                duckEarlyBypass.setTargetValue(bypassEarly);
            }
            firstBlock = false;
        }
        auto *l = b.getWritePointer(0);
        auto *r = channels > 1 ? b.getWritePointer(1) : l;
        float wetPeak[2]{};
        Values v;
        float reductionDb = 0.f;
        const bool restoreEarly = bypassEarly > 0.f || duckEarlyBypass.getCurrentValue() > 0.f;
        const float targetRoom = roomScale(p.value(size));
        for (int n = 0; n < b.getNumSamples(); ++n)
        {
            for (int i = 0; i < networkControls; ++i)
                v[i] = smooth[i].getNextValue();
            if ((tick++ & 15) == 0)
                update(v);
            tick &= 15;
            const float dry[2]{l[n], r[n]};
            float input[2]{}, reflections[2]{};
            preMove.advance(targetPre);
            if (roomMove.advance(targetRoom))
            {
                oldLength = newLength;
                for (int i = 0; i < 8; ++i)
                    newLength[i] =
                        float(std::max(1., std::round(lengthsMs[i] * .001f * roomMove.current * rate)));
            }
            const float oldScale = float(roomMove.previous * .001 * rate);
            const float scale = float(roomMove.current * .001 * rate);
            for (int c = 0; c < 2; ++c)
            {
                pre[c].write(dry[c]);
                input[c] = preMove.read(pre[c], preMove.previous, preMove.current);
                pre[c].advance();
                early[c].write(input[c]);
            }
            for (int c = 0; c < 2; ++c)
            {
                for (const auto &tap : taps)
                {
                    const auto ms = tap.timeMs * (c ? 1.071f : 1.f);
                    reflections[c] +=
                        tap.gain * roomMove.read(early[tap.cross ? 1 - c : c], ms * oldScale, ms * scale);
                }
            }
            if (channels > 1)
            {
                earlyTimingMove.advance(targetEarlyTiming);
                for (int c = 0; c < 2; ++c)
                {
                    auto& history = earlyOffsets[size_t(c)];
                    history.write(reflections[c]);
                    const auto sign = c == 0 ? -1.f : 1.f;
                    const auto from = std::max(0.f, sign * earlyTimingMove.previous);
                    const auto to = std::max(0.f, sign * earlyTimingMove.current);
                    if (to > 0.f || (from > 0.f && earlyTimingMove.progress < 1.f))
                        reflections[c] = earlyTimingMove.read(history, from, to);
                    history.advance();
                }
            }
            for (int c = 0; c < 2; ++c)
            {
                early[c].advance();
                for (auto &d : diffusion[c])
                    input[c] = d.process(input[c], v[diffuse] * .0071f);
            }
            Lanes fb{};
            float late[2]{};
            for (int i = 0; i < 8; ++i)
            {
                // A DC offset on the LFO keeps fractional reads nonnegative even at the smallest room
                // setting.
                const float offset = float((1. + sinPhase[i]) * v[motion] * rate * .000006);
                const float x = roomMove.read(lines[i], oldLength[i] + offset, newLength[i] + offset);
                const auto next = sinPhase[i] * cosStep[i] + cosPhase[i] * sinStep[i];
                cosPhase[i] = cosPhase[i] * cosStep[i] - sinPhase[i] * sinStep[i];
                sinPhase[i] = next;
                late[0] += x * outL[i];
                late[1] += x * outR[i];
                // Trapezoidal one-poles give the damping shelves their specified gains at both DC
                // and Nyquist. Ordinary exponential smoothers leave an unintended ultrasonic tail.
                const float bassDelta = lowPole * (x - low[i]);
                const float bassPart = low[i] + bassDelta;
                low[i] = bassPart + bassDelta;
                const float lowShaped = x + lowGain[i] * bassPart;
                const float trebleDelta = highPole * (lowShaped - high[i]);
                const float lowPart = high[i] + trebleDelta;
                high[i] = lowPart + trebleDelta;
                fb[i] = midGain[i] * (lowShaped + highGain[i] * (lowShaped - lowPart));
            }
            scatter(fb);
            for (int i = 0; i < 8; ++i)
            {
                lines[i].write(invRoot8 * (fb[i] + input[0] + inR[i] * input[1]));
                lines[i].advance();
            }
            float blend = v[balance] * .01f;
            const float wl = (1 - blend) * reflections[0] + blend * late[0] * invRoot8;
            const float wr = (1 - blend) * reflections[1] + blend * late[1] * invRoot8;
            const float middle = .5f * (wl + wr);
            float side = .005f * v[width] * (wl - wr);
            const auto position = earlyPosition.getNextValue();
            const auto earlyScale = earlyStereoWidth.getNextValue();
            auto earlyDeparture = reflections[position > 0.f ? 0 : 1];
            float earlyWidthChange = 0.f;
            if (channels > 1 && earlyScale != 1.f && blend < 1.f)
            {
                const auto difference = reflections[0] - reflections[1];
                earlyWidthChange = (.005f * v[width]) * (1.f - blend) * (earlyScale - 1.f) * difference;
                side += earlyWidthChange;
                if (position != 0.f)
                {
                    const auto earlyMid = .5f * (reflections[0] + reflections[1]);
                    earlyDeparture = earlyMid + (position > 0.f ? .5f : -.5f) * earlyScale * difference;
                }
            }
            if (channels > 1 && position != 0.f && blend < 1.f)
            {
                // Transfer reflections between channels in the side signal. The mid and the late field stay fixed.
                const auto moved = position * earlyDeparture;
                side -= (.01f * v[width]) * (1.f - blend) * moved;
            }
            const auto tailScale = lateStereoWidth.getNextValue();
            if (channels > 1 && tailScale != 1.f && blend > 0.f)
            {
                // Adjust only the late pickup's audible side. The reflection image and feedback stay intact.
                const auto lateSide = .005f * v[width] * blend * invRoot8 * (late[0] - late[1]);
                side += (tailScale - 1.f) * lateSide;
            }
            float orbitChange = 0.f;
            if (orbiting)
            {
                const auto pan = orbit.next();
                if (pan != 0.f && blend > 0.f)
                {
                    // Transfer the widened late pickup between speakers. The wet mid, early field and feedback stay fixed.
                    const float lateMid = .5f * (late[0] + late[1]);
                    const float lateSide = .5f * tailScale * (late[0] - late[1]);
                    const float departure = pan > 0.f ? lateMid + lateSide : lateMid - lateSide;
                    const auto before = side;
                    side -= (.01f * v[width] * blend * invRoot8) * pan * departure;
                    if (anchoring) orbitChange = side - before;
                }
            }
            if (anchoring)
            {
                // Remove only low-frequency difference from the final late image. Leave its mid,
                // the early pickup and the feedback untouched, including during orbit and ducking.
                const auto lateSide = (.005f * v[width] * blend * invRoot8) * (late[0] - late[1]) * tailScale + orbitChange;
                const auto change = tailBass.correction(lateSide);
                if (blend > 0.f && v[width] > 0.f) side += change;
            }
            const float wet = v[mix] * .01f;
            float wetOutput = wet;
            if (useDuck)
            {
                // Read the selected detector before overwriting the main channels. Apply one wet gain to both sides.
                const float keyL = key[0] ? key[0][n] : 0.f;
                const float keyR = key[1] ? key[1][n] : keyL;
                const auto peak = keyPeak(keyL, keyR);
                const auto signal = peak / (peak + .06f);
                detector = std::max(signal, detector * duckReleasePole.getNextValue());
                attenuated += duckAttack * (detector - attenuated);
                reductionDb = duckDepth.getNextValue() * attenuated;
                if (reductionDb > 1.e-5f) wetOutput *= Decibels::decibelsToGain(-reductionDb);
            }
            const auto earlyAmount = restoreEarly ? duckEarlyBypass.getNextValue() : 0.f;
            // Advance the predelay, reverb and key even when the host is hearing only dry audio.
            const auto active = bypassWet.getNextValue();
            if (active == 0.f) continue;
            const auto output = [active](float drySample, float programme) {
                return active == 1.f ? programme : drySample + active * (programme - drySample);
            };
            if (earlyAmount > 0.f && blend < 1.f && wetOutput != wet)
            {
                if (blend == 0.f)
                {
                    // The wet output already consists entirely of the early pickup.
                    wetOutput = earlyAmount == 1.f ? wet : wetOutput + (wet-wetOutput)*earlyAmount;
                }
                else
                {
                    const float earlyL = (1.f-blend)*reflections[0], earlyR = (1.f-blend)*reflections[1];
                    const auto earlyMid = .5f*(earlyL+earlyR);
                    float earlySide = 0.f;
                    if (channels > 1)
                    {
                        earlySide = .005f*v[width]*(earlyL-earlyR);
                        if (earlyScale != 1.f) earlySide += earlyWidthChange;
                        if (position != 0.f)
                            earlySide -= (.01f*v[width])*(1.f-blend)*
                                         (position*earlyDeparture);
                    }
                    // Undo the key's gain on just the early pickup. The original
                    // late width and orbit are already part of the complete field.
                    const auto restore = earlyAmount*(wet-wetOutput);
                    const auto wetL = wetOutput*(middle + (channels > 1 ? side : 0.f)) + restore*(earlyMid+earlySide);
                    const auto wetR = wetOutput*(middle - (channels > 1 ? side : 0.f)) + restore*(earlyMid-earlySide);
                    wetPeak[0] = std::max(wetPeak[0], active * std::abs(wetL));
                    wetPeak[1] = std::max(wetPeak[1], active * std::abs(wetR));
                    l[n] = output(dry[0], (1.f-wet)*dry[0] + wetL);
                    if (channels > 1) r[n] = output(dry[1], (1.f-wet)*dry[1] + wetR);
                    continue;
                }
            }
            wetPeak[0] = std::max(wetPeak[0], active * std::abs(wetOutput * (middle + (channels > 1 ? side : 0.f))));
            wetPeak[1] = std::max(wetPeak[1], active * std::abs(wetOutput * (middle - (channels > 1 ? side : 0.f))));
            if (channels == 1)
                l[n] = output(dry[0], (1.f - wet) * dry[0] + wetOutput * middle);
            else
            {
                l[n] = output(dry[0], (1.f - wet) * dry[0] + wetOutput * (middle + side));
                r[n] = output(dry[1], (1.f - wet) * dry[1] + wetOutput * (middle - side));
            }
        }
        const float fall = float(std::exp(-b.getNumSamples() / (.26 * rate)));
        for (int c = 0; c < 2; ++c)
            p.meters[c].store(std::max(wetPeak[c], fall * p.meters[c].load(std::memory_order_relaxed)),
                              std::memory_order_relaxed);
        if (b.getNumSamples() > 0) p.reduction.store(reductionDb, std::memory_order_relaxed);
    }
};

Processor::Processor()
    : AudioProcessor(BusesProperties()
                         .withInput("Input", AudioChannelSet::stereo(), true)
                         .withInput("Sidechain", AudioChannelSet::stereo(), false)
                         .withOutput("Output", AudioChannelSet::stereo(), true)),
      state(*this, nullptr, "HaloReverb", makeLayout()), network(std::make_unique<Network>())
{
    for (int i = 0; i < count; ++i)
        raw[i] = state.getRawParameterValue(controls[i].id);
}
Processor::~Processor() = default;
bool Processor::isBusesLayoutSupported(const BusesLayout &bus) const
{
    const auto output = bus.getMainOutputChannelSet();
    const auto key = bus.getChannelSet(true, 1);
    return (output == AudioChannelSet::mono() || output == AudioChannelSet::stereo()) &&
           bus.getMainInputChannelSet() == output &&
           (key.isDisabled() || key == AudioChannelSet::mono() || key == AudioChannelSet::stereo());
}
void Processor::prepareToPlay(double sr, int)
{
    if (sr <= 0 || !std::isfinite(sr))
        return;
    network->prepare(sr);
    reset();
}
void Processor::reset()
{
    network->reset(*this);
    hostBpm.store(0., std::memory_order_relaxed);
    keyAvailable.store(getChannelCountOfBus(true, 1) > 0, std::memory_order_relaxed);
    for (auto &meter : meters)
        meter.store(0.f, std::memory_order_relaxed);
    reduction.store(0.f, std::memory_order_relaxed);
}
void Processor::processBlock(AudioBuffer<float> &b, MidiBuffer &)
{
    process(b, false);
}
void Processor::processBlockBypassed(AudioBuffer<float>& b, MidiBuffer&)
{
    process(b, true);
}
void Processor::process(AudioBuffer<float>& b, bool bypass)
{
    ScopedNoDenormals guard;
    const auto channels = jmin(getMainBusNumOutputChannels(), b.getNumChannels());
    if (channels <= 0)
        return;
    LateOrbit::Position position;
    if (b.getNumSamples() > 0)
    {
        double bpm = 0.;
        if (const auto *head = getPlayHead())
            position = head->getPosition();
        if (position)
            if (const auto tempo = position->getBpm(); tempo && std::isfinite(*tempo) && *tempo > 0.)
                bpm = *tempo;
        hostBpm.store(bpm, std::memory_order_relaxed);
    }
    const auto keyChannels = b.getNumChannels() >= getTotalNumInputChannels() ? getChannelCountOfBus(true, 1) : 0;
    keyAvailable.store(keyChannels > 0, std::memory_order_relaxed);
    std::array<const float *, 2> key{};
    if (value(duckSource) < .5f)
        key = {b.getReadPointer(0), b.getReadPointer(channels - 1)};
    else if (keyChannels > 0)
    {
        const auto sidechain = getBusBuffer(b, true, 1);
        key = {sidechain.getReadPointer(0), sidechain.getReadPointer(keyChannels - 1)};
    }
    network->process(b, *this, channels, key, position, bypass);
}
double Processor::syncedPreDelaySeconds() const noexcept
{
    const auto division = value(preDelaySync);
    const auto bpm = hostBpm.load(std::memory_order_relaxed);
    if (division >= 1.f && division <= float(preDelayQuarterBeats.size() - 1) && bpm > 0.)
        return std::min(maximumSyncedDelay, 60. * preDelayQuarterBeats[size_t(division)] / bpm);
    return 0.;
}
double Processor::getTailLengthSeconds() const
{
    // Some hosts cache tail length before supplying tempo. Reserve the full sync range for the tail.
    const double delay = value(preDelaySync) >= 1.f ? maximumSyncedDelay : .001 * value(preDelay);
    return delay + .15 + 1.5 * value(decay) * std::max({1.f, value(bass), value(air)});
}
int Processor::getNumPrograms()
{
    return int(std::size(presets));
}
const String Processor::getProgramName(int i)
{
    return isPositiveAndBelow(i, getNumPrograms()) ? presets[i].name : "";
}
void Processor::setCurrentProgram(int i)
{
    if (!isPositiveAndBelow(i, getNumPrograms()))
        return;
    for (int j = 0; j < count; ++j)
    {
        auto *param = state.getParameter(controls[j].id);
        param->setValueNotifyingHost(param->convertTo0to1(presets[i].value(j)));
    }
    program.store(i);
}
void Processor::getStateInformation(MemoryBlock &data)
{
    auto tree = state.copyState();
    tree.setProperty("factoryProgram", getCurrentProgram(), nullptr);
    if (auto xml = tree.createXml())
        copyXmlToBinary(*xml, data);
}
void Processor::setStateInformation(const void *data, int bytes)
{
    if (auto xml = getXmlFromBinary(data, bytes); xml && xml->hasTagName("HaloReverb"))
    {
        auto tree = ValueTree::fromXml(*xml);
        for (auto index : {ducking, duckRelease, preDelaySync, earlyPan, duckSource, detectorHP, lateWidth,
                           lateOrbitDepth, lateOrbitPeriod, lateOrbitPhase, duckTarget, lateBassMono, earlyWidth, earlyTiming})
            if (!tree.getChildWithProperty("id", controls[index].id).isValid())
            {
                ValueTree item("PARAM");
                item.setProperty("id", controls[index].id, nullptr);
                item.setProperty("value", presets[0].value(index), nullptr);
                tree.appendChild(item, nullptr);
            }
        program.store(jlimit(0, getNumPrograms() - 1, int(tree.getProperty("factoryProgram", 0))));
        state.replaceState(tree);
    }
}
} // namespace studio::halo
