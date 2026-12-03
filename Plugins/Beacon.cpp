#include "Beacon.h"
#include "KWeighting.h"
#include "TruePeak8x.h"
#include "Processor.h"
#include "../Source/UI/BrandFonts.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>

namespace studio::devices
{
namespace
{
using namespace juce;
constexpr int phases = metering::detail::phases;
constexpr int detectorTaps = 64;
constexpr float silenceDb = -100.f;
constexpr float defaultSustainRecovery = 2.6f;
constexpr float defaultTransientRecovery = .35f;
// ITU-R BS.1770-5 Appendix 1 to Annex 2 describes the under-read between
// reconstruction phases. At 8x, the half-phase spacing gives cos(pi / 16).
constexpr float reconstructionReserve = 0.9807852804f;
constexpr float differencePad = .2511886432f; // -12 dB
constexpr float differenceSampleGuard = .3548133892f; // -9 dBFS, monitor only
constexpr float matchSampleGuard = .5011872f; // -6 dBFS, monitor only
constexpr int releaseSyncIndex = 10;

using metering::detail::Interpolator;
using metering::detail::History;
using PhaseValues = std::array<float, phases>;
using StereoPeak = std::array<float, 2>;
struct WeightedSums
{
    PhaseValues signal{}, right{};
};

template <size_t taps>
WeightedSums accumulate(const std::array<PhaseValues, taps> &coefficients, const float *audio, const float *right,
                        int start, int end)
{
    WeightedSums sum;
    for (int i = start; i < end; ++i)
    {
        const auto &row = coefficients[size_t(i)];
        for (int phase = 0; phase < phases; ++phase)
        {
            sum.signal[size_t(phase)] += row[size_t(phase)] * audio[i];
            sum.right[size_t(phase)] += row[size_t(phase)] * right[i];
        }
    }
    return sum;
}

// Gain varies continuously between control points one hop apart. For each FIR
// window, split its reconstruction by the control points that can influence it.
// If the three contributions are b0,b1,b2, a bounded nonnegative gain on each
// can produce at most max(sum(positive b), -sum(negative b)). Constraining all
// contributing control points by this bound accounts for peaks introduced by
// the time-varying gain itself, in addition to peaks present in the input.
struct Detector
{
    // Adjacent phase coefficients can be evaluated together while preserving the tap
    // summation order for each phase. Phase zero is the original PCM sample.
    const std::array<PhaseValues, detectorTaps> coefficients = [] {
        const Interpolator<detectorTaps> filter;
        std::array<PhaseValues, detectorTaps> result{};
        for (int tap = 0; tap < detectorTaps; ++tap)
            for (int phase = 1; phase < phases; ++phase)
                result[size_t(tap)][size_t(phase)] = filter.phase[size_t(phase)][size_t(tap)];
        return result;
    }();
    std::array<History<detectorTaps>, 2> signal, rightWeight;
    int pos = 0;

    float push(const StereoPeak &driven, int channels, int offset, int hop, bool analyse, StereoPeak &rawPeaks)
    {
        const float mix = float(offset) / float(hop);
        const int previous = std::max(0, detectorTaps - 1 - offset);
        float maximum = 0;
        for (int ch = 0; ch < channels; ++ch)
        {
            const auto *x = signal[size_t(ch)].push(driven[size_t(ch)], pos);
            const auto *right = rightWeight[size_t(ch)].push(driven[size_t(ch)] * mix, pos);
            if (!analyse)
                continue;
            float &raw = rawPeaks[size_t(ch)];
            raw = std::abs(x[detectorTaps / 2 - 1]);
            maximum = std::max(maximum, raw);
            const auto early = accumulate(coefficients, x, right, 0, previous);
            const auto late = accumulate(coefficients, x, right, previous, detectorTaps);
            for (int p = 1; p < phases; ++p)
            {
                const auto phase = size_t(p);
                raw = std::max(raw, std::abs(early.signal[phase] + late.signal[phase]));
                const float a = early.signal[phase] - early.right[phase];
                const float b = early.right[phase] + late.signal[phase] - late.right[phase];
                const float c = late.right[phase];
                const float positive = std::max(0.f, a) + std::max(0.f, b) + std::max(0.f, c);
                const float negative = std::max(0.f, -a) + std::max(0.f, -b) + std::max(0.f, -c);
                maximum = std::max(maximum, std::max(positive, negative));
            }
        }
        if (++pos == detectorTaps)
            pos = 0;
        return maximum;
    }
    void reset()
    {
        signal = {};
        rightWeight = {};
        pos = 0;
    }
};

struct WideDetector
{
    static constexpr int taps = 96, centre = taps / 2;
    static constexpr int alignment = centre - detectorTaps / 2;
    // The minimum 64-sample hop lets the wide window span at most three gain intervals.
    static constexpr int maxGainIntervals = 3;
    static_assert(taps - 1 <= (maxGainIntervals - 1) * detectorTaps);

    // The wider, Kaiser-windowed reconstruction retains more band-edge energy
    // than the primary Blackman window. Only act on substantial disagreement,
    // so ordinary programme keeps the primary detector's gain envelope.
    const std::array<PhaseValues, taps> coefficients = [] {
        const auto besselI0 = [](double x)
        {
            double term = 1., sum = 1.;
            for (int k = 1; k <= 12; ++k)
            {
                term *= x * x / (4. * k * k);
                sum += term;
            }
            return sum;
        };
        constexpr double beta = 2.;
        std::array<PhaseValues, taps> result{};
        for (int phase = 1; phase < phases; ++phase)
        {
            double sum = 0.;
            for (int tap = 0; tap < taps; ++tap)
            {
                const double x = tap - (centre - 1) - double(phase) / phases;
                const double radius = x / centre;
                const double angle = MathConstants<double>::pi * x;
                const double h = std::sin(angle) / angle * besselI0(beta * std::sqrt(1. - radius * radius));
                result[size_t(tap)][size_t(phase)] = float(h);
                sum += h;
            }
            for (auto &row : result)
                row[size_t(phase)] /= float(sum);
        }
        return result;
    }();
    std::array<History<taps>, 2> signal, weights;
    int pos = 0;

    void reset()
    {
        signal = {};
        weights = {};
        pos = 0;
    }

    PhaseValues sumPhases(const float *window, int first, int last) const
    {
        PhaseValues result{};
        for (int tap = first; tap < last; ++tap)
        {
            const auto &row = coefficients[size_t(tap)];
            for (size_t phase = 0; phase < row.size(); ++phase)
                result[phase] += row[phase] * window[tap];
        }
        return result;
    }

    void push(const StereoPeak &driven, int channels, int64_t clock, int hop, float ceiling,
              const StereoPeak &shortPeaks, bool analyse, std::array<float, 8> &caps)
    {
        const auto first = clock - (taps - 1);
        const auto startHop = (first < 0 ? first - (hop - 1) : first) / hop;
        const int firstCount = hop - int(first - startHop * hop);
        const float mix = float(clock % hop) / float(hop);
        float cap = 1.f;
        for (int ch = 0; ch < channels; ++ch)
        {
            const auto *x = signal[size_t(ch)].push(driven[size_t(ch)], pos);
            const auto *right = weights[size_t(ch)].push(driven[size_t(ch)] * mix, pos);
            if (!analyse)
                continue;
            std::array<PhaseValues, maxGainIntervals> signalParts;
            PhaseValues reconstructed{};
            int partIndex = 0;
            for (int start = 0, end = std::min(firstCount, taps); start < taps;
                 start = end, end = std::min(end + hop, taps))
            {
                auto &part = signalParts[size_t(partIndex++)];
                part = sumPhases(x, start, end);
                for (int phase = 1; phase < phases; ++phase)
                    reconstructed[size_t(phase)] += part[size_t(phase)];
            }
            // The guard rejects these phases regardless of their weighted bound.
            // Only convolve the gain weights when a longer reconstruction can trigger it.
            if (std::none_of(reconstructed.begin() + 1, reconstructed.end(), [&](float peak) {
                    return std::abs(peak) * reconstructionReserve > shortPeaks[size_t(ch)];
                }))
                continue;

            PhaseValues previous{}, positive{}, negative{};
            partIndex = 0;
            for (int start = 0, end = std::min(firstCount, taps); start < taps;
                 start = end, end = std::min(end + hop, taps))
            {
                const auto rightPart = sumPhases(right, start, end);
                const auto &signalPart = signalParts[size_t(partIndex++)];
                for (int phase = 1; phase < phases; ++phase)
                {
                    const auto p = size_t(phase);
                    const float contribution = previous[p] + signalPart[p] - rightPart[p];
                    positive[p] += std::max(0.f, contribution);
                    negative[p] += std::max(0.f, -contribution);
                    previous[p] = rightPart[p];
                }
            }
            for (int phase = 1; phase < phases; ++phase)
            {
                const auto p = size_t(phase);
                const float bound = std::max(positive[p] + std::max(0.f, previous[p]),
                                             negative[p] + std::max(0.f, -previous[p]));
                if (bound > ceiling && std::abs(reconstructed[p]) * reconstructionReserve > shortPeaks[size_t(ch)])
                    cap = std::min(cap, ceiling / bound);
            }
        }
        // Cap just the gain points that can affect this reconstruction. Even at
        // the minimum 64-sample hop, the last affected window ends before that
        // gain is posted by completeHop(), so the reported latency is unchanged.
        if (cap < 1.f)
            for (auto point = std::max<int64_t>(0, startHop); point <= clock / hop + 1; ++point)
            {
                auto &limit = caps[size_t(point) % caps.size()];
                limit = std::min(limit, cap);
            }
        if (++pos == taps)
            pos = 0;
    }
};

class MatchMonitor
{
    struct Filter
    {
        double b0 = 1., b1 = 0., b2 = 0., a1 = 0., a2 = 0.;
        std::array<double, 2> delay1{}, delay2{};
        double push(double sample, size_t channel) noexcept
        {
            const double next = b0 * sample + delay1[channel];
            delay1[channel] = b1 * sample - a1 * next + delay2[channel];
            delay2[channel] = b2 * sample - a2 * next;
            return next;
        }
        void clear() noexcept { delay1 = {}; delay2 = {}; }
    };

    struct Measure
    {
        Filter shelf, highpass;
        double power = 0.;
        float peak = 0.f;
        void push(const StereoPeak& signal, int channels) noexcept
        {
            for (int c = 0; c < channels; ++c)
            {
                const size_t i = size_t(c);
                const auto sample = std::isfinite(signal[i]) ? signal[i] : 0.f;
                const auto weighted = highpass.push(shelf.push(sample, i), i);
                power += weighted * weighted;
                peak = std::max(peak, std::abs(sample));
            }
        }
        void clear()
        {
            shelf.clear();
            highpass.clear();
            power = 0.;
            peak = 0.f;
        }
    };

  public:
    using Settings = std::array<float, releaseSyncIndex + 1>;

    void prepare(double rate)
    {
        window = std::max(1, roundToInt(3. * rate));
        metering::designKWeighting(dry.shelf, dry.highpass, std::max(8000., rate));
        metering::designKWeighting(wet.shelf, wet.highpass, std::max(8000., rate));
        inputMix.reset(rate, .005);
        limitedMix.reset(rate, .005);
        padRelease = float(1. - std::exp(-1. / (.045 * rate)));
        reset();
    }
    void reset() noexcept
    {
        armed.store(false, std::memory_order_relaxed);
        cancelled.store(false, std::memory_order_relaxed);
        invalidate(BeaconMatchStatus::idle);
        inputMix.setCurrentAndTargetValue(0.f);
        limitedMix.setCurrentAndTargetValue(0.f);
        sharedPad = 1.f;
        publishedPad.store(1.f, std::memory_order_relaxed);
        playing = false;
    }
    void capture() noexcept
    {
        selected.store(BeaconMonitor::output, std::memory_order_relaxed);
        published.store(BeaconMatchStatus::waiting, std::memory_order_release);
        armed.store(true, std::memory_order_release);
    }
    void cancel() noexcept
    {
        armed.store(false, std::memory_order_relaxed);
        selected.store(BeaconMonitor::output, std::memory_order_relaxed);
        published.store(BeaconMatchStatus::idle, std::memory_order_release);
        cancelled.store(true, std::memory_order_release);
    }
    bool select(BeaconMonitor choice) noexcept
    {
        if (choice != BeaconMonitor::output && published.load(std::memory_order_acquire) != BeaconMatchStatus::ready)
            return false;
        selected.store(choice, std::memory_order_relaxed);
        return true;
    }
    void read(BeaconMatch& out) const noexcept
    {
        out.status = published.load(std::memory_order_acquire);
        out.monitor = selected.load(std::memory_order_relaxed);
        out.inputTrimDb = inputDb.load(std::memory_order_relaxed);
        out.limitedTrimDb = limitedDb.load(std::memory_order_relaxed);
    }
    bool needsSettings() const noexcept
    {
        return armed.load(std::memory_order_acquire) || measuring() || status == BeaconMatchStatus::ready;
    }
    void observePlayback(bool rolling) noexcept
    {
        if (playing && !rolling) cancel();
        playing = rolling;
    }
    float livePad() const noexcept { return publishedPad.load(std::memory_order_relaxed); }
    void publishPad() noexcept { publishedPad.store(sharedPad, std::memory_order_relaxed); }
    template<class ReadSettings>
    bool beginBlock(bool live, bool immediate, ReadSettings readSettings)
    {
        if (cancelled.exchange(false, std::memory_order_acq_rel))
            invalidate(BeaconMatchStatus::idle);
        if (!live)
        {
            if (status != BeaconMatchStatus::idle || armed.exchange(false, std::memory_order_acq_rel))
            {
                armed.store(false, std::memory_order_relaxed);
                invalidate(BeaconMatchStatus::idle);
            }
        }
        else if (armed.exchange(false, std::memory_order_acq_rel))
        {
            dry.clear();
            wet.clear();
            samples = 0;
            sharedPad = 1.f;
            capturedSettings = readSettings();
            selected.store(BeaconMonitor::output, std::memory_order_relaxed);
            publish(BeaconMatchStatus::waiting);
        }
        else if ((measuring() || status == BeaconMatchStatus::ready) && readSettings() != capturedSettings)
            invalidate(BeaconMatchStatus::changed);

        const auto mode = live && status == BeaconMatchStatus::ready
            ? selected.load(std::memory_order_relaxed) : BeaconMonitor::output;
        const auto input = mode == BeaconMonitor::input ? 1.f : 0.f;
        const auto limited = mode == BeaconMonitor::limited ? 1.f : 0.f;
        if (immediate)
        {
            inputMix.setCurrentAndTargetValue(input);
            limitedMix.setCurrentAndTargetValue(limited);
        }
        else
        {
            inputMix.setTargetValue(input);
            limitedMix.setTargetValue(limited);
        }
        const auto auditioning = inputMix.isSmoothing() || limitedMix.isSmoothing() || input != 0.f || limited != 0.f;
        if (!auditioning) sharedPad = 1.f;
        return measuring() || auditioning;
    }
    StereoPeak process(const StereoPeak& input, const StereoPeak& limited, int channels, bool aligned,
                       bool delayedBypass) noexcept
    {
        if (delayedBypass)
        {
            inputMix.setCurrentAndTargetValue(0.f);
            limitedMix.setCurrentAndTargetValue(0.f);
            sharedPad = 1.f;
            return limited;
        }
        if (aligned && measuring())
        {
            if (status == BeaconMatchStatus::waiting &&
                std::max(std::abs(input[0]), std::abs(input[1])) >= 1.e-4f)
                publish(BeaconMatchStatus::measuring);
            if (status == BeaconMatchStatus::measuring)
            {
                dry.push(input, channels);
                wet.push(limited, channels);
                if (++samples == window) finish();
            }
        }
        const auto a = inputMix.getNextValue(), b = limitedMix.getNextValue();
        if (a == 0.f && b == 0.f) return limited;
        const auto finite = [](float value) { return std::isfinite(value) ? value : 0.f; };
        const StereoPeak dry{finite(input[0]), finite(input[1])}, wet{finite(limited[0]), finite(limited[1])};
        const auto peak = std::max(inputGain * std::max(std::abs(dry[0]), std::abs(dry[1])),
                                   limitedGain * std::max(std::abs(wet[0]), std::abs(wet[1])));
        // Both comparison sides follow the same envelope, including the side
        // currently unheard, so moving to a louder passage cannot bias the A/B.
        const auto cap = peak > matchSampleGuard ? matchSampleGuard / peak : 1.f;
        sharedPad = std::min(cap, sharedPad + padRelease * (1.f - sharedPad));
        const auto dryGain = a * inputGain * sharedPad;
        const auto wetGain = std::max(0.f, 1.f - (a + b)) + b * limitedGain * sharedPad;
        return {dry[0] * dryGain + wet[0] * wetGain, dry[1] * dryGain + wet[1] * wetGain};
    }

  private:
    bool measuring() const noexcept
    {
        return status == BeaconMatchStatus::waiting || status == BeaconMatchStatus::measuring;
    }
    void publish(BeaconMatchStatus next) noexcept
    {
        status = next;
        published.store(next, std::memory_order_release);
    }
    void invalidate(BeaconMatchStatus next) noexcept
    {
        selected.store(BeaconMonitor::output, std::memory_order_relaxed);
        publish(next);
    }
    void finish() noexcept
    {
        const auto quiet = std::min(dry.power, wet.power);
        if (!(quiet > 1.e-7 * double(window)) || !std::isfinite(quiet))
        {
            invalidate(BeaconMatchStatus::weak);
            return;
        }
        inputGain = float(std::sqrt(quiet / dry.power));
        limitedGain = float(std::sqrt(quiet / wet.power));
        const auto peak = std::max(inputGain * dry.peak, limitedGain * wet.peak);
        // One common pad reserves peak headroom in both captured monitor paths.
        const auto pad = peak > matchSampleGuard ? matchSampleGuard / peak : 1.f;
        inputGain *= pad;
        limitedGain *= pad;
        inputDb.store(Decibels::gainToDecibels(inputGain), std::memory_order_relaxed);
        limitedDb.store(Decibels::gainToDecibels(limitedGain), std::memory_order_relaxed);
        publish(BeaconMatchStatus::ready);
    }

    Measure dry, wet;
    Settings capturedSettings{};
    int window = 144000, samples = 0;
    float inputGain = 1.f, limitedGain = 1.f;
    float sharedPad = 1.f, padRelease = 1.f;
    SmoothedValue<float> inputMix, limitedMix;
    BeaconMatchStatus status = BeaconMatchStatus::idle;
    std::atomic<BeaconMatchStatus> published{BeaconMatchStatus::idle};
    std::atomic<BeaconMonitor> selected{BeaconMonitor::output};
    std::atomic<float> inputDb{0.f}, limitedDb{0.f}, publishedPad{1.f};
    std::atomic<bool> armed{false}, cancelled{false};
    bool playing = false;
};

// Programme weight only. The full-band gain detector and both reconstruction
// bounds still see the same unfiltered input and share the same gain cap.
struct BassContent
{
    void prepare(double rate) noexcept
    {
        constexpr double cutoff = 120.;
        const auto k = std::tan(MathConstants<double>::pi * cutoff / rate);
        const auto scale = 1. / (1. + MathConstants<double>::sqrt2 * k + k * k);
        b0 = k * k * scale;
        a1 = 2. * (k * k - 1.) * scale;
        a2 = (1. - MathConstants<double>::sqrt2 * k + k * k) * scale;
        energyStep = 1. - std::exp(-1. / (.026 * rate));
        reset();
    }
    void reset() noexcept
    {
        z1.fill(0.);
        z2.fill(0.);
        bass = total = 0.;
    }
    void push(const StereoPeak& frame, int channels) noexcept
    {
        double lowPower = 0., power = 0.;
        for (int c = 0; c < channels; ++c)
        {
            const auto ch = size_t(c);
            const double x = frame[ch];
            const auto weighted = b0 * x;
            const auto low = weighted + z1[ch];
            z1[ch] = 2. * weighted - a1 * low + z2[ch];
            z2[ch] = weighted - a2 * low;
            lowPower += low * low;
            power += x * x;
        }
        bass += energyStep * (lowPower - bass);
        total += energyStep * (power - total);
    }
    float weight() const noexcept
    {
        // Smoothly ignore leakage from high-only peaks. Summed channel power
        // keeps anti-phase bass from disappearing from the release control.
        const auto fraction = total > 1.e-12 ? bass / total : 0.;
        const auto x = jlimit(0., 1., (fraction - .12) / .66);
        return float(x * x * (3. - 2. * x));
    }

    std::array<double, 2> z1{}, z2{};
    double b0 = 0., a1 = 0., a2 = 0., energyStep = 0.;
    double bass = 0., total = 0.;
};

class Beacon final : public Processor
{
  public:
    Beacon() : Processor(Kind::limiter) { clearMeters(); }
    AudioProcessorEditor *createEditor() override;
    double getTailLengthSeconds() const override { return 0.; }

    void prepareToPlay(double sampleRate, int) override
    {
        rate = std::max(1000., sampleRate);
        hop = std::max(detectorTaps, int(std::lround(rate * .002)));
        latency = 3 * hop + detectorTaps / 2;
        delay.resize(size_t(latency + 1));
        trueDrive.reset(rate, .002);
        adaptiveBlend.reset(rate / hop, .020);
        sustainRecovery.reset(rate / hop, .020);
        transientRecovery.reset(rate / hop, .020);
        bassRecovery.reset(rate / hop, .020);
        bassContent.prepare(rate);
        programmeAttack = float(1. - std::exp(-hop / (.085 * rate)));
        programmeRelease = float(1. - std::exp(-hop / (.180 * rate)));
        // This is shorter than the minimum reported delay, so an incoming
        // bypass can exit Difference before delayed dry reaches the output.
        differenceMix.reset(rate, .005);
        match.prepare(rate);
        setLatencySamples(latency);
        reset();
    }
    void releaseResources() override { reset(); }
    void reset() override
    {
        std::fill(delay.begin(), delay.end(), Frame{});
        detector.reset();
        wideDetector.reset();
        meterFilter.reset();
        limits.fill(1.f);
        gain.fill(1.f);
        rawHistory.fill({});
        sampleGain = linkedGain = hopLimit = 1.f;
        programmeLoad = 0.f;
        adaptiveBlend.setCurrentAndTargetValue(0.f);
        sustainRecovery.setCurrentAndTargetValue(0.f);
        transientRecovery.setCurrentAndTargetValue(0.f);
        bassRecovery.setCurrentAndTargetValue(0.f);
        bassContent.reset();
        measuringBass = false;
        clock = 0;
        head = holdRemaining = 0;
        syncedReleaseMs.store(0.f, std::memory_order_relaxed);
        differenceMix.setCurrentAndTargetValue(0.f);
        match.reset();
        clearMeters();
    }
    void setStateInformation(const void *bytes, int size) override
    {
        auto xml = getXmlFromBinary(bytes, size);
        if (!xml || !xml->hasTagName(state.state.getType().toString()))
            return;
        setDifference(false);
        match.cancel();
        auto incoming = ValueTree::fromXml(*xml);
        const auto &defs = parametersFor(Kind::limiter);
        for (size_t i = 3; i < defs.size(); ++i)
        {
            const auto &def = defs[i];
            if (incoming.getChildWithProperty("id", def.id).isValid())
                continue;
            ValueTree param("PARAM");
            param.setProperty("id", def.id, nullptr);
            param.setProperty("value", def.initial, nullptr);
            incoming.appendChild(param, nullptr);
        }
        state.replaceState(incoming);
    }
    void processBlock(AudioBuffer<float> &audio, MidiBuffer &) override { process(audio, false); }
    void processBlockBypassed(AudioBuffer<float> &audio, MidiBuffer &) override { process(audio, true); }

    void readings(BeaconMeters &dest) const noexcept
    {
        for (size_t i = 0; i < 2; ++i)
        {
            dest.sampleDb[i] = sampleDb[i].load(std::memory_order_relaxed);
            dest.truePeakDb[i] = trueDb[i].load(std::memory_order_relaxed);
            dest.heldTruePeakDb[i] = heldDb[i].load(std::memory_order_relaxed);
        }
        dest.reductionDb = grDb.load(std::memory_order_relaxed);
        dest.sequence = sequence.load(std::memory_order_relaxed);
        dest.auditioningDifference = differenceListening.load(std::memory_order_relaxed);
    }
    void setDifference(bool enabled) noexcept
    {
        if (enabled) match.cancel();
        differenceRequested.store(enabled, std::memory_order_relaxed);
    }
    bool wantsDifference() const noexcept { return differenceRequested.load(std::memory_order_relaxed); }
    bool captureMatch() noexcept
    {
        if (isNonRealtime()) return false;
        setDifference(false);
        match.capture();
        return true;
    }
    bool setMonitor(BeaconMonitor mode) noexcept
    {
        if (mode != BeaconMonitor::output && isNonRealtime()) return false;
        if (!match.select(mode)) return false;
        setDifference(false);
        return true;
    }
    void readMatch(BeaconMatch& state) const noexcept { match.read(state); }
    float matchPad() const noexcept { return match.livePad(); }
    void closeMatch() noexcept { match.cancel(); }
    float syncedRelease() const noexcept { return syncedReleaseMs.load(std::memory_order_relaxed); }
    void resetPeakHold()
    {
        for (auto &held : heldDb)
            held.store(silenceDb, std::memory_order_relaxed);
        clearHold.store(true, std::memory_order_relaxed);
    }

  private:
    struct Frame
    {
        std::array<float, 2> dry{}, sample{}, driven{};
        float target = 1.f, sampleGr = 1.f, monitorDrive = 1.f;
        bool trueMode = false, bypass = false;
    };
    void clearMeters()
    {
        for (size_t i = 0; i < 2; ++i)
        {
            sampleDb[i].store(silenceDb);
            trueDb[i].store(silenceDb);
            heldDb[i].store(silenceDb);
        }
        grDb.store(0);
        outputPeak.store(0);
        differenceListening.store(false, std::memory_order_relaxed);
        sequence.fetch_add(1, std::memory_order_relaxed);
    }
    int behind(int n) const
    {
        int j = head - n;
        return j < 0 ? j + int(delay.size()) : j;
    }
    void completeHop(int64_t centreHop, float release, float hold)
    {
        for (int shift = -1; shift <= 2; ++shift)
        {
            const auto k = centreHop + shift;
            if (k >= 0)
            {
                auto &cap = limits[size_t(k) % limits.size()];
                cap = std::min(cap, hopLimit);
            }
        }
        hopLimit = 1.f;
        const auto ready = centreHop - 1;
        if (ready < 0)
            return;
        const auto slot = size_t(ready) % gain.size();
        const float cap = limits[slot];
        // The cap history distinguishes an isolated peak from repeated or sustained
        // attenuation. The actual gain contributes a smaller, instantaneous depth term.
        const auto request = std::min(1.f, 3.f * (1.f - cap));
        programmeLoad += (request - programmeLoad) *
                         (request > programmeLoad ? programmeAttack : programmeRelease);
        const auto adaptive = adaptiveBlend.getNextValue();
        const auto sustainAdjustment = sustainRecovery.getNextValue();
        const auto transientAdjustment = transientRecovery.getNextValue();
        const auto bassAdjustment = bassRecovery.getNextValue();
        if (cap <= linkedGain && cap < 1.f)
        {
            linkedGain = cap;
            holdRemaining = int(std::lround(hold * rate * .001));
        }
        else if (holdRemaining > 0)
        {
            linkedGain = std::min(linkedGain, cap);
            holdRemaining = std::max(0, holdRemaining - hop);
        }
        else
        {
            auto coefficient = release;
            if (adaptive > 0.f && linkedGain < 1.f)
            {
                const auto pressure = std::min(1.f, .95f * programmeLoad + .25f * (1.f - linkedGain));
                auto timeScale = defaultTransientRecovery + 2.25f * pressure;
                // Use the accumulated demand to change the release tail. The
                // immediate gain depth can be large even after one short peak.
                constexpr float sustainKnee = .24f;
                if (transientAdjustment != 0.f && programmeLoad < sustainKnee)
                    timeScale += transientAdjustment * (1.f - programmeLoad / sustainKnee);
                if (sustainAdjustment != 0.f && programmeLoad > sustainKnee)
                    timeScale += sustainAdjustment * ((programmeLoad - sustainKnee) / (1.f - sustainKnee));
                if (bassAdjustment > 0.f)
                    timeScale += 3.5f * bassAdjustment * bassContent.weight();
                coefficient = std::pow(release, 1.f / (1.f + adaptive * (timeScale - 1.f)));
            }
            // Both release shapes obey exactly the same reconstructed gain cap.
            linkedGain = std::min(cap, 1.f + (linkedGain - 1.f) * coefficient);
        }
        gain[slot] = linkedGain;
        limits[slot] = 1.f;
    }
    StereoPeak differenceSignal(const Frame &source, const StereoPeak &limited) const noexcept
    {
        if (!source.trueMode && source.sampleGr == 1.f)
            return {};
        StereoPeak output{};
        const auto pad = differencePad / source.monitorDrive;
        for (size_t channel = 0; channel < output.size(); ++channel)
        {
            const auto driven = source.trueMode ? source.driven[channel]
                                                : source.dry[channel] * source.monitorDrive;
            const auto removed = (driven - limited[channel]) * pad;
            output[channel] = std::isfinite(removed) ? removed : 0.f;
        }
        const auto peak = std::max(std::abs(output[0]), std::abs(output[1]));
        if (peak > differenceSampleGuard)
            for (auto &sample : output) sample *= differenceSampleGuard / peak;
        return output;
    }
    void process(AudioBuffer<float> &audio, bool bypass)
    {
        ScopedNoDenormals noDenormals;
        const int channels = std::min(2, audio.getNumChannels()), count = audio.getNumSamples();
        if (channels == 0 || count == 0 || delay.empty())
            return;
        const float drive = Decibels::decibelsToGain(value(0)), ceiling = Decibels::decibelsToGain(value(1));
        // An abrupt drive step creates a broadband discontinuity. Smooth changes on the
        // reconstructed path, while starting immediately at the host's loaded drive.
        if (clock == 0)
            trueDrive.setCurrentAndTargetValue(drive);
        else
            trueDrive.setTargetValue(drive);
        const bool active = value(3) >= .5f;
        const auto sync = active ? jlimit(0, int(beaconReleaseDivisions.size()) - 1, roundToInt(value(releaseSyncIndex))) : 0;
        const bool realtime = !isNonRealtime();
        const bool needsMonitorPosition = realtime && !bypass && match.needsSettings();
        const auto* playhead = (sync > 0 || needsMonitorPosition) ? getPlayHead() : nullptr;
        const auto position = playhead ? playhead->getPosition() : Optional<AudioPlayHead::PositionInfo>{};
        const auto bpm = position ? position->getBpm() : Optional<double>{};
        const auto tempoRelease = sync > 0 && bpm && std::isfinite(*bpm) && *bpm > 0.
            ? 60000. * beaconReleaseDivisions[size_t(sync)].beats / *bpm : 0.;
        const auto synced = tempoRelease <= std::numeric_limits<float>::max() ? float(tempoRelease) : 0.f;
        syncedReleaseMs.store(synced, std::memory_order_relaxed);
        const float releaseTime = value(2), release = float(std::exp(-1. / (rate * .001 * releaseTime)));
        const float releaseHop = float(std::exp(-hop / (rate * .001 * (synced > 0.f ? synced : releaseTime))));
        const auto adaptive = active && value(6) >= .5f ? 1.f : 0.f;
        const auto recovery = std::round(value(7) * 10.f) / 10.f - defaultSustainRecovery;
        const auto transient = std::round(value(8) * 100.f) / 100.f - defaultTransientRecovery;
        const auto bass = value(9) * .01f;
        if (clock == 0)
        {
            adaptiveBlend.setCurrentAndTargetValue(adaptive);
            sustainRecovery.setCurrentAndTargetValue(recovery);
            transientRecovery.setCurrentAndTargetValue(transient);
            bassRecovery.setCurrentAndTargetValue(bass);
        }
        else
        {
            adaptiveBlend.setTargetValue(adaptive);
            sustainRecovery.setTargetValue(recovery);
            transientRecovery.setTargetValue(transient);
            bassRecovery.setTargetValue(bass);
        }
        const auto updateBassAnalysis = [&] {
            const bool analyseBass = (adaptive > 0.f || adaptiveBlend.isSmoothing()) &&
                                     (bass > 0.f || bassRecovery.isSmoothing());
            if (!analyseBass && measuringBass) bassContent.reset();
            measuringBass = analyseBass;
        };
        updateBassAnalysis();
        const bool listen = realtime && !bypass && wantsDifference();
        if (needsMonitorPosition && position)
            match.observePlayback(position->getIsPlaying());
        const bool matchedPath = match.beginBlock(realtime && !bypass, !realtime || clock == 0, [this] {
            MatchMonitor::Settings settings{};
            for (size_t i = 0; i < settings.size(); ++i)
                settings[i] = value(int(i));
            return settings;
        });
        if (!realtime || clock == 0)
            differenceMix.setCurrentAndTargetValue(listen ? 1.f : 0.f);
        const bool auditionPath = listen || differenceMix.getCurrentValue() > 0.f;
        const float hold = value(4),
                    target = ceiling * reconstructionReserve * Decibels::decibelsToGain(-value(5));
        std::array<float, 2> sampleMax{}, trueMax{};
        float minimumGain = 1.f;
        bool auditioned = false;
        auto *const *out = audio.getArrayOfWritePointers();
        for (int i = 0; i < count; ++i)
        {
            auto &in = delay[size_t(head)];
            in.dry[0] = out[0][i];
            in.dry[1] = channels == 2 ? out[1][i] : 0.f;
            const float detectorDrive = trueDrive.getNextValue();
            for (size_t c = 0; c < 2; ++c)
                in.driven[c] = in.dry[c] * detectorDrive;
            if (measuringBass) bassContent.push(in.driven, channels);
            // Keep the original, instantaneous sample-peak transfer and release
            // verbatim. The fixed delay is compensated in either mode.
            const float inputPeak = drive * std::max(std::abs(in.dry[0]), std::abs(in.dry[1]));
            const float legacyTarget = inputPeak > ceiling ? ceiling / inputPeak : 1.f;
            sampleGain =
                legacyTarget < sampleGain ? legacyTarget : legacyTarget + release * (sampleGain - legacyTarget);
            const float legacyGain = drive * sampleGain;
            for (size_t c = 0; c < 2; ++c)
                in.sample[c] = jlimit(-ceiling, ceiling, in.dry[c] * legacyGain);
            in.sampleGr = sampleGain;
            in.monitorDrive = active ? detectorDrive : drive;
            in.target = target;
            in.trueMode = active;
            in.bypass = bypass;

            const int offset = int(clock % hop);
            const auto rawSlot = size_t(clock) % rawHistory.size();
            rawHistory[rawSlot] = {};
            const float peak = detector.push(in.driven, channels, offset, hop,
                                             active || delay[size_t(behind(detectorTaps / 2))].trueMode,
                                             rawHistory[rawSlot]);
            const float localCeiling =
                clock >= detectorTaps / 2 ? delay[size_t(behind(detectorTaps / 2))].target : target;
            if (peak > localCeiling)
                hopLimit = std::min(hopLimit, localCeiling / peak);
            const auto &wideCentre = delay[size_t(behind(WideDetector::centre))];
            wideDetector.push(in.driven, channels, clock, hop,
                              clock >= WideDetector::centre ? wideCentre.target : target,
                              rawHistory[(rawSlot + 1) % rawHistory.size()], active || wideCentre.trueMode, limits);
            const int64_t centre = clock - detectorTaps / 2;
            if (centre == -1 || (centre >= 0 && centre % hop == hop - 1))
            {
                completeHop(centre < 0 ? -1 : centre / hop, releaseHop, hold);
                updateBassAnalysis();
            }

            const auto &source = delay[size_t(behind(latency))];
            std::array<float, 2> frame{};
            if (clock >= latency)
            {
                if (source.bypass)
                    frame = source.dry;
                else if (source.trueMode)
                {
                    const auto t = clock - latency, k = t / hop;
                    const float fraction = float(t % hop) / float(hop);
                    const float a = gain[size_t(k) % gain.size()], b = gain[size_t(k + 1) % gain.size()];
                    const float g = a + fraction * (b - a);
                    for (size_t c = 0; c < 2; ++c)
                        frame[c] = source.driven[c] * g;
                    minimumGain = std::min(minimumGain, g);
                }
                else
                {
                    frame = source.sample;
                    minimumGain = std::min(minimumGain, source.sampleGr);
                }
            }
            // Keep the limiter running and its meters independent of the
            // monitor blend. The difference is never put back into the detector.
            auto output = frame;
            if (matchedPath)
                output = match.process(source.dry, frame, channels, clock >= latency, source.bypass);
            if (auditionPath)
            {
                if (source.bypass)
                    differenceMix.setCurrentAndTargetValue(0.f);
                else
                {
                    differenceMix.setTargetValue(listen ? 1.f : 0.f);
                    const auto amount = differenceMix.getNextValue();
                    if (amount > 0.f && clock >= latency)
                    {
                        const auto removed = differenceSignal(source, frame);
                        const auto blend = amount * amount * (3.f - 2.f * amount);
                        for (size_t c = 0; c < output.size(); ++c)
                            output[c] = amount == 1.f ? removed[c] : output[c] + blend * (removed[c] - output[c]);
                        auditioned = true;
                    }
                }
            }
            for (int c = 0; c < channels; ++c)
            {
                out[c][i] = output[size_t(c)];
                sampleMax[size_t(c)] = std::max(sampleMax[size_t(c)], std::abs(frame[size_t(c)]));
            }
            const auto measured = meterFilter.pushFrame(frame, channels);
            for (int c=0; c<channels; ++c)
                trueMax[size_t(c)] = std::max(trueMax[size_t(c)], measured[size_t(c)]);
            if (++head == int(delay.size()))
                head = 0;
            ++clock;
        }
        const bool resetHold = clearHold.exchange(false, std::memory_order_relaxed);
        for (size_t c = 0; c < 2; ++c)
        {
            const float tp = Decibels::gainToDecibels(trueMax[c], silenceDb);
            trueDb[c].store(tp, std::memory_order_relaxed);
            sampleDb[c].store(Decibels::gainToDecibels(sampleMax[c], silenceDb), std::memory_order_relaxed);
            heldDb[c].store(resetHold ? tp : std::max(tp, heldDb[c].load(std::memory_order_relaxed)),
                            std::memory_order_relaxed);
        }
        grDb.store(-Decibels::gainToDecibels(minimumGain, silenceDb), std::memory_order_relaxed);
        outputPeak.store(std::max(trueMax[0], trueMax[1]), std::memory_order_relaxed);
        differenceListening.store(auditioned, std::memory_order_relaxed);
        match.publishPad();
        sequence.fetch_add(1, std::memory_order_relaxed);
    }

    SmoothedValue<float, ValueSmoothingTypes::Multiplicative> trueDrive;
    SmoothedValue<float> differenceMix, adaptiveBlend, sustainRecovery, transientRecovery, bassRecovery;
    BassContent bassContent;
    MatchMonitor match;
    Detector detector;
    WideDetector wideDetector;
    std::array<StereoPeak, WideDetector::alignment + 1> rawHistory{};
    metering::TruePeak8x meterFilter;
    std::vector<Frame> delay;
    std::array<float, 8> limits{}, gain{};
    std::array<std::atomic<float>, 2> sampleDb{}, trueDb{}, heldDb{};
    std::atomic<float> grDb{0};
    std::atomic<unsigned> sequence{0};
    std::atomic<bool> clearHold{false};
    std::atomic<bool> differenceRequested{false}, differenceListening{false};
    std::atomic<float> syncedReleaseMs{0.f};
    int64_t clock = 0;
    int hop = 96, latency = 320, head = 0, holdRemaining = 0;
    double rate = 48000.;
    float sampleGain = 1, linkedGain = 1, hopLimit = 1;
    float programmeLoad = 0.f, programmeAttack = 0.f, programmeRelease = 0.f;
    bool measuringBass = false;
};

const Colour panel(0xff1b2027), shell(0xff10141a), border(0xff343c46), textColour(0xffeef2f5), dim(0xffaab5c2),
    teal(0xff7ee2ca), amber(0xffefb37b);

void caption(Graphics &g, const String &s, Rectangle<int> r, Font f, Colour c,
             Justification j = Justification::centredLeft)
{
    g.setColour(c);
    g.setFont(f);
    g.drawFittedText(s, r, j, 1, .9f);
}
class ValueControl final : public Component
{
  public:
    ValueControl(Beacon &p, int index) : param(parametersFor(Kind::limiter)[size_t(index)])
    {
        addAndMakeVisible(slider);
        slider.setTitle(param.name);
        if (index == 2)
            slider.setTooltip("Set the release time in milliseconds. This also applies when Release sync has no host tempo.");
        if (index == 5)
            slider.setTooltip("Additional true-peak headroom in dB. The 8x detector also allows 0.17 dB for "
                              "inter-phase under-read.");
        if (index == 7)
            slider.setTooltip("Maximum Adaptive release as a multiple of Release. Increase it to let sustained "
                              "gain reduction recover more slowly. Brief peaks keep their faster recovery.");
        if (index == 8)
            slider.setTooltip("Minimum Adaptive release as a multiple of Release. Increase it to let brief peaks "
                              "recover more slowly. Sustained gain reduction uses its own setting.");
        if (index == 9)
            slider.setTooltip("Slow Adaptive recovery during bass-heavy limiting to smooth gain changes within kick and sub cycles.");
        slider.setSliderStyle(Slider::LinearHorizontal);
        slider.setTextBoxStyle(Slider::TextBoxRight, false, 77, 23);
        slider.setColour(Slider::trackColourId, teal);
        slider.setColour(Slider::thumbColourId, textColour);
        slider.setColour(Slider::backgroundColourId, border);
        slider.setColour(Slider::textBoxTextColourId, textColour);
        slider.setColour(Slider::textBoxBackgroundColourId, shell);
        slider.setColour(Slider::textBoxOutlineColourId, border);
        attachment = std::make_unique<AudioProcessorValueTreeState::SliderAttachment>(p.state, param.id, slider);
        slider.textFromValueFunction = [this, &p, index](double v) {
            if (index == 9 && v == 0.) return String("Off");
            const String unit = index == 1 ? (p.value(3) >= .5f ? " dBTP" : " dBFS") : param.unit;
            return String(v, param.step < .1f ? 2 : param.step < 1.f ? 1 : 0) + unit;
        };
        slider.valueFromTextFunction = [](const String &s) { return s.getDoubleValue(); };
        slider.setDoubleClickReturnValue(true, param.initial);
        slider.updateText();
    }
    void refreshUnit() { slider.updateText(); }
    void resized() override { slider.setBounds(getLocalBounds().withTrimmedLeft(121)); }
    void paint(Graphics &g) override
    {
        caption(g, param.name, getLocalBounds().withWidth(117), brand::font(13.3f, true),
                isEnabled() ? textColour : dim.darker(.4f));
    }
    const Parameter &param;

  private:
    Slider slider;
    std::unique_ptr<AudioProcessorValueTreeState::SliderAttachment> attachment;
};

class BeaconEditor final : public AudioProcessorEditor, private Timer
{
  public:
    explicit BeaconEditor(Beacon &b) : AudioProcessorEditor(b), processor(b)
    {
        setOpaque(true);
        addAndMakeVisible(mode);
        mode.setTitle("Peak detection");
        mode.addItem("Sample peak", 1);
        mode.addItem("True peak (8x)", 2);
        mode.setTooltip("True peak detects and constrains reconstructed inter-sample peaks.");
        modeLink = std::make_unique<AudioProcessorValueTreeState::ComboBoxAttachment>(b.state, "truePeak", mode);
        addAndMakeVisible(releaseMode);
        releaseMode.setTitle("Release mode");
        releaseMode.addItem("Fixed", 1);
        releaseMode.addItem("Adaptive", 2);
        releaseMode.setTooltip("In True Peak mode, Adaptive recovers sooner after brief peaks and slows down "
                               "under sustained reduction. Release sets the reference time.");
        releaseLink = std::make_unique<AudioProcessorValueTreeState::ComboBoxAttachment>(
            b.state, "releaseMode", releaseMode);
        addAndMakeVisible(releaseSync);
        releaseSync.setTitle("Release sync");
        for (const auto& division : beaconReleaseDivisions)
            releaseSync.addItem(division.name, releaseSync.getNumItems() + 1);
        releaseSync.setTooltip("Set the True Peak release from the host tempo. Adaptive uses the division as its reference time.");
        syncLink = std::make_unique<AudioProcessorValueTreeState::ComboBoxAttachment>(
            b.state, "releaseSync", releaseSync);
        difference.setTitle("Listen to limiter difference");
        difference.setTooltip("Hear the removed signal with Drive compensation and a 12 dB monitor pad. "
                              "Very large cues get a linked stereo safety cap. Live audition only.");
        difference.setColour(ToggleButton::textColourId, textColour);
        difference.setColour(ToggleButton::tickColourId, amber);
        difference.onClick = [this] { processor.setDifference(difference.getToggleState()); repaint(); };
        addAndMakeVisible(difference);
        for (size_t i = 0; i < controls.size(); ++i)
        {
            constexpr int indices[] = {0, 1, 2, 8, 7, 9, 4, 5};
            controls[i] = std::make_unique<ValueControl>(b, indices[i]);
            addAndMakeVisible(*controls[i]);
        }
        addAndMakeVisible(clear);
        clear.setButtonText("Reset max");
        clear.setTooltip("Clear the held output true-peak maximum");
        clear.onClick = [this] {
            processor.resetPeakHold();
            held = silenceDb;
            repaint();
        };
        for (auto* button : {&measure, &heardInput, &heardLimited, &heardOutput})
            addAndMakeVisible(*button);
        measure.setTitle("Measure matched passage");
        measure.setTooltip("Measure three seconds of the same limiter input and output to match their listening levels.");
        measure.onClick = [this] { processor.captureMatch(); read(); repaint(); };
        heardInput.setTitle("Matched input");
        heardLimited.setTitle("Matched limiter");
        heardOutput.setTitle("Normal limiter output");
        heardInput.setTooltip("Hear the level-matched input. Both comparison sides share peak headroom as the music plays.");
        heardLimited.setTooltip("Hear the level-matched limiter. Both comparison sides share peak headroom as the music plays.");
        heardInput.onClick = [this] { processor.setMonitor(BeaconMonitor::input); read(); repaint(); };
        heardLimited.onClick = [this] { processor.setMonitor(BeaconMonitor::limited); read(); repaint(); };
        heardOutput.onClick = [this] { processor.setMonitor(BeaconMonitor::output); read(); repaint(); };
        setSize(608, 563);
        read();
        startTimerHz(25);
    }
    ~BeaconEditor() override
    {
        stopTimer();
        processor.setDifference(false);
        processor.closeMatch();
    }
    void resized() override
    {
        mode.setBounds(getWidth() - 196, 25, 178, 29);
        difference.setBounds(getWidth() - 304, 25, 101, 29);
        clear.setBounds(getWidth() - 99, 85, 75, 24);
        int y = 220;
        const int width = getWidth() - 42;
        for (size_t i = 0; i < 3; ++i)
        {
            controls[i]->setBounds(21, y, width, 29);
            y += 31;
        }
        releaseMode.setBounds(142, y, 150, 28);
        releaseSync.setBounds(getWidth() - 182, y, 161, 28);
        y += 31;
        const int half = (width - 12) / 2;
        controls[3]->setBounds(21, y, half, 29);
        controls[4]->setBounds(33 + half, y, width - half - 12, 29);
        y += 31;
        controls[5]->setBounds(21, y, width, 29);
        controls[6]->setBounds(21, y + 31, width, 29);
        controls[7]->setBounds(21, y + 62, width, 29);
        measure.setBounds(getWidth() - 371, 482, 107, 27);
        heardInput.setBounds(getWidth() - 256, 482, 75, 27);
        heardLimited.setBounds(getWidth() - 174, 482, 77, 27);
        heardOutput.setBounds(getWidth() - 90, 482, 68, 27);
    }
    int getControlParameterIndex(Component& control) override
    {
        return &control == &releaseSync ? processor.state.getParameter("releaseSync")->getParameterIndex() : -1;
    }
    void paint(Graphics &g) override
    {
        g.fillAll(panel);
        auto header = getLocalBounds().removeFromTop(73);
        g.setGradientFill(ColourGradient(Colour(0xff193533), 0, 0, shell, float(getWidth()), 70, false));
        g.fillRect(header);
        g.setColour(teal);
        g.fillRect(0, 0, getWidth(), 2);
        caption(g, "Undercut", {18, 6, 190, 18}, brand::font(11.5f, true), teal);
        caption(g, "Beacon", {16, 22, 148, 43}, brand::font(36, true), textColour);
        caption(g, "Mastering limiter", {147, 35, 148, 22}, brand::font(14), dim);
        auto glass = Rectangle<int>(13, 79, getWidth() - 26, 137);
        g.setColour(shell);
        g.fillRoundedRectangle(glass.toFloat(), 6);
        const bool differenceOn = processor.wantsDifference();
        caption(g, differenceOn || matching.monitor != BeaconMonitor::output ? "Limited true peak" : "Output true peak", {25, 85, 163, 21},
                brand::font(14.6f, true), textColour);
        const float limit = processor.value(1);
        auto number = [](float v) { return v < -99.f ? String::fromUTF8("−∞") : String(v, 2); };
        caption(g, "Max  " + number(held) + " dBTP", {185, 85, getWidth() - 295, 22}, brand::mono(12.4f),
                held > limit + .05f ? amber : teal, Justification::centredRight);
        const float x = 44, width = getWidth() - 167.f;
        for (int ch = 0; ch < processor.getTotalNumOutputChannels() && ch < 2; ++ch)
        {
            const int y = 116 + ch * 26;
            caption(g, ch == 0 ? "L" : "R", {25, y, 18, 20}, brand::mono(12), dim);
            for (int i = 0; i < 50; ++i)
            {
                const float threshold = -54.f + (i + 1) * 54.f / 50;
                const float left = x + i * width / 50;
                g.setColour(tp[size_t(ch)] >= threshold ? (threshold <= limit ? teal : amber) : border);
                g.fillRoundedRectangle(left, float(y + 7), width / 50 - 1.5f, 7, 1);
            }
            caption(g, number(tp[size_t(ch)]) + " dBTP", {getWidth() - 119, y, 93, 22}, brand::mono(12),
                    textColour, Justification::centredRight);
        }
        caption(g, "Gain reduction  " + String(reduction, 1) + " dB", {25, 170, 255, 23}, brand::mono(12), dim);
        const auto sample = std::max(sp[0], sp[1]);
        caption(g, "Sample peak  " + number(sample) + " dBFS", {getWidth() - 281, 170, 255, 23}, brand::mono(12),
                dim, Justification::centredRight);
        const double sr = processor.getSampleRate();
        const String delayText =
            sr > 0 ? String(1000. * processor.getLatencySamples() / sr, 2) + " ms compensated" : "Awaiting audio";
        auto status = differenceOn
            ? (auditioned ? String("Listening to difference  /  -12 dB  /  ") : String("Difference armed  /  ")) + delayText
            : (mode.getSelectedId() == 2 ? String("8x true-peak limiting") : String("Sample-peak limiting")) +
                String::fromUTF8(processor.getTotalNumOutputChannels() == 1 ? "  ·  Mono  ·  " : "  ·  Stereo linked  ·  ") + delayText;
        if (!differenceOn && mode.getSelectedId() == 2 && releaseSync.getSelectedId() > 1)
        {
            const auto synced = processor.syncedRelease();
            status += synced > 0.f ? "  /  Release " + String(synced, 1) + " ms" : "  /  Manual release";
        }
        caption(g, status, {24, 192, getWidth() - 48, 18}, brand::font(11.7f), differenceOn ? amber : dim);
        caption(g, "Release mode", {21, releaseMode.getY(), 102, 29}, brand::font(13.3f, true),
                releaseMode.isEnabled() ? textColour : dim.darker(.4f));
        caption(g, "Release sync", {releaseSync.getX() - 110, releaseSync.getY(), 102, 29}, brand::font(13.3f, true),
                releaseSync.isEnabled() ? textColour : dim.darker(.4f));
        g.setColour(border);
        g.drawHorizontalLine(405, 20.f, float(getWidth() - 20));
        g.setColour(shell);
        g.fillRoundedRectangle(Rectangle<float>(13.f, 474.f, float(getWidth() - 26), 76.f), 6.f);
        caption(g, "Matched audition", {24, 485, 170, 20}, brand::font(14.6f, true), textColour);
        String matchingStatus;
        switch (matching.status)
        {
        case BeaconMatchStatus::waiting: matchingStatus = "Waiting for signal"; break;
        case BeaconMatchStatus::measuring: matchingStatus = "Measuring the same 3-second passage"; break;
        case BeaconMatchStatus::ready:
            matchingStatus = "Input " + String(matching.inputTrimDb, 1) + " dB  /  Limited " +
                             String(matching.limitedTrimDb, 1) + " dB";
            break;
        case BeaconMatchStatus::weak: matchingStatus = "Signal too quiet to match"; break;
        case BeaconMatchStatus::changed: matchingStatus = "Settings changed. Measure again."; break;
        default: matchingStatus = "Play a passage, then measure"; break;
        }
        caption(g, matchingStatus, {24, 514, getWidth() - 48, 16}, brand::mono(11.5f), dim);
        if (matching.monitor != BeaconMonitor::output)
        {
            const auto pad = Decibels::gainToDecibels(processor.matchPad(), silenceDb);
            const auto notice = pad < -.05f ? "Shared pad " + String(pad, 1) + " dB. " : String("Live monitor. ");
            caption(g, notice + "Select Output before a real-time bounce.", {24, 531, getWidth() - 48, 16},
                    brand::font(11.5f), amber);
        }
    }

  private:
    void read()
    {
        BeaconMeters m;
        processor.readings(m);
        processor.readMatch(matching);
        difference.setToggleState(processor.wantsDifference(), dontSendNotification);
        difference.setEnabled(!processor.isNonRealtime());
        const auto live = !processor.isNonRealtime();
        const auto ready = live && matching.status == BeaconMatchStatus::ready;
        measure.setEnabled(live);
        heardInput.setEnabled(ready);
        heardLimited.setEnabled(ready);
        heardInput.setToggleState(matching.monitor == BeaconMonitor::input, dontSendNotification);
        heardLimited.setToggleState(matching.monitor == BeaconMonitor::limited, dontSendNotification);
        heardOutput.setToggleState(matching.monitor == BeaconMonitor::output && !processor.wantsDifference(), dontSendNotification);
        auditioned = m.auditioningDifference;
        const double now = Time::getMillisecondCounterHiRes();
        if (m.sequence != sequence)
            latestTime = now;
        sequence = m.sequence;
        for (size_t i = 0; i < 2; ++i)
        {
            tp[i] = std::max(now - latestTime < 200 ? m.truePeakDb[i] : silenceDb, tp[i] - 2.f);
            sp[i] = std::max(now - latestTime < 200 ? m.sampleDb[i] : silenceDb, sp[i] - 2.f);
        }
        held = std::max(m.heldTruePeakDb[0], m.heldTruePeakDb[1]);
        reduction = std::max(now - latestTime < 200 ? m.reductionDb : 0.f, reduction - .65f);
        const bool trueMode = processor.value(3) >= .5f;
        if (trueMode != displayedTrueMode) controls[1]->refreshUnit();
        displayedTrueMode = trueMode;
        const bool adaptive = trueMode && processor.value(6) >= .5f;
        controls[3]->setEnabled(adaptive);
        controls[4]->setEnabled(adaptive);
        controls[5]->setEnabled(adaptive);
        controls[6]->setEnabled(trueMode);
        controls[7]->setEnabled(trueMode);
        releaseMode.setEnabled(trueMode);
        releaseSync.setEnabled(trueMode);
    }
    void timerCallback() override
    {
        read();
        repaint(0, 79, getWidth(), 138);
        repaint(21, releaseMode.getY(), getWidth() - 42, 29);
        repaint(13, 474, getWidth() - 26, 76);
    }
    Beacon &processor;
    ComboBox mode, releaseMode, releaseSync;
    TextButton clear;
    TextButton measure{"Measure 3 s"}, heardInput{"Input"}, heardLimited{"Limited"}, heardOutput{"Output"};
    BeaconMatch matching;
    ToggleButton difference{"Difference"};
    TooltipWindow tooltips{this};
    std::unique_ptr<AudioProcessorValueTreeState::ComboBoxAttachment> modeLink, releaseLink, syncLink;
    std::array<std::unique_ptr<ValueControl>, 8> controls;
    std::array<float, 2> tp{silenceDb, silenceDb}, sp{silenceDb, silenceDb};
    float held = silenceDb, reduction = 0;
    double latestTime = 0;
    unsigned sequence = 0;
    bool displayedTrueMode = false, auditioned = false;
};
AudioProcessorEditor *Beacon::createEditor()
{
    return new BeaconEditor(*this);
}
} // namespace
std::unique_ptr<juce::AudioProcessor> makeBeacon()
{
    return std::make_unique<Beacon>();
}
bool readBeaconMeters(const juce::AudioProcessor &processor, BeaconMeters &dest) noexcept
{
    if (auto *p = dynamic_cast<const Beacon *>(&processor))
    {
        p->readings(dest);
        return true;
    }
    return false;
}
bool setBeaconDifference(juce::AudioProcessor &processor, bool enabled) noexcept
{
    if (auto *p = dynamic_cast<Beacon *>(&processor))
    {
        p->setDifference(enabled);
        return true;
    }
    return false;
}
bool captureBeaconMatch(juce::AudioProcessor &processor) noexcept
{
    if (auto* beacon = dynamic_cast<Beacon*>(&processor)) return beacon->captureMatch();
    return false;
}
bool setBeaconMonitor(juce::AudioProcessor &processor, BeaconMonitor mode) noexcept
{
    if (auto* beacon = dynamic_cast<Beacon*>(&processor)) return beacon->setMonitor(mode);
    return false;
}
bool readBeaconMatch(const juce::AudioProcessor &processor, BeaconMatch &state) noexcept
{
    if (auto* beacon = dynamic_cast<const Beacon*>(&processor))
    {
        beacon->readMatch(state);
        return true;
    }
    return false;
}
} // namespace studio::devices
