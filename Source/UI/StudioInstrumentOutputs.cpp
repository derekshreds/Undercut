#include "InstrumentOutputsWindow.h"
#include "InstrumentStripLabels.h"
#include "Studio.h"
#include "../Model/Automation.h"
#include "../Model/InstrumentOutputs.h"
#include "../Model/DeviceSlots.h"
#include "../Model/TrackDuplicate.h"
#include "../Model/TrackOrder.h"
#include "../Model/Conductor.h"
#include "../Engine/ElasticAudio.h"
#include <algorithm>

namespace studio
{
using namespace juce;
namespace
{
std::array<std::optional<ParameterInfo>,16> padDestinations(Engine& engine,int track)
{
    std::array<std::optional<ParameterInfo>,16> result;
    for(const auto& p:engine.parameters(track,-1))
    {
        if(!p.discrete)continue;
        for(int i=0;i<16;++i)
            if(p.id=="pad"+String(i+1)+"Output" || p.name=="Pad "+String(i+1)+" Output")
                result[size_t(i)]=p;
    }
    return result;
}
bool meridianInstrument(const Track& t)
{
    const auto id=t.instrumentPlugin.identifier.isNotEmpty()?t.instrumentPlugin.identifier:t.instrument;
    return id=="meridian" || id=="builtin:meridian" ||
           t.instrumentPlugin.classId.equalsIgnoreCase("ABCDEF019182FAEB536748734D657231") ||
           (id.startsWithIgnoreCase("VST3-") && id.containsIgnoreCase("Meridian"));
}
}
void Studio::setupInstrumentOutputs()
{
    auto manage=[this](int index){showInstrumentOutputs(index);};
    arrangement.onInstrumentOutputs=mixer.onInstrumentOutputs=rack.onInstrumentOutputs=manage;
    auto showSource=[this](int child)
    {
        if(!isPositiveAndBelow(child,int(session.tracks.size())))return;
        const int n=instrumentStrip::index(session,session.tracks[size_t(child)].instrumentSourceId);
        if(n>=0){arrangement.selectTrack(n);select(n);}
    };
    arrangement.onShowInstrumentSource=mixer.onShowInstrumentSource=rack.onShowInstrumentSource=showSource;
    arrangement.onDuplicateTrack = mixer.onDuplicateTrack = [this](const String& id, bool performance) {
        duplicateTrack(id, performance);
    };
    arrangement.onMoveTrack = mixer.onMoveTrack = [this](const String& id, const String& before) { moveTrack(id, before); };
    arrangement.canMoveTracks = mixer.canMoveTracks = [this] { return canMoveTracks(); };
    mixer.onRouteOutputs = [this](const StringArray& sources, const String& destination, bool create) {
        if (create) groupMixerOutputs(sources);
        else routeMixerOutputs(sources, destination);
    };
    mixer.onAddSharedSend = [this](const StringArray& sources) { openSharedSend(sources); };
}
bool Studio::canEditInstrumentOutputs() const
{
    return !recording && !exporting && !startupAudioPreparing;
}
bool Studio::canMoveTracks() const
{
    return canEditInstrumentOutputs() && !engine.playing() && !audibleConductor && !writeDirty &&
           !clipPrintCancel && freezeInProgress.isEmpty();
}

void Studio::groupMixerOutputs(const StringArray& sources)
{
    if (!canMoveTracks()) { notify("Stop playback and finish the active edit before grouping channels."); return; }
    if (!commonOutput(session, sources)) { notify("Select channels that share the same output."); return; }
    String name("Group");
    for (int number = 2; std::any_of(session.tracks.begin(), session.tracks.end(),
                                     [&](const auto& track) { return track.name == name; }); ++number)
        name = "Group " + String(number);
    input("Create group for selected channels", "Group name", name,
        [safe = SafePointer<Studio>(this), project = projectOpenRevision, sources](String label) {
            if (safe && safe->projectOpenRevision == project) safe->routeMixerOutputs(sources, {}, std::move(label));
        });
}

void Studio::routeMixerOutputs(const StringArray& sources, const String& destination, std::optional<String> groupName)
{
    if (!canMoveTracks()) { notify("Stop playback and finish the active edit before routing channels."); return; }
    if (!groupName)
    {
        if (auto checked = validateOutputBatch(session, sources, destination); checked.failed())
        { notify(checked.getErrorMessage()); return; }
        if (commonOutput(session, sources) == std::optional<String>(destination)) return;
    }
    auto prior = session;
    engine.capturePluginState(prior);
    auto next = prior;
    int group = -1;
    const auto changed = groupName ? groupOutputBatch(next, sources, *groupName, group) : routeOutputBatch(next, sources, destination);
    if (changed.failed()) { notify(changed.getErrorMessage()); return; }
    const auto selectId = group >= 0 ? next.tracks[size_t(group)].id : channelId(active);
    const int target = group >= 0 ? group : instrumentStrip::index(next, destination);
    const auto label = target < 0 ? String("Master") : next.tracks[size_t(target)].name;
    closeEditor();
    if (auto installed = installInstrumentOutputEdit(std::move(prior), std::move(next), selectId, true); installed.failed())
    { showProblem(installed.getErrorMessage()); return; }
    notify("Routed " + String(sources.size()) + " channels to " + label + ".");
}

void Studio::moveTrack(const String& id, const String& beforeId)
{
    if (!canMoveTracks())
    {
        notify("Stop playback and finish the active audio edit before moving tracks.");
        return;
    }
    const auto move = trackOrder::before(session, id, beforeId);
    if (!move || move->from == move->to) return;
    const auto selected = channelId(active);
    const auto focus = arrangement.trackOrderFocus();
    arrangement.cancelClipGainPreview();
    closeEditor();
    auto prior = session;
    engine.capturePluginState(prior);
    auto next = prior;
    trackOrder::apply(next, *move);
    if (const auto issue = engine.setSession(next, true, true); issue.isNotEmpty())
    {
        showProblem(issue);
        return;
    }
    lastEdit = std::move(prior);
    session = std::move(next);
    checkpoint();
    undoStack.back().trackOrderOnly = true;
    arrangement.refreshTrackOrder(focus);
    select(trackOrder::index(session, selected));
    if (instrumentOutputsWindow) instrumentOutputsWindow->refresh();
    notify("Moved " + session.tracks[size_t(move->to)].name + " to position " + String(move->to + 1) + ".");
}
Result Studio::installInstrumentOutputEdit(Session before,Session next,const String& selectId,bool strict)
{
    if(!canEditInstrumentOutputs())return Result::fail("Finish recording, exporting or preparing project audio before changing the layout.");
    if(sessionFile(before)!=sessionFile(session)||sessionFile(next)!=sessionFile(session))return Result::fail("The active project has changed.");
    stopMidiSource();
    auto issue=engine.setSession(next,true,strict);
    if(strict && issue.isNotEmpty())
        return Result::fail(issue);
    lastEdit=std::move(before);session=std::move(next);checkpoint();
    arrangement.refresh();const auto n=instrumentStrip::index(session,selectId);
    const int choose=n>=0?n:session.tracks.empty()?-1:0;
    if(choose>=0)arrangement.selectTrack(choose);select(choose);
    syncTimelineControls();mixer.repaint();resized();repaint();
    if(issue.isNotEmpty())notify(issue);
    if(instrumentOutputsWindow)instrumentOutputsWindow->refresh();
    return Result::ok();
}
void Studio::replaceTrackInstrument(const String& id,PluginSlot replacement)
{
    const int n=instrumentStrip::index(session,id);
    if(n<0 || !canEditInstrumentOutputs())return;
    const auto& original=session.tracks[size_t(n)];
    if(original.type!="midi")return;
    if(original.freeze){notify("Thaw the instrument before replacing its source.");return;}
    if(auto r=instrumentOutputs::checkReplacement(session,id,replacement);r.failed())
    {showProblem(r.getErrorMessage()+" Open Instrument outputs to change the existing strips.");return;}
    const bool hasOutputs=!instrumentOutputs::children(session,id).empty();
    closeEditor();
    Session before=session;engine.capturePluginState(before);
    Session next=before;auto& target=next.tracks[size_t(n)];const auto old=target.instrumentPlugin.instanceId;
    auto& lanes=target.parameterLanes;
    lanes.erase(std::remove_if(lanes.begin(),lanes.end(),[&](const auto& lane){return lane.instanceId==old;}),lanes.end());
    target.instrument=replacement.identifier;target.instrumentPlugin=std::move(replacement);
    if(auto r=installInstrumentOutputEdit(std::move(before),std::move(next),id,hasOutputs);r.failed())
        showProblem(r.getErrorMessage()+" The original instrument and strips are still active. Open Instrument outputs to change the layout.");
}
void Studio::removeTrackWithOutputs(const String& id)
{
    if(!canEditInstrumentOutputs())return;
    const int n=instrumentStrip::index(session,id);if(n<0)return;
    const auto& t=session.tracks[size_t(n)];const auto children=instrumentOutputs::children(session,id);
    String description;
    if(!children.empty())
    {
        StringArray names;for(int child:children)names.add(session.tracks[size_t(child)].name);
        description="Remove "+t.name+" and "+String(int(children.size()))+(children.size()==1?" output strip":" output strips")+" ("+names.joinIntoString(", ")+")? This removes their inserts, automation and routes together.";
    }
    else if(t.type=="instrumentOutput")
        description="Remove "+t.name+" and its effects, automation and routing? "+instrumentStrip::sourceName(session,t)+" stays in the project.";
    else if(t.type=="return")description="Remove "+t.name+", its FX chain and all sends to this return?";
    else if(t.type=="group")description="Remove "+t.name+" and its FX chain? Its members will feed "+channelOutputName(session,t)+".";
    else description="Remove "+t.name+" and its clips from the arrangement?";
    const auto project=sessionFile(session);
    const auto revision=projectOpenRevision;
    const auto fallback=t.type=="instrumentOutput"?t.instrumentSourceId:String{};
    AlertWindow::showOkCancelBox(MessageBoxIconType::QuestionIcon,"Remove mixer channel?",description+" You can undo this edit.","Remove","Cancel",this,
        ModalCallbackFunction::create([safe=SafePointer<Studio>(this),project,revision,id,fallback](int yes)
        {
            if(!safe || !yes || !safe->canEditInstrumentOutputs() || safe->projectOpenRevision!=revision ||
               sessionFile(safe->session)!=project)return;
            if(instrumentStrip::index(safe->session,id)<0)return;
            safe->closeEditor();
            Session before=safe->session;safe->engine.capturePluginState(before);Session next=before;
            if(auto r=instrumentOutputs::removeTrack(next,id);r.failed()){safe->showProblem(r.getErrorMessage());return;}
            auto r=safe->installInstrumentOutputEdit(std::move(before),std::move(next),fallback,false);
            if(r.failed())safe->showProblem(r.getErrorMessage());
        }));
}
void Studio::duplicateTrack(const String& id, bool includePerformance)
{
    if (!canEditInstrumentOutputs() || audibleConductor || writeDirty || clipPrintCancel || freezeInProgress.isNotEmpty())
    {
        notify("Finish the active audio or automation edit before duplicating tracks.");
        return;
    }
    arrangement.cancelClipGainPreview();
    closeEditor();
    auto before = session;
    engine.capturePluginState(before);
    auto next = std::make_shared<Session>();
    String created;
    if (auto result = trackDuplicate::make(before, id, includePerformance, *next, created); result.failed())
    {
        showProblem(result.getErrorMessage());
        return;
    }
    const auto& copy = next->tracks[size_t(instrumentStrip::index(*next, created))];
    const ConductorMap clock(*next);
    const bool needsPreparation = copy.type == "audio" && std::any_of(copy.clips.begin(), copy.clips.end(),
        [&](const Clip& clip) { return elasticAudio::needsPreparation(clip, clock); });
    auto install = [safe = SafePointer<Studio>(this), before = std::move(before), next, created, includePerformance,
                    owner = projectOpenRevision, serial = editSerial](String error) mutable {
        if (!safe || safe->projectOpenRevision != owner) return;
        if (safe->editSerial != serial || !safe->canEditInstrumentOutputs() || safe->audibleConductor ||
            safe->writeDirty || safe->editor || safe->clipPrintCancel || safe->freezeInProgress.isNotEmpty())
        {
            safe->notify("The arrangement changed before the duplicate was ready.");
            return;
        }
        if (error.isNotEmpty()) { safe->showProblem(error); return; }
        if (auto result = safe->installInstrumentOutputEdit(std::move(before), std::move(*next), created); result.failed())
        {
            safe->showProblem(result.getErrorMessage());
            return;
        }
        safe->notify(includePerformance ? "Duplicated track with the copy muted." : "Duplicated track settings.");
    };
    if (needsPreparation)
    {
        notify("Preparing warped audio for the track copy...");
        engine.stageElastic(*next, std::move(install));
    }
    else install({});
}
void Studio::showInstrumentOutputs(int trackIndex)
{
    if(!isPositiveAndBelow(trackIndex,int(session.tracks.size())))return;
    const auto& selectedTrack=session.tracks[size_t(trackIndex)];
    if(!instrumentStrip::routable(selectedTrack))return;
    const auto id=selectedTrack.type=="instrumentOutput"?selectedTrack.instrumentSourceId:selectedTrack.id;
    const int initial=selectedTrack.type=="instrumentOutput"?selectedTrack.instrumentBus:0;
    const auto project=sessionFile(session);
    const auto revision=projectOpenRevision;
    auto current=[this,project,revision]{return projectOpenRevision==revision && sessionFile(session)==project;};
    auto source=[this,id,current]{return current()?instrumentStrip::index(session,id):-1;};
    InstrumentOutputActions a;
    a.revision=[this]{return editSerial;};
    a.read=[this,source,id]
    {
        InstrumentOutputView view;const int n=source();if(n<0)return view;
        const auto& t=session.tracks[size_t(n)];view.id=id;view.source=t.name;view.colour=t.colour;view.frozen=t.freeze.has_value();
        view.instrument=rack.deviceName(t.instrumentPlugin.identifier.isEmpty()?t.instrument:t.instrumentPlugin.identifier);
        auto buses=engine.instrumentOutputs(n);
        if(t.freeze)
        {
            if(buses.empty())buses.push_back({0,"Main",2,true});
            for(const auto& b:t.freeze->outputs)
                if(std::none_of(buses.begin(),buses.end(),[&](const auto& info){return info.index==b.bus;}))
                    buses.push_back({b.bus,b.name,b.channels,true});
        }
        if(buses.empty())view.issue="The instrument is unavailable. Saved output strips remain in the project.";
        for(const auto& b:buses)
        {
            InstrumentOutputRow row;row.bus=b.index;row.name=b.name.isNotEmpty()?b.name:b.index==0?"Main":"Bus "+String(b.index);row.channels=b.channels;
            row.available=b.channels==1 || b.channels==2;
            row.canCreate=canEditInstrumentOutputs()&&(!t.freeze || std::any_of(t.freeze->outputs.begin(),t.freeze->outputs.end(),[&](const auto& f){return f.bus==b.index;}));
            const int owner=b.index==0?n:instrumentOutputs::find(session,id,b.index);
            if(owner>=0){row.stripId=session.tracks[size_t(owner)].id;row.stripName=session.tracks[size_t(owner)].name;}
            view.buses.push_back(std::move(row));
        }
        for(int ci:instrumentOutputs::children(session,id))
        {
            const auto& c=session.tracks[size_t(ci)];
            if(std::none_of(view.buses.begin(),view.buses.end(),[&](const auto& row){return row.bus==c.instrumentBus;}))
                view.buses.push_back({c.instrumentBus,0,"Bus "+String(c.instrumentBus),c.id,c.name,false,false});
        }
        std::sort(view.buses.begin(),view.buses.end(),[](const auto& l,const auto& r){return l.bus<r.bus;});
        if(meridianInstrument(t) && !t.freeze)
        {
            const auto pads=padDestinations(engine,n);
            if(std::all_of(pads.begin(),pads.end(),[](const auto& p){return p.has_value();}))
                for(const auto& p:pads)view.padOutputs.push_back(jlimit(0,3,roundToInt(p->value*3.f)));
        }
        return view;
    };
    a.create=[this,source,id](int bus)
    {
        if(!canEditInstrumentOutputs())return Result::fail("Finish recording, exporting or preparing project audio before changing the layout.");
        const int n=source();if(n<0)return Result::fail("The source instrument is no longer in the project.");
        const auto available=engine.instrumentOutputs(n);
        auto found=std::find_if(available.begin(),available.end(),[bus](const auto& b){return b.index==bus && (b.channels==1||b.channels==2);});
        if(found==available.end())return Result::fail("This output is unavailable on the current instrument.");
        const auto name=found->name.isNotEmpty()?found->name:"Bus "+String(bus);
        closeEditor();
        Session before=session;engine.capturePluginState(before);Session next=before;int added=-1;
        if(auto r=instrumentOutputs::add(next,id,bus,next.tracks[size_t(n)].name+" / "+name,added);r.failed())return r;
        auto newId=next.tracks[size_t(added)].id;
        return installInstrumentOutputEdit(std::move(before),std::move(next),newId);
    };
    a.showStrip=[this,current](const String& strip)
    {
        if(!current())return;
        auto n=instrumentStrip::index(session,strip);if(n<0)return;
        arrangement.selectTrack(n);select(n);
        if(mixerMode==MixerMode::hidden)setMixerMode(MixerMode::docked);
        getTopLevelComponent()->toFront(true);
    };
    a.openInstrument=[this,source]
    {
        auto i=source();if(i<0)return;
        if(session.tracks[size_t(i)].freeze){notify("Thaw this instrument to open its editor.");return;}
        arrangement.selectTrack(i);select(i);openEditor(i,-1);
    };
    a.remove=[this,current](const String& target){if(current())removeTrackWithOutputs(target);};
    a.rename=[this,project,revision](const String& strip)
    {
        auto i=instrumentStrip::index(session,strip);
        if(i<0 || projectOpenRevision!=revision || sessionFile(session)!=project || !canEditInstrumentOutputs())return;
        input("Rename output strip","Mixer strip name",session.tracks[size_t(i)].name,[safe=SafePointer<Studio>(this),project,revision,strip](String name)
        {
            if(!safe || safe->projectOpenRevision!=revision || sessionFile(safe->session)!=project ||
               !safe->canEditInstrumentOutputs() || (name=name.trim()).isEmpty())return;
            int i=instrumentStrip::index(safe->session,strip);if(i<0 || safe->session.tracks[size_t(i)].name==name)return;
            safe->session.tracks[size_t(i)].name=name;safe->checkpoint();safe->arrangement.refresh();safe->select(safe->active);safe->mixer.repaint();
            if(safe->instrumentOutputsWindow)safe->instrumentOutputsWindow->refresh();
        });
    };
    a.assignPad=[this,source,id](int pad,int bus)
    {
        int i=source();if(i<0||!isPositiveAndBelow(pad,16)||!isPositiveAndBelow(bus,4)||!canEditInstrumentOutputs())return Result::fail("The instrument is unavailable for a routing edit.");
        if(session.tracks[size_t(i)].freeze)return Result::fail("Thaw the source instrument before changing its pads.");
        if(bus>0 && instrumentOutputs::find(session,id,bus)<0)return Result::fail("Create a mixer strip for this auxiliary bus first.");
        const auto options=padDestinations(engine,i);if(!options[size_t(pad)])return Result::fail("This instrument does not expose a compatible pad output.");
        Session before=session;engine.capturePluginState(before);
        if(auto r=engine.setInstrumentParameter(i,*options[size_t(pad)],float(bus)/3.f);r.failed())return r;
        engine.capturePluginState(session);lastEdit=std::move(before);checkpoint();rack.setTrack(active);mixer.repaint();return Result::ok();
    };
    instrumentOutputsWindow=std::make_unique<InstrumentOutputsWindow>(*this,std::move(a),initial);
    instrumentOutputsWindow->setVisible(true);instrumentOutputsWindow->toFront(true);
}
}
