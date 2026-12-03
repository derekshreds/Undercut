#include "SectionCommands.h"
#include "Model/SectionEdit.h"
#include "Model/SectionAutomation.h"
#include "Model/MidiFiles.h"
#include "Model/SectionMarkers.h"
#include "Engine/SectionPrint.h"
#include "Engine/Engine.h"
#include "Model/Timeline.h"
#include <iostream>

namespace studio
{
using namespace juce;
namespace
{
const char* const modes[]{"--list-sections","--arrange-project","--arrange-loop-time","--render-sections","--sections-from-track","--export-midi-arrangement","--mirror-loop-pan"};
}
bool isSectionCommand(const StringArray& args)
{
    return std::any_of(std::begin(modes),std::end(modes),[&](auto mode){return args.contains(mode);});
}
int runSectionCommand(const StringArray& args)
{
    auto fail=[](const String& message){std::cerr<<message<<'\n';return 1;};
    auto arg=[&](const String& name){
        const int i=args.indexOf(name);
        return i>=0 && i+1<args.size() && !args[i+1].startsWith("--") ? args[i+1] : String{};
    };
    auto file=[&](const String& name){
        const auto value=arg(name);return value.isEmpty()?File{}:File::getCurrentWorkingDirectory().getChildFile(value);
    };
    const char* mode=nullptr;
    for (auto flag:modes)if(args.contains(flag)){if(mode)return fail("Choose one section command.");mode=flag;}
    if(!mode || !file(mode).existsAsFile())return fail("Choose an existing arrangement manifest.");
    Session s;
    if(auto r=loadSession(file(mode),s);r.failed())return fail(r.getErrorMessage());
    if(args.contains("--list-sections"))
    {
        const ConductorMap map(s);
        DynamicObject::Ptr doc=new DynamicObject;var json(doc.get());sectionMarkers::encode(json,s);
        doc->setProperty("name",s.name);doc->setProperty("endBeat",map.barStart(s.bars));
        std::cout<<JSON::toString(json,false,17)<<'\n';
        return 0;
    }
    auto dest=file("--output");
    if(dest==File{} || dest.exists() || dest.isSymbolicLink())return fail("Choose a new --output destination.");
    if(args.contains("--export-midi-arrangement"))
    {
        if(!dest.hasFileExtension("mid;midi"))return fail("Choose a new .mid output file.");
        if(auto r=dest.getParentDirectory().createDirectory();r.failed())return fail(r.getErrorMessage());
        if(auto r=exportMidiArrangement(s,dest,timeline::bounds(s,args.contains("--loop-range")));r.failed())
            return fail(r.getErrorMessage());
    }
    else if(args.contains("--render-sections"))
    {
        sectionPrint::Batch batch;
        const bool loop=args.contains("--loop-range");
        if(auto r=batch.begin(s,loop,dest);r.failed())return fail(r.getErrorMessage());
        Engine engine;
        if(args.contains("--vst-folder"))
        {
            const auto folder=file("--vst-folder");if(!folder.isDirectory())return fail("Choose a VST3 directory.");
            engine.scanPlugins(FileSearchPath(folder.getFullPathName()),false);
        }
        auto error=engine.exportAudio(s,batch.masterFile(),-1,loop);
        if(error.isNotEmpty())return fail(error);
        if(auto r=batch.finish();r.failed())return fail(r.getErrorMessage());
    }
    else
    {
        if(dest.getParentDirectory()!=s.folder || !dest.hasFileExtension("undercut"))
            return fail("Save the new .undercut version in the source project folder.");
        if (args.contains("--arrange-loop-time"))
        {
            const auto edit = arg("--edit");
            if (edit != "repeat" && edit != "remove") return fail("Choose --edit repeat or --edit remove.");
            const auto mode = edit == "repeat" ? LoopTimeEdit::repeat : LoopTimeEdit::remove;
            Session version;
            if (auto status = sectionMarkers::publishLoopVersion(s, mode, dest.getFileNameWithoutExtension(), version,
                dest, args.contains("--thaw-in-copy") ? FrozenSectionPolicy::thawInCopy : FrozenSectionPolicy::requireThawed);
                status.failed()) return fail(status.getErrorMessage());
        }
        else if (args.contains("--mirror-loop-pan"))
        {
            const auto track = arg("--track");
            if (track.isEmpty() || !track.containsOnly("0123456789") || track.getLargeIntValue() < 1 ||
                track.getLargeIntValue() > int64(s.tracks.size()))
                return fail("Choose a one-based --track number.");
            if (auto r = sectionAutomation::mirrorPan(s.tracks[size_t(track.getIntValue() - 1)],
                                                      timeline::bounds(s, true)); r.failed())
                return fail(r.getErrorMessage());
            s.manifestName = dest.getFileName();
            if (auto r = saveSessionSnapshot(s, dest); r.failed()) return fail(r.getErrorMessage());
        }
        else if(args.contains("--sections-from-track"))
        {
            const auto number=arg("--track");
            if(number.isEmpty() || !number.containsOnly("0123456789"))return fail("Choose a track number with --track.");
            if(auto r=sectionMarkers::fromClips(s,number.getIntValue()-1);r.failed())return fail(r.getErrorMessage());
            s.manifestName=dest.getFileName();
            if(auto r=saveSessionSnapshot(s,dest);r.failed())return fail(r.getErrorMessage());
        }
        else
        {
            std::vector<String> order;
            const auto named=arg("--plan"),custom=arg("--order");
            if(named.isEmpty()==custom.isEmpty())return fail("Choose one --plan name or --order list of section numbers.");
            if(named.isNotEmpty())
            {
                for(const auto& p:s.sectionOrders) if(p.name==named || p.id==named)
                {
                    if(!order.empty())return fail("More than one running order uses this name. Use its ID.");
                    order=p.sections;
                }
                if(order.empty())return fail("Unknown running order.");
            }
            else
                for(auto number:StringArray::fromTokens(custom,",",""))
                {
                    number=number.trim();const auto index=number.getLargeIntValue();
                    if(number.isEmpty() || !number.containsOnly("0123456789") || index<1 || index>int(s.sections.size()))
                        return fail("Section numbers start at 1 and follow timeline order.");
                    order.push_back(s.sections[size_t(index-1)].id);
                }
            Session version;
            if(auto r=sectionMarkers::publishVersion(s,order,dest.getFileNameWithoutExtension(),version,dest,
                args.contains("--thaw-in-copy")?FrozenSectionPolicy::thawInCopy:FrozenSectionPolicy::requireThawed);r.failed())
                return fail(r.getErrorMessage());
        }
    }
    std::cout<<dest.getFullPathName()<<'\n';
    return 0;
}
}
