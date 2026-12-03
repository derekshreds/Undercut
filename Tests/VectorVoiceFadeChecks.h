#pragma once

#include "VectorSawBlendChecks.h"
#include "VectorVoiceLfoChecks.h"
#include <complex>
#include <functional>

namespace studio::vectorVoiceFadeChecks
{
using namespace juce;
using vectorSawBlendChecks::set;
using vectorFilterSlopeChecks::difference;

constexpr double rate = 48000.;
constexpr int frames = 48000, longNote = 15360, legato = 37440, automation = 19584;

inline void require(bool ok, const String& message)
{
    if (!ok) throw std::runtime_error(("Vector Voice LFO fade: " + message).toStdString());
}

inline void patch(VectorSynth& synth, float milliseconds, bool grid, bool park = false)
{
    synth.setCurrentProgram(42);
    for (const auto& [id, amount] : std::initializer_list<std::pair<const char*, float>>{
            {"voiceLfoFade", milliseconds}, {"voiceLfoAnchor", grid ? 1.f : 0.f},
            {"voiceLfoPhase", 123.f}, {"macro1", 67.f}, {"voiceMode", 2.f}, {"delayMix", 0.f},
            {"layerBLevel", 36.f}, {"route4Depth",32.f}, {"route5Depth",21.f}, {"route8Depth",20.f}})
        set(synth, id, amount);
    if (park)
        for (const auto* id : {"route4Depth", "route5Depth", "route8Depth", "oscCPwmDepth"})
            set(synth, id, 0.f);
}

inline AudioBuffer<float> renderScore(AudioProcessor& synth, const MidiBuffer& score,
                                     const std::function<void()>& change = {})
{
    vectorVoiceLfoChecks::Host head;
    head.position.setBpm(126.);
    head.position.setIsPlaying(true);
    synth.releaseResources();
    synth.setPlayHead(&head);
    synth.setRateAndBufferSizeDetails(rate, 128);
    synth.prepareToPlay(rate, 128);
    AudioBuffer<float> audio(2, frames);
    for (int at=0;at<frames;at+=128)
    {
        head.position.setPpqPosition(.37 + at * 126. / (60. * rate));
        head.position.setTimeInSamples(at);
        if (at==automation && change) change();
        AudioBuffer<float> view(audio.getArrayOfWritePointers(),2,at,128);
        MidiBuffer midi;
        midi.addEvents(score,at,128,-at);
        synth.processBlock(view,midi);
    }
    synth.setPlayHead(nullptr);
    return audio;
}

inline AudioBuffer<float> render(AudioProcessor& synth, const std::function<void()>& change = {})
{
    const auto hit = MidiMessage::noteOn(1, 33, .82f);
    MidiBuffer score;
    score.addEvent(hit, 17);
    score.addEvent(MidiMessage::noteOff(1,33), 4560);
    score.addEvent(hit,longNote);
    score.addEvent(MidiMessage::noteOn(1,40,.82f),legato);
    score.addEvent(MidiMessage::noteOff(1,33),legato+3072);
    return renderScore(synth, score, change);
}

inline double harmonicDifference(const AudioBuffer<float>& a, const AudioBuffer<float>& b, int start, int end,
                                 double pitch, bool side = true)
{
    const auto size = end - start;
    double energy = 0.;
    constexpr auto tau = MathConstants<double>::twoPi;
    for (int octave = 2; octave * pitch < 900.; ++octave)
    {
        std::complex<double> sum{};
        const auto rotation = tau * octave * pitch / rate;
        for (int i=0;i<size;++i)
        {
            const auto x=start+i;
            const auto left = a.getSample(0,x) - b.getSample(0,x);
            const auto right = a.getSample(1,x) - b.getSample(1,x);
            const auto change = .5 * (side ? left - right : left + right);
            const auto window=.5-.5*std::cos(tau*i/size);
            sum += change * window * std::polar(1.,rotation*i);
        }
        energy += std::norm(sum);
    }
    return 4.*std::sqrt(energy)/size;
}

inline void check()
{
    VectorSynth synth;
    auto* param = synth.state.getParameter("voiceLfoFade");
    require(param && param->getParameterIndex()==220 && param->getVersionHint()==31 &&
            param->isAutomatable() && param->getDefaultValue()==0.f && param->convertFrom0to1(1.f)==2000.f &&
            synth.getNumPrograms()==43 && synth.getProgramName(42)=="Bass / Low Ripple",
            "parameter range or existing Preset order changed");
    for (bool grid : {false,true})
    {
        patch(synth,0.f,grid);
        const auto direct=render(synth);
        set(synth,"voiceLfoFade",250.f);
        const auto faded=render(synth);
        patch(synth,0.f,grid,true);
        const auto park=render(synth);
        const auto now=harmonicDifference(direct,park,1800,3900,55.);
        const auto gentle=harmonicDifference(faded,park,1800,3900,55.);
        const auto settled=harmonicDifference(direct,park,31200,36600,55.);
        const auto remaining=harmonicDifference(faded,direct,31200,36600,55.);
        const auto upperNote=MidiMessage::getMidiNoteInHertz(40);
        const auto moved=harmonicDifference(direct,park,41200,46500,upperNote);
        const auto drift=harmonicDifference(faded,direct,41200,46500,upperNote);
        require(now > .0007 && gentle < .45*now && settled > .001 && remaining < .04*settled &&
                moved > .0007 && drift < .06*moved,
                String(grid?"Grid":"Note") + " modulation pickup " + String(gentle/now,3) +
                    ", sustained deviation " + String(remaining/settled,3) + ", legato deviation " + String(drift/moved,3));
        patch(synth,0.f,grid);
        set(synth,"layerBLevel",0.f);
        const auto floor=render(synth);
        set(synth,"voiceLfoFade",250.f);
        require(difference(floor,render(synth),0,frames)==0.f && floor.getMagnitude(0,32000,4000)>.03f,
                "Layer B's faded modulation changed the independent bass floor");
    }

    patch(synth,0.f,true);
    const auto baseline=render(synth);
    MemoryBlock saved, legacy;
    synth.getStateInformation(saved);
    const auto automated=render(synth,[&]{set(synth,"voiceLfoFade",410.f);});
    require(difference(baseline,automated,0,automation)==0.f &&
            difference(baseline,automated,automation+900,automation+4000)>.002f &&
            synth.activeVoices()==1,
            "Fade automation changed samples before the edit or missed the held bass");
    auto oldXml=AudioProcessor::getXmlFromBinary(saved.getData(),int(saved.getSize()));
    require(oldXml!=nullptr,"Could not store the neutral fixture");
    auto old=ValueTree::fromXml(*oldXml);
    old.removeChild(old.getChildWithProperty("id","voiceLfoFade"),nullptr);
    AudioProcessor::copyXmlToBinary(*old.createXml(),legacy);
    MemoryBlock shaped;
    synth.getStateInformation(shaped);
    synth.setStateInformation(legacy.getData(),int(legacy.getSize()));
    require(synth.state.getRawParameterValue("voiceLfoFade")->load()==0.f &&
            difference(baseline,render(synth),0,frames)<1.e-7f,
            "An archived state retained active fade or changed the neutral route");
    synth.setStateInformation(shaped.getData(),int(shaped.getSize()));
    require(synth.state.getRawParameterValue("voiceLfoFade")->load()==410.f,
            "The saved fade duration did not round-trip");

    vectorSawBlendChecks::patch(synth,0,1);
    set(synth,"oscAPulseWidth",38.f);
    set(synth,"voiceLfoWave",1.f);
    set(synth,"voiceLfoPhase",123.f);
    set(synth,"voiceLfoFade",0.f);
    const auto withoutPulseMovement=render(synth);
    set(synth,"oscAPwmDepth",42.f);
    const auto immediately=render(synth);
    set(synth,"voiceLfoFade",355.f);
    const auto waking=render(synth);
    const auto pulseChange=harmonicDifference(immediately,withoutPulseMovement,1800,3600,55.,false);
    const auto fadedPulse=harmonicDifference(waking,withoutPulseMovement,1800,3600,55.,false);
    require(pulseChange>.005f && fadedPulse<.50f*pulseChange,
            "Voice fade PWM pickup " + String(pulseChange,6) + " to " + String(fadedPulse,6) + " FS");

    vectorSawBlendChecks::patch(synth,0,3);
    set(synth,"voiceLfoFade",250.f);
    set(synth,"voiceLfoPhase",90.f);
    set(synth,"route1Source",float(vectorMod::lfo2));
    set(synth,"route1Target",float(vectorMod::pan));
    set(synth,"route1Depth",90.f);
    MidiBuffer lower, upper;
    lower.addEvent(MidiMessage::noteOn(1,33,.9f),0);
    upper.addEvent(MidiMessage::noteOn(1,40,.9f),24576);
    auto overlap=lower;
    overlap.addEvents(upper,0,frames,0);
    auto sum=renderScore(synth,lower);
    const auto add=renderScore(synth,upper);
    for (int ch=0;ch<2;++ch) sum.addFrom(ch,0,add,ch,0,frames);
    require(difference(sum,renderScore(synth,overlap),0,frames)<2.e-7f,
            "A second polyphonic note reset the existing voice fade or inherited its age");
}
}
