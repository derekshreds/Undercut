#pragma once

#include "Timeline.h"
#include <algorithm>
#include <cmath>
#include <set>

namespace studio::midi
{
// Note times are clip-local. Snap on the project grid so an off-grid clip
// and the notes inside it still agree with the arrangement ruler.
inline double snapStart(const Session &session, const Clip &clip, double local, bool bypass, const ConductorMap& map)
{
    double start=timeline::snap(session,clip.beat+local,bypass,map)-clip.beat;
    if(!bypass && session.snapGrid>0. && start>=clip.length-1.e-10)
    {
        const double end=clip.beat+clip.length;
        const double previous=std::max(0.,end-std::min(1.e-8,clip.length*.5));
        const double origin=map.barStart(map.barAt(previous)),step=timeline::step(session,previous,map);
        start=origin+std::floor((previous-origin)/step)*step-clip.beat;
    }
    return juce::jlimit(0., std::max(0., clip.length - .001), start);
}

inline double snapStart(const Session& s,const Clip& c,double local,bool bypass=false)
{ return snapStart(s,c,local,bypass,ConductorMap(s)); }

inline bool quantize(const Session &session, Clip &clip, const std::set<int> &selection, double strength)
{
    if (timeline::step(session) <= 0. || clip.length <= 0. || strength <= 0.)
        return false;
    const ConductorMap map(session);
    bool changed = false;
    for (size_t i = 0; i < clip.notes.size(); ++i)
    {
        if (!selection.empty() && selection.count(int(i)) == 0)
            continue;
        auto &note = clip.notes[i];
        const double target = snapStart(session,clip,note.beat,false,map);
        const double start = juce::jlimit(0., std::max(0., clip.length - .001),
                                          note.beat + (target - note.beat) * std::min(strength, 1.));
        const double length = std::min(note.length, clip.length - start);
        if (std::abs(note.beat - start) < 1.e-9 && std::abs(note.length - length) < 1.e-9)
            continue;
        note.beat = start;
        note.length = length;
        changed = true;
    }
    return changed;
}
} // namespace studio::midi
