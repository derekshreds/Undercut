#include "LatencyDesk.h"
#include <cmath>

namespace studio
{
using namespace juce;
namespace
{
const Colour background(0xff14171d), tile(0xff1c2029), rule(0xff353c48), soft(0xffaab4c3), aqua(0xff73e4c8),
    violet(0xffbaa6fa);
String stageName(int slot)
{
    return slot == -1         ? String("Instrument")
           : isPostSlot(slot) ? "Post FX " + String(postSlotIndex(slot) + 1)
                              : "Insert " + String(slot + 1);
}
} // namespace
LatencyDesk::LatencyDesk(Engine &e, const Session &s, OpenDevice openCallback)
    : engine(e), session(s), openDevice(std::move(openCallback)), tracks(*this, false), stages(*this, true),
      channels("Channel alignment", &tracks), devices("Processing stages", &stages)
{
    setName("Delay compensation");
    setOpaque(true);
    for (auto *list : {&channels, &devices})
    {
        addAndMakeVisible(list);
        list->setRowHeight(50);
        list->setOutlineThickness(0);
        list->setColour(ListBox::backgroundColourId, tile);
    }
    addAndMakeVisible(edit);
    edit.setTitle("Open device");
    edit.onClick = [this] { open(); };
    addAndMakeVisible(save);
    save.setTitle("Save delay report");
    save.setTooltip(juce::String::fromUTF8(u8"Save a new JSON snapshot in this project’s Reports folder"));
    save.onClick = [this] {
        if (!snapshot || !session.folder.isDirectory())
            return;
        const auto file =
            session.folder.getChildFile("Reports").getNonexistentChildFile("Delay compensation", ".json");
        const auto result = snapshot->write(session, file);
        notice = result.wasOk() ? "Saved Reports/" + file.getFileName() : result.getErrorMessage();
        repaint();
    };
    setSize(780, 456);
    timerCallback();
    startTimerHz(4);
}
LatencyDesk::~LatencyDesk()
{
    stopTimer();
    channels.setModel(nullptr);
    devices.setModel(nullptr);
}
String LatencyDesk::trackName(const String &id) const
{
    if (id.isEmpty())
        return "Master";
    for (const auto &t : session.tracks)
        if (t.id == id)
            return t.name;
    return "Channel";
}
String LatencyDesk::time(int samples) const
{
    return String(samples * 1000. / (snapshot ? snapshot->rate : 48000.), 2) + " ms";
}
const ChannelDelay *LatencyDesk::channel() const
{
    if (snapshot)
        for (const auto &ch : snapshot->channels)
            if (ch.id == selectedId)
                return &ch;
    return nullptr;
}
void LatencyDesk::timerCallback()
{
    if (getParentComponent() && !isShowing())
        return;
    auto next = engine.latencyReport();
    if (next != snapshot)
    {
        const auto *old = channel();
        const int selectedDevice = devices.getSelectedRow();
        const auto instance = old && isPositiveAndBelow(selectedDevice, int(old->devices.size()))
                                  ? old->devices[size_t(selectedDevice)].instanceId
                                  : String{};
        snapshot = std::move(next);
        channels.updateContent();
        if (snapshot && !snapshot->channels.empty())
        {
            int index = int(snapshot->channels.size()) - 1;
            for (int i = 0; i < index; ++i)
                if (snapshot->channels[size_t(i)].id == selectedId)
                {
                    index = i;
                    break;
                }
            channels.selectRow(index);
            selectedId = snapshot->channels[size_t(index)].id;
        }
        channelChanged();
        if (const auto *c = channel(); c && instance.isNotEmpty())
            for (int i = 0; i < int(c->devices.size()); ++i)
                if (c->devices[size_t(i)].instanceId == instance)
                {
                    devices.selectRow(i);
                    break;
                }
        save.setEnabled(snapshot && session.folder.isDirectory());
    }
    if (auto *dev = engine.devices().getCurrentAudioDevice())
        deviceStatus = String(dev->getCurrentSampleRate() / 1000., 1) + " kHz   /   " +
                       String(dev->getCurrentBufferSizeSamples()) + " frame buffer   /   I/O reports " +
                       String(dev->getInputLatencyInSamples()) + " in + " +
                       String(dev->getOutputLatencyInSamples()) + " out samples";
    else
        deviceStatus = "Offline device";
    repaint();
}
void LatencyDesk::channelChanged()
{
    notice.clear();
    devices.updateContent();
    devices.setVisible(channel() && !channel()->devices.empty());
    if (const auto *c = channel(); c && !c->devices.empty())
        devices.selectRow(0);
    else
        devices.deselectAllRows();
    edit.setEnabled(devices.getSelectedRow() >= 0);
    repaint();
}
void LatencyDesk::open()
{
    const auto *c = channel();
    const int n = devices.getSelectedRow();
    if (c && isPositiveAndBelow(n, int(c->devices.size())) && openDevice)
        openDevice(c->id, c->devices[size_t(n)].instanceId);
}
void LatencyDesk::resized()
{
    auto area = getLocalBounds().reduced(18, 12);
    header = area.removeFromTop(82);
    footer = area.removeFromBottom(46);
    auto left = area.removeFromLeft(jlimit(206, 340, roundToInt(area.getWidth() * .41f)));
    area.removeFromLeft(12);
    leftHead = left.removeFromTop(30);
    rightHead = area.removeFromTop(30);
    channels.setBounds(left);
    devices.setBounds(area);
    edit.setBounds(footer.removeFromRight(119).reduced(0, 7));
    footer.removeFromRight(6);
    save.setBounds(footer.removeFromRight(115).reduced(0, 7));
}
void LatencyDesk::paint(Graphics &g)
{
    g.fillAll(background);
    auto top = header;
    ui::label(g, "Delay compensation", top.removeFromTop(34), 25, ui::text, true);
    auto line = top.removeFromTop(26);
    ui::label(g,
              snapshot ? time(snapshot->total) + "   /   " + String(snapshot->total) + " samples to master"
                       : "Waiting for a mix graph",
              line, 17, aqua, true);
    ui::label(g, deviceStatus, top, 12, soft);
    auto channelHeading = leftHead;
    ui::label(g, "Align", channelHeading.removeFromRight(36), 11, violet, true, Justification::centredRight);
    ui::label(g, "Path", channelHeading.removeFromRight(39), 11, aqua, true, Justification::centredRight);
    ui::label(g, "Channels", channelHeading, 14, ui::text, true);
    ui::label(g, trackName(selectedId) + "  /  Signal path", rightHead, 14, ui::text, true);
    const auto *c = channel();
    String note;
    if (c)
    {
        note = c->id.isEmpty() ? "Master input aligned at " + time(c->input)
                               : "To " + trackName(c->outputId) + "   /   " + String(c->outputWait) +
                                     " samples of alignment";
        if (c->devices.empty())
            ui::label(g, "No plug-ins on this channel", devices.getBounds().reduced(10).withHeight(28), 14,
                      soft);
    }
    ui::label(g, notice.isEmpty() ? note : notice, footer.reduced(2, 0), 13, soft);
}
int LatencyDesk::Rows::getNumRows()
{
    if (!desk.snapshot)
        return 0;
    if (!devices)
        return int(desk.snapshot->channels.size());
    auto *c = desk.channel();
    return c ? int(c->devices.size()) : 0;
}
String LatencyDesk::Rows::getNameForRow(int i)
{
    if (!isPositiveAndBelow(i, getNumRows()))
        return {};
    if (!devices)
    {
        auto &c = desk.snapshot->channels[size_t(i)];
        return desk.trackName(c.id) + ", output " + desk.time(c.output) + ", route wait " +
               desk.time(c.outputWait);
    }
    auto &fx = desk.channel()->devices[size_t(i)];
    return stageName(fx.slot) + " " + fx.name + ", " + String(fx.processing) + " samples, " +
           desk.time(fx.processing);
}
void LatencyDesk::Rows::paintListBoxItem(int i, Graphics &g, int w, int h, bool selected)
{
    if (!isPositiveAndBelow(i, getNumRows()))
        return;
    g.fillAll(selected ? Colour(0xff303744) : tile);
    Rectangle<int> r(10, 0, w - 20, h);
    auto lower = r.removeFromBottom(21);
    if (!devices)
    {
        const auto &c = desk.snapshot->channels[size_t(i)];
        ui::label(g, desk.time(c.output), r.removeFromRight(78), 13, aqua, true, Justification::centredRight);
        ui::label(g, desk.trackName(c.id), r, 14, ui::text, true);
        auto bar = lower.reduced(0, 8).toFloat();
        g.setColour(rule);
        g.fillRoundedRectangle(bar, 2.f);
        const int scale = desk.snapshot->total;
        if (scale > 0)
        {
            g.setColour(aqua);
            g.fillRoundedRectangle(bar.removeFromLeft(float(c.output) / scale * bar.getWidth()), 2.f);
            g.setColour(violet);
            g.fillRoundedRectangle(bar.withWidth(float(c.outputWait) / scale * (w - 20)), 2.f);
        }
    }
    else
    {
        const auto &f = desk.channel()->devices[size_t(i)];
        ui::label(g, desk.time(f.processing), r.removeFromRight(80), 14, f.bypass ? soft : aqua, true,
                  Justification::centredRight);
        ui::label(g, f.name, r, 14, ui::text, true);
        String detail = stageName(f.slot) + "   /   " +
                        (f.bypass ? String("Bypassed") : String(f.processing) + " samples");
        if (f.keyId.isNotEmpty())
            detail += "   /   Key " + desk.trackName(f.keyId) + " +" + String(f.keyWait);
        if (f.inputWait)
            detail += "   /   Main +" + String(f.inputWait);
        ui::label(g, detail, lower, 12, soft);
    }
    g.setColour(rule);
    g.drawHorizontalLine(h - 1, 8.f, float(w - 8));
}
void LatencyDesk::Rows::selectedRowsChanged(int i)
{
    if (devices)
    {
        desk.edit.setEnabled(isPositiveAndBelow(i, getNumRows()));
        return;
    }
    if (!isPositiveAndBelow(i, getNumRows()))
        return;
    desk.selectedId = desk.snapshot->channels[size_t(i)].id;
    desk.channelChanged();
}
void LatencyDesk::Rows::listBoxItemDoubleClicked(int, const MouseEvent &)
{
    if (devices)
        desk.open();
}
void LatencyDesk::Rows::returnKeyPressed(int)
{
    if (devices)
        desk.open();
}
} // namespace studio
