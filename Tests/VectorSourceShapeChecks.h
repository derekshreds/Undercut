#pragma once

#include "VectorSawBlendChecks.h"
#include "VectorVoiceLfoChecks.h"
#include <complex>
#include <functional>

namespace studio::vectorSourceShapeChecks
{
using namespace juce;
using vectorSawBlendChecks::set;
using vectorFilterSlopeChecks::difference;
using vectorMod::SourceShape;

constexpr double rate = 48000.;
constexpr int frames = 102400, period = 24000, shapeChange = 51968;

inline void require(bool pass, const String& issue)
{
    if (!pass) throw std::runtime_error(("Vector source shape: " + issue).toStdString());
}

inline void patch(VectorSynth& synth, SourceShape shape)
{
    synth.setCurrentProgram(42);
    for (int slot = 0; slot < vectorMod::slots; ++slot)
    {
        set(synth,vectorMod::id(slot,"MacroSource"),0.f);
        set(synth,vectorMod::id(slot,"Depth"),0.f);
        set(synth,vectorMod::id(slot,"TextureTarget"),0.f);
    }
    for (const auto& [id,value] : std::initializer_list<std::pair<const char*,float>>{
        {"route4Source",float(vectorMod::lfo2)}, {"route4Target",float(vectorMod::targetCount + vectorMod::cutoff)},
        {"route4Depth",52.f}, {"route4Shape",float(shape)},
        {"route5Source",float(vectorMod::lfo2)}, {"route5Target",float(vectorMod::targetCount + vectorMod::pan)},
        {"route5Depth",62.f}, {"voiceLfoSync",8.f}, {"voiceLfoAnchor",1.f}, {"voiceLfoWave",0.f},
        {"voiceLfoPhase",0.f}, {"voiceLfoFade",0.f}, {"oscCShape",0.f}, {"oscCUnison",1.f},
        {"oscCDetune",0.f}, {"oscCLevel",88.f}, {"oscCPwmDepth",0.f}, {"oscDLevel",0.f},
        {"layerBCutoff",280.f}, {"layerBResonance",18.f}, {"layerBEnvAmount",0.f}, {"layerBLevel",52.f},
        {"layerBFilterDrive",0.f}, {"layerBPhaseScatter",0.f}, {"layerBPitchDrift",0.f},
        {"stereoKeyTrack",0.f}, {"delayMix",0.f}})
        set(synth,id,value);
}

inline AudioBuffer<float> render(AudioProcessor& synth, const std::function<void()>& automate = {})
{
    vectorVoiceLfoChecks::Host clock;
    clock.position.setIsPlaying(true);
    clock.position.setBpm(120.);
    synth.releaseResources();
    synth.setPlayHead(&clock);
    synth.setRateAndBufferSizeDetails(rate,128);
    synth.prepareToPlay(rate,128);
    AudioBuffer<float> audio(2,frames);
    MidiBuffer midi;
    for (int at=0;at<frames;at+=128)
    {
        clock.position.setPpqPosition(double(at) / period);
        clock.position.setTimeInSamples(at);
        if (at == shapeChange && automate) automate();
        if (at == 0) midi.addEvent(MidiMessage::noteOn(1,33,.86f),0);
        AudioBuffer<float> part(audio.getArrayOfWritePointers(),2,at,128);
        synth.processBlock(part,midi);
        midi.clear();
    }
    synth.setPlayHead(nullptr);
    return audio;
}

inline double harmonics(const AudioBuffer<float>& audio, bool positive)
{
    constexpr int count=2304;
    constexpr auto tau=MathConstants<double>::twoPi;
    const int at=3*period+(positive?period/4:3*period/4)-count/2;
    double power=0.;
    for (int n=2;n<=8;++n)
    {
        std::complex<double> tone{};
        for (int i=0;i<count;++i)
        {
            const double window=.5-.5*std::cos(tau*i/count);
            const double mid=.5*(audio.getSample(0,at+i)+audio.getSample(1,at+i));
            tone+=window*mid*std::polar(1.,tau*110.*n*i/rate);
        }
        power+=std::norm(tone);
    }
    return 4.*std::sqrt(power)/count;
}

inline void oldComparison(VectorSynth& synth)
{
    patch(synth,SourceShape::original);
    synth.selectComparisonSlot(1);
    set(synth,"layerBCutoff",840.f);
    synth.selectComparisonSlot(0);
    MemoryBlock state;
    synth.getStateInformation(state);
    VectorSynth reference;
    reference.setStateInformation(state.getData(),int(state.getSize()));
    reference.selectComparisonSlot(1);
    auto xml=AudioProcessor::getXmlFromBinary(state.getData(),int(state.getSize()));
    require(xml!=nullptr,"could not open the A/B state");
    auto legacy=ValueTree::fromXml(*xml);
    for (int slot=0;slot<vectorMod::slots;++slot)
        legacy.removeChild(legacy.getChildWithProperty("id",vectorMod::id(slot,"Shape")),nullptr);
    MemoryOutputStream comparison;
    require(Base64::convertFromBase64(comparison,legacy["patchComparison"].toString()),
            "missing parked comparison");
    MemoryInputStream data(comparison.getData(),comparison.getDataSize(),false);
    MemoryOutputStream old;
    for (int i=0;i<3;++i) old.writeInt(data.readInt());
    const auto count=data.readInt();
    constexpr int historicalCount=221;
    require(count==synth.getParameters().size() && count>=historicalCount+vectorMod::slots,
            "missing append-only fields in A/B state");
    old.writeInt(historicalCount);
    for (int i=0;i<historicalCount;++i) old.writeFloat(data.readFloat());
    data.skipNextBytes((count-historicalCount) * sizeof(float));
    old.writeFromInputStream(data,-1);
    legacy.setProperty("patchComparison",Base64::toBase64(old.getData(),old.getDataSize()),nullptr);
    AudioProcessor::copyXmlToBinary(*legacy.createXml(),state);
    set(synth,"route4Shape",3.f);
    synth.setStateInformation(state.getData(),int(state.getSize()));
    require(synth.activeComparisonSlot()==0 && synth.state.getRawParameterValue("route4Shape")->load()==0.f,
            "earlier A retained an active source shape");
    synth.selectComparisonSlot(1);
    require(synth.activeComparisonSlot()==1 && synth.state.getRawParameterValue("route4Shape")->load()==0.f &&
            std::abs(synth.state.getRawParameterValue("layerBCutoff")->load()-840.f)<.001f &&
            difference(render(synth),render(reference),0,frames)==0.f,
            "older parked B lost its cutoff or inherited source shaping");
}

inline void check()
{
    VectorSynth synth;
    for (int slot=0;slot<vectorMod::slots;++slot)
    {
        const auto* choice=dynamic_cast<AudioParameterChoice*>(synth.state.getParameter(vectorMod::id(slot,"Shape")));
        require(choice && choice->getParameterIndex()==221+slot && choice->getVersionHint()==32 &&
                choice->choices==vectorMod::sourceShapes() && choice->isAutomatable(),
                "a source selector moved an existing parameter or changed its host choices");
    }
    require(synth.getNumPrograms()==43,"factory Program count moved");
    patch(synth,SourceShape::original);
    set(synth,"layerALevel",0.f);
    const auto bipolar=render(synth);
    set(synth,"route4Shape",1.f);
    const auto positive=render(synth);
    set(synth,"route4Shape",2.f);
    const auto negative=render(synth);
    set(synth,"route4Shape",3.f);
    const auto twice=render(synth);
    set(synth,"route4Depth",0.f);
    const auto parked=render(synth);
    auto db=[](double actual,double reference){return 20.*std::log10(actual/reference);};
    const auto openGain=db(harmonics(positive,true),harmonics(parked,true));
    const auto closedGain=db(harmonics(positive,false),harmonics(parked,false));
    const auto doubleGain=db(harmonics(twice,false),harmonics(parked,false));
    require(openGain>4. && std::abs(closedGain)<.15 && doubleGain>4. &&
            std::abs(db(harmonics(positive,true),harmonics(bipolar,true)))<.15 &&
            std::abs(db(harmonics(negative,true),harmonics(parked,true)))<.15 &&
            std::abs(db(harmonics(negative,false),harmonics(bipolar,false)))<.15 &&
            db(harmonics(bipolar,false),harmonics(parked,false)) < -2.,
            "One-sided filter movement " + String(openGain,2) + "/" + String(closedGain,2) +
                " dB; rectified opposite lobe " + String(doubleGain,2) + " dB");
    const auto pan = [&](int at) {
        return positive.getRMSLevel(1,at,1600)/positive.getRMSLevel(0,at,1600);
    };
    require(pan(3*period+5200)>1.6 && pan(3*period+17200)<.63,
            "Unshaped pan lost either side of the clock");
    for (int i=period;i<frames;++i)
        require(std::abs(positive.getSample(0,i)*bipolar.getSample(1,i) -
                         positive.getSample(1,i)*bipolar.getSample(0,i))<2.e-7f,
                "Cutoff mapping leaked into the independently routed stereo position");

    patch(synth,SourceShape::original);
    set(synth,"layerBLevel",0.f);
    const auto sub=render(synth);
    set(synth,"route4Shape",3.f);
    require(sub.getRMSLevel(0,period,period)>.02f && difference(sub,render(synth),0,frames)==0.f,
            "Filter source shaping moved unmodulated Layer A");

    patch(synth,SourceShape::negativeHalf);
    set(synth,"route4Source",float(vectorMod::velocity));
    const auto unipolar=render(synth);
    set(synth,"route4Shape",0.f);
    require(difference(unipolar,render(synth),0,frames)==0.f,"Latent shape changed a unipolar route");
    set(synth,"route4Source",float(vectorMod::lfo2));
    set(synth,"route4MacroSource",1.f);
    set(synth,"macro1",65.f);
    const auto macro=render(synth);
    set(synth,"route4Shape",2.f);
    require(difference(macro,render(synth),0,frames)==0.f,"Latent shape changed the Macro override");

    patch(synth,SourceShape::original);
    const auto original=render(synth);
    const auto moved=render(synth,[&]{set(synth,"route4Shape",1.f);});
    require(difference(original,moved,0,shapeChange)==0.f &&
            difference(original,moved,shapeChange+600,frames)>.003f,
            "Source shape automation changed the past or missed the held saw");
    MemoryBlock stored;
    synth.getStateInformation(stored);
    VectorSynth reopened;
    reopened.setStateInformation(stored.getData(),int(stored.getSize()));
    require(reopened.state.getRawParameterValue("route4Shape")->load()==1.f,
            "Active Source shape did not recall");
    oldComparison(synth);
}
}
