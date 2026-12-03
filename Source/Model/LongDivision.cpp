#include "LongDivision.h"
#include "FactorySound.h"
#include "MidiFiles.h"
#include "ProductionNotes.h"
#include "ChannelRack.h"
#include <DivisionAssets.h>
#include <array>

namespace studio
{
namespace
{
using namespace juce;
using factorySound::patch;
constexpr double tempo=124., quarter=60./tempo;
const char* const titles[]{"Trace","Slipstream","Open water","Suspension","Pressure","Long division","Shoreline"};
constexpr int starts[]{0,8,24,40,56,64,88,96};
constexpr uint32 pigments[]{0xff67c7be,0xff868fdd,0xff69cde4,0xffbd91cd,0xffe9b075,0xffb4a1f3,0xff80b8a5};
struct Harmony {int root;std::array<int,4> chord;};
constexpr Harmony changes[]{
    {30,{57,61,64,68}}, {26,{54,57,61,64}}, {33,{57,59,61,64}}, {28,{56,59,61,64}},
    {35,{54,57,61,62}}, {26,{57,61,62,66}}, {30,{57,61,64,69}}, {28,{56,59,64,66}}
};
constexpr std::array<int,18> pianoNotes{49,52,54,56,57,59,60,61,62,64,65,66,68,69,71,73,76,78};
Track channel(const char* kind,const char* name,uint32 colour,float gain)
{
    auto t=makeTrack(kind,name,0);t.colour=Colour(colour);t.gain=gain;return t;
}
Clip phrase(int section)
{
    Clip c;c.name=titles[section];c.beat=starts[section]*4.;c.length=(starts[section+1]-starts[section])*4.;return c;
}
void note(Clip& c,int key,double time,double length,float touch)
{
    if(time<0. || time>=c.length)return;
    c.notes.push_back({key,time,std::min(length,c.length-time),touch});
}
void hit(Track& t,const String& source,double beat,double seconds,float trim=0.f,double fadeOut=0.)
{
    Clip c;c.name=source;c.file="Sources/Audio/Long Division/"+source+".flac";
    c.beat=beat;c.length=seconds/quarter;c.gain.trimDb=trim;
    if(fadeOut>0.){c.gain.fadeOut.start=std::max(0.,seconds-fadeOut);c.gain.fadeOut.end=seconds;}
    t.clips.push_back(std::move(c));
}
void playPiano(Track& keys,Clip& score,int key,double at,double duration,float touch)
{
    if(std::find(pianoNotes.begin(),pianoNotes.end(),key)==pianoNotes.end())return;
    note(score,key,at,duration,touch);
    const auto seconds=std::min(3.8,duration*quarter+.19);
    hit(keys,"Felt "+String(key),score.beat+at,seconds,Decibels::gainToDecibels(touch),std::min(.25,seconds*.40));
}
void setSound(Track& t,PluginSlot sound){t.instrument=sound.identifier;t.instrumentPlugin=std::move(sound);}
void synths(Track& saw,Track& pulse,Track& low,Track& lead)
{
    setSound(saw,patch("vector","Club / Horizon Stack"));
    setSound(pulse,patch("vector","Club / Dotted Current"));
    setSound(low,patch("vector","Club / Slip Bass"));
    setSound(lead,patch("vector","Club / Skyline"));
}
void chordHit(Clip& into,const Harmony& h,double at,double length,float velocity,int high,bool rolled)
{
    for(int i=0;i<4;++i)
    {
        const double offset=rolled?.002*i:0.;
        note(into,h.chord[size_t(i)]+(high && i==3?12:0),at+offset,length-offset,velocity+.018f*i);
    }
}
void scoreBar(int section,int bar,Clip& saw,Clip& pulse,Clip& bass,Clip& lead,Track& felt,Clip& notation)
{
    const int local=bar-starts[section],cycle=local%8;const double at=local*4.;
    const auto& h=changes[(bar/2)%8];const bool main=section==2 || section==5;
    const bool voidBar=bar==39 || bar==63;
    if(section==3 || section==0 || section==4 || (section==6 && local>3))
    {
        if(!(local%2))for(int i=0;i<4;++i)
            playPiano(felt,notation,h.chord[size_t(i)],at+.012*i,section==3?3.9:2.54,.52f+.057f*i);
        if(section==3 || (section==0 && local<4))
        {
            if(local%2){playPiano(felt,notation,h.chord[2]+(h.chord[2]==62?0:12),at+.74,.56,.56f);playPiano(felt,notation,h.chord[1],at+2.46,1.12,.50f);}
            else playPiano(felt,notation,h.chord[3],at+2.72,.82,.46f);
        }
    }
    if(main || section==1 || section==4 || (section==0 && local>=4) || (section==6 && local<4))
    {
        // A sustained answer after the shorter stabs lets the detuned voices bloom into the held harmony.
        const bool wide=section==5 && local>=8 && local<16;
        if(voidBar)chordHit(saw,h,at,1.25,.66f,0,false);
        else if(local%4==3)chordHit(saw,h,at,3.625,.68f,wide,false);
        else if(local%2==0)
        {
            chordHit(saw,h,at,2.375,.70f,wide,false);
            chordHit(saw,h,at+2.5,1.25,.62f,wide,false);
        }
        else
        {
            chordHit(saw,h,at,1.375,.66f,wide,false);
            chordHit(saw,h,at+1.5,2.25,.64f,wide,false);
        }
    }
    if(section!=6 || local<5)
    {
        const auto& v=h.chord;
        if(!voidBar){
            if(!main || local%2==0)note(pulse,v[1],at+.5,.25,.64f);
            if(!main || local%2!=0)note(pulse,v[3],at+1.5,.375,.68f);
            if(!main || local%2==0)note(pulse,v[2],at+2.5,.25,.58f);
            if(local%2!=0 && section!=3)note(pulse,v[0]+12,at+3.5,.1875,.54f);
        }
    }
    if(main || section==1 || (section==0&&local>=4) || section==4 || (section==6&&local<6))
    {
        const int r=h.root;
        if(!voidBar){
            note(bass,r,at+.25,.50,.96f);
            if(local%2){note(bass,r,at+1.,.3125,.80f);note(bass,r+12,at+1.5,.25,.72f);}
            else{note(bass,r,at+1.25,.50,.89f);}
            note(bass,r,at+2.25,cycle==5?.3125:.625,.96f);
            if(cycle==3 || cycle==7){note(bass,r+7,at+3.,.25,.78f);note(bass,changes[((bar+1)/2)%8].root-2,at+3.5,.375,.80f);}
            else{note(bass,r+((section==5 && local%3==1)?12:0),at+3.25,.4375,.83f);}
        }else note(bass,r,at+.25,.875,.94f);
    }
    if(main || (section==3 && local<8) || (section==4 && local<6))
    {
        // One eight-bar melody, varied on the return. The empty bars and delayed answers are part of the riff.
        const bool answer=section==5 && local>=8;
        switch(cycle){
        case 0: note(lead,73,at+.5,2.125,.83f);note(lead,71,at+3.25,.52,.65f);break;
        case 1: note(lead,69,at,2.75,.76f);break;
        case 2: note(lead,68,at+.75,1.49,.79f);note(lead,66,at+2.75,.90,.66f);break;
        case 3: note(lead,answer?73:64,at,2.75,.76f);break;
        case 4: note(lead,answer?76:73,at+.50,1.76,.83f);note(lead,71,at+3.25,.50,.68f);break;
        case 5: note(lead,69,at,2.125,.74f);note(lead,68,at+3.,.75,.64f);break;
        case 6: note(lead,answer?71:66,at+.5,2.75,.82f);break;
        default: if(answer)note(lead,68,at+.75,1.375,.70f);break;
        }
    }
}
void drumsBar(int section,int bar,Track& kick,Track& claps,Track& hats,Track& shuffle,Track& swell)
{
    const int local=bar-starts[section];const double at=bar*4.;
    const bool four=(section!=3 && (section!=0 || local>=4) && (section!=6 || local<6));
    const bool voidBar=bar==39 || bar==63 || bar==87;
    if(four)for(int b=0;b<4;++b)if(!voidBar || b<2)
        hit(kick,"Foundation kick",at+b,.42,b==0?0.f:b==3?-.65f:-.3f);
    if(four && (section!=4 || local<4))for(int beat:{1,3})if(!voidBar || beat==1)
        hit(claps,bar%4==3?"Clap B":"Clap A",at+beat+.011+(bar%3)*.002,.43,beat==1?-1.8f:-.5f);
    if((section==2 || section==5) && local%8==6)hit(claps,"Clap B",at+3.76,.13,-12,.05);
    if(section==4 && local>=4){
        const double spacing=local<6?.5:.25;
        for(double x=0;x<(local==7?2.0:4.0);x+=spacing)hit(claps,"Clap B",at+x,.12,-12.f+float(local-4)*1.6f+float(x)*.35f,.037);
    }
    if(section!=3 && (section!=6||local<7)){
        for(int b=0;b<4;++b)if(!voidBar || b<2){
            const bool open=(section==2 || section==5 || (section==1&&local>=8)) && (b%2==1 || local%4>=2);
            hit(hats,open?"Open hat":b%2?"Loose hat":"Close hat A",at+b+.506+(b%2)*.003,open?.25:.115,b==3?-.4f:-2.3f,open?.068:.025);
        }
    }
    if((section==1&&local>=4)||section==2||section==5||(section==4&&local<7)){
        for(int i=0;i<8;++i)if(!voidBar || i<4){
            const bool down=i%2==0;hit(shuffle,down?"Shaker down":"Shaker up",at+i*.5+(down?.008:.034),down?.135:.10,down?-5.f:-8.f);
            if((i==3||i==7)&&bar%4==2)hit(shuffle,"Tambourine",at+i*.5+.253,.17,-9.f,.04);
        }
    }
    if(bar==7 || bar==23 || bar==55 || bar==63 || bar==87)hit(swell,"Cymbal rise",at-2.,6.*quarter,bar==63?-1.f:-4.f,.12);
}
}

juce::Result makeLongDivision(const juce::File& folder,Session& out)
{
    using namespace juce;
    if(folder.exists() && (!folder.isDirectory() || folder.getNumberOfChildFiles(File::findFilesAndDirectories)))
        return Result::fail("Choose a new folder for Long Division.");
    Session s;s.folder=folder;s.name="Long Division";s.bpm=tempo;s.bars=96;s.songEnd=384;s.loopStart=256;s.loopEnd=320;s.master=.97f;s.exportTailSeconds=3.0;s.measureMixdown=true;
    if(auto r=createLayout(folder);r.failed())return r;
    MemoryInputStream input(DivisionAssets::LongDivisionAssets_zip,size_t(DivisionAssets::LongDivisionAssets_zipSize),false);
    ZipFile samples(input);if(auto r=samples.uncompressTo(folder,false);r.failed())return r;
    auto saw=channel("midi","Horizon saws",0xff78cdd0,.97f),bass=channel("midi","Slip bass",0xff83d199,1.92f),pulse=channel("midi","Dotted current",0xffa198ed,.65f);
    auto lead=channel("midi","Skyline lead",0xffec9baf,.72f);
    auto keys=channel("audio","Close piano",0xffcfb198,.42f),kick=channel("audio","Foundation kick",0xffe79b7c,.83f);
    auto claps=channel("audio","Room claps",0xffd092ac,.51f),hats=channel("audio","Loose alloy",0xff8bbad9,.30f);
    auto shuffle=channel("audio","Hand percussion",0xffb1b475,.28f),swell=channel("audio","Bowed air",0xff9eabd7,.34f);
    auto drums=channel("group","Drum bus",0xffce9679,.66f),music=channel("group","Chord bus",0xff99c7d4,1.68f);
    auto sub=channel("group","Bass bus",0xff85c199,2.05f),room=channel("return","Velvet room",0xffbda2c9,1.24f);
    auto notation=makeTrack("midi","Piano performance",0);
    synths(saw,pulse,bass,lead);
    for(int k=0;k<7;++k){
        SongSection mark;mark.name=titles[k];mark.beat=starts[k]*4.;mark.colour=Colour(pigments[k]);s.sections.push_back(mark);
        auto sc=phrase(k),bc=phrase(k),pc=phrase(k),lc=phrase(k),nc=phrase(k);
        for(int bar=starts[k];bar<starts[k+1];++bar){scoreBar(k,bar,sc,pc,bc,lc,keys,nc);drumsBar(k,bar,kick,claps,hats,shuffle,swell);}
        for(auto item:{std::pair<Track*,Clip*>{&saw,&sc},{&bass,&bc},{&pulse,&pc},{&lead,&lc},{&notation,&nc}})
            if(!item.second->notes.empty())item.first->clips.push_back(std::move(*item.second));
    }
    for(auto* t:{&kick,&claps,&hats,&shuffle,&swell})t->outputId=drums.id;
    for(auto* t:{&saw,&pulse,&lead,&keys})t->outputId=music.id;
    bass.outputId=sub.id;pulse.pan=-.15f;shuffle.pan=.24f;hats.pan=-.13f;
    saw.inserts={patch("eq","",{{"bass",-13},{"bassHz",190},{"mid",-2.1f},{"midHz",540},{"q",.82f},{"air",1.4f},{"airHz",6900}})};
    saw.postFx={patch("parallax","Master / Air and space")};
    lead.inserts={patch("eq","",{{"bass",-10},{"bassHz",260},{"mid",1.4f},{"midHz",2400}})};
    keys.inserts={patch("eq","",{{"bass",-6},{"bassHz",197},{"air",-2},{"airHz",7400}})};
    music.inserts={patch("compressor","",{{"threshold",-22},{"ratio",4.4f},{"attack",1.3f},{"release",153},{"mix",72}})};music.inserts.front().sidechainTrackId=kick.id;
    sub.inserts={patch("compressor","",{{"threshold",-23},{"ratio",5.4f},{"attack",1.f},{"release",112},{"mix",82}})};sub.inserts.front().sidechainTrackId=kick.id;
    drums.inserts={patch("compressor","",{{"threshold",-12},{"ratio",1.7f},{"attack",22},{"release",98},{"mix",55}})};
    room.inserts={patch("reverb","Velvet hall")};
    saw.sends.push_back({room.id,.12f,false,true,{{0,.15f},{95,.25f},{96,.11f},{157,.15f},{159,.48f},{160,.22f},{254,.48f},{256,.08f},{350,.19f},{379,.41f}}});
    keys.sends.push_back({room.id,.24f,false,true});lead.sends.push_back({room.id,.17f,false,true});claps.sends.push_back({room.id,.065f,false,true});
    using factorySound::lane;
    bool ok=lane(saw,saw.instrumentPlugin,"cutoff",{{0,380},{31,840},{32,620},{60,1540},{88,2240},{95,6900,Interpolation::bezier,.2f,.93f},{96,2850},{120,4400},{143,3100},{157,6500},{160,580},{215,930},{224,650},{239,1620},{249,3500},{254,10800},{255.5,1170,Interpolation::hold},{256,4600},{282,7100},{300,4150},{316,8200},{322,3200},{349,6450},{352,1430},{379,380}});
    ok&=lane(saw,saw.instrumentPlugin,"oscADetune",{{0,11},{92,19},{158,24},{161,12},{250,16},{256,24},{316,18},{348,23},{382,11}});
    ok&=lane(pulse,pulse.instrumentPlugin,"cutoff",{{0,315},{30,910},{66,640},{92,2300},{96,1250},{152,2750},{160,760},{198,1510},{222,555},{252,3350},{256,1610},{317,2460},{354,880},{382,420}});
    ok&=lane(bass,bass.instrumentPlugin,"cutoff",{{0,120},{34,205},{90,385},{96,265},{152,430},{160,135},{235,180},{253,650},{256,295},{316,455},{349,290},{376,145}});
    ok&=lane(lead,lead.instrumentPlugin,"cutoff",{{0,750},{96,1690},{140,2850},{157,3500},{160,780},{190,1380},{220,870},{250,2700},{256,2850},{302,3980},{345,2150},{360,950}});
    if(!ok)return Result::fail("Could not bind the Long Division synth automation.");
    s.masterInserts={patch("compressor","",{{"threshold",-11},{"ratio",1.45f},{"attack",26},{"release",140},{"mix",50}})};
    s.masterPostFx={patch("limiter","",{{"drive",4.2f},{"ceiling",-1.f},{"truePeak",1},{"release",118},{"hold",5}})};
    s.tracks={std::move(saw),std::move(bass),std::move(pulse),std::move(lead),std::move(keys),std::move(kick),std::move(claps),std::move(hats),std::move(shuffle),std::move(swell),std::move(drums),std::move(music),std::move(sub),std::move(room)};
    for(const auto& t:s.tracks){
        if(t.type=="midi" && t.instrumentPlugin.state.isEmpty())return Result::fail("Missing patch on "+t.name);
        for(const auto& fx:t.inserts)if(fx.state.isEmpty())return Result::fail("Missing insert on "+t.name);
    }
    SectionOrder edit;edit.name="Club cut";for(int i:{0,1,2,3,4,5,5,6})edit.sections.push_back(s.sections[size_t(i)].id);s.sectionOrders.push_back(std::move(edit));
    const auto midi=folder.getChildFile("Sources/MIDI");
    if(auto r=exportMidiArrangement(s,midi.getChildFile("Long Division - synth score.mid"));r.failed())return r;
    auto score=s;score.tracks={std::move(notation)};
    if(auto r=exportMidi(score,0,midi.getChildFile("Long Division - piano.mid"));r.failed())return r;
    if(auto r=productionNotes::publish(s,
        "A 96-bar progressive house record in F-sharp minor at 124 BPM. Follow the bass pocket, the widening saw chords and the recorded piano through the breakdown and return.",{
        {"A pocket between the kicks","Listen to the kick on each beat, then follow the bass as it enters just over a sixteenth later. Its second bar answers with a short octave. In the piano roll, shorten one pickup and compare the space before the next kick.",9,12,{"Foundation kick","Slip bass"},"Slip bass",-1,"cutoff"},
        {"Twelve saws, one chord","Horizon saws pairs an eight-voice bank with a more tightly tuned four-voice bank at the same octave. The added ninths share notes between adjacent chords. Follow cutoff through the rise; the width comes from the detuned upper notes while the low end stays in the bass track.",23,28,{"Horizon saws","Slip bass","Foundation kick"},"Horizon saws",-1,"cutoff"},
        {"A delay that answers the player","The two-note figure leaves gaps for the dotted-eighth echo. Listen for the unplayed response after the longer note, then open Dotted current to compare its delay time with the spacing of the MIDI.",29,32,{"Dotted current","Horizon saws","Room claps"},"Dotted current",-1,"cutoff"},
        {"Make the room audible","The breakdown trades drum weight for the hammer and string sound of a recorded grand. The upper notes arrive a few milliseconds apart and decay into Velvet room. Compare the beginning of the breakdown with the return eight bars later.",41,48,{"Close piano","Dotted current","Skyline lead"},"Close piano",0,{}},
        {"The opening before the return","Follow the cutoff climb, snare subdivisions and cymbal swell in the last two bars. The final gap gives the next kick a clean attack. The bass and chord compressors receive that kick independently.",61,66,{"Horizon saws","Foundation kick","Room claps","Bowed air","Slip bass"},"Chord bus",0,"release"},
        {"Keep the lift, change the voicing","During the second eight bars of the return, the top note of the chord moves up an octave and the lead answers higher. Listen to the movement in detune and the widening upper band, then switch back to the complete mix.",73,80,{"Horizon saws","Skyline lead","Slip bass","Foundation kick"},"Horizon saws",-1,"oscADetune"}
    });r.failed())return r;
    if(auto r=saveSession(s);r.failed())return r;
    out=std::move(s);return Result::ok();
}
}
