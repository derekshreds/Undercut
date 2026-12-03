#include "Processor.h"
#include <cmath>

namespace studio::devices
{
namespace
{
enum class Band
{
    low,
    bell,
    high
};

struct Coefficients
{
    double b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0;

    bool operator==(const Coefficients& other) const noexcept
    {
        return b0 == other.b0 && b1 == other.b1 && b2 == other.b2 && a1 == other.a1 && a2 == other.a2;
    }
};

// Biquad peaking and shelving sections, normalised to a0 = 1.
Coefficients design(Band band, double sampleRate, float frequency, float gainDb, float q = 1.0f)
{
    const auto angle =
        juce::MathConstants<double>::twoPi * std::min<double>(sampleRate * 0.475, frequency) / sampleRate;
    const auto cs = std::cos(angle), sn = std::sin(angle);
    const auto a = std::pow(10.0, gainDb / 40.0);
    double b0, b1, b2, a0, a1, a2;
    if (band == Band::bell)
    {
        const auto alpha = sn / (2.0 * q);
        b0 = 1.0 + alpha * a;
        b1 = -2.0 * cs;
        b2 = 1.0 - alpha * a;
        a0 = 1.0 + alpha / a;
        a1 = -2.0 * cs;
        a2 = 1.0 - alpha / a;
    }
    else
    {
        const auto sum = a + 1.0, diff = a - 1.0, beta = std::sqrt(2.0 * a) * sn;
        if (band == Band::low)
        {
            b0 = a * (sum - diff * cs + beta);
            b1 = 2.0 * a * (diff - sum * cs);
            b2 = a * (sum - diff * cs - beta);
            a0 = sum + diff * cs + beta;
            a1 = -2.0 * (diff + sum * cs);
            a2 = sum + diff * cs - beta;
        }
        else
        {
            b0 = a * (sum + diff * cs + beta);
            b1 = -2.0 * a * (diff + sum * cs);
            b2 = a * (sum + diff * cs - beta);
            a0 = sum - diff * cs + beta;
            a1 = 2.0 * (diff - sum * cs);
            a2 = sum - diff * cs - beta;
        }
    }
    return {b0 / a0, b1 / a0, b2 / a0, a1 / a0, a2 / a0};
}

struct Filter
{
    double z1 = 0, z2 = 0;
    double x1 = 0, x2 = 0, y1 = 0, y2 = 0;

    double process(double input, const Coefficients& c, bool coefficientsMoved)
    {
        if (coefficientsMoved)
        {
            // Transposed state already contains the previous coefficients. Rebuild it
            // from the last input and output samples before using the new filter.
            z1 = c.b1 * x1 + c.b2 * x2 - c.a1 * y1 - c.a2 * y2;
            z2 = c.b2 * x1 - c.a2 * y1;
        }
        const auto output = c.b0 * input + z1;
        z1 = c.b1 * input - c.a1 * output + z2;
        z2 = c.b2 * input - c.a2 * output;
        x2 = x1;
        x1 = input;
        y2 = y1;
        y1 = output;
        return output;
    }
};

struct KeyLowPass
{
    double z1 = 0., z2 = 0.;

    float process(float input, double a1, double a2, double a3) noexcept
    {
        // Trapezoidal state-variable low-pass. Its integrator states transfer
        // cleanly when the smoothed cutoff moves.
        const auto error = double(input) - z2;
        const auto band = a1 * z1 + a2 * error;
        const auto low = z2 + a2 * z1 + a3 * error;
        z1 = 2. * band - z1;
        z2 = 2. * low - z2;
        return float(low);
    }
};

class Effect final : public Processor
{
  public:
    explicit Effect(Kind k) : Processor(k) {}

    void prepareToPlay(double sampleRate, int) override
    {
        rate = std::max(1000.0, sampleRate);
        trim.reset(rate, .012);
        parallel.reset(rate, .012);
        if (kind == Kind::compressor)
        {
            detectorBlend.reset(rate, .035);
            stereoLink.reset(rate, .035);
            for (auto& weight : detectorField) weight.reset(rate, .035);
            keyLowPassBlend.reset(rate, .018);
            keyCutoff.reset(rate, .018);
            reductionCap.reset(rate, .012);
            reductionCapBlend.reset(rate, .012);
            rmsFeed = float(-std::expm1(-1. / (.020 * rate)));
        }
        reset();
    }
    void releaseResources() override
    {
        reset();
    }
    void reset() override
    {
        filters = {};
        envelope = 0.0f;
        channelEnvelope = {};
        power = {};
        fieldPower = {};
        startingDetector = true;
        eqReady = false;
        detectorLow = {};
        keyLowPass = {};
        gainReductionDb.store(0.f);
        if (kind == Kind::compressor)
        {
            trim.setCurrentAndTargetValue(juce::Decibels::decibelsToGain(value(4)));
            parallel.setCurrentAndTargetValue(value(5) * .01f);
        }
        outputPeak.store(0);
    }

    void processBlock(juce::AudioBuffer<float> &buffer, juce::MidiBuffer &) override
    {
        juce::ScopedNoDenormals noDenormals;
        if (buffer.getNumChannels() == 0)
            return;
        if (kind == Kind::eq)
            equalise(buffer);
        else
            compress(buffer);
        meter(buffer);
    }

  private:
    void equalise(juce::AudioBuffer<float> &buffer)
    {
        std::array<float, 7> values;
        for (size_t i = 0; i < values.size(); ++i)
            values[i] = value(i);
        if (!eqReady || values != lastEqValues)
        {
            targets = {design(Band::low, rate, values[1], values[0]),
                       design(Band::bell, rate, values[3], values[2], values[4]),
                       design(Band::high, rate, values[6], values[5])};
            if (eqReady)
            {
                transition = std::max(1, juce::roundToInt(rate * .012));
            }
            else
            {
                coefficients = targets;
                transition = 0;
            }
            eqReady = true;
            lastEqValues = values;
        }
        // Preserve host automation at the trim breakpoint; only the filter coefficients glide.
        const auto gain = juce::Decibels::decibelsToGain(value(7));
        const int channels = std::min(2, buffer.getNumChannels());
        for (int i = 0; i < buffer.getNumSamples(); ++i)
        {
            std::array<bool, 3> moved{};
            if (transition > 0)
            {
                const auto proportion = 1. / transition--;
                for (size_t j = 0; j < targets.size(); ++j)
                {
                    auto &v = coefficients[j];
                    const auto &to = targets[j];
                    moved[j] = !(v == to);
                    v.b0 += proportion * (to.b0 - v.b0);
                    v.b1 += proportion * (to.b1 - v.b1);
                    v.b2 += proportion * (to.b2 - v.b2);
                    v.a1 += proportion * (to.a1 - v.a1);
                    v.a2 += proportion * (to.a2 - v.a2);
                }
            }
            for (int c = 0; c < channels; ++c)
            {
                auto *data = buffer.getWritePointer(c);
                auto sample = static_cast<double>(data[i]);
                for (size_t j = 0; j < coefficients.size(); ++j)
                    sample = filters[(size_t)c][j].process(sample, coefficients[j], moved[j]);
                data[i] = static_cast<float>(sample) * gain;
            }
        }
    }

    float timeConstant(float ms) const
    {
        return static_cast<float>(std::exp(-1.0 / (rate * 0.001 * ms)));
    }

    static float compression(float envelope, float threshold, float slope, float knee) noexcept
    {
        const auto over = juce::Decibels::gainToDecibels(envelope, -120.0f) - threshold;
        if (over >= knee * 0.5f)
            return slope * over;
        if (over > -knee * 0.5f)
        {
            const auto inside = over + knee * 0.5f;
            return slope * inside * inside / (2.0f * knee);
        }
        return 0.f;
    }

    void compress(juce::AudioBuffer<float> &buffer)
    {
        const float threshold = value(0), slope = 1.0f - 1.0f / value(1);
        const float attack = timeConstant(value(2)), release = timeConstant(value(3));
        trim.setTargetValue(juce::Decibels::decibelsToGain(value(4)));
        parallel.setTargetValue(value(5) * .01f);
        const auto keyChannels = getChannelCountOfBus(true, 1);
        const int mainChannels = std::min(getMainBusNumOutputChannels(), buffer.getNumChannels());
        const int keyStart = getMainBusNumInputChannels();
        const bool external = keyChannels > 0 && buffer.getNumChannels() >= keyStart + keyChannels;
        const bool stereoKey = external ? keyChannels > 1 : mainChannels > 1;
        const float *keyL = buffer.getReadPointer(external ? keyStart : 0);
        const float *keyR = buffer.getReadPointer(external ? keyStart + keyChannels - 1 : mainChannels - 1);
        const float hp = value(6);
        const float feed = (float)(-std::expm1(-2. * juce::MathConstants<double>::pi * hp / rate));
        const float knee = value(7);
        const float useRms = value(8) >= .5f ? 1.f : 0.f;
        const float link = value(9) * .01f;
        const auto choice = value(11);
        const auto field = std::isfinite(choice) ? juce::jlimit(0, int(detectorField.size()), juce::roundToInt(choice)) : 0;
        const auto cutoff = value(10);
        const auto filterKey = std::isfinite(cutoff) && cutoff > 0.f;
        const auto maximum = value(pressMaxReductionIndex);
        const auto capEnabled = std::isfinite(maximum) && maximum > 0.f;
        if (buffer.getNumSamples() > 0)
        {
            if (filterKey)
            {
                const auto g = std::tan(juce::MathConstants<double>::pi * std::min(double(cutoff), rate * .475) / rate);
                if (startingDetector || (keyLowPassBlend.getCurrentValue() == 0.f && !keyLowPassBlend.isSmoothing()))
                    keyCutoff.setCurrentAndTargetValue(g);
                else
                    keyCutoff.setTargetValue(g);
            }
            if (startingDetector)
            {
                detectorBlend.setCurrentAndTargetValue(useRms);
                stereoLink.setCurrentAndTargetValue(link);
                keyLowPassBlend.setCurrentAndTargetValue(filterKey ? 1.f : 0.f);
                reductionCapBlend.setCurrentAndTargetValue(capEnabled ? 1.f : 0.f);
                if (capEnabled) reductionCap.setCurrentAndTargetValue(maximum);
            }
            else
            {
                detectorBlend.setTargetValue(useRms);
                stereoLink.setTargetValue(link);
                keyLowPassBlend.setTargetValue(filterKey ? 1.f : 0.f);
                if (capEnabled)
                {
                    if (reductionCapBlend.getCurrentValue() == 0.f && !reductionCapBlend.isSmoothing())
                        reductionCap.setCurrentAndTargetValue(maximum);
                    else
                        reductionCap.setTargetValue(maximum);
                }
                reductionCapBlend.setTargetValue(capEnabled ? 1.f : 0.f);
            }
            for (size_t mode = 0; mode < detectorField.size(); ++mode)
            {
                const auto weight = int(mode + 1) == field ? 1.f : 0.f;
                if (startingDetector) detectorField[mode].setCurrentAndTargetValue(weight);
                else detectorField[mode].setTargetValue(weight);
            }
            startingDetector = false;
        }
        const bool followRms = useRms > 0.f || detectorBlend.getCurrentValue() > 0.f;
        const bool followField = field != 0 ||
            std::any_of(detectorField.begin(), detectorField.end(), [](const auto& weight) {
                return weight.getCurrentValue() > 0.f || weight.isSmoothing();
            });
        const bool conditionKey = filterKey || keyLowPassBlend.getCurrentValue() > 0.f;
        const bool capReduction = capEnabled || reductionCapBlend.getCurrentValue() > 0.f;
        auto *l = buffer.getWritePointer(0);
        auto *r = mainChannels > 1 ? buffer.getWritePointer(1) : nullptr;
        float maxReduction = 0;
        for (int i = 0; i < buffer.getNumSamples(); ++i)
        {
            float a = keyL[i], b = keyR[i];
            if (hp > 0)
            {
                detectorLow[0] += feed * (a - detectorLow[0]);
                detectorLow[1] += feed * (b - detectorLow[1]);
                a -= detectorLow[0];
                b -= detectorLow[1];
            }
            else
                detectorLow = {};
            if (conditionKey)
            {
                const auto blend = keyLowPassBlend.getNextValue();
                const auto g = keyCutoff.getNextValue();
                if (blend > 0.f)
                {
                    constexpr double damping = 1.414213562373095; // Butterworth
                    const double a1 = 1. / (1. + g * (g + damping));
                    const double a2 = g * a1, a3 = g * a2;
                    a = std::isfinite(a) ? a : 0.f;
                    b = std::isfinite(b) ? b : 0.f;
                    const auto lowL = keyLowPass[0].process(a, a1, a2, a3);
                    const auto lowR = keyLowPass[1].process(b, a1, a2, a3);
                    a = blend == 1.f ? lowL : a + blend * (lowL - a);
                    b = blend == 1.f ? lowR : b + blend * (lowR - b);
                }
            }
            auto levelL = std::abs(a), levelR = std::abs(b);
            const auto peak = std::max(levelL, levelR);
            // Keep each RMS detector warm across edits. Measuring the stereo
            // difference directly keeps hot, nearly mono keys accurate.
            const auto bound = [](float x) {
                return std::isfinite(x) ? juce::jlimit(-64.f, 64.f, x) : 0.f;
            };
            const auto boundedLeft = bound(a), boundedRight = bound(b);
            const auto leftPower = boundedLeft * boundedLeft, rightPower = boundedRight * boundedRight;
            power[0] += rmsFeed * (leftPower - power[0]);
            power[1] += rmsFeed * (rightPower - power[1]);
            float middle = 0.f, sides = 0.f;
            if (stereoKey)
            {
                middle = .5f * a + .5f * b;
                sides = .5f * a - .5f * b;
                const auto midSample = bound(middle), sideSample = bound(sides);
                fieldPower[0] += rmsFeed * (midSample * midSample - fieldPower[0]);
                fieldPower[1] += rmsFeed * (sideSample * sideSample - fieldPower[1]);
            }
            auto level = peak;
            float rmsBlend = 0.f;
            if (followRms)
            {
                const auto amount = detectorBlend.getNextValue();
                rmsBlend = amount;
                if (amount > 0.f)
                {
                    const auto rmsL = std::sqrt(power[0]), rmsR = std::sqrt(power[1]);
                    const auto rms = std::max(rmsL, rmsR);
                    level = amount == 1.f ? rms : peak + amount * (rms - peak);
                    if (r != nullptr)
                    {
                        levelL = amount == 1.f ? rmsL : levelL + amount * (rmsL - levelL);
                        levelR = amount == 1.f ? rmsR : levelR + amount * (rmsR - levelR);
                    }
                }
            }
            if (followField)
            {
                const auto strongest = level;
                const auto selectMode = [rmsBlend](float fast, float smoothedPower) {
                    if (rmsBlend == 0.f) return fast;
                    const auto rms = std::sqrt(std::max(0.f, smoothedPower));
                    return rmsBlend == 1.f ? rms : fast + rmsBlend * (rms - fast);
                };
                const auto powerMix = detectorField[0].getNextValue();
                const auto midMix = detectorField[1].getNextValue();
                const auto sideMix = detectorField[2].getNextValue();
                if (!stereoKey)
                    level = sideMix == 1.f ? 0.f : level * (1.f - sideMix);
                else
                {
                    const auto averagePower = .5f * (power[0] + power[1]);
                    if (powerMix > 0.f)
                        level += powerMix * (selectMode(std::sqrt(.5f * (leftPower + rightPower)), averagePower) - strongest);
                    if (midMix > 0.f)
                        level += midMix * (selectMode(std::abs(middle), fieldPower[0]) - strongest);
                    if (sideMix > 0.f)
                        level += sideMix * (selectMode(std::abs(sides), fieldPower[1]) - strongest);
                    level = std::max(0.f, level);
                }
            }
            const auto coeff = level > envelope ? attack : release;
            envelope = level + coeff * (envelope - level);
            const auto linkedReduction = compression(envelope, threshold, slope, knee);
            const float makeup = trim.getNextValue(), wet = parallel.getNextValue();
            const auto amount = stereoLink.getNextValue();
            const auto capBlend = capReduction ? reductionCapBlend.getNextValue() : 0.f;
            const auto cap = capReduction ? reductionCap.getNextValue() : 0.f;
            const auto limitReduction = [capBlend, cap](float reduction) {
                if (capBlend <= 0.f || reduction <= cap) return reduction;
                return capBlend >= 1.f ? cap : reduction + capBlend * (cap - reduction);
            };
            auto gain = [&](float reduction)
            {
                return (1.0f - wet) + wet * makeup * juce::Decibels::decibelsToGain(-reduction);
            };
            if (r != nullptr)
            {
                // Keep both ears' envelopes current even when running fully linked.
                const auto follow = [&](size_t channel, float level)
                {
                    auto &current = channelEnvelope[channel];
                    const auto speed = level > current ? attack : release;
                    current = level + speed * (current - level);
                };
                follow(0, levelL);
                follow(1, levelR);
                if (amount < 1.f)
                {
                    const auto reductionFor = [&](size_t channel)
                    {
                        const auto independent = compression(channelEnvelope[channel], threshold, slope, knee);
                        return limitReduction(independent + amount * (linkedReduction - independent));
                    };
                    const auto left = reductionFor(0), right = reductionFor(1);
                    maxReduction = std::max({maxReduction, left, right});
                    l[i] *= gain(left);
                    r[i] *= gain(right);
                    continue;
                }
            }
            const auto sharedReduction = limitReduction(linkedReduction);
            maxReduction = std::max(maxReduction, sharedReduction);
            const auto sharedGain = gain(sharedReduction);
            l[i] *= sharedGain;
            if (r != nullptr)
                r[i] *= sharedGain;
        }
        if (conditionKey && !filterKey && keyLowPassBlend.getCurrentValue() == 0.f)
            keyLowPass = {};
        gainReductionDb.store(maxReduction, std::memory_order_relaxed);
    }

    juce::LinearSmoothedValue<float> trim, parallel;
    juce::LinearSmoothedValue<float> detectorBlend;
    juce::LinearSmoothedValue<float> stereoLink;
    juce::LinearSmoothedValue<float> reductionCap, reductionCapBlend;
    std::array<juce::LinearSmoothedValue<float>, 3> detectorField;
    juce::LinearSmoothedValue<float> keyLowPassBlend;
    juce::LinearSmoothedValue<double> keyCutoff;
    std::array<KeyLowPass, 2> keyLowPass{};
    std::array<float, 2> detectorLow{}, power{}, fieldPower{};
    std::array<float, 2> channelEnvelope{};
    std::array<float, 7> lastEqValues{};
    std::array<Coefficients, 3> targets{}, coefficients{};
    bool eqReady = false, startingDetector = true;
    int transition = 0;
    std::array<std::array<Filter, 3>, 2> filters{};
    double rate = 48000;
    float envelope = 0.0f, rmsFeed = 0.f;
};
} // namespace

std::unique_ptr<juce::AudioProcessor> makeToneEffect(Kind kind)
{
    jassert(kind == Kind::eq || kind == Kind::compressor);
    return std::make_unique<Effect>(kind);
}
} // namespace studio::devices
