#include "../Plugins/CrestTransient.h"
#include <juce_gui_basics/juce_gui_basics.h>
#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace studio
{
namespace
{
using namespace juce;
constexpr double sampleRate = 48000.;

void check(bool condition,const char* message)
{
    if (!condition) throw std::runtime_error(std::string("Crest Transient: ")+message);
}

RangedAudioParameter& parameter(AudioProcessor& effect,const char* id)
{
    for (auto* candidate : effect.getParameters())
        if (auto* value = dynamic_cast<RangedAudioParameter*>(candidate); value && value->getParameterID() == id)
            return *value;
    throw std::runtime_error(std::string("Missing Crest Transient parameter ")+id);
}

void set(AudioProcessor& effect,const char* id,float value)
{
    auto& target = parameter(effect,id);
    target.setValueNotifyingHost(target.convertTo0to1(value));
}

float read(AudioProcessor& effect,const char* id)
{
    auto& value = parameter(effect,id);
    return value.convertFrom0to1(value.getValue());
}

void configure(AudioProcessor& effect,float attack,float body,float mix = 100.f,float trim = 0.f,double rate = sampleRate)
{
    set(effect,"attack",attack);
    set(effect,"body",body);
    set(effect,"mix",mix);
    set(effect,"trim",trim);
    effect.prepareToPlay(rate,128);
}

AudioBuffer<float> hit(float amplitude,double rate = sampleRate)
{
    AudioBuffer<float> audio(3,roundToInt(.40*rate));
    for (int n = 0; n < audio.getNumSamples(); ++n)
    {
        const auto time = n/rate;
        const auto envelope = time < .100 ? 0.f
            : amplitude*float(std::exp(-std::max(0.,time-.160)/.032));
        audio.setSample(0,n,.27f*envelope);
        audio.setSample(1,n,-envelope);
        audio.setSample(2,n,.19f);
    }
    return audio;
}

void render(AudioProcessor& effect,AudioBuffer<float>& audio,bool irregular = true,bool bypassed = false)
{
    constexpr int chunks[]{1,57,255,129,512,13,77};
    MidiBuffer midi;
    for (int n = 0, block = 0; n < audio.getNumSamples();)
    {
        const auto size = std::min(audio.getNumSamples()-n,irregular ? chunks[block++%7] : 128);
        AudioBuffer<float> part(audio.getArrayOfWritePointers(),audio.getNumChannels(),n,size);
        if (bypassed) effect.processBlockBypassed(part,midi);
        else effect.processBlock(part,midi);
        n += size;
    }
}

float gain(const AudioBuffer<float>& dry,const AudioBuffer<float>& wet,double seconds,double rate = sampleRate)
{
    const auto index = roundToInt(seconds*rate);
    return Decibels::gainToDecibels(wet.getSample(1,index)/dry.getSample(1,index));
}

AudioBuffer<float> constant(int samples,float level)
{
    AudioBuffer<float> audio(2,samples);
    audio.clear();
    for (int n = 0; n < samples; ++n)
    {
        audio.setSample(0,n,level);
        audio.setSample(1,n,-level);
    }
    return audio;
}

float error(const AudioBuffer<float>& a,const AudioBuffer<float>& b,int start = 0,int end = -1)
{
    if (end < 0)
        end = a.getNumSamples();
    float peak = 0.f;
    for (int c = 0; c < a.getNumChannels(); ++c)
        for (int i = start; i < end; ++i)
            peak = std::max(peak,std::abs(a.getSample(c,i) - b.getSample(c,i)));
    return peak;
}

AudioBuffer<float> bassAndTicks(double rate = sampleRate)
{
    AudioBuffer<float> signal(2,roundToInt(rate * .7));
    const auto tau = MathConstants<double>::twoPi;
    for (int i = 0; i < signal.getNumSamples(); ++i)
    {
        const auto time = i / rate;
        const auto bass = .66f * float(std::sin(tau * 43. * time)) * float(std::min(1.,time / .046));
        const double at = time - .233;
        const auto tick = at < 0. ? 0.f : .19f * float(std::sin(tau * 2300. * at) * std::exp(-at / .013));
        signal.setSample(0,i,.71f * bass + .27f * tick);
        signal.setSample(1,i,-bass + tick);
    }
    return signal;
}

void detectorFocus()
{
    auto unit = devices::makeCrestTransient();
    auto& hp = parameter(*unit,"detectorHP");
    check(hp.getParameterIndex() == 4 && hp.getDefaultValue() == 0.f &&
          hp.getText(0.f,32) == "Off" && hp.getText(1.f,32).getIntValue() == 500,
          "detector high-pass identity/range");
    unit->setCurrentProgram(0);
    MemoryBlock legacy;
    unit->getStateInformation(legacy);
    auto xml = AudioProcessor::getXmlFromBinary(legacy.getData(),int(legacy.getSize()));
    auto version = ValueTree::fromXml(*xml);
    version.removeChild(version.getChildWithProperty("id","detectorHP"),nullptr);
    AudioProcessor::copyXmlToBinary(*version.createXml(),legacy);
    set(*unit,"detectorHP",330.f);
    unit->setStateInformation(legacy.getData(),int(legacy.getSize()));
    check(read(*unit,"detectorHP") == 0.f,"legacy preset retained edited high-pass");

    const auto source = bassAndTicks();
    const auto at = roundToInt(.233 * sampleRate);
    const auto end = roundToInt(.243 * sampleRate);
    auto straight = source, focused = source, dry = source;
    configure(*unit,11.f,0.f);
    render(*unit,straight);
    set(*unit,"detectorHP",340.f);
    configure(*unit,11.f,0.f);
    render(*unit,focused);
    configure(*unit,11.f,0.f,0.f);
    render(*unit,dry);
    check(error(source,dry) == 0.f,"a filtered detector changed the dry signal");
    check(error(straight,focused,at,end) > .06f,"high-pass did not refocus the detector on upper percussion");
    for (int i = 0; i < focused.getNumSamples(); ++i)
        check(std::abs(focused.getSample(0,i) * source.getSample(1,i) -
                       focused.getSample(1,i) * source.getSample(0,i)) < 3.e-7f,
              "a filtered key no longer applies the same full-band gain to both channels");

    // Use one real signal on both channels with the right being stronger. Mono must match that channel.
    auto bus = unit->getBusesLayout();
    bus.inputBuses.set(0,AudioChannelSet::mono());
    bus.outputBuses.set(0,AudioChannelSet::mono());
    auto monoUnit = devices::makeCrestTransient();
    check(monoUnit->setBusesLayout(bus),"filtered mono routing refused");
    constexpr auto highPassHz = 165.f;
    for (double rate : {48000., 96000.})
    {
        auto pair = bassAndTicks(rate);
        AudioBuffer<float> mono(1,pair.getNumSamples());
        mono.copyFrom(0,0,pair,1,0,pair.getNumSamples());
        for (int i = 0; i < pair.getNumSamples(); ++i)
            pair.setSample(0,i,pair.getSample(1,i)*-.25f);
        set(*unit,"detectorHP",highPassHz);
        set(*monoUnit,"detectorHP",highPassHz);
        configure(*unit,8.f,-4.f,100.f,0.f,rate);
        configure(*monoUnit,8.f,-4.f,100.f,0.f,rate);
        render(*unit,pair);
        render(*monoUnit,mono,false);
        for (int i = 0; i < mono.getNumSamples(); ++i)
            check(mono.getSample(0,i) == pair.getSample(1,i),"filtered mono gain differs from linked stereo");
    }

    auto automate = [&](bool irregular) {
        auto audio = source;
        set(*unit,"detectorHP",0.f);
        configure(*unit,11.f,0.f);
        constexpr int change[]{0, 7997, 20289, 24901};
        constexpr float values[]{0.f, 210.f, 500.f, 0.f};
        for (size_t pass = 0; pass < std::size(change); ++pass)
        {
            const auto stop = pass + 1 < std::size(change) ? change[pass + 1] : audio.getNumSamples();
            AudioBuffer<float> slice(audio.getArrayOfWritePointers(),2,change[pass],stop-change[pass]);
            set(*unit,"detectorHP",values[pass]);
            render(*unit,slice,irregular);
        }
        return audio;
    };
    auto moved = automate(true);
    check(error(moved,automate(false)) == 0.f,"high-pass automation depends on block partitioning");
    check(error(moved,straight,7997,7998) < .0001f && error(moved,straight,at,end) > .01f,
          "high-pass automation jumped at the gesture or failed to move");
    set(*unit,"detectorHP",180.f);
    unit->getStateInformation(legacy);
    auto next = devices::makeCrestTransient();
    next->setStateInformation(legacy.getData(),int(legacy.getSize()));
    check(read(*next,"detectorHP") == 180.f,"edited high-pass did not recall");
    next->setCurrentProgram(3);
    check(read(*next,"detectorHP") == 0.f,"factory program did not restore Off");
}

AudioBuffer<float> stereoStress(double rate)
{
    AudioBuffer<float> source(2,roundToInt(.7*rate));
    const auto tau = MathConstants<double>::twoPi;
    for (int i = 0; i < source.getNumSamples(); ++i)
    {
        const auto time = i/rate;
        const auto panned = [time,tau](double onset,double frequency) {
            const auto at = time-onset;
            return at < 0. ? 0. : std::cos(tau*frequency*at)*std::exp(-at/.019);
        };
        source.setSample(0,i,float(.12*std::cos(tau*317.*time)*std::min(1.,time/.035) + .35*panned(.432,1983.)));
        source.setSample(1,i,float(.03*std::cos(tau*773.*time)*std::min(1.,time/.044) + .54*panned(.230,2129.)));
    }
    return source;
}

void stereoLinking()
{
    auto unit = devices::makeCrestTransient();
    auto& link = parameter(*unit,"stereoLink");
    check(unit->getParameters().size() == 8 && link.getParameterIndex() == 5 &&
          link.getDefaultValue() == 1.f && link.getText(.275f,32) == "27.5 %",
          "stereo link range/default/parameter index");
    MemoryBlock old;
    unit->getStateInformation(old);
    auto value = ValueTree::fromXml(*AudioProcessor::getXmlFromBinary(old.getData(),int(old.getSize())));
    value.removeChild(value.getChildWithProperty("id","stereoLink"),nullptr);
    AudioProcessor::copyXmlToBinary(*value.createXml(),old);
    set(*unit,"stereoLink",17.5f);
    unit->setStateInformation(old.getData(),int(old.getSize()));
    check(read(*unit,"stereoLink") == 100.f,"archive without link retained edited channel gain");
    set(*unit,"stereoLink",32.5f);
    MemoryBlock edited;
    unit->getStateInformation(edited);
    auto recalled = devices::makeCrestTransient();
    recalled->setStateInformation(edited.getData(),int(edited.getSize()));
    check(read(*recalled,"stereoLink") == 32.5f,"edited link did not recall");
    recalled->setCurrentProgram(3);
    check(read(*recalled,"stereoLink") == 100.f,"factory program did not restore linked processing");

    std::unique_ptr<AudioProcessorEditor> editor(recalled->createEditor());
    Slider* control = nullptr;
    Slider* detector = nullptr;
    for (auto* child : editor->getChildren())
        if (auto* slider = dynamic_cast<Slider*>(child))
        {
            if (slider->getTitle() == "Stereo link") control = slider;
            if (slider->getTitle() == "Detector high-pass") detector = slider;
        }
    check(control && detector && control->isVisible() && editor->getLocalBounds().contains(control->getBounds()) &&
          !control->getBounds().intersects(detector->getBounds()),"stereo link is not usable at the compact size");
    control->setValue(27.5,sendNotificationSync);
    check(read(*recalled,"stereoLink") == 27.5f && control->getTextFromValue(27.5) == "27.5 %",
          "compact stereo link is unbound or unreadable");
    editor.reset();

    for (double rate : {48000.,96000.})
    {
        const auto frame = [rate](double time) { return roundToInt(time*rate); };
        const auto source = stereoStress(rate);
        set(*unit,"detectorHP",165.f);
        auto print = [&](float percent,float mixAmount = 100.f,bool bypassed = false) {
            auto audio = source;
            set(*unit,"stereoLink",percent);
            configure(*unit,11.f,-7.f,mixAmount,0.f,rate);
            render(*unit,audio,true,bypassed);
            return audio;
        };
        const auto shared = print(100.f), local = print(0.f), partial = print(50.f);
        check(error(source,print(0.f,0.f)) == 0.f && error(source,print(0.f,100.f,true)) == 0.f,
              "independent detectors changed dry or bypassed audio");
        check(error(shared,local,frame(.231),frame(.24)) > .045f,
              "independent shaping did not preserve the other channel at the panned attack");
        for (int i = 0; i < source.getNumSamples(); ++i)
            for (int channel = 0; channel < 2; ++channel)
            {
                const float a = shared.getSample(channel,i), b = local.getSample(channel,i);
                const auto expected = std::copysign(std::sqrt(a*b),a);
                check(std::abs(partial.getSample(channel,i)-expected) < 8.e-7f,
                      "the intermediate link is not blended in dB");
            }
        auto mono = devices::makeCrestTransient();
        auto bus = mono->getBusesLayout();
        bus.inputBuses.set(0,AudioChannelSet::mono());
        bus.outputBuses.set(0,AudioChannelSet::mono());
        check(mono->setBusesLayout(bus),"independent mono routing refused");
        set(*mono,"detectorHP",165.f);
        for (int channel = 0; channel < 2; ++channel)
            for (float setting : {0.f,50.f,100.f})
            {
                AudioBuffer<float> isolated(1,source.getNumSamples());
                isolated.copyFrom(0,0,source,channel,0,source.getNumSamples());
                set(*mono,"stereoLink",setting);
                configure(*mono,11.f,-7.f,100.f,0.f,rate);
                render(*mono,isolated,false);
                for (int i = 0; i < isolated.getNumSamples(); ++i)
                    check(isolated.getSample(0,i) == local.getSample(channel,i),
                          "an independent channel does not match its isolated mono render");
            }

        const auto automate = [&](bool irregular) {
            auto audio = source;
            set(*unit,"stereoLink",100.f);
            configure(*unit,11.f,-7.f,100.f,0.f,rate);
            const std::array<int,5> boundaries{0,frame(.2303),frame(.361),frame(.513),source.getNumSamples()};
            const std::array<float,4> positions{100.f,25.f,0.f,100.f};
            for (size_t part = 0; part < positions.size(); ++part)
            {
                set(*unit,"stereoLink",positions[part]);
                AudioBuffer<float> view(audio.getArrayOfWritePointers(),2,boundaries[part],
                                        boundaries[part+1]-boundaries[part]);
                render(*unit,view,irregular);
            }
            return audio;
        };
        const auto moved = automate(true);
        check(error(moved,automate(false)) == 0.f &&
              error(moved,shared,frame(.2303),frame(.2303)+1) < .0015f &&
              error(moved,shared,frame(.233),frame(.25)) > .02f &&
              error(moved,shared,frame(.54)) == 0.f,
              "link automation jumped, depends on host block partition, or disturbed linked recall");
    }
}

AudioBuffer<float> drumFloor(double rate)
{
    AudioBuffer<float> signal(2,roundToInt(.84 * rate));
    constexpr auto tau = MathConstants<double>::twoPi;
    for (int i = 0; i < signal.getNumSamples(); ++i)
    {
        const auto t = i / rate;
        const auto bass = .29 * std::sin(tau * 55. * t) * std::min(1., t / .04);
        const auto hit = [](double age) {
            if (age < 0. || age >= .15) return 0.;
            constexpr auto tau = MathConstants<double>::twoPi;
            return (.26 * std::sin(tau * 2400. * age) + .08 * std::sin(tau * 3115. * age)) *
                   std::exp(-35. * age);
        };
        const auto edgeL = hit(t - .231) + .42 * hit(t - .613);
        const auto edgeR = .36 * hit(t - .231) - .8 * hit(t - .613);
        signal.setSample(0,i,float(bass + edgeL));
        signal.setSample(1,i,float(bass + edgeR));
    }
    return signal;
}

double bandLine(const AudioBuffer<float>& a, double rate, int start, int end, double frequency,
                const AudioBuffer<float>* subtract = nullptr)
{
    double real = 0., imaginary = 0.;
    const auto radians = MathConstants<double>::twoPi * frequency / rate;
    for (int i = start; i < end; ++i)
    {
        auto value = .5 * (a.getSample(0,i) + a.getSample(1,i));
        if (subtract) value -= .5 * (subtract->getSample(0,i) + subtract->getSample(1,i));
        value *= .5 - .5 * std::cos(MathConstants<double>::twoPi * double(i - start) / (end - start));
        real += value * std::cos(radians*i);
        imaginary += value * std::sin(radians*i);
    }
    return 4. * std::hypot(real,imaginary) / (end - start);
}

double floorResidual(const AudioBuffer<float>& processed,const AudioBuffer<float>& dry,double rate)
{
    double power = 0.;
    for (double f : {43.,55.,67.,79.})
    {
        const auto level = bandLine(processed,rate,roundToInt(.17*rate),roundToInt(.79*rate),f,&dry);
        power += level*level;
    }
    return std::sqrt(power);
}

void checkShapeLowCut()
{
    auto unit = devices::makeCrestTransient();
    auto& cutoff = parameter(*unit,"shapeLowCut");
    check(cutoff.getParameterIndex() == 6 && cutoff.getVersionHint() == 4 &&
          cutoff.isAutomatable() && cutoff.getDefaultValue() == 0.f &&
          cutoff.getText(0.f,32) == "Off" && cutoff.convertFrom0to1(1.f) == 500.f,
          "shape low-cut host mapping changed");
    for (double rate : {44100.,48000.,96000.,192000.})
    {
        const auto input = drumFloor(rate);
        const auto apply = [&](float cut,float wet = 100.f,bool bypass = false) {
            set(*unit,"detectorHP",160.f);
            set(*unit,"shapeLowCut",cut);
            configure(*unit,8.f,-5.f,wet,0.f,rate);
            auto audio = input;
            render(*unit,audio,true,bypass);
            return audio;
        };
        const auto whole = apply(0.f), retained = apply(185.f);
        const auto rawFloor = floorResidual(whole,input,rate), protectedFloor = floorResidual(retained,input,rate);
        const auto onset = [rate](const AudioBuffer<float>& audio) {
            return bandLine(audio,rate,roundToInt(.233 * rate),roundToInt(.247 * rate),2400.);
        };
        const auto snap = onset(retained)/onset(input), previous = onset(whole)/onset(input);
        check(rawFloor>.002 && protectedFloor < .056 * rawFloor && snap>1.40 &&
              std::abs(20.*std::log10(snap/previous))<.85 && unit->getLatencySamples()==0 &&
              std::isfinite(unit->getTailLengthSeconds()) && unit->getTailLengthSeconds()>.025,
              "Shape low cut did not keep the 55 Hz floor with the percussion attack intact");
        check(error(input,apply(185.f,0.f))==0.f && error(input,apply(185.f,100.f,true))==0.f,
              "Shape low cut changed the dry blend or host bypass");
    }

    const auto fixture = drumFloor(sampleRate);
    const auto move = [&](bool irregular) {
        set(*unit,"shapeLowCut",0.f);
        set(*unit,"stereoLink",47.f);
        configure(*unit,12.f,-11.f,85.f,0.f);
        auto audio=fixture;
        const std::array<int,5> positions{0,11052,14911,24250,fixture.getNumSamples()};
        const std::array<float,4> cuts{0.f,185.f,385.f,0.f};
        for (size_t i=0;i<cuts.size();++i)
        {
            set(*unit,"shapeLowCut",cuts[i]);
            AudioBuffer<float> segment(audio.getArrayOfWritePointers(),2,positions[i],positions[i+1]-positions[i]);
            render(*unit,segment,irregular);
        }
        return audio;
    };
    const auto moved=move(true);
    check(error(moved,move(false))==0.f && moved.getMagnitude(0,moved.getNumSamples())<1.6f,
          "Cut automation became unstable or sample partition changed its action");
    for (int i=0;i<moved.getNumSamples();++i)
        check(std::isfinite(moved.getSample(0,i)) && std::isfinite(moved.getSample(1,i)),
              "Cut automation produced non-finite PCM");

    set(*unit,"shapeLowCut",185.f);
    MemoryBlock active;
    unit->getStateInformation(active);
    auto saved=AudioProcessor::getXmlFromBinary(active.getData(),int(active.getSize()));
    check(saved!=nullptr,"Could not store shape low cut");
    auto older=ValueTree::fromXml(*saved);
    older.removeChild(older.getChildWithProperty("id","shapeLowCut"),nullptr);
    MemoryBlock legacy;
    AudioProcessor::copyXmlToBinary(*older.createXml(),legacy);
    unit->setStateInformation(legacy.getData(),int(legacy.getSize()));
    check(read(*unit,"shapeLowCut")==0.f && unit->getTailLengthSeconds()==0.,
          "An older state inherited audible filtering");
    unit->setStateInformation(active.getData(),int(active.getSize()));
    check(read(*unit,"shapeLowCut")==185.f,"Shape low cut failed state recall");
    unit->setCurrentProgram(0);
    check(read(*unit,"shapeLowCut")==0.f,"An earlier factory Program inherited the new cutoff");
}

void checkTiming()
{
    auto unit = devices::makeCrestTransient();
    auto& time = parameter(*unit,"timing");
    check(time.getParameterIndex() == 7 && time.getVersionHint() == 5 && time.isAutomatable() &&
          time.convertFrom0to1(time.getDefaultValue()) == 100.f &&
          time.getText(0.f,16) == "25 %" && time.getText(1.f,16) == "250 %",
          "timing host range or identity changed");
    std::unique_ptr<AudioProcessorEditor> editor(unit->createEditor());
    auto* slide = [&]() -> Slider* {
        for (auto* child : editor->getChildren())
            if (auto* slider = dynamic_cast<Slider*>(child); slider && slider->getTitle() == "Timing") return slider;
        return nullptr;
    }();
    check(slide && slide->isVisible() && editor->getControlParameterIndex(*slide) == 7,
          "The Timing control is missing or not learnable");
    editor.reset();

    MemoryBlock programmed;
    set(*unit,"timing",175.f);
    unit->getStateInformation(programmed);
    auto older = ValueTree::fromXml(*AudioProcessor::getXmlFromBinary(programmed.getData(),int(programmed.getSize())));
    older.removeChild(older.getChildWithProperty("id","timing"),nullptr);
    MemoryBlock legacy;
    AudioProcessor::copyXmlToBinary(*older.createXml(),legacy);
    unit->setStateInformation(legacy.getData(),int(legacy.getSize()));
    check(read(*unit,"timing") == 100.f,"An older state inherited the previous Timing setting");
    unit->setStateInformation(programmed.getData(),int(programmed.getSize()));
    check(read(*unit,"timing") == 175.f,"The edited Timing value did not recall");
    unit->setCurrentProgram(3);
    check(read(*unit,"timing") == 100.f,"A factory Program did not restore the original timing");

    for (const double rate : {48000., 96000.})
    {
        const auto input = hit(.5f,rate);
        const auto print = [&](float percent, float wet = 100.f, bool bypass = false) {
            auto audio = input;
            set(*unit,"timing",percent);
            configure(*unit,9.f,-6.f,wet,0.f,rate);
            render(*unit,audio,true,bypass);
            return audio;
        };
        const auto shortShape = print(25.f), original = print(100.f), longShape = print(250.f);
        check(gain(input,shortShape,.113,rate) + 1.5f < gain(input,original,.113,rate) &&
              gain(input,original,.127,rate) + 1.5f < gain(input,longShape,.127,rate),
              "Timing did not change how long the attack emphasis lasts");
        check(error(input,print(250.f,0.f)) == 0.f && error(input,print(25.f,100.f,true)) == 0.f &&
              unit->getLatencySamples() == 0,"Timing altered the dry path, host bypass or latency");

        const auto automate = [&](bool irregular) {
            auto audio = drumFloor(rate);
            set(*unit,"timing",100.f);
            configure(*unit,10.f,-7.f,100.f,0.f,rate);
            const int boundaries[]{0, roundToInt(.236*rate), roundToInt(.412*rate), roundToInt(.661*rate), audio.getNumSamples()};
            constexpr float values[]{100.f,30.f,235.f,100.f};
            for (size_t pass = 0; pass < std::size(values); ++pass)
            {
                set(*unit,"timing",values[pass]);
                AudioBuffer<float> block(audio.getArrayOfWritePointers(),2,boundaries[pass],boundaries[pass+1]-boundaries[pass]);
                render(*unit,block,irregular);
            }
            return audio;
        };
        const auto automated = automate(true);
        check(error(automated,automate(false)) == 0.f && automated.getMagnitude(0,automated.getNumSamples()) < 2.f,
              "Timing automation depended on processing blocks or ran away");
    }
}
}

void checkCrestTransient()
{
    using namespace juce;
    checkShapeLowCut();
    checkTiming();
    auto unit = devices::makeCrestTransient();
    check(unit->getName() == "Crest Transient" && unit->getNumPrograms() == 5,"factory identity");
    unit->setCurrentProgram(2);
    check(unit->getProgramName(2) == "Drum Room" && std::abs(read(*unit,"body")-5.5f) < 1.e-5f
          && read(*unit,"mix") == 75.f,"preset values did not load");
    set(*unit,"attack",-3.7f);
    set(*unit,"trim",1.2f);
    MemoryBlock state;
    unit->getStateInformation(state);
    const auto xml = AudioProcessor::getXmlFromBinary(state.getData(),int(state.getSize()));
    check(xml && xml->hasTagName("CrestTransient"),"state has the wrong XML root");
    auto restored = devices::makeCrestTransient();
    restored->setStateInformation(state.getData(),int(state.getSize()));
    check(restored->getCurrentProgram() == 2 && std::abs(read(*restored,"attack")+3.7f) < 1.e-5f
          && std::abs(read(*restored,"trim")-1.2f) < 1.e-5f,"edited preset values did not recall");

    const auto source = hit(.5f);
    configure(*unit,9.f,-9.f);
    check(unit->getLatencySamples() == 0,"processor reports audio latency");
    AudioBuffer<float> shaped(source);
    render(*unit,shaped);
    check(gain(source,shaped,.103) > 8.f && std::abs(gain(source,shaped,.160)) < .03f
          && gain(source,shaped,.240) < -5.f,"attack and decay phases did not separate");
    check(shaped.getSample(1,4799) == 0.f && shaped.getSample(1,4800) != 0.f,"first sample was delayed");
    for (int i = 0; i < shaped.getNumSamples(); ++i)
    {
        check(shaped.getSample(2,i) == source.getSample(2,i),"processing touched an unrelated buffer channel");
        check(std::abs(shaped.getSample(0,i)+.27f*shaped.getSample(1,i)) < 3.e-7f,
              "a transient on the right did not apply the same gain to both channels");
    }

    AudioBuffer<float> softened(source), decay(source), regular(source), parallel(source), neutral(source);
    configure(*unit,-9.f,0.f);
    render(*unit,softened);
    check(gain(source,softened,.103) < -8.f && std::abs(gain(source,softened,.240)) < .02f,
          "negative attack changed the decay or failed to soften the hit");
    configure(*unit,0.f,9.f);
    render(*unit,decay);
    check(std::abs(gain(source,decay,.103)) < .001f && gain(source,decay,.240) > 5.f,
          "positive body changed the attack or failed to lift the decay");
    configure(*unit,9.f,-9.f);
    render(*unit,regular,false);
    configure(*unit,9.f,-9.f,50.f);
    render(*unit,parallel);
    configure(*unit,9.f,-9.f,0.f);
    render(*unit,neutral);
    for (int i = 0; i < source.getNumSamples(); ++i)
    {
        const auto dry = source.getSample(1,i), wet = shaped.getSample(1,i);
        check(regular.getSample(1,i) == wet,"shape depends on host block boundaries");
        check(std::abs(parallel.getSample(1,i)-(dry+wet)*.5f) < 2.e-7f,"parallel mix is not a linear blend");
        check(neutral.getSample(1,i) == dry,"dry mix did not null");
    }

    for (const auto rate : {44100.,96000.})
    {
        configure(*unit,9.f,-9.f,100.f,0.f,rate);
        const auto quiet = hit(.08f,rate);
        AudioBuffer<float> quietShaped(quiet);
        render(*unit,quietShaped);
        check(std::abs(gain(quiet,quietShaped,.103,rate)-gain(source,shaped,.103)) < .3f
              && std::abs(gain(quiet,quietShaped,.240,rate)-gain(source,shaped,.240)) < .45f,
              "detector shape changed substantially with input level or sample rate");
    }

    configure(*unit,12.f,-12.f);
    AudioBuffer<float> sub(2,48000);
    for (int n = 0; n < sub.getNumSamples(); ++n)
    {
        const auto x = .56f*float(std::sin(MathConstants<double>::twoPi*41.*n/sampleRate));
        sub.setSample(0,n,x);
        sub.setSample(1,n,-x*.68f);
    }
    const AudioBuffer<float> steady(sub);
    render(*unit,sub);
    for (int n = 24000; n < sub.getNumSamples(); ++n)
        check(std::abs(steady.getSample(0,n)-sub.getSample(0,n)) < .005f,"gain modulated a steady sub tone");

    configure(*unit,7.f,-4.f,100.f,-1.f);
    auto first = constant(240,.32f);
    render(*unit,first);
    auto bypass = constant(960,.32f);
    render(*unit,bypass,true,true);
    check(std::abs(first.getSample(0,239)-bypass.getSample(0,0)) < .008f && bypass.getSample(0,959) == .32f,
          "host bypass jumped or did not reach unity");
    auto resumed = constant(1200,.32f);
    render(*unit,resumed);
    check(std::abs(resumed.getSample(0,0)-.32f) < .008f,"reenabling the effect jumped");

    configure(*unit,7.f,-4.f);
    auto beforeReset = constant(240,.32f);
    render(*unit,beforeReset);
    unit->reset();
    auto afterReset = constant(128,.32f);
    render(*unit,afterReset);
    check(std::abs(beforeReset.getSample(0,239)-afterReset.getSample(0,0)) < .008f,"host reset jumped on a sample");

    configure(*unit,0.f,0.f);
    auto before = constant(1000,.32f);
    render(*unit,before);
    set(*unit,"trim",-6.f);
    auto changed = constant(1400,.32f);
    render(*unit,changed);
    check(std::abs(changed.getSample(0,0)-.32f) < .002f
          && std::abs(changed.getSample(0,1399)-.32f*Decibels::decibelsToGain(-6.f)) < 1.e-6f,
          "output automation jumped or failed to reach the new trim");

    auto buses = unit->getBusesLayout();
    buses.inputBuses.set(0,AudioChannelSet::mono());
    buses.outputBuses.set(0,AudioChannelSet::mono());
    check(unit->setBusesLayout(buses),"matched mono routing refused");
    configure(*unit,9.f,-9.f);
    AudioBuffer<float> mono(1,source.getNumSamples());
    mono.copyFrom(0,0,source,1,0,mono.getNumSamples());
    render(*unit,mono);
    for (int i = 0; i < mono.getNumSamples(); ++i)
        check(mono.getSample(0,i) == shaped.getSample(1,i),"mono gain differs from the linked detector");
    auto silence = AudioBuffer<float>(1,22000);
    silence.clear();
    render(*unit,silence);
    check(silence.getMagnitude(0,silence.getNumSamples()) == 0.f,"processor generated audio on silence");
    detectorFocus();
    stereoLinking();
}
}
