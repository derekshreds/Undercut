#include "../Source/Model/Conductor.h"
#include "../Source/Model/ProjectTransfer.h"
#include "../Source/UI/ProductionNotesWindow.h"
#include <juce_cryptography/juce_cryptography.h>
#include <stdexcept>
namespace studio
{
namespace
{
using namespace juce;
void ensure(bool ok, const String &why)
{
    if (!ok)
        throw std::runtime_error(("Production notes: " + why).toStdString());
}
template <typename T> T *find(Component &c, const String &name)
{
    if (auto *p = dynamic_cast<T *>(&c); p && p->getTitle() == name)
        return p;
    for (auto *ch : c.getChildren())
        if (auto *found = find<T>(*ch, name))
            return found;
    return nullptr;
}
template <typename T> T &control(Component &c, const String &name)
{
    auto *result = find<T>(c, name);
    ensure(result, "Missing " + name);
    return *result;
}
void hit(Component &parent, Component &c)
{
    auto r = parent.getLocalArea(&c, c.getLocalBounds());
    auto *front = parent.getComponentAt(r.getCentre());
    ensure(c.isShowing() && parent.getLocalBounds().contains(r) && (front == &c || c.isParentOf(front)),
           "Hidden " + c.getTitle());
}
void installLegacyIndex(const Session &session, const File &journal)
{
    Array<var> rows;
    for (const auto &source : {productionNotes::file(session), journal})
    {
        DynamicObject::Ptr row = new DynamicObject;
        row->setProperty("path", source.getRelativePathFrom(session.folder).replaceCharacter(File::getSeparatorChar(), '/'));
        row->setProperty("sha256", SHA256(source).toHexString());
        row->setProperty("bytes", source.getSize());
        row->setProperty("optional", false);
        rows.add(var(row.get()));
    }
    const auto body = JSON::toString(rows, true);
    DynamicObject::Ptr index = new DynamicObject;
    index->setProperty("format", "Undercut Media Index");
    index->setProperty("version", 1);
    index->setProperty("entries", rows);
    index->setProperty("entriesSha256", SHA256(body.toRawUTF8(), body.getNumBytesAsUTF8()).toHexString());
    ensure(session.folder.getChildFile(projectMedia::indexName).replaceWithText(JSON::toString(var(index.get()))),
           "Install a legacy index with a pinned guide");
}

void checkGuideTransfer(const Session &fresh, const File &root)
{
    const auto journal = fresh.folder.getChildFile("Guides/Session journal.txt");
    ensure(journal.replaceWithText("Ordinary project file"), "Write the neighboring media file");
    installLegacyIndex(fresh, journal);
    productionNotes::Draft edited;
    ensure(productionNotes::openDraft(fresh, edited).wasOk(), "Open notes from the indexed project");
    edited.guide.summary = "An edited guide with its listening cues.";
    ensure(productionNotes::saveDraft(fresh, edited).wasOk(), "Edit a guide pinned by a previous version");
    projectMedia::Audit audit;
    ensure(projectMedia::scan(fresh, audit).wasOk() && audit.indexed, "Scan the indexed project after editing");
    int matched = 0;
    for (const auto& entry : audit.entries)
        if (entry.path == "Guides/Production.json" || entry.path == "Guides/Session journal.txt")
        {
            const auto guide = entry.path == "Guides/Production.json";
            ensure(entry.status == projectMedia::Status::verified && entry.expectedSha256.isEmpty() == guide,
                   "Only the editable production guide drops the legacy pin");
            ++matched;
        }
    ensure(matched == 2, "Both the notes and neighboring file stayed collected");
    const auto archive = root.getChildFile("Edited production guide.undercutpack");
    ensure(projectTransfer::pack(fresh, {}, archive, false, false).wasOk() &&
               projectTransfer::verify(archive).wasOk(), "Strict repack with edited production notes");
    File manifest;
    ensure(projectTransfer::unpack(archive, root.getChildFile("Restored notes"), manifest).wasOk(),
           "Unpack the edited project");
    Session restored;
    productionNotes::Guide notes;
    ensure(loadSession(manifest, restored).wasOk() && productionNotes::read(restored, notes).wasOk() &&
               notes.summary == edited.guide.summary && notes.chapters[0].beats == edited.guide.chapters[0].beats,
           "Restore the edited notes and listening range");
    const auto newIndex = JSON::parse(restored.folder.getChildFile(projectMedia::indexName));
    bool indexedJournal = false;
    for (const auto& item : *newIndex["entries"].getArray())
    {
        ensure(!productionNotes::isGuidePath(item["path"].toString()), "Repack excluded editable guide from the media index");
        indexedJournal |= item["path"].toString() == "Guides/Session journal.txt";
    }
    ensure(indexedJournal, "Repack still pins ordinary neighboring files");
    ensure(journal.replaceWithText("Changed ordinary project file") &&
               projectTransfer::pack(fresh, {}, root.getChildFile("Blocked repack.undercutpack"), false, false).failed(),
           "An unrelated changed project file still blocks strict repack");
}
} // namespace
void checkProductionNotesUi()
{
    using namespace juce;
    const File dir =
        File::getSpecialLocation(File::tempDirectory).getChildFile("Undercut-production-notes-" + Uuid().toString());
    ScopeGuard cleanup{[&] { dir.deleteRecursively(); }};
    Session s;
    s.folder = dir;
    s.name = "Cut glass";
    s.bars = 16;
    s.initialNumerator = 3;
    s.initialDenominator = 4;
    s.meters.push_back({4, 7, 8});
    s.tracks.push_back(makeTrack("midi", "Steel keys", 0));
    s.tracks.push_back(makeTrack("audio", "Footsteps", 1));
    s.tracks[0].instrument = "vector";
    s.tracks[0].instrumentPlugin.identifier = "vector";
    ConductorMap map(s);
    productionNotes::Guide g;
    g.name = s.name;
    g.summary = "An intimate rhythm study in changing meter.";
    for (int i = 0; i < 6; ++i)
    {
        productionNotes::Chapter c;
        c.id = String(i + 1);
        c.title = i == 1 ? "Keep the offbeat visible" : "Layer " + String(i + 1);
        c.body = "Listen for the space after each note. The short step leaves room for the key to ring.";
        c.tracks.add(s.tracks[1].id);
        c.tracks.add(s.tracks[0].id);
        c.beats = {map.barStart(i * 2), map.barStart(i * 2 + 2)};
        c.focusTrack = s.tracks[0].id;
        if (i == 1)
        {
            c.instance = s.tracks[0].instrumentPlugin.instanceId;
            c.parameter = "cutoff";
        }
        g.chapters.push_back(c);
    }
    const auto layout = createLayout(dir);
    ensure(layout.wasOk(), "Create fixture layout: " + layout.getErrorMessage());
    const auto sessionSave = saveSession(s);
    ensure(sessionSave.wasOk(), "Save fixture session: " + sessionSave.getErrorMessage());
    const auto guideSave = productionNotes::write(s, g);
    ensure(guideSave.wasOk(), "Save fixture guide: " + guideSave.getErrorMessage());
    MemoryBlock before, after;
    ensure(sessionFile(s).loadFileAsData(before), "Saved manifest");
    productionNotes::Guide disk;
    ensure(productionNotes::read(s, disk).wasOk(), "Read authored chapters");
    productionNotes::Draft stale;
    ensure(productionNotes::openDraft(s, stale).wasOk(), "Open stale editing draft");
    DocumentWindow owner("Production", Colours::black, DocumentWindow::closeButton);
    owner.setSize(920, 630);
    owner.setVisible(true);
    int requests = 0, stops = 0, controls = 0;
    bool solo = false, resumed = false, playing = false;
    double beat = 9.75;
    String chapter;
    ProductionNotesActions actions;
    actions.play = [&](const productionNotes::Chapter &c, bool layers)
    {
        ++requests;
        solo = layers;
        playing = true;
        chapter = c.id;
        return Result::ok();
    };
    actions.finish = [&](bool resume)
    {
        ++stops;
        resumed = resume;
        playing = false;
    };
    actions.position = [&]() -> std::optional<double>
    { return playing ? std::optional<double>{beat} : std::nullopt; };
    actions.showControl = [&](const productionNotes::Chapter &c)
    {
        ++controls;
        ensure(c.focusTrack == s.tracks[0].id, "Stable control owner");
        return Result::ok();
    };
    actions.openDraft = [&](productionNotes::Draft& draft) { return productionNotes::openDraft(s, draft); };
    actions.saveDraft = [&](productionNotes::Draft& draft) { return productionNotes::saveDraft(s, draft); };
    ProductionNotesWindow window(s, std::move(disk), {}, owner, std::move(actions));
    window.setVisible(true);
    auto &panel = *window.getContentComponent();
    auto &list = control<ListBox>(panel, "Listening chapters");
    ensure(list.getListBoxModel()->getNumRows() == 6 && list.getSelectedRow() == 0, "Chapter list");
    auto press = [&](const String &title)
    {
        auto &b = control<Button>(panel, title);
        ensure(b.isEnabled() && b.onClick, "Unavailable " + title);
        b.onClick();
    };
    for (auto size : {juce::Point<int>{650, 425}, juce::Point<int>{960, 610}})
    {
        window.setContentComponentSize(size.x, size.y);
        hit(panel, list);
        for (auto n : {"Play section", "Hear layers", "Show control", "Back to mix", "Edit notes"})
            hit(panel, control<Button>(panel, n));
        hit(panel, control<TextEditor>(panel, "Production decision"));
    }
    list.selectRow(1);
    ensure(control<Label>(panel, "Chapter title").getText() == "Keep the offbeat visible" &&
               control<Label>(panel, "Chapter range").getText().startsWith("Bars 3–4"),
           "Authored chapter content");
    press("Play section");
    press("Hear layers");
    ensure(requests == 2 && solo && playing && chapter == "2" && stops == 0, "Same chapter switch");
    press("Show control");
    ensure(controls == 1 && playing, "Normal control selection");
    press("Back to mix");
    ensure(!playing && resumed && stops == 1, "Return to initial playback");
    press("Play section");
    window.stopPreview();
    ensure(!playing && !resumed && stops == 2, "External transport ownership");
    list.selectRow(2);
    ensure(control<Label>(panel, "Chapter range").getText().startsWith("Bars 5–6"), "7/8 conductor bars");
    press("Hear layers");
    window.closeButtonPressed();
    ensure(!window.isVisible() && resumed && stops == 3, "Close restores borrowed monitoring");
    window.setVisible(true);
    window.setContentComponentSize(650, 425);
    list.selectRow(1);
    press("Edit notes");
    for (auto n : {"Guide title", "Song summary", "Chapter title text", "Chapter notes"})
        hit(panel, control<TextEditor>(panel, n));
    hit(panel, control<Button>(panel, "Save notes"));
    control<TextEditor>(panel, "Guide title").setText("Cut glass listening notes");
    control<TextEditor>(panel, "Song summary").setText("Hear the low note before the key comes in.");
    control<TextEditor>(panel, "Chapter title text").setText("Leave space for the key");
    control<TextEditor>(panel, "Chapter notes").setText("Listen from the second bar.\nFollow the original filter lane.");
    press("Save notes");
    ensure(control<Label>(panel, "Song title").getText() == "Cut glass listening notes" &&
               control<Label>(panel, "Chapter title").getText() == "Leave space for the key" &&
               list.getSelectedRow() == 1, "Updated reader and preserved selection");
    ensure(productionNotes::read(s, disk).wasOk() && disk.chapters.size() == g.chapters.size() &&
               disk.chapters[1].body == "Listen from the second bar.\nFollow the original filter lane.",
           "Save UI text");
    for (size_t i = 0; i < g.chapters.size(); ++i)
    {
        const auto &original = g.chapters[i], &saved = disk.chapters[i];
        ensure(saved.id == original.id && saved.beats == original.beats && saved.tracks == original.tracks &&
                   saved.focusTrack == original.focusTrack && saved.instance == original.instance &&
                   saved.parameter == original.parameter,
               "Text edit preserved each original binding");
    }
    auto savedText = productionNotes::file(s).loadFileAsString();
    stale.guide.summary = "Outdated copy";
    ensure(productionNotes::saveDraft(s, stale).failed() &&
               productionNotes::file(s).loadFileAsString() == savedText,
           "Reject stale save without overwriting");
    press("Edit notes");
    control<TextEditor>(panel, "Song summary").setText("Discard this draft");
    press("Cancel");
    ensure(productionNotes::file(s).loadFileAsString() == savedText, "Cancel left disk intact");
    window.closeButtonPressed();

    const auto shorter = [&]
    {
        Session model = s;
        model.bars = 4;
        return model;
    }();
    productionNotes::Draft raw;
    ensure(productionNotes::openDraft(shorter, raw).wasOk() && raw.guide.chapters.back().beats == g.chapters.back().beats,
           "Editor opens the original unclamped timing");
    raw.guide.chapters.back().body = "Keep the listening marker for the longer version.";
    ensure(productionNotes::saveDraft(shorter, raw).wasOk() && productionNotes::read(s, disk).wasOk() &&
               disk.chapters.back().beats == g.chapters.back().beats,
           "Text-only edit retained the original timing outside the shorter view");
    ensure(sessionFile(s).loadFileAsData(after) && before == after, "Guide mutated manifest");

    Session fresh = s;
    fresh.folder = dir.getChildFile("Fresh");
    fresh.name = "First notes";
    ensure(createLayout(fresh.folder).wasOk() && saveSession(fresh).wasOk() && !productionNotes::file(fresh).exists(),
           "New-project fixture");
    ProductionNotesActions firstActions;
    firstActions.openDraft = [&](productionNotes::Draft& draft) { return productionNotes::openDraft(fresh, draft); };
    firstActions.saveDraft = [&](productionNotes::Draft& draft) { return productionNotes::saveDraft(fresh, draft); };
    firstActions.captureChapter = [&](productionNotes::Chapter& entry)
    {
        entry.id = Uuid().toString();
        entry.title = "Selected notes";
        entry.beats = {map.barStart(4) + .5, map.barStart(5) + .75};
        entry.tracks.add(fresh.tracks[0].id);
        entry.focusTrack = fresh.tracks[0].id;
        entry.parameter = "clip:notes";
        return Result::ok();
    };
    ProductionNotesWindow first(fresh, {fresh.name, {}, {}}, {}, owner, std::move(firstActions));
    first.setVisible(true);
    first.setContentComponentSize(650, 425);
    auto &emptyPanel = *first.getContentComponent();
    auto pressNew = [&](const String &title)
    {
        auto &button = control<Button>(emptyPanel, title);
        hit(emptyPanel, button);
        ensure(button.isEnabled() && bool(button.onClick), "Unavailable " + title);
        button.onClick();
    };
    pressNew("Edit notes");
    ensure(!productionNotes::file(fresh).exists(), "Opening a draft did not write a guide");
    control<TextEditor>(emptyPanel, "Song summary").setText("Start with the drums and the short bass answer.");
    pressNew("Save notes");
    ensure(productionNotes::read(fresh, disk).wasOk() && disk.chapters.empty() &&
               disk.summary == "Start with the drums and the short bass answer.", "Create a summary-only guide");
    pressNew("Add chapter");
    ensure(control<Label>(emptyPanel, "Chapter listening range").getText().isNotEmpty(), "Show the captured listen range");
    control<TextEditor>(emptyPanel, "Chapter notes").setText("Compare the two held notes in this selected phrase.");
    pressNew("Save notes");
    ensure(productionNotes::read(fresh, disk).wasOk() && disk.chapters.size() == 1 &&
               disk.chapters[0].beats == Range<double>(map.barStart(4) + .5, map.barStart(5) + .75) &&
               disk.chapters[0].focusTrack == fresh.tracks[0].id && disk.chapters[0].parameter == "clip:notes",
           "Create a chapter with its captured MIDI range and focus");
    first.closeButtonPressed();
    checkGuideTransfer(fresh, dir);
}
} // namespace studio
