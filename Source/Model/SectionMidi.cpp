#include "SectionMidi.h"
#include "SectionMarkers.h"
#include "MidiConductor.h"
#include <map>

namespace studio::sectionMidi
{
using namespace juce;
void write(MidiMessageSequence& sequence,const Session& s,std::int64_t start,std::int64_t end,int ppq)
{
    const SongSection* active=nullptr;
    std::map<std::int64_t,String> labels;
    for (const auto& mark:s.sections)
    {
        const auto tick=std::llround(mark.beat*ppq);
        if (tick<=start) active=&mark;
        else if (tick<end) labels[tick-start]=mark.name;
    }
    if (active) labels[0]=active->name;
    for (const auto& [tick,name]:labels)
        sequence.addEvent(MidiMessage::textMetaEvent(6,name),double(tick));
}
Result read(const MidiFile& file,Session& s)
{
    if (!s.sections.empty() || file.getNumTracks()==0) return Result::ok();
    const ConductorMap clock(s);
    const int division=file.getTimeFormat();
    const double smpte=midiClock::secondsPerSmpteTick(short(division));
    if (division==0 || (division<0 && smpte<=0.)) return Result::fail("Invalid MIDI time division.");
    std::map<double,String> labels;
    for(const auto* event:*file.getTrack(0))
    {
        const auto& message=event->message;
        if (!message.isTextMetaEvent() || message.getMetaEventType()!=6) continue;
        if (message.getMetaEventLength()>1024) return Result::fail("A MIDI section name is too long.");
        const auto name=message.getTextFromTextMetaEvent().trim();
        if (name.isEmpty())continue;
        const auto tick=message.getTimeStamp();
        const auto beat=division>0 ? tick/division : clock.secondsToBeat(tick*smpte);
        if (!std::isfinite(beat) || beat<0. || beat>=clock.barStart(maxProjectBars))
            return Result::fail("A MIDI section falls outside the supported project length.");
        if (auto it=labels.find(beat); it!=labels.end())
        {
            if(it->second!=name)it->second+=" / "+name;
            if(it->second.length()>160)return Result::fail("A MIDI section name exceeds 160 characters.");
        }
        else labels.emplace(beat,name);
        if (labels.size()>sectionMarkers::maxSections) return Result::fail("The MIDI file contains too many sections.");
    }
    if(labels.empty())return Result::ok();
    labels.emplace(0.,"Intro");
    static constexpr uint32 colours[]{0xff5bd7b9,0xffbba6ed,0xffe4ac71,0xff75b7e0};
    for (auto& [beat,name]:labels)
    {
        SongSection mark;mark.name=name;mark.beat=beat;mark.colour=Colour(colours[s.sections.size()%4]);
        s.sections.push_back(std::move(mark));
    }
    s.bars=jmax(s.bars,clock.barAt(s.sections.back().beat)+1);
    return sectionMarkers::validate(s);
}
}
