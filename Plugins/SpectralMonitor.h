#pragma once

#include <juce_audio_basics/juce_audio_basics.h>
#include <algorithm>
#include <array>
#include <atomic>

namespace studio::spectral
{
// These choices belong to the open editor. They are never host parameters or preset data.
enum class MonitorMode { off, band, detector, difference };

namespace detail
{
class MonitorFade
{
public:
    static constexpr int capacity=1024;
    using Stereo=std::array<std::array<float,capacity>,2>;

    void request(MonitorMode mode,int band) noexcept
    {
        choice.store(mode==MonitorMode::off?0u:(unsigned(mode)<<16)|unsigned(band),std::memory_order_release);
    }
    MonitorMode requestedMode() const noexcept {return MonitorMode(choice.load(std::memory_order_acquire)>>16);}
    int requestedBand() const noexcept {return int(choice.load(std::memory_order_acquire)&0xffffu);}
    MonitorMode mode() const noexcept {return MonitorMode(active>>16);}
    int band() const noexcept {return int(active&0xffffu);}
    unsigned snapshot() const noexcept {return choice.load(std::memory_order_acquire);}
    bool pending(unsigned desired) const noexcept {return active!=0 || desired!=0;}
    void prepare(double rate) noexcept
    {
        mix.reset(rate,.006);normal.reset(rate,.006);
        routeFade.reset(rate,.006);
        reset();
    }
    void reset() noexcept
    {
        active=0;mix.setCurrentAndTargetValue(0);normal.setCurrentAndTargetValue(1);routeFade.setCurrentAndTargetValue(1);
        route=-1;last={};old={};entering=false;
    }
    bool begin(bool permitted,unsigned desired) noexcept
    {
        if(!permitted){if(active)reset();return false;}
        entering=false;
        if(active!=desired && mix.getCurrentValue()==0.f)
        {
            active=desired;entering=true;route=-1;last={};old={};routeFade.setCurrentAndTargetValue(1.f);
        }
        const float target=active && active==desired?1.f:0.f;
        if(mix.getTargetValue()!=target)mix.setTargetValue(target);
        const float passthrough=desired?0.f:1.f;
        if(normal.getTargetValue()!=passthrough)normal.setTargetValue(passthrough);
        return active!=0;
    }
    bool justEntered() const noexcept {return entering;}
    void detectorRoute(int next) noexcept
    {
        if(route>=0 && route!=next)
        {
            // The previous detector may no longer exist after a key bus/placement edit.
            // Bridge from its last sample while the actual new detector starts.
            old=last;routeFade.setCurrentAndTargetValue(0);routeFade.setTargetValue(1);
        }
        route=next;
    }
    void mixOutput(float* l,float* r,int n) noexcept
    {
        const auto selected=mode();
        for(int i=0;i<n;++i)
        {
            const float proportion=mix.getNextValue(),programme=normal.getNextValue();
            const float fade=routeFade.getNextValue();
            for(int ch=0;ch<(r?2:1);++ch)
            {
                auto& wet=(ch?r:l)[i];
                const float cue=selected==MonitorMode::difference?wet-signal[(size_t)ch][(size_t)i]:signal[(size_t)ch][(size_t)i];
                last[(size_t)ch]=fade==1.f?cue:old[(size_t)ch]+fade*(cue-old[(size_t)ch]);
                if(proportion==1.f && programme==0.f)wet=last[(size_t)ch];
                else if(proportion!=0.f || programme!=1.f)wet=programme*wet+proportion*last[(size_t)ch];
            }
        }
    }
    Stereo signal{};
private:
    static_assert(std::atomic<unsigned>::is_always_lock_free);
    std::atomic<unsigned> choice{0};
    unsigned active=0;
    juce::SmoothedValue<float> mix,normal,routeFade;
    std::array<float,2> last{},old{};
    int route=-1;
    bool entering=false;
};
}
}
