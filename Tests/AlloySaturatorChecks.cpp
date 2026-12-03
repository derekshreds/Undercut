#include "../Plugins/AlloySaturator.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <functional>
#include <stdexcept>

namespace studio
{
namespace
{
using namespace juce;
constexpr double rate = 48000., tau = MathConstants<double>::twoPi;

void expect(bool ok, const String& message)
{
    if (!ok) throw std::runtime_error(("Alloy: " + message).toStdString());
}
RangedAudioParameter& parameter(AudioProcessor& unit, const String& id)
{
    for (auto* p : unit.getParameters())
        if (auto* value = dynamic_cast<RangedAudioParameter*>(p); value && value->getParameterID() == id)
            return *value;
    throw std::runtime_error(("Alloy: missing parameter " + id).toStdString());
}
void set(AudioProcessor& unit, const String& id, float value)
{
    auto& p = parameter(unit, id);
    p.setValueNotifyingHost(p.convertTo0to1(value));
}
float get(AudioProcessor& unit, const String& id)
{
    auto& p = parameter(unit, id);
    return p.convertFrom0to1(p.getValue());
}
void settings(AudioProcessor& unit, float drive, float wet, float tone = 0.f, bool match = false, float bias = 0.f)
{
    set(unit,"drive",drive);
    set(unit,"bias",bias);
    set(unit,"tone",tone);
    set(unit,"mix",wet);
    set(unit,"match",match ? 1.f : 0.f);
    set(unit,"trim",0.f);
}
void process(AudioProcessor& unit, AudioBuffer<float>& audio, bool varied, bool bypass = false)
{
    constexpr int chunks[]{1, 63, 301, 17, 257, 43, 512};
    MidiBuffer midi;
    for (int first = 0, block = 0; first < audio.getNumSamples();)
    {
        const auto n = std::min(audio.getNumSamples() - first, varied ? chunks[block++ % 7] : 128);
        AudioBuffer<float> view(audio.getArrayOfWritePointers(), audio.getNumChannels(), first, n);
        if (bypass) unit.processBlockBypassed(view,midi);
        else unit.processBlock(view,midi);
        first += n;
    }
}
AudioBuffer<float> sine(int channels, int frames, double frequency, float amplitude)
{
    AudioBuffer<float> audio(channels, frames);
    for (int i = 0; i < frames; ++i)
        for (int ch = 0; ch < channels; ++ch)
            audio.setSample(ch, i, amplitude*float(std::sin(tau*(frequency*i/rate + .13*ch))));
    return audio;
}
double spectralLevel(const float* data, int first, int frames, double hz)
{
    double x = 0., y = 0.;
    for (int i = first; i < first + frames; ++i)
    {
        const auto phi = tau * hz * i / rate;
        x += data[i]*std::cos(phi);
        y += data[i]*std::sin(phi);
    }
    return 20.*std::log10(std::max(1.e-12,2.*std::hypot(x,y)/frames));
}

AudioBuffer<float> pass(const AudioBuffer<float>& input, float drive, float wet, float tone = 0.f,
                        bool match = false, float bias = 0.f, bool varied = false,
                        bool protect = false, float cutoff = 155.f, int voice = 0, int placement = 0, float trim = 0.f)
{
    auto unit = devices::makeAlloySaturator();
    auto layout = unit->getBusesLayout();
    if (input.getNumChannels() == 1)
    {
        layout.inputBuses.set(0, AudioChannelSet::mono());
        layout.outputBuses.set(0, AudioChannelSet::mono());
        expect(unit->setBusesLayout(layout),"mono routing was refused");
    }
    unit->prepareToPlay(rate, 128);
    settings(*unit,drive,wet,tone,match,bias);
    set(*unit,"bassProtect",protect ? 1.f : 0.f);
    set(*unit,"bassCutoff",cutoff);
    set(*unit,"voicing",float(voice));
    set(*unit,"colorPlacement",float(placement));
    set(*unit,"trim",trim);
    AudioBuffer<float> output(input);
    process(*unit,output,varied);
    return output;
}

float difference(const AudioBuffer<float>& a,const AudioBuffer<float>& b)
{
    float peak = 0.f;
    for (int ch = 0; ch < a.getNumChannels(); ++ch)
        for (int i = 0; i < a.getNumSamples(); ++i)
            peak = std::max(peak,std::abs(a.getSample(ch,i)-b.getSample(ch,i)));
    return peak;
}

void checkDriveLowCut()
{
    auto unit = devices::makeAlloySaturator();
    auto& p = parameter(*unit, "driveLowCutHz");
    expect(p.isAutomatable() && p.getVersionHint() == 9 && unit->getParameters().indexOf(&p) == 17 &&
               get(*unit, "driveLowCutHz") == 0.f && p.getText(0.f, 0) == "Off",
           "drive low cut changed old parameter positions or its exact Off detent");

    for (const auto sampleRate : {44100., 48000., 96000.})
    {
        const auto first = int(sampleRate / 5.), length = int(sampleRate);
        AudioBuffer<float> input(2, first + length + 200);
        for (int i = 0; i < input.getNumSamples(); ++i)
        {
            const auto phase = tau * i / sampleRate;
            const float low = .70f * float(std::sin(48. * phase));
            input.setSample(0, i, low + .20f * float(std::sin(841. * phase)));
            input.setSample(1, i, low + .19f * float(std::sin(841. * phase + .46)));
        }

        const auto path = [&](float lowCut, bool protect, bool varied, bool mastering) {
            auto effect = devices::makeAlloySaturator();
            settings(*effect, 17.f, 100.f, 0.f, true, 0.f);
            set(*effect, "bassProtect", protect ? 1.f : 0.f);
            set(*effect, "bassCutoff", 220.f);
            set(*effect, "driveLowCutHz", lowCut);
            set(*effect, "oversampling", mastering ? 1.f : 0.f);
            effect->prepareToPlay(sampleRate, 512);
            AudioBuffer<float> audio(input);
            process(*effect, audio, varied);
            return audio;
        };
        const auto at = [&](const AudioBuffer<float>& b, double hz, int channel = 0) {
            double x = 0., y = 0.;
            for (int i = first; i < first + length; ++i)
            {
                const auto angle = tau * hz * i / sampleRate;
                x += b.getSample(channel, i) * std::cos(angle);
                y += b.getSample(channel, i) * std::sin(angle);
            }
            return 20. * std::log10(std::max(1.e-10, 2. * std::hypot(x, y) / length));
        };
        const auto broad = path(0.f, false, true, false);
        const auto residualOnly = path(0.f, true, true, false);
        const auto selected = path(220.f, false, true, false);
        const auto selected16 = path(220.f, false, true, true);
        expect(difference(selected, path(220.f, false, false, false)) < 3.e-7f,
               "input split depended on callback partition");
        for (int channel = 0; channel < 2; ++channel)
        {
            const auto body = at(selected, 841., channel);
            expect(std::abs(at(selected, 48., channel) - at(input, 48., channel)) < .75 &&
                       at(input, 48., channel) - at(broad, 48., channel) > 4.,
                   "Drive low cut did not retain the low fundamental during hard drive");
            expect(body > at(broad, 841., channel) + 3. && at(selected, 2523., channel) > -44.,
                   "Drive low cut did not keep the saturation body and generated harmonics");
            for (const double sideband : {745., 937.})
                expect(at(residualOnly, sideband, channel) - at(selected, sideband, channel) > 17.,
                       "the excluded low tone still modulated the upper saturation band");
            expect(std::abs(at(selected16, 48., channel) - at(selected, 48., channel)) < .03 &&
                       std::abs(at(selected16, 841., channel) - body) < .06,
                   "16x quality changed the drive low cut band structure");
        }
    }

    set(*unit, "driveLowCutHz", 172.f);
    MemoryBlock active;
    unit->getStateInformation(active);
    auto xml = AudioProcessor::getXmlFromBinary(active.getData(), int(active.getSize()));
    auto legacy = ValueTree::fromXml(*xml);
    legacy.removeChild(legacy.getChildWithProperty("id", "driveLowCutHz"), nullptr);
    MemoryBlock savedBeforeCut;
    AudioProcessor::copyXmlToBinary(*legacy.createXml(), savedBeforeCut);
    unit->setStateInformation(savedBeforeCut.getData(), int(savedBeforeCut.getSize()));
    expect(get(*unit, "driveLowCutHz") == 0.f, "old state inherited active input filtering");
    unit->setStateInformation(active.getData(), int(active.getSize()));
    expect(get(*unit, "driveLowCutHz") == 172.f, "active input filtering did not recall");
    unit->setCurrentProgram(2);
    expect(get(*unit, "driveLowCutHz") == 0.f, "published factory program inherited custom filtering");
}

void checkColorHighCut()
{
    auto unit = devices::makeAlloySaturator();
    auto& p = parameter(*unit, "colorHighCutHz");
    expect(p.isAutomatable() && p.getVersionHint() == 10 && unit->getParameters().indexOf(&p) == 18 &&
               get(*unit, "colorHighCutHz") == 0.f && p.getText(0.f, 0) == "Off",
           "color high cut changed old parameter positions or its Off default");

    constexpr int first = 12000, length = 48000;
    AudioBuffer<float> input(2, first + length);
    for (int i = 0; i < input.getNumSamples(); ++i)
    {
        const auto time = tau * i / rate;
        for (int channel = 0; channel < 2; ++channel)
            input.setSample(channel, i, float(.46*std::sin(63.*time) + .21*std::sin(750.*time + .17*channel) +
                                              .12*std::sin(6500.*time + .43*channel)));
    }
    const auto render = [&](float cutoff, float wet, bool varied) {
        auto effect = devices::makeAlloySaturator();
        settings(*effect, 15.f, wet, 0.f, true);
        set(*effect, "colorHighCutHz", cutoff);
        effect->prepareToPlay(rate, 512);
        AudioBuffer<float> result(input);
        process(*effect, result, varied);
        return result;
    };
    const auto dry = render(0.f, 0.f, true);
    auto full = render(0.f, 100.f, true);
    auto limited = render(2100.f, 100.f, true);
    expect(difference(limited, render(2100.f, 100.f, false)) == 0.f, "color filtering depended on callback partition");
    expect(difference(dry, render(2100.f, 0.f, true)) == 0.f, "color high cut filtered the aligned dry path");
    for (int channel = 0; channel < 2; ++channel)
    {
        full.addFrom(channel, 0, dry, channel, 0, full.getNumSamples(), -1.f);
        limited.addFrom(channel, 0, dry, channel, 0, limited.getNumSamples(), -1.f);
        const auto movement = [&](double hz) {
            return spectralLevel(limited.getReadPointer(channel), first, length, hz) -
                   spectralLevel(full.getReadPointer(channel), first, length, hz);
        };
        expect(std::abs(movement(750.)) < .16 && movement(6500.) < -18.,
               "cutoff did not retain the mids and remove high saturation color");
    }

    set(*unit, "colorHighCutHz", 2100.f);
    MemoryBlock active;
    unit->getStateInformation(active);
    auto xml = AudioProcessor::getXmlFromBinary(active.getData(), int(active.getSize()));
    auto legacy = ValueTree::fromXml(*xml);
    legacy.removeChild(legacy.getChildWithProperty("id", "colorHighCutHz"), nullptr);
    MemoryBlock old;
    AudioProcessor::copyXmlToBinary(*legacy.createXml(), old);
    unit->setStateInformation(old.getData(), int(old.getSize()));
    expect(get(*unit, "colorHighCutHz") == 0.f, "an old preset inherited active color filtering");
    unit->setStateInformation(active.getData(), int(active.getSize()));
    expect(get(*unit, "colorHighCutHz") == 2100.f, "active color filtering did not recall");
    unit->setCurrentProgram(2);
    expect(get(*unit, "colorHighCutHz") == 0.f, "a factory program inherited custom color filtering");
}

void checkBassProtection()
{
    auto unit = devices::makeAlloySaturator();
    expect(unit->getParameters().size()>=11 && unit->getParameters()[6]==&parameter(*unit,"bassProtect") &&
           unit->getParameters()[7]==&parameter(*unit,"bassCutoff") &&
           parameter(*unit,"bassProtect").getVersionHint()==2 && parameter(*unit,"bassCutoff").getVersionHint()==2 &&
           get(*unit,"bassProtect")==0.f && get(*unit,"bassCutoff")==155.f,"protection changed legacy parameter positions");
    constexpr int start = 12000, length = 48000;
    const auto bass = sine(2,start+length,45.,.62f);
    const auto dry = pass(bass,12.f,0.f,-1.4f,true,-11.f);
    const auto original = pass(bass,12.f,58.f,-1.4f,true,-11.f);
    const auto protectedBass = pass(bass,12.f,58.f,-1.4f,true,-11.f,true,true);
    const auto level = [](const AudioBuffer<float>& b,double hz)
    {
        return spectralLevel(b.getReadPointer(0),start,length,hz);
    };
    expect(std::abs(level(protectedBass,45.)-level(dry,45.))<.055 &&
           level(dry,45.)-level(original,45.)>2.4,"45 Hz fundamental was not protected");
    expect(difference(original,pass(bass,12.f,58.f,-1.4f,true,-11.f,false,false,490.f))==0.f,
           "an inactive cutoff changed audio");
    expect(difference(dry,pass(bass,12.f,0.f,-1.4f,true,-11.f,true,true))==0.f,
           "protection changed the exact delayed dry endpoint");
    expect(difference(protectedBass,pass(bass,12.f,58.f,-1.4f,true,-11.f,false,true))<2.e-7f,
           "protection changed with callback partition");

    const auto upper = sine(1,start+length,1700.,.48f);
    const auto normalUpper = pass(upper,12.f,58.f,-1.4f,true,-11.f);
    const auto protectedUpper = pass(upper,12.f,58.f,-1.4f,true,-11.f,true,true);
    expect(level(protectedUpper,5100.)>-37. &&
           std::abs(level(protectedUpper,5100.)-level(normalUpper,5100.))<.05,
           "bass protection removed the generated upper harmonics");
    const auto tap = [&]
    {
        AudioBuffer<float> pulse(1,1300);
        pulse.clear();
        pulse.setSample(0,322,.002f);
        return pass(pulse,-12.f,100.f,0.f,true,0.f,true,true);
    }();
    unit->prepareToPlay(rate,128);
    int strongest = 0;
    for (int n = 1; n < tap.getNumSamples(); ++n)
        if (std::abs(tap.getSample(0,n)) > std::abs(tap.getSample(0,strongest))) strongest = n;
    expect(strongest==322+unit->getLatencySamples(),"protected wet and dry impulse were not aligned");

    settings(*unit,12.f,58.f,-1.4f,true,-11.f);
    MemoryBlock old;
    unit->getStateInformation(old);
    auto tree = ValueTree::fromXml(*AudioProcessor::getXmlFromBinary(old.getData(),int(old.getSize())));
    for (const auto* id : {"bassProtect","bassCutoff"})
        tree.removeChild(tree.getChildWithProperty("id",id),nullptr);
    AudioProcessor::copyXmlToBinary(*tree.createXml(),old);
    set(*unit,"bassProtect",1.f);
    set(*unit,"bassCutoff",155.f);
    MemoryBlock active;
    unit->getStateInformation(active);
    unit->setStateInformation(old.getData(),int(old.getSize()));
    expect(get(*unit,"bassProtect")==0.f && get(*unit,"bassCutoff")==155.f,"older preset inherited protection");
    unit->reset();
    unit->setStateInformation(active.getData(),int(active.getSize()));
    auto recalled = bass;
    process(*unit,recalled,false);
    expect(difference(protectedBass,recalled)<2.e-7f,"protection did not recall after prepare");
    auto bypassed = bass;
    unit->reset();
    process(*unit,bypassed,true,true);
    expect(difference(dry,bypassed)==0.f,"protection retimed host bypass");

    unit->reset();
    set(*unit,"bassProtect",0.f);
    auto live = sine(2,27000,83.,.44f);
    const auto span = [&](int first,int size)
    {
        AudioBuffer<float> block(live.getArrayOfWritePointers(),2,first,size);
        process(*unit,block,true);
    };
    span(0,9000);
    set(*unit,"bassProtect",1.f);
    span(9000,8000);
    set(*unit,"bassCutoff",460.f);
    span(17000,10000);
    for (int i = 9000; i < live.getNumSamples(); ++i)
        expect(std::isfinite(live.getSample(0,i)) &&
               std::abs(live.getSample(0,i)-live.getSample(0,i-1))<.012f,
               "protection automation introduced a hard edge");
}

void checkFilterReopen()
{
    constexpr int off = 5520, on = off + 1872, length = 14000;
    constexpr int smallBlock = 67, largeBlock = 4096;
    auto input = sine(2, length, 55., .48f);
    for (int i = 0; i < length; ++i)
        for (int channel = 0; channel < 2; ++channel)
            input.addSample(channel, i, float(.16 * std::sin(tau * 735. * i / rate + .4 * channel)
                                               + .11 * std::sin(tau * 3450. * i / rate - .6 * channel)));
    struct FilterEdit
    {
        const char* enable;
        const char* cutoff;
        float first, next;
    };
    for (const auto& edit : std::array<FilterEdit, 3>{{
             {nullptr, "driveLowCutHz", 48.f, 430.f},
             {nullptr, "colorHighCutHz", 7500.f, 550.f},
             {"bassProtect", "bassCutoff", 47.f, 410.f}}})
    {
        const auto render = [&](int blockSize)
        {
            auto effect = devices::makeAlloySaturator();
            effect->prepareToPlay(rate, largeBlock);
            settings(*effect, 16.f, 100.f, -.7f, true, 24.f);
            set(*effect, edit.cutoff, edit.first);
            if (edit.enable) set(*effect, edit.enable, 1.f);
            AudioBuffer<float> result(input);
            MidiBuffer midi;
            for (int at = 0; at < length;)
            {
                if (at == off) set(*effect, edit.enable ? edit.enable : edit.cutoff, 0.f);
                if (at == on)
                {
                    set(*effect, edit.cutoff, edit.next);
                    if (edit.enable) set(*effect, edit.enable, 1.f);
                }
                const auto end = at < off ? off : at < on ? on : length;
                const auto count = std::min(blockSize, end - at);
                AudioBuffer<float> chunk(result.getArrayOfWritePointers(), 2, at, count);
                effect->processBlock(chunk, midi);
                at += count;
            }
            return result;
        };
        expect(difference(render(smallBlock), render(largeBlock)) == 0.f,
               String(edit.cutoff) + " reopened differently when Off ended inside a processing block");
    }
}

void checkVoicings()
{
    auto unit = devices::makeAlloySaturator();
    const auto& control = parameter(*unit, "voicing");
    expect(unit->getParameters().size() >= 11 && unit->getParameters()[8] == &control &&
           control.getVersionHint() == 3 && control.getNumSteps() == 3 && get(*unit,"voicing") == 0.f &&
           control.getText(0.f,30) == "Original" && control.getText(.5f,30) == "Rounded" &&
           control.getText(1.f,30) == "Valve", "voicing was not appended as a three-step Original-first choice");

    constexpr int first = 12000, frames = 24000;
    const auto source = sine(2, first + frames, 1000., .47f);
    const auto original = pass(source, 13, 100, 0, true);
    const auto rounded = pass(source, 13, 100, 0, true, 0, false, false, 155, 1);
    const auto valve = pass(source, 13, 100, 0, true, 0, false, false, 155, 2);
    const auto level = [](const auto& audio, double hz) {
        return spectralLevel(audio.getReadPointer(0), first, frames, hz);
    };
    expect(level(original, 3000.) - level(rounded, 3000.) > .8 && level(rounded, 2000.) < -95.,
           "Rounded should soften the third harmonic while staying symmetric at zero bias");
    expect(level(valve, 2000.) > -40. && level(original, 2000.) < -95. &&
           difference(valve, rounded) > .04f, "Valve did not generate its intentional second harmonic");

    for (int voice = 1; voice <= 2; ++voice)
    {
        const auto aligned = pass(source, 13, 58, 0, true, 18, false, true, 155, voice);
        expect(difference(aligned, pass(source, 13, 58, 0, true, 18, true, true, 155, voice)) < 2.e-7f,
               "voiced saturation and protection depended on callback size");
        const auto quiet = sine(1, first + frames, 1000., .0008f);
        const auto matched = pass(quiet, 18, 100, 0, true, -61, true, false, 155, voice);
        expect(std::abs(level(quiet, 1000.) - level(matched, 1000.)) < .15,
               "the voiced curve lost its small-signal drive match at a nonzero bias");
        const auto dc = pass(sine(1, first+frames, 700., .63f), 18, 100, 0, false, 97, true, false, 155, voice);
        double mean = 0.;
        for (int i = first; i < first + frames; ++i) mean += dc.getSample(0,i) / double(frames);
        expect(std::abs(mean) < .0002, "voiced asymmetry leaked DC to the bus");
        const auto bright = sine(1, first+frames, 11000., .44f);
        const auto antialiased = pass(bright,18,100,0,false,0,true,false,155,voice);
        auto naive = bright;
        const auto drive = Decibels::decibelsToGain(18.f);
        for (int i = 0; i < naive.getNumSamples(); ++i)
        {
            const auto x = double(naive.getSample(0,i))*drive;
            const auto y = voice == 1 ? std::atan(1.25*x)/1.25 : x/std::sqrt(1.+(x<0. ? .72 : 1.8)*x*x);
            naive.setSample(0,i,float(y));
        }
        const auto folded = level(antialiased,15000.);
        expect(level(antialiased,11000.) > -4. && level(naive,15000.)-folded > 27.,
               "the voiced saturation did not reduce aliasing while retaining the played tone ("
                   + String(level(naive,15000.)-folded,2) + " dB)");
        const auto dry = pass(source, 13, 0);
        expect(difference(dry,pass(source,13,0,-1.8f,true,97,true,true,155,voice)) == 0.f,
               "voicing changed the exact delayed dry endpoint");

        unit->prepareToPlay(rate, 128);
        set(*unit,"voicing",float(voice));
        settings(*unit,13,58,0,true,18);
        set(*unit,"bassProtect",1.f);
        MemoryBlock state;
        unit->getStateInformation(state);
        set(*unit,"voicing",0.f);
        unit->setStateInformation(state.getData(),int(state.getSize()));
        auto recalled = source;
        process(*unit,recalled,true);
        expect(get(*unit,"voicing") == float(voice) && difference(aligned,recalled) < 2.e-7f,
               "voicing did not restore after prepare");
        unit->reset();
        auto bypassed = source;
        process(*unit,bypassed,true,true);
        expect(difference(dry,bypassed) == 0.f,"host bypass changed latency or depended on the voicing");
    }

    MemoryBlock legacy;
    unit->getStateInformation(legacy);
    auto xml = AudioProcessor::getXmlFromBinary(legacy.getData(),int(legacy.getSize()));
    auto tree = ValueTree::fromXml(*xml);
    tree.removeChild(tree.getChildWithProperty("id","voicing"), nullptr);
    AudioProcessor::copyXmlToBinary(*tree.createXml(),legacy);
    unit->setStateInformation(legacy.getData(),int(legacy.getSize()));
    expect(get(*unit,"voicing") == 0.f,"an archived state inherited the last voiced curve");
    set(*unit,"voicing",1.f);
    unit->setCurrentProgram(4);
    expect(get(*unit,"voicing") == 0.f && unit->getNumPrograms() == 5,"factory selection left an extra voicing active");

    auto automation = [&](bool varied) {
        auto live = devices::makeAlloySaturator();
        live->prepareToPlay(rate,128);
        settings(*live,12,100,0,true);
        auto audio = sine(2,16000,64.,.67f);
        for (const auto& [pos, count, mode] : std::array<std::array<int,3>,6>{{
                 {0,4000,0},{4000,99,1},{4099,195,2},{4294,340,0},{4634,4200,2},{8834,7166,1}}})
        {
            set(*live,"voicing",float(mode));
            AudioBuffer<float> block(audio.getArrayOfWritePointers(),2,pos,count);
            process(*live,block,varied);
        }
        return audio;
    };
    const auto automated = automation(true);
    expect(difference(automated,automation(false)) < 2.e-7f,"voicing transition timing depended on callback size");
    for (int i = 3900; i < automated.getNumSamples(); ++i)
        for (int ch = 0; ch < 2; ++ch)
            expect(std::isfinite(automated.getSample(ch,i)) &&
                   std::abs(automated.getSample(ch,i)-automated.getSample(ch,i-1)) < .01f,
                   "automation introduced a hard voicing edge");
}

void checkPlacement()
{
    auto unit = devices::makeAlloySaturator();
    auto& control = parameter(*unit, "colorPlacement");
    expect(unit->getParameters()[9] == &control && control.getVersionHint() == 4 &&
           control.getNumSteps() == 3 && control.isAutomatable() && get(*unit, "colorPlacement") == 0.f &&
           control.getText(0.f, 30) == "Stereo" && control.getText(.5f, 30) == "Mid" &&
           control.getText(1.f, 30) == "Side", "color placement contract");
    const auto audio = sine(2, 16000, 64., .62f);
    for (const bool protect : {false, true})
    {
        const auto dry = pass(audio, 14, 0, -1.8f, true, 18, false, protect, 155, 2);
        const auto stereo = pass(audio, 14, 80, -1.8f, true, 18, false, protect, 155, 2);
        const auto mid = pass(audio, 14, 80, -1.8f, true, 18, true, protect, 155, 2, 1);
        const auto side = pass(audio, 14, 80, -1.8f, true, 18, true, protect, 155, 2, 2);
        expect(difference(stereo, dry) > .015f && difference(mid, dry) > .012f &&
               difference(side, dry) > .012f, "Mid or Side placement did not affect a stereo signal");
        for (int i = 0; i < stereo.getNumSamples(); ++i)
        {
            const double l = dry.getSample(0, i), r = dry.getSample(1, i);
            expect(std::abs((double(side.getSample(0, i)) + side.getSample(1, i)) - (l + r)) < 2.e-7 &&
                   std::abs((double(mid.getSample(0, i)) - mid.getSample(1, i)) - (l - r)) < 2.e-7,
                   "selecting a component changed the complementary dry projection");
            for (int ch = 0; ch < 2; ++ch)
                expect(std::abs(double(mid.getSample(ch, i)) + side.getSample(ch, i) -
                                dry.getSample(ch, i) - stereo.getSample(ch, i)) < 3.e-7,
                       "Mid and Side did not reconstruct the existing saturation change");
        }
    }
    const auto mono = sine(1, 6295, 521., .36f);
    expect(difference(pass(mono, 11, 64), pass(mono, 11, 64, 0, false, 0, true, false, 155, 0, 1)) == 0.f &&
           difference(pass(mono, 11, 0, 0, false, 0, false, false, 155, 0, 0, -3),
                      pass(mono, 11, 64, 0, false, 0, true, false, 155, 0, 2, -3)) == 0.f,
           "Mono Mid or Side changed the expected aligned signal");
    AudioBuffer<float> centered(2, mono.getNumSamples());
    for (int c = 0; c < 2; ++c)
        centered.copyFrom(c, 0, mono, 0, 0, mono.getNumSamples());
    expect(difference(pass(centered, 11, 0),
                      pass(centered, 11, 64, 0, false, 0, true, false, 155, 0, 2)) == 0.f,
           "Side placement added coloration to a centered signal");

    unit->prepareToPlay(rate, 128);
    settings(*unit, 14, 80, -1.8f, true, 18);
    set(*unit, "voicing", 2.f);
    set(*unit, "bassProtect", 1.f);
    set(*unit, "colorPlacement", 2.f);
    MemoryBlock saved;
    unit->getStateInformation(saved);
    set(*unit, "colorPlacement", 1.f);
    unit->setStateInformation(saved.getData(), int(saved.getSize()));
    auto recalled = audio;
    process(*unit, recalled, true);
    expect(difference(recalled, pass(audio, 14, 80, -1.8f, true, 18, true, true, 155, 2, 2)) == 0.f,
           "saved Side placement did not recall exactly");
    unit->reset();
    auto bypass = audio;
    process(*unit, bypass, true, true);
    expect(difference(bypass, pass(audio, 14, 0)) == 0.f, "Side placement affected host bypass");

    auto legacy = ValueTree::fromXml(*AudioProcessor::getXmlFromBinary(saved.getData(), int(saved.getSize())));
    legacy.removeChild(legacy.getChildWithProperty("id", "colorPlacement"), nullptr);
    AudioProcessor::copyXmlToBinary(*legacy.createXml(), saved);
    unit->setStateInformation(saved.getData(), int(saved.getSize()));
    expect(get(*unit, "colorPlacement") == 0.f, "archived state inherited a nonneutral placement");
    set(*unit, "colorPlacement", 2.f);
    unit->setCurrentProgram(4);
    expect(get(*unit, "colorPlacement") == 0.f && unit->getNumPrograms() == 5,
           "factory selection did not reset placement");

    const auto automation = [&](bool varied) {
        auto live = devices::makeAlloySaturator();
        live->prepareToPlay(rate, 128);
        settings(*live, 14, 80, -1.8f, true, 18);
        set(*live, "voicing", 2.f);
        const std::array<std::pair<int, int>, 6> changes{{{0, 0}, {4000, 1}, {4181, 2},
                                                        {4490, 0}, {6500, 2}, {9500, 0}}};
        auto output = audio;
        for (size_t k = 0; k < changes.size(); ++k)
        {
            const auto [start, mode] = changes[k];
            const auto end = k + 1 < changes.size() ? changes[k + 1].first : output.getNumSamples();
            set(*live, "colorPlacement", float(mode));
            AudioBuffer<float> block(output.getArrayOfWritePointers(), 2, start, end - start);
            process(*live, block, varied);
        }
        return output;
    };
    const auto automated = automation(true);
    const auto stereo = pass(audio, 14, 80, -1.8f, true, 18, true, false, 155, 2);
    expect(difference(automated, automation(false)) < 2.e-7f,
           "placement ramp depended on block partition");
    for (int ch = 0; ch < 2; ++ch)
        for (int i = 3900; i < automated.getNumSamples(); ++i)
        {
            const auto now = automated.getSample(ch, i);
            expect(std::isfinite(now) && std::abs(now - automated.getSample(ch, i - 1)) < .014f,
                   "placement automation introduced a hard edge");
            if (i >= 11000)
                expect(now == stereo.getSample(ch, i), "return to Stereo missed the legacy signal");
        }

    auto editor = std::unique_ptr<AudioProcessorEditor>(unit->createEditor());
    editor->setVisible(true);
    ComboBox* choice = nullptr;
    for (auto* child : editor->getChildren())
        if (child->getTitle() == "Saturation color placement")
            choice = dynamic_cast<ComboBox*>(child);
    expect(choice && choice->getBounds().getWidth() >= 84 && choice->getNumItems() == 3,
           "placement menu was missing or undersized");
    const auto* hit = editor->getComponentAt(choice->getBounds().getCentre());
    expect(hit && (hit == choice || choice->isParentOf(hit)), "placement menu was clipped");
    choice->setSelectedId(3, sendNotificationSync);
    expect(get(*unit, "colorPlacement") == 2.f, "placement menu was not bound to host automation");
}

void checkDriveFocus()
{
    auto unit = devices::makeAlloySaturator();
    auto& control = parameter(*unit, "driveFocus");
    expect(unit->getParameters().size() >= 11 && unit->getParameters()[10] == &control &&
           control.getVersionHint() == 5 && control.isAutomatable() && std::abs(get(*unit, "driveFocus")) < .001f,
           "Drive focus was not appended as a neutral automatable control");
    auto editor = std::unique_ptr<AudioProcessorEditor>(unit->createEditor());
    editor->setVisible(true);
    Slider* choice = nullptr;
    for (auto* child : editor->getChildren())
        if (child->getTitle() == "Drive focus")
            choice = dynamic_cast<Slider*>(child);
    expect(choice && choice->getBounds().getWidth() >= 100, "Drive focus was hidden or undersized");
    const auto* hit = editor->getComponentAt(choice->getBounds().getCentre());
    expect(hit && (hit == choice || choice->isParentOf(hit)), "Drive focus was covered");
    choice->setValue(8.2, sendNotificationSync);
    expect(std::abs(get(*unit, "driveFocus") - 8.2f) < .001f, "Drive focus did not edit the processor");
    editor.reset();

    for (const auto sampleRate : {48000., 96000.})
    {
        const auto first = int(sampleRate / 8), frames = int(sampleRate / 4);
        const auto tone = [&](double frequency, float amplitude) {
            return sine(2, first + frames, frequency * rate / sampleRate, amplitude);
        };
        const auto level = [&](const AudioBuffer<float>& b, double frequency) {
            return spectralLevel(b.getReadPointer(0), first, frames, frequency * rate / sampleRate);
        };
        const auto make = [&](float focus, float wet) {
            auto effect = devices::makeAlloySaturator();
            effect->prepareToPlay(sampleRate, 128);
            settings(*effect, 13.f, wet, 0.f, true);
            set(*effect, "driveFocus", focus);
            return effect;
        };
        const auto shape = [&](const AudioBuffer<float>& input, float focus) {
            auto effect = make(focus, 100.f);
            auto out = input;
            process(*effect, out, true);
            return out;
        };

        auto quiet = tone(244., .00022f);
        const auto upper = tone(3700., .00023f);
        for (int ch = 0; ch < quiet.getNumChannels(); ++ch)
            quiet.addFrom(ch, 0, upper, ch, 0, quiet.getNumSamples());
        const auto quietNeutral = shape(quiet, 0.f);
        for (const auto focus : {-12.f, 12.f})
        {
            const auto filtered = shape(quiet, focus);
            for (const auto hz : {244., 3700.})
                expect(std::abs(level(filtered, hz) - level(quietNeutral, hz)) < .025,
                       "the shelf pair changed the small-signal tone");
        }
        const auto bright = tone(3700., .135f);
        const auto neutral = shape(bright, 0.f);
        const auto weighted = shape(bright, 10.f);
        const auto soft = shape(bright, -10.f);
        expect(level(weighted, 11100.) - level(neutral, 11100.) > 5. &&
               level(neutral, 11100.) - level(soft, 11100.) > 2.,
               "Drive focus did not vary the upper harmonics in both directions ("
                   + String(level(weighted, 11100.), 3) + ", " + String(level(neutral, 11100.), 3)
                   + ", " + String(level(soft, 11100.), 3) + " dBFS)");
        const auto bass = tone(56., .23f);
        expect(std::abs(level(shape(bass, 10.f), 56.) - level(shape(bass, 0.f), 56.)) < .035,
               "the HF shelf moved the low fundamental");

        auto effect = make(10.f, 100.f);
        MemoryBlock saved;
        effect->getStateInformation(saved);
        auto legacy = ValueTree::fromXml(*AudioProcessor::getXmlFromBinary(saved.getData(), int(saved.getSize())));
        legacy.removeChild(legacy.getChildWithProperty("id", "driveFocus"), nullptr);
        MemoryBlock archived;
        AudioProcessor::copyXmlToBinary(*legacy.createXml(), archived);
        effect->setStateInformation(archived.getData(), int(archived.getSize()));
        auto old = bright;
        process(*effect, old, true);
        expect(std::abs(get(*effect, "driveFocus")) < .001f && difference(old, neutral) == 0.f,
               "archival state inherited the last active focus");
        effect->reset();
        effect->setStateInformation(saved.getData(), int(saved.getSize()));
        auto recalled = bright;
        process(*effect, recalled, false);
        expect(difference(weighted, recalled) == 0.f, "recalling active Drive focus changed samples");
        effect->reset();
        auto bypass = bright;
        process(*effect, bypass, true, true);
        auto dry = bright;
        process(*make(0.f, 0.f), dry, false);
        expect(difference(dry, bypass) == 0.f, "Drive focus affected host bypass");
        auto zeroMix = bright;
        process(*make(10.f, 0.f), zeroMix, true);
        expect(difference(dry, zeroMix) == 0.f, "Drive focus altered the aligned dry signal");
        effect->setCurrentProgram(1);
        expect(std::abs(get(*effect, "driveFocus")) < .001f, "factory preset did not restore neutral focus");

        const auto motion = [&](bool varied) {
            auto out = bright;
            auto live = make(0.f, 100.f);
            constexpr std::array<std::pair<int, float>, 5> changes{{
                {0, 0.f}, {2200, 10.f}, {3467, -9.f}, {7600, 8.f}, {9823, 0.f}
            }};
            for (size_t i = 0; i < changes.size(); ++i)
            {
                const auto [start, amount] = changes[i];
                const auto end = i + 1 < changes.size() ? changes[i + 1].first : bright.getNumSamples();
                set(*live, "driveFocus", amount);
                AudioBuffer<float> block(out.getArrayOfWritePointers(), 2, start, end - start);
                process(*live, block, varied);
            }
            return out;
        };
        const auto changed = motion(true);
        const auto partition = difference(changed, motion(false));
        const auto changedPeak = difference(changed, neutral);
        expect(partition == 0.f, "Drive focus automation depended on the partition (" + String(partition, 9) + " FS)");
        expect(changedPeak > .02f, "Drive focus automation failed to change the curve (" + String(changedPeak, 6) + " FS)");
        for (int ch = 0; ch < changed.getNumChannels(); ++ch)
            for (int i = 1; i < changed.getNumSamples(); ++i)
            {
                expect(std::isfinite(changed.getSample(ch, i)) &&
                       std::abs(changed.getSample(ch, i) - changed.getSample(ch, i - 1)) < .17f,
                       "focus automation caused a discontinuity");
                if (i >= 13400)
                    expect(std::abs(changed.getSample(ch, i) - neutral.getSample(ch, i)) < .0007f,
                           "the automation did not return to the neutral endpoint");
            }
    }
}

void envelopeSettings(AudioProcessor& effect, float depth, float attack = 54.f,
                      float release = 105.f, float sense = -20.f, float wet = 100.f)
{
    settings(effect, 6.f, wet, -1.4f, true);
    set(effect, "driveEnvelopeDepth", depth);
    set(effect, "driveEnvelopeAttack", attack);
    set(effect, "driveEnvelopeRelease", release);
    set(effect, "driveEnvelopeSense", sense);
}

AudioBuffer<float> envelopeInput()
{
    auto audio = sine(2, 31200, 60., .37f);
    for (int i = 0; i < audio.getNumSamples(); ++i)
    {
        const float weight = i < 1600 ? 0.f : i < 11200 ? 1.f :
                             i < 22400 ? .12f : i < 25600 ? .76f : 0.f;
        for (int c = 0; c < audio.getNumChannels(); ++c)
            audio.setSample(c, i, audio.getSample(c, i) * weight);
    }
    return audio;
}

void checkDriveEnvelope()
{
    auto unit = devices::makeAlloySaturator();
    const auto& controls = unit->getParameters();
    expect(controls.size() >= 15, "Drive envelope controls are incomplete");
    constexpr std::array<const char*, 4> ids{"driveEnvelopeDepth", "driveEnvelopeAttack",
                                             "driveEnvelopeRelease", "driveEnvelopeSense"};
    const auto near = [](float a, float b) { return std::abs(a - b) < .001f; };
    for (size_t i = 0; i < ids.size(); ++i)
    {
        const auto& p = parameter(*unit, ids[i]);
        expect(controls[int(11 + i)] == &p && p.isAutomatable() && p.getVersionHint() == 6,
               "Drive envelope changed its version or hosted order");
    }
    expect(near(get(*unit, ids[0]), 0.f) && near(get(*unit, ids[1]), 8.f) &&
           near(get(*unit, ids[2]), 105.f) && near(get(*unit, ids[3]), -22.f),
           "Drive envelope lost its factory defaults");
    const auto groove = envelopeInput();
    const auto bounce = [&](float depth, bool varied, float release = 105.f, float sensitivity = -20.f,
                            bool bypass = false, float wet = 100.f) {
        unit->prepareToPlay(rate, 128);
        envelopeSettings(*unit, depth, 54.f, release, sensitivity, wet);
        auto audio = groove;
        process(*unit, audio, varied, bypass);
        return audio;
    };
    const auto parked = bounce(0.f, false), blooming = bounce(10.f, true), softened = bounce(-10.f, true);
    const auto third = [&](const AudioBuffer<float>& wave, int first, int length) {
        return spectralLevel(wave.getReadPointer(0), first + unit->getLatencySamples(), length, 180.);
    };
    const auto beginning = third(blooming, 1600, 800) - third(parked, 1600, 800);
    const auto held = third(blooming, 7200, 3200) - third(parked, 7200, 3200);
    const auto down = third(parked, 7200, 3200) - third(softened, 7200, 3200);
    expect(held > 2.3 && held > beginning + .8 && down > 4.,
           "Drive response did not bloom or soften (first " + String(beginning, 3) + ", held " + String(held, 3) +
               ", negative " + String(down, 3) + " dB)");
    expect(difference(blooming, bounce(10.f, false)) < 2.e-7f &&
           difference(parked, bounce(0.f, true, 340.f, -42.f)) == 0.f,
           "The follower depended on block partitions or moved the exact Off path");
    const auto releaseDifference = difference(bounce(10.f, true, 25.f), bounce(10.f, true, 350.f));
    const auto sensitivityDifference = difference(bounce(10.f, true, 105.f, -8.f), bounce(10.f, true, 105.f, -44.f));
    expect(releaseDifference > .002f && sensitivityDifference > .008f,
           "Release or Sense did not reach the drive follower");
    const auto dry = bounce(0.f, true, 105.f, -20.f, false, 0.f);
    expect(difference(dry, bounce(12.f, true, 80.f, -28.f, true)) == 0.f &&
           difference(dry, bounce(-12.f, false, 90.f, -26.f, false, 0.f)) == 0.f,
           "The envelope changed the latency-aligned dry or bypass output");

    auto bass = sine(2, 31200, 45., .54f);
    unit->prepareToPlay(rate, 128);
    envelopeSettings(*unit, 0.f);
    set(*unit, "bassProtect", 1.f);
    set(*unit, "bassCutoff", 170.f);
    auto protectedNeutral = bass;
    process(*unit, protectedNeutral, true);
    unit->reset();
    set(*unit, "driveEnvelopeDepth", 12.f);
    auto protectedActive = bass;
    process(*unit, protectedActive, false);
    const auto at = [](const AudioBuffer<float>& x, double hz) {
        return spectralLevel(x.getReadPointer(0), 12000, 16000, hz);
    };
    expect(std::abs(at(protectedNeutral, 45.) - at(protectedActive, 45.)) < .09 &&
           at(protectedActive, 225.) - at(protectedNeutral, 225.) > 4.,
           "Bass protect lost the low fundamental or muted the moving upper harmonics");

    auto quiet = sine(2, 30000, 1200., .0003f);
    const auto trigger = sine(2, 30000, 60., .48f);
    quiet.copyFrom(1, 0, trigger, 1, 0, quiet.getNumSamples());
    unit->prepareToPlay(rate, 128);
    envelopeSettings(*unit, 9.f, 26.f);
    set(*unit, "drive", 5.f);
    set(*unit, "bassProtect", 0.f);
    auto linked = quiet;
    process(*unit, linked, true);
    unit->reset();
    set(*unit, "driveEnvelopeDepth", 0.f);
    auto linear = quiet;
    process(*unit, linear, false);
    expect(std::abs(at(linked, 1200.) - at(linear, 1200.)) < .04 &&
           difference(linked, linear) > .04f,
           "The linked drive lost small-signal compensation or failed to respond");

    auto bright = sine(2, 36000, 11000., .49f);
    unit->prepareToPlay(rate, 128);
    envelopeSettings(*unit, 10.f, 17.f, 165.f, -42.f);
    set(*unit, "drive", 16.f);
    set(*unit, "match", 0.f);
    auto shaped = bright;
    process(*unit, shaped, true);
    for (int i = 0; i < bright.getNumSamples(); ++i)
        bright.setSample(0, i, std::tanh(Decibels::decibelsToGain(24.f) * bright.getSample(0, i)));
    const auto folded = at(shaped, 15000.);
    expect(folded < -43. && at(bright, 15000.) - folded > 27.,
           "The moving drive generated alias foldback (" + String(folded, 2) + " dBFS)");

    auto movement = [&](bool varied) {
        unit->prepareToPlay(rate, 128);
        envelopeSettings(*unit, 0.f, 19.f);
        auto audio = groove;
        for (const auto segment : {std::array<int, 3>{0, 4500, 0}, {4500, 12400, 11}, {12400, 20600, -9},
                                   {20600, groove.getNumSamples(), 0}})
        {
            set(*unit, "driveEnvelopeDepth", float(segment[2]));
            AudioBuffer<float> view(audio.getArrayOfWritePointers(), 2, segment[0], segment[1] - segment[0]);
            process(*unit, view, varied);
        }
        return audio;
    };
    expect(difference(movement(true), movement(false)) < 2.e-7f,
           "Signed depth automation was sensitive to block partitioning");

    unit->prepareToPlay(rate, 128);
    envelopeSettings(*unit, 10.f);
    MemoryBlock saved;
    unit->getStateInformation(saved);
    auto tree = ValueTree::fromXml(*AudioProcessor::getXmlFromBinary(saved.getData(), int(saved.getSize())));
    for (const auto* id : ids)
        tree.removeChild(tree.getChildWithProperty("id", id), nullptr);
    MemoryBlock earlier;
    AudioProcessor::copyXmlToBinary(*tree.createXml(), earlier);
    unit->setStateInformation(earlier.getData(), int(earlier.getSize()));
    auto archived = groove;
    process(*unit, archived, true);
    expect(near(get(*unit, ids[0]), 0.f) && near(get(*unit, ids[1]), 8.f) &&
           difference(archived, parked) == 0.f, "An archived preset inherited active envelope parameters");
    unit->reset();
    unit->setStateInformation(saved.getData(), int(saved.getSize()));
    auto recalled = groove;
    process(*unit, recalled, true);
    expect(difference(recalled, blooming) == 0.f, "Active Drive envelope state changed on recall");

    std::unique_ptr<AudioProcessorEditor> editor(unit->createEditor());
    for (int i = 0; i < int(ids.size()); ++i)
    {
        Slider* found = nullptr;
        const auto title = parameter(*unit, ids[size_t(i)]).getName(128);
        for (auto* child : editor->getChildren())
            if (child->getTitle() == title) found = dynamic_cast<Slider*>(child);
        expect(found && found->isVisible() && editor->getLocalBounds().contains(found->getBounds()) &&
               editor->getControlParameterIndex(*found) == 11 + i, "Drive envelope control is unreachable");
    }
}

AudioBuffer<float> sourceGroove(double sampleRate, bool center, bool edges, bool bed)
{
    AudioBuffer<float> audio(2, roundToInt(.90 * sampleRate));
    const auto beat = 60. / 126.;
    for (int i = 0; i < audio.getNumSamples(); ++i)
    {
        const auto time = i / sampleRate;
        float mid = 0.f, side = 0.f;
        if (bed)
            side = float(.057 * std::sin(tau * 431. * time) + .029 * std::sin(tau * 1087. * time));
        for (int pulse : {0, 1})
        {
            const auto kick = time - .066 - pulse * beat;
            const auto rim = time - .289 - pulse * beat;
            if (center && kick >= 0. && kick < .067)
                mid += float(.67 * std::sin(tau * (54. * kick + .39 * (1. - std::exp(-105. * kick)))) *
                             std::exp(-42. * kick) * std::min(1., (.067 - kick) / .008));
            if (edges && rim >= 0. && rim < .093)
            {
                const auto field = pulse == 0 ? 1. : -1.;
                side += float(field * (.31 * std::sin(tau * 797. * rim) + .23 * std::sin(tau * 1399. * rim)) *
                              std::exp(-24. * rim) * std::min(1., (.093 - rim) / .007));
            }
        }
        audio.setSample(0, i, mid + side);
        audio.setSample(1, i, mid - side);
    }
    return audio;
}

void sourceSettings(AudioProcessor& effect, int source, bool mastering, float depth, int placement)
{
    envelopeSettings(effect, depth, 8.f, 149.f, -25.f);
    set(effect, "drive", 8.5f);
    set(effect, "driveEnvelopeSource", float(source));
    set(effect, "oversampling", mastering ? 1.f : 0.f);
    set(effect, "colorPlacement", float(placement));
    set(effect, "bassProtect", 1.f);
    set(effect, "bassCutoff", 116.f);
    set(effect, "voicing", 1.f);
    set(effect, "bias", -13.f);
}

AudioBuffer<float> driveSourcePrint(AudioProcessor& effect, const AudioBuffer<float>& input, double sampleRate,
                                    int block, bool bypass = false,
                                    const std::function<void(int)>& change = {})
{
    effect.releaseResources();
    effect.setRateAndBufferSizeDetails(sampleRate, 512);
    effect.prepareToPlay(sampleRate, 512);
    auto output = input;
    MidiBuffer midi;
    const std::array<int, 4> edges{roundToInt(.109 * sampleRate), roundToInt(.266 * sampleRate),
                                   roundToInt(.339 * sampleRate), roundToInt(.349 * sampleRate)};
    size_t next = 0;
    for (int at = 0; at < output.getNumSamples();)
    {
        if (change && next < edges.size() && at == edges[next]) change(int(next++));
        int size = std::min(block, output.getNumSamples() - at);
        if (change && next < edges.size()) size = std::min(size, edges[next] - at);
        AudioBuffer<float> part(output.getArrayOfWritePointers(), output.getNumChannels(), at, size);
        if (bypass) effect.processBlockBypassed(part, midi);
        else effect.processBlock(part, midi);
        at += size;
    }
    return output;
}

double sideSourceResidual(const AudioBuffer<float>& a, const AudioBuffer<float>& b,
                          double sampleRate, double from, double until)
{
    double sum = 0.;
    const int start = roundToInt(from * sampleRate) + 61, end = roundToInt(until * sampleRate) + 61;
    for (int i = start; i < end; ++i)
    {
        const auto sample = .5 * ((double(a.getSample(0, i)) - a.getSample(1, i)) -
                                  (double(b.getSample(0, i)) - b.getSample(1, i)));
        sum += sample * sample;
    }
    return std::sqrt(sum / (end - start));
}

void checkDriveEnvelopeSource()
{
    auto effect = devices::makeAlloySaturator();
    auto& control = parameter(*effect, "driveEnvelopeSource");
    expect(effect->getParameters()[16] == &control && control.getVersionHint() == 8 && control.isAutomatable() &&
           control.getDefaultValue() == 0.f && control.getNumSteps() == 3 &&
           control.getText(0.f, 25) == "Stereo peak" && control.getText(.5f, 25) == "Mid" &&
           control.getText(1.f, 25) == "Side", "Drive envelope source contract");
    for (const double sampleRate : {48000., 96000.})
        for (const bool mastering : {false, true})
        {
            const auto center = sourceGroove(sampleRate, true, false, false);
            const auto edge = sourceGroove(sampleRate, false, true, false);
            const auto groove = sourceGroove(sampleRate, true, true, true);
            const auto take = [&](const AudioBuffer<float>& source, int detector, float depth, int placement) {
                sourceSettings(*effect, detector, mastering, depth, placement);
                return driveSourcePrint(*effect, source, sampleRate, 193);
            };
            expect(difference(take(center, 2, 11.f, 0), take(center, 0, 0.f, 0)) == 0.f &&
                   difference(take(center, 1, 11.f, 0), take(center, 0, 11.f, 0)) == 0.f,
                   "Side reacted to the centered kick or Mid rejected it");
            expect(difference(take(edge, 1, 11.f, 0), take(edge, 0, 0.f, 0)) == 0.f &&
                   difference(take(edge, 2, 11.f, 0), take(edge, 0, 11.f, 0)) == 0.f,
                   "Mid reacted to the wide percussion or Side rejected it");
            const auto parked = take(groove, 0, 0.f, 2);
            const auto peak = take(groove, 0, 11.f, 2), side = take(groove, 2, 11.f, 2);
            const auto kickPeak = sideSourceResidual(peak, parked, sampleRate, .15, .20);
            const auto kickSide = sideSourceResidual(side, parked, sampleRate, .15, .20);
            const auto sideHit = sideSourceResidual(side, parked, sampleRate, .30, .36);
            expect(kickPeak > .002 && kickSide < kickPeak * .68 && sideHit > .020,
                   "Stereo groove lacked selective drive (kick peak " + String(kickPeak, 6) +
                   ", kick Side " + String(kickSide, 6) + ", Side hit " + String(sideHit, 6) + " FS)");
            double monoError = 0.;
            for (int i = 61; i < side.getNumSamples(); ++i)
                monoError = std::max(monoError, std::abs(.5 * ((double(side.getSample(0, i)) + side.getSample(1, i)) -
                    (double(groove.getSample(0, i - 61)) + groove.getSample(1, i - 61)))));
            expect(monoError < 6.e-8 && effect->getLatencySamples() == 61,
                   "Side coloration moved the mono fold or reported delay");

            const auto live = [&](int block, bool bypass) {
                sourceSettings(*effect, 0, mastering, 11.f, 2);
                return driveSourcePrint(*effect, groove, sampleRate, block, bypass, [&](int step) {
                    constexpr std::array<float, 4> targets{2.f, 1.f, 2.f, 0.f};
                    set(*effect, "driveEnvelopeSource", targets[size_t(step)]);
                });
            };
            const auto changed = live(73, false);
            const auto partitionDelta = difference(changed, live(251, false));
            const auto automationDelta = difference(changed, peak);
            expect(partitionDelta == 0.f && automationDelta > .005f,
                   "Live source changes were inaudible or callback-sensitive (automation " + String(automationDelta, 8) +
                   ", partition " + String(partitionDelta, 8) + " FS)");
            set(*effect, "mix", 0.f);
            const auto delayed = driveSourcePrint(*effect, groove, sampleRate, 139);
            expect(difference(live(109, true), delayed) == 0.f, "Source automation reached host bypass");
            const int first = roundToInt(.109 * sampleRate);
            const int settled = roundToInt(.132 * sampleRate);
            for (int ch = 0; ch < changed.getNumChannels(); ++ch)
            {
                for (int i = 0; i < first; ++i)
                    expect(changed.getSample(ch, i) == peak.getSample(ch, i), "A source move changed prior audio");
                for (int i = first; i < settled; ++i)
                    expect(std::isfinite(changed.getSample(ch, i)) &&
                           std::abs((changed.getSample(ch, i) - peak.getSample(ch, i)) -
                                    (changed.getSample(ch, i-1) - peak.getSample(ch, i-1))) < .022f,
                           "Source automation introduced an abrupt edge");
            }
        }

    auto layout = effect->getBusesLayout();
    layout.inputBuses.set(0, AudioChannelSet::mono());
    layout.outputBuses.set(0, AudioChannelSet::mono());
    expect(effect->setBusesLayout(layout), "Mono envelope source routing was refused");
    const auto mono = sine(1, 8192, 213., .38f);
    const auto takeMono = [&](int source, float depth) {
        sourceSettings(*effect, source, false, depth, 0);
        return driveSourcePrint(*effect, mono, rate, 193);
    };
    expect(difference(takeMono(1, 11.f), takeMono(0, 11.f)) == 0.f &&
           difference(takeMono(2, -11.f), takeMono(0, 0.f)) == 0.f,
           "Mono Mid or Side did not use its defined source");
    MemoryBlock active;
    sourceSettings(*effect, 2, false, 11.f, 2);
    effect->getStateInformation(active);
    const auto xml = AudioProcessor::getXmlFromBinary(active.getData(), int(active.getSize()));
    expect(xml != nullptr, "Could not save Drive envelope source");
    auto previous = ValueTree::fromXml(*xml);
    previous.removeChild(previous.getChildWithProperty("id", "driveEnvelopeSource"), nullptr);
    MemoryBlock legacy;
    AudioProcessor::copyXmlToBinary(*previous.createXml(), legacy);
    effect->setStateInformation(legacy.getData(), int(legacy.getSize()));
    expect(get(*effect, "driveEnvelopeSource") == 0.f && get(*effect, "driveEnvelopeDepth") == 11.f,
           "An older active preset inherited the new detector");
    effect->setStateInformation(active.getData(), int(active.getSize()));
    expect(get(*effect, "driveEnvelopeSource") == 2.f, "Active detector did not survive preset recall");
    effect->setCurrentProgram(1);
    expect(get(*effect, "driveEnvelopeSource") == 0.f, "A prior factory program inherited Side");
}

AudioBuffer<float> qualityPrint(const AudioBuffer<float>& input, bool mastering, int voice,
                               double sampleRate = rate)
{
    auto unit = devices::makeAlloySaturator();
    settings(*unit, 20.f, 100.f);
    set(*unit, "voicing", float(voice));
    set(*unit, "oversampling", mastering ? 1.f : 0.f);
    unit->prepareToPlay(sampleRate, 128);
    expect(unit->getLatencySamples() == 61, "Oversampling changed the compensated latency");
    AudioBuffer<float> audio(input);
    process(*unit, audio, true);
    return audio;
}

constexpr int qualitySettle = 12288, qualityMeasure = 12288;

double qualityFold(const AudioBuffer<float>& audio, int fundamental)
{
    double energy = 0.;
    for (int bin = 1000; bin < 24000; bin += 1000)
        if (bin % fundamental != 0)
            energy += std::pow(10., spectralLevel(audio.getReadPointer(0), qualitySettle, qualityMeasure, bin) / 10.);
    return 10. * std::log10(energy);
}

double referenceError(const AudioBuffer<float>& audio)
{
    // Direct band-limited Fourier analysis of the desired nonlinear output.
    // The two oscillators are evaluated analytically at 128 times project rate.
    constexpr int referenceOversampling = 128, period = 48 * referenceOversampling;
    double error = 0.;
    for (int bin = 1; bin <= 17; ++bin)
    {
        double inPhase = 0., quadrature = 0.;
        for (int i = 0; i < period; ++i)
        {
            const auto phase = tau * i / period;
            const auto expected = std::tanh(10. * (.45 * std::sin(7. * phase) + .27 * std::sin(11. * phase + .17)));
            inPhase += expected * std::cos(bin * phase);
            quadrature += expected * std::sin(bin * phase);
        }
        // The processor removes DC after either FIR chain. Account for the
        // one-pole blocker at each genuine intermodulation frequency.
        const auto pole = std::exp(-tau * 6. / rate);
        const auto twiceCosine = 2. * std::cos(tau * bin / 48.);
        const auto dcGain = pole * std::sqrt((2. - twiceCosine) / (1. + pole * pole - pole * twiceCosine));
        const auto target = dcGain * 2. * std::hypot(inPhase, quadrature) / period;
        const auto actual = std::pow(10., spectralLevel(audio.getReadPointer(0), qualitySettle,
                                                           qualityMeasure, 1000. * bin) / 20.);
        error += (actual - target) * (actual - target);
    }
    return std::sqrt(error);
}

void checkOversampling()
{
    auto unit = devices::makeAlloySaturator();
    auto& control = parameter(*unit, "oversampling");
    expect(control.getParameterIndex() == 15 && control.getVersionHint() == 7 &&
           control.isDiscrete() && !control.isAutomatable() && control.getDefaultValue() == 0.f,
           "Oversampling moved a prior host parameter or changed its default");
    for (auto voice : {0, 1, 2})
        for (auto fundamental : {7000, 11000})
        {
            const auto input = sine(2, qualitySettle + qualityMeasure, fundamental, .79f);
            const auto standard = qualityPrint(input, false, voice), mastering = qualityPrint(input, true, voice);
            const auto improvement = qualityFold(standard, fundamental) - qualityFold(mastering, fundamental);
            const auto level = [&](const auto& audio) {
                return spectralLevel(audio.getReadPointer(0), qualitySettle, qualityMeasure, fundamental);
            };
            expect(improvement > 25. && std::abs(level(standard) - level(mastering)) < .02,
                   "16x did not reduce folded harmonics at " + String(fundamental) + " Hz for voice " + String(voice) +
                       " (improvement " + String(improvement, 2) + " dB)");
        }

    AudioBuffer<float> twoTone(2, qualitySettle + qualityMeasure);
    for (int i = 0; i < twoTone.getNumSamples(); ++i)
    {
        const auto phase = tau * i / 48.;
        const auto sample = float(.45 * std::sin(7. * phase) + .27 * std::sin(11. * phase + .17));
        twoTone.setSample(0, i, sample);
        twoTone.setSample(1, i, sample * .77f);
    }
    const auto oldError = referenceError(qualityPrint(twoTone, false, 0));
    const auto newError = referenceError(qualityPrint(twoTone, true, 0));
    expect(newError < oldError * .5, "16x missed the two-tone reference by " + String(newError, 8) +
                                      " against 4x error " + String(oldError, 8));
    for (auto hz : {1000., 18000., 20000.})
    {
        const auto input = sine(1, qualitySettle + qualityMeasure, hz, .0008f);
        const auto a = qualityPrint(input, false, 0), b = qualityPrint(input, true, 0);
        const auto level = [hz](const auto& audio) {
            return spectralLevel(audio.getReadPointer(0), qualitySettle, qualityMeasure, hz);
        };
        expect(std::abs(level(a) - level(b)) < .02, "16x changed the wanted low-level passband at " + String(hz, 0));
    }

    const auto signal = sine(2, 16384, 977., .19f);
    const auto switches = [&](bool varied, bool bypass, float wet) {
        settings(*unit, 18.f, wet);
        set(*unit, "oversampling", 0.f);
        unit->prepareToPlay(rate, 128);
        AudioBuffer<float> audio(signal);
        for (const auto& segment : {std::array{0, 4096, 0}, std::array{4096, 6800, 1},
                                    std::array{6800, 7100, 0}, std::array{7100, 11000, 1},
                                    std::array{11000, signal.getNumSamples(), 0}})
        {
            set(*unit, "oversampling", float(segment[2]));
            AudioBuffer<float> view(audio.getArrayOfWritePointers(), 2, segment[0], segment[1] - segment[0]);
            process(*unit, view, varied, bypass);
            expect(unit->getLatencySamples() == 61, "A live 4x/16x switch moved latency");
        }
        return audio;
    };
    const auto moving = switches(false, false, 100.f), irregular = switches(true, false, 100.f);
    expect(difference(moving, irregular) < 4.e-7f && moving.getMagnitude(0, moving.getNumSamples()) < 1.2f,
           "Oversampling crossfade depends on host block partition or became unstable");
    for (auto bypass : {true, false})
    {
        const auto dry = switches(true, bypass, bypass ? 100.f : 0.f);
        for (int i = 0; i < signal.getNumSamples(); ++i)
            for (int ch = 0; ch < 2; ++ch)
                expect(dry.getSample(ch, i) == (i < 61 ? 0.f : signal.getSample(ch, i - 61)),
                       "A mode switch changed compensated bypass or 0% mix");
    }
    // Before the new FIR history is ready, output retains the existing path.
    settings(*unit, 18.f, 100.f);
    set(*unit, "oversampling", 0.f);
    unit->prepareToPlay(rate, 128);
    AudioBuffer<float> standard(signal);
    process(*unit, standard, true);
    for (int i = 0; i < 4096 + 2 * 61 - 1; ++i)
        for (int ch = 0; ch < 2; ++ch)
            expect(moving.getSample(ch, i) == standard.getSample(ch, i),
                   "Quality switch exposed an unprimed FIR");
    expect(difference(moving, standard) > .0001f,
           "Quality switch did not reach the alternate processing path");

    AudioBuffer<float> impulse(2, 512);
    impulse.clear();
    impulse.setSample(0, 160, .01f);
    for (auto sampleRate : {44100., 48000., 96000., 192000.})
    {
        const auto printed = qualityPrint(impulse, true, 0, sampleRate);
        int strongest = 0;
        for (int i = 1; i < printed.getNumSamples(); ++i)
            if (std::abs(printed.getSample(0, i)) > std::abs(printed.getSample(0, strongest)))
                strongest = i;
        expect(strongest == 221 && printed.getMagnitude(1, 0, printed.getNumSamples()) == 0.f,
               "16x FIR moved the wet impulse or leaked into the other channel");
    }

    set(*unit, "oversampling", 1.f);
    MemoryBlock active;
    unit->getStateInformation(active);
    auto xml = AudioProcessor::getXmlFromBinary(active.getData(), int(active.getSize()));
    expect(xml != nullptr, "Oversampling state could not be saved");
    auto old = ValueTree::fromXml(*xml);
    old.removeChild(old.getChildWithProperty("id", "oversampling"), nullptr);
    MemoryBlock legacy;
    AudioProcessor::copyXmlToBinary(*old.createXml(), legacy);
    unit->setStateInformation(legacy.getData(), int(legacy.getSize()));
    expect(get(*unit, "oversampling") == 0.f, "An earlier state inherited 16x processing");
    unit->setStateInformation(active.getData(), int(active.getSize()));
    expect(get(*unit, "oversampling") == 1.f, "16x was lost on state recall");
    unit->setCurrentProgram(1);
    expect(get(*unit, "oversampling") == 0.f, "An earlier factory program inherited 16x processing");
}
}

void checkAlloySaturator()
{
    checkDriveLowCut();
    checkColorHighCut();
    using namespace juce;
    checkBassProtection();
    checkFilterReopen();
    checkVoicings();
    checkPlacement();
    checkDriveFocus();
    checkDriveEnvelope();
    checkDriveEnvelopeSource();
    checkOversampling();
    auto unit = devices::makeAlloySaturator();
    expect(unit && unit->getName() == "Alloy Saturator" && unit->getNumPrograms() == 5, "factory device missing");
    expect(unit->getProgramName(0) == "Studio Polish" && unit->getProgramName(4) == "Parallel Heat", "factory bank");
    unit->setCurrentProgram(4);
    expect(std::abs(get(*unit,"drive") - 17.f) < .001f && get(*unit,"match") == 1.f, "preset values");
    set(*unit,"bias",-37.f);
    MemoryBlock data;
    unit->getStateInformation(data);
    const auto xml = AudioProcessor::getXmlFromBinary(data.getData(), int(data.getSize()));
    expect(xml && xml->hasTagName("AlloySaturator"), "preset XML root changed");
    auto restored = devices::makeAlloySaturator();
    restored->setStateInformation(data.getData(), int(data.getSize()));
    expect(restored->getCurrentProgram() == 4 && std::abs(get(*restored,"bias") + 37.f) < .001f,
           "saved custom controls or program identity did not recall");

    // Both the 0% path and host bypass must retain the plug-in's integer delay.
    unit->prepareToPlay(rate, 96);
    const auto latency = unit->getLatencySamples();
    expect(latency > 4 && latency < 300, "fixed oversampling latency was not reported");
    const auto signal = sine(2, 4129, 521., .31f);
    for (bool bypass : {false,true})
    {
        unit->reset();
        settings(*unit,20.f,bypass ? 100.f : 0.f,-8.f,false,55.f);
        AudioBuffer<float> out(signal);
        process(*unit,out,true,bypass);
        for (int ch = 0; ch < 2; ++ch)
            for (int i = 0; i < out.getNumSamples(); ++i)
                expect(out.getSample(ch,i) == (i < latency ? 0.f : signal.getSample(ch,i-latency)),
                       "dry path or host bypass was not sample-aligned");
    }
    AudioBuffer<float> tap(1, 1024);
    tap.clear();
    tap.setSample(0, 201, .1f);
    const auto wetTap = pass(tap, 0.f, 100.f);
    auto peak = 0;
    for (int i = 1; i < wetTap.getNumSamples(); ++i)
        if (std::abs(wetTap.getSample(0,i)) > std::abs(wetTap.getSample(0,peak))) peak = i;
    expect(peak == 201 + latency, "wet impulse center did not match the integer dry delay");

    const auto dry = pass(signal,12.f,0.f);
    const auto wet = pass(signal,12.f,100.f);
    const auto half = pass(signal,12.f,50.f);
    const auto irregular = pass(signal,12.f,100.f,0.f,false,0.f,true);
    for(int ch = 0; ch < 2; ++ch)
        for(int i = 0; i < signal.getNumSamples(); ++i)
        {
            expect(std::abs(half.getSample(ch,i) - .5f*(wet.getSample(ch,i)+dry.getSample(ch,i))) < 4.e-7f,
                   "parallel blend was not the aligned sum");
            expect(std::abs(wet.getSample(ch,i) - irregular.getSample(ch,i)) < 2.e-7f,
                   "block partition changed the wet path");
        }

    // Compare the same smooth nonlinearity without oversampling. The third
    // harmonic of 11 kHz folds to 15 kHz at 48 kHz before oversampling.
    constexpr int start = 4096, measured = 12288;
    const auto bright = sine(1, start + measured, 11000., .44f);
    const auto antialiased = pass(bright,18.f,100.f);
    AudioBuffer<float> naive(bright);
    const auto gain = Decibels::decibelsToGain(18.f);
    for (int i = 0; i < naive.getNumSamples(); ++i)
        naive.setSample(0, i, std::tanh(gain*naive.getSample(0,i)));
    const auto fundamental = spectralLevel(antialiased.getReadPointer(0),start,measured,11000.);
    const auto oldAlias = spectralLevel(naive.getReadPointer(0),start,measured,15000.);
    const auto newAlias = spectralLevel(antialiased.getReadPointer(0),start,measured,15000.);
    double totalFold1x = 0., totalFold4x = 0.;
    for (int bin = 1000; bin < 24000; bin += 2000)
    {
        if (bin == 11000) continue;
        totalFold1x += std::pow(10., spectralLevel(naive.getReadPointer(0),start,measured,bin)/10.);
        totalFold4x += std::pow(10., spectralLevel(antialiased.getReadPointer(0),start,measured,bin)/10.);
    }
    expect(fundamental > -2. && oldAlias - newAlias > 32. && newAlias < -45.,
           "FIR did not reduce folded harmonics while retaining the played tone (" +
               String(fundamental,2) + " dBFS fundamental, " + String(oldAlias - newAlias,2) + " dB improvement)");
    expect(10.*std::log10(totalFold1x/totalFold4x) > 40., "remaining foldback defeated the band-wide alias benefit");

    const auto mellow = pass(bright,18.f,100.f,-12.f);
    expect(fundamental - spectralLevel(mellow.getReadPointer(0),start,measured,11000.) > 5.,
           "high tone did not soften the wet signal");
    const auto lowLevel = sine(1, start + measured, 1000., .0008f);
    const auto matched = pass(lowLevel,18.f,100.f,0.f,true);
    expect(std::abs(spectralLevel(matched.getReadPointer(0),start,measured,1000.) -
                    spectralLevel(lowLevel.getReadPointer(0),start,measured,1000.)) < .15,
           "drive match did not return low-level gain");
    {
        unit->reset();
        settings(*unit,-12.f,100.f,0.f,true);
        auto motion = sine(2, 8192, 1000., .002f);
        AudioBuffer<float> first(motion.getArrayOfWritePointers(), 2, 0, 4096);
        process(*unit,first,true);
        set(*unit,"drive",24.f);
        AudioBuffer<float> change(motion.getArrayOfWritePointers(), 2, 4096, 4096);
        process(*unit,change,true);
        expect(change.getMagnitude(0,change.getNumSamples()) < .0022f,
               "drive match surged during automation");
    }
    const auto asymmetric = pass(sine(1, 32768, 375., .42f), 13.f, 100.f, 0.f, false, 100.f);
    double average = 0.;
    for (int i = 24576; i < 32768; ++i) average += asymmetric.getSample(0,i) / 8192.;
    expect(std::abs(average) < .001, "asymmetry leaked DC to the mix bus");
}
}
