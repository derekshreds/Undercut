#include "Conductor.h"
#include <algorithm>
#include <cmath>
namespace studio
{
namespace
{
double barLength(const MeterEvent &m) noexcept
{
    return 4. * m.numerator / m.denominator;
}
bool validBpm(double bpm)
{
    return std::isfinite(bpm) && bpm >= minimumTempo && bpm <= maximumTempo;
}
} // namespace
juce::Result validateConductor(const Session &s)
{
    if (!validBpm(s.bpm))
        return juce::Result::fail("Tempo must be between 4 and 999 BPM.");
    if (!validMeter(s.initialNumerator, s.initialDenominator))
        return juce::Result::fail("Invalid initial time signature.");
    double previous = -1.;
    for (const auto &p : s.tempos)
    {
        if (!std::isfinite(p.beat) || p.beat < 0 || p.beat > maxProjectQuarterNotes || p.beat <= previous ||
            !validBpm(p.bpm) || (p.incomingBpm != 0. && !validBpm(p.incomingBpm)) || (p.beat == 0 && (p.bpm != s.bpm || p.incomingBpm != 0.)))
            return juce::Result::fail("Tempo events need unique ascending positions and valid BPM values.");
        previous = p.beat;
    }
    int priorBar = -1;
    double nominal = 4. * s.initialNumerator / s.initialDenominator;
    for (const auto &m : s.meters)
    {
        if (m.bar <= priorBar || m.bar >= maxProjectBars || !validMeter(m.numerator, m.denominator) ||
            (!std::isfinite(m.precedingBarBeats) || m.precedingBarBeats < 0 ||
             m.precedingBarBeats > nominal || (m.bar == 0 && m.precedingBarBeats != 0)) ||
            (m.bar == 0 && (m.numerator != s.initialNumerator || m.denominator != s.initialDenominator)))
            return juce::Result::fail(
                "Time signatures need unique ascending bar numbers and a supported meter.");
        priorBar = m.bar;
        nominal = barLength(m);
    }
    return juce::Result::ok();
}
juce::var conductorSettings(const Session &s)
{
    using namespace juce;
    auto root = std::make_unique<DynamicObject>();
    root->setProperty("numerator", s.initialNumerator);
    root->setProperty("denominator", s.initialDenominator);
    Array<var> tempos, meters;
    for (const auto &p : s.tempos)
    {
        auto item = std::make_unique<DynamicObject>();
        item->setProperty("beat", p.beat);
        item->setProperty("bpm", p.bpm);
        if (p.incomingBpm > 0.) item->setProperty("incomingBpm",p.incomingBpm);
        if (p.rampToNext)
            item->setProperty("rampToNext", true);
        tempos.add(var(item.release()));
    }
    for (const auto &m : s.meters)
    {
        auto item = std::make_unique<DynamicObject>();
        item->setProperty("bar", m.bar);
        item->setProperty("numerator", m.numerator);
        item->setProperty("denominator", m.denominator);
        if (m.precedingBarBeats > 0)
            item->setProperty("precedingBarBeats", m.precedingBarBeats);
        meters.add(var(item.release()));
    }
    root->setProperty("tempos", tempos);
    root->setProperty("meters", meters);
    return var(root.release());
}
juce::Result readConductorSettings(const juce::var &v, Session &s)
{
    using namespace juce;
    if (!v.isObject() || !v["tempos"].isArray() || !v["meters"].isArray())
        return Result::fail("Invalid conductor map.");
    auto isInt = [](const var &n) { return n.isInt() || n.isInt64(); };
    auto numeric = [&](const var &n) { return isInt(n) || n.isDouble(); };
    if (!isInt(v["numerator"]) || !isInt(v["denominator"]))
        return Result::fail("Invalid time signature.");
    s.initialNumerator = int(v["numerator"]);
    s.initialDenominator = int(v["denominator"]);
    s.tempos.clear();
    s.meters.clear();
    for (const auto &p : *v["tempos"].getArray())
    {
        if (!p.isObject() || !numeric(p["beat"]) || !numeric(p["bpm"]))
            return Result::fail("Invalid tempo event.");
        if (p.getDynamicObject()->hasProperty("rampToNext") && !p["rampToNext"].isBool())
            return Result::fail("Invalid tempo transition.");
        if (p.getDynamicObject()->hasProperty("incomingBpm") && !numeric(p["incomingBpm"]))
            return Result::fail("Invalid incoming tempo endpoint.");
        s.tempos.push_back({double(p["beat"]), double(p["bpm"]), bool(p.getProperty("rampToNext", false)),
                            double(p.getProperty("incomingBpm", 0.))});
    }
    for (const auto &m : *v["meters"].getArray())
    {
        if (!m.isObject() || !isInt(m["bar"]) || !isInt(m["numerator"]) || !isInt(m["denominator"]))
            return Result::fail("Invalid meter event.");
        if (m.getDynamicObject()->hasProperty("precedingBarBeats") && !numeric(m["precedingBarBeats"]))
            return Result::fail("Invalid partial-bar duration.");
        s.meters.push_back({int(m["bar"]), int(m["numerator"]), int(m["denominator"]),
                            double(m.getProperty("precedingBarBeats", 0.))});
    }
    return validateConductor(s);
}
ConductorMap::ConductorMap(const Session &s)
    : ConductorMap(s.bpm, s.initialNumerator, s.initialDenominator, s.tempos, s.meters)
{
}

void reprojectTimeLockedClips(Session &s, const ConductorMap &oldMap)
{
    const ConductorMap next(s);
    // Marker positions stay in quarter notes. Include the bar starting at an exact boundary as well,
    // since a marker at the arrangement end would create an empty final section.
    if(!s.sections.empty())s.bars=std::max(s.bars,next.barAt(s.sections.back().beat)+1);
    for (auto &t : s.tracks)
        for (auto &clip : t.clips)
        {
            if (t.type == "audio" && clip.timeLocked && !clip.elastic.enabled)
            {
                const double start = oldMap.beatToSeconds(clip.beat),
                             end = oldMap.beatToSeconds(clip.beat + clip.length);
                const double oldHead=clip.beat;
                clip.beat = next.secondsToBeat(start);
                for(auto* fade:{&clip.gain.fadeIn,&clip.gain.fadeOut})if(fade->timeline && fade->end>fade->start)
                {
                    auto project=[&](double material){
                        const double beat=oldHead+(material-clip.gain.viewStart);
                        // A linked fade shares score positions with its mate, including a musical-time mate.
                        // A detached fade on an elapsed-time-locked clip follows its original wall time.
                        const double moved=fade->pairId.isEmpty()?next.secondsToBeat(oldMap.beatToSeconds(beat)):beat;
                        return clip.gain.viewStart+(moved-clip.beat);
                    };
                    fade->start=project(fade->start);fade->end=project(fade->end);
                }
                clip.length = next.secondsToBeat(end) - clip.beat;
            }
            s.bars = std::max(s.bars, next.barsForEnd(clip.beat + clip.length));
        }
}

} // namespace studio
