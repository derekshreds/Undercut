#include "FreezeRender.h"
#include "../Model/Conductor.h"
#include "../Model/PublishFile.h"
#include "../Model/FreezeHistory.h"
#include <algorithm>
#include <cmath>

namespace studio::freezeRender
{
namespace
{
using juce::Result;
using Frame = std::int64_t;
constexpr int block = 512;
constexpr Frame reserveBytes = 64 * 1024 * 1024;
constexpr Frame maxPcmBytes = Frame(4) * 1024 * 1024 * 1024 - 65536;

struct OwnedFolder
{
    juce::File folder;
    bool owned = false;
    ~OwnedFolder()
    {
        if (owned)
            folder.deleteRecursively();
    }
};
bool stopped(const freeze::Cancel& cancel) { return cancel && cancel(); }
} // namespace

namespace
{
Playback::Stamp stamp(const juce::File& file)
{
    return {file, file.getSize(), file.getLastModificationTime(), file.getFileIdentifier()};
}
bool unchanged(const Playback::Stamp& old)
{
    const auto current = stamp(old.file);
    return old.bytes > 0 && current.bytes == old.bytes && current.modified == old.modified &&
           current.id == old.id;
}
} // namespace
bool Playback::matches(const juce::File& folder, const TrackFreeze& f) const
{
    if(outputs.size()!=f.outputs.size() || receipt.outputs.size()!=f.outputs.size())return false;
    for(size_t i=0;i<f.outputs.size();++i)
    {
        const auto& requested=f.outputs[i];
        const auto& captured=receipt.outputs[i];
        auto it=outputs.find(requested.bus);
        if(it==outputs.end() || requested.bus!=captured.bus || requested.channels!=captured.channels ||
           requested.sha256!=captured.sha256 || requested.leadSha256!=captured.leadSha256 ||
           !unchanged(it->second.audioStamp) || (it->second.lead && !unchanged(it->second.leadStamp)))return false;
    }
    return folder == project && f.id == receipt.id && f.startFrame == receipt.startFrame &&
           f.sampleRate == receipt.sampleRate && f.frames == receipt.frames && f.mainFile == receipt.mainFile &&
           f.keyFile == receipt.keyFile && f.mainSha256 == receipt.mainSha256 &&
           f.keySha256 == receipt.keySha256 && f.mainLatencyFrames == receipt.mainLatencyFrames &&
           f.keyLatencyFrames == receipt.keyLatencyFrames && f.mainLeadSha256 == receipt.mainLeadSha256 &&
           f.keyLeadSha256 == receipt.keyLeadSha256 && unchanged(mainStamp) &&
           (main == key || unchanged(keyStamp)) && (!mainLead || unchanged(mainLeadStamp)) &&
           (!keyLead || keyLead == mainLead || unchanged(keyLeadStamp));
}
Result open(const juce::File& directory, const TrackFreeze& state, bool sealed,
            std::shared_ptr<const Playback>& out)
{
    auto p = std::make_shared<Playback>();
    p->project = directory;
    p->receipt = state;
    juce::File main, key;
    if (auto ok = freeze::resolveFile(directory, state, false, main); ok.failed())
        return ok;
    if (auto ok = freeze::resolveFile(directory, state, true, key); ok.failed())
        return ok;
    p->mainStamp = stamp(main);
    p->keyStamp = stamp(key);
    if (!sealed)
        if (auto ok = freeze::verifyMedia(directory, state); ok.failed())
            return ok;
    auto map =
        [&](const juce::File& file, std::shared_ptr<juce::MemoryMappedAudioFormatReader>& reader, Frame frames)
    {
        reader.reset(juce::WavAudioFormat().createMemoryMappedReader(file));
        return reader && reader->usesFloatingPointData && reader->bitsPerSample == 32 &&
               reader->numChannels == 2 && reader->lengthInSamples == frames &&
               reader->sampleRate == state.sampleRate && reader->mapEntireFile();
    };
    if (!map(main, p->main, state.frames))
        return Result::fail("Cannot map frozen program: " + main.getFileName());
    if (main == key)
        p->key = p->main;
    else if (!map(key, p->key, state.frames))
        return Result::fail("Cannot map frozen sidechain: " + key.getFileName());
    auto loadLead = [&](bool key, int frames, Playback::Stamp& st,
                        std::shared_ptr<juce::MemoryMappedAudioFormatReader>& mapped)
    {
        if (!frames)
            return Result::ok();
        juce::File file;
        if (auto r = freeze::resolveLead(directory, state, key, file); r.failed())
            return r;
        st = stamp(file);
        return map(file, mapped, frames) ? Result::ok()
                                         : Result::fail("Cannot map frozen lead-in: " + file.getFileName());
    };
    if (auto r = loadLead(false, state.mainLatencyFrames, p->mainLeadStamp, p->mainLead); r.failed())
        return r;
    if (main == key)
    {
        p->keyLead = p->mainLead;
        p->keyLeadStamp = p->mainLeadStamp;
    }
    else if (auto r = loadLead(true, state.keyLatencyFrames, p->keyLeadStamp, p->keyLead); r.failed())
        return r;
    for(const auto& bus:state.outputs)
    {
        juce::File file;
        if(auto r=freeze::resolveOutput(directory,state,bus.bus,false,file);r.failed())return r;
        auto& output=p->outputs[bus.bus];
        output.audioStamp=stamp(file);
        if(!map(file,output.audio,state.frames))return Result::fail("Cannot map frozen instrument output "+juce::String(bus.bus));
        if(state.keyLatencyFrames)
        {
            if(auto r=freeze::resolveOutput(directory,state,bus.bus,true,file);r.failed())return r;
            output.leadStamp=stamp(file);
            if(!map(file,output.lead,state.keyLatencyFrames))return Result::fail("Cannot map frozen output lead-in.");
        }
    }
    if (!p->matches(directory, state))
        return Result::fail("Frozen audio changed while it was being opened.");
    out = std::move(p);
    return Result::ok();
}

Result plan(const Session& original, const juce::String& id, int count, double rate, double tail, Plan& result,
            const freeze::Cancel& cancel)
{
    if (stopped(cancel))
        return Result::fail("Freeze canceled.");
    if (!std::isfinite(rate) || rate != std::round(rate) || rate < 4000 || rate > 768000)
        return Result::fail("Choose a whole-number freeze sample rate between 4 and 768 kHz.");
    if (!(tail >= 0. && tail <= 120.))
        return Result::fail("Freeze tail must be between 0 and 120 seconds.");
    if (auto r = validateConductor(original); r.failed())
        return r;
    auto track = std::find_if(original.tracks.begin(), original.tracks.end(),
                              [&](const auto& ch) { return ch.id == id; });
    if (track == original.tracks.end() || (track->type != "audio" && track->type != "midi"))
        return Result::fail("Freeze an audio or instrument track.");
    if (count < 0 || size_t(count) > track->inserts.size())
        return Result::fail("The chosen freeze boundary no longer exists.");
    const ConductorMap clock(original);
    double end = clock.barStart(std::max(1, original.bars));
    for (const auto& t : original.tracks)
        for (const auto& c : t.clips)
            end = std::max(end, c.beat + c.length);
    Plan next;
    next.index = int(track - original.tracks.begin());
    next.bars = std::max(original.bars, clock.barsForEnd(end));
    const Frame frames = clock.beatToFrame(clock.barStart(next.bars), rate) + std::llround(tail * rate);
    if (frames < 1 || frames > maxPcmBytes / 8)
        return Result::fail("Freeze exceeds the maximum stereo WAV size.");
    if (auto r = freeze::makeState(original, next.index, count, int(rate), 0, frames, next.state, cancel);
        r.failed())
        return r;
    result = std::move(next);
    return Result::ok();
}

Result build(const Session& original, const Plan& plan, juce::AudioFormatManager& files,
             juce::AudioPluginFormatManager& plugins, const juce::KnownPluginList& known,
             std::unique_ptr<RenderGraph>& result)
{
    // Build on the message thread. A refresh reads authored sources and source device state.
    Session s = original;
    s.bars = plan.bars;
    auto& selected = s.tracks[size_t(plan.index)];
    selected.freeze.reset();
    selected.inserts.resize(plan.state.insertIds.size());
    selected.postFx.clear();
    auto graph = std::make_unique<RenderGraph>(s, files, plugins, known, plan.state.sampleRate, block, true, -1,
                                               false, nullptr, plan.index, nullptr, &original);
    if (graph->errors.isNotEmpty())
        return Result::fail(graph->errors);
    result = std::move(graph);
    return Result::ok();
}

Result write(const Session& s, const Plan& plan, RenderGraph& graph, TrackFreeze& result,
             const freeze::Cancel& cancel, const std::function<void(float)>& progress)
{
    if (stopped(cancel))
        return Result::fail("Freeze canceled.");
    auto made = plan.state;
    const auto frames = made.frames;
    const int rate = made.sampleRate;
    const auto delays = graph.freezeDelays();
    const int mainDelay = delays.first, keyDelay = delays.second;
    made.mainLatencyFrames = mainDelay;
    made.keyLatencyFrames = keyDelay;
    juce::File mainFile, keyFile;
    if (auto r = freeze::resolveFile(s.folder, made, false, mainFile); r.failed())
        return r;
    if (auto r = freeze::resolveFile(s.folder, made, true, keyFile); r.failed())
        return r;
    const auto destination = mainFile.getParentDirectory(), root = destination.getParentDirectory();
    if (auto r = root.createDirectory(); r.failed())
        return r;
    if (destination.exists())
        return Result::fail("The immutable freeze destination already exists.");
    const bool separate = mainFile != keyFile;
    const auto required=frames*8*(Frame(made.outputs.size())+(separate?2:1)) +
        (Frame(mainDelay)+(Frame(made.outputs.size())+(separate?1:0))*keyDelay)*8 + reserveBytes;
    if (root.getBytesFreeOnVolume()<required)
        return Result::fail("Insufficient disk space for the frozen performance and instrument outputs.");
    OwnedFolder staging{root.getChildFile("." + made.id + "-preparing-" + juce::Uuid().toString()), false};
    if (auto r = staging.folder.createDirectory(); r.failed())
        return r;
    staging.owned = true;
    // All signals come from the same MIDI performance. Each writer owns its clock because
    // the instrument can render several automation slices while the main chain handles a block.
    struct Writer
    {
        std::unique_ptr<juce::AudioFormatWriter> audio,lead;
        Frame at=0,written=0,leadWritten=0,delay=0;
        bool open(const juce::File& dir,const juce::String& name,const juce::String& before,int rate,int latency)
        {
            delay=latency;
            audio=openWav(dir.getChildFile(name),rate,2,32);
            if(delay)lead=openWav(dir.getChildFile(before),rate,2,32);
            return audio && (!delay || lead);
        }
        bool append(const juce::AudioBuffer<float>& block,int count,Frame frames)
        {
            if(count<0 || count>block.getNumSamples() || block.getNumChannels()!=2)return false;
            const int before=int(std::clamp<Frame>(delay-at,0,count));
            if(before && (!lead || !lead->writeFromAudioSampleBuffer(block,0,before)))return false;
            leadWritten+=before;
            const auto start=std::max(at,delay),end=std::min(at+count,frames+delay);
            if(end>start && !audio->writeFromAudioSampleBuffer(block,int(start-at),int(end-start)))return false;
            written+=std::max<Frame>(0,end-start);
            at+=count;
            return true;
        }
        bool finish(Frame frames)
        {
            bool ok=written==frames && leadWritten==delay && audio && audio->flush() && (!lead || lead->flush());
            lead.reset();audio.reset();return ok;
        }
    };
    Writer main,key;
    if(!main.open(staging.folder,mainFile.getFileName(),freeze::leadName(made,false),rate,mainDelay) ||
       (separate&&!key.open(staging.folder,keyFile.getFileName(),freeze::leadName(made,true),rate,keyDelay)))
        return Result::fail("Cannot create freeze audio files.");
    std::map<int,Writer> outputs;
    const auto buses=graph.instrumentOutputs(plan.index);
    for(auto& output:made.outputs)
    {
        auto it=std::find_if(buses.begin(),buses.end(),[&](const auto& bus){return bus.index==output.bus && bus.active;});
        if(it==buses.end())return Result::fail("Instrument output "+juce::String(output.bus)+" did not activate for the print.");
        output.name=it->name;output.channels=it->channels;
        if(!outputs[output.bus].open(staging.folder,freeze::outputName(output.bus,false),freeze::outputName(output.bus,true),rate,keyDelay))
            return Result::fail("Cannot create frozen instrument output "+juce::String(output.bus));
    }
    bool good=true;Frame at=0;
    graph.setFreezeSink([&](const auto& program,const auto& dry){
        good=good && main.append(program,program.getNumSamples(),frames) &&
             (!separate || key.append(dry,program.getNumSamples(),frames));
    });
    if(!outputs.empty())graph.setFreezeOutputSink([&](int bus,const auto& audio,int count){
        auto it=outputs.find(bus);good=good && it!=outputs.end() && it->second.append(audio,count,frames);
    });
    juce::ScopeGuard detach{[&]{graph.setFreezeSink({});graph.setFreezeOutputSink({});}};
    juce::ScopedNoDenormals noDenormals;
    juce::AudioBuffer<float> buffer(2, block);
    const Frame last = frames + std::max(mainDelay, keyDelay);
    while (at < last)
    {
        if (stopped(cancel))
            return Result::fail("Freeze canceled.");
        const int n = int(std::min<Frame>(block, last - at));
        juce::AudioBuffer<float> slice(buffer.getArrayOfWritePointers(), 2, n);
        graph.render(slice, at, n, true, nullptr, at == 0, false);
        if (!good)
            return Result::fail("Writing frozen audio failed.");
        if (graph.latencyNeedsRefresh())
            return Result::fail("A device changed its latency during freeze.");
        at += n;
        if (progress)
            progress(float(double(at) / last));
    }
    if(!main.finish(frames) || (separate&&!key.finish(frames)))return Result::fail("Incomplete main or key print.");
    for(auto& [bus,writer]:outputs)
        if(!writer.finish(frames))return Result::fail("Incomplete frozen output "+juce::String(bus));
    if (auto r = freeze::checkSources(s.folder, made, cancel); r.failed())
        return r;
    if (stopped(cancel))
        return Result::fail("Freeze canceled.");
    if (auto r = freeze::sealStaged(staging.folder, made, cancel); r.failed())
        return r;
    if (auto r = freeze::writeReceipt(staging.folder, s, plan.index, made); r.failed())
        return r;
    if (stopped(cancel))
        return Result::fail("Freeze canceled.");
    if (!publishNewFile(staging.folder, destination))
        return Result::fail("Could not publish the frozen performance.");
    staging.folder = destination;
    result = std::move(made);
    staging.owned = false;
    return Result::ok();
}
} // namespace studio::freezeRender
