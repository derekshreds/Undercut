#pragma once
#include "Theme.h"
#include "../Engine/Engine.h"

namespace studio
{
class LatencyDesk final : public juce::Component, private juce::Timer
{
  public:
    using OpenDevice = std::function<void(const juce::String &, const juce::String &)>;
    LatencyDesk(Engine &, const Session &, OpenDevice);
    ~LatencyDesk() override;
    void paint(juce::Graphics &) override;
    void resized() override;

  private:
    class Rows final : public juce::ListBoxModel
    {
      public:
        Rows(LatencyDesk &owner, bool processors) : desk(owner), devices(processors)
        {
        }
        int getNumRows() override;
        juce::String getNameForRow(int) override;
        void paintListBoxItem(int, juce::Graphics &, int, int, bool) override;
        void selectedRowsChanged(int) override;
        void listBoxItemDoubleClicked(int, const juce::MouseEvent &) override;
        void returnKeyPressed(int) override;
        LatencyDesk &desk;
        bool devices;
    };
    void timerCallback() override;
    juce::String trackName(const juce::String &) const;
    juce::String time(int) const;
    const ChannelDelay *channel() const;
    void open();
    void channelChanged();
    Engine &engine;
    const Session &session;
    OpenDevice openDevice;
    LatencySnapshot snapshot;
    juce::String selectedId, deviceStatus, notice;
    Rows tracks, stages;
    juce::ListBox channels, devices;
    ui::Button edit{"Open device", ui::Icon::plug}, save{"Save report", ui::Icon::exportFile};
    juce::Rectangle<int> header, leftHead, rightHead, footer;
    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(LatencyDesk)
};
} // namespace studio
