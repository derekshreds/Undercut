#include "GenerateWindow.h"
#include "../AI/ScoreGuide.h"
#include "../AI/StableAudio.h"
#include "../Model/Timeline.h"
#include "../Model/PartFitAuditionArchive.h"
#include "../Engine/StereoMonitor.h"
#include "../Engine/MidiTakeCompare.h"
#include "ArrangementGuideEditor.h"
#include "DraftCuePlacementWindow.h"
#include "InstrumentPartWindow.h"
#include "LyriaImageEditor.h"
#include "ReportPlayback.h"
#include "ScoreGuideEditor.h"
#include "TakeExcerptEditor.h"
#include "Theme.h"
#include <array>
#include <set>

namespace studio
{
using namespace juce;
namespace
{
constexpr int sectionAlternateMenuBase = 1000000;
String duration(double seconds)
{
    auto s = roundToInt(seconds);
    return String(s / 60) + ":" + String(s % 60).paddedLeft('0', 2);
}
class ExcerptWindow final : public DocumentWindow
{
  public:
    ExcerptWindow(Component& owner, std::unique_ptr<TakeExcerptEditor> contents, const String& caption)
        : DocumentWindow(caption, ui::bg, closeButton)
    {
        setUsingNativeTitleBar(true);
        setContentOwned(contents.release(), true);
        setResizable(true, false);
        setResizeLimits(630, 340, 1600, 850);
        centreAroundComponent(&owner, 790, 392);
        setVisible(true);
    }
    TakeExcerptEditor& editor() { return *static_cast<TakeExcerptEditor*>(getContentComponent()); }
    void closeButtonPressed() override
    {
        editor().cancelAttackScan();
        editor().cancelPartScan();
        editor().cancelPartComparison();
        editor().stopPreview();
        setVisible(false);
    }
};
class RequestPreviewWindow final : public DocumentWindow
{
  public:
    RequestPreviewWindow(Component& owner, const lyria::RequestPreview& request)
        : DocumentWindow("Draft generation request", ui::bg, closeButton)
    {
        auto* body = new TextEditor();
        body->setTitle("Exact request prompt");
        body->setMultiLine(true, false);
        body->setReadOnly(true);
        body->setFont(brand::font(14));
        body->setText("Model: " + request.modelName + "\nAPI revision: " + request.revision +
                      "\nRequested audio: " + request.requestedFormat + "\nAttached images: " + String(request.images) +
                      "\nPayload SHA-256: " + request.payloadSHA256 + "\n\nPrompt\n\n" + request.prompt, false);
        body->setCaretPosition(0);
        body->setSize(690, 480);
        setUsingNativeTitleBar(true);
        setContentOwned(body, true);
        setResizable(true, false);
        setResizeLimits(530, 330, 1100, 900);
        centreAroundComponent(&owner, getWidth(), getHeight());
        setVisible(true);
    }
    void closeButtonPressed() override { setVisible(false); }
};
} // namespace
namespace
{
struct TakeDrag final : ReferenceCountedObject
{
    explicit TakeDrag(const lyria::Take& source) : take(source) {}
    const lyria::Take take;
};
}

class GeneratePanel final : public Component, public DragAndDropContainer, public FileDragAndDropTarget,
                            private ListBoxModel, private Timer
{
  public:
    GeneratePanel(const Session &session, AudioDeviceManager &dev, GenerateWindow::Place place,
                  GenerateWindow::SelectedClip selection, GenerateWindow::Compare compare,
                  std::function<bool()> begin, GenerateWindow::ScoreReader reader, GenerateWindow::PlaceExcerpt excerpt,
                  GenerateWindow::PlaceClipExcerpt clipExcerpt, GenerateWindow::PlaceFittedClipExcerpt fittedExcerpt,
                  GenerateWindow::RhythmSelection rhythmSelection, GenerateWindow::PlaceSectionCues placeSectionCues,
                  GenerateWindow::CompareSectionCues compareSectionCues, GenerateWindow::PlayheadReader readPlayhead,
                  GenerateWindow::TakeGrooveCapture captureGroove, GenerateWindow::PlaceDraftCues placeDraftCues,
                  GenerateWindow::AuditionSectionCue auditionSectionCue, GenerateWindow::CompareCueDrafts compareCueDrafts,
                  GenerateWindow::CompareSavedTakes compareSavedTakes, GenerateWindow::OpenTakeComparison reopenTakeComparison,
                  GenerateWindow::CompareAlternateParent compareAlternateParent, GenerateWindow::PlaceReviewedPart placeReviewedPart,
                  GenerateWindow::CompareReviewedPart compareReviewedPart, GenerateWindow::BuildPadKit buildPadKit,
                  GenerateWindow::TakeTriggerReview reviewTakeTriggers)
        : song(session), folder(session.folder), projectName(session.name), bpm(session.bpm), devices(dev), originPlayer(dev),
          onPlace(std::move(place)), selectedClip(std::move(selection)), compareTakes(std::move(compare)),
          beginPreview(std::move(begin)), readScore(std::move(reader)), onPlaceExcerpt(std::move(excerpt)),
          onPlaceClipExcerpt(std::move(clipExcerpt)), onPlaceFittedClipExcerpt(std::move(fittedExcerpt)),
          selectedRhythmClips(std::move(rhythmSelection)), onPlaceSectionCues(std::move(placeSectionCues)),
          onCompareSectionCues(std::move(compareSectionCues)), playhead(std::move(readPlayhead)),
          onCaptureTakeGroove(std::move(captureGroove)), onPlaceDraftCues(std::move(placeDraftCues)),
          onAuditionSectionCue(std::move(auditionSectionCue)), onCompareCueDrafts(std::move(compareCueDrafts)),
          onCompareSavedTakes(std::move(compareSavedTakes)), onOpenTakeComparison(std::move(reopenTakeComparison)),
          onCompareAlternateParent(std::move(compareAlternateParent)), onPlaceReviewedPart(std::move(placeReviewedPart)),
          onCompareReviewedPart(std::move(compareReviewedPart)), onBuildPadKit(std::move(buildPadKit)),
          onReviewTakeTriggers(std::move(reviewTakeTriggers))
    {
        for (Component *c : std::initializer_list<Component *>{
                 &apiKey, &loadKey, &remember, &generationMode, &sampleKind, &title, &direction, &lyrics, &key, &length, &outputFormat,
                 &voice, &generate, &cancel, &takesList, &filter, &sectionFilter, &search, &shortlist, &reject, &actions, &recover,
                 &fromClip, &guideButton, &rhythmButton, &draftButton, &imagesButton, &instrumentPart,
                 &reuse, &audition, &add, &fitPart, &attach, &importAudio, &status})
            addAndMakeVisible(c);
        auto field = [&](TextEditor &editor, const String &name, const String &hint, int max, bool multiline)
        {
            editor.setTitle(name);
            editor.setMultiLine(multiline, true);
            editor.setReturnKeyStartsNewLine(multiline);
            editor.setFont(brand::font(15));
            editor.setColour(TextEditor::backgroundColourId, Colour(0xff101218));
            editor.setColour(TextEditor::outlineColourId, ui::line);
            editor.setColour(TextEditor::focusedOutlineColourId, ui::accent);
            editor.setTextToShowWhenEmpty(hint, ui::quiet);
            editor.setInputRestrictions(max);
        };
        field(apiKey, "Google AI Studio API key", "Paste your Google AI Studio key", 512, false);
        apiKey.setPasswordCharacter(0x2022);
        field(title, "Take name", "Take name", 80, false);
        title.setText("Untitled take", false);
        draftButton.setTitle("Save or load a project generation draft");
        draftButton.setTooltip("Save or move drafts, or place their timed cues in the arrangement.");
        draftButton.onClick = [this] { draftMenu(); };
        addAndMakeVisible(audioReferenceButton);
        addAndMakeVisible(audioReferenceSummary);
        audioReferenceButton.setTitle("Audio reference");
        audioReferenceButton.onClick = [this] { audioReferenceMenu(); };
        audioReferenceSummary.setTitle("Attached audio reference");
        audioReferenceSummary.setFont(brand::font(13));
        audioReferenceSummary.setColour(Label::textColourId, ui::dim);
        field(direction, "Music brief", "Describe the instruments, style, dynamics and song sections.", lyria::maxBriefCharacters,
              true);
        field(lyrics, "Lyrics", "Optional lyrics with verse and chorus markers.", 12000, true);
        field(key, "Musical key", "e.g. D minor", 40, false);
        apiKey.setEnabled(false);
        loadKey.setEnabled(false);
        remember.setEnabled(false);
        loadKey.setTooltip("Read the selected provider's saved key from the operating system credential store.");
        loadKey.onClick = [this]
        {
            if (!liveGeneration || credentialBusy) return;
            const auto current = provider;
            useCredentialStore("Loading the saved key...",
                [current] { return lyria::recalledKey(current); },
                [current](GeneratePanel& panel, String saved) {
                    if (panel.provider != current) return;
                    if (saved.isEmpty())
                    {
                        panel.message("Could not load a saved key. Paste your " + panel.credentialName() + " key here.");
                        return;
                    }
                    panel.rememberedKey = saved;
                    panel.apiKey.setText(saved, false);
                    panel.remember.setToggleState(true, dontSendNotification);
                    panel.message("Saved key loaded.");
                });
        };
        remember.setButtonText("Remember key");
        remember.setTooltip("Use the operating system credential store on this computer.");
        remember.onClick = [this]
        {
            if (liveGeneration && !credentialBusy && !remember.getToggleState())
            {
                const auto current = provider;
                useCredentialStore("Removing the saved key...",
                    [current] { return lyria::forgetKey(current); },
                    [current](GeneratePanel& panel, Result result) {
                        if (panel.provider != current) return;
                        if (result.failed())
                        {
                            panel.remember.setToggleState(true, dontSendNotification);
                            panel.message(result.getErrorMessage());
                        }
                        else panel.rememberedKey.clear();
                    });
            }
        };
        for (int sec : {30, 60, 90, 120, 180})
            length.addItem(String(sec) + " seconds", sec);
        length.setEditableText(true);
        length.setSelectedId(90, dontSendNotification);
        length.setTitle("Requested duration");
        generationMode.setTitle("Generation workflow");
        generationMode.addItem("Full song / Lyria 3.5", 1);
        generationMode.addItem("Instrument or sample / Stable Audio 3.0", 2);
        generationMode.setSelectedId(1, dontSendNotification);
        generationMode.onChange = [this] {
            changeProvider(generationMode.getSelectedId() == 2 ? lyria::GenerationProvider::stableAudio
                                                               : lyria::GenerationProvider::lyria);
        };
        sampleKind.setTitle("Audio to generate");
        sampleKind.addItem("Instrument part or loop", 1);
        sampleKind.addItem("One-shot sample", 2);
        sampleKind.setSelectedId(1, dontSendNotification);
        sampleKind.onChange = [this] {
            closeGuide();
            partWindow.reset();
            if (oneShot()) length.setText("2 seconds", dontSendNotification);
            else if (draftPart) length.setText(String(draftPart->timing.seconds, 2) + " seconds", dontSendNotification);
            else if (draftAudioReference) length.setText(String(roundToInt(draftAudioReference->seconds)) + " seconds", dontSendNotification);
            else length.setText("Choose target", dontSendNotification);
            updateProviderControls();
        };
        voice.addItem("Instrumental", 1);
        voice.addItem("With vocals", 2);
        voice.setSelectedId(1, dontSendNotification);
        voice.setTitle("Vocal arrangement");
        voice.onChange = [this] { lyrics.setEnabled(!usingStableAudio() && voice.getSelectedId() == 2); };
        lyrics.setEnabled(false);
        outputFormat.addItem("WAV", 1);
        outputFormat.addItem("MP3", 2);
        outputFormat.setSelectedId(1, dontSendNotification);
        outputFormat.setTitle("Generated audio format");
        outputFormat.setTooltip("Request lossless WAV for production, or MP3 for a smaller download.");
        takesList.setModel(this);
        takesList.setRowHeight(48);
        takesList.setColour(ListBox::backgroundColourId, Colour(0xff161820));
        takesList.setTitle("Takes in this project");
        takesList.setTooltip("Drag out a saved take to place it. Drop a WAV, MP3, or .undercuttake here to collect it.");
        takesList.setOutlineThickness(1);
        takesList.setColour(ListBox::outlineColourId, ui::line);
        filter.addItem("All takes", 1);
        filter.addItem("Available", 2);
        filter.addItem("Rejected", 3);
        filter.addItem("Shortlist", 4);
        filter.setSelectedId(1, dontSendNotification);
        filter.setTitle("Filter take library");
        filter.onChange = [this] { updateLibrary(); };
        field(search, "Search generated takes", "Search takes", 200, false);
        search.setTooltip("Search take titles, brief text, guides and section names. Press Esc to clear.");
        search.onTextChange = [this] { updateLibrary(); };
        search.onEscapeKey = [this] {
            search.setText({}, false);
            updateLibrary();
        };
        shortlist.setTitle("Toggle take shortlist");
        shortlist.setTooltip("Keep this take on the project's shortlist for comparison. Click again to remove it.");
        shortlist.onClick = [this] { toggleShortlist(); };
        sectionFilter.setTitle("Filter takes by song section");
        sectionFilter.setTooltip("Choose a named section, follow the playhead, or show unassigned takes.");
        sectionFilter.onChange = [this] { updateLibrary(); };
        reloadLibrary();
        if (takes.empty()) updateLibrary();
        else
        {
            const auto newestAvailable = std::find_if(takes.begin(), takes.end(), [](const auto& take) { return !take.rejected; });
            revealTake((newestAvailable == takes.end() ? takes.front() : *newestAvailable).directory);
        }
        reject.onClick = [this] { markTake(); };
        actions.onClick = [this] { takeMenu(); };
        recover.setTooltip("Retrieve a result from a previous accepted Stable Audio request.");
        recover.onClick = [this] { browseRecovery(); };
        importAudio.setTitle("Import audio into the take library");
        importAudio.setTooltip("Collect a local mono or stereo WAV or MP3 for audition, fitting or comping.");
        importAudio.onClick = [this] { chooseAudioTake(); };
        fromClip.onClick = [this]
        {
            PopupMenu m;
            m.addItem(1, "Match selected audio clip", !draftPart && selectedClip && selectedClip(false).seconds > 0);
            m.addItem(2, "Match loop range", !draftPart);
            StringArray sectionIds;PopupMenu sectionItems;
            const ConductorMap clock(song);
            for(const auto& mark:song.sections)
            {
                sectionIds.add(mark.id);
                sectionItems.addItem(100+sectionIds.size()-1,mark.name+"    "+timeline::musicalPosition(mark.beat,clock),
                                     !draftPart,pinnedSection && pinnedSection->id==mark.id);
            }
            if(!sectionIds.isEmpty())m.addSubMenu("Match song section",sectionItems);
            const bool hasArrangement = !draftCues.empty();
            m.addItem(10, draftPart ? (hasArrangement ? "Edit part arrangement..." : "Draft part arrangement...")
                                   : (hasArrangement ? "Edit timed arrangement..." : "Draft timed arrangement from song sections..."),
                      draftPart.has_value() || hasArrangement || !song.sections.empty());
            if (draftAlternate) m.addItem(11, "Clear parent take link");
            if (draftPart) m.addItem(16, "Clear instrument part target");
            if(pinnedSection){
                m.addItem(8,"Review MIDI score for '"+pinnedSection->name+"'...");
                m.addItem(9,"Remove song-section target", !draftPart);
            }
            if(pinnedBpm>0 && !hasArrangement && !draftPart)m.addItem(7,"Use current transport tempo");
            const auto clipGuide=readScore?readScore(false):String{};
            const auto loopGuide=readScore?readScore(true):String{};
            m.addSeparator();m.addSectionHeader("MIDI score guide");
            m.addItem(3,"Use selected MIDI score...",clipGuide.isNotEmpty());
            m.addItem(4,"Use loop score...",loopGuide.isNotEmpty());
            m.addItem(5,draftGuide.isEmpty()?"Write a score guide...":"Edit attached guide...");
            if(draftGuide.isNotEmpty())m.addItem(6,"Clear attached guide");
            const auto selectedHarmony = selectedClip ? selectedClip(false) : GenerateWindow::Selection{};
            if (draftPart)
            {
                m.addItem(17, "Review MIDI clip for this part...", selectedHarmony.midi);
                m.addItem(18, "Review MIDI track across this part...", selectedHarmony.midi);
                if (draftPartScore)
                {
                    m.addItem(19, "Refresh linked part score...");
                    m.addItem(20, "Use score as text");
                }
            }
            const auto harmonySection = pinnedSection ? pinnedSection->id : String{};
            m.addSeparator();
            m.addSectionHeader("Harmony guide");
            m.addItem(12, "Review harmony from selected MIDI...", selectedHarmony.midi);
            m.addItem(13, "Review harmony across song sections...", !song.sections.empty());
            if (harmonySection.isNotEmpty()) m.addItem(14, "Review harmony for " + pinnedSection->name + "...");
            m.addItem(15, draftHarmony.text.isEmpty() ? "Write a harmony guide..." : "Edit attached harmony...");
            const auto clipTempo=selectedClip?selectedClip(false).bpm:0.,loopTempo=selectedClip?selectedClip(true).bpm:0.;
            m.showMenuAsync(PopupMenu::Options().withTargetComponent(&fromClip),
                [safe=SafePointer<GeneratePanel>(this),clipGuide,loopGuide,clipTempo,loopTempo,sectionIds,
                 selectedHarmony,harmonySection](int id)
                {
                    if(!safe)return;
                    if(isPositiveAndBelow(id-100,sectionIds.size())){safe->matchSection(sectionIds[id-100]);return;}
                    if(id==8){safe->reviewSection();return;}
                    if(id==9){safe->pinnedSection.reset();safe->guideWindow.reset();safe->syncGuideButton();safe->repaint();safe->message("Removed the saved song-section target from this draft.");return;}
                    if(id==10){safe->editArrangement();return;}
                    if (id == 16)
                    {
                        const bool scopedGuide = std::any_of(safe->draftCues.begin(), safe->draftCues.end(),
                                                            [](const auto& cue) { return cue.startBpm > 0.; });
                        safe->draftPart.reset();
                        safe->draftPartScore.reset();
                        if (scopedGuide) safe->draftCues.clear();
                        safe->syncGuideButton();
                        safe->repaint();
                        safe->message("Instrument part target cleared. The brief remains editable.");
                        return;
                    }
                    if (id == 11)
                    {
                        safe->draftAlternate.reset();
                        safe->message("Parent link removed from this draft.");
                        return;
                    }
                    if(id==1 || id==2)safe->matchClip(id==2);
                    if(id==7){safe->pinnedBpm=0;safe->repaint();}
                    if(id==3 && clipGuide.isNotEmpty())safe->editScore(clipGuide,"Selected MIDI clip",clipTempo);
                    if(id==4 && loopGuide.isNotEmpty())safe->editScore(loopGuide,"Loop selection",loopTempo);
                    if(id==5)safe->editScore(safe->draftGuide,"Generation brief", 0., safe->draftPartScore);
                    if(id==6){safe->guideWindow.reset();safe->attachScore({});}
                    if(id==12 && selectedHarmony.midi) safe->draftHarmonyFromMidi(selectedHarmony.trackId, selectedHarmony.clipId, {});
                    if(id==13) safe->draftHarmonyFromMidi({}, {}, {});
                    if(id==14) safe->draftHarmonyFromMidi({}, {}, harmonySection);
                    if(id==15) safe->editHarmony(safe->draftHarmony);
                    if (id == 17 || id == 18)
                    {
                        const auto current = safe->selectedClip ? safe->selectedClip(false) : GenerateWindow::Selection{};
                        if (!current.midi || current.trackId != selectedHarmony.trackId ||
                            (id == 17 && current.clipId != selectedHarmony.clipId))
                        {
                            safe->message("The selected MIDI changed. Choose its part score again.");
                            return;
                        }
                        safe->reviewPartScore(current.trackId, id == 17 ? current.clipId : String{});
                    }
                    else if (id == 19 && safe->draftPartScore)
                        safe->reviewPartScore(safe->draftPartScore->trackId, safe->draftPartScore->clipId);
                    else if (id == 20)
                    {
                        safe->draftPartScore.reset();
                        safe->message("The approved score text is kept as a standalone guide.");
                    }
                });
        };
        fromClip.setTooltip("Match a section, draft an arrangement, or review MIDI score and harmony guides.");
        instrumentPart.setTooltip("Prepare a focused part for a clip, loop or named section using its project tempo.");
        instrumentPart.onClick = [this] { showInstrumentPart(); };
        guideButton.setTitle("Edit attached score guide");
        guideButton.setTooltip("Review, edit or remove the score guide attached to this brief.");
        guideButton.onClick = [this] {
            if (draftGuide.isEmpty() && pinnedSection) reviewSection();
            else editScore(draftGuide, "Attached to this brief", 0., draftPartScore);
        };
        guideButton.active=true;guideButton.setVisible(false);
        rhythmButton.setTitle("Rhythm guide for generation brief");
        rhythmButton.setTooltip("Measure the feel of selected audio or the loop, then review the guide.");
        rhythmButton.onClick = [this] { rhythmMenu(); };
        imagesButton.setTitle("Review images for Lyria");
        imagesButton.setTooltip("Attach project-local image references to inspire the generated music.");
        imagesButton.onClick = [this] { editImages(); };
        reject.setTooltip("Change the take's library label. Its source stays in the project.");
        status.setColour(Label::textColourId, ui::dim);
        status.setFont(brand::font(13));
        status.setJustificationType(Justification::centredLeft);
        generate.primary = true;
        generate.onClick = [this] { submit(); };
        cancel.onClick = [this]
        {
            job.cancelRequest();
            stableJob.cancelRequest();
            cancel.setEnabled(false);
            message("Stopping the request on this computer...");
        };
        reuse.onClick = [this]
        {
            if (auto *t = selectedTake())
                setBrief(t->brief);
        };
        add.primary = true;
        add.setTooltip("Add the original audio on a new track at the playhead.");
        add.onClick = [this] {
            if (takesList.getNumSelectedRows() > 1) layerTakes();
            else placeTake(GenerateWindow::Destination::playhead);
        };
        fitPart.setTooltip("Review the original audio and fit it to the instrument part's project range.");
        fitPart.onClick = [this] {
            const auto* take = selectedTake();
            if (!take) return;
            if (take->brief.provider == lyria::GenerationProvider::localAudio)
            {
                if (onPlaceReviewedPart) openPartReview(*take);
                else placeTake(GenerateWindow::Destination::fitSection);
                return;
            }
            if (onPlaceReviewedPart) openPartReview(*take);
            else if (take->brief.instrumentPart) placeTake(GenerateWindow::Destination::fitInstrumentPart);
        };
        attach.setTitle("Add as take on selected clip");
        attach.setTooltip("Add this saved performance to the selected audio clip and open Take lanes.");
        attach.onClick = [this] { placeTake(GenerateWindow::Destination::takeLane); };
        addChildComponent(variationReturn);
        variationReturn.setTitle("Review variation on original audio");
        variationReturn.setTooltip("Review this returned variation at the arrangement range used for its reference.");
        variationReturn.onClick = [this] {
            if (const auto* take = selectedTake()) openVariationReturn(*take);
        };
        sampler.setTooltip("Trim and tune this sound for a playable Meridian instrument.");
        sampler.onClick = [this] { placeTake(GenerateWindow::Destination::chromaticSampler); };
        addChildComponent(sampler);
        audition.onClick = [this]
        {
            if (transport.isPlaying() || previewingOrigin)
                stopAuditions();
            else
                previewTake();
        };
        formats.registerBasicFormats();
        player.setGain(.7f);
        updateProviderControls();
        message("Choose a full song or an instrument or sample. Your provider may charge when you press Generate.");
        setSize(850, 625);
        startTimerHz(5);
    }
    ~GeneratePanel() override
    {
        if (takeTransfer) takeTransfer->store(false);
        stopTimer();
        cancelRhythmScan();
        job.cancelRequest();
        stableJob.cancelRequest();
        stopAuditions();
        takesList.setModel(nullptr);
    }
    bool isInterestedInFileDrag(const StringArray& paths) override
    {
        return !paths.isEmpty() && std::all_of(paths.begin(), paths.end(), [](const auto& path) {
            return File(path).hasFileExtension("undercuttake;wav;mp3");
        });
    }
    void filesDropped(const StringArray& paths, int, int) override
    {
        if (!isInterestedInFileDrag(paths)) return;
        Array<File> files;
        for (const auto& path : paths) files.addIfNotAlreadyThere(File(path));
        transferTakes(std::move(files));
    }
    void closeGuide()
    {
        cancelRhythmScan();
        ++harmonyRevision;
        harmonyScanning = false;
        ++partScoreRevision;
        partScoreScanning = false;
        guideWindow.reset();
        arrangementWindow.reset();
        cuePlacementWindow.reset();
        imageWindow.reset();
        requestPreview.reset();
    }
    void refreshDraftCueBindings()
    {
        if (draftPart) return;
        const auto change = cueBindings.refresh(song, draftCues);
        if (change == lyria::DraftCueBindings::Change::linked)
            message("Draft cues are linked to the available song markers.");
        else if (change == lyria::DraftCueBindings::Change::detached)
            message("The draft cue links were removed. The timed brief is ready to place again.");
    }
    void closeExcerpt()
    {
        excerptWindow.reset();
        openPlacedPart.reset();
        awaitingExcerpt = false;
    }
    void stopAuditions()
    {
        ++originPreviewRevision;
        originPlayer.stop();
        previewingOrigin = false;
        stopAudition();
        if (excerptWindow) excerptWindow->editor().stopPreview();
    }
    void setTempo(double value)
    {
        if(bpm!=value){bpm=value;if(pinnedBpm<=0)repaint();}
    }
    void stopAudition()
    {
        if (audioAttached)
        {
            if (auto *device = devices.getCurrentAudioDevice(); device && device->isPlaying())
                transport.stop();
            detachMonitorSource(devices, &player);
            audioAttached = false;
        }
        player.setSource(nullptr);
        transport.setSource(nullptr);
        source.reset();
        audition.setButtonText("Audition");
        audition.glyph = ui::Icon::play;
        audition.repaint();
    }
    void paint(Graphics &g) override
    {
        g.fillAll(ui::bg);
        g.setColour(Colour(0xff1b1c26));
        g.fillRect(0, 0, getWidth(), 65);
        ui::label(g, "Generate music", {22, 8, 290, 30}, 25, ui::text, true);
        ui::label(g, projectName, {23, 38, getWidth() - 45, 20}, 13.5f, ui::dim);
        auto caption = [&](const Component &c, const String &name)
        {
            auto b = c.getBounds();
            ui::eyebrow(g, name, {b.getX(), b.getY() - 18, b.getWidth(), 17});
        };
        caption(apiKey, usingStableAudio() ? "STABILITY AI KEY" : "GOOGLE AI STUDIO KEY");
        caption(title, "TAKE NAME");
        caption(direction, "MUSIC BRIEF");
        if (usingStableAudio()) caption(sampleKind, "SOURCE TYPE");
        else caption(voice, "VOICES");
        caption(length, "DURATION");
        caption(key, "KEY");
        caption(outputFormat, "FORMAT");
        if (lyrics.isVisible()) caption(lyrics, "LYRICS");
        caption(search, "PROJECT TAKES");
        if (visibleRows.size() != takes.size())
            ui::label(g, String(int(visibleRows.size())) + " of " + String(int(takes.size())),
                      search.getBounds().getUnion(shortlist.getBounds()).translated(0, -18).withHeight(17),
                      11.5f, ui::quiet, false, Justification::centredRight);
        const auto reference = draftPart ? draftPart->timing.name + "   /   "
            : !draftCues.empty() ? String(int(draftCues.size())) + " timed sections  /  "
            : pinnedSection ? pinnedSection->name + "   /   " : String(pinnedBpm > 0 ? "Reference tempo  " : "Project tempo  ");
        ui::label(g, reference + String(pinnedBpm>0?pinnedBpm:bpm, 1) + " BPM",
                  generate.getBounds().withX(cancel.getRight() + 8).withRight(direction.getRight()), 12,
                  ui::quiet, false, Justification::centredRight);
    }
    void paintOverChildren(Graphics &g) override
    {
        if (visibleRows.empty())
            ui::label(g, takes.empty() ? "Import audio or generate a take."
                                      : sectionFilter.getSelectedId() == 2 && visibleSection.sectionId.isEmpty()
                                          ? "Playhead is outside a named section." : "No takes match these filters.",
                      takesList.getBounds().reduced(12), 13, ui::quiet, false, Justification::centred);
    }
    void enableLiveGeneration()
    {
        liveGeneration = true;
        refresh();
    }

    template<class Work, class Done>
    void useCredentialStore(const String& statusText, Work work, Done done)
    {
#if JUCE_LINUX
        credentialBusy = true;
        refresh();
        message(statusText);
        const auto safe = SafePointer<GeneratePanel>(this);
        if (!Thread::launch([safe, work = std::move(work), done = std::move(done)]() mutable {
            auto result = work();
            MessageManager::callAsync([safe, done = std::move(done), result = std::move(result)]() mutable {
                if (!safe) return;
                safe->credentialBusy = false;
                done(*safe, std::move(result));
                if (safe) safe->refresh();
            });
        }))
        {
            credentialBusy = false;
            refresh();
            message("Could not open the desktop keyring.");
        }
#else
        juce::ignoreUnused(statusText);
        done(*this, work());
#endif
    }

    void resized() override
    {
        auto r = getLocalBounds().reduced(22, 12);
        generationMode.setBounds(r.getRight() - 322, 15, 322, 30);
        r.removeFromTop(59);
        auto account = r.removeFromTop(51);
        account.removeFromTop(18);
        remember.setBounds(account.removeFromRight(140));
        account.removeFromRight(12);
        loadKey.setBounds(account.removeFromRight(116));
        account.removeFromRight(8);
        apiKey.setBounds(account);
        r.removeFromTop(17);
        status.setBounds(r.removeFromBottom(38));
        r.removeFromBottom(4);
        auto history = r.removeFromRight(jlimit(212, 285, getWidth() / 3));
        r.removeFromRight(20);
        auto field = [&](Rectangle<int> &area, int h)
        {
            area.removeFromTop(18);
            auto b = area.removeFromTop(h);
            area.removeFromTop(10);
            return b;
        };
        auto titleRow = field(r, 31);
        if (imagesButton.isVisible())
        {
            imagesButton.setBounds(titleRow.removeFromRight(114));
            titleRow.removeFromRight(8);
        }
        draftButton.setBounds(titleRow.removeFromRight(84));
        titleRow.removeFromRight(8);
        if (instrumentPart.isVisible())
        {
            instrumentPart.setBounds(titleRow.removeFromRight(123));
            titleRow.removeFromRight(8);
        }
        title.setBounds(titleRow);
        if (audioReferenceButton.isVisible())
        {
            auto referenceRow = r.removeFromTop(27);
            audioReferenceButton.setBounds(referenceRow.removeFromLeft(135));
            referenceRow.removeFromLeft(8);
            audioReferenceSummary.setBounds(referenceRow);
            r.removeFromTop(7);
        }
        auto submitRow = r.removeFromBottom(32);
        generate.setBounds(submitRow.removeFromLeft(draftAudioReference ? 151 : 106));
        submitRow.removeFromLeft(8);
        cancel.setBounds(submitRow.removeFromLeft(70));
        r.removeFromBottom(9);
        if (lyrics.isVisible())
        {
            auto lyricsArea = r.removeFromBottom(jlimit(67, 102, r.getHeight() / 3));
            lyricsArea.removeFromTop(18);
            lyrics.setBounds(lyricsArea);
        }
        auto settings = r.removeFromBottom(65);
        settings.removeFromTop(19);
        auto inputs = settings.removeFromTop(31);
        outputFormat.setBounds(inputs.removeFromRight(82));
        inputs.removeFromRight(8);
        (usingStableAudio() ? sampleKind : voice).setBounds(inputs.removeFromLeft(int(inputs.getWidth() * .42f)));
        inputs.removeFromLeft(8);
        length.setBounds(inputs.removeFromLeft(inputs.getWidth() / 2));
        inputs.removeFromLeft(8);
        key.setBounds(inputs);
        direction.setBounds(field(r, jmax(55, r.getHeight() - 28)));
        fromClip.setBounds(direction.getRight() - 106, direction.getY() - 23, 106, 22);
        guideButton.setBounds(fromClip.getX()-104,fromClip.getY(),99,22);
        rhythmButton.setBounds(guideButton.getX() - 104, fromClip.getY(), 99, 22);
        auto takeActions = history.removeFromBottom(32);
        add.setBounds(takeActions.removeFromLeft(roundToInt(takeActions.getWidth() * .6f)));
        takeActions.removeFromLeft(6);
        fitPart.setBounds(takeActions);
        attach.setBounds(takeActions);
        sampler.setBounds(takeActions);
        variationReturn.setBounds(takeActions);
        history.removeFromBottom(7);
        auto labels = history.removeFromBottom(30);
        reject.setBounds(labels.removeFromLeft(labels.getWidth() / 2 - 3));
        labels.removeFromLeft(6);
        actions.setBounds(labels);
        history.removeFromBottom(7);
        auto auditionRow = history.removeFromBottom(31);
        audition.setBounds(auditionRow.removeFromLeft(auditionRow.getWidth() / 2 - 3));
        auditionRow.removeFromLeft(6);
        reuse.setBounds(auditionRow);
        history.removeFromBottom(9);
        history.removeFromTop(18);
        auto searchRow = history.removeFromTop(27);
        shortlist.setBounds(searchRow.removeFromRight(92));
        searchRow.removeFromRight(6);
        search.setBounds(searchRow);
        history.removeFromTop(6);
        auto filters = history.removeFromTop(27);
        filter.setBounds(filters.removeFromLeft(jlimit(82, 104, filters.getWidth() / 3)));
        filters.removeFromLeft(6);
        sectionFilter.setBounds(filters);
        history.removeFromTop(6);
        auto imports = history.removeFromTop(26);
        if (recover.isVisible())
        {
            recover.setBounds(imports.removeFromRight(imports.getWidth() / 2 - 3));
            imports.removeFromRight(6);
        }
        importAudio.setBounds(imports);
        history.removeFromTop(6);
        takesList.setBounds(history);
    }

    void placementResult(const String& result)
    {
        message(result);
        if (awaitingExcerpt && excerptWindow) excerptWindow->editor().placementFinished(result);
        awaitingExcerpt = false;
    }
    bool reviewTakeScore(const String& text,const String& name,double tempo)
    {
        if(guideWindow && guideWindow->isVisible()){guideWindow->toFront(true);return false;}
        editScore(text,"MIDI take / "+name,tempo);return true;
    }
    void reviewPlacedSectionFit(const lyria::Take& take, lyria::CueWarpReview review)
    {
        openCueReview(take, std::move(review));
    }
    void reviewComparedCueDraft(const lyria::Take& take, lyria::CueWarpReview review,
                                const String& name, const String& sectionId)
    {
        ++cueHistoryRevision;
        openCueReview(take, std::move(review), sectionId);
        const auto status = String::fromUTF8(u8"Opened compared draft “") + name + String::fromUTF8(u8"”.");
        excerptWindow->editor().note(status);
        message(status);
    }
    Result reviewComparedTake(const lyria::Take& take, const lyria::TakeExcerpt& excerpt,
                              const lyria::ComparedTake* audited, GenerateWindow::ExcerptOrigin origin)
    {
        const auto target = selectedClip ? selectedClip(false) : GenerateWindow::Selection{};
        if (target.canHostTake && onPlaceFittedClipExcerpt)
            editExcerpt(take, target, true, &excerpt, audited, origin);
        else if (onPlaceExcerpt)
            editExcerpt(take, {}, false, &excerpt, audited, origin);
        else
            return Result::fail("There is no available destination for this excerpt.");
        message(origin == GenerateWindow::ExcerptOrigin::qualityReport
                    ? "Reviewing the measured passage. Adjust the excerpt, place it, or draft an alternate."
                    : "Reviewing the In/Out range from Reference. Choose a placement action when ready.");
        return Result::ok();
    }
    void reviewPlacedInstrumentFit(lyria::PlacedInstrumentFit fit)
    {
        auto request = std::make_shared<const lyria::PlacedInstrumentFit>(std::move(fit));
        openPartReview(request->reviewed.take, request);
    }
    Result reviewSavedAuditionFit(const lyria::ReviewedInstrumentPart& fit, const String& destination,
                                  std::shared_ptr<const lyria::PlacedInstrumentFit> placed,
                                  std::shared_ptr<const lyria::ComparedTake> candidate)
    {
        if (awaitingExcerpt) return Result::fail("Wait for the current fit to finish placing.");
        const auto previous = SafePointer<ExcerptWindow>(excerptWindow.get());
        openPartReview(fit.take, std::move(placed), std::move(candidate), &fit, destination);
        if (!excerptWindow || previous.getComponent() == excerptWindow.get())
            return Result::fail("The saved audition fit could not open for editing.");
        excerptWindow->editor().note("Saved settings restored. Compare in mix to hear the current arrangement.");
        return Result::ok();
    }
    Result retargetSavedAuditionFit(lyria::ReusablePartFit source, lyria::ComparedTake identity, const String& reason)
    {
        if (awaitingExcerpt) return Result::fail("Wait for the current fit to finish placing.");
        const auto revision = ++partDraftOpenRevision;
        AlertWindow::showOkCancelBox(MessageBoxIconType::QuestionIcon, "Review saved fit at a new range?",
            reason + "\n\nReuse the saved source selection, pitch, level and fades in a separate clip.",
            "Choose range", "Cancel", this, ModalCallbackFunction::create(
                [safe = SafePointer<GeneratePanel>(this), revision, source = std::move(source),
                 identity = std::move(identity)](int choice) mutable {
                    if (choice != 1 || !safe || !safe->isShowing() || safe->awaitingExcerpt ||
                        safe->partDraftOpenRevision != revision) return;
                    const auto name = source.take.brief.title;
                    safe->chooseSavedFitReuseRange(std::move(source), name, revision,
                                                   [identity = std::move(identity)] { return identity.filesMatch(); });
                }));
        return Result::ok();
    }
    void finishPlacedInstrumentFit(const std::shared_ptr<const lyria::PlacedInstrumentFit>& fit, const Result& result)
    {
        if (fit != openPlacedPart) return;
        if (result.wasOk()) closeExcerpt();
        else
        {
            awaitingExcerpt = false;
            message(result.getErrorMessage());
            if (excerptWindow) excerptWindow->editor().placementFinished(result.getErrorMessage());
        }
    }
    bool revealPlacedTake(const lyria::Take& source)
    {
        auto find = [&] {
            return std::find_if(takes.begin(), takes.end(), [&](const auto& item) {
                return item.directory == source.directory && item.audio == source.audio && item.requestId == source.requestId;
            });
        };
        auto item = find();
        if (item == takes.end())
        {
            reloadLibrary();
            item = find();
            if (item == takes.end())
            {
                updateLibrary();
                return false;
            }
        }
        const auto directory = item->directory;
        if (!revealTake(directory)) return false;
        const auto* selected = selectedTake();
        message("Selected source take " + selected->brief.title);
        return true;
    }
    void setTakeDragStarted(std::function<void()> started) { onTakeDragStarted = std::move(started); }
    void setTakeLayerPlacement(GenerateWindow::PlaceTakeLayers place)
    {
        onPlaceTakeLayers = std::move(place);
        takesList.setMultipleSelectionEnabled(bool(onPlaceTakeLayers));
        if (onPlaceTakeLayers)
            takesList.setTooltip("Select several takes to layer them at the playhead. Drag a single take to position it directly.");
    }
    void setTimelineExcerptPlacement(GenerateWindow::PlaceTimelineExcerpt place, GenerateWindow::CompareTimelineExcerpt compare)
    {
        onPlaceTimelineExcerpt = std::move(place);
        onCompareTimelineExcerpt = std::move(compare);
    }
    void setSavedPartFitComparison(GenerateWindow::CompareSavedPartFits compare) { onCompareSavedPartFits = std::move(compare); }
    void setAudioReferencePreparation(std::function<void(GenerateWindow::AudioReferenceScope)> prepare)
    {
        prepareAudioReference = std::move(prepare);
        updateProviderControls();
    }
    bool canAttachAudioReference() const { return !waiting && !draftTransferring; }
    void showAudioReferenceStatus(const String& status, bool preparing)
    {
        preparingAudioReference = preparing;
        message(status);
        refresh();
    }
    bool attachAudioReference(lyria::AudioReference reference, double sourceBpm)
    {
        if (!canAttachAudioReference()) return false;
        preparingAudioReference = false;
        stopAuditions();
        changeProvider(lyria::GenerationProvider::stableAudio);
        draftAudioReference = std::move(reference);
        if (!draftPart && !oneShot())
        {
            length.setText(String(roundToInt(draftAudioReference->seconds)) + " seconds", dontSendNotification);
            if (std::isfinite(sourceBpm) && sourceBpm > 0.) pinnedBpm = sourceBpm;
        }
        if (title.getText().trim().isEmpty() || title.getText().startsWith("Untitled"))
            title.setText(audioReferenceLabel() + " variation", false);
        updateProviderControls();
        direction.grabKeyboardFocus();
        message("Attached " + audioReferenceLabel() + ". Generate variation sends this WAV and brief to Stability AI.");
        return true;
    }
    void setAudioVariationReturn(GenerateWindow::ReviewAudioVariation review, GenerateWindow::PlaceAudioVariation place,
                                 GenerateWindow::CompareAudioVariation compare)
    {
        onReviewAudioVariation = std::move(review);
        onPlaceAudioVariation = std::move(place);
        onCompareAudioVariation = std::move(compare);
        refresh();
    }
    void setFittedClipComparison(GenerateWindow::CompareFittedClipExcerpt compare)
    {
        onCompareFittedClipExcerpt = std::move(compare);
    }
    void setTakePitchReview(GenerateWindow::TakeTriggerReview review) { onReviewTakePitch = std::move(review); }
    void reviewAudioVariation(const lyria::Take& take, lyria::AudioVariationTarget target)
    {
        const auto* current = selectedTake();
        if (!current || current->audio != take.audio || !onPlaceAudioVariation || awaitingExcerpt ||
            !isPositiveAndBelow(target.track, int(song.tracks.size())))
            return;
        stopAuditions();
        closeExcerpt();
        const auto& track = song.tracks[size_t(target.track)];
        const auto sourceClip = isPositiveAndBelow(target.clip, int(track.clips.size()));
        const auto asLane = sourceClip && target.origin.canReturnToComp();
        const auto name = sourceClip ? track.clips[size_t(target.clip)].name : track.name + " loop";
        const ConductorMap clock(song);
        const auto label = name + " / " + timeline::musicalPosition(target.origin.beats.getStart(), clock) +
            " to " + timeline::musicalPosition(target.origin.beats.getEnd(), clock);
        const auto source = target.source.source;
        const auto originalBeats = target.origin.beats;
        auto verified = std::make_shared<const lyria::AudioVariationTarget>(std::move(target));
        decltype(TakeExcerptEditor::VariationTarget::compare) compare;
        if (onCompareAudioVariation)
            compare = [this, take, verified](const lyria::TakeExcerpt& excerpt, Range<double> beats, std::function<bool()> visible,
                                            std::function<void(String)> done) {
                return onCompareAudioVariation(take, excerpt, *verified, beats, std::move(visible), std::move(done));
            };
        auto editor = TakeExcerptEditor::makeVariationReview(song, take, source, devices,
            [this] { stopAudition(); return !beginPreview || beginPreview(); },
            TakeExcerptEditor::VariationTarget{label, originalBeats, asLane,
                [this, take, verified](const lyria::TakeExcerpt& excerpt, Range<double> beats) {
                    if (!excerptWindow) return Result::fail("Open the source review again.");
                    auto host = SafePointer<TakeExcerptEditor>(&excerptWindow->editor());
                    return onPlaceAudioVariation(take, excerpt, *verified, beats, [host](String status) {
                        if (host) host->placementFinished(status);
                    });
                }, std::move(compare)});
        excerptWindow = std::make_unique<ExcerptWindow>(*this, std::move(editor), "Review variation fit");
    }

  private:
    bool hasVariationReturn(const lyria::Take* take) const
    {
        return onReviewAudioVariation && take && take->brief.audioReference && take->brief.audioReference->origin;
    }
    void openVariationReturn(const lyria::Take& take)
    {
        if (!hasVariationReturn(&take) || awaitingExcerpt) return;
        stopAuditions();
        const auto result = onReviewAudioVariation(take);
        message(result.wasOk() ? "Checking the original arrangement range..." : result.getErrorMessage());
    }
    void dragOperationStarted(const DragAndDropTarget::SourceDetails&) override
    {
        if (onTakeDragStarted) onTakeDragStarted();
    }
    int getNumRows() override
    {
        return (int)visibleRows.size();
    }
    var getDragSourceDescription(const SparseSet<int>& rows) override
    {
        if (rows.size() != 1 || !isPositiveAndBelow(rows[0], int(visibleRows.size()))) return {};
        stopAuditions();
        return var(new TakeDrag(takes[visibleRows[size_t(rows[0])]]));
    }
    void paintListBoxItem(int row, Graphics &g, int w, int h, bool selected) override
    {
        if (!isPositiveAndBelow(row, (int)visibleRows.size()))
            return;
        const auto index = visibleRows[size_t(row)];
        const auto &t = takes[index];
        if (selected)
        {
            g.fillAll(Colour(0xff302e41));
            g.setColour(ui::accent);
            g.fillRect(0, 3, 2, h - 6);
        }
        auto displayName = t.brief.title;
        if (t.outputCount > 1)
            displayName += " / " + String(t.outputOrdinal);
        auto heading = Rectangle<int>{11, 3, jmax(0, w - 22), 23};
        if (t.rejected)
            ui::label(g, "Rejected", heading.removeFromRight(53), 11, ui::pink, false, Justification::centredRight);
        if (t.shortlisted)
            ui::label(g, "Shortlist", heading.removeFromRight(54), 11, ui::accent, false, Justification::centredRight);
        ui::label(g, displayName, heading.withTrimmedRight(4), 15, t.rejected ? ui::dim : ui::text, true);
        String date = t.created.substring(0, 19).replaceCharacter('T', ' ');
        const auto sourceFormat = t.audio.getFileExtension().substring(1).toUpperCase();
        String context = t.brief.alternate ? "Alternate of " + t.brief.alternate->title : date;
        const auto& cues = libraryIndex[index].cues;
        if (visibleSection.section == lyria::LibrarySection::named)
        {
            const auto found = std::find_if(cues.begin(), cues.end(), [&](const auto& cue) { return cue.id == visibleSection.sectionId; });
            if (found != cues.end()) context = cueLabel(*found) + String::fromUTF8(u8" · ") + cueName(*found);
        }
        else if (cues.size() > 1)
        {
            const auto fitted = std::any_of(cues.begin(), cues.end(), [](const auto& cue) { return cue.kind == lyria::CueKind::fitted; });
            context = String(int(cues.size())) + (fitted ? " fit cues" : " timed cues");
        }
        else if (!cues.empty() && !t.brief.alternate) context = cueName(cues.front());
        const auto generator = t.brief.provider == lyria::GenerationProvider::localAudio ? "Imported audio"
            : t.brief.provider == lyria::GenerationProvider::stableAudio ? "Stable Audio" : "Lyria";
        ui::label(g, String(generator) + " / " + duration(t.duration) + " / " + sourceFormat + " / " + context,
                  {11, 25, w - 23, 18}, 12, ui::dim);
    }
    String getTooltipForRow(int row) override
    {
        if (!isPositiveAndBelow(row, int(visibleRows.size()))) return {};
        const auto i = visibleRows[size_t(row)];
        auto caption = takes[i].brief.title;
        caption += "\nDrag to an audio lane or the time ruler to place.";
        if (takes[i].shortlisted) caption += "\nShortlisted";
        for (const auto& cue : libraryIndex[i].cues) caption += "\n" + cueLabel(cue) + String::fromUTF8(u8" · ") + cueName(cue);
        return caption;
    }
    void selectedRowsChanged(int) override
    {
        if (updatingLibrary) return;
        const auto row = takesList.getLastRowSelected();
        selectionAnchor = isPositiveAndBelow(row, int(visibleRows.size())) ? takes[visibleRows[size_t(row)]].directory : File{};
        stopAuditions();
        refresh();
    }
    lyria::Take *selectedTake()
    {
        if (takesList.getNumSelectedRows() != 1) return nullptr;
        int i = takesList.getSelectedRow();
        return isPositiveAndBelow(i, (int)visibleRows.size()) ? &takes[visibleRows[(size_t)i]] : nullptr;
    }
    void refresh()
    {
        const auto* current = selectedTake();
        const bool available = current != nullptr;
        const bool transferredPart = current && current->brief.portablePartRole.has_value() && onPlaceReviewedPart;
        const bool part = current && (current->brief.instrumentPart.has_value() || transferredPart);
        const bool shot = current && current->brief.provider == lyria::GenerationProvider::stableAudio &&
                          current->brief.instrumentSource == lyria::InstrumentSource::oneShot;
        const bool linked = hasVariationReturn(current);
        const bool imported = current && current->brief.provider == lyria::GenerationProvider::localAudio;
        const auto destination = selectedClip ? selectedClip(false) : GenerateWindow::Selection{};
        const bool fitLocal = imported && (onPlaceReviewedPart || destination.clipId.isNotEmpty());
        audition.setEnabled(available);
        reuse.setEnabled(available && !imported && !waiting);
        fitPart.setButtonText(fitLocal ? (destination.clipId.isNotEmpty() ? "Fit to clip" : "Review fit") : "Fit part");
        fitPart.setTooltip(fitLocal || transferredPart ? "Review the source range, pitch, timing and destination of this take."
                                      : "Review the original audio and fit it to the instrument part's project range.");
        fitPart.setVisible((part && !linked) || fitLocal);
        fitPart.setEnabled(part || fitLocal);
        attach.setVisible(!part && !shot && !linked && !fitLocal);
        attach.setEnabled(available && destination.canHostTake);
        importAudio.setEnabled(!takeTransfer);
        sampler.setVisible(shot && !linked);
        sampler.setEnabled(shot && bool(onPlace));
        variationReturn.setVisible(linked);
        variationReturn.setEnabled(linked && !waiting);
        const auto count = takesList.getNumSelectedRows();
        const bool layering = count > 1 && onPlaceTakeLayers;
        add.setButtonText(layering ? "Layer " + String(count) + " takes" : "Add to timeline");
        add.setTooltip(layering ? "Place each selected take on its own audio track at the playhead."
                                : "Add the original audio on a new track at the playhead.");
        add.setEnabled(!placingTakeLayers && (available || layering));
        reject.setEnabled(available);
        reject.setButtonText(available && selectedTake()->rejected ? "Restore take" : "Reject take");
        shortlist.setEnabled(available);
        shortlist.active = available && selectedTake()->shortlisted;
        shortlist.setButtonText(shortlist.active ? "Shortlisted" : "Shortlist");
        shortlist.repaint();
        cancel.setEnabled(waiting);
        apiKey.setEnabled(liveGeneration && !credentialBusy);
        loadKey.setEnabled(liveGeneration && !credentialBusy);
        remember.setEnabled(liveGeneration && !credentialBusy);
        generate.setEnabled(liveGeneration && !waiting && !preparingAudioReference && !credentialBusy);
        generationMode.setEnabled(!waiting && !preparingAudioReference && !credentialBusy);
        audioReferenceButton.setEnabled(!waiting && !preparingAudioReference);
        recover.setEnabled(!waiting && !recoveryScanning);
    }
    static String cueLabel(const lyria::LibraryCue& cue)
    {
        if (cue.kind == lyria::CueKind::fitted) return "Fit cue";
        return cue.kind == lyria::CueKind::timed ? "Timed cue" : "Section";
    }
    String cueName(const lyria::LibraryCue& cue) const
    {
        const auto current = std::find_if(song.sections.begin(), song.sections.end(), [&](const auto& mark) { return mark.id == cue.id; });
        return current == song.sections.end() ? cue.name : current->name;
    }
    bool syncSectionPicker(bool force = false)
    {
        if (!force && std::equal(currentSections.begin(), currentSections.end(), song.sections.begin(), song.sections.end(),
            [](const auto& a, const auto& b) { return a.id == b.id && a.name == b.name && a.beat == b.beat; })) return false;
        const auto mode = sectionFilter.getSelectedId();
        const auto previous = isPositiveAndBelow(mode - 4, sectionIds.size()) ? sectionIds[mode - 4] : String{};
        const auto previousLabel = sectionFilter.getText();
        currentSections = song.sections;
        sectionIds.clear();
        sectionFilter.clear(dontSendNotification);
        sectionFilter.addItem("All sections", 1);
        sectionFilter.addItem("At playhead", 2);
        sectionFilter.setItemEnabled(2, bool(playhead));
        sectionFilter.addItem("Unassigned", 3);
        const ConductorMap clock(song);
        auto add = [&](const String& id, const String& label) {
            if (sectionIds.contains(id)) return;
            sectionIds.add(id);
            sectionFilter.addItem(label, sectionIds.size() + 3);
        };
        for (const auto& mark : currentSections)
            add(mark.id, mark.name + String::fromUTF8(u8" · ") + timeline::musicalPosition(mark.beat, clock));
        for (const auto& entry : libraryIndex)
            for (const auto& cue : entry.cues) add(cue.id, cue.name + " (saved)");
        if (previous.isNotEmpty()) add(previous, previousLabel);
        sectionFilter.setSelectedId(previous.isNotEmpty() ? sectionIds.indexOf(previous) + 4 : std::max(1, mode),
                                    dontSendNotification);
        return true;
    }
    lyria::LibraryFilter libraryFilter() const
    {
        lyria::LibraryFilter result;
        result.query = search.getText();
        const auto status = filter.getSelectedId(), mode = sectionFilter.getSelectedId();
        if (status == 2) result.status = lyria::LibraryStatus::available;
        if (status == 3) result.status = lyria::LibraryStatus::rejected;
        if (status == 4) result.status = lyria::LibraryStatus::shortlisted;
        if (mode == 3) result.section = lyria::LibrarySection::unassigned;
        else if (mode == 2 || mode >= 4)
        {
            result.section = lyria::LibrarySection::named;
            if (mode == 2 && playhead) result.sectionId = lyria::sectionAtPlayhead(song, playhead());
            else if (isPositiveAndBelow(mode - 4, sectionIds.size())) result.sectionId = sectionIds[mode - 4];
        }
        return result;
    }
    void refreshLibraryIndex()
    {
        libraryIndex = lyria::indexLibrary(song, takes);
        syncSectionPicker(true);
    }
    void reloadLibrary()
    {
        takes = lyria::library(folder);
        refreshLibraryIndex();
    }
    bool revealTake(const File& directory)
    {
        const auto active = libraryFilter();
        auto visible = [&](const lyria::LibraryFilter& one) {
            return lyria::filterLibrary(song, takes, libraryIndex, one, directory).selected >= 0;
        };
        lyria::LibraryFilter one;
        one.status = active.status;
        if (!visible(one)) filter.setSelectedId(1, dontSendNotification);
        one = {};
        one.section = active.section;
        one.sectionId = active.sectionId;
        if (!visible(one)) sectionFilter.setSelectedId(1, dontSendNotification);
        one = {};
        one.query = active.query;
        if (!visible(one)) search.setText({}, false);
        updateLibrary(directory);
        const auto* current = selectedTake();
        if (!current || current->directory != directory) return false;
        takesList.scrollToEnsureRowIsOnscreen(takesList.getSelectedRow());
        return true;
    }
    void updateLibrary(const File &preferred = {})
    {
        Array<File> selected;
        if (preferred == File{} && takesList.getNumSelectedRows() > 1)
        {
            const auto selection = takesList.getSelectedRows();
            for (int i = 0; i < selection.size(); ++i)
            {
                const auto row = selection[i];
                if (isPositiveAndBelow(row, int(visibleRows.size())))
                    selected.add(takes[visibleRows[size_t(row)]].directory);
            }
        }
        if (preferred != File{}) selectionAnchor = preferred;
        visibleSection = libraryFilter();
        auto rows = lyria::filterLibrary(song, takes, libraryIndex, visibleSection, selectionAnchor);
        ScopedValueSetter<bool> update(updatingLibrary, true);
        stopAuditions();
        takesList.deselectAllRows();
        visibleRows = std::move(rows.indices);
        takesList.updateContent();
        if (selected.isEmpty())
        {
            if (rows.selected >= 0) takesList.selectRow(rows.selected);
        }
        else
        {
            SparseSet<int> retained;
            for (int row = 0; row < int(visibleRows.size()); ++row)
                if (selected.contains(takes[visibleRows[size_t(row)]].directory)) retained.addRange({row, row + 1});
            takesList.setSelectedRows(retained);
        }
        refresh();
        repaint();
    }
    void markTake()
    {
        auto *t = selectedTake();
        if (!t)
            return;
        auto r = lyria::setRejected(folder, *t, !t->rejected);
        if (r.failed())
        {
            message(r.getErrorMessage());
            return;
        }
        message(t->rejected ? "Marked rejected. The original audio and brief are saved in this project."
                            : "Take restored to Available.");
        auto id = t->directory;
        updateLibrary(id);
    }
    void toggleShortlist()
    {
        auto* take = selectedTake();
        if (!take) return;
        if (auto result = lyria::setShortlisted(folder, *take, !take->shortlisted); result.failed())
        {
            message(result.getErrorMessage());
            return;
        }
        message(take->shortlisted ? "Added to the project shortlist." : "Removed from the project shortlist.");
        if (visibleSection.status == lyria::LibraryStatus::shortlisted)
            updateLibrary(take->directory);
        else
        {
            refresh();
            takesList.repaint();
        }
    }
    void syncGuideButton()
    {
        const bool review=draftGuide.isEmpty() && pinnedSection;
        guideButton.setTitle(review?"Review matched section score":"Edit attached score guide");
        guideButton.setButtonText(review?"Section score":"Score guide");
        guideButton.setTooltip(review?"Review the matched section's MIDI parts before attaching a score guide.":"Review, edit or remove the score guide attached to this brief.");
        guideButton.setVisible(!oneShot() && (!draftGuide.isEmpty() || pinnedSection.has_value()));
        length.setEnabled(oneShot() || (!usingStableAudio() && draftCues.empty()));
        instrumentPart.active = draftPart.has_value();
        instrumentPart.repaint();
    }
    void showInstrumentPart()
    {
        if (partWindow && partWindow->isVisible())
        {
            partWindow->toFront(true);
            return;
        }
        partWindow = std::make_unique<InstrumentPartWindow>(*this, song, draftPart, selectedPartFitClip(),
            [safe = SafePointer<GeneratePanel>(this)](const lyria::InstrumentPartTarget& target, bool reviewMidi) {
                if (!safe) return Result::fail("The project is closed.");
                auto brief = safe->readBrief();
                if (auto r = lyria::draftInstrumentPart(safe->song, target, brief); r.failed()) return r;
                safe->setBrief(brief);
                safe->direction.grabKeyboardFocus();
                safe->message("Instrument part brief ready. Use Match section to draft section-by-section part directions.");
                if (reviewMidi && target.fitClip) safe->reviewPartScore(target.fitClip->trackId, target.fitClip->clipId);
                return Result::ok();
            });
    }
    void matchSection(const String& id)
    {
        auto b=readBrief();
        if(auto result=lyria::matchNamedSection(song,id,b);result.failed()){message(result.getErrorMessage());return;}
        guideWindow.reset();pinnedSection=b.section;pinnedBpm=b.bpm;
        length.setText(String(b.seconds)+" seconds",dontSendNotification);
        if(title.getText().trim().isEmpty() || title.getText()=="Untitled take")title.setText(pinnedSection->name+" take",false);
        syncGuideButton();repaint();
        message("Matched '"+pinnedSection->name+"' ("+String(pinnedSection->seconds,2)+" s). Requested "+String(b.seconds)+" s at "+String(b.bpm,1)+" BPM.");
    }
    void editArrangement()
    {
        if (arrangementWindow && arrangementWindow->isVisible())
        {
            arrangementWindow->toFront(true);
            return;
        }
        auto candidate = readBrief();
        const bool attached = !candidate.arrangement.empty();
        const auto openedPart = candidate.instrumentPart;
        if (!attached)
        {
            const auto result = openedPart ? lyria::draftInstrumentPartArrangement(song, candidate)
                                           : lyria::draftSongArrangement(song, candidate);
            if (result.failed())
            {
                message(result.getErrorMessage());
                return;
            }
        }
        arrangementWindow = std::make_unique<ArrangementGuideWindow>(
            *this, song, std::move(candidate), attached, [safe = SafePointer<GeneratePanel>(this), openedPart](lyria::Brief edited)
            {
                if (!safe)
                    return;
                if (!(safe->draftPart == openedPart))
                {
                    safe->message("The draft's target changed. Open the part arrangement again.");
                    return;
                }
                safe->draftCues = std::move(edited.arrangement);
                if (edited.instrumentPart)
                {
                    safe->draftPart = edited.instrumentPart;
                    safe->pinnedSection = edited.section;
                    safe->pinnedBpm = edited.bpm;
                    safe->length.setText(String(edited.seconds) + " seconds", dontSendNotification);
                }
                else if (!safe->draftCues.empty())
                {
                    safe->pinnedSection.reset();
                    safe->pinnedBpm = edited.bpm;
                    safe->length.setText(String(edited.seconds) + " seconds", dontSendNotification);
                }
                safe->syncGuideButton();
                safe->repaint();
                safe->message(safe->draftCues.empty() ? "Timed arrangement removed from this brief."
                             : edited.instrumentPart ? "Part arrangement attached to this brief."
                                                    : "Timed arrangement attached to this brief.");
            });
    }
    void reviewSection()
    {
        if(!pinnedSection)return;
        lyria::Brief b;b.section=pinnedSection;Range<double> range;
        if(auto result=lyria::matchedSectionBounds(song,b,range);result.failed()){message(result.getErrorMessage());return;}
        const auto guide=lyria::sectionScoreGuide(song,pinnedSection->id);
        if(guide.isEmpty()){message("This section contains no active MIDI notes to review.");return;}
        auto mark=std::find_if(song.sections.begin(),song.sections.end(),[&](const auto& m){return m.id==pinnedSection->id;});
        if(mark!=song.sections.end())editScore(guide,mark->name,ConductorMap(song).tempoAt(range.getStart()));
    }
    void matchClip(bool loop)
    {
        if (!draftCues.empty())
        {
            message("Remove the timed arrangement guide before matching a clip or loop.");
            return;
        }
        auto clip = selectedClip(loop);
        if (clip.seconds <= 0)
        {
            message("Select an audio clip in the arrangement first.");
            return;
        }
        if (loop)
        {
            pinnedSection.reset();guideWindow.reset();syncGuideButton();
            pinnedBpm=clip.bpm;repaint();
            length.setText(String(jlimit(1, 300, roundToInt(clip.seconds))) + " seconds", dontSendNotification);
            message(
                "Requested duration matches the loop. Use Take actions to place a new track in that range.");
            return;
        }
        auto found = std::find_if(takes.begin(), takes.end(), [&](const auto &t) {
            return t.audio == clip.source && t.brief.provider != lyria::GenerationProvider::localAudio;
        });
        if (found != takes.end())
        {
            auto original = found->brief;
            original.arrangement.clear();
            setBrief(original);
        }
        pinnedSection.reset();guideWindow.reset();syncGuideButton();
        pinnedBpm=clip.bpm;repaint();
        title.setText(clip.name, false);
        length.setText(String(jlimit(1, 300, roundToInt(clip.seconds))) + " seconds", dontSendNotification);
        message(found != takes.end()
                    ? "Loaded this clip's original brief and selected duration. Edit the brief for a new take."
                    : "Matched the clip's duration. Describe the music for the new take. Your brief and "
                      "any reviewed text and images go to Google.");
    }
    void takeMenu()
    {
        PopupMenu m;
        auto *t = selectedTake();
        const auto target = selectedClip ? selectedClip(false) : GenerateWindow::Selection{};
        if (onPlaceTimelineExcerpt) m.addItem(37, String::fromUTF8(u8"Trim and place at original speed…"), t != nullptr);
        if (hasVariationReturn(t))
            m.addItem(34, String::fromUTF8(u8"Review variation on original audio…"));
        if (t && t->brief.instrumentPart)
        {
            const auto& part = *t->brief.instrumentPart;
            if (onPlaceReviewedPart) m.addItem(29, "Review fit to " + part.timing.name + "...");
            m.addItem(27, "Fit full original to " + part.timing.name);
        }
        else if (t && t->brief.portablePartRole && onPlaceReviewedPart)
            m.addItem(29, String::fromUTF8(u8"Review transferred part fit…"));
        m.addItem(30, "Add to selected audio track", t && target.canHostTimeline);
        m.addItem(5, "Add as take on selected clip", t && target.canHostTake);
        m.addItem(4, "Place new track in loop range", t != nullptr);
        m.addItem(7, "Fit entire take to loop on a new track", t != nullptr);
        m.addItem(15, "Fit excerpt to section or loop...", t && onPlaceExcerpt);
        m.addItem(16, "Add excerpt as take on selected clip...", t && onPlaceClipExcerpt && target.canHostTake);
        m.addItem(19, "Fit excerpt as take on selected clip...", t && onPlaceFittedClipExcerpt && target.canHostTake);
        m.addItem(13, "Slice this take to Meridian...", t!=nullptr);
        m.addItem(31, String::fromUTF8(u8"Create chromatic instrument…"), t != nullptr);
        if (onBuildPadKit)
            m.addItem(32, String::fromUTF8(u8"Build pad kit from shortlist…"),
                      std::any_of(takes.begin(), takes.end(), [](const auto& take) { return take.shortlisted; }));
        if (onReviewTakeTriggers) m.addItem(33, String::fromUTF8(u8"Audio hits to MIDI…"), t != nullptr);
        if (onReviewTakePitch) m.addItem(35, String::fromUTF8(u8"Pitched audio to MIDI…"), t != nullptr);
        if (onCaptureTakeGroove) m.addItem(21, "Capture groove from take...", t != nullptr);
        if (compareTakes && t) m.addItem(22, "Open saved cue comparisons...");
        if (onPlaceSectionCues) m.addItem(23, String::fromUTF8(u8"Open saved cue draft…"));
        if (onCompareCueDrafts) m.addItem(24, String::fromUTF8(u8"Compare two saved cue drafts…"));
        if (onOpenTakeComparison)
        {
            m.addItem(25, String::fromUTF8(u8"Open saved take comparisons…"));
            m.addItem(43, String::fromUTF8(u8"Open saved fit auditions…"),
                      folder.getChildFile(partFitAuditionArchive::directory).isDirectory());
        }
        m.addItem(40, String::fromUTF8(u8"Open saved part fit…"), folder.getChildFile(lyria::partFitDraftsFolder).isDirectory());
        m.addItem(42, String::fromUTF8(u8"Reuse saved part fit…"), folder.getChildFile(lyria::partFitDraftsFolder).isDirectory());
        if (onCompareSavedPartFits)
            m.addItem(41, String::fromUTF8(u8"Compare saved part fits…"), folder.getChildFile(lyria::partFitDraftsFolder).isDirectory());
        if(t && t->brief.section && !t->brief.instrumentPart)
            m.addItem(12,"Fit entire take to matched section '"+t->brief.section->name+"'");
        if (t && !t->brief.instrumentPart && !t->brief.arrangement.empty())
        {
            if (t->brief.arrangement.size() > 1 && onPlaceSectionCues)
                m.addItem(20, String::fromUTF8(u8"Review and fit section cues…"));
            m.addItem(14, "Fit entire take to current Song In and Out");
        }
        else if (t && t->brief.provider == lyria::GenerationProvider::localAudio && onPlaceSectionCues)
            m.addItem(20, String::fromUTF8(u8"Map to song sections…"));
        m.addItem(8, "Fit entire take to selected clip span", t && target.clipId.isNotEmpty());
        m.addItem(11,"Add new track and match clip levels...",t!=nullptr);
        m.addItem(9, "Add new track with Parallax stereo generation",t!=nullptr);
        m.addItem(10, String::fromUTF8(u8"Analyze original take quality…"), t != nullptr);
        m.addItem(6, "Replace selected clip source", t && target.canHostTake);
        StringArray alternateSections;
        if (t)
        {
            std::set<String> captured;
            if (t->brief.section) captured.insert(t->brief.section->id);
            for (const auto& cue : t->brief.arrangement) captured.insert(cue.sectionId);
            PopupMenu choices;
            const ConductorMap clock(song);
            for (const auto& marker : song.sections)
                if (captured.count(marker.id))
                {
                    choices.addItem(sectionAlternateMenuBase + alternateSections.size(),
                                    marker.name + "    " + timeline::musicalPosition(marker.beat, clock));
                    alternateSections.add(marker.id);
                }
            if (!alternateSections.isEmpty() && t->brief.provider == lyria::GenerationProvider::lyria &&
                !t->brief.instrumentPart)
                m.addSubMenu("Draft a section alternate", choices);
            if (t->brief.alternate)
            {
                if (onCompareAlternateParent) m.addItem(26, String::fromUTF8(u8"Compare with parent excerpt…"));
                m.addItem(17, "Audition parent cue");
                m.addItem(18, "Open parent take in library");
            }
        }
        std::vector<File> alternatives;
        const File first = t ? t->audio : File{};
        if (t && (onCompareSavedTakes || compareTakes))
        {
            PopupMenu selected, choices;
            for (const auto &other : takes)
                if (other.directory != t->directory)
                {
                    alternatives.push_back(other.audio);
                    auto label = other.brief.title;
                    if (other.outputCount > 1) label += " / " + String(other.outputOrdinal);
                    label += " / " + other.created.substring(0, 19).replaceCharacter('T', ' ');
                    if (other.rejected) label += " (rejected)";
                    (other.shortlisted ? selected : choices).addItem(100 + int(alternatives.size()), label);
                }
            if (selected.getNumItems() > 0) m.addSubMenu("Compare with shortlisted take", selected);
            if (choices.getNumItems() > 0) m.addSubMenu("Compare with another take", choices);
        }
        m.addSeparator();
        PopupMenu portable;
        portable.addItem(38, String::fromUTF8(u8"Import portable take…"), !takeTransfer);
        portable.addItem(39, String::fromUTF8(u8"Export portable take…"), t && !takeTransfer);
        m.addSubMenu("Portable take", portable);
        m.addItem(1, "Show original audio", t != nullptr);
        m.addItem(2, "Read lyrics and structure", t && t->returnedText.isNotEmpty());
        m.addItem(3, "Show request history", folder.getChildFile("Sources/Generations/Requests").isDirectory());
        m.showMenuAsync(PopupMenu::Options().withTargetComponent(&actions),
                        [safe = SafePointer<GeneratePanel>(this), first, alternatives, target, alternateSections](int r)
                        {
                            if (!safe || r == 0)
                                return;
                            if (r == 23 || r == 24)
                            {
                                safe->showCueDrafts(safe->actions, r == 24);
                                return;
                            }
                            if (r == 25 || r == 43)
                            {
                                safe->showTakeComparisons(r == 43);
                                return;
                            }
                            if (r == 40 || r == 42)
                            {
                                safe->showSavedPartFits(r == 42);
                                return;
                            }
                            if (r == 41)
                            {
                                safe->chooseSavedPartFitPair();
                                return;
                            }
                            auto *item = safe->selectedTake();
                            if (r == 38)
                            {
                                safe->choosePortableTake({});
                                return;
                            }
                            if (r != 3 && (!item || item->audio != first))
                            {
                                safe->message("The selected take changed. Open Take actions again.");
                                return;
                            }
                            if (r == 39)
                            {
                                safe->choosePortableTake(*item);
                                return;
                            }
                            if (isPositiveAndBelow(r - 101, (int)alternatives.size()))
                            {
                                safe->stopAuditions();
                                const auto& second = alternatives[size_t(r - 101)];
                                if (safe->onCompareSavedTakes)
                                {
                                    const auto other = std::find_if(safe->takes.begin(), safe->takes.end(),
                                        [&](const auto& take) { return take.audio == second; });
                                    if (other == safe->takes.end())
                                        safe->message("The other take is no longer available in this project.");
                                    else if (auto result = safe->onCompareSavedTakes(*item, *other); result.failed())
                                        safe->message(result.getErrorMessage());
                                }
                                else if (safe->compareTakes)
                                    safe->compareTakes(first, second, false);
                                return;
                            }
                            if (isPositiveAndBelow(r - sectionAlternateMenuBase, alternateSections.size()))
                            {
                                if (item && item->audio == first)
                                    safe->draftSectionAlternate(*item, alternateSections[r - sectionAlternateMenuBase]);
                                return;
                            }
                            if (r == 17 || r == 18)
                            {
                                if (item && item->audio == first && item->brief.alternate)
                                {
                                    if (r == 17) safe->previewAlternateParent(*item->brief.alternate);
                                    else safe->showAlternateParent(*item->brief.alternate);
                                }
                                return;
                            }
                            if (r == 26)
                            {
                                if (item && item->brief.alternate && safe->onCompareAlternateParent)
                                {
                                    safe->stopAuditions();
                                    if (auto result = safe->onCompareAlternateParent(*item); result.failed())
                                        safe->message(result.getErrorMessage());
                                }
                                return;
                            }
                            if (r == 15)
                            {
                                if (item && item->audio == first) safe->editExcerpt(*item);
                                return;
                            }
                            if (r == 37)
                            {
                                if (item) safe->editTimelineExcerpt(*item);
                                return;
                            }
                            if (r == 21)
                            {
                                if (item && item->audio == first) safe->editTakeGroove(*item);
                                return;
                            }
                            if (r == 33)
                            {
                                if (item && item->audio == first) safe->editTakeTriggers(*item);
                                return;
                            }
                            if (r == 35)
                            {
                                if (item && item->audio == first) safe->editTakeTriggers(*item, true);
                                return;
                            }
                            if (r == 34)
                            {
                                if (item && item->audio == first) safe->openVariationReturn(*item);
                                return;
                            }
                            if (r == 22)
                            {
                                if (item && item->audio == first)
                                    safe->showCueHistory(safe->actions, {}, {}, first.getRelativePathFrom(safe->folder).replaceCharacter('\\', '/'));
                                return;
                            }
                            if (r == 20)
                            {
                                if (item && item->audio == first) safe->editSectionCueFit(*item);
                                return;
                            }
                            if (r == 16 || r == 19)
                            {
                                if (!item || item->audio != first || !safe->selectedClip) return;
                                const auto current = safe->selectedClip(false);
                                if (!current.canHostTake || current.trackId != target.trackId ||
                                    current.clipId != target.clipId)
                                {
                                    safe->message("The selected clip changed. Choose the take action again.");
                                    return;
                                }
                                safe->editExcerpt(*item, current, r == 19);
                                return;
                            }
                            if(r==13){if(item && item->audio==first)safe->placeTake(GenerateWindow::Destination::sampler);return;}
                            if(r==31){if(item && item->audio==first)safe->placeTake(GenerateWindow::Destination::chromaticSampler);return;}
                            if (r == 32 && safe->onBuildPadKit)
                            {
                                std::vector<lyria::Take> chosen;
                                for (const auto& take : safe->takes)
                                    if (take.shortlisted) chosen.push_back(take);
                                safe->stopAuditions();
                                const auto result = safe->onBuildPadKit(chosen);
                                safe->message(result.wasOk() ? "Opened the shortlisted sounds for a pad kit." : result.getErrorMessage());
                                return;
                            }
                            if(r==12){if(item && item->audio==first)safe->placeTake(GenerateWindow::Destination::fitMatchedSection);return;}
                            if (r == 14)
                            {
                                if (item && item->audio == first)
                                    safe->placeTake(GenerateWindow::Destination::fitSongRange);
                                return;
                            }
                            if (r == 27)
                            {
                                safe->placeTake(GenerateWindow::Destination::fitInstrumentPart);
                                return;
                            }
                            if (r == 29)
                            {
                                if (item && item->audio == first) safe->openPartReview(*item);
                                return;
                            }
                            if (r == 30)
                            {
                                const auto current = safe->selectedClip(false);
                                if (!current.canHostTimeline || current.trackId != target.trackId)
                                {
                                    safe->message("The selected audio track changed. Choose the take action again.");
                                    return;
                                }
                                safe->placeTake(GenerateWindow::Destination::selectedAudioTrack);
                                return;
                            }
                            if(r==9 || r==10 || r==11)
                            {
                                if(item && item->audio==first)safe->placeTake(r==9?GenerateWindow::Destination::stereoTrack:r==11?GenerateWindow::Destination::levelTrack:GenerateWindow::Destination::measureQuality);
                                return;
                            }
                            if (r == 4 || r == 5 || r == 6)
                            {
                                if (!item || item->audio != first) return;
                                if (r != 4)
                                {
                                    const auto current = safe->selectedClip(false);
                                    if (current.seconds <= 0 || target.trackId != current.trackId || target.clipId != current.clipId)
                                    {
                                        safe->message("The selected clip changed. Choose the take action again.");
                                        return;
                                    }
                                }
                                safe->placeTake(r == 4 ? GenerateWindow::Destination::loop :
                                                r == 5 ? GenerateWindow::Destination::takeLane : GenerateWindow::Destination::selectedClip);
                                return;
                            }
                            if((r==7||r==8) && item)
                            {
                                if(item->audio!=first)return;
                                if(r==8 && safe->selectedClip)
                                {
                                    const auto current=safe->selectedClip(false);
                                    if(current.trackId!=target.trackId || current.clipId!=target.clipId)
                                    {safe->message("The selected clip changed. Choose the destination again.");return;}
                                }
                                safe->placeTake(r==7?GenerateWindow::Destination::fitLoop:GenerateWindow::Destination::fitSection);
                                return;
                            }
                            if (r == 1 && item)
                                item->audio.revealToUser();
                            if (r == 3)
                                safe->folder.getChildFile("Sources/Generations/Requests").revealToUser();
                            if (r == 2 && item)
                            {
                                auto *box = new TextEditor();
                                box->setMultiLine(true);
                                box->setReadOnly(true);
                                box->setText(item->returnedText);
                                box->setSize(520, 340);
                                DialogWindow::LaunchOptions options;
                                options.content.setOwned(box);
                                options.dialogTitle = item->brief.title + " / lyrics and structure";
                                options.dialogBackgroundColour = ui::panel;
                                options.useNativeTitleBar = true;
                                options.launchAsync();
                            }
                        });
    }
    void message(String s)
    {
        status.setText(s, dontSendNotification);
        status.setTooltip(s);
    }
    void timerCallback() override
    {
        if (isShowing())
        {
            if (syncSectionPicker() || (sectionFilter.getSelectedId() == 2 &&
                libraryFilter().sectionId != visibleSection.sectionId)) updateLibrary();
            else if (const auto* take = selectedTake(); take && take->brief.provider == lyria::GenerationProvider::localAudio)
            {
                const auto selection = selectedClip ? selectedClip(false) : GenerateWindow::Selection{};
                const auto name = selection.clipId.isNotEmpty() ? "Fit to clip" : "Review fit";
                if (fitPart.getButtonText() != name) refresh();
            }
            if (attach.isVisible()) attach.setEnabled(selectedTake() && selectedClip && selectedClip(false).canHostTake);
        }
        if (audioAttached && !transport.isPlaying())
            stopAudition();
        if (previewingOrigin && !originPlayer.playing())
        {
            const bool failed = originPlayer.failed();
            stopAuditions();
            if (failed) message("The audio output changed. Start the audition again.");
        }
    }
    void attachScore(String value, std::optional<lyria::PartScoreSource> linked = {})
    {
        draftGuide = value.trim().substring(0, lyria::maxScoreCharacters);
        draftPartScore = draftGuide.isNotEmpty() ? std::move(linked) : std::nullopt;
        syncGuideButton();
        message(draftGuide.isEmpty() ? "Score guide removed from the brief."
                                     : "Score guide attached to the brief.");
    }
    void draftHarmonyFromMidi(const String& track, const String& clip, const String& section)
    {
        if (rhythmScan || harmonyScanning) { message("Finish the current guide analysis."); return; }
        if (guideWindow && guideWindow->isVisible()) { guideWindow->toFront(true); return; }
        const auto revision = ++harmonyRevision;
        harmonyScanning = true;
        message("Reading written MIDI voicings...");
        if (!Thread::launch([safe = SafePointer<GeneratePanel>(this), snapshot = song, track, clip, section, revision] {
            lyria::HarmonyGuide guide;
            auto result = Result::ok();
            try { result = lyria::harmonyGuide(snapshot, track, clip, section, guide); }
            catch (const std::exception&) { result = Result::fail("Could not read the MIDI harmony."); }
            MessageManager::callAsync([safe, revision, result, guide = std::move(guide)]() mutable {
                if (!safe || safe->harmonyRevision != revision) return;
                safe->harmonyScanning = false;
                if (result.failed()) safe->message(result.getErrorMessage());
                else safe->editHarmony(std::move(guide));
            });
        }))
        {
            harmonyScanning = false;
            message("Could not start harmony analysis.");
        }
    }
    void editHarmony(lyria::HarmonyGuide guide)
    {
        if (rhythmScan || harmonyScanning) { message("Finish the current guide analysis."); return; }
        if (guideWindow && guideWindow->isVisible()) { guideWindow->toFront(true); return; }
        const auto context = guide.evidence.isObject() ? "From " + guide.evidence["scope"].toString() : String("Producer harmony");
        const auto text = guide.text;
        guideWindow = std::make_unique<ScoreGuideWindow>(*this, text, context, draftHarmony.text.isNotEmpty(),
            [safe = SafePointer<GeneratePanel>(this), guide = std::move(guide)](String value) mutable {
                if (!safe) return;
                guide.text = value.trim().substring(0, lyria::maxHarmonyCharacters);
                safe->draftHarmony = guide.text.isEmpty() ? lyria::HarmonyGuide{} : std::move(guide);
                safe->message(safe->draftHarmony.text.isEmpty() ? "Harmony guide removed from the brief."
                                                               : "Harmony guide attached to the brief.");
            }, GuideKind::harmony);
    }
    void reviewPartScore(const String& trackId, const String& clipId)
    {
        if (!draftPart) { message("Choose an instrument part first."); return; }
        if (rhythmScan || harmonyScanning || partScoreScanning) { message("Finish the current guide analysis."); return; }
        if (guideWindow && guideWindow->isVisible()) { guideWindow->toFront(true); return; }
        Range<double> target;
        if (auto r = lyria::instrumentPartBounds(song, readBrief(), target, &*draftPart); r.failed())
        {
            message(r.getErrorMessage());
            return;
        }
        partScoreScanning = true;
        const auto revision = ++partScoreRevision;
        const auto context = "Written MIDI inside " + draftPart->timing.name;
        message("Reading the selected notes within the part's target...");
        if (!Thread::launch([safe = SafePointer<GeneratePanel>(this), snapshot = song, target, trackId, clipId, context, revision] {
            lyria::PartScoreDraft draft;
            auto result = Result::ok();
            try { result = lyria::partScoreGuide(snapshot, target, trackId, clipId, draft); }
            catch (const std::exception&) { result = Result::fail("Could not read the selected MIDI part score."); }
            MessageManager::callAsync([safe, revision, result, context, draft = std::move(draft)]() mutable {
                if (!safe || safe->partScoreRevision != revision) return;
                safe->partScoreScanning = false;
                if (result.failed()) { safe->message(result.getErrorMessage()); return; }
                auto inspected = safe->readBrief();
                inspected.scoreGuide = draft.text;
                inspected.partScore = draft.source;
                if (auto current = lyria::validatePartScore(safe->song, inspected); current.failed())
                {
                    safe->message(current.getErrorMessage());
                    return;
                }
                safe->editScore(draft.text, context, 0., std::move(draft.source));
            });
        }))
        {
            partScoreScanning = false;
            message("Could not start the local part score review.");
        }
    }
    void editScore(const String &candidate, const String &context, double scoreTempo = 0,
                  std::optional<lyria::PartScoreSource> linked = {})
    {
        if (rhythmScan)
        {
            message("Finish reviewing the rhythm guide before opening another guide.");
            return;
        }
        if (guideWindow && guideWindow->isVisible())
        {
            guideWindow->toFront(true);
            return;
        }
        guideWindow = std::make_unique<ScoreGuideWindow>(
            *this, candidate, context, draftGuide.isNotEmpty(),
            [safe = SafePointer<GeneratePanel>(this), scoreTempo, linked = std::move(linked)](String value) {
                if (safe)
                {
                    if (value.isNotEmpty() && scoreTempo > 0 && safe->draftCues.empty())
                        safe->pinnedBpm = scoreTempo;
                    safe->attachScore(std::move(value), linked);
                    safe->repaint();
                }
            });
    }
    void cancelRhythmScan()
    {
        if (rhythmScan) rhythmScan->store(true);
        rhythmScan.reset();
    }
    void rhythmMenu()
    {
        if (guideWindow && guideWindow->isVisible())
        {
            guideWindow->toFront(true);
            return;
        }
        if (rhythmScan)
        {
            message(String::fromUTF8(u8"Measuring attacks and accents in the rhythm guide range…"));
            return;
        }
        PopupMenu menu, clips, loop;
        clips.addItem(1, "First bar");
        clips.addItem(2, "First two bars");
        loop.addItem(3, "First bar");
        loop.addItem(4, "First two bars");
        menu.addSubMenu("From selected audio", clips, selectedRhythmClips && !selectedRhythmClips().empty());
        menu.addSubMenu("From loop audio", loop);
        menu.addSeparator();
        menu.addItem(5, draftRhythm.text.isEmpty() ? String::fromUTF8(u8"Write rhythm guide…") : String::fromUTF8(u8"Edit attached rhythm guide…"));
        menu.showMenuAsync(PopupMenu::Options().withTargetComponent(&rhythmButton),
                           [safe = SafePointer<GeneratePanel>(this)](int choice)
        {
            if (!safe || choice <= 0) return;
            if (choice == 5) safe->editRhythm(safe->draftRhythm);
            else safe->draftRhythmFromAudio(choice >= 3, choice == 2 || choice == 4 ? 2 : 1);
        });
    }
    void draftRhythmFromAudio(bool loop, int bars)
    {
        const auto clips = !loop && selectedRhythmClips ? selectedRhythmClips() : lyria::AudioClipSelection{};
        if (!loop && clips.empty())
        {
            message("Select audio clips in the arrangement first.");
            return;
        }
        auto cancel = std::make_shared<std::atomic<bool>>(false);
        rhythmScan = cancel;
        message(String::fromUTF8(u8"Measuring attacks and accents in the rhythm guide range…"));
        if (!Thread::launch([safe = SafePointer<GeneratePanel>(this), snapshot = song, clips, loop, bars, cancel]
        {
            lyria::RhythmGuide guide;
            auto result = Result::ok();
            try
            {
                result = lyria::captureRhythmGuide(snapshot, clips, loop, bars, guide,
                                                  [cancel] { return cancel->load(); });
            }
            catch (const std::exception &)
            {
                result = Result::fail("The local rhythm analysis could not be completed.");
            }
            MessageManager::callAsync([safe, cancel, result, guide = std::move(guide)]() mutable
            {
                if (!safe || cancel->load() || safe->rhythmScan != cancel) return;
                safe->rhythmScan.reset();
                if (result.failed()) safe->message(result.getErrorMessage());
                else
                {
                    safe->message("Review the measured rhythm before attaching it to the brief.");
                    safe->editRhythm(std::move(guide));
                }
            });
        }))
        {
            cancelRhythmScan();
            message("Could not start local rhythm analysis.");
        }
    }
    void editRhythm(lyria::RhythmGuide candidate)
    {
        const auto text = candidate.text;
        const auto context = lyria::rhythmReviewContext(candidate);
        guideWindow = std::make_unique<ScoreGuideWindow>(
            *this, text, context, draftRhythm.text.isNotEmpty(),
            [safe = SafePointer<GeneratePanel>(this), candidate = std::move(candidate)](String value) mutable
            {
                if (!safe) return;
                candidate.text = value.trim().substring(0, lyria::maxRhythmCharacters);
                safe->draftRhythm = candidate.text.isEmpty() ? lyria::RhythmGuide{} : std::move(candidate);
                safe->rhythmButton.active = safe->draftRhythm.text.isNotEmpty();
                safe->rhythmButton.repaint();
                safe->message(safe->rhythmButton.active ? "Rhythm guide attached to the brief."
                                                       : "Rhythm guide removed from the brief.");
            }, GuideKind::rhythm);
    }
    bool usingStableAudio() const { return provider == lyria::GenerationProvider::stableAudio; }
    bool oneShot() const { return usingStableAudio() && sampleKind.getSelectedId() == 2; }
    String credentialName() const { return usingStableAudio() ? "Stability AI" : "Google AI Studio"; }

    String audioReferenceLabel() const
    {
        return draftAudioReference && draftAudioReference->label.isNotEmpty() ? draftAudioReference->label
                                                                               : String("Collected WAV");
    }
    void audioReferenceMenu()
    {
        if (!usingStableAudio() || !canAttachAudioReference() || preparingAudioReference) return;
        PopupMenu menu;
        if (draftAudioReference)
        {
            menu.addSectionHeader(audioReferenceLabel() + " / " + String(draftAudioReference->seconds, 3) + " s");
            menu.addItem(3, previewingOrigin ? "Stop audio reference" : "Audition audio reference");
            menu.addItem(4, "Variation amount (" + String(draftAudioReference->strength * 100., 1) + "%)...");
            menu.addItem(5, "Remove audio reference");
            menu.addSeparator();
        }
        if (prepareAudioReference)
        {
            menu.addItem(1, "Prepare selected clip");
            menu.addItem(2, "Prepare track loop");
            menu.addItem(6, "Prepare loop inside selected clip");
        }
        menu.showMenuAsync(PopupMenu::Options().withTargetComponent(&audioReferenceButton),
            [safe = SafePointer<GeneratePanel>(this)](int choice) {
                if (!safe || !safe->usingStableAudio() || !safe->canAttachAudioReference()) return;
                if ((choice == 1 || choice == 2 || choice == 6) && safe->prepareAudioReference)
                {
                    using Scope = GenerateWindow::AudioReferenceScope;
                    safe->prepareAudioReference(choice == 6 ? Scope::clipLoop : choice == 2 ? Scope::trackLoop : Scope::clip);
                }
                else if (choice == 3 && safe->draftAudioReference)
                {
                    if (safe->previewingOrigin) safe->stopAuditions();
                    else safe->auditionAudioReference();
                }
                else if (choice == 4 && safe->draftAudioReference) safe->editVariationAmount();
                else if (choice == 5 && safe->draftAudioReference)
                {
                    safe->stopAuditions();
                    safe->draftAudioReference.reset();
                    if (!safe->draftPart && !safe->oneShot())
                        safe->length.setText("Choose target", dontSendNotification);
                    safe->updateProviderControls();
                    safe->message("Removed the reference from this brief.");
                }
            });
    }
    void editVariationAmount()
    {
        const auto reference = *draftAudioReference;
        auto* dialog = new AlertWindow("Variation amount",
            "Lower values follow the reference more closely. Higher values give the prompt more freedom.",
            MessageBoxIconType::NoIcon, this);
        dialog->addTextEditor("strength", String(reference.strength * 100., 1), "Variation amount (%)");
        dialog->addButton("Apply amount", 1, KeyPress(KeyPress::returnKey));
        dialog->addButton("Cancel", 0, KeyPress(KeyPress::escapeKey));
        dialog->enterModalState(true, ModalCallbackFunction::create(
            [safe = SafePointer<GeneratePanel>(this), form = SafePointer<AlertWindow>(dialog), reference](int accepted) {
                if (!safe || !form || !accepted || !safe->canAttachAudioReference() || !safe->draftAudioReference ||
                    reference.relativePath != safe->draftAudioReference->relativePath) return;
                const auto text = form->getTextEditorContents("strength").trim();
                const auto amount = text.getDoubleValue();
                if (!text.containsAnyOf("0123456789") || !text.containsOnly("0123456789.") ||
                    text.indexOfChar('.') != text.lastIndexOfChar('.') || !std::isfinite(amount) || amount > 100.)
                {
                    safe->message("Enter a variation amount from 0 to 100 percent.");
                    return;
                }
                safe->draftAudioReference->strength = amount / 100.;
                safe->updateProviderControls();
                safe->message("Variation amount " + String(amount, 1) + "%.");
            }), true);
    }
    void auditionAudioReference()
    {
        stopAuditions();
        const auto revision = originPreviewRevision;
        message("Checking the collected WAV...");
        if (!Thread::launch([safe = SafePointer<GeneratePanel>(this), project = folder,
                             reference = *draftAudioReference, revision] {
            RenderReport report;
            auto result = lyria::resolveAudioReference(project, reference, report.file);
            if (result.wasOk())
            {
                WavAudioFormat format;
                auto input = report.file.createInputStream();
                std::unique_ptr<AudioFormatReader> reader(input ? format.createReaderFor(input.release(), true) : nullptr);
                if (!reader) result = Result::fail("The collected WAV cannot be auditioned.");
                else
                {
                    report.sampleRate = reader->sampleRate;
                    report.frames = reader->lengthInSamples;
                    report.channels = int(reader->numChannels);
                    report.fileBytes = report.file.getSize();
                    report.modifiedMillis = report.file.getLastModificationTime().toMilliseconds();
                }
            }
            MessageManager::callAsync([safe, revision, report, result] {
                if (!safe || !safe->isShowing() || safe->originPreviewRevision != revision) return;
                if (result.failed()) { safe->message(result.getErrorMessage()); return; }
                if (safe->beginPreview && !safe->beginPreview())
                {
                    safe->message("Finish recording before auditioning the reference.");
                    return;
                }
                const auto end = report.frames / report.sampleRate;
                if (auto played = safe->originPlayer.start(report, {0., end, 0., false}, true); played.failed())
                {
                    safe->message(played.getErrorMessage());
                    return;
                }
                safe->previewingOrigin = true;
                safe->audition.setButtonText("Stop reference");
                safe->audition.setEnabled(true);
                safe->audition.glyph = ui::Icon::stop;
                safe->audition.repaint();
                safe->message("Auditioning " + safe->audioReferenceLabel() + ".");
            });
        })) message("Could not start the local audio audition.");
    }

    void updateProviderControls()
    {
        const auto stable = usingStableAudio();
        const auto shot = oneShot();
        if ((length.getItemId(0) == 1) != shot)
        {
            const auto currentLength = length.getText();
            length.clear(dontSendNotification);
            if (shot)
                for (int seconds : {1, 2, 3, 5, 10, 15})
                    length.addItem(String(seconds) + (seconds == 1 ? " second" : " seconds"), seconds);
            else
                for (int seconds : {30, 60, 90, 120, 180})
                    length.addItem(String(seconds) + " seconds", seconds);
            length.setText(currentLength, dontSendNotification);
        }
        apiKey.setTitle(credentialName() + " API key");
        apiKey.setTextToShowWhenEmpty("Paste your " + credentialName() + " key", ui::quiet);
        voice.setVisible(!stable);
        lyrics.setVisible(!stable);
        lyrics.setEnabled(!stable && voice.getSelectedId() == 2);
        imagesButton.setVisible(!stable);
        audioReferenceButton.setVisible(stable && (prepareAudioReference || draftAudioReference));
        audioReferenceButton.active = stable && draftAudioReference.has_value();
        audioReferenceSummary.setVisible(stable && draftAudioReference.has_value());
        if (draftAudioReference)
        {
            const auto summary = audioReferenceLabel() + " / " + String(draftAudioReference->seconds, 2) + " s / " +
                String(draftAudioReference->strength * 100., 1) + "%";
            audioReferenceSummary.setText(summary, dontSendNotification);
            audioReferenceSummary.setTooltip(summary);
        }
        audioReferenceButton.setTooltip(draftAudioReference
            ? audioReferenceLabel() + ". Review the WAV and change the variation amount."
            : "Prepare the selected audio or MIDI clip, or a track loop, as an audio reference.");
        generate.setButtonText(stable && draftAudioReference ? "Generate variation" : "Generate");
        generate.setTooltip(stable && draftAudioReference
            ? "Send the collected audio reference and the brief to Stability AI."
            : "Submit this brief to the selected provider.");
        sampleKind.setVisible(stable);
        recover.setVisible(stable);
        instrumentPart.setVisible(stable && !shot);
        const auto canGuide = !shot && (!stable || draftPart.has_value());
        fromClip.setVisible(canGuide);
        rhythmButton.setVisible(canGuide);
        syncGuideButton();
        resized();
        refresh();
        repaint();
    }

    void changeProvider(lyria::GenerationProvider next)
    {
        if (provider == next || waiting || credentialBusy || next == lyria::GenerationProvider::localAudio) return;
        const size_t old = usingStableAudio() ? 1 : 0;
        providerDrafts[old] = readBrief();
        draftTempoPins[old] = pinnedBpm;
        credentials[old] = {apiKey.getText(), rememberedKey, remember.getToggleState()};
        partWindow.reset();
        provider = next;
        const size_t current = usingStableAudio() ? 1 : 0;
        generationMode.setSelectedId(int(current) + 1, dontSendNotification);
        const auto& access = credentials[current];
        apiKey.setText(access.entered, false);
        rememberedKey = access.saved;
        remember.setToggleState(access.remember, dontSendNotification);
        auto draft = providerDrafts[current].value_or(lyria::Brief{});
        draft.provider = provider;
        if (draft.title.isEmpty()) draft.title = usingStableAudio() ? "Untitled sample" : "Untitled take";
        loadBrief(draft);
        pinnedBpm = draftTempoPins[current];
        repaint();
        message(usingStableAudio() ? "Choose a project range for a part, or select One-shot sample. Stability AI may charge when you Generate."
                                   : "Write a full song brief. Google AI Studio may charge when you Generate.");
    }

    void setBrief(const lyria::Brief& brief)
    {
        if (brief.provider == lyria::GenerationProvider::localAudio) return;
        auto draft = brief;
        const auto legacyPart = draft.instrumentPart && draft.provider == lyria::GenerationProvider::lyria;
        if (draft.instrumentPart) draft.provider = lyria::GenerationProvider::stableAudio;
        changeProvider(draft.provider);
        if (draft.provider != provider) return;
        loadBrief(draft);
        if (legacyPart)
            message("This instrument brief is open in Stable Audio. Review its loop or section before generating.");
    }

    void loadBrief(const lyria::Brief &b)
    {
        closeGuide();
        cueBindings = {};
        draftGuide=b.scoreGuide;
        draftPartScore = b.partScore;
        draftRhythm = b.rhythmGuide;
        draftHarmony = b.harmonyGuide;
        rhythmButton.active = draftRhythm.text.isNotEmpty();
        rhythmButton.repaint();
        pinnedSection=b.section;
        draftPart = b.instrumentPart;
        draftCues = b.arrangement;
        draftImages = b.images;
        draftAlternate = b.alternate;
        draftAudioReference = usingStableAudio() ? b.audioReference : std::nullopt;
        updateImagesButton();
        pinnedBpm=b.bpm;
        title.setText(b.title, false);
        direction.setText(b.direction, false);
        lyrics.setText(b.lyrics, false);
        key.setText(b.key, false);
        sampleKind.setSelectedId(b.instrumentSource == lyria::InstrumentSource::oneShot ? 2 : 1, dontSendNotification);
        if (usingStableAudio() && !oneShot() && (!draftAudioReference || draftPart))
            length.setText(draftPart ? String(draftPart->timing.seconds, 2) + " seconds" : "Choose target", dontSendNotification);
        else
            length.setText(String(b.seconds) + " seconds", dontSendNotification);
        voice.setSelectedId(b.instrumental || draftPart ? 1 : 2, dontSendNotification);
        outputFormat.setSelectedId(b.outputFormat == lyria::OutputFormat::mp3 ? 2 : 1, dontSendNotification);
        updateProviderControls();
        message(draftImages.empty() ? "Edit the brief, then generate a new take. Each generation is independent."
                                    : "Recalled the brief and its images. Review the images or generate a new take.");
    }
    void updateImagesButton()
    {
        imagesButton.setButtonText(draftImages.empty() ? "Images..." : "Images (" + String(int(draftImages.size())) + ")");
        imagesButton.active = !draftImages.empty();
        imagesButton.repaint();
    }
    void draftSectionAlternate(const lyria::Take& original, const String& sectionId)
    {
        lyria::Brief alternate;
        if (auto result = lyria::draftSectionAlternate(song, original, sectionId, alternate); result.failed())
        {
            message(result.getErrorMessage());
            return;
        }
        stopAuditions();
        setBrief(alternate);
        direction.grabKeyboardFocus();
        message("Section alternate drafted. Edit the brief, then Generate a fresh performance.");
    }
    void showAlternateParent(const lyria::AlternateOrigin& origin)
    {
        const auto found = std::find_if(takes.begin(), takes.end(), [&](const auto& item) {
            return item.directory.getFileName() == origin.takeId && item.requestId == origin.requestId;
        });
        if (found == takes.end()) { message("The original parent take is unavailable in this project."); return; }
        const auto directory = found->directory;
        revealTake(directory);
        message("Selected parent take " + origin.title);
    }
    void previewAlternateParent(lyria::AlternateOrigin origin)
    {
        stopAuditions();
        const auto revision = originPreviewRevision;
        message("Checking the saved parent audio...");
        const bool started = Thread::launch([safe = SafePointer<GeneratePanel>(this), project = folder,
                                              origin = std::move(origin), revision] {
            lyria::Take take;
            lyria::TakeExcerpt excerpt;
            const auto result = lyria::readAlternateParent(project, origin, take, excerpt);
            MessageManager::callAsync([safe, revision, take = std::move(take), excerpt, result, title = origin.title] {
                if (!safe || safe->originPreviewRevision != revision) return;
                if (result.failed()) { safe->message(result.getErrorMessage()); return; }
                if (safe->beginPreview && !safe->beginPreview())
                {
                    safe->message("Finish recording before auditioning a parent cue.");
                    return;
                }
                const auto& source = excerpt.source;
                RenderReport report;
                report.file = take.audio;
                report.sampleRate = source.sampleRate;
                report.frames = source.frames;
                report.channels = source.channels;
                report.fileBytes = source.bytes;
                report.modifiedMillis = source.modified.toMilliseconds();
                const double first = excerpt.frames.getStart() / source.sampleRate;
                const double end = excerpt.frames.getEnd() / source.sampleRate;
                if (auto play = safe->originPlayer.start(report, {first, end, first, false}, true); play.failed())
                {
                    safe->message(play.getErrorMessage());
                    return;
                }
                safe->previewingOrigin = true;
                safe->audition.setButtonText("Stop parent");
                safe->audition.glyph = ui::Icon::stop;
                safe->audition.repaint();
                safe->message("Parent cue  " + title + "  /  " + reference::timeText(first) + String::fromUTF8(u8"–") + reference::timeText(end));
            });
        });
        if (!started) message("Could not start the parent audio check.");
    }
    void editImages()
    {
        if (imageWindow && imageWindow->isVisible())
        {
            imageWindow->toFront(true);
            return;
        }
        imageWindow = std::make_unique<LyriaImageWindow>(*this, folder, draftImages,
            [safe = SafePointer<GeneratePanel>(this)](std::vector<lyria::ImageReference> images) {
                if (!safe) return;
                safe->draftImages = std::move(images);
                safe->updateImagesButton();
                if (safe->imageWindow) safe->imageWindow->setVisible(false);
                safe->message(safe->draftImages.empty() ? "Image references removed from the brief."
                    : "Image references attached. They will be sent when you generate.");
            });
    }
    void previewTake()
    {
        auto *t = selectedTake();
        if (!t)
            return;
        stopAuditions();
        if (beginPreview && !beginPreview())
        {
            message("Finish recording before auditioning a take.");
            return;
        }
        if (!devices.getCurrentAudioDevice())
        {
            message("Select an output in Audio and MIDI settings to audition this take.");
            return;
        }
        std::unique_ptr<AudioFormatReader> reader(formats.createReaderFor(t->audio));
        if (!reader)
        {
            message("Could not read the selected take.");
            return;
        }
        auto rate = reader->sampleRate;
        source = std::make_unique<AudioFormatReaderSource>(reader.release(), true);
        if (!readAhead.isThreadRunning() && !readAhead.startThread())
        {
            source.reset();
            message("Could not start the audition reader.");
            return;
        }
        transport.setSource(source.get(), 32768, &readAhead, rate);
        player.setSource(&transport);
        attachMonitorSource(devices, &player);
        audioAttached = true;
        transport.setPosition(0.);
        transport.start();
        audition.glyph = ui::Icon::stop;
        audition.setButtonText("Stop");
        audition.repaint();
    }
    void layerTakes()
    {
        if (!onPlaceTakeLayers || placingTakeLayers) return;
        std::vector<lyria::Take> layers;
        const auto selection = takesList.getSelectedRows();
        for (int i = 0; i < selection.size(); ++i)
        {
            const auto row = selection[i];
            if (isPositiveAndBelow(row, int(visibleRows.size())))
                layers.push_back(takes[visibleRows[size_t(row)]]);
        }
        if (layers.size() < 2) return;
        const auto count = int(layers.size());
        stopAuditions();
        placingTakeLayers = true;
        refresh();
        const auto placed = [safe = SafePointer<GeneratePanel>(this), count](Result result) {
            if (!safe) return;
            safe->placingTakeLayers = false;
            safe->refresh();
            safe->message(result.wasOk() ? "Added " + String(count) + " aligned tracks at the captured playhead."
                                         : result.getErrorMessage());
        };
        if (auto started = onPlaceTakeLayers(std::move(layers), placed); started.failed()) placed(started);
        else message("Checking the selected audio before placing the layers...");
    }
    void placeTake(GenerateWindow::Destination destination)
    {
        const auto *selected = selectedTake();
        if (!selected || !onPlace)
            return;
        stopAuditions();
        awaitingExcerpt = false;
        auto result = onPlace(*selected, destination);
        if (result.failed())
        {
            message(result.getErrorMessage());
            return;
        }
        switch (destination)
        {
        case GenerateWindow::Destination::levelTrack:
            message("Added the original take on a new track. Review its level preview in Studio.");break;
        case GenerateWindow::Destination::stereoTrack:
            message("Added a new track with editable Parallax stereo generation.");break;
        case GenerateWindow::Destination::measureQuality:
            message("Checking sample peaks, true peaks and PCM rail runs in the original take.");
            break;
        case GenerateWindow::Destination::takeLane:
            message("Take lanes opened for the selected clip.");
            break;
        case GenerateWindow::Destination::selectedClip:
            message("Source replaced with clip gain and fades retained. Undo restores the earlier source.");
            break;
        case GenerateWindow::Destination::loop:
            message("New track placed at Loop In.");
            break;
        case GenerateWindow::Destination::sampler: message("Opened the take in the slice editor.");break;
        case GenerateWindow::Destination::chromaticSampler: message("Opened the take for chromatic sampling.");break;
        case GenerateWindow::Destination::fitLoop:
        case GenerateWindow::Destination::fitMatchedSection:
        case GenerateWindow::Destination::fitSection:
        case GenerateWindow::Destination::fitSongRange:
            message("Preparing the fitted take on a new track.");
            break;
        case GenerateWindow::Destination::fitInstrumentPart:
            message("Preparing the full instrument part in a new editable track.");
            break;
        case GenerateWindow::Destination::playhead:
            message("Original take added to the timeline on a new audio track at the playhead.");
            break;
        case GenerateWindow::Destination::selectedAudioTrack:
            message("Original take added to the selected audio track at the playhead.");
            break;
        }
    }
    void choosePlacedPartTake(const lyria::Take& visible, std::shared_ptr<const lyria::PlacedInstrumentFit> placed,
                              Component& anchor)
    {
        if (!excerptWindow || openPlacedPart != placed) return;
        const auto host = SafePointer<TakeExcerptEditor>(&excerptWindow->editor());
        std::vector<lyria::Take> choices;
        for (const auto& take : takes)
            if (take.audio != visible.audio && lyria::canTryPlacedInstrumentAlternate(*placed, take))
                choices.push_back(take);
        std::stable_partition(choices.begin(), choices.end(), [](const auto& take) { return take.shortlisted; });
        if (visible.audio != placed->reviewed.take.audio) choices.insert(choices.begin(), placed->reviewed.take);
        if (choices.empty())
        {
            host->note(visible.brief.provider == lyria::GenerationProvider::localAudio
                           ? "Import another take to try it in this clip."
                           : "No other saved take matches this instrument role.");
            return;
        }

        PopupMenu menu;
        menu.addSectionHeader("Saved performances for this instrument");
        for (size_t i = 0; i < choices.size(); ++i)
        {
            const auto& choice = choices[i];
            auto label = choice.brief.title;
            if (choice.outputCount > 1) label += " / " + String(choice.outputOrdinal);
            if (choice.audio == placed->reviewed.take.audio) label += " (placed fit)";
            else
            {
                label += "   " + choice.created.substring(0, 19).replaceCharacter('T', ' ');
                if (choice.shortlisted) label += " (shortlisted)";
                if (choice.rejected) label += " (rejected)";
            }
            menu.addItem(int(i) + 1, label);
        }
        menu.showMenuAsync(PopupMenu::Options().withTargetComponent(&anchor),
            [safe = SafePointer<GeneratePanel>(this), host, placed, choices = std::move(choices)](int id) {
                if (!safe || !host || safe->openPlacedPart != placed || !isPositiveAndBelow(id - 1, int(choices.size())) ||
                    !host->preparePartSourceChange()) return;
                auto take = std::move(choices[size_t(id - 1)]);
                if (take.audio == placed->reviewed.take.audio)
                {
                    int track = -1, clip = -1;
                    if (auto valid = lyria::validatePlacedInstrumentFit(safe->song, *placed, track, clip); valid.failed())
                        host->placementFinished(valid.getErrorMessage());
                    else safe->openPartReview(take, placed);
                    return;
                }
                if (!Thread::launch([safe, host, snapshot = safe->song, placed, take = std::move(take)] {
                    auto proof = std::make_shared<lyria::ComparedTake>();
                    auto result = Result::ok();
                    try { result = lyria::capturePlacedInstrumentAlternate(snapshot, *placed, take, *proof); }
                    catch (const std::exception&) { result = Result::fail("Could not read the saved instrument take."); }
                    MessageManager::callAsync([safe, host, placed, take, proof = std::move(proof), result]() mutable {
                        if (!safe || !host || !host->isShowing() || safe->openPlacedPart != placed) return;
                        if (result.failed()) { host->placementFinished(result.getErrorMessage()); return; }
                        int track = -1, clip = -1;
                        if (auto valid = lyria::validatePlacedInstrumentFit(safe->song, *placed, track, clip); valid.failed())
                        {
                            host->placementFinished(valid.getErrorMessage());
                            return;
                        }
                        if (!proof->filesMatch())
                        {
                            host->placementFinished("The saved instrument take changed. Choose it again.");
                            return;
                        }
                        safe->openPartReview(take, placed, std::move(proof));
                    });
                })) host->placementFinished("Could not start reading the saved instrument take.");
            });
    }
    void saveReviewedPart(const lyria::Take& take, const lyria::InstrumentPartTarget& target,
                          const lyria::TakeExcerpt& excerpt, const String& destination)
    {
        if (!excerptWindow) return;
        auto host = SafePointer<TakeExcerptEditor>(&excerptWindow->editor());
        auto* dialog = new AlertWindow("Save fit draft", "Resume these source and fit settings from the take library.",
                                       MessageBoxIconType::NoIcon, &excerptWindow->editor());
        dialog->addTextEditor("name", take.brief.title.substring(0, 73) + " fit", "Draft name");
        dialog->addButton("Save draft", 1, KeyPress(KeyPress::returnKey));
        dialog->addButton("Cancel", 0, KeyPress(KeyPress::escapeKey));
        dialog->enterModalState(true, ModalCallbackFunction::create(
            [safe = SafePointer<GeneratePanel>(this), form = SafePointer<AlertWindow>(dialog), host,
             review = lyria::ReviewedInstrumentPart{take, target, excerpt}, destination](int confirmed) {
                if (!confirmed || !safe || !form || !host) return;
                const auto name = form->getTextEditorContents("name");
                host->note("Saving the reviewed fit...");
                if (!Thread::launch([safe, host, snapshot = safe->song, review, name, destination] {
                    lyria::PartFitDraft saved;
                    auto result = Result::ok();
                    try { result = lyria::savePartFitDraft(snapshot, review, destination, name, saved); }
                    catch (const std::exception&) { result = Result::fail("Could not save the reviewed part fit."); }
                    MessageManager::callAsync([safe, host, result, name = saved.name] {
                        if (!safe) return;
                        const auto status = result.wasOk() ? "Saved fit draft " + name + "." : result.getErrorMessage();
                        safe->message(status);
                        if (host) host->note(status);
                    });
                })) host->note("Could not start saving the fit draft.");
            }), true);
        dialog->getTextEditor("name")->selectAll();
    }

    std::optional<lyria::PartFitClipRange> selectedPartFitClip() const
    {
        if (!selectedClip) return {};
        const auto clip = selectedClip(false);
        if (clip.trackId.isEmpty() || clip.clipId.isEmpty()) return {};
        return lyria::PartFitClipRange{clip.trackId, clip.clipId};
    }

    void showSavedPartFits(bool reuseFit)
    {
        auto drafts = lyria::partFitDrafts(folder);
        if (drafts.empty()) { message("There are no saved part fits in this project."); return; }
        PopupMenu menu;
        for (size_t i = 0; i < drafts.size(); ++i)
        {
            const auto& draft = drafts[i];
            menu.addItem(int(i + 1), draft.name + " / " + draft.created.formatted("%Y-%m-%d %H:%M"));
        }
        menu.showMenuAsync(PopupMenu::Options().withTargetComponent(&actions),
            [safe = SafePointer<GeneratePanel>(this), drafts = std::move(drafts), reuseFit](int choice) {
                if (!safe || !isPositiveAndBelow(choice - 1, int(drafts.size())) || safe->awaitingExcerpt) return;
                const auto revision = ++safe->partDraftOpenRevision;
                safe->message("Checking the source of the saved fit...");
                const auto file = drafts[size_t(choice - 1)].file;
                if (!Thread::launch([safe, snapshot = safe->song, file, revision, reuseFit, name = drafts[size_t(choice - 1)].name] {
                    lyria::ReviewedInstrumentPart restored;
                    lyria::ReusablePartFit source;
                    String track;
                    auto result = Result::ok();
                    try { result = reuseFit ? lyria::readPartFitForReuse(snapshot, file, source)
                                            : lyria::openPartFitDraft(snapshot, file, restored, track); }
                    catch (const std::exception&) { result = Result::fail("Could not reopen the saved part fit."); }
                    MessageManager::callAsync([safe, revision, result, restored = std::move(restored), track, reuseFit,
                                               source = std::move(source), name]() mutable {
                        if (!safe || !safe->isShowing() || safe->partDraftOpenRevision != revision) return;
                        if (result.failed()) { safe->message(result.getErrorMessage()); return; }
                        if (reuseFit) safe->chooseSavedFitReuseRange(std::move(source), name, revision);
                        else safe->openPartReview(restored.take, {}, {}, &restored, track);
                    });
                })) safe->message("Could not start opening the saved fit.");
            });
    }

    void chooseSavedFitReuseRange(lyria::ReusablePartFit source, const String& name, std::uint64_t revision,
                                  std::function<bool()> sourceCurrent = {})
    {
        if (sourceCurrent && !sourceCurrent()) { message("The original take changed. Reopen the saved audition."); return; }
        PopupMenu menu;
        menu.addSectionHeader("Fit " + name + " to");
        const auto role = lyria::reviewedFitRole(source.take.brief);
        if (!role) return;
        auto choices = TakeExcerptEditor::addPartRangeChoices(menu, song, *role, selectedPartFitClip());
        if (choices.empty()) { message("Choose a clip, loop or section from 1 to 300 seconds."); return; }
        menu.showMenuAsync(PopupMenu::Options().withTargetComponent(&actions),
            [safe = SafePointer<GeneratePanel>(this), revision, source = std::move(source), choices = std::move(choices),
             sourceCurrent](int pick) {
                if (!safe || !safe->isShowing() || safe->awaitingExcerpt || safe->partDraftOpenRevision != revision ||
                    !isPositiveAndBelow(pick - 1, int(choices.size()))) return;
                if (sourceCurrent && !sourceCurrent()) { safe->message("The original take changed. Reopen the saved audition."); return; }
                const auto& target = choices[size_t(pick - 1)];
                lyria::ReviewedInstrumentPart review;
                const auto kept = lyria::retargetPartFit(safe->song, source, target, true, review);
                if (kept.wasOk()) { safe->openPartReview(review.take, {}, {}, &review); return; }
                if (source.excerpt.fitAnchors.empty() || lyria::retargetPartFit(safe->song, source, target, false, review).failed())
                {
                    safe->message(kept.getErrorMessage());
                    return;
                }
                AlertWindow::showOkCancelBox(MessageBoxIconType::QuestionIcon, "Review without saved beat anchors?",
                    kept.getErrorMessage() + "\n\nUse the saved source range, pitch, clip level and fades at this destination.",
                    "Review without anchors", "Cancel", safe.getComponent(), ModalCallbackFunction::create(
                        [safe, revision, source, target, sourceCurrent](int choice) {
                            if (choice != 1 || !safe || !safe->isShowing() || safe->awaitingExcerpt ||
                                safe->partDraftOpenRevision != revision) return;
                            if (sourceCurrent && !sourceCurrent())
                            {
                                safe->message("The original take changed. Reopen the saved audition.");
                                return;
                            }
                            lyria::ReviewedInstrumentPart renewed;
                            const auto result = lyria::retargetPartFit(safe->song, source, target, false, renewed);
                            if (result.failed()) { safe->message(result.getErrorMessage()); return; }
                            safe->openPartReview(renewed.take, {}, {}, &renewed);
                        }));
            });
    }

    void chooseSavedPartFitPair()
    {
        auto drafts = std::make_shared<const std::vector<lyria::PartFitDraft>>(lyria::partFitDrafts(folder));
        if (drafts->size() < 2) { message("Save two part fits to compare them."); return; }
        StringArray names, trackIds{String{}}, tracks{"New audio track"};
        for (const auto& draft : *drafts) names.add(draft.name + " / " + draft.created.formatted("%Y-%m-%d %H:%M"));
        for (const auto& channel : song.tracks)
            if (channel.type == "audio" && !channel.freeze)
            {
                trackIds.add(channel.id);
                tracks.add(channel.name + (channel.mute ? " (muted)" : ""));
            }
        auto* dialog = new AlertWindow("Compare saved part fits", "Both fits play through the chosen track at the project mix levels.",
                                        MessageBoxIconType::NoIcon, this);
        dialog->addComboBox("partA", names, "Saved fit A");
        dialog->addComboBox("partB", names, "Saved fit B");
        dialog->addComboBox("destination", tracks, "Both fits through");
        auto* a = dialog->getComboBoxComponent("partA");
        auto* b = dialog->getComboBoxComponent("partB");
        auto* output = dialog->getComboBoxComponent("destination");
        a->setSelectedId(2, dontSendNotification);
        b->setSelectedId(1, dontSendNotification);
        output->setTextWhenNothingSelected("Choose a shared track");
        output->setSelectedId(0, dontSendNotification);
        dialog->addButton("Compare in mix", 1, KeyPress(KeyPress::returnKey));
        dialog->addButton("Cancel", 0, KeyPress(KeyPress::escapeKey));
        dialog->enterModalState(true, ModalCallbackFunction::create(
            [safe = SafePointer<GeneratePanel>(this), form = SafePointer<AlertWindow>(dialog), drafts, trackIds](int accepted) {
                if (!safe || !form || !accepted) return;
                const auto first = form->getComboBoxComponent("partA")->getSelectedId() - 1;
                const auto second = form->getComboBoxComponent("partB")->getSelectedId() - 1;
                const auto output = form->getComboBoxComponent("destination")->getSelectedId() - 1;
                if (!isPositiveAndBelow(first, int(drafts->size())) || !isPositiveAndBelow(second, int(drafts->size())) || first == second)
                {
                    safe->message("Choose two different saved fits.");
                    return;
                }
                if (!isPositiveAndBelow(output, trackIds.size()))
                {
                    safe->message("Choose a shared audio track for the comparison.");
                    return;
                }
                safe->stopAuditions();
                safe->message("Opening the saved fits for comparison...");
                auto current = [safe, revision = ++safe->partDraftCompareRevision] {
                    return safe && safe->partDraftCompareRevision == revision;
                };
                auto finished = [safe, current](String status) {
                    if (current()) safe->message(status.isEmpty() ? "The two saved fits are ready in Reference." : status);
                };
                const auto result = safe->onCompareSavedPartFits((*drafts)[size_t(first)].file, (*drafts)[size_t(second)].file,
                                                                  trackIds[output], current, finished);
                if (result.failed()) finished(result.getErrorMessage());
            }), true);
    }

    void openPartReview(const lyria::Take& take, std::shared_ptr<const lyria::PlacedInstrumentFit> placed = {},
                        std::shared_ptr<const lyria::ComparedTake> candidate = {},
                        const lyria::ReviewedInstrumentPart* restored = nullptr, const String& savedTrack = {})
    {
        const auto role = lyria::reviewedFitRole(take.brief);
        if (!role || !onPlaceReviewedPart) return;
        ++partDraftOpenRevision;
        if (awaitingExcerpt)
        {
            if (excerptWindow) excerptWindow->toFront(true);
            message("Wait for the reviewed excerpt to finish fitting.");
            return;
        }
        const bool imported = *role == lyria::InstrumentRole::importedAudio;
        auto saved = take.brief.instrumentPart.value_or(lyria::InstrumentPartTarget{*role});
        if (!take.brief.instrumentPart) saved.fitClip = selectedPartFitClip();
        lyria::InstrumentPartTarget target;
        lyria::ExcerptSource source;
        std::optional<TakeExcerptEditor::PlacedPartView> placedView;
        bool usingFallbackRange = false;
        if (placed)
        {
            const auto track = std::find_if(song.tracks.begin(), song.tracks.end(), [&](const auto& item) {
                return item.id == placed->trackId;
            });
            if (track == song.tracks.end()) { message("The fitted clip's track is no longer available."); return; }
            target = placed->reviewed.target;
            source = candidate ? candidate->source : placed->reviewed.excerpt.source;
            if (restored && (restored->excerpt.source.fileId != source.fileId || restored->excerpt.source.bytes != source.bytes ||
                             restored->excerpt.source.modified != source.modified))
            {
                message("The original audio changed while opening the saved fit.");
                return;
            }
            const auto level = placed->reviewed.excerpt.clipTrimDb.value_or(0.f);
            auto fades = placed->reviewed.excerpt.edgeFades;
            if (restored && fades && restored->excerpt.edgeFades) fades = restored->excerpt.edgeFades;
            placedView = TakeExcerptEditor::PlacedPartView{
                restored ? std::optional{restored->excerpt} : candidate ? std::nullopt : std::optional{placed->reviewed.excerpt}, track->name,
                [this, take, placed](Component& anchor) { choosePlacedPartTake(take, placed, anchor); },
                restored ? restored->excerpt.clipTrimDb.value_or(level) : level, placed->trimBypassed, fades};
        }
        else
        {
            const auto& range = restored ? restored->target : saved;
            if (auto r = lyria::refreshInstrumentPartFitTarget(song, range, target); r.failed())
            {
                if (restored || lyria::describeInstrumentPart(song, saved.role, lyria::InstrumentPartScope::loop, {}, target).failed())
                {
                    message(r.getErrorMessage());
                    return;
                }
                usingFallbackRange = true;
            }
            if (auto r = lyria::inspectExcerptSource(folder, take, source); r.failed())
            {
                message(r.getErrorMessage());
                return;
            }
            if (restored && (!(restored->target == target) || restored->excerpt.source.fileId != source.fileId ||
                             restored->excerpt.source.bytes != source.bytes || restored->excerpt.source.modified != source.modified))
            {
                message("The source or destination changed while opening the draft.");
                return;
            }
        }
        stopAuditions();
        closeExcerpt();
        std::function<Result(const lyria::TakeExcerpt&, std::function<bool()>, std::function<void(String)>, bool)> compare;
        std::optional<TakeExcerptEditor::PartAlternates> alternates;
        if (onCompareReviewedPart)
        {
            compare = [this, take, placed, candidate](const lyria::TakeExcerpt& excerpt, std::function<bool()> current,
                                          std::function<void(String)> complete, bool surroundingBars) {
                const auto& editor = excerptWindow->editor();
                return onCompareReviewedPart(take, editor.partProjectRange(), excerpt, std::move(current), std::move(complete), {},
                                             editor.partDestinationTrack(), placed, candidate, surroundingBars);
            };
            if (!placed) alternates = TakeExcerptEditor::PartAlternates{
                [this] {
                    if (!heldPart) return String{};
                    const auto& held = *heldPart;
                    const auto anchors = int(held.excerpt.fitAnchors.size());
                    const auto pitch = held.excerpt.pitchSemitones;
                    const auto trim = held.excerpt.clipTrimDb.value_or(0.f);
                    return held.take.brief.title + " / " + held.target.timing.name + " / " +
                           String(held.excerpt.frames.getLength() / held.excerpt.source.sampleRate, 3) + " s" +
                           (anchors == 0 ? String{} : " / " + String(anchors) + (anchors == 1 ? " anchor" : " anchors")) +
                           (pitch == 0. ? String{} : String(" / ") + (pitch > 0. ? "+" : "") + String(pitch, 3) + " st") +
                           (trim == 0.f ? String{} : " / " + lyria::cueTrimText(trim));
                },
                [this, take](const lyria::TakeExcerpt& excerpt) {
                    heldPart = lyria::ReviewedInstrumentPart{take, excerptWindow->editor().partProjectRange(), excerpt};
                    ++heldPartRevision;
                },
                [this, take](const lyria::TakeExcerpt& excerpt, std::function<bool()> current,
                                      std::function<void(String)> complete, bool surroundingBars) {
                    if (!heldPart) return Result::fail("Hold a reviewed range as A first.");
                    auto sameHold = [safe = SafePointer<GeneratePanel>(this), revision = heldPartRevision,
                                     current = std::move(current)] {
                        return safe && revision == safe->heldPartRevision && current();
                    };
                    const auto& editor = excerptWindow->editor();
                    return onCompareReviewedPart(take, editor.partProjectRange(), excerpt, std::move(sameHold), std::move(complete), heldPart,
                                                 editor.partDestinationTrack(), {}, {}, surroundingBars);
                },
                [this] {
                    heldPart.reset();
                    ++heldPartRevision;
                },
                [this, take](const lyria::TakeExcerpt& excerpt, const String& destination) {
                    saveReviewedPart(take, excerptWindow->editor().partProjectRange(), excerpt, destination);
                }
            };
        }
        auto editor = std::make_unique<TakeExcerptEditor>(song, take, source, devices,
            [this] { stopAudition(); return !beginPreview || beginPreview(); },
            [this, take, placed, candidate](const lyria::TakeExcerpt& excerpt, const String&) {
                const auto& editor = excerptWindow->editor();
                auto result = onPlaceReviewedPart(take, editor.partProjectRange(), excerpt, editor.partDestinationTrack(), placed, candidate);
                if (result.wasOk()) awaitingExcerpt = true;
                return result;
            }, std::nullopt, std::nullopt, std::nullopt, std::nullopt, std::function<void(Range<int64>)>{},
            target, std::move(compare), std::move(alternates), std::move(placedView));
        if (selectedClip)
            editor->setPartClipRangeReader([this] { return selectedPartFitClip(); });
        if (restored) editor->restorePartDraft(restored->excerpt, savedTrack);
        excerptWindow = std::make_unique<ExcerptWindow>(*this, std::move(editor),
            imported ? "Review imported audio fit" : "Review instrument part fit");
        openPlacedPart = std::move(placed);
        if (candidate) excerptWindow->editor().note("Trim or tune this take, then compare it with the placed fit in the mix.");
        else if (usingFallbackRange) excerptWindow->editor().note("Original range unavailable. Review the loop or choose another project range.");
    }
    void editTimelineExcerpt(const lyria::Take& take)
    {
        if (awaitingExcerpt || !playhead || !onPlaceTimelineExcerpt) return;
        lyria::ExcerptSource source;
        if (auto result = lyria::inspectExcerptSource(folder, take, source); result.failed())
        {
            message(result.getErrorMessage());
            return;
        }
        stopAuditions();
        closeExcerpt();
        const auto selected = selectedClip ? selectedClip(false) : GenerateWindow::Selection{};
        TakeExcerptEditor::TimelineTarget timelineTarget{playhead(), selected.canHostTimeline ? selected.trackId : String{},
            { }, { }};
        if (onCompareTimelineExcerpt)
            timelineTarget.compare = [this, take](const lyria::TakeExcerpt& excerpt, double beat, const String& trackId,
                                                   std::function<bool()> current, std::function<void(String)> done) {
                return onCompareTimelineExcerpt(take, excerpt, beat, trackId, std::move(current), std::move(done));
            };
        timelineTarget.place = [this, take](const lyria::TakeExcerpt& excerpt, double beat, const String& trackId) {
            if (awaitingExcerpt) return Result::fail("The excerpt has already been placed.");
            const auto result = onPlaceTimelineExcerpt(take, excerpt, beat, trackId);
            if (result.wasOk())
            {
                awaitingExcerpt = true;
                message("Placed the excerpt at its original speed.");
                MessageManager::callAsync([safe = SafePointer<GeneratePanel>(this), review = SafePointer<ExcerptWindow>(excerptWindow.get())] {
                    if (safe && review && safe->excerptWindow.get() == review.getComponent()) safe->closeExcerpt();
                });
            }
            return result;
        };
        auto editor = TakeExcerptEditor::makeTimelinePlacement(song, take, source, devices,
            [this] { stopAudition(); return !beginPreview || beginPreview(); }, std::move(timelineTarget));
        excerptWindow = std::make_unique<ExcerptWindow>(*this, std::move(editor), "Trim and place take");
    }
    void editExcerpt(const lyria::Take& take, const std::optional<GenerateWindow::Selection>& clip = {},
                     bool fitComp = false, const lyria::TakeExcerpt* compared = nullptr,
                     const lyria::ComparedTake* audited = nullptr,
                     GenerateWindow::ExcerptOrigin origin = GenerateWindow::ExcerptOrigin::reference)
    {
        lyria::ExcerptSource source;
        if (compared) source = compared->source;
        else if (auto result = lyria::inspectExcerptSource(folder, take, source); result.failed())
        {
            message(result.getErrorMessage());
            return;
        }
        stopAuditions();
        closeExcerpt();
        std::optional<TakeExcerptEditor::ClipTarget> host;
        if (clip)
            host = TakeExcerptEditor::ClipTarget{clip->name, clip->takeOffset,
                [this, take, original = *clip](const lyria::TakeExcerpt& excerpt, double localBeat) {
                    stopAudition();
                    return onPlaceClipExcerpt(take, excerpt, original, localBeat);
                }};
        if (fitComp && clip)
        {
            host->endBeat = clip->clipBeats;
            if (onCompareFittedClipExcerpt)
                host->compare = [this, take, original = *clip](const lyria::TakeExcerpt& excerpt, Range<double> beats,
                                                              std::function<bool()> current, std::function<void(String)> done) {
                    return onCompareFittedClipExcerpt(take, excerpt, original, beats, std::move(current), std::move(done));
                };
            host->fit = [this, take, original = *clip](const lyria::TakeExcerpt& excerpt, Range<double> beats) {
                stopAudition();
                auto result = onPlaceFittedClipExcerpt(take, excerpt, original, beats);
                if (result.wasOk())
                {
                    awaitingExcerpt = true;
                    message("Preparing the excerpt for the selected clip...");
                }
                return result;
            };
        }
        std::function<void(Range<int64>)> alternate;
        if (audited && compared && take.brief.provider == lyria::GenerationProvider::lyria)
            alternate = [this, choice = *audited](Range<int64> frames) { draftComparedAlternate(choice, frames); };
        auto editor = std::make_unique<TakeExcerptEditor>(song, take, source, devices,
            [this] {
                stopAudition();
                return !beginPreview || beginPreview();
            },
            [this, take](const lyria::TakeExcerpt& excerpt, const String& sectionId) {
                auto result = onPlaceExcerpt(take, excerpt, sectionId);
                if (result.wasOk())
                {
                    awaitingExcerpt = true;
                    message("Preparing the fitted excerpt on a new track.");
                }
                return result;
            }, std::move(host), std::nullopt, std::nullopt,
            compared ? std::optional<Range<int64>>{compared->frames} : std::nullopt, std::move(alternate));
        const auto name = origin == GenerateWindow::ExcerptOrigin::qualityReport ? "Review measured excerpt"
                         : compared ? "Review compared take" : clip ? "Add take excerpt" : "Fit take excerpt";
        excerptWindow = std::make_unique<ExcerptWindow>(*this, std::move(editor), name);
    }
    void draftComparedAlternate(const lyria::ComparedTake& choice, Range<int64> frames)
    {
        if (!excerptWindow || awaitingExcerpt) return;
        stopAuditions();
        auto host = SafePointer<TakeExcerptEditor>(&excerptWindow->editor());
        host->setComparedAlternatePending(true);
        host->note(String::fromUTF8(u8"Checking the saved source…"));
        Session storage;
        storage.folder = folder;
        const auto started = Thread::launch([safe = SafePointer<GeneratePanel>(this), host,
                                               storage = std::move(storage), choice, frames] {
            lyria::Brief draft;
            auto status = Result::ok();
            try { status = lyria::draftComparedExcerptAlternate(storage, choice, frames, draft); }
            catch (const std::exception&) { status = Result::fail("Could not read the saved take."); }
            MessageManager::callAsync([safe, host, choice, draft = std::move(draft), status] {
                if (!safe || !host) return;
                host->setComparedAlternatePending(false);
                if (!host->isShowing()) return;
                if (status.failed()) { host->note(status.getErrorMessage()); return; }
                if (!choice.filesMatch())
                {
                    host->note("The saved take changed. Reopen and review its source again.");
                    return;
                }
                safe->closeExcerpt();
                safe->setBrief(draft);
                safe->direction.grabKeyboardFocus();
                safe->message("Alternate drafted from the selected range. Edit the brief, then choose Generate.");
            });
        });
        if (!started)
        {
            host->setComparedAlternatePending(false);
            host->note("Could not start drafting the alternate.");
        }
    }
    void editTakeTriggers(const lyria::Take& take, bool pitched = false)
    {
        const auto review = pitched ? onReviewTakePitch : onReviewTakeTriggers;
        if (!review) return;
        lyria::ExcerptSource source;
        if (auto result = lyria::inspectExcerptSource(folder, take, source); result.failed())
        {
            message(result.getErrorMessage());
            return;
        }
        const auto start = playhead ? playhead() : song.songStart;
        if (!std::isfinite(start) || start < 0. || start >= ConductorMap(song).barStart(maxProjectBars))
        {
            message("Put the playhead inside the arrangement before reviewing the excerpt.");
            return;
        }
        stopAuditions();
        closeExcerpt();
        auto editor = TakeExcerptEditor::makeTriggerReview(song, take, source, devices,
            [this] { stopAudition(); return !beginPreview || beginPreview(); },
            {start, [review, take](const auto& excerpt, double beat) {
                return review(take, excerpt, beat);
            }, pitched});
        excerptWindow = std::make_unique<ExcerptWindow>(*this, std::move(editor),
            pitched ? "Choose pitched excerpt" : "Choose audio hits");
    }
    void editTakeGroove(const lyria::Take& take)
    {
        lyria::ExcerptSource source;
        if (auto result = lyria::inspectExcerptSource(folder, take, source); result.failed())
        {
            message(result.getErrorMessage());
            return;
        }
        lyria::TakeGrooveGrid grid;
        if (auto result = lyria::planTakeGrooveGrid(song, playhead ? playhead() : song.songStart, source, grid); result.failed())
        {
            message(result.getErrorMessage());
            return;
        }
        stopAuditions();
        closeExcerpt();
        auto editor = std::make_unique<TakeExcerptEditor>(song, take, source, devices,
            [this] {
                stopAudition();
                return !beginPreview || beginPreview();
            }, std::function<Result(const lyria::TakeExcerpt&, const String&)>{}, std::nullopt, std::nullopt,
            TakeExcerptEditor::GrooveTarget{grid, [this, take](const auto& excerpt, const auto& target) {
                return onCaptureTakeGroove(take, excerpt, target);
            }});
        excerptWindow = std::make_unique<ExcerptWindow>(*this, std::move(editor), "Choose a groove excerpt");
    }
    void editSectionCueFit(const lyria::Take& take)
    {
        lyria::CueWarpReview review;
        if (auto result = lyria::reviewSectionCues(song, take, review); result.failed())
        {
            message(result.getErrorMessage());
            return;
        }
        openCueReview(take, std::move(review));
    }
    void openCueReview(const lyria::Take& take, lyria::CueWarpReview review, const String& sectionId = {})
    {
        stopAuditions();
        closeExcerpt();
        const auto source = review.source;
        const bool revise = review.revision.has_value();
        const bool replaceSingle = review.replaceSingleCue;
        const bool alternate = review.alternateSourceSHA256.isNotEmpty();
        const auto base = revise ? std::optional<lyria::CueWarpReview>{review} : std::nullopt;
        auto submit = [this, take](const auto& draft, const auto& boundaries, int cue) {
            auto host = SafePointer<TakeExcerptEditor>(&excerptWindow->editor());
            auto result = onPlaceSectionCues(take, draft, boundaries, cue,
                [safe = SafePointer<GeneratePanel>(this), host](String status) {
                    if (safe)
                    {
                        safe->refreshLibraryIndex();
                        safe->updateLibrary();
                        safe->message(status);
                    }
                    if (host) host->placementFinished(status);
                });
            if (result.wasOk())
                message(draft.replaceSingleCue ? String::fromUTF8(u8"Preparing the cue replacement…") : cue >= 0 ? String::fromUTF8(u8"Preparing the selected cue…")
                                 : draft.revision ? String::fromUTF8(u8"Preparing the revised section warp…")
                                 : draft.separateClips ? String("Preparing the reviewed section clips...")
                                                  : String::fromUTF8(u8"Preparing one clip for the reviewed song sections…"));
            return result;
        };
        TakeExcerptEditor::CueTarget target{std::move(review),
            [submit, replaceSingle](const auto& draft, const auto& boundaries) {
                return submit(draft, boundaries, replaceSingle ? 0 : -1);
            }};
        target.initialSectionId = sectionId;
        if (!replaceSingle) target.placeCue = std::move(submit);
        if (revise && !replaceSingle && onCompareSectionCues)
            target.compare = [this, take](const auto& draft, const auto& boundaries, int cue, bool mix) {
                auto host = SafePointer<TakeExcerptEditor>(&excerptWindow->editor());
                return onCompareSectionCues(take, draft, boundaries, cue, mix,
                    [host] { return host != nullptr && host->isShowing(); },
                    [safe = SafePointer<GeneratePanel>(this), host](String status) {
                        if (safe) safe->message(status);
                        if (host) host->placementFinished(status);
                    });
            };
        if (onAuditionSectionCue)
            target.auditionMix = [this, take](const auto& draft, const auto& boundaries, int cue) {
                auto host = SafePointer<TakeExcerptEditor>(&excerptWindow->editor());
                return onAuditionSectionCue(take, draft, boundaries, cue,
                    [host] { return host && host->isShowing(); },
                    [safe = SafePointer<GeneratePanel>(this), host](String status) {
                        if (safe) safe->message(status);
                        if (host) host->placementFinished(status);
                    });
            };
        if (base)
        {
            target.chooseTake = [this, take, base = *base](Component& anchor, const lyria::CueWarpReview& settings) {
                auto review = base;
                review.cueOutputId = settings.cueOutputId;
                review.cueTargetTrackId = settings.cueTargetTrackId;
                review.cueEdgeFades = settings.cueEdgeFades;
                if (review.replaceSingleCue)
                {
                    review.pitchSemitones = settings.pitchSemitones;
                    review.clipTrimDb = settings.clipTrimDb;
                }
                chooseCueTake(take, review, anchor);
            };
            if (compareTakes)
                target.savedComparisons = [this, track = base->revision->trackId, clip = base->revision->clipId](Component& anchor) {
                    showCueHistory(anchor, track, clip, {});
                };
        }
        target.saveDraft = [this, take](const auto& draft, Component& anchor) { nameCueDraft(take, draft, anchor); };
        auto editor = std::make_unique<TakeExcerptEditor>(song, take, source, devices,
            [this] {
                stopAudition();
                return !beginPreview || beginPreview();
            }, std::function<Result(const lyria::TakeExcerpt&, const String&)>{}, std::nullopt, std::move(target));
        excerptWindow = std::make_unique<ExcerptWindow>(*this, std::move(editor),
            replaceSingle ? "Review replacement cue" :
                alternate ? "Review alternate take" : revise ? "Revise section fit" : "Fit take to song sections");
    }
    void cueHistoryMessage(Component& anchor, const String& text)
    {
        message(text);
        if (auto* cue = anchor.findParentComponentOfClass<TakeExcerptEditor>()) cue->note(text);
    }
    void nameCueDraft(const lyria::Take& take, const lyria::CueWarpReview& review, Component& anchor)
    {
        const bool replacement = review.replaceSingleCue;
        auto* dialog = new AlertWindow(replacement ? "Save replacement draft" : "Save cue draft",
                                       replacement ? "Keep these source frames, pitch, gain and fades for the placed cue."
                                                   : "Keep this timing, transpose and clip gain for later.",
                                       MessageBoxIconType::NoIcon, &anchor);
        dialog->addTextEditor("name", take.brief.title.substring(0, 80), "Name");
        dialog->getTextEditor("name")->setInputRestrictions(80);
        dialog->addButton("Save draft", 1, KeyPress(KeyPress::returnKey));
        dialog->addButton("Cancel", 0, KeyPress(KeyPress::escapeKey));
        dialog->enterModalState(true, ModalCallbackFunction::create(
            [safe = SafePointer<GeneratePanel>(this), form = SafePointer<AlertWindow>(dialog),
             target = SafePointer<Component>(&anchor), take, review](int accepted) {
                if (!accepted || !form || !safe || !target || !target->isShowing()) return;
                const auto name = form->getTextEditorContents("name");
                auto* host = target->findParentComponentOfClass<TakeExcerptEditor>();
                if (!host || !host->prepareCueOperation(String::fromUTF8(u8"Saving cue draft…"))) return;
                if (!Thread::launch([safe, host = SafePointer<TakeExcerptEditor>(host), session = safe->song, take, review, name] {
                    lyria::CueDraft saved;
                    auto result = Result::ok();
                    try { result = lyria::saveCueDraft(session, take, review, name, saved); }
                    catch (const std::exception&) { result = Result::fail("Could not save the cue draft."); }
                    MessageManager::callAsync([safe, host, saved = std::move(saved), result] {
                        if (!safe) return;
                        const auto status = result.wasOk() ? String::fromUTF8(u8"Saved cue draft “") + saved.name + String::fromUTF8(u8"”.") : result.getErrorMessage();
                        safe->message(status);
                        if (host) host->placementFinished(status);
                    });
                })) host->placementFinished("Could not start saving the cue draft.");
            }), true);
    }
    static String cueDraftMenuLabel(const lyria::CueDraft& draft)
    {
        return draft.name + "   " + draft.created.formatted("%d %b %H:%M:%S");
    }
    void showTakeComparisons(bool fitted)
    {
        struct Choice { File file; String title; Time created; };
        const auto revision = ++cueHistoryRevision;
        const auto safe = SafePointer<GeneratePanel>(this);
        message(fitted ? "Finding saved fit auditions..." : "Finding saved take comparisons...");
        if (!Thread::launch([safe, revision, fitted, project = folder] {
            std::vector<Choice> choices;
            String issue;
            try
            {
                if (fitted)
                {
                    for (const auto& saved : partFitAuditionArchive::library(project))
                        choices.push_back({saved.receipt, saved.sides[0].label.substring(0, 32) + " vs " +
                            saved.sides[1].label.substring(0, 32) + " / " + saved.destination.substring(0, 30), saved.saved});
                }
                else
                    for (const auto& saved : lyria::takeComparisons(project))
                        choices.push_back({saved.file, saved.title, saved.created});
            }
            catch (const std::exception&) { issue = "Could not read the saved comparisons."; }
            MessageManager::callAsync([safe, revision, fitted, choices = std::move(choices), issue]() mutable {
                if (!safe || !safe->isShowing() || safe->cueHistoryRevision != revision) return;
                if (issue.isNotEmpty() || choices.empty())
                {
                    safe->message(issue.isNotEmpty() ? issue : "Save a comparison in Reference first.");
                    return;
                }
                PopupMenu menu;
                menu.addSectionHeader(fitted ? "Saved fit auditions" : "Saved take comparisons");
                for (size_t i = 0; i < choices.size(); ++i)
                    menu.addItem(int(i + 1), choices[i].title + "   " + choices[i].created.formatted("%d %b %H:%M:%S"));
                menu.showMenuAsync(PopupMenu::Options().withTargetComponent(&safe->actions),
                    [safe, revision, choices = std::move(choices)](int id) {
                        if (!safe || !safe->isShowing() || safe->cueHistoryRevision != revision ||
                            !isPositiveAndBelow(id - 1, int(choices.size()))) return;
                        safe->stopAuditions();
                        if (auto r = safe->onOpenTakeComparison(choices[size_t(id - 1)].file); r.failed())
                            safe->message(r.getErrorMessage());
                    });
            });
        })) message("Could not start finding the saved comparisons.");
    }
    void showCueDrafts(Component& anchor, bool compare)
    {
        const auto revision = ++cueHistoryRevision;
        const auto target = SafePointer<Component>(&anchor);
        cueHistoryMessage(anchor, String::fromUTF8(u8"Finding saved cue drafts…"));
        if (!Thread::launch([safe = SafePointer<GeneratePanel>(this), target, revision, compare, project = folder] {
            std::vector<lyria::CueDraft> choices;
            String issue;
            try { choices = lyria::cueDrafts(project); }
            catch (const std::exception&) { issue = "Could not read the saved cue drafts."; }
            MessageManager::callAsync([safe, target, revision, compare, choices = std::move(choices), issue]() mutable {
                if (!safe || !target || !target->isShowing() || safe->cueHistoryRevision != revision) return;
                if (issue.isNotEmpty() || choices.size() < (compare ? 2U : 1U))
                {
                    safe->cueHistoryMessage(*target, issue.isNotEmpty() ? issue : compare
                        ? "Save two cue drafts for the same sections before comparing."
                        : "No saved cue drafts in this project.");
                    return;
                }
                PopupMenu menu;
                menu.addSectionHeader(compare ? "Choose draft A" : "Saved cue drafts");
                for (size_t i = 0; i < choices.size(); ++i)
                    menu.addItem(int(i + 1), cueDraftMenuLabel(choices[i]));
                menu.showMenuAsync(PopupMenu::Options().withTargetComponent(target.getComponent()),
                    [safe, target, revision, compare, choices = std::move(choices)](int id) mutable {
                        if (!safe || !target || safe->cueHistoryRevision != revision ||
                            !isPositiveAndBelow(id - 1, int(choices.size()))) return;
                        if (compare) safe->chooseCueDraftB(*target, revision, std::move(choices), id - 1);
                        else safe->openSavedCueDraft(*target, choices[size_t(id - 1)]);
                    });
            });
        })) cueHistoryMessage(anchor, "Could not start the cue draft lookup.");
    }
    void chooseCueDraftB(Component& anchor, std::uint64_t revision, std::vector<lyria::CueDraft> choices, int first)
    {
        PopupMenu menu;
        menu.addSectionHeader("Choose draft B");
        for (size_t i = 0; i < choices.size(); ++i)
            if (int(i) != first) menu.addItem(int(i + 1), cueDraftMenuLabel(choices[i]));
        const auto target = SafePointer<Component>(&anchor);
        menu.showMenuAsync(PopupMenu::Options().withTargetComponent(&anchor),
            [safe = SafePointer<GeneratePanel>(this), target, revision, choices = std::move(choices), first](int id) {
                if (!safe || !target || !target->isShowing() || safe->cueHistoryRevision != revision ||
                    !isPositiveAndBelow(id - 1, int(choices.size())) || id - 1 == first || !safe->onCompareCueDrafts) return;
                safe->chooseCueDraftScope(*target, revision, choices[size_t(first)].file, choices[size_t(id - 1)].file);
            });
    }
    void chooseCueDraftScope(Component& anchor, std::uint64_t revision, const File& first, const File& second)
    {
        const auto target = SafePointer<Component>(&anchor);
        cueHistoryMessage(anchor, String::fromUTF8(u8"Finding shared sections in the two cue drafts…"));
        if (!Thread::launch([safe = SafePointer<GeneratePanel>(this), target, revision, session = song, first, second] {
            std::vector<SavedCueDraftScope> scopes;
            auto result = Result::ok();
            try { result = savedCueDraftScopes(session, first, second, scopes); }
            catch (const std::exception&) { result = Result::fail("Could not read the saved cue drafts."); }
            MessageManager::callAsync([safe, target, revision, scopes = std::move(scopes), result, first, second]() mutable {
                if (!safe || !target || !target->isShowing() || safe->cueHistoryRevision != revision) return;
                if (result.failed()) { safe->cueHistoryMessage(*target, result.getErrorMessage()); return; }
                PopupMenu range;
                range.addSectionHeader("Choose comparison range");
                bool cueHeading = false;
                for (size_t i = 0; i < scopes.size(); ++i)
                {
                    if (!cueHeading && scopes[i].sectionId.isNotEmpty())
                    {
                        range.addSectionHeader("Shared named cues");
                        cueHeading = true;
                    }
                    range.addItem(int(i) + 1, scopes[i].name);
                }
                range.showMenuAsync(PopupMenu::Options().withTargetComponent(target.getComponent()),
                    [safe, target, revision, scopes = std::move(scopes), first, second](int choice) {
                        if (!safe || !target || !target->isShowing() || safe->cueHistoryRevision != revision ||
                            !isPositiveAndBelow(choice - 1, int(scopes.size())) || !safe->onCompareCueDrafts) return;
                        safe->stopAuditions();
                        safe->message(String::fromUTF8(u8"Preparing the saved cue drafts for comparison…"));
                        const auto prepared = safe->onCompareCueDrafts(first, second, scopes[size_t(choice - 1)].sectionId,
                            [safe, target, revision] {
                                return safe && target && target->isShowing() && safe->cueHistoryRevision == revision;
                            }, [safe](String status) { if (safe) safe->message(status); });
                        if (prepared.failed()) safe->message(prepared.getErrorMessage());
                    });
            });
        })) cueHistoryMessage(anchor, "Could not look up shared cue ranges.");
    }
    void openSavedCueDraft(Component& anchor, const lyria::CueDraft& draft)
    {
        const auto revision = ++cueHistoryRevision;
        const auto target = SafePointer<Component>(&anchor);
        cueHistoryMessage(anchor, String::fromUTF8(u8"Verifying the saved cue draft…"));
        if (!Thread::launch([safe = SafePointer<GeneratePanel>(this), target, revision, session = song, draft] {
            lyria::Take take;
            lyria::CueWarpReview review;
            auto result = Result::ok();
            try { result = lyria::openCueDraft(session, draft.file, take, review); }
            catch (const std::exception&) { result = Result::fail("Could not open the saved cue draft."); }
            MessageManager::callAsync([safe, target, revision, take = std::move(take), review = std::move(review),
                                       name = draft.name, result]() mutable {
                if (!safe || !target || !target->isShowing() || safe->cueHistoryRevision != revision) return;
                if (result.failed())
                {
                    safe->cueHistoryMessage(*target, result.getErrorMessage());
                    return;
                }
                safe->openCueReview(take, std::move(review));
                const auto status = String::fromUTF8(u8"Opened cue draft “") + name + String::fromUTF8(u8"”.");
                safe->excerptWindow->editor().note(status);
                safe->message(status);
            });
        })) cueHistoryMessage(anchor, "Could not start opening the cue draft.");
    }
    void showCueHistory(Component& anchor, String track, String clip, String source)
    {
        const auto revision = ++cueHistoryRevision;
        const auto target = SafePointer<Component>(&anchor);
        cueHistoryMessage(anchor, "Finding saved cue comparisons...");
        if (!Thread::launch([safe = SafePointer<GeneratePanel>(this), target, project = folder, track, clip, source, revision] {
            std::vector<SavedCueComparison> entries;
            String issue;
            try { entries = savedCueComparisons(project, track, clip, source); }
            catch (const std::exception&) { issue = "Could not read saved cue comparisons."; }
            MessageManager::callAsync([safe, target, entries = std::move(entries), revision, issue]() mutable {
                if (!safe || !target || !target->isShowing() || safe->cueHistoryRevision != revision) return;
                if (issue.isNotEmpty()) { safe->cueHistoryMessage(*target, issue); return; }
                if (entries.empty())
                {
                    safe->cueHistoryMessage(*target, "No saved cue comparisons for this source.");
                    return;
                }
                PopupMenu menu;
                menu.addSectionHeader("Saved cue comparisons");
                for (size_t i = 0; i < entries.size(); ++i)
                {
                    const auto& entry = entries[i];
                    const auto cue = entry.cueName.isEmpty() ? String("Entire fit") : entry.cueName;
                    const auto context = entry.context == AudioCompContext::mix ? "Full mix" : "Track with effects";
                    const auto draftFile = safe->folder.getChildFile(entry.draftSource);
                    const auto draft = std::find_if(safe->takes.begin(), safe->takes.end(), [&](const auto& take) {
                        return take.audio == draftFile;
                    });
                    const auto title = draft == safe->takes.end() ? String{} : " / " + draft->brief.title.substring(0, 38);
                    const auto versions = " / A " + lyria::cuePitchText(entry.currentPitchSemitones) + ", " +
                        lyria::cueTrimText(entry.currentTrimDb) + " / B " + lyria::cuePitchText(entry.draftPitchSemitones) +
                        ", " + lyria::cueTrimText(entry.draftTrimDb);
                    auto label = cue.substring(0, 40) + " / " + context + title + versions +
                                 "   " + entry.saved.formatted("%d %b %H:%M");
                    menu.addItem(int(i + 1), label);
                }
                menu.showMenuAsync(PopupMenu::Options().withTargetComponent(target.getComponent()),
                    [safe, target, entries = std::move(entries), revision](int id) {
                        if (safe && target && safe->cueHistoryRevision == revision && isPositiveAndBelow(id - 1, int(entries.size())))
                            safe->openSavedCueComparison(*target, entries[size_t(id - 1)]);
                    });
            });
        })) cueHistoryMessage(anchor, "Could not read saved cue comparisons.");
    }
    void openSavedCueComparison(Component& anchor, const SavedCueComparison& entry)
    {
        const auto revision = ++cueHistoryRevision;
        const auto target = SafePointer<Component>(&anchor);
        cueHistoryMessage(anchor, "Verifying the saved A/B audio...");
        if (!Thread::launch([safe = SafePointer<GeneratePanel>(this), target, project = folder, entry, revision] {
            File current, draft;
            auto result = Result::ok();
            try { result = reopenCueComparison(project, entry.receipt, current, draft); }
            catch (const std::exception&) { result = Result::fail("Could not read the saved A/B audio."); }
            MessageManager::callAsync([safe, target, current, draft, entry, result, revision] {
                if (!safe || !target || !target->isShowing() || safe->cueHistoryRevision != revision) return;
                if (result.failed()) { safe->cueHistoryMessage(*target, result.getErrorMessage()); return; }
                if (!safe->compareTakes) return;
                safe->stopAuditions();
                safe->compareTakes(current, draft, entry.context == AudioCompContext::mix);
                const auto cue = entry.cueName.isEmpty() ? String("entire fit") : entry.cueName;
                safe->cueHistoryMessage(*target, "Opened saved " + cue + " comparison for beats " +
                    String(entry.beats.getStart(), 3) + " to " + String(entry.beats.getEnd(), 3) + ". A " +
                    lyria::cuePitchText(entry.currentPitchSemitones) + ", " + lyria::cueTrimText(entry.currentTrimDb) +
                    " / B " + lyria::cuePitchText(entry.draftPitchSemitones) + ", " + lyria::cueTrimText(entry.draftTrimDb));
            });
        })) cueHistoryMessage(anchor, "Could not start the saved comparison check.");
    }
    void chooseCueTake(const lyria::Take& visible, const lyria::CueWarpReview& base, Component& anchor)
    {
        PopupMenu options;
        options.addSectionHeader(base.replaceSingleCue ? "Saved takes with this cue" : "Saved takes with the same song cues");
        std::vector<lyria::Take> choices;
        for (const auto& item : takes)
        {
            if (item.audio == visible.audio || !lyria::matchesCueVariant(base, item)) continue;
            choices.push_back(item);
        }
        std::stable_partition(choices.begin(), choices.end(), [](const auto& item) { return item.shortlisted; });
        for (size_t i = 0; i < choices.size(); ++i)
        {
            const auto& item = choices[i];
            auto label = item.brief.title;
            if (item.outputCount > 1) label += " / " + String(item.outputOrdinal);
            label += "   " + item.created.substring(0, 19).replaceCharacter('T', ' ');
            if (item.audio == base.revision->audio) label += " (current)";
            if (item.rejected) label += " (rejected)";
            if (item.shortlisted) label += " (shortlisted)";
            options.addItem(int(i + 1), label);
        }
        const auto host = SafePointer<TakeExcerptEditor>(&excerptWindow->editor());
        if (choices.empty())
        {
            if (host) host->note(base.replaceSingleCue ? "No other saved take has this named cue."
                                                       : "No other saved take has the same ordered song cues.");
            return;
        }
        options.showMenuAsync(PopupMenu::Options().withTargetComponent(&anchor),
            [safe = SafePointer<GeneratePanel>(this), host, base, choices = std::move(choices)](int id) {
                if (!safe || !host || !isPositiveAndBelow(id - 1, int(choices.size())) ||
                    !host->prepareCueOperation(String::fromUTF8(u8"Reading the saved performance…"))) return;
                auto candidate = choices[size_t(id - 1)];
                if (!Thread::launch([safe, host, session = safe->song, base, candidate = std::move(candidate)] {
                    lyria::CueWarpReview review;
                    auto result = Result::ok();
                    try { result = lyria::reviewCueVariant(session, base, candidate, review); }
                    catch (const std::exception&) { result = Result::fail("Could not read the alternate take."); }
                    MessageManager::callAsync([safe, host, candidate, review = std::move(review), result]() mutable {
                        if (!safe || !host || !host->isShowing()) return;
                        if (result.failed()) { host->placementFinished(result.getErrorMessage()); return; }
                        safe->openCueReview(candidate, std::move(review));
                    });
                })) host->placementFinished("Could not start the saved take review.");
            });
    }
    bool finishDraftEditors()
    {
        if (draftTransferring)
        {
            message("A portable draft is being processed.");
            return false;
        }
        if (rhythmScan || harmonyScanning || partScoreScanning)
        {
            message("Finish the local guide analysis before saving or loading a draft.");
            return false;
        }
        for (auto *window : std::initializer_list<DocumentWindow*>{guideWindow.get(), arrangementWindow.get(),
                                                                  cuePlacementWindow.get(), imageWindow.get()})
            if (window && window->isVisible())
            {
                window->toFront(true);
                message("Attach the review or close it before saving or loading a draft.");
                return false;
            }
        return true;
    }
    void draftMenu()
    {
        if (!finishDraftEditors()) return;
        auto saved = lyria::drafts(folder);
        PopupMenu menu, load, share;
        menu.addItem(1, "Save draft");
        menu.addItem(2, "Import draft...");
        if (onPlaceDraftCues)
            menu.addItem(3, "Place timed cues...", !draftPart && !draftCues.empty() && bool(playhead) && !waiting);
        menu.addItem(4, "Inspect request...");
        constexpr int firstDraft = 5;
        for (size_t i = 0; i < saved.size(); ++i)
        {
            const auto& item = saved[i];
            const auto name = item.brief.title.isEmpty() ? String("Untitled take") : item.brief.title;
            const auto label = name.replaceCharacters("\r\n\t", "   ").substring(0, 64) + "   " +
                item.created.formatted("%d %b %H:%M:%S") + "  " + item.file.getFileNameWithoutExtension().substring(0, 6);
            load.addItem(int(i + firstDraft), label);
            share.addItem(int(saved.size() + i + firstDraft), label);
        }
        menu.addSubMenu("Load draft", load, !saved.empty());
        menu.addSubMenu("Export draft...", share, !saved.empty());
        menu.showMenuAsync(PopupMenu::Options().withTargetComponent(&draftButton),
            [safe = SafePointer<GeneratePanel>(this), saved = std::move(saved)](int choice) {
                if (!safe || choice <= 0 || !safe->finishDraftEditors()) return;
                lyria::Draft draft;
                if (choice == 1)
                {
                    const auto result = lyria::saveDraft(safe->folder, safe->readBrief(), draft,
                                                        safe->apiKey.getText().trim(), safe->pinnedBpm <= 0.);
                    safe->message(result.wasOk() ? "Saved a project draft for " + draft.brief.title : result.getErrorMessage());
                }
                else if (choice == 2) safe->chooseDraftTransfer({});
                else if (choice == 3) safe->previewDraftCues();
                else if (choice == 4) safe->inspectRequest();
                else if (isPositiveAndBelow(choice - firstDraft, int(saved.size())))
                {
                    const auto result = lyria::readDraft(safe->folder, saved[size_t(choice - firstDraft)].file, draft);
                    if (result.failed()) { safe->message(result.getErrorMessage()); return; }
                    safe->loadDraftIntoEditor(draft);
                    safe->message("Loaded local draft " + draft.brief.title);
                }
                else if (isPositiveAndBelow(choice - firstDraft - int(saved.size()), int(saved.size())))
                {
                    const auto& entry = saved[size_t(choice - firstDraft - int(saved.size()))];
                    safe->chooseDraftTransfer(entry.file, entry.brief.title);
                }
            });
    }
    void inspectRequest()
    {
        if (requestInspecting) return;
        requestInspecting = true;
        message("Preparing the exact draft request locally...");
        const auto launched = Thread::launch([safe = SafePointer<GeneratePanel>(this), project = folder,
                                              brief = readBrief(), credential = apiKey.getText().trim()] {
            lyria::RequestPreview preview;
            auto result = Result::ok();
            try
            {
                if (brief.provider == lyria::GenerationProvider::stableAudio)
                {
                    stableAudio::Preview sample;
                    result = stableAudio::preview(project, brief, sample, credential);
                    if (result.wasOk())
                        preview = {sample.prompt, sample.payloadSHA256, sample.modelName,
                                   (sample.usesAudioReference ? String("Audio to audio") : String("Text to audio")) +
                                       " / " + String(sample.seconds, 3) + " seconds", sample.requestedFormat, 0};
                }
                else result = lyria::previewRequest(project, brief, credential, preview);
            }
            catch (const std::exception&) { result = Result::fail("Could not prepare the draft request on this computer."); }
            MessageManager::callAsync([safe, result, preview = std::move(preview)] {
                if (!safe) return;
                safe->requestInspecting = false;
                if (!safe->isShowing()) return;
                if (result.failed()) { safe->message(result.getErrorMessage()); return; }
                safe->requestPreview = std::make_unique<RequestPreviewWindow>(*safe, preview);
                safe->message("Showing the draft prompt and payload fingerprint.");
            });
        });
        if (!launched)
        {
            requestInspecting = false;
            message("Could not start the local request preview.");
        }
    }
    void previewDraftCues()
    {
        if (!onPlaceDraftCues || !playhead || waiting) return;
        const auto draft = readBrief();
        lyria::DraftCuePlacement placement;
        if (auto result = lyria::previewDraftCuePlacement(song, draft, playhead(), placement); result.failed())
        {
            message(result.getErrorMessage());
            return;
        }
        cuePlacementWindow = std::make_unique<DraftCuePlacementWindow>(*this, song, draft, std::move(placement),
            [safe = SafePointer<GeneratePanel>(this), original = draft.arrangement](const auto& preview) {
                if (!safe) return Result::fail("The project is closed.");
                if (safe->waiting) return Result::fail("Finish the active generation before placing the cues.");
                auto current = safe->readBrief();
                if (current.arrangement != original) return Result::fail("The draft changed. Preview the cue placement again.");
                int added = 0;
                if (auto result = safe->onPlaceDraftCues(current, preview, added); result.failed()) return result;
                safe->cueBindings.remember(safe->draftCues, current.arrangement);
                safe->draftCues = std::move(current.arrangement);
                safe->updateLibrary();
                safe->message(added == 0 ? "Linked the draft to its existing song markers."
                                         : "Placed " + String(added) + (added == 1 ? " song marker and linked the draft."
                                                                                     : " song markers and linked the draft."));
                return Result::ok();
            });
    }
    void loadDraftIntoEditor(const lyria::Draft& draft)
    {
        setBrief(draft.brief);
        if (draft.followsProjectTempo) pinnedBpm = 0.;
        repaint();
    }
    void chooseAudioTake()
    {
        if (takeTransfer) return;
        takeChooser = std::make_unique<FileChooser>("Import audio into the take library",
            File::getSpecialLocation(File::userDocumentsDirectory), "*.wav;*.mp3");
        takeChooser->launchAsync(FileBrowserComponent::openMode | FileBrowserComponent::canSelectFiles |
                                     FileBrowserComponent::canSelectMultipleItems,
            [safe = SafePointer<GeneratePanel>(this)](const FileChooser& picker) {
                if (safe && !picker.getResults().isEmpty()) safe->transferTakes(picker.getResults());
            });
    }
    void choosePortableTake(std::optional<lyria::Take> take)
    {
        if (takeTransfer) return;
        const bool importing = !take;
        auto initial = File::getSpecialLocation(File::userDocumentsDirectory);
        if (take)
        {
            const auto name = File::createLegalFileName(take->brief.title).substring(0, 80).trim();
            initial = initial.getChildFile((name.isNotEmpty() ? name : String("Saved take")) + ".undercuttake");
        }
        takeChooser = std::make_unique<FileChooser>(importing ? "Import portable take" : "Export portable take",
                                                    initial, "*.undercuttake");
        takeChooser->launchAsync((importing ? FileBrowserComponent::openMode : FileBrowserComponent::saveMode) |
                                    FileBrowserComponent::canSelectFiles,
            [safe = SafePointer<GeneratePanel>(this), take = std::move(take)](const FileChooser& picker) {
                if (!safe || picker.getResult() == File{}) return;
                const auto archive = take ? picker.getResult().withFileExtension(".undercuttake") : picker.getResult();
                safe->transferTake(archive, take);
            });
    }
    void transferTake(const File& file, std::optional<lyria::Take> take)
    {
        transferTakes(Array<File>{file}, std::move(take));
    }
    void transferTakes(Array<File> files, std::optional<lyria::Take> take = {})
    {
        if (files.isEmpty()) return;
        if (takeTransfer) { message("A take transfer is already running."); return; }
        const bool importing = !take;
        const auto file = files.getFirst();
        auto active = std::make_shared<std::atomic<bool>>(true);
        takeTransfer = active;
        refresh();
        message(importing ? (files.size() > 1 ? "Collecting the selected audio..."
                 : file.hasFileExtension("wav;mp3") ? "Collecting the original audio..." : "Reading the portable take...")
                 : "Packing the original take audio...");
        if (!Thread::launch([safe = SafePointer<GeneratePanel>(this), project = folder, active, file,
                             files = std::move(files), take = std::move(take)] {
            const auto cancelled = [active] { return !active->load(); };
            lyria::Take latest;
            int added = 0, existing = 0, failed = 0;
            String issue;
            if (take)
                issue = lyria::exportPortableTake(project, *take, file, cancelled).getErrorMessage();
            else
                for (const auto& source : files)
                {
                    if (cancelled()) break;
                    lyria::Take imported;
                    bool collected = false;
                    const auto result = source.hasFileExtension("wav;mp3")
                        ? lyria::importAudioTake(project, source, imported, collected, cancelled)
                        : lyria::importPortableTake(project, source, imported, collected, cancelled);
                    if (result.wasOk())
                    {
                        if (collected) ++added; else ++existing;
                        latest = std::move(imported);
                    }
                    else
                    {
                        ++failed;
                        if (issue.isEmpty()) issue = files.size() == 1 ? result.getErrorMessage()
                            : source.getFileName() + " — " + result.getErrorMessage();
                    }
                }
            MessageManager::callAsync([safe, active, file, count = files.size(), importing = !take,
                                       latest = std::move(latest), added, existing, failed, issue = std::move(issue)] {
                if (!safe || safe->takeTransfer != active) return;
                safe->takeTransfer.reset();
                safe->refresh();
                if (latest.audio != File{}) safe->revealPlacedTake(latest);
                if (count == 1)
                {
                    if (issue.isNotEmpty()) safe->message(issue);
                    else if (!importing) safe->message("Exported " + file.getFileName());
                    else safe->message(added ? "Imported " + latest.brief.title + ". Ready to audition or place."
                                             : "This take is already in the project library.");
                    return;
                }
                auto summary = "Collected " + String(added) + (added == 1 ? " take." : " takes.");
                if (existing > 0) summary += " Already in the library: " + String(existing) + ".";
                if (failed > 0) summary += " Could not collect " + String(failed) + ". " + issue;
                safe->message(summary);
            });
        }))
        {
            takeTransfer.reset();
            refresh();
            message("Could not start the take transfer.");
        }
    }
    void chooseDraftTransfer(const File& saved, const String& title = {})
    {
        const bool importing = saved == File{};
        const auto name = File::createLegalFileName(title).substring(0, 74);
        const auto suggested = importing ? File{} : File::getSpecialLocation(File::userDocumentsDirectory)
            .getChildFile((name.isEmpty() ? String("Generation draft") : name) + ".undercutdraft");
        draftChooser = std::make_unique<FileChooser>(importing ? "Import a portable generation draft" : "Export a portable generation draft",
                                                     suggested, "*.undercutdraft");
        const auto mode = importing ? FileBrowserComponent::openMode : FileBrowserComponent::saveMode;
        draftChooser->launchAsync(mode | FileBrowserComponent::canSelectFiles,
            [safe = SafePointer<GeneratePanel>(this), saved, importing](const FileChooser& picker) {
                if (!safe || picker.getResult() == File{} || !safe->finishDraftEditors()) return;
                const auto resultFile = importing ? picker.getResult() : picker.getResult().withFileExtension(".undercutdraft");
                safe->draftTransferring = true;
                safe->message(importing ? "Reading the portable draft..." : "Collecting the portable draft...");
                if (!Thread::launch([safe, project = safe->folder, credential = safe->apiKey.getText().trim(), saved,
                                     resultFile, importing] {
                    lyria::Draft draft;
                    auto result = Result::ok();
                    try
                    {
                        result = importing ? lyria::importDraft(project, resultFile, draft, credential)
                                           : lyria::exportDraft(project, saved, resultFile, credential);
                    }
                    catch (const std::exception&) { result = Result::fail("Could not process the portable draft."); }
                    MessageManager::callAsync([safe, result, draft = std::move(draft), resultFile, importing] {
                        if (!safe) return;
                        safe->draftTransferring = false;
                        if (result.failed()) { safe->message(result.getErrorMessage()); return; }
                        if (!importing) { safe->message("Exported " + resultFile.getFileName()); return; }
                        const bool opened = safe->finishDraftEditors();
                        if (opened) safe->loadDraftIntoEditor(draft);
                        safe->message(opened && !draft.brief.arrangement.empty()
                            ? "Imported " + draft.brief.title + ". Review the saved timestamps against this project's sections."
                            : "Imported a local copy of " + draft.brief.title + ". Find it under Load draft.");
                    });
                }))
                {
                    safe->draftTransferring = false;
                    safe->message("Could not start the portable draft transfer.");
                }
            });
    }
    lyria::Brief readBrief()
    {
        refreshDraftCueBindings();
        lyria::Brief b;
        b.provider = provider;
        if (usingStableAudio())
        {
            b.instrumentSource = lyria::InstrumentSource::loop;
            b.audioReference = draftAudioReference;
        }
        b.title = title.getText().trim();
        if (b.title.isEmpty())
            b.title = usingStableAudio() ? "Stable Audio take" : "Lyria take";
        b.direction = direction.getText().trim();
        b.lyrics = lyrics.getText().trim();
        b.key = key.getText().trim();
        b.instrumental = voice.getSelectedId() == 1;
        b.outputFormat = outputFormat.getSelectedId() == 2 ? lyria::OutputFormat::mp3 : lyria::OutputFormat::wav;
        b.seconds = length.getText().getIntValue();
        b.bpm = pinnedBpm>0?pinnedBpm:bpm;
        if (oneShot())
        {
            b.instrumentSource = lyria::InstrumentSource::oneShot;
            b.instrumental = true;
            b.lyrics.clear();
            return b;
        }
        b.scoreGuide=draftGuide; b.section=pinnedSection;
        if (draftPart) b.partScore = draftPartScore;
        b.rhythmGuide = draftRhythm;
        b.harmonyGuide = draftHarmony;
        b.arrangement = draftCues;
        if (!usingStableAudio())
        {
            b.images = draftImages;
            b.alternate = draftAlternate;
        }
        b.instrumentPart = draftPart;
        if (draftPart)
        {
            b.instrumental = true;
            b.lyrics.clear();
            b.bpm = draftPart->timing.bpm;
            b.seconds = roundToInt(draftPart->timing.seconds);
        }
        return b;
    }
    lyria::Job::Completion generationFinished()
    {
        return [safe = SafePointer<GeneratePanel>(this)](Result result, lyria::Take take)
        {
            if (!safe) return;
            safe->waiting = false;
            const auto id = take.directory;
            safe->reloadLibrary();
            if (result.wasOk())
            {
                const auto revealed = safe->revealTake(id);
                safe->message(!revealed ? "Take saved. Reopen Generate to reload the project takes."
                    : safe->hasVariationReturn(&take)
                        ? "Variation saved. Review fit opens its original arrangement range."
                    : take.brief.instrumentPart
                        ? "Part saved. Add to timeline places the original. Fit part lets you review the fit first."
                        : "Take saved. Audition it or choose Add to timeline.");
            }
            else
            {
                safe->updateLibrary(id);
                safe->message(result.getErrorMessage());
            }
            safe->refresh();
            safe->repaint();
        };
    }

    stableAudio::Job::Progress generationProgress()
    {
        return [safe = SafePointer<GeneratePanel>(this)](String status) {
            if (safe && safe->waiting) safe->message(status);
        };
    }

    void browseRecovery()
    {
        if (!usingStableAudio() || waiting || recoveryScanning) return;
        recoveryScanning = true;
        refresh();
        if (!Thread::launch([safe = SafePointer<GeneratePanel>(this), project = folder] {
            std::vector<stableAudio::RecoveryItem> items;
            auto result = Result::ok();
            try { items = stableAudio::recoverableJobs(project); }
            catch (const std::exception&) { result = Result::fail("Could not read the saved Stable Audio requests."); }
            MessageManager::callAsync([safe, result, items = std::move(items)] {
                if (!safe) return;
                safe->recoveryScanning = false;
                safe->refresh();
                if (!safe->isShowing() || !safe->usingStableAudio() || safe->waiting) return;
                if (result.failed()) { safe->message(result.getErrorMessage()); return; }
                if (items.empty()) { safe->message("This project has no Stable Audio results waiting to be recovered."); return; }
                PopupMenu menu;
                menu.addSectionHeader("Retrieve an accepted Stable Audio request");
                for (size_t i = 0; i < items.size(); ++i)
                    menu.addItem(int(i) + 1, items[i].title + " / " + items[i].created.formatted("%b %d %H:%M"),
                                 safe->liveGeneration);
                menu.showMenuAsync(PopupMenu::Options().withTargetComponent(&safe->recover), [safe, items](int choice) {
                    if (!safe || !safe->isShowing() || !safe->usingStableAudio() || !safe->liveGeneration || safe->waiting ||
                        !isPositiveAndBelow(choice - 1, int(items.size()))) return;
                    if (!safe->stableJob.resume(safe->folder, items[size_t(choice - 1)].requestId,
                                                safe->apiKey.getText().trim(), safe->generationFinished(), safe->generationProgress()))
                    {
                        safe->message("The generation worker is busy.");
                        return;
                    }
                    safe->waiting = true;
                    safe->refresh();
                    safe->message("Retrieving the earlier result from Stable Audio.");
                });
            });
        }))
        {
            recoveryScanning = false;
            refresh();
            message("Could not look up the saved requests.");
        }
    }

    void submit()
    {
        if (!liveGeneration || waiting || preparingAudioReference || credentialBusy) return;
        if (partScoreScanning) { message("Wait for the local part score review."); return; }
        if (harmonyScanning) { message("Wait for the MIDI harmony analysis and review its guide."); return; }
        if (rhythmScan)
        {
            message("Wait for the local rhythm analysis to finish and review the guide.");
            return;
        }
        if (guideWindow && guideWindow->isVisible())
        {
            guideWindow->toFront(true);
            message("Attach the guide or close its review before generating.");
            return;
        }
        const auto b = readBrief();
        const bool stable = b.provider == lyria::GenerationProvider::stableAudio;
        if (stable && !oneShot() && !b.audioReference &&
            (!b.instrumentPart || b.instrumentPart->scope == lyria::InstrumentPartScope::song))
        {
            showInstrumentPart();
            return;
        }
        auto token = apiKey.getText().trim();
        if (token.isEmpty() || token.containsAnyOf("\r\n "))
        {
            message("Paste your " + credentialName() + " API key first.");
            apiKey.grabKeyboardFocus();
            return;
        }
        if (b.direction.isEmpty() && b.scoreGuide.isEmpty() && b.rhythmGuide.text.isEmpty() && b.harmonyGuide.text.isEmpty() &&
            b.arrangement.empty() && b.images.empty())
        {
            message("Write a music brief or attach a guide or image first.");
            direction.grabKeyboardFocus();
            return;
        }
        if (auto score = lyria::validatePartScore(song, b); score.failed())
        {
            message(score.getErrorMessage());
            return;
        }
        if (b.instrumentPart)
        {
            const auto& part = *b.instrumentPart;
            lyria::InstrumentPartTarget current;
            if (auto status = lyria::refreshInstrumentPartFitTarget(song, part, current);
                status.failed())
            {
                message(status.getErrorMessage());
                return;
            }
            if (!(current == part))
            {
                message("The instrument part target changed. Review its current range and tempo in Instrument part.");
                return;
            }
            if (std::any_of(b.arrangement.begin(), b.arrangement.end(), [](const auto& cue) { return cue.startBpm > 0.; }))
            {
                auto refreshed = b;
                if (lyria::draftInstrumentPartArrangement(song, refreshed).failed() || refreshed.arrangement != b.arrangement)
                {
                    message("The section timing changed. Refresh the part arrangement from its target before generating.");
                    return;
                }
            }
        }
        if (!stable && (b.seconds < 1 || b.seconds > 300))
        {
            message("Choose a requested duration from 1 to 300 seconds.");
            return;
        }
        if (auto result = lyria::validateArrangement(b); result.failed())
        {
            message(result.getErrorMessage());
            return;
        }
        if (auto result = lyria::validateImageReferences(b.images); result.failed())
        {
            message(result.getErrorMessage());
            return;
        }
        if (stable)
        {
            stableAudio::Preview inspected;
            if (auto result = stableAudio::preview(folder, b, inspected, token); result.failed())
            {
                message(result.getErrorMessage());
                return;
            }
        }
        if (remember.getToggleState() && token != rememberedKey)
        {
            useCredentialStore("Saving the key before submitting this brief...",
                [token, current = b.provider] { return lyria::rememberKey(token, current); },
                [b, token](GeneratePanel& panel, Result result) {
                    if (result.failed())
                    {
                        panel.message(result.getErrorMessage() + " Uncheck Remember key to use it for this session.");
                        return;
                    }
                    if (panel.provider != b.provider) return;
                    panel.rememberedKey = token;
#if JUCE_LINUX
                    if (!panel.isShowing())
                    {
                        panel.message("Saved key. Reopen Generate to submit the brief.");
                        return;
                    }
                    if (auto check = lyria::validatePartScore(panel.song, b); check.failed())
                    {
                        panel.message(check.getErrorMessage());
                        return;
                    }
                    if (b.instrumentPart)
                    {
                        lyria::InstrumentPartTarget current;
                        if (lyria::refreshInstrumentPartFitTarget(panel.song, *b.instrumentPart, current).failed() ||
                            !(current == *b.instrumentPart))
                        {
                            panel.message("The instrument part target changed. Review its range before generating.");
                            return;
                        }
                    }
#endif
                    panel.startGeneration(b, token);
                });
            return;
        }
        startGeneration(b, token);
    }

    void startGeneration(const lyria::Brief& b, const String& token)
    {
        if (waiting) return;
        const bool stable = b.provider == lyria::GenerationProvider::stableAudio;
        const bool started = stable ? stableJob.start(folder, b, token, generationFinished(), generationProgress())
                                    : job.start(folder, b, token, generationFinished());
        if (!started)
        {
            message("The generation worker is busy.");
            return;
        }
        waiting = true;
        refresh();
        message(stable ? "Generating with Stable Audio 3.0. You can keep editing while it runs."
                       : "Generating with Lyria 3.5. You can keep editing while it runs.");
    }
    const Session& song; // Studio closes this window before replacing the open project.
    std::optional<lyria::SectionTarget> pinnedSection;
    std::optional<lyria::InstrumentPartTarget> draftPart;
    File folder;
    String projectName;
    double bpm,pinnedBpm=0;
    AudioDeviceManager &devices;
    ReportPlayback originPlayer;
    std::uint64_t originPreviewRevision = 0;
    std::uint64_t cueHistoryRevision = 0;
    bool previewingOrigin = false;
    GenerateWindow::Place onPlace;
    GenerateWindow::SelectedClip selectedClip;
    GenerateWindow::Compare compareTakes;
    std::function<bool()> beginPreview;
    GenerateWindow::ScoreReader readScore;
    GenerateWindow::PlaceExcerpt onPlaceExcerpt;
    GenerateWindow::PlaceTimelineExcerpt onPlaceTimelineExcerpt;
    GenerateWindow::CompareTimelineExcerpt onCompareTimelineExcerpt;
    GenerateWindow::CompareSavedPartFits onCompareSavedPartFits;
    GenerateWindow::PlaceClipExcerpt onPlaceClipExcerpt;
    GenerateWindow::PlaceFittedClipExcerpt onPlaceFittedClipExcerpt;
    GenerateWindow::CompareFittedClipExcerpt onCompareFittedClipExcerpt;
    GenerateWindow::RhythmSelection selectedRhythmClips;
    GenerateWindow::PlaceSectionCues onPlaceSectionCues;
    GenerateWindow::CompareSectionCues onCompareSectionCues;
    GenerateWindow::PlayheadReader playhead;
    GenerateWindow::TakeGrooveCapture onCaptureTakeGroove;
    GenerateWindow::PlaceDraftCues onPlaceDraftCues;
    GenerateWindow::AuditionSectionCue onAuditionSectionCue;
    GenerateWindow::CompareCueDrafts onCompareCueDrafts;
    GenerateWindow::CompareSavedTakes onCompareSavedTakes;
    GenerateWindow::OpenTakeComparison onOpenTakeComparison;
    GenerateWindow::CompareAlternateParent onCompareAlternateParent;
    GenerateWindow::PlaceReviewedPart onPlaceReviewedPart;
    GenerateWindow::CompareReviewedPart onCompareReviewedPart;
    GenerateWindow::BuildPadKit onBuildPadKit;
    GenerateWindow::TakeTriggerReview onReviewTakeTriggers;
    GenerateWindow::TakeTriggerReview onReviewTakePitch;
    GenerateWindow::ReviewAudioVariation onReviewAudioVariation;
    GenerateWindow::PlaceAudioVariation onPlaceAudioVariation;
    GenerateWindow::CompareAudioVariation onCompareAudioVariation;
    std::optional<lyria::ReviewedInstrumentPart> heldPart;
    std::uint64_t heldPartRevision = 0;
    std::uint64_t partDraftOpenRevision = 0;
    std::uint64_t partDraftCompareRevision = 0;
    std::unique_ptr<ExcerptWindow> excerptWindow;
    std::shared_ptr<const lyria::PlacedInstrumentFit> openPlacedPart;
    bool awaitingExcerpt = false;
    String draftGuide;
    std::optional<lyria::PartScoreSource> draftPartScore;
    std::uint64_t partScoreRevision = 0;
    bool partScoreScanning = false;
    lyria::RhythmGuide draftRhythm;
    lyria::HarmonyGuide draftHarmony;
    std::uint64_t harmonyRevision = 0;
    bool harmonyScanning = false;
    std::shared_ptr<std::atomic<bool>> rhythmScan;
    std::vector<lyria::ArrangementCue> draftCues;
    lyria::DraftCueBindings cueBindings;
    std::vector<lyria::ImageReference> draftImages;
    std::optional<lyria::AlternateOrigin> draftAlternate;
    std::optional<lyria::AudioReference> draftAudioReference;
    std::function<void(GenerateWindow::AudioReferenceScope)> prepareAudioReference;
    bool preparingAudioReference = false;
    std::unique_ptr<ScoreGuideWindow> guideWindow;
    std::unique_ptr<ArrangementGuideWindow> arrangementWindow;
    std::unique_ptr<DraftCuePlacementWindow> cuePlacementWindow;
    std::unique_ptr<LyriaImageWindow> imageWindow;
    std::unique_ptr<InstrumentPartWindow> partWindow;
    std::unique_ptr<RequestPreviewWindow> requestPreview;
    bool requestInspecting = false;
    bool liveGeneration = false, recoveryScanning = false, credentialBusy = false;
    String rememberedKey;
    lyria::GenerationProvider provider = lyria::GenerationProvider::lyria;
    std::array<std::optional<lyria::Brief>, 2> providerDrafts;
    std::array<double, 2> draftTempoPins{};
    struct CredentialFields { String entered, saved; bool remember = false; };
    std::array<CredentialFields, 2> credentials;
    TextEditor apiKey, title, direction, lyrics, key, search;
    ToggleButton remember;
    ComboBox generationMode, sampleKind, length, voice, outputFormat, filter, sectionFilter;
    ui::Button generate{"Generate", ui::Icon::play}, cancel{"Cancel"}, reuse{"Reuse brief"},
        audition{"Audition", ui::Icon::play}, add{"Add to timeline"}, fitPart{"Fit part"}, attach{"Add as take"};
    ui::Button loadKey{"Use saved key"}, sampler{"To instrument"}, recover{String::fromUTF8(u8"Recover take…")};
    ui::Button importAudio{"Import audio", ui::Icon::add};
    ui::Button variationReturn{"Review fit"};
    ui::Button shortlist{"Shortlist"}, reject{"Reject take"}, actions{"Take actions"}, fromClip{"Match section"}, guideButton{"Score guide"};
    ui::Button imagesButton{"Images..."};
    ui::Button instrumentPart{String::fromUTF8(u8"Instrument part…")};
    ui::Button draftButton{"Drafts"};
    ui::Button audioReferenceButton{"Audio reference..."};
    std::unique_ptr<FileChooser> draftChooser;
    std::unique_ptr<FileChooser> takeChooser;
    std::shared_ptr<std::atomic<bool>> takeTransfer;
    bool draftTransferring = false;
    ui::Button rhythmButton{"Rhythm guide"};
    ListBox takesList;
    std::function<void()> onTakeDragStarted;
    GenerateWindow::PlaceTakeLayers onPlaceTakeLayers;
    bool placingTakeLayers = false;
    Label status, audioReferenceSummary;
    std::vector<lyria::Take> takes;
    std::vector<lyria::LibraryEntry> libraryIndex;
    std::vector<size_t> visibleRows;
    std::vector<SongSection> currentSections;
    StringArray sectionIds;
    lyria::LibraryFilter visibleSection;
    File selectionAnchor;
    bool updatingLibrary = false;
    AudioFormatManager formats;
    TimeSliceThread readAhead{"Take audition"};
    AudioTransportSource transport;
    AudioSourcePlayer player;
    std::unique_ptr<AudioFormatReaderSource> source;
    lyria::Job job;
    stableAudio::Job stableJob;
    bool waiting = false, audioAttached = false;
};
GenerateWindow::GenerateWindow(const Session &s, AudioDeviceManager &devices, Place place,
                               SelectedClip selection, Compare compare, std::function<bool()> begin, ScoreReader reader,
                               PlaceExcerpt excerpt, PlaceClipExcerpt clipExcerpt, PlaceFittedClipExcerpt fittedExcerpt,
                               RhythmSelection rhythmSelection, PlaceSectionCues placeSectionCues,
                               CompareSectionCues compareSectionCues, PlayheadReader readPlayhead,
                               TakeGrooveCapture captureGroove, PlaceDraftCues placeDraftCues,
                               AuditionSectionCue auditionSectionCue, CompareCueDrafts compareCueDrafts,
                               CompareSavedTakes compareSavedTakes, OpenTakeComparison reopenTakeComparison,
                               CompareAlternateParent compareAlternateParent, PlaceReviewedPart placeReviewedPart,
                               CompareReviewedPart compareReviewedPart, BuildPadKit buildPadKit,
                               TakeTriggerReview reviewTakeTriggers)
    : DocumentWindow("Generate music", ui::bg, DocumentWindow::closeButton)
{
    setUsingNativeTitleBar(true);
    panel = new GeneratePanel(s, devices, std::move(place), std::move(selection), std::move(compare),
                              std::move(begin), std::move(reader), std::move(excerpt), std::move(clipExcerpt),
                              std::move(fittedExcerpt), std::move(rhythmSelection), std::move(placeSectionCues),
                              std::move(compareSectionCues), std::move(readPlayhead), std::move(captureGroove),
                              std::move(placeDraftCues), std::move(auditionSectionCue), std::move(compareCueDrafts),
                              std::move(compareSavedTakes), std::move(reopenTakeComparison), std::move(compareAlternateParent),
                              std::move(placeReviewedPart), std::move(compareReviewedPart), std::move(buildPadKit),
                              std::move(reviewTakeTriggers));
    setContentOwned(panel, true);
    setResizable(true, false);
    setResizeLimits(700, 570, 1250, 940);
    centreWithSize(850, 625);
    setVisible(true);
}
const lyria::Take* GenerateWindow::draggedTake(const var& description)
{
    auto* payload = dynamic_cast<TakeDrag*>(description.getObject());
    return payload ? &payload->take : nullptr;
}

void GenerateWindow::setTakeDragStarted(std::function<void()> started)
{
    if (panel) panel->setTakeDragStarted(std::move(started));
}

void GenerateWindow::setTakeLayerPlacement(PlaceTakeLayers place)
{
    panel->setTakeLayerPlacement(std::move(place));
}

void GenerateWindow::setAudioReferencePreparation(std::function<void(AudioReferenceScope)> prepare)
{
    if (panel) panel->setAudioReferencePreparation(std::move(prepare));
}
bool GenerateWindow::canAttachAudioReference() const
{
    return panel && panel->canAttachAudioReference();
}
void GenerateWindow::showAudioReferenceStatus(const String& status, bool preparing)
{
    if (panel) panel->showAudioReferenceStatus(status, preparing);
}
bool GenerateWindow::attachAudioReference(lyria::AudioReference reference, double bpm)
{
    return panel && panel->attachAudioReference(std::move(reference), bpm);
}
void GenerateWindow::setAudioVariationReturn(ReviewAudioVariation review, PlaceAudioVariation place, CompareAudioVariation compare)
{
    if (panel) panel->setAudioVariationReturn(std::move(review), std::move(place), std::move(compare));
}
void GenerateWindow::setFittedClipComparison(CompareFittedClipExcerpt compare)
{
    if (panel) panel->setFittedClipComparison(std::move(compare));
}
void GenerateWindow::setTakePitchReview(TakeTriggerReview review)
{
    if (panel) panel->setTakePitchReview(std::move(review));
}
void GenerateWindow::setTimelineExcerptPlacement(PlaceTimelineExcerpt place, CompareTimelineExcerpt compare)
{
    if (panel) panel->setTimelineExcerptPlacement(std::move(place), std::move(compare));
}
void GenerateWindow::setSavedPartFitComparison(CompareSavedPartFits compare)
{
    if (panel) panel->setSavedPartFitComparison(std::move(compare));
}
void GenerateWindow::reviewAudioVariation(const lyria::Take& take, lyria::AudioVariationTarget target)
{
    if (panel) panel->reviewAudioVariation(take, std::move(target));
}

GenerateWindow::~GenerateWindow()
{
    clearContentComponent();
}
void GenerateWindow::enableLiveGeneration()
{
    panel->enableLiveGeneration();
}
void GenerateWindow::stopAudition()
{
    panel->stopAuditions();
}
void GenerateWindow::closeButtonPressed()
{
    panel->stopAuditions();
    panel->closeGuide();
    panel->closeExcerpt();
    setVisible(false);
}
bool GenerateWindow::reviewTakeScore(const String& text,const String& name,double bpm)
{
    return panel && panel->reviewTakeScore(text,name,bpm);
}
void GenerateWindow::reviewPlacedSectionFit(const lyria::Take& take, lyria::CueWarpReview review)
{
    panel->reviewPlacedSectionFit(take, std::move(review));
}
void GenerateWindow::reviewComparedCueDraft(const lyria::Take& take, lyria::CueWarpReview review,
                                           const String& name, const String& sectionId)
{
    panel->reviewComparedCueDraft(take, std::move(review), name, sectionId);
}
Result GenerateWindow::reviewComparedTake(const lyria::Take& take, const lyria::TakeExcerpt& excerpt,
                                          const lyria::ComparedTake* audited, ExcerptOrigin origin)
{
    return panel->reviewComparedTake(take, excerpt, audited, origin);
}
bool GenerateWindow::revealPlacedTake(const lyria::Take& take)
{
    return panel->revealPlacedTake(take);
}
void GenerateWindow::reviewPlacedInstrumentFit(lyria::PlacedInstrumentFit fit)
{
    panel->reviewPlacedInstrumentFit(std::move(fit));
}
Result GenerateWindow::reviewSavedAuditionFit(const lyria::ReviewedInstrumentPart& fit, const String& destination,
                                               std::shared_ptr<const lyria::PlacedInstrumentFit> placed,
                                               std::shared_ptr<const lyria::ComparedTake> candidate)
{
    return panel->reviewSavedAuditionFit(fit, destination, std::move(placed), std::move(candidate));
}
Result GenerateWindow::retargetSavedAuditionFit(lyria::ReusablePartFit source, lyria::ComparedTake identity,
                                                const String& reason)
{
    return panel->retargetSavedAuditionFit(std::move(source), std::move(identity), reason);
}
void GenerateWindow::finishPlacedInstrumentFit(const std::shared_ptr<const lyria::PlacedInstrumentFit>& fit,
                                               const juce::Result& result)
{
    panel->finishPlacedInstrumentFit(fit, result);
}
void GenerateWindow::showPlacementResult(const String& result)
{
    panel->placementResult(result);
}
void GenerateWindow::refreshDraftCueBindings()
{
    panel->refreshDraftCueBindings();
}
void GenerateWindow::updateTempo(double bpm)
{
    panel->setTempo(bpm);
}
} // namespace studio
