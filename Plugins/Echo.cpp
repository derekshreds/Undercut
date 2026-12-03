#include "Echo.h"
#include "VectorClock.h"
#include "../Source/UI/Theme.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <limits>
#include <vector>

namespace studio::devices
{
namespace
{
using namespace juce;
using Parameters = AudioProcessorValueTreeState;
constexpr double delayLimit = 8.;
constexpr float heldFeedback = .996f;
constexpr float heldSampleLimit = 16.f;
constexpr double holdFadeSeconds = .018;
constexpr double bypassFadeSeconds = .012;
constexpr float maximumTimedHoldGain = 1.f - .5f * std::numeric_limits<float>::epsilon();
constexpr float minDuckAttackMs = .5f, maxDuckAttackMs = 80.f, defaultDuckAttackMs = 6.f;
constexpr float maxBassMonoHz = 400.f;
constexpr float maxFeedbackLowPassHz = 18000.f;
constexpr float maxFeedbackHighPassHz = 1800.f;
constexpr float maxKeyLowPassHz = 6000.f;
constexpr float diffusionGain = .65f;
constexpr double diffusionTail = .26;
constexpr std::array<float, 3> diffusionCoefficients{.58f, -.53f, .49f};
constexpr std::array<std::array<double, 3>, 2> diffusionLengths{{{3.7, 7.1, 11.3}, {4.9, 8.9, 13.3}}};
constexpr const char* stateType = "EchoDelayState";
constexpr std::array<const char*, 12> divisions{
    "1/32", "1/16 T", "1/16", "1/8 T", "1/8", "1/8 D", "1/4 T", "1/4", "1/4 D", "1/2", "1/2 D", "1/1"};
constexpr std::array<double, divisions.size()> quarterBeats{.125, 1. / 6., .25, 1. / 3., .5, .75,
                                                            2. / 3., 1., 1.5, 2., 3., 4.};
constexpr std::array<double, 6> decayBeats{0., 1., 2., 4., 8., 16.};
constexpr std::array<const char*, 4> motionPeriods{"1/4", "1/2", "1 bar", "2 bars"};
constexpr int defaultMotionPeriod = 2;

enum Control { timeMs, sync, division, pingPong, feedback, lowCut, highCut, ducking, duckRelease, width, mix,
               dualClock, leftDivision, rightDivision, crossfeed, swing, hold, firstSide,
               dualFree, leftTimeMs, rightTimeMs, diffusion, duckSource, duckAttackMs, bassMonoHz,
               feedbackBalance, feedbackToneSpread, holdDecay, feedbackLowPass, diffusionMotion, diffusionPeriod,
               feedbackHighPass, pingPongStereoFeed, keyLowPass, feedbackDecay, count };
constexpr std::array<const char*, count> ids{"timeMs", "sync", "division", "pingPong", "feedback", "lowCut",
                                              "highCut", "ducking", "duckRelease", "width", "mix",
                                              "dualClock", "leftDivision", "rightDivision", "crossfeed", "swing", "hold", "firstSide",
                                              "dualFree", "leftTimeMs", "rightTimeMs", "diffusion", "duckSource", "duckAttackMs",
                                              "bassMonoHz", "feedbackBalance", "feedbackToneSpread", "holdDecay",
                                              "feedbackLowPassHz", "diffusionMotion", "diffusionMotionPeriod",
                                              "feedbackHighPassHz", "pingPongStereoFeed", "keyLowPassHz", "feedbackDecay"};

StringArray decayChoices(const char* first)
{
    return {first, "1 beat", "2 beats", "4 beats", "8 beats", "16 beats"};
}

StringArray motionChoices()
{
    StringArray values;
    for (const auto* period : motionPeriods) values.add(period);
    return values;
}

double decayDuration(float choice, double bpm) noexcept
{
    return 60. * decayBeats[size_t(jlimit(0, int(decayBeats.size()) - 1, roundToInt(choice)))] /
           jlimit(1., 1000., bpm);
}

float timedLoopGain(double delaySeconds, double duration) noexcept
{
    if (duration == 0.) return heldFeedback;
    // -60 dB in the selected time, measured by distance traveled in the loop.
    return std::min(maximumTimedHoldGain, float(std::exp(-6.907755278982137 * delaySeconds / duration)));
}

std::array<float, 2> feedbackGains(std::array<float, 2> gains, float balance) noexcept
{
    // Favor one side by attenuating the other so balance cannot increase regeneration.
    return {balance > 0.f ? gains[0] * (1.f - balance) : gains[0],
            balance < 0.f ? gains[1] * (1.f + balance) : gains[1]};
}

struct Program
{
    const char* name;
    std::array<float, count> controls;
    constexpr float value(Control id) const noexcept
    {
        return id == diffusionPeriod ? float(defaultMotionPeriod) : controls[id];
    }
};

constexpr Program programs[]{
    {"Dotted bounce", {375, 1, 5, 1, 36, 85, 6700, 5, 220, 100, 24, 0, 4, 5, 72, 50, 0, 0, 0, 250, 375, 0, 0, defaultDuckAttackMs, 0}},
    {"Dub dusk",      {500, 1, 7, 1, 64, 150, 2750, 7, 340, 100, 35, 0, 4, 5, 72, 50, 0, 0, 0, 250, 375, 0, 0, defaultDuckAttackMs, 0}},
    {"Vocal pocket",  {375, 1, 5, 1, 27, 138, 7200, 16, 260, 90, 23, 0, 4, 5, 72, 50, 0, 0, 0, 250, 375, 0, 0, defaultDuckAttackMs, 0}},
    {"Tape slap",     {112, 0, 4, 0, 18, 140, 4700, 1, 145, 74, 26, 0, 4, 5, 72, 50, 0, 0, 0, 250, 375, 0, 0, defaultDuckAttackMs, 0}},
    {"Quarter throw", {500, 1, 7, 1, 50, 160, 6400, 0, 210, 100, 100, 0, 4, 5, 72, 50, 0, 0, 0, 250, 375, 0, 0, defaultDuckAttackMs, 0}},
};

Parameters::ParameterLayout makeLayout()
{
    Parameters::ParameterLayout layout;
    auto knob = [&](Control id, const char* label, float low, float high, float step, float centre, const char* unit,
                    int version = 1) {
        NormalisableRange<float> range(low, high, step);
        if (centre > low && centre < high) range.setSkewForCentre(centre);
        layout.add(std::make_unique<AudioParameterFloat>(ParameterID{ids[id], version}, label, range,
                     programs[0].value(id), AudioParameterFloatAttributes{}.withLabel(unit)));
    };
    knob(timeMs, "Time", 1, 8000, .01f, 420, "ms");
    layout.add(std::make_unique<AudioParameterBool>(ParameterID{ids[sync], 1}, "Tempo sync", true));
    StringArray choices;
    for (const auto* value : divisions) choices.add(value);
    layout.add(std::make_unique<AudioParameterChoice>(ParameterID{ids[division], 1}, "Division", choices, 5));
    layout.add(std::make_unique<AudioParameterBool>(ParameterID{ids[pingPong], 1}, "Ping-pong", true));
    knob(feedback, "Feedback", 0, 92, .1f, 0, "%");
    knob(lowCut, "Low cut", 20, 1800, 1, 170, "Hz");
    knob(highCut, "High cut", 500, 22000, 1, 5800, "Hz");
    knob(ducking, "Ducking", 0, 24, .1f, 0, "dB");
    knob(duckRelease, "Duck release", 45, 1200, .1f, 235, "ms");
    knob(width, "Width", 0, 100, .1f, 0, "%");
    knob(mix, "Mix", 0, 100, .1f, 0, "%");
    layout.add(std::make_unique<AudioParameterBool>(ParameterID{ids[dualClock], 2}, "Dual clock", false));
    layout.add(std::make_unique<AudioParameterChoice>(ParameterID{ids[leftDivision], 2}, "Left division", choices, 4));
    layout.add(std::make_unique<AudioParameterChoice>(ParameterID{ids[rightDivision], 2}, "Right division", choices, 5));
    layout.add(std::make_unique<AudioParameterFloat>(ParameterID{ids[crossfeed], 2}, "Crossfeed",
        NormalisableRange<float>{0, 100, .1f}, programs[0].controls[crossfeed],
        AudioParameterFloatAttributes{}.withLabel("%")));
    layout.add(std::make_unique<AudioParameterFloat>(ParameterID{ids[swing], 3}, "Swing",
        NormalisableRange<float>{50.f, 75.f, .1f}, 50.f, AudioParameterFloatAttributes{}.withLabel("%")));
    layout.add(std::make_unique<AudioParameterBool>(ParameterID{ids[hold], 4}, "Hold", false));
    layout.add(std::make_unique<AudioParameterChoice>(ParameterID{ids[firstSide], 5}, "First repeat side",
        StringArray{"Left", "Right"}, 0));
    layout.add(std::make_unique<AudioParameterBool>(ParameterID{ids[dualFree], 6}, "Dual free time", false));
    knob(leftTimeMs, "Left time", 1, 8000, .01f, 420, "ms", 6);
    knob(rightTimeMs, "Right time", 1, 8000, .01f, 420, "ms", 6);
    knob(diffusion, "Diffusion", 0, 100, .1f, 0, "%", 7);
    layout.add(std::make_unique<AudioParameterChoice>(ParameterID{ids[duckSource], 8}, "Duck source",
        StringArray{"Input", "External"}, 0));
    knob(duckAttackMs, "Duck attack", minDuckAttackMs, maxDuckAttackMs, .1f, minDuckAttackMs, "ms", 9);
    layout.add(std::make_unique<AudioParameterFloat>(ParameterID{ids[bassMonoHz], 10}, "Bass mono",
        NormalisableRange<float>{0.f, maxBassMonoHz, 1.f}, 0.f,
        AudioParameterFloatAttributes{}.withLabel("Hz").withStringFromValueFunction(
            [](float hz, int) { return hz > 0.f ? String(roundToInt(hz)) : String("Off"); })));
    knob(feedbackBalance, "Feedback balance", -100, 100, .1f, 0, "%", 11);
    knob(feedbackToneSpread, "Tone spread", -100, 100, .1f, 0, "%", 11);
    layout.add(std::make_unique<AudioParameterChoice>(ParameterID{ids[holdDecay], 12}, "Hold decay",
        decayChoices("Sustain"), 0));
    const auto optionalCut = [&](Control id, const char* name, float maximum, float centre, int version) {
        NormalisableRange<float> range{0.f, maximum, 1.f};
        range.setSkewForCentre(centre);
        layout.add(std::make_unique<AudioParameterFloat>(ParameterID{ids[id], version}, name, range, 0.f,
            AudioParameterFloatAttributes{}.withLabel("Hz")
                .withStringFromValueFunction([](float hz, int) { return hz > 0.f ? String(roundToInt(hz)) + " Hz" : String("Off"); })
                .withValueFromStringFunction([](const String& s) {
                    return s.getFloatValue() * (s.containsIgnoreCase("kHz") ? 1000.f : 1.f);
                })));
    };
    optionalCut(feedbackLowPass, "Feedback low-pass", maxFeedbackLowPassHz, 3200.f, 13);
    // Quantize relative to zero so compilers that fuse multiply-add still land exactly on the Off detent.
    NormalisableRange<float> motionRange{-100.f, 100.f,
        [](float low, float high, float normalized) { return low + (high - low) * normalized; },
        [](float low, float high, float value) { return (value - low) / (high - low); },
        [](float low, float high, float value) { return jlimit(low, high, float(std::round(double(value) * 10.) / 10.)); }};
    motionRange.interval = .1f;
    layout.add(std::make_unique<AudioParameterFloat>(ParameterID{ids[diffusionMotion], 14}, "Diffusion motion",
        motionRange, 0.f, AudioParameterFloatAttributes{}.withLabel("%")));
    layout.add(std::make_unique<AudioParameterChoice>(ParameterID{ids[diffusionPeriod], 14}, "Motion period",
        motionChoices(), defaultMotionPeriod));
    optionalCut(feedbackHighPass, "Feedback high-pass", maxFeedbackHighPassHz, 180.f, 15);
    knob(pingPongStereoFeed, "Ping-pong stereo feed", 0, 100, .1f, 0, "%", 16);
    optionalCut(keyLowPass, "Key low-pass", maxKeyLowPassHz, 200.f, 17);
    layout.add(std::make_unique<AudioParameterChoice>(ParameterID{ids[feedbackDecay], 18}, "Feedback decay",
        decayChoices("Off"), 0));
    return layout;
}

// Position only the post-delay reflections. The direct repeat and the feedback rings keep their signal paths.
class ReflectionMotion
{
  public:
    using Position = Optional<AudioPlayHead::PositionInfo>;

    void reset(double sampleRate)
    {
        rate = sampleRate;
        depth.reset(rate, .024);
        depth.setCurrentAndTargetValue(0.f);
        fadeLength = jmax(1, roundToInt(.024 * rate));
        clock = {};
        phase = increment = 0.;
        previous = transitionStart = 0.f;
        remaining = 0;
        division = defaultMotionPeriod;
    }

    bool begin(const Position& position, int frames, double tempo, float amount, int period, bool initial)
    {
        if (initial) depth.setCurrentAndTargetValue(amount);
        else depth.setTargetValue(amount);
        if (atRest())
        {
            park();
            return false;
        }

        const bool running = clock.valid, wasOnGrid = clock.grid;
        if (!running) clock.bpm = jlimit(1., 999., tempo);
        clock.update(position, frames, rate);
        const int bars = period >= 2 ? period - 1 : 0;
        const double cycle = bars > 0 ? clock.barLength * bars : double(period + 1);
        if (clock.grid)
        {
            double origin = 0.;
            if (bars > 0)
            {
                const auto barCount = position->getBarCount();
                const auto index = barCount ? double(*barCount) : std::floor(clock.bar / clock.barLength + .00001);
                origin = clock.bar - std::fmod(index, double(bars)) * clock.barLength;
            }
            const auto target = (clock.beat - origin) / cycle;
            const auto aligned = target - std::floor(target);
            if (running && (!wasOnGrid || clock.discontinuity || period != division ||
                            (bars > 0 && clock.meterChanged)))
            {
                transitionStart = previous;
                remaining = fadeLength;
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
        return true;
    }

    float next() noexcept
    {
        if (!clock.valid) return 0.f;
        auto steer = depth.getNextValue() * float(std::sin(MathConstants<double>::twoPi * phase));
        if (remaining > 0)
        {
            const auto x = 1.f - float(remaining--) / float(fadeLength);
            steer = transitionStart + x * x * (3.f - 2.f * x) * (steer - transitionStart);
        }
        previous = steer;
        phase += increment;
        if (phase >= 1.) phase -= std::floor(phase);
        increment *= growth;
        // Retire the motion clock when its fade finishes, even inside a long callback.
        // The next automation change can begin before another idle callback arrives.
        if (atRest()) park();
        return steer;
    }

  private:
    bool atRest() const noexcept
    {
        return remaining == 0 && depth.getCurrentValue() == 0.f && depth.getTargetValue() == 0.f;
    }

    void park() noexcept
    {
        clock = {};
        phase = 0.;
        previous = 0.f;
    }

    vectorClock::Clock clock;
    SmoothedValue<float> depth;
    double rate = 48000., phase = 0., increment = 0., growth = 1.;
    float previous = 0.f, transitionStart = 0.f;
    int fadeLength = 1, remaining = 0, division = defaultMotionPeriod;
};

class EchoEditor;

class Echo final : public AudioProcessor
{
  public:
    Echo() : AudioProcessor(BusesProperties().withInput("Input", AudioChannelSet::stereo(), true)
                                              .withInput("Sidechain", AudioChannelSet::stereo(), false)
                                              .withOutput("Output", AudioChannelSet::stereo(), true)),
             state(*this, nullptr, stateType, makeLayout())
    {
        for (size_t i = 0; i < parameters.size(); ++i) parameters[i] = state.getRawParameterValue(ids[i]);
    }

    Parameters state;
    const String getName() const override { return "Echo Delay"; }
    bool acceptsMidi() const override { return false; }
    bool producesMidi() const override { return false; }
    bool isMidiEffect() const override { return false; }
    bool hasEditor() const override { return true; }
    AudioProcessorEditor* createEditor() override;

    bool isBusesLayoutSupported(const BusesLayout& layout) const override
    {
        if (layout.inputBuses.size() != 2 || layout.outputBuses.size() != 1) return false;
        const auto main = layout.getMainOutputChannelSet();
        const auto key = layout.getChannelSet(true, 1);
        return (main == AudioChannelSet::mono() || main == AudioChannelSet::stereo()) &&
               layout.getMainInputChannelSet() == main &&
               (key.isDisabled() || key == AudioChannelSet::mono() || key == AudioChannelSet::stereo());
    }

    double getTailLengthSeconds() const override
    {
        const bool held = value(hold) >= .5f;
        const auto bpm = displayedBpm.load(std::memory_order_relaxed);
        const auto decay = decayDuration(value(held ? holdDecay : feedbackDecay), bpm);
        // Sustain can outlive the host's finite sample counter at long divisions.
        if (held && decay == 0.) return std::numeric_limits<double>::infinity();
        const auto amount = jlimit(.001, .92, double(value(feedback)) / 100.);
        // Hosts can ask immediately after state recall or preparation. Include the
        // requested taps before the first callback and any longer head still fading out.
        const auto requested = previewSeconds(bpm);
        const auto longest = std::max({requested[0], requested[1], liveTapSeconds.load(std::memory_order_relaxed)});
        const auto echoTail = held ? longest + decay + holdFadeSeconds : decay > 0. ? longest + decay :
                              longest * (1. + std::log(.001) / std::log(amount));
        const auto cutoff = getMainBusNumOutputChannels() > 1 ? value(bassMonoHz) : 0.f;
        const auto bassTail = cutoff > 0.f ? std::log(1000.) * MathConstants<double>::sqrt2 /
                                              (MathConstants<double>::twoPi * cutoff) : 0.;
        const auto loopCut = value(feedbackLowPass);
        const auto loopFilterTail = !held && loopCut > 0.f
            ? std::log(1000.) / (MathConstants<double>::twoPi * std::max(1.f,loopCut)) : 0.;
        const auto loopBassCut = value(feedbackHighPass);
        const auto loopBassTail = !held && loopBassCut > 0.f
            ? std::log(1000.) * MathConstants<double>::sqrt2 / (MathConstants<double>::twoPi * loopBassCut) : 0.;
        return echoTail + (value(diffusion) > 0.f ? diffusionTail : 0.) + bassTail + loopFilterTail + loopBassTail;
    }
    int getNumPrograms() override { return int(std::size(programs)); }
    int getCurrentProgram() override { return program.load(std::memory_order_relaxed); }
    const String getProgramName(int index) override
    {
        return isPositiveAndBelow(index, getNumPrograms()) ? String(programs[index].name) : String{};
    }
    void changeProgramName(int, const String&) override {}
    void setCurrentProgram(int index) override
    {
        if (!isPositiveAndBelow(index, getNumPrograms())) return;
        for (size_t i = 0; i < ids.size(); ++i)
            if (auto* parameter = state.getParameter(ids[i]))
                parameter->setValueNotifyingHost(parameter->convertTo0to1(programs[index].value(Control(i))));
        program.store(index, std::memory_order_relaxed);
    }
    void getStateInformation(MemoryBlock& bytes) override
    {
        auto saved = state.copyState();
        saved.setProperty("program", getCurrentProgram(), nullptr);
        if (auto xml = saved.createXml()) copyXmlToBinary(*xml, bytes);
    }
    void setStateInformation(const void* bytes, int countBytes) override
    {
        if (auto xml = getXmlFromBinary(bytes, countBytes); xml && xml->hasTagName(stateType))
        {
            auto saved = ValueTree::fromXml(*xml);
            // Recall new controls at their neutral defaults in an older state.
            for (const auto control : {swing, hold, firstSide, dualFree, leftTimeMs, rightTimeMs, diffusion, duckSource,
                                       duckAttackMs, bassMonoHz, feedbackBalance, feedbackToneSpread, holdDecay,
                                       feedbackLowPass, diffusionMotion, diffusionPeriod, feedbackHighPass, pingPongStereoFeed,
                                       keyLowPass, feedbackDecay})
            {
                if (saved.getChildWithProperty("id", ids[control]).isValid()) continue;
                ValueTree neutral("PARAM");
                neutral.setProperty("id", ids[control], nullptr);
                neutral.setProperty("value", programs[0].value(control), nullptr);
                saved.appendChild(neutral, nullptr);
            }
            program.store(jlimit(0, getNumPrograms() - 1, int(saved.getProperty("program", 0))),
                          std::memory_order_relaxed);
            state.replaceState(saved);
        }
    }

    float value(Control control) const
    {
        const auto v = parameters[control]->load(std::memory_order_relaxed);
        return std::isfinite(v) ? v : programs[0].value(control);
    }

    void prepareToPlay(double newRate, int) override
    {
        rate = std::isfinite(newRate) ? jlimit(1000., 768000., newRate) : 48000.;
        minimumTapSeconds.store(1. / rate, std::memory_order_relaxed);
        ringSize = int(std::ceil(rate * delayLimit)) + 3;
        for (auto& buffer : ring) buffer.resize(size_t(ringSize));
        for (size_t channel = 0; channel < reflections.size(); ++channel)
            for (size_t tap = 0; tap < reflections[channel].size(); ++tap)
                reflections[channel][tap].memory.resize(size_t(jmax(1, roundToInt(diffusionLengths[channel][tap] * .001 * rate))));
        transitionLength = jmax(1, roundToInt(.024 * rate));
        reset();
    }
    void releaseResources() override {}
    void reset() override
    {
        for (auto& buffer : ring) std::fill(buffer.begin(), buffer.end(), 0.f);
        for (auto& channel : reflections)
            for (auto& tap : channel)
            {
                std::fill(tap.memory.begin(), tap.memory.end(), 0.f);
                tap.position = 0;
            }
        tone = {};
        feedbackMemory = {};
        loopBassFilter = {};
        duckKeyFilter = {};
        wetSideFilter = {};
        envelope = 0.f;
        cursor = 0;
        heads = {};
        liveTapSeconds.store(0., std::memory_order_relaxed);
        firstBlock = true;
        bypassWet.reset(rate, bypassFadeSeconds);
        for (auto* control : {&wet, &regen, &panMode, &side, &duck, &duckRise, &duckFall, &lowCoeff, &highCoeff,
                              &rightHighCoeff, &dualBlend, &cross, &holdBlend, &rightFirstBlend, &diffused,
                              &externalBlend, &bassMonoBlend, &regenBalance, &holdGain[0], &holdGain[1],
                              &feedbackFilterBlend, &feedbackFilterCoefficient, &loopBassBlend, &stereoFeed, &duckKeyBlend,
                              &timedFeedbackMix, &timedFeedbackGain[0], &timedFeedbackGain[1]})
            control->reset(rate, holdFadeSeconds);
        bassMonoPole.reset(rate, .018);
        loopBassPole.reset(rate, holdFadeSeconds);
        duckKeyPole.reset(rate, holdFadeSeconds);
        motion.reset(rate);
    }

    void processBlock(AudioBuffer<float>& buffer, MidiBuffer&) override { render(buffer, false); }
    void processBlockBypassed(AudioBuffer<float>& buffer, MidiBuffer&) override { render(buffer, true); }

    std::atomic<double> displayedBpm{120.};
    std::array<double,2> previewSeconds() const
    { return previewSeconds(displayedBpm.load(std::memory_order_relaxed)); }

  private:
    struct ToneFilter
    {
        float bass = 0.f, treble = 0.f;
        float process(float sample, float low, float high)
        {
            bass += low * (sample - bass);
            const auto lifted = sample - bass;
            treble += high * (lifted - treble);
            return treble;
        }
    };

    struct TwoPole
    {
        double bandState = 0., lowState = 0.;

        template<bool lowPass = false>
        float process(float signal, double g) noexcept
        {
            constexpr auto damping = MathConstants<double>::sqrt2;
            // Two trapezoidal integrators give a Butterworth response with zero latency.
            const auto high = (signal - (g + damping) * bandState - lowState) / (1. + g * (g + damping));
            const auto band = bandState + g * high;
            const auto low = lowState + g * band;
            bandState = band + g * high;
            lowState = low + g * band;
            return float(lowPass ? low : high);
        }
    };

    struct DelayHead
    {
        double delay = 1., next = 1.;
        int transition = 0;
    };

    struct DiffusionTap
    {
        std::vector<float> memory;
        size_t position = 0;

        void process(float gain, float& direct, float& late) noexcept
        {
            const auto source = direct + late;
            // Factor the allpass feedthrough out of the output so this branch adds
            // only delayed energy and the main echo supplies the initial transient.
            late = memory[position] - gain * late;
            direct *= -gain;
            memory[position] = source + gain * (direct + late);
            if (++position == memory.size()) position = 0;
        }
    };

    float reflect(size_t channel, float direct) noexcept
    {
        float late = 0.f;
        for (size_t tap = 0; tap < reflections[channel].size(); ++tap)
            reflections[channel][tap].process(diffusionCoefficients[tap], direct, late);
        return late;
    }

    bool startsOnRight(bool dual, bool alternating) const
    {
        return !dual && alternating && value(firstSide) >= .5f;
    }

    std::array<double,2> previewSeconds(double bpm) const
    {
        const bool dual = value(dualClock) >= .5f;
        const bool alternating = getMainBusNumOutputChannels() > 1 && value(pingPong) >= .5f;
        return delaysFor(bpm, dual, alternating, startsOnRight(dual, alternating),
                         minimumTapSeconds.load(std::memory_order_relaxed));
    }

    std::array<double,2> delaysFor(double bpm, bool dual, bool alternating, bool startRight, double minimum) const
    {
        const auto synced = [&](Control id) {
            const auto index = jlimit(0, int(quarterBeats.size()) - 1, roundToInt(value(id)));
            return jlimit(minimum, delayLimit, 60. * quarterBeats[size_t(index)] / bpm);
        };
        if (dual)
        {
            if (value(dualFree) >= .5f)
                return {jlimit(minimum, delayLimit, value(leftTimeMs) * .001),
                        jlimit(minimum, delayLimit, value(rightTimeMs) * .001)};
            return {synced(leftDivision), synced(rightDivision)};
        }
        const auto clocked = value(sync) >= .5f;
        const auto seconds = clocked ? synced(division) : jlimit(minimum, delayLimit, value(timeMs) * .001);
        if (alternating && clocked)
        {
            const auto longShare = jlimit(50., 75., double(value(swing)));
            if (longShare > 50.)
            {
                // Transfer time between the two heads, keeping the pair exactly
                // two divisions long even at the delay memory limits.
                const auto skew = std::min({seconds * ((longShare-50.) * .02),
                                            seconds - minimum, delayLimit - seconds});
                const double shortInterval = seconds - skew, longInterval = seconds + skew;
                return startRight ? std::array<double,2>{longInterval, shortInterval}
                                  : std::array<double,2>{shortInterval, longInterval};
            }
        }
        return {seconds, seconds};
    }

    float coefficient(float hz) const
    {
        return float(1. - std::exp(-MathConstants<double>::twoPi * jlimit(1., rate * .45, double(hz)) / rate));
    }

    float read(int channel, double samples) const
    {
        const auto steps = int(samples);
        const auto fraction = float(samples - steps);
        int first = cursor - steps;
        if (first < 0) first += ringSize;
        const int second = first == 0 ? ringSize - 1 : first - 1;
        const auto& memory = ring[size_t(channel)];
        return memory[size_t(first)] + fraction * (memory[size_t(second)] - memory[size_t(first)]);
    }

    float heldTap(int channel, double samples) const
    {
        int index = cursor - roundToInt(samples);
        if (index < 0) index += ringSize;
        const auto sample = ring[size_t(channel)][size_t(index)];
        return std::isfinite(sample) ? jlimit(-heldSampleLimit, heldSampleLimit, sample) : 0.f;
    }

    float tap(int channel, double wanted, float low, float high, bool holding, float& loop)
    {
        auto& head = heads[size_t(channel)];
        if (head.transition == 0 && std::abs(wanted - head.delay) > .01)
        {
            head.next = wanted;
            head.transition = transitionLength;
        }
        const float a = read(channel, head.delay);
        if (holding) loop = heldTap(channel, head.delay);
        float b = a;
        float fade = 0.f;
        if (head.transition > 0)
        {
            b = read(channel, head.next);
            fade = 1.f - float(head.transition) / float(transitionLength);
            if (holding) loop += fade * (heldTap(channel, head.next) - loop);
            if (--head.transition == 0) head.delay = head.next;
        }
        return tone[size_t(channel)].process(a + fade * (b - a), low, high);
    }

    static float blend(float from, float to, float amount) noexcept
    {
        return amount >= 1.f ? to : from + amount * (to - from);
    }

    static float keyMagnitude(float sample) noexcept
    {
        return std::isfinite(sample) ? std::abs(sample) : 0.f;
    }

    void render(AudioBuffer<float>& buffer, bool bypass)
    {
        ScopedNoDenormals noDenormals;
        const int mainChannels = getMainBusNumOutputChannels();
        if (ringSize == 0 || mainChannels == 0 || buffer.getNumChannels() < mainChannels || buffer.getNumSamples() == 0) return;
        auto main = getBusBuffer(buffer, false, 0);
        const bool stereo = mainChannels > 1;
        auto* left = main.getWritePointer(0);
        auto* right = stereo ? main.getWritePointer(1) : nullptr;
        const float* keyLeft = nullptr;
        const float* keyRight = nullptr;
        const auto keyChannels = getChannelCountOfBus(true, 1);
        if (keyChannels > 0 && buffer.getNumChannels() >= getTotalNumInputChannels())
        {
            auto key = getBusBuffer(buffer, true, 1);
            keyLeft = key.getReadPointer(0);
            if (keyChannels > 1) keyRight = key.getReadPointer(1);
        }
        double bpm = displayedBpm.load(std::memory_order_relaxed);
        const auto* head = getPlayHead();
        const auto position = head ? head->getPosition() : ReflectionMotion::Position{};
        if (position)
            if (const auto tempo = position->getBpm(); tempo && std::isfinite(*tempo) && *tempo > 0.)
                bpm = *tempo;
        const bool dual = value(dualClock) >= .5f;
        const bool alternating = stereo && value(pingPong) >= .5f;
        const bool startRight = startsOnRight(dual, alternating);
        const auto seconds = delaysFor(bpm, dual, alternating, startRight, 1. / rate);
        displayedBpm.store(bpm, std::memory_order_relaxed);
        const std::array<double,2> wanted{seconds[0] * rate, seconds[1] * rate};

        auto smooth = [&](auto& control, auto amount) {
            if (firstBlock) control.setCurrentAndTargetValue(amount);
            else control.setTargetValue(amount);
        };
        // Keep the delay rings and the sidechain running while the host bypasses the output.
        smooth(bypassWet, bypass ? 0.f : 1.f);
        smooth(wet, jlimit(0.f, 1.f, value(mix) * .01f));
        smooth(regen, jlimit(0.f, .92f, value(feedback) * .01f));
        smooth(panMode, alternating ? 1.f : 0.f);
        smooth(side, jlimit(0.f, 1.f, value(width) * .01f));
        smooth(duck, jlimit(0.f, 24.f, value(ducking)));
        smooth(duckRise, float(std::exp(-1. / (jlimit(minDuckAttackMs, maxDuckAttackMs, value(duckAttackMs)) * .001 * rate))));
        smooth(duckFall, float(std::exp(-1. / (jlimit(45.f, 1200.f, value(duckRelease)) * .001 * rate))));
        smooth(lowCoeff, coefficient(value(lowCut)));
        const auto baseHigh = value(highCut);
        const auto toneSpread = stereo ? jlimit(-1.f, 1.f, value(feedbackToneSpread) * .01f) : 0.f;
        if (toneSpread == 0.f)
        {
            const auto high = coefficient(baseHigh);
            smooth(highCoeff, high);
            smooth(rightHighCoeff, high);
        }
        else
        {
            const auto ratio = std::exp2(toneSpread);
            smooth(highCoeff, coefficient(baseHigh / ratio));
            smooth(rightHighCoeff, coefficient(baseHigh * ratio));
        }
        smooth(regenBalance, stereo ? jlimit(-1.f, 1.f, value(feedbackBalance) * .01f) : 0.f);
        const auto requestedLoopCut = value(feedbackLowPass);
        const bool cutLoop = requestedLoopCut > 0.f;
        if (cutLoop)
        {
            const auto targetCoefficient = coefficient(jlimit(1.f,maxFeedbackLowPassHz,requestedLoopCut));
            if (firstBlock || feedbackFilterBlend.getCurrentValue() == 0.f)
            {
                feedbackMemory = {};
                feedbackFilterCoefficient.setCurrentAndTargetValue(targetCoefficient);
            }
            else
                feedbackFilterCoefficient.setTargetValue(targetCoefficient);
        }
        smooth(feedbackFilterBlend,cutLoop ? 1.f : 0.f);
        const bool runFeedbackFilter = cutLoop || feedbackFilterBlend.getCurrentValue() > 0.f;
        const auto loopBassCut = value(feedbackHighPass);
        if (loopBassCut > 0.f)
        {
            const auto hz = jlimit(1., .45 * rate, double(loopBassCut));
            const auto pole = std::tan(MathConstants<double>::pi * hz / rate);
            if (firstBlock || loopBassBlend.getCurrentValue() == 0.f)
            {
                loopBassFilter = {};
                loopBassPole.setCurrentAndTargetValue(pole);
            }
            else
                loopBassPole.setTargetValue(pole);
        }
        smooth(loopBassBlend, loopBassCut > 0.f ? 1.f : 0.f);
        const bool runLoopBassFilter = loopBassCut > 0.f || loopBassBlend.getCurrentValue() > 0.f;
        smooth(dualBlend, dual ? 1.f : 0.f);
        smooth(cross, jlimit(0.f, 1.f, value(crossfeed) * .01f));
        smooth(holdBlend, value(hold) >= .5f ? 1.f : 0.f);
        const auto decay = decayDuration(value(holdDecay), bpm);
        for (size_t c = 0; c < holdGain.size(); ++c)
            smooth(holdGain[c], timedLoopGain(roundToInt(wanted[c]) / rate, decay));
        const auto normalDecay = decayDuration(value(feedbackDecay), bpm);
        const bool wasTimed = timedFeedbackMix.getCurrentValue() > 0.f;
        smooth(timedFeedbackMix, normalDecay > 0. ? 1.f : 0.f);
        const bool useTimedFeedback = normalDecay > 0. || wasTimed;
        if (normalDecay > 0.)
            for (size_t c = 0; c < seconds.size(); ++c)
            {
                const auto target = timedLoopGain(seconds[c], normalDecay);
                if (wasTimed) smooth(timedFeedbackGain[c], target);
                else timedFeedbackGain[c].setCurrentAndTargetValue(target);
            }
        smooth(rightFirstBlend, startRight ? 1.f : 0.f);
        smooth(stereoFeed, stereo ? jlimit(0.f, 1.f, value(pingPongStereoFeed) * .01f) : 0.f);
        smooth(diffused, jlimit(0.f, 1.f, value(diffusion) * .01f) * diffusionGain);
        const auto motionDepth = jlimit(-1.f, 1.f, .01f * value(diffusionMotion));
        const auto period = jlimit(0, int(motionPeriods.size()) - 1, roundToInt(value(diffusionPeriod)));
        const bool moving = stereo && motion.begin(position, buffer.getNumSamples(), bpm, motionDepth, period, firstBlock);
        smooth(externalBlend, value(duckSource) >= .5f ? 1.f : 0.f);
        const auto keyCutoff = value(keyLowPass);
        if (keyCutoff > 0.f)
        {
            const auto hz = jlimit(1., .45 * rate, double(keyCutoff));
            const auto pole = std::tan(MathConstants<double>::pi * hz / rate);
            if (firstBlock || duckKeyBlend.getCurrentValue() == 0.f)
            {
                duckKeyFilter = {};
                duckKeyPole.setCurrentAndTargetValue(pole);
            }
            else
                duckKeyPole.setTargetValue(pole);
        }
        smooth(duckKeyBlend, keyCutoff > 0.f ? 1.f : 0.f);
        const bool filterKey = keyCutoff > 0.f || duckKeyBlend.getCurrentValue() > 0.f;
        const auto cutoff = jlimit(0.f, maxBassMonoHz, value(bassMonoHz));
        smooth(bassMonoBlend, cutoff > 0.f ? 1.f : 0.f);
        if (cutoff > 0.f || firstBlock)
        {
            const auto hz = cutoff > 0.f ? cutoff : 160.f;
            smooth(bassMonoPole, std::tan(MathConstants<double>::pi * hz / rate));
        }
        if (firstBlock)
        {
            heads[0] = {wanted[0], wanted[0], 0};
            heads[1] = {wanted[1], wanted[1], 0};
            firstBlock = false;
        }
        const bool readBoth = stereo || dual || dualBlend.isSmoothing();

        for (int i = 0; i < buffer.getNumSamples(); ++i)
        {
            const float inL = std::isfinite(left[i]) ? left[i] : 0.f;
            const float inR = stereo && std::isfinite(right[i]) ? right[i] : stereo ? 0.f : inL;
            const auto low = lowCoeff.getNextValue(), high = highCoeff.getNextValue();
            const auto rightHigh = rightHighCoeff.getNextValue();
            const float held = holdBlend.getNextValue();
            const float holdLeft = holdGain[0].getNextValue(), holdRight = holdGain[1].getNextValue();
            float loopL = 0.f, loopR = 0.f;
            const float echoL = tap(0, wanted[0], low, high, held > 0.f, loopL);
            const float echoR = readBoth ? tap(1, wanted[1], low, rightHigh, held > 0.f, loopR) : echoL;
            if (!readBoth) loopR = loopL;
            auto feedL = echoL, feedR = echoR;
            if (runFeedbackFilter)
            {
                const auto blendAmount = feedbackFilterBlend.getNextValue();
                const auto step = feedbackFilterCoefficient.getNextValue();
                const auto filter = [&](size_t channel,float sample) {
                    auto& memory = feedbackMemory[channel];
                    memory += step * (sample-memory);
                    return blendAmount == 0.f ? sample : blend(sample,memory,blendAmount);
                };
                feedL = filter(0,echoL);
                feedR = readBoth ? filter(1,echoR) : feedL;
                if (!readBoth) feedbackMemory[1] = feedbackMemory[0];
            }
            if (runLoopBassFilter)
            {
                const auto amount = loopBassBlend.getNextValue();
                const auto pole = loopBassPole.getNextValue();
                if (amount > 0.f)
                {
                    feedL = blend(feedL, loopBassFilter[0].process(feedL, pole), amount);
                    feedR = readBoth ? blend(feedR, loopBassFilter[1].process(feedR, pole), amount) : feedL;
                    if (!readBoth) loopBassFilter[1] = loopBassFilter[0];
                }
            }

            const float ping = panMode.getNextValue(), feedbackGain = regen.getNextValue();
            std::array<float,2> feedbackLevels{feedbackGain, feedbackGain};
            if (useTimedFeedback)
            {
                // The destination delay is the time before this feedback contribution is heard again.
                const auto amount = timedFeedbackMix.getNextValue();
                for (size_t c = 0; c < feedbackLevels.size(); ++c)
                    feedbackLevels[c] = blend(feedbackGain, timedFeedbackGain[c].getNextValue(), amount);
            }
            const auto gains = feedbackGains(feedbackLevels, regenBalance.getNextValue());
            const float dualAmount = dualBlend.getNextValue(), crossAmount = cross.getNextValue();
            const float centre = inL * .5f + inR * .5f;
            auto pulse = std::max(std::abs(inL), std::abs(inR));
            const auto external = externalBlend.getNextValue();
            auto key = external > 0.f && keyLeft
                ? std::max(keyMagnitude(keyLeft[i]), keyRight ? keyMagnitude(keyRight[i]) : 0.f) : 0.f;
            if (filterKey)
            {
                const auto pole = duckKeyPole.getNextValue();
                const auto amount = duckKeyBlend.getNextValue();
                const auto filteredInput = std::max(std::abs(duckKeyFilter[0].process<true>(inL, pole)),
                                                     std::abs(duckKeyFilter[1].process<true>(inR, pole)));
                pulse = blend(pulse, filteredInput, amount);
                const float keyL = keyLeft && std::isfinite(keyLeft[i]) ? keyLeft[i] : 0.f;
                const float keyR = keyRight && std::isfinite(keyRight[i]) ? keyRight[i] : 0.f;
                const auto filteredExternal = std::max(std::abs(duckKeyFilter[2].process<true>(keyL, pole)),
                                                        std::abs(duckKeyFilter[3].process<true>(keyR, pole)));
                if (keyLeft) key = blend(key, filteredExternal, amount);
            }
            if (held > 0.f) pulse *= 1.f - held;
            if (external > 0.f)
                pulse = blend(pulse, key, external);
            const auto attack = duckRise.getNextValue(), release = duckFall.getNextValue();
            const float attackOrRelease = pulse > envelope ? attack : release;
            envelope = pulse + attackOrRelease * (envelope - pulse);
            const auto active = envelope / (envelope + .11f);
            const float envelopeDepth = duck.getNextValue();
            const float gain = envelopeDepth == 0.f ? 1.f : std::exp(-.11512925465f * envelopeDepth * active);

            float legacyL = inL + ping * (centre - inL) + gains[0] * (feedL + ping * (feedR - feedL));
            float legacyR = stereo ? inR * (1.f - ping) + gains[1] * (feedR + ping * (feedL - feedR)) : legacyL;
            const float rightFirst = rightFirstBlend.getNextValue();
            if (stereo && rightFirst > 0.f)
            {
                // Fade only the entry side. The existing tail stays in its rings and
                // the tap crossfades handle any change in the two swing intervals.
                const float mirroredL = inL * (1.f - ping) + gains[0] * (feedL + ping * (feedR - feedL));
                const float mirroredR = inR + ping * (centre - inR) + gains[1] * (feedR + ping * (feedL - feedR));
                legacyL = blend(legacyL, mirroredL, rightFirst);
                legacyR = blend(legacyR, mirroredR, rightFirst);
            }
            const auto preserve = stereoFeed.getNextValue();
            if (preserve > 0.f && ping > 0.f && dualAmount < 1.f && held < 1.f && inL != inR)
            {
                // Keep the center on the chosen first speaker. The two rings
                // also receive the stereo difference before alternating sides.
                const auto difference = (inL * .5f - inR * .5f) * (ping * preserve);
                legacyL += difference;
                legacyR -= difference;
            }
            float nextL = legacyL, nextR = legacyR;
            if (dualAmount > 0.f)
            {
                const float dualL = inL + gains[0] * (feedL + crossAmount * (feedR - feedL));
                const float dualR = inR + gains[1] * (feedR + crossAmount * (feedL - feedR));
                nextL = dualAmount == 1.f ? dualL : legacyL + dualAmount * (dualL - legacyL);
                nextR = dualAmount == 1.f ? dualR : legacyR + dualAmount * (dualR - legacyR);
            }
            if (held > 0.f)
            {
                // Recycle the rounded, unfiltered read to avoid losing tone on every
                // pass. All routings are convex and feedback remains below unity.
                const bool sustain = holdLeft == heldFeedback && holdRight == heldFeedback;
                if (!sustain)
                {
                    // Weight each source by the time it spent in its own delay line
                    // before crossfeeding it to the other side.
                    loopL *= holdLeft;
                    loopR *= holdRight;
                }
                const auto loopLeft = blend(blend(loopL, loopR, ping), blend(loopL, loopR, crossAmount), dualAmount);
                const auto loopRight = blend(blend(loopR, loopL, ping), blend(loopR, loopL, crossAmount), dualAmount);
                nextL = blend(nextL, sustain ? heldFeedback * loopLeft : loopLeft, held);
                nextR = blend(nextR, sustain ? heldFeedback * loopRight : loopRight, held);
            }
            ring[0][size_t(cursor)] = nextL;
            ring[1][size_t(cursor)] = nextR;
            if (++cursor == ringSize) cursor = 0;

            const float spread = side.getNextValue(), mixAmount = wet.getNextValue();
            const float amount = bypassWet.getNextValue() * mixAmount;
            const float reflectionBlend = diffused.getNextValue();
            const float lateL = reflect(0, echoL), lateR = reflect(1, echoR);
            const float wetMid = (echoL + echoR) * .5f;
            if (stereo)
            {
                const float steer = moving ? motion.next() : 0.f;
                const float wetSide = (echoL - echoR) * .5f * spread;
                float wetL = wetMid + wetSide, wetR = wetMid - wetSide;
                if (reflectionBlend > 0.f)
                {
                    const float reflectionMid = (lateL + lateR) * .5f;
                    auto reflectionSide = (lateL - lateR) * .5f * spread;
                    if (steer != 0.f)
                        reflectionSide = (1.f - std::abs(steer)) * reflectionSide + steer * reflectionMid * spread;
                    wetL += reflectionBlend * (reflectionMid + reflectionSide);
                    wetR += reflectionBlend * (reflectionMid - reflectionSide);
                }
                const auto stereoSide = (wetL - wetR) * .5f;
                const auto filteredSide = wetSideFilter.process(stereoSide, bassMonoPole.getNextValue());
                const auto monoAmount = bassMonoBlend.getNextValue();
                if (monoAmount > 0.f)
                {
                    const auto correction = (filteredSide - stereoSide) * monoAmount;
                    wetL += correction;
                    wetR -= correction;
                }
                left[i] = inL * (1.f - amount) + wetL * gain * amount;
                right[i] = inR * (1.f - amount) + wetR * gain * amount;
            }
            else
            {
                auto mono = dualAmount == 1.f ? wetMid : echoL + dualAmount * (wetMid - echoL);
                if (reflectionBlend > 0.f) mono += reflectionBlend * ((lateL + lateR) * .5f);
                left[i] = inL * (1.f - amount) + mono * gain * amount;
            }
        }
        if (!readBoth) heads[1] = heads[0];
        const auto extent = [](const DelayHead& head) {
            return head.transition > 0 ? std::max(head.delay, head.next) : head.delay;
        };
        liveTapSeconds.store(std::max(extent(heads[0]), extent(heads[1])) / rate, std::memory_order_relaxed);
    }

    std::array<std::atomic<float>*, count> parameters{};
    std::array<std::vector<float>, 2> ring;
    std::array<ToneFilter, 2> tone;
    TwoPole wetSideFilter;
    std::array<TwoPole, 2> loopBassFilter;
    std::array<TwoPole, 4> duckKeyFilter;
    std::array<DelayHead, 2> heads;
    std::array<std::array<DiffusionTap, diffusionCoefficients.size()>, 2> reflections;
    ReflectionMotion motion;
    SmoothedValue<float> bypassWet;
    SmoothedValue<float> wet, regen, panMode, side, duck, duckRise, duckFall, lowCoeff, highCoeff, dualBlend, cross,
        rightHighCoeff, holdBlend, rightFirstBlend, diffused, externalBlend, bassMonoBlend, regenBalance;
    SmoothedValue<float> feedbackFilterBlend, feedbackFilterCoefficient, loopBassBlend, stereoFeed, duckKeyBlend, timedFeedbackMix;
    std::array<SmoothedValue<float>, 2> holdGain, timedFeedbackGain;
    std::array<float,2> feedbackMemory{};
    SmoothedValue<double> bassMonoPole, loopBassPole, duckKeyPole;
    std::atomic<int> program{0};
    std::atomic<double> minimumTapSeconds{1. / 48000.}, liveTapSeconds{0.};
    int ringSize = 0, cursor = 0, transitionLength = 0;
    float envelope = 0.f;
    double rate = 48000.;
    bool firstBlock = true;
};

class EchoEditor final : public AudioProcessorEditor, private Timer
{
    class Knob final : public Component
    {
      public:
        Knob(Echo& processor, Control id, String label, String unit, Colour accent)
            : name(std::move(label)), link(processor.state, ids[id], slider)
        {
            slider.setTitle(name);
            slider.setSliderStyle(Slider::RotaryHorizontalVerticalDrag);
            slider.setTextBoxStyle(Slider::TextBoxBelow, false, 75, 21);
            if (id == bassMonoHz)
            {
                slider.textFromValueFunction = [](double hz) { return hz > 0. ? String(roundToInt(hz)) + " Hz" : String("Off"); };
                slider.updateText();
                slider.setTooltip("Center bass below this cutoff in the wet repeats. Turn to zero for Off.");
            }
            else
            {
                slider.setTextValueSuffix(" " + unit);
            }
            slider.setColour(Slider::rotarySliderFillColourId, accent);
            slider.setColour(Slider::rotarySliderOutlineColourId, ui::line);
            slider.setColour(Slider::thumbColourId, ui::text);
            slider.setColour(Slider::textBoxTextColourId, ui::text);
            slider.setColour(Slider::textBoxBackgroundColourId, Colour(0xff101723));
            slider.setColour(Slider::textBoxOutlineColourId, ui::line);
            if (const auto* p = processor.state.getParameter(ids[id]))
                slider.setDoubleClickReturnValue(true, p->convertFrom0to1(p->getDefaultValue()));
            if (id == duckAttackMs)
                slider.setTooltip("How quickly the selected source lowers the wet repeats. A longer attack lets their onsets through.");
            addAndMakeVisible(slider);
        }
        void paint(Graphics& g) override
        {
            ui::label(g, name, getLocalBounds().removeFromTop(20), 13.f, isEnabled() ? ui::text : ui::quiet,
                      true, Justification::centred);
        }
        void resized() override { slider.setBounds(getLocalBounds().withTrimmedTop(20).reduced(7, 0)); }
      private:
        String name;
        Slider slider;
        Parameters::SliderAttachment link;
    };

  public:
    explicit EchoEditor(Echo& processor)
        : AudioProcessorEditor(processor), effect(processor)
    {
        setOpaque(true);
        for (auto* box : {&programMenu, &subdivision, &leftMenu, &rightMenu, &firstMenu, &duckSourceMenu,
                          &holdDecayMenu, &motionPeriodMenu, &feedbackDecayMenu})
        {
            box->setColour(ComboBox::backgroundColourId, Colour(0xff172130));
            box->setColour(ComboBox::outlineColourId, ui::line);
            box->setColour(ComboBox::textColourId, ui::text);
            addAndMakeVisible(*box);
        }
        programMenu.setTitle("Echo Delay factory preset");
        for (int i = 0; i < effect.getNumPrograms(); ++i) programMenu.addItem(effect.getProgramName(i), i + 1);
        programMenu.onChange = [this] { effect.setCurrentProgram(programMenu.getSelectedId() - 1); };
        subdivision.setTitle("Note division");
        leftMenu.setTitle("Left note division");
        rightMenu.setTitle("Right note division");
        for (int i = 0; i < int(divisions.size()); ++i)
        {
            const auto* name = divisions[size_t(i)];
            subdivision.addItem(name, i+1);
            leftMenu.addItem("L  " + String(name), i+1);
            rightMenu.addItem("R  " + String(name), i+1);
        }
        divisionLink = std::make_unique<Parameters::ComboBoxAttachment>(effect.state, ids[division], subdivision);
        leftLink = std::make_unique<Parameters::ComboBoxAttachment>(effect.state, ids[leftDivision], leftMenu);
        rightLink = std::make_unique<Parameters::ComboBoxAttachment>(effect.state, ids[rightDivision], rightMenu);
        firstMenu.setTitle("First repeat side");
        firstMenu.setTooltip("Choose the first speaker in stereo ping-pong. The short swing interval always leads.");
        firstMenu.addItem("Left first", 1);
        firstMenu.addItem("Right first", 2);
        firstLink = std::make_unique<Parameters::ComboBoxAttachment>(effect.state, ids[firstSide], firstMenu);
        duckSourceMenu.setTitle("Duck source");
        duckSourceMenu.setTooltip("Choose the main input or the external Sidechain bus to duck the wet repeats.");
        duckSourceMenu.addItem("Input", 1);
        duckSourceMenu.addItem("External", 2);
        duckSourceLink = std::make_unique<Parameters::ComboBoxAttachment>(effect.state, ids[duckSource], duckSourceMenu);
        for (auto* button : {&clockSwitch, &pingSwitch, &dualSwitch, &dualFreeSwitch, &holdSwitch})
        {
            button->setColour(ToggleButton::textColourId, ui::text);
            button->setColour(ToggleButton::tickColourId, ui::mint);
            addAndMakeVisible(*button);
        }
        clockLink = std::make_unique<Parameters::ButtonAttachment>(effect.state, ids[sync], clockSwitch);
        pingLink = std::make_unique<Parameters::ButtonAttachment>(effect.state, ids[pingPong], pingSwitch);
        dualLink = std::make_unique<Parameters::ButtonAttachment>(effect.state, ids[dualClock], dualSwitch);
        dualFreeLink = std::make_unique<Parameters::ButtonAttachment>(effect.state, ids[dualFree], dualFreeSwitch);
        dualFreeSwitch.setTitle("Dual free time");
        dualFreeSwitch.setTooltip("Set the two Dual clock delays in milliseconds. Turn off to follow the host's note divisions.");
        holdLink = std::make_unique<Parameters::ButtonAttachment>(effect.state, ids[hold], holdSwitch);
        holdSwitch.setTitle("Hold");
        holdSwitch.setTooltip("Hold the current tail and stop feeding it with new input. Turn Hold off to resume normal feedback.");
        holdDecayMenu.setTitle("Hold decay");
        holdDecayMenu.setTooltip("Choose Sustain or the number of quarter-note beats for the held repeats to fade by 60 dB. "
                                 "Both clocks decay at the same rate in time.");
        holdDecayMenu.addItemList(decayChoices("Sustain"), 1);
        holdDecayLink = std::make_unique<Parameters::ComboBoxAttachment>(effect.state, ids[holdDecay], holdDecayMenu);
        feedbackDecayMenu.setTitle("Feedback decay");
        feedbackDecayMenu.setTooltip("Set the normal repeats to fade by 60 dB in the selected number of beats. "
                                     "Off uses the Feedback percentage. Hold uses its own decay.");
        feedbackDecayMenu.addItemList(decayChoices("Off"), 1);
        feedbackDecayLink = std::make_unique<Parameters::ComboBoxAttachment>(effect.state, ids[feedbackDecay], feedbackDecayMenu);
        motionPeriodMenu.setTitle("Motion period");
        motionPeriodMenu.setTooltip("Set the time for a full sweep of the reflections. Bars follow the host's meter.");
        motionPeriodMenu.addItemList(motionChoices(), 1);
        motionPeriodLink = std::make_unique<Parameters::ComboBoxAttachment>(effect.state, ids[diffusionPeriod], motionPeriodMenu);
        crossSlider.setTitle("Crossfeed");
        crossSlider.setTooltip("At 0%, repeats stay on their starting side. At 100%, they switch sides after each repeat.");
        swingSlider.setTitle("Ping-pong swing");
        swingSlider.setTooltip("50% is straight. Higher values alternate a short interval on the first speaker and a long "
                               "interval on the other. Requires synced stereo ping-pong.");
        leftTime.setTitle("Left time");
        rightTime.setTitle("Right time");
        leftTime.setTooltip("Left delay time in milliseconds.");
        rightTime.setTooltip("Right delay time in milliseconds.");
        diffusionSlider.setTitle("Diffusion");
        diffusionSlider.setTooltip("Blend short reflections into the wet repeats.");
        motionSlider.setTitle("Diffusion motion");
        motionSlider.setTooltip("Move the reflections between speakers. Negative values reverse the sweep. Turn up Diffusion to hear it.");
        balanceSlider.setTitle("Feedback balance");
        balanceSlider.setTooltip("Favor the right or left in feedback. The first repeat and the Hold loop keep their level.");
        toneSpreadSlider.setTitle("Tone spread");
        toneSpreadSlider.setTooltip("Positive values brighten the right and darken the left. Negative values reverse the "
                                   "spread. At full amount the two high cuts are an octave above and below High cut.");
        stereoFeedSlider.setTitle("Ping-pong stereo feed");
        stereoFeedSlider.setTooltip("Carry the input's stereo difference into the ping-pong repeats. The center still starts on the chosen speaker.");
        for (auto* slider : {&crossSlider, &swingSlider, &leftTime, &rightTime, &diffusionSlider,
                             &balanceSlider, &toneSpreadSlider, &motionSlider, &stereoFeedSlider})
        {
            const bool milliseconds = slider == &leftTime || slider == &rightTime;
            slider->setSliderStyle(Slider::LinearHorizontal);
            slider->setTextBoxStyle(Slider::TextBoxRight, false, milliseconds ? 75 : 60, 22);
            slider->setTextValueSuffix(milliseconds ? " ms" : " %");
            slider->setColour(Slider::trackColourId, ui::mint);
            slider->setColour(Slider::textBoxTextColourId, ui::text);
            slider->setColour(Slider::textBoxOutlineColourId, ui::line);
            addAndMakeVisible(*slider);
        }
        crossLink = std::make_unique<Parameters::SliderAttachment>(effect.state, ids[crossfeed], crossSlider);
        swingLink = std::make_unique<Parameters::SliderAttachment>(effect.state, ids[swing], swingSlider);
        leftTimeLink = std::make_unique<Parameters::SliderAttachment>(effect.state, ids[leftTimeMs], leftTime);
        rightTimeLink = std::make_unique<Parameters::SliderAttachment>(effect.state, ids[rightTimeMs], rightTime);
        diffusionLink = std::make_unique<Parameters::SliderAttachment>(effect.state, ids[diffusion], diffusionSlider);
        motionLink = std::make_unique<Parameters::SliderAttachment>(effect.state, ids[diffusionMotion], motionSlider);
        balanceLink = std::make_unique<Parameters::SliderAttachment>(effect.state, ids[feedbackBalance], balanceSlider);
        toneSpreadLink = std::make_unique<Parameters::SliderAttachment>(effect.state, ids[feedbackToneSpread], toneSpreadSlider);
        stereoFeedLink = std::make_unique<Parameters::SliderAttachment>(effect.state, ids[pingPongStereoFeed], stereoFeedSlider);
        feedbackCutSlider.setTitle("Feedback low-pass");
        feedbackHighPassSlider.setTitle("Feedback high-pass");
        duckKeySlider.setTitle("Key low-pass");
        feedbackCutSlider.setTooltip("Filter the recirculating echoes. Low cut, High cut and Tone spread shape the first throw.");
        feedbackHighPassSlider.setTooltip("Remove lows from recirculating echoes while keeping the first throw's body. Hold preserves its captured loop.");
        duckKeySlider.setTooltip("Make the ducking detector follow the low frequencies of the chosen source. "
                                 "Try 180 Hz for the kick in a drum-bus key. Off uses the full detector bandwidth.");
        for (auto* slider : {&feedbackCutSlider, &feedbackHighPassSlider, &duckKeySlider})
        {
            slider->setSliderStyle(Slider::LinearHorizontal);
            slider->setTextBoxStyle(Slider::TextBoxRight, false, 77, 22);
            slider->setColour(Slider::trackColourId, ui::mint);
            slider->setColour(Slider::textBoxTextColourId, ui::text);
            slider->setColour(Slider::textBoxOutlineColourId, ui::line);
            addAndMakeVisible(*slider);
        }
        feedbackCutLink = std::make_unique<Parameters::SliderAttachment>(effect.state,ids[feedbackLowPass],feedbackCutSlider);
        feedbackHighPassLink = std::make_unique<Parameters::SliderAttachment>(effect.state, ids[feedbackHighPass], feedbackHighPassSlider);
        duckKeyLink = std::make_unique<Parameters::SliderAttachment>(effect.state, ids[keyLowPass], duckKeySlider);
        feedbackCutSlider.setDoubleClickReturnValue(true,0.);
        feedbackHighPassSlider.setDoubleClickReturnValue(true, 0.);
        duckKeySlider.setDoubleClickReturnValue(true, 0.);
        swingSlider.setDoubleClickReturnValue(true, 50.);
        leftTime.setDoubleClickReturnValue(true, programs[0].controls[leftTimeMs]);
        rightTime.setDoubleClickReturnValue(true, programs[0].controls[rightTimeMs]);
        diffusionSlider.setDoubleClickReturnValue(true, 0.);
        motionSlider.setDoubleClickReturnValue(true, 0.);
        balanceSlider.setDoubleClickReturnValue(true, 0.);
        toneSpreadSlider.setDoubleClickReturnValue(true, 0.);
        stereoFeedSlider.setDoubleClickReturnValue(true, 0.);
        constexpr Control controls[]{timeMs, feedback, lowCut, highCut, bassMonoHz, ducking, duckAttackMs, duckRelease, width, mix};
        constexpr const char* names[]{"Free time", "Feedback", "Low cut", "High cut", "Bass mono",
                                      "Ducking", "Duck attack", "Duck release", "Width", "Mix"};
        constexpr const char* suffix[]{"ms", "%", "Hz", "Hz", "Hz", "dB", "ms", "ms", "%", "%"};
        for (size_t i = 0; i < knobs.size(); ++i)
        {
            knobs[i] = std::make_unique<Knob>(effect, controls[i], names[i], suffix[i], i < 5 ? ui::mint : ui::accent);
            addAndMakeVisible(*knobs[i]);
        }
        setResizable(true, false);
        setResizeLimits(550, 545, 1000, 810);
        setSize(620, 569);
        timerCallback();
        startTimerHz(12);
    }

    int getControlParameterIndex(Component& control) override
    {
        if (&control == &holdSwitch || holdSwitch.isParentOf(&control))
            return effect.state.getParameter(ids[hold])->getParameterIndex();
        if (&control == &holdDecayMenu || holdDecayMenu.isParentOf(&control))
            return effect.state.getParameter(ids[holdDecay])->getParameterIndex();
        if (&control == &feedbackDecayMenu || feedbackDecayMenu.isParentOf(&control))
            return effect.state.getParameter(ids[feedbackDecay])->getParameterIndex();
        if (&control == &balanceSlider || balanceSlider.isParentOf(&control))
            return effect.state.getParameter(ids[feedbackBalance])->getParameterIndex();
        if (&control == &toneSpreadSlider || toneSpreadSlider.isParentOf(&control))
            return effect.state.getParameter(ids[feedbackToneSpread])->getParameterIndex();
        if (&control == &feedbackCutSlider || feedbackCutSlider.isParentOf(&control))
            return effect.state.getParameter(ids[feedbackLowPass])->getParameterIndex();
        if (&control == &feedbackHighPassSlider || feedbackHighPassSlider.isParentOf(&control))
            return effect.state.getParameter(ids[feedbackHighPass])->getParameterIndex();
        if (&control == &duckKeySlider || duckKeySlider.isParentOf(&control))
            return effect.state.getParameter(ids[keyLowPass])->getParameterIndex();
        if (&control == &motionSlider || motionSlider.isParentOf(&control))
            return effect.state.getParameter(ids[diffusionMotion])->getParameterIndex();
        if (&control == &motionPeriodMenu || motionPeriodMenu.isParentOf(&control))
            return effect.state.getParameter(ids[diffusionPeriod])->getParameterIndex();
        if (&control == &stereoFeedSlider || stereoFeedSlider.isParentOf(&control))
            return effect.state.getParameter(ids[pingPongStereoFeed])->getParameterIndex();
        return -1;
    }

    void paint(Graphics& g) override
    {
        g.fillAll(Colour(0xff111822));
        ui::label(g, "Echo Delay", {17, 8, getWidth() - 205, 32}, 25.f, ui::text, true);
        const auto seconds = effect.previewSeconds();
        const auto dual = dualSwitch.getToggleState();
        const bool freeDual = dual && dualFreeSwitch.getToggleState();
        const bool swung = !dual && seconds[0] != seconds[1];
        const bool synced = dual ? !freeDual : clockSwitch.getToggleState();
        auto timing = synced ? "Host " + String(effect.displayedBpm.load(), 1) + " BPM" : String("Free time");
        if (dual || swung)
            timing += "  /  L " + String(seconds[0] * 1000., 1) + " ms  /  R " + String(seconds[1] * 1000., 1) + " ms";
        else timing += "  /  " + String(seconds[0] * 1000., 1) + " ms";
        if (dual) ui::label(g, "Crossfeed", crossLabel, 12.f, ui::text);
        else ui::label(g, "Swing", swingLabel, 12.f, swingSlider.isEnabled() ? ui::text : ui::quiet);
        if (freeDual)
        {
            ui::label(g, "L", leftTimeLabel, 12.f, ui::dim);
            ui::label(g, "R", rightTimeLabel, 12.f, ui::dim);
        }
        ui::label(g, timing, timingReadout, 13.f, ui::dim);
        ui::label(g, "Duck source", duckSourceLabel, 12.f, ui::dim);
        ui::label(g, "Key low-pass", duckKeyLabel, 12.f, ui::dim);
        ui::label(g, "Feedback balance", balanceLabel, 12.f, balanceSlider.isEnabled() ? ui::text : ui::quiet);
        ui::label(g, "Tone spread", toneSpreadLabel, 12.f, toneSpreadSlider.isEnabled() ? ui::text : ui::quiet);
        ui::label(g, "Feedback low-pass", feedbackCutLabel, 12.f, ui::text);
        ui::label(g, "Feedback high-pass", feedbackHighPassLabel, 12.f, ui::text);
        ui::label(g, "Diffusion motion", motionLabel, 12.f, motionSlider.isEnabled() ? ui::text : ui::quiet);
        ui::label(g, "Motion period", motionPeriodLabel, 12.f, motionSlider.isEnabled() ? ui::text : ui::quiet);
        ui::label(g, "Stereo feed", stereoFeedLabel, 12.f, stereoFeedSlider.isEnabled() ? ui::text : ui::quiet);
        ui::label(g, "Feedback decay", feedbackDecayLabel, 12.f, ui::text);
        g.setColour(Colour(0xff0d141e));
        g.fillRoundedRectangle(pattern.toFloat(), 7.f);
        g.setColour(ui::line);
        g.drawRoundedRectangle(pattern.toFloat().reduced(.5f), 7.f, 1.f);
        auto grid = pattern.reduced(12, 5);
        const bool held = holdSwitch.getToggleState();
        auto patternTitle = grid.removeFromTop(21).withRight(diffusionLabel.getX());
        ui::label(g, held ? "Held" : "Repeats", patternTitle, 12.5f, held ? ui::mint : ui::dim);
        ui::label(g, "Diffusion", diffusionLabel, 12.f, ui::text);
        const int axis = grid.getCentreY();
        g.setColour(ui::line);
        g.drawHorizontalLine(axis, float(grid.getX()), float(grid.getRight()));
        const bool stereo = effect.getMainBusNumOutputChannels() > 1;
        const auto duration = decayDuration(effect.value(held ? holdDecay : feedbackDecay), effect.displayedBpm.load());
        const auto amount = held ? heldFeedback : effect.value(feedback) * .01f;
        const auto unbalanced = duration > 0.
            ? std::array<float, 2>{timedLoopGain(seconds[0], duration), timedLoopGain(seconds[1], duration)}
            : std::array<float, 2>{amount, amount};
        const auto gains = feedbackGains(unbalanced, stereo && !held ? effect.value(feedbackBalance) * .01f : 0.f);
        const bool ping = stereo && pingSwitch.getToggleState();
        if (dual || (stereo && !ping && gains[0] != gains[1]))
        {
            drawDualPattern(g, grid, seconds, gains, dual ? effect.value(crossfeed) * .01f : 0.f, held && duration > 0.);
            return;
        }
        if (ping)
        {
            auto legend = grid.removeFromLeft(14);
            ui::label(g, "L", legend.removeFromTop(legend.getHeight() / 2), 11.f, ui::dim);
            ui::label(g, "R", legend, 11.f, ui::dim);
        }
        const size_t first = ping && firstMenu.getSelectedId() == 2 ? 1u : 0u;
        const double fullPattern = 4. * seconds[first] + 3. * seconds[1 - first];
        double elapsed = 0.;
        float magnitude = 1.f;
        for (int repeat = 0; repeat < 8; ++repeat)
        {
            const bool onRight = ping && ((first + size_t(repeat + 1)) % 2 == 1);
            if (repeat > 1)
            {
                magnitude *= gains[size_t(held && duration > 0. && ping ? !onRight : onRight)];
                if (magnitude == 0.f) break;
            }
            const int x = grid.getX() + 5 + roundToInt(elapsed * (grid.getWidth() - 14) / fullPattern);
            const auto height = std::max(2, roundToInt(float(grid.getHeight() / 2 - 4) * magnitude));
            g.setColour(repeat == 0 ? ui::quiet : onRight ? ui::accent : ui::mint);
            if (!ping || repeat == 0) g.fillRoundedRectangle(float(x), float(axis - height), 4.f, float(2 * height), 2.f);
            else if (onRight) g.fillRoundedRectangle(float(x), float(axis), 4.f, float(height), 2.f);
            else g.fillRoundedRectangle(float(x), float(axis - height), 4.f, float(height), 2.f);
            elapsed += seconds[(first + size_t(repeat)) % 2];
        }
    }

    void resized() override
    {
        programMenu.setBounds(getWidth() - 185, 13, 166, 28);
        timingReadout = {18, 42, getWidth() - 36, 22};
        auto r = getLocalBounds().reduced(16, 12).withTrimmedTop(57);
        auto timing = r.removeFromTop(29);
        dualSwitch.setBounds(timing.removeFromLeft(98));
        auto legacy = timing;
        clockSwitch.setBounds(legacy.removeFromLeft(103));
        subdivision.setBounds(legacy.removeFromLeft(73));
        legacy.removeFromLeft(7);
        pingSwitch.setBounds(legacy.removeFromLeft(94));
        legacy.removeFromLeft(6);
        swingLabel = legacy.removeFromLeft(43);
        swingSlider.setBounds(legacy);
        auto left = timing.removeFromLeft(110);
        leftMenu.setBounds(left);
        leftTimeLabel = left.removeFromLeft(13);
        leftTime.setBounds(left);
        timing.removeFromLeft(6);
        auto right = timing.removeFromLeft(110);
        rightMenu.setBounds(right);
        rightTimeLabel = right.removeFromLeft(13);
        rightTime.setBounds(right);
        timing.removeFromLeft(10);
        crossLabel = timing.removeFromLeft(64);
        crossSlider.setBounds(timing);
        auto key = r.removeFromTop(29).withSizeKeepingCentre(r.getWidth(), 24);
        duckSourceLabel = key.removeFromLeft(84);
        duckSourceMenu.setBounds(key.removeFromLeft(108));
        key.removeFromLeft(28);
        duckKeyLabel = key.removeFromLeft(92);
        duckKeySlider.setBounds(key);
        r.removeFromTop(5);
        auto shaping = r.removeFromTop(30);
        auto balance = shaping.removeFromLeft(shaping.getWidth() / 2);
        balanceLabel = balance.removeFromLeft(112);
        balanceSlider.setBounds(balance.withTrimmedRight(12));
        toneSpreadLabel = shaping.removeFromLeft(84);
        toneSpreadSlider.setBounds(shaping);
        r.removeFromTop(3);
        auto loopColor = r.removeFromTop(24);
        auto lowPass = loopColor.removeFromLeft(loopColor.getWidth() / 2);
        feedbackCutLabel = lowPass.removeFromLeft(116);
        feedbackCutSlider.setBounds(lowPass.withTrimmedRight(12));
        feedbackHighPassLabel = loopColor.removeFromLeft(116);
        feedbackHighPassSlider.setBounds(loopColor);
        r.removeFromTop(4);
        auto reflectedMotion = r.removeFromTop(24);
        motionLabel = reflectedMotion.removeFromLeft(128);
        motionPeriodMenu.setBounds(reflectedMotion.removeFromRight(82));
        reflectedMotion.removeFromRight(6);
        motionPeriodLabel = reflectedMotion.removeFromRight(86);
        motionSlider.setBounds(reflectedMotion.withTrimmedRight(13));
        r.removeFromTop(4);
        auto entry = r.removeFromTop(24);
        auto stereoEntry = entry.removeFromLeft(entry.getWidth() / 2);
        stereoFeedLabel = stereoEntry.removeFromLeft(128);
        stereoFeedSlider.setBounds(stereoEntry.withTrimmedRight(14));
        feedbackDecayLabel = entry.removeFromLeft(116);
        feedbackDecayMenu.setBounds(entry);
        r.removeFromTop(10);
        pattern = r.removeFromTop(101);
        auto patternControls = pattern.reduced(10, 4).removeFromTop(22);
        holdDecayMenu.setBounds(patternControls.removeFromRight(88));
        patternControls.removeFromRight(5);
        holdSwitch.setBounds(patternControls.removeFromRight(60));
        patternControls.removeFromRight(9);
        auto patternMode = patternControls.removeFromRight(99);
        firstMenu.setBounds(patternMode);
        dualFreeSwitch.setBounds(patternMode);
        patternControls.removeFromRight(8);
        diffusionSlider.setBounds(patternControls.removeFromRight(103));
        diffusionLabel = patternControls.removeFromRight(60);
        r.removeFromTop(8);
        for (int row = 0; row < 2; ++row)
        {
            auto strip = r.removeFromTop(r.getHeight() / (2 - row));
            for (int col = 0; col < 5; ++col)
                knobs[size_t(row * 5 + col)]->setBounds(strip.removeFromLeft(strip.getWidth() / (5 - col)));
        }
    }

  private:
    void drawDualPattern(Graphics& g, Rectangle<int> grid, const std::array<double,2>& times,
                         const std::array<float,2>& gains, float ratio, bool sourceGain) const
    {
        auto legend = grid.removeFromLeft(18);
        ui::label(g, "L", legend.removeFromTop(legend.getHeight() / 2), 11.f, ui::dim);
        ui::label(g, "R", legend, 11.f, ui::dim);
        struct Repeat { double at; float magnitude; size_t channel; };
        std::array<Repeat,62> repeats{};
        repeats[0] = {times[0], 1.f, 0};
        repeats[1] = {times[1], 1.f, 1};
        size_t used = 2;
        double last = std::max(times[0], times[1]);
        for (size_t i = 0; i < used && used + 2 <= repeats.size(); ++i)
        {
            const auto repeat = repeats[i];
            for (size_t channel : {repeat.channel, 1-repeat.channel})
            {
                const auto level = repeat.magnitude * gains[sourceGain ? repeat.channel : channel] *
                                   (channel == repeat.channel ? 1.f-ratio : ratio);
                if (level < .035f) continue;
                const auto time = repeat.at + times[channel];
                last = std::max(last, time);
                repeats[used++] = {time, level, channel};
            }
        }
        const auto centre = float(grid.getCentreY());
        for (size_t i = 0; i < used; ++i)
        {
            const auto& repeat = repeats[i];
            const auto x = float(grid.getX()) + float(repeat.at / last) * float(grid.getWidth() - 8);
            const auto height = std::max(2.f, repeat.magnitude * float(grid.getHeight() / 2 - 3));
            g.setColour(repeat.channel == 0 ? ui::mint : ui::accent);
            g.fillRoundedRectangle(x, repeat.channel == 0 ? centre-height : centre, 4.f, height, 2.f);
        }
    }

    void timerCallback() override
    {
        const auto synced = clockSwitch.getToggleState();
        const auto dual = dualSwitch.getToggleState();
        const bool freeDual = dual && dualFreeSwitch.getToggleState();
        for (auto* knob : {static_cast<Component*>(&subdivision), static_cast<Component*>(&clockSwitch),
                           static_cast<Component*>(&pingSwitch), static_cast<Component*>(&swingSlider)})
            knob->setVisible(!dual);
        leftMenu.setVisible(dual && !freeDual);
        rightMenu.setVisible(dual && !freeDual);
        leftTime.setVisible(freeDual);
        rightTime.setVisible(freeDual);
        crossSlider.setVisible(dual);
        dualFreeSwitch.setVisible(dual);
        subdivision.setEnabled(synced);
        swingSlider.setEnabled(synced && pingSwitch.getToggleState() && effect.getMainBusNumOutputChannels() > 1);
        firstMenu.setVisible(!dual);
        firstMenu.setEnabled(pingSwitch.getToggleState() && effect.getMainBusNumOutputChannels() > 1 && !dual);
        balanceSlider.setEnabled(effect.getMainBusNumOutputChannels() > 1);
        toneSpreadSlider.setEnabled(effect.getMainBusNumOutputChannels() > 1);
        motionSlider.setEnabled(effect.getMainBusNumOutputChannels() > 1);
        motionPeriodMenu.setEnabled(motionSlider.isEnabled());
        stereoFeedSlider.setEnabled(firstMenu.isEnabled());
        knobs[0]->setEnabled(!synced && !dual);
        knobs[1]->setEnabled(feedbackDecayMenu.getSelectedId() <= 1);
        if (programMenu.getSelectedId() != effect.getCurrentProgram() + 1)
            programMenu.setSelectedId(effect.getCurrentProgram() + 1, dontSendNotification);
        repaint(14, 42, getWidth() - 28, 176);
        repaint(pattern);
    }
    Echo& effect;
    ComboBox programMenu, subdivision, leftMenu, rightMenu, firstMenu, duckSourceMenu, holdDecayMenu, motionPeriodMenu,
        feedbackDecayMenu;
    ToggleButton clockSwitch{"Tempo sync"}, pingSwitch{"Ping-pong"}, dualSwitch{"Dual clock"},
        dualFreeSwitch{"Free time"}, holdSwitch{"Hold"};
    Slider crossSlider, swingSlider, leftTime, rightTime, diffusionSlider, balanceSlider, toneSpreadSlider,
        feedbackCutSlider, feedbackHighPassSlider, motionSlider, stereoFeedSlider, duckKeySlider;
    TooltipWindow tooltips{this};
    std::unique_ptr<Parameters::ComboBoxAttachment> divisionLink, leftLink, rightLink, firstLink, duckSourceLink, holdDecayLink,
        motionPeriodLink, feedbackDecayLink;
    std::unique_ptr<Parameters::ButtonAttachment> clockLink, pingLink, dualLink, dualFreeLink, holdLink;
    std::unique_ptr<Parameters::SliderAttachment> crossLink, swingLink, leftTimeLink, rightTimeLink, diffusionLink,
        balanceLink, toneSpreadLink, feedbackCutLink, feedbackHighPassLink, motionLink, stereoFeedLink, duckKeyLink;
    std::array<std::unique_ptr<Knob>, 10> knobs;
    Rectangle<int> pattern, crossLabel, swingLabel, leftTimeLabel, rightTimeLabel, diffusionLabel,
        timingReadout, duckSourceLabel, balanceLabel, toneSpreadLabel, feedbackCutLabel, feedbackHighPassLabel, motionLabel,
        motionPeriodLabel, stereoFeedLabel, duckKeyLabel, feedbackDecayLabel;
};

AudioProcessorEditor* Echo::createEditor() { return new EchoEditor(*this); }
} // namespace

std::unique_ptr<AudioProcessor> makeEcho() { return std::make_unique<Echo>(); }
} // namespace studio::devices
