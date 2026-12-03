#pragma once
#include "../Engine/CodecPreview.h"
#include "../Engine/RenderAnalysis.h"
#include "../Model/PublishFile.h"
#include "Theme.h"
#include "ReportPlayback.h"
#include "StereoLossTimeline.h"

namespace studio
{
class RenderReportWindow final : public juce::DocumentWindow
{
  public:
    using ReviewExcerpt = std::function<juce::Result(juce::Range<juce::int64>, std::function<bool()>,
                                                      std::function<void(juce::String)>)>;

  private:
    using Compare = std::function<void(const juce::File&, const juce::File&)>;
    class PreviewWork final : public juce::Thread
    {
      public:
        PreviewWork(const RenderReport& source, juce::File destination, int kbps)
            : Thread("Undercut codec preview"), original(source), file(std::move(destination)), nominalKbps(kbps)
        {
        }
        ~PreviewWork() override
        {
            signalThreadShouldExit();
            stopThread(-1);
        }
        void run() override
        {
            result = codecPreview::write(original, file, nominalKbps, receipt,
                [this] { return threadShouldExit(); },
                [this](double value) { progress.store(value, std::memory_order_relaxed); });
            finished.store(true, std::memory_order_release);
        }
        RenderReport original;
        juce::File file;
        int nominalKbps;
        std::atomic<double> progress{0.};
        std::atomic<bool> finished{false};
        juce::Result result = juce::Result::ok();
        codecPreview::Receipt receipt;
    };

    class Panel final : public juce::Component, private juce::Timer
    {
      public:
        Panel(RenderReport r, juce::AudioDeviceManager &devices, std::function<bool()> before,
              std::function<void()> room, Compare openCompare, ReviewExcerpt reviewExcerpt)
            : report(std::move(r)), timeline(report), player(devices), begin(std::move(before)),
              compare(std::move(openCompare)), review(std::move(reviewExcerpt))
        {
            addAndMakeVisible(save);
            addAndMakeVisible(reveal);
            if (codecPreview::available(report))
            {
                addAndMakeVisible(codec);
                codec.setTitle("Create a Vorbis codec preview");
                codec.setTooltip("Encode a separate Ogg file beside this render and check its decoded peaks.");
                codec.onClick = [this] {
                    if (preview) cancelPreview();
                    else chooseCodec();
                };
            }
            if (canListen())
            {
                for (auto *c : std::initializer_list<juce::Component *>{&timeline, &passage, &audition,
                                                                        &repeat, &monitors})
                    addAndMakeVisible(c);
                passage.setTitle("Render review passage");
                passage.setTooltip("Choose a file-relative time range to audition.");
                passage.addItem("Whole file", 1);
                if (report.pcmRailReview && !report.pcmRailReview->hotspots.empty())
                {
                    passage.addSectionHeading("PCM rail runs");
                    for (const auto& run : report.pcmRailReview->hotspots)
                    {
                        const auto start = run.startFrame / report.sampleRate;
                        const auto end = run.endFrame / report.sampleRate;
                        const auto& channel = report.channelMeasurements[size_t(run.channel)];
                        addRange(juce::String(start, 3) + " s    " + channel.abbreviation + " " +
                                     (run.polarity > 0 ? "+" : juce::String::fromUTF8(u8"−")) + " rail   " +
                                     juce::String(run.endFrame - run.startFrame) + " samples",
                                 start, end);
                    }
                }
                if (!report.peakReview.hotspots.empty())
                {
                    passage.addSectionHeading("True-peak hotspots");
                    for (const auto& hot : report.peakReview.hotspots)
                    {
                        const auto at = peakTime(hot);
                        addRange(juce::String(at, 3) + " s    " + peakName(hot) + "   " +
                                     juce::String(hot.dbtp, 2) + " dBTP",
                                 std::max(0., at-.07), std::min(report.duration, at+.07));
                    }
                }
                if (report.stereoImage && !report.stereoImage->passages.empty())
                {
                    passage.addSectionHeading("Mono compatibility");
                    for (const auto& p : report.stereoImage->passages)
                    {
                        const auto start = p.start / report.sampleRate, end = p.end / report.sampleRate;
                        addRange(juce::String(start, 2) + juce::String::fromUTF8(u8"–") + juce::String(end, 2) + " s    " +
                                     (p.bass ? "Bass" : "Full range") + "   " + loss(p.energy), start, end);
                    }
                }
                passage.setSelectedId(ranges.empty() ? 1 : 2, juce::dontSendNotification);
                passage.onChange = [this]
                {
                    selectPassage();
                    if (player.playing())
                        play();
                };
                timeline.onPlay = [this] { audition.onClick(); };
                timeline.onSeek = [this](double seconds)
                {
                    int number = 2;
                    for (const auto& range : ranges)
                    {
                        if (range.contains(seconds))
                        {
                            passage.setSelectedId(number, juce::dontSendNotification);
                            position(seconds);
                            return;
                        }
                        ++number;
                    }
                    cursorStart = seconds;
                    const auto label = "From " + juce::String(seconds, 2) + " s";
                    if (passage.indexOfItemId(cursorId) < 0)
                        passage.addItem(label, cursorId);
                    else
                        passage.changeItemText(cursorId, label);
                    passage.setSelectedId(cursorId, juce::dontSendNotification);
                    position(seconds);
                };
                selectPassage();
                audition.setTitle("Audition selected render passage");
                audition.setTooltip("Play the measured file from the selected passage.");
                audition.onClick = [this]
                {
                    if (player.playing())
                        stopAudition();
                    else
                        play();
                };
                repeat.setTitle("Loop report passage");
                repeat.setTooltip(
                    "Repeat the selected range and its short lead-in while comparing monitor modes.");
                repeat.setClickingTogglesState(true);
                repeat.onClick = [this]
                {
                    repeat.active = repeat.getToggleState();
                    repeat.repaint();
                    if (player.playing())
                        player.setSection(section(player.position()));
                };
                monitors.setTitle("Open control room");
                monitors.onClick = std::move(room);
                if (review)
                {
                    addAndMakeVisible(reviewButton);
                    reviewButton.setTooltip("Open the source frames heard in this passage, including the lead-in and tail.");
                    reviewButton.onClick = [this] { reviewSelection(); };
                }
            }
            save.primary = true;
            save.onClick = [this]
            {
                auto f = report.file.getParentDirectory().getNonexistentChildFile(
                    report.file.getFileNameWithoutExtension() + " measurement", ".txt");
                studio::StagingFile temp(f);
                status = temp.getFile().replaceWithText(report.summary(), false, false, "\n") &&
                                 publishNewFile(temp.getFile(), f)
                             ? "Saved " + f.getFileName()
                             : "Could not save the measurement.";
                repaint();
            };
            reveal.onClick = [this] { report.file.revealToUser(); };
            setSize(canListen() ? 630 : 575,
                    337 + 23 * juce::jmax(0, report.channels - 2) +
                        (report.stereoImage ? 236 : canListen() ? 151 : 25));
        }
        void resized() override
        {
            auto row = getLocalBounds().reduced(18, 15).removeFromBottom(32);
            if (canListen())
            {
                timeline.setBounds(getLocalBounds().reduced(18, 0).withY(getHeight() - 178).withHeight(60));
                auto line = getLocalBounds().reduced(18, 0).withY(getHeight() - 107).withHeight(30);
                monitors.setBounds(line.removeFromRight(103));
                line.removeFromRight(6);
                repeat.setBounds(line.removeFromRight(35));
                line.removeFromRight(5);
                audition.setBounds(line.removeFromRight(91));
                line.removeFromRight(6);
                if (reviewButton.isVisible())
                {
                    reviewButton.setBounds(line.removeFromRight(134));
                    line.removeFromRight(6);
                }
                passage.setBounds(line);
            }
            save.setBounds(row.removeFromRight(110));
            row.removeFromRight(8);
            reveal.setBounds(row.removeFromRight(105));
            if (codec.isVisible())
            {
                row.removeFromRight(8);
                codec.setBounds(row.removeFromRight(125));
            }
        }
        void paint(juce::Graphics &g) override
        {
            using namespace juce;
            g.fillAll(ui::bg);
            auto r = getLocalBounds().reduced(19, 14);
            ui::label(g, report.file.getFileName(), r.removeFromTop(31), 22, ui::text, true);
            ui::label(g,
                      report.format + "    /    " + String(report.sampleRate / 1000., 1) + " kHz    /    " +
                          report.layoutName + "    /    " + String(report.duration, 2) + " s",
                      r.removeFromTop(23), 13, ui::dim);
            r.removeFromTop(13);
            auto row = r.removeFromTop(71);
            auto reading = [](float v) { return std::isfinite(v) ? String(v, 2) : String::fromUTF8("−∞"); };
            auto field = [&](Rectangle<int> area, String label, float value, String unit)
            {
                g.setColour(ui::panel);
                g.fillRoundedRectangle(area.toFloat(), 5);
                area.reduce(11, 5);
                ui::label(g, label, area.removeFromTop(20), 12, ui::dim);
                g.setFont(brand::mono(19));
                g.setColour(ui::text);
                g.drawFittedText(reading(value) + " " + unit, area, Justification::centredLeft, 1, .88f);
            };
            int width = (row.getWidth() - 16) / 3;
            field(row.removeFromLeft(width), "Integrated loudness", report.loudness.integrated, "LUFS");
            row.removeFromLeft(8);
            field(row.removeFromLeft(width),
                  report.duration < 60 ? "Loudness range (short)" : "Loudness range",
                  report.loudness.loudnessRange, "LU");
            row.removeFromLeft(8);
            float high = LoudnessMeter::unavailable;
            for (auto &ch : report.channelMeasurements)
                high = std::max(high, ch.truePeakDbTP);
            field(row, "Maximum true peak", high, "dBTP");
            r.removeFromTop(15);
            ui::label(g, "Channel", r.withHeight(20), 12, ui::quiet);
            ui::label(g, "Sample peak", r.withHeight(20).withTrimmedLeft(128), 12, ui::quiet);
            ui::label(g, "True peak", r.withHeight(20).withTrimmedLeft(295), 12, ui::quiet);
            r.removeFromTop(22);
            for (const auto &ch : report.channelMeasurements)
            {
                auto channel = r.removeFromTop(23);
                ui::label(g, ch.name, channel.withWidth(125), 14, ui::text);
                ui::label(g, reading(ch.samplePeakDbFS) + " dBFS", channel.withTrimmedLeft(128), 14,
                          ui::text);
                ui::label(g, reading(ch.truePeakDbTP) + " dBTP", channel.withTrimmedLeft(295), 14, ui::text);
            }
            ui::label(g,
                      "Max momentary  " + reading(report.loudness.maximumMomentary) +
                          " LUFS     /     Max short-term  " + reading(report.loudness.maximumShortTerm) +
                          " LUFS",
                      r.removeFromTop(26), 12.5f, ui::dim);
            if (report.stereoImage)
            {
                r.removeFromTop(3);
                auto h = r.removeFromTop(24);
                ui::label(g, "Mono compatibility", h, 16, ui::text, true);
                auto figures = r.removeFromTop(28);
                ui::label(g, "Full range   " + loss(report.stereoImage->total[0]),
                          figures.removeFromLeft(209), 14, ui::mint, true);
                ui::label(g, "Bass < 120 Hz   " + loss(report.stereoImage->total[1]), figures, 14, ui::accent,
                          true);
                const auto found = report.stereoImage->count;
                const juce::String msg =
                    found == 0 ? juce::String("No passages reached 6 dB of mono loss.")
                               : juce::String(juce::int64(found)) +
                                     (found == 1 ? juce::String::fromUTF8(u8" passage reached 6 dB of mono loss · ")
                                                 : juce::String::fromUTF8(u8" passages reached 6 dB of mono loss · ")) +
                                     juce::String(int(report.stereoImage->passages.size())) +
                                     " available to audition.";
                ui::label(g, msg, r.removeFromTop(20), 12, ui::dim);
            }
            auto peaks = String(report.peakReview.passages) +
                (report.peakReview.passages == 1 ? " passage above " : " passages above ") +
                String(RenderPeakReview::ceilingDbtp, 1) + " dBTP   /   " +
                String(report.peakReview.fullScaleSamples) +
                (report.peakReview.fullScaleSamples == 1 ? " sample at or beyond full scale"
                                                        : " samples at or beyond full scale");
            if (!canListen() && !report.peakReview.hotspots.empty())
            {
                const auto& strongest = report.peakReview.hotspots.front();
                peaks = "Highest peak   " + String(peakTime(strongest), 3) + " s   /   " + peakName(strongest);
            }
            ui::label(g, peaks, r.removeFromTop(22), 12, ui::dim);
            ui::label(g, report.pcmRailSummary(), r.removeFromTop(22), 12, ui::dim);
            const auto boundary = codec.isVisible() ? codec.getX() : reveal.getX();
            ui::label(g, status, {18, getHeight() - 49, std::min(270, boundary - 22), 36}, 12, ui::quiet);
        }

        void stopAudition()
        {
            if (!preview) stopTimer();
            player.stop();
            audition.setButtonText("Listen");
            audition.glyph = ui::Icon::play;
            audition.active = false;
            audition.repaint();
        }
        void cancelExcerptReview()
        {
            if (!reviewingExcerpt) return;
            reviewingExcerpt = false;
            ++reviewRequest;
            reviewButton.setEnabled(true);
            status.clear();
            repaint();
        }
        void cancelPreview()
        {
            if (!preview) return;
            preview->signalThreadShouldExit();
            codec.setEnabled(false);
            status = "Canceling preview";
            repaint();
        }

      private:
        void chooseCodec()
        {
            juce::PopupMenu menu;
            menu.addSectionHeader("Vorbis preview quality");
            for (int kbps : {128, 192, 320})
                menu.addItem(kbps, juce::String(kbps) + " kbps (VBR quality)");
            menu.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(&codec),
                [safe = juce::Component::SafePointer<Panel>(this)](int kbps) {
                    if (safe && kbps) safe->startCodec(kbps);
                });
        }
        void startCodec(int kbps)
        {
            if (preview || !codecPreview::available(report)) return;
            stopAudition();
            const auto stem = report.file.getFileNameWithoutExtension() + " Vorbis " + juce::String(kbps);
            preview = std::make_unique<PreviewWork>(report,
                report.file.getParentDirectory().getNonexistentChildFile(stem, ".ogg"), kbps);
            if (!preview->startThread())
            {
                preview.reset();
                status = "Could not start the encoder";
                repaint();
                return;
            }
            audition.setEnabled(false);
            codec.setButtonText("Cancel preview");
            status = "Encoding preview";
            repaint();
            startTimerHz(20);
        }
        void updateCodec()
        {
            if (!preview->finished.load(std::memory_order_acquire))
            {
                if (codec.isEnabled())
                {
                    status = "Encoding and checking  " +
                        juce::String(juce::roundToInt(100. * preview->progress.load(std::memory_order_relaxed))) + "%";
                    repaint();
                }
                return;
            }
            auto done = std::move(preview);
            stopTimer();
            audition.setEnabled(true);
            codec.setEnabled(true);
            codec.setButtonText("Codec preview...");
            if (done->result.failed())
            {
                const bool cancelled = done->threadShouldExit();
                status = cancelled ? "Preview canceled" : "Codec preview failed";
                if (!cancelled && isShowing())
                    juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::WarningIcon,
                        "Codec preview", done->result.getErrorMessage());
            }
            else
            {
                status = "Verified Vorbis preview";
                const auto output = done->file;
                const auto summary = done->receipt.summary();
                const auto offerCompare = compare && report.duration >= .4 &&
                    std::isfinite(report.loudness.integrated) && std::isfinite(done->receipt.decoded.loudness.integrated);
                if (isShowing())
                    juce::AlertWindow::showOkCancelBox(juce::MessageBoxIconType::InfoIcon,
                        output.getFileName(), summary, offerCompare ? "Compare A/B" : "Show preview",
                        "Close", this, juce::ModalCallbackFunction::create(
                            [safe = juce::Component::SafePointer<Panel>(this),
                             decoded = std::move(done->receipt.decoded), offerCompare](int selected) {
                                if (!selected || !safe) return;
                                if (!offerCompare)
                                {
                                    decoded.file.revealToUser();
                                    return;
                                }
                                if (codecPreview::unchanged(safe->report) && codecPreview::unchanged(decoded))
                                    safe->compare(safe->report.file, decoded.file);
                                else
                                    juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::WarningIcon,
                                        "Codec preview", "The source or preview changed. Analyze the finished render again.");
                            }));
            }
            repaint();
        }
        bool canListen() const { return report.channels == 1 || report.channels == 2; }
        double peakTime(const RenderPeakPassage& hot) const { return hot.peakEighthFrame / (8.*report.sampleRate); }
        juce::String peakName(const RenderPeakPassage& hot) const
        {
            return report.channelMeasurements[size_t(hot.channel)].abbreviation;
        }
        void addRange(const juce::String& label, double start, double end)
        {
            ranges.emplace_back(start, end);
            passage.addItem(label, int(ranges.size()) + 1);
        }
        static juce::String loss(const stereo::Energy &e)
        {
            const double db = e.foldLossDb();
            if (std::isinf(db))
                return "Full null";
            return std::isfinite(db) ? juce::String(db, 1) + " dB" : juce::String::fromUTF8("—");
        }
        static constexpr int cursorId = 1001;
        double cursorStart = 0, selectedStart = 0, selectedEnd = 0, listenStart = 0;
        void selectPassage()
        {
            cancelExcerptReview();
            selectedStart = 0;
            selectedEnd = report.duration;
            const int i = passage.getSelectedId() - 2;
            if (juce::isPositiveAndBelow(i, int(ranges.size())))
            {
                const auto& range = ranges[size_t(i)];
                selectedStart = range.getStart();
                selectedEnd = range.getEnd();
            }
            else if (passage.getSelectedId() == cursorId)
            {
                selectedStart = std::min(cursorStart, std::max(0., report.duration - .05));
                selectedEnd = std::min(report.duration, selectedStart + 3.);
            }
            listenStart = selectedStart;
            timeline.select(selectedStart, selectedEnd);
            timeline.setCursor(selectedStart);
        }
        void position(double seconds)
        {
            selectPassage();
            listenStart = juce::jlimit(selectedStart, selectedEnd, seconds);
            timeline.setCursor(seconds);
            if (player.playing())
            {
                player.setSection(section(seconds));
            }
        }
        reference::Section section(double cursor) const
        {
            const auto start = std::max(0., selectedStart - .35),
                       end = std::min(report.duration, selectedEnd + .35);
            return {start, end, juce::jlimit(start, end, cursor), repeat.getToggleState()};
        }
        void reviewSelection()
        {
            if (!review || reviewingExcerpt) return;
            const auto span = section(selectedStart);
            const auto frame = [&](double seconds) {
                return juce::jlimit(juce::int64(0), report.frames, juce::int64(std::llround(seconds * report.sampleRate)));
            };
            const juce::Range<juce::int64> frames{frame(span.start), frame(span.end)};
            if (frames.isEmpty()) return;
            stopAudition();
            reviewingExcerpt = true;
            reviewButton.setEnabled(false);
            status = juce::String::fromUTF8(u8"Checking the measured source…");
            repaint();
            auto safe = SafePointer<Panel>(this);
            auto current = [safe, request = ++reviewRequest] {
                return safe && safe->isShowing() && safe->reviewingExcerpt && safe->reviewRequest == request;
            };
            auto done = [safe, current](juce::String issue) {
                if (!current()) return;
                safe->cancelExcerptReview();
                safe->status = issue.isEmpty() ? "Opened the measured excerpt." : std::move(issue);
                safe->repaint();
            };
            if (auto result = review(frames, current, done); result.failed())
                done(result.getErrorMessage());
        }
        void play()
        {
            if (preview) return;
            stopAudition();
            if (!begin())
                return;
            if (report.file.getSize() != report.fileBytes ||
                report.file.getLastModificationTime().toMilliseconds() != report.modifiedMillis)
            {
                status = "File changed. Measure it again.";
                repaint();
                return;
            }
            if (auto r = player.start(report, section(listenStart - .35)); r.failed())
            {
                status = r.getErrorMessage();
                repaint();
                return;
            }
            status = "Auditioning the encoded file";
            audition.setButtonText("Stop");
            audition.glyph = ui::Icon::stop;
            audition.active = true;
            audition.repaint();
            repaint();
            startTimerHz(30);
        }
        void timerCallback() override
        {
            if (preview)
            {
                updateCodec();
                return;
            }
            timeline.setCursor(player.position());
            if (!player.playing())
            {
                const bool failed = player.failed();
                stopAudition();
                status =
                    failed ? "The audition stopped. Check the source and output device." : juce::String{};
                repaint();
            }
        }
        RenderReport report;
        StereoLossTimeline timeline;
        ReportPlayback player;
        std::function<bool()> begin;
        Compare compare;
        ReviewExcerpt review;
        bool reviewingExcerpt = false;
        unsigned reviewRequest = 0;
        std::unique_ptr<PreviewWork> preview;
        std::vector<juce::Range<double>> ranges;

        juce::ComboBox passage;
        ui::Button audition{"Listen", ui::Icon::play}, monitors{"Monitors", ui::Icon::speaker},
            repeat{"", ui::Icon::loop}, reviewButton{"Review excerpt"};
        juce::String status;
        ui::Button save{"Save report", ui::Icon::save}, reveal{"Show audio", ui::Icon::folder},
            codec{"Codec preview..."};
    };

  public:
    RenderReportWindow(RenderReport report, juce::Component &parent, juce::AudioDeviceManager &device,
                       std::function<bool()> before, std::function<void()> room, Compare compare = {},
                       ReviewExcerpt review = {})
        : DocumentWindow(review ? "Original take quality" : "Render analysis", ui::bg, closeButton)
    {
        setUsingNativeTitleBar(true);
        setContentOwned(new Panel(std::move(report), device, std::move(before), std::move(room), std::move(compare),
                                  std::move(review)), true);
        centreAroundComponent(&parent, getWidth(), getHeight());
        setVisible(true);
    }
    void stopAudition()
    {
        if (auto *panel = dynamic_cast<Panel *>(getContentComponent()))
            panel->stopAudition();
    }
    void closeButtonPressed() override
    {
        stopAudition();
        if (auto* panel = dynamic_cast<Panel*>(getContentComponent()))
        {
            panel->cancelPreview();
            panel->cancelExcerptReview();
        }
        setVisible(false);
    }
};
} // namespace studio
