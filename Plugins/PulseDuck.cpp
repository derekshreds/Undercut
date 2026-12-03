#include "PulseDuck.h"
#include "VectorClock.h"
#include "../Source/UI/BrandFonts.h"
#include <algorithm>
#include <array>
#include <cmath>

namespace studio::devices
{
namespace
{
using namespace juce;
enum Control { mode, division, depth, attack, hold, recovery, shape, threshold, duckBelow, keyLockout,
               keyLowCut, keyHighCut, keyDynamics, count };
constexpr float defaultLockoutMs = 12.f;
constexpr std::array<const char*, 6> divisions{"1/16", "1/8", "Dotted 1/8", "1/4", "1/2", "1 bar"};
constexpr std::array<double, divisions.size()> quarters{.25, .5, .75, 1., 2., 4.};
constexpr auto barDivision = int(divisions.size()) - 1;
struct Setting
{
    const char* id;
    const char* title;
    const char* unit;
    float low, high, initial, centre = 0.f;
};
constexpr std::array<Setting, count> controls{{
    {"mode","Trigger source","",0,1,0},
    {"division","Grid division","",0,barDivision,3},
    {"depth","Depth","dB",0,36,9},
    {"attack","Attack","ms",.5f,80,3,7},
    {"hold","Hold","ms",0,300,36,41},
    {"recovery","Recovery","ms",8,1600,158,170},
    {"shape","Recovery shape","%",-100,100,29},
    {"threshold","Key threshold","dBFS",-60,0,-24},
    {"duckBelowHz","Duck below","Hz",0,1600,0,170},
    {"keyLockout","Key lockout","ms",0,250,defaultLockoutMs,55},
    {"keyLowCutHz","Key low cut","Hz",0,2000,0,70},
    {"keyHighCutHz","Key high cut","Hz",0,18000,0,320},
    {"keyDynamics","Key dynamics","%",0,100,0}
}};
struct Program { const char* name; std::array<float, count> values; };
constexpr std::array<Program, 5> bank{{
    {"Quarter Pump", {0,3,9,3,36,158,29,-24,0,defaultLockoutMs}},
    {"Offbeat Pocket", {0,1,6,2,22,104,25,-24,0,defaultLockoutMs}},
    {"Bus Breathing", {0,5,2.8f,28,40,280,-5,-24,0,defaultLockoutMs}},
    {"Kick Room", {1,3,10,.8f,32,132,25,-27,0,defaultLockoutMs}},
    {"Ghost Note", {1,3,4.8f,1.5f,14,85,12,-33,0,defaultLockoutMs}}
}};

AudioProcessorValueTreeState::ParameterLayout layout()
{
    AudioProcessorValueTreeState::ParameterLayout result;
    result.add(std::make_unique<AudioParameterChoice>(ParameterID{"mode",1},"Trigger source",
        StringArray{"Tempo grid","Sidechain"},0));
    StringArray labels;
    for (auto* value : divisions) labels.add(value);
    result.add(std::make_unique<AudioParameterChoice>(ParameterID{"division",1},"Grid division",labels,3));
    for (size_t i = depth; i < duckBelow; ++i)
    {
        const auto& c = controls[i];
        NormalisableRange<float> range(c.low,c.high,.1f);
        if (c.centre > c.low && c.centre < c.high) range.setSkewForCentre(c.centre);
        result.add(std::make_unique<AudioParameterFloat>(ParameterID{c.id,1},c.title,range,c.initial,
            AudioParameterFloatAttributes().withLabel(c.unit)));
    }
    const auto& c = controls[duckBelow];
    NormalisableRange<float> frequency(c.low, c.high, 1.f);
    frequency.setSkewForCentre(c.centre);
    result.add(std::make_unique<AudioParameterFloat>(ParameterID{c.id, 2}, c.title, frequency, c.initial,
        AudioParameterFloatAttributes{}.withLabel(c.unit).withStringFromValueFunction(
            [](float hz, int) { return hz > 0.f ? String(roundToInt(hz)) : String("Full band"); })));
    const auto& lockout = controls[keyLockout];
    NormalisableRange<float> time(lockout.low,lockout.high,1.f);
    time.setSkewForCentre(lockout.centre);
    result.add(std::make_unique<AudioParameterFloat>(ParameterID{lockout.id,3},lockout.title,time,lockout.initial,
        AudioParameterFloatAttributes{}.withLabel(lockout.unit)));
    for (const auto index : {keyLowCut, keyHighCut})
    {
        const auto& cut = controls[index];
        NormalisableRange<float> range(cut.low, cut.high, 1.f);
        range.setSkewForCentre(cut.centre);
        result.add(std::make_unique<AudioParameterFloat>(ParameterID{cut.id, 4}, cut.title, range, cut.initial,
            AudioParameterFloatAttributes{}.withLabel(cut.unit).withStringFromValueFunction(
                [](float hz, int) { return hz > 0.f ? String(roundToInt(hz)) : String("Off"); })));
    }
    const auto& dynamics = controls[keyDynamics];
    result.add(std::make_unique<AudioParameterFloat>(ParameterID{dynamics.id, 5}, dynamics.title,
        NormalisableRange<float>{dynamics.low, dynamics.high, 1.f}, dynamics.initial,
        AudioParameterFloatAttributes{}.withLabel(dynamics.unit)));
    return result;
}

float smooth(float x) noexcept { return x*x*(3.f-2.f*x); }

struct Envelope
{
    double attackMs = 3., holdMs = 36., recoveryMs = 158.;
    float releaseShape = .29f;
    double duration() const noexcept { return attackMs + holdMs + recoveryMs; }
    Envelope fit(double cycle) const noexcept
    {
        const double factor = std::min(1., cycle / duration());
        return {attackMs*factor, holdMs*factor, recoveryMs*factor, releaseShape};
    }
    float reductionAt(double elapsed, float initial = 0.f) const noexcept
    {
        if (elapsed < attackMs)
            return initial + (1.f-initial)*smooth(float(std::max(0.,elapsed)/attackMs));
        elapsed -= attackMs;
        if (elapsed < holdMs) return 1.f;
        elapsed -= holdMs;
        if (elapsed >= recoveryMs) return 0.f;
        const auto phase = float(elapsed/recoveryMs);
        return 1.f-smooth(phase + .94f*releaseShape*phase*(1.f-phase));
    }
};

struct Clock
{
    double positionMs = 0., periodMs = 0.;
    double cycleBpm = 0., cycleBeats = 0., slope = 0.;
    bool valid() const noexcept { return periodMs > 0.; }

    static double rampMilliseconds(double bpm, double change, double beats) noexcept
    {
        // Integrate the reciprocal of the beat-linear BPM curve.
        return 60000. * std::log1p(beats * change / bpm) / change;
    }
    bool advance(double elapsedMs) noexcept
    {
        positionMs += elapsedMs;
        if (positionMs < periodMs) return false;
        positionMs -= periodMs;
        if (slope == 0.) return false;
        cycleBpm += cycleBeats * slope;
        const auto followingBpm = cycleBpm + cycleBeats * slope;
        if (followingBpm < 1. || followingBpm > 2000.)
        {
            // The observed rate only describes the local ramp.
            slope = 0.;
            periodMs = 60000. * cycleBeats / cycleBpm;
        }
        else
            periodMs = rampMilliseconds(cycleBpm, slope, cycleBeats);
        return true;
    }
};

// Key-only, zero-latency Butterworth cuts. The smoothed TPT integrators keep
// their state when a cutoff is automated and the dry path is exact at Off.
template<bool highPass> struct KeyCut
{
    struct Frame
    {
        double g = 0., amount = 0., scale = 1.;
    };
    void prepare(double rate)
    {
        frequency.reset(rate, .006);
        mix.reset(rate, .006);
        clear();
    }
    void clear()
    {
        states = {};
        frequency.setCurrentAndTargetValue(0.);
        mix.setCurrentAndTargetValue(0.);
    }
    void set(double hz, double rate, bool initial)
    {
        const bool enabled = hz > 0.;
        if (enabled)
        {
            const auto g = std::tan(MathConstants<double>::pi * std::min(hz / rate, .45));
            if (!active()) frequency.setCurrentAndTargetValue(g);
            else frequency.setTargetValue(g);
        }
        if (initial) mix.setCurrentAndTargetValue(enabled ? 1. : 0.);
        else mix.setTargetValue(enabled ? 1. : 0.);
    }
    bool active() const { return mix.getCurrentValue() > 0. || mix.getTargetValue() > 0.; }
    Frame advance() noexcept
    {
        const auto g = frequency.getNextValue();
        return {g, mix.getNextValue(), 1. / (1. + g * (g + MathConstants<double>::sqrt2))};
    }
    float process(float input, size_t channel, const Frame& frame) noexcept
    {
        auto& s = states[channel];
        if (frame.amount == 0. || !std::isfinite(input))
        {
            s = {};
            return frame.amount == 0. ? input : 0.f;
        }
        const auto high = (input - (frame.g + MathConstants<double>::sqrt2) * s.band - s.low) * frame.scale;
        const auto band = s.band + frame.g * high;
        const auto low = s.low + frame.g * band;
        s.band = band + frame.g * high;
        s.low = low + frame.g * band;
        const auto filtered = highPass ? high : low;
        return float(input + frame.amount * (filtered - input));
    }

  private:
    struct Integrators { double band = 0., low = 0.; };
    std::array<Integrators, 2> states{};
    SmoothedValue<double> frequency, mix;
};

class Pulse final : public AudioProcessor
{
  public:
    Pulse() : AudioProcessor(BusesProperties().withInput("In",AudioChannelSet::stereo(),true)
        .withInput("Sidechain",AudioChannelSet::stereo(),false).withOutput("Out",AudioChannelSet::stereo(),true)),
        state(*this, nullptr, "PulseDuck", layout())
    {
        for (size_t i = 0; i < raw.size(); ++i) raw[i] = state.getRawParameterValue(controls[i].id);
    }
    const String getName() const override { return "Pulse Duck"; }
    bool acceptsMidi() const override { return false; }
    bool producesMidi() const override { return false; }
    bool isMidiEffect() const override { return false; }
    bool hasEditor() const override { return true; }
    AudioProcessorEditor* createEditor() override;
    double getTailLengthSeconds() const override
    {
        const auto hz = read(duckBelow);
        return hz > 0.f ? std::log(10000.) / (MathConstants<double>::twoPi * hz) : 0.;
    }
    bool isBusesLayoutSupported(const BusesLayout& b) const override
    {
        const auto main = b.getMainInputChannelSet(), key = b.getChannelSet(true,1);
        return (main == AudioChannelSet::mono() || main == AudioChannelSet::stereo()) &&
            b.getMainOutputChannelSet() == main &&
            (key.isDisabled() || key == AudioChannelSet::mono() || key == AudioChannelSet::stereo());
    }
    int getNumPrograms() override { return int(bank.size()); }
    int getCurrentProgram() override { return program.load(std::memory_order_relaxed); }
    const String getProgramName(int index) override
    {
        return isPositiveAndBelow(index,int(bank.size())) ? bank[size_t(index)].name : "";
    }
    void setCurrentProgram(int index) override
    {
        if (!isPositiveAndBelow(index,int(bank.size()))) return;
        program.store(index,std::memory_order_relaxed);
        for (size_t i = 0; i < controls.size(); ++i)
            if (auto* parameter = state.getParameter(controls[i].id))
                parameter->setValueNotifyingHost(parameter->convertTo0to1(bank[size_t(index)].values[i]));
    }
    void changeProgramName(int,const String&) override {}
    void getStateInformation(MemoryBlock& output) override
    {
        auto copy = state.copyState();
        copy.setProperty("factoryProgram",getCurrentProgram(),nullptr);
        if (auto xml = copy.createXml()) copyXmlToBinary(*xml,output);
    }
    void setStateInformation(const void* bytes,int size) override
    {
        const auto xml = getXmlFromBinary(bytes,size);
        if (!xml || !xml->hasTagName("PulseDuck")) return;
        auto copy = ValueTree::fromXml(*xml);
        for (auto index : {duckBelow, keyLockout, keyLowCut, keyHighCut, keyDynamics})
        {
            const auto& setting = controls[index];
            if (copy.getChildWithProperty("id",setting.id).isValid()) continue;
            ValueTree neutral("PARAM");
            neutral.setProperty("id",setting.id,nullptr);
            neutral.setProperty("value",setting.initial,nullptr);
            copy.appendChild(neutral, nullptr);
        }
        program.store(jlimit(0,int(bank.size())-1,int(copy.getProperty("factoryProgram",0))),std::memory_order_relaxed);
        state.replaceState(copy);
    }
    void prepareToPlay(double sampleRate,int) override
    {
        rate = std::isfinite(sampleRate) ? jlimit(1000.,768000.,sampleRate) : 48000.;
        msPerSample = 1000./rate;
        keyDecay = float(std::exp(-1./(.018*rate)));
        gainStep = float(1.-std::exp(-1./(.00075*rate)));
        deBounce = std::max(1,roundToInt(.012*rate));
        audibleGain = 1.f;
        splitCoefficient.reset(rate, .005);
        splitAmount.reset(rate, .005);
        lowCut.prepare(rate);
        highCut.prepare(rate);
        splitReady = false;
        setLatencySamples(0);
        reset();
    }
    void releaseResources() override
    {
        audibleGain = 1.f;
        splitReady = false;
        reset();
    }
    void reset() override
    {
        transport = {};
        clearKey();
        clearKeyFilters();
        splitMemory.fill(0.f);
        // Keep the audible gain across a transport reset so the new phase is approached smoothly.
        gainReading.store(audibleGain,std::memory_order_relaxed);
        keyReading.store(0.f,std::memory_order_relaxed);
        activity.store(0,std::memory_order_relaxed);
    }
    void processBlock(AudioBuffer<float>& buffer,MidiBuffer&) override { render(buffer,false); }
    void processBlockBypassed(AudioBuffer<float>& buffer,MidiBuffer&) override { render(buffer,true); }
    bool keyed() const noexcept { return read(mode) >= .5f; }
    float read(size_t index) const noexcept { return raw[index]->load(std::memory_order_relaxed); }
    Envelope envelope() const noexcept { return {read(attack),read(hold),read(recovery),read(shape)*.01f}; }
    AudioProcessorValueTreeState state;
    std::atomic<float> gainReading{1.f}, keyReading{0.f};
    std::atomic<int> activity{0}; // 1 tempo running, 2 key ready, 3 key missing, 4 bypass

  private:
    Clock grid(int frames)
    {
        auto* playhead = getPlayHead();
        const auto info = playhead ? playhead->getPosition() : Optional<AudioPlayHead::PositionInfo>{};
        transport.update(info, frames, rate);
        if (!info || !info->getIsPlaying()) return {};
        const auto bpm = info->getBpm(), ppq = info->getPpqPosition();
        if (!bpm || !ppq || !std::isfinite(*bpm) || *bpm < 1. || *bpm > 2000. || !std::isfinite(*ppq))
            return {};

        const auto index = jlimit(0,barDivision,roundToInt(read(division)));
        double length = quarters[size_t(index)], origin = 0.;
        if (index == barDivision)
        {
            const auto meter = info->getTimeSignature();
            if (meter && meter->numerator > 0 && meter->denominator > 0)
                length = jlimit(.125,128.,4.*meter->numerator/meter->denominator);
            const auto bar = info->getPpqPositionOfLastBarStart();
            if (bar && std::isfinite(*bar)) origin = *bar;
        }
        auto phase = std::fmod(*ppq-origin,length);
        if (!std::isfinite(phase)) return {};
        if (phase < 0.) phase += length;
        const auto slope = transport.slope;
        if (slope != 0. && transport.bpm == *bpm)
        {
            const auto first = *bpm - phase * slope;
            const auto last = first + length * slope;
            if (first >= 1. && first <= 2000. && last >= 1. && last <= 2000.)
                return {Clock::rampMilliseconds(first, slope, phase), Clock::rampMilliseconds(first, slope, length),
                        first, length, slope};
        }
        const auto beatMs = 60000. / *bpm;
        return {phase*beatMs,length*beatMs};
    }
    void clearKey() noexcept
    {
        keyPeak = 0.f;
        startingReduction = keyReduction = 0.f;
        eventDynamics = eventKeyPeak = 0.f;
        eventKeyLimit = eventWeight = 1.f;
        elapsed = 0.;
        remaining = 0;
        armed = true;
        keyActive = false;
    }
    void clearKeyFilters() noexcept
    {
        lowCut.clear();
        highCut.clear();
        keyFiltersReady = false;
    }
    void updateEventWeight(float peak) noexcept
    {
        eventKeyPeak = peak;
        // At full dynamics a threshold-level hit applies a quarter of the
        // maximum gain reduction. Peaks 18 dB above threshold reach full depth.
        const auto aboveThreshold = juce::jlimit(0.f, 1.f,
            (20.f / 18.f) * std::log10(std::max(eventKeyLimit, peak) / eventKeyLimit));
        eventWeight = 1.f - .75f * eventDynamics * (1.f - aboveThreshold);
    }
    float trigger(float input,float limit,const Envelope& next,int lockout,float dynamics) noexcept
    {
        keyPeak = std::max(input,keyPeak*keyDecay);
        if (remaining > 0) --remaining;
        if (remaining == 0 && keyPeak < limit*.5f) armed = true;
        if (armed && keyPeak >= limit)
        {
            armed = false;
            remaining = lockout;
            startingReduction = keyReduction;
            keyEnvelope = next;
            elapsed = 0.;
            keyActive = true;
            eventDynamics = dynamics;
            if (eventDynamics > 0.f)
            {
                eventKeyLimit = limit;
                updateEventWeight(input);
            }
        }
        if (keyActive)
        {
            if (eventDynamics == 0.f)
                keyReduction = keyEnvelope.reductionAt(elapsed,startingReduction);
            else if (elapsed < keyEnvelope.attackMs)
            {
                if (input > eventKeyPeak) updateEventWeight(input);
                const auto ramp = smooth(float(elapsed / keyEnvelope.attackMs));
                keyReduction = startingReduction + (eventWeight - startingReduction) * ramp;
            }
            else
                keyReduction = eventWeight * keyEnvelope.reductionAt(elapsed);
            elapsed += msPerSample;
            if (elapsed >= keyEnvelope.duration() && keyReduction == 0.f) keyActive = false;
        }
        return keyReduction;
    }
    float coefficient(float hz) const noexcept
    {
        const double warped = std::tan(MathConstants<double>::pi * std::min(double(hz) / rate, .45));
        return float(warped / (1. + warped));
    }
    float duck(float input, size_t channel, float coefficient, float band, bool recovered) noexcept
    {
        auto& memory = splitMemory[channel];
        if (!std::isfinite(input))
        {
            memory = 0.f;
            return input * audibleGain;
        }
        const auto v = (input - memory) * coefficient;
        const auto low = v + memory;
        memory = low + v;
        if (band == 0.f)
            return input * audibleGain;
        // Subtract only the low component at full selectivity. This complementary
        // one-pole shelf stays at unity above the transition and adds no latency.
        const auto focused = recovered ? input : input + (audibleGain - 1.f) * low;
        if (band == 1.f)
            return focused;
        const auto wide = input * audibleGain;
        return wide + band * (focused - wide);
    }
    void render(AudioBuffer<float>& audio,bool bypass)
    {
        ScopedNoDenormals guard;
        const int channels = jmin(getMainBusNumOutputChannels(),audio.getNumChannels());
        if (channels <= 0 || audio.getNumSamples() <= 0) return;
        auto envelopeShape = envelope();
        const auto isKeyed = keyed();
        const auto keyChannels = isKeyed && !bypass && audio.getNumChannels() >= getTotalNumInputChannels()
            ? getChannelCountOfBus(true,1) : 0;
        const float* keyLeft = nullptr;
        const float* keyRight = nullptr;
        if (keyChannels > 0)
        {
            auto key = getBusBuffer(audio,true,1);
            keyLeft = key.getReadPointer(0);
            if (keyChannels > 1) keyRight = key.getReadPointer(1);
        }
        if (keyLeft)
        {
            lowCut.set(read(keyLowCut), rate, !keyFiltersReady);
            highCut.set(read(keyHighCut), rate, !keyFiltersReady);
            keyFiltersReady = true;
        }
        else
        {
            clearKey();
            if (keyFiltersReady) clearKeyFilters();
        }
        const auto filterKey = keyLeft && (lowCut.active() || highCut.active());
        auto clock = !isKeyed ? grid(audio.getNumSamples()) : Clock{};
        if (bypass) clock = {};
        auto gridEnvelope = clock.valid() ? envelopeShape.fit(clock.periodMs) : envelopeShape;
        const float limit = Decibels::decibelsToGain(read(threshold));
        const auto dynamics = read(keyDynamics) * .01f;
        const auto requestedLockout = read(keyLockout);
        const auto lockout = std::isfinite(requestedLockout) && requestedLockout != defaultLockoutMs
            ? roundToInt(.001 * rate * jlimit(controls[keyLockout].low,controls[keyLockout].high,requestedLockout))
            : deBounce;
        const float floor = Decibels::decibelsToGain(-read(depth));
        const auto hz = read(duckBelow);
        const auto selective = hz > 0.f ? 1.f : 0.f;
        if (!splitReady)
        {
            splitCoefficient.setCurrentAndTargetValue(coefficient(selective > 0.f ? hz : controls[duckBelow].centre));
            splitAmount.setCurrentAndTargetValue(selective);
            splitReady = true;
        }
        else
        {
            if (selective > 0.f) splitCoefficient.setTargetValue(coefficient(hz));
            splitAmount.setTargetValue(selective);
        }
        auto* left = audio.getWritePointer(0);
        auto* right = channels == 2 ? audio.getWritePointer(1) : nullptr;
        for (int i = 0; i < audio.getNumSamples(); ++i)
        {
            float reduction = 0.f;
            if (keyLeft)
            {
                auto l = keyLeft[i], r = keyRight ? keyRight[i] : 0.f;
                if (filterKey)
                {
                    const auto low = lowCut.advance();
                    const auto high = highCut.advance();
                    l = highCut.process(lowCut.process(l, 0, low), 0, high);
                    if (keyRight) r = highCut.process(lowCut.process(r, 1, low), 1, high);
                }
                const auto key = std::max(std::abs(l), std::abs(r));
                reduction = trigger(std::isfinite(key) ? key : 0.f,limit,envelopeShape,lockout,dynamics);
            }
            else if (clock.valid())
            {
                reduction = gridEnvelope.reductionAt(clock.positionMs);
                if (clock.advance(msPerSample)) gridEnvelope = envelopeShape.fit(clock.periodMs);
            }
            const auto target = 1.f + (floor-1.f)*reduction;
            const auto difference = target-audibleGain;
            const auto next = std::abs(difference) < 2.e-6f ? target : audibleGain + gainStep*difference;
            // At high sample rates the legacy smoother can stall less than one
            // final increment from unity. End the selective gain there, while
            // keeping the original arithmetic on the Full band path.
            const bool recovered = target == 1.f && (next == 1.f || next == audibleGain);
            audibleGain = next;
            const auto split = splitCoefficient.getNextValue(), band = splitAmount.getNextValue();
            left[i] = duck(left[i], 0, split, band, recovered);
            if (right) right[i] = duck(right[i], 1, split, band, recovered);
        }
        gainReading.store(audibleGain,std::memory_order_relaxed);
        keyReading.store(keyPeak,std::memory_order_relaxed);
        activity.store(bypass ? 4 : isKeyed ? keyLeft ? 2 : 3 : clock.valid() ? 1 : 0,std::memory_order_relaxed);
    }

    std::array<std::atomic<float>*,count> raw{};
    std::atomic<int> program{0};
    double rate = 48000., msPerSample = 1000./48000., elapsed = 0.;
    float audibleGain = 1.f, gainStep = .0274f, keyPeak = 0.f, keyDecay = .9988f;
    float startingReduction = 0.f, keyReduction = 0.f;
    float eventDynamics = 0.f, eventKeyPeak = 0.f, eventKeyLimit = 1.f, eventWeight = 1.f;
    Envelope keyEnvelope;
    vectorClock::Clock transport;
    SmoothedValue<float> splitCoefficient, splitAmount;
    std::array<float, 2> splitMemory{};
    KeyCut<true> lowCut;
    KeyCut<false> highCut;
    int deBounce = 576, remaining = 0;
    bool armed = true, keyActive = false, splitReady = false, keyFiltersReady = false;
};

const Colour surface{0xff111622}, panel{0xff1a2335}, stroke{0xff3b4763}, paper{0xfff3f0fd},
             secondary{0xffb6bdd4}, violet{0xffc6afff}, mint{0xff83d7c2};

class PulseEditor final : public AudioProcessorEditor, private Timer
{
  public:
    explicit PulseEditor(Pulse& p) : AudioProcessorEditor(p), pulse(p)
    {
        for (int i = 0; i < pulse.getNumPrograms(); ++i) factory.addItem(pulse.getProgramName(i),i+1);
        factory.setTitle("Factory preset");
        factory.setSelectedId(pulse.getCurrentProgram()+1,dontSendNotification);
        factory.onChange = [this] {
            if (factory.getSelectedId() > 0) pulse.setCurrentProgram(factory.getSelectedId()-1);
        };
        addAndMakeVisible(factory);
        trigger.addItem("Tempo grid",1);
        trigger.addItem("Sidechain",2);
        trigger.setTitle("Trigger source");
        addAndMakeVisible(trigger);
        modeLink = std::make_unique<AudioProcessorValueTreeState::ComboBoxAttachment>(pulse.state,"mode",trigger);
        for (int i = 0; i < int(divisions.size()); ++i) grid.addItem(divisions[size_t(i)],i+1);
        grid.setTitle("Grid division");
        grid.setTooltip("The time controls fit the note length when the envelope would run into the next grid pulse.");
        addAndMakeVisible(grid);
        divisionLink = std::make_unique<AudioProcessorValueTreeState::ComboBoxAttachment>(pulse.state,"division",grid);
        for (size_t i = 0; i < knobs.size(); ++i)
        {
            const auto& c = controls[depth+i];
            auto& knob = knobs[i];
            knob.setSliderStyle(Slider::RotaryHorizontalVerticalDrag);
            knob.setTextBoxStyle(Slider::TextBoxBelow,false,74,21);
            knob.setTextValueSuffix(" " + String(c.unit));
            knob.setTitle(c.title);
            knob.setColour(Slider::rotarySliderFillColourId,violet);
            knob.setColour(Slider::rotarySliderOutlineColourId,stroke);
            knob.setColour(Slider::thumbColourId,paper);
            knob.setColour(Slider::textBoxTextColourId,paper);
            knob.setColour(Slider::textBoxBackgroundColourId,surface);
            knob.setColour(Slider::textBoxOutlineColourId,stroke);
            addAndMakeVisible(knob);
            links[i] = std::make_unique<AudioProcessorValueTreeState::SliderAttachment>(pulse.state,c.id,knob);
        }
        below.setSliderStyle(Slider::LinearHorizontal);
        below.setTextBoxStyle(Slider::TextBoxRight, false, 96, 25);
        below.setTitle(controls[duckBelow].title);
        below.setTooltip("Choose Full band or taper ducking toward unity above the selected frequency.");
        below.setColour(Slider::trackColourId, violet);
        below.setColour(Slider::thumbColourId, paper);
        below.setColour(Slider::textBoxTextColourId, paper);
        below.setColour(Slider::textBoxBackgroundColourId, surface);
        below.setColour(Slider::textBoxOutlineColourId, stroke);
        addAndMakeVisible(below);
        belowLink = std::make_unique<AudioProcessorValueTreeState::SliderAttachment>(pulse.state, controls[duckBelow].id, below);
        below.textFromValueFunction = [](double hz) {
            return hz > 0. ? String(roundToInt(hz)) + " Hz" : String("Full band");
        };
        below.valueFromTextFunction = [](const String& text) { return text.getDoubleValue(); };
        below.updateText();
        lockout.setSliderStyle(Slider::LinearHorizontal);
        lockout.setTextBoxStyle(Slider::TextBoxRight,false,64,22);
        lockout.setTitle(controls[keyLockout].title);
        lockout.setTooltip("Minimum time between accepted Sidechain hits. Edits take effect at the next accepted hit.");
        lockout.setColour(Slider::trackColourId,violet);
        lockout.setColour(Slider::thumbColourId,paper);
        lockout.setColour(Slider::textBoxTextColourId,paper);
        lockout.setColour(Slider::textBoxBackgroundColourId,surface);
        lockout.setColour(Slider::textBoxOutlineColourId,stroke);
        addAndMakeVisible(lockout);
        lockoutLink = std::make_unique<AudioProcessorValueTreeState::SliderAttachment>(
            pulse.state,controls[keyLockout].id,lockout);
        lockout.setTextValueSuffix(" ms");
        lockout.setDoubleClickReturnValue(true,defaultLockoutMs);
        for (size_t i = 0; i < keyControls.size(); ++i)
        {
            auto& slider = keyControls[i];
            const auto& setting = controls[keyLowCut + i];
            const bool dynamics = keyLowCut + i == keyDynamics;
            slider.setSliderStyle(Slider::LinearHorizontal);
            slider.setTextBoxStyle(Slider::TextBoxRight, false, dynamics ? 55 : 69, 23);
            slider.setTitle(setting.title);
            slider.setTooltip(i == 0 ? "Filter rumble from the detector. The sidechain audio stays unaltered."
                : i == 1 ? "Filter hats and other top end from the detector to follow the kick body."
                : "Let softer sidechain hits pull less gain. Pulse measures the key peak during Attack and keeps that depth for the hit.");
            slider.setColour(Slider::trackColourId, violet);
            slider.setColour(Slider::thumbColourId, paper);
            slider.setColour(Slider::textBoxTextColourId, paper);
            slider.setColour(Slider::textBoxBackgroundColourId, surface);
            slider.setColour(Slider::textBoxOutlineColourId, stroke);
            addAndMakeVisible(slider);
            keyLinks[i] = std::make_unique<AudioProcessorValueTreeState::SliderAttachment>(pulse.state, setting.id, slider);
            slider.textFromValueFunction = [dynamics](double value) {
                if (dynamics) return String(roundToInt(value)) + "%";
                return value > 0. ? String(roundToInt(value)) + " Hz" : String("Off");
            };
            slider.valueFromTextFunction = [](const String& input) { return input.getDoubleValue(); };
            slider.setDoubleClickReturnValue(true, 0.);
            slider.updateText();
        }
        refresh();
        setSize(738,474);
        startTimerHz(25);
    }
    int getControlParameterIndex(Component& control) override
    {
        if (&control == &lockout || lockout.isParentOf(&control))
            return pulse.state.getParameter(controls[keyLockout].id)->getParameterIndex();
        for (size_t i = 0; i < keyControls.size(); ++i)
            if (&control == &keyControls[i] || keyControls[i].isParentOf(&control))
                return pulse.state.getParameter(controls[keyLowCut + i].id)->getParameterIndex();
        return -1;
    }

    void resized() override
    {
        factory.setBounds(getWidth()-224,18,205,30);
        trigger.setBounds(20,65,148,29);
        grid.setBounds(178,65,132,29);
        below.setBounds(417,65,getWidth()-437,29);
        auto body = getLocalBounds().reduced(18,0).withTrimmedTop(107).withTrimmedBottom(17);
        keyPanel = body.removeFromBottom(46);
        body.removeFromBottom(10);
        auto keyRow = keyPanel.reduced(13, 10);
        for (size_t i = 0; i < keyControls.size(); ++i)
        {
            auto cell = keyRow.removeFromLeft(keyRow.getWidth() / int(keyControls.size() - i));
            if (i + 1 < keyControls.size()) cell.removeFromRight(14);
            keyLabels[i] = cell.removeFromLeft(89);
            keyControls[i].setBounds(cell);
        }
        auto controlsArea = body.removeFromLeft(344);
        body.removeFromLeft(11);
        graph = body;
        auto top = graph.reduced(13).removeFromTop(22);
        lockout.setBounds(top.removeFromRight(119));
        lockoutLabel = top.removeFromRight(87);
        for (size_t row = 0; row < 2; ++row)
        {
            auto cells = controlsArea.removeFromTop(128);
            for (size_t col = 0; col < 3; ++col)
            {
                const auto n = row*3+col;
                auto cell = cells.removeFromLeft(111);
                labels[n] = cell.removeFromTop(26);
                knobs[n].setBounds(cell.reduced(9,4));
            }
        }
    }
    void paint(Graphics& g) override
    {
        g.fillAll(surface);
        text(g,"Pulse Duck",{20,13,370,37},26,paper,true);
        text(g,"Zero latency",{20,48,300,14},11,secondary);
        text(g,"Duck below",{330,65,87,29},12.7f,paper,true);
        g.setColour(panel);
        g.fillRoundedRectangle(keyPanel.toFloat(), 8.f);
        g.setColour(stroke);
        g.drawRoundedRectangle(keyPanel.toFloat().reduced(.5f), 8.f, 1.f);
        for (size_t i = 0; i < keyControls.size(); ++i)
            text(g, controls[keyLowCut + i].title, keyLabels[i], 12.7f,
                 keyControls[i].isEnabled() ? paper : secondary, true);
        for (size_t i = 0; i < labels.size(); ++i)
            text(g,controls[depth+i].title,labels[i],12.7f,knobs[i].isEnabled() ? paper : secondary,
                 true,Justification::centred);
        g.setColour(panel);
        g.fillRoundedRectangle(graph.toFloat(),8.f);
        g.setColour(stroke);
        g.drawRoundedRectangle(graph.toFloat().reduced(.5f),8.f,1.f);
        auto body = graph.reduced(13);
        auto heading = body.removeFromTop(24);
        text(g,"Gain envelope",heading.withRight(lockoutLabel.getX()),14,paper,true);
        text(g,controls[keyLockout].title,lockoutLabel,11.8f,lockout.isEnabled()?paper:secondary);
        auto readings = body.removeFromBottom(56);
        body.removeFromBottom(11);
        const auto plot = body.toFloat().reduced(2.f);
        const auto envelope = pulse.envelope();
        const auto attenuation = pulse.read(depth);
        const auto point = [&](double factor,float reduction) {
            return Point<float>{plot.getX()+plot.getWidth()*float(factor),
                plot.getY()+reduction*.87f*plot.getHeight()};
        };
        g.setColour(stroke);
        g.drawRect(plot,1.f);
        g.drawHorizontalLine(roundToInt(point(0,1).y),plot.getX(),plot.getRight());
        Path curve;
        for (int i = 0; i <= 190; ++i)
        {
            const double amount = double(i)/190.;
            const auto at = point(amount,envelope.reductionAt(envelope.duration()*amount));
            if (i == 0) curve.startNewSubPath(at);
            else curve.lineTo(at);
        }
        g.setColour(violet);
        g.strokePath(curve,PathStrokeType(2.f));
        text(g,String(-attenuation,1) + " dB",body.withTrimmedTop(body.getHeight()-30),11,secondary);
        const auto gain = Decibels::gainToDecibels(pulse.gainReading.load(std::memory_order_relaxed),-80.f);
        const auto gainLabel = pulse.read(duckBelow) > 0.f ? String("Low gain  ") : String("Gain  ");
        text(g,gainLabel + String(gain,1) + " dB",readings.removeFromTop(27),13.5f,mint,true);
        const auto activity = pulse.activity.load(std::memory_order_relaxed);
        const auto peak = pulse.keyReading.load(std::memory_order_relaxed);
        const auto status = activity == 4 ? String("Bypassed") : pulse.keyed() ? activity != 2 ? String("Waiting for a sidechain") :
            "Key  " + String(Decibels::gainToDecibels(peak,-90.f),1) + " dBFS" :
            activity == 1 ? String("Following the host grid") : String("Waiting for host transport");
        text(g,status,readings,12,secondary);
    }

  private:
    static void text(Graphics& g,const String& label,Rectangle<int> where,float size,Colour colour,
                     bool heavy = false,Justification alignment = Justification::centredLeft)
    {
        g.setColour(colour);
        g.setFont(brand::font(size,heavy));
        g.drawFittedText(label,where,alignment,1,.86f);
    }
    void refresh()
    {
        const auto useKey = pulse.keyed();
        grid.setEnabled(!useKey);
        knobs.back().setEnabled(useKey);
        lockout.setEnabled(useKey);
        for (auto& slider : keyControls) slider.setEnabled(useKey);
        if (factory.getSelectedId() != pulse.getCurrentProgram()+1)
            factory.setSelectedId(pulse.getCurrentProgram()+1,dontSendNotification);
        repaint();
    }
    void timerCallback() override { refresh(); }
    Pulse& pulse;
    ComboBox factory,trigger,grid;
    std::unique_ptr<AudioProcessorValueTreeState::ComboBoxAttachment> modeLink,divisionLink;
    Slider below, lockout;
    std::unique_ptr<AudioProcessorValueTreeState::SliderAttachment> belowLink, lockoutLink;
    std::array<Slider,6> knobs;
    std::array<Slider,3> keyControls;
    std::array<Rectangle<int>,6> labels;
    std::array<Rectangle<int>,3> keyLabels;
    std::array<std::unique_ptr<AudioProcessorValueTreeState::SliderAttachment>,6> links;
    std::array<std::unique_ptr<AudioProcessorValueTreeState::SliderAttachment>,3> keyLinks;
    Rectangle<int> graph,lockoutLabel,keyPanel;
};

AudioProcessorEditor* Pulse::createEditor() { return new PulseEditor(*this); }
}

std::unique_ptr<juce::AudioProcessor> makePulseDuck()
{
    return std::make_unique<Pulse>();
}
}
