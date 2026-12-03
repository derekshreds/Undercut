#pragma once
#include "../Model/ClipGain.h"
#include "../Model/Comp.h"
#include "../Model/Conductor.h"
#include "ClipGainCommands.h"
#include "Theme.h"
#include <juce_audio_utils/juce_audio_utils.h>
#include <map>

namespace studio
{
// A shared controller keeps the timeline handles and the full editor on the same paired-fade rules.
juce::Result changeClipFade(const Track &, const Clip &, bool fadeIn, double firstLocal, double lastLocal,
                            FadeLaw, const ConductorMap &, std::vector<ClipGainEdit> &);
void chooseClipCrossfade(juce::Component &anchor, Session &, const juce::String &trackId,
                         const juce::String &clipId, const ClipGainCrossfadeCallback &);
class ClipGainEditor final : public juce::Component,
                             public juce::TooltipClient,
                             private juce::ChangeListener,
                             private juce::ScrollBar::Listener
{
  public:
    ClipGainEditor(Session &, juce::String trackId, juce::String clipId);
    ~ClipGainEditor() override;
    ClipGainEditCallback onEdit;
    ClipGainCrossfadeCallback onCrossfade;
    ClipGainSourceRender onRenderSource;
    std::function<void()> onMatch;
    std::function<void(bool)> onUndo;
    std::function<void(double)> onPlay, onSeek;
    std::function<bool()> canEdit, isPlaying;
    bool valid() const;
    void refresh();
    void position(double absoluteBeat);
    void cancelPreview();
    void paint(juce::Graphics &) override;
    void resized() override;
    void mouseDown(const juce::MouseEvent &) override;
    void mouseDrag(const juce::MouseEvent &) override;
    void mouseUp(const juce::MouseEvent &) override;
    void mouseDoubleClick(const juce::MouseEvent &) override;
    void mouseMove(const juce::MouseEvent &) override;
    void mouseMagnify(const juce::MouseEvent &, float) override;
    void mouseWheelMove(const juce::MouseEvent &, const juce::MouseWheelDetails &) override;
    bool keyPressed(const juce::KeyPress &) override;
    juce::String getTooltip() override;

  private:
    Session &session;
    const juce::File project;
    const juce::String trackId, clipId;
    ConductorMap map;
    Clip viewClip;
    juce::String status, linkedName;
    Track *track() const;
    Clip *clip() const;
    bool editable() const;
    enum class Drag
    {
        none,
        node,
        fadeIn,
        fadeOut,
        trim
    } drag = Drag::none;
    std::vector<ClipGainEdit> pending;
    bool loading = false, original = false, ride = false, fit = true, prepared = false;
    int selected = -1;
    double view = 0, span = 4, cursor = 0, head = -1, startBeat = 0, startDb = 0;
    float floorDb = -24, ceilDb = 12;
    std::uint64_t stamp = 0;
    struct Print;
    std::shared_ptr<Print> print;
    juce::AudioFormatManager formats;
    juce::AudioThumbnailCache cache{16};
    std::map<juce::String, std::unique_ptr<juce::AudioThumbnail>> sources;
    std::unique_ptr<juce::AudioThumbnail> printed;
    std::vector<comp::VisibleRange> takeRanges;
    struct Column
    {
        std::array<float, 2> low{}, high{};
    };
    std::vector<Column> columns;
    bool dirtyWave = true;
    int channels = 0;
    juce::Rectangle<int> ruler, wave, graph, footer, toolbar;
    juce::Component waveRegion, graphRegion;
    std::array<FadeLaw, 2> preferredLaw{FadeLaw::linear, FadeLaw::linear};
    juce::ComboBox layer, scale, clock, curve, shape, fadeTarget, waveZoom;
    juce::TextEditor pointPosition, pointValue, fadeValue;
    juce::Slider trim;
    ui::Button bypass{"Bypass"}, polarity{"Invert"}, mute{"Mute"}, ab{"Original"},
        play{"Play in mix", ui::Icon::play}, match{"Match levels..."}, cross{"Crossfade..."}, add{"Add point"},
        remove{"Remove"}, snap{"Snap"}, wider{"", ui::Icon::minus}, closer{"", ui::Icon::add}, fitButton{"Fit"},
        pointMenu{"Points", ui::Icon::caret};
    juce::ScrollBar scroll{false};
    void updateControls();
    juce::Result send(const std::vector<ClipGainEdit> &, ClipGainPhase);
    void sendPreview(std::vector<ClipGainEdit>);
    void finish();
    void commit(std::vector<ClipGainEdit>);
    void changeOne(std::function<juce::Result(Clip &)>);
    void setOriginal(bool);
    void selectPoint(int);
    void browsePoints();
    void editTypedPoint();
    void editTypedFade();
    void addPoint(double, float);
    void deletePoint();
    void beginDrag(Drag);
    void setWindow(double begin, double width);
    void zoomAround(double factor, double localBeat);
    float xAt(double) const;
    double beatAt(float, bool snapped, bool free) const;
    float dbAt(float y) const;
    float yAt(float db) const;
    double nodeTime(int) const;
    juce::Point<float> nodeHandle(int) const;
    int hitNode(juce::Point<float>) const;
    juce::Point<float> fadeHandle(bool) const;
    bool elapsed() const;
    juce::String timeText(double) const;
    std::optional<double> readPosition(const juce::String &) const;
    void prepareWave();
    void buildColumns();
    void drawWave(juce::Graphics &);
    void drawCurve(juce::Graphics &);
    void changeListenerCallback(juce::ChangeBroadcaster *) override;
    void scrollBarMoved(juce::ScrollBar *, double) override;
};
} // namespace studio
