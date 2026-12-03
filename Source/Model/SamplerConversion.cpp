#include "SamplerConversion.h"
#include "BeatMapping.h"
#include "ChannelRack.h"
#include "MidiFiles.h"
#include "ProjectMedia.h"
#include "PublishFile.h"
#include "SamplerStateFiles.h"
#include "SectionMarkers.h"
#include "../Engine/ClipLevels.h"
#include <juce_cryptography/juce_cryptography.h>

namespace studio::samplerConversion
{
using namespace juce;
Result fromClip(const Session& s,int ti,int ci,Source& result)
{
    if(!isPositiveAndBelow(ti,int(s.tracks.size())))return Result::fail("Select an audio track.");
    const auto& t=s.tracks[size_t(ti)];
    if(t.type!="audio" || !isPositiveAndBelow(ci,int(t.clips.size())))return Result::fail("Select an audio clip.");
    Source next;next.clock=clipLevels::timing(s);next.trackId=t.id;next.clip=t.clips[size_t(ci)];next.clipId=next.clip.id;
    next.name=next.clip.name.isNotEmpty()?next.clip.name:t.name;
    next.fingerprint=beatmap::sourceFingerprint(s,next.clip);
    result=std::move(next);return Result::ok();
}
Result fromTake(const Session& s,const File& audio,const String& name,double beat,Source& result)
{
    if(!audio.isAChildOf(s.folder) || audio.isSymbolicLink() || !audio.existsAsFile() || !std::isfinite(beat) || beat<0)
        return Result::fail("Choose a collected audio take and a valid insertion position.");
    AudioFormatManager formats;formats.registerBasicFormats();
    std::unique_ptr<AudioFormatReader> reader(formats.createReaderFor(audio));
    if(!reader || reader->lengthInSamples<1 || reader->sampleRate<=0)return Result::fail("Could not read the take audio.");
    Source next;next.clock=clipLevels::timing(s);next.name=name;next.clip.name=name;next.clip.beat=beat;
    const ConductorMap clock(s);
    next.clip.length=clock.beatAfterSeconds(beat,reader->lengthInSamples/reader->sampleRate)-beat;
    if(beat+next.clip.length>clock.barStart(maxProjectBars))return Result::fail("The take exceeds the arrangement limit.");
    next.clip.file=audio.getRelativePathFrom(s.folder).replaceCharacter('\\','/');
    next.fingerprint=beatmap::sourceFingerprint(s,next.clip);
    result=std::move(next);return Result::ok();
}
Result print(const Source& source,const File& target,const samplerSlices::Cancel& cancel)
{
    Clip clip=source.clip;clip.gain.muted=false;
    return clipLevels::print(source.clock,clip,target,cancel);
}

namespace
{
Result validatePrintedSource(const Session& session, const Source& source, const samplerSlices::Plan& plan)
{
    if (session.folder != source.clock.folder || plan.startBeat != source.clip.beat ||
        plan.endBeat != source.clip.beat + source.clip.length)
        return Result::fail("Reopen the instrument review on its current project and source.");
    if (session.bpm != source.clock.bpm ||
        JSON::toString(conductorSettings(session), true, 17) != JSON::toString(conductorSettings(source.clock), true, 17))
        return Result::fail("The project conductor changed. Open the instrument review again.");
    const Clip* live = &source.clip;
    if (source.trackId.isNotEmpty())
    {
        const auto track = std::find_if(session.tracks.begin(), session.tracks.end(), [&](const auto& item) {
            return item.id == source.trackId && item.type == "audio";
        });
        if (track == session.tracks.end()) return Result::fail("The original audio track is unavailable.");
        const auto clip = std::find_if(track->clips.begin(), track->clips.end(), [&](const auto& item) {
            return item.id == source.clipId;
        });
        if (clip == track->clips.end() || clip->gain != source.clip.gain)
            return Result::fail("The source clip changed. Review its current audio.");
        live = &*clip;
    }
    if (beatmap::sourceFingerprint(session, *live) != source.fingerprint)
        return Result::fail("The source audio changed. Review its current audio.");
    return Result::ok();
}

void describeSelection(DynamicObject& receipt, const Source& source, const samplerSlices::Plan& plan, Range<int64> frames)
{
    receipt.setProperty("originalSource", source.clip.file);
    receipt.setProperty("sourceTrack", source.trackId);
    receipt.setProperty("sourceClip", source.clipId);
    receipt.setProperty("printSHA256", plan.sourceSHA256);
    receipt.setProperty("sampleRate", plan.rate);
    receipt.setProperty("channels", plan.channels);
    receipt.setProperty("printFrames", int64(plan.frames));
    receipt.setProperty("firstFrame", frames.getStart());
    receipt.setProperty("endFrame", frames.getEnd());
}

Result validatePadSource(const Session& session, const PadInput& input)
{
    if (auto valid = validatePrintedSource(session, input.source, input.plan); valid.failed()) return valid;
    const auto& source = input.source;
    if (source.clip.file.isNotEmpty())
    {
        File original;
        if (auto resolved = projectMedia::resolvePath(session.folder, source.clip.file, original); resolved.failed())
            return resolved;
        if (original == input.printed && (source.trackId.isNotEmpty() || source.clip.gain != ClipGain{} ||
                                         source.clip.elastic.enabled || source.clip.elastic.pitchSemitones != 0. ||
                                         !source.clip.takes.empty() || source.clip.offset != 0.))
            return Result::fail("Print the edited arrangement clip before adding it to a kit.");
    }
    for (const auto& lane : source.clip.takes)
        if (input.printed == session.folder.getChildFile(lane.file))
            return Result::fail("Print the edited arrangement clip before adding it to a kit.");
    return Result::ok();
}

Result publishInstrument(Session& session, Track instrument, const String& suffix, const char* receiptName,
                         DynamicObject& receipt, const std::function<Result()>& verify, int& firstNew, File& collection,
                         const samplerSlices::Cancel& cancel)
{
    const auto stopped = [&] { return cancel && cancel(); };
    const auto cancelled = [] { return Result::fail("Instrument preparation canceled."); };
    if (stopped()) return cancelled();
    if (auto valid = verify(); valid.failed()) return valid;
    File parent;
    if (auto resolved = projectMedia::resolvePath(session.folder, "Sources/Sampler", parent); resolved.failed())
        return resolved;
    if (auto result = parent.createDirectory(); result.failed()) return result;
    const auto destination = parent.getNonexistentChildFile(sectionMarkers::fileStem(instrument.name) + suffix, {});
    const auto stage = parent.getChildFile(".pending-" + Uuid().toString());
    if (auto result = stage.createDirectory(); result.failed()) return result;
    const ScopeGuard discard{[&] { if (stage.isDirectory()) stage.deleteRecursively(); }};

    Session media;
    media.tracks.push_back(instrument);
    if (stopped()) return cancelled();
    if (auto result = samplerFiles::collect(media, session.folder); result.failed()) return result;
    instrument.instrumentPlugin.samplerState = media.tracks.front().instrumentPlugin.samplerState;
    receipt.setProperty("version", 1);
    receipt.setProperty("name", instrument.name);
    receipt.setProperty("trackId", instrument.id);
    if (const auto& ref = instrument.instrumentPlugin.samplerState)
        receipt.setProperty("samplerState", samplerFiles::encodeRef(*ref));
    else
    {
        MemoryBlock small;
        if (!small.fromBase64Encoding(instrument.instrumentPlugin.state))
            return Result::fail("Could not verify the compiled instrument state.");
        receipt.setProperty("inlineState", instrument.instrumentPlugin.state);
        receipt.setProperty("stateSHA256", SHA256(small).toHexString());
    }
    if (!stage.getChildFile(receiptName).replaceWithText(JSON::toString(var(&receipt), false, 17)))
        return Result::fail("Could not save the sampler instrument receipt.");

    Session next = session;
    const int index = int(next.tracks.size());
    next.tracks.push_back(std::move(instrument));
    if (stopped()) return cancelled();
    if (auto valid = verify(); valid.failed()) return valid;
    if (!publishNewFile(stage, destination)) return Result::fail("Could not publish the sampler instrument collection.");
    session = std::move(next);
    firstNew = index;
    collection = destination;
    return Result::ok();
}
} // namespace

Result insertChromatic(Session& session, const Source& source, const File& printed, const samplerSlices::Plan& plan,
                       const samplerSlices::ChromaticSettings& settings, int& firstNew, File& collection,
                       const samplerSlices::Cancel& cancel)
{
    if (cancel && cancel()) return Result::fail("Instrument preparation canceled.");
    const auto verify = [&] { return validatePrintedSource(session, source, plan); };
    if (auto valid = verify(); valid.failed()) return valid;
    Track instrument;
    if (auto built = samplerSlices::buildChromaticTrack(printed, plan, settings, source.name, instrument, cancel);
        built.failed()) return built;
    DynamicObject::Ptr receipt = new DynamicObject;
    receipt->setProperty("format", chromaticReceiptFormat);
    describeSelection(*receipt, source, plan, settings.frames);
    receipt->setProperty("rootMidi", settings.rootMidi);
    receipt->setProperty("fineCents", int(std::round(settings.fineCents)));
    if (settings.loop)
    {
        receipt->setProperty("loopInFrame", settings.loop->frames.getStart());
        receipt->setProperty("loopOutFrame", settings.loop->frames.getEnd());
        receipt->setProperty("loopCrossfadeFrames", settings.loop->crossfadeFrames);
    }
    return publishInstrument(session, std::move(instrument), " instrument", chromaticReceiptFile, *receipt,
                             verify, firstNew, collection, cancel);
}

Result insertPadKit(Session& session, const String& kitName, const std::vector<PadInput>& inputs,
                    int& firstNew, File& collection, const samplerSlices::Cancel& cancel)
{
    if (inputs.empty() || inputs.size() > maxKitPads)
        return Result::fail("Choose between 1 and 16 pads for the kit.");
    const auto verify = [&]() -> Result {
        for (size_t i = 0; i < inputs.size(); ++i)
        {
            if (cancel && cancel()) return Result::fail("Instrument preparation canceled.");
            if (auto result = validatePadSource(session, inputs[i]); result.failed())
                return Result::fail("Pad " + String(int(i + 1)) + ". " + result.getErrorMessage());
        }
        return Result::ok();
    };
    if (auto valid = verify(); valid.failed()) return valid;
    std::vector<samplerSlices::PadSample> samples;
    samples.reserve(inputs.size());
    Array<var> pads;
    for (size_t i = 0; i < inputs.size(); ++i)
    {
        const auto& input = inputs[i];
        auto label = input.name.trim().substring(0, 80);
        if (label.isEmpty()) label = input.source.name.trim().substring(0, 80);
        if (label.isEmpty()) label = "Pad " + String(int(i + 1));
        samples.push_back({input.printed, input.plan, input.frames, label});
        DynamicObject::Ptr pad = new DynamicObject;
        pad->setProperty("name", label);
        pad->setProperty("midiNote", firstKitNote + int(i));
        describeSelection(*pad, input.source, input.plan, input.frames);
        pads.add(var(pad.get()));
    }
    Track instrument;
    if (auto result = samplerSlices::buildPadKitTrack(samples, kitName, instrument, cancel); result.failed()) return result;
    DynamicObject::Ptr receipt = new DynamicObject;
    receipt->setProperty("format", kitReceiptFormat);
    receipt->setProperty("pads", pads);
    return publishInstrument(session, std::move(instrument), " kit", kitReceiptFile, *receipt,
                             verify, firstNew, collection, cancel);
}

Result insert(Session& session,const Source& source,const File& wave,const samplerSlices::Plan& plan,
              std::vector<Track> pages,bool muteOriginal,int& firstNew,File& collection)
{
    if(session.folder!=source.clock.folder || pages.empty())return Result::fail("Reopen the slice editor on this project.");
    if(session.bpm!=source.clock.bpm || JSON::toString(conductorSettings(session),true,17)!=JSON::toString(conductorSettings(source.clock),true,17))
        return Result::fail("The project conductor changed. Review the slices at the new timing.");
    if(!wave.existsAsFile() || SHA256(wave).toHexString()!=plan.sourceSHA256)return Result::fail("The printed source changed.");
    Session next=session;
    Track* original=nullptr;Clip* clip=nullptr;
    if(source.trackId.isNotEmpty())
    {
        auto it=std::find_if(next.tracks.begin(),next.tracks.end(),[&](const auto& t){return t.id==source.trackId;});
        if(it==next.tracks.end())return Result::fail("The original audio track is no longer available.");
        original=&*it;auto item=std::find_if(it->clips.begin(),it->clips.end(),[&](const auto& c){return c.id==source.clipId;});
        if(item==it->clips.end() || beatmap::sourceFingerprint(next,*item)!=source.fingerprint || item->gain!=source.clip.gain)
            return Result::fail("The source clip changed. Review its current performance.");
        if(muteOriginal && it->freeze)return Result::fail("Thaw the source track before muting its original clip.");
        clip=&*item;
    }
    auto finalParent=next.folder.getChildFile("Sources/Sampler");
    if(finalParent.isSymbolicLink() || finalParent.getParentDirectory().isSymbolicLink())return Result::fail("Choose a project-local sampler folder.");
    if(auto r=finalParent.createDirectory();r.failed())return r;
    auto destination=finalParent.getNonexistentChildFile(sectionMarkers::fileStem(source.name)+" slices",{});
    const auto stage=finalParent.getChildFile(".pending-"+Uuid().toString());
    if(auto r=stage.createDirectory();r.failed())return r;
    const ScopeGuard discard{[&]{if(stage.isDirectory())stage.deleteRecursively();}};
    if(!wave.copyFileTo(stage.getChildFile("Printed source.wav")))return Result::fail("Could not collect the edited sample.");
    const auto relative=destination.getRelativePathFrom(next.folder).replaceCharacter('\\','/')+"/";
    const int index=int(next.tracks.size());
    Track strip=makeTrack("group",source.name+" slices",index+int(pages.size()));
    channelRack::Preset fx;
    if(original)
    {
        if(auto r=channelRack::capture(next,int(original-next.tracks.data()),source.name+" effects",fx);r.failed())return r;
        strip.gain=original->gain;strip.pan=original->pan;strip.colour=original->colour;strip.outputId=original->outputId;
        strip.automation=original->automation;strip.panAutomation=original->panAutomation;
        strip.sends=original->sends;strip.mute=original->mute;strip.solo=original->solo;
        if(muteOriginal)
        {
            // Clip-gain bypass also bypasses its mute. Undo restores both original settings.
            clip->gain.bypassed=false;
            clip->gain.muted=true;
        }
    }
    const bool group=pages.size()>1, transferStrip=original!=nullptr;
    next.bars=jmax(next.bars,ConductorMap(next).barsForEnd(plan.endBeat));
    Array<var> pagesJson;
    for(size_t i=0;i<pages.size();++i)
    {
        auto& t=pages[i];const auto filename=String(int(i+1)).paddedLeft('0',2)+" - Slices.mid";
        if(t.clips.empty() || t.type!="midi")return Result::fail("The slice compiler did not produce a MIDI phrase.");
        if(group)t.outputId=strip.id;
        else if(transferStrip){t.gain=strip.gain;t.pan=strip.pan;t.colour=strip.colour;t.outputId=strip.outputId;t.sends=strip.sends;
            t.automation=strip.automation;t.panAutomation=strip.panAutomation;t.mute=strip.mute;t.solo=strip.solo;}
        for(auto& c:t.clips)c.file=relative+filename;
        next.tracks.push_back(std::move(t));
        const auto& added=next.tracks.back();
        DynamicObject::Ptr row=new DynamicObject;row->setProperty("trackId",added.id);row->setProperty("midi",filename);pagesJson.add(var(row.get()));
        if(auto r=exportMidi(next,index+int(i),stage.getChildFile(filename));r.failed())return r;
    }
    if(group)next.tracks.push_back(std::move(strip));
    if(transferStrip)
    {
        channelRack::Applied applied;
        if(auto r=channelRack::apply(next,group?int(next.tracks.size())-1:index,fx,channelRack::Scope::effects,applied);r.failed())return r;
    }
    Array<var> marks;for(auto f:plan.boundaries)marks.add(int64(f));
    DynamicObject::Ptr receipt=new DynamicObject;receipt->setProperty("format","Undercut sampler slices");receipt->setProperty("version",1);
    receipt->setProperty("source","Printed source.wav");receipt->setProperty("sha256",plan.sourceSHA256);receipt->setProperty("sampleRate",plan.rate);
    receipt->setProperty("startBeat",plan.startBeat);receipt->setProperty("endBeat",plan.endBeat);
    receipt->setProperty("sourceTrack",source.trackId);receipt->setProperty("sourceClip",source.clipId);
    receipt->setProperty("boundaries",marks);receipt->setProperty("pages",pagesJson);
    if(!stage.getChildFile("Slices.json").replaceWithText(JSON::toString(var(receipt.get()),false,17),false,false,"\n") ||
       !publishNewFile(stage,destination))return Result::fail("Could not publish this slice collection.");
    session=std::move(next);firstNew=index;collection=destination;return Result::ok();
}
}
