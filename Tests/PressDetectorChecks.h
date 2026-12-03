#pragma once

#include "../Plugins/Processor.h"
#include <cmath>
#include <stdexcept>

namespace studio::press_checks
{
using namespace juce;
constexpr double sampleRate = 48000.;

inline void require(bool pass,const char* why)
{
    if (!pass) throw std::runtime_error(std::string("Press detector: ")+why);
}

inline RangedAudioParameter& parameter(AudioProcessor& fx,const char* id)
{
    for (auto* item : fx.getParameters())
        if (auto* value = dynamic_cast<RangedAudioParameter*>(item); value && value->getParameterID() == id)
            return *value;
    throw std::runtime_error(std::string("Missing Press parameter ")+id);
}

inline void set(AudioProcessor& fx,const char* id,float value)
{
    auto& target = parameter(fx,id);
    target.setValueNotifyingHost(target.convertTo0to1(value));
}

inline int mode(AudioProcessor& fx)
{
    return roundToInt(parameter(fx,"detectorMode").getValue());
}

inline std::unique_ptr<AudioProcessor> compressor(bool rms,bool key=false,bool mono=false)
{
    auto fx = devices::makeToneEffect(devices::Kind::compressor);
    set(*fx,"threshold",-18.f);
    set(*fx,"ratio",3.f);
    set(*fx,"attack",.1f);
    set(*fx,"release",180.f);
    set(*fx,"makeup",0.f);
    set(*fx,"knee",0.f);
    set(*fx,"detectorMode",rms ? 1.f : 0.f);
    auto layout = fx->getBusesLayout();
    layout.inputBuses.set(0,mono ? AudioChannelSet::mono() : AudioChannelSet::stereo());
    layout.outputBuses.set(0,mono ? AudioChannelSet::mono() : AudioChannelSet::stereo());
    if (key) layout.inputBuses.set(1,mono ? AudioChannelSet::mono() : AudioChannelSet::stereo());
    require(fx->setBusesLayout(layout),"requested layout refused");
    return fx;
}

inline void process(AudioProcessor& fx, AudioBuffer<float>& audio, int block, int begin, int end)
{
    MidiBuffer midi;
    for (int i = begin; i < end; i += block)
    {
        AudioBuffer<float> span(audio.getArrayOfWritePointers(),audio.getNumChannels(),i,std::min(end-i,block));
        fx.processBlock(span,midi);
    }
}

inline AudioBuffer<float> render(AudioProcessor& fx, const AudioBuffer<float>& source,int block = 157)
{
    fx.prepareToPlay(sampleRate,block);
    AudioBuffer<float> result(source);
    process(fx,result,block,0,result.getNumSamples());
    return result;
}

inline float residual(const AudioBuffer<float>& a,const AudioBuffer<float>& b)
{
    float largest = 0;
    for (int ch = 0; ch < a.getNumChannels(); ++ch)
        for (int i = 0; i < a.getNumSamples(); ++i)
            largest = std::max(largest,std::abs(a.getSample(ch,i)-b.getSample(ch,i)));
    return largest;
}

inline AudioBuffer<float> source(bool key,bool both=false,double frequency=1000.)
{
    AudioBuffer<float> audio(key ? 4 : 2,39000);
    audio.clear();
    for (int i = 0; i < audio.getNumSamples(); ++i)
    {
        const auto x = float(.65 * std::sin(MathConstants<double>::twoPi*frequency*i/sampleRate));
        audio.setSample(0,i,key ? .29f : x);
        audio.setSample(1,i,key ? -.13f : -.37f*x);
        if (key)
        {
            audio.setSample(3,i,x);
            if (both) audio.setSample(2,i,-x);
        }
    }
    return audio;
}

inline void checkDetector()
{
    auto peak = compressor(false), rms = compressor(true);
    auto* choice = dynamic_cast<AudioParameterChoice*>(&parameter(*rms,"detectorMode"));
    require(choice && choice->getParameterIndex()==8 && choice->getVersionHint()==2 &&
            choice->choices == StringArray{"Peak","RMS"} && parameter(*rms,"detectorMode").getDefaultValue()==0.f &&
            rms->getNumPrograms()==5 && rms->getLatencySamples()==0,"portable choice contract");
    const auto signal = source(false), p = render(*peak,signal), r = render(*rms,signal);
    const auto difference = Decibels::gainToDecibels(r.getRMSLevel(0,30000,8000)/p.getRMSLevel(0,30000,8000));
    require(difference>1.4f && difference<2.2f,"RMS missed the expected steady-sine crest factor");
    require(residual(r,render(*rms,signal,37))==0.f,"RMS depends on callback partitions");
    for (int i = 0; i < r.getNumSamples(); ++i)
        require(std::abs(r.getSample(1,i) + .37f*r.getSample(0,i))<7.e-8f,"RMS moved the stereo image");

    auto keyed = compressor(true,true);
    auto onlyRight = source(true), opposite = source(true,true);
    const auto rightDuck = render(*keyed,onlyRight), bothDuck = render(*keyed,opposite);
    require(rightDuck.getRMSLevel(0,30000,8000)<.14f,"External right-only RMS key did not compress");
    for (int i = 0; i < rightDuck.getNumSamples(); ++i)
        require(rightDuck.getSample(0,i)==bothDuck.getSample(0,i) &&
                rightDuck.getSample(2,i)==onlyRight.getSample(2,i) &&
                rightDuck.getSample(3,i)==onlyRight.getSample(3,i),
                "Stereo key cancellation changed gain or wrote to the key input");
    onlyRight.clear(3,0,onlyRight.getNumSamples());
    require(residual(render(*keyed,onlyRight),onlyRight)==0.f,
            "Silent connected key fell back to the internal program");
    auto low = source(true,false,33.);
    const auto withLow = render(*keyed,low);
    set(*keyed,"keyHP",250.f);
    require(render(*keyed,low).getRMSLevel(0,30000,8000)>.28f && withLow.getRMSLevel(0,30000,8000)<.16f,
            "RMS detector was taken before the key filter");

    auto one = compressor(true,true,true);
    AudioBuffer<float> mono(2,opposite.getNumSamples());
    mono.copyFrom(0,0,opposite,0,0,mono.getNumSamples());
    mono.copyFrom(1,0,opposite,3,0,mono.getNumSamples());
    const auto shaped = render(*one,mono);
    for (int i = 0; i < mono.getNumSamples(); ++i)
        require(shaped.getSample(0,i)==rightDuck.getSample(0,i) &&
                shaped.getSample(1,i)==mono.getSample(1,i),"Mono key or program law changed");

    auto switched = compressor(false,true);
    auto live = source(true);
    switched->prepareToPlay(sampleRate,128);
    process(*switched,live,128,0,24000);
    const auto before = live.getSample(0,23999);
    set(*switched,"detectorMode",1);
    process(*switched,live,111,24000,live.getNumSamples());
    require(std::abs(live.getSample(0,24000)-before)<.0001f &&
            live.getSample(0,37000)>before*1.16f,"Detector automation snapped or never reached RMS");
    for (int i = 24001; i < 27000; ++i)
        require(std::abs(live.getSample(0,i)-live.getSample(0,i-1))<.0007f,"Detector transition jumped");
    MemoryBlock saved;
    rms->getStateInformation(saved);
    auto copied = compressor(false);
    copied->prepareToPlay(sampleRate,128);
    copied->setStateInformation(saved.getData(),int(saved.getSize()));
    auto recalled = signal;
    process(*copied,recalled,103,0,recalled.getNumSamples());
    require(mode(*copied)==1 && residual(recalled,r)==0.f,"RMS preset did not recall after prepare");
    auto xml = AudioProcessor::getXmlFromBinary(saved.getData(),int(saved.getSize()));
    auto old = ValueTree::fromXml(*xml);
    old.removeChild(old.getChildWithProperty("id","detectorMode"),nullptr);
    AudioProcessor::copyXmlToBinary(*old.createXml(),saved);
    copied->setStateInformation(saved.getData(),int(saved.getSize()));
    require(mode(*copied)==0 && residual(render(*copied,signal),p)==0.f,"Old state retained an edited RMS detector");
    for (int i = 0; i < copied->getNumPrograms(); ++i)
    {
        set(*copied,"detectorMode",1.f);
        copied->setCurrentProgram(i);
        require(mode(*copied)==0,"An archived Program inherited RMS");
    }
}

inline void checkStereoLink()
{
    for (bool rms : {false, true})
    {
        auto fx = compressor(rms, true);
        const auto &control = parameter(*fx, "stereoLink");
        require(control.getParameterIndex() == 9 && control.getVersionHint() == 3 &&
                    control.getDefaultValue() == 1.f && control.convertFrom0to1(0.f) == 0.f &&
                    control.convertFrom0to1(1.f) == 100.f && fx->getNumPrograms() == 5,
                "Stereo link parameter did not append to the old host order");
        const auto input = source(true);
        const auto linked = render(*fx, input);
        set(*fx, "stereoLink", 0.f);
        const auto independent = render(*fx, input);
        require(residual(independent, render(*fx, input, 37)) == 0.f, "Unlinked output depends on callback partitions");
        set(*fx, "stereoLink", 50.f);
        const auto halfway = render(*fx, input);
        for (int frame = 0; frame < input.getNumSamples(); ++frame)
        {
            const auto expected = std::sqrt(linked.getSample(0, frame) * independent.getSample(0, frame));
            require(independent.getSample(0, frame) == input.getSample(0, frame) &&
                        independent.getSample(1, frame) == linked.getSample(1, frame) &&
                        halfway.getSample(1, frame) == linked.getSample(1, frame) &&
                        std::abs(halfway.getSample(0, frame) - expected) < 1.5e-7f &&
                        halfway.getSample(2, frame) == input.getSample(2, frame) &&
                        halfway.getSample(3, frame) == input.getSample(3, frame),
                    "Right-only key, dB interpolation or key input routing is incorrect");
        }
        require(linked.getRMSLevel(0, 30000, 8000) < .14f,
                "Linked reduction failed to reach the opposite channel");

        auto main = compressor(rms);
        set(*main, "stereoLink", 0.f);
        const auto programme = source(false);
        const auto wet = render(*main, programme);
        set(*main, "mix", 37.f);
        set(*main, "makeup", 3.f);
        const auto parallel = render(*main, programme);
        for (int channel = 0; channel < programme.getNumChannels(); ++channel)
            for (int frame = 0; frame < programme.getNumSamples(); ++frame)
            {
                const auto expected = .63f * programme.getSample(channel, frame) +
                                      .37f * Decibels::decibelsToGain(3.f) * wet.getSample(channel, frame);
                require(std::abs(parallel.getSample(channel, frame) - expected) < 1.8e-7f,
                        "Parallel blend lost independent gain or applied makeup to the dry path");
            }
        auto mono = compressor(rms, true, true);
        auto layout = mono->getBusesLayout();
        layout.inputBuses.set(1, AudioChannelSet::stereo());
        require(mono->setBusesLayout(layout), "Mono main cannot accept a stereo key");
        AudioBuffer<float> monoWithStereoKey(3, input.getNumSamples());
        monoWithStereoKey.copyFrom(0, 0, input, 0, 0, input.getNumSamples());
        monoWithStereoKey.copyFrom(1, 0, input, 2, 0, input.getNumSamples());
        monoWithStereoKey.copyFrom(2, 0, input, 3, 0, input.getNumSamples());
        const auto monoLinked = render(*mono, monoWithStereoKey);
        set(*mono, "stereoLink", 0.f);
        require(residual(monoLinked, render(*mono, monoWithStereoKey)) == 0.f,
                "Stereo link changed the legacy mono main/stereo key behavior");
        layout = fx->getBusesLayout();
        layout.inputBuses.set(1, AudioChannelSet::mono());
        require(fx->setBusesLayout(layout), "Stereo main cannot accept a mono key");
        auto keyed = monoWithStereoKey;
        keyed.copyFrom(1, 0, input, 1, 0, input.getNumSamples());
        keyed.copyFrom(2, 0, input, 3, 0, input.getNumSamples());
        set(*fx, "stereoLink", 0.f);
        const auto sharedKey = render(*fx, keyed);
        set(*fx, "stereoLink", 100.f);
        require(residual(sharedKey, render(*fx, keyed)) == 0.f, "Mono sidechain was not shared equally");

        auto automate = [&](int block)
        {
            auto unit = compressor(rms, true);
            auto audio = source(true);
            for (int i = 0; i < audio.getNumSamples(); ++i)
                audio.setSample(3, i, .58f);
            unit->prepareToPlay(sampleRate, block);
            process(*unit, audio, block, 0, 18000);
            set(*unit, "stereoLink", 0.f);
            process(*unit, audio, block, 18000, 27000);
            set(*unit, "stereoLink", 100.f);
            process(*unit, audio, block, 27000, audio.getNumSamples());
            return audio;
        };
        const auto automated = automate(133);
        require(residual(automated, automate(71)) == 0.f &&
                    std::abs(automated.getSample(0, 18000) - automated.getSample(0, 17999)) < .0005f &&
                    std::abs(automated.getSample(0, 27000) - automated.getSample(0, 26999)) < .0005f &&
                    automated.getSample(0, 24000) == input.getSample(0, 24000) &&
                    std::abs(automated.getSample(0, 37500) - automated.getSample(0, 17500)) < 2.e-6f,
                "Stereo link automation jumped, lost linked history, or depended on callback boundaries");

        auto restored = compressor(rms, true);
        set(*restored, "stereoLink", 50.f);
        MemoryBlock bytes;
        restored->getStateInformation(bytes);
        restored = compressor(!rms, true);
        restored->prepareToPlay(sampleRate, 124);
        restored->setStateInformation(bytes.getData(), int(bytes.getSize()));
        auto recall = input;
        process(*restored, recall, 124, 0, recall.getNumSamples());
        require(residual(recall, halfway) == 0.f, "New state did not recall stereo link after prepare");
        auto old = ValueTree::fromXml(*AudioProcessor::getXmlFromBinary(bytes.getData(), int(bytes.getSize())));
        old.removeChild(old.getChildWithProperty("id", "stereoLink"), nullptr);
        AudioProcessor::copyXmlToBinary(*old.createXml(), bytes);
        restored->setStateInformation(bytes.getData(), int(bytes.getSize()));
        require(residual(render(*restored, input), linked) == 0.f, "Legacy state retained a later stereo link setting");
        for (int programme = 0; programme < restored->getNumPrograms(); ++programme)
        {
            set(*restored, "stereoLink", 0.f);
            restored->setCurrentProgram(programme);
            require(parameter(*restored, "stereoLink").getValue() == 1.f, "A factory Program retained partial link");
        }
    }
}

inline AudioBuffer<float> lowPassKey(double rate, double frequency, bool external = true)
{
    AudioBuffer<float> audio(external ? 4 : 2, roundToInt(rate));
    audio.clear();
    for (int frame = 0; frame < audio.getNumSamples(); ++frame)
    {
        const auto x = float(.65 * std::sin(MathConstants<double>::twoPi * frequency * frame / rate));
        audio.setSample(0, frame, external ? .29f : x);
        audio.setSample(1, frame, external ? -.13f : -.37f * x);
        if (external)
            audio.setSample(3, frame, x);
    }
    return audio;
}

inline AudioBuffer<float> renderKeyLowPass(AudioProcessor& fx, const AudioBuffer<float>& input, double rate, int block)
{
    fx.prepareToPlay(rate, block);
    auto audio = input;
    process(fx, audio, block, 0, audio.getNumSamples());
    return audio;
}

inline void checkKeyLowPass()
{
    for (auto rate : {48000., 96000.})
    {
        const int outAt = roundToInt(rate * .70), span = roundToInt(rate * .26);
        const auto output = [&](const AudioBuffer<float>& p) { return p.getRMSLevel(0, outAt, span); };
        const auto bass = lowPassKey(rate, 73.), hats = lowPassKey(rate, 6300.), middle = lowPassKey(rate, 365.);
        for (bool rms : {false, true})
        {
            auto fx = compressor(rms, true);
            auto& control = parameter(*fx, "keyLP");
            require(control.getParameterIndex() == 10 && control.getVersionHint() == 4 &&
                    control.getDefaultValue() == 0.f && control.convertFrom0to1(1.f) == 20000.f &&
                    control.getText(0.f, 12) == "Off" &&
                    control.getText(control.getValueForText("0.52 kHz"), 20) == "520 Hz" &&
                    fx->getLatencySamples() == 0 && fx->getNumPrograms() == 5,
                    "Key low-pass host range, units, order or latency changed");
            const auto broadBass = renderKeyLowPass(*fx, bass, rate, 131);
            const auto broadHats = renderKeyLowPass(*fx, hats, rate, 131);
            require(output(broadHats) < .15f && output(broadBass) < .16f,
                    "Reference keys failed to trigger gain reduction");
            set(*fx, "keyLP", 520.f);
            const auto lowBass = renderKeyLowPass(*fx, bass, rate, 131);
            const auto noHats = renderKeyLowPass(*fx, hats, rate, 131);
            require(residual(noHats, hats) == 0.f && output(lowBass) < .16f &&
                        std::abs(output(lowBass) / output(broadBass) - 1.f) < .002f &&
                        residual(lowBass, renderKeyLowPass(*fx, bass, rate, 43)) == 0.f,
                    "Key low-pass missed the kick, followed hats, or changed with callback size");
            for (int i = 0; i < bass.getNumSamples(); ++i)
                require(lowBass.getSample(2, i) == bass.getSample(2, i) &&
                        lowBass.getSample(3, i) == bass.getSample(3, i) &&
                        std::abs(lowBass.getSample(0, i) / .29f - lowBass.getSample(1, i) / -.13f) < 2.e-7f,
                        "Filtering the detector rewrote a key or moved the linked image");

            set(*fx, "keyHP", 250.f);
            require(output(renderKeyLowPass(*fx, lowPassKey(rate, 28.), rate, 131)) > .282f &&
                        output(renderKeyLowPass(*fx, middle, rate, 131)) < .18f &&
                        residual(renderKeyLowPass(*fx, hats, rate, 131), hats) == 0.f,
                    "The low-pass and high-pass did not combine around a midrange key");
            set(*fx, "keyHP", 0.f);
            MemoryBlock state;
            fx->getStateInformation(state);
            auto restored = compressor(!rms, true);
            restored->prepareToPlay(rate, 101);
            restored->setStateInformation(state.getData(), int(state.getSize()));
            auto reopened = bass;
            process(*restored, reopened, 101, 0, bass.getNumSamples());
            require(residual(lowBass, reopened) == 0.f, "Active detector filter failed preset recall");
            auto old = ValueTree::fromXml(*AudioProcessor::getXmlFromBinary(state.getData(), int(state.getSize())));
            old.removeChild(old.getChildWithProperty("id", "keyLP"), nullptr);
            AudioProcessor::copyXmlToBinary(*old.createXml(), state);
            restored->setStateInformation(state.getData(), int(state.getSize()));
            require(parameter(*restored, "keyLP").getValue() == 0.f &&
                        residual(broadHats, renderKeyLowPass(*restored, hats, rate, 73)) == 0.f,
                    "Old preset inherited a live key filter");
            for (int program = 0; program < restored->getNumPrograms(); ++program)
            {
                set(*restored, "keyLP", 710.f);
                restored->setCurrentProgram(program);
                require(parameter(*restored, "keyLP").getValue() == 0.f, "A factory Program inherited the cutoff");
            }

            auto internal = compressor(rms);
            const auto highProgramme = lowPassKey(rate, 6300., false);
            const auto internalBroad = renderKeyLowPass(*internal, highProgramme, rate, 257);
            set(*internal, "keyLP", 520.f);
            require(residual(renderKeyLowPass(*internal, highProgramme, rate, 113), highProgramme) == 0.f &&
                        output(internalBroad) < output(highProgramme) * .7f &&
                        output(renderKeyLowPass(*internal, lowPassKey(rate, 73., false), rate, 241)) < .24f,
                    "The internal detector filter changed the program spectrum or missed the bass");
        }

        const int on = roundToInt(rate * .20), raise = roundToInt(rate * .52), off = roundToInt(rate * .75);
        auto automate = [&](int block)
        {
            auto fx = compressor(true, true);
            set(*fx, "release", 70.f);
            auto audio = hats;
            fx->prepareToPlay(rate, block);
            process(*fx, audio, block, 0, on);
            set(*fx, "keyLP", 520.f);
            process(*fx, audio, block, on, raise);
            set(*fx, "keyLP", 9200.f);
            process(*fx, audio, block, raise, off);
            set(*fx, "keyLP", 0.f);
            process(*fx, audio, block, off, audio.getNumSamples());
            return audio;
        };
        const auto sweep = automate(137);
        const auto& key = sweep.getArrayOfReadPointers()[0];
        require(residual(sweep, automate(59)) == 0.f && key[raise - 1] == hats.getSample(0, raise - 1) &&
                    key[off - 1] < .16f && key[sweep.getNumSamples() - 1] < .15f,
                "Active cutoff automation did not follow both thresholds exactly");
        for (const int edge : {on, raise, off})
            for (int i = edge; i < edge + roundToInt(rate * .030); ++i)
                require(std::isfinite(key[i]) && std::abs(key[i] - key[i - 1]) < .004f,
                        "Moving or enabling the detector cutoff snapped");
    }
}

inline AudioBuffer<float> centerAndWideKey(double rate = sampleRate)
{
    AudioBuffer<float> input(4, roundToInt(rate * 1.06));
    for (int i = 0; i < input.getNumSamples(); ++i)
    {
        constexpr auto tau = MathConstants<double>::twoPi;
        const auto time = i / rate;
        const auto bass = .26 * std::sin(tau * 55. * time);
        const auto room = .07 * std::sin(tau * 271. * time);
        const auto kickTime = time - .07, accentTime = time - .43;
        const auto kick = kickTime >= 0. && kickTime < .19
            ? .87 * std::exp(-15. * kickTime) * std::sin(tau * (92. * kickTime - 95. * kickTime * kickTime)) : 0.;
        const auto accent = accentTime >= 0. && accentTime < .19
            ? std::exp(-12. * accentTime) * (.64 * std::sin(tau * 1100. * accentTime) +
                                           .19 * std::sin(tau * 1589. * accentTime)) : 0.;
        input.setSample(0, i, float(bass + room));
        input.setSample(1, i, float(bass - room));
        input.setSample(2, i, float(kick + accent));
        input.setSample(3, i, float(kick - accent));
    }
    return input;
}

inline double linkedKeyReduction(const AudioBuffer<float>& in, const AudioBuffer<float>& out,
                                 double sampleRate, bool duringKick)
{
    const int first = roundToInt(sampleRate * (duringKick ? .10 : .46));
    const int frames = roundToInt(sampleRate * .05);
    return Decibels::gainToDecibels(double(in.getRMSLevel(0, first, frames)) / out.getRMSLevel(0, first, frames));
}

inline void checkLinkedDetector()
{
    const auto music = centerAndWideKey();
    for (bool rms : {false, true})
    {
        auto fx = compressor(rms, true);
        set(*fx, "release", 75.f);
        auto& field = parameter(*fx, "linkedDetector");
        auto* choice = dynamic_cast<AudioParameterChoice*>(&field);
        require(choice && choice->choices == StringArray{"L/R max", "L/R power", "Mid", "Side"} &&
                    field.getParameterIndex() == 11 && field.getVersionHint() == 5 && field.getDefaultValue() == 0.f &&
                    field.isAutomatable() && fx->getNumPrograms() == 5 && fx->getLatencySamples() == 0,
                "Linked detector parameter or previous Program layout moved");
        const auto normal = render(*fx, music);
        MemoryBlock previous;
        fx->getStateInformation(previous);
        set(*fx, "linkedDetector", 2.f);
        const auto middle = render(*fx, music, 213);
        set(*fx, "linkedDetector", 3.f);
        const auto sides = render(*fx, music, 83);
        require(linkedKeyReduction(music, middle, sampleRate, true) > 2. &&
                    linkedKeyReduction(music, middle, sampleRate, false) < .07 &&
                    linkedKeyReduction(music, sides, sampleRate, true) < .001 &&
                    linkedKeyReduction(music, sides, sampleRate, false) > 2. &&
                    linkedKeyReduction(music, normal, sampleRate, false) > 2.,
                "Mid and Side failed to isolate the center kick and wide percussion on the bass bus");
        for (const auto* actual : {&middle, &sides})
            for (int i = 0; i < music.getNumSamples(); ++i)
            {
                const auto left = music.getSample(0, i), right = music.getSample(1, i);
                require(actual->getSample(2, i) == music.getSample(2, i) &&
                            actual->getSample(3, i) == music.getSample(3, i) &&
                            std::abs(left * actual->getSample(1, i) - right * actual->getSample(0, i)) < 2.e-8f,
                        "New shared detection wrote into its external key or changed the stereo image");
            }

        const auto single = source(true);
        set(*fx, "linkedDetector", 0.f);
        const auto strongest = render(*fx, single);
        set(*fx, "linkedDetector", 1.f);
        const auto powerAverage = render(*fx, single);
        const auto relief = Decibels::gainToDecibels(powerAverage.getRMSLevel(0,30000,8000) /
                                                   strongest.getRMSLevel(0,30000,8000));
        require(std::abs(relief - 2.0069f) < .08f, "Linked power averaging failed the one-sided 3 dB detector law");

        set(*fx, "stereoLink", 0.f);
        const auto independent = render(*fx, music);
        for (auto mode : {0.f,2.f,3.f})
        {
            set(*fx, "linkedDetector", mode);
            require(residual(independent, render(*fx,music)) == 0.f,
                    "The linked selector affected the independent stereo path");
        }
        set(*fx, "stereoLink", 100.f);
        MemoryBlock shaped;
        fx->getStateInformation(shaped);
        auto oldXml = AudioProcessor::getXmlFromBinary(previous.getData(), int(previous.getSize()));
        require(oldXml != nullptr, "Could not capture archive compressor state");
        auto old = ValueTree::fromXml(*oldXml);
        old.removeChild(old.getChildWithProperty("id","linkedDetector"), nullptr);
        AudioProcessor::copyXmlToBinary(*old.createXml(), previous);
        fx->setStateInformation(previous.getData(), int(previous.getSize()));
        require(field.getValue() == 0.f && residual(normal,render(*fx,music)) == 0.f,
                "Old state inherited Mid/Side or changed maximum-detector audio");
        fx->setStateInformation(shaped.getData(), int(shaped.getSize()));
        require(field.getValue() == 1.f && residual(sides,render(*fx,music)) == 0.f,
                "Side detector selection did not recall sample-exactly");
        fx->setCurrentProgram(2);
        require(field.getValue() == 0.f, "Earlier factory Program retained Side mode");
    }

    auto mono = compressor(true, true, true);
    const auto stereo = source(true);
    AudioBuffer<float> monoKey(2, stereo.getNumSamples());
    monoKey.copyFrom(0, 0, stereo, 0, 0, monoKey.getNumSamples());
    monoKey.copyFrom(1, 0, stereo, 3, 0, monoKey.getNumSamples());
    const auto monoNormal = render(*mono, monoKey);
    set(*mono, "linkedDetector", 2.f);
    require(residual(monoNormal, render(*mono,monoKey)) == 0.f, "A mono key did not retain its center detection");
    set(*mono, "linkedDetector", 3.f);
    require(residual(monoKey, render(*mono,monoKey)) == 0.f, "A mono key falsely triggered Side ducking");

    auto precise = compressor(true,true);
    set(*precise,"threshold",-60.f);
    set(*precise,"linkedDetector",3.f);
    auto narrow = source(true);
    for (int i = 0; i < narrow.getNumSamples(); ++i)
    {
        constexpr auto tau = MathConstants<double>::twoPi;
        const auto middle = float(4. * std::sin(tau * 55. * i / sampleRate));
        const auto side = float(.00006 * std::sin(tau * 1733. * i / sampleRate));
        narrow.setSample(2,i,middle + side);
        narrow.setSample(3,i,middle - side);
    }
    require(residual(narrow,render(*precise,narrow)) == 0.f,
            "A hot nearly mono key created artificial side power at a low threshold");

    auto filtered = compressor(true,true);
    set(*filtered, "linkedDetector", 3.f);
    const auto bright = source(true,true,6500.);
    const auto open = render(*filtered,bright);
    set(*filtered, "keyLP", 540.f);
    require(open.getRMSLevel(0,30000,8000) < .18f && residual(bright,render(*filtered,bright)) == 0.f,
            "Side detection ignored the existing key filters or colored the program");

    const auto wide = source(true,true);
    const auto automate = [&](int block) {
        auto fx = compressor(true,true);
        auto audio = wide;
        fx->prepareToPlay(sampleRate,block);
        process(*fx,audio,block,0,12131);
        set(*fx,"linkedDetector",2.f);
        process(*fx,audio,block,12131,26803);
        set(*fx,"linkedDetector",1.f);
        process(*fx,audio,block,26803,audio.getNumSamples());
        return audio;
    };
    const auto moving = automate(193);
    require(residual(moving,automate(37)) == 0.f &&
                moving.getRMSLevel(0,22700,2400) > .27f && moving.getRMSLevel(0,35500,2500) < .18f,
            "Live RMS detector changes were block-dependent or missed the shared motion");
    for (auto at : {12131,26803})
        for (int i = at; i < at + 2400; ++i)
            require(std::abs(moving.getSample(0,i) - moving.getSample(0,i-1)) < .001f,
                    "Changing the linked detector snapped the program");
}

inline void checkMaxReduction()
{
    auto fx = compressor(false, true);
    auto& limit = parameter(*fx, "maxReduction");
    require(limit.getParameterIndex() == int(devices::pressMaxReductionIndex) && limit.getVersionHint() == 6 &&
            limit.getDefaultValue() == 0.f && limit.getText(0.f, 32) == "Off" && fx->getLatencySamples() == 0,
            "Max reduction has an incompatible host mapping");
    set(*fx, "threshold", -30.f);
    set(*fx, "ratio", 8.f);
    set(*fx, "stereoLink", 0.f);
    auto input = source(true);
    for (int i = 0; i < input.getNumSamples(); ++i)
    {
        input.setSample(2, i, .70f);
        input.setSample(3, i, .036f);
    }
    const auto before = render(*fx, input);
    MemoryBlock offState;
    fx->getStateInformation(offState);
    set(*fx, "maxReduction", 6.f);
    const auto after = render(*fx, input);
    const auto steady = after.getNumSamples() - 1;
    const auto gainDb = [&](const AudioBuffer<float>& output, int channel) {
        return Decibels::gainToDecibels(output.getSample(channel, steady) / input.getSample(channel, steady));
    };
    require(gainDb(before, 0) < -20.f && std::abs(gainDb(after, 0) + 6.f) < .0001f &&
            gainDb(after, 1) == gainDb(before, 1), "The cap failed to retain below-cap reduction or protect a strong hit");
    require(residual(after, render(*fx, input, 73)) == 0.f && after.getSample(2, steady) == input.getSample(2, steady) &&
            after.getSample(3, steady) == input.getSample(3, steady), "The cap depended on block size or changed the sidechain audio");
    require(std::abs(dynamic_cast<devices::Processor&>(*fx).gainReductionDb.load() - 6.f) < .0001f,
            "The gain reduction meter reported uncapped attenuation");
    MemoryBlock cappedState;
    fx->getStateInformation(cappedState);
    auto old = ValueTree::fromXml(*AudioProcessor::getXmlFromBinary(offState.getData(), int(offState.getSize())));
    old.removeChild(old.getChildWithProperty("id", "maxReduction"), nullptr);
    AudioProcessor::copyXmlToBinary(*old.createXml(), offState);
    fx->setStateInformation(offState.getData(), int(offState.getSize()));
    require(limit.getValue() == 0.f && residual(before, render(*fx, input)) == 0.f,
            "A legacy state inherited a live reduction cap");
    fx->setStateInformation(cappedState.getData(), int(cappedState.getSize()));
    require(residual(after, render(*fx, input)) == 0.f, "The reduction cap did not recall sample for sample");
    fx->setCurrentProgram(3);
    require(limit.getValue() == 0.f, "A factory Program retained the live cap");

    const auto automate = [&](int block) {
        auto comp = compressor(false, true);
        set(*comp, "threshold", -30.f);
        set(*comp, "ratio", 8.f);
        set(*comp, "stereoLink", 50.f);
        comp->prepareToPlay(sampleRate, block);
        AudioBuffer<float> audio(input);
        process(*comp, audio, block, 0, 12345);
        set(*comp, "maxReduction", 6.f);
        process(*comp, audio, block, 12345, 28571);
        set(*comp, "maxReduction", 0.f);
        process(*comp, audio, block, 28571, audio.getNumSamples());
        return audio;
    };
    const auto automation = automate(157);
    require(residual(automation, automate(43)) == 0.f, "Reduction-cap automation depends on callback partitions");
    for (auto center : {12345, 28571})
        for (int i = center; i < center + 720; ++i)
            require(std::abs(automation.getSample(0, i) - automation.getSample(0, i - 1)) < .002f,
                    "Changing the reduction cap snapped the wet signal");
    const float cappedGain = Decibels::decibelsToGain(-6.f);
    require(std::abs(automation.getSample(0, 20000) - .29f * cappedGain) < 1.e-6f &&
            std::abs(automation.getSample(1, 20000) + .13f * cappedGain) < 1.e-6f,
            "The cap was not applied to each channel after stereo-link blending");
}
} // namespace studio::press_checks
