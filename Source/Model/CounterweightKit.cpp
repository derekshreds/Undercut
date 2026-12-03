#include "CounterweightKit.h"
#include "Builtins.h"
#include "PublishFile.h"
#include <array>
#include <cmath>

namespace studio::counterweight
{
using namespace juce;
namespace
{
constexpr double rate=48000.,tau=MathConstants<double>::twoPi,beat=60./126.;
struct Noise
{
    std::uint32_t seed;
    float next(){seed^=seed<<13;seed^=seed>>17;seed^=seed<<5;return static_cast<float>(double(seed)/2147483648.-1.);}
};
struct Pole
{
    double memory=0;
    double lo(double in,double hz){memory+=(1.-std::exp(-tau*hz/rate))*(in-memory);return memory;}
    double hi(double in,double hz){return in-lo(in,hz);}
};
Result write(const File& f,AudioBuffer<float>& a,double peak)
{
    const auto n=a.getNumSamples();float max=0;
    for(int ch=0;ch<a.getNumChannels();++ch)max=jmax(max,a.getMagnitude(ch,0,n));
    if(!std::isfinite(max)||max<1.e-7f)return Result::fail("Empty instrument print "+f.getFileName());
    a.applyGain(float(peak/max));
    for(int ch=0;ch<a.getNumChannels();++ch)a.applyGainRamp(ch,n-std::min(384,n),std::min(384,n),1,0);
    TemporaryFile temp(f);std::unique_ptr<OutputStream> stream=temp.getFile().createOutputStream();
    auto writer=WavAudioFormat().createWriterFor(stream,AudioFormatWriterOptions().withSampleRate(rate).withBitsPerSample(24).withNumChannels(a.getNumChannels()));
    if(!writer||!writer->writeFromAudioSampleBuffer(a,0,n))return Result::fail("Cannot write "+f.getFileName());
    writer.reset();return publishNewFile(temp.getFile(),f)?Result::ok():Result::fail("Cannot collect "+f.getFileName());
}
AudioBuffer<float> kick()
{
    AudioBuffer<float> a(2,roundToInt(.43*rate));Noise noise{843097};Pole click,round;
    for(int i=0;i<a.getNumSamples();++i){
        const double t=i/rate;
        const double phi=tau*(48.4*t+89*.038*(1.-std::exp(-t/.038))+236*.005*(1.-std::exp(-t/.005)));
        const double body=std::sin(phi)*(.85*std::exp(-t/.109)+.35*std::exp(-t/.028));
        const double edge=.115*click.hi(noise.next(),1250)*std::exp(-t/.0028);
        const double beater=.24*std::sin(tau*(124*t+.58*(1.-std::exp(-t/.008))))*std::exp(-t/.023);
        const float y=float(round.lo(std::tanh(1.64*(body+beater+edge))+.033*std::tanh(3.2*body)*std::abs(body),10100)*jmin(1.,i/18.));
        a.setSample(0,i,y);a.setSample(1,i,y);
    }return a;
}
AudioBuffer<float> hands(int variation)
{
    AudioBuffer<float> a(2,21120);Noise n[3]{{uint32(9803+variation*37)},{uint32(78473+91*variation)},{uint32(4159+23*variation)}};
    Pole lows[2],highs[2],soft[2],lowMid[2];std::array<double,4> offset{0.,.0077+variation*.001,.0164,.025+variation*.0013};
    for(int i=0;i<a.getNumSamples();++i){
        const double t=i/rate;const double mono=n[0].next();
        for(int c=0;c<2;++c){
            double env=0;
            for(int k=0;k<4;++k){double u=t-offset[size_t(k)]-c*(k%2)*.0007;if(u>=0)env+=(.58+.1*k)*std::exp(-u/(k==3?.072:.010))*jmin(1.,u/.0008);}
            const auto burst=.70*mono+.30*n[c+1].next();
            const double band=highs[c].hi(lows[c].lo(burst,4500+c*280),780);
            double y=(band+.35*lowMid[c].lo(band,1450))*env;
            for(auto delay:{.011,.024,.038})if(t>delay)y+=.09*(c?1.:-1.)*band*std::exp(-(t-delay)/.089);
            a.setSample(c,i,float(soft[c].lo(std::tanh(y*2.25),8400)));
        }
    }return a;
}
AudioBuffer<float> metals(bool open,int v)
{
    AudioBuffer<float> a(2,roundToInt((open?.42:.12)*rate));Noise noise{uint32(3199+v*347+open*457)};
    constexpr double freq[]{369.1,497.7,616.3,731.6,842.4,1092.7};Pole hp[2],hp2[2],lp[2];
    double p[6]{.12,.31,.41,.74,.54,.05};
    for(int i=0;i<a.getNumSamples();++i){
        const double t=i/rate;double metal=0;
        for(int k=0;k<6;++k){p[k]+=freq[k]*(1.+.014*v)/rate;p[k]-=std::floor(p[k]);
            // A bandwidth-limited edge profile spreads the metal partials without a pitched square-wave fundamental.
            metal+=std::tanh(5.6*std::sin(tau*p[k]))*.18;
        }
        const double carrier=std::tanh(3.1*metal+noise.next()*.62);
        for(int c=0;c<2;++c){
            const double bright=hp2[c].hi(hp[c].hi(carrier+.18*noise.next(),4900+c*410),6300);
            const double env=(.79*std::exp(-t/(open?.109:.022))+.23*std::exp(-t/.006))*jmin(1.,t/.0008);
            a.setSample(c,i,float(lp[c].lo(bright,13900-1000*c)*env));
        }
    }return a;
}
AudioBuffer<float> rim(bool ghost)
{
    AudioBuffer<float> a(2,8640);Noise n{183477};Pole lp,hp;
    for(int i=0;i<a.getNumSamples();++i){
        double t=i/rate;const double hit=hp.hi(lp.lo(n.next(),7200),990)*std::exp(-t/.016);
        double modes=.46*std::sin(tau*(ghost?426:581)*t)*std::exp(-t/.019)+.29*std::sin(tau*1063*t)*std::exp(-t/.009)+.17*std::sin(tau*1877*t)*std::exp(-t/.011);
        const float y=float(std::tanh(.95*hit+modes)*jmin(1.,t/.00065));a.setSample(0,i,y);a.setSample(1,i,y*.86f);
    }return a;
}
}
Result printKit(const File& folder)
{
    if(auto r=folder.createDirectory();r.failed())return r;
    auto save=[&](const char* name,AudioBuffer<float> a,double pk){return write(folder.getChildFile(String(name)+".wav"),a,pk);};
    if(auto r=save("Pneumatic",kick(),.94);r.failed())return r;
    for(int i=0;i<2;++i){
        if(auto r=save(i?"Palm B":"Palm A",hands(i),.84);r.failed())return r;
        if(auto r=save(i?"Pedal B":"Pedal A",metals(false,i),.67);r.failed())return r;
        if(auto r=save(i?"Washer B":"Washer A",metals(true,i),.74);r.failed())return r;
    }
    if(auto r=save("Rim",rim(false),.71);r.failed())return r;
    return save("Hinge",rim(true),.69);
}
Result printSawReturn(const File& folder,const String& patchState)
{
    auto p=createBuiltin("vector");if(!p)return Result::fail("Vector Poly is unavailable.");
    MemoryBlock state;
    if(!state.fromBase64Encoding(patchState)||state.isEmpty())
        return Result::fail("Missing Open fifths patch state.");
    p->setRateAndBufferSizeDetails(rate,256);
    p->setStateInformation(state.getData(),int(state.getSize()));
    p->prepareToPlay(rate,256);
    const int n=roundToInt(rate*beat*8.);AudioBuffer<float> dry(2,n);dry.clear();
    for(int at=0;at<n;at+=256){
        int frames=jmin(256,n-at);AudioBuffer<float> block(2,frames);block.clear();MidiBuffer m;
        if(!at)for(int key:{57,64,71})m.addEvent(MidiMessage::noteOn(1,key,juce::uint8(96)),0);
        int off=roundToInt(rate*beat*2.5);if(off>=at&&off<at+frames)for(int key:{57,64,71})m.addEvent(MidiMessage::noteOff(1,key),off-at);
        p->processBlock(block,m);for(int ch=0;ch<2;++ch)dry.copyFrom(ch,at,block,ch,0,frames);
    }
    p->releaseResources();
    if(auto r=write(folder.getChildFile("Original saw bloom.wav"),dry,.75);r.failed())return r;
    // Print an original stereo reverse swell from that take; filtered, staggered tape heads arrive at the downbeat.
    AudioBuffer<float> reverse(2,roundToInt(rate*beat*4.));reverse.clear();Pole high[2],low[2];
    for(int i=0;i<reverse.getNumSamples();++i){
        double progress=double(i)/(reverse.getNumSamples()-1),gain=std::pow(progress,1.55);
        for(int ch=0;ch<2;++ch){
            double value=0;for(int k=0;k<4;++k){
                const double pos=(1.-progress)*rate*beat*(2.6+.16*k)+rate*(.12+.092*k+.04*ch);
                int frame=int(pos);if(frame+1<dry.getNumSamples())value+=(k%2?.19:.31)*dry.getSample((k+ch)%2,frame);
            }
            reverse.setSample(ch,i,float(std::tanh(low[ch].lo(high[ch].hi(value,270),750+6800*progress)*3.)*gain));
        }
    }
    return write(folder.getChildFile("Reverse flywheel.wav"),reverse,.68);
}
}
