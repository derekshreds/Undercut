#include "Counterweight.h"
#include "CounterweightKit.h"
#include "FactorySound.h"
#include "MidiFiles.h"
#include "ChannelRack.h"
#include "ProductionNotes.h"
#include "VectorModulation.h"
#include <array>
#include <cmath>

namespace studio
{
namespace
{
using namespace juce;
using factorySound::patch;
constexpr double bpm=126.,beatSeconds=60./bpm;
struct Section {const char* name;int bars;uint32 colour;};
constexpr Section form[]{{"Contact",8,0xff70cabb},{"Gravity",16,0xffdbaf7d},{"Subtract",8,0xff9ebbe3},
                         {"Undertow",16,0xff8c9add},{"Suspended",16,0xffba98ba},{"Windup",8,0xffe6a273},
                         {"Counterweight",24,0xffa99ced},{"Runout",8,0xff89beb0}};
struct Change {int bass;std::array<int,3> notes;int top;};
// A pedal-based opening gives way to Fmaj7, Dm9 and an E-sus turnaround.
constexpr Change harmony[]{{33,{57,60,64},71},{33,{55,59,64},69},{29,{57,60,64},67},{28,{55,60,64},67},
                           {38,{57,60,65},69},{29,{57,60,64},71},{31,{55,59,62},69},{28,{56,59,64},69}};
struct Event {int step,gate,degree,velocity;};
// Two-bar bass phrases. Sixteen steps to the bar. A long answer is as important as the attack before it.
constexpr Event pocket[]{{2,3,0,119},{6,2,0,96},{9,3,0,115},{14,1,7,75},
                         {18,4,0,117},{23,1,12,77},{26,3,0,111},{30,1,-2,87}};
constexpr Event push[]{{2,5,0,121},{9,2,0,109},{12,2,7,89},{15,1,0,77},
                       {18,3,0,118},{22,2,0,99},{26,2,0,109},{29,2,12,87}};
constexpr Event drag[]{{2,2,0,115},{5,2,0,91},{10,4,0,121},{15,1,-2,76},
                       {18,5,0,121},{25,2,0,104},{28,1,7,77},{30,2,0,98}};
constexpr Event spare[]{{2,5,0,118},{10,4,0,111},{18,5,0,118},{26,3,0,110}};
constexpr Event turnaround[]{{2,4,0,120},{8,1,12,73},{10,3,0,115},{14,1,7,85},
                             {18,3,0,120},{22,2,0,106},{25,2,3,98},{28,2,2,91},{30,2,-1,83}};
// The saw hook rises a fifth, hangs, then answers a minor third lower. Save the high voice for the last return.
constexpr Event question[]{{0,3,0,98},{6,5,7,115},{12,2,5,82},{16,5,3,103},{26,4,0,97}};
constexpr Event answer[]{{2,4,0,91},{8,5,3,107},{16,3,5,96},{22,4,2,101},{28,3,0,87}};
constexpr Event release[]{{0,5,0,103},{6,6,7,120},{16,6,10,110},{24,3,7,96},{28,3,5,90}};
constexpr Event fragment[]{{0,3,0,90},{6,5,7,102},{24,4,3,88}};
template<size_t N>
void bassPhrase(Clip& c,const Event(&events)[N],int local,const Change& h,int variant,bool stopEarly)
{
    for(const auto& e:events){
        if(stopEarly && e.step>=25)continue;
        const bool weak=(e.step&1) && e.velocity<105;
        const double pos=4.*local+e.step*.25+(weak?.024:0.);
        int key=h.bass+e.degree;
        if(e.step==30 && variant==3)key=h.bass+2;
        const double length=e.gate*.25-(e.gate==1?.045:.085);
        c.notes.push_back({key,pos,length,e.velocity/127.f});
        if(e.step==30 && variant==3){
            c.controls.push_back({MidiControlType::pitchBend,1,0,8192,pos});
            c.controls.push_back({MidiControlType::pitchBend,1,0,4720,pos+length*.71});
            c.controls.push_back({MidiControlType::pitchBend,1,0,8192,pos+length});
        }
    }
}
template<size_t N>
void leadPhrase(Clip& c,const Event(&events)[N],int local,int root,bool lift,bool rest)
{
    for(const auto& e:events){
        if(rest && e.step>=16)continue;
        const double at=4.*local+e.step*.25,len=e.gate*.25-.10;
        c.notes.push_back({root+e.degree,at,len,e.velocity/127.f});
        if(lift && (e.step==6 || e.step==16))c.notes.push_back({root+e.degree-12,at,len,.49f});
    }
}
Track make(const char* type,const char* name,uint32 colour,float level)
{
    auto t=makeTrack(type,name,0);t.colour=Colour(colour);t.gain=level;return t;
}
void sound(Track& t,PluginSlot slot){t.instrument=slot.identifier;t.instrumentPlugin=std::move(slot);}
PluginSlot openFifthsPatch()
{
    // Put the chord's core in the middle and let a slower unison layer spread around it.
    constexpr int layerB = vectorMod::targetCount;
    return patch("vector","Stack / Slow Bloom",{
        {"stackMix",50},{"stackDetune",18.7f},{"stackWidth",88},{"stackPhase",100},
        {"stackSub",1},{"stackPM",0},{"stackDrive",2.5f},
        {"oscAShape",0},{"oscALevel",70},{"oscAUnison",3},{"oscADetune",7.8f},
        {"oscAWidth",68},{"oscBLevel",0},{"layerALevel",91},{"layerBLevel",58},
        {"oscillatorBandwidth",1},
        {"oscCShape",0},{"oscCTune",0},{"oscCLevel",54},{"oscCUnison",5},
        {"oscCDetune",22.5f},{"oscCWidth",100},
        {"oscDShape",2},{"oscDTune",12},{"oscDLevel",28},{"oscDUnison",2},
        {"oscDDetune",4.5f},{"oscDWidth",79},
        {"layerBFilterMode",0},{"layerBCutoff",3650},{"layerBResonance",9},{"layerBEnvAmount",7},
        {"layerBAmpAttack",210},{"layerBAmpDecay",650},{"layerBAmpSustain",81},{"layerBAmpRelease",970},
        {"layerBFilterAttack",260},{"layerBFilterDecay",700},{"layerBFilterSustain",53},
        {"layerBFilterRelease",580},
        {"ampAttack",65},{"ampDecay",520},{"ampSustain",76},{"ampRelease",640},
        {"cutoff",2100},{"resonance",14},{"envAmount",12},{"filterAttack",147},
        {"filterDecay",880},{"filterSustain",41},{"filterRelease",480},
        {"lfoRate",.27f},{"lfoPitch",.1f},{"lfoFilter",.38f},{"voiceLfoRate",.39f},
        {"route1Source",vectorMod::lfo2},{"route1Target",layerB+vectorMod::pan},{"route1Depth",2.8f},
        {"route2Source",vectorMod::random},{"route2Target",layerB+vectorMod::finePitch},{"route2Depth",2.2f},
        {"route3Source",vectorMod::random},{"route3Target",layerB+vectorMod::pan},{"route3Depth",5.0f},
        {"route4Source",vectorMod::velocity},{"route4Target",vectorMod::cutoff},{"route4Depth",3.1f},
        {"delayTime",float(beatSeconds*750.)},{"delayMix",11},{"delayFeedback",18},{"output",-1.6f}
    });
}
void place(Track& t,const String& source,double at,double seconds,float db,double ramp=0.)
{
    Clip c;c.name=source;c.file="Sources/Audio/Counterweight/"+source+".wav";c.beat=at;c.length=seconds/beatSeconds;c.gain.trimDb=db;
    if(ramp>0.){c.gain.fadeOut.start=jmax(0.,seconds-ramp);c.gain.fadeOut.end=seconds;}
    t.clips.push_back(std::move(c));
}
void arrangeDrums(int sec,int local,int bar,int bars,Track& kick,Track& clap,Track& metal,Track& perc,Track& reverse)
{
    const auto at=4.*bar;const bool gap=local==bars-1 && (sec==2||sec==5||sec==6);
    const bool drums=sec!=4 && (sec!=5||local>=2) && (sec!=7||local<6);
    if(drums)for(int b=0;b<4;++b)if(!gap || b<2)place(kick,"Pneumatic",at+b,.43,b%2?-.6f:0.f);
    if(sec==4 && local>=4 && local<12)
    {
        // A low heartbeat holds the floor through the breakdown without bringing back the full kit.
        place(kick,"Pneumatic",at,.38,-13.f+float(local-4)*.38f,.045);
        place(kick,"Pneumatic",at+2.,.32,-14.5f+float(local-4)*.38f,.045);
        place(perc,"Hinge",at+1.5,.15,-12.f);
        if(local%2)place(perc,"Rim",at+3.5,.13,-10.f);
    }
    if(drums && (sec!=0||local>=2)){
        place(clap,local%4==1?"Palm B":"Palm A",at+1.,.415,-.9f);
        if(!gap)place(clap,local%2?"Palm A":"Palm B",at+3.,.425,0.f);
        if(local%8==6 && sec!=0)place(clap,"Palm B",at+3.755,.10,-13.5f,.035);
    }
    const bool hats=sec!=4 || local>=12;
    if(hats && !(sec==0&&local<2))for(int b=0;b<4;++b){
        if(gap&&b>=2)break;
        const bool open=(sec==1||sec==3||sec==6) && (b%2==1 || local%4==2);
        place(metal,open?(local%2?"Washer A":"Washer B"):(b%2?"Pedal B":"Pedal A"),
              at+b+.5,open?.24:.11,b==3?-1.8f:-3.6f,open?.065:.014);
        if(b==2 && (local%4==1||local%4==3) && sec!=4)place(perc,"Pedal B",at+2.78,.08,-10.4f,.014);
    }
    if(sec==1||sec==2||sec==3||sec==6||sec==7){
        if(local%2==0)place(perc,"Rim",at+1.775,.14,-5.8f);
        if(local%4==1){place(perc,"Hinge",at+.77,.12,-7);place(perc,"Rim",at+3.25,.13,-5);}
        if(local%4==3&&!gap)place(perc,"Hinge",at+3.77,.10,-7);
    }
    if(sec==5 && local>=4){
        const double step=local>=6?.25:.5;
        for(double x=0;x<(gap?2.:4.);x+=step)place(perc,"Palm B",at+x,.085,-17.f+float(local-4)*2.f+float(x)*.6f,.022);
    }
    if(local==bars-1 && sec!=7)place(reverse,"Reverse flywheel",at,4.*beatSeconds,sec==5?-1.0f:-5.f,.010);
}
}
juce::Result makeCounterweight(const juce::File& folder,Session& result)
{
    using namespace juce;
    if(folder.exists()&&(!folder.isDirectory()||folder.getNumberOfChildFiles(File::findFilesAndDirectories)>0))return Result::fail("Choose an empty folder for Counterweight.");
    Session s;s.name="Counterweight";s.folder=folder;s.bpm=bpm;s.bars=104;s.songEnd=416;s.loopStart=288;s.loopEnd=352;s.exportTailSeconds=2.7;s.master=.96f;
    if(auto r=createLayout(folder);r.failed())return r;const auto dir=folder.getChildFile("Sources/Audio/Counterweight");
    if(auto r=counterweight::printKit(dir);r.failed())return r;
    auto bass=make("midi","Counterweight bass",0xff7ad5a7,1.45f),hook=make("midi","Flywheel saw",0xff66d3c3,.88f);
    auto bloom=make("midi","Open fifths",0xffa695da,.39f),kick=make("audio","Pneumatic kick",0xffebaa80,.70f);
    auto clap=make("audio","Palms",0xffbb97b9,.52f),metal=make("audio","Washers",0xff96bed0,.26f);
    auto perc=make("audio","Hinges",0xffd5968d,.24f),reverse=make("audio","Reverse print",0xff919ac9,.36f);
    auto drumBus=make("group","Rhythm",0xffdaa082,.84f),music=make("group","Saw bus",0xff71cfbc,1.25f);
    auto bassBus=make("group","Low end",0xff88cda3,1.4f),room=make("return","Dark room",0xffb69bca,.71f);
    sound(hook,patch("vector","Stack / Aurora Ceiling",{{"cutoff",1700},{"ampAttack",5},{"ampRelease",103},{"delayTime",float(beatSeconds*750.)},{"delayMix",9},{"delayFeedback",24}}));
    sound(bass,patch("vector","Stack / Rubber Relay",{{"cutoff",235},{"ampRelease",45},{"delayMix",0}}));
    sound(bloom,openFifthsPatch());
    if(hook.instrumentPlugin.state.isEmpty()||bass.instrumentPlugin.state.isEmpty()||bloom.instrumentPlugin.state.isEmpty())return Result::fail("Missing the Stack voice programs.");
    if(auto r=counterweight::printSawReturn(dir,bloom.instrumentPlugin.state);r.failed())return r;
    std::vector<Point> bassFilter{{0,230}},bassPm{{0,21}},hookFilter{{0,1380}},openFilter{{0,2100}},drive{{0,7}};
    std::vector<Point> openAirFilter{{0,3650}};
    std::vector<Point> hookRoom{{0,.09f}};
    int from=0;
    for(int sec=0;sec<int(std::size(form));++sec){
        const auto& part=form[sec];
        SongSection m;m.name=part.name;m.beat=from*4.;m.colour=Colour(part.colour);s.sections.push_back(m);
        Clip b,h,p;for(auto* c:{&b,&h,&p}){c->beat=from*4.;c->length=part.bars*4.;c->name=part.name;}
        for(int local=0;local<part.bars;++local){
            const int bar=from+local;arrangeDrums(sec,local,bar,part.bars,kick,clap,metal,perc,reverse);
            if(local%2)continue;
            const int pair=local/2,phase=pair%4;
            const int chordIndex=sec==0||sec==2?phase==3?1:0:sec==6?(pair+4)%8:pair%8;
            const auto& chord=harmony[chordIndex];
            const bool space=local+2==part.bars && (sec==2||sec==5||sec==6);
            if(sec!=4 && (sec!=5||local>=2) && (sec!=7 || local<6)){
                if(space)bassPhrase(b,spare,local,chord,phase,true);
                else if(sec==2||sec==7)bassPhrase(b,spare,local,chord,phase,false);
                else if(phase==3)bassPhrase(b,turnaround,local,chord,phase,false);
                else if(sec==6&&phase==2)bassPhrase(b,drag,local,chord,phase,false);
                else if(phase==1)bassPhrase(b,push,local,chord,phase,false);
                else bassPhrase(b,pocket,local,chord,phase,false);
            }
            // Keep the pitch contour while changing its answer. The kick and bass have the second half of each fourth pair to themselves.
            if(sec==0 || sec==1 || sec==3 || sec==6){
                const int base=57; // Keep the A-minor hook intact over the changing bass pedal.
                if(sec==0||phase==3)leadPhrase(h,fragment,local,base,false,phase==3);
                else if(sec==6 && phase==2)leadPhrase(h,release,local,base,true,false);
                else if(phase==1)leadPhrase(h,answer,local,base,sec==6,false);
                else leadPhrase(h,question,local,base,sec==6,false);
            }else if(sec==4){
                // The contour stretches into a six-quarter phrase; hold the space after its answer.
                const double at=4.*local;
                if(phase==0){h.notes.push_back({64,at+.5,2.75,.71f});h.notes.push_back({60,at+4.,1.75,.59f});}
                else if(phase==1)h.notes.push_back({57,at+1.5,3.,.68f});
                else if(phase==2){h.notes.push_back({62,at,2.5,.68f});h.notes.push_back({60,at+3.,2.,.59f});}
                else h.notes.push_back({59,at+.5,3.25,.62f});
            }
            else if(sec==5 && local<6)leadPhrase(h,fragment,local,57,false,true);
            if(sec==3||sec==4||sec==5||(sec==6&&local>=8&&local<16)){
                for(size_t i=0;i<chord.notes.size();++i)
                {
                    const int pitch=chord.notes[i];const double pos=4.*local;
                    if(sec==4)
                    {
                        // Sustain common notes across the harmony. Only the moving inner voice gets a new attack.
                        const auto& following=harmony[(pair+1)%8].notes;
                        const bool tied=local+2<part.bars && std::find(following.begin(),following.end(),pitch)!=following.end();
                        const double duration=tied?8.:7.52;
                        auto held=std::find_if(p.notes.rbegin(),p.notes.rend(),[&](const auto& previous){
                            return previous.pitch==pitch && std::abs(previous.beat+previous.length-pos)<1.e-10;});
                        if(held!=p.notes.rend())held->length+=duration;
                        else p.notes.push_back({pitch,pos,duration,.42f+.032f*i+.025f*(pair%3)});
                    }
                    else p.notes.push_back({pitch,pos,sec==3?3.25:2.75,.43f+.034f*i});
                }
                if(sec==4 && (pair%2)==1)p.notes.push_back({chord.top,4.*local+3.5,2.75,.41f});
            }
            const double at=4.*bar;
            const float baseCut=sec==2?140:sec==6?330:sec==5?190+local*28:245;
            for(auto v:{std::pair<double,float>{0,baseCut},{2.5,baseCut*1.25f},{5.5,baseCut*.76f},{7.5,phase==3?baseCut*2.10f:baseCut*.92f}}){
                if(bassFilter.back().beat==at+v.first)bassFilter.back().value=v.second;else bassFilter.push_back({at+v.first,v.second});
            }
            if(at>0){bassPm.push_back({at,sec==6?37.f:sec==2?12.f:21.f+phase*3});drive.push_back({at,sec==6?11.f:sec==4?4.f:7.f});}
            const float cut=sec==0?1080+local*125:sec==1?2250+phase*380:sec==4?870+local*55:sec==5?1380+local*500:sec==6?3550+phase*270:1700;
            if(at>0)hookFilter.push_back({at,cut});
            hookFilter.push_back({at+6.,cut*(phase==3?1.33f:.81f),Interpolation::bezier,.23f,.86f});
            if(sec==3)
            {
                openFilter.push_back({at,2250.f+140.f*std::sin(float(at)*.08f)});
                openAirFilter.push_back({at,3480.f+local*35.f});
            }
            else if(sec==4)
            {
                openFilter.push_back({at,1600.f+local*88.f});
                openAirFilter.push_back({at,2920.f+local*144.f});
            }
            else if(sec==5)
            {
                openFilter.push_back({at,2350.f+local*184.f});
                openAirFilter.push_back({at,4900.f+local*133.f});
            }
            else if(sec==6 && local>=8 && local<16)
            {
                if(local==8)openFilter.push_back({at,3300.f});
                openAirFilter.push_back({at,4220.f+(local-8)*115.f});
            }
        }
        if(!b.notes.empty())bass.clips.push_back(std::move(b));if(!h.notes.empty())hook.clips.push_back(std::move(h));if(!p.notes.empty())bloom.clips.push_back(std::move(p));
        const double end=4.*(from+part.bars);
        if(sec!=7){hookRoom.push_back({end-3,.08f});hookRoom.push_back({end-.75,sec==5?.39f:.27f});hookRoom.push_back({end,.09f});}
        from+=part.bars;
    }
    for(auto* t:{&kick,&clap,&metal,&perc})t->outputId=drumBus.id;
    hook.outputId=bloom.outputId=reverse.outputId=music.id;bass.outputId=bassBus.id;perc.pan=.20f;metal.pan=-.09f;
    hook.inserts={patch("eq","",{{"bass",-13},{"bassHz",180},{"mid",-1.75f},{"midHz",2900},{"q",.72f}})};
    bloom.inserts={patch("eq","",{{"bass",-15},{"bassHz",270},{"air",-2.3f},{"airHz",6900}})};
    hook.postFx={patch("parallax","Master / Air and space")};
    music.inserts={patch("compressor","",{{"threshold",-18},{"ratio",3.6f},{"attack",4.5f},{"release",112},{"mix",60}})};
    bassBus.inserts={patch("compressor","",{{"threshold",-20},{"ratio",3.3f},{"attack",2.6f},{"release",96},{"mix",66}})};
    music.inserts[0].sidechainTrackId=bassBus.inserts[0].sidechainTrackId=kick.id;
    drumBus.inserts={patch("compressor","",{{"threshold",-15},{"ratio",1.8f},{"attack",24},{"release",88},{"mix",53}})};
    room.inserts={patch("reverb","Vocal plate")};hook.sends.push_back({room.id,.09f,false,true,hookRoom});clap.sends.push_back({room.id,.075f,false,true});
    bloom.sends.push_back({room.id,.23f,false,true});
    bloom.automation={{0,.39f},{190,.39f},{192,.92f},{223,1.02f},{247,.88f},{255,.74f},{263,.44f},{288,.39f}};
    hook.automation={{0,.88f},{188,.88f},{192,.65f},{248,.72f},{286,.88f}};
    bool automated=factorySound::lane(hook,hook.instrumentPlugin,"cutoff",hookFilter) &&
        factorySound::lane(bass,bass.instrumentPlugin,"cutoff",bassFilter)&&factorySound::lane(bass,bass.instrumentPlugin,"stackPM",bassPm)&&
        factorySound::lane(hook,hook.instrumentPlugin,"stackDrive",drive)&&factorySound::lane(bloom,bloom.instrumentPlugin,"cutoff",openFilter)&&
        factorySound::lane(bloom,bloom.instrumentPlugin,"layerBCutoff",openAirFilter);
    if(!automated)return Result::fail("Could not bind the original Stack sound design.");
    s.masterInserts={patch("compressor","",{{"threshold",-13},{"ratio",1.55f},{"attack",27},{"release",126},{"mix",47}})};
    s.masterPostFx={patch("limiter","",{{"drive",5.5f},{"truePeak",1},{"ceiling",-1},{"release",108}})};
    s.tracks={std::move(bass),std::move(hook),std::move(kick),std::move(clap),std::move(metal),std::move(perc),std::move(bloom),std::move(reverse),
              std::move(drumBus),std::move(bassBus),std::move(music),std::move(room)};
    auto midi=folder.getChildFile("Sources/MIDI");if(auto r=exportMidiArrangement(s,midi.getChildFile("Counterweight - score.mid"));r.failed())return r;
    for(int i:{0,1,6}){if(auto r=exportMidi(s,i,midi.getChildFile(s.tracks[size_t(i)].name+".mid"));r.failed())return r;}
    if(auto r=productionNotes::publish(s,"A saw hook and a bass answer. Every sound, including the kick, clap, metal and reverse swell, is made from the original sources in this session.",{
        {"Kick, then bass","The bass speaks after the kick. The first low note of the question lands on the eighth-note offbeat. Shorter sixteenth pickups answer it in the following bar. Compare their lengths before changing a pitch.",1,4,{"Pneumatic kick","Counterweight bass"},"Counterweight bass",-1,"cutoff"},
        {"A hook with room to answer","Flywheel rises a fifth and holds. Its next two notes fall, leaving the bass the end of the phrase. The hook stays on its sixteenth-note grid. Listen for the air between its last note and the next kick.",9,16,{"Flywheel saw","Counterweight bass","Pneumatic kick"},"Flywheel saw",-1,"cutoff"},
        {"How the kit breathes","Alternating short pedal ticks and longer washer hits change the groove without changing tempo. The stick is late on a weak sixteenth, while the palms still mark two and four.",25,28,{"Pneumatic kick","Washers","Palms","Hinges"},"Rhythm",0,{}},
        {"One chord becomes an effect","Reverse flywheel is a resample of a chord played on the Open fifths patch. Four staggered sample taps and a rising filter turn its tail into the transition into the breakdown.",47,50,{"Open fifths","Reverse print","Flywheel saw"},"Open fifths",-1,"cutoff"},
        {"Two layers, one chord","The centered saw carries the harmony. Around it, a wider unison saw and a quiet octave triangle swell in with their own envelope. Layer B's filter opens across the breakdown while some of the same notes carry through several chords. Lower Layer B level to hear each layer's contribution.",53,60,{"Open fifths","Flywheel saw"},"Open fifths",-1,"layerBLevel"},
        {"Raise the energy, keep the low note","The return brings the same pocket back with more phase modulation above its sub. Follow the PM lane: the rounded body remains in the middle, while the attack gains upper harmonics.",73,80,{"Counterweight bass","Pneumatic kick","Flywheel saw"},"Counterweight bass",-1,"stackPM"},
        {"Bigger without a wall of chords","The louder register in the answer is an octave double on two selected notes. The filter drive and the length of the held note create the lift. The other phrases remain a single voice against the drums.",81,88,{"Flywheel saw","Open fifths","Counterweight bass","Pneumatic kick"},"Flywheel saw",-1,"stackDrive"}
    });r.failed())return r;
    if(auto r=saveSession(s);r.failed())return r;result=std::move(s);return Result::ok();
}
}
