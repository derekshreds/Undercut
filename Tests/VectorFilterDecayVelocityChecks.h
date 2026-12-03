#pragma once

#include "VectorFilterSlopeChecks.h"
#include "../Plugins/VectorModulation.h"
#include <complex>
#include <functional>

namespace studio::vectorFilterDecayVelocityChecks
{
using namespace juce;
using vectorFilterSlopeChecks::difference;
using vectorFilterSlopeChecks::Path;
using vectorFilterSlopeChecks::set;

constexpr std::array<const char*, 2> ids{"layerAFilterDecayVelocity", "layerBFilterDecayVelocity"};
constexpr double beat = 60. / 126.;
constexpr double firstStrike = .024;
constexpr int lowVelocity = 28, highVelocity = 113;

inline void require(bool ok, const String& message)
{
    if (!ok) throw std::runtime_error(("Vector filter decay velocity: " + message).toStdString());
}

inline void sawPatch(VectorSynth& synth, Path path)
{
    vectorFilterSlopeChecks::patch(synth, path, 135.f, 0);
    for (const auto& [id, value] : std::initializer_list<std::pair<const char*,float>>{
        {"oscAShape", 0.f}, {"oscCShape", 0.f}, {"oscAUnison", 1.f}, {"oscCUnison", 1.f},
        {"filterAttack", 25.f}, {"layerBFilterAttack", 25.f},
        {"filterDecay", 320.f}, {"layerBFilterDecay", 320.f},
        {"filterSustain", 13.f}, {"layerBFilterSustain", 13.f},
        {"filterRelease", 32.f}, {"layerBFilterRelease", 32.f},
        {"ampRelease", 20.f}, {"layerBAmpRelease", 20.f},
        {"envAmount", 44.f}, {"layerBEnvAmount", 44.f},
        {"layerAFilterEnvVelocity", 0.f}, {"layerBFilterEnvVelocity", 0.f},
        {"layerAVelocityDrive", 0.f}, {"layerBVelocityDrive", 0.f},
        {"layerAFilterDrive", 0.f}, {"layerBFilterDrive", 0.f},
        {"layerAPhaseScatter", 0.f}, {"layerBPhaseScatter", 0.f},
        {"resonance", 16.f}, {"layerBResonance", 16.f}, {"delayMix", 0.f}, {"output", -12.f}})
        set(synth, id, value);
}

struct Hit
{
    double time;
    MidiMessage midi;
};

inline std::array<Hit,4> groove()
{
    return {{{firstStrike, MidiMessage::noteOn(1, 33, uint8(lowVelocity))},
             {firstStrike+.225, MidiMessage::noteOff(1, 33)},
             {firstStrike+beat, MidiMessage::noteOn(1, 33, uint8(highVelocity))},
             {firstStrike+beat+.35, MidiMessage::noteOff(1, 33)}}};
}

inline AudioBuffer<float> print(AudioProcessor& synth, double rate, int block, const std::array<Hit,4>& score,
                                const std::function<void()>& automate = {})
{
    synth.releaseResources();
    synth.setRateAndBufferSizeDetails(rate, 512);
    synth.prepareToPlay(rate, 512);
    AudioBuffer<float> audio(2, roundToInt(rate));
    const int edit = roundToInt((firstStrike+beat+.057) * rate);
    for (int at = 0; at < audio.getNumSamples();)
    {
        if (at == edit && automate) automate();
        int size = std::min(block, audio.getNumSamples()-at);
        if (at < edit && automate) size = std::min(size, edit-at);
        MidiBuffer midi;
        for (const auto& hit : score)
        {
            const int event = roundToInt(hit.time * rate);
            if (event >= at && event < at+size) midi.addEvent(hit.midi,event-at);
        }
        AudioBuffer<float> part(audio.getArrayOfWritePointers(),2,at,size);
        synth.processBlock(part,midi);
        at += size;
    }
    return audio;
}

inline double harmonicRatio(const AudioBuffer<float>& audio, double rate, double from, double duration, int note = 33)
{
    const int start = roundToInt(from * rate), count = roundToInt(duration * rate);
    constexpr double tau = MathConstants<double>::twoPi;
    const double frequency = MidiMessage::getMidiNoteInHertz(note);
    std::array<double,2> power{};
    for (int harmonic = 1; harmonic <= 14; ++harmonic)
    {
        std::complex<double> projection{};
        const auto step = std::polar(1., tau * frequency * harmonic / rate);
        std::complex<double> phase{1.,0.};
        for (int i = 0; i < count; ++i)
        {
            const auto sample = .5 * (audio.getSample(0,start+i) + audio.getSample(1,start+i));
            projection += (.5 - .5*std::cos(tau*i/count)) * sample * phase;
            phase *= step;
        }
        if (harmonic == 1 || harmonic >= 4) power[harmonic==1 ? 0u : 1u] += std::norm(projection);
    }
    return 10. * std::log10(std::max(1.e-20,power[1]) / std::max(1.e-20,power[0]));
}

inline double relativeRms(const AudioBuffer<float>& a, const AudioBuffer<float>& b, double rate,
                          double from, double until, float correction)
{
    double error = 0., reference = 0.;
    for (int sample=roundToInt(from*rate); sample<roundToInt(until*rate); ++sample)
    {
        const auto soft = correction * a.getSample(0,sample), hard = b.getSample(0,sample);
        error += double(soft-hard)*(soft-hard);
        reference += double(hard)*hard;
    }
    return std::sqrt(error / std::max(1.e-20,reference));
}

inline void check()
{
    VectorSynth synth;
    for (int layer=0; layer<2; ++layer)
    {
        auto* param = dynamic_cast<AudioParameterFloat*>(synth.state.getParameter(ids[size_t(layer)]));
        require(param!=nullptr,"decay touch was not registered as a float");
        const auto expected = synth.getParameters()[229+layer];
        require(param == expected && param->getVersionHint()==33 && param->isAutomatable() &&
                    param->getLabel()=="oct" && param->convertFrom0to1(expected->getDefaultValue())==0.f &&
                    std::abs(param->convertFrom0to1(0.f)+2.f)<1.e-6f &&
                    std::abs(param->convertFrom0to1(1.f)-2.f)<1.e-6f,
                "decay touch changed the prior automation layout (index " + String(param->getParameterIndex()) +
                ", hint " + String(param->getVersionHint()) + ", unit " + param->getLabel() +
                ", initial " + String(param->convertFrom0to1(expected->getDefaultValue()),9) + ")");
    }
    const auto score = groove();
    for (double rate : {48000.,96000.})
        for (const auto path : {Path::classicA, Path::layerB, Path::stackA})
        {
            sawPatch(synth,path);
            const int layer = path==Path::layerB ? 1 : 0;
            const auto neutral = print(synth,rate,128,score);
            set(synth,ids[size_t(1-layer)],2.f);
            require(difference(neutral,print(synth,rate,128,score),0,neutral.getNumSamples())==0.f,
                    "Particular layer's decay touch affected the other layer");
            set(synth,ids[size_t(layer)],2.f);
            const auto touched = print(synth,rate,128,score);
            const auto soft = firstStrike+.074, hard = soft+beat;
            const auto quietShift = harmonicRatio(touched,rate,soft,.075)-harmonicRatio(neutral,rate,soft,.075);
            const auto strongShift = harmonicRatio(touched,rate,hard,.075)-harmonicRatio(neutral,rate,hard,.075);
            require(quietShift < -2. && strongShift > 2.,
                    "low saw did not close on the pickup and bloom on the accent (" +
                    String(quietShift,3) + ", " + String(strongShift,3) + " dB)");
            require(difference(neutral,touched,0,roundToInt((firstStrike+.018)*rate))==0.f &&
                        difference(neutral,touched,roundToInt((firstStrike+beat)*rate),
                                   roundToInt((firstStrike+beat+.018)*rate))==0.f,
                    "Decay touch changed either strike's attack");
            set(synth,ids[size_t(layer)],-2.f);
            const auto inverted = print(synth,rate,128,score);
            require(harmonicRatio(inverted,rate,soft,.075)>harmonicRatio(neutral,rate,soft,.075)+2. &&
                        harmonicRatio(inverted,rate,hard,.075)<harmonicRatio(neutral,rate,hard,.075)-2.,
                    "Negative decay velocity did not reverse the articulation");
        }

    constexpr double rate = 48000.;
    sawPatch(synth,Path::classicA);
    set(synth,"voiceMode",2.f);
    set(synth,ids[0],2.f);
    const auto legato = [](int velocity) {
        return std::array<Hit,4>{{{.02,MidiMessage::noteOn(1,33,uint8(lowVelocity))},
                                 {.158,MidiMessage::noteOn(1,34,uint8(velocity))},
                                 {.48,MidiMessage::noteOff(1,33)},
                                 {.78,MidiMessage::noteOff(1,34)}}};
    };
    const auto velocityGain = [](int velocity) {
        const auto x = MidiMessage::noteOn(1,34,uint8(velocity)).getFloatVelocity();
        return x * (.32f+.68f*x);
    };
    const auto correction = velocityGain(highVelocity)/velocityGain(lowVelocity);
    auto a=print(synth,rate,128,legato(lowVelocity)), b=print(synth,rate,128,legato(highVelocity));
    require(relativeRms(a,b,rate,.228,.365,correction)<2.e-6,
            "Holding envelopes replaced the original decay strike velocity");
    set(synth,"legatoRetrigger",1.f);
    a=print(synth,rate,128,legato(lowVelocity));
    b=print(synth,rate,128,legato(highVelocity));
    require(harmonicRatio(b,rate,.238,.09,34)-harmonicRatio(a,rate,.238,.09,34)>3.,
            "Filter retrigger did not take the new strike velocity");

    sawPatch(synth,Path::classicA);
    set(synth,"envAmount",0.f);
    set(synth,"layerBLevel",0.f);
    set(synth,"route1Source",float(vectorMod::filterB));
    set(synth,"route1Target",float(vectorMod::cutoff));
    set(synth,"route1Depth",91.f);
    const auto hidden = print(synth,rate,128,score);
    set(synth,ids[1],2.f);
    const auto driven = print(synth,rate,128,score);
    require(harmonicRatio(driven,rate,firstStrike+beat+.074,.075)>
                harmonicRatio(hidden,rate,firstStrike+beat+.074,.075)+2.,
            "A hidden Layer B filter envelope route did not use its decay touch");

    sawPatch(synth,Path::classicA);
    const auto neutral = print(synth,rate,128,score);
    const auto automated = print(synth,rate,128,score,[&]{set(synth,ids[0],2.f);});
    const int edit = roundToInt((firstStrike+beat+.057)*rate);
    require(difference(neutral,automated,0,edit)==0.f &&
                difference(neutral,automated,edit+1700,edit+3900)>.004f,
            "Automating filter decay velocity did not reach the sounding envelope");

    MemoryBlock state;
    synth.getStateInformation(state);
    VectorSynth restored;
    restored.setStateInformation(state.getData(),int(state.getSize()));
    require(difference(print(synth,rate,128,score),print(restored,rate,128,score))==0.f,
            "Decay touch did not survive portable state recall");
    auto xml=AudioProcessor::getXmlFromBinary(state.getData(),int(state.getSize()));
    require(xml!=nullptr,"Cannot decode portable decay touch");
    auto legacy=ValueTree::fromXml(*xml);
    for (const auto* id : ids) legacy.removeChild(legacy.getChildWithProperty("id",id),nullptr);
    AudioProcessor::copyXmlToBinary(*legacy.createXml(),state);
    restored.setStateInformation(state.getData(),int(state.getSize()));
    require(difference(print(restored,rate,128,score),neutral,0,neutral.getNumSamples())==0.f,
            "Loading an older state over active decay touch left its prior sound");

    const auto tone=synth.captureLayerTone(false);
    require(tone && synth.pasteLayerTone(true,*tone)==VectorSynth::LayerTonePaste::pasted &&
                synth.state.getRawParameterValue(ids[1])->load()==2.f,
            "Layer tone copy did not include its decay touch");

    sawPatch(synth,Path::classicA);
    synth.selectComparisonSlot(1);
    set(synth,"cutoff",222.f);
    const auto priorB=print(synth,rate,128,score);
    synth.selectComparisonSlot(0);
    synth.getStateInformation(state);
    xml=AudioProcessor::getXmlFromBinary(state.getData(),int(state.getSize()));
    require(xml!=nullptr,"Cannot decode the saved A/B patch");
    legacy=ValueTree::fromXml(*xml);
    for (const auto* id : ids) legacy.removeChild(legacy.getChildWithProperty("id",id),nullptr);
    MemoryOutputStream currentSlots;
    require(Base64::convertFromBase64(currentSlots,legacy["patchComparison"].toString()),
            "Cannot read the parked patch");
    MemoryInputStream slots(currentSlots.getData(),currentSlots.getDataSize(),false);
    MemoryOutputStream olderSlots;
    for (int field=0;field<3;++field) olderSlots.writeInt(slots.readInt());
    constexpr int legacyCount=229;
    const auto currentCount=slots.readInt();
    require(currentCount>=legacyCount+2,"A/B patch is missing its appended values");
    olderSlots.writeInt(legacyCount);
    for (int field=0;field<legacyCount;++field) olderSlots.writeFloat(slots.readFloat());
    slots.skipNextBytes((currentCount-legacyCount)*sizeof(float));
    olderSlots.writeFromInputStream(slots,-1);
    legacy.setProperty("patchComparison",Base64::toBase64(olderSlots.getData(),olderSlots.getDataSize()),nullptr);
    AudioProcessor::copyXmlToBinary(*legacy.createXml(),state);
    restored.setStateInformation(state.getData(),int(state.getSize()));
    restored.selectComparisonSlot(1);
    require(restored.state.getRawParameterValue(ids[0])->load()==0.f &&
                difference(print(restored,rate,128,score),priorB,0,priorB.getNumSamples())==0.f,
            "Parked prior comparison changed its cutoff or acquired a decay velocity");
}
} // namespace studio::vectorFilterDecayVelocityChecks
