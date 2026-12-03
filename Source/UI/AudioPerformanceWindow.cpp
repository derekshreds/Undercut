#include "AudioPerformanceWindow.h"
#include "../Engine/Engine.h"
#include "../Model/PublishFile.h"
#include "Theme.h"

namespace studio
{
using namespace juce;
namespace
{
class PerformancePanel final : public Component, private Timer
{
  public:
    PerformancePanel(Engine &source, std::function<File()> directory)
        : engine(source), reportDirectory(std::move(directory))
    {
        for (auto *button : {&capture, &reset, &save}) addAndMakeVisible(*button);
        capture.primary = true;
        capture.onClick = [this] {
            engine.setAudioPerformanceCapture(!reading.timing.active);
            timerCallback();
        };
        reset.onClick = [this] {
            engine.resetAudioPerformanceCapture();
            timerCallback();
        };
        save.onClick = [this] { saveReport(); };

        const std::array<const char *, 8> captions{"Latest callback", "Mean callback load", "P95 callback load",
            "Peak callback load", "Measured callbacks", "Callbacks over budget", "Driver session xruns", "Driver I/O latency"};
        for (size_t i = 0; i < captions.size(); ++i)
        {
            auto &label = names[i];
            label.setText(captions[i], dontSendNotification);
            label.setColour(Label::textColourId, ui::dim);
            label.setFont(brand::font(13.f));
            addAndMakeVisible(label);
            auto &value = values[i];
            value.setTitle(captions[i]);
            value.setColour(Label::textColourId, ui::text);
            value.setJustificationType(Justification::centredRight);
            value.setFont(brand::font(14.f));
            addAndMakeVisible(value);
        }
        setSize(535, 385);
        timerCallback();
    }

    ~PerformancePanel() override
    {
        stopTimer();
        engine.setAudioPerformanceCapture(false);
    }

    void showCapture(bool visible)
    {
        engine.setAudioPerformanceCapture(visible);
        if (visible)
        {
            timerCallback();
            startTimerHz(5);
        }
        else
            stopTimer();
    }

    void paint(Graphics &g) override
    {
        g.fillAll(ui::bg);
        auto header = getLocalBounds().reduced(17).removeFromTop(63);
        const bool online = reading.deviceName.isNotEmpty();
        ui::label(g, online ? reading.deviceName : String("No audio device open"), header.removeFromTop(27),
                  18.f, ui::text, true);
        if (online)
        {
            const auto details = reading.driverName + juce::String::fromUTF8(u8"  •  ") + String(reading.sampleRate, 0) + juce::String::fromUTF8(u8" Hz  •  ") +
                String(reading.bufferFrames) + juce::String::fromUTF8(u8" frames  •  ") + String(reading.inputChannels) + " in  /  " +
                String(reading.outputChannels) + " out";
            ui::label(g, details, header.removeFromTop(25), 13.f, ui::dim);
        }
        auto body = getLocalBounds().reduced(13).withTrimmedTop(66).withTrimmedBottom(51);
        g.setColour(ui::panel);
        g.fillRoundedRectangle(body.toFloat(), 8.f);
        const auto status = notice.isNotEmpty() ? notice : !reading.timing.active ? "Capture paused"
            : reading.timing.callbacks != 0 ? "Capturing callbacks" : "Waiting for callbacks";
        ui::label(g, status, getLocalBounds().reduced(17, 10).removeFromBottom(17), 12.f, ui::dim);
    }

    void resized() override
    {
        auto rows = getLocalBounds().reduced(20).withTrimmedTop(64).withTrimmedBottom(55);
        for (size_t i = 0; i < names.size(); ++i)
        {
            auto row = rows.removeFromTop(29);
            names[i].setBounds(row.removeFromLeft(187));
            values[i].setBounds(row);
        }
        auto buttons = getLocalBounds().reduced(16, 14).removeFromBottom(52).removeFromTop(28);
        capture.setBounds(buttons.removeFromLeft(146));
        buttons.removeFromLeft(6);
        reset.setBounds(buttons.removeFromLeft(72));
        save.setBounds(buttons.removeFromRight(118));
    }

  private:
    void timerCallback() override
    {
        reading = engine.audioPerformanceReading();
        const auto &timing = reading.timing;
        const bool samples = timing.callbacks != 0;
        const auto data = [&](const String &value) { return samples ? value : juce::String::fromUTF8(u8"—"); };
        const auto percent = [](double load) { return String(100. * load, load < .01 ? 2 : 1) + " %"; };
        const auto show = [&](size_t row, const String &value) {
            values[row].setText(value, dontSendNotification);
        };
        show(0, data(String(timing.latestMs, 3) + " / " + String(timing.latestDeadlineMs, 3) + " ms  (" +
                     String(timing.latestFrames) + " frames)"));
        show(1, data(percent(timing.averageLoad)));
        show(2, data(String(timing.percentile95AboveBoundary ? "At least " : "Up to ") +
                     percent(timing.percentile95Boundary)));
        show(3, data(percent(timing.peakLoad)));
        show(4, String(int64(timing.callbacks)));
        show(5, String(int64(timing.lateCallbacks)));
        values[5].setColour(Label::textColourId, timing.lateCallbacks > 0 ? ui::pink : ui::text);
        show(6, reading.driverXRuns < 0 ? String("Unavailable") : String(reading.driverXRuns));
        show(7, reading.sampleRate > 0. ? String(reading.inputLatencyFrames * 1000. / reading.sampleRate, 2) +
                 " ms in  /  " + String(reading.outputLatencyFrames * 1000. / reading.sampleRate, 2) + " ms out"
                 : String("Unavailable"));
        capture.setButtonText(timing.active ? "Pause capture" : "Start new capture");
        reset.setEnabled(samples);
        repaint();
    }

    void saveReport()
    {
        const auto json = engine.audioPerformanceReading().report();
        const auto folder = reportDirectory();
        if (auto opened = folder.createDirectory(); opened.failed())
        {
            notice = opened.getErrorMessage();
            repaint();
            return;
        }
        chooser = std::make_unique<FileChooser>("Save audio performance report",
            folder.getNonexistentChildFile("Audio performance", ".json"), "*.json");
        chooser->launchAsync(FileBrowserComponent::saveMode | FileBrowserComponent::canSelectFiles,
            [safe = SafePointer<PerformancePanel>(this), json](const FileChooser &picker) {
                if (!safe || picker.getResult() == File{}) return;
                auto target = picker.getResult();
                if (!target.hasFileExtension("json")) target = target.withFileExtension("json");
                TemporaryFile pending(target);
                if (target.exists() || target.isSymbolicLink() ||
                    !pending.getFile().replaceWithText(JSON::toString(json, false, 15) + "\n") ||
                    !publishNewFile(pending.getFile(), target))
                    safe->notice = "Choose a new writable JSON report path.";
                else
                    safe->notice = "Saved " + target.getFileName();
                safe->repaint();
            });
    }

    Engine &engine;
    std::function<File()> reportDirectory;
    AudioPerformanceReading reading;
    String notice;
    std::array<Label, 8> names, values;
    ui::Button capture{"Pause capture"}, reset{"Reset"}, save{"Save report", ui::Icon::save};
    std::unique_ptr<FileChooser> chooser;
};
} // namespace

AudioPerformanceWindow::AudioPerformanceWindow(Engine &engine, Component &owner, std::function<File()> directory)
    : DocumentWindow("Audio performance", ui::panel, closeButton)
{
    setUsingNativeTitleBar(true);
    setContentOwned(new PerformancePanel(engine, std::move(directory)), true);
    centreAroundComponent(&owner, 535, 385);
}

void AudioPerformanceWindow::visibilityChanged()
{
    DocumentWindow::visibilityChanged();
    if (auto *panel = dynamic_cast<PerformancePanel *>(getContentComponent()))
        panel->showCapture(isVisible());
}
} // namespace studio
