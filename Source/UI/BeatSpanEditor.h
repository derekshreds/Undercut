#pragma once
#include "Theme.h"
#include <cmath>
#include <optional>

namespace studio
{
// The count measures intervals across the complete reference, with a boundary at each end.
class BeatSpanEditor final : public juce::Component
{
  public:
    BeatSpanEditor(int currentCount, int detectedCount, double originalBeats, double pulseStep,
                   double sourceSeconds, std::function<void(int)> setCount,
                   std::function<void()> startReference, std::function<bool()> isPlaying,
                   std::function<double()> playPosition)
        : step(pulseStep), duration(sourceSeconds), original(originalBeats), change(std::move(setCount)),
          listen(std::move(startReference)), running(std::move(isPlaying)), position(std::move(playPosition))
    {
        using namespace juce;
        setTitle("Beat span editor");
        setOpaque(true);
        for (Component *c :
             std::initializer_list<Component *>{&mode, &estimate, &count, &tap, &play, &save, &cancel, &hint})
            addAndMakeVisible(c);
        mode.setTitle("Beat span mode");
        mode.addItem("Current clip section", 1);
        mode.addItem("Counted performance", 2);
        mode.setSelectedId(currentCount > 0 ? 2 : 1, dontSendNotification);
        mode.onChange = [this] { refresh(); };
        estimate.setTitle("Use detected pulse count");
        estimate.setEnabled(detectedCount >= 2);
        estimate.setButtonText(detectedCount >= 2 ? "Use " + String(detectedCount) + " detected"
                                                  : "No estimate");
        estimate.setTooltip("Use the pulse count estimated from the reference onsets.");
        estimate.onClick = [this, detectedCount] {
            if (detectedCount < 2)
                return;
            taps.clear();
            mode.setSelectedId(2, dontSendNotification);
            count.setText(String(detectedCount), false);
            refresh();
        };

        count.setTitle("Number of pulse intervals");
        count.setInputRestrictions(5, "0123456789");
        count.setSelectAllWhenFocused(true);
        count.setText(String(currentCount > 0 ? currentCount : jlimit(2, 32768, roundToInt(original / step))),
                      false);
        count.onTextChange = [this] {
            taps.clear();
            refresh();
        };
        count.onReturnKey = [this] { submit(); };
        count.onEscapeKey = [this] { close(); };
        tap.setTitle("Tap to measure pulse count");
        tap.setTooltip(
            "Tap to the reference at least three times. Pulse count is estimated over its full duration.");
        play.setTitle("Play reference for counting");
        tap.onClick = [this] { measure(); };
        play.onClick = [this] {
            listen();
            taps.clear();
            refresh();
        };
        save.setTitle("Preview beat span");
        save.primary = true;
        save.onClick = [this] { submit(); };
        cancel.setTitle("Cancel beat span");
        cancel.onClick = [this] { close(); };
        hint.setTitle("Span estimate");
        hint.setFont(brand::font(13));
        hint.setColour(Label::textColourId, ui::dim);
        hint.setInterceptsMouseClicks(false, false);
        setSize(318, 222);
        refresh();
    }
    void paint(juce::Graphics &g) override
    {
        g.fillAll(juce::Colour(0xff20272c));
        ui::label(g, "Fit performance span", {4, 2, getWidth() - 8, 26}, 19, ui::text, true);
        ui::label(g, "Pulse intervals in this clip", {4, 71, getWidth() - 8, 17}, 13, ui::dim);
    }
    void resized() override
    {
        auto area = getLocalBounds().reduced(4, 0);
        auto modeRow = area.withY(34).withHeight(29);
        estimate.setBounds(modeRow.removeFromRight(110));
        modeRow.removeFromRight(5);
        mode.setBounds(modeRow);
        auto row = area.withY(92).withHeight(29);
        count.setBounds(row.removeFromLeft(78));
        row.removeFromLeft(5);
        tap.setBounds(row.removeFromLeft(120));
        row.removeFromLeft(5);
        play.setBounds(row);
        hint.setBounds(area.withY(128).withHeight(46));
        auto buttons = area.withY(184).withHeight(31);
        save.setBounds(buttons.removeFromRight(122));
        buttons.removeFromRight(6);
        cancel.setBounds(buttons.removeFromRight(67));
    }

  private:
    juce::ComboBox mode;
    juce::TextEditor count;
    ui::Button estimate{"Use estimate"}, tap{"Tap pulse"}, play{"Play", ui::Icon::play}, save{"Preview"},
        cancel{"Cancel"};
    juce::Label hint;
    double step, duration, original;
    std::function<void(int)> change;
    std::function<void()> listen;
    std::function<bool()> running;
    std::function<double()> position;
    std::vector<double> taps;
    bool fromDevice = false;
    std::optional<int> countValue() const
    {
        const auto text = count.getText().trim();
        const auto n = text.getIntValue();
        if (text.isEmpty() || !text.containsOnly("0123456789") || n < 2 || n > 32768)
            return {};
        return n;
    }
    void refresh()
    {
        using namespace juce;
        const bool counted = mode.getSelectedId() == 2;
        count.setEnabled(counted);
        tap.setEnabled(counted);
        play.setEnabled(counted);
        auto n = countValue();
        save.setEnabled(!counted || n.has_value());
        String text;
        if (!counted)
            text = "Keep the clip's current start and end positions.";
        else if (!n)
            text = "Enter 2 to 32,768 pulse intervals.";
        else if (!taps.empty() && taps.size() < 3)
            text = "Keep tapping at the performance pulse.";
        else
            text = String(*n * step, 2) + " quarter notes   /   " + String(*n * step * 60. / duration, 2) +
                   " BPM average\nReference length " + String(duration, 3) + " s";
        hint.setText(text, dontSendNotification);
        play.setButtonText(running() ? "Stop" : "Play");
        play.glyph = running() ? ui::Icon::stop : ui::Icon::play;
    }
    void measure()
    {
        using namespace juce;
        const bool device = running();
        const double now = device ? position() : Time::getMillisecondCounterHiRes() * .001;
        if (taps.empty() || device != fromDevice || now <= taps.back() || now - taps.back() > 15. * step + 1.)
            taps.clear();
        fromDevice = device;
        if (!taps.empty() && now - taps.back() < .05)
            return;
        if (taps.size() == 9)
            taps.erase(taps.begin());
        taps.push_back(now);
        if (taps.size() >= 3)
        {
            std::vector<double> gaps;
            for (size_t i = 1; i < taps.size(); ++i)
                gaps.push_back(taps[i] - taps[i - 1]);
            std::sort(gaps.begin(), gaps.end());
            const auto middle = gaps.size() / 2;
            const double period = gaps.size() % 2 ? gaps[middle] : .5 * (gaps[middle - 1] + gaps[middle]);
            count.setText(String(jlimit(2, 32768, roundToInt(duration / period))), false);
        }
        refresh();
    }
    void submit()
    {
        if (!save.isEnabled())
            return;
        const int n = mode.getSelectedId() == 1 ? 0 : countValue().value_or(0);
        if (change)
            change(n);
        close();
    }
    void close()
    {
        if (auto *box = findParentComponentOfClass<juce::CallOutBox>())
            box->dismiss();
    }
};
} // namespace studio
