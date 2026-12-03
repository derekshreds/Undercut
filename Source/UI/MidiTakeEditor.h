#pragma once
#include "../Model/Conductor.h"
#include "../Model/MidiComp.h"
#include "Theme.h"
#include <map>
#include <set>

namespace studio
{
enum class AudioCompContext;
juce::Colour midiTakeColour(size_t index);
// Returns an existing, collected SMF for this source, including the complete shared cycle recording.
juce::File originalMidiTakeFile(const juce::File &project, const Clip &, const juce::String &takeId);
class MidiTakeEditor final : public juce::Component, public juce::TooltipClient, private juce::ScrollBar::Listener
{
  public:
    MidiTakeEditor(Session &, juce::String trackId, juce::String clipId);
    ~MidiTakeEditor() override;
    std::function<void()> onChange, onImport, onOpenPiano, onStopAudition;
    std::function<juce::Result(const juce::String &takeId, double absoluteBeat)> onAudition;
    std::function<void(const juce::String &first, const juce::String &second)> onCompare;
    std::function<void(const juce::String&, juce::Range<double>, AudioCompContext)> onCompareRange;
    std::function<void(const juce::String &)> onGuide, onExport;
    std::function<bool()> canEdit, isAuditioning, isPlaying;
    std::function<void(bool)> onUndoRedo;
    std::function<void(double)> onPlayComp;
    bool valid() const;
    void refresh();
    void selectTake(const juce::String &);
    void position(double absoluteBeat);
    void stopAudition();
    void paint(juce::Graphics &) override;
    void resized() override;
    void mouseDown(const juce::MouseEvent &) override;
    void mouseDrag(const juce::MouseEvent &) override;
    void mouseUp(const juce::MouseEvent &) override;
    void mouseDoubleClick(const juce::MouseEvent &) override;
    void mouseMove(const juce::MouseEvent &) override;
    void mouseWheelMove(const juce::MouseEvent &, const juce::MouseWheelDetails &) override;
    bool keyPressed(const juce::KeyPress &) override;
    juce::String getTooltip() override;

  private:
    struct Trace
    {
        MidiControlType type;
        int number;
        std::vector<std::pair<double, int>> points;
    };
    struct Row
    {
        juce::String id, name, detail;
        juce::Range<double> coverage;
        juce::Colour colour;
        int noteCount = 0;
        double origin = 0, maxNoteLength = 0;
        std::vector<Note> notes;
        std::vector<Trace> traces;
    };
    struct Signal
    {
        MidiControlType type;
        int number;
        juce::String name;
    };
    Session &session;
    const juce::File project;
    const juce::String trackId, clipId;
    ConductorMap map;
    std::vector<Row> rows;
    std::map<juce::String, int> rowNumbers;
    std::set<int> cachedRows;
    uint64_t revision = 0;
    bool displayedEditable = false;
    std::vector<MidiCompRange> sections;
    Row comp;
    std::vector<Signal> signals;
    juce::String selected, renameId, notice;
    double clipBeat = 0, length = 1, view = 0, span = 1, cursor = 0, head = -1, anchor = 0, edge = 0,
           oldBoundary = 0;
    double rangeA = 0, rangeB = 1;
    int low = 48, high = 72, labels = 150, rowHeight = 78, gestureRow = -1, signalIndex = -1;
    bool fit = true, previewStarted = false, loading = false, renaming = false;
    enum class Drag
    {
        none,
        swipe,
        boundary
    } drag = Drag::none;
    juce::Rectangle<int> heading, ruler, compArea, laneArea, footer;
    juce::ScrollBar hbar{false}, vbar{true};
    juce::ComboBox picker, signal, sectionPicker;
    juce::TextEditor start, end, nameField;
    ui::Button import{"Import MIDI", ui::Icon::importFile}, piano{"Piano roll"}, rename{"Actions"},
        preview{"Audition", ui::Icon::headphones}, compare{"Compare", ui::Icon::caret},
        play{"Play comp", ui::Icon::play}, whole{"Use whole take"}, use{"Use range"}, snapping{"Snap"},
        out{"", ui::Icon::minus}, in{"", ui::Icon::add}, fitButton{"Fit"};
    Clip *clip() const;
    int rowIndex(const juce::String &) const;
    bool editable() const;
    void picked(int, bool switchAudition = true);
    void updateButtons();
    void setRange(double, double);
    bool readEnteredRange(juce::Range<double> coverage);
    void useRange(bool full);
    void restoreFields();
    void renameStart();
    void takeMenu(juce::Rectangle<int>);
    void changed();
    void cachePerformance(Row &, const std::vector<Note> &, const std::vector<MidiControl> &);
    void cacheVisible(const Clip &, juce::Range<int>);
    void renameFinish(bool save);
    void compareMenu();
    void toggleAudition();
    void updateView(double startBeat, double width);
    void seekView(double factor, double centre);
    juce::Rectangle<int> plot(juce::Rectangle<int>) const;
    juce::Rectangle<int> boundsOfRow(int) const;
    double beatAt(float x, bool quantize = false, bool free = false) const;
    float xAt(double localBeat) const;
    int boundaryAt(float) const;
    int rowAt(int y) const;
    void renderPerformance(juce::Graphics &, const Row &, juce::Rectangle<int>, juce::Range<double>, juce::Colour,
                           bool expression) const;
    void scrollBarMoved(juce::ScrollBar *, double) override;
};
} // namespace studio
