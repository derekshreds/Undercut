#pragma once

#include "../Model/DuckedPlate.h"
#include "../Model/FactorySound.h"
#include "../Model/GrooveEcho.h"
#include "../Model/Session.h"
#include "PanAutomation.h"
#include "Theme.h"
#include "SendTargets.h"
#include <juce_audio_basics/juce_audio_basics.h>
#include <optional>
#include <utility>

namespace studio
{
namespace sendsUI
{
enum class ReturnEffect { empty, halo, echo, swungEcho, duckedHalo };

inline int appendReturn(Session &session, ReturnEffect effect, juce::String sourceId = {})
{
    if (sourceId.isNotEmpty() && !channel(session, sourceId))
        return -1;
    const juce::String base = effect == ReturnEffect::halo ? "Halo return"
                          : effect == ReturnEffect::echo ? "Ping-pong echo"
                          : effect == ReturnEffect::swungEcho ? "Swung ping-pong echo"
                          : effect == ReturnEffect::duckedHalo ? "Ducked plate" : "FX return";
    auto name = base;
    for (int n = 2; std::any_of(session.tracks.begin(), session.tracks.end(),
                                [&](const Track &t) { return t.name == name; });
         ++n)
        name = base + " " + juce::String(n);
    const int index = int(session.tracks.size());
    auto bus = makeTrack("return", name, index);
    if (effect == ReturnEffect::halo)
        bus.inserts.push_back({"reverb", {}, false});
    if (effect == ReturnEffect::echo || effect == ReturnEffect::swungEcho || effect == ReturnEffect::duckedHalo)
    {
        auto preset = effect == ReturnEffect::echo ? factorySound::patch("echo", "Quarter throw")
                    : effect == ReturnEffect::swungEcho ? grooveEcho::pocketSwing() : duckedPlate::patch();
        if (preset.state.isEmpty()) return -1;
        bus.inserts.push_back(std::move(preset));
    }
    const auto id = bus.id;
    session.tracks.push_back(std::move(bus));
    if (auto *source = channel(session, sourceId))
        source->sends.push_back({id, juce::Decibels::decibelsToGain(-12.f), false, effect != ReturnEffect::empty});
    return index;
}
inline juce::String levelText(float linear)
{
    if (linear <= 0)
        return juce::String::fromUTF8("−∞ dB");
    const auto db = juce::Decibels::gainToDecibels(linear);
    return (db > .05f ? "+" : "") + juce::String(std::abs(db) < .05f ? 0.f : db, 1) + " dB";
}
} // namespace sendsUI

class SendEditorPanel final : public juce::Component, private juce::ListBoxModel, private juce::AsyncUpdater
{
  public:
    SendEditorPanel(Session &model, const juce::String &id) : session(model), sourceId(id)
    {
        setOpaque(true);
        setWantsKeyboardFocus(true);
        setTitle("Channel sends");
        for (auto *c :
             std::initializer_list<juce::Component *>{&source, &destinations, &routes, &add, &newReturn, &level,
                                                      &balance, &stage, &enabled, &remove, &openReturn,
                                                      &automate, &automateBalance})
            addAndMakeVisible(c);
        source.setTitle("Send source");
        source.setTooltip("Select the channel whose sends you want to edit.");
        source.onChange = [this]
        {
            const auto i = source.getSelectedId() - 1;
            if (juce::isPositiveAndBelow(i, sourceIds.size()))
                setSource(sourceIds[i]);
        };
        destinations.setTitle("Send destination");
        destinations.setTextWhenNothingSelected("Choose an FX return");
        destinations.setTooltip("Available FX returns. Existing sends and feedback routes are excluded.");
        destinations.onChange = [this] { add.setEnabled(destinations.getSelectedId() > 0 && !locked()); };
        routes.setTitle("Routed sends");
        routes.setModel(this);
        routes.setRowHeight(49);
        routes.setColour(juce::ListBox::backgroundColourId, ui::bg);
        routes.setColour(juce::ListBox::outlineColourId, ui::line);
        routes.setOutlineThickness(1);
        stage.setTitle("Send tap");
        stage.addItem("Pre-fader", 1);
        stage.addItem("Post-fader", 2);
        stage.setTooltip(
            "Pre-fader taps after inserts. Post-fader follows channel gain, pan, automation and post FX.");
        stage.onChange = [this]
        {
            cancelControlDrag();
            if (auto *r = current())
            {
                const bool pre = stage.getSelectedId() == 1;
                if (r->preFader != pre)
                {
                    r->preFader = pre;
                    mix();
                    commit();
                }
            }
        };
        enabled.setButtonText("Send enabled");
        enabled.setTitle("Send enabled");
        enabled.onClick = [this]
        {
            cancelControlDrag();
            if (auto *r = current())
            {
                r->enabled = enabled.getToggleState();
                mix();
                commit();
            }
        };
        level.setTitle("Send level");
        level.setTooltip("Set the amount sent to this return. Double-click for unity, or enter a dB value.");
        level.setSliderStyle(juce::Slider::LinearHorizontal);
        level.setTextBoxStyle(juce::Slider::TextBoxRight, false, 71, 24);
        level.setRange(-60., juce::Decibels::gainToDecibels(2.), .01);
        level.setDoubleClickReturnValue(true, 0.);
        level.textFromValueFunction = [](double d)
        {
            return d <= -60. ? juce::String::fromUTF8("−∞ dB")
                             : juce::String(std::abs(d) < .05 ? 0. : d, 1) + " dB";
        };
        level.valueFromTextFunction = [](const juce::String &text)
        {
            return text.containsIgnoreCase("inf") || text.contains(juce::String::fromUTF8("∞"))
                       ? -60.
                       : text.getDoubleValue();
        };
        level.onDragStart = [this] { beginControlDrag(Control::level); };
        level.onDragEnd = [this] { finishControlDrag(Control::level); };
        level.onValueChange = [this]
        {
            const auto db = level.getValue();
            const float value = db <= -60. ? 0.f : db >= 6.02 ? 2.f : juce::Decibels::decibelsToGain(float(db));
            changeControl(Control::level, value);
        };
        balance.setTitle("Send balance");
        balance.setTooltip("Set the left and right balance of this send. Double-click to center.");
        balance.setSliderStyle(juce::Slider::LinearHorizontal);
        balance.setTextBoxStyle(juce::Slider::TextBoxRight, false, 71, 24);
        balance.setRange(-1., 1., .001);
        balance.setDoubleClickReturnValue(true, 0.);
        balance.textFromValueFunction = [](double value) {
            return panAutomationUI::format(automation::panToUnit(float(value)));
        };
        balance.valueFromTextFunction = [this](const juce::String& text) {
            if (const auto value = panAutomationUI::parse(text))
                return double(automation::panFromUnit(*value));
            return balance.getValue();
        };
        balance.onDragStart = [this] { beginControlDrag(Control::balance); };
        balance.onDragEnd = [this] { finishControlDrag(Control::balance); };
        balance.onValueChange = [this] { changeControl(Control::balance, float(balance.getValue())); };
        add.onClick = [this]
        {
            const int index = destinations.getSelectedId() - 1;
            auto *t = sendsUI::channel(session, sourceId);
            if (locked() || !t || !juce::isPositiveAndBelow(index, destinationIds.size()))
                return;
            const auto id = destinationIds[index];
            auto *bus = sendsUI::channel(session, id);
            if (!bus || sendsUI::route(t, id) || !canSendTo(session, t->id, id))
                return;
            const bool processed = !bus->inserts.empty() || !bus->postFx.empty();
            t->sends.push_back({id, juce::Decibels::decibelsToGain(-12.f), false, processed});
            targetId = id;
            topology();
        };
        remove.onClick = [this]
        {
            auto *t = sendsUI::channel(session, sourceId);
            if (locked() || !t || !current())
                return;
            t->sends.erase(std::remove_if(t->sends.begin(), t->sends.end(),
                                          [&](const Send &s) { return s.targetId == targetId; }),
                           t->sends.end());
            targetId.clear();
            topology();
        };
        automate.setTooltip("Draw a time-varying send level in the arrangement.");
        automate.onClick = [this]
        {
            if (current() && onAutomate)
                onAutomate(sourceId, targetId);
        };
        automateBalance.setTitle("Automate send balance");
        automateBalance.setTooltip("Draw left, center and right positions for this send in the arrangement.");
        automateBalance.onClick = [this] {
            if (current() && onAutomateBalance)
                onAutomateBalance(sourceId, targetId);
        };
        openReturn.onClick = [this]
        {
            if (current() && onOpenReturn)
                onOpenReturn(targetId);
        };
        newReturn.onClick = [this]
        {
            if (locked())
                return;
            juce::PopupMenu menu;
            menu.addItem(1, "Halo Reverb return + send");
            menu.addItem(5, "Ducked plate return + send");
            menu.addItem(2, "Empty return + disabled send");
            menu.addItem(3, "Ping-pong echo return + send");
            menu.addItem(4, "Swung ping-pong echo return + send");
            const auto id = sourceId;
            menu.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(&newReturn),
                               [safe = SafePointer<SendEditorPanel>(this), id](int choice)
                               {
                                   if (!safe || choice == 0 || safe->sourceId != id ||
                                       safe->locked())
                                       return;
                                   constexpr sendsUI::ReturnEffect effects[]{sendsUI::ReturnEffect::halo,
                                       sendsUI::ReturnEffect::empty, sendsUI::ReturnEffect::echo,
                                       sendsUI::ReturnEffect::swungEcho, sendsUI::ReturnEffect::duckedHalo};
                                   if (!juce::isPositiveAndBelow(choice - 1, int(std::size(effects)))) return;
                                   const auto effect = effects[choice - 1];
                                   const int i = sendsUI::appendReturn(safe->session, effect, id);
                                   if (i < 0)
                                       return;
                                   safe->targetId = safe->session.tracks[size_t(i)].id;
                                   safe->topology();
                               });
        };
        refresh();
        setSize(650, 290);
    }
    ~SendEditorPanel() override
    {
        cancelControlDrag();
        cancelPendingUpdate();
        routes.setModel(nullptr);
    }
    std::function<void()> onTopology, onMix, onCommit;
    std::function<void(const juce::String& source, const juce::String& target, float gain, float balance)> onPreview;
    std::function<void(const juce::String &)> onOpenReturn;
    std::function<void(const juce::String &, const juce::String &)> onAutomate, onAutomateBalance;
    std::function<bool()> editingLocked;
    void setSource(const juce::String &id)
    {
        if (id != sourceId)
        {
            cancelControlDrag();
            sourceId = id;
            targetId.clear();
        }
        refresh();
    }
    void scheduleRefresh()
    {
        triggerAsyncUpdate();
    }
    void refresh()
    {
        if (drag && !matchesDrag(*drag))
            cancelControlDrag();
        auto *t = sendsUI::channel(session, sourceId);
        if (!t && !session.tracks.empty())
        {
            sourceId = session.tracks.front().id;
            t = &session.tracks.front();
            targetId.clear();
        }
        auto oldDest = destinations.getSelectedId() - 1;
        const auto dest =
            juce::isPositiveAndBelow(oldDest, destinationIds.size()) ? destinationIds[oldDest] : juce::String{};
        sourceIds.clear();
        destinationIds.clear();
        rows.clear();
        source.clear(juce::dontSendNotification);
        destinations.clear(juce::dontSendNotification);
        for (size_t i = 0; i < session.tracks.size(); ++i)
        {
            const auto &ch = session.tracks[i];
            auto name = juce::String(int(i) + 1).paddedLeft('0', 2) + "   " + ch.name;
            sourceIds.add(ch.id);
            source.addItem(name, sourceIds.size());
            if (ch.id == sourceId)
                source.setSelectedId(sourceIds.size(), juce::dontSendNotification);
            if (t && ch.type == "return" && !sendsUI::route(t, ch.id) && canSendTo(session, sourceId, ch.id))
            {
                destinationIds.add(ch.id);
                destinations.addItem(name, destinationIds.size());
                if (ch.id == dest)
                    destinations.setSelectedId(destinationIds.size(), juce::dontSendNotification);
            }
        }
        if (destinationIds.size() == 1 && destinations.getSelectedId() == 0)
            destinations.setSelectedId(1, juce::dontSendNotification);
        if (t)
            for (const auto &s : t->sends)
                rows.add(s.targetId);
        if (!rows.contains(targetId))
            targetId = rows.isEmpty() ? juce::String{} : rows[0];
        routes.updateContent();
        if (targetId.isNotEmpty())
            routes.selectRow(rows.indexOf(targetId));
        else
            routes.deselectAllRows();
        const bool available = !locked() && t != nullptr;
        add.setEnabled(available && destinations.getSelectedId() > 0);
        destinations.setEnabled(available && !destinationIds.isEmpty());
        newReturn.setEnabled(available);
        updateSelection();
        if (drag && onPreview)
            onPreview(drag->source, drag->target, drag->gain, drag->balance);
        repaint();
    }
    bool keyPressed(const juce::KeyPress& key) override
    {
        return key == juce::KeyPress::escapeKey && cancelControlDrag();
    }
    bool cancelControlDrag()
    {
        if (!drag) return false;
        const auto previous = std::exchange(drag, std::nullopt);
        if (sliderFor(previous->control).getThumbBeingDragged() >= 0)
            cancelledControl = previous->control;
        restorePreview(*previous);
        updateSelection();
        routes.repaint();
        repaint();
        return true;
    }
    void paint(juce::Graphics &g) override
    {
        g.fillAll(ui::bg);
        ui::label(g, "Channel sends", {16, 4, 210, 38}, 23, ui::text, true);
        ui::label(g, "Source", source.getBounds().translated(-52, 0).withWidth(49), 12.5f, ui::dim);
        ui::label(g, "Destination", destinations.getBounds().translated(0, -18).withHeight(17), 12.5f, ui::dim);
        g.setColour(ui::panel);
        g.fillRoundedRectangle(inspector.toFloat(), 4.f);
        auto *bus = sendsUI::channel(session, targetId);
        if (bus && current())
        {
            auto r = inspector.reduced(12, 7);
            auto title = r.removeFromTop(28);
            g.setColour(bus->colour);
            g.fillRoundedRectangle(title.getX(), title.getY() + 5.f, 2.8f, 17.f, 1.f);
            ui::label(g, bus->name, title.withTrimmedLeft(8).withTrimmedRight(92), 16, ui::text, true);
            ui::label(g, "Level", level.getBounds().translated(-54, 0).withWidth(51), 12.5f, ui::dim);
            ui::label(g, "Balance", balance.getBounds().translated(-54, 0).withWidth(51), 12.5f, ui::dim);
        }
        else
            ui::label(g, "Choose a destination or create an FX return.", inspector.reduced(12), 13.5f, ui::dim,
                      false, juce::Justification::centred);
    }
    void resized() override
    {
        auto r = getLocalBounds().reduced(16, 9);
        auto header = r.removeFromTop(32);
        source.setBounds(header.removeFromRight(juce::jmin(247, getWidth() / 3 + 13)));
        r.removeFromTop(16);
        r.removeFromTop(15);
        auto tool = r.removeFromTop(29);
        newReturn.setBounds(tool.removeFromRight(139));
        tool.removeFromRight(6);
        add.setBounds(tool.removeFromRight(83));
        tool.removeFromRight(6);
        destinations.setBounds(tool);
        r.removeFromTop(14);
        routes.setBounds(r.removeFromLeft(juce::jlimit(165, 260, int(r.getWidth() * .37f))));
        r.removeFromLeft(9);
        inspector = r;
        auto detail = r.reduced(12, 7);
        auto title = detail.removeFromTop(28);
        openReturn.setBounds(title.removeFromRight(92));
        detail.removeFromTop(4);
        level.setBounds(detail.removeFromTop(27).withTrimmedLeft(54));
        auto balanceRow = detail.removeFromTop(27);
        balance.setBounds(balanceRow.withTrimmedLeft(54));
        detail.removeFromTop(5);
        auto switches = detail.removeFromTop(27);
        stage.setBounds(switches.removeFromLeft(juce::jmin(113, switches.getWidth() / 2)));
        switches.removeFromLeft(6);
        enabled.setBounds(switches);
        auto footer = detail.removeFromBottom(25);
        remove.setBounds(footer.removeFromRight(86));
        footer.removeFromRight(4);
        automate.setBounds(footer.removeFromLeft(juce::jmin(123, (footer.getWidth() - 4) / 2)));
        automateBalance.setBounds(footer.withTrimmedLeft(4));
    }

  private:
    Session &session;
    juce::String sourceId, targetId;
    juce::StringArray sourceIds, destinationIds, rows;
    juce::ComboBox source, destinations, stage;
    juce::ListBox routes;
    juce::Slider level, balance;
    juce::ToggleButton enabled;
    ui::Button add{"Add send", ui::Icon::add}, newReturn{"New FX return...", ui::Icon::add},
        remove{"Remove send", ui::Icon::trash}, openReturn{"Open return", ui::Icon::arrow},
        automate{"Automate level", ui::Icon::autoLine}, automateBalance{"Balance lane", ui::Icon::autoLine};
    juce::Rectangle<int> inspector;
    enum class Control { level, balance };
    struct Drag
    {
        Control control;
        juce::File project;
        juce::String source, target;
        float originalGain, originalBalance, gain, balance;
    };
    std::optional<Drag> drag;
    std::optional<Control> cancelledControl;
    bool locked() const
    {
        return editingLocked && editingLocked();
    }
    Send *current() const
    {
        return sendsUI::route(sendsUI::channel(session, sourceId), targetId);
    }
    juce::Slider& sliderFor(Control control) { return control == Control::level ? level : balance; }
    bool matchesDrag(const Drag& pending) const
    {
        const auto* route = current();
        return pending.project == session.folder && pending.source == sourceId && pending.target == targetId &&
               route && route->gain == pending.originalGain && route->balance == pending.originalBalance;
    }
    void restorePreview(const Drag& pending)
    {
        if (pending.project != session.folder || !onPreview) return;
        if (const auto* route = sendsUI::route(sendsUI::channel(session, pending.source), pending.target))
            onPreview(pending.source, pending.target, route->gain, route->balance);
    }
    void beginControlDrag(Control control)
    {
        cancelControlDrag();
        cancelledControl.reset();
        if (const auto* route = current())
            drag = Drag{control, session.folder, sourceId, targetId, route->gain, route->balance, route->gain, route->balance};
    }
    void changeControl(Control control, float value)
    {
        if (cancelledControl == control)
        {
            updateSelection();
            return;
        }
        if (drag)
        {
            if (drag->control != control) return;
            if (!matchesDrag(*drag))
            {
                cancelControlDrag();
                return;
            }
            auto& proposed = control == Control::level ? drag->gain : drag->balance;
            if (proposed == value) return;
            proposed = value;
            if (onPreview) onPreview(drag->source, drag->target, drag->gain, drag->balance);
            routes.repaint();
            return;
        }
        if (auto* route = current())
        {
            auto& committed = control == Control::level ? route->gain : route->balance;
            if (committed == value) return;
            committed = value;
            mix();
            commit();
        }
    }
    void finishControlDrag(Control control)
    {
        if (cancelledControl == control) cancelledControl.reset();
        if (!drag || drag->control != control) return;
        auto pending = std::exchange(drag, std::nullopt);
        if (!matchesDrag(*pending))
            restorePreview(*pending);
        else if (pending->gain != pending->originalGain || pending->balance != pending->originalBalance)
        {
            auto& route = *current();
            route.gain = pending->gain;
            route.balance = pending->balance;
            mix();
            commit();
        }
        updateSelection();
    }
    void mix()
    {
        if (onMix)
            onMix();
        routes.repaint();
        repaint();
    }
    void commit()
    {
        if (onCommit)
            onCommit();
    }
    void topology()
    {
        if (onTopology)
            onTopology();
        refresh();
    }
    void handleAsyncUpdate() override
    {
        refresh();
    }
    int getNumRows() override
    {
        return rows.size();
    }
    void selectedRowsChanged(int index) override
    {
        if (juce::isPositiveAndBelow(index, rows.size()))
        {
            if (targetId != rows[index]) cancelControlDrag();
            targetId = rows[index];
            updateSelection();
            repaint();
        }
    }
    void updateSelection()
    {
        auto *send = current();
        for (auto *c : std::initializer_list<juce::Component *>{&level, &balance, &stage, &enabled, &remove,
                                                                &openReturn, &automate, &automateBalance})
            c->setVisible(send != nullptr);
        if (!send)
            return;
        level.setEnabled(true);
        balance.setEnabled(true);
        stage.setEnabled(true);
        enabled.setEnabled(true);
        automate.setEnabled(!locked());
        automateBalance.setEnabled(!locked());
        remove.setEnabled(!locked());
        if (!drag)
        {
            level.setValue(send->gain <= 0 ? -60. : juce::Decibels::gainToDecibels(double(send->gain), -60.),
                           juce::dontSendNotification);
            balance.setValue(send->balance, juce::dontSendNotification);
        }
        stage.setSelectedId(send->preFader ? 1 : 2, juce::dontSendNotification);
        enabled.setToggleState(send->enabled, juce::dontSendNotification);
    }
    void paintListBoxItem(int index, juce::Graphics &g, int w, int h, bool selected) override
    {
        if (!juce::isPositiveAndBelow(index, rows.size()))
            return;
        const auto &id = rows[index];
        auto *target = sendsUI::channel(session, id);
        auto *send = sendsUI::route(sendsUI::channel(session, sourceId), id);
        if (!target || !send)
            return;
        if (selected)
            g.fillAll(juce::Colour(0xff2b2d3c));
        g.setColour(target->colour);
        g.fillRect(0, 4, 2, h - 8);
        ui::label(g, target->name, {9, 2, w - 15, 24}, 14.5f, send->enabled ? ui::text : ui::quiet, true);
        const auto gain = drag && drag->source == sourceId && drag->target == id ? drag->gain : send->gain;
        auto info = (send->preFader ? juce::String("Pre-fader") : juce::String("Post-fader")) + "   /   " +
                    sendsUI::levelText(gain);
        if (!send->enabled)
            info += "   /   Off";
        else if (!send->automation.empty() || !send->balanceAutomation.empty())
            info += "   /   Auto";
        ui::label(g, info, {9, 24, w - 15, 20}, 11.7f, ui::dim);
    }
};
class SendWindow final : public juce::DocumentWindow
{
  public:
    SendWindow(Session &s, const juce::String &id, juce::Component &anchor)
        : DocumentWindow("Channel sends", ui::bg, closeButton), editor(new SendEditorPanel(s, id))
    {
        setUsingNativeTitleBar(true);
        setContentOwned(editor, true);
        setResizable(true, false);
        setResizeLimits(556, 280, 1100, 850);
        centreAroundComponent(&anchor, 650, 300);
    }
    void closeButtonPressed() override
    {
        setVisible(false);
    }
    void visibilityChanged() override
    {
        DocumentWindow::visibilityChanged();
        if (!isVisible()) editor->cancelControlDrag();
    }
    SendEditorPanel *editor;
};
} // namespace studio
