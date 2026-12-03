#include "../Plugins/Meridian.h"
#include "../Source/Engine/FreezeRender.h"
#include "../Source/Engine/PresetInterchange.h"
#include "../Source/Engine/Render.h"
#include <filesystem>
#include <stdexcept>

namespace studio
{
namespace
{
using namespace juce;
using Audio = AudioBuffer<float>;
constexpr int rate = 48000, block = 137, frames = 3100;

void require(bool condition, const String& reason)
{
    if (!condition) throw std::runtime_error(("Instrument output routing: " + reason).toStdString());
}
void ok(Result result) { require(result.wasOk(), result.getErrorMessage()); }

struct Fixture
{
    AudioFormatManager formats;
    AudioPluginFormatManager plugins;
    KnownPluginList catalog;
    Session session;
    Fixture(const File& module)
    {
        formats.registerBasicFormats();
        addDefaultFormatsToManager(plugins);
        auto owner = makeTrack("midi", "Sampler main", 0);
        owner.instrument = "meridian";
        owner.gain = 1;
        session.bars = 1;
        session.bpm = 120;
        session.master = 1;
        session.renderBits = 32;
        meridian::Processor writer;
        meridian::Kit kit;
        for (int pad = 0; pad < 3; ++pad)
        {
            auto sample = std::make_shared<meridian::Sample>();
            sample->name = "Signature " + String(pad);
            sample->pcm.setSize(2, 2400);
            for (int c = 0; c < 2; ++c)
                for (int i=0; i<2400; ++i)
                    sample->pcm.setSample(c,i,float((pad+1)*.08*std::sin((i+17+9*c)*(.031+.009*pad))+.03*c));
            kit.pads[size_t(pad)] = {sample->name, {{sample,1,127}}};
        }
        kit.name = "Output signatures";
        ok(writer.setKit(kit));
        for (int pad = 0; pad < 3; ++pad)
        {
            meridian::PadSettings setting;
            setting.output = pad==2?3:pad; // Deliberately leave Aux 2 disabled.
            setting.velocity = 0;
            writer.setPadSettings(pad,setting);
        }
        MemoryBlock state;
        if (module == File())
        {
            owner.instrumentPlugin.identifier="meridian";
            writer.getStateInformation(state);
        }
        else
        {
            auto bundle=module.hasFileExtension("vst3")?module:module.getChildFile("Meridian.vst3");
            if(!bundle.exists())
            {
                auto found=module.findChildFiles(File::findFilesAndDirectories,true,"Meridian.vst3");
                require(found.size()==1,"Choose a directory containing the Meridian VST3");
                bundle=found[0];
            }
            OwnedArray<PluginDescription> descriptions;
            for(auto* fmt:plugins.getFormats())
                if(fmt->getName()=="VST3")fmt->findAllTypesForFile(descriptions,bundle.getFullPathName());
            require(descriptions.size()==1 && descriptions[0]->name=="Meridian","VST3 class discovery");
            catalog.addType(*descriptions[0]);
            owner.instrumentPlugin.identifier=descriptions[0]->createIdentifierString();
            String why;
            auto external=plugins.createPluginInstance(*descriptions[0],rate,block,why);
            require(external!=nullptr,why);
            MemoryBlock preset;
            ok(presets::capture(writer,"meridian",preset));
            ok(presets::apply(*external,{},preset));
            external->getStateInformation(state);
        }
        owner.instrumentPlugin.state=state.toBase64Encoding();
        Clip pattern;
        pattern.length=1;
        for(int pad=0;pad<3;++pad)pattern.notes.push_back({36+pad,(43.+58.*pad)/24000.,.5,1});
        owner.clips={pattern};
        auto auxiliary=[&](int bus)
        {
            auto t=makeTrack("instrumentOutput","Aux "+String(bus),bus);
            t.instrumentSourceId=owner.id;
            t.instrumentBus=bus;
            return t;
        };
        session.tracks={auxiliary(3),owner,auxiliary(1)};
    }

    std::unique_ptr<RenderGraph> graph(const Session& s,int stem=-1,bool offline=true,bool feed=false)
    {
        auto g=std::make_unique<RenderGraph>(s,formats,plugins,catalog,rate,block,offline,stem,feed);
        require(g->errors.isEmpty(),g->errors);
        return g;
    }
    Audio play(const Session& s,int stem=-1,bool feed=false)
    {
        auto g=graph(s,stem,true,feed);
        Audio result(2,frames),work(2,block);
        result.clear();
        const int lag=g->latency();
        for(int at=0;at<frames+lag;)
        {
            const int n=std::min(block,frames+lag-at);
            Audio view(work.getArrayOfWritePointers(),2,n);
            g->render(view,at,n,true,nullptr,at==0);
            const int skip=std::clamp(lag-at,0,n);
            if(skip<n)for(int c=0;c<2;++c)result.copyFrom(c,at+skip-lag,view,c,skip,n-skip);
            at+=n;
        }
        return result;
    }
};
float difference(const Audio& a,const Audio& b)
{
    float worst=0;
    for(int c=0;c<2;++c)for(int n=0;n<a.getNumSamples();++n)
        worst=std::max(worst,std::abs(a.getSample(c,n)-b.getSample(c,n)));
    return worst;
}
void matches(const Audio& a,const Audio& b,const String& why,float tolerance=2.e-6f)
{
    auto error=difference(a,b);
    require(error<tolerance,why+" (maximum difference "+String(error,8)+")");
}
void add(Audio& a,const Audio& b,float gain=1)
{
    for(int c=0;c<2;++c)a.addFrom(c,0,b,c,0,a.getNumSamples(),gain);
}
void exerciseFreeze(Fixture& fixture, Session session)
{
    session.folder = File(String::fromUTF8(std::filesystem::temp_directory_path().u8string().c_str()))
                         .getChildFile("Undercut-instrument-freeze-" + Uuid().toString());
    ok(session.folder.createDirectory());
    ScopeGuard remove{[&] { session.folder.deleteRecursively(); }};
    auto& owner = session.tracks[1];
    owner.inserts = {PluginSlot{"parallax"}};
    constexpr int aux = 2;
    session.tracks[aux].inserts = {PluginSlot{"eq"}};
    const auto original = fixture.play(session);
    const auto originalAux = fixture.play(session, aux);
    const auto liveGraph = fixture.graph(session, -1, false);
    const auto controlGraph = fixture.graph(session, -1, false);
    auto* liveAuxProcessor = liveGraph->processor(aux, 0);
    require(liveAuxProcessor != nullptr, "auxiliary has no live insert");

    freezeRender::Plan plan;
    ok(freezeRender::plan(session, owner.id, 1, rate, 0, plan, {}));
    std::unique_ptr<RenderGraph> printGraph;
    ok(freezeRender::build(session, plan, fixture.formats, fixture.plugins, fixture.catalog, printGraph));
    TrackFreeze print;
    ok(freezeRender::write(session, plan, *printGraph, print, {}));
    require(print.mainLatencyFrames > print.keyLatencyFrames && print.outputs.size() == 2 &&
                print.outputs[0].bus == 1 && print.outputs[1].bus == 3,
            "freeze retained the pre-FX physical outputs separately from the delayed Main print");
    ok(freeze::verifyMedia(session.folder, print));
    owner.freeze = print;
    ok(saveSession(session));
    Session reopened;
    ok(loadSession(sessionFile(session), reopened));
    auto frozenGraph = fixture.graph(reopened);
    require(!frozenGraph->processor(1,-1) && !frozenGraph->processor(1,0),
            "reopened multi-output freeze loaded the suspended instrument or insert");
    matches(fixture.play(reopened), original, "reopened multi-output freeze preserved the main mix");
    matches(fixture.play(reopened, aux), originalAux, "standalone frozen auxiliary retained its own input clock");

    std::shared_ptr<const freezeRender::Playback> playback;
    ok(freezeRender::open(session.folder, print, false, playback));
    auto damaged = reopened;
    damaged.tracks[1].freeze->outputs.front().sha256 = String::repeatedString("0", 64);
    RenderGraph damagedGraph(damaged, fixture.formats, fixture.plugins, fixture.catalog, rate, block, false);
    require(damagedGraph.errors.isNotEmpty() && damagedGraph.loadedFreezes().empty(),
            "a damaged auxiliary print opened as a valid freeze");
    String recoveryIssue;
    require(!damagedGraph.prepareFreezeInstall(reopened, 1, playback, recoveryIssue) &&
                recoveryIssue.isNotEmpty(),
            "replacing an unreadable freeze must fall back to a graph rebuild");
    String issue;
    auto install = liveGraph->prepareFreezeInstall(reopened, 1, std::move(playback), issue);
    require(bool(install), issue);
    Audio blockBuffer(2, block), controlBuffer(2, block);
    for (int at = 0; at < frames + liveGraph->latency(); at += block)
    {
        if (at == 2 * block)
        {
            install();
            require(!liveGraph->processor(1, -1) && !liveGraph->processor(1, 0) &&
                        liveGraph->processor(aux, 0) == liveAuxProcessor,
                    "live freeze did not suspend only the source instrument and printed prefix");
        }
        liveGraph->render(blockBuffer, at, block, true, nullptr, at == 0);
        controlGraph->render(controlBuffer, at, block, true, nullptr, at == 0);
        matches(blockBuffer, controlBuffer, "hot-installed auxiliary freeze changed rolling playback");
    }

    const float beforeGain = reopened.tracks[aux].gain;
    reopened.tracks[aux].gain = .4f;
    auto remixedAux = originalAux;
    remixedAux.applyGain(reopened.tracks[aux].gain / beforeGain);
    matches(fixture.play(reopened, aux), remixedAux, "auxiliary fader stopped being editable after freeze");
}
void exercise(const File& module)
{
    Fixture f(module);
    const auto& s=f.session;
    auto full=f.graph(s);
    auto layout=full->instrumentOutputs(1);
    require(layout.size()==4 && layout[0].active && layout[1].active && !layout[2].active &&
            layout[3].active && layout[3].channels==2,"selected physical layout and disabled middle bus");
    require(!full->processor(0,-1) && !full->processor(2,-1),"an auxiliary instantiated a second instrument");
    const std::array<int,3> strip{1,2,0};
    std::array<Audio,3> reference;
    for(int pad=0;pad<3;++pad)
    {
        auto direct=s;
        direct.tracks={s.tracks[1]};
        direct.tracks[0].clips[0].notes={s.tracks[1].clips[0].notes[size_t(pad)]};
        reference[size_t(pad)]=f.play(direct);
        require(reference[size_t(pad)].getMagnitude(0,frames)>.025f,"silent reference pad "+String(pad));
        matches(f.play(s,strip[size_t(pad)]),reference[size_t(pad)],"isolated physical bus "+String(pad));
    }
    auto sum=reference[0];
    add(sum,reference[1]);add(sum,reference[2]);
    matches(f.play(s),sum,"three physical outputs reconstruct the unsplit performance");
    auto muted=s;
    muted.tracks[1].mute=true;
    auto auxOnly=reference[1];add(auxOnly,reference[2]);
    matches(f.play(muted),auxOnly,"owner mute affected additional instrument outputs");
    muted.tracks[0].solo=true;
    matches(f.play(muted),reference[2],"soloing an auxiliary with its owner muted");
    auto bus=s;
    auto group=makeTrack("group","Percussion",3), room=makeTrack("return","Room",4);
    group.gain=.7f;room.gain=.4f;
    bus.tracks[2].outputId=group.id;
    bus.tracks[2].gain=.5f;
    bus.tracks[2].sends={{room.id,.25f,true,true,{}}};
    bus.tracks.push_back(group);bus.tracks.push_back(room);
    sum=reference[0];add(sum,reference[2]);add(sum,reference[1],.5f*.7f+.25f*.4f);
    matches(f.play(bus),sum,"independent strip, group, and pre-fader FX send");
    auto pre=f.play(bus,4);
    bus.tracks[2].sends[0].preFader=false;
    pre.applyGain(.5f);
    matches(f.play(bus,4),pre,"post-fader return stem");
    auto master=f.play(bus);
    Audio feeds(2,frames);feeds.clear();
    for(int i:masterFeedTracks(bus))add(feeds,f.play(bus,i,true));
    matches(feeds,master,"additive master feeds");
    exerciseFreeze(f,bus);

    // The owner's insert can key from its own instrument's original Aux 1
    // without accessing Aux 1's fader or introducing mixer feedback.
    PluginSlot compressor;compressor.identifier="compressor";compressor.sidechainTrackId=s.tracks[2].id;
    auto keyed=s;
    keyed.tracks[1].inserts={compressor};
    auto withKey=f.play(keyed,1);
    keyed.tracks[2].mute=true;keyed.tracks[2].gain=.01f;
    matches(f.play(keyed,1),withKey,"dry auxiliary sidechain changed with its fader");
    // Compare against the same compressor driven by a separately rendered known key.
    auto disconnected=keyed;
    disconnected.tracks[1].inserts[0].sidechainTrackId.clear();
    require(difference(f.play(disconnected,1),withKey)>1.e-5f,"sidechain did not affect the processor");

    // Stopped preview, without arming any strip, must traverse the same output.
    auto realtime=f.graph(muted,-1,false);
    require(realtime->beginNoteAudition(s.tracks[1].id,38,1,1,99),"stopped preview");
    Audio work(2,block);
    realtime->render(work,0,block,false);
    require(work.getMagnitude(0,block)>.025f,"aux-only stopped preview is silent");
    realtime->endNoteAudition();
}
}
void checkInstrumentOutputRendering(const juce::File& vstFolder)
{
    exercise({});
    if(vstFolder!=juce::File())exercise(vstFolder);
}
}
