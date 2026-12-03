#pragma once
#include "Theme.h"
#include <cstdint>
#include <functional>
#include <vector>

namespace studio
{
struct InstrumentOutputRow
{
    int bus=0, channels=0;
    juce::String name, stripId, stripName;
    bool available=true, canCreate=true;
};
struct InstrumentOutputView
{
    juce::String id, source, instrument, issue;
    juce::Colour colour=ui::mint;
    bool frozen=false;
    std::vector<InstrumentOutputRow> buses;
    // Index is the pad number, value is its assigned physical output bus.
    std::vector<int> padOutputs;
};
struct InstrumentOutputActions
{
    std::function<InstrumentOutputView()> read;
    std::function<std::uint64_t()> revision;
    std::function<juce::Result(int)> create;
    std::function<void(const juce::String&)> showStrip, remove, rename;
    std::function<void()> openInstrument;
    std::function<juce::Result(int pad,int bus)> assignPad;
};
class InstrumentOutputsWindow final:public juce::DocumentWindow
{
  public:
    InstrumentOutputsWindow(juce::Component& owner,InstrumentOutputActions,int initialBus=0);
    ~InstrumentOutputsWindow()override;
    void refresh();
    void closeButtonPressed()override;
  private:
    class Panel;
    Panel* panel=nullptr;
};
}
