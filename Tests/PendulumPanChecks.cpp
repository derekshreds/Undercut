#include "../Plugins/PendulumPan.h"
#include <algorithm>
#include <cmath>
#include <limits>
#include <stdexcept>

namespace studio
{
namespace
{
using namespace juce;
constexpr double sampleRate = 48000.;
constexpr float level = .26f;

void check(bool ok,const char* reason)
{
    if (!ok) throw std::runtime_error(std::string("Pendulum Pan: ")+reason);
}
RangedAudioParameter& parameter(AudioProcessor& unit,const char* id)
{
    for (auto* item : unit.getParameters())
        if (auto* control = dynamic_cast<RangedAudioParameter*>(item); control && control->getParameterID() == id)
            return *control;
    throw std::runtime_error(std::string("Missing Pendulum Pan parameter ")+id);
}
void set(AudioProcessor& unit,const char* id,float amount)
{
    auto& target = parameter(unit,id);
    target.setValueNotifyingHost(target.convertTo0to1(amount));
}
float read(AudioProcessor& unit,const char* id)
{
    auto& control = parameter(unit,id);
    return control.convertFrom0to1(control.getValue());
}
void config(AudioProcessor& unit,float division = 0.f,bool lock = false)
{
    set(unit,"syncDivision",division);
    set(unit,"phaseLock",lock ? 1.f : 0.f);
    set(unit,"shape",0.f);
    set(unit,"depth",100.f);
    set(unit,"center",0.f);
    set(unit,"rate",2.f);
    set(unit,"phaseOffset",0.f);
    set(unit,"trim",0.f);
    set(unit,"anchor",0.f);
    set(unit,"anchorHz",160.f);
    set(unit,"swing",50.f);
    set(unit,"keepSourceWidth",0.f);
}

struct Host final : AudioPlayHead
{
    Optional<PositionInfo> getPosition() const override
    {
        const auto elapsed = frame/sampleRate;
        const auto exponent = elapsed*slope/60.;
        const auto tempo = bpm*std::exp(exponent);
        const auto advance = slope == 0. ? elapsed*bpm/60. : bpm*std::expm1(exponent)/slope;
        const auto ppq = offset+advance+(frame >= seek ? 7.413 : 0.)-(frame >= loop ? 5.693 : 0.);
        const auto length = 4.*meter.numerator/meter.denominator;
        PositionInfo info;
        info.setBpm(tempo);
        info.setTimeSignature(meter);
        info.setTimeInSamples(frame);
        if (hasGrid)
        {
            info.setPpqPosition(ppq);
            info.setPpqPositionOfLastBarStart(anchor+length*std::floor((ppq-anchor)/length));
        }
        info.setIsPlaying(playing);
        return info;
    }
    double bpm = 120., slope = 0., offset = 0., anchor = 0.;
    int frame = 0, seek = std::numeric_limits<int>::max(), loop = seek;
    TimeSignature meter{4,4};
    bool playing = true, hasGrid = true;
};

AudioBuffer<float> programme(int channels,int frames)
{
    AudioBuffer<float> audio(channels,frames);
    audio.clear();
    for (int i = 0; i < frames; ++i)
    {
        audio.setSample(0,i,level);
        if (channels > 1) audio.setSample(1,i,level);
        if (channels > 2) audio.setSample(2,i,.19f);
    }
    return audio;
}

void render(AudioProcessor& unit,AudioBuffer<float>& audio,bool irregular,Host* host = nullptr,
            int sourceFrame=0,bool bypass=false)
{
    constexpr int blocks[]{1,31,127,302,9,197};
    unit.setPlayHead(host);
    MidiBuffer midi;
    for (int i = 0, part = 0; i < audio.getNumSamples();)
    {
        const auto n = std::min(audio.getNumSamples()-i,irregular ? blocks[part++%6] : 128);
        if (host) host->frame = sourceFrame+i;
        AudioBuffer<float> view(audio.getArrayOfWritePointers(),audio.getNumChannels(),i,n);
        if (bypass) unit.processBlockBypassed(view,midi);
        else unit.processBlock(view,midi);
        i += n;
    }
}
float pan(const AudioBuffer<float>& audio,int at)
{
    return (audio.getSample(1,at)-audio.getSample(0,at))/(2.f*level);
}
float error(const AudioBuffer<float>& a,const AudioBuffer<float>& b,int start=0)
{
    float peak = 0;
    for (int i = start; i < a.getNumSamples(); ++i)
        for (int ch = 0; ch < a.getNumChannels(); ++ch)
            peak = std::max(peak,std::abs(a.getSample(ch,i)-b.getSample(ch,i)));
    return peak;
}

double transferAt(const AudioBuffer<float>& before,const AudioBuffer<float>& after,int channel,double frequency)
{
    double sine = 0., cosine = 0.;
    for (int n = 24000; n < 72000; ++n)
    {
        const auto delta = after.getSample(channel,n)-before.getSample(channel,n);
        const auto phase = MathConstants<double>::twoPi * frequency * n / sampleRate;
        sine += delta*std::sin(phase);
        cosine += delta*std::cos(phase);
    }
    return 2.*std::hypot(sine,cosine)/48000.;
}

void checkLowAnchor()
{
    auto unit = devices::makePendulumPan();
    check(unit->getParameters().size()>=11 &&
          unit->getParameters()[8]==&parameter(*unit,"anchor") && unit->getParameters()[9]==&parameter(*unit,"anchorHz") &&
          parameter(*unit,"anchor").getVersionHint()==2 && parameter(*unit,"anchorHz").getVersionHint()==2 &&
          read(*unit,"anchor")==0.f && std::abs(read(*unit,"anchorHz")-160.f)<.001f,
          "Low Anchor moved a previous parameter or has incorrect defaults");
    config(*unit);
    set(*unit,"center",65.f);
    set(*unit,"depth",0.f);

    AudioBuffer<float> input(2,73000);
    for (int i=0; i<input.getNumSamples(); ++i)
    {
        const auto phase = MathConstants<double>::twoPi * i / sampleRate;
        input.setSample(0,i,float(.32*std::sin(55.*phase)+.19*std::sin(1300.*phase)));
        input.setSample(1,i,float(.26*std::cos(67.*phase)+.17*std::sin(1700.*phase)));
    }
    auto full = input, stillFull = input, anchored = input;
    unit->prepareToPlay(sampleRate,128);
    render(*unit,full,false);
    set(*unit,"anchorHz",490.f);
    unit->prepareToPlay(sampleRate,128);
    render(*unit,stillFull,true);
    check(error(full,stillFull)==0.f,"Disabled Anchor cutoff changed legacy audio");

    MemoryBlock old;
    unit->getStateInformation(old);
    auto tree=ValueTree::fromXml(*AudioProcessor::getXmlFromBinary(old.getData(),int(old.getSize())));
    for (const auto* id : {"anchor","anchorHz"}) tree.removeChild(tree.getChildWithProperty("id",id),nullptr);
    AudioProcessor::copyXmlToBinary(*tree.createXml(),old);

    set(*unit,"anchor",1.f);
    set(*unit,"anchorHz",170.f);
    unit->prepareToPlay(sampleRate,128);
    render(*unit,anchored,true);
    const auto low = transferAt(input,anchored,1,55.)/transferAt(input,full,1,55.);
    const auto high = transferAt(input,anchored,1,1300.)/transferAt(input,full,1,1300.);
    check(low<.015 && high>.995 && high<1.005,"Anchoring failed to keep low signal on its original side");
    float fold = 0.f;
    for (int i=0; i<input.getNumSamples(); ++i)
        fold=std::max(fold,std::abs((anchored.getSample(0,i)+anchored.getSample(1,i))-
                                   (input.getSample(0,i)+input.getSample(1,i))));
    check(fold<1.e-7f,"Low Anchor changed the mono fold");

    MemoryBlock current;
    unit->getStateInformation(current);
    auto restored = devices::makePendulumPan();
    restored->prepareToPlay(sampleRate,128);
    restored->setStateInformation(current.getData(),int(current.getSize()));
    auto recalled = input;
    render(*restored,recalled,false);
    check(read(*restored,"anchor")==1.f && std::abs(read(*restored,"anchorHz")-170.f)<.001f &&
          error(anchored,recalled)==0.f,"Active Anchor did not recall after prepare");
    restored->setStateInformation(old.getData(),int(old.getSize()));
    check(read(*restored,"anchor")==0.f && std::abs(read(*restored,"anchorHz")-160.f)<.001f,
          "An older preset inherited a previously active Low Anchor");

    unit->prepareToPlay(sampleRate,128);
    auto a = programme(2,9000);
    render(*unit,a,false);
    set(*unit,"anchorHz",40.f);
    auto b = programme(2,9000);
    render(*unit,b,true);
    check(std::abs(b.getSample(0,0)-a.getSample(0,8999))<.001f,"A cutoff change jumped at the block edge");
    set(*unit,"anchor",0.f);
    auto c = programme(2,9000);
    render(*unit,c,true);
    check(std::abs(c.getSample(0,0)-b.getSample(0,8999))<.001f &&
          std::abs(pan(c,8999)-.65f)<1.e-6f,"Toggling Anchor jumped or did not recover legacy motion");
    set(*unit,"anchor",1.f);
    auto d = programme(2,9000);
    render(*unit,d,true);
    for (const auto* clip : {&b,&c,&d})
        for (int i=1; i<clip->getNumSamples(); ++i)
            check(std::abs(clip->getSample(0,i)-clip->getSample(0,i-1))<.004f,
                  "Automating Anchor introduced a hard sample step");
    check(std::abs(d.getSample(0,8999)-level)<.0001f,"Active Low Anchor did not hold the low band in place");
}

void checkLowAnchorReopen()
{
    constexpr auto off = 7056;
    AudioBuffer<float> input(2,20160);
    for (int i = 0; i < input.getNumSamples(); ++i)
    {
        const auto phase = MathConstants<double>::twoPi * i / sampleRate;
        const auto bass = .42 * std::sin(55. * phase);
        input.setSample(0,i,float(bass + .08 * std::sin(810. * phase - .46)));
        input.setSample(1,i,float(bass + .08 * std::sin(810. * phase + .46)));
    }

    const auto bounce = [&](int blockSize,int offFrames)
    {
        auto unit = devices::makePendulumPan();
        config(*unit);
        set(*unit,"center",44.f);
        set(*unit,"depth",65.f);
        set(*unit,"keepSourceWidth",72.f);
        set(*unit,"anchor",1.f);
        set(*unit,"anchorHz",72.f);
        unit->prepareToPlay(sampleRate,blockSize);
        auto audio = input;
        MidiBuffer midi;
        const auto process = [&](int start,int end)
        {
            for (auto i = start; i < end;)
            {
                const auto frames = std::min(blockSize,end-i);
                AudioBuffer<float> view(audio.getArrayOfWritePointers(),2,i,frames);
                unit->processBlock(view,midi);
                i += frames;
            }
        };
        process(0,off);
        set(*unit,"anchor",0.f);
        const auto on = off+offFrames;
        process(off,on);
        set(*unit,"anchorHz",440.f);
        set(*unit,"anchor",1.f);
        process(on,audio.getNumSamples());
        return audio;
    };

    check(error(bounce(67,1728),bounce(4096,1728)) == 0.f,
          "Reopening Low Anchor after its fade changed with callback size");
    check(error(bounce(67,528),bounce(4096,528)) == 0.f,
          "Reopening Low Anchor during its fade changed with callback size");
}

void checkSwing()
{
    auto unit = devices::makePendulumPan();
    auto& control = parameter(*unit,"swing");
    check(unit->getParameters()[10] == &control && control.getVersionHint() == 3 &&
          read(*unit,"swing") == 50.f && control.convertFrom0to1(1.f) == 75.f,
          "Swing was not appended with neutral default");
    config(*unit,8.f,true);
    Host clock;
    auto straight = programme(2,51000), swung = straight, irregular = straight, reversed = straight;
    unit->prepareToPlay(sampleRate,128);
    render(*unit,straight,false,&clock);
    MemoryBlock original;
    unit->getStateInformation(original);
    auto old = ValueTree::fromXml(*AudioProcessor::getXmlFromBinary(original.getData(),int(original.getSize())));
    old.removeChild(old.getChildWithProperty("id","swing"),nullptr);
    AudioProcessor::copyXmlToBinary(*old.createXml(),original);

    set(*unit,"swing",65.f);
    unit->prepareToPlay(sampleRate,128);
    render(*unit,swung,false,&clock);
    check(pan(swung,7800) > .99f && pan(swung,19800) < -.99f && pan(swung,13800) > .32f &&
          pan(straight,13800) < -.43f && pan(swung,26400) > .40f,
          "Swing did not redistribute the paired halves and return on the original clock");
    float periodic = 0.f, fold = 0.f;
    for (int n = 2400; n < 24000; ++n)
    {
        periodic = std::max(periodic,std::abs(pan(swung,n)-pan(swung,n+24000)));
        fold = std::max(fold,std::abs(swung.getSample(0,n)+swung.getSample(1,n)-2.f*level));
    }
    check(periodic < 2.e-6f && fold < 1.e-7f,"Swing changed the period or mono fold");

    MemoryBlock saved;
    unit->getStateInformation(saved);
    auto reopened = devices::makePendulumPan();
    reopened->prepareToPlay(sampleRate,197);
    reopened->setStateInformation(saved.getData(),int(saved.getSize()));
    render(*reopened,irregular,true,&clock);
    check(read(*reopened,"swing") == 65.f && error(swung,irregular) < 2.e-6f,
          "Swing failed state recall or changed with host block sizes");
    set(*unit,"phaseOffset",180.f);
    unit->prepareToPlay(sampleRate,128);
    render(*unit,reversed,true,&clock);
    for (int n = 2400; n < 24000; ++n)
        check(std::abs(pan(swung,n)+pan(reversed,n)) < 2.e-6f,
              "180-degree Phase failed to swap the two sides of a swung cycle");
    reopened->setStateInformation(original.getData(),int(original.getSize()));
    reopened->prepareToPlay(sampleRate,128);
    auto recalledLegacy = programme(2,straight.getNumSamples());
    render(*reopened,recalledLegacy,false,&clock);
    check(read(*reopened,"swing") == 50.f && error(straight,recalledLegacy) == 0.f,
          "An older preset retained swing or changed its original audio");
    set(*reopened,"swing",72.f);
    reopened->setCurrentProgram(3);
    check(read(*reopened,"swing") == 50.f && reopened->getProgramName(3) == "Slow orbit",
          "Factory Program changed identity or failed to restore neutral Swing");

    // Ramp while it is panning, then require the original phase after the control settles at 50%.
    config(*unit,8.f,true);
    unit->prepareToPlay(sampleRate,128);
    auto a = programme(2,8800), b = programme(2,7300), c = programme(2,7300);
    render(*unit,a,true,&clock);
    set(*unit,"swing",75.f);
    render(*unit,b,true,&clock,8800);
    set(*unit,"swing",50.f);
    render(*unit,c,true,&clock,16100);
    check(std::abs(a.getSample(0,8799)-b.getSample(0,0)) < .001f &&
          std::abs(b.getSample(0,7299)-c.getSample(0,0)) < .001f,"Swing automation snapped at the boundary");
    for (const auto* clip : {&b,&c})
        for (int n = 1; n < clip->getNumSamples(); ++n)
            check(std::abs(clip->getSample(0,n)-clip->getSample(0,n-1)) < .001f,"Swing automation made a hard step");
    for (int n = 5000; n < c.getNumSamples(); ++n)
        check(std::abs(pan(c,n)-pan(straight,16100+n)) < 2.e-6f,"Swing automation moved the grid at unity");
}

void checkSourceWidth()
{
    auto effect = devices::makePendulumPan();
    auto& keep = parameter(*effect,"keepSourceWidth");
    check(effect->getParameters().size() == 12 && effect->getParameters()[11] == &keep &&
          keep.isAutomatable() && keep.getVersionHint() == 4 && read(*effect,"keepSourceWidth") == 0.f,
          "Keep source width displaced a control or changed the default");
    config(*effect);
    set(*effect,"center",65.f);
    set(*effect,"depth",0.f);
    set(*effect,"anchor",1.f);
    set(*effect,"anchorHz",170.f);

    AudioBuffer<float> input(2,73000);
    for (int i = 0; i < input.getNumSamples(); ++i)
    {
        const auto phase = MathConstants<double>::twoPi * i / sampleRate;
        const auto mid = .22*std::sin(55.*phase) + .15*std::sin(1300.*phase);
        const auto side = .20*std::sin(1700.*phase);
        input.setSample(0,i,float(mid+side));
        input.setSample(1,i,float(mid-side));
    }
    auto normal = input, retained = input, regular = input;
    effect->prepareToPlay(sampleRate,128);
    render(*effect,normal,false);
    MemoryBlock old;
    effect->getStateInformation(old);
    auto tree = ValueTree::fromXml(*AudioProcessor::getXmlFromBinary(old.getData(),int(old.getSize())));
    tree.removeChild(tree.getChildWithProperty("id","keepSourceWidth"),nullptr);
    AudioProcessor::copyXmlToBinary(*tree.createXml(),old);

    set(*effect,"keepSourceWidth",100.f);
    effect->prepareToPlay(sampleRate,128);
    render(*effect,retained,true);
    effect->prepareToPlay(sampleRate,128);
    render(*effect,regular,false);
    check(error(retained,regular) == 0.f,"Keep source width depended on block size");
    const auto normalSide = transferAt(input,normal,1,1700.);
    const auto movedMid = transferAt(input,retained,1,1300.);
    const auto low = transferAt(input,retained,1,55.);
    check(normalSide > .12 && transferAt(input,retained,1,1700.) < .00001 &&
          std::abs(movedMid - transferAt(input,normal,1,1300.)) < .00001 && movedMid > .095 &&
          low < .002,"Source stereo or anchored low end moved, or the upper Mid stopped moving");
    for (int i = 0; i < input.getNumSamples(); ++i)
        check(std::abs(retained.getSample(0,i)+retained.getSample(1,i) -
                       (input.getSample(0,i)+input.getSample(1,i))) < 1.e-7f,"Keep source width changed the mono fold");

    MemoryBlock current;
    effect->getStateInformation(current);
    auto restored = devices::makePendulumPan();
    restored->setStateInformation(current.getData(),int(current.getSize()));
    restored->prepareToPlay(sampleRate,128);
    auto recalled = input;
    render(*restored,recalled,false);
    check(read(*restored,"keepSourceWidth") == 100.f && error(recalled,retained) == 0.f,
          "Active Keep source width did not recall");
    restored->setStateInformation(old.getData(),int(old.getSize()));
    restored->prepareToPlay(sampleRate,128);
    recalled = input;
    render(*restored,recalled,false);
    check(read(*restored,"keepSourceWidth") == 0.f && error(recalled,normal) == 0.f,
          "An older preset inherited active source width");
    set(*restored,"keepSourceWidth",100.f);
    restored->setCurrentProgram(1);
    check(read(*restored,"keepSourceWidth") == 0.f,"A factory Program inherited custom source width");

    // A pure Side signal makes the protection ramp observable without a changing source.
    set(*effect,"anchor",0.f);
    set(*effect,"keepSourceWidth",0.f);
    auto makeSide = [] {
        auto result = programme(2,2800);
        result.applyGain(1,0,result.getNumSamples(),-1.f);
        return result;
    };
    auto before = makeSide(), during = before, after = before;
    effect->prepareToPlay(sampleRate,128);
    render(*effect,before,false);
    set(*effect,"keepSourceWidth",100.f);
    render(*effect,during,true);
    set(*effect,"keepSourceWidth",0.f);
    render(*effect,after,true);
    check(std::abs(before.getSample(0,2799)-during.getSample(0,0)) < .001f &&
          std::abs(during.getSample(0,2799)-after.getSample(0,0)) < .001f &&
          during.getSample(0,2799) == level &&
          before.getSample(0,2799) == after.getSample(0,2799),"Automated source width snapped or failed to settle");
}
}

void checkPendulumPan()
{
    using namespace juce;
    checkLowAnchor();
    checkLowAnchorReopen();
    checkSwing();
    checkSourceWidth();
    auto unit = devices::makePendulumPan();
    check(unit && unit->getName() == "Pendulum Pan" && unit->getNumPrograms() == 5,"factory identity");
    unit->setCurrentProgram(2);
    check(unit->getProgramName(2) == "Offbeat steps" && read(*unit,"phaseLock") == 1.f &&
          read(*unit,"syncDivision") == 6.f && read(*unit,"shape") == 2.f,"preset has incorrect clock or waveform");
    set(*unit,"center",-23.f);
    MemoryBlock saved;
    unit->getStateInformation(saved);
    auto xml = AudioProcessor::getXmlFromBinary(saved.getData(),int(saved.getSize()));
    check(xml && xml->hasTagName("PendulumPan"),"preset XML root");
    auto restored = devices::makePendulumPan();
    restored->prepareToPlay(sampleRate,151);
    restored->setStateInformation(saved.getData(),int(saved.getSize()));
    check(restored->getCurrentProgram() == 2 && std::abs(read(*restored,"center")+23.f)<.001f,
          "preset and custom Center failed to recall");
    unit->prepareToPlay(sampleRate,128);
    check(unit->getLatencySamples()==0 && unit->getTailLengthSeconds()==0.,"pan introduced latency or audio tail");
    Host tempo;
    tempo.offset=.32;
    auto retained = programme(2,26000), reopened = retained;
    render(*unit,retained,false,&tempo);
    render(*restored,reopened,true,&tempo);
    check(error(retained,reopened) < 2.e-6f,"prepare-order or block partition changed the recalled audio");

    config(*unit);
    unit->prepareToPlay(sampleRate,128);
    auto sine = programme(2,25000);
    render(*unit,sine,true);
    check(std::abs(pan(sine,0)) < .001f && pan(sine,6000) > .99f && pan(sine,18000) < -.99f,
          "free sine did not move both sides on the chosen period");
    for (float form : {1.f,2.f})
    {
        set(*unit,"shape",form);
        unit->prepareToPlay(sampleRate,128);
        auto motion = programme(2,9000);
        render(*unit,motion,false);
        const auto value = pan(motion,3000);
        check(form == 1.f ? value < .56f : value > .97f,"triangle or soft square is too close to sine");
    }
    set(*unit,"shape",0.f);
    set(*unit,"phaseOffset",180.f);
    unit->prepareToPlay(sampleRate,128);
    auto reverse = programme(2,25000);
    render(*unit,reverse,true);
    check(pan(reverse,6000)<-.99f && pan(reverse,18000)>.99f,"180-degree rotation did not reverse the swing");
    set(*unit,"depth",0.f);
    set(*unit,"center",35.f);
    unit->prepareToPlay(sampleRate,128);
    auto centered = programme(2,10000);
    render(*unit,centered,false);
    check(std::abs(pan(centered,5420)-.35f)<1.e-6f,"Center was not applied with zero movement");

    config(*unit,8.f,true);
    unit->prepareToPlay(sampleRate,128);
    tempo.offset=.25;
    auto synced = programme(2,67000);
    render(*unit,synced,true,&tempo);
    check(pan(synced,0)>.999f && pan(synced,12000)<-.99f && pan(synced,24000)>.99f,
          "host quarter positioning did not hear the correct side and tempo");
    unit->prepareToPlay(sampleRate,128);
    auto fixed = programme(2,synced.getNumSamples());
    render(*unit,fixed,false,&tempo);
    check(error(fixed,synced)<2.e-6f,"locked clock was not partition-independent");

    Host movement;
    movement.offset=tempo.offset;
    movement.seek=16384;
    movement.loop=16896;
    unit->prepareToPlay(sampleRate,128);
    auto jumped = programme(2,synced.getNumSamples());
    render(*unit,jumped,false,&movement);
    check(std::abs(pan(jumped,movement.seek)-pan(fixed,movement.seek-1))<.002f,
          "a seek snapped the stereo stream");
    auto expected = programme(2,synced.getNumSamples());
    Host destination;
    destination.offset=tempo.offset+7.413-5.693;
    unit->prepareToPlay(sampleRate,128);
    render(*unit,expected,false,&destination);
    check(error(jumped,expected,movement.loop+3500)<2.e-6f,"repeated seek/loop lost the latest grid phase");
    for (int i = movement.seek; i < movement.loop+1600; ++i)
        check(std::abs(pan(jumped,i)-pan(jumped,i-1))<.004f,"seek or loop created a hard pan step");

    Host ramp;
    ramp.bpm=91.;
    ramp.slope=12.;
    ramp.offset=.346;
    unit->prepareToPlay(sampleRate,128);
    auto regularRamp=programme(2,45531), mixedRamp=regularRamp;
    render(*unit,regularRamp,false,&ramp);
    unit->prepareToPlay(sampleRate,128);
    render(*unit,mixedRamp,true,&ramp);
    check(error(regularRamp,mixedRamp,1800)<.0007f,"tempo ramp drifted when host blocks changed");

    Host odd;
    odd.meter={7,8};
    odd.anchor=5.25;
    odd.offset=odd.anchor+.875;
    config(*unit,11.f,true);
    unit->prepareToPlay(sampleRate,128);
    auto bar=programme(2,68000);
    render(*unit,bar,false,&odd);
    check(pan(bar,0)>.999f && pan(bar,42000)<-.99f,"bar mode ignored the 7/8 meter or supplied downbeat");

    Host unavailable;
    unavailable.offset=.25;
    unavailable.hasGrid=false;
    config(*unit,8.f,true);
    unit->prepareToPlay(sampleRate,128);
    auto noGrid=programme(2,34000);
    render(*unit,noGrid,true,&unavailable);
    set(*unit,"phaseLock",0.f);
    unit->prepareToPlay(sampleRate,128);
    auto fallback=programme(2,34000);
    render(*unit,fallback,false);
    check(error(fallback,noGrid)==0.f,"missing PPQ did not use safe tempo-only fallback");

    config(*unit);
    unit->prepareToPlay(sampleRate,128);
    auto stereo=programme(3,23000);
    for (int i=0;i<stereo.getNumSamples();++i)
    {
        stereo.setSample(0,i,float(.32*std::sin(i*.021)));
        stereo.setSample(1,i,float(.18*std::sin(i*.073+.7)));
    }
    const AudioBuffer<float> untouched(stereo);
    render(*unit,stereo,true);
    float fold = 0.f, side = 0.f;
    for (int i=0;i<stereo.getNumSamples();++i)
    {
        const auto before=untouched.getSample(0,i)+untouched.getSample(1,i);
        const auto after=stereo.getSample(0,i)+stereo.getSample(1,i);
        fold=std::max(fold,std::abs(after-before));
        side=std::max(side,std::abs(stereo.getSample(0,i)-untouched.getSample(0,i)));
        check(stereo.getSample(2,i)==.19f,"an unrelated buffer channel changed");
    }
    check(fold<1.e-7f && side>.24f,"stereo law did not move the groove while preserving the mono fold");

    config(*unit);
    set(*unit,"center",-.5f*100.f);
    set(*unit,"trim",-5.f);
    unit->prepareToPlay(sampleRate,128);
    auto pre=programme(2,7200);
    render(*unit,pre,false);
    auto off=programme(2,1750);
    render(*unit,off,true,nullptr,7200,true);
    check(std::abs(pre.getSample(0,7199)-off.getSample(0,0))<.003f &&
          off.getSample(0,1749)==level && off.getSample(1,1749)==level,
          "host bypass snapped or did not return to unity");
    unit->reset();
    auto resume=programme(2,1900);
    render(*unit,resume,true);
    check(std::abs(resume.getSample(0,0)-level)<.003f,"reset and re-enable snapped the stereo stream");
    auto buses=unit->getBusesLayout();
    buses.inputBuses.set(0,AudioChannelSet::mono());
    buses.outputBuses.set(0,AudioChannelSet::mono());
    check(unit->setBusesLayout(buses),"mono layout refused");
    set(*unit,"anchor",1.f);
    set(*unit,"swing",75.f);
    auto mono=programme(1,1200);
    render(*unit,mono,true);
    for(int i=0;i<mono.getNumSamples();++i)
        check(mono.getSample(0,i)==level,"mono insert moved or changed the program");
}
}
