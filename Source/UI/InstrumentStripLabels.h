#pragma once
#include "../Model/Session.h"
namespace studio::instrumentStrip
{
inline int index(const Session& s,const juce::String& id)
{
    for(size_t i=0;i<s.tracks.size();++i)if(s.tracks[i].id==id)return int(i);
    return -1;
}
inline juce::String sourceName(const Session& s,const Track& t)
{
    const auto n=index(s,t.instrumentSourceId);
    return n<0 ? juce::String("Missing instrument") : s.tracks[size_t(n)].name;
}
inline bool routable(const Track& t){return t.type=="midi" || t.type=="instrumentOutput";}
}
