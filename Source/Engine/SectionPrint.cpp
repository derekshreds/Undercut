#include "SectionPrint.h"
#include "Render.h"
#include "../Model/SectionMarkers.h"
#include "../Model/Timeline.h"
#include "../Model/PublishFile.h"
#include <juce_cryptography/juce_cryptography.h>

namespace studio::sectionPrint
{
using namespace juce;
std::vector<Region> regions(const Session& s,bool loop)
{
    std::vector<Region> result;
    if (s.sections.empty())return result;
    const ConductorMap clock(s);
    const auto selection=timeline::bounds(s,loop,clock);
    const auto origin=clock.beatToFrame(selection.getStart(),s.renderRate);
    for(size_t i=0;i<s.sections.size();++i)
    {
        const auto& marker=s.sections[i];
        const auto next=i+1<s.sections.size()?s.sections[i+1].beat:clock.barStart(s.bars);
        const auto range=selection.getIntersectionWith({marker.beat,next});
        if(range.isEmpty())continue;
        result.push_back({marker,range.getStart(),range.getEnd(),
            clock.beatToFrame(range.getStart(),s.renderRate)-origin,clock.beatToFrame(range.getEnd(),s.renderRate)-origin});
    }
    if(!result.empty())result.back().endFrame+=std::llround(s.exportTailSeconds*s.renderRate);
    return result;
}
std::unordered_map<String,String> waveCues(const Session& s,bool loop)
{
    std::unordered_map<String,String> values;
    if(s.sections.empty())return values;
    const auto cues=regions(s,loop);
    for(size_t i=0;i<cues.size();++i)
    {
        const auto n=String(int(i)),id=String(int(i+1));
        values["Cue"+n+"Identifier"]=id;
        values["Cue"+n+"Offset"]=String(int64(cues[i].firstFrame));
        values["CueLabel"+n+"Identifier"]=id;
        values["CueLabel"+n+"Text"]=cues[i].section.name;
    }
    values["NumCueLabels"]=values["NumCuePoints"]=String(int(cues.size()));
    return values;
}
Result Batch::begin(const Session& s,bool loop,const File& newFolder)
{
    if(staging!=File{} || newFolder==File{} || newFolder.exists() || newFolder.isSymbolicLink())
        return Result::fail("Choose a new directory for the section prints.");
    if(auto r=sectionMarkers::validate(s);r.failed())return r;
    cuts=regions(s,loop);
    if(cuts.empty())return Result::fail("Add a named song section before exporting.");
    for(const auto& cut:cuts)
        if(cut.endFrame<=cut.firstFrame)return Result::fail("A section is shorter than one sample at this export rate.");
    if(auto r=newFolder.getParentDirectory().createDirectory();r.failed())return r;
    destination=newFolder;
    staging=freshChild(newFolder.getParentDirectory(), ".pending-sections-");
    project=s.name;rate=s.renderRate;bits=s.renderBits;tail=std::llround(s.exportTailSeconds*rate);
    return staging.createDirectory();
}
Result Batch::finish()
{
    if(staging==File{} || cuts.empty())return Result::fail("The section export has no pending master.");
    WavAudioFormat wav;
    auto stream=masterFile().createInputStream();
    if(!stream)return Result::fail("Could not read the continuous master.");
    std::unique_ptr<AudioFormatReader> reader(wav.createReaderFor(stream.release(),true));
    if(!reader || reader->lengthInSamples!=cuts.back().endFrame || reader->sampleRate!=rate ||
       int(reader->bitsPerSample)!=bits || reader->numChannels!=2)
        return Result::fail("The continuous master has an unexpected format or duration.");
    Array<var> rows;
    for(size_t i=0;i<cuts.size();++i)
    {
        const auto& cut=cuts[i];
        auto file=staging.getChildFile(String(int(i+1)).paddedLeft('0',2)+" "+sectionMarkers::fileStem(cut.section.name)+".wav");
        auto writer=openWav(file,rate,2,bits);
        if(!writer || writer->isFloatingPoint()!=reader->usesFloatingPointData ||
           !writer->writeFromAudioReader(*reader,cut.firstFrame,cut.endFrame-cut.firstFrame) || !writer->flush())
            return Result::fail("Could not write section "+cut.section.name);
        writer.reset();
        DynamicObject::Ptr row=new DynamicObject;
        row->setProperty("id",cut.section.id);row->setProperty("name",cut.section.name);
        row->setProperty("colour",cut.section.colour.toString());row->setProperty("file",file.getFileName());
        row->setProperty("startBeat",cut.startBeat);row->setProperty("endBeat",cut.endBeat);
        row->setProperty("firstFrame",int64(cut.firstFrame));row->setProperty("endFrame",int64(cut.endFrame));
        row->setProperty("sha256",SHA256(file).toHexString());rows.add(var(row.get()));
    }
    reader.reset();
    DynamicObject::Ptr receipt=new DynamicObject;
    receipt->setProperty("format","Undercut section prints");receipt->setProperty("version",1);
    receipt->setProperty("project",project);receipt->setProperty("master",masterFile().getFileName());
    receipt->setProperty("masterSHA256",SHA256(masterFile()).toHexString());
    receipt->setProperty("tailFrames",int64(tail));receipt->setProperty("sampleRate",rate);receipt->setProperty("bitDepth",bits);
    receipt->setProperty("sections",rows);
    if(!staging.getChildFile("Sections.json").replaceWithText(JSON::toString(var(receipt.get()),false,17),false,false,"\n"))
        return Result::fail("Could not write the section print receipt.");
    if(!publishNewFile(staging,destination))return Result::fail("Could not publish the section prints at the new path.");
    staging=File{};
    return Result::ok();
}
Batch::~Batch()
{
    if(staging!=File{})staging.deleteRecursively();
}
}
