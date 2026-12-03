#include "SamplerCommands.h"
#include "Model/SamplerConversion.h"
#include "Model/PublishFile.h"
#include <iostream>

namespace studio
{
using namespace juce;
bool isSamplerCommand(const StringArray& a){return a.contains("--slice-clip")||a.contains("--analyze-slices");}
int runSamplerCommand(const StringArray& a)
{
    auto val=[&](const String& key){const auto i=a.indexOf(key);return i>=0&&i+1<a.size()&&!a[i+1].startsWith("--")?a[i+1]:String{};};
    auto path=[&](const String& key){auto v=val(key);return v.isEmpty()?File{}:File::getCurrentWorkingDirectory().getChildFile(v);};
    auto fail=[](String why){std::cerr<<why<<'\n';return 1;};
    const bool inspect=a.contains("--analyze-slices");
    if(inspect && a.contains("--slice-clip"))return fail("Choose one sampler command.");
    Session s;auto r=loadSession(path(inspect?"--analyze-slices":"--slice-clip"),s);
    if(r.failed())return fail(r.getErrorMessage());
    const auto output=path("--output");
    if(output==File{}||output.exists()||output.isSymbolicLink() || (!inspect && (!output.hasFileExtension("undercut")||output.getParentDirectory()!=s.folder)))
        return fail("Choose a new output filename; a slice arrangement belongs beside the source manifest.");
    if(!val("--track").containsOnly("0123456789")||!val("--clip").containsOnly("0123456789"))return fail("Use 1-based track and clip numbers.");
    samplerConversion::Source source;
    r=samplerConversion::fromClip(s,val("--track").getIntValue()-1,val("--clip").getIntValue()-1,source);if(r.failed())return fail(r.getErrorMessage());
    auto scratch=File::getSpecialLocation(File::tempDirectory).getChildFile("UndercutSlice-"+Uuid().toString()+".wav");
    ScopeGuard discard{[&]{scratch.deleteFile();}};
    if((r=samplerConversion::print(source,scratch)).failed())return fail(r.getErrorMessage());
    samplerSlices::Options options;
    if(val("--mode")=="grid")options.mode=samplerSlices::Mode::grid;
    else if(val("--mode")=="even")options.mode=samplerSlices::Mode::even;
    else if(a.contains("--mode")&&val("--mode")!="transients")return fail("Choose transients, grid or even slicing.");
    if(a.contains("--grid-beats"))options.gridBeats=val("--grid-beats").getDoubleValue();
    if(a.contains("--divisions"))options.divisions=val("--divisions").getIntValue();
    if(a.contains("--sensitivity")){
        auto n=val("--sensitivity");if(n.isEmpty()||!n.containsOnly("0123456789.")||!n.containsAnyOf("0123456789"))return fail("Choose a numeric sensitivity.");
        options.sensitivity=n.getFloatValue();
    }
    samplerSlices::Plan plan;
    if((r=samplerSlices::analyse(scratch,ConductorMap(s),source.clip.beat,source.clip.beat+source.clip.length,options,plan)).failed())return fail(r.getErrorMessage());
    if(a.contains("--frames")){
        std::vector<std::int64_t> values;
        for(auto frame:StringArray::fromTokens(val("--frames"),",","")){
            frame=frame.trim();if(frame.isEmpty()||!frame.containsOnly("0123456789"))return fail("Frame boundaries must be whole samples.");
            values.push_back(frame.getLargeIntValue());
        }
        if((r=samplerSlices::setBoundaries(plan,std::move(values))).failed())return fail(r.getErrorMessage());
    }
    if(inspect){
        DynamicObject::Ptr obj=new DynamicObject;Array<var> frames,transients;samplerSlices::Layout layout;
        if((r=samplerSlices::layout(plan,layout)).failed())return fail(r.getErrorMessage());
        for(auto f:plan.boundaries)frames.add(int64(f));for(auto f:plan.transients)transients.add(int64(f));
        obj->setProperty("boundaries",frames);obj->setProperty("transients",transients);obj->setProperty("sampleRate",plan.rate);
        obj->setProperty("frames",int64(plan.frames));obj->setProperty("pads",layout.pads);obj->setProperty("tracks",layout.tracks);obj->setProperty("sourceSHA256",plan.sourceSHA256);
        if(auto mkdir=output.getParentDirectory().createDirectory();mkdir.failed())return fail(mkdir.getErrorMessage());
        TemporaryFile temp(output);
        if(!temp.getFile().replaceWithText(JSON::toString(var(obj.get())),false,false,"\n")||!publishNewFile(temp.getFile(),output))return fail("Could not publish the slice map.");
    }else{
        std::vector<Track> pages;if((r=samplerSlices::buildTracks(scratch,ConductorMap(s),plan,source.name,pages)).failed())return fail(r.getErrorMessage());
        int first=-1;File folder;
        if((r=samplerConversion::insert(s,source,scratch,plan,std::move(pages),!a.contains("--keep-original-playing"),first,folder)).failed())return fail(r.getErrorMessage());
        s.name=output.getFileNameWithoutExtension();s.manifestName=output.getFileName();
        if((r=saveSessionSnapshot(s,output)).failed())return fail(r.getErrorMessage());
    }
    std::cout<<output.getFullPathName()<<'\n';return 0;
}
}
