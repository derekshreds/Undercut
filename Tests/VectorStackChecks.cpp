#include "../Plugins/VectorSynth.h"
#include "../Plugins/VectorStack.h"
#include <complex>
#include <stdexcept>
namespace studio
{
namespace
{
using namespace juce;
void expect(bool yes,const String& why){if(!yes)throw std::runtime_error(("Vector Stack: "+why).toStdString());}
void set(VectorSynth& synth,const char* id,float value){auto* p=synth.state.getParameter(id);expect(p!=nullptr,id);p->setValueNotifyingHost(p->convertTo0to1(value));}
int program(VectorSynth& synth,const char* label){for(int i=0;i<synth.getNumPrograms();++i)if(synth.getProgramName(i)==label)return i;return -1;}
AudioBuffer<float> hold(VectorSynth& s,int key,int n=24000,int rate=48000,int block=128)
{
    s.prepareToPlay(rate,block);AudioBuffer<float> a(2,n),b(2,block);a.clear();
    for(int at=0;at<n;at+=block){int count=std::min(block,n-at);MidiBuffer m;if(!at)m.addEvent(MidiMessage::noteOn(1,key,uint8_t(127)),0);
        AudioBuffer<float> sub(b.getArrayOfWritePointers(),2,count);sub.clear();s.processBlock(sub,m);
        for(int c=0;c<2;++c)a.copyFrom(c,at,sub,c,0,count);}
    s.releaseResources();return a;
}
double peak(const AudioBuffer<float>& a,double frequency,int first,int count,double rate=48000)
{
    std::complex<double> sum{};
    for(int i=0;i<count;++i){double v=(a.getSample(0,first+i)+a.getSample(1,first+i))*.5;
        sum+=v*std::polar(1.,-MathConstants<double>::twoPi*frequency*i/rate);}
    return std::abs(sum)*2./count;
}
double delta(const AudioBuffer<float>& a,const AudioBuffer<float>& b)
{
    double m=0;for(int c=0;c<2;++c)for(int j=0;j<a.getNumSamples();++j)m=std::max(m,std::abs(double(a.getSample(c,j))-b.getSample(c,j)));return m;
}
void calibration(VectorSynth& p)
{
    p.setCurrentProgram(0);
    for(auto pair:std::initializer_list<std::pair<const char*,float>>{{"voiceModel",1},{"stackMix",100},{"stackPhase",0},{"stackDetune",0},{"stackWidth",0},{"stackSub",0},
      {"stackPM",0},{"stackDrive",0},{"layerALevel",100},{"layerBLevel",0},{"layerAFilterBypass",1},{"ampAttack",1},{"ampDecay",2},{"ampSustain",100},{"ampRelease",15},
      {"lfoPitch",0},{"lfoFilter",0},{"delayMix",0},{"output",-6},{"oscAShape",3},{"oscALevel",100},{"oscAUnison",1},{"oscAExtra",0},{"oscBLevel",0},{"envAmount",0}})
        set(p,pair.first,pair.second);
}

void monitoringChecks()
{
    using Monitor = VectorSynth::MonitorLayer;
    VectorSynth p;
    calibration(p);
    for (const auto& [id, value] : std::initializer_list<std::pair<const char*, float>>{
             {"voiceModel", 0}, {"layerALevel", 72}, {"layerBLevel", 56}, {"oscCShape", 3}, {"oscCTune", 12},
             {"oscCUnison", 1}, {"oscCLevel", 88}, {"oscDLevel", 0}, {"layerBFilterBypass", 1},
             {"layerBAmpAttack", 1}, {"layerBAmpDecay", 2}, {"layerBAmpSustain", 100}})
        set(p, id, value);
    p.setEditorOpen(true);
    MemoryBlock original;
    p.getStateInformation(original);
    const auto mix = hold(p, 69);
    p.setEditorMonitoring(Monitor::layerA, false);
    const auto onlyA = hold(p, 69);
    p.setEditorMonitoring(Monitor::layerB, false);
    const auto onlyB = hold(p, 69);
    constexpr int first = 8000, width = 12000;
    const auto low = peak(onlyA, 440., first, width), high = peak(onlyB, 880., first, width);
    expect(low > .035 && high > .025 && peak(onlyA, 880., first, width) < .002 * high &&
               peak(onlyB, 440., first, width) < .002 * low &&
               peak(mix, 440., first, width) > .85 * low && peak(mix, 880., first, width) > .85 * high,
           "layer monitor failed to separate the oscillators while retaining the mix");
    MemoryBlock current;
    p.getStateInformation(current);
    expect(original == current, "editor monitoring wrote parameters or opaque state");
    p.setEditorMonitoring(Monitor::layerB, true);
    p.setNonRealtime(true);
    expect(delta(mix, hold(p, 69)) == 0., "offline bounce included editor monitoring");
    p.setNonRealtime(false);
    p.setEditorOpen(false);
    p.setEditorOpen(true);
    expect(delta(mix, hold(p, 69)) == 0., "reopening the editor restored a previous solo");
    p.prepareToPlay(48000, 128);
    AudioBuffer<float> switched(2, mix.getNumSamples());
    for (int at = 0; at < switched.getNumSamples(); at += 128)
    {
        if (at == 8192) p.setEditorMonitoring(Monitor::layerA, false);
        if (at == 16384) p.setEditorMonitoring(Monitor::mix, false);
        MidiBuffer midi;
        if (at == 0) midi.addEvent(MidiMessage::noteOn(1, 69, uint8_t(127)), 0);
        AudioBuffer<float> slice(switched.getArrayOfWritePointers(), 2, at, std::min(128, switched.getNumSamples() - at));
        p.processBlock(slice, midi);
    }
    expect(std::abs(switched.getSample(0, 8192) - mix.getSample(0, 8192)) < .0006f,
           "entering solo stepped a held note");
    for (int frame = 18000; frame < 22000; ++frame)
        expect(switched.getSample(0, frame) == mix.getSample(0, frame) &&
                   switched.getSample(1, frame) == mix.getSample(1, frame),
               "a layer lost phase or envelope state during solo");

    set(p, "route1Source", 11); // B filter envelope controls A pan even while B is muted.
    set(p, "route1Target", 4);
    set(p, "route1Depth", 100);
    set(p, "layerBFilterAttack", 1);
    set(p, "layerBFilterSustain", 100);
    p.setEditorMonitoring(Monitor::layerA, false);
    const auto mirrored = hold(p, 69);
    expect(mirrored.getRMSLevel(1, first, width) > .015f &&
               mirrored.getRMSLevel(0, first, width) < .002f * mirrored.getRMSLevel(1, first, width),
           "solo stopped the other layer's envelope modulation");

    set(p, "delayMix", 18);
    const auto stereo = hold(p, 69);
    p.setEditorMonitoring(Monitor::layerA, true);
    const auto mono = hold(p, 69);
    for (int frame = first; frame < first + width; ++frame)
    {
        const auto mid = .5f * (stereo.getSample(0, frame) + stereo.getSample(1, frame));
        expect(mono.getSample(0, frame) == mid && mono.getSample(1, frame) == mid,
               "mono monitor did not fold the post-delay stereo signal");
    }

    p.setCurrentProgram(37);
    set(p, "delayMix", 0);
    auto wheel = [&] {
        constexpr int frames = 24000, block = 128;
        p.prepareToPlay(48000, block);
        AudioBuffer<float> out(2, frames);
        for (int at = 0; at < frames; at += block)
        {
            MidiBuffer midi;
            if (at == 0)
            {
                midi.addEvent(MidiMessage::controllerEvent(1, 1, 127), 0);
                midi.addEvent(MidiMessage::noteOn(1, 45, .9f), 0);
            }
            AudioBuffer<float> slice(out.getArrayOfWritePointers(), 2, at, std::min(block, frames - at));
            p.processBlock(slice, midi);
        }
        return out;
    };
    expect(p.state.getRawParameterValue("layerBLevel")->load() == 0.f, "Ripple fixture does not begin with B closed");
    p.setEditorMonitoring(Monitor::layerB, false);
    const auto wheelB = wheel();
    expect(wheelB.getMagnitude(first, width) > .01f, "solo B lost the wheel-driven layer");
    p.setEditorMonitoring(Monitor::layerA, false);
    const auto wheelA = wheel();
    p.setEditorMonitoring(Monitor::mix, false);
    set(p, "oscCLevel", 0);
    set(p, "oscDLevel", 0);
    const auto aReference = wheel();
    expect(std::abs(peak(wheelA, 110., first, width) - peak(aReference, 110., first, width)) < .000001 &&
               std::abs(wheelA.getRMSLevel(0, first, width) - aReference.getRMSLevel(0, first, width)) < .000001,
           "Ripple Wheel bypassed solo A by adding its layer after monitoring");
}

void layerToneChecks()
{
    using Outcome = VectorSynth::LayerTonePaste;
    VectorSynth synth;
    synth.setCurrentProgram(40);
    struct Field { const char* a; const char* b; float source; };
    constexpr Field fields[]{
        {"oscAShape", "oscCShape", 1}, {"oscATune", "oscCTune", -12}, {"oscALevel", "oscCLevel", 78.2f},
        {"oscAUnison", "oscCUnison", 4}, {"oscADetune", "oscCDetune", 18.3f}, {"oscAWidth", "oscCWidth", 77.1f},
        {"oscBShape", "oscDShape", 2}, {"oscBTune", "oscDTune", 3}, {"oscBLevel", "oscDLevel", 24.1f},
        {"oscBUnison", "oscDUnison", 3}, {"oscBDetune", "oscDDetune", 6.8f}, {"oscBWidth", "oscDWidth", 42.9f},
        {"oscAPulseWidth", "oscCPulseWidth", 31.25f}, {"oscAPwmDepth", "oscCPwmDepth", -12.5f},
        {"oscBPulseWidth", "oscDPulseWidth", 57.75f}, {"oscBPwmDepth", "oscDPwmDepth", 8.25f},
        {"filterMode", "layerBFilterMode", 1}, {"cutoff", "layerBCutoff", 537.2f},
        {"resonance", "layerBResonance", 33.1f}, {"envAmount", "layerBEnvAmount", -8.1f},
        {"layerAFilterBypass", "layerBFilterBypass", 1},
        {"ampAttack", "layerBAmpAttack", 15.2f}, {"ampDecay", "layerBAmpDecay", 214.8f},
        {"ampSustain", "layerBAmpSustain", 60.1f}, {"ampRelease", "layerBAmpRelease", 132.6f},
        {"filterAttack", "layerBFilterAttack", 37.4f}, {"filterDecay", "layerBFilterDecay", 192.5f},
        {"filterSustain", "layerBFilterSustain", 42.2f}, {"filterRelease", "layerBFilterRelease", 278.3f},
        {"layerANoise", "layerBNoise", 19.3f}, {"layerANoiseColour", "layerBNoiseColour", 65.1f},
        {"layerAFilterSlope", "layerBFilterSlope", 1.f},
        {"layerAFilterKeyTrack", "layerBFilterKeyTrack", -62.5f},
        {"layerAPitchDrift", "layerBPitchDrift", 7.4f},
        {"layerAPhaseScatter", "layerBPhaseScatter", 32.f},
        {"layerAFilterDrive", "layerBFilterDrive", 6.3f},
        {"layerAFilterEnvVelocity", "layerBFilterEnvVelocity", 77.f},
        {"layerAFilterPoleMorph", "layerBFilterPoleMorph", 64.f},
        {"oscASawBlend", "oscCSawBlend", 72.f}, {"oscBSawBlend", "oscDSawBlend", 37.f},
    };
    for (const auto& field : fields) set(synth, field.a, field.source);
    set(synth, "oscAExtra", 3);
    set(synth, "oscBExtra", 2);
    const auto tone = synth.captureLayerTone(false);
    expect(tone.has_value(), "could not capture the editable Layer A knobs");
    auto snapshot = [&]
    {
        std::vector<float> previous;
        for (auto* parameter : synth.getParameters()) previous.push_back(parameter->getValue());
        return previous;
    };
    auto protectedFields = [&](const std::vector<float>& before, bool layerB)
    {
        for (auto* parameter : synth.getParameters())
        {
            const auto* ranged = dynamic_cast<RangedAudioParameter*>(parameter);
            const bool receiver = std::any_of(std::begin(fields), std::end(fields), [layerB, ranged](const Field& field) {
                return ranged && ranged->getParameterID() == (layerB ? field.b : field.a);
            });
            if (!receiver)
                expect(parameter->getValue() == before[size_t(parameter->getParameterIndex())],
                       "tone transfer changed unrelated parameter " + parameter->getName(120));
        }
    };

    synth.selectComparisonSlot(1);
    synth.setCurrentProgram(37);
    set(synth, "layerBLevel", 34);
    synth.setMacroName(0, "Saw Lift");
    set(synth, "macro1", 42);
    set(synth, "route2MacroSource", 1);
    set(synth, "route2Target", 7);
    set(synth, "route2Depth", 62);
    synth.captureMorphCorner(0);
    const auto bBefore = snapshot();
    const auto macros = synth.macroNames();
    expect(synth.pasteLayerTone(true, *tone) == Outcome::pasted, "Layer A could not paste into a different B patch");
    for (const auto& field : fields)
        expect(std::abs(synth.state.getRawParameterValue(field.b)->load() - field.source) < .002f,
               "shared Layer B control lost its physical value " + String(field.b));
    protectedFields(bBefore, true);
    expect(synth.getCurrentProgram() == 37 && synth.activeComparisonSlot() == 1 && synth.hasMorphCorner(0) &&
               synth.macroNames() == macros && synth.pasteLayerTone(true, *tone) == Outcome::unchanged,
           "tone paste changed comparisons, morph corners or names, or rewrote an identical tone");

    set(synth, "oscCUnison", 8);
    set(synth, "oscDUnison", 7);
    const auto wide = synth.captureLayerTone(true);
    expect(wide.has_value(), "could not capture wide Layer B tone");
    synth.selectComparisonSlot(0);
    const auto aBefore = snapshot();
    expect(synth.pasteLayerTone(false, *wide) == Outcome::unisonLimited, "copy did not report Layer A's unison limit");
    for (const auto& field : fields)
    {
        const float expected = String(field.a).endsWith("Unison") ? 4.f : field.source;
        expect(std::abs(synth.state.getRawParameterValue(field.a)->load() - expected) < .002f,
               "shared Layer A control lost its physical value " + String(field.a));
    }
    protectedFields(aBefore, false);
    expect(synth.state.getRawParameterValue("oscAExtra")->load() == 3.f &&
               synth.state.getRawParameterValue("oscBExtra")->load() == 2.f && synth.activeComparisonSlot() == 0,
           "paste reset Layer A extras or changed the comparison slot");
    MemoryBlock saved;
    synth.getStateInformation(saved);
    VectorSynth restored;
    restored.setStateInformation(saved.getData(), int(saved.getSize()));
    restored.selectComparisonSlot(1);
    expect(restored.macroNames() == macros && restored.hasMorphCorner(0) &&
               restored.state.getRawParameterValue("oscCUnison")->load() == 8.f &&
               std::abs(restored.state.getRawParameterValue("layerBCutoff")->load() - 537.2f) < .002f,
           "pasted layer tone failed to recall in the other comparison slot");
}

void noiseChecks()
{
    VectorSynth synth;
    const char* ids[]{"layerANoise", "layerBNoise", "layerANoiseColour", "layerBNoiseColour"};
    for (int i = 0; i < 4; ++i)
    {
        auto* parameter = synth.state.getParameter(ids[i]);
        expect(parameter && parameter->getParameterIndex() == 169 + i && parameter->getVersionHint() == 13 &&
                   parameter->isAutomatable() && !parameter->isDiscrete() && parameter->getLabel() == "%" &&
                   std::abs(parameter->getDefaultValue() - (i < 2 ? 0.f : .3f)) < .00001f,
               "Noise host registration, defaults or range");
    }
    for (const auto* id : {"oscAShape", "oscBShape", "oscCShape", "oscDShape"})
    {
        auto* wave = dynamic_cast<AudioParameterChoice*>(synth.state.getParameter(id));
        expect(wave && wave->choices == StringArray{"Saw", "Pulse", "Triangle", "Sine"},
               "Noise changed an original hosted waveform menu");
    }
    calibration(synth);
    for (const auto& [id, value] : std::initializer_list<std::pair<const char*, float>>{
             {"voiceModel", 0}, {"oscALevel", 0}, {"oscBLevel", 0}, {"oscCLevel", 0}, {"oscDLevel", 0},
             {"layerBFilterBypass", 1}, {"layerBAmpAttack", 1}, {"layerBAmpDecay", 2}, {"layerBAmpSustain", 100}})
        set(synth, id, value);
    constexpr int frames = 24000, first = 7000, width = 14000;
    MemoryBlock previous;
    synth.getStateInformation(previous);
    auto old = AudioProcessor::getXmlFromBinary(previous.getData(), int(previous.getSize()));
    for (int i = old->getNumChildElements(); --i >= 0;)
        if (old->getChildElement(i)->getStringAttribute("id").contains("Noise"))
            old->removeChildElement(old->getChildElement(i), true);
    previous.reset();
    AudioProcessor::copyXmlToBinary(*old, previous);
    expect(hold(synth, 48).getMagnitude(0, frames) == 0.f, "zero amount produced noise");
    set(synth, "layerANoise", 100);
    set(synth, "layerANoiseColour", 100);
    const auto white = hold(synth, 48);
    expect(delta(white, hold(synth, 48, frames, 48000, 151)) == 0. &&
               white.getRMSLevel(0, first, width) > .035f && white.getMagnitude(0, frames) < .14f,
           "noise was unstable, unbounded or depended on block partition");
    for (int i = first; i < first + width; ++i)
        expect(white.getSample(0, i) == white.getSample(1, i), "noise source was not centered");
    auto brightness = [](const AudioBuffer<float>& a)
    {
        double power = 0., difference = 0.;
        for (int i = first + 1; i < first + width; ++i)
        {
            const auto value = a.getSample(0, i);
            const auto step = value - a.getSample(0, i - 1);
            power += value * value;
            difference += step * step;
        }
        return std::sqrt(difference / power);
    };
    set(synth, "layerANoiseColour", 0);
    const auto warm = hold(synth, 48);
    expect(brightness(white) > 1.25 && brightness(warm) < .74 &&
               warm.getRMSLevel(0, first, width) > .65f * white.getRMSLevel(0, first, width),
           "Color did not darken the source with practical loudness");
    set(synth, "layerANoiseColour", 100.f);
    set(synth, "layerAFilterBypass", 0.f);
    set(synth, "cutoff", 300.f);
    set(synth, "resonance", 0.f);
    const auto filtered = hold(synth, 48);
    expect(filtered.getRMSLevel(0, first, width) < .35f * white.getRMSLevel(0, first, width) &&
               brightness(filtered) < .55, "noise bypassed the receiving layer's filter");

    set(synth, "layerANoise", 0.f);
    set(synth, "layerBLevel", 100.f);
    set(synth, "layerBNoise", 100.f);
    set(synth, "layerBNoiseColour", 100.f);
    const auto layerB = hold(synth, 48);
    expect(layerB.getRMSLevel(0, first, width) > .035f && delta(white, layerB) > .08,
           "Layer B had no independent noise generator");
    MemoryBlock state;
    synth.getStateInformation(state);
    VectorSynth restored;
    restored.setStateInformation(state.getData(), int(state.getSize()));
    expect(delta(layerB, hold(restored, 48)) == 0., "Layer B Noise state changed after recall");
    restored.setStateInformation(previous.getData(), int(previous.getSize()));
    expect(hold(restored, 48).getMagnitude(0, frames) == 0.f &&
               restored.state.getRawParameterValue("layerANoiseColour")->load() == 30.f,
           "older patch inherited Noise or failed to recover defaults");

    calibration(synth);
    const auto stack = hold(synth, 48);
    set(synth, "layerANoise", 100.f);
    expect(delta(stack, hold(synth, 48)) > .04, "full Stack blend swallowed the new noise source");

    calibration(synth);
    set(synth, "voiceModel", 0.f);
    set(synth, "oscALevel", 0.f);
    constexpr int block = 128;
    synth.prepareToPlay(48000., block);
    AudioBuffer<float> entered(2, frames);
    for (int at = 0; at < frames; at += block)
    {
        MidiBuffer midi;
        if (at == 0) midi.addEvent(MidiMessage::noteOn(1, 48, .99f), 0);
        if (at == 4096) set(synth, "layerANoise", 100.f);
        if (at == 16384) midi.addEvent(MidiMessage::noteOff(1, 48), 0);
        AudioBuffer<float> slice(entered.getArrayOfWritePointers(), 2, at, std::min(block, frames - at));
        synth.processBlock(slice, midi);
    }
    expect(entered.getMagnitude(0, 4096) == 0.f && entered.getMagnitude(4096, 1) < .001f &&
               entered.getRMSLevel(0, 7500, 5000) > .03f && entered.getMagnitude(22000, 2000) == 0.f,
           "noise stepped in on automation, did not rise, or sounded after amplitude release");
}

void harmonicWingsChecks()
{
    VectorSynth p;
    auto* intervals = p.state.getParameter("stackWingIntervals");
    auto* blend = p.state.getParameter("stackHarmonyMix");
    expect(p.getProgramName(38) == "Motion / Skyline Wings" && intervals && blend &&
               intervals->getParameterIndex() == 126 && intervals->isDiscrete() && intervals->isAutomatable() &&
               blend->getParameterIndex() == 127 && blend->isAutomatable(), "Harmonic Wings host registration changed");
    calibration(p);
    set(p, "stackWingIntervals", 1.f);
    set(p, "stackWidth", 90.f);
    constexpr int note = 45, rate = 48000, block = 128, frames = 144000;
    p.prepareToPlay(rate, block);
    AudioBuffer<float> audio(2, frames);
    for (int at = 0; at < frames; at += block)
    {
        const auto count = std::min(block, frames - at);
        AudioBuffer<float> part(audio.getArrayOfWritePointers(), 2, at, count);
        MidiBuffer midi;
        if (at == 0) midi.addEvent(MidiMessage::noteOn(1, note, .9f), 0);
        set(p, "stackHarmonyMix", std::clamp((at - 48000) / 480.f, 0.f, 100.f));
        p.processBlock(part, midi);
    }
    const auto fundamental = MidiMessage::getMidiNoteInHertz(note);
    const auto fifth = MidiMessage::getMidiNoteInHertz(note + 7);
    const auto first = peak(audio, fundamental, 12000, 24000, rate);
    const auto opened = peak(audio, fundamental, 108000, 24000, rate);
    const auto priorFifth = peak(audio, fifth, 12000, 24000, rate);
    const auto newFifth = peak(audio, fifth, 108000, 24000, rate);
    expect(p.keyDown(note) && p.activeVoices() == 1 && first > .035 && opened > .85 * first &&
               newFifth > .01 && newFifth > 20. * priorFifth,
           "held voicing lost its center or failed to open a real fifth");

    set(p, "stackWingIntervals", 0.f);
    const auto octaves = hold(p, note, 48000, rate, block);
    expect(peak(octaves, fundamental * 2., 12000, 24000, rate) > .02 &&
               newFifth > 10. * peak(octaves, fifth, 12000, 24000, rate),
           "the octave voicing carried the previous fifth");
    const int treble = 116;
    const auto above = hold(p, treble, 48000, rate, block);
    const auto highHz = MidiMessage::getMidiNoteInHertz(treble);
    expect(peak(above, rate - 4. * highHz, 12000, 24000, rate) <
               .004 * peak(above, highHz, 12000, 24000, rate), "above-Nyquist octave wing folded back into the sound");

    p.setCurrentProgram(38);
    MemoryBlock saved;
    p.getStateInformation(saved);
    VectorSynth restored;
    restored.setStateInformation(saved.getData(), int(saved.getSize()));
    expect(restored.getCurrentProgram() == 38 && restored.state.getRawParameterValue("stackWingIntervals")->load() == 2.f &&
               std::abs(restored.state.getRawParameterValue("stackHarmonyMix")->load() - 73.f) < .001f &&
               delta(hold(p, note), hold(restored, note)) == 0, "Harmonic Wings state did not recall its same sound");

    p.setCurrentProgram(32);
    const auto archived = hold(p, note);
    auto old = p.state.copyState();
    for (const char* id : {"stackWingIntervals", "stackHarmonyMix"})
        old.removeChild(old.getChildWithProperty("id", id), nullptr);
    saved.reset();
    AudioProcessor::copyXmlToBinary(*old.createXml(), saved);
    restored.setStateInformation(saved.getData(), int(saved.getSize()));
    expect(restored.state.getRawParameterValue("stackHarmonyMix")->load() == 0.f &&
               delta(archived, hold(restored, note)) == 0, "earlier Stack state inherited tuned wings");
}

void expressiveWingsChecks()
{
    using Source = vectorStack::HarmonySource;
    constexpr int frames = 48000, block = 128, keyA = 45, keyB = 47;
    VectorSynth p;
    auto* source = p.state.getParameter("stackHarmonySource");
    auto* depth = p.state.getParameter("stackHarmonyDepth");
    expect(p.getProgramName(40) == "Motion / Accent Wings" && source && depth && source->isDiscrete() &&
               source->isAutomatable() && depth->isAutomatable() && source->getParameterIndex() == 130 &&
               depth->getParameterIndex() == 131, "expressive Wings host registration changed");

    auto expressionPatch = [&](Source which)
    {
        calibration(p);
        set(p, "stackWidth", 92.f);
        set(p, "stackWingIntervals", 1.f);
        set(p, "stackHarmonySource", float(which));
        set(p, "stackHarmonyDepth", 100.f);
    };
    auto render = [&](VectorSynth& synth, const MidiBuffer& score)
    {
        synth.prepareToPlay(48000., block);
        AudioBuffer<float> out(2, frames);
        for (int at = 0; at < frames; at += block)
        {
            const auto count = std::min(block, frames - at);
            AudioBuffer<float> part(out.getArrayOfWritePointers(), 2, at, count);
            MidiBuffer input;
            input.addEvents(score, at, count, -at);
            synth.processBlock(part, input);
        }
        return out;
    };
    auto overtones = [&](const AudioBuffer<float>& data, int note)
    {
        const auto partial = [&](int key)
        {
            constexpr int count = 22000, start = 23000;
            const auto angle = MathConstants<double>::twoPi * MidiMessage::getMidiNoteInHertz(key) / 48000.;
            std::complex<double> sum{};
            for (int i = 0; i < count; ++i)
            {
                const auto mid = .5 * (data.getSample(0, start + i) + data.getSample(1, start + i));
                const auto window = .5 - .5 * std::cos(MathConstants<double>::twoPi * i / (count - 1));
                sum += mid * window * std::polar(1., -angle * i);
            }
            return std::abs(sum);
        };
        return partial(note + 7) / std::max(.000001, partial(note));
    };

    expressionPatch(Source::velocity);
    MidiBuffer low, high;
    low.addEvent(MidiMessage::noteOn(1, keyA, .20f), 0);
    high.addEvent(MidiMessage::noteOn(1, keyA, .95f), 0);
    const auto quiet = overtones(render(p, low), keyA);
    const auto accent = overtones(render(p, high), keyA);
    expect(accent > .10 && accent > 10. * quiet, "velocity changed volume without bringing forward tuned wings");

    MidiBuffer two;
    two.addEvent(MidiMessage::controllerEvent(1, 101, 0), 0);
    two.addEvent(MidiMessage::controllerEvent(1, 100, 6), 0);
    two.addEvent(MidiMessage::controllerEvent(1, 6, 2), 0);
    two.addEvent(MidiMessage::noteOn(2, keyA, .8f), 3);
    two.addEvent(MidiMessage::noteOn(3, keyB, .8f), 5);
    const auto dry = render(p, MidiBuffer{});
    expect(dry.getMagnitude(0, frames) == 0.f, "synth produced audio after reset");
    for (auto which : {Source::pressure, Source::timbre, Source::wheel})
    {
        expressionPatch(which);
        const auto base = render(p, two);
        auto score = two;
        if (which == Source::pressure)
            score.addEvent(MidiMessage::channelPressureChange(2, 113), 12047);
        else
            score.addEvent(MidiMessage::controllerEvent(2, which == Source::timbre ? 74 : 1, 113), 12047);
        const auto member = render(p, score);
        expect(p.activeVoices() == 2 && p.keyDown(keyA) && p.keyDown(keyB) &&
                   overtones(member, keyA) > .08 && overtones(member, keyB) < .007 &&
                   overtones(member, keyA) > 14. * overtones(base, keyA),
               "MPE expression failed to open only the selected member's wings");
    }
    expressionPatch(Source::pressure);
    auto master = two;
    master.addEvent(MidiMessage::channelPressureChange(1, 113), 12047);
    const auto both = render(p, master);
    expect(overtones(both, keyA) > .08 && overtones(both, keyB) > .08,
           "MPE manager pressure did not reach the two held notes");

    expressionPatch(Source::polyPressure);
    MidiBuffer sameChannel;
    sameChannel.addEvent(MidiMessage::noteOn(1, keyA, .8f), 3);
    sameChannel.addEvent(MidiMessage::noteOn(1, keyB, .8f), 5);
    sameChannel.addEvent(MidiMessage::aftertouchChange(1, keyB, 113), 12047);
    const auto singleKey = render(p, sameChannel);
    expect(overtones(singleKey, keyA) < .007 && overtones(singleKey, keyB) > .08,
           "poly pressure spread to another key on the same MIDI channel");

    expressionPatch(Source::wheel);
    set(p, "stackHarmonyMix", 25.f);
    set(p, "stackHarmonyDepth", 50.f);
    MidiBuffer fullWheel;
    fullWheel.addEvent(MidiMessage::controllerEvent(1, 1, 127), 0);
    fullWheel.addEvent(MidiMessage::noteOn(1, keyA, .8f), 3);
    const auto performed = render(p, fullWheel);
    expect(p.state.getRawParameterValue("stackHarmonyMix")->load() == 25.f,
           "expression overwrote the written Harmony Mix");
    set(p, "stackHarmonySource", 0.f);
    set(p, "stackHarmonyMix", 75.f);
    expect(delta(performed, render(p, fullWheel)) < 1.e-6,
           "live expression did not add the requested depth to the written blend");
    set(p, "stackHarmonySource", float(Source::wheel));
    set(p, "stackHarmonyMix", 85.f);
    const auto capped = render(p, fullWheel);
    set(p, "stackHarmonySource", 0.f);
    set(p, "stackHarmonyMix", 100.f);
    expect(delta(capped, render(p, fullWheel)) == 0., "expressed Harmony Mix exceeded 100 percent");

    p.setCurrentProgram(40);
    auto lift = high;
    lift.addEvent(MidiMessage::controllerEvent(1, 1, 123), 10011);
    const auto anchored = render(p, high);
    const auto wide = render(p, lift);
    auto width = [](const AudioBuffer<float>& data)
    {
        double difference = 0., sum = 0.;
        for (int i = 23000; i < 45000; ++i)
        {
            const double left = data.getSample(0, i), right = data.getSample(1, i);
            difference += (left - right) * (left - right);
            sum += (left + right) * (left + right);
        }
        return std::sqrt(difference / sum);
    };
    const auto hz = MidiMessage::getMidiNoteInHertz(keyA);
    expect(width(wide) > .12 && width(wide) > 2. * width(anchored) &&
               peak(wide, hz, 23000, 22000) > .60 * peak(anchored, hz, 23000, 22000) &&
               p.state.getRawParameterValue("rippleSaw")->load() == 0.f &&
               p.state.getRawParameterValue("stackHarmonyMix")->load() == 0.f,
           "Accent Wings lost the bass center, failed to widen on CC1 or moved a written parameter");
    MemoryBlock saved;
    p.getStateInformation(saved);
    VectorSynth restored;
    restored.setStateInformation(saved.getData(), int(saved.getSize()));
    expect(restored.getCurrentProgram() == 40 &&
               restored.state.getRawParameterValue("stackHarmonySource")->load() == float(Source::velocity) &&
               restored.state.getRawParameterValue("stackHarmonyDepth")->load() == 100.f &&
               delta(render(p, high), render(restored, high)) == 0., "the Accent Wings preset did not recall");

    p.setCurrentProgram(38);
    const auto earlier = render(p, high);
    auto legacy = p.state.copyState();
    for (const char* id : {"stackHarmonySource", "stackHarmonyDepth"})
        legacy.removeChild(legacy.getChildWithProperty("id", id), nullptr);
    saved.reset();
    AudioProcessor::copyXmlToBinary(*legacy.createXml(), saved);
    restored.setStateInformation(saved.getData(), int(saved.getSize()));
    expect(restored.state.getRawParameterValue("stackHarmonySource")->load() == 0.f &&
               restored.state.getRawParameterValue("stackHarmonyDepth")->load() == 0.f &&
               delta(earlier, render(restored, high)) == 0., "older Wings preset inherited an expression assignment");
}

void dormantWingsRetune()
{
    const auto& waves = vectorStack::Waves::get();
    vectorStack::Controls control;
    control.set(92.f, 19.f, 75.f, 64.f, 23.f, 15.f, 2, 7.f);
    vectorStack::Voice voice;
    control.setHarmony(100.f, 0);
    voice.prepare(waves, control, 110., 635., .9, 48000., 16);
    const auto firstStep = voice.harmonySteps[0];
    expect(firstStep != 0, "The first harmonic wing was silent");
    control.setHarmony(0.f, 0);
    for (int iteration = 0; iteration < 32; ++iteration)
        voice.prepare(waves, control, 110., 635., .9, 48000., 256);
    expect(voice.smooth.harmony == 0.f, "The tuning check failed to park the harmonic wings");
    voice.prepare(waves, control, 98., 635., .9, 88200., 16);
    control.setHarmony(100.f, 0);
    voice.prepare(waves, control, 98., 635., .9, 88200., 16);
    const auto expected = std::llround(98. * voice.smooth.pitch[0] * voice.smooth.harmonyPitch[0] *
                                       (4294967296. / 176400.));
    expect(voice.harmonySteps[0] == uint32_t(expected) && voice.harmonySteps[0] != firstStep,
           "A returning harmonic wing used stale pitch or sample-rate tuning");
}

void centeredStackThenStereo()
{
    const auto& waves = vectorStack::Waves::get();
    const auto& decimator = vectorStack::DecimatorDesign::get();
    const vectorFilter::Drive drive(2.3f);
    for (double rate : {48000., 96000.})
        for (bool widen : {false, true})
        {
            vectorStack::Controls control;
            control.set(88.f, 19.f, 0.f, 64.f, 23.f, 15.f, 2, 7.f);
            if (widen)
                control.toneLowCutPole = float(std::tan(MathConstants<double>::pi * 165. /
                                                        (rate * vectorStack::oversamplingFactor(rate))));
            vectorStack::Voice merged, separate;
            separate.linkedHistory = false;
            merged.start(84289, 0, 98., rate, control.phase);
            separate.start(84289, 0, 98., rate, control.phase);
            constexpr int split = 2304;
            for (int i = 0; i < 5200; ++i)
            {
                if (i == split && widen) control.setWidth(80.f);
                if ((i & 15) == 0)
                    for (auto* voice : {&merged, &separate})
                        voice->prepare(waves, control, 98., 730., .8, rate, 16, true, true);
                const float core = .18f * float(std::sin(i * .01421));
                const float right = (i >= split && !widen) ? .55f * core : core;
                const auto next = [&](vectorStack::Voice& v) {
                    return v.next(waves, v.smooth, decimator, core, right, .85f, 0, .0002f,
                                  .62f, 1., &drive, .38f);
                };
                expect(next(merged) == next(separate), "Centered Stack did not preserve the full stereo history");
                if (i == split - 1)
                    expect(merged.linkedHistory, "The centered Stack check never shared its left path");
            }
            expect(!merged.linkedHistory, "The centered Stack check never moved back to stereo");
        }
}

void directSubChecks()
{
    for (const int rate : {44100, 48000, 96000})
    {
        VectorSynth synth;
        calibration(synth);
        set(synth, "stackSub", 76);
        set(synth, "stackDrive", 9);
        set(synth, "layerAFilterDrive", 4);
        set(synth, "layerAFilterBypass", 0);
        set(synth, "filterMode", 2);
        set(synth, "cutoff", 2300);
        const int from = rate / 5, count = rate * 4 / 5;
        const auto routed = hold(synth, 33, rate, rate);
        set(synth, "stackSubDirect", 100);
        const auto direct = hold(synth, 33, rate, rate);
        const auto amp = [&](const AudioBuffer<float>& audio, double hz) { return peak(audio, hz, from, count, rate); };
        expect(amp(direct, 27.5) > .06 && amp(direct, 27.5) > 15. * amp(routed, 27.5),
               "the direct sine did not survive a high-pass Stack filter");
        for (int sample = 0; sample < direct.getNumSamples(); ++sample)
            expect(direct.getSample(0, sample) == direct.getSample(1, sample), "the centered direct sub decorrelated");
        set(synth, "cutoff", 550);
        set(synth, "stackDrive", 1);
        const auto alternate = hold(synth, 33, rate, rate);
        const auto shift = 20. * std::log10(amp(alternate, 27.5) / amp(direct, 27.5));
        expect(std::abs(shift) < .1 && amp(alternate, 550.) > 1.6 * amp(direct, 550.),
               "filter changes did not move the saw independently of the sub");
        set(synth, "cutoff", 2300);
        set(synth, "stackSubOctave", 1);
        const auto played = hold(synth, 33, rate, rate);
        expect(amp(played, 55.) > .06 && amp(played, 27.5) < .0001,
               "the played-pitch sub has the wrong octave");
        MemoryBlock saved;
        synth.getStateInformation(saved);
        VectorSynth recalled;
        recalled.setStateInformation(saved.getData(), int(saved.getSize()));
        expect(delta(played, hold(recalled, 33, rate, rate)) == 0., "the direct sub controls failed to recall");

        set(synth, "layerAFilterBypass", 1);
        const auto bypassed = hold(synth, 33, rate, rate);
        set(synth, "stackSubDirect", 0);
        expect(delta(bypassed, hold(synth, 33, rate, rate)) == 0.,
               "the routing altered the output with the Stack filter bypassed");
    }

    // A host octave edit changes the phase increment while the existing cycle keeps running.
    const auto& waves = vectorStack::Waves::get();
    const auto& decimator = vectorStack::DecimatorDesign::get();
    vectorStack::Controls pitch;
    pitch.set(100.f, 0.f, 0.f, 0.f, 64.f, 0.f, 2, 0.f);
    vectorStack::Voice voice;
    voice.start(81729, 0, 110., 48000., 0.f);
    voice.prepare(waves, pitch, 110., 800., 1., 48000., 16);
    for (int n = 0; n < 137; ++n) voice.next(waves, voice.smooth, decimator, 0, 0, 1, 0);
    const auto before = voice.subPhase;
    pitch.subOctave = 1.f;
    voice.prepare(waves, pitch, 110., 800., 1., 48000., 16);
    expect(voice.subPhase == before && voice.subOctave == 0.f, "octave automation restarted the sub cycle");
    voice.next(waves, voice.smooth, decimator, 0, 0, 1, 0);
    const auto elapsed = voice.subPhase - before;
    expect(elapsed > 4u * voice.subStep && elapsed < 4u * voice.playedSubStep,
           "octave automation stepped the held sub frequency");
    for (int n = 0; n < 3200; ++n) voice.next(waves, voice.smooth, decimator, 0, 0, 1, 0);
    expect(voice.subOctave == 1.f, "octave automation did not settle at the selected pitch");
}

void toneLowCutChecks()
{
    constexpr auto cutId = "stackToneLowCutHz";
    const auto db = [](double after, double before) { return 20. * std::log10(after / before); };
    for (int rate : {48000, 96000})
    {
        VectorSynth synth;
        calibration(synth);
        set(synth, "stackSub", 74);
        set(synth, "stackSubDirect", 100);
        const auto original = hold(synth, 45, rate, rate);
        set(synth, cutId, 190);
        const auto slimmed = hold(synth, 45, rate, rate);
        const auto pitch = [rate](const auto& audio, double hz) {
            return peak(audio, hz, rate / 2, rate * 2 / 5, rate);
        };
        expect(db(pitch(slimmed, 110.), pitch(original, 110.)) < -8.5 &&
                   std::abs(db(pitch(slimmed, 55.), pitch(original, 55.))) < .02 &&
                   std::abs(db(pitch(slimmed, 660.), pitch(original, 660.))) < .25,
               "the Stack low cut thinned the sub or upper saw instead of clearing the oscillator root");
        expect(std::equal(slimmed.getReadPointer(0), slimmed.getReadPointer(0) + rate,
                          slimmed.getReadPointer(1)), "the mono Stack low cut introduced a stereo difference");

        set(synth, "layerAFilterBypass", 0);
        set(synth, "cutoff", 270);
        set(synth, "stackDrive", 4);
        const auto closed = hold(synth, 45, rate, rate);
        set(synth, "cutoff", 1900);
        const auto open = hold(synth, 45, rate, rate);
        expect(pitch(open, 660.) > 2.5 * pitch(closed, 660.) &&
                   std::abs(db(pitch(open, 55.), pitch(closed, 55.))) < .03,
               "the main filter stopped shaping the saw independently of the direct sub");

        MemoryBlock active;
        synth.getStateInformation(active);
        VectorSynth restored;
        restored.setStateInformation(active.getData(), int(active.getSize()));
        expect(restored.state.getRawParameterValue(cutId)->load() == 190.f &&
                   delta(open, hold(restored, 45, rate, rate)) == 0., "the Stack low cut failed active recall");
        set(synth, cutId, 0);
        const auto off = hold(synth, 45, rate, rate);
        auto legacy = synth.state.copyState();
        legacy.removeChild(legacy.getChildWithProperty("id", cutId), nullptr);
        MemoryBlock oldPatch;
        AudioProcessor::copyXmlToBinary(*legacy.createXml(), oldPatch);
        restored.setStateInformation(oldPatch.getData(), int(oldPatch.getSize()));
        expect(restored.state.getRawParameterValue(cutId)->load() == 0.f &&
                   delta(off, hold(restored, 45, rate, rate)) == 0., "older Stack states inherited the low cut");
    }

    VectorSynth synth;
    calibration(synth);
    set(synth, "stackSub", 74);
    constexpr int rate = 48000, block = 128, frames = 32768, on = 8192, off = 20480;
    const auto offRender = hold(synth, 45, frames, rate, block);
    synth.prepareToPlay(rate, block);
    AudioBuffer<float> automated(2, frames);
    for (int at = 0; at < frames; at += block)
    {
        if (at == on) set(synth, cutId, 180);
        if (at == off) set(synth, cutId, 0);
        MidiBuffer midi;
        if (at == 0) midi.addEvent(MidiMessage::noteOn(1, 45, uint8_t(127)), 0);
        AudioBuffer<float> slice(automated.getArrayOfWritePointers(), 2, at, block);
        slice.clear();
        synth.processBlock(slice, midi);
    }
    const auto* clean = offRender.getReadPointer(0);
    const auto* moves = automated.getReadPointer(0);
    expect(std::equal(clean, clean + on, moves) &&
               std::abs(moves[on] - clean[on]) < .0005f &&
               std::equal(clean + off + 5000, clean + frames, moves + off + 5000) &&
               peak(automated, 110., 14000, 5000) < .55 * peak(offRender, 110., 14000, 5000),
           "automating the Stack low cut stepped a held note or failed to return to the original tone");
}

void subFadeChecks()
{
    constexpr auto fadeId = "stackSubFadeInMs";
    for (int rate : {48000, 96000})
    {
        VectorSynth synth;
        calibration(synth);
        set(synth, "stackSubDirect", 100);
        const auto saw = hold(synth, 45, rate / 2, rate);
        set(synth, "stackSub", 76);
        const auto original = hold(synth, 45, rate / 2, rate);
        set(synth, fadeId, 95);
        const auto faded = hold(synth, 45, rate / 2, rate);
        double originalSub = 0., fadedSub = 0., later = 0.;
        for (int i = 0; i < rate / 2; ++i)
        {
            const auto before = original.getSample(0, i), after = faded.getSample(0, i);
            const auto withoutSub = saw.getSample(0, i);
            if (i < int(.042 * rate))
            {
                originalSub += std::pow(double(before - withoutSub), 2);
                fadedSub += std::pow(double(after - withoutSub), 2);
            }
            if (i > rate / 4) later = std::max(later, std::abs(double(before - after)));
            expect(faded.getSample(1, i) == after, "the sub fade moved a centered signal sideways");
        }
        expect(originalSub > 1. && fadedSub < .17 * originalSub && later < 1.e-7,
               "the sub did not rise independently at note start and reach the original level and phase");

        MemoryBlock patch;
        synth.getStateInformation(patch);
        VectorSynth recalled;
        recalled.setStateInformation(patch.getData(), int(patch.getSize()));
        expect(recalled.state.getRawParameterValue(fadeId)->load() == 95.f &&
                   delta(faded, hold(recalled, 45, rate / 2, rate)) == 0., "the sub fade did not recall exactly");
        auto legacy = synth.state.copyState();
        legacy.removeChild(legacy.getChildWithProperty("id", fadeId), nullptr);
        AudioProcessor::copyXmlToBinary(*legacy.createXml(), patch);
        recalled.setStateInformation(patch.getData(), int(patch.getSize()));
        expect(recalled.state.getRawParameterValue(fadeId)->load() == 0.f &&
                   delta(original, hold(recalled, 45, rate / 2, rate)) == 0., "older Stack states inherited a sub fade");
    }

    const auto phrase = [&](bool editFade, bool overlapping) {
        VectorSynth synth;
        calibration(synth);
        set(synth, "stackSub", 76);
        set(synth, fadeId, 95);
        set(synth, "voiceMode", overlapping ? 2.f : 0.f);
        constexpr int rate = 48000, block = 128, frames = 24576;
        synth.prepareToPlay(rate, block);
        AudioBuffer<float> audio(2, frames);
        for (int at = 0; at < frames; at += block)
        {
            if (editFade && at == 1024) set(synth, fadeId, 0.f);
            MidiBuffer midi;
            if (at == 0) midi.addEvent(MidiMessage::noteOn(1, 45, uint8_t(127)), 0);
            if (!overlapping && at == 8192) midi.addEvent(MidiMessage::noteOff(1, 45), 0);
            if (at == 12288) midi.addEvent(MidiMessage::noteOn(1, 48, uint8_t(127)), 0);
            AudioBuffer<float> slice(audio.getArrayOfWritePointers(), 2, at, block);
            slice.clear();
            synth.processBlock(slice, midi);
        }
        return audio;
    };
    const auto baseline = phrase(false, false);
    const auto automated = phrase(true, false);
    expect(std::equal(baseline.getReadPointer(0), baseline.getReadPointer(0) + 12288, automated.getReadPointer(0)) &&
               delta(baseline, automated) > .03 && delta(phrase(false, true), phrase(true, true)) == 0.,
           "a fade edit changed a held or legato voice, or failed to apply on the next new note");
}

void subPhaseChecks()
{
    constexpr auto phaseId = "stackSubStartPhase";
    for (int rate : {48000, 96000})
    {
        VectorSynth synth;
        calibration(synth);
        set(synth, "stackSubDirect", 100);
        const auto saw = hold(synth, 45, rate / 2, rate);
        set(synth, "stackSub", 76);
        const auto original = hold(synth, 45, rate / 2, rate);
        set(synth, phaseId, 180);
        const auto reversed = hold(synth, 45, rate / 2, rate);
        double energy = 0., residual = 0.;
        for (int frame = 0; frame < original.getNumSamples(); ++frame)
        {
            const auto a = original.getSample(0, frame) - saw.getSample(0, frame);
            const auto b = reversed.getSample(0, frame) - saw.getSample(0, frame);
            energy += double(a) * a;
            residual = std::max(residual, std::abs(double(a) + b));
            expect(reversed.getSample(0, frame) == reversed.getSample(1, frame), "sub start phase moved the center");
        }
        expect(energy > 1. && residual < 1.e-6, "a half-cycle sub start did not invert just the sine");
        MemoryBlock patch;
        synth.getStateInformation(patch);
        VectorSynth recalled;
        recalled.setStateInformation(patch.getData(), int(patch.getSize()));
        expect(recalled.state.getRawParameterValue(phaseId)->load() == 180.f &&
                   delta(reversed, hold(recalled, 45, rate / 2, rate)) == 0., "sub phase did not recall exactly");
        auto legacy = synth.state.copyState();
        legacy.removeChild(legacy.getChildWithProperty("id", phaseId), nullptr);
        AudioProcessor::copyXmlToBinary(*legacy.createXml(), patch);
        recalled.setStateInformation(patch.getData(), int(patch.getSize()));
        expect(recalled.state.getRawParameterValue(phaseId)->load() == 0.f &&
                   delta(original, hold(recalled, 45, rate / 2, rate)) == 0., "an older patch inherited sub phase");
        set(synth, "stackSub", 0.f);
        expect(delta(saw, hold(synth, 45, rate / 2, rate)) == 0., "sub phase changed a saw-only patch");
    }

    const auto phrase = [&](bool automate, bool overlapping) {
        VectorSynth synth;
        calibration(synth);
        set(synth, "stackSub", 76);
        set(synth, "voiceMode", overlapping ? 2.f : 0.f);
        constexpr int rate = 48000, block = 128, frames = 24576;
        synth.prepareToPlay(rate, block);
        AudioBuffer<float> audio(2, frames);
        for (int at = 0; at < frames; at += block)
        {
            if (automate && at == 1024) set(synth, phaseId, 115.f);
            MidiBuffer midi;
            if (at == 0) midi.addEvent(MidiMessage::noteOn(1, 45, uint8_t(127)), 0);
            if (!overlapping && at == 8192) midi.addEvent(MidiMessage::noteOff(1, 45), 0);
            if (at == 12288) midi.addEvent(MidiMessage::noteOn(1, 48, uint8_t(127)), 0);
            AudioBuffer<float> slice(audio.getArrayOfWritePointers(), 2, at, block);
            slice.clear();
            synth.processBlock(slice, midi);
        }
        return audio;
    };
    const auto baseline = phrase(false, false), changed = phrase(true, false);
    expect(std::equal(baseline.getReadPointer(0), baseline.getReadPointer(0) + 12288, changed.getReadPointer(0)) &&
               delta(baseline, changed) > .02 && delta(phrase(false, true), phrase(true, true)) == 0.,
           "sub phase automation moved a sounding or legato note, or missed the next fresh attack");
}

void wingFadeChecks()
{
    constexpr auto fadeId = "stackWingFadeInMs";
    const auto patch = [](VectorSynth& synth) {
        calibration(synth);
        set(synth, "stackDetune", 28);
        set(synth, "stackWidth", 91);
        set(synth, "stackPhase", 24);
        set(synth, "stackHarmonyMix", 42);
        set(synth, "stackSubDirect", 100);
        set(synth, "stackSub", 76);
    };
    for (const int rate : {48000, 96000})
    {
        VectorSynth synth;
        const auto* control = synth.state.getParameter(fadeId);
        expect(control && synth.getParameters()[240] == control && control->getVersionHint() == 39 &&
                   control->isAutomatable() && control->getDefaultValue() == 0.f && control->getText(0.f, 16) == "Off",
               "wing fade changed host order or defaults");
        patch(synth);
        const auto original = hold(synth, 45, rate / 2, rate);
        set(synth, fadeId, 95);
        const auto faded = hold(synth, 45, rate / 2, rate);
        expect(delta(faded, hold(synth, 45, rate / 2, rate, 256)) == 0.,
               "wing fade depended on the host callback partition");
        set(synth, "stackSub", 0);
        const auto withoutSub = hold(synth, 45, rate / 2, rate);
        set(synth, fadeId, 0);
        const auto originalWithoutSub = hold(synth, 45, rate / 2, rate);
        double earlySide = 0., fadedSide = 0., subEnergy = 0., subError = 0., settled = 0.;
        for (int frame = 0; frame < rate / 2; ++frame)
        {
            const auto a = original.getSample(0, frame), b = faded.getSample(0, frame);
            if (frame < int(.032 * rate))
            {
                const auto ax = a - original.getSample(1, frame), bx = b - faded.getSample(1, frame);
                earlySide += double(ax) * ax;
                fadedSide += double(bx) * bx;
                const auto low = b - withoutSub.getSample(0, frame);
                subEnergy += double(low) * low;
                subError = std::max(subError, std::abs(double(a - originalWithoutSub.getSample(0, frame) - low)));
            }
            if (frame > rate / 4)
                for (int channel : {0, 1})
                    settled = std::max(settled, std::abs(double(original.getSample(channel, frame) -
                                                                 faded.getSample(channel, frame))));
        }
        expect(earlySide > .08 && fadedSide < .10 * earlySide && settled < 1.e-7 &&
                   subEnergy > .5 && subError < 6.e-7,
               "the wings did not open from an intact sub and converge to their original stereo phase");

        set(synth, "stackSub", 76);
        set(synth, fadeId, 95);
        MemoryBlock saved;
        synth.getStateInformation(saved);
        VectorSynth recalled;
        recalled.setStateInformation(saved.getData(), int(saved.getSize()));
        expect(recalled.state.getRawParameterValue(fadeId)->load() == 95.f &&
                   delta(faded, hold(recalled, 45, rate / 2, rate)) == 0., "active wing fade did not recall exactly");
        auto legacy = synth.state.copyState();
        legacy.removeChild(legacy.getChildWithProperty("id", fadeId), nullptr);
        AudioProcessor::copyXmlToBinary(*legacy.createXml(), saved);
        recalled.setStateInformation(saved.getData(), int(saved.getSize()));
        expect(recalled.state.getRawParameterValue(fadeId)->load() == 0.f &&
                   delta(original, hold(recalled, 45, rate / 2, rate)) == 0., "an older patch inherited a wing fade");

        set(recalled, fadeId, 77);
        recalled.selectComparisonSlot(1);
        set(recalled, fadeId, 145);
        recalled.selectComparisonSlot(0);
        expect(recalled.state.getRawParameterValue(fadeId)->load() == 77.f, "patch comparison lost the wing fade");
        recalled.selectComparisonSlot(1);
        expect(recalled.state.getRawParameterValue(fadeId)->load() == 145.f, "patch comparison lost the alternate wing fade");
    }

    const auto phrase = [&](bool automate, bool legato) {
        VectorSynth synth;
        patch(synth);
        set(synth, fadeId, 95);
        set(synth, "voiceMode", legato ? 2.f : 0.f);
        constexpr int rate = 48000, block = 128, frames = 13200;
        synth.prepareToPlay(rate, block);
        AudioBuffer<float> audio(2, frames);
        for (int at = 0; at < frames; at += block)
        {
            if (automate && at == 1024) set(synth, fadeId, 0);
            MidiBuffer midi;
            if (at == 0) midi.addEvent(MidiMessage::noteOn(1, 45, uint8_t(127)), 0);
            if (!legato && at == 2048) midi.addEvent(MidiMessage::noteOff(1, 45), 0);
            if (at == 4096) midi.addEvent(MidiMessage::noteOn(1, 50, uint8_t(127)), 0);
            AudioBuffer<float> slice(audio.getArrayOfWritePointers(), 2, at, std::min(block, frames - at));
            slice.clear();
            synth.processBlock(slice, midi);
        }
        return audio;
    };
    const auto original = phrase(false, false), edited = phrase(true, false);
    for (int channel : {0, 1})
        expect(std::equal(original.getReadPointer(channel), original.getReadPointer(channel) + 4096, edited.getReadPointer(channel)),
               "automating the next fade edited a sounding note");
    expect(delta(original, edited) > .02 && delta(phrase(false, true), phrase(true, true)) == 0.,
           "wing fade missed a fresh note or restarted on a legato slide");
}

void cutoffAccentChecks()
{
    constexpr auto cutoffAccentId = "layerAAccentCutoff";
    VectorSynth synth;
    auto* control = synth.state.getParameter(cutoffAccentId);
    expect(control && synth.getParameters()[241] == control && control->getVersionHint() == 40 &&
               control->isAutomatable() && control->getDefaultValue() == 0.f && control->getText(0.f,16) == "Off",
           "Cutoff accent moved earlier controls or lost the Off detent");
    const auto render = [&](const MidiBuffer& score,int rate,int block,float depth,int edit = -1) {
        set(synth,cutoffAccentId,depth);
        synth.prepareToPlay(rate,block);
        AudioBuffer<float> audio(2,rate / 2);
        for (int at = 0; at < audio.getNumSamples(); at += block)
        {
            if (at == edit) set(synth,cutoffAccentId,24.f);
            const int count = std::min(block,audio.getNumSamples() - at);
            MidiBuffer midi;
            midi.addEvents(score,at,count,-at);
            AudioBuffer<float> slice(audio.getArrayOfWritePointers(),2,at,count);
            slice.clear();
            synth.processBlock(slice,midi);
        }
        synth.releaseResources();
        return audio;
    };
    const auto localDifference = [](const auto& a,const auto& b,int from,int to) {
        double peak = 0.;
        for (int n = from; n < to; ++n)
            for (int channel : {0,1})
                peak = std::max(peak,std::abs(double(a.getSample(channel,n)) - b.getSample(channel,n)));
        return peak;
    };
    const auto upper = [](const auto& wave,int first,int last,double rate) {
        const auto coefficient = -std::expm1(-MathConstants<double>::twoPi * 950. / rate);
        double low1 = 0., low2 = 0., energy = 0.;
        for (int i = 0; i < last; ++i)
        {
            const auto mid = .5 * (wave.getSample(0,i) + wave.getSample(1,i));
            low1 += coefficient * (mid - low1);
            low2 += coefficient * (mid - low1 - low2);
            if (i >= first) energy += std::pow(mid - low1 - low2,2);
        }
        return energy;
    };
    for (float modern : {0.f,1.f})
        for (int rate : {48000,96000})
        {
            calibration(synth);
            for (const auto [id,value] : {std::pair{"voiceModel",modern},{"oscAShape",0.f},{"layerAFilterBypass",0.f},
                    {"layerAFilterSlope",1.f},{"cutoff",288.f},{"resonance",20.f},{"ampRelease",190.f},
                    {"stackWidth",78.f},{"stackDetune",18.f},{"stackSub",66.f},{"stackSubDirect",100.f},
                    {"velocityDriveThreshold",81.f},{"velocityDriveDecay",108.f}})
                set(synth,id,value);
            MidiBuffer weak, strong;
            weak.addEvent(MidiMessage::noteOn(1,33,.48f),0);
            strong.addEvent(MidiMessage::noteOn(1,33,.99f),0);
            strong.addEvent(MidiMessage::noteOff(1,33),int(.06 * rate));
            const auto original = render(strong,rate,128,0.f);
            const auto accented = render(strong,rate,128,24.f);
            const auto first = int(.011 * rate), last = int(.05 * rate);
            const auto dark = upper(original,first,last,rate), open = upper(accented,first,last,rate);
            expect(delta(render(weak,rate,128,0.f),render(weak,rate,128,24.f)) == 0. &&
                       open > 2.6 * dark && localDifference(original,accented,int(.073 * rate),int(.112 * rate)) > .001 &&
                       localDifference(original,accented,int(.32 * rate),int(.39 * rate)) < 1.e-7,
                   "Hard attack, ghost or release did not follow cutoff accent. Upper ratio " + String(open / dark,3));
            expect(delta(accented,render(strong,rate,256,24.f)) == 0.,"Cutoff accent changed with aligned audio callbacks");
        }

    set(synth,"voiceMode",2.f);
    set(synth,"legatoRetrigger",0.f);
    set(synth,"glideTime",37.f);
    MidiBuffer legato;
    legato.addEvent(MidiMessage::noteOn(1,33,.48f),0);
    legato.addEvent(MidiMessage::noteOn(1,33,.99f),4608);
    const auto held = render(legato,48000,128,0.f);
    const auto retapped = render(legato,48000,128,0.f,2048);
    expect(localDifference(held,retapped,0,4608) == 0. &&
               localDifference(held,retapped,4672,7100) > .009,
           "Automation failed to open a fresh Legato Hold strike");
    set(synth,"layerAFilterBypass",1.f);
    expect(delta(render(legato,48000,128,0.f),render(legato,48000,128,24.f)) == 0.,
           "Cutoff accent changed the oscillator phase or amplitude in filter bypass");
    set(synth,"layerAFilterBypass",0.f);

    MidiBuffer returnToHeld;
    returnToHeld.addEvent(MidiMessage::noteOn(1,33,.98f),0);
    returnToHeld.addEvent(MidiMessage::noteOn(1,38,.48f),4608);
    returnToHeld.addEvent(MidiMessage::noteOff(1,38),11904);
    expect(delta(render(returnToHeld,48000,128,0.f),render(returnToHeld,48000,128,0.f,9216)) == 0.,
           "Returning to a previously held hard note created a new cutoff accent");

    MidiBuffer longHit;
    longHit.addEvent(MidiMessage::noteOn(1,33,.98f),0);
    const auto before = render(longHit,48000,128,0.f);
    const auto after = render(longHit,48000,128,19.5f);
    MemoryBlock saved;
    synth.getStateInformation(saved);
    set(synth,cutoffAccentId,0.f);
    synth.setStateInformation(saved.getData(),int(saved.getSize()));
    expect(control->convertFrom0to1(control->getValue()) == 19.5f &&
               delta(after,render(longHit,48000,128,19.5f)) == 0.,"Cutoff accent recall changed playback");
    auto prior = ValueTree::fromXml(*AudioProcessor::getXmlFromBinary(saved.getData(),int(saved.getSize())));
    prior.removeChild(prior.getChildWithProperty("id",cutoffAccentId),nullptr);
    AudioProcessor::copyXmlToBinary(*prior.createXml(),saved);
    synth.setStateInformation(saved.getData(),int(saved.getSize()));
    const auto restored = control->convertFrom0to1(control->getValue());
    expect(restored == 0.f && delta(before,render(longHit,48000,128,restored)) == 0.,
           "An earlier patch inherited cutoff accent");
}
}
void checkVectorStack()
{
    monitoringChecks();
    noiseChecks();
    layerToneChecks();
    harmonicWingsChecks();
    expressiveWingsChecks();
    dormantWingsRetune();
    centeredStackThenStereo();
    directSubChecks();
    toneLowCutChecks();
    subFadeChecks();
    subPhaseChecks();
    wingFadeChecks();
    cutoffAccentChecks();
    VectorSynth p;
    const auto& parameters = p.getParameters();
    expect(p.getNumPrograms() >= 41 && parameters.size() >= 196 &&
               parameters[195] == p.state.getParameter("stereoKeyPivot"),
           "factory or legacy automation layout moved");
    for(const char* label:{"Stack / Aurora Ceiling","Stack / Rubber Relay","Stack / Slow Bloom","Stack / Folded Wire"})
    {int i=program(p,label);expect(i>=32,"missing stock state");p.setCurrentProgram(i);auto audio=hold(p,54);
     expect(audio.getMagnitude(0,audio.getNumSamples())>.01f && std::isfinite(audio.getMagnitude(0,audio.getNumSamples())),"silent or non-finite patch");}
    calibration(p);auto centered=hold(p,69);double center=peak(centered,440,12000,12000);
    expect(center>.06,"dedicated center partial is missing");
    set(p,"stackDetune",36);set(p,"stackWidth",100);set(p,"stackPhase",100);auto wide=hold(p,69);
    double mono=peak(wide,440,12000,12000),side=0;
    for(int i=12000;i<24000;++i)side+=std::pow(double(wide.getSample(0,i)-wide.getSample(1,i))*.5,2);
    expect(std::abs(20.*std::log10(mono/center))<.8 && std::sqrt(side/12000.)>.006,"stereo unison lost pitch center or width");
    set(p,"stackSub",100);auto low=hold(p,69);double sub=peak(low,220,12000,12000);
    expect(sub>.1 && sub>8*peak(wide,220,12000,12000),"center sub octave");
    set(p,"stackMix",0);set(p,"stackSub",0);set(p,"stackDrive",0);set(p,"layerAFilterBypass",0);set(p,"cutoff",14000);set(p,"resonance",0);
    auto clean=hold(p,69);set(p,"stackDrive",21);auto pushed=hold(p,69);
    auto ratio=[&](auto& x){return peak(x,1320,12000,12000)/peak(x,440,12000,12000);};
    expect(ratio(pushed)>ratio(clean)*2.5 && ratio(pushed)>.025,"drive changed only level");
    auto treble=hold(p,105);double folded=peak(treble,23360,12000,12000)/peak(treble,3520,12000,12000);
    expect(folded<.007,"folded seventh harmonic from driven filter");
    calibration(p);set(p,"stackMix",100);set(p,"stackPM",85);set(p,"stackRatio",3);auto pm=hold(p,57);set(p,"stackPM",0);auto dry=hold(p,57);
    expect(delta(pm,dry)>.025,"phase modulation produced no audible waveform change");
    p.setCurrentProgram(33);set(p,"cutoff",450);const double bassHz=MidiMessage::getMidiNoteInHertz(30);
    for(float amount:{22.f,42.f,55.f,75.f})
    {
        set(p,"stackPM",amount);auto line=hold(p,30,48000);double floor=peak(line,bassHz,24000,24000),h2=peak(line,2*bassHz,24000,24000);
        expect(floor>.035&&floor>h2*.42,"PM erased the played F-sharp bass fundamental");
    }
    p.setCurrentProgram(32);MemoryBlock patch;p.getStateInformation(patch);VectorSynth restored;restored.setStateInformation(patch.getData(),int(patch.getSize()));
    expect(delta(hold(p,54),hold(restored,54))==0,"opaque modern state failed to recall");
    p.setCurrentProgram(28);MemoryBlock previous;p.getStateInformation(previous);auto xml=AudioProcessor::getXmlFromBinary(previous.getData(),int(previous.getSize()));
    auto tree=ValueTree::fromXml(*xml);
    for(int i=tree.getNumChildren();--i>=0;){auto child=tree.getChild(i);String id=child["id"];if(id=="voiceModel"||id.startsWith("stack"))tree.removeChild(i,nullptr);}
    auto legacy=tree.createXml();previous.reset();AudioProcessor::copyXmlToBinary(*legacy,previous);
    auto original=hold(p,57);restored.setCurrentProgram(35);restored.setStateInformation(previous.getData(),int(previous.getSize()));
    expect(restored.state.getRawParameterValue("voiceModel")->load()==0 && delta(original,hold(restored,57))==0,"legacy opaque state restored over active Stack");
}
}
