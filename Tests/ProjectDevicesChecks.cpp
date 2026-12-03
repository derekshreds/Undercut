#include "../Source/Engine/Engine.h"
#include "../Source/Engine/ProjectDevices.h"
#include "../Source/Engine/PresetInterchange.h"
#include "../Source/Engine/Render.h"
#include "../Source/Model/Freeze.h"
#include "Builtins.h"
#include <filesystem>
#include <iostream>

namespace studio
{
namespace
{
using namespace juce;
void check(bool t,const String& m){if(!t)throw std::runtime_error(("Project devices: "+m).toStdString());}
void good(Result r){check(r.wasOk(),r.getErrorMessage());}
void good(const String& issue){check(issue.isEmpty(),issue);}
struct Area
{
    File dir=File(String::fromUTF8(std::filesystem::temp_directory_path().u8string().c_str())).getChildFile("Undercut-device-check-"+Uuid().toString());
    Area(){good(dir.createDirectory());}
    ~Area(){dir.deleteRecursively();}
};
void copy(const File& source,const File& dst)
{
    good(dst.getParentDirectory().createDirectory());
    check(source.isDirectory()?source.copyDirectoryTo(dst):source.copyFileTo(dst),"collect test module");
}
PluginDescription named(Engine& e,const File& folder,const String& name)
{
    for(const auto& p:e.scanPlugins(FileSearchPath(folder.getFullPathName()),false))
        if(p.name==name && File(p.fileOrIdentifier).isAChildOf(folder))return p;
    throw std::runtime_error("project device test module did not register");
}
ProjectDevice row(const Engine& e,const Session& s,const String& instance)
{
    for(const auto& item:e.projectDevices(s))if(item.instanceId==instance)return item;
    throw std::runtime_error("missing inventory row");
}
Session audioSession(const File& path)
{
    good(createLayout(path));
    auto writer=openWav(path.getChildFile("Sources/Audio/Reference.wav"),48000,2,32);check(bool(writer),"fixture writer");
    AudioBuffer<float> a(2,48000);
    for(int i=0;i<a.getNumSamples();++i){
        a.setSample(0,i,float(.23*std::sin(i*.041)+.07*std::sin(i*.31)));a.setSample(1,i,float(.17*std::cos(i*.033)));
    }
    check(writer->writeFromAudioSampleBuffer(a,0,a.getNumSamples()),"fixture write");writer.reset();
    Session s;s.folder=path;s.bars=1;s.bpm=240;s.master=1;s.renderRate=48000;s.renderBits=32;
    auto t=makeTrack("audio","Reference",0);t.gain=1;Clip c;c.file="Sources/Audio/Reference.wav";c.length=4;t.clips={c};
    s.tracks.push_back(t);return s;
}
double delta(const File& a,const File& b)
{
    AudioFormatManager fm;fm.registerBasicFormats();
    std::unique_ptr<AudioFormatReader> x(fm.createReaderFor(a)),y(fm.createReaderFor(b));
    check(x&&y&&x->lengthInSamples==y->lengthInSamples&&x->lengthInSamples>0,"read comparable renders");
    AudioBuffer<float> l(2,1024),r(2,1024);double error=0;
    for(int64 at=0;at<x->lengthInSamples;at+=1024){
        int n=int(std::min<int64>(1024,x->lengthInSamples-at));check(x->read(&l,0,n,at,true,true)&&y->read(&r,0,n,at,true,true),"decode");
        for(int j=0;j<2;++j)for(int i=0;i<n;++i)error=std::max(error,std::abs(double(l.getSample(j,i))-r.getSample(j,i)));
    }return error;
}
void collision(const File& root)
{
    const String left="00000001000000020000000300000080", right="00000001000000020000000400000061";
    const int hash=((1*31+2)*31+3)*31+128;
    Array<PluginDescription> devices;
    for(auto cid:{left,right}){
        auto bundle=root.getChildFile(cid+".vst3");auto f=bundle.getChildFile("Contents/Resources/moduleinfo.json");
        good(f.getParentDirectory().createDirectory());
        check(f.replaceWithText("{\"Classes\":[{\"CID\":\""+cid+"\",\"Category\":\"Audio Module Class\",\"Name\":\"Same name\"}]}"),"module metadata");
        PluginDescription p;p.fileOrIdentifier=bundle.getFullPathName();p.name="Same name";p.pluginFormatName="VST3";p.uniqueId=hash;p.manufacturerName="Fixture";devices.add(p);
    }
    PluginSlot p;p.identifier="VST3-Same name-deadbeef-"+String::toHexString(hash);
    check(projectDevices::resolve(p,p.identifier,devices).device.availability==DeviceAvailability::ambiguous,"two legacy hash collisions must not auto-bind");
    p.classId=left;auto correct=projectDevices::resolve(p,p.identifier,devices);
    check(correct.candidate && correct.candidate->fileOrIdentifier==devices[0].fileOrIdentifier,"exact 128-bit class must beat 32-bit collision");
    p.preferredIdentifier=devices[1].createIdentifierString();
    check(projectDevices::resolve(p,p.identifier,{devices[1]}).device.availability==DeviceAvailability::mismatch,"explicit hint cannot bypass wrong class");
}
}
void checkProjectDevices(const juce::File& vstFolder)
{
    Area area;collision(area.dir);
    auto session=audioSession(area.dir.getChildFile("Session"));Engine empty(false);
    auto unknown=session;auto t=makeTrack("audio","Missing effects",1);t.inserts={{"VST3-Gone-1234-deadbeef","7.ABCDEFGHIJ"}};unknown.tracks.push_back(t);
    const auto id=t.inserts[0].instanceId;
    check(empty.setSession(unknown).isNotEmpty(),"missing active pass-through warning");
    const auto state=unknown.tracks[1].inserts[0].state;empty.capturePluginState(unknown);
    check(unknown.tracks[1].inserts[0].state==state && row(empty,unknown,id).blocksRender(),"opaque unavailable state retained");
    auto unavailable=area.dir.getChildFile("missing.wav");
    check(empty.exportAudio(unknown,unavailable).isNotEmpty()&&!unavailable.exists(),"missing active master must not publish");
    good(empty.exportAudio(unknown,area.dir.getChildFile("Other track.wav"),0));
    unknown.tracks[1].inserts[0].bypass=true;good(empty.exportAudio(unknown,area.dir.getChildFile("Authored bypass.wav")));
    check(!row(empty,unknown,id).blocksRender(),"deliberate bypass");
    if(vstFolder==File{})return;

    const auto modules=vstFolder.findChildFiles(File::findFilesAndDirectories,true,"Contour EQ.vst3");
    check(!modules.isEmpty(),"external Contour EQ missing from supplied suite");
    const auto root=area.dir.getChildFile("Installations"),a=root.getChildFile("Original/Contour EQ.vst3"),
               b=root.getChildFile("Moved/Contour EQ.vst3"),c=root.getChildFile("Duplicate/Contour EQ.vst3");
    copy(modules[0],a);
    const auto reference=area.dir.getChildFile("Original mix.wav");
    TrackFreeze frozen;
    String instance,authored,parameter,originalState,cid;
    {
        Engine original(false);auto d=named(original,root,"Contour EQ");
        authored=d.createIdentifierString();session.tracks[0].inserts={{authored}};
        auto& slot=session.tracks[0].inserts[0];instance=slot.instanceId;
        good(original.setSession(session));
        auto native=createBuiltin("eq");check(bool(native),"Contour patch");
        for(auto* p:native->getParameters())if(auto* r=dynamic_cast<RangedAudioParameter*>(p);r && r->getParameterID()=="lowGain")r->setValueNotifyingHost(.79f);
        MemoryBlock preset;good(presets::capture(*native,"eq",preset));good(original.applyPreset(0,0,{},preset));
        const auto info=original.parameters(0,0);
        auto trim=std::find_if(info.begin(),info.end(),[](const auto& p){return p.name=="Output";});check(trim!=info.end(),"external gain");
        parameter=trim->id;
        ParameterLane lane;lane.instanceId=instance;lane.parameterId=parameter;lane.parameterIndex=trim->index;lane.parameterName=trim->name;lane.initialValue=.5f;lane.points={{0,.24f},{2,.72f},{3.5,.36f}};
        session.tracks[0].parameterLanes={lane};original.setParameterLanes(session);original.capturePluginState(session);
        cid=slot.classId;originalState=slot.state;
        check(cid.length()==32 && slot.deviceName=="Contour EQ" && slot.manufacturer=="Undercut" && originalState.isNotEmpty(),"captured class/state metadata");
        good(saveSession(session));check(int(JSON::parse(sessionFile(session))["version"])==14,"version 14");
        good(original.exportAudio(session,reference));auto plain=session;plain.tracks[0].inserts.clear();plain.tracks[0].parameterLanes.clear();
        const auto dry=area.dir.getChildFile("No effect.wav");good(original.exportAudio(plain,dry));
        check(delta(reference,dry)>.02,"hosted processing and automation actually alter the source");
        good(original.freezeTrack(session,session.tracks[0].id,1,48000,0,frozen));
    }
    auto offsite=area.dir.getChildFile("Archived/Contour EQ.vst3");good(offsite.getParentDirectory().createDirectory());check(a.moveFileTo(offsite),"uninstall private copy");
    Session reopened;good(loadSession(sessionFile(session),reopened));check(reopened.tracks[0].inserts[0].classId==cid,"persistent class ID");
    Engine host(false);
    check(host.setSession(reopened).isNotEmpty(),"open partial project");
    auto missing=row(host,reopened,instance);check(!missing.loaded && missing.blocksRender() && missing.availability==DeviceAvailability::missing,"unavailable inventory");
    host.capturePluginState(reopened);check(reopened.tracks[0].inserts[0].state==originalState && reopened.tracks[0].parameterLanes.front().parameterId==parameter,"lossless unavailable recall");
    auto archived=reopened;archived.tracks[0].freeze=frozen;
    good(host.setSession(archived));auto safe=row(host,archived,instance);
    check(safe.baked && !safe.loaded && !safe.blocksRender() && safe.availability==DeviceAvailability::missing,"baked unavailable class");
    auto frozenMix=area.dir.getChildFile("Without installation.wav");good(host.exportAudio(archived,frozenMix));
    check(delta(reference,frozenMix)<2.e-6,"baked external active processing survived removal");
    good(b.getParentDirectory().createDirectory());check(offsite.moveFileTo(b),"relocate external collection");
    auto moved=named(host,root,"Contour EQ");check(moved.createIdentifierString()!=authored,"changed local path identity");
    good(host.retryProjectDevices(reopened));auto recovered=row(host,reopened,instance);
    check(recovered.loaded && recovered.classId==cid && recovered.location==b.getFullPathName(),"rehydrate moved class");
    const auto recoveredWav=area.dir.getChildFile("Restored mix.wav");good(host.exportAudio(reopened,recoveredWav));
    const auto restoredError=delta(reference,recoveredWav);check(restoredError<2.e-6,"moved automation/state audio parity");
    auto legacy=reopened;auto& old=legacy.tracks[0].inserts[0];old.classId.clear();old.deviceName.clear();old.manufacturer.clear();old.preferredIdentifier.clear();
    Engine fresh(false);named(fresh,root,"Contour EQ");good(fresh.setSession(legacy));fresh.capturePluginState(legacy);check(old.classId==cid,"legacy path-hash migration");
    copy(modules[0],c);host.scanPlugins(FileSearchPath(root.getFullPathName()),false);
    check(host.setSession(reopened).isNotEmpty() && row(host,reopened,instance).availability==DeviceAvailability::ambiguous,"duplicate installs require a choice");
    auto chosen=moved;
    for(const auto& p:host.knownPlugins())if(p.fileOrIdentifier==c.getFullPathName())chosen=p;
    good(host.rebindProjectDevice(reopened,instance,chosen));
    const auto& bound=reopened.tracks[0].inserts[0];check(bound.identifier==authored && bound.instanceId==instance && bound.preferredIdentifier==chosen.createIdentifierString(),"rebind retained authored IDs");
    good(saveSession(reopened));Session roundTrip;good(loadSession(sessionFile(reopened),roundTrip));
    good(host.setSession(roundTrip));check(row(host,roundTrip,instance).location==c.getFullPathName(),"saved selected installation");
    const auto mismatch=area.dir.getChildFile("Wrong class.wav");auto bad=roundTrip;
    bad.tracks[0].inserts[0].classId="00000001000000020000000300000004";const auto kept=bad.tracks[0].inserts[0].state;
    check(host.rebindProjectDevice(bad,instance,chosen).failed() && bad.tracks[0].inserts[0].state==kept && host.exportAudio(bad,mismatch).isNotEmpty() && !mismatch.exists(),"wrong class guard");
    std::cout<<"External Contour class "<<cid<<"; relocated project rendered with peak sample difference "<<restoredError<<".\n";
}
}
