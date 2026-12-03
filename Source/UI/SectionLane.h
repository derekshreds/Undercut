#pragma once
#include "../Model/SectionMarkers.h"
#include "../Model/Timeline.h"
#include "Theme.h"

namespace studio
{
class SectionLane final : public juce::Component, public juce::TooltipClient
{
  public:
    static constexpr int height = 27;
    explicit SectionLane(Session &s) : session(s), map(s)
    {
        setTitle("Song section lane");
        setWantsKeyboardFocus(true);
        setOpaque(true);
    }
    std::function<void(const juce::String &)> manage;
    std::function<void()> changed;
    std::function<void(double)> seek;
    std::function<void(juce::Range<double>)> loop;
    std::function<bool()> editable;
    void refresh()
    {
        map = ConductorMap(session);
        end = map.barStart(session.bars);
        if (index(chosen) < 0)
            chosen.clear();
        gesture.clear();
        moved = false;
        repaint();
    }
    void setView(float pixels, double offset, double songEnd)
    {
        scale = juce::jmax(.0001f, pixels);
        scroll = offset;
        end = songEnd;
        repaint();
    }
    void setHead(double beat)
    {
        auto before = at(head), after = at(beat);
        head = beat;
        if (before != after)
            repaint();
    }
    void paint(juce::Graphics &g) override
    {
        g.fillAll(juce::Colour(0xff14191f));
        if (session.sections.empty() || scale <= 0)
            return;
        const auto clip = g.getClipBounds();
        if (beat(clip.getX()) >= end)
            return;
        int first = juce::jmax(0, at(beat(clip.getX())) - 1);
        const int current = at(head);
        for (int n = first; n < int(session.sections.size()); ++n)
        {
            const auto &s = session.sections[size_t(n)];
            double a = visual(n), b = n + 1 < int(session.sections.size()) ? visual(n + 1) : end;
            double left = a * scale - scroll, right = b * scale - scroll;
            if (left > clip.getRight())
                break;
            if (right <= clip.getX())
                continue;
            int x = juce::jmax(0, int(std::floor(std::max(-1., left)))),
                r = juce::jmin(getWidth(), int(std::ceil(std::min(double(getWidth() + 1), right))));
            if (r <= x)
                continue;
            auto box = juce::Rectangle<int>(x, 1, r - x, juce::jmax(1, getHeight() - 2));
            bool focused = chosen == s.id;
            g.setColour(s.colour.interpolatedWith(juce::Colour(0xff10171b), focused        ? .56f
                                                                            : n == current ? .66f
                                                                                           : .78f));
            g.fillRect(box);
            g.setColour(s.colour.withAlpha(focused ? 1.f : .87f));
            g.fillRect(box.removeFromTop(focused ? 3 : 2));
            if (left >= 0)
            {
                g.setColour(s.colour.withAlpha(.72f));
                g.drawVerticalLine(x, 2.f, float(getHeight() - 1));
            }
            if (box.getWidth() > 16)
            {
                g.setFont(brand::font(12.1f, true));
                g.setColour(s.colour.interpolatedWith(juce::Colours::white, .58f));
                g.drawText(s.name, box.reduced(7, 0), juce::Justification::centredLeft, true);
            }
        }
    }
    void mouseDown(const juce::MouseEvent &e) override
    {
        grabKeyboardFocus();
        gesture.clear();
        moved = false;
        int n = at(beat(e.x));
        if (n < 0)
            return;
        if (auto edge = boundary(e.x); edge >= 0)
            n = edge;
        chosen = session.sections[size_t(n)].id;
        repaint();
        if (e.mods.isPopupMenu())
        {
            menu(n);
            return;
        }
        if (n > 0 && boundary(e.x) == n && (!editable || editable()))
        {
            gesture = chosen;
            start = session.sections[size_t(n)].beat;
            draft = start;
        }
    }
    void mouseDrag(const juce::MouseEvent &e) override
    {
        int n = index(gesture);
        if (n < 1 || std::abs(e.getDistanceFromDragStartX()) < 3 || (editable && !editable()))
            return;
        auto b = timeline::snap(session, start + e.getDistanceFromDragStartX() / double(scale),
                                e.mods.isAltDown(), map);
        const double min = session.sections[size_t(n - 1)].beat + 1. / 960.,
                     max = (n + 1 < int(session.sections.size()) ? session.sections[size_t(n + 1)].beat : end) -
                           1. / 960.;
        if (max < min)
            return;
        draft = juce::jlimit(min, max, b);
        moved = true;
        repaint();
    }
    void mouseUp(const juce::MouseEvent &e) override
    {
        if (e.mods.isPopupMenu())
            return;
        int n = index(gesture);
        if (moved && n > 0 && std::abs(draft - start) > 1.e-9 && (!editable || editable()))
        {
            auto next = session.sections[size_t(n)];
            next.beat = draft;
            gesture.clear();
            moved = false;
            auto result = sectionMarkers::put(session, std::move(next));
            if (result.wasOk() && changed)
                changed();
        }
        else if (e.getNumberOfClicks() == 1 && !moved)
        {
            n = index(chosen);
            if (n >= 0 && seek)
                seek(session.sections[size_t(n)].beat);
        }
        gesture.clear();
        moved = false;
        repaint();
    }
    void mouseDoubleClick(const juce::MouseEvent &e) override
    {
        int n = at(beat(e.x));
        if (n >= 0 && loop)
        {
            chosen = session.sections[size_t(n)].id;
            loop(sectionMarkers::range(session, chosen));
            repaint();
        }
    }
    void mouseMove(const juce::MouseEvent &e) override
    {
        setMouseCursor(boundary(e.x) > 0 ? juce::MouseCursor::LeftRightResizeCursor
                                         : juce::MouseCursor::PointingHandCursor);
    }
    bool keyPressed(const juce::KeyPress &k) override
    {
        if (k.getKeyCode() == juce::KeyPress::escapeKey && gesture.isNotEmpty())
        {
            gesture.clear();
            moved = false;
            repaint();
            return true;
        }
        if (k.getKeyCode() == juce::KeyPress::returnKey && manage)
        {
            manage(chosen);
            return true;
        }
        if (session.sections.empty())
            return false;
        int n = index(chosen);
        if (n < 0)
            n = juce::jmax(0, at(head));
        if (k.getKeyCode() == juce::KeyPress::leftKey || k.getKeyCode() == juce::KeyPress::rightKey)
        {
            n = juce::jlimit(0, int(session.sections.size()) - 1,
                             n + (k.getKeyCode() == juce::KeyPress::leftKey ? -1 : 1));
            chosen = session.sections[size_t(n)].id;
            if (seek)
                seek(session.sections[size_t(n)].beat);
            repaint();
            return true;
        }
        return false;
    }
    juce::String getTooltip() override
    {
        int n = at(beat(getMouseXYRelative().x));
        if (n < 0)
            return "Song sections";
        const auto &s = session.sections[size_t(n)];
        return s.name + "   " + timeline::musicalPosition(s.beat, map) +
               ". Click to locate. Double-click to loop. Drag a boundary, or right-click to edit.";
    }

  private:
    Session &session;
    ConductorMap map;
    float scale = 25;
    double scroll = 0, end = 0, head = 0, start = 0, draft = 0;
    juce::String chosen, gesture;
    bool moved = false;
    double beat(int x) const { return (x + scroll) / scale; }
    int at(double b) const
    {
        if (session.sections.empty() || b < 0 || b >= end)
            return -1;
        auto it = std::upper_bound(session.sections.begin(), session.sections.end(), b,
                                   [](double v, auto &s) { return v < s.beat; });
        return int(it - session.sections.begin()) - 1;
    }
    int index(const juce::String &id) const
    {
        if (id.isEmpty())
            return -1;
        auto it =
            std::find_if(session.sections.begin(), session.sections.end(), [&](auto &s) { return s.id == id; });
        return it == session.sections.end() ? -1 : int(it - session.sections.begin());
    }
    double visual(int i) const
    {
        auto &s = session.sections[size_t(i)];
        return moved && s.id == gesture ? draft : s.beat;
    }
    int boundary(int x) const
    {
        auto it = std::lower_bound(session.sections.begin(), session.sections.end(), beat(x - 5),
                                   [](auto &s, double b) { return s.beat < b; });
        if (it == session.sections.begin() && it != session.sections.end())
            ++it;
        int found = -1;
        double best = 5.;
        while (it != session.sections.end())
        {
            auto distance = std::abs(it->beat * scale - scroll - x);
            if (it->beat * scale - scroll > x + 5)
                break;
            if (distance < best)
            {
                best = distance;
                found = int(it - session.sections.begin());
            }
            ++it;
        }
        return found;
    }
    void menu(int n)
    {
        auto id = session.sections[size_t(n)].id;
        juce::PopupMenu m;
        m.addSectionHeader(session.sections[size_t(n)].name);
        m.addItem(1, "Edit section and order...");
        m.addItem(2, "Locate section");
        m.addItem(3, "Loop this section");
        juce::Component::SafePointer<SectionLane> safe(this);
        m.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(this).withMousePosition(),
                        [safe, id](int choice)
                        {
                            if (!safe || safe->index(id) < 0)
                                return;
                            auto r = sectionMarkers::range(safe->session, id);
                            if (choice == 1 && safe->manage)
                                safe->manage(id);
                            if (choice == 2 && safe->seek)
                                safe->seek(r.getStart());
                            if (choice == 3 && safe->loop)
                                safe->loop(r);
                        });
    }
};
} // namespace studio
