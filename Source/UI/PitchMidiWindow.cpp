#include "PitchMidiWindow.h"
#include "BeatReferencePlayer.h"
#include "Theme.h"
#include "../Model/AutomationText.h"
#include "../Model/MidiNoteName.h"
#include <algorithm>
#include <cmath>
#include <filesystem>

namespace studio
{
using namespace juce;
namespace
{
File reviewScratch(const String& name)
{
    std::error_code error;
    const auto path = std::filesystem::temp_directory_path(error);
    return error ? File{} : File(String::fromUTF8(path.u8string().c_str())).getChildFile(name);
}

struct PitchReference
{
    File wave = reviewScratch("Undercut pitched reference " + Uuid().toString() + ".wav");
    std::atomic<bool> active{true};
    ~PitchReference() { wave.deleteFile(); }
};

struct MixPreviewFile
{
    File folder = reviewScratch("Undercut pitched mix " + Uuid().toString());
    std::atomic<bool> active{true};
    File wave() const { return folder.getChildFile("Reviewed MIDI in mix.wav"); }
    ~MixPreviewFile() { folder.deleteRecursively(); }
};

String noteName(int note) { return MidiMessage::getMidiNoteName(note, true, true, 4); }
String secondsText(double n) { return String(n, 9).trimCharactersAtEnd("0").trimCharactersAtEnd("."); }

std::optional<double> decimal(const String& text)
{
    const auto parsed = automation::quantity(text);
    return parsed && parsed->unit.isEmpty() && std::isfinite(parsed->value) ? std::optional{parsed->value} : std::nullopt;
}
}

class PitchMidiPanel final : public Component, private ListBoxModel, private ChangeListener, private Timer
{
  public:
    PitchMidiPanel(const Session& session, int track, int clip, AudioDeviceManager& devices,
                   StringArray ids, StringArray names, int initial, bool canMuteSource, PitchMidiWindow::Begin begin,
                   PitchMidiWindow::Create create, PitchMidiWindow::Preview preview)
        : trackIds(std::move(ids)), beginPreview(std::move(begin)), createMidi(std::move(create)), renderMix(std::move(preview)),
          player(devices), thumbnail(384, formats, cache)
    {
        setOpaque(true);
        setTitle("Pitched audio to MIDI");
        setWantsKeyboardFocus(true);
        if (isPositiveAndBelow(track, int(session.tracks.size())) &&
            isPositiveAndBelow(clip, int(session.tracks[size_t(track)].clips.size())))
            sourceName = session.tracks[size_t(track)].clips[size_t(clip)].name;
        formats.registerBasicFormats();
        thumbnail.addChangeListener(this);
        for (auto* control : std::initializer_list<Component*>{&play, &playMix, &list, &pitch, &start, &end, &velocity, &include,
                                                                 &update, &add, &reset, &destination, &name, &accept, &status})
            addAndMakeVisible(control);
        if (canMuteSource) addAndMakeVisible(muteOriginal);
        muteOriginal.setButtonText("Mute original clip");
        muteOriginal.setTooltip("Silence this audio clip when you create the MIDI. The recording and its edits stay in place.");
        muteOriginal.onClick = [this] { cancelMix(); };

        for (auto* field : {&pitch, &start, &end, &velocity, &name})
        {
            field->setFont(brand::font(14));
            field->setSelectAllWhenFocused(true);
            field->onReturnKey = [this, field] { if (field != &name) updateNote(); };
            if (field != &name) field->onTextChange = [this] { cancelMix(); };
        }
        pitch.setTitle("Reviewed MIDI pitch");
        start.setTitle("Note start in seconds");
        end.setTitle("Note end in seconds");
        velocity.setTitle("MIDI velocity from 1 to 127");
        name.setTitle("New MIDI clip name");
        name.setText((sourceName.isNotEmpty() ? sourceName : String("Pitched performance")) + " MIDI", false);
        destination.setTitle("MIDI destination track");
        for (int i = 0; i < names.size(); ++i) destination.addItem(names[i], i + 1);
        if (names.size() > 0)
            destination.setSelectedId(jlimit(0, names.size() - 1, initial) + 1, dontSendNotification);
        destination.onChange = [this] { cancelMix(); refreshControls(); };
        list.setTitle("Detected and edited pitched notes");
        list.setModel(this);
        list.setRowHeight(27);
        list.setColour(ListBox::backgroundColourId, ui::bg.brighter(.06f));
        list.setOutlineThickness(1);
        list.setColour(ListBox::outlineColourId, ui::line);
        status.setFont(brand::font(13));
        status.setColour(Label::textColourId, ui::dim);
        status.setTitle("Pitch analysis status");
        include.setButtonText("Include note");
        include.onClick = [this] {
            if (auto* note = selected())
            {
                if (!note->enabled && overlaps(*note, list.getSelectedRow()))
                {
                    include.setToggleState(false, dontSendNotification);
                    message("Move this note away from other included notes before enabling it.");
                    return;
                }
                cancelMix();
                note->enabled = !note->enabled;
                include.setToggleState(note->enabled, dontSendNotification);
                refreshControls();
                list.repaint();
                repaint(waveform);
            }
        };
        update.setTooltip("Apply the edited pitch, timing and velocity to this note.");
        update.onClick = [this] { updateNote(); };
        add.setTooltip("Add a short editable note at the waveform cursor.");
        add.onClick = [this] { addNote(); };
        reset.setTooltip("Restore the original detections.");
        reset.onClick = [this] {
            cancelMix();
            review.notes = detected;
            list.updateContent();
            list.selectRow(review.notes.empty() ? -1 : 0);
            showNote();
            message("Restored the detected notes.");
            repaint(waveform);
        };
        play.setTitle("Play source audio");
        play.onClick = [this] { togglePreview(); };
        playMix.setTitle("Play reviewed MIDI in the mix");
        playMix.setTooltip("Hear the edited notes through the destination instrument and the current mixer.");
        playMix.onClick = [this] { toggleMix(); };
        accept.primary = true;
        accept.setTooltip("Place the included notes in one editable MIDI clip.");
        accept.onClick = [this] { place(); };

        setSize(850, 582);
        message("Analyzing pitches locally...");
        refreshControls();
        auto working = media;
        if (working->wave == File{}) { message("Could not open a temporary location for the audio review."); return; }
        if (!Thread::launch([safe = SafePointer<PitchMidiPanel>(this), snapshot = session, track, clip, working] {
            pitchMidi::Review found;
            auto result = Result::ok();
            try
            {
                result = pitchMidi::analyse(snapshot, track, clip, found, [working] { return !working->active.load(); }, working->wave);
            }
            catch (const std::exception&) { result = Result::fail("Could not analyze the selected audio."); }
            MessageManager::callAsync([safe, working, result, found = std::move(found)]() mutable {
                if (!safe || !working->active.load()) return;
                if (result.failed()) { safe->message(result.getErrorMessage()); return; }
                safe->install(std::move(found), working->wave);
            });
        })) message("Could not start local pitch analysis.");
    }
    ~PitchMidiPanel() override
    {
        close();
        thumbnail.removeChangeListener(this);
        list.setModel(nullptr);
    }
    std::function<void()> onDone;
    void stopPreview()
    {
        const bool wasMix = mixJob != nullptr;
        if (mixJob) mixJob->active.store(false);
        player.stop();
        if (loadedMix)
        {
            player.unload();
            loadedMix = false;
            loadedSource = false;
        }
        mixJob.reset();
        stopTimer();
        play.setButtonText("Play source");
        play.glyph = ui::Icon::play;
        play.repaint();
        playMix.setButtonText("Play in mix");
        playMix.glyph = ui::Icon::play;
        playMix.repaint();
        if (wasMix) message("Mix preview stopped.");
        repaint(waveform);
    }
    void close()
    {
        if (!media) return;
        media->active.store(false);
        stopPreview();
        player.unload();
        thumbnail.clear();
        media.reset();
    }
    void resized() override
    {
        auto r = getLocalBounds().reduced(18, 12);
        auto heading = r.removeFromTop(51);
        playMix.setBounds(heading.removeFromRight(124).reduced(0, 9));
        heading.removeFromRight(8);
        play.setBounds(heading.removeFromRight(126).reduced(0, 9));
        waveform = r.removeFromTop(jlimit(108, 184, r.getHeight() / 3));
        r.removeFromTop(9);
        auto footer = r.removeFromBottom(36);
        accept.setBounds(footer.removeFromRight(129));
        footer.removeFromRight(8);
        reset.setBounds(footer.removeFromRight(123));
        status.setBounds(footer.reduced(0, 2).withTrimmedRight(10));
        r.removeFromBottom(10);
        auto output = r.removeFromBottom(32);
        destination.setBounds(output.removeFromLeft(jmin(300, output.getWidth() / 2)));
        output.removeFromLeft(8);
        if (muteOriginal.isVisible()) muteOriginal.setBounds(output.removeFromRight(148).withTrimmedLeft(8));
        name.setBounds(output);
        r.removeFromBottom(21);
        auto edits = r.removeFromBottom(30);
        add.setBounds(edits.removeFromRight(95));
        edits.removeFromRight(7);
        update.setBounds(edits.removeFromRight(105));
        edits.removeFromRight(7);
        include.setBounds(edits.removeFromRight(103));
        edits.removeFromRight(10);
        const auto fieldWidth = jmin(98, jmax(42, (edits.getWidth() - 18) / 4));
        for (auto* field : {&pitch, &start, &end, &velocity})
        {
            field->setBounds(edits.removeFromLeft(fieldWidth));
            edits.removeFromLeft(6);
        }
        r.removeFromBottom(24);
        header = r.removeFromTop(24);
        list.setBounds(r);
    }
    void paint(Graphics& g) override
    {
        g.fillAll(ui::bg);
        ui::label(g, sourceName.isEmpty() ? "Pitched audio to MIDI" : sourceName,
                  {18, 9, play.getX() - 30, 28}, 21, ui::text, true);
        ui::label(g, "One-note bass or lead", {18, 38, play.getX() - 30, 22}, 13, ui::dim);
        g.setColour(ui::bg.brighter(.15f));
        g.fillRoundedRectangle(waveform.toFloat(), 5.f);
        paintWave(g);
        g.setColour(ui::bg.brighter(.22f));
        g.fillRect(header);
        auto labels = columns(header);
        const std::array<const char*, 5> captions{"Pitch", "Start (s)", "End (s)", "Velocity", "Status"};
        for (size_t i = 0; i < captions.size(); ++i) ui::label(g, captions[i], labels[i], 12, ui::dim);
        auto caption = [&](const Component& field, const String& label) {
            auto rect = field.getBounds().translated(0, -17).withHeight(17);
            ui::eyebrow(g, label, rect);
        };
        caption(pitch, "PITCH"); caption(start, "START (S)"); caption(end, "END (S)");
        caption(velocity, "VELOCITY"); caption(destination, "DESTINATION"); caption(name, "MIDI CLIP NAME");
    }
    void mouseDown(const MouseEvent& e) override
    {
        if (!ready || !waveform.contains(e.getPosition())) return;
        grabKeyboardFocus();
        const auto view = waveform.reduced(8, 4);
        cursor = jlimit(0., review.duration, (e.position.x - view.getX()) * review.duration / jmax(1, view.getWidth()));
        const auto found = std::find_if(review.notes.begin(), review.notes.end(), [&](const auto& note) {
            return note.enabled && note.startSeconds <= cursor && cursor < note.endSeconds;
        });
        if (found != review.notes.end()) list.selectRow(int(found - review.notes.begin()));
        player.seek(cursor);
        repaint(waveform);
    }
    bool keyPressed(const KeyPress& key) override
    {
        if (key.isKeyCode(KeyPress::spaceKey))
        {
            if (mixJob) toggleMix();
            else togglePreview();
            return true;
        }
        return false;
    }

  private:
    pitchMidi::Review review;
    std::vector<pitchMidi::ReviewedNote> detected;
    String sourceName;
    StringArray trackIds;
    PitchMidiWindow::Begin beginPreview;
    PitchMidiWindow::Create createMidi;
    PitchMidiWindow::Preview renderMix;
    std::shared_ptr<PitchReference> media = std::make_shared<PitchReference>();
    std::shared_ptr<MixPreviewFile> mixJob;
    BeatReferencePlayer player;
    AudioFormatManager formats;
    AudioThumbnailCache cache{2};
    AudioThumbnail thumbnail;
    ListBox list;
    ComboBox destination;
    TextEditor pitch, start, end, velocity, name;
    ToggleButton include, muteOriginal;
    ui::Button play{"Play source", ui::Icon::play}, playMix{"Play in mix", ui::Icon::play}, update{"Apply note"}, add{"Add note"},
        reset{"Reset notes"}, accept{"Create MIDI"};
    Label status;
    Rectangle<int> waveform, header;
    double cursor = 0.;
    bool ready = false, canPlay = false, loadedSource = false, loadedMix = false;

    void message(const String& text)
    {
        status.setText(text, dontSendNotification);
        status.setTooltip(text);
    }
    void install(pitchMidi::Review found, const File& wave)
    {
        review = std::move(found);
        detected = review.notes;
        ready = true;
        canPlay = loadedSource = player.load(wave).wasOk();
        thumbnail.setSource(new FileInputSource(wave));
        list.updateContent();
        if (!review.notes.empty()) list.selectRow(0);
        showNote();
        message(review.notes.empty() ? "No steady notes found. Click the waveform to add a note."
                                     : "Review the pitches and timing, then create the MIDI clip.");
        repaint();
    }
    pitchMidi::ReviewedNote* selected()
    {
        const auto index = list.getSelectedRow();
        return isPositiveAndBelow(index, int(review.notes.size())) ? &review.notes[size_t(index)] : nullptr;
    }
    void showNote()
    {
        auto* note = selected();
        pitch.setText(note ? noteName(note->pitch) : String{}, false);
        start.setText(note ? secondsText(note->startSeconds) : String{}, false);
        end.setText(note ? secondsText(note->endSeconds) : String{}, false);
        velocity.setText(note ? String(roundToInt(note->velocity * 127.f)) : String{}, false);
        include.setToggleState(note && note->enabled, dontSendNotification);
        refreshControls();
        repaint(waveform);
    }
    void refreshControls()
    {
        const bool hasNote = ready && selected() != nullptr;
        for (auto* field : {&pitch, &start, &end, &velocity}) field->setEnabled(hasNote);
        include.setEnabled(hasNote);
        update.setEnabled(hasNote);
        play.setEnabled(canPlay);
        add.setEnabled(ready);
        reset.setEnabled(ready);
        const bool canCreate = ready && destination.getSelectedId() > 0 &&
            std::any_of(review.notes.begin(), review.notes.end(), [](const auto& note) { return note.enabled; });
        accept.setEnabled(canCreate);
        playMix.setEnabled(canCreate);
        muteOriginal.setEnabled(ready);
    }
    bool overlaps(const pitchMidi::ReviewedNote& note, int except) const
    {
        for (int index = 0; index < int(review.notes.size()); ++index)
        {
            const auto& other = review.notes[size_t(index)];
            if (index != except && other.enabled &&
                other.startSeconds < note.endSeconds && note.startSeconds < other.endSeconds) return true;
        }
        return false;
    }
    void putNote(pitchMidi::ReviewedNote note, int replacing = -1)
    {
        cancelMix();
        if (replacing >= 0) review.notes.erase(review.notes.begin() + replacing);
        const auto at = std::lower_bound(review.notes.begin(), review.notes.end(), note.startSeconds,
            [](const auto& entry, double time) { return entry.startSeconds < time; });
        const auto index = int(at - review.notes.begin());
        review.notes.insert(at, note);
        list.updateContent();
        list.selectRow(index);
        showNote();
        list.repaint();
    }
    bool updateNote()
    {
        const auto index = list.getSelectedRow();
        const auto* before = selected();
        if (!before) return false;
        auto note = *before;
        auto key = parseMidiNoteName(pitch.getText().trim());
        const auto numeric = pitch.getText().trim();
        if (!key && numeric.isNotEmpty() && numeric.length() <= 3 && numeric.containsOnly("0123456789"))
        {
            const auto value = numeric.getIntValue();
            if (isPositiveAndBelow(value, 128)) key = value;
        }
        const auto first = start.getText() == secondsText(note.startSeconds) ? std::optional{note.startSeconds} : decimal(start.getText());
        const auto last = end.getText() == secondsText(note.endSeconds) ? std::optional{note.endSeconds} : decimal(end.getText());
        const auto level = velocity.getText().trim();
        if (!key || !first || !last || *first < 0. || *last > review.duration || *last <= *first ||
            level.isEmpty() || level.length() > 3 || !level.containsOnly("0123456789") ||
            level.getIntValue() < 1 || level.getIntValue() > 127)
        {
            message("Enter a pitch, increasing times inside the source, and a velocity from 1 to 127.");
            return false;
        }
        note.pitch = *key;
        note.startSeconds = *first;
        note.endSeconds = *last;
        if (level.getIntValue() != roundToInt(note.velocity * 127.f))
            note.velocity = float(level.getIntValue()) / 127.f;
        if (note.enabled && overlaps(note, index))
        {
            message("Included notes must fit one at a time. Adjust the note boundaries.");
            return false;
        }
        putNote(note, index);
        message("Updated the reviewed note.");
        return true;
    }
    void addNote()
    {
        if (!ready) return;
        pitchMidi::ReviewedNote note;
        note.startSeconds = cursor;
        note.endSeconds = std::min(review.duration, cursor + .2);
        note.pitch = selected() ? selected()->pitch : 45;
        note.velocity = 100.f / 127.f;
        note.enabled = true;
        for (const auto& existing : review.notes)
            if (existing.enabled && existing.startSeconds > cursor)
                note.endSeconds = std::min(note.endSeconds, existing.startSeconds);
        if (note.endSeconds <= cursor || overlaps(note, -1))
        {
            message("Choose an empty spot in the waveform before adding a note.");
            return;
        }
        putNote(note);
        pitch.grabKeyboardFocus();
        pitch.selectAll();
        message("Added a note. Set its pitch and length, then choose Apply note.");
    }
    void place()
    {
        const int id = destination.getSelectedId() - 1;
        if (!ready || !isPositiveAndBelow(id, trackIds.size())) return;
        if (selected() && !updateNote()) return;
        stopPreview();
        const auto result = createMidi(review, options(id));
        if (result.failed()) { message(result.getErrorMessage()); return; }
        if (onDone) onDone();
    }
    void togglePreview()
    {
        if (!canPlay || !media) return;
        if (player.playing() && !loadedMix) { cursor = player.position(); stopPreview(); return; }
        if (beginPreview && !beginPreview()) { message("Finish the active recording before auditioning."); return; }
        if (!loadedSource)
        {
            if (auto result = player.load(media->wave); result.failed()) { message(result.getErrorMessage()); return; }
            loadedSource = true;
        }
        auto result = player.play(cursor >= review.duration ? 0. : cursor);
        if (result.failed()) { message(result.getErrorMessage()); return; }
        play.setButtonText("Stop source");
        play.glyph = ui::Icon::stop;
        play.repaint();
        startTimerHz(30);
    }
    pitchMidi::Options options(int index) const
    {
        return {trackIds[index], name.getText().trim(), muteOriginal.isVisible() && muteOriginal.getToggleState()};
    }
    void cancelMix()
    {
        if (mixJob) stopPreview();
    }
    void toggleMix()
    {
        if (mixJob) { stopPreview(); return; }
        const int id = destination.getSelectedId() - 1;
        if (!ready || !isPositiveAndBelow(id, trackIds.size()) || (selected() && !updateNote())) return;
        if (beginPreview && !beginPreview()) { message("Finish the active recording before auditioning."); return; }
        auto job = std::make_shared<MixPreviewFile>();
        if (job->folder == File{}) { message("Could not open a temporary location for the mix preview."); return; }
        if (auto result = job->folder.createDirectory(); result.failed()) { message(result.getErrorMessage()); return; }
        mixJob = job;
        playMix.setButtonText("Cancel preview");
        playMix.glyph = ui::Icon::stop;
        playMix.repaint();
        message("Preparing the reviewed MIDI through the current mix...");
        auto result = renderMix(review, options(id), job->wave(), {job, &job->active},
            [safe = SafePointer<PitchMidiPanel>(this), job](String issue) {
                if (!safe || safe->mixJob != job) return;
                if (issue.isEmpty()) issue = safe->player.load(job->wave()).getErrorMessage();
                if (issue.isEmpty())
                {
                    safe->loadedSource = false;
                    safe->loadedMix = true;
                    issue = safe->player.play(safe->cursor >= safe->review.duration ? 0. : safe->cursor).getErrorMessage();
                }
                if (issue.isNotEmpty()) { safe->stopPreview(); safe->message(issue); return; }
                safe->playMix.setButtonText("Stop mix");
                safe->message("Playing the reviewed MIDI in the mix.");
                safe->startTimerHz(30);
            });
        if (result.failed()) { stopPreview(); message(result.getErrorMessage()); }
    }
    void paintWave(Graphics& g)
    {
        if (!ready || review.duration <= 0.) return;
        auto view = waveform.reduced(8, 4);
        g.setColour(Colour(0xff5b6178));
        thumbnail.drawChannels(g, view, 0., review.duration, .85f);
        if (!review.notes.empty())
        {
            const auto extremes = std::minmax_element(review.notes.begin(), review.notes.end(),
                [](const auto& a, const auto& b) { return a.pitch < b.pitch; });
            const int low = extremes.first->pitch - 3, high = extremes.second->pitch + 3;
            const auto left = [&](double time) { return view.getX() + float(time / review.duration) * view.getWidth(); };
            for (size_t i = 0; i < review.notes.size(); ++i)
            {
                const auto& note = review.notes[i];
                const float y = view.getY() + float(high - note.pitch) * view.getHeight() / float(high - low);
                const float height = int(i) == list.getSelectedRow() ? 8.f : 5.f;
                g.setColour(note.enabled ? (int(i) == list.getSelectedRow() ? ui::text : ui::accent) : ui::dim.withAlpha(.5f));
                g.fillRoundedRectangle(left(note.startSeconds), y - height * .5f,
                                       jmax(2.f, left(note.endSeconds) - left(note.startSeconds)), height, 2.f);
            }
        }
        g.setColour(ui::text.withAlpha(.55f));
        g.drawVerticalLine(view.getX() + roundToInt(cursor / review.duration * view.getWidth()), float(view.getY()), float(view.getBottom()));
    }
    static std::array<Rectangle<int>, 5> columns(Rectangle<int> row)
    {
        row = row.reduced(9, 0);
        const int width = row.getWidth() / 5;
        return {row.removeFromLeft(width), row.removeFromLeft(width), row.removeFromLeft(width),
                row.removeFromLeft(width), row};
    }
    int getNumRows() override { return int(review.notes.size()); }
    void paintListBoxItem(int row, Graphics& g, int width, int height, bool isSelected) override
    {
        if (!isPositiveAndBelow(row, int(review.notes.size()))) return;
        if (isSelected) g.fillAll(ui::accent.withAlpha(.2f));
        const auto& note = review.notes[size_t(row)];
        const auto cells = columns({0, 0, width, height});
        const auto colour = note.enabled ? ui::text : ui::dim;
        ui::label(g, noteName(note.pitch), cells[0], 13, colour, true);
        ui::label(g, String(note.startSeconds, 3), cells[1], 13, colour);
        ui::label(g, String(note.endSeconds, 3), cells[2], 13, colour);
        ui::label(g, String(roundToInt(note.velocity * 127.f)), cells[3], 13, colour);
        ui::label(g, note.enabled ? "Included" : "Excluded", cells[4], 12, note.enabled ? ui::accent : ui::dim);
    }
    void selectedRowsChanged(int) override { showNote(); }
    void listBoxItemDoubleClicked(int index, const MouseEvent&) override
    {
        if (!isPositiveAndBelow(index, int(review.notes.size()))) return;
        cursor = review.notes[size_t(index)].startSeconds;
        player.seek(cursor);
        repaint(waveform);
    }
    void changeListenerCallback(ChangeBroadcaster*) override { repaint(waveform); }
    void timerCallback() override
    {
        cursor = player.position();
        if (player.playing()) repaint(waveform);
        else stopPreview();
    }
};

PitchMidiWindow::PitchMidiWindow(const Session& session, int track, int clip, AudioDeviceManager& devices,
                                 StringArray ids, StringArray names, int selected, bool canMuteSource, Begin begin,
                                 Create create, Preview preview)
    : DocumentWindow("Pitched audio to MIDI", ui::bg, DocumentWindow::closeButton | DocumentWindow::maximiseButton)
{
    setUsingNativeTitleBar(true);
    panel = new PitchMidiPanel(session, track, clip, devices, std::move(ids), std::move(names), selected, canMuteSource,
                               std::move(begin), std::move(create), std::move(preview));
    panel->onDone = [this] { closeButtonPressed(); };
    setContentOwned(panel, true);
    setResizable(true, false);
    setResizeLimits(660, 470, 1500, 1080);
    centreWithSize(850, 582);
    setVisible(true);
}
PitchMidiWindow::~PitchMidiWindow()
{
    clearContentComponent();
    panel = nullptr;
}
void PitchMidiWindow::closeButtonPressed()
{
    if (panel) panel->close();
    setVisible(false);
}
void PitchMidiWindow::stopPreview()
{
    if (panel) panel->stopPreview();
}
}
