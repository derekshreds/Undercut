#include "../Model/Timeline.h"
#include "Studio.h"
#include <algorithm>
#include <map>

namespace studio
{
using namespace juce;
namespace
{
String gridName(double straight)
{
    if (straight <= 0)
        return "Off";
    if (straight >= 4)
        return "1 bar";
    return "1/" + String(roundToInt(4. / straight));
}

class TrackFinder final : public Component, private ListBoxModel
{
  public:
    TrackFinder(const Session& session, const String& activeTrack, std::function<void(String)> select)
        : initialTrack(activeTrack), chooseTrack(std::move(select)), list("Track search results", this)
    {
        setTitle("Find track");
        setFocusContainerType(FocusContainerType::keyboardFocusContainer);
        std::map<String, String> trackNames;
        for (const auto& track : session.tracks)
            trackNames.emplace(track.id, track.name);
        for (const auto& track : session.tracks)
        {
            const auto kind = track.type == "audio" ? "Audio" : track.type == "midi" ? "Instrument" :
                              track.type == "group" ? "Group" : track.type == "return" ? "FX return" : "Instrument output";
            String detail(kind);
            if (const auto owner = trackNames.find(track.instrumentSourceId); owner != trackNames.end())
                detail += " / " + owner->second;
            if (const auto output = trackNames.find(track.outputId); output != trackNames.end())
                detail += " / " + output->second;
            rows.push_back({track.id, track.name, detail, (track.name + " " + detail).toLowerCase(), track.colour});
        }

        search.setTitle("Search tracks");
        search.setTextToShowWhenEmpty("Track name, type or group", ui::quiet);
        search.setFont(ui::font(15));
        search.setSelectAllWhenFocused(true);
        search.onTextChange = [this] { filter(); };
        search.navigate = [this](const KeyPress& key) { return keyPressed(key); };
        list.setTitle("Track search results");
        list.setRowHeight(42);
        list.setOutlineThickness(1);
        list.setColour(ListBox::backgroundColourId, ui::panel);
        list.setColour(ListBox::outlineColourId, ui::line);
        show.primary = true;
        show.onClick = [this] { choose(list.getSelectedRow()); };
        addAndMakeVisible(search);
        addAndMakeVisible(list);
        addAndMakeVisible(show);
        setSize(384, 350);
        filter();
    }

    ~TrackFinder() override { list.setModel(nullptr); }

    void focusSearch() { search.grabKeyboardFocus(); }

    void resized() override
    {
        auto bounds = getLocalBounds().reduced(9);
        search.setBounds(bounds.removeFromTop(35));
        bounds.removeFromTop(7);
        auto footer = bounds.removeFromBottom(31);
        show.setBounds(footer.removeFromRight(112));
        bounds.removeFromBottom(7);
        list.setBounds(bounds);
    }

    void paintOverChildren(Graphics& g) override
    {
        if (matches.empty())
            ui::label(g, rows.empty() ? "This project has no tracks" : "No matching tracks",
                      list.getBounds().reduced(10), 14.f, ui::quiet, false, Justification::centred);
    }

    bool keyPressed(const KeyPress& key) override
    {
        const auto code = key.getKeyCode();
        if (code == KeyPress::escapeKey)
        {
            if (auto* box = findParentComponentOfClass<CallOutBox>()) box->dismiss();
            return true;
        }
        if (key.getModifiers().isCommandDown() && (code == 'F' || code == 'f'))
        {
            focusSearch();
            return true;
        }
        if (code == KeyPress::returnKey)
        {
            choose(list.getSelectedRow());
            return true;
        }
        if (key.getModifiers().isAnyModifierKeyDown() || (code != KeyPress::upKey && code != KeyPress::downKey)) return false;
        if (!matches.empty())
            list.selectRow(jlimit(0, int(matches.size() - 1), list.getSelectedRow() + (code == KeyPress::upKey ? -1 : 1)));
        return true;
    }

  private:
    struct Row { String id, name, detail, searchable; Colour colour; };
    class SearchField final : public TextEditor
    {
      public:
        std::function<bool(const KeyPress&)> navigate;
        bool keyPressed(const KeyPress& key) override { return navigate(key) || TextEditor::keyPressed(key); }
    };

    void filter()
    {
        const auto query = search.getText().trim().toLowerCase();
        auto words = StringArray::fromTokens(query, " \t\r\n", "");
        words.removeEmptyStrings();
        matches.clear();
        for (size_t i = 0; i < rows.size(); ++i)
            if (std::all_of(words.begin(), words.end(), [&](const auto& word) { return rows[i].searchable.contains(word); }))
                matches.push_back(i);
        if (query.isNotEmpty())
        {
            const auto priority = [&](size_t index) {
                const auto& name = rows[index].name;
                return name.equalsIgnoreCase(query) ? 0 : name.startsWithIgnoreCase(query) ? 1 : 2;
            };
            std::stable_sort(matches.begin(), matches.end(), [&](auto a, auto b) { return priority(a) < priority(b); });
        }
        list.updateContent();
        if (matches.empty()) list.deselectAllRows();
        else
        {
            const auto previous = query.isEmpty() ? std::find_if(matches.begin(), matches.end(),
                [&](size_t index) { return rows[index].id == initialTrack; }) : matches.end();
            list.selectRow(previous == matches.end() ? 0 : int(previous - matches.begin()));
        }
        show.setEnabled(!matches.empty());
        repaint();
    }

    int getNumRows() override { return int(matches.size()); }
    String getNameForRow(int row) override
    {
        if (!isPositiveAndBelow(row, getNumRows())) return {};
        const auto& item = rows[matches[size_t(row)]];
        return item.name + ", " + item.detail;
    }
    void paintListBoxItem(int row, Graphics& g, int width, int height, bool selected) override
    {
        if (!isPositiveAndBelow(row, getNumRows())) return;
        const auto& item = rows[matches[size_t(row)]];
        if (selected) g.fillAll(ui::raised);
        g.setColour(item.colour);
        g.fillRoundedRectangle(7.f, 8.f, 4.f, float(height - 16), 2.f);
        auto text = Rectangle<int>(18, 2, width - 24, height - 4);
        ui::label(g, item.name, text.removeFromTop(21), 15.f, ui::text, true);
        ui::label(g, item.detail, text, 12.f, ui::dim);
    }
    void listBoxItemDoubleClicked(int row, const MouseEvent&) override { choose(row); }
    void returnKeyPressed(int row) override { choose(row); }
    void selectedRowsChanged(int row) override { show.setEnabled(isPositiveAndBelow(row, getNumRows())); }
    void choose(int row)
    {
        auto* box = findParentComponentOfClass<CallOutBox>();
        if (!isPositiveAndBelow(row, getNumRows()) || !box || !chooseTrack) return;
        auto id = rows[matches[size_t(row)]].id;
        auto callback = std::move(chooseTrack);
        box->dismiss();
        MessageManager::callAsync([callback = std::move(callback), id = std::move(id)] { callback(id); });
    }

    std::vector<Row> rows;
    std::vector<size_t> matches;
    String initialTrack;
    std::function<void(String)> chooseTrack;
    SearchField search;
    ListBox list;
    ui::Button show{"Show track"};
};
} // namespace
void Studio::syncTimelineControls()
{
    conductorMap=ConductorMap(session);overview.setLength(conductorMap.barStart(session.bars));
    loop.active = session.loopEnabled;
    loop.repaint();
    snapButton.setButtonText("Snap " + gridName(session.snapGrid) +
                             (session.tripletGrid && session.snapGrid > 0 ? " T" : ""));
    refreshConductorReadout(engine.position());
}
void Studio::refreshConductorReadout(double beat)
{
    positionClock.update(beat,conductorMap,session.timeInSeconds);
    if(generator && generator->isVisible())generator->updateTempo(conductorMap.tempoAt(beat));
    auto bpm=String(conductorMap.tempoAt(beat),2).trimCharactersAtEnd("0").trimCharactersAtEnd(".");
    if(!tempo.isBeingEdited() && tempo.getText()!=bpm)tempo.setText(bpm,dontSendNotification);
    const auto signature=conductorMap.meterAt(std::round(beat*960.)/960.);auto text=String(signature.numerator)+"/"+String(signature.denominator);
    if(text!=meter.getButtonText())meter.setButtonText(text);
    const auto bars=String(session.bars)+(session.bars==1?" bar":" bars");if(length.getButtonText()!=bars)length.setButtonText(bars);
}
void Studio::commitConductor()
{
    reprojectTimeLockedClips(session,conductorMap);
    for(const auto& track:session.tracks)
        if(std::any_of(track.clips.begin(),track.clips.end(),[](const Clip& c){return c.elastic.enabled;}))
        {
            stageConductorEdit(lastEdit);return;
        }
    if(engine.setConductor(session)){checkpoint();arrangement.refresh();}else sync();
    if(!undoStack.empty())undoStack.back().conductorEdit=true;
    syncTimelineControls();if(generator)generator->updateTempo(conductorMap.tempoAt(engine.position()));repaint();
}
void Studio::commitRanges()
{
    arrangement.cancelRangeDrag();
    stopMidiSource();
    engine.setRanges(session);
    syncTimelineControls();
    checkpoint();
    arrangement.repaint();
    overview.repaint();
}
bool Studio::loopSelection()
{
    const auto span = arrangement.selectedClipSpan();
    if (span.isEmpty())
    {
        notify("Select one or more clips to loop.");
        return false;
    }
    session.loopStart = span.getStart();
    session.loopEnd = span.getEnd();
    session.loopEnabled = true;
    commitRanges();
    notify("Loop set to the clip selection");
    return true;
}
void Studio::snapMenu()
{
    PopupMenu m;
    m.addSectionHeader("Snap grid");
    static constexpr double values[] = {0, 4, 2, 1, .5, .25, .125, .0625};
    for (int i = 0; i < (int)std::size(values); ++i)
        m.addItem(i + 1, gridName(values[i]), true, std::abs(values[i] - session.snapGrid) < .000001);
    m.addSeparator();
    m.addItem(20, "Straight", true, !session.tripletGrid);
    m.addItem(21, "Triplet", true, session.tripletGrid);
    m.showMenuAsync(PopupMenu::Options().withTargetComponent(&snapButton),
                    [safe = SafePointer<Studio>(this)](int r)
                    {
                        if (!safe || !r)
                            return;
                        if (isPositiveAndBelow(r - 1, (int)std::size(values)))
                            safe->session.snapGrid = values[r - 1];
                        else if (r == 20 || r == 21)
                            safe->session.tripletGrid = r == 21;
                        safe->syncTimelineControls();
                        safe->arrangement.refresh();
                        safe->checkpoint();
                    });
}
void Studio::rangeMenu()
{
    PopupMenu m;
    const auto song = timeline::bounds(session, false), loopRange = timeline::bounds(session, true);
    const double beat = timeline::snap(session, engine.position());
    m.addSectionHeader("Song  " + timeline::musicalPosition(song.getStart(),conductorMap) + " - " + timeline::musicalPosition(song.getEnd(),conductorMap));
    m.addItem(1, "Set song start at playhead", beat < song.getEnd());
    m.addItem(2, "Set song end at playhead", beat > song.getStart());
    m.addItem(3, "Use loop as song range");
    m.addItem(4, "Reset song to arrangement");
    m.addItem(12,"Enter song boundaries...");
    m.addSectionHeader("Loop  " + timeline::musicalPosition(loopRange.getStart(),conductorMap) + " - " + timeline::musicalPosition(loopRange.getEnd(),conductorMap));
    m.addItem(5, "Set loop start at playhead", beat < loopRange.getEnd());
    m.addItem(6, "Set loop end at playhead", beat > loopRange.getStart());
    m.addItem(7, "Loop selected clip",
              active >= 0 && active == arrangement.selectedTrack() && arrangement.selectedClipIndex() >= 0);
    m.addItem(8, "Use song as loop range");
    m.addItem(9, "Reset loop to arrangement");
    m.addItem(13,"Enter loop boundaries...");
    m.addSeparator();
    m.addItem(10, "Change arrangement length...");
    m.addItem(11, "Recording options...");
    m.showMenuAsync(PopupMenu::Options().withTargetComponent(&length),
                    [safe = SafePointer<Studio>(this), beat, song, loopRange](int r)
                    {
                        if (!safe || !r || safe->recording)
                            return;
                        auto &s = safe->session;
                        switch (r)
                        {
                        case 1:
                            s.songStart = beat;
                            break;
                        case 2:
                            s.songEnd = beat;
                            break;
                        case 3:
                            s.songStart = loopRange.getStart();
                            s.songEnd = loopRange.getEnd();
                            break;
                        case 4:
                            s.songStart = 0;
                            s.songEnd = -1;
                            break;
                        case 5:
                            s.loopStart = beat;
                            break;
                        case 6:
                            s.loopEnd = beat;
                            break;
                        case 7:
                            safe->loopSelection();
                            return;
                        case 8:
                            s.loopStart = song.getStart();
                            s.loopEnd = song.getEnd();
                            break;
                        case 9:
                            s.loopStart = 0;
                            s.loopEnd = -1;
                            break;
                        case 12:case 13:safe->editNamedRange(r==13);return;
                        case 11:
                            safe->recordMenu();
                            return;
                        case 10:
                            safe->chooseLength();
                            return;
                        default:
                            return;
                        }
                        safe->commitRanges();
                    });
}
void Studio::editNamedRange(bool useLoop)
{
    if(recording)return;auto range=timeline::bounds(session,useLoop,conductorMap);
    auto* form=new AlertWindow(useLoop?"Loop boundaries":"Song boundaries","Enter one-based bar.beat.tick positions.",MessageBoxIconType::NoIcon,this);
    form->addTextEditor("start",timeline::musicalPosition(range.getStart(),conductorMap),"Start");form->addTextEditor("end",timeline::musicalPosition(range.getEnd(),conductorMap),"End");
    form->addButton("Apply",1,KeyPress(KeyPress::returnKey));form->addButton("Cancel",0,KeyPress(KeyPress::escapeKey));
    form->enterModalState(true,ModalCallbackFunction::create([safe=SafePointer<Studio>(this),dialog=SafePointer<AlertWindow>(form),useLoop,folder=session.folder](int choice){
        if(!safe||!dialog||!choice||safe->recording||folder!=safe->session.folder)return;
        auto a=timeline::parseMusicalPosition(dialog->getTextEditorContents("start"),safe->conductorMap),b=timeline::parseMusicalPosition(dialog->getTextEditorContents("end"),safe->conductorMap);
        if(!a||!b||*b-*a<1./960.-1.e-9||*b>safe->conductorMap.barStart(safe->session.bars)+1.e-9){safe->showProblem("Enter an end after the start and within the song.");return;}
        auto& s=safe->session;if(useLoop){s.loopStart=*a;s.loopEnd=*b;}else{s.songStart=*a;s.songEnd=*b;}safe->commitRanges();
    }),true);
}
void Studio::viewMenu()
{
    PopupMenu m;
    m.addSectionHeader("Timeline");
    m.addItem(31, String::fromUTF8(u8"Find track…"), !session.tracks.empty());
    m.addItem(30,"Conductor lane",true,arrangement.conductorVisible());
    m.addItem(1, "Fit song");
    m.addItem(2, "Zoom to selected clip", arrangement.selectedClipIndex() >= 0);
    m.addItem(3, "Zoom in");
    m.addItem(4, "Zoom out");
    auto *t = selected();
    if (t)
    {
        m.addSectionHeader(t->name + " / track height");
        const int heights[] = {0, 76, 136, 232, 360};
        const char *names[] = {"Automatic", "Compact", "Medium", "Tall", "Extra tall"};
        for (int i = 0; i < 5; ++i)
            m.addItem(10 + i, names[i], true, t->rowHeight == heights[i]);
        if (t->type == "audio")
        {
            m.addSectionHeader("Waveform magnification");
            for (int i = 0; i < 4; ++i)
                m.addItem(20 + i, String(1 << i) + "x" + (i == 0 ? " (original level)" : ""), true,
                          t->waveformScale == float(1 << i));
        }
    }
    const auto owner = channelId(active);
    m.showMenuAsync(PopupMenu::Options().withTargetComponent(&viewButton),
                    [safe = SafePointer<Studio>(this), owner](int r)
                    {
                        if (!safe || !r)
                            return;
                        if (r == 31) { safe->findTrack(); return; }
                        if(r==30){safe->arrangement.setConductorVisible(!safe->arrangement.conductorVisible());return;}
                        if (r == 1)
                        {
                            safe->arrangement.fitSong();
                            return;
                        }
                        if (r == 2)
                        {
                            safe->arrangement.zoomToSelectedClip();
                            return;
                        }
                        if (r == 3 || r == 4)
                        {
                            safe->arrangement.setPixelsPerBeat(safe->arrangement.pixelsPerBeat() *
                                                               (r == 3 ? 1.5f : 1.f / 1.5f));
                            return;
                        }
                        auto *t = safe->selected();
                        if (!t || t->id != owner)
                            return;
                        if (r >= 10 && r <= 14)
                        {
                            const int heights[] = {0, 76, 136, 232, 360};
                            t->rowHeight = heights[r - 10];
                        }
                        else if (r >= 20 && r <= 23 && t->type == "audio")
                            t->waveformScale = float(1 << (r - 20));
                        else
                            return;
                        safe->checkpoint();
                        safe->arrangement.refresh();
                        safe->arrangement.selectTrack(safe->active);
                    });
}

void Studio::findTrack()
{
    if (session.tracks.empty()) return;
    auto finder = std::make_unique<TrackFinder>(session, channelId(active), [safe = SafePointer<Studio>(this), project = projectOpenRevision](String id) {
        if (!safe || safe->projectOpenRevision != project) return;
        const auto& tracks = safe->session.tracks;
        const auto found = std::find_if(tracks.begin(), tracks.end(), [&](const auto& track) { return track.id == id; });
        if (found == tracks.end()) return;
        const int index = int(found - tracks.begin());
        safe->arrangement.selectTrack(index);
        if (safe->active != index) safe->select(index);
    });
    auto panel = SafePointer<TrackFinder>(finder.get());
    auto& anchor = viewButton.isVisible() ? viewButton : expandMixer;
    auto& popup = CallOutBox::launchAsynchronously(std::move(finder), getLocalArea(&anchor, anchor.getLocalBounds()), this);
    popup.setDismissalMouseClicksAreAlwaysConsumed(true);
    if (panel) panel->focusSearch();
}
} // namespace studio
