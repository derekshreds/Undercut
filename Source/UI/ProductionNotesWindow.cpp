#include "ProductionNotesWindow.h"
#include "../Model/Conductor.h"
#include "../Model/Timeline.h"
#include "Theme.h"
#include <cmath>

namespace studio
{
using namespace juce;
namespace
{
const Colour graphite{0xff101619}, surface{0xff182024}, divider{0xff344044}, ink{0xfff0f5f2},
    secondary{0xffadc0bb}, selected{0xff243d39}, teal{0xff83dfc0};

const Track *trackFor(const Session &s, const String &id)
{
    auto t = std::find_if(s.tracks.begin(), s.tracks.end(), [&](const auto &v) { return v.id == id; });
    return t == s.tracks.end() ? nullptr : &*t;
}
String barRange(Range<double> beats, const ConductorMap &map)
{
    if (beats.isEmpty())
        return "Outside arrangement";
    const auto first = map.barAt(beats.getStart()),
               last = map.barAt(jmax(beats.getStart(), beats.getEnd() - 1.e-7));
    if (std::abs(map.barStart(first) - beats.getStart()) < 1.e-6 &&
        std::abs(map.barStart(last + 1) - beats.getEnd()) < 1.e-6)
        return first == last ? "Bar " + String(first + 1) : "Bars " + String(first + 1) + juce::String::fromUTF8(u8"–") + String(last + 1);
    return timeline::musicalPosition(beats.getStart(), map) + juce::String::fromUTF8(u8" – ") +
           timeline::musicalPosition(beats.getEnd(), map);
}
String timeText(double seconds)
{
    const int s = jmax(0, roundToInt(seconds));
    return String(s / 60) + ":" + String(s % 60).paddedLeft('0', 2);
}
void textLabel(Label &label, const String &name, float height, Colour colour, bool strong = false)
{
    label.setName(name);
    label.setTitle(name);
    label.setFont(brand::font(height, strong));
    label.setColour(Label::textColourId, colour);
    label.setBorderSize({0, 0, 0, 0});
    label.setMinimumHorizontalScale(1.f);
    label.setJustificationType(Justification::centredLeft);
}
void reading(TextEditor &editor, const String &name, float height, Colour colour)
{
    editor.setName(name);
    editor.setTitle(name);
    editor.setMultiLine(true, true);
    editor.setReadOnly(true);
    editor.setScrollbarsShown(true);
    editor.setCaretVisible(false);
    editor.setPopupMenuEnabled(true);
    editor.setIndents(0, 1);
    editor.setBorder({0, 0, 0, 0});
    editor.setFont(brand::font(height));
    editor.setColour(TextEditor::textColourId, colour);
    editor.setColour(TextEditor::backgroundColourId, Colours::transparentBlack);
    editor.setColour(TextEditor::outlineColourId, Colours::transparentBlack);
    editor.setColour(TextEditor::focusedOutlineColourId, divider);
}
class Layers final : public Component
{
  public:
    Layers()
    {
        setTitle("Featured layers");
        setName("Featured layers");
    }
    void load(const Session &s, const productionNotes::Chapter &c)
    {
        tracks.clear();
        StringArray names;
        std::vector<double> barLines;
        const ConductorMap map(s);
        for (auto bar = map.barAt(c.beats.getStart());
             bar <= map.barAt(c.beats.getEnd()) && barLines.size() < 512; ++bar)
        {
            const auto pos = map.barStart(bar);
            if (c.beats.contains(pos))
                barLines.push_back((pos - c.beats.getStart()) / c.beats.getLength());
        }
        bars = std::move(barLines);
        for (auto &id : c.tracks)
        {
            const auto *t = trackFor(s, id);
            Layer layer;
            layer.name = t ? t->name : String("Unavailable layer");
            layer.colour = t ? t->colour : secondary;
            names.add(layer.name);
            if (t && !c.beats.isEmpty())
            {
                for (const auto &clip : t->clips)
                {
                    auto included = c.beats.getIntersectionWith({clip.beat, clip.beat + clip.length});
                    if (included.isEmpty())
                        continue;
                    auto add = [&](double begin, double end, float y)
                    {
                        const auto local = Range<double>(begin, end).getIntersectionWith(c.beats);
                        if (!local.isEmpty() && layer.marks.size() < 4096)
                            layer.marks.push_back(
                                {float((local.getStart() - c.beats.getStart()) / c.beats.getLength()),
                                 float((local.getEnd() - c.beats.getStart()) / c.beats.getLength()), y});
                    };
                    if (t->type == "midi")
                    {
                        for (const auto &note : clip.notes)
                        {
                            if (layer.marks.size() >= 4096)
                                break;
                            add(clip.beat + note.beat, clip.beat + note.beat + note.length, float(note.pitch));
                        }
                    }
                    else
                        add(included.getStart(), included.getEnd(), -1);
                    if (layer.marks.size() >= 4096)
                        break;
                }
            }
            float lo = 127, hi = 0;
            for (auto m : layer.marks)
                if (m.pitch >= 0)
                {
                    lo = jmin(lo, m.pitch);
                    hi = jmax(hi, m.pitch);
                }
            for (auto &m : layer.marks)
                if (m.pitch >= 0)
                    m.pitch = hi == lo ? .5f : (m.pitch - lo) / (hi - lo);
            tracks.push_back(std::move(layer));
        }
        setDescription(names.joinIntoString(", "));
        repaint();
    }
    int heightFor(int w) const { return layout(nullptr, w); }
    void paint(Graphics &g) override { layout(&g, getWidth()); }
    std::unique_ptr<AccessibilityHandler> createAccessibilityHandler() override
    {
        return std::make_unique<AccessibilityHandler>(*this, AccessibilityRole::staticText);
    }

  private:
    int layout(Graphics *g, int width) const
    {
        const auto font = brand::font(13, true);
        const auto gap = 6;
        int x = 0, y = 0;
        if (width >= 450)
        {
            const int namesWidth = jlimit(100, 170, width / 3);
            for (const auto &item : tracks)
            {
                if (g)
                {
                    const Rectangle<int> r(0, y, width, 27),
                        lane = r.withTrimmedLeft(namesWidth + 6).reduced(0, 3);
                    g->setColour(item.colour);
                    g->fillEllipse(2, float(y + 10), 6.f, 6.f);
                    g->setColour(ink);
                    g->setFont(font);
                    g->drawText(item.name, r.withWidth(namesWidth).withTrimmedLeft(13),
                                Justification::centredLeft, true);
                    g->setColour(graphite);
                    g->fillRoundedRectangle(lane.toFloat(), 3);
                    for (auto bar : bars)
                    {
                        g->setColour(divider);
                        g->drawVerticalLine(lane.getX() + roundToInt(lane.getWidth() * bar),
                                            float(lane.getY() + 1), float(lane.getBottom() - 1));
                    }
                    for (const auto &m : item.marks)
                    {
                        const float x1 = float(lane.getX()) + lane.getWidth() * m.a,
                                    x2 = float(lane.getX()) + lane.getWidth() * m.b;
                        g->setColour(item.colour.withAlpha(m.pitch < 0 ? .55f : .92f));
                        if (m.pitch < 0)
                            g->fillRoundedRectangle(x1, float(lane.getY() + 4), jmax(1.f, x2 - x1 - 1),
                                                    float(lane.getHeight() - 8), 2);
                        else
                            g->fillRect(x1, float(lane.getY() + 3) + (1 - m.pitch) * (lane.getHeight() - 8),
                                        jmax(1.5f, x2 - x1 - .6f), 2.6f);
                    }
                }
                y += 29;
            }
            return y;
        }
        for (const auto &item : tracks)
        {
            const int w = jmin(width, 24 + int(std::ceil(GlyphArrangement::getStringWidth(font, item.name))));
            if (x && x + w > width)
            {
                x = 0;
                y += 26;
            }
            if (g)
            {
                Rectangle<int> r(x, y, w, 21);
                g->setColour(item.colour.withAlpha(.12f));
                g->fillRoundedRectangle(r.toFloat(), 4);
                g->setColour(item.colour);
                g->fillEllipse(float(x + 7), float(y + 8), 5.f, 5.f);
                g->setFont(font);
                g->setColour(ink);
                g->drawText(item.name, r.withTrimmedLeft(17).withTrimmedRight(4), Justification::centredLeft,
                            true);
            }
            x += w + gap;
        }
        return tracks.empty() ? 0 : y + 22;
    }
    struct Mark
    {
        float a, b, pitch;
    };
    struct Layer
    {
        String name;
        Colour colour;
        std::vector<Mark> marks;
    };
    std::vector<Layer> tracks;
    std::vector<double> bars;
};
class ChapterPage final : public Component
{
  public:
    ChapterPage()
    {
        textLabel(range, "Chapter range", 12.7f, teal, true);
        textLabel(headline, "Chapter title", 23, ink, true);
        textLabel(layerHeading, "Layer heading", 13.1f, secondary, true);
        layerHeading.setText("Featured layers", dontSendNotification);
        reading(copy, "Production decision", 16, ink);
        copy.setScrollbarsShown(false);
        for (Component *c : std::initializer_list<Component *>{&range, &headline, &copy, &layerHeading, &layers})
            addAndMakeVisible(c);
    }
    void setChapter(const Session &s, const productionNotes::Chapter &c, const ConductorMap &map)
    {
        range.setText(barRange(c.beats, map) + "    /    " +
                          timeText(map.beatToSeconds(c.beats.getEnd()) - map.beatToSeconds(c.beats.getStart())),
                      dontSendNotification);
        headline.setText(c.title, dontSendNotification);
        copy.setText(c.body, false);
        copy.applyFontToAllText(brand::font(16), true);
        layers.load(s, c);
        layerHeading.setVisible(!c.tracks.isEmpty());
        resized();
    }
    int preferredHeight(int w) const
    {
        AttributedString body;
        body.setText(copy.getText());
        body.setFont(brand::font(16));
        TextLayout layout;
        layout.createLayout(body, float(jmax(22, w - 4)));
        AttributedString head;
        head.setText(headline.getText());
        head.setFont(brand::font(23, true));
        TextLayout titleLayout;
        titleLayout.createLayout(head, float(jmax(22, w - 4)));
        titleHeight = jmax(32, int(std::ceil(titleLayout.getHeight())) + 4);
        bodyHeight = jmax(25, int(std::ceil(layout.getHeight())) + 4);
        return 20 + titleHeight + 8 + bodyHeight + (layerHeading.isVisible() ? 6 + 20 + layers.heightFor(w) : 0) +
               4;
    }
    void resized() override
    {
        auto r = getLocalBounds();
        preferredHeight(getWidth());
        range.setBounds(r.removeFromTop(20));
        headline.setBounds(r.removeFromTop(titleHeight));
        r.removeFromTop(8);
        copy.setBounds(r.removeFromTop(bodyHeight));
        r.removeFromTop(6);
        layerHeading.setBounds(r.removeFromTop(20));
        layers.setBounds(r);
    }

  private:
    Label range, headline, layerHeading;
    TextEditor copy;
    Layers layers;
    mutable int titleHeight = 32, bodyHeight = 50;
};

class GuideEditor final : public Component
{
  public:
    GuideEditor()
    {
        setOpaque(true);
        setFocusContainerType(FocusContainerType::keyboardFocusContainer);
        const auto field = [&](Label &label, TextEditor &editor, const String &name, bool multiline, int limit)
        {
            textLabel(label, name, 12.5f, secondary, true);
            label.setText(name, dontSendNotification);
            editor.setName(name);
            editor.setTitle(name);
            editor.setMultiLine(multiline, multiline);
            editor.setReturnKeyStartsNewLine(multiline);
            editor.setFont(brand::font(14.f));
            editor.setColour(TextEditor::backgroundColourId, surface);
            editor.setColour(TextEditor::textColourId, ink);
            editor.setColour(TextEditor::outlineColourId, divider);
            editor.setColour(TextEditor::focusedOutlineColourId, teal);
            if (limit != 0) editor.setInputRestrictions(limit);
            editor.onEscapeKey = [this] { if (cancel.onClick) cancel.onClick(); };
            addAndMakeVisible(label);
            addAndMakeVisible(editor);
        };
        field(nameLabel, name, "Guide title", false, 0);
        field(summaryLabel, summary, "Song summary", true, 2000);
        field(chapterLabel, chapter, "Chapter title text", false, 160);
        field(notesLabel, notes, "Chapter notes", true, 6000);
        textLabel(range, "Chapter listening range", 12.5f, teal);
        textLabel(status, "Notes editor status", 12.3f, secondary);
        for (auto* button : {&save, &cancel})
        {
            button->setName(button->getButtonText());
            button->setTitle(button->getButtonText());
            addAndMakeVisible(button);
        }
        addChildComponent(range);
        addAndMakeVisible(status);
    }

    void open(const productionNotes::Guide &guide, int index, const ConductorMap &clock)
    {
        const auto hasChapter = isPositiveAndBelow(index, int(guide.chapters.size()));
        name.setText(guide.name, false);
        summary.setText(guide.summary, false);
        chapter.setText(hasChapter ? guide.chapters[size_t(index)].title : String{}, false);
        notes.setText(hasChapter ? guide.chapters[size_t(index)].body : String{}, false);
        range.setText(hasChapter ? barRange(guide.chapters[size_t(index)].beats, clock) : String{},
                      dontSendNotification);
        for (Component *c : std::initializer_list<Component *>{&range, &chapterLabel, &chapter, &notesLabel, &notes})
            c->setVisible(hasChapter);
        message({});
        setVisible(true);
        toFront(false);
        resized();
        auto& input = hasChapter ? notes : summary;
        input.grabKeyboardFocus();
        input.moveCaretToEnd();
    }

    void collect(productionNotes::Guide &guide, int index) const
    {
        guide.name = name.getText();
        guide.summary = summary.getText();
        if (isPositiveAndBelow(index, int(guide.chapters.size())))
        {
            auto& edit = guide.chapters[size_t(index)];
            edit.title = chapter.getText();
            edit.body = notes.getText();
        }
    }

    bool hasChanges(const productionNotes::Guide& guide, int index) const
    {
        if (name.getText() != guide.name || summary.getText() != guide.summary)
            return true;
        if (!isPositiveAndBelow(index, int(guide.chapters.size())))
            return false;
        const auto& saved = guide.chapters[size_t(index)];
        return chapter.getText() != saved.title || notes.getText() != saved.body;
    }

    void message(const String &text)
    {
        status.setText(text, dontSendNotification);
        status.setTooltip(text);
    }

    void paint(Graphics &g) override { g.fillAll(graphite); }

    void resized() override
    {
        auto r = getLocalBounds().reduced(22, 14);
        auto footer = r.removeFromBottom(48);
        status.setBounds(footer.removeFromTop(18));
        cancel.setBounds(footer.removeFromRight(cancel.preferredWidth()).reduced(0, 2));
        footer.removeFromRight(8);
        save.setBounds(footer.removeFromRight(save.preferredWidth()).reduced(0, 2));
        const auto fit = [&](Label &label, TextEditor &editor, int height)
        {
            label.setBounds(r.removeFromTop(18));
            editor.setBounds(r.removeFromTop(height));
            r.removeFromTop(8);
        };
        fit(nameLabel, name, 31);
        fit(summaryLabel, summary, chapter.isVisible() ? jmin(122, getHeight() / 5) : r.getHeight() - 20);
        if (chapter.isVisible())
        {
            range.setBounds(r.removeFromTop(20));
            fit(chapterLabel, chapter, 31);
            fit(notesLabel, notes, jmax(0, r.getHeight() - 24));
        }
    }

    ui::Button save{"Save notes"}, cancel{"Cancel"};

  private:
    Label nameLabel, summaryLabel, range, chapterLabel, notesLabel, status;
    TextEditor name, summary, chapter, notes;
};
} // namespace
class ProductionNotesWindow::Panel final : public Component, private ListBoxModel, private Timer
{
  public:
    Panel(const Session &s, productionNotes::Guide g, Image image, ProductionNotesActions a)
        : session(s), guide(std::move(g)), map(s), art(std::move(image)), actions(std::move(a)),
          chapters("Listening chapters", this)
    {
        setOpaque(true);
        setWantsKeyboardFocus(true);
        textLabel(title, "Song title", 27, ink, true);
        textLabel(metadata, "Arrangement information", 12.5f, secondary);
        metadata.setText(String(s.bars) + juce::String::fromUTF8(u8" bars   ·   ") + timeText(map.beatToSeconds(map.barStart(s.bars))) +
                             juce::String::fromUTF8(u8"   ·   ") + String(s.bpm, std::floor(s.bpm) == s.bpm ? 0 : 1) + " BPM" +
                             (s.tempos.empty() ? "" : " at start") + juce::String::fromUTF8(u8"   ·   ") + String(s.initialNumerator) +
                             "/" + String(s.initialDenominator),
                         dontSendNotification);
        reading(summary, "Song introduction", 13.5f, secondary);
        chapters.setTitle("Listening chapters");
        chapters.setRowHeight(53);
        chapters.setOutlineThickness(0);
        chapters.setColour(ListBox::backgroundColourId, graphite);
        chapters.getVerticalScrollBar().setColour(ScrollBar::thumbColourId, divider);
        chapters.setMultipleSelectionEnabled(false);
        chapterView.setName("Listening chapter");
        chapterView.setTitle("Listening chapter");
        chapterView.setViewedComponent(&page, false);
        chapterView.setScrollBarsShown(true, false);
        chapterView.setScrollBarThickness(8);
        chapterView.getVerticalScrollBar().setColour(ScrollBar::thumbColourId, divider);
        textLabel(status, "Listening status", 12.3f, secondary);
        status.setJustificationType(Justification::centredLeft);
        for (auto *b : {&mix, &layers, &show, &back})
        {
            b->setTitle(b->getButtonText());
            b->setName(b->getButtonText());
            b->setWantsKeyboardFocus(true);
        }
        mix.setTooltip("Loop this chapter in the current mix.");
        layers.setTooltip("Loop only the featured layers through their project routing.");
        show.setTooltip("Open the featured channel and its instrument or effect in the arrangement.");
        back.setTooltip("Restore the mix and transport position.");
        mix.onClick = [this] { listen(false); };
        layers.onClick = [this] { listen(true); };
        back.onClick = [this] { finish(true); };
        show.onClick = [this]
        {
            if (chapter() && actions.showControl)
            {
                auto r = actions.showControl(*chapter());
                if (r.failed())
                    message(r.getErrorMessage());
                else
                    message("Opened the featured control in the project.");
            }
        };
        for (auto* button : {&edit, &add})
        {
            button->setName(button->getButtonText());
            button->setTitle(button->getButtonText());
        }
        edit.onClick = [this] { startEdit(false); };
        add.onClick = [this] { startEdit(true); };
        add.setTooltip("Use the selected clips, the active loop or the current bar for the listening range.");
        editor.save.onClick = [this] { saveEdits(); };
        editor.cancel.onClick = [this] { cancelEdit(); };
        textLabel(empty, "No listening chapters", 14.f, secondary);
        empty.setText("Add a listening chapter from the arrangement.", dontSendNotification);
        for (Component *c : std::initializer_list<Component *>{
                 &title, &metadata, &summary, &chapters, &chapterView, &mix, &layers, &show, &back, &status, &empty})
            addAndMakeVisible(c);
        if (actions.openDraft && actions.saveDraft) addAndMakeVisible(edit);
        if (actions.openDraft && actions.saveDraft && actions.captureChapter) addAndMakeVisible(add);
        addChildComponent(editor);
        refreshGuide({});
        startTimerHz(10);
    }
    ~Panel() override
    {
        finish(false);
        chapterView.setViewedComponent(nullptr, false);
        chapters.setModel(nullptr);
    }
    void finish(bool resume)
    {
        if (mode != -1 && actions.finish)
            actions.finish(resume);
        mode = -1;
        playBeat.reset();
        message({});
        buttons();
        repaint();
    }
    bool hasPendingEdits() const
    {
        return editable && (addingChapter || editor.hasChanges(editable->guide, editIndex));
    }
    void discardEdits()
    {
        if (editable)
            cancelEdit();
    }
    bool saveEdits()
    {
        if (!editable || !actions.saveDraft) return false;
        auto proposal = *editable;
        editor.collect(proposal.guide, editIndex);
        if (proposal.guide.chapters.empty() && proposal.guide.summary.trim().isEmpty())
        {
            editor.message("Enter a song summary before saving.");
            return false;
        }
        if (auto result = actions.saveDraft(proposal); result.failed())
        {
            editor.message(result.getErrorMessage());
            return false;
        }
        const auto selectedId = isPositiveAndBelow(editIndex, int(proposal.guide.chapters.size()))
            ? proposal.guide.chapters[size_t(editIndex)].id : String{};
        guide = std::move(proposal.guide);
        map = ConductorMap(session);
        const Range<double> arrangementRange(0., map.barStart(session.bars));
        for (auto& entry : guide.chapters)
            entry.beats = entry.beats.getIntersectionWith(arrangementRange);
        cancelEdit();
        refreshGuide(selectedId);
        message("Production notes saved.");
        return true;
    }
    bool keyPressed(const KeyPress &k) override
    {
        if (editor.isVisible())
            return false;
        if (k == KeyPress::escapeKey && mode != -1)
        {
            finish(true);
            return true;
        }
        if (k == KeyPress::spaceKey)
        {
            if (mode != -1)
                finish(true);
            else
                listen(false);
            return true;
        }
        return false;
    }
    int getNumRows() override { return int(guide.chapters.size()); }
    String getNameForRow(int i) override
    {
        return isPositiveAndBelow(i, getNumRows()) ? guide.chapters[size_t(i)].title : String{};
    }
    String getTooltipForRow(int i) override
    {
        if (!isPositiveAndBelow(i, getNumRows()))
            return {};
        const auto &c = guide.chapters[size_t(i)];
        return c.title + juce::String::fromUTF8(u8" · ") + barRange(c.beats, map);
    }
    void paintListBoxItem(int i, Graphics &g, int w, int h, bool current) override
    {
        if (!isPositiveAndBelow(i, getNumRows()))
            return;
        const auto &c = guide.chapters[size_t(i)];
        auto r = Rectangle<int>(2, 1, w - 5, h - 3);
        if (current)
        {
            g.setColour(selected);
            g.fillRoundedRectangle(r.toFloat(), 5);
            g.setColour(tint(c));
            g.fillRoundedRectangle(float(r.getX()), float(r.getY() + 5), 3.f, float(r.getHeight() - 10), 1.5f);
        }
        r = r.reduced(11, 4);
        g.setColour(current ? teal : secondary);
        g.setFont(brand::mono(11.1f));
        g.drawText(barRange(c.beats, map), r.removeFromTop(16), Justification::centredLeft);
        g.setFont(brand::font(14, true));
        g.setColour(ink);
        g.drawFittedText(c.title, r, Justification::centredLeft, 2, .94f);
    }
    void selectedRowsChanged(int row) override
    {
        if (!isPositiveAndBelow(row, getNumRows()))
            return;
        if (chosen != row)
            finish(true);
        chosen = row;
        page.setChapter(session, guide.chapters[size_t(row)], map);
        chapterView.setViewPosition(0, 0);
        buttons();
        layoutPage();
        repaint();
    }
    void resized() override
    {
        const bool wide = getWidth() >= 850;
        const int margin = wide ? 22 : 14;
        auto r = getLocalBounds().reduced(margin, 12);
        auto header = r.removeFromTop(wide ? 92 : 91);
        cover = header.removeFromLeft(wide ? 91 : 80).reduced(0, 2);
        header.removeFromLeft(wide ? 17 : 12);
        auto line = header.removeFromTop(32);
        if (add.isVisible())
        {
            add.setBounds(line.removeFromRight(add.preferredWidth()).reduced(0, 2));
            line.removeFromRight(6);
        }
        if (edit.isVisible())
        {
            edit.setBounds(line.removeFromRight(edit.preferredWidth()).reduced(0, 2));
            line.removeFromRight(9);
        }
        title.setBounds(line);
        metadata.setBounds(header.removeFromTop(20));
        summary.setBounds(header);
        r.removeFromTop(10);
        rail = r.removeFromTop(28);
        r.removeFromTop(11);
        auto footer = r.removeFromBottom(36);
        if (!inlineStatus)
            status.setBounds(r.removeFromBottom(status.getText().isNotEmpty() ? 21 : 0).reduced(2, 0));
        r.removeFromBottom(5);
        auto action = [&](ui::Button &b)
        {
            b.setBounds(footer.removeFromLeft(b.preferredWidth()).reduced(0, 3));
            footer.removeFromLeft(6);
        };
        action(mix);
        action(layers);
        action(show);
        back.setBounds(footer.removeFromRight(back.preferredWidth()).reduced(0, 3));
        if (inlineStatus)
            status.setBounds(footer.reduced(3, 0));
        auto sidebar =
            r.removeFromLeft(wide ? jlimit(218, 305, getWidth() / 3) : jlimit(165, 214, getWidth() / 3));
        sideHeading = sidebar.removeFromTop(23);
        chapters.setBounds(sidebar);
        r.removeFromLeft(12);
        card = r;
        auto inset = r.reduced(wide ? 19 : 13, wide ? 15 : 10);
        chapterView.setBounds(inset);
        empty.setBounds(inset.removeFromTop(26));
        editor.setBounds(getLocalBounds());
        layoutPage();
    }
    void paint(Graphics &g) override
    {
        g.fillAll(graphite);
        if (art.isValid())
        {
            Graphics::ScopedSaveState saved(g);
            Path p;
            p.addRoundedRectangle(cover.toFloat(), 6);
            g.reduceClipRegion(p);
            g.drawImageWithin(art, cover.getX(), cover.getY(), cover.getWidth(), cover.getHeight(),
                              RectanglePlacement::fillDestination);
        }
        else
        {
            g.setColour(surface);
            g.fillRoundedRectangle(cover.toFloat(), 6);
            ui::icon(g, ui::Icon::logo, cover.reduced(15).toFloat(), teal);
        }
        g.setColour(surface);
        g.fillRoundedRectangle(card.toFloat(), 7);
        g.setColour(divider);
        g.drawRoundedRectangle(card.toFloat().reduced(.5f), 7, 1);
        g.setColour(secondary);
        g.setFont(brand::font(12.7f, true));
        g.drawText("Listening chapters", sideHeading.reduced(4, 0), Justification::centredLeft);
        drawRail(g);
    }
    void mouseDown(const MouseEvent &event) override
    {
        if (!rail.contains(event.getPosition()) || rail.getWidth() <= 0)
            return;
        const double b =
            jlimit(0., 1., double(event.x - rail.getX()) / rail.getWidth()) * map.barStart(session.bars);
        int nearest = -1;
        double distance = std::numeric_limits<double>::infinity();
        for (int i = 0; i < getNumRows(); ++i)
        {
            auto beats = guide.chapters[size_t(i)].beats;
            if (beats.isEmpty())
                continue;
            auto d = std::abs(beats.clipValue(b) - b);
            if (d < distance)
            {
                distance = d;
                nearest = i;
            }
        }
        if (nearest >= 0)
            chapters.selectRow(nearest);
    }

  private:
    void refreshGuide(const String &selectedId)
    {
        title.setText(guide.name, dontSendNotification);
        summary.setText(guide.summary, false);
        summary.applyFontToAllText(brand::font(13.5f), true);
        const auto haveChapters = !guide.chapters.empty();
        empty.setVisible(!haveChapters);
        chapterView.setVisible(haveChapters);
        chapters.updateContent();
        if (haveChapters)
        {
            const auto item = std::find_if(guide.chapters.begin(), guide.chapters.end(),
                                           [&](const auto &entry) { return entry.id == selectedId; });
            const int row = item == guide.chapters.end() ? 0 : int(item - guide.chapters.begin());
            chapters.selectRow(row);
            selectedRowsChanged(row);
        }
        else
        {
            chosen = -1;
            chapters.deselectAllRows();
            buttons();
        }
        repaint();
    }

    void startEdit(bool capture)
    {
        if (editable || !actions.openDraft || !actions.saveDraft || (capture && !actions.captureChapter)) return;
        const auto selectedId = chapter() ? chapter()->id : String{};
        finish(true);
        productionNotes::Draft current;
        if (auto result = actions.openDraft(current); result.failed())
        {
            message(result.getErrorMessage());
            return;
        }
        int index = -1;
        if (capture)
        {
            productionNotes::Chapter entry;
            if (auto result = actions.captureChapter(entry); result.failed())
            {
                message(result.getErrorMessage());
                return;
            }
            index = int(current.guide.chapters.size());
            current.guide.chapters.push_back(std::move(entry));
        }
        else
        {
            const auto item = std::find_if(current.guide.chapters.begin(), current.guide.chapters.end(),
                                           [&](const auto &entry) { return entry.id == selectedId; });
            if (item != current.guide.chapters.end()) index = int(item - current.guide.chapters.begin());
        }
        editable = std::move(current);
        editIndex = index;
        addingChapter = capture;
        map = ConductorMap(session);
        editor.open(editable->guide, index, map);
    }

    void cancelEdit()
    {
        editable.reset();
        editIndex = -1;
        addingChapter = false;
        editor.setVisible(false);
        edit.grabKeyboardFocus();
    }

    const productionNotes::Chapter *chapter() const
    {
        return isPositiveAndBelow(chosen, int(guide.chapters.size())) ? &guide.chapters[size_t(chosen)] : nullptr;
    }
    Colour tint(const productionNotes::Chapter &c) const
    {
        for (auto it = session.sections.rbegin(); it != session.sections.rend(); ++it)
            if (it->beat <= c.beats.getStart())
                return it->colour;
        if (auto *t = trackFor(session, c.focusTrack))
            return t->colour;
        return teal;
    }
    void drawRail(Graphics &g)
    {
        if (rail.isEmpty())
            return;
        const auto max = map.barStart(session.bars);
        if (max <= 0)
            return;
        auto x = [&](double b) { return rail.getX() + roundToInt(rail.getWidth() * jlimit(0., 1., b / max)); };
        g.setColour(surface);
        g.fillRoundedRectangle(rail.toFloat(), 4);
        const auto section = [&](double start, double end, const String &name, Colour c)
        {
            const auto a = x(start);
            const auto w = x(end) - a - 1;
            if (w <= 0)
                return;
            Rectangle<int> r(a, rail.getY(), w, rail.getHeight() - 4);
            g.setColour(c.withAlpha(.17f));
            g.fillRoundedRectangle(r.toFloat(), 3);
            g.setColour(c);
            g.fillRect(r.removeFromLeft(2));
            if (w > 30)
            {
                g.setFont(brand::font(11.5f, true));
                g.setColour(ink);
                g.drawText(name, r.reduced(5, 1), Justification::centredLeft, true);
            }
        };
        if (session.sections.empty())
        {
            for (auto &c : guide.chapters)
                section(c.beats.getStart(), c.beats.getEnd(), barRange(c.beats, map), tint(c));
        }
        else
            for (size_t i = 0; i < session.sections.size(); ++i)
            {
                const auto &s = session.sections[i];
                section(s.beat, i + 1 < session.sections.size() ? session.sections[i + 1].beat : max, s.name,
                        s.colour);
            }
        if (auto *c = chapter())
        {
            g.setColour(tint(*c));
            g.fillRect(x(c->beats.getStart()), rail.getBottom() - 3,
                       jmax(1, x(c->beats.getEnd()) - x(c->beats.getStart())), 3);
        }
        if (playBeat)
        {
            g.setColour(ink);
            g.drawVerticalLine(x(*playBeat), float(rail.getY()), float(rail.getBottom()));
        }
    }
    void layoutPage()
    {
        const int w = chapterView.getWidth();
        if (w <= 10)
            return;
        int width = w;
        auto h = page.preferredHeight(width);
        if (h > chapterView.getHeight())
        {
            width -= chapterView.getScrollBarThickness();
            h = page.preferredHeight(width);
        }
        page.setSize(width, jmax(h, chapterView.getHeight()));
    }
    void buttons()
    {
        auto *c = chapter();
        mix.setEnabled(c && !c->beats.isEmpty() && bool(actions.play));
        layers.setEnabled(mix.isEnabled() && !c->tracks.isEmpty());
        show.setEnabled(c && c->focusTrack.isNotEmpty() && bool(actions.showControl));
        back.setEnabled(mode != -1);
        mix.active = mode == 0;
        layers.active = mode == 1;
        mix.repaint();
        layers.repaint();
    }
    void listen(bool isolated)
    {
        auto *c = chapter();
        if (!c || !actions.play)
            return;
        auto result = actions.play(*c, isolated);
        if (result.failed())
        {
            message(result.getErrorMessage());
            return;
        }
        mode = isolated ? 1 : 0;
        updateClock(actions.position ? actions.position().value_or(c->beats.getStart()) : c->beats.getStart());
        buttons();
    }
    void message(String text, bool inRow = false)
    {
        bool resize = inlineStatus != inRow || status.getText().isEmpty() != text.isEmpty();
        inlineStatus = inRow;
        status.setText(text, dontSendNotification);
        status.setTooltip(text);
        if (resize)
            resized();
    }
    void updateClock(double beat)
    {
        const auto *c = chapter();
        if (!c)
            return;
        const double start = map.beatToSeconds(c->beats.getStart());
        const String clock = timeText(map.beatToSeconds(beat) - start) + " / " +
                             timeText(map.beatToSeconds(c->beats.getEnd()) - start);
        if (clock != status.getText())
            message(clock, true);
    }
    void timerCallback() override
    {
        if (mode == -1)
            return;
        auto p = actions.position ? actions.position() : std::optional<double>{};
        if (!p)
        {
            finish(false);
            return;
        }
        if (p != playBeat)
        {
            playBeat = p;
            if (inlineStatus)
                updateClock(*p);
            repaint(rail);
        }
    }
    const Session &session;
    productionNotes::Guide guide;
    ConductorMap map;
    Image art;
    ProductionNotesActions actions;
    Label title, metadata, status, empty;
    TextEditor summary;
    ListBox chapters;
    ChapterPage page;
    Viewport chapterView;
    ui::Button mix{"Play section", ui::Icon::play}, layers{"Hear layers", ui::Icon::headphones},
        show{"Show control", ui::Icon::plug}, back{"Back to mix"};
    ui::Button edit{"Edit notes"}, add{"Add chapter"};
    GuideEditor editor;
    Rectangle<int> cover, rail, card, sideHeading;
    int chosen = -1, mode = -1;
    int editIndex = -1;
    bool addingChapter = false;
    bool inlineStatus = false;
    std::optional<double> playBeat;
    std::optional<productionNotes::Draft> editable;
};
ProductionNotesWindow::ProductionNotesWindow(const Session &s, productionNotes::Guide guide, Image image,
                                             Component &owner, ProductionNotesActions actions)
    : DocumentWindow("Production notes", graphite, closeButton)
{
    setUsingNativeTitleBar(true);
    panel = new Panel(s, std::move(guide), std::move(image), std::move(actions));
    setContentOwned(panel, true);
    setResizable(true, false);
    setResizeLimits(650, 425, 1480, 980);
    centreAroundComponent(&owner, jlimit(650, 960, owner.getWidth() - 30),
                          jlimit(425, 610, owner.getHeight() - 55));
}
ProductionNotesWindow::~ProductionNotesWindow()
{
    if (editDecision)
        editDecision->exitModalState(0);
    stopPreview();
    clearContentComponent();
    panel = nullptr;
}
void ProductionNotesWindow::stopPreview()
{
    if (panel)
        panel->finish(false);
}
bool ProductionNotesWindow::hasPendingEdits() const
{
    return panel && panel->hasPendingEdits();
}
void ProductionNotesWindow::confirmPendingEdits(std::function<void()> proceed, std::function<void()> dismissed)
{
    if (!hasPendingEdits())
    {
        proceed();
        return;
    }
    setVisible(true);
    toFront(true);
    if (editDecision)
    {
        editDecision->toFront(true);
        if (dismissed) dismissed();
        return;
    }
    auto* dialog = new AlertWindow("Save changes to Production notes?",
        "Save these notes to the current project before continuing, or discard this draft.",
        MessageBoxIconType::QuestionIcon, this);
    dialog->addButton("Save notes", 1, KeyPress(KeyPress::returnKey));
    dialog->addButton("Discard draft", 2);
    dialog->addButton("Keep editing", 0, KeyPress(KeyPress::escapeKey));
    editDecision = dialog;
    dialog->enterModalState(true, ModalCallbackFunction::create(
        [safe = SafePointer<ProductionNotesWindow>(this), proceed = std::move(proceed),
         dismissed = std::move(dismissed)](int choice) {
            if (!safe) return;
            safe->editDecision = nullptr;
            if (choice == 0 || (choice == 1 && !safe->panel->saveEdits()))
            {
                safe->toFront(true);
                if (dismissed) dismissed();
                return;
            }
            if (choice == 2)
                safe->panel->discardEdits();
            proceed();
        }), true);
}
void ProductionNotesWindow::closeButtonPressed()
{
    confirmPendingEdits([safe = SafePointer<ProductionNotesWindow>(this)] {
        if (!safe) return;
        safe->panel->discardEdits();
        safe->panel->finish(true);
        safe->setVisible(false);
    });
}
} // namespace studio
