#pragma once

#include "SendTargets.h"
#include <juce_gui_basics/juce_gui_basics.h>

namespace studio
{
inline const Track *channelOutputGroup(const Session &session, const Track &source)
{
    if (source.outputId.isEmpty())
        return nullptr;
    for (const auto &destination : session.tracks)
        if (destination.id == source.outputId && destination.type == "group")
            return &destination;
    return nullptr;
}
inline juce::String channelOutputName(const Session &session, const Track &source)
{
    if (const auto *destination = channelOutputGroup(session, source))
        return destination->name;
    return "Master";
}

// Inserting a group in an existing path preserves the original downstream destination.
inline int createGroupChannel(Session &session, const juce::String &name, juce::String sourceId = {})
{
    auto *source = sendsUI::channel(session, sourceId);
    if ((sourceId.isNotEmpty() && !source) || name.trim().isEmpty())
        return -1;
    const int index = int(session.tracks.size());
    auto group = makeTrack("group", name.trim(), index);
    if (source)
        group.outputId = source->outputId;
    session.tracks.push_back(std::move(group));
    if (auto *member = sendsUI::channel(session, sourceId))
        member->outputId = session.tracks.back().id;
    return index;
}

class ChannelOutput final : public juce::ComboBox
{
  public:
    explicit ChannelOutput(Session &model) : session(model)
    {
        setTitle("Channel output");
        setScrollWheelEnabled(false);
        onChange = [this] { choose(getSelectedId(), destinations); };
    }
    std::function<void()> onRouted, onEditInputs;
    std::function<void(const juce::String &)> onNewGroup;
    std::function<bool()> editingLocked;
    void setSource(const juce::String &id)
    {
        if (sourceId != id)
            hidePopup();
        sourceId = id;
        auto *track = sendsUI::channel(session, id);
        clear(juce::dontSendNotification);
        destinations.clear();
        setEnabled(track && !locked());
        if (!track)
        {
            setTextWhenNothingSelected("Stereo out");
            setTooltip("Master feeds the stereo output.");
            return;
        }
        setTooltip("Main output of " + track->name + ": " + channelOutputName(session, *track));
        addItem("Master", 1);
        destinations.add(juce::String());
        int selected = 1;
        bool hasGroup = false;
        for (const auto &group : session.tracks)
        {
            if (group.type != "group")
                continue;
            if (!hasGroup)
                addSectionHeading("Group buses");
            hasGroup = true;
            destinations.add(group.id);
            const auto item = destinations.size();
            addItem(group.name, item);
            setItemEnabled(item, canRouteOutputTo(session, track->id, group.id));
            if (track->outputId == group.id)
                selected = item;
        }
        addSeparator();
        if (track->type == "group")
            addItem(juce::String::fromUTF8(u8"Edit group inputs…"), editInputs);
        addItem(juce::String::fromUTF8(u8"New group for this channel…"), newGroup);
        setSelectedId(selected, juce::dontSendNotification);
    }
    void showPopup() override
    {
        showAt(getScreenBounds());
    }
    void showAt(juce::Rectangle<int> screenAnchor)
    {
        if (!isEnabled() || locked())
        {
            hidePopup();
            return;
        }
        auto menu = *getRootMenu();
        for (juce::PopupMenu::MenuItemIterator it(menu); it.next();)
            it.getItem().isTicked = it.getItem().itemID == getSelectedId();
        menu.showMenuAsync(juce::PopupMenu::Options()
                               .withTargetComponent(this)
                               .withTargetScreenArea(screenAnchor)
                               .withMinimumWidth(210),
                           [safe = SafePointer<ChannelOutput>(this), id = sourceId, project = session.folder,
                            routes = destinations](int result) {
                               if (!safe)
                                   return;
                               safe->hidePopup();
                               if (result && safe->sourceId == id && safe->session.folder == project)
                                   safe->choose(result, routes);
                           });
    }

  private:
    static constexpr int newGroup = 0x7ffffffe, editInputs = newGroup - 1;
    Session &session;
    juce::String sourceId;
    juce::StringArray destinations;
    bool locked() const
    {
        return editingLocked && editingLocked();
    }
    void choose(int item, const juce::StringArray &displayed)
    {
        auto *track = sendsUI::channel(session, sourceId);
        if (!track || locked())
        {
            setSource(sourceId);
            return;
        }
        if (item == editInputs)
        {
            setSource(sourceId);
            if (track->type == "group" && onEditInputs)
                onEditInputs();
            return;
        }
        if (item == newGroup)
        {
            setSource(sourceId);
            if (onNewGroup)
                onNewGroup(sourceId);
            return;
        }
        if (!juce::isPositiveAndBelow(item - 1, displayed.size()))
            return;
        const auto destination = displayed[item - 1];
        if (destination != track->outputId && canRouteOutputTo(session, sourceId, destination))
        {
            track->outputId = destination;
            if (onRouted)
                onRouted();
        }
        setSource(sourceId);
    }
};
} // namespace studio
