#include "AlloySaturator.h"
#include "../Source/UI/BrandFonts.h"
#include <juce_dsp/juce_dsp.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <utility>

namespace studio::devices
{
namespace
{
using namespace juce;
enum Knob { drive, bias, tone, mix, match, trim, bassProtect, bassCutoff, voicing, colorPlacement, driveFocus,
            envelopeDepth, envelopeAttack, envelopeRelease, envelopeSense, quality, envelopeSource, driveLowCut,
            colorHighCut, count };
enum class Voicing { original, rounded, valve };
enum class Placement { stereo, mid, side };
enum class DetectorSource { stereoPeak, mid, side };
constexpr const char* voicingNames[]{"Original", "Rounded", "Valve"};
constexpr const char* placementNames[]{"Stereo", "Mid", "Side"};
constexpr const char* detectorNames[]{"Stereo peak", "Mid", "Side"};
StringArray qualityChoices()
{
    return {String::fromUTF8(u8"4×"), String::fromUTF8(u8"16×")};
}
struct Setting
{
    const char* id;
    const char* name;
    const char* unit;
    float low, high, initial;
};
constexpr std::array<Setting, count> settings{{
    {"drive", "Input drive", "dB", -12.f, 24.f, 3.f},
    {"bias", "Asymmetry", "%", -100.f, 100.f, 4.f},
    {"tone", "High tone", "dB", -15.f, 3.f, -1.2f},
    {"mix", "Mix", "%", 0.f, 100.f, 38.f},
    {"match", "Drive match", "", 0.f, 1.f, 1.f},
    {"trim", "Output", "dB", -18.f, 12.f, 0.f},
    {"bassProtect", "Bass protect", "", 0.f, 1.f, 0.f},
    {"bassCutoff", "Protect cutoff", "Hz", 40.f, 500.f, 155.f},
    {"voicing", "Voicing", "", 0.f, 2.f, 0.f},
    {"colorPlacement", "Color placement", "", 0.f, 2.f, 0.f},
    {"driveFocus", "Drive focus", "dB", -12.f, 12.f, 0.f},
    {"driveEnvelopeDepth", "Drive envelope depth", "dB", -12.f, 12.f, 0.f},
    {"driveEnvelopeAttack", "Drive envelope attack", "ms", .5f, 80.f, 8.f},
    {"driveEnvelopeRelease", "Drive envelope release", "ms", 25.f, 360.f, 105.f},
    {"driveEnvelopeSense", "Drive envelope sense", "dBFS", -48.f, -6.f, -22.f},
    {"oversampling", "Oversampling", "", 0.f, 1.f, 0.f},
    {"driveEnvelopeSource", "Drive envelope source", "", 0.f, 2.f, 0.f},
    {"driveLowCutHz", "Drive low cut", "Hz", 0.f, 500.f, 0.f},
    {"colorHighCutHz", "Color high cut", "Hz", 0.f, 18000.f, 0.f}
}};
struct Program { const char* name; std::array<float, count> values; };
constexpr std::array<Program, 5> bank{{
    {"Studio Polish", {3.f, 4.f, -1.2f, 38.f, 1.f, 0.f, 0.f, 155.f}},
    {"Drum Weight", {10.f, -18.f, -2.4f, 64.f, 1.f, .7f, 0.f, 155.f}},
    {"Bass Density", {7.f, 18.f, -4.f, 72.f, 1.f, 0.f, 0.f, 155.f}},
    {"Bus Film", {2.4f, 5.f, -.8f, 28.f, 1.f, 0.f, 0.f, 155.f}},
    {"Parallel Heat", {17.f, -12.f, -3.4f, 35.f, 1.f, 0.f, 0.f, 155.f}}
}};

AudioProcessorValueTreeState::ParameterLayout layout()
{
    AudioProcessorValueTreeState::ParameterLayout result;
    for (size_t i = 0; i < settings.size(); ++i)
    {
        const auto& setting = settings[i];
        const ParameterID id{setting.id, i < bassProtect ? 1 : i < voicing ? 2 : i < colorPlacement ? 3 :
                                        i < driveFocus ? 4 : i < envelopeDepth ? 5 : i < quality ? 6 :
                                        i < envelopeSource ? 7 : i < driveLowCut ? 8 : i < colorHighCut ? 9 : 10};
        if (i == voicing)
            result.add(std::make_unique<AudioParameterChoice>(id, setting.name, StringArray(voicingNames, 3), 0));
        else if (i == colorPlacement)
            result.add(std::make_unique<AudioParameterChoice>(id, setting.name, StringArray(placementNames, 3), 0));
        else if (i == quality)
            result.add(std::make_unique<AudioParameterChoice>(id, setting.name, qualityChoices(), 0,
                AudioParameterChoiceAttributes{}.withAutomatable(false)));
        else if (i == envelopeSource)
            result.add(std::make_unique<AudioParameterChoice>(id, setting.name, StringArray(detectorNames, 3), 0));
        else if (i == driveLowCut || i == colorHighCut)
        {
            NormalisableRange<float> range{setting.low, setting.high, 1.f};
            range.setSkewForCentre(i == driveLowCut ? 120.f : 3200.f);
            const auto attributes = AudioParameterFloatAttributes{}.withLabel(setting.unit)
                .withStringFromValueFunction([](float value, int) { return value <= 0.f ? String("Off") : String(roundToInt(value)); })
                .withValueFromStringFunction([](const String& text) { return text.getFloatValue(); });
            result.add(std::make_unique<AudioParameterFloat>(id, setting.name, range, setting.initial, attributes));
        }
        else if (i == match || i == bassProtect)
            result.add(std::make_unique<AudioParameterBool>(id, setting.name, setting.initial != 0.f));
        else
        {
            NormalisableRange<float> range{setting.low, setting.high, i == bassCutoff ? 1.f : .1f};
            if (i == bassCutoff || i == envelopeAttack || i == envelopeRelease)
                range.setSkewForCentre(setting.initial);
            result.add(std::make_unique<AudioParameterFloat>(id, setting.name,
                range, setting.initial,
                AudioParameterFloatAttributes().withLabel(setting.unit)));
        }
    }
    return result;
}

struct Curve
{
    explicit Curve(float percent)
    {
        centre = .0065f * percent;
        zero = std::tanh(centre);
        slopeCorrection = 1.f / (1.f - zero * zero);
    }
    float at(float input) const noexcept
    {
        return (std::tanh(input + centre) - zero) * slopeCorrection;
    }
    float centre, zero, slopeCorrection;
};

struct RoundedShape
{
    static constexpr float knee = 1.25f;
    static float at(float x) noexcept { return std::atan(knee * x) / knee; }
    static float slopeGain(float x) noexcept { return 1.f + (knee * x) * (knee * x); }
};

struct ValveShape
{
    static float shoulder(float x) noexcept { return x < 0.f ? .72f : 1.8f; }
    static float at(float x) noexcept
    {
        const double input = x;
        return float(input / std::sqrt(1. + shoulder(x) * input * input));
    }
    static float slopeGain(float x) noexcept
    {
        const auto square = 1.f + shoulder(x) * x * x;
        return square * std::sqrt(square);
    }
};

template<class Shape>
struct VoicedCurve
{
    void setBias(float biasAmount) noexcept
    {
        centre = .0065f * biasAmount;
        zero = Shape::at(centre);
        slopeCorrection = Shape::slopeGain(centre);
    }

    float at(float input) const noexcept { return (Shape::at(input + centre) - zero) * slopeCorrection; }

    float centre = 0.f, zero = 0.f, slopeCorrection = 1.f;
};

struct CutFilter
{
    static constexpr double damping = MathConstants<double>::sqrt2;
    double first = 0., second = 0.;
    template <bool highPass = true>
    double process(double input, double a1, double a2, double a3) noexcept
    {
        const auto difference = input-second;
        const auto band = a1*first+a2*difference;
        const auto low = second+a2*first+a3*difference;
        first = 2.*band-first;
        second = 2.*low-second;
        if constexpr (highPass) return input-damping*band-low;
        return low;
    }
};

struct FocusShelves
{
    double inputLow = 0., outputLow = 0.;

    float emphasize(float sample, double step, double upper) noexcept
    {
        const auto focused = sample + upper * (sample - inputLow);
        inputLow += step * (sample - inputLow);
        return float(focused);
    }

    float restore(float sample, double step, double upper, double inverse) noexcept
    {
        // Solve the same shelf equation for its input using the reconstructed history.
        const auto restored = (sample + upper * outputLow) * inverse;
        outputLow += step * (restored - outputLow);
        return float(restored);
    }
};

struct SaturationControls
{
    float driveGain, asymmetry, compensated, focus, depth, attack, release, sense, lowCut;
    Voicing voicing;
    DetectorSource source;
};

class SaturationPath
{
  public:
    explicit SaturationPath(bool mastering)
        : oversampling(2, 2, dsp::Oversampling<float>::filterHalfBandFIREquiripple, true, true)
    {
        if (mastering)
        {
            using Oversampling = dsp::Oversampling<float>;
            constexpr auto fir = Oversampling::filterHalfBandFIREquiripple;
            oversampling.clearOversamplingStages();
            // Preserve the audible-band stage. The additional stages have wider
            // transitions above the audible band and total exactly 61 FIR samples.
            oversampling.addOversamplingStage(fir, .05f, -90.f, .06f, -75.f);
            for (float width : {.20f, .23f, .30f})
                oversampling.addOversamplingStage(fir, width, -93.f, width, -89.f);
        }
    }

    int prepare(double rate, int maximum)
    {
        oversampling.initProcessing(size_t(maximum));
        highRate = rate * double(oversampling.getOversamplingFactor());
        driveLevel.reset(highRate, .014);
        biasAmount.reset(highRate, .018);
        matchAmount.reset(highRate, .018);
        roundedAmount.reset(highRate, .020);
        valveAmount.reset(highRate, .020);
        focusGain.reset(highRate, .024);
        inputFilterMix.reset(highRate, .028);
        inputFilterPole.reset(highRate, .030);
        for (auto* control : {&followDepth, &followAttack, &followRelease, &followSense, &detectorMid, &detectorSide})
            control->reset(highRate, .020);
        focusStep = 1. - std::exp(-MathConstants<double>::twoPi * std::min(2700., rate * .35) / highRate);
        stop();
        return roundToInt(oversampling.getLatencyInSamples());
    }

    void stop() noexcept { running = false; }

    bool configure(const SaturationControls& settings, float initialEnvelope)
    {
        if (!running)
        {
            oversampling.reset();
            focusShelves = {};
            focusRunning = false;
            envelope = initialEnvelope;
        }
        const auto target = [this](SmoothedValue<float>& value, float to) {
            if (running) value.setTargetValue(to);
            else value.setCurrentAndTargetValue(to);
        };
        target(driveLevel, settings.driveGain);
        target(followDepth, settings.depth);
        following = followDepth.getCurrentValue() != 0.f || followDepth.isSmoothing();
        const auto configureFollower = [&](SmoothedValue<float>& value, float to) {
            if (following) target(value, to);
            else value.setCurrentAndTargetValue(to);
        };
        const auto followStep = [this](float milliseconds) {
            return float(-std::expm1(-2.302585092994046 / (.001 * milliseconds * highRate)));
        };
        configureFollower(followAttack, followStep(settings.attack));
        configureFollower(followRelease, followStep(settings.release));
        configureFollower(followSense, settings.sense);
        configureFollower(detectorMid, settings.source == DetectorSource::mid ? 1.f : 0.f);
        configureFollower(detectorSide, settings.source == DetectorSource::side ? 1.f : 0.f);
        splitDetector = detectorMid.getCurrentValue() != 0.f || detectorMid.isSmoothing() ||
                        detectorSide.getCurrentValue() != 0.f || detectorSide.isSmoothing();
        if (!following) envelope = 0.f;
        target(matchAmount, settings.compensated);
        target(biasAmount, settings.asymmetry);
        target(roundedAmount, settings.voicing == Voicing::rounded ? 1.f : 0.f);
        target(valveAmount, settings.voicing == Voicing::valve ? 1.f : 0.f);
        target(focusGain, settings.focus);
        const bool cut = settings.lowCut > 0.f;
        // The fade can finish inside the preceding callback.
        const bool filtered = running && inputFilterMix.getCurrentValue() > 0.f;
        if (!running) inputFilterMix.setCurrentAndTargetValue(float(cut));
        else inputFilterMix.setTargetValue(float(cut));
        if (cut)
        {
            const auto pole = std::tan(MathConstants<double>::pi * std::min(double(settings.lowCut) / highRate, .45));
            if (filtered) inputFilterPole.setTargetValue(pole);
            else
            {
                inputFilters = {};
                inputFilterPole.setCurrentAndTargetValue(pole);
            }
        }
        inputFiltering = cut || filtered;
        needsRounded = roundedAmount.getCurrentValue() > 0.f || roundedAmount.isSmoothing();
        needsValve = valveAmount.getCurrentValue() > 0.f || valveAmount.isSmoothing();
        needsFocus = focusGain.getCurrentValue() != 1.f || focusGain.isSmoothing();
        levelRatio = 1.f;
        return !std::exchange(running, true);
    }

    void process(dsp::AudioBlock<float>& block, int channels)
    {
        auto high = oversampling.processSamplesUp(block);
        Curve curve(biasAmount.getCurrentValue());
        VoicedCurve<RoundedShape> rounded;
        VoicedCurve<ValveShape> valve;
        if (needsRounded) rounded.setBias(biasAmount.getCurrentValue());
        if (needsValve) valve.setBias(biasAmount.getCurrentValue());
        for (size_t frame = 0; frame < high.getNumSamples(); ++frame)
        {
            const auto left = high.getSample(0, int(frame));
            const auto right = channels == 2 ? high.getSample(1, int(frame)) : 0.f;
            std::array<float, 2> band{left, right};
            if (inputFiltering)
            {
                const auto amount = inputFilterMix.getNextValue();
                const auto pole = inputFilterPole.getNextValue();
                const auto a1 = 1. / (1. + pole * (CutFilter::damping + pole));
                const auto a2 = a1 * pole, a3 = a2 * pole;
                for (int channel = 0; channel < channels; ++channel)
                {
                    const auto i = size_t(channel);
                    const auto dry = std::isfinite(band[i]) ? band[i] : 0.f;
                    const auto upper = float(inputFilters[i].process(dry, a1, a2, a3));
                    band[i] = amount == 1.f ? upper : amount == 0.f ? dry : dry + amount * (upper - dry);
                }
            }
            const auto baseDrive = driveLevel.getNextValue();
            auto pre = baseDrive;
            if (following)
            {
                float peak = 0.f;
                if (splitDetector)
                {
                    const auto keepMid = detectorMid.getNextValue(), keepSide = detectorSide.getNextValue();
                    const auto leftSample = band[0];
                    const auto left = std::isfinite(leftSample) ? leftSample : 0.f;
                    if (channels == 1)
                        peak = (1.f - keepSide) * std::abs(left);
                    else
                    {
                        const auto rightSample = band[1];
                        const auto right = std::isfinite(rightSample) ? rightSample : 0.f;
                        const auto halfLeft = .5f * left, halfRight = .5f * right;
                        const auto keepPeak = std::max(0.f, 1.f - (keepMid + keepSide));
                        peak = keepPeak * std::max(std::abs(left), std::abs(right)) +
                               keepMid * std::abs(halfLeft + halfRight) +
                               keepSide * std::abs(halfLeft - halfRight);
                    }
                }
                else
                {
                    for (int channel = 0; channel < channels; ++channel)
                    {
                        const float sample = band[size_t(channel)];
                        if (std::isfinite(sample)) peak = std::max(peak, std::abs(sample));
                    }
                }
                const auto attack = followAttack.getNextValue(), release = followRelease.getNextValue();
                envelope += (peak > envelope ? attack : release) * (peak - envelope);
                const auto bend = followDepth.getNextValue() * (envelope / (envelope + followSense.getNextValue()));
                if (bend != 0.f)
                    pre = jlimit(minimumDrive, maximumDrive, baseDrive * Decibels::decibelsToGain(bend));
                levelRatio = pre / baseDrive;
            }
            const auto linked = matchAmount.getNextValue();
            // Derive compensation from the actual ramped drive. Parallel gain ramps
            // would momentarily defeat level matching during a large automation move.
            const auto compensation = linked == 0.f ? 1.f : 1.f + linked * (1.f / pre - 1.f);
            if (biasAmount.isSmoothing())
            {
                const auto nextBias = biasAmount.getNextValue();
                curve = Curve(nextBias);
                if (needsRounded) rounded.setBias(nextBias);
                if (needsValve) valve.setBias(nextBias);
            }
            const auto roundedMix = needsRounded ? roundedAmount.getNextValue() : 0.f;
            const auto valveMix = needsValve ? valveAmount.getNextValue() : 0.f;
            const auto originalMix = std::max(0.f, 1.f - roundedMix - valveMix);
            const auto focusLevel = needsFocus ? focusGain.getNextValue() : 1.f;
            const bool focused = needsFocus && (focusLevel != 1.f || focusGain.isSmoothing());
            if (focused && !focusRunning) focusShelves = {};
            focusRunning = focused;
            const auto upper = focused ? (double(focusLevel) - 1.) * (1. - focusStep) : 0.;
            const auto inverse = focused ? 1. / (1. + upper) : 1.;
            for (int channel = 0; channel < channels; ++channel)
            {
                auto* data = high.getChannelPointer(size_t(channel));
                auto& shelves = focusShelves[size_t(channel)];
                const auto source = band[size_t(channel)];
                const auto input = focused ? shelves.emphasize(source, focusStep, upper) : source;
                const auto driven = input * pre;
                auto shaped = originalMix > 0.f ? originalMix * curve.at(driven) : 0.f;
                if (roundedMix > 0.f) shaped += roundedMix * rounded.at(driven);
                if (valveMix > 0.f) shaped += valveMix * valve.at(driven);
                const auto compensated = shaped * compensation;
                auto coloured = focused ? shelves.restore(compensated, focusStep, upper, inverse) : compensated;
                // Recombine the complementary signal before decimation. Only the selected band
                // enters the nonlinear path, while the aligned full-band signal stays intact.
                if (inputFiltering && std::isfinite(data[frame])) coloured += data[frame] - source;
                data[frame] = coloured;
            }
        }
        oversampling.processSamplesDown(block);
    }

    float ratio() const noexcept { return levelRatio; }
    float follower() const noexcept { return envelope; }

  private:
    dsp::Oversampling<float> oversampling;
    SmoothedValue<float> driveLevel, biasAmount, matchAmount, roundedAmount, valveAmount, focusGain;
    SmoothedValue<float> followDepth, followAttack, followRelease, followSense, detectorMid, detectorSide;
    SmoothedValue<float> inputFilterMix;
    SmoothedValue<double> inputFilterPole;
    std::array<CutFilter, 2> inputFilters{};
    std::array<FocusShelves, 2> focusShelves{};
    static constexpr float minimumDrive = .25118864f, maximumDrive = 15.848932f;
    double highRate = 192000., focusStep = 0.;
    float envelope = 0.f, levelRatio = 1.f;
    bool running = false, focusRunning = false, inputFiltering = false;
    bool following = false, splitDetector = false, needsRounded = false, needsValve = false, needsFocus = false;
};

class Alloy final : public AudioProcessor
{
  public:
    Alloy() : AudioProcessor(BusesProperties().withInput("In", AudioChannelSet::stereo(), true)
        .withOutput("Out", AudioChannelSet::stereo(), true)), state(*this, nullptr, "AlloySaturator", layout())
    {
        for (size_t i = 0; i < raw.size(); ++i)
            raw[i] = state.getRawParameterValue(settings[i].id);
    }
    const String getName() const override { return "Alloy Saturator"; }
    bool acceptsMidi() const override { return false; }
    bool producesMidi() const override { return false; }
    bool isMidiEffect() const override { return false; }
    double getTailLengthSeconds() const override { return .24; }
    bool hasEditor() const override { return true; }
    AudioProcessorEditor* createEditor() override;
    bool isBusesLayoutSupported(const BusesLayout& b) const override
    {
        const auto output = b.getMainOutputChannelSet();
        return (output == AudioChannelSet::mono() || output == AudioChannelSet::stereo()) &&
            output == b.getMainInputChannelSet();
    }
    int getNumPrograms() override { return int(bank.size()); }
    int getCurrentProgram() override { return program.load(std::memory_order_relaxed); }
    const String getProgramName(int index) override
    {
        return isPositiveAndBelow(index, int(bank.size())) ? bank[size_t(index)].name : "";
    }
    void setCurrentProgram(int index) override
    {
        if (!isPositiveAndBelow(index, int(bank.size()))) return;
        program.store(index, std::memory_order_relaxed);
        for (size_t i = 0; i < settings.size(); ++i)
            if (auto* parameter = state.getParameter(settings[i].id))
                parameter->setValueNotifyingHost(parameter->convertTo0to1(
                    i >= envelopeDepth ? settings[i].initial : bank[size_t(index)].values[i]));
    }
    void changeProgramName(int, const String&) override {}

    void getStateInformation(MemoryBlock& dest) override
    {
        auto tree = state.copyState();
        tree.setProperty("factoryProgram", getCurrentProgram(), nullptr);
        if (auto xml = tree.createXml()) copyXmlToBinary(*xml, dest);
    }
    void setStateInformation(const void* bytes, int countBytes) override
    {
        const auto xml = getXmlFromBinary(bytes, countBytes);
        if (!xml || !xml->hasTagName("AlloySaturator")) return;
        auto tree = ValueTree::fromXml(*xml);
        for (auto control : {bassProtect, bassCutoff, voicing, colorPlacement, driveFocus,
                             envelopeDepth, envelopeAttack, envelopeRelease, envelopeSense, quality, envelopeSource,
                             driveLowCut, colorHighCut})
            if (!tree.getChildWithProperty("id",settings[control].id).isValid())
            {
                ValueTree field("PARAM");
                field.setProperty("id",settings[control].id,nullptr);
                field.setProperty("value",settings[control].initial,nullptr);
                tree.appendChild(field,nullptr);
            }
        program.store(jlimit(0, int(bank.size()) - 1, int(tree.getProperty("factoryProgram", 0))),
                      std::memory_order_relaxed);
        state.replaceState(tree);
    }

    void prepareToPlay(double sampleRate, int maximum) override
    {
        rate = jmax(1000., sampleRate);
        maximumBlock = jmax(1, maximum);
        latency = standardPath.prepare(rate, maximumBlock);
        const auto masteringLatency = masteringPath.prepare(rate, maximumBlock);
        jassert(masteringLatency == latency);
        masteringAvailable = masteringLatency == latency;
        setLatencySamples(latency);
        dryRing.setSize(2, jmax(1, latency));
        dryBlock.setSize(2, maximumBlock);
        qualityBlock.setSize(2, maximumBlock);
        qualityMix.reset(rate, .018);
        wetBalance.reset(rate, .012);
        midAmount.reset(rate, .020);
        sideAmount.reset(rate, .020);
        toneGain.reset(rate, .018);
        outputGain.reset(rate, .014);
        protection.reset(rate, .028);
        protectPole.reset(rate, .030);
        colorCutMix.reset(rate, .028);
        colorCutPole.reset(rate, .030);
        dcStep = float(1. - std::exp(-MathConstants<double>::twoPi * 6. / rate));
        toneStep = float(1. - std::exp(-MathConstants<double>::twoPi * std::min(3200., rate*.35) / rate));
        reset();
    }
    void releaseResources() override { reset(); }
    void reset() override
    {
        standardPath.stop();
        masteringPath.stop();
        qualityWarmup = 0;
        dryRing.clear();
        dcMemory.fill(0.f);
        toneMemory.fill(0.f);
        protectiveFilters = {};
        protection.setCurrentAndTargetValue(0.f);
        colorFilters = {};
        colorCutMix.setCurrentAndTargetValue(0.f);
        ringPosition = 0;
        started = false;
        envelopeDrive.store(0.f, std::memory_order_relaxed);
        inputPeak.store(0.f, std::memory_order_relaxed);
        outputPeak.store(0.f, std::memory_order_relaxed);
    }
    void processBlock(AudioBuffer<float>& audio, MidiBuffer&) override { render(audio, false); }
    void processBlockBypassed(AudioBuffer<float>& audio, MidiBuffer&) override { render(audio, true); }

    float setting(size_t index) const { return raw[index]->load(std::memory_order_relaxed); }
    Voicing selectedVoicing() const noexcept
    {
        return static_cast<Voicing>(jlimit(0, int(Voicing::valve), roundToInt(setting(voicing))));
    }
    AudioProcessorValueTreeState state;
    std::atomic<float> inputPeak{0.f}, outputPeak{0.f};
    std::atomic<float> envelopeDrive{0.f};

  private:
    void target(SmoothedValue<float>& value, float to)
    {
        if (started)
            value.setTargetValue(to);
        else
            value.setCurrentAndTargetValue(to);
    }
    float followingSetting(Knob knob) const
    {
        const auto& limit = settings[knob];
        const auto requested = setting(knob);
        return std::isfinite(requested) ? jlimit(limit.low, limit.high, requested) : limit.initial;
    }
    void render(AudioBuffer<float>& audio, bool bypass)
    {
        ScopedNoDenormals noDenormals;
        const int channels = jmin(2, audio.getNumChannels());
        const int frames = audio.getNumSamples();
        if (channels == 0 || frames == 0 || maximumBlock == 0)
            return;

        const auto requestedDepth = followingSetting(envelopeDepth);
        const auto focus = setting(driveFocus);
        const SaturationControls saturation{
            Decibels::decibelsToGain(setting(drive)), setting(bias), setting(match) >= .5f ? 1.f : 0.f,
            std::isfinite(focus) && std::abs(focus) >= .05f ? Decibels::decibelsToGain(focus) : 1.f,
            std::abs(requestedDepth) >= .05f ? requestedDepth : 0.f,
            followingSetting(envelopeAttack), followingSetting(envelopeRelease),
            Decibels::decibelsToGain(followingSetting(envelopeSense)), followingSetting(driveLowCut), selectedVoicing(),
            static_cast<DetectorSource>(roundToInt(followingSetting(envelopeSource)))};
        const bool wantsMastering = masteringAvailable && setting(quality) >= .5f;
        const auto requestedQuality = wantsMastering ? 1.f : 0.f;
        if (!started) qualityMix.setCurrentAndTargetValue(requestedQuality);
        const bool runStandard = !wantsMastering || qualityMix.getCurrentValue() < 1.f || qualityMix.isSmoothing();
        const bool runMastering = wantsMastering || qualityMix.getCurrentValue() > 0.f || qualityMix.isSmoothing();
        const bool both = runStandard && runMastering;
        if (runStandard)
        {
            if (standardPath.configure(saturation, both ? masteringPath.follower() : 0.f) && both)
                qualityWarmup = 2 * latency;
        }
        else
            standardPath.stop();
        if (runMastering)
        {
            if (masteringPath.configure(saturation, both ? standardPath.follower() : 0.f) && both)
                qualityWarmup = 2 * latency;
        }
        else
            masteringPath.stop();
        if (!both) qualityWarmup = 0;
        if (qualityWarmup == 0) qualityMix.setTargetValue(requestedQuality);

        target(toneGain, Decibels::decibelsToGain(setting(tone)));
        target(wetBalance, setting(mix) * .01f);
        const auto placement = static_cast<Placement>(jlimit(0, int(Placement::side), roundToInt(setting(colorPlacement))));
        target(midAmount, placement == Placement::side ? 0.f : 1.f);
        target(sideAmount, placement == Placement::mid ? 0.f : 1.f);
        target(outputGain, Decibels::decibelsToGain(setting(trim)));
        const bool protecting = setting(bassProtect) >= .5f;
        const bool protectedBass = protection.getCurrentValue() > 0.f;
        const bool runProtection = protecting || protectedBass;
        if (runProtection)
        {
            const auto requested = setting(bassCutoff);
            const auto& limits = settings[bassCutoff];
            const auto hz = std::isfinite(requested) ? jlimit(limits.low,limits.high,requested) : limits.initial;
            const auto pole = std::tan(MathConstants<double>::pi*std::min(double(hz)/rate,.45));
            if (!protectedBass)
            {
                protectiveFilters = {};
                protectPole.setCurrentAndTargetValue(pole);
            }
            else protectPole.setTargetValue(pole);
            target(protection, protecting ? 1.f : 0.f);
        }
        const auto colorCut = setting(colorHighCut);
        const bool wantsColorCut = std::isfinite(colorCut) && colorCut > 0.f;
        const bool filteredColor = colorCutMix.getCurrentValue() > 0.f;
        const bool runColorCut = wantsColorCut || filteredColor;
        if (wantsColorCut)
        {
            const auto pole = std::tan(MathConstants<double>::pi * std::min(double(colorCut) / rate, .45));
            if (!filteredColor)
            {
                colorFilters = {};
                colorCutPole.setCurrentAndTargetValue(pole);
            }
            else colorCutPole.setTargetValue(pole);
        }
        if (runColorCut) target(colorCutMix, wantsColorCut ? 1.f : 0.f);
        started = true;

        dsp::AudioBlock<float> base(audio);
        base = base.getSubsetChannelBlock(0, size_t(channels));
        float inputMaximum = 0.f, outputMaximum = 0.f;
        for (int offset = 0; offset < frames;)
        {
            const int size = jmin(maximumBlock, frames - offset);
            auto block = base.getSubBlock(size_t(offset), size_t(size));
            for (int i = 0; i < size; ++i)
            {
                for (int channel = 0; channel < channels; ++channel)
                {
                    const auto x = block.getSample(channel, i);
                    inputMaximum = std::max(inputMaximum, std::abs(x));
                    auto* history = dryRing.getWritePointer(channel);
                    dryBlock.setSample(channel, i, latency > 0 ? history[ringPosition] : x);
                    history[ringPosition] = x;
                }
                if (++ringPosition >= jmax(1, latency)) ringPosition = 0;
            }
            if (both)
            {
                dsp::AudioBlock<float> alternate(qualityBlock);
                alternate = alternate.getSubsetChannelBlock(0, size_t(channels)).getSubBlock(0, size_t(size));
                alternate.copyFrom(block);
                standardPath.process(block, channels);
                masteringPath.process(alternate, channels);
                for (int i = 0; i < size; ++i)
                {
                    if (qualityWarmup > 0 && --qualityWarmup == 0)
                        qualityMix.setTargetValue(wantsMastering ? 1.f : 0.f);
                    const auto blend = qualityMix.getNextValue();
                    if (blend == 0.f) continue;
                    for (int channel = 0; channel < channels; ++channel)
                    {
                        const auto source = alternate.getSample(channel, i);
                        const auto original = block.getSample(channel, i);
                        block.setSample(channel, i, blend == 1.f ? source : original + blend * (source - original));
                    }
                }
            }
            else if (runMastering)
                masteringPath.process(block, channels);
            else
                standardPath.process(block, channels);
            for (int i = 0; i < size; ++i)
            {
                const auto wetAmount = wetBalance.getNextValue();
                const auto shelf = toneGain.getNextValue();
                const auto post = outputGain.getNextValue();
                const auto protectMix = runProtection ? protection.getNextValue() : 0.f;
                const auto pole = runProtection ? protectPole.getNextValue() : 0.;
                const auto a1 = runProtection ? 1. / (1. + pole*(CutFilter::damping+pole)) : 0.;
                const auto a2 = a1*pole, a3 = a2*pole;
                const auto cutMix = runColorCut ? colorCutMix.getNextValue() : 0.f;
                const auto cutPole = runColorCut ? colorCutPole.getNextValue() : 0.;
                const auto lowA1 = runColorCut ? 1. / (1. + cutPole*(CutFilter::damping+cutPole)) : 0.;
                const auto lowA2 = lowA1*cutPole, lowA3 = lowA2*cutPole;
                const auto residual = [&](int channel)
                {
                    const auto c = size_t(channel);
                    const auto x = block.getSample(channel, i);
                    dcMemory[c] += dcStep * (x - dcMemory[c]);
                    const auto wet = x - dcMemory[c];
                    toneMemory[c] += toneStep * (wet - toneMemory[c]);
                    const auto coloured = wet + (shelf - 1.f) * (wet - toneMemory[c]);
                    const auto dry = dryBlock.getSample(channel, i);
                    auto difference = coloured-dry;
                    if (runProtection)
                    {
                        // High-pass the saturation change, then add it to the
                        // same aligned dry sample. There is no filtered dry copy.
                        auto& path = protectiveFilters[c];
                        const auto upper = float(path[1].process(path[0].process(difference,a1,a2,a3),a1,a2,a3));
                        if (protectMix > 0.f)
                            difference = protectMix == 1.f ? upper : difference+protectMix*(upper-difference);
                    }
                    if (runColorCut)
                    {
                        const auto low = float(colorFilters[c].process<false>(difference, lowA1, lowA2, lowA3));
                        if (cutMix > 0.f)
                            difference = cutMix == 1.f ? low : difference + cutMix * (low - difference);
                    }
                    return difference;
                };
                auto left = residual(0);
                const auto keepMid = midAmount.getNextValue();
                const auto keepSide = sideAmount.getNextValue();
                auto right = channels == 2 ? residual(1) : 0.f;
                if (channels == 1)
                    left *= keepMid;
                else if (keepMid != 1.f || keepSide != 1.f)
                {
                    // Select the stereo components of the effect, not of the aligned dry signal.
                    const auto mid = keepMid * (.5f * (left + right));
                    const auto side = keepSide * (.5f * (left - right));
                    left = mid + side;
                    right = mid - side;
                }
                const auto write = [&](int channel, float difference)
                {
                    const auto dry = dryBlock.getSample(channel, i);
                    const auto y = bypass ? dry : post * (dry + wetAmount * difference);
                    block.setSample(channel, i, y);
                    outputMaximum = std::max(outputMaximum, std::abs(y));
                };
                write(0, left);
                if (channels == 2)
                    write(1, right);
            }
            offset += size;
        }
        inputPeak.store(inputMaximum, std::memory_order_relaxed);
        outputPeak.store(outputMaximum, std::memory_order_relaxed);
        const auto actualQuality = qualityMix.getCurrentValue();
        const auto levelRatio = actualQuality == 0.f ? standardPath.ratio() : actualQuality == 1.f ? masteringPath.ratio()
            : standardPath.ratio() + actualQuality * (masteringPath.ratio() - standardPath.ratio());
        envelopeDrive.store(Decibels::gainToDecibels(levelRatio), std::memory_order_relaxed);
    }

    std::array<std::atomic<float>*, count> raw{};
    std::atomic<int> program{0};
    SaturationPath standardPath{false}, masteringPath{true};
    AudioBuffer<float> dryRing, dryBlock, qualityBlock;
    SmoothedValue<float> wetBalance, toneGain, outputGain, midAmount, sideAmount, protection, qualityMix;
    SmoothedValue<double> protectPole;
    std::array<std::array<CutFilter,2>,2> protectiveFilters{};
    SmoothedValue<float> colorCutMix;
    SmoothedValue<double> colorCutPole;
    std::array<CutFilter, 2> colorFilters{};
    std::array<float, 2> dcMemory{}, toneMemory{};
    double rate = 48000.;
    float dcStep = 0.f, toneStep = 0.f;
    int maximumBlock = 0, latency = 0, ringPosition = 0, qualityWarmup = 0;
    bool started = false, masteringAvailable = false;
};

const Colour surface{0xff12151a}, panelFill{0xff1d232c}, line{0xff3d4650}, paper{0xfff5eee5},
             secondary{0xffadb4bf}, copper{0xffefb56f}, cool{0xff9ac5c4};

class AlloyEditor final : public AudioProcessorEditor, private Timer
{
  public:
    explicit AlloyEditor(Alloy& p) : AudioProcessorEditor(p), alloy(p)
    {
        for (int i = 0; i < alloy.getNumPrograms(); ++i)
            factory.addItem(alloy.getProgramName(i), i + 1);
        factory.setSelectedId(alloy.getCurrentProgram() + 1, dontSendNotification);
        factory.setTitle("Factory preset");
        factory.onChange = [this] {
            if (factory.getSelectedId() > 0)
                alloy.setCurrentProgram(factory.getSelectedId() - 1);
        };
        addAndMakeVisible(factory);
        qualityMenu.addItemList(qualityChoices(), 1);
        qualityMenu.setTitle("Oversampling");
        qualityMenu.setTooltip("16x reduces folded harmonics under strong drive. Both settings use the "
                               "same compensated latency. 16x uses more CPU.");
        addAndMakeVisible(qualityMenu);
        qualityAttachment = std::make_unique<AudioProcessorValueTreeState::ComboBoxAttachment>(
            alloy.state, settings[quality].id, qualityMenu);
        for (int i = 0; i < int(std::size(voicingNames)); ++i) voice.addItem(voicingNames[i], i + 1);
        voice.setTitle("Saturation voicing");
        voice.setTooltip("Choose the Original curve, a soft Rounded shoulder, or a firmer asymmetric Valve shoulder.");
        addAndMakeVisible(voice);
        voicingAttachment = std::make_unique<AudioProcessorValueTreeState::ComboBoxAttachment>(alloy.state,
            settings[voicing].id, voice);
        for (int i = 0; i < int(std::size(placementNames)); ++i) placement.addItem(placementNames[i], i + 1);
        placement.setTitle("Saturation color placement");
        placement.setTooltip("Apply the saturation change to Stereo, Mid or Side. Side leaves a mono input dry under Output trim.");
        addAndMakeVisible(placement);
        placementAttachment = std::make_unique<AudioProcessorValueTreeState::ComboBoxAttachment>(alloy.state,
            settings[colorPlacement].id, placement);
        sourceMenu.addItemList(StringArray(detectorNames, 3), 1);
        sourceMenu.setTitle(settings[envelopeSource].name);
        sourceMenu.setTooltip("Stereo peak follows the louder channel. Mid follows the center. "
                              "Side follows the difference between channels and is silent on mono input. "
                              "Color placement sets where the saturation is heard.");
        addAndMakeVisible(sourceMenu);
        sourceAttachment = std::make_unique<AudioProcessorValueTreeState::ComboBoxAttachment>(
            alloy.state, settings[envelopeSource].id, sourceMenu);
        focus.setSliderStyle(Slider::LinearHorizontal);
        focus.setTextBoxStyle(Slider::TextBoxRight, false, 65, 23);
        focus.setTextValueSuffix(" dB");
        focus.setDoubleClickReturnValue(true, 0.);
        focus.setTitle("Drive focus");
        focus.setTooltip("Turn up to drive the upper frequencies harder, or down to soften their saturation. An inverse shelf balances the tone after the drive.");
        focus.setColour(Slider::trackColourId, copper);
        focus.setColour(Slider::thumbColourId, paper);
        focus.setColour(Slider::textBoxTextColourId, paper);
        focus.setColour(Slider::textBoxBackgroundColourId, surface);
        focus.setColour(Slider::textBoxOutlineColourId, line);
        addAndMakeVisible(focus);
        focusAttachment = std::make_unique<AudioProcessorValueTreeState::SliderAttachment>(alloy.state,
            settings[driveFocus].id, focus);
        const auto addCut = [&](Slider& dial, Knob control, const String& tip, auto& attachment) {
            dial.setSliderStyle(Slider::LinearHorizontal);
            dial.setTextBoxStyle(Slider::TextBoxRight, false, 65, 23);
            dial.setTitle(settings[control].name);
            dial.setTooltip(tip);
            dial.setColour(Slider::trackColourId, cool);
            dial.setColour(Slider::thumbColourId, paper);
            dial.setColour(Slider::textBoxTextColourId, paper);
            dial.setColour(Slider::textBoxBackgroundColourId, surface);
            dial.setColour(Slider::textBoxOutlineColourId, line);
            addAndMakeVisible(dial);
            attachment = std::make_unique<AudioProcessorValueTreeState::SliderAttachment>(alloy.state, settings[control].id, dial);
            dial.textFromValueFunction = [](double hz) { return hz > 0. ? String(roundToInt(hz)) + " Hz" : String("Off"); };
            dial.setDoubleClickReturnValue(true, 0.);
            dial.updateText();
        };
        addCut(cut, driveLowCut, "Keep lows out of the drive and its envelope while retaining the low signal. "
            "Bass protect separately filters the color returned to the mix.", cutAttachment);
        addCut(highCut, colorHighCut, "Limit the top end of the saturation change. The original aligned signal remains full-band.", highCutAttachment);
        for (size_t i = 0; i < knobs.size(); ++i)
        {
            const auto setting = size_t(knobMap[i]);
            auto& knob = knobs[i];
            knob.setSliderStyle(Slider::RotaryHorizontalVerticalDrag);
            knob.setTextBoxStyle(Slider::TextBoxBelow, false, 70, 21);
            knob.setTextValueSuffix(" " + String(settings[setting].unit));
            knob.setTitle(settings[setting].name);
            knob.setColour(Slider::rotarySliderFillColourId, copper);
            knob.setColour(Slider::rotarySliderOutlineColourId, line);
            knob.setColour(Slider::thumbColourId, paper);
            knob.setColour(Slider::textBoxTextColourId, paper);
            knob.setColour(Slider::textBoxBackgroundColourId, surface);
            knob.setColour(Slider::textBoxOutlineColourId, line);
            addAndMakeVisible(knob);
            attachments[i] = std::make_unique<AudioProcessorValueTreeState::SliderAttachment>(alloy.state,
                settings[setting].id, knob);
        }
        matchToggle.setTitle("Drive match");
        matchToggle.setTooltip("Compensate the wet path for input drive. Output trim remains independent.");
        matchToggle.setColour(ToggleButton::textColourId, paper);
        matchToggle.setColour(ToggleButton::tickColourId, copper);
        addAndMakeVisible(matchToggle);
        matchAttachment = std::make_unique<AudioProcessorValueTreeState::ButtonAttachment>(alloy.state,
            settings[match].id, matchToggle);
        protectToggle.setTitle("Bass protect");
        protectToggle.setTooltip("Preserve the lows of the aligned dry signal while adding saturation above the cutoff.");
        protectToggle.setColour(ToggleButton::textColourId, paper);
        protectToggle.setColour(ToggleButton::tickColourId, cool);
        addAndMakeVisible(protectToggle);
        protectAttachment = std::make_unique<AudioProcessorValueTreeState::ButtonAttachment>(alloy.state,
            settings[bassProtect].id, protectToggle);
        knobs.back().setColour(Slider::rotarySliderFillColourId, cool);
        knobs.back().setTooltip("Cutoff for the saturation difference. Output trim still affects all frequencies.");
        knobs.back().setEnabled(protectToggle.getToggleState());
        protectToggle.onClick = [this] { knobs.back().setEnabled(protectToggle.getToggleState()); };
        constexpr std::array<const char*, 4> details{
            "Positive depth adds drive as the input rises. Negative depth softens it before the tail recovers. Zero turns this off.",
            "Time for the envelope to follow a rising note or hit. A longer attack lets the front through before the drive grows.",
            "Time for the envelope to recover after the input falls.",
            "Input level for half the requested drive change. Lower values follow quieter material."
        };
        for (size_t i = 0; i < envelopeKnobs.size(); ++i)
        {
            const auto& spec = settings[envelopeDepth + i];
            auto& dial = envelopeKnobs[i];
            dial.setSliderStyle(Slider::LinearHorizontal);
            dial.setTextBoxStyle(Slider::TextBoxRight, false, 66, 21);
            dial.setTextValueSuffix(" " + String(spec.unit));
            dial.setDoubleClickReturnValue(true, spec.initial);
            dial.setTitle(spec.name);
            dial.setTooltip(details[i]);
            dial.setColour(Slider::trackColourId, copper);
            dial.setColour(Slider::thumbColourId, paper);
            dial.setColour(Slider::textBoxTextColourId, paper);
            dial.setColour(Slider::textBoxBackgroundColourId, surface);
            dial.setColour(Slider::textBoxOutlineColourId, line);
            addAndMakeVisible(dial);
            envelopeAttachments[i] = std::make_unique<AudioProcessorValueTreeState::SliderAttachment>(
                alloy.state, spec.id, dial);
        }
        setSize(718, 412 + envelopeSpace);
        startTimerHz(25);
    }
    int getControlParameterIndex(Component& control) override
    {
        if (&control == &qualityMenu || qualityMenu.isParentOf(&control))
            return alloy.state.getParameter(settings[quality].id)->getParameterIndex();
        if (&control == &sourceMenu || sourceMenu.isParentOf(&control))
            return alloy.state.getParameter(settings[envelopeSource].id)->getParameterIndex();
        if (&control == &cut || cut.isParentOf(&control))
            return alloy.state.getParameter(settings[driveLowCut].id)->getParameterIndex();
        if (&control == &highCut || highCut.isParentOf(&control))
            return alloy.state.getParameter(settings[colorHighCut].id)->getParameterIndex();
        for (size_t i = 0; i < envelopeKnobs.size(); ++i)
            if (&control == &envelopeKnobs[i] || envelopeKnobs[i].isParentOf(&control))
                return alloy.state.getParameter(settings[envelopeDepth + i].id)->getParameterIndex();
        return -1;
    }
    void resized() override
    {
        factory.setBounds(getWidth()-228, 19, 209, 29);
        qualityMenu.setBounds(103, 45, 62, 22);
        matchToggle.setBounds(232, 45, 111, 24);
        protectToggle.setBounds(351, 45, 114, 24);
        voice.setBounds(getWidth()-175, 48, 156, 20);
        auto content = getLocalBounds().reduced(19, 0).withTrimmedTop(70).withTrimmedBottom(17 + envelopeSpace);
        auto control = content.removeFromLeft(347);
        content.removeFromLeft(12);
        chartArea = content;
        auto chart = chartArea.reduced(13);
        placement.setBounds(chart.removeFromTop(24).removeFromRight(101).reduced(0, 1));
        auto focusRow = chart.removeFromTop(35);
        focusLabel = focusRow.removeFromLeft(81);
        focus.setBounds(focusRow.reduced(0, 4));
        auto cutRow = chart.removeFromTop(34);
        cutLabel = cutRow.removeFromLeft(81);
        cut.setBounds(cutRow.reduced(0, 4));
        auto highCutRow = chart.removeFromTop(34);
        highCutLabel = highCutRow.removeFromLeft(81);
        highCut.setBounds(highCutRow.reduced(0, 4));
        auto upper = control.removeFromTop(124);
        auto lower = control.removeFromTop(124);
        const auto place = [&](size_t n, Rectangle<int> cell) {
            labels[n] = cell.removeFromTop(26);
            knobs[n].setBounds(cell.reduced(10, 3));
        };
        for (size_t i = 0; i < 3; ++i) place(i, upper.removeFromLeft(111));
        for (size_t i = 3; i < knobs.size(); ++i) place(i, lower.removeFromLeft(111));
        envelopeArea = getLocalBounds().removeFromBottom(envelopeSpace).reduced(19, 7);
        auto footer = envelopeArea.reduced(10, 5);
        envelopeTitle = footer.removeFromLeft(114);
        auto source = footer.removeFromLeft(112).reduced(4, 0);
        sourceLabel = source.removeFromTop(17);
        sourceMenu.setBounds(source.withHeight(24));
        for (size_t i = 0; i < envelopeKnobs.size(); ++i)
        {
            auto cell = footer.removeFromLeft(footer.getWidth() / int(envelopeKnobs.size() - i)).reduced(4, 0);
            envelopeLabels[i] = cell.removeFromTop(17);
            envelopeKnobs[i].setBounds(cell);
        }
    }
    void paint(Graphics& g) override
    {
        g.fillAll(surface);
        text(g,"Alloy Saturator", {20, 13, 370, 36}, 26, paper, true);
        text(g,"Oversampling", {22, 46, 79, 19}, 12, secondary);
        text(g,String(alloy.getLatencySamples()) + " samples", {172, 46, 59, 19}, 10.5f, secondary);
        text(g,"Voicing",{478, 48, 60, 20},12,secondary);
        for (size_t i = 0; i < labels.size(); ++i)
            text(g, settings[size_t(knobMap[i])].name, labels[i], 13, knobs[i].isEnabled() ? paper : secondary,
                 true, Justification::centred);
        g.setColour(panelFill);
        g.fillRoundedRectangle(chartArea.toFloat(), 8.f);
        g.setColour(line);
        g.drawRoundedRectangle(chartArea.toFloat().reduced(.5f), 8.f, 1.f);
        auto box = chartArea.reduced(13);
        auto chartHeader = box.removeFromTop(24);
        chartHeader.removeFromRight(placement.getWidth() + 7);
        text(g,"Color", chartHeader.removeFromRight(37), 12, secondary);
        text(g,"Core curve",chartHeader,14,paper,true);
        text(g,"Drive focus",focusLabel,12,paper);
        text(g,"Drive low cut",cutLabel,12,paper);
        text(g,"Color high cut",highCutLabel,12,paper);
        box.removeFromTop(103);
        auto meters = box.removeFromBottom(64);
        box.removeFromBottom(10);
        auto plot = box.toFloat().reduced(2.f);
        g.setColour(line);
        g.drawRect(plot, 1.f);
        g.drawHorizontalLine(roundToInt(plot.getCentreY()), plot.getX(), plot.getRight());
        g.drawVerticalLine(roundToInt(plot.getCentreX()), plot.getY(), plot.getBottom());
        const auto map = [&](float x, float y) {
            return Point<float>{plot.getCentreX() + .5f * plot.getWidth() * x,
                plot.getCentreY() - .5f * plot.getHeight() * jlimit(-1.f, 1.f, y)};
        };
        g.setColour(secondary.withAlpha(.35f));
        g.drawLine(Line<float>(map(-1.f,-1.f), map(1.f,1.f)), 1.f);
        const auto dynamicDrive = alloy.envelopeDrive.load(std::memory_order_relaxed);
        const auto pre = Decibels::decibelsToGain(alloy.setting(drive) + dynamicDrive);
        const auto comp = alloy.setting(match) >= .5f ? 1.f / pre : 1.f;
        const auto amount = alloy.setting(bias);
        const auto selected = alloy.selectedVoicing();
        const Curve curve(amount);
        VoicedCurve<RoundedShape> rounded;
        VoicedCurve<ValveShape> valve;
        if (selected == Voicing::rounded) rounded.setBias(amount);
        if (selected == Voicing::valve) valve.setBias(amount);
        Path response;
        for (int i = 0; i <= 150; ++i)
        {
            const auto x = 2.f * float(i) / 150.f - 1.f;
            const auto driven = x * pre;
            const auto shaped = selected == Voicing::rounded ? rounded.at(driven) :
                                selected == Voicing::valve ? valve.at(driven) : curve.at(driven);
            const auto at = map(x, shaped * comp);
            if (i == 0) response.startNewSubPath(at);
            else response.lineTo(at);
        }
        g.setColour(copper);
        g.strokePath(response, PathStrokeType(2.f));
        drawMeter(g, meters.removeFromTop(27), "In", shownInput, cool);
        meters.removeFromTop(5);
        drawMeter(g, meters.removeFromTop(27), "Out", shownOutput, copper);
        g.setColour(panelFill);
        g.fillRoundedRectangle(envelopeArea.toFloat(), 8.f);
        g.setColour(line);
        g.drawRoundedRectangle(envelopeArea.toFloat().reduced(.5f), 8.f, 1.f);
        text(g,"Drive envelope",envelopeTitle.withHeight(18),13,paper,true);
        const auto display = std::abs(dynamicDrive) < .05f ? 0.f : dynamicDrive;
        text(g,(display > 0 ? "+" : "") + String(display,1) + " dB",
             envelopeTitle.withTrimmedTop(19),12,display != 0.f ? copper : secondary);
        text(g,"Source",sourceLabel,12,secondary);
        constexpr std::array<const char*, 4> names{"Depth", "Attack", "Release", "Sense"};
        for (size_t i = 0; i < envelopeLabels.size(); ++i)
            text(g,names[i],envelopeLabels[i],12,secondary);
    }

  private:
    static void text(Graphics& g, const String& label, Rectangle<int> bounds, float size, Colour colour,
                     bool heavy = false, Justification alignment = Justification::centredLeft)
    {
        g.setFont(brand::font(size, heavy));
        g.setColour(colour);
        g.drawFittedText(label, bounds, alignment, 1, .85f);
    }
    static void drawMeter(Graphics& g, Rectangle<int> row, const char* name, float value, Colour tint)
    {
        text(g,name,row.removeFromLeft(34),12,secondary);
        auto numbers = row.removeFromRight(65);
        auto bar = row.reduced(0, 9).withTrimmedRight(8);
        g.setColour(surface);
        g.fillRoundedRectangle(bar.toFloat(), 3.f);
        const auto db = Decibels::gainToDecibels(value, -72.f);
        const auto fill = jlimit(0.f, 1.f, (db + 54.f) / 60.f);
        g.setColour(tint);
        g.fillRoundedRectangle(bar.toFloat().withWidth(fill * bar.getWidth()), 3.f);
        text(g,value > 0.f ? String(db,1) + " dBFS" : String::fromUTF8("−∞ dBFS"), numbers,11,secondary);
    }
    void timerCallback() override
    {
        shownInput = jmax(alloy.inputPeak.exchange(0.f, std::memory_order_relaxed), shownInput*.81f);
        shownOutput = jmax(alloy.outputPeak.exchange(0.f, std::memory_order_relaxed), shownOutput*.81f);
        if (factory.getSelectedId() != alloy.getCurrentProgram()+1)
            factory.setSelectedId(alloy.getCurrentProgram()+1, dontSendNotification);
        knobs.back().setEnabled(protectToggle.getToggleState());
        repaint();
    }
    Alloy& alloy;
    static constexpr std::array<Knob, 6> knobMap{drive, tone, mix, bias, trim, bassCutoff};
    std::array<Slider, 6> knobs;
    std::array<Rectangle<int>, 6> labels;
    std::array<Slider, 4> envelopeKnobs;
    std::array<Rectangle<int>, 4> envelopeLabels;
    Slider focus, cut, highCut;
    ComboBox factory, voice, placement, qualityMenu, sourceMenu;
    ToggleButton matchToggle{"Drive match"};
    ToggleButton protectToggle{"Bass protect"};
    TooltipWindow help{this};
    std::array<std::unique_ptr<AudioProcessorValueTreeState::SliderAttachment>, 6> attachments;
    std::array<std::unique_ptr<AudioProcessorValueTreeState::SliderAttachment>, 4> envelopeAttachments;
    std::unique_ptr<AudioProcessorValueTreeState::SliderAttachment> focusAttachment, cutAttachment, highCutAttachment;
    std::unique_ptr<AudioProcessorValueTreeState::ButtonAttachment> matchAttachment, protectAttachment;
    std::unique_ptr<AudioProcessorValueTreeState::ComboBoxAttachment> voicingAttachment, placementAttachment,
        qualityAttachment, sourceAttachment;
    static constexpr int envelopeSpace = 66;
    Rectangle<int> chartArea, focusLabel, cutLabel, highCutLabel, envelopeArea, envelopeTitle, sourceLabel;
    float shownInput = 0.f, shownOutput = 0.f;
};

AudioProcessorEditor* Alloy::createEditor() { return new AlloyEditor(*this); }
}

std::unique_ptr<juce::AudioProcessor> makeAlloySaturator()
{
    return std::make_unique<Alloy>();
}
} // namespace studio::devices
