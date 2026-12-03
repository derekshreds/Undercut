#include "CrestTransient.h"
#include "../Source/UI/BrandFonts.h"
#include <algorithm>
#include <array>
#include <cmath>

namespace studio::devices
{
namespace
{
using namespace juce;

enum Control { attack, body, mix, trim, detectorHP, stereoLink, shapeLowCut, timing, count };
struct ControlInfo
{
    const char* id;
    const char* name;
    const char* unit;
    const char* tooltip;
    float min, max, neutral;
};
constexpr std::array<ControlInfo,count> controls{{
    {"attack", "Attack", "dB", "Boost or soften the front of a hit.", -12.f, 12.f, 0.f},
    {"body", "Body", "dB", "Lift or shorten the decay of a hit.", -12.f, 12.f, 0.f},
    {"mix", "Mix", "%", "Blend the dry signal with the shaped signal.", 0.f, 100.f, 100.f},
    {"trim", "Output trim", "dB", "Adjust the level after the dry and shaped signals are blended.", -12.f, 12.f, 0.f},
    {"detectorHP", "Detector high-pass", "Hz", "Reduce low-frequency influence on the envelope detectors.", 0.f, 500.f, 0.f},
    {"stereoLink", "Stereo link", "%", "Set how much both channels share the same transient and body gain.", 0.f, 100.f, 100.f},
    {"shapeLowCut", "Shape low cut", "Hz", "Keep low frequencies steady by applying Attack and Body changes above this cutoff.", 0.f, 500.f, 0.f},
    {"timing", "Timing", "%", "Scale the Attack and Body envelope times. Use shorter timing for closely spaced hits or longer timing for a broader contour.", 25.f, 250.f, 100.f}
}};
struct Preset { const char* name; std::array<float,count> values; };
constexpr std::array<Preset,5> presets{{
    {"Percussion Focus", { 4.f, -2.6f, 100.f, -.5f, 0.f, 100.f, 0.f, 100.f}},
    {"Soft Front",       {-4.f,  1.5f, 100.f,  .2f, 0.f, 100.f, 0.f, 100.f}},
    {"Drum Room",        {  .8f, 5.5f,  75.f, -.7f, 0.f, 100.f, 0.f, 100.f}},
    {"Tight Kick",       { 3.f, -5.8f, 100.f,  .0f, 0.f, 100.f, 0.f, 100.f}},
    {"Mix Lift",         { 2.f,  1.6f,  45.f, -.2f, 0.f, 100.f, 0.f, 100.f}}
}};

AudioProcessorValueTreeState::ParameterLayout makeLayout()
{
    AudioProcessorValueTreeState::ParameterLayout layout;
    for (size_t i = 0; i < controls.size(); ++i)
    {
        const auto& control = controls[i];
        auto attributes = AudioParameterFloatAttributes().withLabel(control.unit);
        const bool filterCutoff = i == detectorHP || i == shapeLowCut;
        if (filterCutoff)
            attributes = attributes.withStringFromValueFunction([](float hz,int) {
                return hz == 0.f ? String("Off") : String(roundToInt(hz)) + " Hz";
            });
        if (i == stereoLink)
            attributes = attributes.withStringFromValueFunction([](float percent,int) {
                return String(percent,1) + " %";
            });
        if (i == timing)
            attributes = attributes.withStringFromValueFunction([](float percent,int) {
                return String(roundToInt(percent)) + " %";
            });
        const int hint = i == timing ? 5 : i == shapeLowCut ? 4 : i == stereoLink ? 3 : i == detectorHP ? 2 : 1;
        layout.add(std::make_unique<AudioParameterFloat>(ParameterID{control.id,hint},control.name,
            NormalisableRange<float>{control.min,control.max,filterCutoff || i == timing ? 1.f : .1f},presets.front().values[i],
            attributes));
    }
    return layout;
}

float curve(float difference, float deadZone) noexcept
{
    const auto position = jlimit(0.f,1.f,(difference-deadZone)/(1.f-deadZone));
    return position*position*(3.f-2.f*position);
}

struct Detector
{
    float update(float peak, float rise, float fall) noexcept
    {
        const auto difference = peak-level;
        level += (difference > 0.f ? rise : fall)*difference;
        return level;
    }
    float level = 0.f;
};

enum TimingCoefficient { edgeRise, edgeFall, bedRise, bedFall, gainRise, gainFall, timingCoefficientCount };

std::array<float, timingCoefficientCount> contourTiming(double rate, float percent)
{
    const auto scaledRate = rate * (double(percent) / 100.);
    const auto detectorResponse = [scaledRate](double ms) { return float(1. - std::exp(-1000. / (ms * scaledRate))); };
    return {detectorResponse(.17), detectorResponse(20.), detectorResponse(22.), detectorResponse(52.),
            float(1. - std::exp(-1. / (.00050 * scaledRate))), float(1. - std::exp(-1. / (.0030 * scaledRate)))};
}

struct DetectorHighPass
{
    float process(float input,double coefficient) noexcept
    {
        const auto delta = coefficient * (input - low);
        const auto high = input - (low + delta);
        low += 2. * delta;
        return float(high);
    }
    double low = 0.;
};

struct ShapeHighPass
{
    double process(double sample, double a1, double a2, double a3) noexcept
    {
        const auto difference = sample - second;
        const auto band = a1 * first + a2 * difference;
        const auto low = second + a2 * first + a3 * difference;
        first = 2. * band - first;
        second = 2. * low - second;
        return sample - MathConstants<double>::sqrt2 * band - low;
    }
    double first = 0., second = 0.;
};

class Crest final : public AudioProcessor
{
public:
    Crest() : AudioProcessor(BusesProperties().withInput("In",AudioChannelSet::stereo(),true)
                                             .withOutput("Out",AudioChannelSet::stereo(),true)),
              state(*this,nullptr,"CrestTransient",makeLayout())
    {
        for (size_t i = 0; i < controls.size(); ++i) raw[i] = state.getRawParameterValue(controls[i].id);
    }
    const String getName() const override { return "Crest Transient"; }
    bool acceptsMidi() const override { return false; }
    bool producesMidi() const override { return false; }
    bool isMidiEffect() const override { return false; }
    bool hasEditor() const override { return true; }
    AudioProcessorEditor* createEditor() override;
    double getTailLengthSeconds() const override
    {
        const auto cutoff = raw[shapeLowCut]->load(std::memory_order_relaxed);
        return std::isfinite(cutoff) && cutoff > 0.f ? 3. / jlimit(1.f,500.f,cutoff) + .025 : 0.;
    }
    bool isBusesLayoutSupported(const BusesLayout& layout) const override
    {
        const auto input = layout.getMainInputChannelSet();
        return (input == AudioChannelSet::mono() || input == AudioChannelSet::stereo())
            && input == layout.getMainOutputChannelSet();
    }

    int getNumPrograms() override { return int(presets.size()); }
    int getCurrentProgram() override { return program.load(std::memory_order_relaxed); }
    const String getProgramName(int index) override
    {
        return isPositiveAndBelow(index,getNumPrograms()) ? String(presets[size_t(index)].name) : String();
    }
    void setCurrentProgram(int index) override
    {
        if (!isPositiveAndBelow(index,getNumPrograms())) return;
        for (size_t i = 0; i < controls.size(); ++i)
            if (auto* parameter = state.getParameter(controls[i].id))
                parameter->setValueNotifyingHost(parameter->convertTo0to1(presets[size_t(index)].values[i]));
        program.store(index,std::memory_order_relaxed);
    }
    void changeProgramName(int,const String&) override {}
    void getStateInformation(MemoryBlock& output) override
    {
        auto copy = state.copyState();
        copy.setProperty("factoryProgram",getCurrentProgram(),nullptr);
        if (auto xml = copy.createXml()) copyXmlToBinary(*xml,output);
    }
    void setStateInformation(const void* data,int size) override
    {
        auto xml = getXmlFromBinary(data,size);
        if (!xml || !xml->hasTagName("CrestTransient")) return;
        auto copy = ValueTree::fromXml(*xml);
        for (const auto control : {detectorHP, stereoLink, shapeLowCut, timing})
        {
            const auto& info = controls[control];
            if (!copy.getChildWithProperty("id",info.id).isValid())
            {
                ValueTree parameter("PARAM");
                parameter.setProperty("id",info.id,nullptr);
                parameter.setProperty("value",info.neutral,nullptr);
                copy.appendChild(parameter,nullptr);
            }
        }
        program.store(jlimit(0,getNumPrograms()-1,int(copy.getProperty("factoryProgram",0))),std::memory_order_relaxed);
        state.replaceState(copy);
    }

    void prepareToPlay(double sampleRate,int) override
    {
        const auto rate = std::isfinite(sampleRate) ? jlimit(1000.,768000.,sampleRate) : 48000.;
        meterRate = float(-1./(.115*rate));
        for (auto& setting : settings) setting.reset(rate,.012);
        for (auto& coefficient : envelopeTiming) coefficient.reset(rate,.018);
        active.reset(rate,.009);
        detectorRate = rate;
        detectorBlend.reset(rate,.020);
        detectorPole.reset(rate,.020);
        link.reset(rate,.012);
        shapeBlend.reset(rate,.025);
        shapePole.reset(rate,.025);
        firstBlock = true;
        shapeDb = 0.f;
        channelShapeDb = {};
        reset();
        setLatencySamples(0);
    }
    void releaseResources() override {}
    void reset() override
    {
        fast.level = slow.level = 0.f;
        for (auto& detector : channelFast) detector.level = 0.f;
        for (auto& detector : channelSlow) detector.level = 0.f;
        highPass = {};
        residualFilters = {};
        // Keep the last gain when the host seeks, and let the envelope move it smoothly.
        auto reading = Decibels::decibelsToGain(shapeDb);
        gainReading.store(reading,std::memory_order_relaxed);
        boostReading.store(jmax(1.f,reading),std::memory_order_relaxed);
        cutReading.store(jmin(1.f,reading),std::memory_order_relaxed);
    }
    void processBlock(AudioBuffer<float>& buffer,MidiBuffer&) override { render(buffer,false); }
    void processBlockBypassed(AudioBuffer<float>& buffer,MidiBuffer&) override { render(buffer,true); }

    AudioProcessorValueTreeState state;
    std::atomic<float> gainReading{1.f}, boostReading{1.f}, cutReading{1.f};

private:
    void render(AudioBuffer<float>& buffer,bool bypass)
    {
        ScopedNoDenormals guard;
        const int channels = jmin(getMainBusNumOutputChannels(),buffer.getNumChannels());
        const int samples = buffer.getNumSamples();
        if (channels <= 0 || samples <= 0) return;

        const auto activeTarget = bypass ? 0.f : 1.f;
        const auto cutoff = raw[detectorHP]->load(std::memory_order_relaxed);
        const auto filtered = std::isfinite(cutoff) && cutoff > 0.f;
        const auto linkValue = raw[stereoLink]->load(std::memory_order_relaxed);
        const auto linkTarget = std::isfinite(linkValue) ? jlimit(0.f,100.f,linkValue) : 100.f;
        const auto lowCut = raw[shapeLowCut]->load(std::memory_order_relaxed);
        const bool protect = std::isfinite(lowCut) && lowCut > 0.f;
        const auto timeValue = raw[timing]->load(std::memory_order_relaxed);
        const auto& timeControl = controls[timing];
        const auto timeTarget = std::isfinite(timeValue) ? jlimit(timeControl.min, timeControl.max, timeValue) : timeControl.neutral;
        if (firstBlock || timeTarget != lastTiming)
        {
            lastTiming = timeTarget;
            const auto next = contourTiming(detectorRate, timeTarget);
            for (size_t i = 0; i < envelopeTiming.size(); ++i)
            {
                if (firstBlock) envelopeTiming[i].setCurrentAndTargetValue(next[i]);
                else envelopeTiming[i].setTargetValue(next[i]);
            }
        }
        const auto cutTarget = protect ? std::tan(MathConstants<double>::pi *
                                                   std::min(double(jlimit(1.f,500.f,lowCut)) / detectorRate, .45)) : 0.;
        const auto coefficient = [rate = detectorRate](double hz) {
            const auto pole = std::tan(MathConstants<double>::pi * std::min(hz / rate,.45));
            return pole / (1. + pole);
        };
        // Hosts can restore saved parameters after prepare and before their first audio block.
        if (firstBlock)
        {
            for (size_t i = 0; i < settings.size(); ++i)
                settings[i].setCurrentAndTargetValue(raw[i]->load(std::memory_order_relaxed));
            active.setCurrentAndTargetValue(activeTarget);
            detectorBlend.setCurrentAndTargetValue(filtered ? 1.f : 0.f);
            detectorPole.setCurrentAndTargetValue(coefficient(filtered ? jlimit(1.f,500.f,cutoff) : 80.f));
            link.setCurrentAndTargetValue(linkTarget);
            shapeBlend.setCurrentAndTargetValue(protect ? 1.f : 0.f);
            shapePole.setCurrentAndTargetValue(cutTarget);
            firstBlock = false;
        }
        else
        {
            for (size_t i = 0; i < settings.size(); ++i)
                settings[i].setTargetValue(raw[i]->load(std::memory_order_relaxed));
            active.setTargetValue(activeTarget);
            detectorBlend.setTargetValue(filtered ? 1.f : 0.f);
            link.setTargetValue(linkTarget);
            if (protect)
            {
                if (shapeBlend.getCurrentValue() == 0.f)
                {
                    residualFilters = {};
                    shapePole.setCurrentAndTargetValue(cutTarget);
                }
                else shapePole.setTargetValue(cutTarget);
            }
            shapeBlend.setTargetValue(protect ? 1.f : 0.f);
            if (filtered)
                detectorPole.setTargetValue(coefficient(jlimit(1.f,500.f,cutoff)));
        }
        auto* left = buffer.getWritePointer(0);
        auto* right = channels > 1 ? buffer.getWritePointer(1) : nullptr;
        float lastGain = 1.f, maxGain = 1.f, minGain = 1.f;
        const bool runShapeCut = protect || shapeBlend.getCurrentValue() > 0.f;

        for (int i = 0; i < samples; ++i)
        {
            const float l = std::isfinite(left[i]) ? left[i] : 0.f;
            const float r = right && std::isfinite(right[i]) ? right[i] : 0.f;
            const auto pole = detectorPole.getNextValue();
            const auto keyLeft = highPass[0].process(l,pole);
            const auto keyRight = highPass[1].process(r,pole);
            const auto keyAmount = detectorBlend.getNextValue();
            auto peak = jmax(std::abs(l),std::abs(r));
            if (keyAmount != 0.f)
            {
                const auto keyPeak = jmax(std::abs(keyLeft),std::abs(keyRight));
                peak = keyAmount == 1.f ? keyPeak : peak + (keyPeak - peak) * keyAmount;
            }
            const auto attackDb = settings[attack].getNextValue();
            const auto bodyDb = settings[body].getNextValue();
            std::array<float, timingCoefficientCount> times;
            for (size_t index = 0; index < times.size(); ++index)
                times[index] = envelopeTiming[index].getNextValue();
            const auto updateShape = [&](float amplitude,Detector& quick,Detector& slowDetector,float& db)
            {
                const auto edge = quick.update(jmin(64.f,amplitude), times[edgeRise], times[edgeFall]);
                const auto bed = slowDetector.update(edge, times[bedRise], times[bedFall]);
                // A normalized dead zone keeps carrier ripple from reshaping a sustained signal.
                const auto difference = (edge-bed)/(jmax(edge,bed)+.001f);
                const auto target = attackDb*curve(difference,.09f) + bodyDb*curve(-difference,.12f);
                const auto delta = target-db;
                db = std::abs(delta) <= 1.e-6f ? target :
                    db + (std::abs(target) > std::abs(db) ? times[gainRise] : times[gainFall])*delta;
            };
            updateShape(peak,fast,slow,shapeDb);
            const auto linked = link.getNextValue();
            if (right)
            {
                // Track both envelopes at every setting so automating link never wakes a cold detector.
                const auto localKey = [keyAmount](float sample,float filteredSample)
                {
                    const auto unfiltered = std::abs(sample);
                    if (keyAmount == 0.f) return unfiltered;
                    const auto key = std::abs(filteredSample);
                    return keyAmount == 1.f ? key : unfiltered + (key-unfiltered)*keyAmount;
                };
                updateShape(localKey(l,keyLeft),channelFast[0],channelSlow[0],channelShapeDb[0]);
                updateShape(localKey(r,keyRight),channelFast[1],channelSlow[1],channelShapeDb[1]);
            }
            const auto wet = settings[mix].getNextValue()*.01f;
            const auto outputGain = Decibels::decibelsToGain(settings[trim].getNextValue());
            const auto amount = active.getNextValue();
            const auto focus = runShapeCut ? shapeBlend.getNextValue() : 0.f;
            const auto corner = runShapeCut ? shapePole.getNextValue() : 0.;
            const auto a1 = runShapeCut ? 1. / (1. + corner*(MathConstants<double>::sqrt2 + corner)) : 0.;
            const auto a2 = a1 * corner, a3 = a2 * corner;
            const auto write = [&](int channel, float sample, float envelope) {
                const auto original = sample * (1.f + (envelope*outputGain-1.f)*amount);
                if (!runShapeCut) return original;
                const auto residual = sample * (envelope - 1.f);
                auto& path = residualFilters[size_t(channel)];
                const auto high = float(path[1].process(path[0].process(residual,a1,a2,a3),a1,a2,a3));
                if (focus == 0.f || wet == 0.f || amount == 0.f) return original;
                const auto shaped = sample + (focus == 1.f ? high : residual + focus*(high - residual));
                return sample + (shaped * outputGain - sample) * amount;
            };
            if (right && linked != 100.f)
            {
                const auto local = 1.f-linked*.01f;
                const auto leftDb = linked == 0.f ? channelShapeDb[0] : shapeDb + (channelShapeDb[0]-shapeDb)*local;
                const auto rightDb = linked == 0.f ? channelShapeDb[1] : shapeDb + (channelShapeDb[1]-shapeDb)*local;
                const auto leftShape = 1.f + (Decibels::decibelsToGain(leftDb)-1.f)*wet;
                const auto rightShape = 1.f + (Decibels::decibelsToGain(rightDb)-1.f)*wet;
                left[i] = write(0,l,leftShape);
                right[i] = write(1,r,rightShape);
                const auto leftReading = 1.f + (leftShape-1.f)*amount;
                const auto rightReading = 1.f + (rightShape-1.f)*amount;
                const auto boost = jmax(leftReading,rightReading);
                const auto cut = jmin(leftReading,rightReading);
                lastGain = std::abs(leftDb) >= std::abs(rightDb) ? leftReading : rightReading;
                maxGain = jmax(maxGain,boost);
                minGain = jmin(minGain,cut);
                continue;
            }
            const auto shaped = 1.f + (Decibels::decibelsToGain(shapeDb)-1.f)*wet;
            lastGain = 1.f + (shaped-1.f)*amount;
            left[i] = write(0,l,shaped);
            if (right) right[i] = write(1,r,shaped);
            maxGain = jmax(maxGain,lastGain);
            minGain = jmin(minGain,lastGain);
        }

        const auto decay = std::exp(meterRate*float(samples));
        boostReading.store(jmax(maxGain,1.f+(boostReading.load(std::memory_order_relaxed)-1.f)*decay),
                           std::memory_order_relaxed);
        cutReading.store(jmin(minGain,1.f+(cutReading.load(std::memory_order_relaxed)-1.f)*decay),
                         std::memory_order_relaxed);
        gainReading.store(lastGain,std::memory_order_relaxed);
    }

    Detector fast, slow;
    std::array<Detector,2> channelFast, channelSlow;
    std::array<float,2> channelShapeDb{};
    std::array<DetectorHighPass,2> highPass;
    std::array<std::array<ShapeHighPass,2>,2> residualFilters;
    std::array<std::atomic<float>*,count> raw{};
    std::array<SmoothedValue<float>,detectorHP> settings;
    std::array<SmoothedValue<float>,timingCoefficientCount> envelopeTiming;
    SmoothedValue<float> active{1.f};
    SmoothedValue<float> detectorBlend, shapeBlend;
    SmoothedValue<float> link{100.f};
    SmoothedValue<double> detectorPole, shapePole;
    std::atomic<int> program{0};
    float shapeDb = 0.f, meterRate = -.00018f, lastTiming = 100.f;
    double detectorRate = 48000.;
    bool firstBlock = true;
};

const Colour background{0xff15191e}, panel{0xff20272e}, outline{0xff3e4a51}, paper{0xfff0f3f1},
    muted{0xffb8c2c6}, amber{0xfff8b578}, green{0xff87d6bc};

class CrestEditor final : public AudioProcessorEditor, private Timer
{
public:
    explicit CrestEditor(Crest& owner) : AudioProcessorEditor(owner), crest(owner)
    {
        for (int i = 0; i < crest.getNumPrograms(); ++i) preset.addItem(crest.getProgramName(i),i+1);
        preset.setTitle("Factory preset");
        preset.setSelectedId(crest.getCurrentProgram()+1,dontSendNotification);
        preset.onChange = [this] {
            if (preset.getSelectedId() > 0) crest.setCurrentProgram(preset.getSelectedId()-1);
        };
        addAndMakeVisible(preset);
        for (size_t i = 0; i < knobs.size(); ++i)
        {
            const auto& info = controls[i];
            auto& knob = knobs[i];
            const auto accent = i == attack ? amber : i == body ? green : paper;
            knob.setSliderStyle(Slider::RotaryHorizontalVerticalDrag);
            knob.setTextBoxStyle(Slider::TextBoxBelow,false,79,22);
            knob.setTitle(info.name);
            knob.setTooltip(info.tooltip);
            knob.setTextValueSuffix(" " + String(info.unit));
            knob.setColour(Slider::rotarySliderFillColourId,accent);
            knob.setColour(Slider::rotarySliderOutlineColourId,outline);
            knob.setColour(Slider::thumbColourId,paper);
            knob.setColour(Slider::textBoxTextColourId,paper);
            knob.setColour(Slider::textBoxBackgroundColourId,background);
            knob.setColour(Slider::textBoxOutlineColourId,outline);
            addAndMakeVisible(knob);
            links[i] = std::make_unique<AudioProcessorValueTreeState::SliderAttachment>(crest.state,info.id,knob);
            knob.setDoubleClickReturnValue(true,info.neutral);
        }
        const auto addSlider = [&](Slider& slider,Control control,Colour accent) {
            const auto& info = controls[control];
            slider.setTitle(info.name);
            slider.setTooltip(info.tooltip);
            slider.setSliderStyle(Slider::LinearHorizontal);
            slider.setTextBoxStyle(Slider::TextBoxRight,false,64,23);
            slider.setColour(Slider::trackColourId,accent);
            slider.setColour(Slider::thumbColourId,paper);
            slider.setColour(Slider::textBoxTextColourId,paper);
            slider.setColour(Slider::textBoxBackgroundColourId,background);
            slider.setColour(Slider::textBoxOutlineColourId,outline);
            addAndMakeVisible(slider);
            return std::make_unique<AudioProcessorValueTreeState::SliderAttachment>(crest.state,info.id,slider);
        };
        detectorAttachment = addSlider(detectorCut,detectorHP,green);
        stereoAttachment = addSlider(stereoLinkSlider,stereoLink,amber);
        shapeAttachment = addSlider(shapeCut,shapeLowCut,green);
        timingAttachment = addSlider(timingSlider,timing,amber);
        shapeCut.setDoubleClickReturnValue(true,0.);
        timingSlider.setDoubleClickReturnValue(true,controls[timing].neutral);
        setSize(720,378);
        startTimerHz(30);
    }

    int getControlParameterIndex(Component& control) override
    {
        if (&control == &shapeCut || shapeCut.isParentOf(&control))
            return crest.state.getParameter(controls[shapeLowCut].id)->getParameterIndex();
        if (&control == &timingSlider || timingSlider.isParentOf(&control))
            return crest.state.getParameter(controls[timing].id)->getParameterIndex();
        return -1;
    }

    void resized() override
    {
        preset.setBounds(getWidth()-221,18,202,29);
        auto area = getLocalBounds().reduced(18,0).withTrimmedTop(71).withTrimmedBottom(18);
        auto controlsArea = area.removeFromLeft(267);
        area.removeFromLeft(13);
        graph = area;
        auto headings = graph.reduced(13);
        auto heading = headings.removeFromTop(23);
        detectorCut.setBounds(heading.removeFromRight(162));
        detectorLabel = heading.removeFromRight(112);
        headings.removeFromTop(3);
        auto stereo = headings.removeFromTop(23);
        stereoLinkSlider.setBounds(stereo.removeFromRight(162));
        stereoLabel = stereo.removeFromRight(112);
        headings.removeFromTop(3);
        auto cutoff = headings.removeFromTop(23);
        shapeCut.setBounds(cutoff.removeFromRight(162));
        shapeLabel = cutoff.removeFromRight(112);
        headings.removeFromTop(3);
        auto time = headings.removeFromTop(23);
        timingSlider.setBounds(time.removeFromRight(162));
        timingLabel = time.removeFromRight(112);
        for (size_t row = 0; row < 2; ++row)
        {
            auto cells = controlsArea.removeFromTop((getHeight()-89)/2);
            for (size_t col = 0; col < 2; ++col)
            {
                const auto i = row*2+col;
                auto cell = cells.removeFromLeft(133);
                labels[i] = cell.removeFromTop(24);
                knobs[i].setBounds(cell.reduced(12,4));
            }
        }
    }

    void paint(Graphics& g) override
    {
        g.fillAll(background);
        drawText(g,"Crest Transient",{19,12,370,37},26,paper,true);
        for (size_t i = 0; i < knobs.size(); ++i)
            drawText(g,controls[i].name,labels[i],13,i == attack ? amber : i == body ? green : paper,
                     true,Justification::centred);

        g.setColour(panel);
        g.fillRoundedRectangle(graph.toFloat(),8.f);
        g.setColour(outline);
        g.drawRoundedRectangle(graph.toFloat().reduced(.5f),8.f,1.f);
        auto area = graph.reduced(13);
        drawText(g,"Envelope gain",area.removeFromTop(21),14,paper,true);
        drawText(g,controls[detectorHP].name,detectorLabel,12,muted,false,Justification::centred);
        drawText(g,controls[stereoLink].name,stereoLabel,12,muted,false,Justification::centred);
        drawText(g,controls[shapeLowCut].name,shapeLabel,12,muted,false,Justification::centred);
        drawText(g,controls[timing].name,timingLabel,12,muted,false,Justification::centred);
        const auto footer = area.removeFromBottom(27);
        area.removeFromTop(86);
        area.removeFromBottom(9);
        auto scales = area.removeFromLeft(45);
        const auto plot = area.reduced(1,5).toFloat();
        const auto y = [&](float gainDb)
        {
            return jmap(jlimit(-12.f,12.f,gainDb),-12.f,12.f,plot.getBottom(),plot.getY());
        };
        for (int db : {-12,0,12})
        {
            const auto level = roundToInt(y(float(db)));
            g.setColour(outline.withMultipliedAlpha(db == 0 ? 1.f : .48f));
            g.drawHorizontalLine(level,plot.getX(),plot.getRight());
            const auto label = (db > 0 ? "+" : "") + String(db) + " dB";
            drawText(g,label,{scales.getX(),level-9,scales.getWidth(),18},10.5f,muted);
        }

        Path line;
        for (size_t i = 0; i < history.size(); ++i)
        {
            const auto& mark = history[(next+i)%history.size()];
            const auto x = plot.getX()+float(i)*plot.getWidth()/float(history.size()-1);
            g.setColour(amber.withAlpha(.22f));
            g.drawLine(x,y(0.f),x,y(mark.boost),2.f);
            g.setColour(green.withAlpha(.25f));
            g.drawLine(x,y(0.f),x,y(mark.cut),2.f);
            if (i == 0) line.startNewSubPath(x,y(mark.current));
            else line.lineTo(x,y(mark.current));
        }
        g.setColour(paper.withAlpha(.85f));
        g.strokePath(line,PathStrokeType(1.35f));

        const auto reading = history[(next+history.size()-1)%history.size()].current;
        drawText(g,"Gain  " + (reading >= .05f ? String("+") : String()) + String(reading,1) + " dB",
                 footer,12,reading < -.05f ? green : amber,true);
        drawText(g,"Last 4 seconds",footer,11,muted,false,Justification::centredRight);
    }

private:
    static void drawText(Graphics& g,const String& text,Rectangle<int> area,float size,Colour colour,
                         bool bold = false,Justification alignment = Justification::centredLeft)
    {
        g.setColour(colour);
        g.setFont(brand::font(size,bold));
        g.drawFittedText(text,area,alignment,1,.87f);
    }
    void timerCallback() override
    {
        if (preset.getSelectedId() != crest.getCurrentProgram()+1)
            preset.setSelectedId(crest.getCurrentProgram()+1,dontSendNotification);
        history[next] = {Decibels::gainToDecibels(crest.gainReading.load(std::memory_order_relaxed)),
                         Decibels::gainToDecibels(crest.boostReading.load(std::memory_order_relaxed)),
                         Decibels::gainToDecibels(crest.cutReading.load(std::memory_order_relaxed))};
        next = (next+1)%history.size();
        repaint(graph);
    }
    Crest& crest;
    ComboBox preset;
    TooltipWindow tooltips{this};
    std::array<Slider,detectorHP> knobs;
    std::array<Rectangle<int>,detectorHP> labels;
    std::array<std::unique_ptr<AudioProcessorValueTreeState::SliderAttachment>,detectorHP> links;
    Slider detectorCut, stereoLinkSlider, shapeCut, timingSlider;
    std::unique_ptr<AudioProcessorValueTreeState::SliderAttachment> detectorAttachment, stereoAttachment, shapeAttachment, timingAttachment;
    Rectangle<int> graph, detectorLabel, stereoLabel, shapeLabel, timingLabel;
    struct Mark { float current = 0.f, boost = 0.f, cut = 0.f; };
    std::array<Mark,120> history{};
    size_t next = 0;
};

AudioProcessorEditor* Crest::createEditor() { return new CrestEditor(*this); }
}

std::unique_ptr<juce::AudioProcessor> makeCrestTransient()
{
    return std::make_unique<Crest>();
}
}
