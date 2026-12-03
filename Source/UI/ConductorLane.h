#pragma once
#include "../Model/Conductor.h"
#include "../Model/Timeline.h"
#include "Theme.h"

namespace studio
{
class ConductorLane final : public juce::Component, public juce::TooltipClient
{
  public:
    explicit ConductorLane(Session &);
    ~ConductorLane() override;
    std::function<void()> onChange;
    std::function<void(bool)> onUndo;
    std::function<bool()> canEdit;
    void refresh();
    void setView(int header, int edge, double pixels, double left);
    void setPlayhead(double beat);
    void editMeterAt(double beat);
    void resized() override;
    void paint(juce::Graphics &) override;
    void mouseDown(const juce::MouseEvent &) override;
    void mouseDrag(const juce::MouseEvent &) override;
    void mouseUp(const juce::MouseEvent &) override;
    void mouseDoubleClick(const juce::MouseEvent &) override;
    bool keyPressed(const juce::KeyPress &) override;
    juce::String getTooltip() override;

  private:
    Session &session;
    ConductorMap map;
    std::vector<TempoEvent> nodes;
    std::vector<MeterEvent> signatures;
    ui::Button addTempo{"Tempo", ui::Icon::add}, addMeter{"Meter", ui::Icon::add}, edit{"Edit"},
        remove{"", ui::Icon::trash};
    juce::ComboBox eventList;
    juce::Component::SafePointer<juce::CallOutBox> form;
    bool meterSelected = false, dragging = false, movingMeter = false;
    int selectedBar = 0, dragBar = 0, header = 164, right = 800;
    double selectedBeat = 0, scale = 32, scroll = 0, head = 0, minBpm = 72, maxBpm = 168;
    double dragAt = 0, dragValue = 120;
    bool editable() const;
    float x(double) const;
    float y(double) const;
    double at(float) const;
    juce::Rectangle<int> graph() const;
    juce::Rectangle<int> meters() const;
    void selectTempo(double);
    void selectMeter(int);
    void controls();
    void openForm(bool meter, bool creating, double atBeat = -1.);
    void erase();
    void committed();
    juce::Result storeTempo(double oldBeat, double beat, double bpm, bool ramp);
    juce::Result storeMeter(int oldBar, int bar, int n, int d, double preceding);
    TempoEvent tempoNode(double) const;
};
} // namespace studio
