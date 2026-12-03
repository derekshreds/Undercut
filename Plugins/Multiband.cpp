#include "DiscreteSwitch.h"
#include "Multiband.h"
#include "../Source/UI/BrandFonts.h"
#include <juce_dsp/juce_dsp.h>
#include <algorithm>
#include <atomic>
#include <cmath>

namespace studio
{
namespace prism
{
using namespace juce;
constexpr size_t bands = 4, splits = 3;
constexpr int crossoverQuantum = 32;
constexpr std::array<const char *, bands> names{"Low", "Low mid", "High mid", "High"};
const std::array<Colour, bands> pigment{Colour(0xffffab79), Colour(0xff86d8b3), Colour(0xff89baff),
                                        Colour(0xffcb9ff3)};
const Colour base(0xff101218), panel(0xff1b1e26), edge(0xff363a45), ink(0xfff1eff4), muted(0xffa8adba);
const std::array<const char *, splits> crossId{"x1", "x2", "x3"};
const std::array<float, splits> crossLow{30.f, 520.f, 3000.f}, crossHigh{500.f, 2850.f, 18000.f},
    crossDefault{120.f, 950.f, 4600.f};

struct Control
{
    const char *id;
    const char *name;
    const char *unit;
    float min, max, initial, step, middle;
};
constexpr std::array<Control, 5> bandControls{{{"threshold", "Threshold", "dB", -60, 0, -18, .1f, 0},
                                               {"ratio", "Ratio", ":1", 1, 20, 2, .1f, 4},
                                               {"attack", "Attack", "ms", .2f, 180, 18, .1f, 20},
                                               {"release", "Release", "ms", 10, 1800, 160, 1, 190},
                                               {"makeup", "Makeup", "dB", -18, 18, 0, .1f, 0}}};
enum class Law
{
    downwardCompression,
    upwardCompression,
    downwardExpansion,
    upwardExpansion
};
enum class StereoField { linked, mid, side };
const StringArray &stereoFieldNames()
{
    static const StringArray choices{"Stereo linked", "Mid", "Side"};
    return choices;
}
constexpr float fullRange = 96.f, defaultBoostCap = 6.f;
const StringArray &lawNames()
{
    static const StringArray choices{"Downward compression", "Upward compression", "Downward expansion",
                                     "Upward expansion"};
    return choices;
}
String bandId(size_t b, const char *id)
{
    return "b" + String(int(b) + 1) + "." + id;
}

std::unique_ptr<AudioParameterFloat> numeric(const String &id, const String &name, float low, float high,
                                             float initial, float step, float centre, const String &unit)
{
    NormalisableRange<float> range(low, high, step);
    if (centre > low && centre < high && centre != 0.f)
        range.setSkewForCentre(centre);
    return std::make_unique<AudioParameterFloat>(ParameterID{id, 1}, name, range, initial,
                                                 AudioParameterFloatAttributes().withLabel(unit));
}

AudioProcessorValueTreeState::ParameterLayout makeLayout()
{
    AudioProcessorValueTreeState::ParameterLayout layout;
    auto global = std::make_unique<AudioProcessorParameterGroup>("global", "Master", " / ");
    for (size_t i = 0; i < splits; ++i)
        global->addChild(numeric(crossId[i], "Crossover " + String(int(i) + 1), crossLow[i], crossHigh[i],
                                 crossDefault[i], 1, std::sqrt(crossLow[i] * crossHigh[i]), "Hz"));
    global->addChild(numeric("mix", "Parallel mix", 0, 100, 100, .1f, 0, "%"));
    global->addChild(numeric("output", "Output gain", -24, 18, 0, .1f, 0, "dB"));
    layout.add(std::move(global));
    for (size_t b = 0; b < bands; ++b)
    {
        const String name(names[b]);
        auto group = std::make_unique<AudioProcessorParameterGroup>("band" + String(int(b) + 1), name, " / ");
        for (const auto &c : bandControls)
            group->addChild(
                numeric(bandId(b, c.id), name + " " + c.name, c.min, c.max, c.initial, c.step, c.middle, c.unit));
        group->addChild(
            std::make_unique<studio::DiscreteSwitch>(ParameterID{bandId(b, "solo"), 1}, name + " solo", false));
        group->addChild(
            std::make_unique<studio::DiscreteSwitch>(ParameterID{bandId(b, "mute"), 1}, name + " mute", false));
        layout.add(std::move(group));
    }
    auto detectors = std::make_unique<AudioProcessorParameterGroup>("keyRouting", "Detector routing", " / ");
    for (size_t b = 0; b < bands; ++b)
        detectors->addChild(std::make_unique<studio::DiscreteSwitch>(ParameterID{bandId(b, "externalKey"), 1},
                                                                 String(names[b]) + " use external key", true));
    layout.add(std::move(detectors));
    // Append this group after the legacy key routing: hosts that use indices
    // keep the same targets for all 37 existing parameters.
    auto dynamics = std::make_unique<AudioProcessorParameterGroup>("dynamicsLaws", "Band dynamics", " / ");
    for (size_t b = 0; b < bands; ++b)
    {
        dynamics->addChild(std::make_unique<AudioParameterChoice>(
            ParameterID{bandId(b, "mode"), 1}, String(names[b]) + " dynamics mode", lawNames(), 0));
        dynamics->addChild(numeric(bandId(b, "range"), String(names[b]) + " maximum gain change", 0, fullRange,
                                   fullRange, .1f, 15.f, "dB"));
    }
    dynamics->addChild(numeric("boostCap", "Maximum upward gain", 0, 18, defaultBoostCap, .1f, 0, "dB"));
    layout.add(std::move(dynamics));
    auto fields = std::make_unique<AudioProcessorParameterGroup>("stereoFields", "Stereo field", " / ");
    for (size_t b = 0; b < bands; ++b)
        fields->addChild(std::make_unique<AudioParameterChoice>(
            ParameterID{bandId(b, "stereoField"), 2}, String(names[b]) + " stereo field", stereoFieldNames(), 0));
    layout.add(std::move(fields));
    return layout;
}

using LR = dsp::LinkwitzRileyFilter<double>;
using Smooth = SmoothedValue<float, ValueSmoothingTypes::Linear>;

class Processor final : public AudioProcessor
{
  public:
    Processor()
        : AudioProcessor(BusesProperties()
                             .withInput("Input", AudioChannelSet::stereo(), true)
                             .withInput("Sidechain", AudioChannelSet::stereo(), false)
                             .withOutput("Output", AudioChannelSet::stereo(), true)),
          state(*this, nullptr, "PrismMultiband", makeLayout())
    {
        for (size_t i = 0; i < splits; ++i)
            cross[i] = raw(crossId[i]);
        mixParam = raw("mix");
        outputParam = raw("output");
        boostCapParam = raw("boostCap");
        for (size_t i = 0; i < bands; ++i)
        {
            auto &b = band[i];
            for (size_t j = 0; j < bandControls.size(); ++j)
                b.params[j] = raw(bandId(i, bandControls[j].id));
            b.solo = raw(bandId(i, "solo"));
            b.mute = raw(bandId(i, "mute"));
            b.external = raw(bandId(i, "externalKey"));
            b.modeParam = raw(bandId(i, "mode"));
            b.rangeParam = raw(bandId(i, "range"));
            b.field = raw(bandId(i, "stereoField"));
            b.peakDb.store(-100.f);
        }
        for (auto *bank : {&phase, &keyPhase})
            for (auto &filter : *bank)
                filter.setType(dsp::LinkwitzRileyFilterType::allpass);
    }
    const String getName() const override { return "Prism Multiband"; }
    bool acceptsMidi() const override { return false; }
    bool producesMidi() const override { return false; }
    bool isMidiEffect() const override { return false; }
    double getTailLengthSeconds() const override { return .20; }
    int getNumPrograms() override { return 8; }
    int getCurrentProgram() override { return program.load(); }
    const String getProgramName(int index) override
    {
        static constexpr const char *patches[]{"Four-band balance", "Low-end control",     "Vocal de-ess",
                                               "Parallel drum bus", "Kick to bass duck",   "Quiet mid detail",
                                               "Lower drum spill",  "Upper transient lift"};
        return isPositiveAndBelow(index, getNumPrograms()) ? patches[index] : "";
    }
    void setCurrentProgram(int index) override
    {
        if (!isPositiveAndBelow(index, getNumPrograms()))
            return;
        auto set = [&](const String &id, float value) {
            auto *p = state.getParameter(id);
            p->setValueNotifyingHost(p->convertTo0to1(value));
        };
        for (auto *p : getParameters())
            p->setValueNotifyingHost(p->getDefaultValue());
        if (index)
            for (size_t b = 0; b < bands; ++b)
                set(bandId(b, "ratio"), 1);
        if (index == 1)
        {
            set("x1", 95);
            set("b1.ratio", 3);
            set("b1.threshold", -25);
            set("b1.attack", 32);
            set("b1.release", 210);
        }
        if (index == 2)
        {
            set("x3", 5200);
            set("b4.ratio", 5);
            set("b4.threshold", -30);
            set("b4.attack", 1.5f);
            set("b4.release", 76);
        }
        if (index == 3)
        {
            set("mix", 41);
            for (size_t b = 0; b < bands; ++b)
            {
                set(bandId(b, "ratio"), 4);
                set(bandId(b, "threshold"), -30);
                set(bandId(b, "makeup"), 4);
            }
        }
        if (index == 4)
        {
            set("x1", 180);
            set("b1.ratio", 8);
            set("b1.threshold", -25);
            set("b1.attack", 1);
            set("b1.release", 150);
        }
        if (index == 5)
        {
            set("boostCap", 4);
            set("output", -1);
            set("b2.mode", 1);
            set("b2.threshold", -20);
            set("b2.ratio", 2);
            set("b2.range", 4);
            set("b2.release", 210);
        }
        if (index == 6)
        {
            for (size_t b : {size_t(0), size_t(1)})
            {
                set(bandId(b, "mode"), 2);
                set(bandId(b, "threshold"), -36);
                set(bandId(b, "ratio"), 1.8f);
                set(bandId(b, "range"), 12);
                set(bandId(b, "release"), 110);
            }
        }
        if (index == 7)
        {
            set("boostCap", 3);
            set("output", -2);
            set("b3.mode", 3);
            set("b3.threshold", -22);
            set("b3.ratio", 1.6f);
            set("b3.range", 3);
            set("b3.attack", 2);
            set("b3.release", 85);
        }
        program.store(index);
    }
    void changeProgramName(int, const String &) override {}
    bool hasEditor() const override { return true; }
    AudioProcessorEditor *createEditor() override;
    bool isBusesLayoutSupported(const BusesLayout &l) const override
    {
        const auto out = l.getMainOutputChannelSet();
        const auto key = l.getChannelSet(true, 1);
        if (!key.isDisabled() && key != AudioChannelSet::mono() && key != AudioChannelSet::stereo())
            return false;
        return (out == AudioChannelSet::mono() || out == AudioChannelSet::stereo()) &&
               out == l.getMainInputChannelSet();
    }
    void getStateInformation(MemoryBlock &bytes) override
    {
        auto copy = state.copyState();
        copy.setProperty("factoryProgram", getCurrentProgram(), nullptr);
        if (auto xml = copy.createXml())
            copyXmlToBinary(*xml, bytes);
    }
    void setStateInformation(const void *bytes, int size) override
    {
        if (auto xml = getXmlFromBinary(bytes, size))
            if (xml->hasTagName(state.state.getType().toString()))
            {
                auto tree = ValueTree::fromXml(*xml);
                auto ensure = [&](const String &id, float value) {
                    if (tree.getChildWithProperty("id", id).isValid())
                        return;
                    ValueTree v("PARAM");
                    v.setProperty("id", id, nullptr);
                    v.setProperty("value", value, nullptr);
                    tree.appendChild(v, nullptr);
                };
                for (size_t b = 0; b < bands; ++b)
                {
                    ensure(bandId(b, "externalKey"), 1);
                    ensure(bandId(b, "mode"), 0);
                    ensure(bandId(b, "range"), fullRange);
                    ensure(bandId(b, "stereoField"), 0);
                }
                ensure("boostCap", defaultBoostCap);
                program.store(jlimit(0, getNumPrograms() - 1, (int)tree.getProperty("factoryProgram", 0)));
                state.replaceState(tree);
            }
    }

    void prepareToPlay(double sampleRate, int maxBlock) override
    {
        rate = std::max(1000., sampleRate);
        const dsp::ProcessSpec spec{rate, static_cast<uint32>(std::max(1, maxBlock)), 2};
        for (auto *bank : {&splitter, &phase, &keySplitter, &keyPhase})
            for (auto &f : *bank)
                f.prepare(spec);
        for (auto &f : movingCutoff)
            f.reset(rate, .035);
        mix.reset(rate, .012);
        output.reset(rate, .012);
        for (auto &b : band)
        {
            b.makeup.reset(rate, .012);
            b.audible.reset(rate, .006);
            b.midField.reset(rate, .020);
            b.sideField.reset(rate, .020);
        }
        reset();
    }
    void releaseResources() override { reset(); }
    void reset() override
    {
        for (auto *bank : {&splitter, &phase, &keySplitter, &keyPhase})
            for (auto &f : *bank)
                f.reset();
        for (auto &b : band)
        {
            b.envelope = 0;
            b.reduction = 0;
            b.grDb.store(0);
            b.peakDb.store(-100.f);
        }
        configure(true);
        tune(0);
        crossoverRemaining = 0;
    }

    void processBlock(AudioBuffer<float> &audio, MidiBuffer &) override
    {
        ScopedNoDenormals denormals;
        const int channels = std::min(getMainBusNumOutputChannels(), audio.getNumChannels()),
                  count = audio.getNumSamples();
        const int keyStart = getMainBusNumInputChannels(), keyN = getChannelCountOfBus(true, 1);
        const bool keyed = keyN > 0 && audio.getNumChannels() >= keyStart + keyN;
        if (channels == 0 || count == 0)
            return;
        configure(false);
        std::array<float, bands> maxGR{}, maxPeak{};
        auto *const *samples = audio.getArrayOfWritePointers();
        for (int start = 0; start < count;)
        {
            // Keep coefficient updates on the same sample grid through partial host blocks.
            if (crossoverRemaining == 0)
            {
                tune(crossoverQuantum);
                crossoverRemaining = crossoverQuantum;
            }
            const int frames = std::min(count - start, crossoverRemaining);
            const int end = start + frames;
            for (int i = start; i < end; ++i)
            {
                double lanes[2][bands]{};
                double detector[2][bands]{};
                for (int c = 0; c < channels; ++c)
                    splitSample(splitter, phase, c, samples[c][i], lanes[c]);
                if (keyed)
                    for (int c = 0; c < keyN; ++c)
                        splitSample(keySplitter, keyPhase, c, samples[keyStart + c][i], detector[c]);
                const float wet = mix.getNextValue(), trim = output.getNextValue();
                std::array<double, 2> result{};
                for (size_t k = 0; k < bands; ++k)
                {
                    auto &b = band[k];
                    float peak = float(std::max(std::abs(lanes[0][k]), std::abs(lanes[1][k])));
                    const auto mid = b.midField.getNextValue(), side = b.sideField.getNextValue();
                    const bool fieldActive = mid != 0.f || side != 0.f;
                    const auto linked = std::max(0.f, 1.f - (mid + side));
                    // A short peak detector precedes the user's gain attack/release ballistics.
                    float keyLevel =
                        keyed && b.useExternal
                            ? float(std::max(std::abs(detector[0][k]), std::abs(detector[keyN - 1][k])))
                            : peak;
                    if (fieldActive)
                    {
                        const bool external = keyed && b.useExternal;
                        const int detectorChannels = external ? keyN : channels;
                        if (detectorChannels == 2)
                        {
                            const auto left = .5 * (external ? detector[0][k] : lanes[0][k]);
                            const auto right = .5 * (external ? detector[1][k] : lanes[1][k]);
                            keyLevel = float(linked * keyLevel + mid * std::abs(left + right) +
                                             side * std::abs(left - right));
                        }
                        else if (!external)
                            keyLevel *= 1.f - side;
                    }
                    b.envelope = std::max(keyLevel, b.envelope * detectorRelease);
                    float reduction = 0.f;
                    if (b.slope > 0 && (b.below ? b.envelope < b.kneeEnd : b.envelope > b.kneeStart))
                    {
                        const float levelDb = Decibels::gainToDecibels(b.envelope, -140.f);
                        const float excursion = b.below ? b.threshold - levelDb : levelDb - b.threshold;
                        const float knee =
                            excursion > 3.f ? excursion : (excursion + 3.f) * (excursion + 3.f) / 12.f;
                        reduction = std::min(b.maximumChange, b.slope * knee);
                        if (b.lift)
                        {
                            // A silent external key or an empty input band must
                            // not cause unlimited upward gain. Ease the lift out
                            // over the final 12 dB above this practical floor.
                            const float activity = b.below ? jlimit(0.f, 1.f, (levelDb + 96.f) / 12.f) : 1.f;
                            reduction *= -activity;
                        }
                    }
                    const float coefficient = std::abs(reduction) > std::abs(b.reduction) ? b.attack : b.release;
                    b.reduction = reduction + coefficient * (b.reduction - reduction);
                    float gain = b.makeup.getNextValue();
                    if (std::abs(b.reduction) > .0001f)
                        gain *= Decibels::decibelsToGain(-b.reduction);
                    // Parallel mix is performed on the crossover-aligned band signals.
                    const float audible = b.audible.getNextValue();
                    if (fieldActive && channels == 2)
                    {
                        const auto gainChange = wet * (gain - 1.f);
                        const auto midSample = mid * (.5 * (lanes[0][k] + lanes[1][k]));
                        const auto sideSample = side * (.5 * (lanes[0][k] - lanes[1][k]));
                        const auto left = audible * (lanes[0][k] + gainChange *
                            (linked * lanes[0][k] + midSample + sideSample));
                        const auto right = audible * (lanes[1][k] + gainChange *
                            (linked * lanes[1][k] + midSample - sideSample));
                        result[0] += left;
                        result[1] += right;
                        maxPeak[k] = std::max(maxPeak[k], float(std::max(std::abs(left), std::abs(right))));
                    }
                    else
                    {
                        const auto amount = fieldActive ? wet * (1.f - side) : wet;
                        const float mixed = audible * (1.f + amount * (gain - 1.f));
                        for (int c = 0; c < channels; ++c)
                            result[size_t(c)] += lanes[c][k] * mixed;
                        maxPeak[k] = std::max(maxPeak[k], peak * mixed);
                    }
                    if (std::abs(b.reduction) > std::abs(maxGR[k]))
                        maxGR[k] = b.reduction;
                }
                for (int c = 0; c < channels; ++c)
                    samples[c][i] = float(result[size_t(c)] * trim);
            }
            crossoverRemaining -= frames;
            start = end;
        }
        for (size_t i = 0; i < bands; ++i)
        {
            band[i].grDb.store(maxGR[i], std::memory_order_relaxed);
            band[i].peakDb.store(Decibels::gainToDecibels(maxPeak[i], -100.f), std::memory_order_relaxed);
        }
        meterBlocks.fetch_add(1, std::memory_order_relaxed);
    }

    uint32_t meterSequence() const noexcept { return meterBlocks.load(std::memory_order_relaxed); }

    void readings(MultibandMeters &dest) const noexcept
    {
        for (size_t i = 0; i < splits; ++i)
            dest.crossoversHz[i] = shownCutoff[i].load(std::memory_order_relaxed);
        for (size_t i = 0; i < bands; ++i)
        {
            dest.reductionDb[i] = band[i].grDb.load(std::memory_order_relaxed);
            dest.outputDb[i] = band[i].peakDb.load(std::memory_order_relaxed);
        }
    }
    AudioProcessorValueTreeState state;

  private:
    using Raw = std::atomic<float> *;
    Raw raw(const String &id) { return state.getRawParameterValue(id); }
    struct Band
    {
        std::array<Raw, 5> params{};
        Raw solo{}, mute{}, external{}, modeParam{}, rangeParam{}, field{};
        bool useExternal = true, below = false, lift = false;
        float kneeEnd = 1.f, maximumChange = fullRange;
        float threshold = -18, kneeStart = .08f, slope = .5f, attack = .99f, release = .999f, envelope = 0,
              reduction = 0;
        Smooth makeup, audible, midField, sideField;
        std::atomic<float> grDb{0}, peakDb{-100};
    };
    static float get(Raw p) { return p->load(std::memory_order_relaxed); }
    void configure(bool initialise)
    {
        const auto set = [initialise](auto &smoother, float target) {
            if (initialise)
                smoother.setCurrentAndTargetValue(target);
            else
                smoother.setTargetValue(target);
        };
        bool soloed = std::any_of(band.begin(), band.end(), [](const Band &b) { return get(b.solo) >= .5f; });
        for (auto &b : band)
        {
            b.useExternal = get(b.external) >= .5f;
            b.threshold = get(b.params[0]);
            b.kneeStart = Decibels::decibelsToGain(b.threshold - 3.f);
            b.kneeEnd = Decibels::decibelsToGain(b.threshold + 3.f);
            const auto law = static_cast<Law>(jlimit(0, 3, roundToInt(get(b.modeParam))));
            b.below = law == Law::upwardCompression || law == Law::downwardExpansion;
            b.lift = law == Law::upwardCompression || law == Law::upwardExpansion;
            const bool expand = law == Law::downwardExpansion || law == Law::upwardExpansion;
            const float ratio = get(b.params[1]);
            b.slope = expand ? ratio - 1.f : 1.f - 1.f / ratio;
            b.maximumChange = b.lift ? std::min(get(b.rangeParam), get(boostCapParam)) : get(b.rangeParam);
            b.attack = float(std::exp(-1000. / (rate * get(b.params[2]))));
            b.release = float(std::exp(-1000. / (rate * get(b.params[3]))));
            set(b.makeup, Decibels::decibelsToGain(get(b.params[4])));
            set(b.audible, get(b.mute) < .5f && (!soloed || get(b.solo) >= .5f) ? 1.f : 0.f);
            const auto field = static_cast<StereoField>(roundToInt(get(b.field)));
            set(b.midField, field == StereoField::mid ? 1.f : 0.f);
            set(b.sideField, field == StereoField::side ? 1.f : 0.f);
        }
        set(mix, get(mixParam) * .01f);
        set(output, Decibels::decibelsToGain(get(outputParam)));
        detectorRelease = float(std::exp(-1. / (.025 * rate)));
        float ceiling = float(rate * .46);
        for (int i = int(splits) - 1; i >= 0; --i)
        {
            const float target = std::min(ceiling, get(cross[size_t(i)]));
            set(movingCutoff[size_t(i)], target);
            ceiling = target * .93f;
        }
    }
    void tune(int samples)
    {
        for (size_t i = 0; i < splits; ++i)
        {
            auto hz = samples ? movingCutoff[i].skip(samples) : movingCutoff[i].getCurrentValue();
            if (samples && hz == lastCutoff[i])
                continue;
            lastCutoff[i] = hz;
            shownCutoff[i].store(hz, std::memory_order_relaxed);
            splitter[i].setCutoffFrequency(hz);
            keySplitter[i].setCutoffFrequency(hz);
            if (i == 1)
            {
                phase[0].setCutoffFrequency(hz);
                keyPhase[0].setCutoffFrequency(hz);
            }
            if (i == 2)
            {
                phase[1].setCutoffFrequency(hz);
                keyPhase[1].setCutoffFrequency(hz);
                phase[2].setCutoffFrequency(hz);
                keyPhase[2].setCutoffFrequency(hz);
            }
        }
    }

    static void splitSample(std::array<LR, splits> &bank, std::array<LR, splits> &compensation, int c,
                            double input, double (&lane)[bands])
    {
        double low, remainder, mid, upper;
        bank[0].processSample(c, input, low, remainder);
        bank[1].processSample(c, remainder, mid, upper);
        bank[2].processSample(c, upper, lane[2], lane[3]);
        lane[0] = compensation[2].processSample(c, compensation[0].processSample(c, low));
        lane[1] = compensation[1].processSample(c, mid);
    }
    std::array<LR, splits> splitter, phase, keySplitter, keyPhase;
    std::atomic<int> program{0};
    std::array<Raw, splits> cross{};
    Raw mixParam{}, outputParam{}, boostCapParam{};
    std::array<Band, bands> band;
    std::array<SmoothedValue<float, ValueSmoothingTypes::Multiplicative>, splits> movingCutoff;
    int crossoverRemaining = 0;
    std::array<std::atomic<float>, splits> shownCutoff{};
    std::array<float, splits> lastCutoff{};
    std::atomic<uint32_t> meterBlocks{0};
    Smooth mix, output;
    double rate = 48000.;
    float detectorRelease = .999f;
};

void label(Graphics &g, const String &text, Rectangle<int> r, Font f, Colour colour,
           Justification j = Justification::centredLeft)
{
    g.setFont(f);
    g.setColour(colour);
    g.drawFittedText(text, r, j, 1, .88f);
}

class Style final : public LookAndFeel_V4
{
  public:
    Style()
    {
        setColour(TextButton::buttonColourId, Colour(0xff262b34));
        setColour(TextButton::textColourOffId, muted);
        setColour(Label::textColourId, ink);
    }
    Font getTextButtonFont(TextButton &, int) override { return brand::font(12, true); }
    Label *createSliderTextBox(Slider &slider) override
    {
        auto *box = LookAndFeel_V4::createSliderTextBox(slider);
        box->setFont(brand::mono(10.7f));
        box->setBorderSize({});
        box->setColour(Label::backgroundWhenEditingColourId, base);
        box->setColour(Label::textWhenEditingColourId, ink);
        return box;
    }
    void drawLinearSlider(Graphics &g, int x, int y, int w, int h, float position, float, float,
                          Slider::SliderStyle, Slider &slider) override
    {
        const float cy = y + h * .5f;
        auto tint = slider.findColour(Slider::trackColourId);
        g.setColour(edge);
        g.fillRoundedRectangle(float(x), cy - 1.8f, float(w), 3.6f, 1.8f);
        g.setColour(tint.withAlpha(.78f));
        g.fillRoundedRectangle(float(x), cy - 1.8f, jmax(0.f, position - x), 3.6f, 1.8f);
        g.setColour(tint);
        g.fillEllipse(position - 3.4f, cy - 3.4f, 6.8f, 6.8f);
    }
};

class ValueControl final : public Component
{
  public:
    ValueControl(Processor &p, const String &id, const String &name, Colour colour, String unit,
                 bool large = false)
        : caption(name), topLabel(large)
    {
        auto *parameter = p.state.getParameter(id);
        addAndMakeVisible(slider);
        slider.setName(parameter->getName(100));
        slider.setTitle(slider.getName());
        if (id == "boostCap")
            slider.setTooltip("Maximum dynamic lift per band, before makeup and output gain.");
        else if (id.endsWith(".range"))
            slider.setTooltip("Maximum dynamics gain change in this band. Upward modes also obey the upward gain cap.");
        slider.setSliderStyle(Slider::LinearHorizontal);
        slider.setTextBoxStyle(Slider::TextBoxRight, false, large ? 65 : 56, 22);
        slider.setColour(Slider::textBoxTextColourId, colour);
        slider.setColour(Slider::trackColourId, colour);
        slider.setColour(Slider::textBoxBackgroundColourId, Colours::transparentBlack);
        slider.setColour(Slider::textBoxOutlineColourId, Colours::transparentBlack);
        attachment = std::make_unique<AudioProcessorValueTreeState::SliderAttachment>(p.state, id, slider);
        slider.textFromValueFunction = [unit](double v) {
            if (unit == "Hz" && v >= 1000.)
                return String(v / 1000., 2) + " kHz";
            const auto n = std::abs(v - std::round(v)) < .005 ? String(roundToInt(v)) : String(v, 1);
            return unit == ":1" ? n + ":1" : n + " " + unit;
        };
        slider.valueFromTextFunction = [unit](const String &text) {
            const bool kilo = unit == "Hz" && text.containsIgnoreCase("k");
            return text.getDoubleValue() * (kilo ? 1000. : 1.);
        };
        slider.setDoubleClickReturnValue(true, parameter->convertFrom0to1(parameter->getDefaultValue()));
        slider.updateText();
    }
    void paint(Graphics &g) override
    {
        auto r = getLocalBounds();
        label(g, caption, topLabel ? r.removeFromTop(17) : r.removeFromLeft(52),
              brand::font(topLabel ? 11.5f : 11.8f), muted);
    }
    void resized() override
    {
        auto r = getLocalBounds();
        if (topLabel)
            r.removeFromTop(15);
        else
            r.removeFromLeft(51);
        slider.setBounds(r);
    }

  private:
    String caption;
    bool topLabel;
    Slider slider;
    std::unique_ptr<AudioProcessorValueTreeState::SliderAttachment> attachment;
};

class Graph final : public Component
{
  public:
    explicit Graph(Processor &processor) : p(processor)
    {
        setTitle("Crossover response");
        setDescription("Drag a crossover handle to change the split frequency. The frequency controls below also "
                       "accept numeric entry.");
    }
    void paint(Graphics &g) override
    {
        auto bounds = getLocalBounds();
        g.setColour(Colour(0xff10131a));
        g.fillRoundedRectangle(bounds.toFloat(), 6);
        const auto r = plot();
        const float right = r.getRight(), bottom = r.getBottom();
        g.setColour(edge.withAlpha(.62f));
        for (float db : {0.f, -12.f, -24.f, -36.f})
            g.drawHorizontalLine(roundToInt(r.getY() + r.getHeight() * -db / 36.f), r.getX(), right);
        for (int hz : {30, 100, 300, 1000, 3000, 10000})
        {
            if (hz > maxHz())
                continue;
            int x = roundToInt(xAt(float(hz)));
            g.setColour(edge.withAlpha(.66f));
            g.drawVerticalLine(x, r.getY(), bottom);
            label(g, hz < 1000 ? String(hz) : String(hz / 1000) + "k", {x - 18, roundToInt(bottom) + 1, 36, 16},
                  brand::mono(10), muted, Justification::centred);
        }
        auto cutoff = effectiveCutoffs();
        const double rate = sampleRate();
        std::array<double, splits> warped{};
        for (size_t k = 0; k < splits; ++k)
            warped[k] = std::tan(MathConstants<double>::pi * cutoff[k] / rate);
        std::array<Path, bands> paths;
        const int points = 240;
        for (int i = 0; i <= points; ++i)
        {
            double f = 20. * std::pow(maxHz() / 20., double(i) / points);
            double warpedF = std::tan(MathConstants<double>::pi * f / rate), remaining = 1.;
            std::array<double, bands> magnitude{};
            for (size_t k = 0; k < splits; ++k)
            {
                double r2 = warpedF / warped[k];
                r2 *= r2;
                double low = 1. / (1. + r2 * r2);
                magnitude[k] = remaining * low;
                remaining *= 1. - low;
            }
            magnitude[3] = remaining;
            const float x = r.getX() + r.getWidth() * i / points;
            for (size_t k = 0; k < bands; ++k)
            {
                float db = Decibels::gainToDecibels(float(magnitude[k]), -36.f);
                float y = r.getY() + r.getHeight() * jlimit(0.f, 1.f, -db / 36.f);
                if (i == 0)
                    paths[k].startNewSubPath(x, y);
                else
                    paths[k].lineTo(x, y);
            }
        }
        for (size_t k = 0; k < bands; ++k)
        {
            auto area = paths[k];
            area.lineTo(right, bottom);
            area.lineTo(r.getX(), bottom);
            area.closeSubPath();
            g.setGradientFill(ColourGradient(pigment[k].withAlpha(.23f), 0, r.getY(), pigment[k].withAlpha(.018f),
                                             0, bottom, false));
            g.fillPath(area);
            g.setColour(pigment[k]);
            g.strokePath(paths[k], PathStrokeType(1.8f, PathStrokeType::curved, PathStrokeType::rounded));
        }
        for (size_t i = 0; i < splits; ++i)
        {
            float x = xAt(cutoff[i]);
            g.setColour(ink.withAlpha(.45f));
            g.drawVerticalLine(roundToInt(x), r.getY(), bottom);
            Path handle;
            handle.addTriangle(x - 5, r.getY() - 5, x + 5, r.getY() - 5, x, r.getY() + 2);
            g.setColour(active == int(i) ? ink : pigment[i].interpolatedWith(pigment[i + 1], .5f));
            g.fillPath(handle);
        }
    }
    void mouseMove(const MouseEvent &e) override
    {
        setMouseCursor(hit(e.position.x) >= 0 ? MouseCursor::LeftRightResizeCursor : MouseCursor::NormalCursor);
    }
    void mouseDown(const MouseEvent &e) override
    {
        active = hit(e.position.x);
        if (active >= 0)
            p.state.getParameter(crossId[size_t(active)])->beginChangeGesture();
        repaint();
    }
    void mouseDrag(const MouseEvent &e) override
    {
        if (active < 0)
            return;
        float u = jlimit(0.f, 1.f, (e.position.x - plot().getX()) / plot().getWidth());
        auto *param = p.state.getParameter(crossId[size_t(active)]);
        float hz = 20.f * std::pow(maxHz() / 20.f, u);
        param->setValueNotifyingHost(
            param->convertTo0to1(jlimit(crossLow[size_t(active)], crossHigh[size_t(active)], hz)));
        repaint();
    }
    void mouseUp(const MouseEvent &) override
    {
        if (active >= 0)
            p.state.getParameter(crossId[size_t(active)])->endChangeGesture();
        active = -1;
        repaint();
    }
    bool refresh()
    {
        auto next = effectiveCutoffs();
        if (next == previous && previousRate == sampleRate())
            return false;
        previous = next;
        previousRate = sampleRate();
        repaint();
        return true;
    }

  private:
    Rectangle<float> plot() const
    {
        return getLocalBounds().toFloat().reduced(15.f, 0.f).withTrimmedTop(12.f).withTrimmedBottom(18.f);
    }
    double sampleRate() const { return p.getSampleRate() > 1000. ? p.getSampleRate() : 48000.; }
    float maxHz() const { return float(std::min(20000., sampleRate() * .475)); }
    float xAt(float hz) const
    {
        auto r = plot();
        return r.getX() + r.getWidth() * std::log(hz / 20.f) / std::log(maxHz() / 20.f);
    }
    std::array<float, 3> effectiveCutoffs() const
    {
        std::array<float, 3> v{};
        float ceiling = float(sampleRate() * .46);
        for (int i = 2; i >= 0; --i)
        {
            v[size_t(i)] = std::min(ceiling, p.state.getRawParameterValue(crossId[size_t(i)])->load());
            ceiling = v[size_t(i)] * .93f;
        }
        return v;
    }
    int hit(float x) const
    {
        auto v = effectiveCutoffs();
        int nearest = -1;
        float distance = 11;
        for (size_t i = 0; i < splits; ++i)
        {
            auto d = std::abs(x - xAt(v[i]));
            if (d < distance)
            {
                nearest = int(i);
                distance = d;
            }
        }
        return nearest;
    }
    Processor &p;
    std::array<float, 3> previous{};
    double previousRate = 0;
    int active = -1;
};

class Channel final : public Component
{
  public:
    Channel(Processor &p, size_t index) : band(index), solo("Solo"), mute("Mute"), external("Ext key")
    {
        for (size_t i = 0; i < bandControls.size(); ++i)
        {
            const auto &c = bandControls[i];
            controls[i] = std::make_unique<ValueControl>(p, bandId(band, c.id), c.name, pigment[band], c.unit);
            addAndMakeVisible(*controls[i]);
        }
        controls[5] = std::make_unique<ValueControl>(p, bandId(band, "range"), "Range", pigment[band], "dB");
        addAndMakeVisible(*controls[5]);
        mode.addItemList(lawNames(), 1);
        mode.setTitle(String(names[band]) + " dynamics mode");
        mode.setTooltip("Compression narrows level differences; expansion widens them. Downward modes attenuate, "
                        "upward modes boost.");
        addAndMakeVisible(mode);
        modeLink = std::make_unique<AudioProcessorValueTreeState::ComboBoxAttachment>(p.state,
                                                                                      bandId(band, "mode"), mode);
        field.addItemList(stereoFieldNames(), 1);
        field.setTitle(String(names[band]) + " stereo field");
        field.setTooltip("Choose the stereo field this band's detector and gain act on. A mono external key can trigger any field.");
        addAndMakeVisible(field);
        fieldLink = std::make_unique<AudioProcessorValueTreeState::ComboBoxAttachment>(
            p.state, bandId(band, "stereoField"), field);
        for (auto *button : {&solo, &mute, &external})
        {
            button->setClickingTogglesState(true);
            button->setColour(TextButton::buttonOnColourId, pigment[band]);
            button->setColour(TextButton::textColourOnId, base);
            button->setTitle(String(names[band]) + " " + button->getButtonText());
            addAndMakeVisible(*button);
        }
        external.setTooltip("Use the host sidechain for this band when connected.");
        externalLink = std::make_unique<AudioProcessorValueTreeState::ButtonAttachment>(
            p.state, bandId(band, "externalKey"), external);
        soloLink =
            std::make_unique<AudioProcessorValueTreeState::ButtonAttachment>(p.state, bandId(band, "solo"), solo);
        muteLink =
            std::make_unique<AudioProcessorValueTreeState::ButtonAttachment>(p.state, bandId(band, "mute"), mute);
    }
    bool isFieldControl(const Component &control) const noexcept
    {
        return &control == &field || field.isParentOf(&control);
    }
    void meter(float gainReduction, float peak)
    {
        const float change = -gainReduction;
        const float g = change * gr < 0.f || std::abs(change) >= std::abs(gr)
                            ? change
                            : std::copysign(std::max(std::abs(change), std::abs(gr) - .6f), gr);
        const float v = std::max(peak, level - 2.4f);
        if (g != gr || v != level)
        {
            gr = g;
            level = v;
            repaint(0, 34, getWidth(), 59);
        }
    }
    void paint(Graphics &g) override
    {
        auto b = getLocalBounds();
        g.setColour(panel);
        g.fillRoundedRectangle(b.toFloat(), 6.f);
        g.setColour(edge);
        g.drawRoundedRectangle(b.toFloat().reduced(.5f), 6.f, 1.f);
        g.setColour(pigment[band]);
        g.fillRoundedRectangle(11.f, 11.f, 14.f, 3.f, 1.5f);
        label(g, names[band], {10, 17, getWidth() - 20, 22}, brand::font(18, true), ink);
        int width = getWidth() - 22;
        label(g, "Gain change", {11, 40, width, 16}, brand::font(11), muted);
        label(g, (gr > .05f ? String("+") : String()) + String(gr, 1) + " dB", {11, 40, width, 16},
              brand::mono(10.5f), pigment[band], Justification::centredRight);
        auto bar = [&](int y, float ratio, Colour colour) {
            g.setColour(edge);
            g.fillRoundedRectangle(11.f, float(y), float(width), 4.f, 1.7f);
            if (ratio > 0)
            {
                g.setColour(colour);
                g.fillRoundedRectangle(11.f, float(y), width * jlimit(0.f, 1.f, ratio), 4.f, 1.7f);
            }
        };
        const float centre = 11.f + width * .5f;
        g.setColour(edge);
        g.fillRoundedRectangle(11.f, 58.f, float(width), 4.f, 1.7f);
        const float tip = centre + .5f * width * jlimit(-1.f, 1.f, gr / 18.f);
        g.setColour(pigment[band]);
        g.fillRect(std::min(tip, centre), 58.f, std::abs(tip - centre), 4.f);
        g.setColour(muted);
        g.drawVerticalLine(roundToInt(centre), 57.f, 63.f);
        label(g, "Band out", {11, 63, width, 16}, brand::font(11), muted);
        label(g, level < -99.9f ? String::fromUTF8("−∞ dBFS") : String(level, 1) + " dBFS", {11, 63, width, 16},
              brand::mono(10.5f), muted, Justification::centredRight);
        bar(81, (level + 60.f) / 60.f, Colour(0xff8e9eac));
        label(g, "Field", fieldLabel, brand::font(11), muted);
    }
    void resized() override
    {
        auto b = getLocalBounds().reduced(9, 0).withTrimmedTop(93);
        mode.setBounds(b.removeFromTop(25));
        b.removeFromTop(4);
        auto fieldRow = b.removeFromTop(25);
        fieldLabel = fieldRow.removeFromLeft(42);
        field.setBounds(fieldRow);
        b.removeFromTop(4);
        for (auto &c : controls)
            c->setBounds(b.removeFromTop(26));
        b.removeFromTop(7);
        auto buttons = b.removeFromTop(26);
        external.setBounds(buttons.removeFromRight(62));
        buttons.removeFromRight(4);
        solo.setBounds(buttons.removeFromLeft((buttons.getWidth() - 5) / 2));
        buttons.removeFromLeft(5);
        mute.setBounds(buttons);
    }

  private:
    size_t band;
    std::array<std::unique_ptr<ValueControl>, 6> controls;
    ComboBox mode, field;
    Rectangle<int> fieldLabel;
    std::unique_ptr<AudioProcessorValueTreeState::ComboBoxAttachment> modeLink, fieldLink;
    TextButton solo, mute, external;
    std::unique_ptr<AudioProcessorValueTreeState::ButtonAttachment> soloLink, muteLink, externalLink;
    float gr = 0, level = -100;
};

class Editor final : public AudioProcessorEditor, private Timer
{
  public:
    explicit Editor(Processor &processor) : AudioProcessorEditor(processor), p(processor), graph(processor)
    {
        setLookAndFeel(&style);
        setOpaque(true);
        addAndMakeVisible(graph);
        for (size_t i = 0; i < splits; ++i)
        {
            globals[i] = std::make_unique<ValueControl>(p, crossId[i], String(names[i]) + " / " + names[i + 1],
                                                        pigment[i], "Hz", true);
            addAndMakeVisible(*globals[i]);
        }
        globals[3] = std::make_unique<ValueControl>(p, "mix", "Parallel mix", ink, "%", true);
        globals[4] = std::make_unique<ValueControl>(p, "output", "Output gain", ink, "dB", true);
        globals[5] = std::make_unique<ValueControl>(p, "boostCap", "Upward gain cap", ink, "dB", true);
        addAndMakeVisible(*globals[3]);
        addAndMakeVisible(*globals[4]);
        addAndMakeVisible(*globals[5]);
        for (size_t i = 0; i < bands; ++i)
        {
            channels[i] = std::make_unique<Channel>(p, i);
            addAndMakeVisible(*channels[i]);
        }
        for (int i = 0; i < p.getNumPrograms(); ++i)
            presets.addItem(p.getProgramName(i), i + 1);
        presets.setTitle("Factory preset");
        presets.setSelectedId(p.getCurrentProgram() + 1, dontSendNotification);
        presets.onChange = [this] { p.setCurrentProgram(presets.getSelectedId() - 1); };
        addAndMakeVisible(presets);
        setSize(844, 605);
        startTimerHz(28);
    }
    ~Editor() override
    {
        stopTimer();
        setLookAndFeel(nullptr);
    }
    int getControlParameterIndex(Component &control) override
    {
        for (size_t band = 0; band < bands; ++band)
            if (channels[band]->isFieldControl(control))
                return p.state.getParameter(bandId(band, "stereoField"))->getParameterIndex();
        return -1;
    }
    void paint(Graphics &g) override
    {
        g.fillAll(base);
        auto header = getLocalBounds().removeFromTop(61);
        g.setGradientFill(ColourGradient(Colour(0xff322c36), 0, 0, base, 580, 60, false));
        g.fillRect(header);
        Rectangle<float> line(0, 0, float(getWidth()), 2);
        for (size_t i = 0; i < bands; ++i)
        {
            g.setColour(pigment[i]);
            g.fillRect(line.removeFromLeft(float(getWidth()) / 4.f));
        }
        label(g, "Prism", {15, 9, 150, 44}, brand::font(36, true), ink);
        label(g, "Four-band dynamics", {111, 20, 207, 22}, brand::font(15), muted);
        label(g, "Undercut", {getWidth() - 140, 20, 122, 22}, brand::font(14, true), ink,
              Justification::centredRight);
    }
    void resized() override
    {
        presets.setBounds(getWidth() - 356, 16, 195, 28);
        auto r = getLocalBounds().reduced(12, 0);
        r.removeFromTop(64);
        graph.setBounds(r.removeFromTop(123));
        r.removeFromTop(6);
        auto strip = r.removeFromTop(46);
        for (int i = 0; i < int(globals.size()); ++i)
        {
            auto cell = strip.withLeft(strip.getX() + strip.getWidth() * i / int(globals.size()))
                            .withRight(strip.getX() + strip.getWidth() * (i + 1) / int(globals.size()));
            globals[size_t(i)]->setBounds(cell.reduced(5, 0));
        }
        r.removeFromTop(8);
        r.removeFromBottom(10);
        for (int i = 0; i < 4; ++i)
        {
            auto column =
                r.withLeft(r.getX() + r.getWidth() * i / 4).withRight(r.getX() + r.getWidth() * (i + 1) / 4);
            channels[size_t(i)]->setBounds(column.reduced(3, 0));
        }
    }

  private:
    void timerCallback() override
    {
        presets.setSelectedId(p.getCurrentProgram() + 1, dontSendNotification);
        graph.refresh();
        MultibandMeters m;
        p.readings(m);
        const auto sequence = p.meterSequence();
        const auto now = Time::getMillisecondCounterHiRes();
        if (sequence != lastSequence)
            lastBlockTime = now;
        lastSequence = sequence;
        const bool recent = now - lastBlockTime < 250.;
        for (size_t i = 0; i < bands; ++i)
            channels[i]->meter(recent ? m.reductionDb[i] : 0.f, recent ? m.outputDb[i] : -100.f);
    }
    Processor &p;
    Style style;
    Graph graph;
    ComboBox presets;
    std::array<std::unique_ptr<ValueControl>, 6> globals;
    std::array<std::unique_ptr<Channel>, bands> channels;
    uint32_t lastSequence = 0;
    double lastBlockTime = 0.;
};
AudioProcessorEditor *Processor::createEditor()
{
    return new Editor(*this);
}
} // namespace prism

std::unique_ptr<juce::AudioProcessor> createMultiband()
{
    return std::make_unique<prism::Processor>();
}
bool readMultibandMeters(const juce::AudioProcessor &processor, MultibandMeters &meters) noexcept
{
    if (const auto *p = dynamic_cast<const prism::Processor *>(&processor))
    {
        p->readings(meters);
        return true;
    }
    return false;
}
} // namespace studio
