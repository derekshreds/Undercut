#include "ClipLevelsWindow.h"
#include "ControlRoom.h"
#include "../Model/MidiCycle.h"
#include "BeatMapWindow.h"
#include "PitchMidiWindow.h"
#include "WarpWindow.h"
#include "FreezeHistoryWindow.h"
#include "FreezeControls.h"
#include "../Model/Elastic.h"
#include "../Model/FactoryProjects.h"
#include "../Model/KeyedDuck.h"
#include "../Model/StemBatch.h"
#include "../Model/CycleRecording.h"
#include "Studio.h"
#include "AudioPerformanceWindow.h"
#include "ProjectMediaWindow.h"
#include "ExampleBrowser.h"
#include "PanAutomation.h"
#include "SongSectionsWindow.h"
#include "SamplerSliceWindow.h"
#include "ChromaticSampleWindow.h"
#include "PadKitWindow.h"
#include "ProductionNotesWindow.h"
#include "InstrumentOutputsWindow.h"
#include "InstrumentStripLabels.h"
#include "../Model/ProductionNotes.h"
#include "LatencyDesk.h"
#include "../Model/AutomationText.h"
#include "../AI/ScoreGuide.h"
#include "../Model/ProjectMedia.h"
#include "../Engine/MidiTakeCompare.h"
#include "GroupInputs.h"
#include "../Model/AppPaths.h"
#include "../Model/Automation.h"
#include "../Model/ClipBatch.h"
#include "../Model/TrackOrder.h"
#include "../Model/TrackVisibility.h"
#include "../Model/Groove.h"
#include "../Model/MidiFiles.h"
#include "UndercutMark.h"
#include "ProjectTitleArt.h"
#include "RenderReportWindow.h"
#include <StudioArtwork.h>

namespace studio
{
using namespace juce;
namespace
{
constexpr int topHeight = 49, transportHeight = 78, statusHeight = 26;
constexpr auto projectOpenExtensions = "undercut;undercutpack";
String safeName(String name)
{
    return File::createLegalFileName(name).trim().substring(0, 100);
}
PluginSlot newDevice(const String &id)
{
    PluginSlot slot{id, {}, false};
    if (id != "vector" && id != "limiter")
        return slot;
    auto p = createBuiltin(id);
    if (id == "vector")
    {
        for (int i = 0; i < p->getNumPrograms(); ++i)
            if (p->getProgramName(i) == "Stack / Aurora Ceiling")
            {
                p->setCurrentProgram(i);
                break;
            }
    }
    else
        for (auto *item : p->getParameters())
        {
            auto *parameter = dynamic_cast<RangedAudioParameter *>(item);
            if (parameter && parameter->getParameterID() == "truePeak")
            {
                parameter->setValueNotifyingHost(1.f);
                break;
            }
        }
    MemoryBlock bytes;
    p->getStateInformation(bytes);
    slot.state = bytes.toBase64Encoding();
    return slot;
}
String countLabel(int count, const char* noun)
{
    return String(count) + " " + noun + (count == 1 ? "" : "s");
}
int openingTrack(const Session &s)
{
    if (s.tracks.empty())
        return -1;
    const trackVisibility::Rows visible(s);
    if (s.artwork == "builtin:after-hours")
        for (size_t i = 0; i < s.tracks.size(); ++i)
            if (s.tracks[i].type == "midi")
                return visible.visibleIndex(int(i));
    return visible.visibleIndex(0);
}
} // namespace
Studio::Studio(const File &file, const File &previewDirectory)
{
    preview = previewDirectory != File();
    lastFile = appPaths::settingsFile("last-project.txt");
    const auto recent = appPaths::settingsFile("last-project.txt");
    File initial = file;
    if (initial == File() && !preview && recent.existsAsFile())
    {
        auto path = recent.loadFileAsString().trim();
        if (File::isAbsolutePath(path) && File(path).existsAsFile())
            initial = File(path);
    }
    Result result=Result::ok();
    if(initial!=File{})result=loadSession(initial,session);
    else
    {
        // Start a new workspace with an instrument and an audio input. Opening the last session
        // and choosing a produced example remain explicit, independent entry points.
        auto root=preview?previewDirectory:projectsFolder();
        session.name="Untitled";session.folder=root.getNonexistentChildFile("Untitled",{});
        auto synth=makeTrack("midi","Vector Poly",0);synth.instrument="vector";synth.instrumentPlugin=newDevice("vector");
        session.tracks={std::move(synth),makeTrack("audio","Audio",1)};
        result=saveSession(session);
        if(result.wasOk() && !preview)remember();
    }
    if (result.failed())
    {
        status = result.getErrorMessage();
        session.folder =
            (preview ? previewDirectory : projectsFolder()).getNonexistentChildFile("Untitled", "");
        createLayout(session.folder);
    }
    const auto frozenOpening = result.wasOk() && initial != File{} && initial.getFileName() != "Session.undercut" &&
        initial.getSiblingFile("Session.undercut").existsAsFile() ? std::make_shared<const Session>(session) : nullptr;
    for (Component *c : std::initializer_list<Component *>{
             &project,    &devices,         &saveButton,     &exportButton, &play,
             &stopButton, &recordButton,    &rewind,         &loop,         &click,
             &add,        &automation,      &piano,          &zoomIn,       &zoomOut,
             &console,    &arrangeTab,      &importButton,   &expandMixer,  &foldMixer,
             &monitorButton, &overview,   &referenceButton, &generateButton, &length,       &snapButton,
             &viewButton, &positionClock,   &tempo,          &arrangement,  &mixer,
             &rack, &sendsButton, &createReturnButton, &channelOutput,&meter,&guideCover})
        addAndMakeVisible(c);
    setOpaque(true);
    setWantsKeyboardFocus(true);
    project.bare = devices.bare = click.bare = rewind.bare = loop.bare = zoomIn.bare = zoomOut.bare = true;
    guideCover.onClick=[this]{showProductionNotes();};
    loadArtwork();
    exportButton.primary = play.primary = true;
    play.circle = recordButton.circle = stopButton.circle = true;
    console.tab = arrangeTab.tab = true;
    console.bare = arrangeTab.bare = true;
    arrangeTab.active = true;
    expandMixer.bare = foldMixer.bare = true;
    importButton.bare = piano.bare = automation.bare = true;
    expandMixer.setTooltip("Expand the mixer");
    foldMixer.setTooltip("Show or hide the mixer below the arrangement");
    arrangeTab.setTooltip("Arrange tracks and edit clips");
    console.setTooltip("Open the full mixer");
    importButton.setTooltip("Import audio or MIDI at the playhead");
    recordButton.ink = ui::pink;
    recordButton.bare = stopButton.bare = true;
    project.onClick = [this] { projectMenu(); };
    devices.onClick = [this] { settingsMenu(); };
    saveButton.onClick = [this] { save(); };
    exportButton.onClick = [this] { exportMenu(); };
    play.onClick = [this] { transport(); };
    stopButton.onClick = [this] { stop(); };
    rewind.onClick = [this]
    {
        arrangement.onSeek(timeline::bounds(session, false).getStart());
    };
    recordButton.onClick = [this] { record(); };
    recordButton.onContext = [this] { recordMenu(); };
    arrangement.onChooseAudioInput = [this](int track) { chooseAudioInput(track); };
    loop.onClick = [this]
    {
        if(recording) return;
        session.loopEnabled = !session.loopEnabled;
        commitRanges();
    };
    positionClock.onClick = [this]
    {
        session.timeInSeconds = !session.timeInSeconds;
        syncTimelineControls();
        checkpoint();
    };
    snapButton.setTooltip("Choose grid spacing or turn snapping off");
    snapButton.onClick = [this] { snapMenu(); };
    viewButton.setTooltip("Track height, waveform magnification and timeline zoom");
    viewButton.onClick = [this] { viewMenu(); };
    viewButton.bare = true;
    click.setTooltip("Metronome (C)");
    click.onClick = [this]
    {
        click.active = !click.active;
        engine.setMetronome(click.active);
        click.repaint();
    };
    add.onClick = [this] { trackMenu(); };
    automation.onClick = [this]
    {
        automation.active = automating = !automating;
        refreshLane();
        arrangement.setAutomationVisible(automating);
        resized();
        repaint();
    };
    piano.onContext=[this]{
        const auto* t=selected();if(!t || t->type!="midi" || t->freeze || recording)return;
        const auto id=t->id;const int index=arrangement.selectedClipIndex();
        if(!isPositiveAndBelow(index,int(t->clips.size())))return;
        const String clip=t->clips[size_t(index)].id;
        PopupMenu m;m.addItem(1,"Piano roll");m.addItem(2,"MIDI take lanes");m.addItem(3,"Import MIDI take...");
        m.showMenuAsync(PopupMenu::Options().withTargetComponent(&piano),[safe=SafePointer<Studio>(this),id,clip](int choice){
            if(!safe || safe->recording)return;
            const auto* ch=safe->selected();const int ci=safe->arrangement.selectedClipIndex();
            if(!ch || ch->id!=id || ch->freeze || !isPositiveAndBelow(ci,int(ch->clips.size())) || ch->clips[size_t(ci)].id!=clip)return;
            if(choice==1)safe->arrangement.editMidi();
            if(choice==2)safe->arrangement.editMidiTakes(safe->active,ci);
            if(choice==3)safe->importMidiSource(id,clip);
        });
    };
    piano.onClick = [this]
    {
        if (selected() && selected()->type=="audio" && !selected()->clips.empty()) { arrangement.editTakes(); return; }
        if (selected() && selected()->type == "midi")
        {
            const int ci=arrangement.selectedClipIndex();
            if(isPositiveAndBelow(ci,int(selected()->clips.size())) && !selected()->clips[size_t(ci)].midiComp.takes.empty())
            {arrangement.editMidiTakes(active,ci);return;}
            arrangement.editMidi();
            return;
        }
        PopupMenu m;
        m.addSectionHeader("Edit instrument notes");
        for (size_t i = 0; i < session.tracks.size(); ++i)
            if (session.tracks[i].type == "midi")
                m.addItem((int)i + 1, session.tracks[i].name);
        m.addSeparator();
        m.addItem(1000000, "Create instrument track...");
        m.showMenuAsync(PopupMenu::Options().withTargetComponent(&piano),
                        [safe = SafePointer<Studio>(this)](int choice)
                        {
                            if (!safe || choice == 0 || safe->recording)
                                return;
                            int index = choice - 1;
                            if (choice == 1000000)
                            {
                                index = (int)safe->session.tracks.size();
                                safe->session.tracks.push_back(makeTrack("midi", "Ember Synth", index));
                                safe->sync();
                            }
                            if (!isPositiveAndBelow(index, (int)safe->session.tracks.size()))
                                return;
                            safe->arrangement.selectTrack(index);
                            safe->select(index);
                            safe->arrangement.editMidi();
                        });
    };
    zoomIn.onClick = [this] { arrangement.setPixelsPerBeat(arrangement.pixelsPerBeat() * 1.25f); };
    zoomOut.onClick = [this] { arrangement.setPixelsPerBeat(arrangement.pixelsPerBeat() / 1.25f); };
    console.onClick = [this]
    { setMixerMode(mixerMode == MixerMode::expanded ? MixerMode::docked : MixerMode::expanded); };
    arrangeTab.onClick = [this]
    {
        if (mixerMode == MixerMode::expanded)
            setMixerMode(MixerMode::docked);
    };
    expandMixer.onClick = console.onClick;
    channelOutput.editingLocked = [this] { return recording; };
    channelOutput.onRouted = [this] { sync(); };
    channelOutput.onEditInputs = [this] { editGroupInputs(active, channelOutput.getScreenBounds()); };
    channelOutput.onNewGroup = [this](const String& source) { newGroup(source); };
    sendsButton.onClick = [this] { openSends(active); };
    createReturnButton.onClick = [this] { returnMenu(); };
    sendsButton.setTooltip("Edit the selected channel's send destinations, levels and pre/post-fader taps.");
    createReturnButton.setTooltip("Create a group bus or an FX return for Halo Reverb, Echo Delay, or your own effects.");
    foldMixer.onClick = [this]
    { setMixerMode(mixerMode == MixerMode::hidden ? MixerMode::docked : MixerMode::hidden); };
    monitorButton.bare = true;
    monitorButton.setTitle("Hardware monitoring");
    monitorButton.setTooltip("Open the control room. Right-click for speaker mode, listening band and Dim.");
    monitorButton.onClick=[this]{openControlRoom();};
    monitorButton.onContext=[this]{showMonitorOptions(monitorButton,engine,[safe=SafePointer<Studio>(this)]{if(safe)safe->updateMonitorButton();});};
    updateMonitorButton();
    referenceButton.bare = true;
    referenceButton.setTooltip("Loudness-matched reference audition and blind trials. Right-click for saved effect comparisons.");
    referenceButton.onClick = [this] { openReference(); };
    referenceButton.onContext = [this] { effectComparisonMenu(); };
    generateButton.onClick = [this] { openGenerator(); };
    generateButton.setTooltip("Open full-song generation, instrument and sample briefs, and saved takes.");
    importButton.onClick = [this]
    {
        PopupMenu menu;
        menu.addItem(1, "Audio files...");
        menu.addItem(2, "MIDI files...");
        menu.showMenuAsync(PopupMenu::Options().withTargetComponent(&importButton),
                           [safe = SafePointer<Studio>(this)](int choice)
                           {
                               if (safe && choice)
                                   safe->browse(choice == 2);
                           });
    };
    length.bare = true;
    length.onClick = [this] { rangeMenu(); };
    rewind.setTooltip("Return to start (Home)");
    play.setTooltip("Play or pause (Space)");
    stopButton.setTooltip("Stop playback or finish a take");
    recordButton.setTooltip("Record armed tracks (R). Shift-click audio track arms to record more than one. Right-click for monitoring and loop settings.");
    loop.setTooltip("Loop playback (L). With loop-take recording enabled, each audio pass becomes an editable take.");
    devices.setTooltip("Audio, MIDI and plug-in settings");
    piano.setTooltip("Write and edit instrument notes in the piano roll");
    zoomIn.setTooltip("Zoom in horizontally");
    zoomOut.setTooltip("Zoom out horizontally");
    length.setTooltip("Song and loop boundaries, selected section and arrangement length");
    tempo.setEditable(false, true, false);
    tempo.setJustificationType(Justification::centredLeft);
    tempo.setTitle("Tempo at playhead");tempo.setTooltip("Double-click to set the tempo. With a tempo map, this edits the playhead position.");
    meter.bare=true;meter.setTitle("Edit current time signature");meter.setTooltip("Open the conductor to edit the current time signature.");
    meter.onClick=[this]{if(!recording){if(mixerMode==MixerMode::expanded)setMixerMode(MixerMode::docked);arrangement.editMeterAt(engine.position());}};
    tempo.setColour(Label::textColourId, ui::text);tempo.setFont(ui::font(18,true));
    tempo.onTextChange=[this]{
        auto parsed=automation::quantity(tempo.getText());const auto beat=engine.position();
        if(recording||!parsed||parsed->unit.isNotEmpty()||parsed->value<minimumTempo||parsed->value>maximumTempo){refreshConductorReadout(beat);return;}
        double at=session.tempos.empty()?0.:timeline::snap(session,beat,false,conductorMap);auto& nodes=session.tempos;
        if(at==0.){if(session.bpm==parsed->value)return;session.bpm=parsed->value;if(!nodes.empty()&&nodes.front().beat==0.)nodes.front().bpm=session.bpm;}
        else{auto it=std::lower_bound(nodes.begin(),nodes.end(),at,[](const auto& n,double b){return n.beat<b;});if(it!=nodes.end()&&std::abs(it->beat-at)<1.e-8){if(it->bpm==parsed->value)return;it->bpm=parsed->value;}
             else nodes.insert(it,{at,parsed->value,conductorMap.isRampingAt(at)});}
        commitConductor();};
    arrangement.canEditConductor=[this]{return !recording;};arrangement.onConductorChange=[this]{commitConductor();};
    arrangement.onToggleTransport = [this] { transport(); };
    arrangement.onAuditionNote = [this](const String& trackId,int pitch,int channel,float velocity) -> std::uint64_t
    {
        if (recording || engine.playing()) return 0;
        const auto token=engine.beginNoteAudition(trackId,pitch,channel,velocity);
        if (token!=0)
        {
            stopFileAudition();
            if (pitchMidiWindow) pitchMidiWindow->stopPreview();
            if (referenceWindow) referenceWindow->stopAudition();
            if (generator) generator->stopAudition();
            arrangement.stopTakeAudition();
        }
        return token;
    };
    arrangement.onReleaseAudition = [this](std::uint64_t token) { engine.endNoteAudition(token); };
    arrangement.readLiveMidiKeys = [this](int channel) { return engine.liveMidiKeys(channel); };
    arrangement.canEditTakes = [this] { return !recording; };
    arrangement.isTakeCompPlaying = [this] { return engine.playing(); };
    arrangement.onBeginTakeAudition = [this]() -> AudioDeviceManager*
    {
        if(recording || !engine.devices().getCurrentAudioDevice())return nullptr;
        stopFileAudition();
        if(pitchMidiWindow)pitchMidiWindow->stopPreview();
        if(referenceWindow)referenceWindow->stopAudition();
        if(generator)generator->stopAudition();
        engine.stop();return &engine.devices();
    };
    arrangement.onPlayTakeComp = [this](double beat)
    {
        stopMidiSource();
        if(recording)return;
        if(!engine.playing())engine.seek(beat);
        transport();
    };
    arrangement.onMixChange = [this] {
        sync(false);
        undoStack.back().liveHistory = LiveHistory::mixer;
    };
    arrangement.onRangePreview = [this](bool isLoop, std::optional<juce::Range<double>> beats)
    {
        stopMidiSource();
        if (beats) engine.previewRange(isLoop, *beats);
        else engine.setRanges(session);
        syncTimelineControls();
    };
    arrangement.onRangeChange = [this] { commitRanges(); };
    arrangement.onTrackViewChange = [this]
    {
        checkpoint();
        arrangement.refresh();
    };
    arrangement.onGroupFoldChanged = [this]
    {
        checkpoint();
        undoStack.back().groupFoldOnly = true;
    };
    arrangement.onClipGroupsChanged = [this]
    {
        checkpoint();
        undoStack.back().clipGroupsOnly = true;
    };
    arrangement.onSnapChange = [this]
    {
        checkpoint();
        syncTimelineControls();
        arrangement.repaint();
    };
    arrangement.onUndoRedo = [this](bool redo) { undo(redo); };
    arrangement.onChange = [this] { sync(); };
    arrangement.onClipBatchMessage = [this](const String &message) { notify(message); };
    arrangement.onWriteSendThrow = [this] { openSendThrow(arrangement.selectedSendThrowWindows(), false); };
    arrangement.onWriteNoteSendThrow = [this](std::vector<sendThrows::Window> windows) {
        openSendThrow(std::move(windows), true);
    };
    arrangement.onCommitClipBatch = [this](Session next, bool prepareWarp, std::function<void(Result)> done,
                                           bool includeTrackAutomation)
    {
        commitClipBatch(std::move(next), prepareWarp, std::move(done), includeTrackAutomation);
    };
    arrangement.onGuideMidiTake=[this](const String& tr,const String& ci,const String& id){guideMidiSource(tr,ci,id);};
    arrangement.onExportMidiTake=[this](const String& tr,const String& ci,const String& id){exportMidiSource(tr,ci,id);};
    setupClipLevels();
    arrangement.onImportMidiTake=[this](const String& tr,const String& ci){importMidiSource(tr,ci);};
    arrangement.onPrintVectorArpeggio = [this](const String& tr, const String& ci) { printVectorArpeggioClip(tr, ci); };
    setupTrackPrint();
    arrangement.onAuditionMidiTake=[this](const String& tr,const String& ci,const String& id,double beat){return auditionMidiSource(tr,ci,id,beat);};
    arrangement.onStopMidiTakeAudition=[this]{stopMidiSource();};
    arrangement.isMidiTakeAuditioning=[this]{return previewMidiTrack.isNotEmpty();};
    arrangement.onCompareMidiTakes=[this](const String& tr,const String& ci,const String& a,const String& b){compareMidiSources(tr,ci,a,b);};
    arrangement.onCompareMidiRange = [this](const auto& track, const auto& clip, const auto& take, auto beats, auto scope) {
        compareMidiComp(track, clip, take, beats, scope);
    };
    arrangement.onCompareAudioTakes = [this](const auto& tr, const auto& ci, const auto& take, auto beats, auto context)
    {
        compareAudioComp(tr, ci, take, beats, context);
    };
    arrangement.onRevealAudioTakeLane = [this](const auto& track, const auto& clip, const auto& lane) {
        revealPlacedGeneratedTake(track, clip, lane);
    };
    arrangement.onMidiPerformanceChange = [this](const String &id) {
        stopMidiSource();
        if (!engine.updateMidiTrack(session, id))
        {
            sync();
            return;
        }
        checkpoint(id);
        arrangement.refresh();
        dirty = true;
        repaint();
    };
    arrangement.onManageSections = [this](const String& id){ showSongSections(id); };
    arrangement.onSectionsChanged = [this]{ sectionMarkersChanged(); };
    arrangement.onSampleClip=[this]{sliceSelection();};
    arrangement.onChromaticSample=[this]{sliceSelection(true);};
    arrangement.onPadKitFromClips=[this]{padKitFromClips();};
    arrangement.onAddTrack = [this] { trackMenu(); };
    arrangement.onMapBeats = [this] { openBeatMapper(); };
    arrangement.onCaptureAudioGroove = [this] { openBeatMapper(TimingDesk::capture); };
    arrangement.onCreateAudioTriggers = [this] { openBeatMapper(TimingDesk::triggers); };
    arrangement.onCreatePitchedMidi = [this] { openPitchedMidi(); };
    arrangement.onDraftAudioVariation = [this](const String& track, const String& clip) {
        draftAudioVariation(GenerateWindow::AudioReferenceScope::clip, track, clip);
    };
    arrangement.onDropGeneratedTake = [this](const lyria::Take& dragged, double beat, const String& trackId)
    {
        if (recording || exporting || startupAudioPreparing || audibleConductor || writeDirty)
            return Result::fail("Finish the current recording, export or automation edit before placing a take.");
        if (!dragged.audio.isAChildOf(session.folder))
            return Result::fail("Open the project that owns this take.");

        Clip original;
        original.file = dragged.audio.getRelativePathFrom(session.folder).replaceCharacter('\\', '/');
        lyria::Take verified;
        if (auto result = lyria::readPlacedTakeSource(session.folder, original, verified); result.failed()) return result;
        if (verified.audio != dragged.audio || verified.requestId != dragged.requestId || verified.duration != dragged.duration)
            return Result::fail("The saved take changed. Drag it again from Generate.");
        lyria::ExcerptSource source;
        if (auto result = lyria::inspectExcerptSource(session.folder, verified, source); result.failed()) return result;
        if (std::abs(verified.duration * source.sampleRate - double(source.frames)) >= .5)
            return Result::fail("The saved source duration changed. Restore the collected audio before placing it.");
        verified.duration = double(source.frames) / source.sampleRate;

        int destination = -1;
        if (trackId.isNotEmpty())
        {
            const auto track = std::find_if(session.tracks.begin(), session.tracks.end(),
                                            [&](const auto& candidate) { return candidate.id == trackId; });
            if (track == session.tracks.end()) return Result::fail("The destination track is no longer in this project.");
            destination = int(track - session.tracks.begin());
        }
        Session next = session;
        int track = -1;
        auto result = lyria::place(next, verified, beat, -1, -1, track, 0., destination);
        if (result.failed()) return result;

        commitClipBatch(std::move(next), false, [&result](Result installed) { result = installed; });
        if (result.failed()) return result;
        const auto& placed = session.tracks[size_t(track)];
        revealGeneratedClip(track, int(placed.clips.size()) - 1);
        notify("Added take to " + placed.name);
        return Result::ok();
    };
    arrangement.onEditWarp=[this]{openWarpEditor(arrangement.selectedTrack(),arrangement.selectedClipIndex());};
    arrangement.hasSavedCueFit = [this](const Clip& clip) {
        return clip.file.startsWith("Sources/Generations/") && projectMedia::portablePath(clip.id) &&
               !clip.id.containsChar('/') && session.folder.getChildFile(lyria::cueWarpOriginalPath(clip.id)).existsAsFile();
    };
    arrangement.hasSavedSingleCueFit = [this](const Clip& clip) {
        return clip.file.startsWith("Sources/Generations/") && projectMedia::portablePath(clip.id) &&
               !clip.id.containsChar('/') && session.folder.getChildFile(lyria::cueWarpSinglePath(clip.id)).existsAsFile();
    };
    arrangement.onReviseCueFit = [this](const String& track, const String& clip) { reviewGeneratedCueFit(track, clip); };
    arrangement.hasPlacedTakeSource = lyria::hasPlacedTakeSource;
    arrangement.onRevealPlacedTake = [this](const String& track, const String& clip) { revealPlacedGeneratedTake(track, clip); };
    arrangement.hasPlacedInstrumentFit = [this](const Clip& clip) {
        if (!lyria::isPlacedInstrumentFitCandidate(clip) || arrangement.hasSavedCueFit(clip) ||
            arrangement.hasSavedSingleCueFit(clip)) return false;
        if (clip.partFit) return true;
        lyria::Take take;
        return lyria::readPlacedTakeSource(session.folder, clip, take).wasOk() && take.brief.instrumentPart.has_value();
    };
    arrangement.onReviewPlacedInstrumentFit = [this](const String& track, const String& clip) { reviewPlacedInstrumentFit(track, clip); };
    arrangement.onStretchClip=[this](int t,int i,const Clip& original,const Clip& edit){
        ++warpEditRevision;auto safe=SafePointer<Studio>(this);
        applyWarpEdit(session,t,i,beatmap::sourceFingerprint(session,original),edit,[safe](Result r){if(safe && r.failed())safe->notify(r.getErrorMessage());});
    };
    arrangement.onSeek = [this](double beat)
    {
        stopMidiSource();
        if (recording) return;
        const bool wasPlaying = engine.playing();
        if (productionNotesWindow) productionNotesWindow->stopPreview();
        engine.seek(beat);
        if (wasPlaying && !engine.playing()) engine.play();
    };
    overview.onSeek = arrangement.onSeek;
    arrangement.onChooseAutomationTarget = [this] { chooseAutomationTarget(); };
    arrangement.onParameterAutomationChange = [this]
    {
        engine.setParameterLanes(session);
        checkpoint();
        rack.setTrack(active);
    };
    arrangement.onAutomationPreview = [this](const automation::CurvePreview* preview)
    {
        engine.previewAutomation(session, preview);
    };
    arrangement.formatAutomationValue = [this](float normalized)
    {
        const auto track = channelId(active);
        if (auto *lane = automation::findLane(session, active, selectedLanes[track]))
        {
            if (auto device = automation::locate(session, track, lane->instanceId))
                return engine.parameterText(device->track, device->slot, lane->parameterId, normalized,lane->parameterIndex,lane->parameterName);
        }
        return juce::String(juce::roundToInt(normalized * 100.f)) + "%";
    };
    arrangement.parseAutomationValue = [this](const ParameterLane &lane, const String &input, float &value)
    {
        if (auto d = automation::locate(session, channelId(active), lane.instanceId))
            return engine.parameterValueForText(d->track, d->slot, lane.parameterId, lane.parameterIndex,
                                                lane.parameterName, input, value);
        return Result::fail("The assigned device is unavailable.");
    };
    arrangement.onSelectionChange = [this] { select(arrangement.selectedTrack()); };
    mixer.onSelect = [this](int i)
    {
        if (i >= 0)
            arrangement.selectTrack(i);
        select(i);
    };
    mixer.onGroupInputs = [this](int i, Rectangle<int> anchor) { editGroupInputs(i, anchor); };
    mixer.onAutomatePan = [this](int i) { selectLane(i, panAutomationUI::laneId, true); };
    mixer.onChooseOutput = [this](int i, Rectangle<int> anchor)
    {
        if (!recording && isPositiveAndBelow(i, int(session.tracks.size())))
        {
            if (active != i) select(i);
            channelOutput.showAt(anchor);
        }
    };
    mixer.onOpenSends = [this](int i) { openSends(i); };
    mixer.onCreateReturn = [this] { returnMenu(); };
    mixer.onOpenDevice = [this](int slot) { openEditor(slot); };
    mixer.onDeviceMenu = [this](int slot) { slotMenu(slot); };
    mixer.onAddChannelEffectsMenu = [this](PopupMenu& menu, int track) {
        if (track >= 0) addCopyChannelEffectsMenu(menu, track);
        addBypassChannelEffectsMenu(menu, track);
    };
    mixer.onAddEffect = [this](bool post) { effectMenu(post ? DevicePicker::post : DevicePicker::insert); };
    mixer.onMix = [this]
    {
        engine.setMix(session);
        dirty = true;
        arrangement.repaint();
    };
    mixer.onCommit = [this] { checkpointMix(); };
    setupInstrumentOutputs();
    arrangement.onFreeze=mixer.onFreeze=rack.onFreeze=[this](int track,int prefix,FreezeAction action){freezeAction(track,prefix,action);};
    rack.onKeySource = [this](int slot) { sidechainMenu(slot); };
    rack.onAutomate = [this](int slot) { browseParameters(active, slot); };
    rack.onAdd = [this] { effectMenu(DevicePicker::insert); };
    rack.onAddPost = [this] { effectMenu(DevicePicker::post); };
    rack.onAddInstrument = [this] { effectMenu(DevicePicker::instrument); };
    rack.onMaster = [this] { select(-1); };
    rack.onBypass = [this](int slot) { bypass(slot); };
    rack.onOpen = [this](int slot) { openEditor(slot); };
    rack.onMenu = [this](int slot) { slotMenu(slot); };
    rack.onChainEdit = [this](int slot, auto destination) { editRackDevice(slot, destination); };
    if (!preview)
    {
        auto error = engine.startDevice();
        if (error.isNotEmpty())
            status = error;
    }
    if(!preview && hasElasticAudio(session))
    {
        startupAudioPreparing=true;
        status=String::fromUTF8(u8"Preparing project audio…");
        auto owner=sessionFile(session);
        engine.stageElastic(session,[safe=SafePointer<Studio>(this),owner](String issue) {
            if(!safe || !safe->startupAudioPreparing || sessionFile(safe->session)!=owner)return;
            safe->startupAudioPreparing=false;
            if(issue.isNotEmpty()){safe->notify(issue);return;}
            auto problems=safe->engine.setSession(safe->session);
            safe->engine.seek(timeline::bounds(safe->session,false).getStart());safe->engine.capturePluginState(safe->session);
            if(!safe->dirty)safe->lastEdit=safe->session;
            safe->notify(problems.isEmpty()?"Project ready":problems);
        });
    }
    else
    {
        auto issues=engine.setSession(session);
        engine.seek(timeline::bounds(session,false).getStart());
        if(issues.isNotEmpty())status=issues;
        engine.capturePluginState(session);
    }
    lastEdit = session;
    syncTimelineControls();
    arrangement.refresh();
    arrangement.selectTrack(openingTrack(session));
    select(openingTrack(session));
    if (session.artwork == "builtin:after-hours" && active >= 0 &&
        !session.tracks[(size_t)active].parameterLanes.empty())
    {
        automating = true;
        automation.active = true;
        refreshLane();
        arrangement.setAutomationVisible(true);
    }
    syncTimelineControls();
    restoreConductorView();
    if (status.isEmpty())
        notify("Project ready");
    setSize(1360, 828);
    if (session.sections.size()>1) arrangement.fitSong();
    beginRecovery();
    startTimerHz(24);
    if (frozenOpening)
        MessageManager::callAsync([safe = SafePointer<Studio>(this), initial, frozenOpening] {
            if (safe && !safe->dirty && sessionFile(safe->session) == initial)
                safe->offerFrozenSibling(*frozenOpening);
        });
}
Studio::~Studio()
{
    invalidateMidiCompAudition();
    exampleBrowser.reset();
    if (clipPrintCancel) clipPrintCancel->store(true);
    instrumentOutputsWindow.reset();
    samplerWindow.reset();chromaticSampleWindow.reset();padKitWindow.reset();productionNotesWindow.reset();
    sectionWindow.reset();
    mediaWindow.reset();
    if(gainSourceCancel)gainSourceCancel->store(true);
    if(gainSourceWorkers)gainSourceWorkers->removeAllJobs(true,-1);
    arrangement.cancelClipGainPreview();
    groupInputCallout.reset();
    groupInputEditor.reset();
    sendWindow.reset();
    warpWindow.reset();beatMapWindow.reset();
    pitchMidiWindow.reset();
    referenceWindow.reset();
    if (variationRenderActive) variationRenderActive->store(false);
    generator.reset();
    parameterPicker.reset();
    stopTimer();
    if (settingsWindow)
        delete settingsWindow.getComponent();
    closeEditor();
    if (recording)
        stop();
}
File Studio::projectsFolder() const
{
    return appPaths::projectsDirectory();
}
void Studio::remember()
{
    if (preview)
        return;
    lastFile.getParentDirectory().createDirectory();
    lastFile.replaceWithText(sessionFile(session).getFullPathName());
}
void Studio::restoreConductorView()
{
    const bool mapped=!session.tempos.empty() || !session.meters.empty() || session.initialNumerator!=4 || session.initialDenominator!=4;
    arrangement.setConductorVisible(session.conductorView<0?mapped:session.conductorView!=0);
}
Track *Studio::selected()
{
    return isPositiveAndBelow(active, (int)session.tracks.size()) ? &session.tracks[(size_t)active] : nullptr;
}
std::vector<PluginSlot> &Studio::effectChain(bool afterFader)
{
    return effectChain(session, afterFader);
}
std::vector<PluginSlot> &Studio::effectChain(Session& target, bool afterFader)
{
    if (isPositiveAndBelow(active, int(target.tracks.size())))
    {
        auto& track = target.tracks[size_t(active)];
        return afterFader ? track.postFx : track.inserts;
    }
    return afterFader ? target.masterPostFx : target.masterInserts;
}
void Studio::notify(const String &message)
{
    status = message;
    repaint(footer);
}
void Studio::showProblem(const String &error)
{
    notify(error);
    AlertWindow::showMessageBoxAsync(MessageBoxIconType::WarningIcon, "Undercut", error);
}
void Studio::select(int i)
{
    active = isPositiveAndBelow(i, (int)session.tracks.size()) ? i : -1;
    rack.setTrack(active);
    channelOutput.setSource(channelId(active));
    sendsButton.setEnabled(!session.tracks.empty());
    createReturnButton.setEnabled(!recording);
    updateSendWindow();
    mixer.setSelection(active);
    const int ci=arrangement.selectedClipIndex();
    const bool takes=selected() && ((selected()->type=="audio" && !selected()->clips.empty()) ||
        (selected()->type=="midi" && isPositiveAndBelow(ci,int(selected()->clips.size())) && !selected()->clips[size_t(ci)].midiComp.takes.empty()));
    piano.setButtonText(takes ? "Take lanes" : "Piano roll");
    piano.glyph=takes ? ui::Icon::arrange : ui::Icon::piano;
    const bool frozen = selected() && selected()->freeze.has_value();
    piano.setTooltip(frozen ? "Thaw this track to edit its source" : takes ? "Edit the clip's take lanes and comp" : "Write and edit instrument notes in the piano roll");
    piano.setEnabled(!recording && !frozen);
    refreshLane();
    repaint();
}
void Studio::checkpoint() { checkpoint({}); }
void Studio::checkpointMix()
{
    checkpoint();
    undoStack.back().liveHistory = LiveHistory::mixer;
}

void Studio::checkpoint(const String& midiTrackId)
{
    if (midiCompRender) notify("MIDI comparison canceled because the arrangement changed.");
    invalidateMidiCompAudition();
    ++editSerial;
    undoStack.push_back({lastEdit,midiTrackId});
    if (undoStack.size() > 40)
        undoStack.pop_front();
    redoStack.clear();
    lastEdit = session;
    dirty = true;
    repaint();
}
void Studio::sync(bool topology)
{
    if (topology)
    {
        arrangement.cancelRangeDrag();
        stopMidiSource();
    }
    if (generator)
        generator->updateTempo(ConductorMap(session).tempoAt(engine.position()));
    if (topology)
    {
        startupAudioPreparing=false;
        closeEditor();
        engine.capturePluginState(session);
        auto error = engine.setSession(session,true);
        if (error.isNotEmpty())
            notify(error);
    }
    else
        engine.setMix(session);
    checkpoint();
    arrangement.refresh();
    select(active);
    length.setButtonText(countLabel(session.bars, "bar"));
    syncTimelineControls();
}
void Studio::commitClipBatch(Session next, bool prepareWarp, std::function<void(Result)> done,
                             bool includeTrackAutomation, std::function<Result()> verify)
{
    commitClipBatch(std::move(next), prepareWarp, std::move(done), includeTrackAutomation, std::move(verify), false);
}
void Studio::commitClipBatch(Session next, bool prepareWarp, std::function<void(Result)> done,
                             bool includeTrackAutomation, std::function<Result()> verify, bool preservePlayback)
{
    if (recording || exporting || startupAudioPreparing || audibleConductor)
    {
        done(Result::fail("Finish the active recording, export or audio preparation before arranging clips."));
        return;
    }
    if (includeTrackAutomation && writeDirty)
    {
        done(Result::fail("Finish the active automation write pass before editing track automation."));
        return;
    }

    auto edit = std::make_shared<Session>(std::move(next));
    auto install = [safe = SafePointer<Studio>(this), edit, serial = editSerial, project = projectOpenRevision,
                    done = std::move(done), includeTrackAutomation, verify = std::move(verify), preservePlayback](String issue)
    {
        if (!safe) return;
        if (safe->recording || safe->exporting || safe->editSerial != serial || safe->projectOpenRevision != project ||
            (includeTrackAutomation && safe->writeDirty))
        {
            done(Result::fail("Clip edit canceled because the arrangement changed."));
            return;
        }
        if (issue.isNotEmpty()) { done(Result::fail(issue)); return; }
        if (verify)
            if (auto bound = verify(); bound.failed()) { done(bound); return; }

        safe->stopMidiSource();
        safe->engine.capturePluginState(*edit);
        const bool updatedInPlace = safe->engine.setConductor(*edit, includeTrackAutomation);
        if (!updatedInPlace)
        {
            if (preservePlayback && safe->engine.playing())
            {
                done(Result::fail("The excerpt could not be loaded into the running track. Pause playback and try again."));
                return;
            }
            safe->closeEditor();
            issue = safe->engine.setSession(*edit, true, true);
            if (issue.isNotEmpty()) { done(Result::fail(issue)); return; }
        }
        safe->session = std::move(*edit);
        safe->checkpoint();
        if (updatedInPlace)
            safe->undoStack.back().liveHistory = includeTrackAutomation
                ? LiveHistory::arrangementAndAutomation : LiveHistory::arrangement;
        done(Result::ok());
        safe->length.setButtonText(countLabel(safe->session.bars, "bar"));
        safe->syncTimelineControls();
    };
    if (prepareWarp)
    {
        notify(String::fromUTF8(u8"Preparing warped clips…"));
        engine.stageElastic(*edit, std::move(install));
    }
    else install({});
}
void Studio::undo(bool redo)
{
    if (recording || exporting)return;
    arrangement.cancelRangeDrag();
    mixer.cancelControlDrag();
    if (sendWindow) sendWindow->editor->cancelControlDrag();
    invalidateMidiCompAudition();
    if (undoSongSections(redo))return;
    auto &from = redo ? redoStack : undoStack;
    auto &to = redo ? undoStack : redoStack;
    if (!from.empty() && from.back().groupFoldOnly)
    {
        HistoryEntry inverse{session, {}};
        inverse.groupFoldOnly = true;
        trackVisibility::restoreFolds(session, from.back().snapshot);
        to.push_back(std::move(inverse));
        from.pop_back();
        ++editSerial;
        lastEdit = session;
        dirty = true;
        arrangement.refresh();
        notify(redo ? "Group view restored" : "Group view undone");
        return;
    }
    if (!from.empty() && from.back().trackOrderOnly && !canMoveTracks())
    {
        notify("Stop playback and finish the active audio edit before changing track order.");
        return;
    }
    if (!from.empty() && from.back().clipGroupsOnly && !writeArmed && !writeDirty)
    {
        engine.capturePluginState(session);
        if (!editor || pluginStates(session) == editorBaseline)
        {
            HistoryEntry inverse{session, {}};
            inverse.clipGroupsOnly = true;
            if (clipBatch::restoreGroups(session, from.back().snapshot))
            {
                from.pop_back();
                to.push_back(std::move(inverse));
                ++editSerial;
                lastEdit = session;
                dirty = true;
                arrangement.refresh();
                notify(redo ? "Clip grouping restored" : "Clip grouping undone");
                return;
            }
        }
    }
    stopMidiSource();
    ++warpEditRevision;++conductorRevision;audibleConductor.reset();engine.cancelElasticUpdate();
    bool pendingDeviceEdit = writeArmed || writeDirty;
    if (editor)
    {
        engine.capturePluginState(session);
        pendingDeviceEdit = pendingDeviceEdit || pluginStates(session) != editorBaseline;
    }
    if(!pendingDeviceEdit && undoClipGain(redo))return;
    if(!pendingDeviceEdit && !from.empty() && from.back().conductorEdit)
    {
        const auto& saved=from.back().snapshot;HistoryEntry inverse{session,{},true};
        session.bpm=saved.bpm;session.tempos=saved.tempos;session.initialNumerator=saved.initialNumerator;session.initialDenominator=saved.initialDenominator;session.meters=saved.meters;session.bars=saved.bars;
        for(auto& current:session.tracks)
        {
            if(current.type!="audio")continue;
            auto original=std::find_if(saved.tracks.begin(),saved.tracks.end(),[&](const Track& t){return t.id==current.id;});
            if(original==saved.tracks.end())continue;
            for(auto& c:current.clips)if(c.timeLocked)
            {
                auto old=std::find_if(original->clips.begin(),original->clips.end(),[&](const Clip& other){return other.id==c.id;});
                if(old!=original->clips.end()){c.beat=old->beat;c.length=old->length;}
            }
        }
        if(engine.setConductor(session))
        {
            to.push_back(std::move(inverse)); from.pop_back(); ++editSerial;
            lastEdit = session; dirty = true;
            syncTimelineControls(); arrangement.refresh();
            if (generator) generator->updateTempo(conductorMap.tempoAt(engine.position()));
            repaint(); notify(redo ? "Conductor edit restored" : "Conductor edit undone");
            return;
        }
        session=std::move(inverse.snapshot);
    }
    if (!pendingDeviceEdit && !from.empty() && from.back().midiTrackId.isNotEmpty())
    {
        const auto &entry = from.back();
        auto find = [&](auto &tracks) {
            return std::find_if(tracks.begin(), tracks.end(),
                                [&](const auto &t) { return t.id == entry.midiTrackId; });
        };
        auto current = find(session.tracks);
        auto saved = find(entry.snapshot.tracks);
        if (current != session.tracks.end() && saved != entry.snapshot.tracks.end())
        {
            HistoryEntry inverse{session, entry.midiTrackId};
            current->clips = saved->clips;
            session.grooves = entry.snapshot.grooves;
            if (engine.updateMidiTrack(session, entry.midiTrackId))
            {
                to.push_back(std::move(inverse));
                from.pop_back();
                ++editSerial;
                lastEdit = session;
                dirty = true;
                arrangement.refresh();
                repaint();
                notify(redo ? "Edit restored" : "Edit undone");
                return;
            }
            session = std::move(inverse.snapshot);
        }
    }
    if (from.empty() && editor && !writeArmed && !writeDirty)
    {
        engine.capturePluginState(session);
        if (pluginStates(session) == editorBaseline)
            return;
    }
    closeEditor();
    if (from.empty())
        return;
    engine.capturePluginState(session);
    const bool trackOrderOnly = from.back().trackOrderOnly;
    const auto orderFocus = trackOrderOnly ? arrangement.trackOrderFocus() : clipBatch::Address{};
    const auto orderChannel = trackOrderOnly ? channelId(active) : String{};
    const auto frozenIds=[](const Session& value){
        StringArray ids;
        for(const auto& t:value.tracks)if(t.freeze)ids.add(t.id+":"+t.freeze->id);
        return ids;
    };
    const bool switchingFreeze=frozenIds(session)!=frozenIds(from.back().snapshot);
    const auto history = from.back().liveHistory;
    // Update the running graph when possible so sustained voices and FX tails keep playing.
    bool updatedInPlace = false;
    if (engine.playing() && !pendingDeviceEdit && !switchingFreeze)
        switch (history)
        {
        case LiveHistory::none: break;
        case LiveHistory::mixer: updatedInPlace = engine.restoreMix(from.back().snapshot); break;
        case LiveHistory::effectBypass: updatedInPlace = engine.restoreEffectBypass(from.back().snapshot); break;
        case LiveHistory::effectRack:
            updatedInPlace = engine.restoreEffectRack(session, from.back().snapshot);
            break;
        case LiveHistory::arrangement:
        case LiveHistory::arrangementAndAutomation:
            updatedInPlace = engine.setConductor(from.back().snapshot, history == LiveHistory::arrangementAndAutomation);
            break;
        }
    auto err = updatedInPlace ? String{} : engine.setSession(from.back().snapshot, true, switchingFreeze || trackOrderOnly);
    if((switchingFreeze || trackOrderOnly) && err.isNotEmpty()){showProblem(err);return;}
    to.push_back({session, {}});
    to.back().trackOrderOnly = trackOrderOnly;
    if (updatedInPlace || history == LiveHistory::effectRack)
        to.back().liveHistory = history;
    session=std::move(from.back().snapshot);
    loadArtwork();from.pop_back();
    ++editSerial;
    syncTimelineControls();
    lastEdit = session;
    dirty = true;
    if (trackOrderOnly)
    {
        arrangement.refreshTrackOrder(orderFocus);
        select(trackOrder::index(session, orderChannel));
    }
    else
    {
        arrangement.refresh();
        arrangement.selectTrack(jmin(active, (int)session.tracks.size() - 1));
        select(active);
    }
    syncTimelineControls();
    if (generator) generator->refreshDraftCueBindings();
    if (sectionWindow) sectionWindow->refresh();
    length.setButtonText(countLabel(session.bars, "bar"));
    notify(err.isEmpty() ? (redo ? "Edit restored" : "Edit undone") : err);
}
void Studio::paint(Graphics &g)
{
    g.fillAll(ui::bg);
    const auto line = Colour(0xff31333e);
    g.setColour(Colour(0xff131419));
    g.fillRect(0, 0, getWidth(), topHeight);
    brand::drawUndercutWordmark(g, {17.f, 6.f, 148.f, float(topHeight) - 12.f});
    auto tabs = arrangeTab.getBounds().getUnion(console.getBounds()).expanded(4, 3);
    g.setColour(Colour(0xff20212a));
    g.fillRoundedRectangle(tabs.toFloat(), 9.f);
    g.setColour(line);
    g.drawHorizontalLine(topHeight - 1, 0, (float)getWidth());

    auto board = transportArea.toFloat();
    g.setGradientFill(ColourGradient(Colour(0xff242630), board.getX(), board.getY(), Colour(0xff181a22),
                                     board.getRight(), board.getBottom(), false));
    g.fillRoundedRectangle(board, 10);
    projectTitle::paint(g, artArea, projectArt, session.artwork, session.name, dirty,guideCover.isVisible());
    g.setColour(line);
    g.drawRoundedRectangle(board.reduced(.5f), 10, 1);
    auto transportState = recording ? "Recording" : engine.playing() ? "Playing" : "Stopped";
    auto stateColour = recording ? ui::pink : engine.playing() ? ui::mint : ui::dim;
    const bool compact = getWidth() < 1060;
    if (!compact)
    {
        auto stateBox = controlsArea.withHeight(18).withY(controlsArea.getBottom() - 20);
        g.setColour(stateColour);
        g.fillEllipse(stateBox.getCentreX() - 23.f, stateBox.getCentreY() - 2.f, 4, 4);
        ui::label(g, transportState, {stateBox.getCentreX() - 14, stateBox.getY(), 70, 18}, 12, stateColour);
    }
    for (int x : {clockArea.getX() - 16, tempo.getX() - 10})
    {
        g.setColour(line);
        g.drawVerticalLine(x, board.getCentreY() - 17.f, board.getCentreY() + 17.f);
    }
    auto legend = [&](String name, Rectangle<int> control)
    { ui::eyebrow(g, name, {control.getX() + 3, clockArea.getY(), control.getWidth() + 4, 19}); };
    legend("Tempo", tempo.getBounds());
    legend("Length", length.getBounds());
    legend("Meter",meter.getBounds());
    auto section = [&](Rectangle<int> r, String title, String count)
    {
        if (r.isEmpty())
            return;
        g.setColour(Colour(0xff1c1e26));
        g.fillRect(r);
        ui::label(g, title, r.withTrimmedLeft(14), 19.5f, ui::text, true);
        int start = title == "Arrangement" ? 126 : 66;
        ui::label(g, count, r.withTrimmedLeft(start), 13, ui::quiet);
        g.setColour(line);
        g.drawHorizontalLine(r.getBottom() - 1, (float)r.getX(), (float)r.getRight());
    };
    section(titleArea, "Arrangement", countLabel(int(session.tracks.size()), "track"));
    section(mixerHeading, "Mixer", countLabel(int(session.tracks.size()), "channel"));
    if (channelOutput.isVisible())
        ui::label(g, "Output", channelOutput.getBounds().translated(-45, 0).withWidth(42), 12.5f, ui::dim,
                  false, Justification::centredRight);
    auto footerText = footer.reduced(6, 0);
    g.setColour(recording ? ui::pink : ui::mint);
    g.fillEllipse((float)footerText.getX(), footerText.getCentreY() - 2.4f, 4.8f, 4.8f);
    auto outputArea=footerText.removeFromRight(jmin(285,getWidth()/4));
    footerText.removeFromRight(monitorButton.getWidth()+10);
    ui::label(g, status, footerText.withTrimmedLeft(13), 12, ui::dim);
    auto *device = engine.devices().getCurrentAudioDevice();
    auto output = device ? device->getName() + "    /    " + String(device->getCurrentSampleRate() / 1000., 1) +
                               " kHz    /    " + String(device->getCurrentBufferSizeSamples()) + " samples"
                         : "Audio device offline";
    ui::label(g, output, outputArea, 12, ui::quiet, false,
              Justification::centredRight);
}
void Studio::paintOverChildren(Graphics &g)
{
    for (auto r : {timelinePanel, consolePanel, rackBounds})
    {
        if (r.isEmpty())
            continue;
        auto b = r.toFloat();
        Path edge;
        edge.setUsingNonZeroWinding(false);
        edge.addRectangle(b);
        edge.addRoundedRectangle(b, 9);
        g.setColour(ui::bg);
        g.fillPath(edge);
        g.setColour(Colour(0xff32353e));
        g.drawRoundedRectangle(b.reduced(.5f), 9, 1);
    }
}
void Studio::resized()
{
    constexpr int gap = 10;
    auto area = getLocalBounds();
    auto top = area.removeFromTop(topHeight).reduced(16, 10);
    top.removeFromLeft(170);
    arrangeTab.setBounds(top.removeFromLeft(arrangeTab.preferredWidth()));
    console.setBounds(top.removeFromLeft(console.preferredWidth()));
    top.removeFromLeft(12);
    generateButton.setBounds(top.removeFromLeft(generateButton.preferredWidth()));
    top.removeFromLeft(4);
    referenceButton.setBounds(top.removeFromLeft(referenceButton.preferredWidth()));
    exportButton.setBounds(top.removeFromRight(exportButton.preferredWidth()));
    top.removeFromRight(8);
    saveButton.setBounds(top.removeFromRight(saveButton.preferredWidth()));
    top.removeFromRight(4);
    devices.setBounds(top.removeFromRight(36));
    top.removeFromRight(6);
    project.setBounds(top.removeFromRight(project.preferredWidth()));
    overview.setVisible(top.getWidth() > 270);
    if (overview.isVisible())
        overview.setBounds(top.withSizeKeepingCentre(jmin(300, top.getWidth() - 105), 25));

    area.reduce(12, 0);
    area.removeFromTop(10);
    const bool compact = getWidth() < 1060;
    transportArea = area.removeFromTop(compact ? 65 : transportHeight);
    auto row = transportArea;
    int album = jlimit(176, 378, getWidth() / 3 - 55);
    artArea = row.removeFromLeft(album);
    guideCover.setBounds(artArea);
    // Distribute the four transport groups around flexible gaps, keeping the controls together on small
    // displays.
    const int toolsW = 76, infoW = compact ? 172 : 210, clockW = 132, controlsW = 178;
    const int spacer = jmax(5, (row.getWidth() - toolsW - infoW - clockW - controlsW) / 5);
    row.removeFromLeft(spacer);
    controlsArea = row.removeFromLeft(controlsW);
    int y = controlsArea.getCentreY() - (compact ? 18 : 26);
    int x = controlsArea.getX();
    rewind.setBounds(x, y + 1, 32, 34);
    play.setBounds(x + 37, y, 40, 38);
    stopButton.setBounds(x + 85, y + 1, 34, 34);
    recordButton.setBounds(x + 125, y + 1, 34, 34);
    row.removeFromLeft(spacer);
    clockArea = row.removeFromLeft(clockW).withSizeKeepingCentre(clockW, 48);
    positionClock.setBounds(clockArea);
    row.removeFromLeft(spacer);
    auto info = row.removeFromLeft(infoW);
    int cy = clockArea.getY() + 20;
    tempo.setBounds(info.getX(), cy, compact?54:65, 26);
    meter.setBounds(info.getX()+(compact?57:74),cy,compact?46:52,26);
    length.setButtonText(countLabel(session.bars, "bar"));
    length.setBounds(info.getRight() - 69, cy, 68, 26);
    row.removeFromLeft(spacer);
    loop.setBounds(row.getX(), transportArea.getCentreY() - 17, 34, 34);
    click.setBounds(row.getX() + 39, transportArea.getCentreY() - 17, 34, 34);

    footer = area.removeFromBottom(statusHeight);
    monitorButton.setBounds(footer.reduced(6,0).withTrimmedRight(jmin(285,getWidth()/4)+4).removeFromRight(154));
    area.removeFromTop(gap);
    const int rackWidth = jlimit(225, 268, getWidth() / 5 - 6);
    rackBounds = area.removeFromRight(rackWidth);
    rack.setBounds(rackBounds);
    area.removeFromRight(gap);
    const bool mixFocus = mixerMode == MixerMode::expanded;
    const bool showMixer = mixerMode != MixerMode::hidden;
    mixer.setVisible(showMixer);
    arrangement.setVisible(!mixFocus);
    for (auto *b : {&add, &piano, &automation, &importButton, &zoomIn, &zoomOut, &snapButton, &viewButton})
        b->setVisible(!mixFocus);
    expandMixer.setButtonText(mixFocus ? "Dock mixer" : "Expand");
    expandMixer.setTooltip(mixFocus ? "Return the mixer below the arrangement (Esc)" : "Expand the mixer (F3)");
    foldMixer.setButtonText(showMixer ? "Minimize" : "Show mixer");
    foldMixer.setTooltip(showMixer ? "Minimize the mixer and show the arrangement" : "Show the docked mixer");
    expandMixer.setVisible(true);
    foldMixer.setVisible(true);
    channelOutput.setVisible(showMixer);
    sendsButton.setVisible(showMixer);
    createReturnButton.setVisible(showMixer);
    if (mixFocus)
    {
        titleArea = {};
        timelinePanel = {};
        consolePanel = area;
        mixerHeading = area.removeFromTop(43);
        mixer.setBounds(area);
    }
    else
    {
        int consoleHeight =
            showMixer ? jlimit(178, 282, roundToInt(area.getHeight() * (automating ? .28f : .38f))) : 34;
        auto consoleArea = area.removeFromBottom(consoleHeight);
        consolePanel = consoleArea;
        mixerHeading = consoleArea.removeFromTop(36);
        mixer.setBounds(consoleArea);
        area.removeFromBottom(gap);
        timelinePanel = area;
        titleArea = area.removeFromTop(43);
        arrangement.setBounds(area);
        auto actions = titleArea.reduced(10, 7);
        add.setBounds(actions.removeFromRight(add.preferredWidth()));
        actions.removeFromRight(5);
        importButton.setVisible(titleArea.getWidth() > 965);
        if (importButton.isVisible())
        {
            importButton.setBounds(actions.removeFromRight(importButton.preferredWidth()));
            actions.removeFromRight(7);
        }
        automation.setBounds(actions.removeFromRight(automation.preferredWidth()));
        piano.setBounds(actions.removeFromRight(piano.preferredWidth()));
        snapButton.setBounds(actions.removeFromRight(92));
        viewButton.setBounds(actions.removeFromRight(viewButton.preferredWidth()));
        const bool zoomButtons = titleArea.getWidth() > 810;
        zoomIn.setVisible(zoomButtons);
        zoomOut.setVisible(zoomButtons);
        if (zoomButtons)
        {
            zoomIn.setBounds(actions.removeFromRight(24));
            zoomOut.setBounds(actions.removeFromRight(24));
        }
    }
    auto mixerActions = mixerHeading.reduced(9, 4);
    expandMixer.setBounds(mixerActions.removeFromRight(expandMixer.preferredWidth()));
    foldMixer.setBounds(mixerActions.removeFromRight(foldMixer.preferredWidth()));
    if (showMixer)
    {
        mixerActions.removeFromRight(5);
        createReturnButton.setBounds(mixerActions.removeFromRight(createReturnButton.preferredWidth()));
        mixerActions.removeFromRight(4);
        sendsButton.setBounds(mixerActions.removeFromRight(sendsButton.preferredWidth()));
        mixerActions.removeFromRight(8);
        const int outputWidth = jlimit(92, 190, mixerActions.getWidth() - 168);
        channelOutput.setBounds(mixerActions.removeFromRight(outputWidth).reduced(0, 1));
    }
}
void Studio::timerCallback()
{
    arrangement.refreshLiveMidiKeys();
    if(previewMidiTrack.isNotEmpty() && !engine.playing())stopMidiSource();
    if(!completedMidi.empty() && !recording && !exporting && previewMidiTrack.isEmpty())collectFinishedMidiPasses();
    if(freezeInProgress.isNotEmpty())freezeFeedback();
    engine.refreshLatency();
    engine.refreshNoteAuditionTails();
    captureTouches();
    bool playing = engine.playing();
    const double position = engine.position();
    refreshConductorReadout(position);
    const bool counting = recording && engine.recordCountInActive();
    if (recording && !counting && displayedCountIn) notify("Recording");
    displayedCountIn = counting;
    if(recording && recordingMidiCycle)
    {
        auto pass=engine.midiCyclePass();if(pass>0 && pass!=displayedCapturePass){displayedCapturePass=pass;notify("Recording MIDI pass "+String(pass));}
    }
    if(recording && !recordingMidi && !counting)
    {
        auto capture=engine.recordingProgress();
        if (capture.punch && capture.frames > 0 && displayedCapturePass == 0)
        {
            displayedCapturePass = 1;
            notify("Recording the punch range");
        }
        else if (!capture.punch && capture.cycle && capture.currentPass()!=displayedCapturePass)
        {
            displayedCapturePass=capture.currentPass();
            notify("Recording loop take " + String(displayedCapturePass));
        }
    }
    if (playing != displayedPlaying || recording != displayedRecording || position != displayedPosition)
    {
        displayedPlaying = playing;
        displayedRecording = recording;
        displayedPosition = position;
        play.glyph = playing ? ui::Icon::pause : ui::Icon::play;
        play.repaint();
        recordButton.active = recording;
        recordButton.repaint();
        overview.setPlayhead(position);
        arrangement.setPlayhead(position);
        repaint(transportArea.withTrimmedLeft(artArea.getWidth()));
    }
    if (mixerMode != MixerMode::hidden)
        mixer.tick();
    if (displayedAudioInputMonitor != engine.audioInputMonitorMode())
        updateMonitorButton();
    rack.updateMeter();
    if (recording && (engine.recordingError().isNotEmpty() || (!recordingMidi && engine.audioPunchComplete())))
        stop();
    serviceRecovery();
}

void Studio::transport()
{
    const bool wasPlaying = engine.playing();
    stopMidiSource();
    stopFileAudition();
    if(startupAudioPreparing){notify(String::fromUTF8(u8"Preparing project audio…"));return;}
    if(warpWindow)warpWindow->stopPreview();
    if(beatMapWindow)beatMapWindow->stopPreview();
    if(pitchMidiWindow)pitchMidiWindow->stopPreview();
    arrangement.stopTakeAudition();
    if (referenceWindow)
        referenceWindow->stopAudition();
    if (generator)
        generator->stopAudition();
    if (recording)
    {
        stop();
        return;
    }
    if (wasPlaying)
    {
        if (engine.playing()) engine.stop();
    }
    else
    {
        if (!engine.devices().getCurrentAudioDevice())
        {
            showProblem("Choose an output device in Audio and MIDI settings to play this session.");
            return;
        }
        engine.play();
    }
}
void Studio::stop()
{
    if (pitchMidiWindow) pitchMidiWindow->stopPreview();
    stopMidiSource();
    stopFileAudition();
    if (!recording)
    {
        engine.stop();
        return;
    }
    std::vector<RecordedAudioTake> audio;
    MidiPerformance performance;
    const bool countInWasActive = engine.recordCountInActive();
    const bool finishingPasses=recordingMidiCycle;
    if(finishingPasses)finishMidiPasses();
    else if (recordingMidi)
        performance = engine.endMidiPerformance();
    else
        audio = engine.finishAudioCaptures();
    const auto problem = engine.recordingError();
    recording = false;
    displayedCountIn = false;
    displayedCapturePass = 0;
    loop.setEnabled(true);
    channelOutput.setSource(channelId(active));
    sendsButton.setEnabled(!session.tracks.empty());
    createReturnButton.setEnabled(true);
    updateSendWindow();
    arrangement.setEnabled(true);
    tempo.setEnabled(true);
    add.setEnabled(true);
    auto iter = std::find_if(session.tracks.begin(), session.tracks.end(),
                             [&](const Track &t) { return t.id == recordTrackId; });
    if(finishingPasses)
    {
        recordingMidiCycle=false;notify(countInWasActive ? "Count-in canceled" : "Collecting MIDI passes...");
    }
    else if (!recordingMidi)
    {
        if (countInWasActive && audio.empty()) notify("Count-in canceled");
        else placeRecordedAudio(audio);
    }
    else if (iter != session.tracks.end() && (!performance.notes.empty() || !performance.controls.empty()))
    {
        Clip c;
        c.beat = performance.startBeat;
        c.name = "MIDI take";
        c.notes = std::move(performance.notes);
        c.controls = std::move(performance.controls);
        c.length = jmax(.001, performance.length);
        session.bars = jmax(session.bars, ConductorMap(session).barsForEnd(c.beat+c.length));
        const auto name = iter->name;
        iter->clips.push_back(std::move(c));
        sync();
        notify("Take added to " + name);
    }
    else
        notify(countInWasActive ? "Count-in canceled" : "No MIDI performance received");
    if (problem.isNotEmpty())
        showProblem(problem);
}

void Studio::placeRecordedAudio(const std::vector<RecordedAudioTake>& takes)
{
    if (takes.size() == 1 && takes.front().capture.cycle && takes.front().capture.usableFrames() > 0)
    {
        const auto& take = takes.front();
        if (const int track = instrumentStrip::index(session, take.trackId); track >= 0)
        {
            attachCycle(track, take.file, take.capture);
            return;
        }
    }
    Session next = session;
    engine.capturePluginState(next);
    if (takes.size() > 1 && std::any_of(takes.begin(), takes.end(), [](const auto& take) { return take.capture.usableFrames() > 0; }))
    {
        if (auto checkpoint = saveWorkingVersion(next, "Before simultaneous audio recording"); checkpoint.failed())
        {
            showProblem(checkpoint.getErrorMessage() + "\nThe raw recordings are saved in Sources/Recordings.");
            return;
        }
    }
    const ConductorMap map(next);
    int placed = 0, loopTrack = -1, loopClip = -1;
    bool recentPassesOnly = false;
    StringArray savedOnly;
    for (const auto& take : takes)
    {
        auto capture = take.capture;
        const int track = instrumentStrip::index(next, take.trackId);
        if (capture.usableFrames() == 0 || track < 0 || next.tracks[size_t(track)].type != "audio")
        {
            if (capture.frames > 0 || capture.alignedFrames) savedOnly.add(take.file.getFileName());
            continue;
        }
        if (capture.cycle)
        {
            const auto count = capture.passCount();
            if (count > AudioCapture::maxPassesPerImport)
            {
                capture.firstPass = count - AudioCapture::maxPassesPerImport + 1;
                recentPassesOnly = true;
            }
            int clip = -1;
            if (auto result = placeCycleRecording(next, track, take.file, capture, clip, false); result.failed())
            {
                savedOnly.add(take.file.getFileName() + " / " + result.getErrorMessage());
                continue;
            }
            if (loopTrack < 0 || track == active)
            {
                loopTrack = track;
                loopClip = clip;
            }
        }
        else
        {
            Clip clip;
            clip.beat = capture.startBeat >= 0. ? capture.startBeat : capture.startFrame / capture.samplesPerBeat;
            clip.name = take.file.getFileNameWithoutExtension();
            clip.file = take.file.getRelativePathFrom(next.folder).replaceCharacter('\\', '/');
            clip.offset = capture.compensation / capture.sampleRate;
            const auto end = map.beatAfterSeconds(clip.beat, capture.usableFrames() / capture.sampleRate);
            clip.length = end - clip.beat;
            next.bars = jmax(next.bars, map.barsForEnd(end));
            next.tracks[size_t(track)].clips.push_back(std::move(clip));
        }
        ++placed;
    }
    if (placed)
    {
        session = std::move(next);
        sync();
        if (loopTrack >= 0) arrangement.editTakes(loopTrack, loopClip);
        notify(recentPassesOnly ? "Added recent loop passes. Full takes are in Sources/Recordings."
                               : "Added takes to " + countLabel(placed, "audio track"));
    }
    else
        notify(savedOnly.isEmpty() ? "No audio captured" : "Audio saved in Sources/Recordings");
    if (!savedOnly.isEmpty())
        showProblem("These recordings are saved in Sources/Recordings. They could not be placed.\n" + savedOnly.joinIntoString("\n"));
}

bool Studio::attachCycle(int track, const File &wav, const AudioCapture &capture)
{
    if (capture.selectedCount() > AudioCapture::maxPassesPerImport)
    {
        pickRecordedPasses(track, wav, capture);
        return true;
    }
    engine.capturePluginState(session);
    int clip = -1;
    auto result = placeCycleRecording(session, track, wav, capture, clip);
    if (result.failed())
    {
        showProblem(result.getErrorMessage() + "\nThe recording is saved in Sources/Recordings.");
        return false;
    }
    sync();
    arrangement.editTakes(track, clip);
    notify((capture.punch ? "Punch recording added to " : "Loop recording added to ") + session.tracks[size_t(track)].name);
    return true;
}

void Studio::pickRecordedPasses(int track, const File &wav, AudioCapture capture)
{
    if (!isPositiveAndBelow(track, int(session.tracks.size())))
        return;
    const auto total = capture.passCount();
    if (total == 0)
    {
        showProblem("There are no captured passes after the recording offset.");
        return;
    }
    const auto count = std::min(total, AudioCapture::maxPassesPerImport);
    auto id = session.tracks[size_t(track)].id;
    const auto folder = session.folder;
    input("Recover loop passes", "Choose one pass or a range from 1 to " + String(total) + ".",
          String(total - count + 1) + "-" + String(total),
          [safe = SafePointer<Studio>(this), folder, id, wav, capture, total](String text) mutable {
              if (!safe || safe->recording || safe->exporting || safe->session.folder != folder)
                  return;
              text = text.trim().replace(String::fromUTF8(u8"–"), "-");
              const auto fields = StringArray::fromTokens(text, "-", {});
              if (fields.isEmpty() || fields.size() > 2 || text.indexOfChar('-') != text.lastIndexOfChar('-') || text.startsWithChar('-') || text.endsWithChar('-'))
              {
                  safe->showProblem("Enter a pass number or a range such as 3-8.");
                  return;
              }
              for (auto &field : fields)
                  if (field.trim().isEmpty() || !field.trim().containsOnly("0123456789") ||
                      field.trim().length() > 12)
                  {
                      safe->showProblem("Enter positive pass numbers.");
                      return;
                  }
              capture.firstPass = fields[0].trim().getLargeIntValue();
              capture.lastPass = fields[fields.size()-1].trim().getLargeIntValue();
              if (capture.firstPass < 1 || capture.lastPass > total || !capture.selectedCount() ||
                  capture.selectedCount() > AudioCapture::maxPassesPerImport)
              {
                  safe->showProblem("Choose an ordered range of up to " +
                                    String(AudioCapture::maxPassesPerImport) + " available passes.");
                  return;
              }
              const auto &tracks = safe->session.tracks;
              auto it = std::find_if(tracks.begin(), tracks.end(),
                                     [&](const Track &t) { return t.id == id && t.type == "audio"; });
              if (it != tracks.end())
                  safe->attachCycle(int(it - tracks.begin()), wav, capture);
          });
}
void Studio::recoverLoopRecording(bool selectPasses)
{
    if (recording || exporting || !selected() || selected()->type != "audio")
        return;
    const auto folder = session.folder;
    const auto id = selected()->id;
    chooser = std::make_unique<FileChooser>("Recover a recorded loop WAV",
                                            folder.getChildFile("Sources/Recordings"), "*.wav");
    chooser->launchAsync(
        FileBrowserComponent::openMode | FileBrowserComponent::canSelectFiles,
        [safe = SafePointer<Studio>(this), folder, id, selectPasses](const FileChooser &picker) {
            auto wav = picker.getResult();
            if (!safe || safe->recording || safe->exporting || folder != safe->session.folder ||
                wav == File{})
                return;
            if (!wav.isAChildOf(folder))
            {
                safe->showProblem("Choose a loop recording in this project.");
                return;
            }
            AudioCapture capture;
            auto r = readCaptureReceipt(wav, capture);
            if (r.failed())
            {
                safe->showProblem(r.getErrorMessage());
                return;
            }
            const auto &tracks = safe->session.tracks;
            auto target = std::find_if(tracks.begin(), tracks.end(),
                                       [&](const Track &t) { return t.id == id && t.type == "audio"; });
            if (target != tracks.end())
            {
                int index = int(target - tracks.begin());
                if (selectPasses)
                    safe->pickRecordedPasses(index, wav, capture);
                else
                    safe->attachCycle(index, wav, capture);
            }
        });
}

void Studio::recordMenu()
{
    if (recording || exporting)
        return;
    PopupMenu m;
    const bool canPunch = std::any_of(session.tracks.begin(), session.tracks.end(),
        [](const auto& track) { return track.armed && track.type == "audio" && !track.freeze; });
    const auto punchBounds = timeline::bounds(session, true, conductorMap);
    m.addItem(13, "Punch record into loop range   " + timeline::musical(punchBounds.getStart(), conductorMap) +
                  String::fromUTF8(u8" – ") + timeline::musical(punchBounds.getEnd(), conductorMap), canPunch);
    m.addItem(11, "Audio input monitoring...");
    if (selected() && selected()->type == "audio" && !selected()->freeze)
        m.addItem(12, "Recording input / " + selected()->audioInput.label());
    PopupMenu countIn;
    countIn.addItem(14, "Off", true, !session.recordCountIn);
    countIn.addItem(15, "1 bar", true, session.recordCountIn);
    m.addSubMenu("Count-in", countIn);
    m.addSeparator();
    m.addSectionHeader("When Loop is on");
    m.addItem(1, "Record each audio pass as a take", true, session.cycleAudioTakes);
    m.addItem(2, "Record audio continuously past Loop Out", true, !session.cycleAudioTakes);
    m.addItem(7, "Record each MIDI pass as a take", true, session.cycleMidiTakes);
    m.addItem(8, "Record MIDI continuously past Loop Out", true, !session.cycleMidiTakes);
    m.addSeparator();
    m.addItem(3, "Compensate interface and plug-in latency", true, session.compensateRecording);
    m.addItem(4, "Additional offset   " + String(session.extraRecordingOffset) + " samples...",
              session.compensateRecording);
    m.addSeparator();
    m.addItem(10,"Recover selected MIDI passes...",selected() && selected()->type=="midi" && !selected()->freeze);
    m.addItem(9,"Recover recorded MIDI passes...",selected() && selected()->type=="midi" && !selected()->freeze);
    m.addItem(5, "Recover a loop recording...", selected() && selected()->type == "audio");
    m.addItem(6, "Recover selected passes...", selected() && selected()->type == "audio");
    m.showMenuAsync(PopupMenu::Options().withTargetComponent(&recordButton), [safe = SafePointer<Studio>(
                                                                                  this)](int choice) {
        if (!safe || safe->recording || safe->exporting || !choice)
            return;
        if (choice == 13) { safe->record(true); return; }
        if (choice == 11) { safe->openControlRoom(); return; }
        if (choice == 12) { safe->chooseAudioInput(safe->active); return; }
        if (choice == 14 || choice == 15)
        {
            if (safe->session.recordCountIn != (choice == 15))
            {
                safe->session.recordCountIn = choice == 15;
                safe->checkpoint();
            }
            return;
        }
        if(choice==9||choice==10){safe->recoverMidiPasses(choice==10);return;}
        if(choice==7||choice==8){safe->session.cycleMidiTakes=choice==7;safe->checkpoint();return;}
        if (choice == 5 || choice == 6)
        {
            safe->recoverLoopRecording(choice == 6);
            return;
        }
        if (choice == 4)
        {
            safe->input(
                "Recording alignment",
                "Additional round-trip offset in samples. Positive values move the recording earlier.",
                String(safe->session.extraRecordingOffset), [safe](String value) {
                    if (!safe || safe->recording)
                        return;
                    auto signedValue = value.trim();
                    auto digits = signedValue.trimCharactersAtStart("+-");
                    if (digits.isEmpty() || !digits.containsOnly("0123456789") ||
                        signedValue.length() - digits.length() > 1 || digits.length() > 5 ||
                        std::abs(signedValue.getIntValue()) > 65536)
                    {
                        safe->showProblem("Enter a whole number from -65536 to 65536 samples.");
                        return;
                    }
                    safe->session.extraRecordingOffset = signedValue.getIntValue();
                    safe->checkpoint();
                });
            return;
        }
        if (choice == 3)
            safe->session.compensateRecording = !safe->session.compensateRecording;
        else
            safe->session.cycleAudioTakes = choice == 1;
        safe->checkpoint();
    });
}
void Studio::record(bool punch)
{
    arrangement.cancelRangeDrag();
    arrangement.cancelClipGainPreview();
    stopMidiSource();
    stopFileAudition();
    if(startupAudioPreparing){notify(String::fromUTF8(u8"Preparing project audio…"));return;}
    if(warpWindow)warpWindow->stopPreview();
    if(beatMapWindow)beatMapWindow->stopPreview();
    if(pitchMidiWindow)pitchMidiWindow->stopPreview();
    arrangement.stopTakeAudition();
    if (referenceWindow)
        referenceWindow->stopAudition();
    if (generator)
        generator->stopAudition();
    if (recording)
    {
        stop();
        return;
    }
    if (exporting)
        return;
    Track *target = selected();
    const auto eligible = [punch](const Track& track) {
        return track.armed && !track.freeze && (track.type == "audio" || (!punch && track.type == "midi"));
    };
    if (!target || !eligible(*target))
    {
        target = nullptr;
        for (auto &t : session.tracks)
            if (eligible(t))
            {
                target = &t;
                break;
            }
    }
    if (!target)
    {
        showProblem("Click the small circle next to M and S to arm a track. Shift-click to add more audio tracks, then press Record.");
        return;
    }
    auto start = [safe = Component::SafePointer<Studio>(this), id = target->id, revision = projectOpenRevision, punch](bool granted) {
        if (!safe)
            return;
        auto &s = *safe.getComponent();
        if (s.projectOpenRevision != revision || s.recording || s.exporting) return;
        if (!granted)
        {
            s.showProblem("Microphone access is required to record audio. Enable it for Undercut in your "
                          "system settings.");
            return;
        }
        auto it = std::find_if(s.session.tracks.begin(), s.session.tracks.end(),
                               [&](const auto &t) { return t.id == id; });
        if (it == s.session.tracks.end() || !it->armed || it->freeze || (it->type != "audio" && it->type != "midi"))
            return;
        s.invalidateMidiCompAudition();
        s.recordTrackId = id;
        s.recordingMidi = it->type == "midi";
        s.recordingMidiCycle=s.recordingMidi && s.session.loopEnabled && s.session.cycleMidiTakes;
        const auto folder = s.session.folder.getChildFile("Sources/Recordings");
        RecordingOptions captureOptions{!punch && s.session.loopEnabled && s.session.cycleAudioTakes,
                                        s.session.compensateRecording, s.session.extraRecordingOffset, {}, punch,
                                        s.session.recordCountIn};
        String err;
        int armedAudioTracks = 0;
        if (s.recordingMidi)
        {
            if (s.recordingMidiCycle)
            {
                s.recordFile = folder.getNonexistentChildFile(safeName(it->name) + " take", ".mid");
                err = s.engine.beginMidiCycleRecording(s.session, id, s.recordFile, s.session.recordCountIn);
            }
            else err = s.engine.beginMidiRecording(s.session.recordCountIn);
        }
        else
        {
            const auto armed = [](const Track& t) { return t.armed && t.type == "audio" && !t.freeze; };
            armedAudioTracks = int(std::count_if(s.session.tracks.begin(), s.session.tracks.end(), armed));
            std::vector<AudioCaptureTarget> targets;
            targets.reserve(size_t(armedAudioTracks));
            for (size_t index = 0; index < s.session.tracks.size(); ++index)
            {
                const auto& track = s.session.tracks[index];
                if (!armed(track)) continue;
                auto suffix = String(punch ? " punch" : " take");
                if (armedAudioTracks > 1) suffix += " " + String(int(index + 1));
                targets.push_back({track.id, folder.getNonexistentChildFile(safeName(track.name) + suffix, ".wav"), track.audioInput});
            }
            err = s.engine.beginAudioCaptures(std::move(targets), captureOptions);
        }
        if (err.isNotEmpty())
        {
            s.recordingMidiCycle=false;
            s.showProblem(err);
            return;
        }
        s.recording = true;
        s.displayedCountIn = s.engine.recordCountInActive();
        s.loop.setEnabled(false);
        s.channelOutput.setEnabled(false);
        s.createReturnButton.setEnabled(false);
        s.updateSendWindow();
        s.arrangement.setEnabled(false);
        s.tempo.setEnabled(false);
        s.add.setEnabled(false);
        if (punch)
            s.notify("Punch armed at " + timeline::musical(s.engine.recordingProgress().startBeat, s.conductorMap));
        else if (s.displayedCountIn)
            s.notify("One bar count-in");
        else
            s.notify("Recording " + (armedAudioTracks > 1 ? countLabel(armedAudioTracks, "audio track") : it->name));
    };
    if (target->type == "audio" && RuntimePermissions::isRequired(RuntimePermissions::recordAudio) &&
        !RuntimePermissions::isGranted(RuntimePermissions::recordAudio))
        RuntimePermissions::request(RuntimePermissions::recordAudio, std::move(start));
    else
        start(true);
}
void Studio::projectMenu()
{
    PopupMenu m;
    m.addSectionHeader("Project");
    m.addItem(1, "New project...");
    m.addItem(2, "Open project...");
    m.addItem(3, "Save project");
    const bool canRenameOrCopy = !recording && !exporting && !startupAudioPreparing;
    m.addItem(110, String::fromUTF8(u8"Save project as…"), canRenameOrCopy);
    m.addItem(111, String::fromUTF8(u8"Rename project…"), canRenameOrCopy);
    m.addSeparator();
    m.addItem(4, "Import audio...");
    m.addItem(5, "Import MIDI performance...");
    m.addItem(115, String::fromUTF8(u8"Import stem set…"), !recording && !exporting);
    m.addItem(116, String::fromUTF8(u8"Import aligned WAV stems…"), !recording && !exporting);
    PopupMenu clockFiles;
    clockFiles.addItem(31,"Open MIDI as a new project...",!recording && !exporting);
    clockFiles.addItem(32,"Replace project conductor from MIDI...",!recording && !exporting);
    clockFiles.addItem(33,"Export song conductor (.mid)...",!recording && !exporting);
    clockFiles.addItem(34,"Export loop conductor (.mid)...",!recording && !exporting);
    m.addSubMenu("MIDI conductor files",clockFiles);
    const bool audioClip=!recording && !exporting && selected() && selected()->type=="audio" && active==arrangement.selectedTrack() && arrangement.selectedClipIndex()>=0;
    m.addItem(36,"Warp selected audio...",audioClip);
    m.addItem(37,"Quantize audio timing...",audioClip);
    m.addItem(38,String::fromUTF8(u8"Capture audio groove…"),audioClip);
    PopupMenu freezing;
    freezing.addItem(90,"Freeze instrument sources",!recording && !exporting);
    freezing.addItem(91,"Freeze instruments through all inserts",!recording && !exporting);
    const auto currentTail=session.freezeTailSeconds;
    freezing.addItem(92,"Tail: "+(currentTail<0?String("Auto"):String(currentTail,2)+" s")+String::fromUTF8(u8"…"));
    if(freezeInProgress.isNotEmpty())freezing.addItem(93,"Cancel freeze queue");
    m.addSubMenu("Track freezing",freezing);
    m.addItem(35,"Map beats from selected performance...",!recording && !exporting && active==arrangement.selectedTrack() && arrangement.selectedClipIndex()>=0);
    m.addItem(106, "Production notes...");
    m.addItem(107, "Slice selected audio to Meridian...", selected() && selected()->type=="audio" && arrangement.selectedClipIndex()>=0);
    m.addItem(105, String::fromUTF8(u8"Song sections…"));
    PopupMenu loopTime;
    const bool canEditTime = !recording && !exporting && !startupAudioPreparing && !audibleConductor;
    const ConductorMap timeMap(session);
    const auto editLoop = timeline::bounds(session, true, timeMap);
    const bool canRemove = editLoop.getLength() < timeMap.barStart(session.bars);
    const bool canEditHere = canEditLoopTimeHere();
    loopTime.addItem(113, "Repeat loop time here", canEditHere);
    loopTime.addItem(112, "Remove loop time here", canRemove && canEditHere);
    loopTime.addSeparator();
    loopTime.addItem(108, String::fromUTF8(u8"Repeat in a new arrangement…"), canEditTime);
    loopTime.addItem(109, String::fromUTF8(u8"Remove in a new arrangement…"), canEditTime && canRemove);
    m.addSubMenu("Loop time", loopTime, canEditTime);
    m.addItem(101, String::fromUTF8(u8"Project media and devices…"));
    m.addItem(102, String::fromUTF8(u8"Save portable project…"), !recording && !exporting);
    m.addItem(103, String::fromUTF8(u8"Restore portable project…"), !recording && !exporting);
    m.addItem(104, String::fromUTF8(u8"Channel rack presets…"), !recording && !exporting);
    m.addItem(6, "Show project folder");
    m.addItem(11, "Previous saves...", !savedVersions(session).isEmpty());
    if (canReviewRecovery()) m.addItem(114, String::fromUTF8(u8"Recover unsaved edits…"));
    m.addItem(10, "Change project artwork...");
    m.addSeparator();
    m.addItem(7, "Undo", !undoStack.empty());
    m.addItem(8, "Redo", !redoStack.empty());
    PopupMenu exampleMenu,studies;
    PopupMenu packaged;
    for (const auto& archive : packagedExampleProjects())
        packaged.addItem(archive.getFileNameWithoutExtension(), !recording && !exporting, false,
            [safe = SafePointer<Studio>(this), owner = projectOpenRevision, archive] {
                if (safe && safe->projectOpenRevision == owner) safe->requestOpen(archive);
            });
    if (packaged.getNumItems() > 0)
    {
        exampleMenu.addSubMenu("Packaged sessions", packaged);
        exampleMenu.addSeparator();
    }
    for (const auto& item : examples)
        (item.featured ? exampleMenu : studies).addItem(factoryProjectMenuCommand(item.id), item.menuName);
    exampleMenu.addSeparator();
    exampleMenu.addSubMenu("Production studies",studies);
    m.addItem(117, String::fromUTF8(u8"Browse examples…"), !recording && !exporting);
    m.addSubMenu("Example projects",exampleMenu);
    m.showMenuAsync(
        PopupMenu::Options().withTargetComponent(&project), [safe = SafePointer<Studio>(this)](int r) {
            if (!safe)
                return;
            if (const auto* example = factoryProjectFromMenuCommand(r))
            {
                safe->openFactoryExample(example->id);
                return;
            }
            switch (r)
            {
            case 117: safe->browseExamples();break;
            case 110: safe->saveProjectAs();break;
            case 111: safe->renameProject();break;
            case 114: safe->reviewRecovery();break;
            case 115: safe->browseStemSet();break;
            case 116: safe->browseAlignedStems();break;
            case 106: safe->showProductionNotes();break;
            case 107: safe->sliceSelection();break;
            case 105: safe->showSongSections();break;
            case 108: safe->publishLoopTime(true);break;
            case 109: safe->publishLoopTime(false);break;
            case 112: safe->editLoopTimeHere(LoopTimeEdit::remove);break;
            case 113: safe->editLoopTimeHere(LoopTimeEdit::repeat);break;
            case 101: safe->showProjectMedia();break;
            case 102: safe->exportPortableProject();break;
            case 103: safe->restorePortableProject();break;
            case 104: safe->channelRackMenu();break;
            case 31: safe->importConductorFile(true);break;
            case 32: safe->importConductorFile(false);break;
            case 33: safe->exportConductorFile(false);break;
            case 34: safe->exportConductorFile(true);break;
            case 90:case 91:
                for(int i=0;i<int(safe->session.tracks.size());++i)
                {
                    const auto& t=safe->session.tracks[size_t(i)];
                    if(t.type=="midi" && !t.freeze)safe->freezeAction(i,r==90?0:int(t.inserts.size()),FreezeAction::freeze);
                }
                break;
            case 92:
                safe->input("Freeze tail",String::fromUTF8(u8"Seconds (0–120) or Auto"),safe->session.freezeTailSeconds<0?"Auto":String(safe->session.freezeTailSeconds,2),
                    [safe,owner=sessionFile(safe->session)](String value){
                        if(!safe || sessionFile(safe->session)!=owner)return;
                        auto q=automation::quantity(value);
                        if(value.trim().equalsIgnoreCase("Auto"))safe->session.freezeTailSeconds=-1;
                        else if(q && q->unit.isEmpty() && q->value>=0 && q->value<=120)safe->session.freezeTailSeconds=q->value;
                        else {safe->showProblem("Choose Auto or a tail from 0 to 120 seconds.");return;}
                        safe->checkpoint();
                    });break;
            case 93:safe->stopFreezing();break;
            case 35: safe->openBeatMapper();break;
            case 36: safe->openWarpEditor(safe->active,safe->arrangement.selectedClipIndex());break;
            case 37: safe->openBeatMapper(TimingDesk::quantize);break;
            case 38: safe->openBeatMapper(TimingDesk::capture);break;
            case 1:
                safe->confirmChanges([safe] {
                    if (safe)
                        safe->createProject();
                });
                break;
            case 2:
                safe->openProject();
                break;
            case 3:
                safe->save();
                break;
            case 4:
                safe->browse();
                break;
            case 5:
                safe->browse(true);
                break;
            case 6:
                safe->session.folder.revealToUser();
                break;
            case 7:
                safe->undo();
                break;
            case 8:
                safe->undo(true);
                break;
            case 11:
                safe->versionMenu();
                break;
            case 10:
                safe->chooseArtwork();
                break;
            }
        });
}
BeatMapWindow::TriggerTarget Studio::midiTriggerTarget(std::shared_ptr<const Session> takeReference)
{
    BeatMapWindow::TriggerTarget target;
    target.selectedTrack = -1;
    for (int i = 0; i < int(session.tracks.size()); ++i)
    {
        const auto& track = session.tracks[size_t(i)];
        if (track.type != "midi" || !clipBatch::editable(track)) continue;
        if (active == i) target.selectedTrack = target.trackIds.size();
        target.trackIds.add(track.id);
        target.trackNames.add(String(i + 1) + ". " + track.name);
    }
    if (target.selectedTrack < 0) target.selectedTrack = target.trackIds.size();
    target.trackIds.add({});
    target.trackNames.add("New Meridian track (factory kit)");

    target.create = [safe = SafePointer<Studio>(this), owner = projectOpenRevision, takeReference = std::move(takeReference)]
                    (const beatmap::Analysis& review, const beatmap::TriggerOptions& selected) {
        if (!safe || safe->projectOpenRevision != owner)
            return Result::fail("Open the original project to create these MIDI triggers.");
        if (safe->recording || safe->exporting || safe->startupAudioPreparing || safe->audibleConductor || safe->writeDirty)
            return Result::fail("Finish the active recording, export or automation edit before creating MIDI.");

        Session next = safe->session;
        auto options = selected;
        const bool addTrack = options.trackId.isEmpty();
        if (addTrack)
        {
            if (options.midiNote < 36 || options.midiNote > 51)
                return Result::fail("Choose a MIDI note from 36 to 51 for the new Meridian kit, or use an existing instrument track.");
            auto track = makeTrack("midi", "Meridian Triggers", int(next.tracks.size()));
            track.instrument = "meridian";
            track.instrumentPlugin = newDevice("meridian");
            options.trackId = track.id;
            next.tracks.push_back(std::move(track));
        }
        beatmap::TriggerPlacement placed;
        auto result = takeReference ? beatmap::insertReviewedTakeTriggers(next, *takeReference, review, options, placed)
                                    : beatmap::insertReviewedTriggers(next, review, options, placed);
        if (result.failed()) return result;

        safe->commitClipBatch(std::move(next), false, [&result](Result installed) { result = installed; });
        if (result.failed()) return result;
        safe->arrangement.refresh();
        safe->arrangement.revealClip(placed.track, placed.clip);
        safe->notify("Created MIDI triggers on " + safe->session.tracks[size_t(placed.track)].name);
        return Result::ok();
    };
    return target;
}

void Studio::openBeatMapper(TimingDesk action, int track, int clip)
{
    if(recording || exporting)return;
    if(track<0){track=arrangement.selectedTrack();clip=arrangement.selectedClipIndex();}
    if(!isPositiveAndBelow(track,int(session.tracks.size())) || !isPositiveAndBelow(clip,int(session.tracks[size_t(track)].clips.size())))
    {showProblem("Select a clip to review its timing.");return;}
    const auto& t=session.tracks[size_t(track)];
    if (t.freeze && action != TimingDesk::capture) { notify("Thaw the track to edit its performance."); return; }
    if ((action != TimingDesk::map && t.type != "audio") || (t.type != "audio" && t.type != "midi")) return;
    if(warpWindow)warpWindow->stopPreview();
    beatMapWindow.reset();
    engine.capturePluginState(session);
    auto snapshot = std::make_shared<Session>(session);
    auto safe = SafePointer<Studio>(this);
    std::shared_ptr<Engine> printEngine = engine.makeOfflinePeer();
    BeatMapWindow::Render render = [safe, snapshot, track, clip, action,
                                    printEngine](const File &destination, std::function<void(String)> done) {
        if (!safe)
        {
            done("The project is closed.");
            return;
        }
        Session print = *snapshot;
        auto chosen = print.tracks[size_t(track)].clips[size_t(clip)];
        int renderTrack = track;
        if (action == TimingDesk::capture || action == TimingDesk::triggers)
        {
            auto dry = makeTrack("audio", "Audio reference", 0);
            dry.gain = 1.f;
            dry.clips = {chosen};
            print.tracks = {std::move(dry)};
            print.master = 1.f;
            print.masterInserts.clear();
            print.masterPostFx.clear();
            print.masterParameterLanes.clear();
            renderTrack = 0;
        }
        else print.tracks[size_t(track)].clips = {chosen};
        print.songStart = chosen.beat;
        print.songEnd = chosen.beat + chosen.length;
        print.bars = jmax(print.bars, ConductorMap(print).barsForEnd(print.songEnd));
        print.renderRate = 48000;
        print.renderBits = 32;
        print.exportTailSeconds = 0.;
        printEngine->exportAsync(std::move(print), destination, renderTrack, std::move(done));
    };
    BeatMapWindow::Apply apply = [safe, owner = sessionFile(session)](const beatmap::Analysis &a) {
        if (!safe || safe->recording || safe->exporting || sessionFile(safe->session) != owner)
            return Result::fail("Return to the original project before applying.");
        safe->engine.capturePluginState(safe->session);
        if (auto r = beatmap::apply(safe->session, a); r.failed())
            return r;
        safe->sync();
        safe->arrangement.setConductorVisible(true);
        safe->notify("Fitted the conductor to " + a.name);
        return Result::ok();
    };
    BeatMapWindow::Begin begin=[safe]{return safe && safe->beginClipPreview();};
    BeatMapWindow::Quantize warp;
    if(action == TimingDesk::quantize)
        warp = [safe](const beatmap::Analysis& review,const Clip& proposal) {
            if(!safe || safe->recording || safe->exporting)return Result::fail("The project is busy.");
            const Clip* source=nullptr;
            if(auto r=beatmap::validateReference(safe->session,review,source);r.failed())return r;
            for(size_t t=0;t<safe->session.tracks.size();++t)if(safe->session.tracks[t].id==review.trackId)
                for(size_t c=0;c<safe->session.tracks[t].clips.size();++c)if(safe->session.tracks[t].clips[c].id==review.clipId)
                {safe->openWarpEditor(int(t),int(c),&proposal);return Result::ok();}
            return Result::fail("The reviewed clip is no longer in the project.");
        };
    BeatMapWindow::Capture capture;
    if (action == TimingDesk::capture)
        capture = [safe, owner = sessionFile(session), originalGain = t.clips[size_t(clip)].gain]
                  (const beatmap::Analysis &review, int firstBar, int bars, const String &name)
        {
            if (!safe || safe->recording || safe->exporting || sessionFile(safe->session) != owner)
                return Result::fail("Return to the original project before saving a groove.");
            const Clip *source = nullptr;
            if (auto result = beatmap::validateReference(safe->session, review, source); result.failed()) return result;
            if (source->gain != originalGain) return Result::fail("The clip level changed. Review its attacks again.");
            std::vector<groove::AudioPulse> hits;
            if (auto result = groove::reviewedAudioPulses(safe->session, review, hits); result.failed()) return result;
            GrooveTemplate pattern;
            if (auto result = groove::captureAudio(safe->session, hits, review.step, firstBar, bars, name, pattern); result.failed())
                return result;
            const auto id = groove::addToPool(safe->session, std::move(pattern));
            const auto saved = std::find_if(safe->session.grooves.begin(), safe->session.grooves.end(),
                                            [&](const auto &item) { return item.id == id; });
            safe->checkpoint();
            if (saved != safe->session.grooves.end()) safe->notify("Saved " + saved->name + " to Groove");
            return Result::ok();
        };
    std::optional<BeatMapWindow::TriggerTarget> trigger;
    if (action == TimingDesk::triggers) trigger = midiTriggerTarget();
    beatMapWindow = std::make_unique<BeatMapWindow>(session, track, clip, engine.devices(), std::move(render),
        std::move(apply), std::move(begin), std::move(warp), std::move(capture), std::move(trigger));
    beatMapWindow->setVisible(true);
    beatMapWindow->toFront(true);
}

void Studio::openPitchedMidi()
{
    if (recording || exporting || startupAudioPreparing || audibleConductor || writeDirty)
    {
        notify("Finish the current audio or automation edit before reviewing pitches.");
        return;
    }
    const int track = arrangement.selectedTrack(), clip = arrangement.selectedClipIndex();
    if (!isPositiveAndBelow(track, int(session.tracks.size())) || session.tracks[size_t(track)].type != "audio" ||
        session.tracks[size_t(track)].freeze || !isPositiveAndBelow(clip, int(session.tracks[size_t(track)].clips.size())))
    {
        notify("Select an unfrozen audio clip to detect its pitches.");
        return;
    }
    showPitchedMidi(session, track, clip);
}

void Studio::showPitchedMidi(const Session& source, int track, int clip, std::shared_ptr<const Session> takeReference)
{
    if (warpWindow) warpWindow->stopPreview();
    if (beatMapWindow) beatMapWindow->stopPreview();
    pitchMidiWindow.reset();
    StringArray ids, names;
    int initial = -1;
    for (int index = 0; index < int(session.tracks.size()); ++index)
    {
        const auto& target = session.tracks[size_t(index)];
        if (target.type != "midi" || target.freeze) continue;
        if (active == index) initial = ids.size();
        ids.add(target.id);
        names.add(String(index + 1) + ". " + target.name);
    }
    if (initial < 0) initial = ids.size();
    ids.add({});
    names.add("New Vector Poly track");
    const auto safe = SafePointer<Studio>(this);
    const auto owner = projectOpenRevision;
    auto available = [safe, owner] {
        if (!safe || safe->projectOpenRevision != owner)
            return Result::fail("Open the original project to finish reviewing these notes.");
        if (safe->recording || safe->exporting || safe->startupAudioPreparing || safe->audibleConductor || safe->writeDirty)
            return Result::fail("Finish the current audio or automation edit before reviewing MIDI.");
        return Result::ok();
    };
    auto prepare = [takeReference](Session& next, const pitchMidi::Review& review, const pitchMidi::Options& selected,
                                   pitchMidi::Placement& placed) {
        auto options = selected;
        if (options.trackId.isEmpty())
        {
            auto destination = makeTrack("midi", "Pitched MIDI", int(next.tracks.size()));
            destination.instrument = "vector";
            destination.instrumentPlugin = newDevice("vector");
            options.trackId = destination.id;
            next.tracks.push_back(std::move(destination));
        }
        return takeReference ? pitchMidi::insertReviewedTake(next, *takeReference, review, options, placed)
                             : pitchMidi::insertReviewed(next, review, options, placed);
    };
    auto create = [safe, available, prepare](const pitchMidi::Review& review, const pitchMidi::Options& selected) {
        if (auto result = available(); result.failed()) return result;
        auto next = safe->session;
        pitchMidi::Placement placed;
        auto result = prepare(next, review, selected, placed);
        if (result.failed()) return result;
        safe->commitClipBatch(std::move(next), false, [&result](Result installed) { result = installed; });
        if (result.wasOk())
        {
            safe->arrangement.refresh();
            safe->arrangement.revealClip(placed.track, placed.clip);
            safe->notify("Created the reviewed MIDI notes on " + safe->session.tracks[size_t(placed.track)].name + ".");
        }
        return result;
    };
    auto preview = [safe, available, prepare](const pitchMidi::Review& review, const pitchMidi::Options& selected,
        const File& wave, std::shared_ptr<const std::atomic<bool>> active, std::function<void(String)> done) {
        if (auto result = available(); result.failed()) return result;
        if (auto* output = safe->engine.devices().getCurrentAudioDevice(); !output || !output->isPlaying())
            return Result::fail("Select an active audio output to hear the mix.");
        auto next = safe->session;
        safe->engine.capturePluginState(next);
        const auto signature = sessionSnapshotDigest(next);
        const auto serial = safe->editSerial;
        pitchMidi::Placement placed;
        if (auto result = prepare(next, review, selected, placed); result.failed()) return result;
        next.loopStart = review.beats.getStart();
        next.loopEnd = review.beats.getEnd();
        next.renderBits = 32;
        next.exportTailSeconds = 0.0;
        auto score = std::make_shared<Session>(std::move(next));
        std::shared_ptr<Engine> peer = safe->engine.makeOfflinePeer();
        peer->stageElastic(*score, [peer, score, wave, active, done, safe, available, prepare, serial, signature, review, selected](String issue) {
            if (!active->load()) return;
            if (issue.isNotEmpty()) { done(issue); return; }
            peer->exportAsync(std::move(*score), wave, -1,
                [peer, active, done, safe, available, prepare, serial, signature, review, selected](String error) {
                    if (!active->load()) return;
                    if (error.isNotEmpty()) { done(error); return; }
                    if (auto result = available(); result.failed()) { done(result.getErrorMessage()); return; }
                    if (safe->editSerial != serial || safe->engine.playing())
                    {
                        done("The arrangement changed while preparing the preview. Play it again to hear the current mix.");
                        return;
                    }
                    auto current = safe->session;
                    safe->engine.capturePluginState(current);
                    if (signature != sessionSnapshotDigest(current))
                    {
                        done("The mix changed while preparing the preview. Play it again to hear the current mix.");
                        return;
                    }
                    pitchMidi::Placement verified;
                    done(prepare(current, review, selected, verified).getErrorMessage());
                }, true, false, active);
        }, wave.getParentDirectory().getChildFile("Elastic"), active);
        return Result::ok();
    };
    pitchMidiWindow = std::make_unique<PitchMidiWindow>(source, track, clip, engine.devices(), std::move(ids),
        std::move(names), initial, !takeReference, [safe] { return safe && safe->beginClipPreview(); },
        std::move(create), std::move(preview));
    pitchMidiWindow->toFront(true);
}

void Studio::importConductorFile(bool newProject)
{
    if (recording || exporting)
        return;
    const auto owner = sessionFile(session);
    chooser = std::make_unique<FileChooser>(newProject ? "Open a MIDI score as a project"
                                                       : "Replace the project tempo and meter map",
                                            session.folder, "*.mid;*.midi");
    chooser->launchAsync(FileBrowserComponent::openMode | FileBrowserComponent::canSelectFiles,
                         [safe = SafePointer<Studio>(this), newProject, owner](const FileChooser &dialog) {
                             const auto input = dialog.getResult();
                             if (!safe || input == File{} || safe->recording || safe->exporting ||
                                 sessionFile(safe->session) != owner)
                                 return;
                             if (newProject)
                             {
                                 safe->confirmChanges([safe, input] {
                                     if (!safe)
                                         return;
                                     Session score;
                                     const auto folder = safe->projectsFolder().getNonexistentChildFile(
                                         File::createLegalFileName(input.getFileNameWithoutExtension()), {});
                                     auto r = makeMidiProject(input, folder, score);
                                     if (r.failed())
                                     {
                                         safe->showProblem(r.getErrorMessage());
                                         return;
                                     }
                                     safe->resetSession(std::move(score));
                                     safe->arrangement.setConductorVisible(true);
                                     safe->notify("Opened MIDI score with its conductor.");
                                 });
                                 return;
                             }
                             safe->engine.capturePluginState(safe->session);
                             if (auto r = importMidiConductor(safe->session, input); r.failed())
                             {
                                 safe->showProblem(r.getErrorMessage());
                                 return;
                             }
                             safe->sync();
                             safe->arrangement.setConductorVisible(true);
                             safe->notify("Replaced the conductor from " + input.getFileName());
                         });
}
void Studio::exportConductorFile(bool loop)
{
    if (recording || exporting)
        return;
    auto folder = session.folder.getChildFile("Stems");
    if (auto r = folder.createDirectory(); r.failed())
    {
        showProblem(r.getErrorMessage());
        return;
    }
    auto path = folder.getNonexistentChildFile(
        safeName(session.name) + (loop ? " - Loop conductor" : " - Song conductor"), ".mid");
    auto range = timeline::bounds(session, loop, conductorMap);
    StagingFile tmp(path);
    auto r = exportMidiConductor(session, tmp.getFile(), range);
    if (r.failed())
    {
        showProblem(r.getErrorMessage());
        return;
    }
    if (!publishNewFile(tmp.getFile(), path))
    {
        showProblem("The MIDI destination is no longer available.");
        return;
    }
    notify("Exported " + path.getRelativePathFrom(session.folder));
    path.revealToUser();
}
void Studio::settingsMenu()
{
    PopupMenu m;
    m.addItem(1, "Audio and MIDI settings...");
    m.addItem(6, "Audio performance...");
    m.addItem(4, "Delay compensation...");
    m.addItem(5,"Control room...");
    m.addSeparator();
    m.addItem(2, "Scan installed VST3 plug-ins");
    m.addItem(3, "Scan a plug-in folder...");
    m.showMenuAsync(PopupMenu::Options().withTargetComponent(&devices),
                    [safe = SafePointer<Studio>(this)](int r)
                    {
                        if(!safe) return;
                        if(r==4) {safe->showLatencyDesk();return;}
                        if(r==5) {safe->openControlRoom();return;}
                        if(r==6) {safe->showAudioPerformance();return;}
                        if(safe->recording || safe->exporting)return;
                        if (r == 1)
                            safe->settings();
                        if (r == 2)
                            safe->scan();
                        if (r == 3)
                        {
                            safe->chooser = std::make_unique<FileChooser>("Scan a VST3 folder");
                            safe->chooser->launchAsync(FileBrowserComponent::openMode |
                                                           FileBrowserComponent::canSelectDirectories,
                                                       [safe](const FileChooser &f)
                                                       {
                                                           if (safe && f.getResult().isDirectory())
                                                               safe->scan(f.getResult());
                                                       });
                        }
                    });
}
void Studio::updateMonitorButton()
{
    const bool dim=engine.monitorDim();
    const auto mode=engine.monitorMode();
    const auto band=engine.monitorBand();
    auto text=mode==MonitorMode::stereo ? String("Monitors") : monitorName(mode);
    if (band != MonitorBand::full)
        text = mode == MonitorMode::stereo ? monitorBandName(band) : text + String::fromUTF8(u8" · ") + monitorBandName(band);
    displayedAudioInputMonitor = engine.audioInputMonitorMode();
    const bool input = displayedAudioInputMonitor != AudioInputMonitorMode::off;
    if (dim) text += String::fromUTF8(u8" · Dim");
    if (input) text += displayedAudioInputMonitor == AudioInputMonitorMode::automatic ? String::fromUTF8(u8" · Auto") : String::fromUTF8(u8" · In");
    monitorButton.active=dim || mode!=MonitorMode::stereo || band!=MonitorBand::full || input;
    monitorButton.setButtonText(text);
    monitorButton.repaint();
}
void Studio::openControlRoom()
{
    if(!controlRoomWindow)
        controlRoomWindow=std::make_unique<ControlRoom>(engine,*this,[safe=SafePointer<Studio>(this)]{if(safe)safe->updateMonitorButton();});
    controlRoomWindow->setVisible(true);controlRoomWindow->toFront(true);
}
void Studio::stopFileAudition()
{
    if(exampleBrowser)exampleBrowser->stopAudition();
    if(productionNotesWindow)productionNotesWindow->stopPreview();
    if(samplerWindow)samplerWindow->stopAudition();
    if(chromaticSampleWindow)chromaticSampleWindow->stopAudition();
    if(padKitWindow)padKitWindow->stopAudition();
    if(sectionWindow)sectionWindow->stopPreview();
    if(mediaWindow)mediaWindow->stopAudition();
    if(levelWindow)levelWindow->stopAudition();
    if(analysisWindow)analysisWindow->stopAudition();
}
void Studio::showLatencyDesk()
{
    if(!latencyWindow)
    {
        class Window final : public DocumentWindow
        {
        public:
            Window() : DocumentWindow("Delay compensation",ui::panel,closeButton) {}
            void closeButtonPressed() override {setVisible(false);}
        };
        auto window=std::make_unique<Window>();
        window->setUsingNativeTitleBar(true);
        window->setContentOwned(new LatencyDesk(engine,session,[safe=SafePointer<Studio>(this)](const String& id,const String& instance){
            if(safe)
                if(auto target=automation::locate(safe->session,id,instance))
                    safe->openEditor(target->track,target->slot);
        }),true);
        window->setResizable(true,false);window->setResizeLimits(650,380,1400,900);
        window->centreAroundComponent(this,780,456);
        latencyWindow=std::move(window);
    }
    latencyWindow->setVisible(true);latencyWindow->toFront(true);
}
void Studio::settings()
{
    if (settingsWindow)
    {
        settingsWindow->toFront(true);
        return;
    }
    DialogWindow::LaunchOptions opts;
    auto c =
        std::make_unique<AudioDeviceSelectorComponent>(engine.devices(), 0, 2, 0, 2, true, false, false, false);
    c->setSize(560, 450);
    opts.content.setOwned(c.release());
    opts.dialogTitle = "Audio and MIDI settings";
    opts.dialogBackgroundColour = ui::panel;
    opts.componentToCentreAround = this;
    opts.useNativeTitleBar = true;
    opts.resizable = true;
    settingsWindow = opts.launchAsync();
}
void Studio::showAudioPerformance()
{
    if (!audioPerformanceWindow)
        audioPerformanceWindow = std::make_unique<AudioPerformanceWindow>(engine, *this, [this] {
            return session.folder.getChildFile("Reports");
        });
    audioPerformanceWindow->setVisible(true);
    audioPerformanceWindow->toFront(true);
}
void Studio::scan(const File &custom)
{
    notify("Scanning VST3 plug-ins...");
    MessageManager::callAsync(
        [safe = SafePointer<Studio>(this), custom]
        {
            if (!safe)
                return;
            auto list = safe->engine.scanPlugins(custom == File() ? FileSearchPath()
                                                                  : FileSearchPath(custom.getFullPathName()));
            safe->notify(String(list.size()) + " VST3 plug-ins available in the channel rack");
            safe->closeEditor();
            safe->engine.capturePluginState(safe->session);
            auto err = safe->engine.setSession(safe->session);
            if (err.isNotEmpty())
                safe->notify(err);
        });
}
void Studio::trackMenu()
{
    if (recording)
        return;
    PopupMenu m;
    m.addSectionHeader("Add track");
    m.addItem(1, "Audio track");
    m.addItem(2, "Ember Synth track");
    m.addItem(3, "Drift Pad track");
    m.addItem(8, "Vector Poly track");
    m.addItem(13, "Meridian sampler track");
    m.addItem(9, "Generate music or samples...");
    PopupMenu returns;
    m.addItem(12, "Group bus...");
    returns.addItem(10,"Halo Reverb return"); returns.addItem(11,"Empty FX return");
    returns.addItem(15,"Ping-pong echo return");
    returns.addItem(16,"Swung ping-pong echo return");
    returns.addItem(17,"Ducked plate return");
    m.addSubMenu("FX return",returns);
    m.addSeparator();
    m.addItem(4, "Import audio...");
    m.addItem(5, "Import MIDI...");
    if (selected())
    {
        m.addSeparator();
        if (instrumentStrip::routable(*selected()))
            m.addItem(14, "Instrument outputs...");
        m.addItem(6, "Rename selected track...");
        m.addItem(7, "Remove selected track...");
    }
    m.showMenuAsync(PopupMenu::Options().withTargetComponent(&add),
                    [safe = SafePointer<Studio>(this)](int r)
                    {
                        if (!safe || !r)
                            return;
                        auto &s = *safe.getComponent();
                        if (r == 12) { s.newGroup(); return; }
                        if (r == 10) {s.addReturn(sendsUI::ReturnEffect::halo); return;}
                        if (r == 11) {s.addReturn(sendsUI::ReturnEffect::empty); return;}
                        if (r == 15) {s.addReturn(sendsUI::ReturnEffect::echo); return;}
                        if (r == 16) {s.addReturn(sendsUI::ReturnEffect::swungEcho); return;}
                        if (r == 17) {s.addReturn(sendsUI::ReturnEffect::duckedHalo); return;}
                        if (r == 14) {s.showInstrumentOutputs(s.active); return;}
                        if (r == 4 || r == 5)
                        {
                            s.browse(r == 5);
                            return;
                        }
                        if (r == 6 && s.selected())
                        {
                            auto id = s.selected()->id;
                            s.input("Rename track", "Track name", s.selected()->name,
                                    [safe, id](String name)
                                    {
                                        if (!safe)
                                            return;
                                        for (auto &t : safe->session.tracks)
                                            if (t.id == id)
                                            {
                                                t.name = name;
                                                safe->sync();
                                                break;
                                            }
                                    });
                            return;
                        }
                        if (r == 7 && s.selected())
                        {
                            s.removeTrackWithOutputs(s.selected()->id);
                            return;
                        }
                        if (r == 9)
                        {
                            s.openGenerator();
                            return;
                        }
                        int i = (int)s.session.tracks.size();
                        auto t = makeTrack(r == 1 ? "audio" : "midi",
                                           r == 1   ? "Audio " + String(i + 1)
                                           : r == 2 ? "Ember Synth"
                                           : r == 13 ? "Meridian"
                                           : r == 8 ? "Vector Poly"
                                                    : "Drift Pad",
                                           i);
                        if (r == 13) { t.instrument="meridian";t.instrumentPlugin=newDevice("meridian"); }
                        if (r == 3)
                            t.instrument = "pad";
                        if (r == 8)
                        {
                            t.instrument = "vector";
                            t.instrumentPlugin = newDevice("vector");
                        }
                        s.session.tracks.push_back(std::move(t));
                        s.sync();
                        s.arrangement.selectTrack(i);
                        s.select(i);
                    });
}

void Studio::chooseAudioInput(int index)
{
    if (recording || !isPositiveAndBelow(index, int(session.tracks.size()))) return;
    const auto& track = session.tracks[size_t(index)];
    if (track.type != "audio" || track.freeze) return;
    const auto port = engine.devices().getCurrentAudioDevice();
    const auto names = port ? port->getInputChannelNames() : StringArray{};
    const auto enabled = port ? port->getActiveInputChannels() : BigInteger{};
    const auto deviceName = port ? port->getName() : String{};
    std::vector<int> physical{-1};
    StringArray leftNames{"Automatic (first enabled input or pair)"}, rightNames{"Mono (one channel)"};
    const auto last = jmin(AudioInputRoute::maxChannels - 1,
        jmax(names.size() - 1, track.audioInput.left, track.audioInput.right));
    for (int channel = 0; channel <= last; ++channel)
    {
        if (!enabled[channel] && channel != track.audioInput.left && channel != track.audioInput.right) continue;
        String label = "Input " + String(channel + 1);
        if (channel < names.size() && names[channel].isNotEmpty()) label += " / " + names[channel];
        if (!enabled[channel]) label += " (unavailable)";
        physical.push_back(channel);
        leftNames.add(label);
        rightNames.add(label);
    }

    auto* dialog = new AlertWindow("Recording input for " + track.name,
        (deviceName.isNotEmpty() ? deviceName + "\n" : String{}) +
        "Enable more interface inputs in Audio and MIDI settings.", MessageBoxIconType::NoIcon, this);
    dialog->addComboBox("left", leftNames, "Left or mono input");
    dialog->addComboBox("right", rightNames, "Right input");
    auto* left = dialog->getComboBoxComponent("left");
    auto* right = dialog->getComboBoxComponent("right");
    auto item = [&](int channel) { return int(std::find(physical.begin(), physical.end(), channel) - physical.begin()) + 1; };
    left->setSelectedId(item(track.audioInput.left), dontSendNotification);
    right->setSelectedId(item(track.audioInput.right), dontSendNotification);
    for (size_t n = 1; n < physical.size(); ++n)
    {
        left->setItemEnabled(int(n + 1), enabled[physical[n]]);
        right->setItemEnabled(int(n + 1), enabled[physical[n]]);
    }
    right->setEnabled(left->getSelectedId() != 1);
    left->onChange = [left, right] { right->setEnabled(left->getSelectedId() != 1); };
    dialog->addButton("Assign", 1, KeyPress(KeyPress::returnKey));
    dialog->addButton("Cancel", 0, KeyPress(KeyPress::escapeKey));
    dialog->enterModalState(true, ModalCallbackFunction::create(
        [safe = SafePointer<Studio>(this), form = SafePointer<AlertWindow>(dialog),
         revision = projectOpenRevision, id = track.id, physical = std::move(physical), deviceName](int confirmed)
        {
            if (!confirmed || !safe || !form || safe->recording || safe->projectOpenRevision != revision) return;
            const auto current = instrumentStrip::index(safe->session, id);
            if (current < 0) return;
            auto& track = safe->session.tracks[size_t(current)];
            if (track.type != "audio" || track.freeze) return;
            const int leftIndex = form->getComboBoxComponent("left")->getSelectedId() - 1;
            const int rightIndex = form->getComboBoxComponent("right")->getSelectedId() - 1;
            if (!isPositiveAndBelow(leftIndex, int(physical.size())) || !isPositiveAndBelow(rightIndex, int(physical.size()))) return;
            const AudioInputRoute route{physical[size_t(leftIndex)], leftIndex > 0 ? physical[size_t(rightIndex)] : -1};
            if (route == track.audioInput) return;
            if (!route.valid()) { safe->showProblem("Choose different channels for left and right, or choose Mono."); return; }
            const auto* activeDevice = safe->engine.devices().getCurrentAudioDevice();
            const auto active = activeDevice ? activeDevice->getActiveInputChannels() : BigInteger{};
            if (!route.automatic() && (!activeDevice || activeDevice->getName() != deviceName ||
                !active[route.left] || (route.stereo() && !active[route.right])))
            {
                safe->showProblem("The selected input is unavailable. Reopen Recording input to see the active channels.");
                return;
            }
            track.audioInput = route;
            safe->sync(false);
            safe->notify(track.name + " uses " + route.label());
        }), true);
}
void Studio::returnMenu()
{
    if (recording) return;
    PopupMenu menu;
    menu.addSectionHeader("Group bus");
    menu.addItem(3, "Create group...");
    if (selected()) menu.addItem(4, String::fromUTF8(u8"Group “") + selected()->name + String::fromUTF8(u8"”…"));
    menu.addSeparator();
    menu.addSectionHeader("FX return");
    menu.addItem(1,"Halo Reverb return");
    menu.addItem(7,"Ducked plate return");
    menu.addItem(2,"Empty FX return");
    menu.addItem(5,"Ping-pong echo return");
    menu.addItem(6,"Swung ping-pong echo return");
    menu.showMenuAsync(PopupMenu::Options().withTargetComponent(&createReturnButton),
                       [safe=SafePointer<Studio>(this), source=channelId(active), project=session.folder](int choice)
    {
        if (!safe || safe->session.folder != project) return;
        if (choice == 1) safe->addReturn(sendsUI::ReturnEffect::halo);
        if (choice == 2) safe->addReturn(sendsUI::ReturnEffect::empty);
        if (choice == 3) safe->newGroup();
        if (choice == 4 && source.isNotEmpty()) safe->newGroup(source);
        if (choice == 5) safe->addReturn(sendsUI::ReturnEffect::echo);
        if (choice == 6) safe->addReturn(sendsUI::ReturnEffect::swungEcho);
        if (choice == 7) safe->addReturn(sendsUI::ReturnEffect::duckedHalo);
    });
}
void Studio::newGroup(String sourceId)
{
    if (recording) return;
    auto* source = sendsUI::channel(session, sourceId);
    if (sourceId.isNotEmpty() && !source) return;
    auto base = source ? source->name + " bus" : String("Group");
    auto name = base;
    for (int n = 2; std::any_of(session.tracks.begin(), session.tracks.end(),
                                 [&](const auto& t) { return t.name == name; }); ++n)
        name = base + " " + String(n);
    input("Create group bus", "Group name", name,
          [safe=SafePointer<Studio>(this), sourceId, project=session.folder](String result)
    {
        if (!safe || safe->recording || safe->session.folder != project) return;
        const int index = createGroupChannel(safe->session, result, sourceId);
        if (index < 0) return;
        safe->sync();
        safe->arrangement.selectTrack(index);
        safe->select(index);
        if (sourceId.isEmpty()) safe->editGroupInputs(index, safe->createReturnButton.getScreenBounds());
        safe->notify(result + (sourceId.isEmpty() ? " created. Choose it as a channel output to route audio." : " receives the selected channel."));
    });
}
void Studio::editGroupInputs(int i, Rectangle<int> anchor)
{
    if (recording || !isPositiveAndBelow(i, int(session.tracks.size())) || session.tracks[size_t(i)].type != "group") return;
    auto editor = std::make_unique<GroupInputs>(session, session.tracks[size_t(i)].id);
    const auto safe = Component::SafePointer<Studio>(this);
    editor->onRouted = [safe]{if (safe) safe->sync();};
    editor->editingLocked = [safe]{return !safe || safe->recording;};
    groupInputCallout.reset();
    groupInputEditor = std::move(editor);
    groupInputCallout = std::make_unique<CallOutBox>(*groupInputEditor, getLocalArea(nullptr,anchor), this);
    groupInputCallout->enterModalState(true);
}
void Studio::addReturn(sendsUI::ReturnEffect effect)
{
    if (recording) return;
    const int index=sendsUI::appendReturn(session,effect);
    if (index<0)return;
    sync();
    arrangement.selectTrack(index);select(index);
    notify(session.tracks[size_t(index)].name+" added. Open Sends on a source channel to feed it.");
}
void Studio::openSends(int index)
{
    if (session.tracks.empty()) return;
    if (!isPositiveAndBelow(index,int(session.tracks.size()))) index=0;
    const auto id=session.tracks[size_t(index)].id;
    if(!sendWindow)
    {
        sendWindow=std::make_unique<SendWindow>(session,id,*this);
        auto& panel=*sendWindow->editor;
        panel.editingLocked=[this]{return recording;};
        panel.onTopology=[this]{sync();};
        panel.onMix=[this]{engine.setMix(session);dirty=true;mixer.repaint();};
        panel.onCommit=[this]{checkpointMix();};
        panel.onPreview = [this](const String& src, const String& dst, float gain, float balance) {
            engine.previewSendControls(src, dst, gain, balance);
        };
        auto selectSendLane=[this](const String& sourceId,const String& targetId,bool balance)
        {
            if(recording)return;
            auto* source=sendsUI::channel(session,sourceId);
            if(!sendsUI::route(source,targetId))return;
            const int index=int(source-session.tracks.data());
            sendWindow->setVisible(false);
            selectLane(index,balance ? sendsUI::balanceLaneId(targetId) : sendsUI::laneId(targetId),true);
        };
        panel.onAutomate=[selectSendLane](const String& sourceId,const String& targetId) {
            selectSendLane(sourceId,targetId,false);
        };
        panel.onAutomateBalance=[selectSendLane](const String& sourceId,const String& targetId) {
            selectSendLane(sourceId,targetId,true);
        };
        panel.onOpenReturn=[this](const String& target)
        {
            for(size_t i=0;i<session.tracks.size();++i) if(session.tracks[i].id==target && session.tracks[i].type=="return")
            {
                arrangement.selectTrack(int(i));select(int(i));
                sendWindow->setVisible(false);return;
            }
        };
    }
    sendWindow->editor->setSource(id);
    sendWindow->setVisible(true);sendWindow->toFront(true);
}
void Studio::updateSendWindow()
{
    if (sendWindow && sendWindow->isVisible()) sendWindow->editor->scheduleRefresh();
}
void Studio::effectMenu(DevicePicker picker)
{
    if (recording)
        return;
    PopupMenu m;
    const bool instrument = picker == DevicePicker::instrument;
    if(instrument && bakedDevice(active,-1)){notify("Thaw the track to change its instrument.");return;}
    m.addSectionHeader(instrument                     ? "Instruments"
                       : picker == DevicePicker::post ? "Post FX (after fader)"
                                                      : "Inserts (before fader)");
    StringArray ids = instrument ? StringArray{"meridian", "vector", "synth", "pad"}
                                 : StringArray{"spectral-eq", "multiband", "tide-rider", "parallax", "reverb", "eq", "compressor", "transient", "pulse-duck", "limiter"};
    for (int i = 0; i < ids.size(); ++i)
        m.addItem(i + 1, builtinName(ids[i]));
    if (!instrument)
    {
        PopupMenu motion;
        for (const auto* id : {"echo", "chorus", "flanger", "pendulum"})
        {
            ids.add(id);
            motion.addItem(ids.size(), builtinName(id));
        }
        m.addSubMenu("Delay and modulation", motion);
        ids.add("crusher");
        m.addItem(ids.size(), builtinName("crusher"));
        ids.add("saturator");
        m.addItem(ids.size(), builtinName("saturator"));
    }
    bool header = false;
    for (const auto &p : engine.knownPlugins())
        if (p.isInstrument == instrument)
        {
            if (!header)
            {
                header = true;
                m.addSeparator();
                m.addSectionHeader("VST3");
            }
            ids.add(p.createIdentifierString());
            m.addItem(ids.size(), p.name);
        }
    StringArray kickSources;
    if (picker == DevicePicker::insert && active >= 0)
    {
        PopupMenu keys;
        keys.addSectionHeader("Dry sidechain source");
        for (size_t i = 0; i < session.tracks.size(); ++i)
        {
            const auto& track = session.tracks[i];
            if (int(i) == active || !canSidechainFrom(session, active, track.id)) continue;
            kickSources.add(track.id);
            keys.addItem(ids.size() + kickSources.size(), String(int(i) + 1) + "  " + track.name);
        }
        if (!kickSources.isEmpty())
            m.addSubMenu("Keyed Kick Room insert", keys);
    }
    m.showMenuAsync(PopupMenu::Options().withTargetComponent(&rack),
                    [safe = SafePointer<Studio>(this), ids, picker, instrument, owner = channelId(active),
                     project = projectOpenRevision, kickSources](int r)
                    {
                        if (!safe || r < 1 || r > ids.size() + kickSources.size())
                            return;
                        auto &s = *safe.getComponent();
                        if (s.projectOpenRevision != project || s.recording || s.channelId(s.active) != owner ||
                            (instrument && s.bakedDevice(s.active,-1)))
                            return;
                        if (r > ids.size())
                        {
                            if (s.exporting || s.startupAudioPreparing || s.audibleConductor || s.writeDirty)
                            {
                                s.notify("Finish the current export or edit before adding the keyed insert.");
                                return;
                            }
                            const auto source = kickSources[r - ids.size() - 1];
                            s.engine.capturePluginState(s.session);
                            auto candidate = s.session;
                            int slot = -1;
                            if (auto result = keyedDuck::insertKickRoom(candidate, s.active, source, slot); result.failed())
                            {
                                s.showProblem(result.getErrorMessage());
                                return;
                            }
                            s.stopMidiSource();
                            s.closeEditor();
                            if (auto issue = s.engine.setSession(candidate, true, true); issue.isNotEmpty())
                            {
                                s.showProblem(issue);
                                return;
                            }
                            s.lastEdit = s.session;
                            s.session = std::move(candidate);
                            s.sync(false);
                            s.openEditor(s.active, slot);
                            s.notify("Added Kick Room below 145 Hz with a dry sidechain.");
                            return;
                        }
                        auto device = newDevice(ids[r - 1]);
                        if (instrument)
                        {
                            s.replaceTrackInstrument(owner, std::move(device));
                            return;
                        }
                        if (!s.canEditInstrumentOutputs() || s.audibleConductor || s.writeDirty ||
                            s.clipPrintCancel || s.freezeInProgress.isNotEmpty())
                        {
                            s.notify("Finish the active audio or automation edit before adding an effect.");
                            return;
                        }
                        s.closeEditor();
                        auto before = s.session;
                        s.engine.capturePluginState(before);
                        auto candidate = before;
                        const bool post = picker == DevicePicker::post;
                        auto& chain = s.effectChain(candidate, post);
                        const auto id = device.instanceId;
                        chain.push_back(std::move(device));
                        if (const auto error = s.engine.installEffectRack(before, candidate, id); error.isNotEmpty())
                        {
                            s.showProblem(error);
                            return;
                        }
                        s.lastEdit = std::move(before);
                        s.session = std::move(candidate);
                        s.checkpointDeviceEdit({});
                        s.undoStack.back().liveHistory = LiveHistory::effectRack;
                    });
}
void Studio::checkpointDeviceEdit(const String& error)
{
    checkpoint();
    rack.setTrack(active);
    mixer.repaint();updateSendWindow();
    if (error.isNotEmpty())
        notify(error);
}
void Studio::commitDeviceEdit(bool effectBypass)
{
    const bool updatedInPlace = effectBypass && engine.restoreEffectBypass(session);
    checkpointDeviceEdit(updatedInPlace ? String{} : engine.setSession(session, true));
    if (updatedInPlace) undoStack.back().liveHistory = LiveHistory::effectBypass;
}
void Studio::editRackDevice(int slot, std::optional<Rack::DropLocation> destination)
{
    if (recording || exporting || startupAudioPreparing || audibleConductor || writeDirty || bakedDevice(active, slot))
        return;
    if (slot == -1)
    {
        if (!destination && active >= 0)
            replaceTrackInstrument(channelId(active), {});
        return;
    }

    const bool post = isPostSlot(slot);
    const int index = post ? postSlotIndex(slot) : slot;
    const auto& current = effectChain(post);
    if (!isPositiveAndBelow(index, int(current.size()))) return;
    int insertion = destination ? destination->before : 0;
    if (destination)
    {
        const auto& target = effectChain(destination->post);
        if (insertion < 0 || insertion > int(target.size()) ||
            (!destination->post && bakedDevice(active, insertion))) return;
        if (destination->post == post && insertion > index) --insertion;
        if (destination->post == post && insertion == index) return;
    }

    stopMidiSource();
    closeEditor();
    Session before = session;
    engine.capturePluginState(before);
    Session candidate = before;
    auto& source = effectChain(candidate, post);
    auto device = std::move(source[size_t(index)]);
    source.erase(source.begin() + index);
    if (destination)
    {
        auto& target = effectChain(candidate, destination->post);
        target.insert(target.begin() + insertion, std::move(device));
    }
    else
    {
        auto& lanes = automation::lanes(candidate, active);
        lanes.erase(std::remove_if(lanes.begin(), lanes.end(), [&](const auto& lane) {
            return lane.instanceId == device.instanceId;
        }), lanes.end());
    }
    const bool updatedInPlace = engine.restoreEffectRack(before, candidate);
    lastEdit = std::move(before);
    session = std::move(candidate);
    checkpointDeviceEdit(updatedInPlace ? String{} : engine.setSession(session, true));
    undoStack.back().liveHistory = LiveHistory::effectRack;
    refreshLane();
    if (destination)
        rack.showEffect(destination->post ? postSlot(insertion) : insertion);
}
void Studio::bypass(int slot)
{
    if(bakedDevice(active,slot)){notify("Thaw the track to bypass a printed device.");return;}
    if (recording)
        return;
    PluginSlot *device = nullptr;
    if (slot == -1)
    {
        if (auto *t = selected(); t && t->type == "midi")
            device = &t->instrumentPlugin;
    }
    else
    {
        auto &chain = effectChain(isPostSlot(slot));
        const int index = isPostSlot(slot) ? postSlotIndex(slot) : slot;
        if (isPositiveAndBelow(index, (int)chain.size()))
            device = &chain[(size_t)index];
    }
    if (!device)
        return;
    closeEditor();
    engine.capturePluginState(session);
    device->bypass = !device->bypass;
    commitDeviceEdit(slot != -1);
}
void Studio::setMixerMode(MixerMode mode)
{
    if (mode != mixerMode) mixer.cancelControlDrag();
    mixerMode = mode;
    console.active = mode == MixerMode::expanded;
    arrangeTab.active = !console.active;
    resized();
    repaint();
}
void Studio::openReference(const File &a, const File &b, std::shared_ptr<void> temporary, bool preserveRelativeLevels,
                           ReferenceWindow::ReviewDraft review, ReferenceWindow::CueReview kind,
                           ReferenceWindow::TakeReview takeReview)
{
    ++savedTakeCompareRevision;
    stopMidiSource();
    if(warpWindow)warpWindow->stopPreview();
    if(beatMapWindow)beatMapWindow->stopPreview();
    if(pitchMidiWindow)pitchMidiWindow->stopPreview();
    if (!referenceWindow)
        referenceWindow = std::make_unique<ReferenceWindow>(
            engine,
            [safe = SafePointer<Studio>(this)]
            {
                if (!safe || safe->recording)
                    return false;
                if (safe->generator)
                    safe->generator->stopAudition();
                safe->stopFileAudition();
                safe->arrangement.stopTakeAudition();
                safe->engine.stop();
                return true;
            },
            session.folder.getChildFile("Comparisons"),
            [safe = SafePointer<Studio>(this)] { if (safe) safe->updateMonitorButton(); });
    if (a != File{} && b != File{})
        referenceWindow->setSources(a, b, std::move(temporary), preserveRelativeLevels,
                                    std::move(review), kind, std::move(takeReview));
    referenceWindow->setVisible(true);
    referenceWindow->toFront(true);
}
Result Studio::placeStereoTake(const lyria::Take& take)
{
    if(recording || exporting)return Result::fail("Finish recording or exporting before placing a take.");
    auto device=createBuiltin("parallax");
    const String preset="Mono / Wide upper air";
    int index=0;
    while(device && index<device->getNumPrograms() && device->getProgramName(index)!=preset)++index;
    if(!device || index==device->getNumPrograms())return Result::fail("The Parallax spatial preset is unavailable.");
    device->setCurrentProgram(index);MemoryBlock state;device->getStateInformation(state);
    PluginSlot slot{"parallax",state.toBase64Encoding(),false};
    int channel=-1;
    if(auto r=lyria::place(session,take,engine.position(),-1,-1,channel);r.failed())return r;
    session.tracks[size_t(channel)].inserts.push_back(std::move(slot));
    sync();arrangement.selectTrack(channel);select(channel);openEditor(channel,0);
    notify("Added "+take.brief.title+" with Parallax");return Result::ok();
}

void Studio::revealGeneratedClip(int trackIndex, int clipIndex)
{
    if (mixerMode == MixerMode::expanded) setMixerMode(MixerMode::docked);
    arrangement.revealClip(trackIndex, clipIndex);
    getTopLevelComponent()->toFront(true);
    arrangement.grabKeyboardFocus();
}

Result Studio::placeTakeLayers(std::vector<lyria::Take> takes, std::function<void(Result)> complete)
{
    if (recording || exporting || startupAudioPreparing || audibleConductor || writeDirty)
        return Result::fail("Finish the current recording, export or audio edit before placing layers.");
    if (takes.size() < 2) return Result::fail("Select two or more saved takes to layer.");
    const auto start = engine.position();
    const auto project = session.folder;
    const auto owner = projectOpenRevision, serial = editSerial;
    if (!Thread::launch([safe = SafePointer<Studio>(this), start, project, owner, serial,
                         takes = std::move(takes), complete = std::move(complete)]() mutable {
        std::vector<lyria::ComparedTake> sources(takes.size());
        auto status = Result::ok();
        for (size_t i = 0; i < takes.size(); ++i)
        {
            status = lyria::prepareTimelineLayer(project, takes[i], sources[i]);
            if (status.failed())
            {
                status = Result::fail(takes[i].brief.title + ": " + status.getErrorMessage());
                break;
            }
        }
        MessageManager::callAsync([safe, start, owner, serial, takes = std::move(takes), sources = std::move(sources),
                                   status, complete = std::move(complete)]() mutable {
            if (!safe || safe->projectOpenRevision != owner) return;
            if (status.failed()) { complete(status); return; }
            if (safe->editSerial != serial || safe->recording || safe->exporting ||
                safe->startupAudioPreparing || safe->audibleConductor || safe->writeDirty)
            {
                complete(Result::fail("The arrangement changed while checking the takes. Place the layers again."));
                return;
            }
            auto next = safe->session;
            const int firstTrack = int(next.tracks.size());
            for (const auto& take : takes)
            {
                int track = -1;
                if (auto placed = lyria::place(next, take, start, -1, -1, track); placed.failed())
                {
                    complete(placed);
                    return;
                }
            }
            auto verified = [sources = std::move(sources)]() {
                return std::all_of(sources.begin(), sources.end(), std::mem_fn(&lyria::ComparedTake::filesMatch))
                    ? Result::ok() : Result::fail("A selected source changed. Place the layers again.");
            };
            safe->commitClipBatch(std::move(next), false, [safe, firstTrack, count = takes.size(), complete](Result result) {
                if (safe && result.wasOk())
                {
                    safe->arrangement.refresh();
                    safe->revealGeneratedClip(firstTrack, 0);
                    safe->notify("Added " + String(int(count)) + " aligned take layers");
                }
                complete(result);
            }, false, std::move(verified));
        });
    })) return Result::fail("Could not start reading the take layers.");
    return Result::ok();
}

void Studio::openGenerator()
{
    if(warpWindow)warpWindow->stopPreview();
    if(beatMapWindow)beatMapWindow->stopPreview();
    if(pitchMidiWindow)pitchMidiWindow->stopPreview();
    if (!generator)
    {
        auto place =
            [safe = SafePointer<Studio>(this)](const lyria::Take &take, GenerateWindow::Destination destination)
        {
            const auto replaceClip = destination == GenerateWindow::Destination::selectedClip;
            const auto addLane = destination == GenerateWindow::Destination::takeLane;
            const auto inLoop = destination == GenerateWindow::Destination::loop;
            const auto appendTrack = destination == GenerateWindow::Destination::selectedAudioTrack;
            if (!safe)
                return Result::fail("The project is closed.");
            if (destination == GenerateWindow::Destination::measureQuality)
            {
                if (safe->analysisJob.busy())
                    return Result::fail("Audio measurement is already in progress.");
                if (!take.audio.existsAsFile())
                    return Result::fail("The original take audio is unavailable.");
                safe->analyseFile(take.audio, AnalysisLayoutHint::declared, take);
                return Result::ok();
            }
            if (safe->recording || safe->exporting || safe->startupAudioPreparing)
                return Result::fail("Wait for the current recording, export or audio preparation before placing a take.");
            if(destination==GenerateWindow::Destination::sampler)return safe->sliceTake(take);
            if(destination==GenerateWindow::Destination::chromaticSampler)return safe->sliceTake(take,true);
            if(destination==GenerateWindow::Destination::stereoTrack)return safe->placeStereoTake(take);
            if(destination==GenerateWindow::Destination::levelTrack)return safe->placeLevelTake(take);
            if (destination == GenerateWindow::Destination::fitInstrumentPart)
            {
                Range<double> span;
                const auto bounds = lyria::instrumentPartBounds(safe->session, take.brief, span);
                return bounds.wasOk() ? safe->fitGeneratedTake(take, span) : bounds;
            }
            const auto clipIndex = safe->arrangement.selectedClipIndex();
            if (destination == GenerateWindow::Destination::fitMatchedSection ||
                destination == GenerateWindow::Destination::fitSongRange)
            {
                Range<double> span;
                const auto bounds = destination == GenerateWindow::Destination::fitMatchedSection
                    ? lyria::matchedSectionBounds(safe->session, take.brief, span)
                    : lyria::timedSongBounds(safe->session, take.brief, span);
                return bounds.wasOk() ? safe->fitGeneratedTake(take, span) : bounds;
            }
            if(destination==GenerateWindow::Destination::fitLoop || destination==GenerateWindow::Destination::fitSection)
            {
                auto span=timeline::bounds(safe->session,true);
                if(destination==GenerateWindow::Destination::fitSection)
                {
                    const auto* t=safe->selected();
                    if(!t || safe->active!=safe->arrangement.selectedTrack() || !isPositiveAndBelow(clipIndex,int(t->clips.size())))
                        return Result::fail("Select a clip to define the destination span.");
                    const auto& c=t->clips[size_t(clipIndex)];span={c.beat,c.beat+c.length};
                }
                return safe->fitGeneratedTake(take,span);
            }
            if ((replaceClip || addLane) && (safe->active < 0 || (safe->selected() && safe->selected()->freeze)  || safe->arrangement.selectedTrack() != safe->active || clipIndex < 0))
                return Result::fail("Select an audio clip in the arrangement first.");
            if (appendTrack && (safe->active < 0 || safe->arrangement.selectedTrack() != safe->active))
                return Result::fail("Select an editable audio track first.");
            if (addLane)
            {
                const int channel = safe->active;
                String laneId;
                bool added = false;
                auto result = lyria::attachAsTake(safe->session,take,channel,clipIndex,laneId,added);
                if (result.wasOk())
                {
                    if (added) safe->sync();
                    safe->arrangement.editTakes(channel,clipIndex,laneId);
                    safe->notify(added ? "Added the saved take to the clip's take lanes" : "Opened the existing take lane");
                }
                return result;
            }
            int track = -1;
            const auto range = timeline::bounds(safe->session, true);
            auto result = lyria::place(safe->session, take, inLoop ? range.getStart() : safe->engine.position(),
                                       replaceClip ? safe->active : -1, safe->arrangement.selectedClipIndex(),
                                       track, inLoop ? range.getLength() : 0., appendTrack ? safe->active : -1);
            if (result.wasOk())
            {
                safe->sync();
                const auto& placed = safe->session.tracks[size_t(track)];
                safe->revealGeneratedClip(track, replaceClip ? clipIndex : int(placed.clips.size()) - 1);
                safe->notify(replaceClip ? "Replaced the clip source with the saved take" : "Added take to " + placed.name);
            }
            return result;
        };
        auto context = [this](bool loopRange)
        {
            GenerateWindow::Selection result;
            if (loopRange)
            {
                const ConductorMap map(session);const auto range=timeline::bounds(session,true,map);
                result.seconds=map.secondsBetween(range.getStart(),range.getEnd());result.bpm=map.tempoAt(range.getStart());
                return result;
            }
            const int i = arrangement.selectedClipIndex();
            const auto *t = selected();
            result.canHostTimeline = t && t->type == "audio" && active == arrangement.selectedTrack() && !t->freeze;
            if (result.canHostTimeline) result.trackId = t->id;
            if(t && active==arrangement.selectedTrack() && isPositiveAndBelow(i,int(t->clips.size())))
            {
                result.bpm=conductorMap.tempoAt(t->clips[size_t(i)].beat);
                if (t->type == "midi")
                {
                    result.midi = true;
                    result.trackId = t->id;
                    result.clipId = t->clips[size_t(i)].id;
                }
            }
            if (t && t->type == "audio" && active == arrangement.selectedTrack() &&
                isPositiveAndBelow(i, (int)t->clips.size()))
            {
                const auto &clip = t->clips[(size_t)i];
                result.name = clip.name;
                result.clipId = clip.id;
                result.trackId = t->id;
                result.seconds=ConductorMap(session).secondsBetween(clip.beat,clip.beat+clip.length);
                result.source = session.folder.getChildFile(clip.file);
                result.canHostTake = !t->freeze && clip.file.isNotEmpty() && clip.length > 0.;
                result.clipBeats = clip.length;
                const double offset = engine.position() - clip.beat;
                if (offset >= 0. && offset < clip.length) result.takeOffset = offset;
            }
            return result;
        };
        generator = std::make_unique<GenerateWindow>(
            session, engine.devices(), std::move(place), std::move(context),
            [safe = SafePointer<Studio>(this)](const File &a, const File &b, bool preserveRelativeLevels)
            {
                if (safe)
                    safe->openReference(a, b, {}, preserveRelativeLevels);
            },
            [safe = SafePointer<Studio>(this)]
            {
                if (!safe || safe->recording)
                    return false;
                if (safe->referenceWindow)
                    safe->referenceWindow->stopAudition();
                safe->stopFileAudition();
                safe->arrangement.stopTakeAudition();
                safe->engine.stop();
                return true;
            },
            [safe=SafePointer<Studio>(this)](bool useLoop)->String
            {
                if(!safe)return {};
                if(!useLoop && (safe->active<0 || safe->arrangement.selectedTrack()!=safe->active))return {};
                return lyria::scoreGuide(safe->session,safe->active,safe->arrangement.selectedClipIndex(),useLoop);
            },
            [safe = SafePointer<Studio>(this)](const lyria::Take& take, const lyria::TakeExcerpt& excerpt,
                                              const String& sectionId)
            {
                if (!safe) return Result::fail("The project is closed.");
                Range<double> span;
                const auto destination = lyria::excerptDestination(safe->session, sectionId, span);
                return destination.wasOk() ? safe->fitGeneratedTake(take, span, &excerpt) : destination;
            },
            [safe = SafePointer<Studio>(this)](const lyria::Take& take, const lyria::TakeExcerpt& excerpt,
                                              const GenerateWindow::Selection& clip, double localBeat)
            {
                if (!safe) return Result::fail("The project is closed.");
                if (safe->recording || safe->exporting)
                    return Result::fail("Finish recording or exporting before adding a take lane.");
                lyria::ExcerptLane lane;
                const auto result = lyria::attachExcerptAsTake(safe->session, take, excerpt, clip.trackId,
                                                               clip.clipId, localBeat, lane);
                if (result.failed()) return result;
                if (lane.added) safe->sync();
                safe->arrangement.editTakes(lane.track, lane.clip, lane.laneId);
                safe->notify(lane.added ? "Take excerpt added. Select its range to hear it in the comp."
                                       : "Opened the existing excerpt lane.");
                return Result::ok();
            },
            [safe = SafePointer<Studio>(this)](const lyria::Take& take, const lyria::TakeExcerpt& excerpt,
                                              const GenerateWindow::Selection& clip, Range<double> beats)
            {
                if (!safe || safe->recording || safe->exporting)
                    return Result::fail("Finish recording or exporting before fitting a take.");
                if (safe->audibleConductor) return Result::fail("Wait for the tempo map to finish updating.");
                lyria::FittedCompPlan plan;
                if (auto prepared = lyria::planFittedComp(safe->session, take, excerpt, clip.trackId, clip.clipId, beats, plan);
                    prepared.failed()) return prepared;
                return safe->queueFittedCompLane(std::move(plan));
            },
            [safe = SafePointer<Studio>(this)]
            {
                return safe ? safe->arrangement.selectedAudioClips() : lyria::AudioClipSelection{};
            },
            [safe = SafePointer<Studio>(this)](const lyria::Take& take, const lyria::CueWarpReview& review,
                                              const std::vector<int64>& boundaries, int cue,
                                              std::function<void(String)> done)
            {
                return safe ? safe->fitGeneratedCues(take, review, boundaries, cue, std::move(done))
                            : Result::fail("The project is closed.");
            },
            [safe = SafePointer<Studio>(this)](const lyria::Take& take, const lyria::CueWarpReview& review,
                const std::vector<int64>& boundaries, int cue, bool mix, std::function<bool()> visible,
                std::function<void(String)> done)
            {
                return safe ? safe->compareGeneratedCues(take, review, boundaries, cue, mix, std::move(visible), std::move(done))
                            : Result::fail("The project is closed.");
            },
            [this] { return engine.position(); },
            [safe = SafePointer<Studio>(this)](const lyria::Take& take, const lyria::TakeExcerpt& excerpt,
                                              const lyria::TakeGrooveGrid& grid) {
                return safe ? safe->openTakeGrooveCapture(take, excerpt, grid) : Result::fail("The project is closed.");
            },
            [safe = SafePointer<Studio>(this), revision = projectOpenRevision](lyria::Brief& draft,
                                         const lyria::DraftCuePlacement& preview, int& added) {
                if (!safe || safe->projectOpenRevision != revision) return Result::fail("The project is closed.");
                if (safe->recording || safe->exporting || safe->startupAudioPreparing || safe->audibleConductor ||
                    safe->writeDirty)
                    return Result::fail("Finish the current recording, export or edit before placing draft cues.");
                if (auto result = lyria::placeDraftCues(safe->session, draft, preview, added); result.failed()) return result;
                if (added > 0) safe->sectionMarkersChanged();
                return Result::ok();
            },
            [safe = SafePointer<Studio>(this)](const lyria::Take& take, const lyria::CueWarpReview& review,
                const std::vector<int64>& boundaries, int cue, std::function<bool()> visible,
                std::function<void(String)> done) {
                return safe ? safe->auditionGeneratedCue(take, review, boundaries, cue, std::move(visible), std::move(done))
                            : Result::fail("The project is closed.");
            },
            [safe = SafePointer<Studio>(this)](const File& first, const File& second, const String& sectionId,
                                                 std::function<bool()> visible,
                                                 std::function<void(String)> done) {
                return safe ? safe->compareSavedCueDrafts(first, second, sectionId, std::move(visible), std::move(done))
                            : Result::fail("The project is closed.");
            },
            [safe = SafePointer<Studio>(this)](const lyria::Take& first, const lyria::Take& second)
            {
                return safe ? safe->compareSavedGeneratedTakes(first, second) : Result::fail("The project is closed.");
            },
            [safe = SafePointer<Studio>(this)](const File& file)
            {
                return safe ? safe->openSavedGeneratedTakeComparison(file) : Result::fail("The project is closed.");
            },
            [safe = SafePointer<Studio>(this)](const lyria::Take& alternate)
            {
                return safe ? safe->compareGeneratedAlternateToParent(alternate) : Result::fail("The project is closed.");
            },
            [safe = SafePointer<Studio>(this)](const lyria::Take& take, const lyria::InstrumentPartTarget& reviewed,
                                                const lyria::TakeExcerpt& excerpt, const String& destinationTrack,
                                                std::shared_ptr<const lyria::PlacedInstrumentFit> placed,
                                                std::shared_ptr<const lyria::ComparedTake> candidate) {
                return safe ? safe->placeReviewedInstrumentPart(take, reviewed, excerpt, destinationTrack,
                                                                std::move(placed), std::move(candidate))
                            : Result::fail("The project is closed.");
            },
            [safe = SafePointer<Studio>(this)](const lyria::Take& take, const lyria::InstrumentPartTarget& reviewed,
                                                const lyria::TakeExcerpt& excerpt, std::function<bool()> current,
                                                std::function<void(String)> complete,
                                                std::optional<lyria::ReviewedInstrumentPart> first,
                                                const String& destinationTrack, std::shared_ptr<const lyria::PlacedInstrumentFit> placed,
                                                std::shared_ptr<const lyria::ComparedTake> candidate, bool surroundingBars) {
                return safe ? safe->compareReviewedInstrumentPart(take, reviewed, excerpt, std::move(current),
                                                                 std::move(complete), std::move(first), destinationTrack,
                                                                 std::move(placed), std::move(candidate), {}, surroundingBars)
                            : Result::fail("The project is closed.");
            },
            [safe = SafePointer<Studio>(this)](const std::vector<lyria::Take>& takes) {
                return safe ? safe->padKitFromTakes(takes) : Result::fail("The project is closed.");
            },
            [safe = SafePointer<Studio>(this), owner = projectOpenRevision](const lyria::Take& take,
                                                                           const lyria::TakeExcerpt& excerpt,
                                                                           double startBeat) {
                return safe && safe->projectOpenRevision == owner
                    ? safe->openTakeTriggerReview(take, excerpt, startBeat) : Result::fail("The project is closed.");
            });
        generator->setTakeDragStarted([safe = SafePointer<Studio>(this)] {
            if (!safe) return;
            if (safe->mixerMode == MixerMode::expanded) safe->setMixerMode(MixerMode::docked);
            safe->getTopLevelComponent()->toFront(false);
        });
        generator->setTakeLayerPlacement([safe = SafePointer<Studio>(this)](std::vector<lyria::Take> takes,
                                                                           std::function<void(Result)> complete) {
            return safe ? safe->placeTakeLayers(std::move(takes), std::move(complete))
                        : Result::fail("The project is closed.");
        });
        generator->setAudioReferencePreparation([safe = SafePointer<Studio>(this)](GenerateWindow::AudioReferenceScope scope) {
            if (safe) safe->draftAudioVariation(scope);
        });
        generator->setTakePitchReview([safe = SafePointer<Studio>(this), owner = projectOpenRevision](
            const lyria::Take& take, const lyria::TakeExcerpt& excerpt, double startBeat) {
            return safe && safe->projectOpenRevision == owner ? safe->openTakePitchReview(take, excerpt, startBeat)
                                                              : Result::fail("The project is closed.");
        });
        generator->setTimelineExcerptPlacement([safe = SafePointer<Studio>(this), owner = projectOpenRevision](
            const lyria::Take& take, const lyria::TakeExcerpt& excerpt, double beat, const String& destination) {
            if (!safe || safe->projectOpenRevision != owner) return Result::fail("The project is closed.");
            if (safe->recording || safe->exporting || safe->startupAudioPreparing || safe->audibleConductor || safe->writeDirty)
                return Result::fail("Finish the current recording, export or automation edit before placing the excerpt.");
            auto next = safe->session;
            int track = -1;
            auto result = lyria::placeExcerptAtPlayhead(next, take, excerpt, beat, track, destination);
            if (result.failed()) return result;
            safe->commitClipBatch(std::move(next), false, [&result](Result installed) { result = installed; });
            if (result.wasOk())
            {
                safe->arrangement.refresh();
                const auto& placed = safe->session.tracks[size_t(track)];
                safe->revealGeneratedClip(track, int(placed.clips.size()) - 1);
                safe->notify("Placed excerpt on " + placed.name + " at its original speed.");
            }
            return result;
        }, [safe = SafePointer<Studio>(this), owner = projectOpenRevision](const lyria::Take& take,
            const lyria::TakeExcerpt& excerpt, double beat, const String& destination, std::function<bool()> current,
            std::function<void(String)> done) {
            return safe && safe->projectOpenRevision == owner
                ? safe->compareTimelineExcerpt(take, excerpt, beat, destination, std::move(current), std::move(done))
                : Result::fail("The project is closed.");
        });
        generator->setAudioVariationReturn(
            [safe = SafePointer<Studio>(this)](const lyria::Take& take) {
                return safe ? safe->openAudioVariationReturn(take) : Result::fail("The project is closed.");
            },
            [safe = SafePointer<Studio>(this)](const lyria::Take& take, const lyria::TakeExcerpt& excerpt,
                                              const lyria::AudioVariationTarget& target, Range<double> beats,
                                              std::function<void(String)> done) {
                return safe ? safe->placeAudioVariation(take, excerpt, target, beats, std::move(done))
                            : Result::fail("The project is closed.");
            },
            [safe = SafePointer<Studio>(this)](const lyria::Take& take, const lyria::TakeExcerpt& excerpt,
                                              const lyria::AudioVariationTarget& target, Range<double> beats,
                                              std::function<bool()> current,
                                              std::function<void(String)> done) {
                return safe ? safe->compareAudioVariation(take, excerpt, target, beats, std::move(current), std::move(done))
                            : Result::fail("The project is closed.");
            });
        generator->setFittedClipComparison([safe = SafePointer<Studio>(this), owner = projectOpenRevision](
            const lyria::Take& take, const lyria::TakeExcerpt& excerpt, const GenerateWindow::Selection& clip,
            Range<double> localBeats, std::function<bool()> current, std::function<void(String)> done) {
            if (!safe || safe->projectOpenRevision != owner) return Result::fail("The project is closed.");
            return safe->compareFittedTakeMix(take, excerpt, localBeats, {}, clip.trackId, clip.clipId,
                                               std::move(current), std::move(done));
        });
        generator->setSavedPartFitComparison([safe = SafePointer<Studio>(this), owner = projectOpenRevision](
            const File& a, const File& b, const String& destination, std::function<bool()> current,
            std::function<void(String)> done) {
            return safe && safe->projectOpenRevision == owner
                ? safe->compareSavedPartFits(a, b, destination, std::move(current), std::move(done))
                : Result::fail("The project is closed.");
        });
        if (!preview) generator->enableLiveGeneration();
    }
    generator->updateTempo(ConductorMap(session).tempoAt(engine.position()));
    generator->setVisible(true);
    generator->toFront(true);
}
void Studio::loadArtwork()
{
    guideCover.setVisible(productionNotes::file(session).existsAsFile());
    if (session.artwork == "builtin:after-hours" ||
        (session.artwork.isEmpty() && session.name == "After Hours"))
        projectArt =
            ImageCache::getFromMemory(StudioArtwork::AfterHours_jpg, StudioArtwork::AfterHours_jpgSize);
    else if (session.artwork.isNotEmpty())
        projectArt = ImageFileFormat::loadFrom(session.folder.getChildFile(session.artwork));
    else
        projectArt = {};
    if (projectArt.getWidth() > 1600 || projectArt.getHeight() > 1600)
    {
        float scale = 1600.f / jmax(projectArt.getWidth(), projectArt.getHeight());
        projectArt = projectArt.rescaled(jmax(1, roundToInt(projectArt.getWidth() * scale)),
                                         jmax(1, roundToInt(projectArt.getHeight() * scale)));
    }
}
void Studio::chooseArtwork()
{
    chooser = std::make_unique<FileChooser>("Choose project artwork", File(), "*.jpg;*.jpeg;*.png");
    chooser->launchAsync(FileBrowserComponent::openMode | FileBrowserComponent::canSelectFiles,
                         [safe = SafePointer<Studio>(this)](const FileChooser &choice)
                         {
                             if (!safe || choice.getResult() == File())
                                 return;
                             auto source = choice.getResult();
                             if (ImageFileFormat::loadFrom(source).isNull())
                             {
                                 safe->showProblem("Select a PNG or JPEG image.");
                                 return;
                             }
                             auto dir = safe->session.folder.getChildFile("Sources/Artwork");
                             if (auto r = dir.createDirectory(); r.failed())
                             {
                                 safe->showProblem(r.getErrorMessage());
                                 return;
                             }
                             auto dest = source.isAChildOf(dir)
                                             ? source
                                             : dir.getNonexistentChildFile(source.getFileNameWithoutExtension(),
                                                                           source.getFileExtension());
                             if (dest != source && !source.copyFileTo(dest))
                             {
                                 safe->showProblem("Could not copy the artwork into this project.");
                                 return;
                             }
                             safe->session.artwork =
                                 dest.getRelativePathFrom(safe->session.folder).replaceCharacter('\\', '/');
                             safe->loadArtwork();
                             safe->checkpoint();
                             safe->notify("Project artwork updated");
                         });
}
void Studio::sidechainMenu(int slot)
{
    sidechainMenu(active,slot,rack);
}
void Studio::sidechainMenu(int track, int slot, Component& anchor)
{
    if (recording || bakedDevice(track,slot) || !engine.acceptsSidechain(track, slot))
        return;
    const auto *device = automation::device(session, {track, slot});
    if (!device)
        return;
    const auto owner = channelId(track), instance = device->instanceId;
    StringArray sources;
    PopupMenu menu;
    menu.addItem(1, "Internal input", true, device->sidechainTrackId.isEmpty());
    menu.addSectionHeader("Track signal before inserts and fader");
    for (const auto &t : session.tracks)
    {
        sources.add(t.id);
        const bool routable = canSidechainFrom(session, track, t.id);
        menu.addItem(1 + sources.size(), t.name + (routable ? "" : " (feedback)"), routable, t.id == device->sidechainTrackId);
    }
    menu.showMenuAsync(
        PopupMenu::Options().withTargetComponent(&anchor),
        [safe = SafePointer<Studio>(this), owner, instance, sources](int choice)
        {
            if (!safe || safe->recording || choice < 1 || choice > 1 + sources.size())
                return;
            auto addr = automation::locate(safe->session, owner, instance);
            if (!addr)
                return;
            const auto source = choice == 1 ? String() : sources[choice - 2];
            if (source.isNotEmpty() && !canSidechainFrom(safe->session, addr->track, source))
                return;
            const auto* current = automation::device(safe->session,*addr);
            if (!current || current->sidechainTrackId == source) return;
            const auto openOwner = safe->watchedTrack, openInstance = safe->watchedDevice;
            const auto windowBounds = safe->editor ? safe->editor->getBounds() : Rectangle<int>{};
            safe->closeEditor();
            safe->engine.capturePluginState(safe->session);
            const bool post = isPostSlot(addr->slot);
            auto &bus = addr->track < 0 ? (post ? safe->session.masterPostFx : safe->session.masterInserts)
                                        : (post ? safe->session.tracks[(size_t)addr->track].postFx
                                                : safe->session.tracks[(size_t)addr->track].inserts);
            bus[(size_t)(post ? postSlotIndex(addr->slot) : addr->slot)].sidechainTrackId = source;
            safe->commitDeviceEdit();
            if (auto open = automation::locate(safe->session,openOwner,openInstance))
            {
                safe->openEditor(open->track,open->slot);
                if (safe->editor && !windowBounds.isEmpty()) safe->editor->setBoundsConstrained(windowBounds);
            }
        });
}
void Studio::slotMenu(int slot)
{
    if (recording)
        return;
    PopupMenu menu;
    if (slot == -1)
    {
        freezeui::addStageAction(menu,*this,session,active,slot,arrangement.onFreeze);
        menu.addItem(1, "Change instrument...",!bakedDevice(active,slot));
        menu.addItem(7, "Automate a parameter...");
        menu.addItem(6, "Remove instrument", !bakedDevice(active, slot));
        menu.showMenuAsync({},
                           [safe = SafePointer<Studio>(this), owner = channelId(active),
                            project = projectOpenRevision, serial = editSerial](int choice)
                           {
                               if (!safe || safe->projectOpenRevision != project || safe->editSerial != serial ||
                                   safe->channelId(safe->active) != owner) return;
                               if (choice == 1)
                                   safe->effectMenu(DevicePicker::instrument);
                               if (choice == 7)
                                   safe->browseParameters(safe->active, -1);
                               if (choice == 6)
                                   safe->editRackDevice(-1, {});
                           });
        return;
    }
    const bool post = isPostSlot(slot);
    const int index = post ? postSlotIndex(slot) : slot;
    const auto &chain = effectChain(post);
    if (!isPositiveAndBelow(index, (int)chain.size()))
        return;
    freezeui::addStageAction(menu,*this,session,active,slot,arrangement.onFreeze);
    const bool baked=bakedDevice(active,slot);
    menu.addItem(1, "Open editor",!baked);
    menu.addItem(7, "Automate a parameter...",!baked);
    menu.addItem(8, "Sidechain source...", engine.acceptsSidechain(active, slot));
    menu.addItem(2, "Bypass", !baked, chain[(size_t)index].bypass);
    const auto& device = chain[size_t(index)];
    PopupMenu settings;
    const bool hasA = device.settingsA.isNotEmpty();
    settings.addItem(20, hasA ? "Replace A with current settings" : "Store current settings as A");
    settings.addItem(21, "Swap A and current settings", hasA);
    settings.addItem(22, "Compare A on this channel", hasA && !device.bypass && active >= 0);
    settings.addItem(23, "Compare A in the mix", hasA && !device.bypass);
    settings.addItem(24, "Clear A", hasA);
    settings.addSeparator();
    settings.addItem(25, String::fromUTF8(u8"Open saved effect comparisons…"));
    menu.addSubMenu("Settings A/B", settings, !baked);
    menu.addItem(3, "Move up", !baked && index>0 && (post || !bakedDevice(active,index-1)));
    menu.addItem(4, "Move down", !baked && index + 1 < (int)chain.size());
    menu.addItem(5, post ? "Move to Inserts (before fader)" : "Move to Post FX (after fader)",!baked);
    addCopyEffectMenu(menu, active, slot);
    menu.addSeparator();
    menu.addItem(6, "Remove effect",!baked);
    menu.showMenuAsync({},
                       [safe = SafePointer<Studio>(this), slot, index, post, owner=channelId(active),
                        instance=chain[size_t(index)].instanceId, project=projectOpenRevision](int choice)
                       {
                           if (!safe || !choice || safe->projectOpenRevision != project)
                               return;
                           auto &s = *safe.getComponent();
                           auto at=automation::locate(s.session,owner,instance);
                           if(!at || at->track!=s.active || at->slot!=slot || s.bakedDevice(s.active,slot) ||
                              (choice==3 && !post && s.bakedDevice(s.active,index-1)))return;
                           if (choice == 8)
                           {
                               s.sidechainMenu(slot);
                               return;
                           }
                           if (choice == 7)
                           {
                               s.browseParameters(s.active, slot);
                               return;
                           }
                           if (choice == 1)
                           {
                               s.openEditor(slot);
                               return;
                           }
                           if (choice == 2)
                           {
                               s.bypass(slot);
                               return;
                           }
                           constexpr DeviceSettingsAction actions[]{DeviceSettingsAction::store, DeviceSettingsAction::swap,
                               DeviceSettingsAction::compareChannel, DeviceSettingsAction::compareMix, DeviceSettingsAction::clear};
                           if (isPositiveAndBelow(choice - 20, int(std::size(actions))))
                           {
                               s.deviceSettingsAction(slot, actions[choice - 20]);
                               return;
                           }
                           if (choice == 25)
                           {
                               s.effectComparisonMenu();
                               return;
                           }
                           switch (choice)
                           {
                           case 3:
                               s.editRackDevice(slot, Rack::DropLocation{post, index - 1});
                               break;
                           case 4:
                               s.editRackDevice(slot, Rack::DropLocation{post, index + 2});
                               break;
                           case 5:
                               s.editRackDevice(slot, Rack::DropLocation{!post, int(s.effectChain(!post).size())});
                               break;
                           case 6:
                               s.editRackDevice(slot, {});
                               break;
                           }
                       });
}
void Studio::input(const String &title, const String &field, const String &value,
                   std::function<void(String)> complete)
{
    auto *dialog = new AlertWindow(title, {}, MessageBoxIconType::NoIcon, this);
    dialog->addTextEditor("value", value, field);
    dialog->addButton("OK", 1, KeyPress(KeyPress::returnKey));
    dialog->addButton("Cancel", 0, KeyPress(KeyPress::escapeKey));
    auto weak = SafePointer<AlertWindow>(dialog);
    dialog->enterModalState(true,
                            ModalCallbackFunction::create(
                                [weak, complete = std::move(complete)](int result)
                                {
                                    if (weak && result)
                                    {
                                        auto s = weak->getTextEditorContents("value").trim();
                                        if (s.isNotEmpty())
                                            complete(s);
                                    }
                                }),
                            true);
}
void Studio::chooseLength()
{
    if (recording)
        return;
    input("Arrangement length", "Number of bars", String(session.bars),
          [safe = SafePointer<Studio>(this)](String value)
          {
              if (!safe)
                  return;
              int minBars = safe->session.sections.empty() ? 1 :
                  safe->conductorMap.barAt(safe->session.sections.back().beat) + 1;
              for (auto &t : safe->session.tracks)
                  for (auto &c : t.clips)
                      minBars = jmax(minBars, safe->conductorMap.barsForEnd(c.beat+c.length));
              int n = value.getIntValue();
              if (n < minBars || n > 65536)
              {
                  safe->showProblem("Choose a length between " + String(minBars) +
                                    " and 65536 bars. All clips and sections must fit inside the arrangement.");
                  return;
              }
              safe->session.bars = n;
              safe->sync();
              safe->resized();
          });
}
bool Studio::save()
{
    if (recording)
        stop();
    captureTouches();
    finishWritePass();
    engine.capturePluginState(session);
    session.conductorView=arrangement.conductorVisible()?1:0;
    const auto previousName = session.manifestName;
    auto result = saveSession(session);
    if (result.failed())
    {
        session.manifestName = previousName;
        showProblem(result.getErrorMessage());
        return false;
    }
    dirty = false;
    retireRecovery(true);
    beginRecovery();
    lastEdit = session;
    if (editor)
        editorBaseline = pluginStates(session);
    remember();
    notify(previousName == session.manifestName ? "Project saved"
                                                : "Saved project edition " + session.manifestName);
    repaint();
    return true;
}
bool Studio::hasPendingProductionNotes() const
{
    return productionNotesWindow && productionNotesWindow->hasPendingEdits();
}

void Studio::confirmProductionNotes(std::function<void()> action, std::function<void()> dismissed)
{
    if (productionNotesWindow)
        productionNotesWindow->confirmPendingEdits(std::move(action), std::move(dismissed));
    else
        action();
}

void Studio::confirmChanges(std::function<void()> action, std::function<void()> dismissed)
{
    if (exporting)
    {
        notify("Finishing the export before changing projects");
        if (dismissed) dismissed();
        return;
    }
    if (recording)
        stop();
    closeEditor();
    auto continueAfterNotes = [safe = SafePointer<Studio>(this), action = std::move(action), dismissed]
                              (bool shouldSave, bool shouldDiscard) mutable
    {
        if (!safe)
        {
            if (dismissed) dismissed();
            return;
        }
        safe->confirmProductionNotes([safe, action = std::move(action), dismissed, shouldSave, shouldDiscard] {
            if (!safe) return;
            if (shouldSave && !safe->save())
            {
                if (dismissed) dismissed();
                return;
            }
            if (shouldDiscard) safe->markRecoveryDiscard();
            action();
        }, dismissed);
    };
    if (!dirty)
    {
        continueAfterNotes(false, false);
        return;
    }
    AlertWindow::showYesNoCancelBox(MessageBoxIconType::QuestionIcon, "Save changes to " + session.name + "?",
                                    "Your edits are in this session. Save them before continuing?", "Save",
                                    "Discard", "Cancel", this,
                                    ModalCallbackFunction::create(
                                        [continueAfterNotes = std::move(continueAfterNotes),
                                         dismissed = std::move(dismissed)](int r) mutable
                                        {
                                            if (r == 1 || r == 2)
                                                continueAfterNotes(r == 1, r == 2);
                                            else if (dismissed)
                                                dismissed();
                                        }));
}
void Studio::requestQuit()
{
    confirmChanges([safe = SafePointer<Studio>(this)] {
        if (safe) safe->retireRecovery(false);
        JUCEApplicationBase::getInstance()->quit();
    });
}
void Studio::finishSessionReset(Session next)
{
    exampleBrowser.reset();
    arrangement.cancelRangeDrag();
    if (clipPrintCancel)
    {
        clipPrintCancel->store(true);
        clipPrintCancel.reset();
    }
    engine.setAudioInputMonitorMode(AudioInputMonitorMode::off);
    updateMonitorButton();
    instrumentOutputsWindow.reset();
    samplerWindow.reset();chromaticSampleWindow.reset();padKitWindow.reset();productionNotesWindow.reset();
    sectionWindow.reset();
    mediaWindow.reset();
    if(gainSourceCancel)gainSourceCancel->store(true);
    arrangement.cancelClipGainPreview();
    stopMidiSource();
    ++freezeHistoryRevision;freezeHistoryWindow.reset();stopFreezing();
    startupAudioPreparing=false;
    ++warpEditRevision;++conductorRevision;audibleConductor.reset();
    groupInputCallout.reset();
    groupInputEditor.reset();
    sendWindow.reset();
    analysisJob.cancel();
    levelWindow.reset();analysisWindow.reset();
    warpWindow.reset();beatMapWindow.reset();
    pitchMidiWindow.reset();
    referenceWindow.reset();
    if (variationRenderActive) variationRenderActive->store(false);
    variationRenderActive.reset();
    generator.reset();
    closeEditor();
    engine.stop();
    parameterPicker.reset();
    selectedLanes.clear();
    retireRecovery(false);
    session = std::move(next);
    restoreConductorView();
    loadArtwork();
    auto problem = engine.setSession(session);
    engine.seek(timeline::bounds(session, false).getStart());
    engine.capturePluginState(session);
    lastEdit = session;
    undoStack.clear();
    redoStack.clear();
    dirty = false;
    syncTimelineControls();
    arrangement.refresh();
    int i = openingTrack(session);
    arrangement.selectTrack(i);
    select(i);
    if (session.artwork == "builtin:after-hours" && i >= 0 && !session.tracks[(size_t)i].parameterLanes.empty())
    {
        automating = true;
        automation.active = true;
        refreshLane();
        arrangement.setAutomationVisible(true);
    }
    resized();
    if (session.sections.size()>1) arrangement.fitSong();
    remember();
    beginRecovery();
    if (problem.isEmpty())
        if (const auto deep = pathLengthProblem(session.folder, longestProjectPath); deep.isNotEmpty())
            problem = "Project opened. " + deep;
    notify(problem.isEmpty() ? "Project opened" : problem);
}
void Studio::load(const File& file, std::function<void()> opened, bool allowUnavailableMedia)
{
    Session s;
    auto result = loadSession(file, s);
    if (result.failed())
        showProblem(result.getErrorMessage());
    else
        resetSession(std::move(s), std::move(opened), allowUnavailableMedia);
}
void Studio::requestOpen(const File &f)
{
    if (f.hasFileExtension("undercutpack"))
    {
        unpackPortableProject(f, projectsFolder());
        return;
    }
    if (f.getFileName() != "Session.undercut" && f.getSiblingFile("Session.undercut").existsAsFile())
    {
        const auto stamp = ComparisonFileStamp::capture(f);
        auto original = std::make_shared<Session>();
        if (auto result = loadSession(f, *original); result.failed())
        {
            showProblem(result.getErrorMessage());
            return;
        }
        auto openLive = [safe = SafePointer<Studio>(this), owner = projectOpenRevision, original, stamp] {
            if (!safe || safe->projectOpenRevision != owner) return;
            safe->confirmChanges([safe, owner, original, stamp] {
                if (!safe || safe->projectOpenRevision != owner) return;
                if (!stamp.matchesDisk()) { safe->showProblem("The project changed. Open it again."); return; }
                safe->resetSession(std::move(*original));
            });
        };
        if (!offerFrozenSibling(*original, openLive))
            openLive();
        return;
    }
    confirmChanges(
        [safe = SafePointer<Studio>(this), owner = projectOpenRevision, f]
        {
            if (safe && safe->projectOpenRevision == owner)
                safe->load(f);
        });
}
void Studio::openProject()
{
    auto initialFolder = projectsFolder();
    chooser = std::make_unique<FileChooser>("Open an Undercut project", initialFolder,
                                            "*.undercut;*.undercutpack");
    chooser->launchAsync(FileBrowserComponent::openMode | FileBrowserComponent::canSelectFiles,
                         [safe = SafePointer<Studio>(this), owner = projectOpenRevision](const FileChooser &f)
                         {
                             if (safe && safe->projectOpenRevision == owner && f.getResult().existsAsFile())
                                 safe->requestOpen(f.getResult());
                         });
}
void Studio::createProject()
{
    projectsFolder().createDirectory();
    chooser = std::make_unique<FileChooser>("Create a project folder",
                                            projectsFolder().getNonexistentChildFile("Untitled", ""), "*", true,
                                            false, this);
    chooser->launchAsync(FileBrowserComponent::saveMode | FileBrowserComponent::canSelectFiles,
                         [safe = SafePointer<Studio>(this)](const FileChooser &f)
                         {
                             if (!safe || f.getResult() == File())
                                 return;
                             auto folder = f.getResult();
                             if (folder.exists())
                             {
                                 safe->showProblem("Choose a new folder name for this project.");
                                 return;
                             }
                             Session next;
                             next.folder = folder;
                             next.name = folder.getFileName();
                             next.bpm = 120;
                             next.tracks.push_back(makeTrack("audio", "Audio 1", 0));
                             next.tracks.push_back(makeTrack("midi", "Ember Synth", 1));
                             auto result = saveSession(next);
                             if (result.failed())
                                 safe->showProblem(result.getErrorMessage());
                             else
                                 safe->resetSession(std::move(next));
                         });
}
void Studio::browse(bool midi)
{
    if (recording)
        return;
    chooser = std::make_unique<FileChooser>(midi ? "Import a MIDI file" : "Import audio", File(),
                                            midi ? "*.mid;*.midi" : "*.wav;*.aif;*.aiff;*.flac;*.ogg;*.mp3");
    chooser->launchAsync(FileBrowserComponent::openMode | FileBrowserComponent::canSelectFiles |
                             FileBrowserComponent::canSelectMultipleItems,
                         [safe = SafePointer<Studio>(this)](const FileChooser &f)
                         {
                             if (safe)
                                 safe->importFiles(f.getResults());
                         });
}
bool Studio::isInterestedInFileDrag(const StringArray &names)
{
    if (names.size() == 1 && File(names[0]).getFileName().equalsIgnoreCase("Stems.json")) return true;
    for (const auto &name : names)
        if (File file(name); file.hasFileExtension(projectOpenExtensions) ||
                             file.hasFileExtension("wav;aif;aiff;flac;ogg;mp3;mid;midi"))
            return true;
    return false;
}
namespace
{
Array<File> mediaDragFiles(const StringArray& names, const char* extensions)
{
    Array<File> sources;
    for (const auto& name : names)
    {
        const File source(name);
        if (!source.hasFileExtension(extensions)) return {};
        sources.add(source);
    }
    return sources;
}
Result longestAudioDrag(const Array<File>& sources, double& duration)
{
    double longest = 0.;
    for (const auto& source : sources)
    {
        double seconds = 0.;
        if (auto read = audioImportDuration(source, seconds); read.failed()) return read;
        longest = std::max(longest, seconds);
    }
    duration = longest;
    return Result::ok();
}
}
void Studio::fileDragEnter(const StringArray& names, int x, int y)
{
    fileDragExit(names);
    fileDragMove(names, x, y);
}
void Studio::fileDragMove(const StringArray& names, int x, int y)
{
    const juce::Point<int> p{x, y};
    if (!arrangement.isVisible() || !arrangement.getBounds().contains(p) ||
        recording || exporting || startupAudioPreparing || audibleConductor || writeDirty)
    {
        arrangement.clearAudioDropPreview();
        return;
    }
    if (!mediaDragFiles(names, "mid;midi").isEmpty())
    {
        arrangement.externalMidiDrop(arrangement.getLocalPoint(this, p), true, names.size());
        return;
    }
    if (names != externalAudioDrag)
    {
        externalAudioDrag = names;
        externalAudioDragDuration = 0.;
        longestAudioDrag(mediaDragFiles(names, "wav;aif;aiff;flac;ogg;mp3"), externalAudioDragDuration);
    }
    arrangement.externalAudioDrop(arrangement.getLocalPoint(this, p), externalAudioDragDuration, true, names.size());
}
void Studio::fileDragExit(const StringArray&)
{
    externalAudioDrag.clear();
    externalAudioDragDuration = 0.;
    arrangement.clearAudioDropPreview();
}
void Studio::filesDropped(const StringArray &names, int x, int y)
{
    fileDragExit(names);
    if (recording || exporting)
        return;
    if (names.size() == 1 && File(names[0]).getFileName().equalsIgnoreCase("Stems.json"))
    {
        importStemSet(File(names[0]));
        return;
    }
    const juce::Point<int> p{x, y};
    if (arrangement.isVisible() && arrangement.getBounds().contains(p))
    {
        const auto point = arrangement.getLocalPoint(this, p);
        if (const auto midi = mediaDragFiles(names, "mid;midi"); !midi.isEmpty())
        {
            importExternalMidiDrop(midi, point);
            return;
        }
        if (const auto audio = mediaDragFiles(names, "wav;aif;aiff;flac;ogg;mp3"); !audio.isEmpty())
        {
            importExternalAudioDrop(audio, point);
            return;
        }
    }
    Array<File> files;
    for (const auto &s : names)
    {
        File f(s);
        if (f.hasFileExtension(projectOpenExtensions))
        {
            requestOpen(f);
            return;
        }
        files.add(f);
    }
    importFiles(files);
}
void Studio::importExternalAudioDrop(const Array<File>& sources, juce::Point<int> point)
{
    if (startupAudioPreparing || audibleConductor || writeDirty)
    {
        notify("Finish the current audio or automation edit before dropping audio.");
        return;
    }
    double duration = 0.;
    if (auto measured = longestAudioDrag(sources, duration); measured.failed())
    {
        notify(measured.getErrorMessage());
        return;
    }
    const auto drop = arrangement.externalAudioDrop(point, duration, false, sources.size());
    if (!drop || drop->issue.isNotEmpty())
    {
        notify(drop ? drop->issue : String("Drop the audio over the arrangement timeline."));
        return;
    }
    const int track = drop->trackId.isEmpty() ? -1 : instrumentStrip::index(session, drop->trackId);
    if (track < 0 && drop->trackId.isNotEmpty())
    {
        notify("The destination track is no longer in this project.");
        return;
    }
    auto next = session;
    std::vector<AudioDropImport> placed;
    auto result = Result::ok();
    const bool batch = sources.size() > 1;
    if (batch)
        result = importDroppedAudioBatch(next, sources, drop->beat, placed);
    else
    {
        placed.resize(1);
        result = importDroppedAudio(next, sources.getFirst(), track, drop->beat, placed.front());
    }
    if (result.failed())
    {
        notify(result.getErrorMessage());
        return;
    }
    commitClipBatch(std::move(next), false, [&result](Result installed) { result = installed; });
    if (result.failed())
    {
        auto message = result.getErrorMessage();
        if (auto rollback = discardAudioDropCollections(placed); rollback.failed())
            message += " " + rollback.getErrorMessage();
        notify(message);
        return;
    }
    arrangement.refresh();
    const auto& first = placed.front();
    arrangement.revealClip(first.track, first.clip);
    notify(batch ? "Imported " + String(sources.size()) + " aligned audio files"
                 : "Imported " + sources.getFirst().getFileName() + " on " + session.tracks[size_t(first.track)].name);
}
void Studio::importExternalMidiDrop(const Array<File>& sources, juce::Point<int> point)
{
    if (recording || exporting || startupAudioPreparing || audibleConductor || writeDirty)
    {
        notify("Finish the current recording or edit before dropping MIDI.");
        return;
    }
    const auto drop = arrangement.externalMidiDrop(point, false, sources.size());
    if (!drop || drop->issue.isNotEmpty())
    {
        notify(drop ? drop->issue : String("Drop the MIDI over the arrangement timeline."));
        return;
    }
    std::vector<MidiFileImport> ready;
    for (const auto& source : sources)
    {
        auto& file = ready.emplace_back();
        if (auto parsed = prepareMidiFileImport(session, source, drop->beat, file); parsed.failed())
        {
            notify(parsed.getErrorMessage());
            return;
        }
    }
    if (drop->trackId.isEmpty())
    {
        commitMidiFileDrop(std::move(ready), {}, {});
        return;
    }
    const auto count = int(ready.front().parts.size());
    if (count == 1)
    {
        commitMidiFileDrop(std::move(ready), drop->trackId, 0);
        return;
    }
    PopupMenu parts;
    parts.addSectionHeader("Choose a MIDI part");
    for (int i = 0; i < count; ++i)
        parts.addItem(i + 1, String(i + 1) + ". " + ready.front().parts[size_t(i)].name);
    const auto where = arrangement.localPointToGlobal(point);
    auto prepared = std::make_shared<std::vector<MidiFileImport>>(std::move(ready));
    parts.showMenuAsync(PopupMenu::Options().withTargetComponent(&arrangement).withTargetScreenArea({where.x, where.y, 1, 1}),
        [safe = SafePointer<Studio>(this), owner = projectOpenRevision, serial = editSerial,
         target = drop->trackId, prepared, count](int choice) {
            if (!safe || !isPositiveAndBelow(choice - 1, count)) return;
            if (safe->projectOpenRevision != owner || safe->editSerial != serial)
            {
                safe->notify("The arrangement changed. Drop the MIDI file again.");
                return;
            }
            safe->commitMidiFileDrop(std::move(*prepared), target, choice - 1);
        });
}

void Studio::commitMidiFileDrop(std::vector<MidiFileImport> files, const String& track, std::optional<int> part)
{
    if (files.empty()) return;
    if (recording || exporting || startupAudioPreparing || audibleConductor || writeDirty)
    {
        notify("Finish the current recording or edit before placing MIDI.");
        return;
    }
    auto next = session;
    std::vector<MidiFilePlacement> placed;
    auto result = Result::ok();
    for (auto& file : files)
    {
        auto& placement = placed.emplace_back();
        result = placeMidiFileImport(next, std::move(file), track, part, placement);
        if (result.failed()) break;
    }
    if (result.wasOk())
        commitClipBatch(std::move(next), false, [&result](Result installed) { result = installed; });
    if (result.failed())
    {
        auto message = result.getErrorMessage();
        if (auto cleanup = discardMidiFileImports(placed); cleanup.failed()) message += " " + cleanup.getErrorMessage();
        notify(message);
        return;
    }
    arrangement.refresh();
    const auto& first = placed.front();
    arrangement.revealClip(first.track, first.clip);
    notify(track.isEmpty() ? "Imported MIDI at the drop position."
                           : "Placed MIDI on " + session.tracks[size_t(first.track)].name + ".");
}

void Studio::importFiles(const Array<File> &files)
{
    if (recording || files.isEmpty())
        return;
    StringArray errors;
    int first = (int)session.tracks.size(), imported = 0;
    int target = (files.size() == 1 && selected() && selected()->type == "audio") ? active : -1;
    for (const auto &f : files)
    {
        auto r = f.hasFileExtension("mid;midi") ? importMidi(session, f, engine.position())
                                                : importAudio(session, f, target, engine.position());
        if (r.failed())
            errors.add(r.getErrorMessage());
        else
            ++imported;
    }
    if (imported)
    {
        sync();
        int i = first < (int)session.tracks.size() ? first : target;
        arrangement.selectTrack(i);
        select(i);
        resized();
        notify("Imported " + String(imported) + (imported == 1 ? " file" : " files"));
    }
    if (!errors.isEmpty())
        showProblem(errors.joinIntoString("\n"));
}
void Studio::analyseFile(const File &file, AnalysisLayoutHint hint, std::optional<lyria::Take> originalTake)
{
    if (analysisJob.busy())
    {
        notify("Audio measurement is in progress");
        return;
    }
    if (file == File{})
    {
        chooser =
            std::make_unique<FileChooser>("Analyze a local render", session.folder.getChildFile("Mixdowns"),
                                          "*.wav;*.aif;*.aiff;*.flac;*.mp3");
        chooser->launchAsync(FileBrowserComponent::openMode | FileBrowserComponent::canSelectFiles,
                             [safe = SafePointer<Studio>(this)](const FileChooser &c)
                             {
                                 if (safe && c.getResult().existsAsFile())
                                     safe->analyseFile(c.getResult());
                             });
        return;
    }
    if (hint == AnalysisLayoutHint::declared)
    {
        const int channels = unlabelledPcmChannels(file);
        if (channels)
        {
            const auto choice = channels == 5   ? AnalysisLayoutHint::fiveLRCLsRs
                                : channels == 6 ? AnalysisLayoutHint::sixLRCLfeLsRs
                                                : AnalysisLayoutHint::eightLRCLfeBLBRSlSr;
            const String order = channels == 5   ? "L / R / C / Ls / Rs"
                                 : channels == 6 ? "L / R / C / LFE / Ls / Rs"
                                                 : "L / R / C / LFE / Back L / Back R / Side L / Side R";
            AlertWindow::showOkCancelBox(MessageBoxIconType::QuestionIcon, "Confirm the speaker order",
                                         file.getFileName() + " has " + String(channels) +
                                             " unlabeled channels. Measure using this order?\n\n" + order,
                                         "Use this order", "Cancel", this,
                                         ModalCallbackFunction::create(
                                             [safe = SafePointer<Studio>(this), revision = projectOpenRevision,
                                              file, choice, originalTake = std::move(originalTake)](int result)
                                             {
                                                 if (safe && safe->projectOpenRevision == revision && result)
                                                     safe->analyseFile(file, choice, originalTake);
                                             }));
            return;
        }
    }
    std::shared_ptr<std::optional<lyria::ComparedTake>> takeSource;
    RenderAnalysisJob::Preflight authenticate;
    if (originalTake)
    {
        takeSource = std::make_shared<std::optional<lyria::ComparedTake>>();
        Session storage;
        storage.folder = session.folder;
        authenticate = [takeSource, storage = std::move(storage), take = std::move(*originalTake)] {
            lyria::ComparedTake original;
            if (lyria::captureComparedTake(storage, take, original).wasOk())
                takeSource->emplace(std::move(original));
        };
    }
    notify("Measuring " + file.getFileName());
    if (!analysisJob.start(
        file,
        [safe = SafePointer<Studio>(this), revision = projectOpenRevision, takeSource](Result result, RenderReport report)
        {
            if (!safe || safe->projectOpenRevision != revision)
                return;
            if (result.failed())
            {
                safe->showProblem(result.getErrorMessage());
                return;
            }
            safe->notify("Measured " + report.file.getFileName());
            RenderReportWindow::ReviewExcerpt review;
            if (takeSource && *takeSource)
            {
                auto original = std::move(**takeSource);
                const auto& source = original.source;
                if (original.audio == report.file && original.filesMatch() && source.frames == report.frames &&
                    source.sampleRate == report.sampleRate && source.channels == report.channels &&
                    source.bytes == report.fileBytes && source.modified.toMilliseconds() == report.modifiedMillis)
                {
                    review = [safe, revision, original = std::move(original)](Range<int64> frames,
                        std::function<bool()> current, std::function<void(String)> complete) {
                        if (!safe || safe->projectOpenRevision != revision)
                            return Result::fail("This report belongs to an earlier project.");
                        const auto rate = original.source.sampleRate;
                        return safe->reviewComparedTake(original, {double(frames.getStart()) / rate,
                                                                   double(frames.getEnd()) / rate},
                            std::move(current), std::move(complete), {}, GenerateWindow::ExcerptOrigin::qualityReport);
                    };
                }
            }
            safe->analysisWindow =
                std::make_unique<RenderReportWindow>(std::move(report), *safe.getComponent(),safe->engine.devices(),
                [safe]{return safe && safe->beginClipPreview();},[safe]{if(safe)safe->openControlRoom();},
                [safe, revision](const File &a, const File &b) {
                    if (safe && safe->projectOpenRevision == revision) safe->openReference(a, b);
                }, std::move(review));
        },
        hint, std::move(authenticate)))
        notify("Could not start audio measurement");
}
void Studio::exportMenu()
{
    if (recording || exporting)
        return;
    PopupMenu m;
    const bool midi = selected() && selected()->type == "midi";
    for (bool loopOnly : {false, true})
    {
        const auto r = timeline::bounds(session, loopOnly);
        const auto first = loopOnly ? 5 : 1;
        const String rangeName = loopOnly ? "Loop" : "Song";
        m.addSectionHeader(rangeName + "   " + timeline::musical(r.getStart()) + " - " +
                           timeline::musical(r.getEnd()) + "   /   " +
                           timeline::duration(r.getStart(),r.getEnd(),conductorMap));
        m.addItem(first, rangeName + " stereo mixdown (.wav)");
        m.addItem(loopOnly ? 68 : 67, rangeName + " loudness-targeted master...");
        m.addItem(loopOnly ? 70 : 69, rangeName + String::fromUTF8(u8" master variants…"));
        m.addItem(loopOnly ? 72 : 71, "Compare " + rangeName.toLowerCase() + String::fromUTF8(u8" mastering…"), !session.tracks.empty());
        m.addItem(loopOnly ? 63 : 62, rangeName + " pre-master mix (.wav)");
        if (loopOnly) m.addItem(73, "Print loop mix to new track",
                                !session.tracks.empty() && !startupAudioPreparing && !audibleConductor &&
                                !clipPrintCancel && !writeDirty);
        PopupMenu sets;
        sets.addItem(loopOnly ? 61 : 60, "Master input stems", !session.tracks.empty());
        sets.addItem(first + 1, "All channel prints", !session.tracks.empty());
        m.addSubMenu(rangeName + " stems (.wav)", sets, !session.tracks.empty());
        m.addItem(first + 2, rangeName + " MIDI track (.mid)", midi);
        const bool hasInstruments=std::any_of(session.tracks.begin(),session.tracks.end(),
                                               [](const Track& t){return t.type=="midi";});
        m.addItem(loopOnly?66:65,rangeName+" multitrack MIDI score (.mid)",hasInstruments);
    }
    PopupMenu spec, rates, depth;
    const int hz[] = {44100, 48000, 88200, 96000};
    const int bits[] = {16, 24, 32};
    for (int i = 0; i < 4; ++i)
        rates.addItem(20 + i, String(hz[i] / 1000., 1) + " kHz", true, session.renderRate == hz[i]);
    for (int i = 0; i < 3; ++i)
        depth.addItem(30 + i, String(bits[i]) + (i == 2 ? "-bit float" : "-bit PCM"), true,
                      session.renderBits == bits[i]);
    m.addSeparator();
    spec.addSubMenu("Sample rate", rates);
    spec.addSubMenu("Bit depth", depth);
    m.addSubMenu("WAV format   " + String(session.renderRate / 1000., 1) + " kHz / " +
                     String(session.renderBits) + (session.renderBits == 32 ? "-bit float" : "-bit"),
                 spec);
    PopupMenu tails;
    static constexpr double times[]{0., .5, 1., 2., 4., 8., 16., 32.};
    for (int i = 0; i < int(std::size(times)); ++i)
        tails.addItem(50 + i, i == 0 ? "End at range marker" : String(times[i]) + " s", true,
                      session.exportTailSeconds == times[i]);
    m.addSubMenu("Effect tail   " + (session.exportTailSeconds == 0 ? String("Off")
                                                                    : String(session.exportTailSeconds) + " s"),
                 tails);
    m.addItem(64, String::fromUTF8(u8"Named sections from one stereo master…"), !session.sections.empty());
    m.addItem(40, "Measure after stereo mixdown", true, session.measureMixdown);
    m.addItem(41, "Analyze an audio file...", !analysisJob.busy());
    m.addItem(9, "Show project folder");
    m.showMenuAsync(PopupMenu::Options().withTargetComponent(&exportButton),
                    [safe = SafePointer<Studio>(this)](int r) {
                        if (!safe)
                            return;
                        if (r == 67 || r == 68) {safe->exportDelivery(r == 68);return;}
                        if (r == 69 || r == 70) {safe->exportMasterVariants(r == 70);return;}
                        if (r == 71 || r == 72) {safe->compareMastering(r == 72);return;}
                        if (r == 73) {safe->printLoopMixToTrack();return;}
                        if (r == 64) {safe->exportSections();return;}
                        if (r == 65 || r == 66) {safe->exportArrangementMidi(r==66);return;}
                        if (r >= 20 && r <= 23)
                        {
                            constexpr int hz[] = {44100, 48000, 88200, 96000};
                            safe->session.renderRate = hz[r - 20];
                            safe->checkpoint();
                            return;
                        }
                        if (r >= 30 && r <= 32)
                        {
                            constexpr int bits[] = {16, 24, 32};
                            safe->session.renderBits = bits[r - 30];
                            safe->checkpoint();
                            return;
                        }
                        if (isPositiveAndBelow(r - 50, int(std::size(times))))
                        {
                            safe->session.exportTailSeconds = times[r - 50];
                            safe->checkpoint();
                            return;
                        }
                        if (r == 40)
                        {
                            safe->session.measureMixdown = !safe->session.measureMixdown;
                            safe->checkpoint();
                            return;
                        }
                        if (r == 41)
                        {
                            safe->analyseFile();
                            return;
                        }
                        if (r == 9)
                        {
                            safe->session.folder.revealToUser();
                            return;
                        }
                        if (r == 1 || r == 5)
                            safe->exportSession(false, r == 5);
                        if (r == 62 || r == 63)
                            safe->exportSession(false, r == 63, false, true);
                        if (r == 60 || r == 61)
                            safe->exportSession(true, r == 61, true);
                        if (r == 2 || r == 6)
                            safe->exportSession(true, r == 6);
                        if (r == 3 || r == 7)
                            safe->exportNotes(r == 7);
                    });
}
void Studio::exportNotes(bool useLoopRange)
{
    if (!selected())
        return;
    auto dir = session.folder.getChildFile("Stems");
    dir.createDirectory();
    auto f = dir.getNonexistentChildFile(safeName(selected()->name) + (useLoopRange ? " loop" : ""), ".mid");
    auto r = exportMidi(session, active, f, timeline::bounds(session, useLoopRange));
    if (r.failed())
        showProblem(r.getErrorMessage());
    else
    {
        notify("Exported Stems/" + f.getFileName());
        f.revealToUser();
    }
}
void Studio::exportSession(bool stems, bool useLoopRange, bool masterFeeds, bool premaster)
{
    if (exporting || recording)
        return;
    engine.capturePluginState(session);
    exportSnapshot = session;
    stemExport = stems;
    exportBeforeMaster = masterFeeds || premaster;
    exportLoopRange = useLoopRange;
    exportIndex = stems ? 0 : -1;
    auto name = safeName(session.name) + (useLoopRange ? " loop" : "") + (premaster ? " pre-master" : "");
    exportDir = stems ? session.folder.getChildFile("Stems").getNonexistentChildFile(
                            name + (masterFeeds ? " master input stems" : " stems"), "")
                      : session.folder.getChildFile("Mixdowns").getNonexistentChildFile(name, ".wav");
    if (stems)
    {
        exportBatch = std::make_shared<StemBatch>();
        auto result = exportBatch->begin(exportSnapshot, exportDir, masterFeeds, useLoopRange);
        if (result.failed())
        {
            exportBatch.reset();
            showProblem(result.getErrorMessage());
            return;
        }
    }
    exporting = true;
    exportButton.setEnabled(false);
    exportNext();
}
void Studio::exportNext()
{
    auto batch = exportBatch;
    const auto pendingMix = batch ? nullptr : std::make_shared<StagingFile>(exportDir);
    notify(batch && exportBeforeMaster ? "Printing all master inputs together..."
           : batch ? "Rendering stem " + String(exportIndex + 1) + " of " + String(batch->size()) + "..."
                   : "Rendering stereo mixdown...");
    auto finished = [safe = SafePointer<Studio>(this), batch, pendingMix](String err) {
        if (!safe)
            return;
        auto &s = *safe.getComponent();
        if (err.isEmpty() && batch && !s.exportBeforeMaster && ++s.exportIndex < batch->size())
        {
            s.exportNext();
            return;
        }
        if (err.isEmpty() && pendingMix && !publishNewFile(pendingMix->getFile(), s.exportDir))
            err = "The mixdown destination is no longer available as a new file.";
        s.exportBatch.reset();
        s.exporting = false;
        s.exportButton.setEnabled(true);
        const bool measure = s.exportSnapshot.measureMixdown && !s.stemExport;
        const auto projectFolder = s.exportSnapshot.folder;
        s.exportSnapshot = Session();
        if (err.isNotEmpty())
        {
            s.showProblem("Export stopped. " + err);
            return;
        }
        s.notify("Exported " + s.exportDir.getRelativePathFrom(projectFolder));
        if (measure)
            s.analyseFile(s.exportDir);
        else
            s.exportDir.revealToUser();
    };
    if (batch)
        engine.exportStemAsync(exportSnapshot, batch, exportIndex, exportLoopRange, std::move(finished));
    else
        engine.exportAsync(exportSnapshot, pendingMix->getFile(), -1, std::move(finished), exportLoopRange,exportBeforeMaster);
}
bool Studio::keyPressed(const KeyPress &k)
{
    auto c = CharacterFunctions::toLowerCase((juce_wchar)k.getKeyCode());
    auto mods = k.getModifiers();
    if (mods.isCommandDown())
    {
        if (c == 'f' && mods.withoutMouseButtons().getRawFlags() == ModifierKeys::commandModifier)
        {
            findTrack();
            return true;
        }
        if (c == 'k' && mods.isShiftDown()) { channelRackMenu(); return true; }
        if (c == 'l')
        {
            loopSelection();
            return true;
        }
        if (c == '+' || c == '=')
        {
            arrangement.setPixelsPerBeat(arrangement.pixelsPerBeat() * 1.5f);
            return true;
        }
        if (c == '-')
        {
            arrangement.setPixelsPerBeat(arrangement.pixelsPerBeat() / 1.5f);
            return true;
        }
        if (c == 's')
        {
            if (mods.isShiftDown())
                saveProjectAs();
            else
                save();
            return true;
        }
        if (c == 'o')
        {
            openProject();
            return true;
        }
        if (c == 'n')
        {
            confirmChanges(
                [safe = SafePointer<Studio>(this)]
                {
                    if (safe)
                        safe->createProject();
                });
            return true;
        }
        if (c == 'z')
        {
            undo(mods.isShiftDown());
            return true;
        }
        if (c == 'y')
        {
            undo(true);
            return true;
        }
        if (c == 'i')
        {
            browse(mods.isShiftDown());
            return true;
        }
        if (c == 'e')
        {
            if (!recording && !exporting)
                exportSession(mods.isShiftDown());
            return true;
        }
        return false;
    }
    if (k == KeyPress::escapeKey && sendWindow && sendWindow->isVisible() && sendWindow->editor->cancelControlDrag())
        return true;
    if (k == KeyPress::escapeKey && (arrangement.cancelRangeDrag() || mixer.cancelControlDrag()))
        return true;
    if (k == KeyPress::escapeKey && mixerMode == MixerMode::expanded)
    {
        setMixerMode(MixerMode::docked);
        return true;
    }
    if (k == KeyPress::F3Key)
    {
        setMixerMode(mixerMode == MixerMode::expanded ? MixerMode::docked : MixerMode::expanded);
        return true;
    }
    if (k == KeyPress::spaceKey)
    {
        transport();
        return true;
    }
    if (k == KeyPress::homeKey)
    {
        rewind.onClick();
        return true;
    }
    if (c == 'c')
    {
        click.triggerClick();
        return true;
    }
    if (c == 'r')
    {
        record();
        return true;
    }
    if (c == 'l')
    {
        loop.triggerClick();
        return true;
    }
    return false;
}
} // namespace studio
