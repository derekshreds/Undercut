#include "MidiTakeEditor.h"
#include "../Engine/MidiTakeCompare.h"
#include "ArrangementGraphics.h"
#include "MeterGrid.h"
#include <cmath>
#include <filesystem>
#include <map>
#include <set>

namespace studio
{
using namespace juce;
namespace
{
using arrangementGraphics::label;
using arrangementGraphics::metric;
const Colour base{0xff12161c}, slab{0xff1a202a}, field{0xff10151d}, grid{0xff303a48}, ink{0xfff1f2f4},
    muted{0xffaab5c5};
const Colour pigments[]{Colour(0xff8cabff), Colour(0xff79d9b9), Colour(0xffefa377), Colour(0xffbb98f0),
                        Colour(0xfff0cb73), Colour(0xffe297b4), Colour(0xff72cbdc)};
constexpr double epsilon = 1.e-8;
constexpr int releaseVelocityChoice = 1000;
bool sameSections(const std::vector<MidiCompRange> &a, const std::vector<MidiCompRange> &b)
{
    if (a.size() != b.size())
        return false;
    for (size_t i = 0; i < a.size(); ++i)
        if (a[i].takeId != b[i].takeId || std::abs(a[i].start - b[i].start) > epsilon ||
            std::abs(a[i].end - b[i].end) > epsilon)
            return false;
    return true;
}
String laneName(const String &name)
{
    auto suffix = String::fromUTF8(" · Pass ");
    auto n = name.lastIndexOf(suffix);
    if (n > 0 && name.substring(n + suffix.length()).containsOnly("0123456789"))
        return "Pass " + name.substring(n + suffix.length()) + " / " + name.substring(0, n);
    return name;
}
String ccName(int n)
{
    switch (n)
    {
    case 1:
        return "Mod wheel";
    case 2:
        return "Breath";
    case 7:
        return "Volume";
    case 10:
        return "Pan";
    case 11:
        return "Expression";
    case 64:
        return "Sustain";
    case 74:
        return "Timbre";
    default:
        return "CC " + String(n);
    }
}
} // namespace
Colour midiTakeColour(size_t index)
{
    return pigments[index % std::size(pigments)];
}
File originalMidiTakeFile(const File &project, const Clip &clip, const String &takeId)
{
    String name = clip.file;
    if (!clip.midiComp.takes.empty())
    {
        const auto &takes = clip.midiComp.takes;
        auto take = std::find_if(takes.begin(), takes.end(), [&](const auto &v) { return v.id == takeId; });
        if (take == takes.end() || take->edited)
            return {};
        name = take->file;
    }
    else if (takeId.isNotEmpty())
        return {};
    if (project == File{} || name.isEmpty() || name.startsWithChar('~') || name.containsChar(':'))
        return {};
    namespace fs = std::filesystem;
    const auto relative = fs::u8path(name.replaceCharacter('\\', '/').toRawUTF8());
    if (relative.has_root_path())
        return {};
    for (const auto &part : relative)
        if (part.empty() || part == ".." || part == ".")
            return {};
    std::error_code error;
    const auto basePath = fs::canonical(fs::u8path(project.getFullPathName().toRawUTF8()), error);
    if (error)
        return {};
    const auto source = fs::canonical(basePath / relative, error);
    if (error)
        return {};
    const auto inside = source.lexically_relative(basePath);
    if (inside.empty() || inside == "." || inside.has_root_path() || *inside.begin() == "..")
        return {};
    const auto file = File(String::fromUTF8(source.u8string().c_str()));
    return file.hasFileExtension("mid;midi") && file.existsAsFile() ? file : File{};
}
MidiTakeEditor::MidiTakeEditor(Session &s, String tid, String cid)
    : session(s), project(s.folder), trackId(std::move(tid)), clipId(std::move(cid)), map(s)
{
    setTitle("MIDI take lanes");
    setOpaque(true);
    setWantsKeyboardFocus(true);
    for (auto *item : std::initializer_list<Component *>{&picker, &signal, &sectionPicker, &start, &end, &import,
                                                         &piano, &rename, &preview, &compare, &play, &whole, &use,
                                                         &snapping, &out, &in, &fitButton, &hbar, &vbar})
        addAndMakeVisible(item);
    addChildComponent(nameField);
    for (auto *bar : {&hbar, &vbar})
    {
        arrangementGraphics::scrollbar(*bar);
        bar->addListener(this);
    }
    auto button = [](ui::Button &b, const String &title, const String &tip)
    {
        b.setTitle(title);
        b.setTooltip(tip);
        b.setWantsKeyboardFocus(true);
    };
    button(import, "Import MIDI takes", "Add local MIDI performances at the beginning of this clip.");
    button(piano, "Open comp in piano roll",
           "Edit the audible comp as a new take. The original performances are retained.");
    button(rename, "MIDI take actions",
           "Rename the take, reveal its complete original recording, export its MIDI performance or review its "
           "generation score.");
    button(whole, "Use whole MIDI take", "Use the selected take across its recorded coverage.");
    button(preview, "Audition MIDI take", "Listen to this source through its track instrument from the cursor.");
    button(compare, "Compare MIDI takes",
           "Compare the selected range in the mix, or audition two complete source takes.");
    button(play, "Play MIDI comp", "Play the assembled performance in the arrangement from the cursor.");
    button(use, "Use MIDI take for range", "Use the selected take between the entered positions.");
    button(snapping, "Snap MIDI take edits",
           "Snap swipes and typed positions to the project grid. Hold Alt while dragging for free timing.");
    button(out, "Zoom out MIDI takes", "Show more of the performance.");
    button(in, "Zoom in MIDI takes", "Zoom around the clip cursor.");
    button(fitButton, "Fit MIDI takes", "Fit the full clip.");
    snapping.setClickingTogglesState(true);
    snapping.setToggleState(true, dontSendNotification);
    snapping.active = true;
    snapping.onClick = [this]
    {
        snapping.active = snapping.getToggleState();
        snapping.repaint();
    };
    import.onClick = [this]
    {
        if (editable() && onImport)
        {
            stopAudition();
            onImport();
        }
    };
    piano.onClick = [this]
    {
        if (editable() && onOpenPiano)
        {
            stopAudition();
            onOpenPiano();
        }
    };
    picker.setTitle("Selected MIDI take");
    picker.setTooltip("Select a source performance.");
    picker.onChange = [this]
    {
        if (!loading)
            picked(picker.getSelectedId() - 1);
    };
    sectionPicker.setTitle("Active MIDI comp section");
    sectionPicker.setTooltip("Choose a comp section to inspect its source and exact start and end positions.");
    sectionPicker.onChange = [this]
    {
        const auto i = sectionPicker.getSelectedId() - 1;
        if (loading || !isPositiveAndBelow(i, int(sections.size())))
            return;
        const auto part = sections[size_t(i)];
        const auto source = rowIndex(part.takeId);
        if (source >= 0)
            picked(source);
        cursor = part.start;
        setRange(part.start, part.end);
        if (cursor < view || cursor > view + span)
            updateView(cursor, span);
        repaint();
    };
    signal.setTitle("MIDI expression display");
    signal.setTooltip(
        "Show note-on velocity at each attack, release velocity at each key-up, or a recorded controller.");
    signal.onChange = [this]
    {
        signalIndex = signal.getSelectedId() == releaseVelocityChoice ? -2 : signal.getSelectedId() - 2;
        repaint();
    };
    rename.onClick = [this] { takeMenu(rename.getBounds()); };
    whole.onClick = [this] { useRange(true); };
    use.onClick = [this] { useRange(false); };
    preview.onClick = [this] { toggleAudition(); };
    compare.onClick = [this] { compareMenu(); };
    play.onClick = [this]
    {
        if (onPlayComp)
        {
            stopAudition();
            onPlayComp(clipBeat + cursor);
        }
    };
    out.onClick = [this] { seekView(1.6, cursor); };
    in.onClick = [this] { seekView(1. / 1.6, cursor); };
    fitButton.onClick = [this]
    {
        fit = true;
        updateView(0, length);
    };
    start.setTitle("MIDI comp range start");
    end.setTitle("MIDI comp range end");
    for (auto *f : {&start, &end})
    {
        f->setTooltip("Project position in bar.beat.tick, or +quarter beats from this clip's start.");
        f->setSelectAllWhenFocused(true);
        f->setInputRestrictions(24, "+0123456789.");
        f->setJustification(Justification::centred);
        f->onReturnKey = [this] { useRange(false); };
    }
    nameField.setTitle("MIDI take name");
    nameField.setSelectAllWhenFocused(true);
    nameField.setInputRestrictions(100);
    nameField.onReturnKey = [this] { renameFinish(true); };
    nameField.onEscapeKey = [this] { renameFinish(false); };
    nameField.onFocusLost = [this] { renameFinish(true); };
    refresh();
    setSize(936, 546);
}
MidiTakeEditor::~MidiTakeEditor()
{
    stopAudition();
    hbar.removeListener(this);
    vbar.removeListener(this);
}
Clip *MidiTakeEditor::clip() const
{
    if (project != session.folder)
        return nullptr;
    for (auto &t : session.tracks)
        if (t.id == trackId && t.type == "midi" && !t.freeze)
            for (auto &c : t.clips)
                if (c.id == clipId)
                    return &c;
    return nullptr;
}
bool MidiTakeEditor::valid() const
{
    return clip() != nullptr;
}
bool MidiTakeEditor::editable() const
{
    return valid() && (!canEdit || canEdit());
}
int MidiTakeEditor::rowIndex(const String &id) const
{
    auto it = rowNumbers.find(id);
    return it == rowNumbers.end() ? -1 : it->second;
}
void MidiTakeEditor::cachePerformance(Row &r, const std::vector<Note> &notes,
                                      const std::vector<MidiControl> &controls)
{
    r.notes = notes;
    r.maxNoteLength = 0;
    r.traces.clear();
    std::stable_sort(r.notes.begin(), r.notes.end(),
                     [](const Note &a, const Note &b) { return a.beat < b.beat; });
    for (const auto &n : r.notes)
        r.maxNoteLength = jmax(r.maxNoteLength, n.length);
    std::map<std::tuple<MidiControlType, int, int>, size_t> streams;
    for (const auto &k : controls)
    {
        const int number = k.type == MidiControlType::cc ? k.number : 0;
        const int voice = k.channel * 128 + (k.type == MidiControlType::polyPressure ? k.number : 0);
        auto added = streams.emplace(std::make_tuple(k.type, number, voice), r.traces.size());
        if (added.second)
            r.traces.push_back({k.type, number, {}});
        r.traces[added.first->second].points.emplace_back(k.beat, k.value);
    }
    for (auto &trace : r.traces)
        std::stable_sort(trace.points.begin(), trace.points.end(),
                         [](auto &a, auto &b) { return a.first < b.first; });
}
void MidiTakeEditor::cacheVisible(const Clip &c, Range<int> visible)
{
    for (auto it = cachedRows.begin(); it != cachedRows.end();)
    {
        if (visible.contains(*it))
        {
            ++it;
            continue;
        }
        auto &r = rows[size_t(*it)];
        std::vector<Note>().swap(r.notes);
        std::vector<Trace>().swap(r.traces);
        it = cachedRows.erase(it);
    }
    for (int i = visible.getStart(); i < visible.getEnd(); ++i)
        if (cachedRows.insert(i).second)
        {
            auto &r = rows[size_t(i)];
            if (c.midiComp.takes.empty())
                cachePerformance(r, c.notes, c.controls);
            else if (isPositiveAndBelow(i, int(c.midiComp.takes.size())))
            {
                auto &source = c.midiComp.takes[size_t(i)];
                if (source.id == r.id)
                    cachePerformance(r, source.notes, source.controls);
            }
        }
}
void MidiTakeEditor::changed()
{
    const auto before = revision;
    SafePointer<MidiTakeEditor> safe(this);
    if (onChange)
        onChange();
    if (safe && safe->revision == before)
        safe->refresh();
}
void MidiTakeEditor::refresh()
{
    auto *c = clip();
    if (!c)
    {
        stopAudition();
        return;
    }
    map = ConductorMap(session);
    const bool initial = rows.empty();
    clipBeat = c->beat;
    length = c->length;
    drag = Drag::none;
    low = 127;
    high = 0;
    std::set<std::pair<MidiControlType, int>> present;
    float minLift = 1.f, maxLift = 0.f;
    ++revision;
    rows.clear();
    rowNumbers.clear();
    cachedRows.clear();
    sections = midiComp::visibleRanges(*c);
    auto describe = [&](Row &r, const std::vector<Note> &notes, const std::vector<MidiControl> &controls)
    {
        r.noteCount = int(notes.size());
        for (const auto &n : notes)
            if (r.origin + n.beat < length && r.origin + n.beat + n.length > 0)
            {
                low = jmin(low, n.pitch);
                high = jmax(high, n.pitch);
                minLift = jmin(minLift, n.releaseVelocity);
                maxLift = jmax(maxLift, n.releaseVelocity);
            }
        for (const auto &k : controls)
            if (r.origin + k.beat <= length)
                present.emplace(k.type, k.type == MidiControlType::cc ? k.number : 0);
    };
    comp = {};
    comp.name = c->name;
    comp.coverage = {0, length};
    cachePerformance(comp, c->notes, {});
    rows.reserve(jmax(size_t(1), c->midiComp.takes.size()));
    for (const auto &take : c->midiComp.takes)
    {
        Row r;
        r.id = take.id;
        r.name = take.name;
        r.origin = take.start - c->midiComp.viewStart;
        r.coverage = Range<double>(r.origin, r.origin + take.length).getIntersectionWith({0, length});
        r.colour = midiTakeColour(rows.size());
        r.detail = take.file;
        describe(r, take.notes, take.controls);
        rowNumbers.emplace(r.id, int(rows.size()));
        rows.push_back(std::move(r));
    }
    if (rows.empty())
    {
        Row r;
        r.name = "Original";
        r.colour = pigments[0];
        r.coverage = {0, length};
        describe(r, c->notes, c->controls);
        rowNumbers.emplace(r.id, 0);
        rows.push_back(std::move(r));
        sections = {{"", 0, length}};
    }
    if (high < low)
    {
        low = 48;
        high = 72;
    }
    else
    {
        const int spacing = jmax(2, (13 - (high - low)) / 2);
        low = jmax(0, low - spacing);
        high = jmin(127, high + spacing);
    }
    const String shown = signal.getText();
    loading = true;
    picker.clear(dontSendNotification);
    signal.clear(dontSendNotification);
    signals.clear();
    signal.addItem("Velocity", 1);
    signal.addItem("Release velocity", releaseVelocityChoice);
    for (const auto &entry : present)
    {
        auto [type, n] = entry;
        String title = type == MidiControlType::pitchBend         ? "Pitch bend"
                       : type == MidiControlType::channelPressure ? "Channel pressure"
                       : type == MidiControlType::polyPressure    ? "Poly pressure"
                                                                  : ccName(n);
        signals.push_back({type, n, title});
        signal.addItem(title, int(signals.size()) + 1);
    }
    const bool variedRelease = initial && maxLift - minLift > .4f;
    int expression = shown == "Release velocity" || variedRelease ? releaseVelocityChoice : 1;
    for (size_t i = 0; i < signals.size(); ++i)
        if (signals[i].name == shown ||
            (initial && !variedRelease && signals[i].type == MidiControlType::pitchBend))
            expression = int(i) + 2;
    signal.setSelectedId(expression, dontSendNotification);
    signalIndex = expression == releaseVelocityChoice ? -2 : expression - 2;
    for (size_t i = 0; i < rows.size(); ++i)
        picker.addItem(String(int(i) + 1).paddedLeft('0', 2) + "   " + laneName(rows[i].name), int(i) + 1);
    sectionPicker.clear(dontSendNotification);
    for (size_t i = 0; i < sections.size(); ++i)
    {
        auto from = timeline::musicalPosition(c->beat + sections[i].start, map);
        const int source = rowIndex(sections[i].takeId);
        auto title = source >= 0 ? laneName(rows[size_t(source)].name) : String("Silence");
        sectionPicker.addItem(String(int(i + 1)).paddedLeft('0', 2) + "   " + from + " / " + title, int(i + 1));
    }
    sectionPicker.setTextWhenNothingSelected("Sections");
    sectionPicker.setSelectedId(0, dontSendNotification);
    loading = false;
    picked(jmax(0, rowIndex(selected)), false);
    if (initial)
        setRange(0, length);
    else
        setRange(jlimit(0., length, rangeA), jlimit(0., length, rangeB));
    cursor = jlimit(0., length, cursor);
    updateView(fit ? 0 : view, fit ? length : span);
    resized();
    repaint();
}
void MidiTakeEditor::selectTake(const String &id)
{
    if (auto index = rowIndex(id); index >= 0)
        picked(index);
}
void MidiTakeEditor::picked(int i, bool switchAudition)
{
    if (!isPositiveAndBelow(i, int(rows.size())))
        return;
    const auto &r = rows[size_t(i)];
    bool changed = selected != r.id;
    selected = r.id;
    picker.setSelectedId(i + 1, dontSendNotification);
    picker.setTooltip(r.name + (r.detail.isNotEmpty() ? " / " + r.detail : String()) + " / " +
                      timeline::musicalPosition(clipBeat + r.coverage.getStart(), map) + " to " +
                      timeline::musicalPosition(clipBeat + r.coverage.getEnd(), map));
    if (laneArea.getHeight() > 0)
    {
        const double scroll = vbar.getCurrentRangeStart();
        if (i * rowHeight < scroll)
            vbar.setCurrentRangeStart(i * rowHeight);
        else if ((i + 1) * rowHeight > scroll + laneArea.getHeight())
            vbar.setCurrentRangeStart((i + 1) * rowHeight - laneArea.getHeight());
    }
    if (changed && switchAudition && previewStarted)
    {
        stopAudition();
        toggleAudition();
    }
    updateButtons();
    repaint();
}
void MidiTakeEditor::updateButtons()
{
    const bool projectGrid = timeline::step(session) > 0.;
    snapping.setEnabled(projectGrid);
    snapping.setButtonText(projectGrid ? "Snap" : "Free");
    const bool allowed = editable();
    displayedEditable = allowed;
    const bool active = previewStarted && (!isAuditioning || isAuditioning());
    if (previewStarted && !active)
        previewStarted = false;
    preview.active = active;
    preview.setButtonText(active ? "Stop take" : "Audition");
    preview.repaint();
    const int source = rowIndex(selected);
    const auto coverage = source >= 0 ? rows[size_t(source)].coverage : Range<double>{};
    const bool hasRange = !coverage.isEmpty();
    whole.setEnabled(allowed && hasRange && rows.size() > 1);
    use.setEnabled(whole.isEnabled());
    rename.setEnabled(allowed);
    preview.setEnabled(allowed && hasRange && selected.isNotEmpty() && bool(onAudition));
    const bool sourcesOverlap = onCompare && std::any_of(rows.begin(), rows.end(), [&](const Row& row) {
        return row.id != selected && !row.coverage.getIntersectionWith(coverage).isEmpty();
    });
    compare.setEnabled(allowed && ((rows.size() > 1 && hasRange && bool(onCompareRange)) || sourcesOverlap));
    piano.setEnabled(allowed && bool(onOpenPiano));
    import.setEnabled(allowed && bool(onImport));
    play.setEnabled(bool(onPlayComp));
    const bool running = !active && isPlaying && isPlaying();
    play.active = running;
    play.setButtonText(running ? "Stop comp" : "Play comp");
    play.repaint();
}
void MidiTakeEditor::stopAudition()
{
    if (!previewStarted)
        return;
    previewStarted = false;
    if (onStopAudition && (!isAuditioning || isAuditioning()))
        onStopAudition();
    preview.active = false;
    preview.setButtonText("Audition");
    preview.repaint();
}
void MidiTakeEditor::toggleAudition()
{
    if (previewStarted)
    {
        stopAudition();
        return;
    }
    auto i = rowIndex(selected);
    if (i < 0 || !onAudition || !editable())
        return;
    auto covered = rows[size_t(i)].coverage;
    if (covered.isEmpty())
        return;
    double local = covered.contains(cursor) ? cursor : covered.getStart();
    auto r = onAudition(selected, clipBeat + local);
    previewStarted = r.wasOk();
    notice = r.getErrorMessage();
    updateButtons();
    repaint();
}
void MidiTakeEditor::compareMenu()
{
    if ((!onCompare && !onCompareRange) || !editable())
        return;
    PopupMenu m;
    StringArray ids;
    const auto active = rowIndex(selected);
    if (active < 0)
        return;
    const auto coverage = rows[size_t(active)].coverage;
    constexpr int inMix = 1, throughTrack = 2, firstSource = 3;
    if (onCompareRange && rows.size() > 1)
    {
        m.addSectionHeader("Current comp and selected take");
        m.addItem(inMix, "Compare range in full mix", !coverage.isEmpty());
        m.addItem(throughTrack, "Compare range through track effects", !coverage.isEmpty());
        m.addSeparator();
    }
    if (onCompare)
    {
        m.addSectionHeader("Compare " + picker.getText() + " with");
        for (auto &row : rows)
            if (row.id != selected && !row.coverage.isEmpty())
            {
                const int id = firstSource + ids.size();
                ids.add(row.id);
                const bool overlap = !row.coverage.getIntersectionWith(coverage).isEmpty();
                m.addItem(id, String(rowIndex(row.id) + 1).paddedLeft('0', 2) + "   " + row.name, overlap);
            }
    }
    const auto first = selected;
    SafePointer<MidiTakeEditor> safe(this);
    m.showMenuAsync(PopupMenu::Options().withTargetComponent(&compare),
                    [safe, first, ids](int id)
                    {
                        if (!safe || !safe->editable() || safe->selected != first) return;
                        const auto row = safe->rowIndex(first);
                        if (row < 0) return;
                        if (id == inMix || id == throughTrack)
                        {
                            if (!safe->onCompareRange || !safe->readEnteredRange(safe->rows[size_t(row)].coverage)) return;
                            safe->stopAudition();
                            safe->onCompareRange(first, {safe->rangeA, safe->rangeB},
                                id == inMix ? AudioCompContext::mix : AudioCompContext::track);
                        }
                        else if (safe->onCompare && isPositiveAndBelow(id - firstSource, ids.size()) &&
                                 safe->rowIndex(ids[id - firstSource]) >= 0)
                        {
                            safe->stopAudition();
                            safe->onCompare(first, ids[id - firstSource]);
                        }
                    });
}
void MidiTakeEditor::takeMenu(Rectangle<int> anchor)
{
    if (!editable() || rowIndex(selected) < 0)
        return;
    const auto id = selected;
    PopupMenu menu;
    menu.addSectionHeader(rows[size_t(rowIndex(id))].name);
    menu.addItem(1, "Rename take...");
    menu.addItem(4, "Show original MIDI file", originalMidiTakeFile(project, *clip(), id) != File{});
    menu.addItem(2, "Export source MIDI...", id.isNotEmpty() && bool(onExport));
    menu.addItem(3, "Review take as generation score...", id.isNotEmpty() && bool(onGuide));
    SafePointer<MidiTakeEditor> safe(this);
    menu.showMenuAsync(
        PopupMenu::Options().withTargetComponent(this).withTargetScreenArea(localAreaToGlobal(anchor)),
        [safe, id](int choice)
        {
            if (!safe || choice == 0 || !safe->editable() || safe->rowIndex(id) < 0)
                return;
            if (choice == 1)
            {
                safe->selectTake(id);
                safe->renameStart();
            }
            else if (choice == 4)
            {
                auto original = originalMidiTakeFile(safe->project, *safe->clip(), id);
                if (original != File{})
                    original.revealToUser();
                else
                {
                    safe->notice = "The original MIDI file is unavailable.";
                    safe->repaint();
                }
            }
            else if (choice == 2 && safe->onExport)
            {
                safe->stopAudition();
                safe->onExport(id);
            }
            else if (choice == 3 && safe->onGuide)
            {
                safe->stopAudition();
                safe->onGuide(id);
            }
        });
}
void MidiTakeEditor::renameStart()
{
    if (!editable())
        return;
    auto i = rowIndex(selected);
    if (i < 0)
        return;
    renameId = selected;
    renaming = true;
    picker.setVisible(false);
    nameField.setVisible(true);
    nameField.setBounds(picker.getBounds());
    nameField.setText(rows[size_t(i)].name, false);
    nameField.grabKeyboardFocus();
    nameField.selectAll();
}
void MidiTakeEditor::renameFinish(bool save)
{
    if (!renaming)
        return;
    renaming = false;
    String name = nameField.getText().trim();
    nameField.setVisible(false);
    picker.setVisible(true);
    auto *c = clip();
    auto i = rowIndex(renameId);
    if (!save || !c || !editable() || i < 0 || name.isEmpty() || name == rows[size_t(i)].name)
        return;
    if (c->midiComp.takes.empty())
    {
        if (auto r = midiComp::create(*c, name); r.failed())
        {
            notice = r.getErrorMessage();
            repaint();
            return;
        }
        selected = c->midiComp.takes.front().id;
    }
    else
    {
        auto it = std::find_if(c->midiComp.takes.begin(), c->midiComp.takes.end(),
                               [&](auto &t) { return t.id == renameId; });
        if (it == c->midiComp.takes.end())
            return;
        it->name = name;
    }
    changed();
}
void MidiTakeEditor::setRange(double a, double b)
{
    rangeA = jmin(a, b);
    rangeB = jmax(a, b);
    restoreFields();
}
void MidiTakeEditor::restoreFields()
{
    start.setText(timeline::musicalPosition(clipBeat + rangeA, map), false);
    end.setText(timeline::musicalPosition(clipBeat + rangeB, map), false);
}
bool MidiTakeEditor::readEnteredRange(Range<double> coverage)
{
    auto parse = [&](const TextEditor &f) -> std::optional<double>
    {
        auto val = f.getText().trim();
        if (val.startsWithChar('+'))
        {
            auto n = val.substring(1);
            if (n.isEmpty() || !n.containsOnly("0123456789.") || n == "." ||
                n.indexOfChar('.') != n.lastIndexOfChar('.'))
                return {};
            return n.getDoubleValue();
        }
        auto projectBeat = timeline::parseMusicalPosition(val, map);
        if (projectBeat)
            return *projectBeat - clipBeat;
        return {};
    };
    const auto a = parse(start), b = parse(end);
    if (!a || !b || *b <= *a + epsilon)
    {
        notice = "Enter an end position later than the start.";
        repaint();
        return false;
    }
    auto quant = [&](double beat) {
        return snapping.getToggleState() ? timeline::snap(session, clipBeat + beat, false, map) - clipBeat : beat;
    };
    const auto refined = coverage.getIntersectionWith({quant(*a), quant(*b)});
    if (refined.isEmpty())
    {
        notice = "The selected take does not cover that range.";
        repaint();
        return false;
    }
    notice.clear();
    setRange(refined.getStart(), refined.getEnd());
    repaint();
    return true;
}
void MidiTakeEditor::useRange(bool full)
{
    auto *c = clip();
    auto i = rowIndex(selected);
    if (!c || !editable() || i < 0 || c->midiComp.takes.empty()) return;
    const auto coverage = rows[size_t(i)].coverage;
    if (full)
        setRange(coverage.getStart(), coverage.getEnd());
    else if (!readEnteredRange(coverage)) return;
    const auto old = sections;
    stopAudition();
    auto result =
        full ? midiComp::selectWhole(*c, selected) : midiComp::selectRange(*c, selected, rangeA, rangeB);
    if (result.failed())
    {
        notice = result.getErrorMessage();
        repaint();
        return;
    }
    notice.clear();
    if (!sameSections(old, midiComp::visibleRanges(*c)))
    {
        changed();
    }
    else
        repaint();
}
void MidiTakeEditor::position(double beat)
{
    const auto old = head;
    head = beat - clipBeat;
    const bool sourceRunning = previewStarted && (!isAuditioning || isAuditioning());
    const bool compRunning = !sourceRunning && isPlaying && isPlaying();
    if (sourceRunning != preview.active || compRunning != play.active || displayedEditable != editable())
        updateButtons();
    if (std::abs(old - head) > .00001)
    {
        auto lineRect = [&](double pos)
        {
            if (pos < view || pos > view + span)
                return;
            auto x = roundToInt(xAt(pos));
            if (x >= labels && x <= getWidth())
                repaint(x - 3, ruler.getY(), 7, laneArea.getBottom() - ruler.getY());
        };
        lineRect(old);
        lineRect(head);
    }
}
Rectangle<int> MidiTakeEditor::plot(Rectangle<int> r) const
{
    return r.withLeft(labels).withRight(getWidth() - 14);
}
Rectangle<int> MidiTakeEditor::boundsOfRow(int i) const
{
    return {0, laneArea.getY() + i * rowHeight - roundToInt(vbar.getCurrentRangeStart()), getWidth() - 12,
            rowHeight};
}
float MidiTakeEditor::xAt(double b) const
{
    return float(labels + (b - view) * jmax(1, getWidth() - 14 - labels) / jmax(epsilon, span));
}
double MidiTakeEditor::beatAt(float x, bool quant, bool free) const
{
    double b = view + (x - labels) * span / jmax(1, getWidth() - 14 - labels);
    if (quant && snapping.getToggleState() && !free)
        b = timeline::snap(session, clipBeat + b, false, map) - clipBeat;
    return jlimit(0., length, b);
}
int MidiTakeEditor::rowAt(int y) const
{
    if (!laneArea.contains(4, y))
        return -1;
    int i = int(std::floor((y - laneArea.getY() + vbar.getCurrentRangeStart()) / rowHeight));
    return isPositiveAndBelow(i, int(rows.size())) ? i : -1;
}
int MidiTakeEditor::boundaryAt(float x) const
{
    const auto lo = beatAt(x - 7.f), hi = beatAt(x + 7.f);
    auto hit = std::lower_bound(sections.begin(), sections.end(), lo,
                                [](const auto &r, double b) { return r.start < b; });
    double distance = 7.;
    int nearest = -1;
    for (; hit != sections.end() && hit->start <= hi; ++hit)
    {
        if (hit == sections.begin() || hit->takeId.isEmpty() || (hit - 1)->takeId.isEmpty())
            continue;
        const double next = std::abs(xAt(hit->start) - x);
        if (next < distance)
        {
            distance = next;
            nearest = int(hit - sections.begin());
        }
    }
    return nearest;
}
void MidiTakeEditor::updateView(double offset, double width)
{
    span = jlimit(jmin(length, .25), jmax(length, .25), width);
    view = jlimit(0., jmax(0., length - span), offset);
    hbar.setRangeLimits(0, jmax(.25, length));
    hbar.setCurrentRange(view, span, dontSendNotification);
    hbar.setSingleStepSize(span * .15);
    repaint();
}
void MidiTakeEditor::seekView(double factor, double centre)
{
    auto next = jlimit(jmin(.25, length), length, span * factor);
    const auto around = jlimit(view, view + span, centre);
    double proportion = (around - view) / span;
    fit = next >= length - epsilon;
    updateView(around - next * proportion, next);
}
void MidiTakeEditor::scrollBarMoved(ScrollBar *s, double offset)
{
    if (s == &hbar)
    {
        view = offset;
        fit = span >= length - epsilon;
    }
    repaint();
}
void MidiTakeEditor::resized()
{
    const int w = getWidth(), h = getHeight();
    labels = jlimit(120, 181, roundToInt(w * .19));
    heading = {0, 0, w, 59};
    const int right = w - 12;
    import.setBounds(right - 208, 16, 102, 28);
    piano.setBounds(right - 98, 16, 98, 28);
    const int y = heading.getBottom() + 5;
    int x = 12;
    int pickerW = jlimit(135, 290, w - 478);
    picker.setBounds(x, y, pickerW, 27);
    nameField.setBounds(picker.getBounds());
    x += pickerW + 4;
    auto button = [&](ui::Button &b, int width)
    {
        b.setBounds(x, y, width, 27);
        x += width + 4;
    };
    button(rename, 57);
    button(preview, 86);
    button(compare, 82);
    button(play, 86);
    button(whole, 101);
    ruler = {0, y + 36, w - 12, 25};
    compArea = {0, ruler.getBottom(), w - 12, jlimit(47, 68, h / 8)};
    footer = {0, h - 65, w, 65};
    laneArea = {0, compArea.getBottom() + 4, w - 12, jmax(0, footer.getY() - compArea.getBottom() - 12)};
    rowHeight = jlimit(45, 99, laneArea.getHeight() / jlimit(2, 4, int(rows.size())));
    vbar.setBounds(w - 12, laneArea.getY(), 10, laneArea.getHeight());
    vbar.setRangeLimits(0., jmax(double(laneArea.getHeight()), double(rowHeight * int(rows.size()))));
    vbar.setCurrentRange(vbar.getCurrentRangeStart(), laneArea.getHeight(), dontSendNotification);
    vbar.setSingleStepSize(rowHeight);
    hbar.setBounds(labels, laneArea.getBottom(), w - labels - 14, 8);
    sectionPicker.setBounds(9, compArea.getBottom() - 25, labels - 17, 21);
    int fy = footer.getY() + 21;
    int width = w < 760 ? 75 : 91;
    start.setBounds(12, fy, width, 26);
    end.setBounds(start.getRight() + 6, fy, width, 26);
    use.setBounds(end.getRight() + 6, fy, 81, 26);
    snapping.setBounds(use.getRight() + 5, fy, 48, 26);
    fitButton.setBounds(w - 48, fy, 36, 26);
    in.setBounds(fitButton.getX() - 28, fy, 25, 26);
    out.setBounds(in.getX() - 28, fy, 25, 26);
    int sx = snapping.getRight() + 12;
    signal.setBounds(sx, fy, jmin(170, jmax(70, out.getX() - sx - 9)), 26);
    updateButtons();
}
void MidiTakeEditor::renderPerformance(Graphics &g, const Row &r, Rectangle<int> area, Range<double> within,
                                       Colour pigment, bool expression) const
{
    auto damaged = g.getClipBounds();
    auto visible =
        within.getIntersectionWith({beatAt(float(damaged.getX() - 2)), beatAt(float(damaged.getRight() + 2))})
            .getIntersectionWith(r.coverage);
    if (visible.isEmpty() || area.isEmpty())
        return;
    const auto left = jmax(float(labels), xAt(visible.getStart())),
               right = jmin(float(getWidth() - 14), xAt(visible.getEnd()));
    if (right <= left)
        return;
    Graphics::ScopedSaveState saved(g);
    g.reduceClipRegion(area.withLeft(jmax(area.getX(), int(std::floor(left))))
                           .withRight(jmin(area.getRight(), int(std::ceil(right)))));
    auto notes = area.reduced(0, 3);
    auto control = expression ? notes.removeFromBottom(jlimit(12, 22, area.getHeight() / 4)) : Rectangle<int>{};
    if (expression)
        notes.removeFromBottom(2);
    const auto pitchY = [&](int pitch)
    {
        return notes.getBottom() - 2.f -
               (pitch - low) * float(jmax(1, notes.getHeight() - 4)) / jmax(1, high - low);
    };
    for (int octave = ((low + 11) / 12) * 12; octave < high; octave += 12)
    {
        g.setColour(grid.withAlpha(.7f));
        g.drawHorizontalLine(roundToInt(pitchY(octave)), left, right);
    }
    const auto nStart = visible.getStart() - r.origin, nEnd = visible.getEnd() - r.origin;
    const auto first = std::lower_bound(r.notes.begin(), r.notes.end(), nStart - r.maxNoteLength,
                                        [](const Note &n, double t) { return n.beat < t; });
    const float thick = jlimit(1.8f, 4.2f, float(notes.getHeight()) / jmax(2, high - low));
    for (auto it = first; it != r.notes.end() && it->beat < nEnd; ++it)
    {
        if (it->beat + it->length <= nStart)
            continue;
        const float x = jmax(left, xAt(r.origin + it->beat)),
                    to = jmin(right, xAt(r.origin + it->beat + it->length));
        const float py = pitchY(it->pitch), velocity = jlimit(0.f, 1.f, it->velocity);
        g.setColour(pigment.interpolatedWith(Colours::white, .22f * velocity).withAlpha(.43f + .57f * velocity));
        g.fillRoundedRectangle(x, py - thick * .5f, jmax(1.3f, to - x - .45f), thick, thick * .35f);
        if (expression && signalIndex < 0)
        {
            const bool release = signalIndex == -2;
            const auto eventBeat = it->beat + (release ? it->length : 0.);
            if (eventBeat >= nStart && eventBeat <= nEnd)
            {
                const float amount = release ? jlimit(0.f, 1.f, it->releaseVelocity) : velocity;
                g.setColour(pigment.withAlpha(.7f));
                g.drawVerticalLine(roundToInt(xAt(r.origin + eventBeat)),
                                   control.getBottom() - amount * control.getHeight(),
                                   float(control.getBottom()));
            }
        }
    }
    if (!expression)
        return;
    g.setColour(grid.withAlpha(.8f));
    g.drawHorizontalLine(control.getBottom(), left, right);
    if (!isPositiveAndBelow(signalIndex, int(signals.size())))
        return;
    const auto &s = signals[size_t(signalIndex)];
    const auto yAt = [&](int v)
    {
        return float(control.getBottom()) -
               float(control.getHeight() - 1) * v / (s.type == MidiControlType::pitchBend ? 16383.f : 127.f);
    };
    if (s.type == MidiControlType::pitchBend)
    {
        g.setColour(grid.withAlpha(.75f));
        g.drawHorizontalLine(roundToInt(yAt(8192)), left, right);
    }
    g.setColour(pigment.withAlpha(.9f));
    for (const auto &trace : r.traces)
    {
        if (trace.type != s.type || trace.number != s.number || trace.points.empty())
            continue;
        auto it = std::lower_bound(trace.points.begin(), trace.points.end(), nStart,
                                   [](const auto &point, double beat) { return point.first < beat; });
        float lastX = left, lastY = 0;
        bool prior = it != trace.points.begin();
        if (prior)
            lastY = yAt((it - 1)->second);
        Path path;
        if (prior)
            path.startNewSubPath(left, lastY);
        while (it != trace.points.end() && it->first <= nEnd)
        {
            const auto x = jlimit(left, right, xAt(r.origin + it->first));
            const int pixel = roundToInt(x);
            float y = yAt(it->second), minY = y, maxY = y;
            ++it;
            while (it != trace.points.end() && it->first <= nEnd &&
                   roundToInt(xAt(r.origin + it->first)) == pixel)
            {
                y = yAt(it->second);
                minY = jmin(minY, y);
                maxY = jmax(maxY, y);
                ++it;
            }
            if (!prior)
                path.startNewSubPath(x, y);
            else
                path.lineTo(x, lastY);
            path.lineTo(x, minY);
            path.lineTo(x, maxY);
            path.lineTo(x, y);
            lastX = x;
            lastY = y;
            prior = true;
        }
        if (prior)
        {
            if (lastX < right)
                path.lineTo(right, lastY);
            g.strokePath(path, PathStrokeType(1.2f));
        }
    }
}
void MidiTakeEditor::paint(Graphics &g)
{
    g.fillAll(base);
    auto *c = clip();
    if (!c)
        return;
    label(g, c->name, {14, 4, getWidth() - 246, 29}, 22, ink, true);
    String trackName;
    for (auto &t : session.tracks)
        if (t.id == trackId)
            trackName = t.name;
    const int count = int(rows.size()), parts = int(sections.size());
    String dot = String::fromUTF8("  ·  ");
    label(g,
          trackName + dot + String(count) + (count == 1 ? " take" : " takes") + dot + String(parts) +
              (parts == 1 ? " section" : " sections"),
          {15, 32, getWidth() - 244, 18}, 12, muted);
    g.setColour(grid);
    g.drawHorizontalLine(heading.getBottom() - 1, 0, float(getWidth()));
    metric(g, "BAR / BEAT", {13, ruler.getY(), labels - 20, ruler.getHeight()}, 10.5f, muted);
    auto gridBounds = plot({0, ruler.getBottom(), getWidth(), laneArea.getBottom() - ruler.getBottom()});
    g.setColour(field);
    g.fillRect(gridBounds);
    std::vector<float> bars, pulses;
    meterGrid::pulses(
        map, clipBeat + view, clipBeat + view + span, gridBounds.getWidth() / span,
        [&](double absolute, int bar, int pulse, double, double size)
        {
            float x = xAt(absolute - clipBeat);
            if (x < labels - 1 || x > gridBounds.getRight() + 1)
                return;
            (pulse == 0 ? bars : pulses).push_back(x);
            if (pulse == 0 && (gridBounds.getWidth() / span * size > 29 || bar % 4 == 0))
                metric(g, String(bar + 1), {roundToInt(x) + 4, ruler.getY(), 42, ruler.getHeight()}, 12, ink);
            else if (pulse > 0 && gridBounds.getWidth() / span * 4 / map.meterAt(absolute).denominator > 51)
                metric(g, String(bar + 1) + "." + String(pulse + 1),
                       {roundToInt(x) + 4, ruler.getY(), 68, ruler.getHeight()}, 10, muted);
        });
    auto drawGrid = [&](Rectangle<int> r)
    {
        g.setColour(grid.withAlpha(.38f));
        for (auto x : pulses)
            g.drawVerticalLine(roundToInt(x), float(r.getY()), float(r.getBottom()));
        g.setColour(grid.withAlpha(.93f));
        for (auto x : bars)
            g.drawVerticalLine(roundToInt(x), float(r.getY()), float(r.getBottom()));
    };
    g.setColour(slab);
    g.fillRect(compArea.withWidth(labels));
    label(g, "Active comp", compArea.withWidth(labels).reduced(13, 0).withHeight(compArea.getHeight() - 26), 15,
          ink, true);
    drawGrid(compArea);
    const auto firstSection = std::lower_bound(sections.begin(), sections.end(), view,
                                               [](const auto &r, double b) { return r.end <= b; });
    const auto lastSection = std::lower_bound(firstSection, sections.end(), view + span,
                                              [](const auto &r, double b) { return r.start < b; });
    for (auto section = firstSection; section != lastSection; ++section)
    {
        const auto &seg = *section;
        auto visible = Range<double>(seg.start, seg.end).getIntersectionWith({view, view + span});
        if (visible.isEmpty())
            continue;
        auto i = rowIndex(seg.takeId);
        if (i < 0)
            continue;
        auto col = rows[size_t(i)].colour;
        auto r = plot(compArea)
                     .withLeft(roundToInt(xAt(visible.getStart())))
                     .withRight(roundToInt(xAt(visible.getEnd())));
        g.setColour(col.withAlpha(.16f));
        g.fillRect(r);
        g.setColour(col);
        g.fillRect(r.withHeight(3));
        auto room = r.withTrimmedTop(3).withHeight(15).reduced(4, 0);
        if (room.getWidth() > 18)
            label(g,
                  (room.getWidth() > 66 ? String(i + 1) + "  " + laneName(rows[size_t(i)].name) : String(i + 1)),
                  room, 10.5f, col, true);
        renderPerformance(g, comp, plot(compArea).withTrimmedTop(18).withTrimmedBottom(3), visible, col, false);
        if (seg.start > epsilon && seg.start >= view && seg.start < view + span)
        {
            float x = xAt(seg.start);
            g.setColour(ink.withAlpha(.78f));
            g.drawVerticalLine(roundToInt(x), float(compArea.getY()), float(compArea.getBottom()));
            Path grip;
            grip.addTriangle(x - 4, float(compArea.getY()), x + 4, float(compArea.getY()), x,
                             float(compArea.getY() + 6));
            g.fillPath(grip);
        }
    }
    {
        Graphics::ScopedSaveState clipped(g);
        g.reduceClipRegion(laneArea);
        const int scroll = int(std::floor(vbar.getCurrentRangeStart()));
        Range<int> visible(
            jlimit(0, int(rows.size()), scroll / rowHeight),
            jlimit(0, int(rows.size()), (scroll + laneArea.getHeight() + rowHeight - 1) / rowHeight));
        cacheVisible(*c, visible);
        for (int k = visible.getStart(); k < visible.getEnd(); ++k)
        {
            auto r = boundsOfRow(int(k));
            if (!r.intersects(laneArea))
                continue;
            const auto &source = rows[k];
            auto col = source.colour;
            bool focused = source.id == selected;
            auto lab = r.withWidth(labels);
            g.setColour(focused ? col.interpolatedWith(base, .84f) : slab);
            g.fillRect(lab);
            if (focused)
            {
                g.setColour(col);
                g.fillRect(lab.withWidth(3));
            }
            const int n = source.noteCount;
            if (rowHeight < 58)
            {
                metric(g, String(int(k + 1)).paddedLeft('0', 2), lab.withTrimmedLeft(9).withHeight(23), 10, col);
                label(g, laneName(source.name), lab.withTrimmedLeft(29).withTrimmedRight(5).withHeight(24), 12.3f,
                      ink, true);
                label(g, String(n) + (n == 1 ? " note" : " notes"),
                      lab.withTrimmedLeft(12).withTrimmedTop(23).withHeight(17), 10.5f, muted);
            }
            else
            {
                metric(g, String(int(k + 1)).paddedLeft('0', 2),
                       lab.withTrimmedLeft(12).withHeight(18).translated(0, 6), 10, col);
                label(g, laneName(source.name), lab.reduced(12, 0).withTrimmedTop(22).withHeight(20), 13.5f, ink,
                      true);
                label(g, String(n) + (n == 1 ? " note" : " notes"),
                      lab.reduced(12, 0).withTrimmedTop(42).withHeight(17), 11, muted);
            }
            auto fieldBounds = plot(r).reduced(0, 2);
            g.setColour(base);
            g.fillRect(fieldBounds);
            drawGrid(fieldBounds);
            auto extent = source.coverage.getIntersectionWith({view, view + span});
            if (!extent.isEmpty())
            {
                auto available = fieldBounds.withLeft(roundToInt(xAt(extent.getStart())))
                                     .withRight(roundToInt(xAt(extent.getEnd())));
                g.setColour(col.withAlpha(focused ? .115f : .055f));
                g.fillRect(available);
            }
            for (auto section = firstSection; section != lastSection; ++section)
                if (const auto &seg = *section; seg.takeId == source.id)
                {
                    auto selectedRange = Range<double>(seg.start, seg.end).getIntersectionWith(extent);
                    if (!selectedRange.isEmpty())
                    {
                        const float x = xAt(selectedRange.getStart()), w = xAt(selectedRange.getEnd()) - x;
                        g.setColour(col.withAlpha(.105f));
                        g.fillRect(
                            Rectangle<float>(x, float(fieldBounds.getY()), w, float(fieldBounds.getHeight())));
                        g.setColour(col.withAlpha(.95f));
                        g.fillRect(Rectangle<float>(x, float(fieldBounds.getY()), w, 2.f));
                    }
                }
            auto unavailable = [&](float x, float to)
            {
                if (to <= x + 1)
                    return;
                Graphics::ScopedSaveState saved(g);
                g.reduceClipRegion(fieldBounds.withLeft(roundToInt(x)).withRight(roundToInt(to)));
                g.setColour(grid.withAlpha(.40f));
                for (float d = x - fieldBounds.getHeight(); d < to; d += 12.f)
                    g.drawLine(d, float(fieldBounds.getBottom()), d + fieldBounds.getHeight(),
                               float(fieldBounds.getY()));
            };
            unavailable(float(labels),
                        jlimit(float(labels), float(fieldBounds.getRight()), xAt(source.coverage.getStart())));
            unavailable(jlimit(float(labels), float(fieldBounds.getRight()), xAt(source.coverage.getEnd())),
                        float(fieldBounds.getRight()));
            renderPerformance(g, source, fieldBounds.reduced(0, 3), source.coverage, col, true);
            g.setColour(grid);
            g.drawHorizontalLine(r.getBottom() - 1, 0, float(fieldBounds.getRight()));
        }
    }
    if (drag != Drag::none && gestureRow >= 0 && gestureRow < int(rows.size()))
    {
        auto col = rows[size_t(gestureRow)].colour;
        float x = jmax(float(labels), jmin(xAt(anchor), xAt(edge))),
              to = jmin(float(gridBounds.getRight()), jmax(xAt(anchor), xAt(edge)));
        g.setColour(col.withAlpha(.27f));
        g.fillRect(Rectangle<float>(x, float(compArea.getY()), jmax(0.f, to - x), float(compArea.getHeight())));
        g.setColour(ink);
        g.drawVerticalLine(roundToInt(xAt(edge)), float(ruler.getBottom()), float(laneArea.getBottom()));
    }
    const auto showHead = [&](double pos, Colour col)
    {
        if (pos >= view && pos <= view + span)
        {
            auto x = xAt(pos);
            g.setColour(col);
            g.drawVerticalLine(roundToInt(x), float(ruler.getY() + 1), float(laneArea.getBottom()));
        }
    };
    showHead(cursor, muted.withAlpha(.58f));
    if ((isPlaying && isPlaying()) || previewStarted)
        showHead(head, ink);
    g.setColour(grid);
    g.drawHorizontalLine(footer.getY(), 0, float(getWidth()));
    label(g, "From", start.getBounds().translated(0, -18).withHeight(18), 11, muted);
    label(g, "To", end.getBounds().translated(0, -18).withHeight(18), 11, muted);
    label(g, "Expression display", signal.getBounds().translated(0, -18).withHeight(18), 11, muted);
    label(g, notice.isNotEmpty() ? notice : "Swipe a take to use a phrase. Drag a comp boundary to refine it.",
          {12, footer.getBottom() - 17, getWidth() - 24, 16}, 11,
          notice.isNotEmpty() ? Colour(0xfff0bc96) : muted);
}
void MidiTakeEditor::mouseDown(const MouseEvent &e)
{
    grabKeyboardFocus();
    drag = Drag::none;
    gestureRow = -1;
    if (e.mods.isPopupMenu())
    {
        const auto row = rowAt(e.y);
        if (row >= 0)
        {
            picked(row, false);
            takeMenu({e.x, e.y, 1, 1});
        }
        return;
    }
    if (ruler.contains(e.getPosition()) && e.x >= labels)
    {
        cursor = beatAt(float(e.x));
        repaint();
        return;
    }
    if (compArea.contains(e.getPosition()) && e.x >= labels)
    {
        cursor = beatAt(float(e.x));
        auto boundary = boundaryAt(float(e.x));
        if (boundary >= 0 && editable())
        {
            drag = Drag::boundary;
            anchor = edge = oldBoundary = sections[size_t(boundary)].start;
            gestureRow = rowIndex(sections[size_t(boundary)].takeId);
        }
        else
            for (const auto &seg : sections)
                if (cursor >= seg.start && cursor < seg.end)
                {
                    selectTake(seg.takeId);
                    setRange(seg.start, seg.end);
                    break;
                }
        repaint();
        return;
    }
    const int i = rowAt(e.y);
    if (i < 0)
        return;
    picked(i);
    if (e.x < labels || !editable() || rows.size() < 2)
        return;
    auto coverage = rows[size_t(i)].coverage;
    const auto raw = beatAt(float(e.x));
    if (raw < coverage.getStart() - epsilon || raw > coverage.getEnd() + epsilon || coverage.isEmpty())
        return;
    anchor = edge = coverage.clipValue(beatAt(float(e.x), true, e.mods.isAltDown()));
    cursor = anchor;
    gestureRow = i;
    drag = Drag::swipe;
    notice.clear();
    repaint();
}
void MidiTakeEditor::mouseDrag(const MouseEvent &e)
{
    if (drag == Drag::none || gestureRow < 0 || !editable())
        return;
    auto b = beatAt(float(e.x), true, e.mods.isAltDown());
    if (drag == Drag::swipe)
        edge = rows[size_t(gestureRow)].coverage.clipValue(b);
    else
    {
        auto it = std::find_if(sections.begin() + 1, sections.end(),
                               [&](auto &r) { return std::abs(r.start - oldBoundary) < epsilon; });
        if (it == sections.end())
            return;
        auto &prev = *(it - 1);
        const int prevRow = rowIndex(prev.takeId), nextRow = rowIndex(it->takeId);
        if (prevRow < 0 || nextRow < 0)
            return;
        const double lo = jmax(prev.start + 1. / 960., rows[size_t(nextRow)].coverage.getStart()),
                     hi = jmin(it->end - 1. / 960., rows[size_t(prevRow)].coverage.getEnd());
        if (lo > hi)
            return;
        edge = jlimit(lo, hi, b);
        gestureRow = edge >= oldBoundary ? prevRow : nextRow;
    }
    if (drag == Drag::swipe)
        setRange(anchor, edge);
    else
    {
        start.setText(timeline::musicalPosition(clipBeat + oldBoundary, map), false);
        end.setText(timeline::musicalPosition(clipBeat + edge, map), false);
    }
    repaint();
}
void MidiTakeEditor::mouseUp(const MouseEvent &e)
{
    auto gesture = drag;
    if (gesture == Drag::none)
        return;
    if (e.mouseWasDraggedSinceMouseDown())
        mouseDrag(e);
    drag = Drag::none;
    auto *c = clip();
    const int i = gestureRow;
    gestureRow = -1;
    if (!c || !editable() || !isPositiveAndBelow(i, int(rows.size())) || std::abs(anchor - edge) < epsilon)
    {
        restoreFields();
        repaint();
        return;
    }
    const auto old = sections;
    const auto id = rows[size_t(i)].id;
    stopAudition();
    auto result = gesture == Drag::boundary
                      ? midiComp::moveBoundary(*c, oldBoundary, edge)
                      : midiComp::selectRange(*c, id, jmin(anchor, edge), jmax(anchor, edge));
    notice = result.getErrorMessage();
    if (result.wasOk() && !sameSections(old, midiComp::visibleRanges(*c)))
    {
        if (gesture == Drag::swipe)
            setRange(anchor, edge);
        else
        {
            for (const auto &r : midiComp::visibleRanges(*c))
                if (r.takeId == id && edge >= r.start - epsilon && edge <= r.end + epsilon)
                {
                    setRange(r.start, r.end);
                    break;
                }
        }
        changed();
    }
    restoreFields();
    repaint();
}
void MidiTakeEditor::mouseDoubleClick(const MouseEvent &e)
{
    auto i = rowAt(e.y);
    if (i >= 0 && e.x < labels)
    {
        picked(i);
        renameStart();
    }
}
void MidiTakeEditor::mouseMove(const MouseEvent &e)
{
    if (compArea.contains(e.getPosition()) && e.x >= labels && boundaryAt(float(e.x)) >= 0)
        setMouseCursor(MouseCursor::LeftRightResizeCursor);
    else if (rowAt(e.y) >= 0 && e.x >= labels)
        setMouseCursor(MouseCursor::CrosshairCursor);
    else
        setMouseCursor(MouseCursor::NormalCursor);
}
void MidiTakeEditor::mouseWheelMove(const MouseEvent &e, const MouseWheelDetails &wheel)
{
    if (e.mods.isCommandDown() || e.mods.isCtrlDown())
    {
        seekView(wheel.deltaY > 0 ? .78 : 1.28, beatAt(float(e.x)));
        return;
    }
    if (e.mods.isShiftDown() || std::abs(wheel.deltaX) > std::abs(wheel.deltaY))
    {
        updateView(view - (e.mods.isShiftDown() ? wheel.deltaY : wheel.deltaX) * span * .6, span);
        return;
    }
    vbar.setCurrentRangeStart(vbar.getCurrentRangeStart() - wheel.deltaY * 3 * rowHeight);
}
bool MidiTakeEditor::keyPressed(const KeyPress &k)
{
    if (k.getKeyCode() == KeyPress::escapeKey)
    {
        if (drag != Drag::none)
        {
            drag = Drag::none;
            restoreFields();
            repaint();
        }
        else
            stopAudition();
        return true;
    }
    if (k.getModifiers().isCommandDown() &&
        (k.getTextCharacter() == 'z' || k.getTextCharacter() == 'Z' || k.getKeyCode() == 'Z'))
    {
        stopAudition();
        if (onUndoRedo)
            onUndoRedo(k.getModifiers().isShiftDown());
        return true;
    }
    if (k.getKeyCode() == KeyPress::spaceKey)
    {
        if (previewStarted)
            stopAudition();
        else if (onPlayComp)
            onPlayComp(clipBeat + cursor);
        return true;
    }
    if (k.getKeyCode() == KeyPress::upKey || k.getKeyCode() == KeyPress::downKey)
    {
        picked(
            jlimit(0, int(rows.size()) - 1, rowIndex(selected) + (k.getKeyCode() == KeyPress::upKey ? -1 : 1)));
        return true;
    }
    return false;
}
String MidiTakeEditor::getTooltip()
{
    auto p = getMouseXYRelative();
    auto i = rowAt(p.y);
    if (i >= 0)
    {
        if (p.x < labels)
            return rows[size_t(i)].name + " / double-click to rename";
        return "Swipe this performance into the comp. Hold Alt for free timing. Position " +
               timeline::musicalPosition(clipBeat + beatAt(float(p.x)), map);
    }
    if (compArea.contains(p) && p.x >= labels)
        return boundaryAt(float(p.x)) >= 0 ? "Drag this boundary between takes."
                                           : "Click a section to select its source and range.";
    return {};
}
} // namespace studio
