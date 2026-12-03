#pragma once
#include "../Model/NoteQuantize.h"
#include "Theme.h"
#include <map>
#include <set>

namespace studio
{
class MidiPerformanceLane final : public juce::Component, public juce::TooltipClient
{
  public:
    MidiPerformanceLane(Session &, std::function<Clip *()>, std::set<int> &selectedNotes,
                        bool secondLane = false);
    ~MidiPerformanceLane() override;
    std::function<void()> onChange, onSelection, onTransport, onLaneToggle, onBeginEdit;
    std::function<void(bool)> onUndo;
    std::function<void(const juce::MouseEvent &, const juce::MouseWheelDetails &)> onWheel;
    void refresh(int editChannel, bool allNotes);
    void followPitch(int pitch);
    void timeline(double pixelsPerBeat, double scroll, double localHead);
    void resized() override;
    void paint(juce::Graphics &) override;
    void mouseDown(const juce::MouseEvent &) override;
    void mouseDrag(const juce::MouseEvent &) override;
    void mouseUp(const juce::MouseEvent &) override;
    void mouseWheelMove(const juce::MouseEvent &, const juce::MouseWheelDetails &) override;
    bool keyPressed(const juce::KeyPress &) override;
    juce::String getTooltip() override;

  private:
    Session &session;
    ConductorMap map;
    std::function<Clip *()> clip;
    std::set<int> &selectedNotes;
    juce::ComboBox kind, tool, polyKey;
    juce::TextEditor number;
    ui::Button laneToggle{"", ui::Icon::add};
    ui::Button velocityRange{"Range..."};
    juce::Component::SafePointer<juce::AlertWindow> velocityDialog;
    juce::String gestureClip;
    int channel = 1, selectedPitch = 60, readValue = 96;
    bool showAll = true;
    double scale = 68., origin = 0., head = -1.;
    enum class Gesture
    {
        none,
        draw,
        move,
        ramp,
        marquee
    } gesture = Gesture::none;
    std::map<double, int> points, originalPoints;
    std::map<int, int> changedVelocity;
    std::vector<float> velocityOffsets;
    std::set<double> selected, originalSelected;
    std::set<int> originalNotes;
    juce::Point<float> anchor, last;
    double anchorBeat = 0.;
    int anchorValue = 0;
    juce::Rectangle<float> box;
    bool velocity() const;
    int maximum() const;
    int minimum() const;
    MidiControlType controlType() const;
    int controlNumber() const;
    bool matches(const MidiControl &) const;
    bool visible(const Note &) const;
    bool canRemap(const Clip&, const Note&) const;
    int velocityOf(const Note &) const;
    juce::Colour colour() const;
    juce::Rectangle<int> chart() const;
    double beatAt(float x, bool snapped, bool bypass) const;
    float xAt(double beat) const;
    int valueAt(float y) const;
    float yAt(int value) const;
    std::map<double, int>::const_iterator hitControl(juce::Point<float>) const;
    int hitNote(juce::Point<float>) const;
    void setValue(int);
    void updateReadout();
    float velocityX(size_t index, const Note &) const;
    juce::String display(int) const;
    void applyValue();
    void remapVelocity();
    void resetGesture(bool restore);
    void finish();
    void erase();
    void ramp(double a, int av, double b, int bv, bool replace);
    void selectionChanged();
    void reload();
};
} // namespace studio
