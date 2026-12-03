#pragma once
#include "FreezeControls.h"

#include "../Engine/Engine.h"
#include "Theme.h"

namespace studio
{
class Mixer final : public juce::Component, public juce::SettableTooltipClient, private juce::ScrollBar::Listener
{
  public:
    Mixer(Session &, Engine &);
    ~Mixer() override;
    FreezeCommand onFreeze;
    void setFreezeProgress(int track, double proportion);
    juce::String getTooltip() override;
    std::function<void(int)> onSelect, onOpenDevice, onDeviceMenu, onOpenSends, onInstrumentOutputs, onShowInstrumentSource,
        onAutomatePan;
    std::function<void(const juce::String& trackId, bool includePerformance)> onDuplicateTrack;
    std::function<void(juce::PopupMenu&, int track)> onAddChannelEffectsMenu;
    std::function<void(const juce::String& trackId, const juce::String& beforeId)> onMoveTrack;
    std::function<void(const juce::StringArray&, const juce::String& destination, bool createGroup)> onRouteOutputs;
    std::function<void(const juce::StringArray&)> onAddSharedSend;
    std::function<bool()> canMoveTracks;
    std::function<void(bool post)> onAddEffect;
    std::function<void(int, juce::Rectangle<int>)> onChooseOutput, onGroupInputs;
    std::function<void()> onMix, onCommit, onCreateReturn;
    void setSelection(int index);
    const juce::StringArray& selectedChannelIds() const { return selectedChannels; }
    void tick();
    void paint(juce::Graphics &) override;
    void resized() override;
    void mouseDown(const juce::MouseEvent &) override;
    void mouseDrag(const juce::MouseEvent &) override;
    void mouseUp(const juce::MouseEvent &) override;
    void mouseDoubleClick(const juce::MouseEvent &) override;
    void mouseWheelMove(const juce::MouseEvent &, const juce::MouseWheelDetails &) override;
    bool keyPressed(const juce::KeyPress &) override;
    bool cancelControlDrag();

  private:
    struct Layout
    {
        juce::Rectangle<int> strip, nameplate, controls, pan, mute, solo, fader, meter, scale, footer, readout;
        juce::Rectangle<int> routing, source, sends, output;
        std::array<juce::Rectangle<int>, 2> stages;
        int visibleSlots = 0, travelTop = 0, travelBottom = 0;
    };
    struct Meter
    {
        float peak = 0, held = 0;
        double holdUntil = 0;
    };
    struct LevelTrim
    {
        struct Channel
        {
            int index;
            juce::String id;
            float gain;
        };
        juce::File project;
        std::vector<Channel> channels;
        double minimumDb = -66., maximumDb = 66.;
    };
    struct ControlDrag
    {
        juce::File project;
        int channel = -1;
        bool pan = false;
        float startDb = 0.f, gripOffset = 0.f;
        std::optional<juce::Range<double>> trim;
        std::vector<MixerControlPreview> initial, proposed;
    };
    Layout layout(int index) const;
    int channelAt(juce::Point<int>) const;
    int channelIndex(const juce::String&) const;
    int stripWidth() const;
    int masterWidth() const;
    int count() const { return (int)session.tracks.size(); }
    void focusChannel(int, bool keepSelection);
    void selectOnly(int);
    void selectNames(int, const juce::ModifierKeys&);
    bool linked(int) const;
    LevelTrim captureLevelTrim() const;
    bool trimChannelsMatch(const LevelTrim&) const;
    bool levelTrimChanged(const LevelTrim&) const;
    bool applyLevelTrim(const LevelTrim&, double decibels);
    void showLevelTrim(const LevelTrim&);
    using AuditionFlag = bool Track::*;
    bool auditionWouldChange(const juce::StringArray&, AuditionFlag, bool enabled, bool replace) const;
    void setAudition(const juce::StringArray&, AuditionFlag, bool enabled, bool replace = false);
    void addAuditionMenu(juce::PopupMenu&);
    void showChannelMenu(int, juce::Rectangle<int>, bool includeFreeze);
    void scrollBarMoved(juce::ScrollBar *, double) override;
    void focusLost(juce::Component::FocusChangeType) override;
    void visibilityChanged() override;
    void startControlDrag(int, bool pan);
    bool dragControlsMatch() const;
    float controlValue(int, bool pan) const;
    float displayedControl(int, bool pan) const;
    void changeGain(int, float);
    void editGain(int);
    void finishEntry(bool apply);
    void commit();
    const std::vector<PluginSlot>& chain(int channel, bool post) const;
    juce::String deviceName(const juce::String&) const;
    void paintRouting(juce::Graphics&, const Layout&, int channel, juce::Colour accent);
    bool clickRouting(const juce::MouseEvent&, const Layout&, int channel);
    void showChainMenu(int channel, bool post, juce::Rectangle<int> anchor, int picked = -2);
    freezeui::Progress freezeProgress;
    Session &session;
    Engine &engine;
    juce::ScrollBar scroll{false};
    juce::TextEditor entry;
    juce::File selectionProject;
    juce::String selectedId, rangeAnchor;
    juce::StringArray selectedChannels;
    std::optional<ControlDrag> drag;
    int selected = 0, editing = -2;
    bool changingSelection = false;
    std::vector<std::array<Meter, 2>> meters;
};
} // namespace studio
