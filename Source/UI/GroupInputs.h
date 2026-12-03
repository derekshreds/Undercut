#pragma once

#include "ChannelOutput.h"
#include "Theme.h"

namespace studio
{
class GroupInputs final : public juce::Component, private juce::ListBoxModel
{
  public:
    GroupInputs(Session &model, juce::String id) : session(model), groupId(std::move(id)), project(model.folder)
    {
        setTitle("Group inputs");
        setOpaque(true);
        list.setTitle("Channels feeding this group");
        list.setModel(this);
        list.setRowHeight(32);
        list.setColour(juce::ListBox::backgroundColourId, ui::bg);
        addAndMakeVisible(list);
        refresh();
        setSize(350, juce::jlimit(112, 356, 55 + getNumRows() * list.getRowHeight()));
    }
    ~GroupInputs() override
    {
        list.setModel(nullptr);
    }
    std::function<void()> onRouted;
    std::function<bool()> editingLocked;
    void paint(juce::Graphics &g) override
    {
        g.fillAll(ui::bg);
        const auto *group = sendsUI::channel(session, groupId);
        ui::label(g, group ? group->name : juce::String("Group inputs"), {12, 3, getWidth() - 24, 25}, 17,
                  ui::text, true);
        ui::label(g, "Channel inputs", {12, 26, getWidth() - 24, 19}, 12.2f, ui::dim);
        g.setColour(ui::line);
        g.drawHorizontalLine(46, 8.f, float(getWidth() - 8));
    }
    void resized() override
    {
        list.setBounds(getLocalBounds().withTrimmedTop(49).reduced(5, 2));
    }
    void refresh()
    {
        ids.clear();
        for (const auto &track : session.tracks)
            if (track.id != groupId)
                ids.add(track.id);
        list.updateContent();
        list.repaint();
        repaint();
    }

  private:
    Session &session;
    const juce::String groupId;
    const juce::File project;
    juce::StringArray ids;
    juce::ListBox list;
    int getNumRows() override
    {
        return ids.size();
    }
    void paintListBoxItem(int, juce::Graphics &, int, int, bool) override
    {
    }
    juce::Component *refreshComponentForRow(int row, bool, juce::Component *existing) override
    {
        std::unique_ptr<juce::ToggleButton> button(static_cast<juce::ToggleButton *>(existing));
        if (!juce::isPositiveAndBelow(row, ids.size()))
            return nullptr;
        if (!button)
            button = std::make_unique<juce::ToggleButton>();
        const auto id = ids[row];
        const auto *track = sendsUI::channel(session, id);
        const auto *group = sendsUI::channel(session, groupId);
        if (!track || !group)
            return nullptr;
        const bool member = track->outputId == groupId;
        const bool eligible = !(editingLocked && editingLocked()) &&
                              canRouteOutputTo(session, id, member ? group->outputId : groupId);
        button->setButtonText(track->name + juce::String::fromUTF8(u8"    →    ") + channelOutputName(session, *track));
        button->setTitle("Route " + track->name + " to " + group->name);
        button->setToggleState(member, juce::dontSendNotification);
        button->setEnabled(eligible);
        button->setTooltip(
            eligible ? (member ? "Remove from this group and route to " + channelOutputName(session, *group)
                               : "Route the channel's main output to " + group->name)
                     : "This path would create feedback or is unavailable.");
        button->onClick = [this, id] {
            auto *source = sendsUI::channel(session, id);
            auto *destination = sendsUI::channel(session, groupId);
            if (!source || !destination || session.folder != project || (editingLocked && editingLocked()))
            {
                refresh();
                return;
            }
            const auto newOutput = source->outputId == groupId ? destination->outputId : groupId;
            if (canRouteOutputTo(session, id, newOutput))
            {
                source->outputId = newOutput;
                if (onRouted)
                    onRouted();
            }
            refresh();
        };
        return button.release();
    }
};
} // namespace studio
