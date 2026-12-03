#pragma once

#include "../Model/Timeline.h"
#include "ArrangementGraphics.h"
#include "MeterGrid.h"
#include <cmath>

namespace studio
{
class TimelineRuler final : public juce::Component, public juce::TooltipClient
{
public:
    static constexpr int barHeight = 22, rangeHeight = 12, height = barHeight + 2 * rangeHeight;

    explicit TimelineRuler(Session& s) : session(s),map(s)
    {
        setTitle("Bar ruler and range markers");
        setWantsKeyboardFocus(true);
    }
    std::function<void(double)> onSeek;
    std::function<void(float, double, float)> onZoom;
    std::function<bool()> canEditRange;
    std::function<void(bool, std::optional<juce::Range<double>>)> onPreview;
    std::function<void()> onCommit;
    void setMap(const ConductorMap& m)
    {
        map = m;
        if (isRange(mode) && !rangeIsCurrent()) cancelRangeDrag();
        repaint();
    }
    void setView(double pixels, double scrollPixels, double length)
    {
        scale = pixels; scroll = scrollPixels; extent = length; repaint();
    }
    void setHead(double beat)
    {
        if (head == beat) return;
        auto px = [&](double b) { return juce::roundToInt(juce::jlimit(-8.f, getWidth() + 8.f, xFor(b))); };
        const int old = px(head); head = beat;
        repaint(old - 6, 0, 13, barHeight);
        repaint(px(head) - 6, 0, 13, barHeight);
    }

    static juce::Colour rangeColour(bool loop)
    {
        return loop ? juce::Colour(0xff6bd3bf) : juce::Colour(0xffb5a8fa);
    }

    void paint(juce::Graphics& g) override
    {
        using namespace juce;
        using namespace arrangementGraphics;
        g.fillAll(Colour(0xff1a1d24));
        const double from=juce::jmax(0.,beatAt(0)),to=beatAt(float(getWidth()));
        int lastLabel=-150;
        meterGrid::pulses(map,from,to,scale,[&](double b,int bar,int pulse,double unit,double cell){
            const int x=roundToInt(xFor(b));const bool downbeat=pulse==0;
            g.setColour(downbeat?dim:Colour(0xff676c79));g.drawVerticalLine(x,float(barHeight-(downbeat?7:3)),float(barHeight));
            const int width=session.timeInSeconds?78:downbeat?32:46;
            if((downbeat||unit*scale>width+7) && x>=lastLabel+4){
                auto stamp=session.timeInSeconds?timeline::elapsed(b,map):downbeat?String(bar+1).paddedLeft('0',2):String(bar+1)+"."+String(pulse+1);
                metric(g,stamp,{x+5,0,width+10,barHeight-2},downbeat?12.6f:10.6f,downbeat?text:dim);lastLabel=x+width;}
            ignoreUnused(cell);
        });
        double tick=session.tripletGrid?1./3.:.5;while(tick*scale>28.)tick*=.5;
        meterGrid::subdivisions(map,from,to,tick,scale,[&](double b){const auto m=map.meterAt(b);auto phase=(b-map.barStart(map.barAt(b)))*m.denominator/4.;if(std::abs(phase-std::round(phase))<1.e-6)return;
            const auto x=roundToInt(xFor(b));g.setColour(Colour(0xff505662));g.drawVerticalLine(x,barHeight-3.f,float(barHeight));
            if(scale>480. && std::abs((b-map.barStart(map.barAt(b)))/(tick*8.)-std::round((b-map.barStart(map.barAt(b)))/(tick*8.)))<1.e-6)
                metric(g,session.timeInSeconds?timeline::elapsed(b,map):timeline::musicalPosition(b,map),{x+4,0,roundToInt(tick*scale*8)-5,barHeight-1},10.4f,dim);
        });
        for (bool loop : {false, true}) paintRange(g, loop);
        const auto x = xFor(head);
        if (x >= -5 && x <= getWidth() + 5)
        {
            g.setColour(Colour(0xffe7e3fc));
            Path p; p.startNewSubPath(x - 4, 0); p.lineTo(x + 4, 0); p.lineTo(x + 4, 5);
            p.lineTo(x, 9); p.lineTo(x - 4, 5); p.closeSubPath(); g.fillPath(p);
            g.drawLine(x, 7, x, float(barHeight), 1.f);
        }
        if (dragging && isRange(mode))
        {
            const auto info = rangeInfo(mode);
            const int w = jmin(getWidth() - 8, jmax(138, int(info.length() * 7.4f + 12)));
            Rectangle<int> bubble(jlimit(2, jmax(2, getWidth() - w - 3), roundToInt(lastX - w * .5f)), 1, w, barHeight - 2);
            g.setColour(Colour(0xff272b36)); g.fillRoundedRectangle(bubble.toFloat(), 3);
            g.setColour(rangeColour(isLoop(mode)).withAlpha(.8f)); g.drawRoundedRectangle(bubble.toFloat().reduced(.5f), 3, 1);
            metric(g, info, bubble.reduced(4, 0), 11.f, text, Justification::centred);
        }
    }
    void mouseDown(const juce::MouseEvent& e) override
    {
        grabKeyboardFocus();
        cancelRangeDrag();
        mode = pick(e.position); dragging = changed = false;
        anchorX = lastX = e.position.x; anchorBeat = beatAt(anchorX); originalScale = scale;
        if (e.mods.isPopupMenu())
        {
            if (e.y >= barHeight) menu(e.y >= barHeight + rangeHeight);
            mode = Mode::none;
            return;
        }
        if (isRange(mode))
        {
            if (canEditRange && !canEditRange())
            {
                mode = Mode::none;
                return;
            }
            const bool loop = isLoop(mode);
            original = timeline::bounds(session, loop,map);
            originalStart = proposedStart = loop ? session.loopStart : session.songStart;
            originalEnd = proposedEnd = loop ? session.loopEnd : session.songEnd;
            project = session.folder;
            manifest = session.manifestName;
            originalExtent = map.barStart(juce::jmax(1, session.bars));
        }
    }
    void mouseDrag(const juce::MouseEvent& e) override
    {
        if (mode == Mode::none) return;
        if (isRange(mode) && !rangeIsCurrent())
        {
            cancelRangeDrag();
            return;
        }
        auto dx = e.position.x - anchorX;
        auto dy = float(e.getDistanceFromDragStartY());
        if (!dragging)
        {
            if ((isRange(mode) ? std::abs(dx) : juce::jmax(std::abs(dx), std::abs(dy))) < 4.f) return;
            dragging = true;
            if (mode == Mode::bar) mode = std::abs(dy) >= std::abs(dx) ? Mode::zoom : Mode::scrub;
        }
        lastX = e.position.x;
        if (mode == Mode::zoom && onZoom)
        {
            onZoom(float(originalScale * std::pow(2., dy / 76.)), anchorBeat, anchorX);
            setMouseCursor(juce::MouseCursor::UpDownResizeCursor);
        }
        else if (mode == Mode::scrub && onSeek) onSeek(juce::jlimit(0., extent, beatAt(lastX)));
        else if (isRange(mode)) moveRange(double(dx) / originalScale, e.mods.isAltDown());
        repaint();
    }
    void mouseUp(const juce::MouseEvent& e) override
    {
        if (isRange(mode) && !rangeIsCurrent())
        {
            cancelRangeDrag();
            setCursorFor(e.position);
            return;
        }
        if ((mode == Mode::bar || mode == Mode::loopBody) && !dragging && !e.mods.isPopupMenu() && onSeek)
            onSeek(juce::jlimit(0., extent, anchorBeat));
        const bool commit = changed;
        if (commit) setRange(isLoop(mode), proposedStart, proposedEnd);
        mode = Mode::none; dragging = changed = false;
        if (commit && onCommit) onCommit();
        setCursorFor(e.position); repaint();
    }
    void mouseMove(const juce::MouseEvent& e) override { setCursorFor(e.position); }
    bool keyPressed(const juce::KeyPress& k) override
    {
        return k.getKeyCode() == juce::KeyPress::escapeKey && cancelRangeDrag();
    }
    bool cancelRangeDrag()
    {
        if (!isRange(mode)) return false;
        const bool loop = isLoop(mode), hadDrag = dragging, hadPreview = changed;
        mode = Mode::none; dragging = changed = false;
        if (hadPreview && onPreview) onPreview(loop, std::nullopt);
        repaint();
        return hadDrag;
    }
    juce::String getTooltip() override
    {
        const auto pos = getMouseXYRelative().toFloat();
        const auto part = pick(pos);
        if (!isRange(part)) return "Click to seek. Drag down to zoom in, up to zoom out, or horizontally to scrub.";
        return rangeInfo(part) + (part == Mode::loopBody ? ". Drag to move the loop." : ". Drag the marker.")
             + " Option/Alt bypasses snapping.";
    }

private:
    enum class Mode { none, bar, scrub, zoom, songIn, songOut, loopIn, loopOut, loopBody };
    Session& session;
    ConductorMap map;
    double scale = 24, scroll = 0, extent = 32, head = 0;
    Mode mode = Mode::none;
    float anchorX = 0, lastX = 0;
    double anchorBeat = 0, originalScale = 24, originalStart = 0, originalEnd = -1;
    double originalExtent = 32, proposedStart = 0, proposedEnd = -1;
    juce::Range<double> original;
    juce::File project;
    juce::String manifest;
    bool dragging = false, changed = false;
    static bool isRange(Mode m) { return m >= Mode::songIn; }
    static bool isLoop(Mode m) { return m == Mode::loopIn || m == Mode::loopOut || m == Mode::loopBody; }
    bool rangeIsCurrent() const
    {
        const bool loop = isLoop(mode);
        return (!canEditRange || canEditRange()) && project == session.folder && manifest == session.manifestName
            && originalStart == (loop ? session.loopStart : session.songStart)
            && originalEnd == (loop ? session.loopEnd : session.songEnd)
            && originalExtent == map.barStart(juce::jmax(1, session.bars))
            && original == timeline::bounds(session, loop, map);
    }
    juce::Range<double> displayedRange(bool loop) const
    {
        if (changed && loop == isLoop(mode)) return timeline::bounds(proposedStart, proposedEnd, originalExtent);
        return timeline::bounds(session, loop, map);
    }
    float xFor(double beat) const { return float(beat * scale - scroll); }
    double beatAt(float x) const { return (scroll + x) / scale; }
    juce::String exact(double beat)const
    {
        auto s = juce::String(beat, 5).trimCharactersAtEnd("0").trimCharactersAtEnd(".");
        return timeline::musicalPosition(beat,map)+" ("+s + (s == "1" ? " beat)" : " beats)");
    }
    juce::String rangeInfo(Mode m) const
    {
        const auto r = displayedRange(isLoop(m));
        if (m == Mode::loopBody) return "Loop  " + exact(r.getStart()) + "  -  " + exact(r.getEnd());
        if (m == Mode::loopIn) return "Loop in  " + exact(r.getStart());
        if (m == Mode::loopOut) return "Loop out  " + exact(r.getEnd());
        if (m == Mode::songIn) return "Song start  " + exact(r.getStart());
        return "Song end  " + exact(r.getEnd());
    }
    Mode pick(juce::Point<float> p) const
    {
        if (p.y < barHeight) return Mode::bar;
        const bool loop = p.y >= barHeight + rangeHeight;
        const auto r = displayedRange(loop);
        const float left = xFor(r.getStart()), right = xFor(r.getEnd());
        const bool nearLeft = left >= -.5f && left <= getWidth() && p.x >= left - 4 && p.x <= left + 10;
        const bool nearRight = right >= 0 && right <= getWidth() + .5f && p.x >= right - 10 && p.x <= right + 4;
        if (nearLeft && (!nearRight || p.x < (left + right) * .5f)) return loop ? Mode::loopIn : Mode::songIn;
        if (nearRight) return loop ? Mode::loopOut : Mode::songOut;
        if (loop && p.x >= left && p.x <= right) return Mode::loopBody;
        return Mode::bar;
    }
    void setCursorFor(juce::Point<float> p)
    {
        const auto hit = pick(p);
        setMouseCursor(hit == Mode::loopBody ? juce::MouseCursor::DraggingHandCursor :
                      isRange(hit) ? juce::MouseCursor::LeftRightResizeCursor : juce::MouseCursor::NormalCursor);
    }
    void paintRange(juce::Graphics& g, bool loop) const
    {
        const int y = barHeight + (loop ? rangeHeight : 0);
        const auto range = displayedRange(loop);
        const float left = xFor(range.getStart()), right = xFor(range.getEnd());
        const auto c = rangeColour(loop);
        g.setColour(juce::Colour(0xff13161c)); g.fillRect(0, y, getWidth(), rangeHeight);
        const float a = juce::jlimit(0.f, float(getWidth()), left), b = juce::jlimit(0.f, float(getWidth()), right);
        if (b > a)
        {
            g.setColour(c.withAlpha(loop ? (session.loopEnabled ? .28f : .14f) : .13f)); g.fillRect(a, float(y + 1), b - a, float(rangeHeight - 2));
            g.setColour(c.withAlpha(loop ? (session.loopEnabled ? .8f : .5f) : .55f)); g.drawLine(a, y + rangeHeight - 1.f, b, y + rangeHeight - 1.f, 1.f);
        }
        auto cap = [&](float x, bool start)
        {
            if (x < -.5f || x > float(getWidth()) + .5f) return;
            const float direction = start ? 1.f : -1.f;
            const float w = juce::jlimit(2.f, 8.f, (right - left) * .48f);
            juce::Path p; p.startNewSubPath(x, float(y + 1)); p.lineTo(x + direction * w, float(y + 1));
            p.lineTo(x + direction * w, y + 4.f); p.lineTo(x + direction * 2.f, y + rangeHeight - 1.f);
            p.lineTo(x, y + rangeHeight - 1.f); p.closeSubPath(); g.setColour(c);g.fillPath(p);
        };
        cap(left, true); cap(right, false);
    }
    void setRange(bool loop, double start, double end)
    {
        if (loop) { session.loopStart = start; session.loopEnd = end; }
        else { session.songStart = start; session.songEnd = end; }
    }
    void moveRange(double delta, bool bypass)
    {
        const bool loop = isLoop(mode);
        const auto bounded = [&](double value, double low, double high)
        {
            high = juce::jmax(low, high);
            return meterGrid::snapWithin(session,map,value,low,high,bypass);
        };
        double start = originalStart, end = originalEnd;
        constexpr double minLength = 1. / 960.;
        if (mode == Mode::loopBody)
        {
            start = bounded(original.getStart() + delta, 0., extent - original.getLength());
            end = start + original.getLength();
            if (std::abs(end - extent) < 1.e-8 && originalEnd < 0) end = -1;
        }
        else if (mode == Mode::songIn || mode == Mode::loopIn)
            start = bounded(original.getStart() + delta, 0., original.getEnd() - minLength);
        else
        {
            end = bounded(original.getEnd() + delta, original.getStart() + minLength, extent);
            if (std::abs(end - extent) < 1.e-8) end = -1;
        }
        if (start == proposedStart && end == proposedEnd) return;
        proposedStart = start;
        proposedEnd = end;
        changed = start != originalStart || end != originalEnd;
        if (onPreview) onPreview(loop, timeline::bounds(start, end, originalExtent));
    }
    void menu(bool loop)
    {
        if (canEditRange && !canEditRange()) return;
        juce::PopupMenu m; m.addItem(1, loop ? "Reset loop to full arrangement" : "Reset song range to full arrangement");
        m.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(this).withMousePosition(), [safe = SafePointer<TimelineRuler>(this), file = sessionFile(session), loop](int choice)
        {
            if (!safe || choice != 1 || sessionFile(safe->session) != file || (safe->canEditRange && !safe->canEditRange())) return;
            safe->cancelRangeDrag();
            if ((loop ? safe->session.loopStart : safe->session.songStart) == 0 && (loop ? safe->session.loopEnd : safe->session.songEnd) == -1) return;
            safe->setRange(loop, 0, -1); if (safe->onCommit) safe->onCommit(); safe->repaint();
        });
    }
};
}
