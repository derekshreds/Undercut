#include "MotionEffects.h"
#include "VectorClock.h"
#include "../Source/UI/BrandFonts.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <vector>

namespace studio::devices
{
namespace
{
using namespace juce;
using Kind = MotionEffectKind;
constexpr float tau = MathConstants<float>::twoPi;
constexpr auto syncId = "syncDivision";
constexpr auto alternateId = "stereoAlternate";
constexpr auto phaseLockId = "phaseLock";
constexpr auto stereoPhaseId = "stereoPhase";
constexpr auto wetCutId = "wetLowCut";
constexpr auto wetWidthId = "wetWidth";
constexpr auto widthAnchorId = "wetWidthAnchor";
constexpr auto widthAnchorLabel = "Wet width low anchor";
constexpr auto wetDuckId = "wetDuck";
constexpr auto duckReleaseId = "duckReleaseMs";
constexpr float defaultDuckRelease = 140.f;
constexpr float quietDuckLevel = .0251188643f; // -32 dBFS
constexpr auto crossFeedbackId = "crossFeedback";
constexpr auto crossFeedbackLabel = "Stereo cross-feedback";
constexpr auto lowProtectId = "lowProtect";
constexpr auto lowProtectLabel = "Low protect";
constexpr float wetCutMinimum = 20.f;
constexpr float wetCutMaximum = 1200.f;
constexpr float butterworthDamping = 1.41421356237f;
constexpr double bypassFadeSeconds = .012;
constexpr int legacyVstPrograms = 4;
enum class Type { continuous, integer, toggle };
struct Parameter
{
    const char *id, *label, *unit;
    float minimum, maximum, initial, step, centre = 0.f;
    Type type = Type::continuous;
};
struct Program
{
    const char* name;
    std::array<float, 8> values;
    int division = 0;
    bool alternate = false;
};

const char* title(Kind kind)
{
    switch (kind)
    {
    case Kind::chorus: return "Orbit Chorus";
    case Kind::flanger: return "Sweep Flanger";
    case Kind::crusher: return "Grain Crusher";
    }
    return "";
}

const std::vector<Parameter>& parameters(Kind kind)
{
    static const std::vector<Parameter> chorus{
        {"rate", "Rate", "Hz", .05f, 6.f, .32f, .001f, .65f},
        {"depth", "Depth", "ms", 0.f, 8.f, 2.5f, .01f},
        {"time", "Delay", "ms", 6.f, 30.f, 16.f, .01f},
        {"spread", "Stereo spread", "%", 0.f, 100.f, 78.f, .1f},
        {"lowCut", "Wet low cut", "Hz", 20.f, 1000.f, 170.f, 1.f, 190.f},
        {"tone", "Wet tone", "Hz", 900.f, 22000.f, 7800.f, 1.f, 5700.f},
        {"mix", "Mix", "%", 0.f, 100.f, 34.f, .1f},
        {"trim", "Output", "dB", -18.f, 6.f, 0.f, .1f}};
    static const std::vector<Parameter> flanger{
        {"rate", "Rate", "Hz", .02f, 7.f, .24f, .001f, .5f},
        {"depth", "Depth", "ms", 0.f, 5.f, 1.8f, .01f},
        {"time", "Delay", "ms", .2f, 10.f, 3.3f, .01f, 2.7f},
        {"spread", "Stereo spread", "%", 0.f, 100.f, 65.f, .1f},
        {"feedback", "Feedback", "%", -85.f, 85.f, 24.f, .1f},
        {"polarity", "Invert wet", "", 0.f, 1.f, 0.f, 1.f, 0.f, Type::toggle},
        {"mix", "Mix", "%", 0.f, 100.f, 35.f, .1f},
        {"trim", "Output", "dB", -18.f, 6.f, 0.f, .1f}};
    static const std::vector<Parameter> crusher{
        {"bits", "Bit depth", "bits", 3.f, 24.f, 12.f, 1.f, 0.f, Type::integer},
        {"rate", "Hold rate", "Hz", 200.f, 96000.f, 12000.f, 1.f, 6800.f},
        {"drive", "Input drive", "dB", -12.f, 18.f, 0.f, .1f},
        {"tone", "Wet tone", "Hz", 300.f, 22000.f, 6800.f, 1.f, 4500.f},
        {"mix", "Mix", "%", 0.f, 100.f, 25.f, .1f},
        {"trim", "Output", "dB", -18.f, 6.f, 0.f, .1f},
        {"smooth", "Pre-filter", "%", 0.f, 100.f, 20.f, .1f},
        {lowProtectId, lowProtectLabel, "Hz", 0.f, wetCutMaximum, 0.f, 1.f}};
    switch (kind)
    {
    case Kind::chorus: return chorus;
    case Kind::flanger: return flanger;
    case Kind::crusher: return crusher;
    }
    return chorus;
}

const std::vector<Program>& programs(Kind kind)
{
    static const std::vector<Program> chorus{
        {"Studio double", {.32f, 2.5f, 16, 78, 170, 7800, 34, 0}},
        {"Low-mid motion", {.27f, 1.8f, 15, 70, 220, 4800, 23, 0}},
        {"Wide room", {.18f, 4.3f, 21, 97, 275, 9200, 45, -1}},
        {"Jitter glass", {2.5f, 3.75f, 13, 90, 340, 8400, 31, -1}},
        {"Half-note sway", {.42f, 3.8f, 16.2f, 100, 230, 6600, 38, -.5f}, 10, true}};
    static const std::vector<Program> flanger{
        {"Metal sweep", {.24f, 1.8f, 3.3f, 65, 24, 0, 35, 0}},
        {"Slow silver", {.15f, 1.3f, 2.6f, 68, 32, 0, 21, 0}},
        {"Reverse teeth", {.37f, 1.8f, 2.5f, 85, -57, 1, 49, -2}},
        {"Jet wash", {.12f, 3.8f, 5.1f, 92, 63, 0, 53, -3}},
        {"Quarter relay", {.30f, 2.2f, 3.5f, 100, 31, 0, 39, -.7f}, 8, true}};
    static const std::vector<Program> crusher{
        {"Soft grains", {12, 12000, 0, 6800, 25, 0, 20}},
        {"Dusty percussion", {10, 9500, 2, 4100, 19, 0, 24}},
        {"Filtered grit", {8, 5600, 5, 3100, 32, -1.3f, 49}},
        {"Digital fracture", {5, 1800, 9, 7200, 62, -3, 0}}};
    switch (kind)
    {
    case Kind::chorus: return chorus;
    case Kind::flanger: return flanger;
    case Kind::crusher: return crusher;
    }
    return chorus;
}

NormalisableRange<float> stereoPhaseRange()
{
    NormalisableRange<float> range{
        -180.f, 180.f,
        [](float lo, float hi, float normalized) { return lo + (hi - lo) * normalized; },
        [](float lo, float hi, float degrees) { return (degrees - lo) / (hi - lo); },
        // Quantize around zero so recalling a neutral offset always reaches exact zero.
        [](float lo, float hi, float degrees) { return jlimit(lo, hi, std::round(degrees * 10.f) * .1f); }};
    range.interval = .1f;
    return range;
}

NormalisableRange<float> optionalCutoffRange()
{
    NormalisableRange<float> curve{0.f, wetCutMaximum};
    curve.setSkewForCentre(220.f);
    NormalisableRange<float> cutoff{0.f, wetCutMaximum,
        [curve](float, float, float fraction) { return curve.convertFrom0to1(fraction); },
        [curve](float, float, float value) { return curve.convertTo0to1(value); },
        [](float, float, float value) {
            // Reserve the lowest position for Off and start audible cutoffs at 20 Hz.
            return value < wetCutMinimum * .5f ? 0.f : jlimit(wetCutMinimum, wetCutMaximum, std::round(value));
        }};
    cutoff.interval = 1.f;
    return cutoff;
}

AudioParameterFloatAttributes optionalCutoffText()
{
    return AudioParameterFloatAttributes{}.withLabel("Hz").withStringFromValueFunction(
        [](float hz, int) { return hz > 0.f ? String(roundToInt(hz)) + " Hz" : String("Off"); });
}

AudioProcessorValueTreeState::ParameterLayout layout(Kind kind)
{
    AudioProcessorValueTreeState::ParameterLayout result;
    for (const auto& def : parameters(kind))
    {
        const bool lowProtect = def.id == lowProtectId;
        const ParameterID id{def.id, lowProtect ? 2 : 1};
        if (lowProtect)
            result.add(std::make_unique<AudioParameterFloat>(id, def.label, optionalCutoffRange(), def.initial, optionalCutoffText()));
        else if (def.type == Type::toggle)
            result.add(std::make_unique<AudioParameterBool>(id, def.label, def.initial != 0.f));
        else if (def.type == Type::integer)
            result.add(std::make_unique<AudioParameterInt>(id, def.label, int(def.minimum), int(def.maximum),
                       int(def.initial), AudioParameterIntAttributes().withLabel(def.unit)));
        else
        {
            NormalisableRange<float> range(def.minimum, def.maximum, def.step);
            if (def.centre > def.minimum && def.centre < def.maximum) range.setSkewForCentre(def.centre);
            result.add(std::make_unique<AudioParameterFloat>(id, def.label, range, def.initial,
                       AudioParameterFloatAttributes().withLabel(def.unit)));
        }
    }
    if (kind != Kind::crusher)
    {
        result.add(std::make_unique<AudioParameterChoice>(ParameterID{syncId, 2}, "Rate division",
                                                         vectorClock::divisions(), 0));
        result.add(std::make_unique<AudioParameterBool>(ParameterID{alternateId, 2}, "Alternate stereo", false));
        result.add(std::make_unique<AudioParameterBool>(ParameterID{phaseLockId, 3}, "Phase Lock", false));
        result.add(std::make_unique<AudioParameterFloat>(ParameterID{stereoPhaseId, 4}, "Stereo phase offset",
                                                        stereoPhaseRange(), 0.f,
                                                        AudioParameterFloatAttributes().withLabel("deg")));
    }
    if (kind == Kind::flanger)
    {
        result.add(std::make_unique<AudioParameterFloat>(
            ParameterID{wetCutId, 5}, "Wet low cut", optionalCutoffRange(), 0.f, optionalCutoffText()));
        result.add(std::make_unique<AudioParameterFloat>(
            ParameterID{crossFeedbackId, 6}, crossFeedbackLabel, NormalisableRange<float>{0.f, 100.f, .1f},
            0.f, AudioParameterFloatAttributes{}.withLabel("%").withStringFromValueFunction(
                [](float percent, int) { return String(percent, 1) + " %"; })));
    }
    if (kind == Kind::chorus)
    {
        result.add(std::make_unique<AudioParameterFloat>(
            ParameterID{wetWidthId, 5}, "Wet width", NormalisableRange<float>{0.f, 150.f, .1f}, 100.f,
            AudioParameterFloatAttributes{}.withLabel("%")));
        result.add(std::make_unique<AudioParameterFloat>(
            ParameterID{widthAnchorId, 6}, widthAnchorLabel, optionalCutoffRange(), 0.f, optionalCutoffText()));
        result.add(std::make_unique<AudioParameterFloat>(
            ParameterID{wetDuckId, 7}, "Wet duck", NormalisableRange<float>{0.f, 18.f, .1f}, 0.f,
            AudioParameterFloatAttributes{}.withLabel("dB").withStringFromValueFunction([](float value,int) {
                return value == 0.f ? String("Off") : String(value,1) + " dB";
            })));
        NormalisableRange<float> recovery{30.f, 600.f, 1.f};
        recovery.setSkewForCentre(defaultDuckRelease);
        result.add(std::make_unique<AudioParameterFloat>(
            ParameterID{duckReleaseId, 7}, "Duck release", recovery, defaultDuckRelease,
            AudioParameterFloatAttributes{}.withLabel("ms")));
    }
    return result;
}

class DelayRing
{
  public:
    void prepare(int maxDelay)
    {
        data.assign(size_t(nextPowerOfTwo(maxDelay + 8)), 0.f);
        mask = int(data.size()) - 1;
        head = 0;
    }
    void clear() noexcept
    {
        std::fill(data.begin(), data.end(), 0.f);
        head = 0;
    }
    void push(float sample) noexcept
    {
        data[size_t(head)] = sample;
        head = (head + 1) & mask;
    }
    float delayed(float delay) const noexcept
    {
        const float at = float(head) - delay;
        const int index = int(std::floor(at));
        const float t = at - float(index);
        const float a = data[size_t((index - 1) & mask)];
        const float b = data[size_t(index & mask)];
        const float c = data[size_t((index + 1) & mask)];
        const float d = data[size_t((index + 2) & mask)];
        return b + .5f * t * ((c - a) + t * ((2.f * a - 5.f * b + 4.f * c - d) +
                                             t * (3.f * (b - c) + d - a)));
    }

  private:
    std::vector<float> data;
    int mask = 0, head = 0;
};

// One pole for each state. The chorus cascades two of each to keep the dry bass centred.
struct Tone
{
    float low = 0.f;
    float process(float x, float coefficient) noexcept { return low += coefficient * (x - low); }
};

struct WetHighPass
{
    float band = 0.f, low = 0.f;
    float removed(float input, float integrator, float feed, float corner) noexcept
    {
        // Topology-preserving Butterworth section. Its integrator state also
        // remains usable when cutoff moves during a sweep.
        const float residual = input - low;
        const float nextBand = integrator * band + feed * residual;
        const float nextLow = low + feed * band + corner * residual;
        band = 2.f * nextBand - band;
        low = 2.f * nextLow - low;
        return butterworthDamping * nextBand + nextLow;
    }
};

class MotionEffect final : public AudioProcessor
{
  public:
    explicit MotionEffect(Kind type)
        : AudioProcessor(BusesProperties().withInput("Input", AudioChannelSet::stereo(), true)
                                          .withOutput("Output", AudioChannelSet::stereo(), true)),
          kind(type), state(*this, nullptr, Identifier(String(title(type)).removeCharacters(" ")), layout(type))
    {
        const auto& defs = parameters(kind);
        for (size_t i = 0; i < defs.size(); ++i) raw[i] = state.getRawParameterValue(defs[i].id);
        if (kind != Kind::crusher)
        {
            syncDivision = state.getRawParameterValue(syncId);
            alternateStereo = state.getRawParameterValue(alternateId);
            phaseLock = state.getRawParameterValue(phaseLockId);
            stereoPhase = state.getRawParameterValue(stereoPhaseId);
        }
        if (kind == Kind::flanger)
        {
            wetCutoff = state.getRawParameterValue(wetCutId);
            crossFeedback = state.getRawParameterValue(crossFeedbackId);
        }
        if (kind == Kind::crusher)
            wetCutoff = state.getRawParameterValue(lowProtectId);
        if (kind == Kind::chorus)
        {
            wetWidth = state.getRawParameterValue(wetWidthId);
            widthAnchor = state.getRawParameterValue(widthAnchorId);
            wetDuck = state.getRawParameterValue(wetDuckId);
            duckRelease = state.getRawParameterValue(duckReleaseId);
        }
    }

    const String getName() const override { return title(kind); }
    bool acceptsMidi() const override { return false; }
    bool producesMidi() const override { return false; }
    bool isMidiEffect() const override { return false; }
    bool hasEditor() const override { return true; }
    AudioProcessorEditor* createEditor() override;
    double getTailLengthSeconds() const override { return kind == Kind::flanger ? .75 : .07; }
    bool isBusesLayoutSupported(const BusesLayout& input) const override
    {
        const auto out = input.getMainOutputChannelSet();
        return (out == AudioChannelSet::mono() || out == AudioChannelSet::stereo()) && input.getMainInputChannelSet() == out;
    }

    int getNumPrograms() override
    {
        // JUCE normalizes the VST3 Program selector across the number of slots.
        // Keep its original four values stable for existing host automation.
        return wrapperType == wrapperType_VST3 ? legacyVstPrograms : factoryProgramCount();
    }
    int getCurrentProgram() override
    {
        const auto program = currentFactoryProgram();
        return program < getNumPrograms() ? program : 0;
    }
    const String getProgramName(int index) override
    {
        return isPositiveAndBelow(index, getNumPrograms()) ? factoryProgramName(index) : String{};
    }
    void changeProgramName(int, const String&) override {}
    void setCurrentProgram(int index) override
    {
        if (isPositiveAndBelow(index, getNumPrograms())) selectFactoryProgram(index);
    }
    int factoryProgramCount() const { return int(programs(kind).size()); }
    int currentFactoryProgram() const noexcept { return activeProgram.load(std::memory_order_relaxed); }
    String factoryProgramName(int index) const { return programs(kind)[size_t(index)].name; }
    void selectFactoryProgram(int index)
    {
        if (!isPositiveAndBelow(index, factoryProgramCount())) return;
        const auto& program = programs(kind)[size_t(index)];
        const auto& defs = parameters(kind);
        for (size_t i = 0; i < defs.size(); ++i)
            setParameter(defs[i].id, program.values[i]);
        if (syncDivision)
        {
            setParameter(syncId, float(program.division));
            setParameter(alternateId, program.alternate ? 1.f : 0.f);
            setParameter(phaseLockId, 0.f);
            setParameter(stereoPhaseId, 0.f);
        }
        if (kind == Kind::flanger)
            setParameter(wetCutId, 0.f);
        if (crossFeedback)
            setParameter(crossFeedbackId, 0.f);
        if (wetWidth)
        {
            setParameter(wetWidthId, 100.f);
            setParameter(widthAnchorId, 0.f);
            setParameter(wetDuckId, 0.f);
            setParameter(duckReleaseId, defaultDuckRelease);
        }
        activeProgram.store(index, std::memory_order_relaxed);
    }
    void getStateInformation(MemoryBlock& bytes) override
    {
        auto tree = state.copyState();
        tree.setProperty("program", currentFactoryProgram(), nullptr);
        copyXmlToBinary(*tree.createXml(), bytes);
    }
    void setStateInformation(const void* data, int bytes) override
    {
        auto xml = getXmlFromBinary(data, bytes);
        if (!xml || !xml->hasTagName(state.state.getType().toString())) return;
        auto tree = ValueTree::fromXml(*xml);
        const auto addDefault = [&](const char* id, float value)
        {
            if (tree.getChildWithProperty("id", id).isValid()) return;
            ValueTree added("PARAM");
            added.setProperty("id", id, nullptr);
            added.setProperty("value", value, nullptr);
            tree.appendChild(added, nullptr);
        };
        if (syncDivision)
            for (const auto* id : {syncId, alternateId, phaseLockId, stereoPhaseId})
                addDefault(id, 0.f);
        if (wetCutoff)
            addDefault(kind == Kind::crusher ? lowProtectId : wetCutId, 0.f);
        if (crossFeedback)
            addDefault(crossFeedbackId, 0.f);
        if (wetWidth)
        {
            addDefault(wetWidthId, 100.f);
            addDefault(widthAnchorId, 0.f);
            addDefault(wetDuckId, 0.f);
            addDefault(duckReleaseId, defaultDuckRelease);
        }
        activeProgram.store(jlimit(0, factoryProgramCount() - 1, int(tree.getProperty("program", 0))),
                            std::memory_order_relaxed);
        state.replaceState(tree);
    }

    void prepareToPlay(double sampleRate, int) override
    {
        rate = std::max(1000., sampleRate);
        if (kind != Kind::crusher)
            for (auto& line : delays) line.prepare(int(std::ceil(rate * .055)));
        for (auto& smoother : smooth) smoother.reset(rate, .02);
        bypassWet.reset(rate, bypassFadeSeconds);
        stereoPhaseRamp.reset(rate, .02);
        wetCutRamp.reset(rate, .02);
        wetCutBlend.reset(rate, .02);
        wetWidthRamp.reset(rate, .025);
        widthAnchorCoefficient.reset(rate, .025);
        widthAnchorMix.reset(rate, .025);
        crossFeedbackRamp.reset(rate, .02);
        duckDepth.reset(rate, .02);
        duckFall.reset(rate, .02);
        duckRise = float(std::exp(-1. / (.0035 * rate)));
        phaseFadeLength = std::max(1, roundToInt(.028 * rate));
        for (size_t i = 0; i < wave.size(); ++i) wave[i] = std::sin(tau * float(i) / float(wave.size()));
        reset();
        ready = true;
    }
    void releaseResources() override { ready = false; reset(); }
    void reset() override
    {
        for (auto& delay : delays) delay.clear();
        low1 = {}; low2 = {}; high1 = {}; high2 = {};
        wetFilters = {};
        widthAnchorLowState = 0.f;
        duckEnvelope = 0.f;
        held = {};
        phase = 0.;
        clock = 1.;
        transport = {};
        lastDivision = 0;
        priorPhase = priorIncrement = lastIncrement = 0.;
        phaseFade = 0;
        hadAnchor = queueAnchor = false;
        starting = true;
    }

    void processBlock(AudioBuffer<float>& audio, MidiBuffer&) override { render(audio, false); }
    void processBlockBypassed(AudioBuffer<float>& audio, MidiBuffer&) override { render(audio, true); }

    const Kind kind;
    AudioProcessorValueTreeState state;

  private:
    void render(AudioBuffer<float>& audio, bool bypass)
    {
        ScopedNoDenormals noDenormals;
        if (!ready || audio.getNumSamples() == 0) return;
        const auto channels = std::min(2, audio.getNumChannels());
        if (channels < 1) return;
        const auto active = bypass ? 0.f : 1.f;
        if (starting) bypassWet.setCurrentAndTargetValue(active);
        else bypassWet.setTargetValue(active);
        // Keep the effect clock and audio history current under host bypass.
        if (kind == Kind::crusher) crush(audio, channels);
        else modulate(audio, channels);
        starting = false;
    }
    void setParameter(const char* id, float next)
    {
        if (auto* parameter = state.getParameter(id))
            parameter->setValueNotifyingHost(parameter->convertTo0to1(next));
    }
    void target(size_t index, float value)
    {
        if (starting) smooth[index].setCurrentAndTargetValue(value);
        else smooth[index].setTargetValue(value);
    }
    float value(size_t n) const noexcept { return raw[n]->load(std::memory_order_relaxed); }
    float coefficient(float hz) const noexcept { return 1.f - std::exp(-tau * std::min(hz, float(rate * .47)) / float(rate)); }
    void updateWetCutoff()
    {
        const auto hz = wetCutoff->load(std::memory_order_relaxed);
        const bool enabled = std::isfinite(hz) && hz > 0.f;
        if (enabled)
        {
            const auto tangent = float(std::tan(MathConstants<double>::pi *
                std::min<double>(jlimit(wetCutMinimum, wetCutMaximum, hz), rate * .45) / rate));
            if (starting || wetCutBlend.getCurrentValue() == 0.f)
            {
                wetFilters = {};
                wetCutRamp.setCurrentAndTargetValue(tangent);
            }
            else
                wetCutRamp.setTargetValue(tangent);
        }
        if (starting)
            wetCutBlend.setCurrentAndTargetValue(enabled ? 1.f : 0.f);
        else
            wetCutBlend.setTargetValue(enabled ? 1.f : 0.f);
    }
    void updateWidthAnchor()
    {
        const auto hz = widthAnchor->load(std::memory_order_relaxed);
        const bool enabled = std::isfinite(hz) && hz > 0.f;
        if (enabled)
        {
            const auto frequency = std::min<double>(jlimit(wetCutMinimum, wetCutMaximum, hz), rate * .45);
            const auto g = std::tan(MathConstants<double>::pi * frequency / rate);
            const auto coefficient = float(g / (1. + g));
            if (starting || widthAnchorMix.getCurrentValue() == 0.f)
            {
                widthAnchorLowState = 0.f;
                widthAnchorCoefficient.setCurrentAndTargetValue(coefficient);
            }
            else widthAnchorCoefficient.setTargetValue(coefficient);
        }
        if (starting) widthAnchorMix.setCurrentAndTargetValue(enabled ? 1.f : 0.f);
        else widthAnchorMix.setTargetValue(enabled ? 1.f : 0.f);
    }
    float lowerWetSide(float input) noexcept
    {
        // The complementary upper side is input minus this TPT low-pass.
        // Adding only its width delta keeps the low side at its original gain.
        const auto change = (input - widthAnchorLowState) * widthAnchorCoefficient.getNextValue();
        const auto low = widthAnchorLowState + change;
        widthAnchorLowState = low + change;
        return low;
    }
    float lfo(double phaseAt, double offset) const noexcept
    {
        const double cycle = phaseAt + offset;
        const float at = float((cycle - std::floor(cycle)) * double(wave.size()));
        const int left = int(at);
        const auto a = wave[size_t(left) & (wave.size() - 1)];
        const auto b = wave[size_t(left + 1) & (wave.size() - 1)];
        return a + (at - float(left)) * (b - a);
    }
    static float blend(float dry, float wet, float mix, float trim, float active) noexcept
    {
        if (active == 0.f) return dry;
        const auto effected = mix == 0.f ? dry * trim : mix == 1.f ? wet * trim : (dry + mix * (wet - dry)) * trim;
        return active == 1.f ? effected : dry + active * (effected - dry);
    }
    static float flangerWrite(float input, float tap, float feedback) noexcept
    {
        const auto regenerative = feedback * tap;
        return input + regenerative / (1.f + .35f * std::abs(regenerative));
    }
    void reanchor(double aligned) noexcept
    {
        if (std::abs(std::remainder(aligned - phase, 1.)) > 1.e-7)
        {
            priorPhase = phase;
            priorIncrement = lastIncrement;
            phaseFade = phaseFadeLength;
        }
        phase = aligned;
        queueAnchor = false;
    }
    void modulate(AudioBuffer<float>& audio, int channels)
    {
        const bool chorus = kind == Kind::chorus;
        const float samplesPerMs = float(rate * .001);
        const int division = roundToInt(syncDivision->load(std::memory_order_relaxed));
        double syncedIncrement = 0., tempoGrowth = 1.;
        double aligned = 0.;
        bool anchored = false;
        if (division != 0)
        {
            if (lastDivision == 0) transport = {};
            const double predicted = transport.nextBeat;
            const double priorPeriod = transport.period(lastDivision);
            auto* host = getPlayHead();
            const auto position = host ? host->getPosition() : Optional<AudioPlayHead::PositionInfo>{};
            transport.update(position, audio.getNumSamples(), rate);
            const double period = transport.period(division);
            if (phaseLock->load(std::memory_order_relaxed) >= .5f && transport.grid)
            {
                const auto tempo = position->getBpm();
                anchored = tempo && std::isfinite(*tempo) && *tempo > 0.;
            }
            if (anchored)
            {
                const auto origin = division == vectorClock::Clock::barDivision ? transport.bar : 0.;
                const auto cycle = (transport.beat - origin) / period;
                aligned = cycle - std::floor(cycle);
                if (starting) phase = aligned;
                else if (!hadAnchor || lastDivision != division || transport.discontinuity ||
                         (division == vectorClock::Clock::barDivision && transport.meterChanged) ||
                         std::abs(std::remainder(aligned - phase, 1.)) > .0005)
                    queueAnchor = true;
                else if (!queueAnchor) phase = aligned;
            }
            // Legacy sync keeps the sweep running through transport jumps.
            else if (lastDivision == division && period == priorPeriod && transport.grid && !transport.discontinuity)
            {
                const double correction = transport.beat - predicted;
                if (std::abs(correction) > 1.e-9)
                {
                    phase += correction / period;
                    phase -= std::floor(phase);
                }
            }
            syncedIncrement = transport.beatsPerSample / period;
            if (transport.slope != 0.)
            {
                const auto exponent = transport.slope / (60. * rate);
                tempoGrowth = std::exp(exponent);
                syncedIncrement *= std::expm1(exponent) / exponent;
            }
        }
        if (!anchored) queueAnchor = false;
        hadAnchor = anchored;
        lastDivision = division;
        target(0, float(value(0) / rate));
        target(1, value(1) * samplesPerMs);
        target(2, value(2) * samplesPerMs);
        target(3, value(3) * (alternateStereo->load(std::memory_order_relaxed) >= .5f ? .005f : .0025f));
        target(4, chorus ? coefficient(value(4)) : value(4) * .01f);
        target(5, chorus ? coefficient(value(5)) : (value(5) >= .5f ? -1.f : 1.f));
        target(6, value(6) * .01f);
        target(7, Decibels::decibelsToGain(value(7)));
        const auto degrees = stereoPhase->load(std::memory_order_relaxed);
        const auto cycles = std::isfinite(degrees) ? double(jlimit(-180.f, 180.f, degrees)) / 360. : 0.;
        if (starting) stereoPhaseRamp.setCurrentAndTargetValue(cycles);
        else stereoPhaseRamp.setTargetValue(cycles + std::round(stereoPhaseRamp.getCurrentValue() - cycles));
        if (wetCutoff) updateWetCutoff();
        const bool stereoFeedback = crossFeedback != nullptr && channels == 2;
        if (stereoFeedback)
        {
            const auto percent = crossFeedback->load(std::memory_order_relaxed);
            const auto amount = std::isfinite(percent) ? jlimit(0.f, 100.f, percent) / 100.f : 0.f;
            if (starting) crossFeedbackRamp.setCurrentAndTargetValue(amount);
            else crossFeedbackRamp.setTargetValue(amount);
        }
        const bool shapeStereoWet = wetWidth != nullptr && channels == 2;
        if (shapeStereoWet)
        {
            const auto percent = wetWidth->load(std::memory_order_relaxed);
            const auto width = std::isfinite(percent) ? jlimit(0.f, 150.f, percent) / 100.f : 1.f;
            if (starting) wetWidthRamp.setCurrentAndTargetValue(width);
            else wetWidthRamp.setTargetValue(width);
            updateWidthAnchor();
        }
        const auto requestedDuck = wetDuck ? wetDuck->load(std::memory_order_relaxed) : 0.f;
        const auto duckTarget = std::isfinite(requestedDuck) ? jlimit(0.f,18.f,requestedDuck) : 0.f;
        const bool ducking = wetDuck && (duckTarget > 0.f || (!starting && duckDepth.getCurrentValue() > 0.f));
        if (ducking)
        {
            const auto requestedTime = duckRelease->load(std::memory_order_relaxed);
            const auto milliseconds = std::isfinite(requestedTime) ? jlimit(30.f,600.f,requestedTime) : defaultDuckRelease;
            const auto recovery = float(std::exp(-1. / (.001 * milliseconds * rate)));
            if (starting)
            {
                duckDepth.setCurrentAndTargetValue(duckTarget);
                duckFall.setCurrentAndTargetValue(recovery);
            }
            else
            {
                if (duckDepth.getCurrentValue() == 0.f)
                {
                    duckFall.setCurrentAndTargetValue(recovery);
                    duckEnvelope = 0.f;
                }
                else duckFall.setTargetValue(recovery);
                duckDepth.setTargetValue(duckTarget);
            }
        }
        else if (wetDuck)
        {
            duckDepth.setCurrentAndTargetValue(0.f);
            duckEnvelope = 0.f;
        }
        const float feedbackHigh = coefficient(7600.f), feedbackLow = coefficient(55.f);
        for (int i = 0; i < audio.getNumSamples(); ++i)
        {
            // Keep an active fade continuous on repeated seeks. The latest anchor
            // takes over as soon as that fade ends, even within a host block.
            if (queueAnchor && phaseFade == 0) reanchor(aligned);
            const float progress = phaseFade == 0 ? 1.f : 1.f - float(phaseFade) / float(phaseFadeLength);
            const float fade = progress * progress * (3.f - 2.f * progress);
            const auto freeIncrement = smooth[0].getNextValue(), depth = smooth[1].getNextValue();
            const auto centre = smooth[2].getNextValue(), spread = smooth[3].getNextValue();
            const auto fourth = smooth[4].getNextValue(), fifth = smooth[5].getNextValue();
            const auto mix = smooth[6].getNextValue(), trim = smooth[7].getNextValue();
            const auto active = bypassWet.getNextValue();
            const auto cut = wetCutoff ? wetCutBlend.getNextValue() : 0.f;
            const auto g = cut > 0.f ? wetCutRamp.getNextValue() : 0.f;
            const auto integrator = cut > 0.f ? 1.f / (1.f + g * (g + butterworthDamping)) : 0.f;
            const auto feed = g * integrator, corner = g * feed;
            auto offsetCycles = stereoPhaseRamp.getNextValue();
            if (offsetCycles > .5 || offsetCycles < -.5) offsetCycles -= std::round(offsetCycles);
            const auto width = shapeStereoWet ? wetWidthRamp.getNextValue() : 1.f;
            const auto anchorAmount = shapeStereoWet ? widthAnchorMix.getNextValue() : 0.f;
            const auto crossAmount = stereoFeedback ? crossFeedbackRamp.getNextValue() : 0.f;
            const auto cross = fourth != 0.f ? crossAmount : 0.f;
            float wetGain = 1.f;
            if (ducking)
            {
                const auto level = [](float sample) { return std::isfinite(sample) ? std::abs(sample) : 0.f; };
                const auto peak = channels > 1
                    ? std::max(level(audio.getSample(0,i)),level(audio.getSample(1,i))) : level(audio.getSample(0,i));
                const auto release = duckFall.getNextValue();
                const auto pole = peak > duckEnvelope ? duckRise : release;
                duckEnvelope = peak + pole * (duckEnvelope - peak);
                const auto amount = duckDepth.getNextValue();
                if (amount > 0.f && duckEnvelope > quietDuckLevel)
                {
                    const auto x = jlimit(0.f,1.f,(duckEnvelope - quietDuckLevel) / (.32f - quietDuckLevel));
                    wetGain = Decibels::decibelsToGain(-amount * x * x * (3.f - 2.f * x));
                }
            }
            // Apply a common gain after wet stereo processing so the dry, taps and side filter stay unchanged.
            const auto ducked = [wetGain](float wet) { return wetGain == 1.f ? wet : wetGain * wet; };
            std::array<float, 2> inputs{}, feedbackTaps{};
            float wetLeft = 0.f;
            for (int c = 0; c < channels; ++c)
            {
                auto& line = delays[size_t(c)];
                auto* plane = audio.getWritePointer(c);
                const float dry = plane[i];
                const float input = std::isfinite(dry) ? dry : 0.f;
                const double side = c == 0 ? 0. : double(spread) + offsetCycles;
                const auto tap = [&](float delay, float travel, double offset)
                {
                    const auto current = line.delayed(std::max(3.f, delay + travel * lfo(phase, offset)));
                    if (phaseFade == 0) return current;
                    const auto prior = line.delayed(std::max(3.f, delay + travel * lfo(priorPhase, offset)));
                    return prior + fade * (current - prior);
                };
                float wet = 0.f;
                if (chorus)
                {
                    wet = .39f * tap(centre, depth, side) +
                          .34f * tap(centre + 2.1f * samplesPerMs, depth * .78f, side + .331) +
                          .27f * tap(centre - 1.4f * samplesPerMs, depth * .64f, side + .701);
                    line.push(input);
                    wet -= low1[size_t(c)].process(wet, fourth);
                    wet -= low2[size_t(c)].process(wet, fourth);
                    wet = high1[size_t(c)].process(high2[size_t(c)].process(wet, fifth), fifth);
                }
                else
                {
                    const float travel = std::min(depth, std::max(0.f, centre - 3.f));
                    wet = tap(centre, travel, side);
                    const float filtered = high1[size_t(c)].process(wet - low1[size_t(c)].process(wet, feedbackLow), feedbackHigh);
                    if (cross == 0.f)
                        line.push(flangerWrite(input, filtered, fourth));
                    else
                    {
                        inputs[size_t(c)] = input;
                        feedbackTaps[size_t(c)] = filtered;
                    }
                    if (cut > 0.f)
                        wet -= cut * wetFilters[size_t(c)].removed(wet, integrator, feed, corner);
                    wet *= fifth;
                }
                if (width == 1.f && anchorAmount == 0.f)
                    plane[i] = blend(dry, ducked(wet), mix, trim, active);
                else if (c == 0)
                    wetLeft = wet;
                else
                {
                    auto* left = audio.getWritePointer(0);
                    const auto originalSide = .5f * wetLeft - .5f * wet;
                    const auto lowSide = anchorAmount > 0.f ? lowerWetSide(originalSide) : 0.f;
                    if (width == 1.f)
                    {
                        left[i] = blend(left[i], ducked(wetLeft), mix, trim, active);
                        plane[i] = blend(dry, ducked(wet), mix, trim, active);
                    }
                    else
                    {
                        const auto mid = .5f * wetLeft + .5f * wet;
                        const auto side = anchorAmount > 0.f
                            ? originalSide + (width - 1.f) * (originalSide - anchorAmount * lowSide)
                            : originalSide * width;
                        left[i] = blend(left[i], ducked(mid + side), mix, trim, active);
                        plane[i] = blend(dry, ducked(mid - side), mix, trim, active);
                    }
                }
            }
            if (cross > 0.f)
            {
                // Read both taps before writing either line. Convex routing keeps
                // the feedback reduction and polarity independent of the stereo mix.
                for (size_t c = 0; c < 2; ++c)
                {
                    const auto self = feedbackTaps[c], other = feedbackTaps[1 - c];
                    const auto tap = cross == 1.f || self == other
                        ? other : (1.f - cross) * self + cross * other;
                    delays[c].push(flangerWrite(inputs[c], tap, fourth));
                }
            }
            lastIncrement = division == 0 ? double(freeIncrement) : syncedIncrement;
            phase += lastIncrement;
            if (phase >= 1.) phase -= 1.;
            if (phaseFade > 0)
            {
                priorPhase += priorIncrement;
                if (priorPhase >= 1.) priorPhase -= 1.;
                --phaseFade;
            }
            if (anchored)
            {
                aligned += syncedIncrement;
                if (aligned >= 1.) aligned -= 1.;
            }
            syncedIncrement *= tempoGrowth;
        }
    }

    void crush(AudioBuffer<float>& audio, int channels)
    {
        const auto depth = jlimit(3, 24, roundToInt(value(0)));
        const auto steps = float(1u << (depth - 1));
        target(1, float(std::min(rate, double(value(1))) / rate));
        target(2, Decibels::decibelsToGain(value(2)));
        target(3, value(3) >= 22000.f ? 1.f : coefficient(value(3)));
        target(4, value(4) * .01f);
        target(5, Decibels::decibelsToGain(value(5)));
        target(6, value(6) * .01f);
        target(7, coefficient(float(.44 * std::min(rate, double(value(1))))));
        updateWetCutoff();
        for (int i = 0; i < audio.getNumSamples(); ++i)
        {
            const auto speed = smooth[1].getNextValue(), drive = smooth[2].getNextValue();
            const auto tone = smooth[3].getNextValue(), mix = smooth[4].getNextValue();
            const auto trim = smooth[5].getNextValue(), antialias = smooth[6].getNextValue();
            const auto active = bypassWet.getNextValue();
            const auto clockFilter = smooth[7].getNextValue();
            const auto cut = wetCutBlend.getNextValue();
            const auto g = cut > 0.f ? wetCutRamp.getNextValue() : 0.f;
            const auto integrator = cut > 0.f ? 1.f / (1.f + g * (g + butterworthDamping)) : 0.f;
            const auto feed = g * integrator, corner = g * feed;
            const bool hold = clock >= 1.;
            if (hold) clock -= std::floor(clock);
            for (int channel = 0; channel < channels; ++channel)
            {
                auto* plane = audio.getWritePointer(channel);
                const float dry = plane[i];
                const float input = std::isfinite(dry) ? dry : 0.f;
                const auto c = size_t(channel);
                const float limited = low2[c].process(low1[c].process(input, clockFilter), clockFilter);
                if (hold)
                {
                    const auto driven = jlimit(-1.f, 1.f, (input + antialias * (limited - input)) * drive);
                    held[c] = std::min(steps - 1.f, std::round(driven * steps)) / steps;
                }
                auto wet = high1[c].process(held[c], tone);
                if (cut > 0.f)
                    // Filter only the bit-depth, hold-rate and tone change so the original bass stays underneath.
                    wet -= cut * wetFilters[c].removed(wet - input, integrator, feed, corner);
                plane[i] = blend(dry, wet, mix, trim, active);
            }
            clock += speed;
        }
    }

    std::array<std::atomic<float>*, 8> raw{};
    std::atomic<float>* syncDivision = nullptr;
    std::atomic<float>* alternateStereo = nullptr;
    std::atomic<float>* phaseLock = nullptr;
    std::atomic<float>* stereoPhase = nullptr;
    std::atomic<float>* wetCutoff = nullptr;
    std::atomic<float>* wetWidth = nullptr;
    std::atomic<float>* wetDuck = nullptr;
    std::atomic<float>* duckRelease = nullptr;
    std::atomic<float>* widthAnchor = nullptr;
    std::atomic<float>* crossFeedback = nullptr;
    std::array<SmoothedValue<float>, 8> smooth;
    SmoothedValue<float> bypassWet;
    SmoothedValue<double> stereoPhaseRamp;
    SmoothedValue<float> wetCutRamp, wetCutBlend, wetWidthRamp;
    SmoothedValue<float> duckDepth, duckFall;
    float duckEnvelope = 0.f, duckRise = 0.f;
    SmoothedValue<float> widthAnchorCoefficient, widthAnchorMix;
    SmoothedValue<float> crossFeedbackRamp;
    std::array<DelayRing, 2> delays;
    std::array<Tone, 2> low1, low2, high1, high2;
    std::array<WetHighPass, 2> wetFilters{};
    float widthAnchorLowState = 0.f;
    std::array<float, 2> held{};
    std::array<float, 2048> wave{};
    std::atomic<int> activeProgram{0};
    double rate = 48000., phase = 0., clock = 1.;
    double priorPhase = 0., priorIncrement = 0., lastIncrement = 0.;
    vectorClock::Clock transport;
    int lastDivision = 0, phaseFade = 0, phaseFadeLength = 1;
    bool ready = false, starting = true, hadAnchor = false, queueAnchor = false;
};

class MotionEditor final : public AudioProcessorEditor
{
  public:
    explicit MotionEditor(MotionEffect& fx)
        : AudioProcessorEditor(fx), processor(fx), hasTempo(fx.kind != Kind::crusher),
          wetLabel(fx.kind == Kind::chorus ? "Wet width" : "Wet low cut"),
          fieldLabel(fx.kind == Kind::chorus ? widthAnchorLabel : crossFeedbackLabel)
    {
        const auto& defs = parameters(fx.kind);
        for (const auto& def : defs)
        {
            auto& parameter = *knobs.emplace_back(std::make_unique<Knob>(fx, def));
            addAndMakeVisible(parameter);
        }
        preset.setTitle("Factory preset");
        for (int i = 0; i < fx.factoryProgramCount(); ++i) preset.addItem(fx.factoryProgramName(i), i + 1);
        preset.setSelectedId(fx.currentFactoryProgram() + 1, dontSendNotification);
        preset.onChange = [this] { processor.selectFactoryProgram(preset.getSelectedId() - 1); };
        addAndMakeVisible(preset);
        if (hasTempo)
        {
            division.addItemList(vectorClock::divisions(), 1);
            division.setTitle("Rate division");
            division.setComponentID(syncId);
            division.setTooltip("Choose Free to use Rate in Hz, or one complete modulation cycle per selected note length.");
            alternate.setTitle("Alternate stereo");
            alternate.setComponentID(alternateId);
            alternate.setButtonText("Alternate stereo");
            alternate.setTooltip("Set Stereo spread to 100% and Stereo phase offset to zero for opposite sweeps.");
            locked.setTitle("Phase Lock");
            locked.setComponentID(phaseLockId);
            locked.setButtonText("Phase Lock");
            locked.setTooltip("Align the sweep to song position when a synced division and host transport are running.");
            stereoPhase.setTitle("Stereo phase offset");
            stereoPhase.setComponentID(stereoPhaseId);
            stereoPhase.setTooltip("Shift the right wet sweep relative to Stereo spread. Set spread to 0% to set the offset directly.");
            stereoPhase.setSliderStyle(Slider::LinearHorizontal);
            stereoPhase.setTextBoxStyle(Slider::TextBoxRight, false, 70, 20);
            stereoPhase.setTextValueSuffix(String::fromUTF8("°"));
            stereoPhase.setColour(Slider::trackColourId, Colour(0xff7ab6a7));
            stereoPhase.setColour(Slider::thumbColourId, Colour(0xffa4e0cd));
            addAndMakeVisible(division);
            addAndMakeVisible(alternate);
            addAndMakeVisible(locked);
            addAndMakeVisible(stereoPhase);
            divisionLink = std::make_unique<AudioProcessorValueTreeState::ComboBoxAttachment>(fx.state, syncId, division);
            alternateLink = std::make_unique<AudioProcessorValueTreeState::ButtonAttachment>(fx.state, alternateId, alternate);
            phaseLink = std::make_unique<AudioProcessorValueTreeState::ButtonAttachment>(fx.state, phaseLockId, locked);
            stereoPhaseLink = std::make_unique<AudioProcessorValueTreeState::SliderAttachment>(fx.state, stereoPhaseId, stereoPhase);
            division.onChange = [this] { refreshRate(); };
            refreshRate();
        }
        if (hasTempo)
        {
            const bool chorus = fx.kind == Kind::chorus;
            const auto* id = chorus ? wetWidthId : wetCutId;
            wetControl.setTitle(wetLabel);
            wetControl.setComponentID(id);
            wetControl.setTooltip(chorus ? "Set chorus stereo width. At 0%, the portion above the low anchor folds to mono."
                                         : "High-pass the audible wet tap after the feedback takeoff.");
            wetControl.setSliderStyle(Slider::LinearHorizontal);
            wetControl.setTextBoxStyle(Slider::TextBoxRight, false, 70, 20);
            wetControl.setColour(Slider::trackColourId, Colour(0xff7ab6a7));
            wetControl.setColour(Slider::thumbColourId, Colour(0xffa4e0cd));
            addAndMakeVisible(wetControl);
            wetControlLink = std::make_unique<AudioProcessorValueTreeState::SliderAttachment>(fx.state, id, wetControl);
            if (chorus) wetControl.setTextValueSuffix(" %");
            wetControl.setDoubleClickReturnValue(true, chorus ? 100. : 0.);
        }
        if (hasTempo)
        {
            const bool chorus = fx.kind == Kind::chorus;
            const auto* id = chorus ? widthAnchorId : crossFeedbackId;
            fieldControl.setTitle(fieldLabel);
            fieldControl.setComponentID(id);
            fieldControl.setTooltip(chorus ? "Keep the original low-frequency wet stereo image. Wet width acts above this cutoff."
                                           : "Blend each delay's feedback toward the other stereo channel. At 100%, each repeat feeds the opposite delay.");
            fieldControl.setSliderStyle(Slider::LinearHorizontal);
            fieldControl.setTextBoxStyle(Slider::TextBoxRight, false, 70, 20);
            fieldControl.setColour(Slider::trackColourId, Colour(0xff7ab6a7));
            fieldControl.setColour(Slider::thumbColourId, Colour(0xffa4e0cd));
            addAndMakeVisible(fieldControl);
            fieldControlLink = std::make_unique<AudioProcessorValueTreeState::SliderAttachment>(fx.state, id, fieldControl);
            fieldControl.setDoubleClickReturnValue(true, 0.);
            fieldControl.updateText();
        }
        if (fx.kind == Kind::chorus)
        {
            const auto addDuck = [&](Slider& slider,const char* id,const char* tooltip)
            {
                slider.setTitle(fx.state.getParameter(id)->getName(80));
                slider.setComponentID(id);
                slider.setTooltip(tooltip);
                slider.setSliderStyle(Slider::LinearHorizontal);
                slider.setTextBoxStyle(Slider::TextBoxRight,false,63,20);
                slider.setColour(Slider::trackColourId,Colour(0xff7ab6a7));
                slider.setColour(Slider::thumbColourId,Colour(0xffa4e0cd));
                addAndMakeVisible(slider);
                return std::make_unique<AudioProcessorValueTreeState::SliderAttachment>(fx.state,id,slider);
            };
            duckLink = addDuck(duckControl,wetDuckId,"Lower the chorus on strong incoming notes. This acts on the wet signal in both speakers.");
            duckReleaseLink = addDuck(duckReleaseControl,duckReleaseId,"Set how quickly the stereo chorus returns after a hit.");
            duckControl.setDoubleClickReturnValue(true,0.);
            duckReleaseControl.setDoubleClickReturnValue(true,defaultDuckRelease);
            duckReleaseControl.setTextValueSuffix(" ms");
        }
        const int duckSpace = fx.kind == Kind::chorus ? 26 : 0;
        setResizable(true, true);
        setResizeLimits(hasTempo ? 490 : 435, hasTempo ? 394 + duckSpace : 305, 950, hasTempo ? 584 + duckSpace : 530);
        setSize(588, hasTempo ? 445 + duckSpace : 349);
    }
    void resized() override
    {
        auto r = getLocalBounds().reduced(14);
        auto head = r.removeFromTop(55);
        preset.setBounds(head.removeFromRight(jmin(168, getWidth() / 3)).withSizeKeepingCentre(jmin(168, getWidth() / 3), 29));
        r.removeFromTop(8);
        if (hasTempo)
        {
            const bool chorus = processor.kind == Kind::chorus;
            timing = r.removeFromTop(chorus ? 146 : 120).reduced(4, 3);
            auto controls = timing.reduced(11, 4);
            auto rateControls = controls.removeFromTop(28);
            timingLabel = rateControls.removeFromLeft(91);
            division.setBounds(rateControls.removeFromLeft(101));
            rateControls.removeFromLeft(9);
            alternate.setBounds(rateControls.removeFromLeft(131));
            locked.setBounds(rateControls.removeFromLeft(96));
            auto phaseControls = controls.removeFromTop(26);
            stereoPhaseLabel = phaseControls.removeFromLeft(133);
            stereoPhase.setBounds(phaseControls.withTrimmedLeft(3));
            auto wetControls = controls.removeFromTop(26);
            wetControlLabel = wetControls.removeFromLeft(133);
            wetControl.setBounds(wetControls.withTrimmedLeft(3));
            auto field = chorus ? controls.removeFromTop(26) : controls;
            fieldControlLabel = field.removeFromLeft(133);
            fieldControl.setBounds(field.withTrimmedLeft(3));
            if (chorus)
            {
                auto depth = controls.removeFromLeft(controls.getWidth() / 2).withTrimmedRight(8);
                duckLabel = depth.removeFromLeft(77);
                duckControl.setBounds(depth);
                duckReleaseLabel = controls.removeFromLeft(99);
                duckReleaseControl.setBounds(controls);
            }
            r.removeFromTop(4);
        }
        for (size_t i = 0; i < knobs.size();)
        {
            auto row = r.removeFromTop(r.getHeight() / (i == 0 ? 2 : 1));
            for (int col = 0; col < 4 && i < knobs.size(); ++col, ++i)
                knobs[i]->setBounds(row.removeFromLeft(row.getWidth() / (4 - col)).reduced(4));
        }
    }
    void paint(Graphics& g) override
    {
        g.fillAll(Colour(0xff14191d));
        g.setColour(Colour(0xff243038));
        g.fillRoundedRectangle(getLocalBounds().reduced(13).removeFromTop(57).toFloat(), 5.f);
        g.setColour(Colour(0xffe9f1ee));
        g.setFont(brand::font(23.f, true));
        g.drawFittedText(processor.getName(), {24, 22, getWidth() - 216, 33}, Justification::centredLeft, 1);
        if (hasTempo)
        {
            g.setColour(Colour(0xff212a30));
            g.fillRoundedRectangle(timing.toFloat(), 5.f);
            g.setColour(Colour(0xffcee2df));
            g.setFont(brand::font(13.f, true));
            g.drawFittedText("Rate division", timingLabel, Justification::centredLeft, 1);
            g.drawFittedText("Stereo phase offset", stereoPhaseLabel, Justification::centredLeft, 1);
            g.drawFittedText(wetLabel, wetControlLabel, Justification::centredLeft, 1);
            g.drawFittedText(fieldLabel, fieldControlLabel, Justification::centredLeft, 1);
            if (processor.kind == Kind::chorus)
            {
                g.drawFittedText("Wet duck", duckLabel, Justification::centredLeft, 1);
                g.drawFittedText("Duck release", duckReleaseLabel, Justification::centredLeft, 1);
            }
        }
    }
    int getControlParameterIndex(Component& component) override
    {
        if (auto* parameter = processor.state.getParameter(component.getComponentID()))
            return parameter->getParameterIndex();
        return -1;
    }

  private:
    void refreshRate()
    {
        const bool free = division.getSelectedId() <= 1;
        knobs.front()->setEnabled(free);
        locked.setEnabled(!free);
    }

    struct Knob final : Component
    {
        Knob(MotionEffect& fx, const Parameter& p) : label(p.label), isToggle(p.type == Type::toggle)
        {
            if (isToggle)
            {
                toggle.setButtonText("Invert");
                toggle.setTitle(label);
                toggle.setComponentID(p.id);
                addAndMakeVisible(toggle);
                buttonLink = std::make_unique<AudioProcessorValueTreeState::ButtonAttachment>(fx.state, p.id, toggle);
            }
            else
            {
                slider.setTitle(label);
                slider.setComponentID(p.id);
                slider.setSliderStyle(Slider::RotaryHorizontalVerticalDrag);
                slider.setTextBoxStyle(Slider::TextBoxBelow, false, 73, 20);
                slider.setColour(Slider::rotarySliderFillColourId, Colour(0xffa4e0cd));
                slider.setColour(Slider::rotarySliderOutlineColourId, Colour(0xff40545a));
                slider.setColour(Slider::textBoxTextColourId, Colour(0xffe9f1ee));
                slider.setColour(Slider::textBoxOutlineColourId, Colour(0xff34434a));
                slider.setColour(Slider::textBoxBackgroundColourId, Colour(0xff171e23));
                if (p.id != lowProtectId)
                    slider.setTextValueSuffix(String(p.unit).isEmpty() ? String{} : " " + String(p.unit));
                addAndMakeVisible(slider);
                sliderLink = std::make_unique<AudioProcessorValueTreeState::SliderAttachment>(fx.state, p.id, slider);
                if (p.id == lowProtectId)
                {
                    slider.setTooltip("Reduce crushing below this frequency. Off crushes the full signal.");
                    slider.setDoubleClickReturnValue(true, 0.);
                }
            }
        }
        void resized() override
        {
            auto interior = getLocalBounds().reduced(3).withTrimmedTop(22);
            if (isToggle) toggle.setBounds(interior.withSizeKeepingCentre(jmin(interior.getWidth(), 72), 30));
            else slider.setBounds(interior);
        }
        void paint(Graphics& g) override
        {
            g.setColour(Colour(0xff212a30));
            g.fillRoundedRectangle(getLocalBounds().toFloat(), 5.f);
            g.setColour(Colour(0xffcee2df).withAlpha(isEnabled() ? 1.f : .48f));
            g.setFont(brand::font(13.f, true));
            g.drawFittedText(label, getLocalBounds().reduced(3).removeFromTop(19), Justification::centred, 1);
        }
        String label;
        bool isToggle;
        Slider slider;
        ToggleButton toggle;
        std::unique_ptr<AudioProcessorValueTreeState::SliderAttachment> sliderLink;
        std::unique_ptr<AudioProcessorValueTreeState::ButtonAttachment> buttonLink;
    };
    MotionEffect& processor;
    const bool hasTempo;
    const String wetLabel, fieldLabel;
    ComboBox preset, division;
    ToggleButton alternate, locked;
    Slider stereoPhase, wetControl, fieldControl, duckControl, duckReleaseControl;
    TooltipWindow tooltips{this};
    Rectangle<int> timing, timingLabel, stereoPhaseLabel, wetControlLabel, fieldControlLabel, duckLabel, duckReleaseLabel;
    std::unique_ptr<AudioProcessorValueTreeState::ComboBoxAttachment> divisionLink;
    std::unique_ptr<AudioProcessorValueTreeState::ButtonAttachment> alternateLink, phaseLink;
    std::unique_ptr<AudioProcessorValueTreeState::SliderAttachment> stereoPhaseLink, wetControlLink, fieldControlLink;
    std::unique_ptr<AudioProcessorValueTreeState::SliderAttachment> duckLink, duckReleaseLink;
    std::vector<std::unique_ptr<Knob>> knobs;
};

AudioProcessorEditor* MotionEffect::createEditor() { return new MotionEditor(*this); }
}

std::unique_ptr<AudioProcessor> makeMotionEffect(MotionEffectKind kind)
{
    return std::make_unique<MotionEffect>(kind);
}
}
