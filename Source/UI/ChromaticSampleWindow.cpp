#include "ChromaticSampleWindow.h"
#include "ProjectMediaWork.h"
#include "SampleWaveform.h"
#include "Theme.h"
#include "../AI/Lyria.h"
#include "../Model/AutomationText.h"
#include "../Model/MidiNoteName.h"
#include <cmath>

namespace studio
{
namespace
{
using namespace juce;
using Frame = int64;
using Frames = Range<Frame>;

using samplerUI::SampleWaveform;

std::shared_ptr<TemporaryFile> samplePrint()
{
    std::error_code error;
    const auto temp = std::filesystem::temp_directory_path(error);
    if (error) return std::make_shared<TemporaryFile>(".wav");
    const auto file = File(String::fromUTF8(temp.u8string().c_str())).getChildFile("Undercut sample " + Uuid().toString() + ".wav");
    return std::make_shared<TemporaryFile>(file, TemporaryFile::useHiddenFile);
}

std::optional<int> noteNumber(const String& input)
{
    const auto name = input.trim();
    if (auto pitch = parseMidiNoteName(name)) return pitch;
    if (name.isNotEmpty() && name.length() <= 3 && name.containsOnly("0123456789") &&
        isPositiveAndBelow(name.getIntValue(), 128)) return name.getIntValue();
    return {};
}
}

class ChromaticSampleWindow::Panel final : public Component, private Timer
{
  public:
    Panel(samplerConversion::Source requested, AudioDeviceManager& output, SamplerSliceActions callbacks)
        : source(std::move(requested)), devices(output), actions(std::move(callbacks)), deck(devices),
          thumbnail(128, formats, cache), waveform(thumbnail)
    {
        formats.registerBasicFormats();
        for (Component* child : std::initializer_list<Component*>{&waveform, &in, &out, &root, &cents, &overview,
                    &listen, &measure, &useTuning, &create, &status, &testNote, &hearNote, &findLoop, &clearLoop, &loopStatus})
            addAndMakeVisible(child);
        in.setTitle("Sample source in seconds");
        out.setTitle("Sample source out seconds");
        root.setTitle("Sample root note");
        root.setTooltip("Enter a note and octave, such as A1, or a MIDI note number from 0 to 127.");
        cents.setTitle("Sample fine tune cents");
        cents.setTooltip("Positive values raise pitch. A value of 100 cents equals one semitone.");
        root.setText("C4", false);
        cents.setText("0", false);
        testNote.setTitle("Audition MIDI note");
        testNote.setTextToShowWhenEmpty("Root", ui::dim);
        testNote.setTooltip("Enter a note or MIDI number. An empty field plays the selected root note.");
        loopStatus.setTitle("Sustain loop bounds");
        loopStatus.setFont(brand::font(13));
        loopStatus.setColour(Label::textColourId, ui::dim);
        status.setFont(brand::font(13));
        status.setColour(Label::textColourId, ui::dim);
        create.primary = true;
        waveform.onSelect = [this](Frames range) { selectRange(range); };
        overview.onClick = [this] { waveform.showAll(); };
        listen.onClick = [this] { audition(); };
        in.onReturnKey = out.onReturnKey = [this] { applyRange(); };
        measure.onClick = [this] { measurePitch(); };
        useTuning.onClick = [this] {
            if (!applyRange() || !estimated) return;
            stopAudition();
            root.setText(MidiMessage::getMidiNoteName(estimated->midiNote, true, true, 4), false);
            cents.setText(String(roundToInt(-estimated->centsFromNearest)), false);
            note("Measured root and fine tuning applied.");
        };
        hearNote.setTooltip("Play the selected source as Meridian will play it, including tuning and the sustain loop.");
        hearNote.onClick = [this] { auditionChromatic(); };
        testNote.onReturnKey = [this] { auditionChromatic(); };
        testNote.onTextChange = root.onTextChange = cents.onTextChange = [this] { stopAudition(); };
        findLoop.setTooltip("Find a repeated, phase-matched sustain inside the selected note and crossfade its join.");
        findLoop.onClick = [this] { findSustainLoop(); };
        clearLoop.onClick = [this] { stopAudition(); selectLoop({}); note("Sustain loop cleared."); };
        create.onClick = [this] { build(); };
        setSize(780, 462);
        load();
        startTimerHz(18);
    }

    ~Panel() override { stopTimer(); closeWork(); }
    void stopAudition()
    {
        ++auditionId;
        deck.stop();
        playingNote = false;
        waveform.setCursor(-1);
        listen.setButtonText("Hear source");
        hearNote.setButtonText("Hear note");
    }
    void closeWork()
    {
        ++workId;
        if (cancel) cancel->store(true);
        stopAudition();
    }
    void paint(Graphics& g) override
    {
        g.fillAll(ui::panel);
        ui::label(g, source.name, {18, 10, getWidth() - 36, 34}, 23.f, ui::text, true);
        const auto label = [&](const Component& field, const String& name) {
            ui::eyebrow(g, name, field.getBounds().translated(0, -18).withHeight(17));
        };
        label(in, "IN (S)");
        label(out, "OUT (S)");
        label(root, "ROOT NOTE");
        label(cents, "TUNE (CENTS)");
        label(testNote, "PREVIEW NOTE");
    }
    void resized() override
    {
        auto area = getLocalBounds().reduced(18, 12);
        area.removeFromTop(55);
        auto controls = area.removeFromTop(30);
        in.setBounds(controls.removeFromLeft(110)); controls.removeFromLeft(8);
        out.setBounds(controls.removeFromLeft(110)); controls.removeFromLeft(18);
        root.setBounds(controls.removeFromLeft(110)); controls.removeFromLeft(8);
        cents.setBounds(controls.removeFromLeft(110));
        overview.setBounds(controls.removeFromRight(84));
        area.removeFromTop(10);
        auto footer = area.removeFromBottom(34);
        create.setBounds(footer.removeFromRight(158));
        listen.setBounds(footer.removeFromLeft(110)); footer.removeFromLeft(7);
        measure.setBounds(footer.removeFromLeft(126)); footer.removeFromLeft(7);
        useTuning.setBounds(footer.removeFromLeft(148));
        area.removeFromBottom(6);
        status.setBounds(area.removeFromBottom(28));
        area.removeFromBottom(6);
        auto audition = area.removeFromBottom(29);
        testNote.setBounds(audition.removeFromLeft(90)); audition.removeFromLeft(8);
        hearNote.setBounds(audition.removeFromLeft(102)); audition.removeFromLeft(8);
        findLoop.setBounds(audition.removeFromLeft(143)); audition.removeFromLeft(8);
        clearLoop.setBounds(audition.removeFromLeft(91)); audition.removeFromLeft(8);
        loopStatus.setBounds(audition);
        area.removeFromBottom(21);
        waveform.setBounds(area);
    }

  private:
    void timerCallback() override
    {
        if (deck.ended()) stopAudition();
        else if (deck.active() && !playingNote) waveform.setCursor(Frame(std::llround(deck.position() * plan.rate)));
    }
    void note(const String& text)
    {
        status.setText(text, dontSendNotification);
        status.setTooltip(text);
    }
    void refresh()
    {
        const bool available = ready && !busy;
        for (Component* child : std::initializer_list<Component*>{&waveform, &in, &out, &root, &cents, &overview,
                                          &listen, &measure, &testNote, &hearNote, &findLoop})
            child->setEnabled(available);
        create.setEnabled(available && (!actions.canCommit || actions.canCommit()));
        useTuning.setEnabled(available && estimated.has_value());
        clearLoop.setEnabled(available && sustain.has_value());
    }
    std::uint64_t startWork(const String& text)
    {
        cancel = std::make_shared<std::atomic<bool>>(false);
        busy = true;
        refresh();
        note(text);
        return ++workId;
    }
    void load()
    {
        const auto ticket = startWork("Preparing the source audio...");
        mediaWork::queue().addJob([safe = SafePointer<Panel>(this), keep = printed, captured = source, flag = cancel, ticket] {
            samplerSlices::Plan plan;
            auto aborted = [flag] { return flag->load(); };
            auto result = Result::ok();
            try
            {
                result = samplerConversion::print(captured, keep->getFile(), aborted);
                if (result.wasOk() && !aborted())
                    result = samplerSlices::inspectPrinted(keep->getFile(), ConductorMap(captured.clock), captured.clip.beat,
                        captured.clip.beat + captured.clip.length, plan, aborted);
            }
            catch (const std::exception&) { result = Result::fail("Could not prepare this source audio."); }
            MessageManager::callAsync([safe, ticket, result, plan = std::move(plan)]() mutable {
                if (!safe || safe->workId != ticket) return;
                safe->busy = false;
                if (result.failed()) { safe->refresh(); safe->note(result.getErrorMessage()); return; }
                safe->plan = std::move(plan);
                safe->ready = true;
                safe->thumbnail.setSource(new FileInputSource(safe->printed->getFile()));
                safe->waveform.setSource(safe->plan.frames, safe->plan.rate);
                safe->selectRange({0, safe->plan.frames});
                safe->note("Drag the waveform or enter In and Out to choose the sound to play.");
            });
        });
    }
    void selectRange(Frames next)
    {
        if (next != selected)
        {
            stopAudition();
            selected = next;
            estimated.reset();
            if (sustain && !next.contains(sustain->frames)) selectLoop({});
        }
        waveform.select(next);
        in.setText(String(next.getStart() / plan.rate, 7).trimCharactersAtEnd("0").trimCharactersAtEnd("."), false);
        out.setText(String(next.getEnd() / plan.rate, 7).trimCharactersAtEnd("0").trimCharactersAtEnd("."), false);
        refresh();
        note(String(next.getLength() / plan.rate, 3) + " seconds selected.");
    }
    bool applyRange()
    {
        if (!ready || busy) return false;
        const auto readFrame = [&](const TextEditor& input) -> std::optional<Frame> {
            const auto time = automation::quantity(input.getText());
            if (!time || time->unit.isNotEmpty() || time->value < 0. || time->value * plan.rate > double(plan.frames) + .499)
                return {};
            return Frame(std::llround(time->value * plan.rate));
        };
        const auto first = readFrame(in), end = readFrame(out);
        if (!first || !end || *end <= *first)
        {
            note("Enter an In and a later Out inside the source audio.");
            return false;
        }
        selectRange({*first, *end});
        return true;
    }
    std::optional<samplerSlices::ChromaticSettings> readSettings()
    {
        if (!applyRange()) return {};
        const auto pitch = noteNumber(root.getText());
        if (!pitch) { note("Enter a root note such as A1 or a MIDI note number from 0 to 127."); return {}; }
        const auto tune = automation::quantity(cents.getText());
        if (!tune || tune->unit.isNotEmpty() || std::abs(tune->value) > 2400.)
        {
            note("Enter a whole-cent tuning value between -2400 and +2400.");
            return {};
        }
        const auto fine = std::round(tune->value);
        cents.setText(String(int(fine)), false);
        return samplerSlices::ChromaticSettings{selected, *pitch, fine, sustain};
    }
    void selectLoop(std::optional<samplerSlices::ChromaticLoop> next)
    {
        sustain = std::move(next);
        waveform.showSustainLoop(sustain ? sustain->frames : Frames{});
        const auto text = sustain ? String(sustain->frames.getStart() / plan.rate, 3) + " to " +
            String(sustain->frames.getEnd() / plan.rate, 3) + " s" : String{};
        loopStatus.setText(text, dontSendNotification);
        loopStatus.setTooltip(text);
        refresh();
    }
    void findSustainLoop()
    {
        if (!applyRange()) return;
        stopAudition();
        const auto ticket = startWork("Searching for a smooth sustain loop...");
        mediaWork::queue().addJob([safe = SafePointer<Panel>(this), keep = printed, plan = plan,
                                   range = selected, flag = cancel, ticket] {
            samplerSlices::ChromaticLoop loop;
            auto result = Result::ok();
            try { result = samplerSlices::findChromaticLoop(keep->getFile(), plan, range, loop, [flag] { return flag->load(); }); }
            catch (const std::exception&) { result = Result::fail("Could not find a sustain loop."); }
            MessageManager::callAsync([safe, ticket, result, loop] {
                if (!safe || safe->workId != ticket) return;
                safe->busy = false;
                if (result.wasOk()) safe->selectLoop(loop);
                else safe->refresh();
                safe->note(result.wasOk() ? "Sustain loop found. Hear a note to check the join." : result.getErrorMessage());
            });
        });
    }
    void auditionChromatic()
    {
        if (playingNote) { stopAudition(); return; }
        const auto settings = readSettings();
        if (!settings) return;
        const auto entered = testNote.getText().trim();
        const auto pitch = entered.isEmpty() ? std::optional<int>{settings->rootMidi} : noteNumber(entered);
        if (!pitch) { note("Enter a preview note such as A1 or a MIDI note number from 0 to 127."); return; }
        auto* device = devices.getCurrentAudioDevice();
        if (!device) { note("Select an audio output to audition the note."); return; }
        const auto rate = device->getCurrentSampleRate();
        stopAudition();
        const auto request = auditionId;
        const auto ticket = startWork("Preparing the Meridian note...");
        auto preview = samplePrint();
        auto audio = std::make_shared<mediaWork::Job>(mediaWork::Task::audio);
        mediaWork::queue().addJob([safe = SafePointer<Panel>(this), keep = printed, plan = plan,
                         settings = *settings, pitch = *pitch, rate, flag = cancel, preview, audio, ticket, request] {
            auto result = Result::ok();
            try
            {
                result = samplerSlices::renderChromaticNote(keep->getFile(), plan, settings, pitch, rate,
                                                             preview->getFile(), [flag] { return flag->load(); });
                if (result.wasOk() && !flag->load()) result = mediaWork::prepareAudio(*audio, preview->getFile(), rate);
            }
            catch (const std::exception&) { result = Result::fail("Could not audition this note."); }
            MessageManager::callAsync([safe, result, pitch, preview, audio, ticket, request] {
                if (!safe || safe->workId != ticket) return;
                safe->busy = false;
                safe->refresh();
                if (safe->auditionId != request) { safe->note("Note audition canceled."); return; }
                if (result.failed()) { safe->note(result.getErrorMessage()); return; }
                if (safe->actions.beginAudition && !safe->actions.beginAudition()) return;
                if (!safe->deck.start(std::move(audio->deck), preview)) { safe->note("The audio output changed."); return; }
                safe->playingNote = true;
                safe->hearNote.setButtonText("Stop note");
                safe->note("Previewing " + MidiMessage::getMidiNoteName(pitch, true, true, 4) + " on Meridian.");
            });
        });
    }
    void measurePitch()
    {
        if (!applyRange()) return;
        stopAudition();
        const auto ticket = startWork("Measuring the selected source pitch...");
        mediaWork::queue().addJob([safe = SafePointer<Panel>(this), keep = printed, pinned = plan,
                                   range = selected, flag = cancel, ticket] {
            lyria::PartTuningReview measured;
            auto result = Result::ok();
            try { result = samplerConversion::estimateChromaticPitch(keep->getFile(), pinned, range, measured,
                                                                      [flag] { return flag->load(); }); }
            catch (const std::exception&) { result = Result::fail("Could not measure this sample's pitch."); }
            MessageManager::callAsync([safe, ticket, result, measured] {
                if (!safe || safe->workId != ticket) return;
                safe->busy = false;
                if (result.wasOk())
                {
                    safe->estimated = measured;
                    safe->note(MidiMessage::getMidiNoteName(measured.midiNote, true, true, 4) + " / " +
                        (measured.centsFromNearest >= 0. ? "+" : "") + String(measured.centsFromNearest, 1) +
                        " cents / " + String(measured.frequencyHz, 2) + " Hz");
                }
                else { safe->estimated.reset(); safe->note(result.getErrorMessage()); }
                safe->refresh();
            });
        });
    }
    void audition()
    {
        if (listen.getButtonText() == "Stop") { stopAudition(); return; }
        if (!applyRange()) return;
        auto* device = devices.getCurrentAudioDevice();
        if (!device) { note("Select an audio output to audition the sample."); return; }
        stopAudition();
        const auto id = auditionId;
        reference::Source info;
        info.file = printed->getFile();
        info.sampleRate = plan.rate;
        info.samples = plan.frames;
        info.channels = plan.channels;
        info.bytes = info.file.getSize();
        info.modified = info.file.getLastModificationTime().toMilliseconds();
        const double start = selected.getStart() / plan.rate, end = selected.getEnd() / plan.rate;
        auto playback = std::make_shared<std::unique_ptr<reference::Player>>();
        mediaWork::queue().addJob([safe = SafePointer<Panel>(this), keep = printed, info, playback,
                                  rate = device->getCurrentSampleRate(), start, end, id] {
            String error;
            *playback = reference::Player::openEncoded(info, rate, {start, end, start, false}, error);
            MessageManager::callAsync([safe, playback, error, id] {
                if (!safe || safe->auditionId != id) return;
                if (!*playback) { safe->note(error); return; }
                if (safe->actions.beginAudition && !safe->actions.beginAudition()) return;
                auto player = std::move(*playback);
                player->setMonitor(-5.f);
                if (safe->deck.start(std::move(player), safe->printed)) safe->listen.setButtonText("Stop");
                else safe->note("The audio output changed.");
            });
        });
    }
    void build()
    {
        if (!actions.snapshot || !actions.install || !actions.revision || (actions.canCommit && !actions.canCommit()))
        {
            note("Finish the active recording, export or edit before creating the instrument.");
            return;
        }
        const auto settings = readSettings();
        if (!settings) return;
        stopAudition();
        auto next = std::make_shared<Session>(actions.snapshot());
        const auto revision = actions.revision();
        const auto ticket = startWork("Collecting the sample and building its instrument...");
        mediaWork::queue().addJob([safe = SafePointer<Panel>(this), next, captured = source, keep = printed, pinned = plan,
                                   settings = *settings, revision, ticket, flag = cancel] {
            int first = -1;
            File collection;
            auto result = Result::ok();
            try { result = samplerConversion::insertChromatic(*next, captured, keep->getFile(), pinned, settings,
                                                              first, collection, [flag] { return flag->load(); }); }
            catch (const std::exception&) { result = Result::fail("Could not build the chromatic instrument."); }
            MessageManager::callAsync([safe, next, result, first, revision, ticket] {
                if (!safe || safe->workId != ticket) return;
                safe->busy = false;
                safe->refresh();
                if (result.failed()) { safe->note(result.getErrorMessage()); return; }
                if (safe->actions.revision() != revision || (safe->actions.canCommit && !safe->actions.canCommit()))
                {
                    safe->note("The project changed. Review this sample again before creating the instrument.");
                    return;
                }
                safe->actions.install(std::move(*next), first);
            });
        });
    }

    samplerConversion::Source source;
    AudioDeviceManager& devices;
    SamplerSliceActions actions;
    mediaWork::Audition deck;
    std::shared_ptr<TemporaryFile> printed = samplePrint();
    std::shared_ptr<std::atomic<bool>> cancel;
    samplerSlices::Plan plan;
    Frames selected;
    std::optional<lyria::PartTuningReview> estimated;
    std::optional<samplerSlices::ChromaticLoop> sustain;
    AudioFormatManager formats;
    AudioThumbnailCache cache{2};
    AudioThumbnail thumbnail;
    SampleWaveform waveform;
    TextEditor in, out, root, cents, testNote;
    ui::Button overview{"Full view"}, listen{"Hear source"}, measure{"Measure pitch"}, useTuning{"Use measured tuning"};
    ui::Button create{"Create instrument", ui::Icon::add};
    ui::Button hearNote{"Hear note", ui::Icon::play}, findLoop{"Find sustain loop"}, clearLoop{"Clear loop"};
    Label status, loopStatus;
    bool busy = false, ready = false, playingNote = false;
    std::uint64_t workId = 0, auditionId = 0;
};

ChromaticSampleWindow::ChromaticSampleWindow(samplerConversion::Source source, juce::AudioDeviceManager& devices,
                                             juce::Component& owner, SamplerSliceActions actions)
    : DocumentWindow("Create chromatic instrument", ui::panel, closeButton | maximiseButton)
{
    setUsingNativeTitleBar(true);
    panel = new Panel(std::move(source), devices, std::move(actions));
    setContentOwned(panel, true);
    setResizable(true, false);
    setResizeLimits(690, 400, 1800, 1100);
    centreAroundComponent(&owner, 780, 462);
    setVisible(true);
}
ChromaticSampleWindow::~ChromaticSampleWindow() { panel->closeWork(); }
void ChromaticSampleWindow::stopAudition() { panel->stopAudition(); }
void ChromaticSampleWindow::closeButtonPressed()
{
    panel->closeWork();
    setVisible(false);
}
} // namespace studio
