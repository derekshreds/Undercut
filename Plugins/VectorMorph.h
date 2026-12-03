#pragma once
#include <juce_audio_processors/juce_audio_processors.h>
#include <array>
#include <atomic>

namespace studio::vectorMorph
{
// Order is part of the stored corner format. New format versions must migrate explicitly.
constexpr int fields=36, corners=4;
using Tone=std::array<float,fields>;
struct Bank
{
    std::array<Tone,corners> tones{};
    unsigned mask=0;
    bool operator==(const Bank& r) const noexcept {return mask==r.mask && tones==r.tones;}
};
inline juce::String property(int i){return "morphCorner"+juce::String(i+1);}
inline void save(juce::ValueTree& tree,const Bank& bank)
{
    for(int i=0;i<corners;++i)
    {
        const auto id=juce::Identifier(property(i));
        if(!(bank.mask&(1u<<i))){tree.removeProperty(id,nullptr);continue;}
        juce::MemoryOutputStream bytes;
        bytes.writeInt(1);
        for(float value:bank.tones[size_t(i)])bytes.writeFloat(value);
        tree.setProperty(id,bytes.getMemoryBlock().toBase64Encoding(),nullptr);
    }
}
inline bool load(const juce::ValueTree& tree,Bank& result)
{
    Bank next;
    for(int i=0;i<corners;++i)
    {
        const auto id=juce::Identifier(property(i));if(!tree.hasProperty(id))continue;
        juce::MemoryBlock bytes;
        if(!bytes.fromBase64Encoding(tree[id].toString()) || bytes.getSize()!=(fields+1)*4)return false;
        juce::MemoryInputStream in(bytes,false);if(in.readInt()!=1)return false;
        for(auto& value:next.tones[size_t(i)]){value=in.readFloat();if(!std::isfinite(value))return false;}
        next.mask|=1u<<i;
    }
    result=next;return true;
}
class Store
{
public:
    bool read(Bank& target,unsigned& observed) const noexcept
    {
        const auto start=sequence.load(std::memory_order_acquire);
        if((start&1u) || start==observed)return false;
        Bank next;next.mask=mask.load(std::memory_order_relaxed);
        for(int i=0;i<corners;++i)if(next.mask&(1u<<i))
            for(int j=0;j<fields;++j)next.tones[size_t(i)][size_t(j)]=tones[size_t(i)][size_t(j)].load(std::memory_order_relaxed);
        std::atomic_thread_fence(std::memory_order_acquire);
        if(start!=sequence.load(std::memory_order_relaxed))return false;
        target=next;observed=start;return true;
    }
    Bank copy() const
    {
        const juce::ScopedLock guard(writers);
        Bank result;unsigned observed=~0u;read(result,observed);return result;
    }
    using Labels=std::array<juce::String,corners>;
    Labels labels() const {const juce::ScopedLock guard(writers);return names;}
    void name(int i,const juce::String& text) {const juce::ScopedLock guard(writers);names[size_t(i)]=text.removeCharacters("\n\r\t").trim().substring(0,32);}
    void replace(const Bank& next,const Labels& labels={})
    {
        const juce::ScopedLock guard(writers);
        sequence.fetch_add(1,std::memory_order_acq_rel);
        names=labels;
        for(int i=0;i<corners;++i)if(next.mask&(1u<<i))writeTone(i,next.tones[size_t(i)]);
        mask.store(next.mask,std::memory_order_relaxed);sequence.fetch_add(1,std::memory_order_release);
    }
    void set(int corner,const Tone* tone)
    {
        const juce::ScopedLock guard(writers);sequence.fetch_add(1,std::memory_order_acq_rel);
        unsigned m=mask.load(std::memory_order_relaxed);
        if(tone){writeTone(corner,*tone);m|=1u<<corner;}else {m&=~(1u<<corner);names[size_t(corner)].clear();}
        mask.store(m,std::memory_order_relaxed);sequence.fetch_add(1,std::memory_order_release);
    }
    unsigned used() const noexcept{return mask.load(std::memory_order_acquire);}
private:
    void writeTone(int i,const Tone& t)
    {
        for(int j=0;j<fields;++j)tones[size_t(i)][size_t(j)].store(t[size_t(j)],std::memory_order_relaxed);
    }
    mutable juce::CriticalSection writers;
    Labels names;
    std::atomic<unsigned> sequence{0},mask{0};
    std::array<std::array<std::atomic<float>,fields>,corners> tones{};
};
}
