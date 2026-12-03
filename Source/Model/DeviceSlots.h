#pragma once
#include "Session.h"

namespace studio
{
// Authored instances retain their identity across slot moves. The encoded slot number is used only for
// finding the live editor/processor at the current moment.
template<class Project,class Fn>
void visitDeviceSlots(Project& s,Fn&& fn)
{
    auto chain=[&](auto& slots,int track,bool post){
        for(size_t i=0;i<slots.size();++i)if(slots[i].identifier.isNotEmpty())
            fn(track,post?postSlot(int(i)):int(i),slots[i],slots[i].identifier);
    };
    for(size_t i=0;i<s.tracks.size();++i)
    {
        auto& t=s.tracks[i];
        if(t.type=="midi"){
            const auto& id=t.instrumentPlugin.identifier.isEmpty()?t.instrument:t.instrumentPlugin.identifier;
            if(id.isNotEmpty())fn(int(i),-1,t.instrumentPlugin,id);
        }
        chain(t.inserts,int(i),false);chain(t.postFx,int(i),true);
    }
    chain(s.masterInserts,-1,false);chain(s.masterPostFx,-1,true);
}
inline bool validVstClassId(const juce::String& id)
{
    return id.length()==32 && id.containsOnly("0123456789abcdefABCDEF") &&
           id!="00000000000000000000000000000000";
}
}
