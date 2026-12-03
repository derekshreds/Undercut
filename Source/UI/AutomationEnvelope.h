#pragma once

#include "Arrangement.h"
#include "../Model/Conductor.h"
#include "../Model/SectionAutomation.h"
#include <juce_gui_basics/juce_gui_basics.h>
#include <memory>
#include <optional>

namespace studio
{
class AutomationEnvelope final : public juce::Component, public juce::TooltipClient
{
public:
    AutomationEnvelope(Session&, Arrangement&);
    ~AutomationEnvelope() override;
    void setTarget(int trackIndex, const juce::String& laneId);
    void setTimeline(int trackHeader, int rightEdge, double pixelsPerBeat, double scrollPixels, double endBeat);
    void setPlayhead(double);
    void refresh();
    void finishGesture();
    void resized() override;
    void paint(juce::Graphics&) override;
    void mouseDown(const juce::MouseEvent&) override;
    void mouseDrag(const juce::MouseEvent&) override;
    void mouseDoubleClick(const juce::MouseEvent&) override;
    void mouseUp(const juce::MouseEvent&) override;
    void mouseMove(const juce::MouseEvent&) override;
    void mouseExit(const juce::MouseEvent&) override;
    bool keyPressed(const juce::KeyPress&) override;
    juce::String getTooltip() override;

private:
    class Control;
    Session& session;
    ConductorMap map;
    Arrangement& owner;
    std::unique_ptr<Control> picker, read, remove, edit, trim, ramp;
    juce::Component::SafePointer<juce::CallOutBox> exactBox;
    std::uint64_t targetRevision=0;
    void editPoint();
    void trimRange();
    bool canEditRange() const;
    bool canTrimRange() const;
    struct RampDrag
    {
        juce::File project;
        Point anchor, edge;
        float initial;
        std::vector<Point> before;
    };
    struct PointDrag
    {
        juce::File project;
        std::vector<Point> before, proposed;
        int selection = -1;
    };
    bool rampMode = false;
    sectionAutomation::RampShape rampShape = sectionAutomation::RampShape::linear;
    std::optional<RampDrag> rampDrag;
    std::optional<PointDrag> pointDrag;
    void setRampMode(bool);
    void setShapeChoices();
    Point rampPoint(const juce::MouseEvent&) const;
    void commitRamp(const juce::MouseEvent&);
    void paintRamp(juce::Graphics&);
    struct RangeStyle
    {
        float initial, limit;
        Interpolation firstShape;
    };
    struct RangeCopy
    {
        juce::File project;
        juce::String track, lane, instance, parameter;
        bool master = false, discrete = false;
        double length = 0.;
        std::vector<sectionAutomation::Fragment> fragments;
    };
    std::optional<RangeCopy> copiedRange;
    std::optional<double> rangeAnchor;
    juce::Range<double> selectedRange;
    RangeStyle rangeStyle(const std::vector<Point>&) const;
    juce::Range<double> rangeToEdit() const;
    bool hasMatchingRangeCopy() const;
    bool canPasteRange(double) const;
    bool canFitCopiedRange(juce::Range<double>) const;
    void copyRange();
    void pasteRange(double);
    void fitCopiedRange();
    void pasteFragments(juce::Range<double>, const std::vector<sectionAutomation::Fragment>&, double anchor,
                        const juce::String& status);
    void showRangeMenu();
    void rangeStatus(const juce::String&);
    juce::ComboBox shape;
    int dragSegment=-1, dragHandle=0;
    float pressValue=0.f;
    double bendWeight=1.;
    int segmentIndex() const;
    juce::Point<float> controlPosition(int index,int handle) const;
    int hitHandle(juce::Point<float>) const;
    void changeShape();
    juce::String trackId, laneId;
    bool master = false;
    int header = 166, right = 800, selected = -1, hovered = -1;
    double scale = 26, scroll = 0, beats = 32, head = 0;
    Point original;
    juce::Colour pigment() const;
    Track* track() const;
    ParameterLane* lane() const;
    Send* sendRoute() const;
    std::vector<Point>* points() const;
    const std::vector<Point>* visiblePoints() const;
    void beginPointDrag(const std::vector<Point>&);
    bool pointDragIsCurrent() const;
    bool isGain() const;
    bool isPan() const;
    bool frozenLane() const;
    float maximum() const;
    float initial() const;
    float valueAt(double) const;
    juce::String formatted(float) const;
    juce::String targetName() const;
    juce::Rectangle<int> chart() const;
    juce::Rectangle<int> valueBox() const;
    float xFor(double) const;
    float yFor(float) const;
    double beatAt(float) const;
    float valueFor(float) const;
    double limitBeat(double value, bool free, int index) const;
    int nearest(juce::Point<float>) const;
    void erasePoint();
    void cancelGesture();
    void commitPointGesture();
    void notifyPreview();
    void commit();
    void refreshControls();
    void paintCurve(juce::Graphics&);
};
}
