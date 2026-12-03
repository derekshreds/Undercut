#pragma once
#include "../Model/Freeze.h"
#include "BrandFonts.h"
#include "Builtins.h"
#include <juce_gui_basics/juce_gui_basics.h>

namespace studio
{
enum class FreezeAction
{
    freeze,
    thaw,
    refresh,
    keepAudio,
    reveal,
    history,
    cancel
};
using FreezeCommand = std::function<void(int track, int prefixCount, FreezeAction)>;
namespace freezeui
{
inline const juce::Colour ice{0xff99d9ed}, iceSurface{0xff20333e};
inline bool eligible(const Track &t)
{
    return t.type == "audio" || t.type == "midi";
}
inline juce::String deviceName(const juce::String &identifier)
{
    if (auto builtin = builtinName(identifier); builtin.isNotEmpty())
        return builtin;
    if (identifier.startsWith("VST3-"))
    {
        const auto noUID = identifier.upToLastOccurrenceOf("-", false, false);
        const auto name = noUID.upToLastOccurrenceOf("-", false, false).substring(5);
        if (name.isNotEmpty())
            return name;
    }
    return identifier;
}
inline juce::String boundary(const Track &t)
{
    if (!t.freeze)
        return {};
    const auto &ids = t.freeze->insertIds;
    if (ids.empty())
        return t.type == "midi" ? "Instrument" : "Audio source";
    for (const auto &slot : t.inserts)
        if (slot.instanceId == ids.back())
            return deviceName(slot.identifier);
    return "Insert " + juce::String(int(ids.size()));
}
inline void snowflake(juce::Graphics &g, juce::Rectangle<float> area, juce::Colour colour)
{
    auto centre = area.getCentre();
    const auto radius = juce::jmin(area.getWidth(), area.getHeight()) * .45f;
    juce::Path lines;
    for (int i = 0; i < 6; ++i)
    {
        auto theta = float(i) * juce::MathConstants<float>::pi / 3.f;
        auto d = juce::Point<float>(std::sin(theta), -std::cos(theta));
        auto side = juce::Point<float>(-d.y, d.x);
        auto p = centre + d * radius * .61f;
        lines.startNewSubPath(centre);
        lines.lineTo(centre + d * radius);
        lines.startNewSubPath(p + side * radius * .27f + d * radius * .20f);
        lines.lineTo(p);
        lines.lineTo(p - side * radius * .27f + d * radius * .20f);
    }
    g.setColour(colour);
    g.strokePath(lines,
                 juce::PathStrokeType(1.35f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
}
struct Progress
{
    juce::String trackId;
    double proportion = -1;
    bool set(const Session &s, int index, double amount)
    {
        const auto next =
            juce::isPositiveAndBelow(index, int(s.tracks.size())) ? s.tracks[size_t(index)].id : juce::String();
        const double n =
            next.isEmpty() || !std::isfinite(amount) || amount < 0 ? -1. : juce::jlimit(0., 1., amount);
        if (next == trackId &&
            (n < 0 ? proportion < 0
                   : proportion >= 0 && juce::roundToInt(n * 100) == juce::roundToInt(proportion * 100)))
            return false;
        trackId = next;
        proportion = n;
        return true;
    }
    bool busy(const Track &t) const
    {
        return trackId.isNotEmpty() && trackId == t.id;
    }
    juce::String text() const
    {
        return proportion < 0 ? "Preparing" : juce::String(juce::roundToInt(proportion * 100)) + "%";
    }
};
class Button final : public juce::Button
{
  public:
    explicit Button(bool compact = false) : juce::Button("Freeze"), small(compact)
    {
        setWantsKeyboardFocus(true);
        setMouseCursor(juce::MouseCursor::PointingHandCursor);
    }
    void show(const Track &t, const Progress &work, bool stale = false, std::optional<bool> stageActive = {})
    {
        const bool busy = work.busy(t), active = stageActive.value_or(t.freeze.has_value());
        auto text = busy ? work.text() : active ? juce::String("Frozen") : juce::String("Freeze");
        auto caption = (busy ? "Cancel freeze of " : active ? "Manage freeze for " : "Freeze ") + t.name;
        if (getTitle() != caption)
            setTitle(caption);
        auto detail = busy     ? "Preparing the channel print. Open for Cancel."
                      : active ? "Frozen through " + boundary(t) + ". Open to refresh, thaw or keep the audio."
                               : "Freeze the source or include a prefix of pre-fader inserts.";
        if (stale)
            detail = "The source has changed since this print. Open to refresh or thaw.";
        setTooltip(detail);
        setDescription(detail);
        if (getButtonText() != text)
            setButtonText(text);
        if (lit != active || printing != busy || changed != stale)
        {
            lit = active;
            printing = busy;
            changed = stale;
            repaint();
        }
    }
    void paintButton(juce::Graphics &g, bool hover, bool down) override
    {
        auto r = getLocalBounds().toFloat().reduced(.6f);
        const auto tint = changed ? juce::Colour(0xffffc58f) : ice;
        if (!small || lit || printing || hover)
        {
            g.setColour((lit || printing ? iceSurface : juce::Colour(0xff282c36))
                            .brighter(hover && !down ? .09f : 0.f));
            g.fillRoundedRectangle(r, 4.f);
            g.setColour((lit || printing ? tint : juce::Colour(0xff525966)).withAlpha(hover ? .95f : .59f));
            g.drawRoundedRectangle(r, 4.f, .9f);
        }
        auto symbol =
            small ? r.withSizeKeepingCentre(14, 14) : r.removeFromLeft(24).withSizeKeepingCentre(14, 14);
        snowflake(g, symbol, lit || printing || hover ? tint : juce::Colour(0xffa1a8b6));
        if (!small)
        {
            g.setFont(brand::font(12.5f, true));
            g.setColour(lit || printing ? tint : juce::Colour(0xffe8ebf3));
            g.drawText(getButtonText(), r.withTrimmedRight(4), juce::Justification::centredLeft, true);
        }
        if (hasKeyboardFocus(false))
        {
            g.setColour(tint);
            g.drawRoundedRectangle(getLocalBounds().toFloat().reduced(1), 4, 1.3f);
        }
    }

  private:
    bool small = false, lit = false, printing = false, changed = false;
};
inline void add(juce::PopupMenu &menu, juce::Component &owner, Session &session, int index, int count,
                FreezeAction action, const juce::String &label, const FreezeCommand &command)
{
    if (!juce::isPositiveAndBelow(index, int(session.tracks.size())) || !command)
        return;
    const auto &track = session.tracks[size_t(index)];
    const auto trackId = track.id, project = session.folder.getFullPathName(), manifest = session.manifestName;
    const auto freezeId = track.freeze ? track.freeze->id : juce::String();
    juce::StringArray prefix;
    if (action == FreezeAction::freeze)
    {
        if (count < 0 || count > int(track.inserts.size()))
            return;
        for (int i = 0; i < count; ++i)
            prefix.add(track.inserts[size_t(i)].instanceId);
    }
    juce::Component::SafePointer<juce::Component> alive(&owner);
    menu.addItem(
        label, [alive, &session, project, manifest, trackId, freezeId, prefix, count, action, command] {
            if (!alive || session.folder.getFullPathName() != project || session.manifestName != manifest)
                return;
            auto it = std::find_if(session.tracks.begin(), session.tracks.end(),
                                   [&](const Track &t) { return t.id == trackId; });
            if (it == session.tracks.end() || !eligible(*it))
                return;
            if (action != FreezeAction::history && (it->freeze ? it->freeze->id : juce::String()) != freezeId)
                return;
            if (action == FreezeAction::freeze)
            {
                if (count > int(it->inserts.size()))
                    return;
                for (int i = 0; i < count; ++i)
                    if (it->inserts[size_t(i)].instanceId != prefix[i])
                        return;
            }
            else if (action != FreezeAction::cancel && action != FreezeAction::history && !it->freeze)
                return;
            command(int(it - session.tracks.begin()), count, action);
        });
}
inline void addStageAction(juce::PopupMenu &menu, juce::Component &owner, Session &s, int track, int slot,
                           const FreezeCommand &command)
{
    if (!command || !juce::isPositiveAndBelow(track, int(s.tracks.size())))
        return;
    const auto &t = s.tracks[size_t(track)];
    if (!eligible(t) || isPostSlot(slot) || slot >= int(t.inserts.size()) || slot < -1 ||
        (t.freeze && int(t.freeze->insertIds.size()) == slot + 1))
        return;
    add(menu, owner, s, track, slot < 0 ? 0 : slot + 1, FreezeAction::freeze,
        slot < 0 ? "Freeze instrument" : "Freeze through this insert", command);
}
inline void menuItems(juce::PopupMenu &m, juce::Component &owner, Session &s, int track,
                      const Progress &progress, const FreezeCommand &command, int slot = -2)
{
    if (!command || !juce::isPositiveAndBelow(track, int(s.tracks.size())))
        return;
    const auto &t = s.tracks[size_t(track)];
    if (!eligible(t))
        return;
    auto item = [&](int n, FreezeAction a, const juce::String &name) {
        add(m, owner, s, track, n, a, name, command);
    };
    if (progress.busy(t))
    {
        m.addSectionHeader("Preparing " + t.name + "  " + progress.text());
        item(0, FreezeAction::cancel, "Cancel freeze");
        return;
    }
    if (t.freeze)
    {
        const auto n = int(t.freeze->insertIds.size());
        m.addSectionHeader("Frozen through " + boundary(t));
        item(n, FreezeAction::thaw, "Thaw original track");
        item(n, FreezeAction::refresh, "Refresh frozen audio");
        if (slot >= -1 && slot + 1 != n)
            addStageAction(m, owner, s, track, slot, command);
        if (!t.inserts.empty())
        {
            juce::PopupMenu limits;
            if (n != 0)
                add(limits, owner, s, track, 0, FreezeAction::freeze,
                    t.type == "midi" ? "Instrument only" : "Audio source only", command);
            for (size_t i = 0; i < t.inserts.size(); ++i)
                if (int(i + 1) != n)
                    add(limits, owner, s, track, int(i + 1), FreezeAction::freeze,
                        juce::String(int(i + 1)) + ".  " + deviceName(t.inserts[i].identifier), command);
            if (limits.getNumItems())
                m.addSubMenu("Change freeze boundary", limits);
        }
        m.addSeparator();
        item(n, FreezeAction::keepAudio, t.freeze->outputs.empty() ? "Add print as muted audio track"
                                                                 : "Add printed outputs as muted tracks");
        item(n, FreezeAction::reveal, "Show freeze files");
    }
    else
    {
        m.addSectionHeader(t.name);
        if (slot >= -1)
        {
            addStageAction(m, owner, s, track, slot, command);
        }
        else
        {
            item(0, FreezeAction::freeze, t.type == "midi" ? "Freeze instrument" : "Freeze audio source");
            if (!t.inserts.empty())
            {
                juce::PopupMenu stages;
                for (size_t i = 0; i < t.inserts.size(); ++i)
                    add(stages, owner, s, track, int(i) + 1, FreezeAction::freeze,
                        juce::String(int(i) + 1) + ".  " + deviceName(t.inserts[i].identifier), command);
                m.addSubMenu("Freeze through insert", stages);
            }
        }
    }
    m.addSeparator();
    item(0, FreezeAction::history, "Previous freeze prints...");
}
inline void showMenu(juce::Component &owner, juce::Rectangle<int> anchor, Session &s, int index,
                     const Progress &progress, const FreezeCommand &command, int slot = -2)
{
    juce::PopupMenu m;
    menuItems(m, owner, s, index, progress, command, slot);
    if (m.getNumItems() > 0)
        m.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(&owner).withTargetScreenArea(
            owner.localAreaToGlobal(anchor)));
}
} // namespace freezeui
} // namespace studio
