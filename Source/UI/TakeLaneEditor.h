#pragma once

#include "../Model/Comp.h"
#include "../Model/Conductor.h"
#include "Theme.h"
#include <juce_audio_utils/juce_audio_utils.h>
#include <map>

namespace studio
{
// Reads the source and attaches its first sample at the visible clip start.
// Existing media in Sources is reused; other audio is published into Sources/Takes.
juce::Result importAlignedTake(Session &, const juce::String &trackId, const juce::String &clipId,
                               const juce::File &localFile, juce::String *addedTakeId = nullptr);

juce::Colour takeLaneColour(size_t index);
enum class AudioCompContext;

class TakeLaneEditor final : public juce::Component,
                             public juce::TooltipClient,
                             public juce::FileDragAndDropTarget,
                             private juce::ScrollBar::Listener,
                             private juce::ChangeListener,
                             private juce::Timer
{
  public:
    TakeLaneEditor(Session &, juce::String trackId, juce::String clipId);
    ~TakeLaneEditor() override;
    std::function<void()> onChange, onDisplayChange;
    std::function<void(bool)> onUndoRedo;
    std::function<void(double)> onPlayComp;
    std::function<void(const juce::String &, juce::Range<double>, AudioCompContext)> onCompare;
    std::function<void(const juce::String&)> onRevealTakeSource;
    std::function<juce::AudioDeviceManager *()> beginAudition;
    std::function<bool()> canEdit, sessionPlaying;
    bool valid() const;
    void refresh();
    void selectTake(const juce::String& id);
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
    bool isInterestedInFileDrag(const juce::StringArray &) override;
    void filesDropped(const juce::StringArray &, int, int) override;

  private:
    Session &session;
    ConductorMap map;
    const juce::File project;
    const juce::String trackId, clipId;
    struct Lane
    {
        juce::String id, name, file;
        double start = 0, offset = 0, length = -1;
        juce::Colour colour;
        juce::String displayName;
    };
    std::vector<Lane> lanes;
    std::vector<comp::VisibleRange> ranges;
    juce::AudioFormatManager formats;
    juce::AudioThumbnailCache cache{24};
    std::map<juce::String, std::unique_ptr<juce::AudioThumbnail>> waves;
    juce::ComboBox take, magnification;
    float waveScale=1.f;
    ui::Button import{"Import takes", ui::Icon::importFile}, use{"Use take", ui::Icon::none},
        audition{"Audition", ui::Icon::headphones}, play{"Play comp", ui::Icon::play};
    ui::Button closer{"", ui::Icon::minus}, farther{"", ui::Icon::add}, fit{"Fit"};
    juce::Slider fade;
    juce::TextEditor rangeStart, rangeEnd;
    ui::Button applyRange{"Use range"}, compareRange{"Compare range"};
    juce::Range<double> shownRange;
    juce::String shownStart, shownEnd;
    juce::ScrollBar horizontal{false}, vertical{true};
    std::unique_ptr<juce::FileChooser> chooser;
    juce::TimeSliceThread readerThread{"Take-lane audition"};
    juce::AudioTransportSource transport;
    juce::AudioSourcePlayer player;
    std::unique_ptr<juce::AudioFormatReaderSource> audio;
    juce::AudioDeviceManager *attached = nullptr;
    juce::Rectangle<int> heading, toolsArea, ruler, compRow, list, footer;
    juce::String selectedId, status;
    int labelWidth = 148, rowHeight = 62, selectedRow = 0;
    double viewStart = 0, span = 4, cursor = 0, head = -1, projectHead = -1, auditionStart = 0;
    bool fitted = true, loading = false;
    enum class Gesture
    {
        none,
        swipe,
        boundary
    } gesture = Gesture::none;
    double anchor = 0, edge = 0, selectedBoundary = -1;
    juce::Range<double> boundaryLimits;
    size_t gestureRow = 0;
    Clip *clip() const;
    bool editable() const;
    juce::Range<double> coverage(const Lane &) const;
    juce::Rectangle<int> row(int index) const;
    juce::Rectangle<int> graph(juce::Rectangle<int>) const;
    double beatAt(float x, bool snap = false, bool free = false) const;
    float xAt(double) const;
    int laneAt(int y) const;
    int segmentAt(double beat) const;
    int boundaryAt(float x) const;
    void showCutMenu(size_t);
    void matchCut(double);
    void playCut(double);
    void selectRow(int);
    void updateTakeSelection();
    void setView(double width, double centre, double proportion);
    void setMessage(const juce::String &);
    void changed();
    void commit(const juce::Result &);
    void chooseWhole();
    void setRangeFields(double, double);
    double enteredRangeEnd() const;
    std::optional<juce::Range<double>> readRangeFields();
    void applyTypedRange();
    void compareMenu();
    void importFiles(juce::Array<juce::File>);
    void startAudition();
    void moveHead(double);
    void drawWave(juce::Graphics &, const Lane &, juce::Range<double>, juce::Rectangle<int>, juce::Colour);
    void changeListenerCallback(juce::ChangeBroadcaster *) override
    {
        repaint();
    }
    void scrollBarMoved(juce::ScrollBar *, double) override;
    void timerCallback() override;
};
} // namespace studio
