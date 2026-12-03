#include "../Source/Engine/Engine.h"
#include "../Source/Engine/SectionPrint.h"
#include "../Source/Engine/TrackPrint.h"
#include "../Source/Model/SectionMarkers.h"
#include "../Source/Model/ProjectMedia.h"
#include "../Source/Model/MidiFiles.h"
#include "../Source/AI/ScoreGuide.h"
#include <juce_audio_formats/juce_audio_formats.h>
#include <stdexcept>

namespace studio
{
namespace
{
using namespace juce;
void insist(bool condition,const String& detail)
{
    if(!condition)throw std::runtime_error(("Song sections: "+detail).toStdString());
}
void good(Result r){insist(r.wasOk(),r.getErrorMessage());}
std::unique_ptr<AudioFormatReader> readWav(const File& path)
{
    std::unique_ptr<AudioFormatReader> reader(WavAudioFormat().createReaderFor(path.createInputStream().release(),true));
    insist(bool(reader),"Missing WAV "+path.getFileName());
    return reader;
}
}
void checkSectionDelivery()
{
    using namespace juce;
    const auto root=File::getSpecialLocation(File::tempDirectory).getChildFile("UndercutSectionDelivery-"+Uuid().toString());
    const ScopeGuard cleanup{[&]{root.deleteRecursively();}};
    Session s;s.name="Marker score";s.folder=root;s.bpm=110;s.bars=2;s.songStart=.6;s.songEnd=7.15;
    s.loopStart=2.375;s.loopEnd=6.275;s.exportTailSeconds=.31;
    s.tempos={{0,110,true},{5,162,false}};
    auto track=makeTrack("midi","Voice",0);
    Clip c;c.name="Glass";c.length=8;c.notes={{52,.21,6.74,.77f},{65,2.58,1.53,.8f}};
    track.clips={c};s.tracks={track};
    s.masterPostFx.push_back({"limiter"});
    good(createLayout(root));
    SongSection a,b,d;a.name="First light";b.name=String::fromUTF8("Échos");d.name="Break";b.beat=2.3125;d.beat=5.625;
    for(auto m:{a,b,d})good(sectionMarkers::put(s,m));
    SectionOrder plan;plan.name="Reprise";plan.sections={a.id,d.id,b.id,d.id};good(sectionMarkers::saveOrder(s,plan));
    s.loopEnabled=true;good(saveSession(s));Session loaded;good(loadSession(sessionFile(s),loaded));
    insist(loaded.sectionOrders[0].sections==plan.sections && loaded.sections[1].id==b.id &&
           loaded.sections[1].colour==b.colour && sectionMarkers::range(loaded,b.id)==Range<double>(b.beat,d.beat),
           "Saved marker/order mismatch");
    auto conflict=d;conflict.beat=b.beat;insist(sectionMarkers::put(loaded,conflict).failed(),"Coincident sections accepted");
    good(sectionMarkers::remove(loaded,loaded.sections[1].id));
    insist(loaded.sections.size()==2 && loaded.sectionOrders.front().sections==std::vector<String>{a.id,d.id,d.id},
        "Removing a section failed to update saved orders");
    auto midi=root.getChildFile("Sections.mid");good(exportMidiConductor(s,midi,Range<double>(2.5,6.25)));
    FileInputStream in(midi);MidiFile smf;insist(smf.readFrom(in),"Invalid SMF");
    std::map<int,String> names;
    for(auto* ev:*smf.getTrack(0)) if(ev->message.isTextMetaEvent() && ev->message.getMetaEventType()==6)
        names[roundToInt(ev->message.getTimeStamp())]=ev->message.getTextFromTextMetaEvent();
    insist(names.size()==2 && names[0]==b.name && names[roundToInt(3.125*smf.getTimeFormat())]==d.name,"Cropped MIDI marker placement");
    Session newcomer;newcomer.folder=root.getChildFile("Import");good(createLayout(newcomer.folder));
    good(importMidiConductor(newcomer,midi));insist(newcomer.sections.size()==2 &&
        newcomer.sections[0].name==b.name && std::abs(newcomer.sections[1].beat-3.125)<1.e-9,"MIDI conductor section import");
    const auto guide=lyria::scoreGuide(s,0,-1,true);
    insist(guide.contains(b.name)&&guide.contains(d.name)&&!guide.contains(a.name),"AI guide lost section context");
    Engine engine(false);
    {
        auto source = s;
        source.renderRate = 44100;
        source.tracks[0].mute = true;
        source.tracks[0].gain = .71f;
        source.tracks[0].postFx.push_back({"chorus"});
        auto bus = makeTrack("group", "Voice bus", 1);
        source.tracks[0].outputId = bus.id;
        source.tracks.push_back(bus);
        trackPrint::Job job;
        good(job.begin(source, track.id, {}, .31));
        auto forPrint = job.renderSession(source);
        auto issue = engine.exportAudio(forPrint, job.pendingAudio(), job.sourceIndex());
        insist(issue.isEmpty(), issue);
        auto stale = source;
        stale.tracks[0].id = Uuid().toString();
        Session attached;
        int position = -1;
        insist(job.publish(stale, attached, position).failed() && position < 0, "stale channel print was published");
        good(job.publish(source, attached, position));
        insist(position == 1 && attached.tracks[0].mute && attached.tracks[0].clips[0].notes.size() == c.notes.size(),
                "printing replaced the editable source or its mute");
        const auto &print = attached.tracks[size_t(position)];
        const auto &audio = print.clips[0];
        auto wave = readWav(root.getChildFile(audio.file));
        const ConductorMap clock(source);
        const auto frames = clock.beatToFrame(source.loopEnd, 44100) - clock.beatToFrame(source.loopStart, 44100) + 13671;
        insist(print.mute && print.inserts.empty() && print.postFx.empty() && print.gain == 1.f && print.outputId == bus.id &&
                audio.timeLocked && audio.beat == source.loopStart && wave->lengthInSamples == frames &&
                wave->numChannels == 2 && wave->usesFloatingPointData, "print strip or ramp-aligned float WAV differs from its plan");
        AudioBuffer<float> heard(2, 2048);
        insist(wave->read(&heard, 0, 2048, 1024, true, true) && heard.getMagnitude(0, 2048) > .0001f,
                "printing a muted instrument lost its held note at the loop cut");
        job.keep();
    }
    {
        auto source = s;
        source.renderRate = 44100;
        source.loopEnabled = false;
        source.tracks.front().mute = true;
        const auto folder = root.getChildFile("Sources/Channel prints");
        const auto retained = folder.findChildFiles(File::findDirectories, false).size();
        File rolledBack;
        {
            trackPrint::Job job;
            good(job.beginLoopMix(source));
            const auto render = job.renderSession(source);
            insist(job.isLoopMix() && job.sourceIndex() == -1 && render.tracks.front().mute &&
                        render.renderBits == 32 && render.exportTailSeconds == 0.,
                    "Loop mix print altered the mixer choices or appended an export tail");
            const auto issue = engine.exportAudio(render, job.pendingAudio(), job.sourceIndex(), false, job.isLoopMix());
            insist(issue.isEmpty(), issue);
            auto stale = source;
            stale.loopEnd += .125;
            Session attached;
            int position = -1;
            insist(job.publish(stale, attached, position).failed() && position < 0 && attached.tracks.empty(),
                    "A changed loop accepted staged audio");
            good(job.publish(source, attached, position));
            const auto &clip = attached.tracks.back().clips.front();
            insist(position == int(source.tracks.size()) && clip.beat == source.loopStart &&
                        clip.beat + clip.length == source.loopEnd && clip.timeLocked && attached.tracks.back().mute &&
                        attached.tracks.back().gain == 1.f && attached.tracks.back().outputId.isEmpty(),
                    "The prepared loop mix did not use the exact locators or safe master routing");
            rolledBack = root.getChildFile(clip.file);
            insist(rolledBack.existsAsFile(), "The accepted candidate did not expose its print");
            // Do not keep the candidate. A failed graph install must release its published bytes.
        }
        insist(!rolledBack.exists() && folder.findChildFiles(File::findDirectories, false).size() == retained,
                "Abandoning an uncommitted loop print left staging or published files");
    }
    for(auto [rate,bits]:{std::pair<int,int>{44100,16},{48000,24},{96000,32}})
    {
        s.renderRate=rate;s.renderBits=bits;
        const bool loop=bits==24;
        auto folder=root.getChildFile("Mixdowns/Print "+String(bits));
        sectionPrint::Batch batch;good(batch.begin(s,loop,folder));
        insist(!folder.exists(),"Published an unfinished batch");
        const auto error=engine.exportAudio(s,batch.masterFile(),-1,loop);insist(error.isEmpty(),error);
        good(batch.finish());auto master=readWav(folder.getChildFile("Continuous master.wav"));
        auto receipt=JSON::parse(folder.getChildFile("Sections.json"));
        auto* cuts=receipt["sections"].getArray();insist(cuts && cuts->size()==(loop?2:3),"Wrong section count");
        insist(master->metadataValues.getValue("NumCueLabels",{}).getIntValue()==cuts->size(),"WAV cue label count");
        int64 cursor=0;bool heard=false;
        for(int i=0;i<cuts->size();++i)
        {
            auto row=cuts->getReference(i);auto child=readWav(folder.getChildFile(row["file"].toString()));
            insist(master->metadataValues.getValue("Cue"+String(i)+"Offset",{}).getLargeIntValue()==cursor &&
                   master->metadataValues.getValue("CueLabel"+String(i)+"Text",{})==row["name"].toString(),
                   "WAV cue offset/label");
            insist(int64(row["firstFrame"])==cursor && int64(row["endFrame"])-cursor==child->lengthInSamples,
                   "Nonadjacent printed sources");
            for(int64 at=0;at<child->lengthInSamples;at+=4096)
            {
                const int n=int(std::min<int64>(4096,child->lengthInSamples-at));
                AudioBuffer<float> x(2,n),y(2,n);
                insist(master->read(&x,0,n,cursor+at,true,true)&&child->read(&y,0,n,at,true,true),"Read split audio");
                for(int channel=0;channel<2;++channel)
                {
                    heard |= x.getMagnitude(channel,0,n)>.0001f;
                    insist(std::memcmp(x.getReadPointer(channel),y.getReadPointer(channel),size_t(n)*sizeof(float))==0,
                           "Section failed to null against the continuous master");
                }
            }
            cursor+=child->lengthInSamples;
        }
        insist(cursor==master->lengthInSamples && heard,"Empty print or lost effect tail");
        sectionPrint::Batch again;insist(again.begin(s,loop,folder).failed(),"Existing export accepted");
    }
    projectMedia::Audit audit;
    good(projectMedia::scan(s,audit));
    int verifiedPrints=0;
    for(const auto& entry:audit.entries)
        if(entry.path.startsWith("Mixdowns/Print ") && entry.path.endsWith(".wav"))
        {
            insist(entry.status==projectMedia::Status::verified && entry.optional,"Section print "+entry.path+" / "+projectMedia::statusName(entry.status)+" / "+entry.detail+" / optional="+String(int(entry.optional)));
            ++verifiedPrints;
        }
    insist(verifiedPrints==11,"Unexpected number of mastered section WAVs");
}
}
