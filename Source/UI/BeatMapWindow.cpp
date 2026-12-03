#include "BeatMapWindow.h"
#include "../Model/AudioQuantize.h"
#include "../Model/AutomationText.h"
#include "../Model/Groove.h"
#include "../Model/MidiNoteName.h"
#include "../Model/Timeline.h"
#include "ArrangementGraphics.h"
#include "BeatReferencePlayer.h"
#include "BeatSpanEditor.h"
#include "Theme.h"
#include <atomic>
#include <cmath>
#include <juce_audio_utils/juce_audio_utils.h>
#include <memory>

namespace studio
{
using namespace juce;
namespace
{
const Colour detected(0xff5ed9b9), manual(0xfff2b27d), inferred(0xffa19db9), boundary(0xff8db9ef);
Colour colourOf(const beatmap::Marker &m)
{
    if (m.origin == beatmap::Origin::manual)
        return manual;
    if (m.origin == beatmap::Origin::boundary)
        return boundary;
    if (m.origin == beatmap::Origin::inferred)
        return inferred;
    return detected;
}
String kindOf(const beatmap::Marker &m)
{
    switch (m.origin)
    {
    case beatmap::Origin::boundary:
        return "Boundary";
    case beatmap::Origin::manual:
        return "Manual";
    case beatmap::Origin::detected:
        return "Detected";
    default:
        return "Inferred";
    }
}
String decimal(double x, int precision = 3)
{
    return String(x, precision).trimCharactersAtEnd("0").trimCharactersAtEnd(".");
}
struct PreviewFile
{
    File wav = File::getSpecialLocation(File::tempDirectory)
                   .getChildFile("Undercut-beat-reference-" + Uuid().toString() + ".wav");
    std::atomic_bool complete{false};
    String error;
    ~PreviewFile()
    {
        wav.deleteFile();
    }
};
struct ScanJob
{
    std::atomic_bool cancelled{false}, complete{false};
    beatmap::Analysis analysis;
    String error;
};
bool same(const beatmap::Marker &a, const beatmap::Marker &b)
{
    return a.beat == b.beat && a.seconds == b.seconds && a.enabled == b.enabled && a.origin == b.origin &&
           a.confidence == b.confidence && a.candidate == b.candidate;
}
} // namespace
class BeatMapPanel final : public Component, private ListBoxModel, private ChangeListener, private Timer
{
  public:
    BeatMapPanel(const Session &s, int tr, int ci, AudioDeviceManager &manager,
                 BeatMapWindow::Render makeRender, BeatMapWindow::Apply publish, BeatMapWindow::Begin start,
                 BeatMapWindow::Quantize previewWarp, BeatMapWindow::Capture captureGroove,
                 std::optional<BeatMapWindow::TriggerTarget> triggerTarget)
        : source(std::make_shared<const Session>(s)), map(s), track(tr), clip(ci), player(manager),
          render(std::move(makeRender)), apply(std::move(publish)), begin(std::move(start)),
          quantize(std::move(previewWarp)), capture(std::move(captureGroove)), trigger(std::move(triggerTarget)),
          wave(192, formats, waveCache)
    {
        setTitle("Beat mapping desk");
        setOpaque(true);
        setWantsKeyboardFocus(true);
        formats.registerBasicFormats();
        wave.addChangeListener(this);
        for (Component *c : std::initializer_list<Component *>{
                 &pulse, &play,    &tap,    &click, &snap,   &previous, &next,       &enabled,
                 &time,  &beat,    &set,    &undo,  &redo,   &reset,    &cancel,     &accept,
                 &table, &zoomOut, &zoomIn, &fit,   &scroll, &span,     &spanSummary})
            addAndMakeVisible(c);
        configure(span, "Fit performance span");
        span.setTooltip("Keep this clip section or count musical pulses across its original duration.");
        span.onClick = [this] { openSpan(); };
        spanSummary.setTitle("Beat mapping timing preview");
        spanSummary.setFont(brand::font(12.5f));
        spanSummary.setBorderSize({});
        spanSummary.setColour(Label::textColourId, ui::dim);
        spanSummary.setInterceptsMouseClicks(false, false);
        pulse.setTitle("Pulse interval in quarter notes");
        pulse.addItem("1/16 note", 1);
        pulse.addItem("1/8 note", 2);
        pulse.addItem("Quarter note", 3);
        pulse.addItem("Half note", 4);
        pulse.addItem("Whole note", 5);
        pulse.addItem("1/8 triplet",6);pulse.addItem("1/4 triplet",7);pulse.addItem("1/16 triplet",8);
        pulse.setSelectedId(3, dontSendNotification);
        if (capture)
        {
            setTitle("Capture audio groove");
            pulse.setSelectedId(1, dontSendNotification);
            span.setVisible(false);
        }
        if (trigger)
        {
            setTitle("Audio hits to MIDI");
            pulse.setVisible(false);
            span.setVisible(false);
            beat.setReadOnly(true);
        }
        if(quantize)
        {
            setTitle("Audio timing quantize");
            addAndMakeVisible(grooveBox);addAndMakeVisible(strength);
            grooveBox.setTitle("Audio timing target");
            grooveBox.addItem("Straight grid",1);
            for(size_t i=0;i<s.grooves.size();++i)grooveBox.addItem(s.grooves[i].name,int(i)+2);
            grooveBox.setSelectedId(1,dontSendNotification);
            grooveBox.onChange=[this] {
                if(const auto* pattern=selectedGroove())
                {
                    const std::array<double,8> choices {.25,.5,1.,2.,4.,1./3.,2./3.,1./6.};
                    auto pos=std::find_if(choices.begin(),choices.end(),[&](double value){return std::abs(value-pattern->step)<1.e-9;});
                    pulse.setTextWhenNothingSelected(String(pattern->step,3)+" beats");
                    pulse.setSelectedId(pos==choices.end()?0:int(pos-choices.begin())+1,dontSendNotification);
                }
                else pulse.setSelectedId(lastStraightPulse,dontSendNotification);
                if(ready && std::abs(analysis.step-selectedStep())<1.e-9)updateFit();else startScan();
            };
            strength.setTitle("Audio quantize strength");strength.setRange(0,100,1);
            strength.setSliderStyle(Slider::LinearHorizontal);strength.setTextBoxStyle(Slider::TextBoxRight,false,57,23);
            strength.setTextValueSuffix("%");strength.setValue(100,dontSendNotification);
            strength.onValueChange=[this]{if(ready && !scanning)updateFit();};
        }
        for (auto *e : {&time, &beat})
        {
            e->setSelectAllWhenFocused(true);
            e->setJustification(Justification::centredLeft);
            e->onReturnKey = [this] { setTyped(); };
        }
        time.setTitle("Marker time in seconds");
        time.setTooltip("Elapsed seconds from the reference clip's start.");
        beat.setTitle("Marker musical position");
        beat.setTooltip("One-based bar.beat.tick, using this project's time signatures.");
        configure(play, "Play reference");
        configure(tap, "Tap next beat");
        configure(click, "Audition beat clicks");
        configure(snap, "Snap marker to transient");
        configure(previous, "Previous marker");
        configure(next, "Next marker");
        configure(enabled, "Enable selected beat marker");
        configure(set, "Set marker position");
        configure(undo, "Undo beat-map edit");
        configure(redo, "Redo beat-map edit");
        configure(reset, "Reset beat markers");
        configure(cancel, "Cancel beat mapping");
        configure(accept, capture ? "Save captured audio groove" : quantize ? "Preview quantized audio" : "Apply beat map");
        if (capture)
        {
            accept.setButtonText(juce::String::fromUTF8(u8"Save groove…"));
            accept.setTooltip("Store timing and relative attack strength from one or two bars in the project Groove menu.");
        }
        if(quantize){accept.setButtonText("Preview warp");accept.setTooltip("Audition this timing proposal and adjust its anchors before applying it to the track.");}
        if (trigger)
        {
            configure(accept, "Create MIDI triggers");
            accept.setButtonText(String::fromUTF8(u8"Create MIDI…"));
            configure(tap, "Add hit at the cursor");
            tap.setButtonText("Add hit");
            configure(enabled, "Include selected hit");
            configure(click, "Audition the selected hits as clicks");
        }
        configure(zoomIn, "Zoom in on waveform");
        configure(zoomOut, "Zoom out of waveform");
        configure(fit, "Fit waveform");
        for (auto *toggle : {&click, &snap, &enabled})
            toggle->setClickingTogglesState(true);
        snap.setToggleState(true, dontSendNotification);
        snap.active = true;
        accept.primary = true;
        click.setTooltip(trigger ? "Hear the included hits as clicks alongside the source." :
                                   "Hear the enabled beat markers alongside the local reference.");
        snap.setTooltip("Snap marker drags to nearby detected transients. Hold Alt / Option to drag freely.");
        tap.setTooltip(trigger ? "Add a hit at the current reference time (T)." :
                                "Use the current reference time for the next selected interior pulse (T).");
        play.onClick = [this] { togglePlay(); };
        tap.onClick = [this] { tapNext(); };
        click.onClick = [this] {
            click.active = click.getToggleState();
            sendGuide();
        };
        snap.onClick = [this] { snap.active = snap.getToggleState(); };
        previous.onClick = [this] { select(selected - 1, true); };
        next.onClick = [this] { select(selected + 1, true); };
        enabled.onClick = [this] { toggleMarker(); };
        set.onClick = [this] { setTyped(); };
        undo.onClick = [this] { history(false); };
        redo.onClick = [this] { history(true); };
        reset.onClick = [this] { restore(); };
        cancel.onClick = [this] {
            if (onDismiss)
                onDismiss();
        };
        accept.onClick = [this] { publishMap(); };
        zoomIn.onClick = [this] { zoom(viewSpan / 1.7); };
        zoomOut.onClick = [this] { zoom(viewSpan * 1.7); };
        fit.onClick = [this] { zoom(duration()); };
        pulse.onChange = [this] { if(!selectedGroove())lastStraightPulse=pulse.getSelectedId();startScan(); };
        scroll.onChange = [this](double x) {
            first = x;
            repaint(waveBox);
        };
        table.setTitle(trigger ? "Reviewed audio hits" : "Beat markers");
        table.setModel(this);
        table.setRowHeight(28);
        table.setOutlineThickness(0);
        table.setColour(ListBox::backgroundColourId, ui::bg);
        if (isPositiveAndBelow(track, int(s.tracks.size())) &&
            isPositiveAndBelow(clip, int(s.tracks[size_t(track)].clips.size())))
        {
            const auto &c = s.tracks[size_t(track)].clips[size_t(clip)];
            referenceName = c.name;
            channelName = s.tracks[size_t(track)].name;
            sourceLength = c.length;
            sourceDuration = map.secondsBetween(c.beat, c.beat + c.length);
            viewSpan = sourceDuration;
        }
        spanSummary.setText("Beat mapping   /   " + channelName, dontSendNotification);
        setSize(970, 604);
        controls();
        startTimerHz(24);
    }
    ~BeatMapPanel() override
    {
        stopTimer();
        if (spanCallout)
            spanCallout->dismiss();
        if (job)
            job->cancelled.store(true);
        player.stop();
        wave.removeChangeListener(this);
        wave.clear();
        table.setModel(nullptr);
    }
    std::function<void()> onDismiss;
    void startWork()
    {
        startScan();
        if (!render)
        {
            setStatus("The reference renderer is unavailable.");
            return;
        }
        auto cache = media;
        render(cache->wav, [cache](String error) {
            cache->error = std::move(error);
            cache->complete.store(true, std::memory_order_release);
        });
    }
    void closeDesk()
    {
        if (closed) return;
        closed = true;
        stopTimer();
        if (spanCallout)
            spanCallout->dismiss();
        if (job)
            job->cancelled.store(true);
        player.unload();
        wave.clear();
        media.reset();
    }
    void stopPreview()
    {
        player.stop();
        play.setButtonText("Play");
        play.glyph = ui::Icon::play;
        play.active = false;
        play.repaint();
    }
    void resized() override
    {
        const bool compact = getWidth() < 790;
        auto all = getLocalBounds().reduced(compact ? 12 : 18, 10);
        auto title = all.removeFromTop(39);
        cancel.setBounds(title.removeFromRight(71).reduced(0, 4));
        title.removeFromRight(5);
        accept.setBounds(title.removeFromRight(117).reduced(0, 4));
        spanSummary.setBounds(17, 29, accept.getX() - 23, 17);
        all.removeFromTop(10);
        auto tools = all.removeFromTop(31);
        play.setBounds(tools.removeFromLeft(77));
        tools.removeFromLeft(4);
        tap.setBounds(tools.removeFromLeft(86));
        tools.removeFromLeft(4);
        click.setBounds(tools.removeFromLeft(60));
        tools.removeFromLeft(9);
        if (pulse.isVisible())
        {
            pulse.setBounds(tools.removeFromLeft(compact ? 103 : 120));
            tools.removeFromLeft(5);
        }
        snap.setBounds(tools.removeFromLeft(68));
        fit.setBounds(tools.removeFromRight(35));
        zoomIn.setBounds(tools.removeFromRight(28));
        zoomOut.setBounds(tools.removeFromRight(28));
        tools.removeFromLeft(5);
        if (span.isVisible()) span.setBounds(tools.removeFromLeft(jmin(104, tools.getWidth() - 4)));
        all.removeFromTop(10);
        if(quantize)
        {
            auto row=all.removeFromTop(29);
            grooveCaption=row.removeFromLeft(52);
            grooveBox.setBounds(row.removeFromLeft(jmin(214,getWidth()/4)));
            row.removeFromLeft(13);strengthCaption=row.removeFromLeft(64);
            strength.setBounds(row.removeFromLeft(jmin(260,row.getWidth())));all.removeFromTop(6);
        }
        const int waveHeight =
            jmin(jlimit(80, 240, roundToInt(all.getHeight() * .45)), jmax(76, all.getHeight() - 224));
        waveBox = all.removeFromTop(waveHeight);
        scroll.setBounds(all.removeFromTop(8));
        all.removeFromTop(7);
        footer = all.removeFromBottom(37);
        all.removeFromBottom(4);
        inspector = all.removeFromRight(compact ? 208 : 248);
        all.removeFromRight(9);
        tableHead = all.removeFromTop(23);
        table.setBounds(all);
        auto panel = inspector.reduced(12, 7);
        auto titleRow = panel.removeFromTop(25);
        next.setBounds(titleRow.removeFromRight(26));
        titleRow.removeFromRight(3);
        previous.setBounds(titleRow.removeFromRight(26));
        panel.removeFromTop(7);
        auto labelField = [&](Component &field) {
            panel.removeFromTop(16);
            field.setBounds(panel.removeFromTop(25));
            panel.removeFromTop(4);
        };
        labelField(time);
        labelField(beat);
        auto row = panel.removeFromTop(26);
        set.setBounds(row.removeFromRight(62));
        enabled.setBounds(row.removeFromLeft(jmin(98, row.getWidth() - 3)));
        auto actions = footer.reduced(0, 4);
        reset.setBounds(actions.removeFromRight(69));
        actions.removeFromRight(4);
        redo.setBounds(actions.removeFromRight(54));
        actions.removeFromRight(3);
        undo.setBounds(actions.removeFromRight(56));
        syncScroll();
    }
    void paint(Graphics &g) override
    {
        using namespace arrangementGraphics;
        g.fillAll(ui::bg);
        const auto width = accept.getX() - 20;
        ui::label(g, referenceName.isEmpty() ? String("Beat mapping") : referenceName, {17, 4, width, 28}, 22,
                  ui::text, true);

        g.setColour(Colour(0xff1a1e26));
        g.fillRoundedRectangle(waveBox.toFloat(), 5.f);
        g.fillRoundedRectangle(inspector.toFloat(), 4.f);
        paintWave(g);
        g.setColour(Colour(0xff262a33));
        g.fillRect(tableHead);
        auto header = tableHead.reduced(8, 0);
        metric(g, "Position", header.removeFromLeft(tableHead.getWidth() / 4), 11.4f, ui::dim);
        metric(g, "Source", header.removeFromLeft(tableHead.getWidth() / 4), 11.4f, ui::dim);
        metric(g, "Time (s)", header.removeFromLeft(tableHead.getWidth() / 4), 11.4f, ui::dim);
        if (!trigger) metric(g, "Offset", header, 11.4f, ui::dim);
        auto r = inspector.reduced(12, 7);
        ui::label(g,
                  ready && validIndex(selected) ? String("Marker ") + String(selected + 1) : String("Marker"),
                  r.removeFromTop(25).withTrimmedRight(56), 16.f, ui::text, true);
        ui::label(g, "Clip time (seconds)", time.getBounds().translated(0, -17).withHeight(17), 12.f, ui::dim);
        ui::label(g, "Bar.beat.tick", beat.getBounds().translated(0, -17).withHeight(17), 12.f, ui::dim);
        if(quantize)
        {
            ui::label(g,"Target",grooveCaption,12.f,ui::dim,true);
            ui::label(g,"Strength",strengthCaption,12.f,ui::dim,true);
        }
        auto info = footer.withTrimmedRight(200);
        if (status.isNotEmpty() || mediaError.isNotEmpty())
            ui::label(g, mediaError.isNotEmpty() ? mediaError : status, info, 12.5f, ui::dim);
        else if (trigger && fitted)
            ui::label(g, String(attackCount) + " selected hits ready for MIDI.", info, 13.f, detected);
        else if (capture && fitted)
            ui::label(g, String(attackCount) + " reviewed attacks. Choose bars to save.", info, 13.f, detected);
        else if(fitted && quantize)
        {
            ui::label(g,"Marker deviation from target",info.withHeight(16),11.5f,ui::dim);
            metric(g,decimal(quantized.beforeRmsMs,1)+juce::String::fromUTF8(u8" ms  →  ")+decimal(quantized.afterRmsMs,1)+" ms    /    "+String(quantized.used)+" hits",info.withTrimmedTop(14),13.7f,detected);
        }
        else if (fitted && fitResult.used == 0)
            ui::label(g, "Uniform fit from the two clip boundaries.", info, 13.f, detected);
        else if (fitted)
        {
            ui::label(g, "Timing error (RMS)", info.withHeight(16), 11.5f, ui::dim);
            metric(g,
                   "Original " + decimal(fitResult.originalRmsMs, 1) + " ms    /    Mapped " +
                       decimal(fitResult.rmsMs, 1) + " ms    /    " + String(fitResult.used) + " anchors",
                   info.withTrimmedTop(14), 13.7f, detected);
        }
    }

  private:
    std::shared_ptr<const Session> source;
    ConductorMap map;
    int track, clip;
    std::shared_ptr<PreviewFile> media = std::make_shared<PreviewFile>();
    BeatReferencePlayer player;
    BeatMapWindow::Render render;
    BeatMapWindow::Apply apply;
    BeatMapWindow::Begin begin;
    BeatMapWindow::Quantize quantize;
    BeatMapWindow::Capture capture;
    std::optional<BeatMapWindow::TriggerTarget> trigger;
    audioquant::Proposal quantized;
    int attackCount = 0;
    ComboBox grooveBox;
    int lastStraightPulse=3;
    Slider strength;
    Rectangle<int> grooveCaption,strengthCaption;
    const GrooveTemplate* selectedGroove() const
    {
        const int i=grooveBox.getSelectedId()-2;
        return quantize && isPositiveAndBelow(i,int(source->grooves.size()))?&source->grooves[size_t(i)]:nullptr;
    }
    AudioFormatManager formats;
    AudioThumbnailCache waveCache{6};
    AudioThumbnail wave;
    struct HScroll : ScrollBar, private ScrollBar::Listener
    {
        HScroll() : ScrollBar(false)
        {
            addListener(this);
        }
        ~HScroll() override
        {
            removeListener(this);
        }
        std::function<void(double)> onChange;
        void scrollBarMoved(ScrollBar *, double x) override
        {
            if (onChange)
                onChange(x);
        }
    } scroll;
    ComboBox pulse;
    ui::Button span{"Fit span..."};
    Label spanSummary;
    Component::SafePointer<CallOutBox> spanCallout;
    ui::Button play{"Play", ui::Icon::play}, tap{"Tap next"}, click{"Click"}, snap{"Snap"}, previous{"<"},
        next{">"}, enabled{"Enabled"}, set{"Set"}, undo{"Undo"}, redo{"Redo"}, reset{"Reset"}, cancel{"Cancel"},
        accept{"Apply map"}, zoomOut{"", ui::Icon::minus}, zoomIn{"", ui::Icon::add}, fit{"Fit"};
    TextEditor time, beat;
    ListBox table;
    Rectangle<int> waveBox, inspector, footer, tableHead;
    String referenceName, channelName, status, mediaError;
    beatmap::Analysis analysis;
    beatmap::Fit fitResult;
    std::vector<beatmap::Marker> initial;
    struct Delta
    {
        int i;
        beatmap::Marker before, after;
    };
    using Edit = std::vector<Delta>;
    std::vector<Edit> back, forward;
    std::vector<std::vector<beatmap::Marker>> hitBack, hitForward;
    ThreadPool scanPool{1};
    std::shared_ptr<ScanJob> job;
    bool mediaHandled = false;
    int selected = -1, dragIndex = -1;
    double sourceLength = 0., sourceDuration = 0.;
    double cursor = 0, first = 0, viewSpan = 1, dragTime = 0;
    bool ready = false, fitted = false, audioReady = false, closed = false, scanning = false;
    static void configure(Button &b, const String &title)
    {
        b.setTitle(title);
        b.setTooltip(title);
    }
    bool validIndex(int i) const
    {
        return isPositiveAndBelow(i, int(analysis.markers.size()));
    }
    bool interior(int i) const
    {
        return trigger ? validIndex(i) : i > 0 && i + 1 < int(analysis.markers.size());
    }
    double duration() const
    {
        return ready ? analysis.duration : jmax(.001, viewSpan);
    }
    Rectangle<int> plot() const
    {
        return waveBox.reduced(8, 0).withTrimmedTop(25).withTrimmedBottom(23);
    }
    float x(double sec) const
    {
        return float(plot().getX() + (sec - first) * plot().getWidth() / jmax(.000001, viewSpan));
    }
    double at(float px) const
    {
        return jlimit(0., duration(), first + (px - plot().getX()) * viewSpan / jmax(1, plot().getWidth()));
    }
    void setStatus(String msg)
    {
        status = std::move(msg);
        repaint();
    }
    void syncScroll()
    {
        scroll.setRangeLimits(0., duration());
        scroll.setCurrentRange(first, viewSpan, dontSendNotification);
    }
    void zoom(double width)
    {
        const auto d = duration();
        const auto centre = cursor >= first && cursor <= first + viewSpan ? cursor : first + viewSpan * .5;
        viewSpan = jlimit(std::min(.1, d), d, width);
        first = jlimit(0., std::max(0., d - viewSpan), centre - viewSpan * .5);
        syncScroll();
        controls();
        repaint();
    }
    void openSpan()
    {
        if (!span.isEnabled() || scanning || closed)
            return;
        if (spanCallout)
            spanCallout->dismiss();
        auto safe = SafePointer<BeatMapPanel>(this);
        auto editor = std::make_unique<BeatSpanEditor>(
            analysis.intervals, analysis.estimatedIntervals, sourceLength, selectedStep(), sourceDuration,
            [safe](int count) {
                if (safe && count != safe->analysis.intervals)
                    safe->startScan(count);
            },
            [safe] {
                if (safe)
                    safe->togglePlay();
            },
            [safe] { return safe && safe->player.playing(); },
            [safe] { return safe ? safe->player.position() : 0.; });
        spanCallout = &CallOutBox::launchAsynchronously(std::move(editor),
                                                        getLocalArea(&span, span.getLocalBounds()), this);
        spanCallout->setDismissalMouseClicksAreAlwaysConsumed(true);
    }
    void updateSpanSummary()
    {
        if (trigger)
        {
            spanSummary.setText("Audio hits to MIDI   /   " + channelName, dontSendNotification);
            return;
        }
        const bool counted = ready && analysis.intervals > 0;
        span.active = counted;
        span.setButtonText(counted ? "Count: " + String(analysis.intervals) : "Fit span...");
        if (capture)
        {
            const auto caption = "Capture audio groove   /   " + channelName;
            spanSummary.setText(caption, dontSendNotification);
            spanSummary.setDescription(caption);
            return;
        }
        if(quantize)
        {
            const auto name=selectedGroove()?selectedGroove()->name:String("Straight grid");
            const auto caption="Quantize audio   /   "+name+(ready?"   /   "+String(analysis.beats.getLength(),2)+" beats":String{});
            spanSummary.setText(caption,dontSendNotification);spanSummary.setDescription(caption);return;
        }
        auto caption = "Beat mapping   /   " + channelName;
        auto description = caption;
        if (counted)
        {
            String extent = timeline::musicalPosition(analysis.beats.getStart(), map) + String::fromUTF8("–") +
                            timeline::musicalPosition(analysis.beats.getEnd(), map);
            if (fitted)
            {
                const double shift = fitResult.downstreamShiftSeconds;
                String delta = (shift > 0 ? String("+") : String{}) + decimal(shift, 3) + " s";
                caption =
                    extent + "   /   " + decimal(fitResult.meanBpm, 2) + " BPM avg   /   Later beats " + delta;
                description = "Target " + extent + ", " + decimal(analysis.beats.getLength(), 4) +
                              " quarter notes. Average " + decimal(fitResult.meanBpm, 2) + " BPM. ";
                description += std::abs(shift) < .0005
                                   ? "Later score positions retain their elapsed time."
                                   : "Later score positions play " + String(std::abs(shift), 3) + " seconds " +
                                         (shift < 0 ? "earlier." : "later.");
            }
            else
                caption = extent + "   /   " + decimal(analysis.beats.getLength(), 4) + " quarter notes";
        }
        spanSummary.setColour(Label::textColourId, counted ? detected : ui::dim);
        spanSummary.setText(caption, dontSendNotification);
        spanSummary.setDescription(description);
        spanSummary.setTooltip(description);
    }
    double selectedStep() const
    {
        if(const auto* g=selectedGroove())return g->step;
        static constexpr double steps[] = {.25, .5, 1., 2., 4., 1./3., 2./3., 1./6.};
        return steps[jlimit(0, 7, pulse.getSelectedId() - 1)];
    }
    void startScan(std::optional<int> spanChoice = {})
    {
        if (closed)
            return;
        if (job)
            job->cancelled.store(true);
        // Enqueued work is discarded cheaply when a new interval is requested.
        job = std::make_shared<ScanJob>();
        const auto task = job;
        const double step = selectedStep();
        scanning = true;
        dragIndex = -1;
        stopPreview();
        setStatus("Analyzing reference onsets...");
        controls();
        // A count change aligns the cached source onsets; only a subdivision change needs a fresh scan.
        const int count = spanChoice.value_or(ready ? analysis.intervals : 0);
        if (spanChoice && ready)
            task->analysis = analysis;
        scanPool.addJob(
            [task, model = source, tr = track, ci = clip, step, count, reuse = bool(spanChoice) && ready,
             targetGrid = bool(quantize) || bool(capture), hits = bool(trigger)] {
                auto cancelled = [task] { return task->cancelled.load(); };
                if (cancelled())
                    return;
                auto result = hits ? beatmap::analyseTriggers(*model, tr, ci, task->analysis, cancelled) :
                                    reuse ? beatmap::setBeatCount(*model, task->analysis, count, cancelled)
                                    : beatmap::analyse(*model, tr, ci, step, count, task->analysis, cancelled,targetGrid);
                task->error = result.getErrorMessage();
                task->complete.store(true, std::memory_order_release);
            });
    }
    void collectWork()
    {
        if (!mediaHandled && media->complete.load(std::memory_order_acquire))
        {
            mediaHandled = true;
            mediaError = media->error;
            if (mediaError.isEmpty())
            {
                auto result = player.load(media->wav);
                if (result.wasOk())
                {
                    audioReady = true;
                    wave.setSource(new FileInputSource(media->wav));
                    sendGuide();
                }
                else
                    mediaError = result.getErrorMessage();
            }
            controls();
            repaint();
        }
        if (!job || !job->complete.load(std::memory_order_acquire))
            return;
        auto finished = std::move(job);
        scanning = false;
        if (finished->error.isNotEmpty())
        {
            setStatus(finished->error);
            if (ready)
            {
                int k = 0;
                for (double value : {.25, .5, 1., 2., 4.})
                {
                    ++k;
                    if (value == analysis.step)
                        pulse.setSelectedId(k, dontSendNotification);
                }
            }
            controls();
            return;
        }
        analysis = std::move(finished->analysis);
        ready = true;
        initial = analysis.markers;
        back.clear();
        forward.clear();
        hitBack.clear();
        hitForward.clear();
        first = 0;
        viewSpan = analysis.duration;
        cursor = 0;
        selected = trigger ? (analysis.markers.empty() ? -1 : 0) : analysis.markers.size() > 2 ? 1 : 0;
        syncScroll();
        table.updateContent();
        select(selected, false);
        updateFit();
    }
    void sendGuide()
    {
        if (!audioReady || !ready)
            return;
        std::vector<double> ticks;
        for (const auto &mark : analysis.markers)
            if (mark.enabled)
                ticks.push_back(mark.seconds);
        player.setGuide(std::move(ticks), click.getToggleState());
    }
    void updateFit()
    {
        if (trigger)
        {
            attackCount = int(std::count_if(analysis.markers.begin(), analysis.markers.end(), [](const auto& hit) {
                return hit.enabled;
            }));
            fitted = attackCount > 0;
            status = fitted ? String{} : "Include an attack or add a hit at the waveform cursor.";
            updateSpanSummary();
            sendGuide();
            controls();
            table.updateContent();
            table.repaint();
            repaint();
            return;
        }
        std::vector<groove::AudioPulse> reviewed;
        const auto r = capture ? groove::reviewedAudioPulses(*source, analysis, reviewed)
                      : quantize ? audioquant::propose(*source, analysis, strength.getValue() * .01, selectedGroove(), quantized)
                                 : beatmap::preview(*source, analysis, fitResult);
        attackCount = int(reviewed.size());
        fitted = r.wasOk();
        updateSpanSummary();
        status = fitted ? String{} : r.getErrorMessage();
        sendGuide();
        controls();
        table.updateContent();
        table.repaint();
        repaint();
    }
    void controls()
    {
        bool live = ready && !scanning && !closed, canMove = live && interior(selected);
        span.setEnabled(!capture && !scanning && !closed && sourceLength > 0. && sourceDuration > 0.);
        play.setEnabled(audioReady && !closed);
        tap.setEnabled(trigger ? live : canMove && audioReady);
        click.setEnabled(audioReady && !closed);
        enabled.setEnabled(canMove);
        set.setEnabled(canMove);
        time.setEnabled(canMove);
        beat.setEnabled(canMove && !trigger);
        bool isOn = validIndex(selected) && analysis.markers[size_t(selected)].enabled;
        enabled.setToggleState(isOn, dontSendNotification);
        enabled.active = isOn;
        previous.setEnabled(live && selected > 0);
        next.setEnabled(live && selected + 1 < int(analysis.markers.size()));
        undo.setEnabled(live && (trigger ? !hitBack.empty() : !back.empty()));
        redo.setEnabled(live && (trigger ? !hitForward.empty() : !forward.empty()));
        reset.setEnabled(live && !std::equal(initial.begin(), initial.end(), analysis.markers.begin(), analysis.markers.end(), same));
        accept.setEnabled(live && fitted && (bool(trigger) || bool(capture) || bool(apply) || bool(quantize)));
        if(quantize){pulse.setEnabled(!selectedGroove());strength.setEnabled(live);grooveBox.setEnabled(live);}
        table.setEnabled(live);
        zoomIn.setEnabled(live && viewSpan > .1);
        zoomOut.setEnabled(live && viewSpan < duration());
        fit.setEnabled(live);
    }
    void select(int index, bool moveCursor)
    {
        if (!validIndex(index))
            return;
        selected = index;
        const auto &m = analysis.markers[size_t(index)];
        time.setText(decimal(m.seconds, 6), false);
        beat.setText(timeline::musicalPosition(m.beat, map), false);
        if (table.getSelectedRow() != index)
            table.selectRow(index);
        table.scrollToEnsureRowIsOnscreen(index);
        if (moveCursor)
        {
            cursor = m.seconds;
            if (audioReady)
                player.seek(cursor);
            if (cursor < first || cursor > first + viewSpan)
            {
                first = jlimit(0., jmax(0., duration() - viewSpan), cursor - viewSpan * .5);
                syncScroll();
            }
        }
        controls();
        table.repaint();
        repaint();
    }
    void change(int i, const beatmap::Marker &old)
    {
        if (!same(old, analysis.markers[size_t(i)]))
        {
            if (trigger)
            {
                auto before = analysis.markers;
                before[size_t(i)] = old;
                rememberHits(std::move(before));
            }
            else
            {
                back.push_back({{i, old, analysis.markers[size_t(i)]}});
                if (back.size() > 64) back.erase(back.begin());
                forward.clear();
            }
        }
        select(i, false);
        updateFit();
    }
    void move(int i, double seconds, double projectBeat)
    {
        if (!interior(i) || scanning)
            return;
        auto before = analysis.markers[size_t(i)];
        auto r = trigger ? beatmap::setTriggerMarker(*source, analysis, i, seconds)
                         : beatmap::setMarker(analysis, i, seconds, projectBeat);
        if (r.failed())
        {
            setStatus(r.getErrorMessage());
            return;
        }
        change(i, before);
    }
    void setTyped()
    {
        if (!interior(selected))
            return;
        auto seconds = automation::quantity(time.getText());
        if (trigger)
        {
            if (!seconds || seconds->unit.isNotEmpty()) { setStatus("Enter the hit time in seconds from the source start."); return; }
            const auto& hit = analysis.markers[size_t(selected)];
            const auto at = time.getText().trim() == decimal(hit.seconds, 6) ? hit.seconds : seconds->value;
            if (at != hit.seconds) move(selected, at, hit.beat);
            return;
        }
        auto musical = timeline::parseMusicalPosition(beat.getText(), map);
        if (!seconds || seconds->unit.isNotEmpty() || !musical)
        {
            setStatus("Enter numeric seconds and a valid bar.beat.tick position.");
            return;
        }
        const auto &m = analysis.markers[size_t(selected)];
        double atSeconds = time.getText().trim() == decimal(m.seconds, 6) ? m.seconds : seconds->value;
        double atBeat = beat.getText().trim() == timeline::musicalPosition(m.beat, map) ? m.beat : *musical;
        move(selected, atSeconds, atBeat);
    }
    void toggleMarker()
    {
        if (!interior(selected))
            return;
        const auto old = analysis.markers[size_t(selected)];
        if (!trigger && !old.enabled)
        {
            auto r = beatmap::setMarker(analysis, selected, old.seconds, old.beat);
            if (r.failed())
            {
                controls();
                setStatus(r.getErrorMessage());
                return;
            }
            analysis.markers[size_t(selected)] = old;
        }
        analysis.markers[size_t(selected)].enabled = !old.enabled;
        change(selected, old);
    }
    void tapNext()
    {
        if (trigger)
        {
            if (!ready || scanning || closed) return;
            auto before = analysis.markers;
            int inserted = -1;
            const auto at = player.playing() ? player.position() : cursor;
            if (auto result = beatmap::addTriggerMarker(*source, analysis, at, inserted); result.failed())
            {
                setStatus(result.getErrorMessage());
                return;
            }
            rememberHits(std::move(before));
            table.updateContent();
            select(inserted, false);
            updateFit();
            return;
        }
        if (!audioReady || !ready || !interior(selected) || scanning)
            return;
        const auto t = player.playing() ? player.position() : cursor;
        const int i = selected;
        const auto before = analysis.markers[size_t(i)];
        auto result = beatmap::setMarker(analysis, i, t, before.beat);
        if (result.failed())
        {
            setStatus(result.getErrorMessage());
            return;
        }
        change(i, before);
        if (interior(i + 1))
            select(i + 1, false);
    }
    void history(bool redoEdit)
    {
        if (trigger)
        {
            auto& from = redoEdit ? hitForward : hitBack;
            auto& to = redoEdit ? hitBack : hitForward;
            if (!ready || scanning || from.empty()) return;
            to.push_back(std::move(analysis.markers));
            analysis.markers = std::move(from.back());
            from.pop_back();
            refreshHitSelection();
            return;
        }
        auto &from = redoEdit ? forward : back;
        auto &to = redoEdit ? back : forward;
        if (from.empty() || !ready || scanning)
            return;
        auto action = std::move(from.back());
        from.pop_back();
        for (auto &item : action)
            analysis.markers[size_t(item.i)] = redoEdit ? item.after : item.before;
        const int i = action.front().i;
        to.push_back(std::move(action));
        select(i, false);
        updateFit();
    }
    void restore()
    {
        if (!ready || scanning)
            return;
        if (trigger)
        {
            if (std::equal(initial.begin(), initial.end(), analysis.markers.begin(), analysis.markers.end(), same)) return;
            rememberHits(std::move(analysis.markers));
            analysis.markers = initial;
            refreshHitSelection();
            return;
        }
        Edit edits;
        for (size_t i = 0; i < initial.size(); ++i)
            if (!same(initial[i], analysis.markers[i]))
                edits.push_back({int(i), analysis.markers[i], initial[i]});
        if (edits.empty())
            return;
        analysis.markers = initial;
        back.push_back(std::move(edits));
        if (back.size() > 64)
            back.erase(back.begin());
        forward.clear();
        select(selected, false);
        updateFit();
    }
    void publishMap()
    {
        if (!ready || scanning || !fitted || (!apply && !quantize && !capture && !trigger))
            return;
        stopPreview();
        if (trigger) { openTriggerDialog(); return; }
        if (capture) { openCapture(); return; }
        auto safe = SafePointer<BeatMapPanel>(this);
        auto publish = apply;
        auto r = quantize ? quantize(analysis,quantized.clip) : publish(analysis);
        if (!safe)
            return;
        if (r.failed())
        {
            setStatus(r.getErrorMessage());
            return;
        }
        if (onDismiss)
            onDismiss();
    }
    void rememberHits(std::vector<beatmap::Marker> before)
    {
        hitBack.push_back(std::move(before));
        if (hitBack.size() > 32) hitBack.erase(hitBack.begin());
        hitForward.clear();
    }
    void refreshHitSelection()
    {
        table.updateContent();
        if (analysis.markers.empty())
        {
            selected = -1;
            time.clear(); beat.clear();
        }
        else select(jlimit(0, int(analysis.markers.size()) - 1, selected), false);
        updateFit();
    }
    void openTriggerDialog()
    {
        const auto names = trigger->trackNames;
        if (names.isEmpty()) { setStatus("Choose a project with a MIDI destination for these hits."); return; }
        auto* form = new AlertWindow("Create MIDI triggers", "Choose the instrument track, note and gate for the selected hits.",
                                     MessageBoxIconType::NoIcon, this);
        form->addComboBox("track", names, "Destination");
        form->getComboBoxComponent("track")->setSelectedId(jlimit(0, names.size() - 1, trigger->selectedTrack) + 1, dontSendNotification);
        form->addTextEditor("name", referenceName.isNotEmpty() ? referenceName + " triggers" : "Audio triggers", "Clip name");
        form->addTextEditor("note", "36", "MIDI note or pitch, e.g. C2");
        form->addTextEditor("gate", "90", "Gate in milliseconds");
        form->addButton("Create MIDI", 1, KeyPress(KeyPress::returnKey));
        form->addButton("Cancel", 0, KeyPress(KeyPress::escapeKey));
        form->enterModalState(true, ModalCallbackFunction::create(
            [safe = SafePointer<BeatMapPanel>(this), dialog = SafePointer<AlertWindow>(form)](int accepted) {
                if (!accepted || !safe || !dialog || safe->closed || safe->scanning || !safe->fitted || !safe->trigger) return;
                const int track = dialog->getComboBoxComponent("track")->getSelectedId() - 1;
                if (!isPositiveAndBelow(track, safe->trigger->trackIds.size())) { safe->setStatus("Choose a MIDI destination."); return; }
                const auto raw = dialog->getTextEditorContents("note").trim();
                auto note = parseMidiNoteName(raw);
                if (!note && raw.isNotEmpty() && raw.length() <= 3 && raw.containsOnly("0123456789") &&
                    isPositiveAndBelow(raw.getIntValue(), 128)) note = raw.getIntValue();
                const auto gate = automation::quantity(dialog->getTextEditorContents("gate"));
                if (!note || !gate || (gate->unit.isNotEmpty() && gate->unit != "ms"))
                {
                    safe->setStatus("Enter a MIDI note and a gate in milliseconds.");
                    return;
                }
                beatmap::TriggerOptions options{safe->trigger->trackIds[track], dialog->getTextEditorContents("name").trim(),
                                                *note, gate->value};
                auto result = safe->trigger->create(safe->analysis, options);
                if (!safe) return;
                if (result.failed()) safe->setStatus(result.getErrorMessage());
                else if (safe->onDismiss) safe->onDismiss();
            }), true);
    }
    void openCapture()
    {
        const auto firstBar = std::max(0, map.barAt(analysis.sourceBeats.getStart())) + 1;
        auto *form = new AlertWindow("Save audio groove", "Choose one or two project bars from the reviewed clip.",
                                     MessageBoxIconType::NoIcon, this);
        form->addTextEditor("name", referenceName.isEmpty() ? String("Audio groove") : referenceName + " groove", "Name");
        form->addTextEditor("first", String(firstBar), "First bar");
        form->addComboBox("bars", {"One bar", "Two bars"}, "Length");
        form->getComboBoxComponent("bars")->setSelectedId(1, dontSendNotification);
        form->addButton("Save groove", 1, KeyPress(KeyPress::returnKey));
        form->addButton("Cancel", 0, KeyPress(KeyPress::escapeKey));
        form->enterModalState(true, ModalCallbackFunction::create(
            [safe = SafePointer<BeatMapPanel>(this), dialog = SafePointer<AlertWindow>(form)](int accepted) {
                if (!accepted || !safe || !dialog || safe->closed || safe->scanning || !safe->fitted) return;
                const auto text = dialog->getTextEditorContents("first").trim();
                if (text.isEmpty() || text.length() > 5 || !text.containsOnly("0123456789") || text.getIntValue() < 1)
                {
                    safe->setStatus("Enter a valid one-based bar number.");
                    return;
                }
                const int first = text.getIntValue() - 1, bars = dialog->getComboBoxComponent("bars")->getSelectedId();
                const auto result = safe->capture(safe->analysis, first, bars, dialog->getTextEditorContents("name"));
                if (!safe) return;
                if (result.failed()) safe->setStatus(result.getErrorMessage());
                else if (safe->onDismiss) safe->onDismiss();
            }), true);
    }
    void togglePlay()
    {
        if (player.playing())
        {
            cursor = player.position();
            stopPreview();
            return;
        }
        if (!audioReady || closed)
            return;
        if (begin && !begin())
        {
            setStatus("Finish recording before auditioning the reference.");
            return;
        }
        if (cursor >= duration() - .004)
            cursor = 0.;
        auto r = player.play(cursor);
        if (r.failed())
        {
            setStatus(r.getErrorMessage());
            return;
        }
        play.setButtonText("Stop");
        play.glyph = ui::Icon::stop;
        play.active = true;
        play.repaint();
        if (fitted)
            setStatus({});
    }
    double deltaOf(const beatmap::Marker &m) const
    {
        return (m.seconds - map.secondsBetween(analysis.beats.getStart(), m.beat)) * 1000.;
    }
    int getNumRows() override
    {
        return ready ? int(analysis.markers.size()) : 0;
    }
    String getNameForRow(int i) override
    {
        if (!validIndex(i))
            return {};
        const auto &m = analysis.markers[size_t(i)];
        return kindOf(m) + " marker, " + timeline::musicalPosition(m.beat, map) + ", " + String(m.seconds, 3) +
               " seconds, " + (m.enabled ? "enabled" : "disabled");
    }
    String getTooltipForRow(int i) override
    {
        if (!validIndex(i))
            return {};
        const auto &m = analysis.markers[size_t(i)];
        if (m.origin == beatmap::Origin::detected)
            return "Detected onset. Match confidence " + String(roundToInt(100.f * m.confidence)) + "%.";
        if (m.origin == beatmap::Origin::inferred)
            return "Interpolated between nearby anchors. Enable to include it in the map.";
        if (m.origin == beatmap::Origin::boundary)
            return "Fixed clip boundary.";
        return "Manually positioned beat.";
    }
    void selectedRowsChanged(int i) override
    {
        if (validIndex(i) && i != selected)
            select(i, true);
    }
    void paintListBoxItem(int i, Graphics &g, int width, int height, bool chosen) override
    {
        if (!validIndex(i))
            return;
        using namespace arrangementGraphics;
        const auto &mark = analysis.markers[size_t(i)];
        auto pigment = colourOf(mark);
        g.fillAll(chosen ? Colour(0xff29303b) : i % 2 ? Colour(0xff1a1d24) : ui::bg);
        if (chosen)
        {
            g.setColour(pigment);
            g.fillRect(0, 2, 3, height - 4);
        }
        auto r = Rectangle<int>(8, 0, width - 15, height);
        metric(g, timeline::musicalPosition(mark.beat, map), r.removeFromLeft(width / 4), 12.f, ui::text);
        auto type = r.removeFromLeft(width / 4);
        g.setColour(mark.enabled ? pigment : ui::quiet);
        if (mark.enabled)
            g.fillEllipse(float(type.getX()), float(type.getCentreY() - 3), 6.f, 6.f);
        else
            g.drawEllipse(float(type.getX()), float(type.getCentreY() - 3), 6.f, 6.f, 1.f);
        label(g, kindOf(mark), type.withTrimmedLeft(10), 12.2f, mark.enabled ? pigment : ui::quiet);
        metric(g, String(mark.seconds, 3), r.removeFromLeft(width / 4), 12.f, ui::dim);
        if (!trigger)
        {
            const auto delta = deltaOf(mark);
            metric(g, (delta > .05 ? String("+") : String()) + String(delta, 1) + " ms", r, 11.8f, ui::dim);
        }
    }
    void paintWave(Graphics &g)
    {
        using namespace arrangementGraphics;
        auto graph = plot();
        Graphics::ScopedSaveState scoped(g);
        g.reduceClipRegion(waveBox);
        auto rulerLabel = [&](const String &value, float px, int y, float size, Colour ink) {
            const int width = GlyphArrangement::getStringWidthInt(brand::mono(size), value) + 4;
            const int start =
                jlimit(graph.getX(), jmax(graph.getX(), graph.getRight() - width), roundToInt(px) - width / 2);
            metric(g, value, {start, y, width, 16}, size, ink, Justification::centred);
        };
        auto ticks =
            std::pow(10., std::floor(std::log10(jmax(.0001, viewSpan * 78. / jmax(1, graph.getWidth())))));
        while (ticks * graph.getWidth() / viewSpan < 60.)
            ticks *= 2.;
        for (double v = std::ceil(first / ticks) * ticks; v <= first + viewSpan + 1.e-10; v += ticks)
        {
            float px = x(v);
            g.setColour(ui::line.withAlpha(.6f));
            g.drawVerticalLine(roundToInt(px), float(waveBox.getY() + 17), float(waveBox.getBottom() - 20));
            rulerLabel(decimal(v, 2) + " s", px, waveBox.getY() + 2, 10.5f, ui::dim);
        }
        if (wave.getNumChannels() > 0)
        {
            g.setColour(Colour(0xff92b7d0));
            wave.drawChannels(g, graph.reduced(0, 11), first, first + viewSpan, 1.f);
        }
        else if (!audioReady)
            label(g, mediaError.isEmpty() ? "Rendering reference waveform..." : mediaError, graph.reduced(8),
                  13, ui::dim, false, Justification::centred);
        if (ready)
        {
            const auto firstCandidate =
                std::lower_bound(analysis.candidates.begin(), analysis.candidates.end(), first,
                                 [](const auto &candidate, double t) { return candidate.seconds < t; });
            float lastCandidatePixel = -100.f;
            for (auto it = firstCandidate; it != analysis.candidates.end() && it->seconds <= first + viewSpan;
                 ++it)
            {
                const auto &candidate = *it;
                auto px = x(candidate.seconds);
                if (px - lastCandidatePixel < 1.f)
                    continue;
                lastCandidatePixel = px;
                g.setColour(Colour(0xff8a9bb0).withAlpha(.5f));
                g.fillRect(px - 1, float(graph.getBottom() - 2 - 8 * candidate.strength), 2.f,
                           2.f + 8 * candidate.strength);
            }
            float lastMarkerPixel = -100.f;
            for (size_t i = 0; i < analysis.markers.size(); ++i)
            {
                const auto &m = analysis.markers[i];
                double secs = dragIndex == int(i) ? dragTime : m.seconds;
                if (secs < first || secs > first + viewSpan)
                    continue;
                float px = x(secs);
                if (i != size_t(selected) && i + 1 != analysis.markers.size() && px >= lastMarkerPixel &&
                    px - lastMarkerPixel < 3.f)
                    continue;
                lastMarkerPixel = px;
                auto tone = colourOf(m);
                const bool marked = int(i) == selected;
                const auto previous = x(map.secondsBetween(analysis.beats.getStart(), m.beat));
                if (m.enabled && std::abs(previous - px) > 2.f && previous >= graph.getX() &&
                    previous < graph.getRight())
                {
                    g.setColour(ui::quiet.withAlpha(.32f));
                    g.drawVerticalLine(roundToInt(previous), float(graph.getY()), float(graph.getBottom()));
                }
                g.setColour(tone.withAlpha(m.enabled ? (marked ? 1.f : .73f) : .42f));
                if (m.enabled)
                    g.drawVerticalLine(roundToInt(px), float(graph.getY()), float(graph.getBottom() + 6));
                else
                {
                    for (int y = graph.getY(); y < graph.getBottom() + 6; y += 7)
                        g.fillRect(roundToInt(px), y, 1, jmin(3, graph.getBottom() + 6 - y));
                }
                Path p;
                p.startNewSubPath(px - 4, float(graph.getY()));
                p.lineTo(px + 4, float(graph.getY()));
                p.lineTo(px, float(graph.getY() + 6));
                p.closeSubPath();
                g.fillPath(p);
                if (marked ||
                    analysis.step * 60. / jmax(1., map.tempoAt(m.beat)) * graph.getWidth() / viewSpan > 46.)
                    rulerLabel(timeline::musical(m.beat, map), px, graph.getBottom() + 4, 10.7f,
                               marked ? ui::text : tone);
            }
        }
        if (cursor >= first && cursor <= first + viewSpan)
        {
            g.setColour(Colours::white.withAlpha(.88f));
            g.drawVerticalLine(roundToInt(x(cursor)), float(waveBox.getY() + 1),
                               float(waveBox.getBottom() - 2));
        }
    }
    int nearbyMark(float px) const
    {
        float best = 8;
        int index = -1;
        for (size_t i = 0; i < analysis.markers.size(); ++i)
        {
            auto d = std::abs(x(analysis.markers[i].seconds) - px);
            if (d < best)
            {
                best = d;
                index = int(i);
            }
        }
        return index;
    }
    double snapTime(double time, bool bypass) const
    {
        if (!snap.getToggleState() || bypass || analysis.candidates.empty())
            return time;
        auto i = std::lower_bound(analysis.candidates.begin(), analysis.candidates.end(), time,
                                  [](auto c, double t) { return c.seconds < t; });
        double best = time, dist = viewSpan * 11. / jmax(1, plot().getWidth());
        auto consider = [&](const auto &c) {
            double d = std::abs(c.seconds - time);
            if (d < dist)
            {
                best = c.seconds;
                dist = d;
            }
        };
        if (i != analysis.candidates.end())
            consider(*i);
        if (i != analysis.candidates.begin())
            consider(*std::prev(i));
        return best;
    }
    void mouseDown(const MouseEvent &e) override
    {
        if (!waveBox.contains(e.getPosition()) || !ready)
            return;
        grabKeyboardFocus();
        const int i = nearbyMark(e.position.x);
        if (i >= 0)
        {
            select(i, !player.playing());
            if (interior(i) && !scanning)
            {
                dragIndex = i;
                dragTime = analysis.markers[size_t(i)].seconds;
            }
            return;
        }
        cursor = at(e.position.x);
        if (audioReady)
            player.seek(cursor);
        repaint();
    }
    void mouseDrag(const MouseEvent &e) override
    {
        if (dragIndex < 0 || !e.mouseWasDraggedSinceMouseDown())
            return;
        dragTime = snapTime(at(e.position.x), e.mods.isAltDown());
        repaint(waveBox);
    }
    void mouseUp(const MouseEvent &e) override
    {
        if (dragIndex < 0)
            return;
        const int i = dragIndex;
        dragIndex = -1;
        if (e.getDistanceFromDragStart() > 2)
            move(i, snapTime(at(e.position.x), e.mods.isAltDown()), analysis.markers[size_t(i)].beat);
        repaint();
    }
    bool keyPressed(const KeyPress &k) override
    {
        const auto key = CharacterFunctions::toLowerCase(k.getKeyCode());
        if (k.getModifiers().isCommandDown() && (key == 'z' || key == 'y'))
        {
            history(key == 'y' || k.getModifiers().isShiftDown());
            return true;
        }
        if (k.isKeyCode(KeyPress::spaceKey))
        {
            togglePlay();
            return true;
        }
        if (key == 't')
        {
            tapNext();
            return true;
        }
        if (k.isKeyCode(KeyPress::upKey) || k.isKeyCode(KeyPress::downKey))
        {
            select(selected + (k.isKeyCode(KeyPress::upKey) ? -1 : 1), true);
            return true;
        }
        return false;
    }
    void changeListenerCallback(ChangeBroadcaster *) override
    {
        repaint(waveBox);
    }
    void timerCallback() override
    {
        if (closed)
            return;
        collectWork();
        if (player.playing())
        {
            cursor = player.position();
            if (cursor < first || cursor > first + viewSpan)
            {
                first = jlimit(0., jmax(0., duration() - viewSpan), cursor - viewSpan * .12);
                syncScroll();
            }
            repaint(waveBox);
        }
        else if (play.active)
        {
            cursor = player.position();
            stopPreview();
            repaint(waveBox);
        }
    }
};
BeatMapWindow::BeatMapWindow(const Session &s, int track, int clip, AudioDeviceManager &devices, Render render,
                             Apply apply, Begin begin, Quantize quantize, Capture capture,
                             std::optional<TriggerTarget> trigger)
    : DocumentWindow(trigger ? "Audio hits to MIDI" : capture ? "Capture audio groove" :
                               quantize ? "Quantize audio timing" : "Beat mapping",
                     ui::bg, closeButton | maximiseButton)
{
    setUsingNativeTitleBar(true);
    const bool contentQuantize=bool(quantize);
    auto content = std::make_unique<BeatMapPanel>(s, track, clip, devices, std::move(render), std::move(apply),
                                                  std::move(begin), std::move(quantize), std::move(capture), std::move(trigger));
    panel = content.get();
    panel->onDismiss = [this] { closeButtonPressed(); };
    setContentOwned(content.release(), true);
    setResizable(true, false);
    setResizeLimits(650, contentQuantize ? 472 : 430, 1600, 1100);
    centreWithSize(970, 604);
    setVisible(true);
    panel->startWork();
}
BeatMapWindow::~BeatMapWindow()
{
    if (panel)
        panel->closeDesk();
    clearContentComponent();
    panel = nullptr;
}
void BeatMapWindow::closeButtonPressed()
{
    if (panel)
        panel->closeDesk();
    setVisible(false);
}
void BeatMapWindow::stopPreview()
{
    if (panel)
        panel->stopPreview();
}
} // namespace studio
