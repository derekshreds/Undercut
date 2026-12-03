#include "../Plugins/ParametricEQ.h"
#include "../Source/Engine/PresetInterchange.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <stdexcept>
#include <vector>

namespace studio
{
namespace
{
using namespace juce;
using namespace spectral;
constexpr double rate=48000.;
constexpr int focus=4;
using Pair=std::array<float,2>;

void require(bool condition,const String& reason)
{
    if(!condition)throw std::runtime_error(("Spectral monitoring: "+reason).toStdString());
}
void set(Processor& p,const String& id,float value)
{
    auto* param=p.parameters.getParameter(id);require(param!=nullptr,"Missing "+id);
    param->setValueNotifyingHost(param->convertTo0to1(value));
}
void setBand(Processor& p,int band,const char* id,float value)
{
    set(p,parameterID(band,id),value);
}
void layout(Processor& p,int channels,int key=0)
{
    auto buses=p.getBusesLayout();
    buses.inputBuses.getReference(0)=buses.outputBuses.getReference(0)=channels==1?AudioChannelSet::mono():AudioChannelSet::stereo();
    buses.inputBuses.getReference(1)=key==0?AudioChannelSet::disabled():key==1?AudioChannelSet::mono():AudioChannelSet::stereo();
    require(p.setBusesLayout(buses),"Could not configure buses");
}
void tune(Processor& p,int index,bool enabled,Shape shape,float gain=0,float frequency=1000,float q=4)
{
    setBand(p,index,"enabled",float(enabled));setBand(p,index,"shape",float(int(shape)));
    setBand(p,index,"hz",frequency);setBand(p,index,"q",q);setBand(p,index,"gain",gain);
}
void clear(Processor& p)
{
    for(int i=0;i<bandCount;++i)setBand(p,i,"enabled",0);
}
void prepare(Processor& p)
{
    p.setRateAndBufferSizeDetails(rate,257);p.prepareToPlay(rate,257);
}
float sine(int frame,double hz)
{
    return float(std::sin(MathConstants<double>::twoPi*hz*frame/rate));
}
template<class Device,class Fill>std::vector<Pair> render(Device& p,int frames,int first,Fill fill,bool bypass=false)
{
    constexpr int maximum=1741;
    const int main=p.getMainBusNumOutputChannels(),aux=p.getChannelCountOfBus(true,1);
    AudioBuffer<float> samples(main+aux,maximum);MidiBuffer midi;
    std::vector<Pair> result((size_t)frames);
    // Include zero-sized, sub-quantum, odd and larger-than-prepared host blocks.
    AudioBuffer<float> empty(samples.getArrayOfWritePointers(),main+aux,0);
    p.processBlock(empty,midi);
    const int sizes[]{37,257,1,128,1741,19,263,64};
    for(int at=0,part=0;at<frames;++part)
    {
        const int n=std::min(sizes[part%8],frames-at);
        AudioBuffer<float> block(samples.getArrayOfWritePointers(),main+aux,n);
        for(int i=0;i<n;++i)for(int c=0;c<main+aux;++c)block.setSample(c,i,fill(first+at+i,c,c>=main));
        if(bypass)p.processBlockBypassed(block,midi);else p.processBlock(block,midi);
        for(int i=0;i<n;++i)
        {
            for(int c=0;c<main;++c)
            {
                const auto x=block.getSample(c,i);require(std::isfinite(x),"Non-finite output");
                result[(size_t)(at+i)][(size_t)c]=x;
            }
            for(int c=main;c<main+aux;++c)require(block.getSample(c,i)==fill(first+at+i,c,true),"The listen path wrote to a key input");
        }
        at+=n;
    }
    return result;
}
Pair amplitudes(const std::vector<Pair>& data,int first,int count,double frequency)
{
    Pair result{};
    for(int ch=0;ch<2;++ch)
    {
        double re=0,im=0;
        for(int i=0;i<count;++i)
        {
            const double phi=MathConstants<double>::twoPi*frequency*i/rate;
            re+=data[(size_t)(first+i)][(size_t)ch]*std::cos(phi);im+=data[(size_t)(first+i)][(size_t)ch]*std::sin(phi);
        }
        result[(size_t)ch]=float(2.*std::hypot(re,im)/count);
    }
    return result;
}
void close(float a,float b,const String& label,float tolerance=.0002f)
{
    require(std::abs(a-b)<=tolerance,label+": received "+String(a,8)+", expected "+String(b,8));
}
void bandRouting()
{
    Processor p;clear(p);layout(p,2);tune(p,focus,false,Shape::bell);
    prepare(p);p.setMonitor(MonitorMode::band,focus);
    const Pair gains[]={{.3f,.1f},{.3f,0},{0,.1f},{.2f,.2f},{.1f,.1f}};
    auto tone=[](int i,int c,bool){return (c==0?.3f:.1f)*(sine(i,1000)+.5f*sine(i,200));};
    for(int placement=0;placement<5;++placement)
    {
        setBand(p,focus,"placement",float(placement));
        const auto heard=render(p,24000,0,tone);
        const auto center=amplitudes(heard,12000,12000,1000),low=amplitudes(heard,12000,12000,200);
        const double w=std::tan(MathConstants<double>::pi*200/rate)/std::tan(MathConstants<double>::pi*1000/rate);
        const float pass200=float((w/4.)/std::hypot(1-w*w,w/4.));
        for(int ch=0;ch<2;++ch)
        {
            close(center[(size_t)ch],gains[placement][(size_t)ch],"Bell placement");
            close(low[(size_t)ch],gains[placement][(size_t)ch]*.5f*pass200,"Bell bandwidth");
        }
        if(placement==(int)Placement::side)
            for(int i=12000;i<24000;++i)close(heard[(size_t)i][0],-heard[(size_t)i][1],"Signed side decode",2.e-7f);
    }
    setBand(p,focus,"placement",0);setBand(p,focus,"q",.70710678f);
    auto extremes=[](int i,int,bool){return .2f*(sine(i,100)+sine(i,10000));};
    for(auto s:{Shape::lowShelf,Shape::highPass,Shape::highShelf,Shape::lowPass})
    {
        setBand(p,focus,"shape",float(int(s)));auto heard=render(p,24000,0,extremes);
        float bass=amplitudes(heard,12000,12000,100)[0],air=amplitudes(heard,12000,12000,10000)[0];
        if(s==Shape::lowShelf || s==Shape::highPass)require(bass>.19 && air<.003,"Wrong low affected region");
        else require(air>.19 && bass<.003,"Wrong high affected region");
    }
    layout(p,1);tune(p,focus,false,Shape::bell);prepare(p);
    for(int k=0;k<5;++k)
    {
        setBand(p,focus,"placement",float(k));
        const auto heard=render(p,18000,0,tone);
        const bool present=k!=(int)Placement::right && k!=(int)Placement::side;
        close(amplitudes(heard,6000,12000,1000)[0],present?.3f:0.f,"Mono band placement");
    }
}
void actualDetector()
{
    Processor p;clear(p);layout(p,2,2);
    tune(p,0,true,Shape::bell,6,1000,1);tune(p,focus,true,Shape::bell,0,1000,4);
    setBand(p,focus,"dynamic",1);setBand(p,focus,"range",-6);setBand(p,focus,"threshold",-35);
    prepare(p);p.setMonitor(MonitorMode::detector,focus);
    const auto tone=[](int i,int c,bool key){return key?(c==2?-.13f:.29f)*sine(i,1000):(c==0?.3f:.1f)*sine(i,1000);};
    const float upstream=Decibels::decibelsToGain(6.f);
    setBand(p,focus,"placement",float(int(Placement::side)));
    auto heard=render(p,24000,0,tone);
    const auto side=amplitudes(heard,12000,12000,1000);
    close(side[0],.1f*upstream,"Internal post-upstream-filter detector");close(side[1],side[0],"Internal side width");
    for(int i=12000;i<24000;++i)close(heard[(size_t)i][0],-heard[(size_t)i][1],"Detector side polarity",1.e-7f);
    require(p.gainMotion(focus)<-2.f,"Audition disconnected the real gain detector");
    const float meter=p.detectorDb(focus);
    (void)render(p,9600,24000,tone);
    require(std::abs(meter-p.detectorDb(focus))<.15f,"Detector history restarted while listened");
    setBand(p,focus,"key",1);heard=render(p,24000,0,tone);
    const auto ext=amplitudes(heard,12000,12000,1000);
    close(ext[0],.13f,"External detector left");close(ext[1],.29f,"External linked detector right");
    for(int i=12000;i<24000;++i)close(heard[(size_t)i][0]/-.13f,heard[(size_t)i][1]/.29f,"External key polarity",1.e-5f);
    layout(p,2,0);prepare(p);heard=render(p,12000,0,tone);
    require(amplitudes(heard,6000,6000,1000)[0]==0,"Disconnected key fell back to program audio");
    layout(p,1,2);prepare(p);
    auto rightKey=[](int i,int c,bool key){return key && c==2?.31f*sine(i,1000):0.f;};
    heard=render(p,24000,0,rightKey);
    close(amplitudes(heard,12000,12000,1000)[0],.31f,"Stereo detector's louder right input was lost on mono output");
    setBand(p,focus,"dynamic",0);heard=render(p,12000,0,tone);require(amplitudes(heard,6000,6000,1000)[0]==0,"Inactive dynamics supplied an invented detector tap");
}
void differenceAndLatency(int tier)
{
    Processor clean,listening;
    auto setup=[&](Processor& p)
    {
        clear(p);layout(p,2);tune(p,focus,true,Shape::bell,8.5f,1350,.84f);
        setBand(p,focus,"placement",float(int(Placement::mid)));
        set(p,"output",-1.7f);
        if(tier>=0){set(p,"linearResolution",float(tier));set(p,"phaseMode",1);}
        prepare(p);
    };
    setup(clean);setup(listening);
    require(clean.getLatencySamples()==listening.getLatencySamples(),"Monitor changed reported latency");
    const int latency=clean.getLatencySamples();
    if(tier<0)require(latency==0,"Minimum-phase latency");else require(latency>8000,"Linear-phase delay missing");
    auto source=[](int i,int c,bool){return .16f*sine(i,200+c*300)+.093f*sine(i,1350)+.04f*sine(i,6110+c*200)+(i==333?.34f:0.f);};
    const int n=latency+8000;
    listening.setMonitor(MonitorMode::difference,focus);
    auto wet=render(clean,n,0,source),delta=render(listening,n,0,source);
    for(int i=400;i<n;++i)for(int c=0;c<2;++c)
    {
        const float dry=i<latency?0.f:source(i-latency,c,false);
        close(delta[(size_t)i][(size_t)c],wet[(size_t)i][(size_t)c]-dry,"Latency-aligned stereo wet-minus-dry",2.e-7f);
    }
    // Bypass preserves the declared host latency with an outstanding monitor request.
    auto bypassed=render(listening,latency+2300,n,source,true);
    for(int i=0;i<(int)bypassed.size();++i)for(int c=0;c<2;++c)
        close(bypassed[(size_t)i][(size_t)c],source(n+i-latency,c,false),"Bypass must return delayed program",1.e-7f);
    listening.reset();clean.reset();listening.setMonitor(MonitorMode::band,focus);listening.setNonRealtime(true);
    clean.setNonRealtime(true);
    wet=render(clean,n,0,source);auto printed=render(listening,n,0,source);
    for(int i=0;i<n;++i)for(int c=0;c<2;++c)
        require(printed[(size_t)i][(size_t)c]==wet[(size_t)i][(size_t)c],"Offline render included a transient listen selection");
}
void bandDelay()
{
    Processor immediate,delayed;
    for(auto* eq:{&immediate,&delayed})
    {
        clear(*eq);layout(*eq,2);tune(*eq,bandCount-1,false,Shape::bell,0,2075,2.7f);
        setBand(*eq,bandCount-1,"placement",float(int(Placement::side)));
    }
    set(delayed,"phaseMode",1);prepare(delayed);prepare(immediate);
    const int latency=delayed.getLatencySamples();
    delayed.setMonitor(MonitorMode::band,bandCount-1);immediate.setMonitor(MonitorMode::band,bandCount-1);
    auto source=[](int i,int ch,bool){return i<683?0.f:(ch==0?.27f:-.16f)*sine(i,2075)+.12f*sine(i,160);};
    const auto direct=render(immediate,16000,0,source),aligned=render(delayed,latency+16000,0,source);
    for(int i=0;i<latency;++i)require(aligned[(size_t)i]==Pair{},"Linear band cue leaked undelayed input");
    for(int i=0;i<16000;++i)for(int ch=0;ch<2;++ch)
        require(aligned[(size_t)(i+latency)][(size_t)ch]==direct[(size_t)i][(size_t)ch],"Linear band cue did not preserve its actual sample alignment");
    setBand(delayed,bandCount-1,"enabled",1);setBand(delayed,bandCount-1,"dynamic",1);
    delayed.setMonitor(MonitorMode::detector,bandCount-1);
    const auto paused=render(delayed,8000,16000,source);
    for(size_t i=4000;i<paused.size();++i)require(paused[i]==Pair{},"Paused linear-phase dynamics emitted a detector signal");
}
void exchange(const File& vstFolder)
{
    const auto bundles=vstFolder.findChildFiles(File::findFilesAndDirectories,true,"Spectral EQ.vst3");
    require(!bundles.isEmpty(),"Spectral EQ VST3 is missing from the supplied suite");
    AudioPluginFormatManager fm;addDefaultFormatsToManager(fm);OwnedArray<PluginDescription> types;
    for(auto* f:fm.getFormats())if(f->getName()=="VST3")f->findAllTypesForFile(types,bundles[0].getFullPathName());
    require(types.size()==1,"Cannot register Spectral EQ VST3");
    String error;auto hosted=fm.createPluginInstance(*types[0],rate,257,error);
    require(hosted!=nullptr,error);
    Processor original;clear(original);tune(original,bandCount-1,true,Shape::bell,7,1080,1.2f);
    setBand(original,bandCount-1,"placement",float(int(Placement::mid)));
    set(original,"output",-2.1f);prepare(original);
    MemoryBlock programme,armed;
    auto result=presets::capture(original,"spectral-eq",programme);require(result.wasOk(),result.getErrorMessage());
    original.setMonitor(MonitorMode::difference,bandCount-1);
    result=presets::capture(original,"spectral-eq",armed);require(result.wasOk() && armed==programme,"Native .vstpreset included audition state");
    result=presets::apply(*hosted,{},armed);require(result.wasOk(),result.getErrorMessage());
    hosted->setNonRealtime(true);hosted->setRateAndBufferSizeDetails(rate,1741);hosted->prepareToPlay(rate,1741);
    original.setNonRealtime(true);prepare(original);
    auto source=[](int i,int ch,bool key){return key?0.f:.15f*sine(i,1080)+.11f*sine(i,ch==0?140:4100);};
    const auto native=render(original,13000,0,source),external=render(*hosted,13000,0,source);
    double peak=0.;size_t at=0;int channel=0;
    for(size_t i=1024;i<native.size();++i)for(int ch=0;ch<2;++ch)
    {
        const auto err=std::abs(double(native[i][(size_t)ch])-external[i][(size_t)ch]);
        if(err>peak){peak=err;at=i;channel=ch;}
    }
    require(peak<.00002,"Native/VST3 discrepancy "+String(peak,8)+" at "+String((int)at)+": "+String(native[at][(size_t)channel],8)+" vs "+String(external[at][(size_t)channel],8));
    MemoryBlock returned;result=presets::capture(*hosted,{},returned);
    require(result.wasOk(),result.getErrorMessage());Processor restored;restored.setMonitor(MonitorMode::band,0);
    result=presets::apply(restored,"spectral-eq",returned);
    require(result.wasOk() && restored.monitorMode()==MonitorMode::off && restored.band(bandCount-1).enabled,
            "Hosted .vstpreset failed to restore normal program playback");
    hosted->releaseResources();
}
void neutralAndTransitions()
{
    Processor p;clear(p);layout(p,2);prepare(p);
    MemoryBlock before;p.getStateInformation(before);
    auto constant=[](int,int,bool){return .25f;};(void)render(p,1200,0,constant);
    auto held=.25f;
    auto transition=[&](MonitorMode mode,int index,float expected)
    {
        p.setMonitor(mode,index);const auto out=render(p,2400,0,constant);
        for(auto f:out){require(std::abs(f[0]-held)<.001f,"Monitor transition has a discontinuity");held=f[0];}
        close(out.back()[0],expected,"Monitor transition endpoint",2.e-6f);
    };
    transition(MonitorMode::difference,0,0.f);
    transition(MonitorMode::detector,focus,0.f);
    transition(MonitorMode::off,0,.25f);
    p.setMonitor(MonitorMode::band,bandCount-1);MemoryBlock after;p.getStateInformation(after);
    require(after==before,"Monitor choice changed processor state bytes");
    Processor restored;restored.setStateInformation(after.getData(),(int)after.getSize());
    require(restored.monitorMode()==MonitorMode::off,"Saved state restored an audition bus");
    p.setStateInformation(after.getData(),(int)after.getSize());require(p.monitorMode()==MonitorMode::off,"Loading a preset left an old audition active");
}
}
void checkSpectralMonitor()
{
    bandRouting();actualDetector();neutralAndTransitions();bandDelay();
    for(int tier:{-1,0,1,2})differenceAndLatency(tier);
}
void checkSpectralMonitor(const juce::File& vstFolder)
{
    checkSpectralMonitor();
    if(vstFolder!=juce::File{})exchange(vstFolder);
}
}
