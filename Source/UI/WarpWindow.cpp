#include "WarpWindow.h"
#include "../Engine/ElasticAudio.h"
#include "../Model/AutomationText.h"
#include "../Model/BeatMapping.h"
#include "../Model/Comp.h"
#include "../Model/Elastic.h"
#include "../Model/Timeline.h"
#include "ArrangementGraphics.h"
#include "BeatReferencePlayer.h"
#include "BeatWaveform.h"
#include "TakeLaneEditor.h"
#include "Theme.h"
#include <atomic>
#include <map>

namespace studio
{
using namespace juce;
namespace
{
const Colour sourceInk{0xff8bbbe8}, targetInk{0xff68dbc1}, accent{0xfffab47c}, tile{0xff181d25};
String number(double n, int decimals = 3)
{
    return String(n, decimals).trimCharactersAtEnd("0").trimCharactersAtEnd(".");
}
struct EditState
{
    ElasticSettings settings;
    double length = 0, offset = 0;
    bool locked = false;
    explicit EditState(const Clip &c)
        : settings(c.elastic), length(c.length), offset(c.offset), locked(c.timeLocked)
    {
    }
    void put(Clip &c) const
    {
        c.elastic = settings;
        c.length = length;
        c.offset = offset;
        c.timeLocked = locked;
    }
    bool matches(const Clip &c) const
    {
        const auto &x = c.elastic;
        if (length != c.length || offset != c.offset || locked != c.timeLocked ||
            settings.enabled != x.enabled || settings.pitchSemitones != x.pitchSemitones ||
            settings.viewStart != x.viewStart || settings.markers.size() != x.markers.size())
            return false;
        return std::equal(settings.markers.begin(), settings.markers.end(), x.markers.begin(),
                          [](const auto &a, const auto &b) {
                              return a.beat == b.beat && a.sourceSeconds == b.sourceSeconds &&
                                     a.tempoRatioToNext == b.tempoRatioToNext;
                          });
    }
};
struct Print
{
    File path =
        File::getSpecialLocation(File::tempDirectory).getChildFile("Undercut-warp-" + Uuid().toString() + ".wav");
    std::atomic_bool done{false};
    String error;
    unsigned revision = 0;
    bool saved = false;
    ~Print()
    {
        path.deleteFile();
    }
};
struct ApplyTicket
{
    std::atomic_bool done{false};
    String error;
};
struct Scan
{
    std::atomic_bool done{false}, cancel{false};
    std::vector<double> onsets;
    String error;
};
} // namespace
class WarpPanel final : public Component, private ChangeListener, private Timer, private ScrollBar::Listener
{
    class Lane final : public Component, public TooltipClient
    {
      public:
        Lane(WarpPanel &p, bool raw) : owner(p), source(raw)
        {
            setTitle(raw ? "Source waveform" : "Warped beat waveform");
            setDescription(raw ? "Original source waveform in stack seconds. Double-click to add an anchor. "
                                 "Drag a handle to adjust source time."
                               : "Musical destination waveform. Double-click to add an anchor. Drag a handle "
                                 "to adjust its beat. Alt or Option bypasses snapping.");
            setWantsKeyboardFocus(true);
        }
        String getTooltip() override
        {
            return getDescription();
        }
        void mouseDown(const MouseEvent &e) override
        {
            grabKeyboardFocus();
            owner.down(e.getEventRelativeTo(&owner), source);
        }
        void mouseDoubleClick(const MouseEvent &e) override
        {
            owner.doubleClick(e.getEventRelativeTo(&owner), source);
        }
        void mouseDrag(const MouseEvent &e) override
        {
            owner.drag(e.getEventRelativeTo(&owner));
        }
        void mouseUp(const MouseEvent &) override
        {
            owner.endGesture();
        }
        void mouseMove(const MouseEvent &e) override
        {
            setMouseCursor(owner.hit(e.getEventRelativeTo(&owner).position.x, source) >= 0
                               ? MouseCursor::LeftRightResizeCursor
                               : MouseCursor::CrosshairCursor);
        }
        void mouseWheelMove(const MouseEvent &e, const MouseWheelDetails &w) override
        {
            if (e.mods.isCommandDown() || e.mods.isCtrlDown())
                owner.zoom(std::pow(1.55, -w.deltaY),
                           owner.localAt(e.getEventRelativeTo(&owner).position.x, source));
            else
                owner.pan(-double(std::abs(w.deltaX) > std::abs(w.deltaY) ? w.deltaX : w.deltaY) * owner.span *
                          .25);
        }

      private:
        WarpPanel &owner;
        bool source;
    };

  public:
    WarpPanel(const Session &session, int track, int clip, AudioDeviceManager &devices,
              WarpWindow::Render render, WarpWindow::Apply apply, WarpWindow::Begin begin)
        : model(std::make_shared<const Session>(session)), map(session), tr(track), ci(clip),
          makePrint(std::move(render)), commit(std::move(apply)), beginPlay(std::move(begin)), player(devices),
          sourceLane(*this, true), beatLane(*this, false)
    {
        setTitle("Elastic audio editor");
        setWantsKeyboardFocus(true);
        setOpaque(true);
        for (Component *c : std::initializer_list<Component *>{
                 &sourceLane, &beatLane, &quantize, &applyButton, &cancel, &listen,     &version,
                 &follow,     &pitch,    &snap,     &transients,  &minus,  &plus,       &fit,
                 &scroll,     &add,      &remove,   &previous,    &next,   &sourceTime, &targetBeat,
                 &set,        &duration, &fitUnits, &stretch,     &undo,   &redo,
                 &slipTime,   &slip})
            addAndMakeVisible(c);
        auto button = [](Button &b, String title, String help = {}) {
            b.setTitle(title);
            b.setTooltip(help.isEmpty() ? title : help);
        };
        button(quantize, "Quantize audio timing",
               "Review detected timing against the session grid or a saved groove.");
        button(applyButton, "Apply warp edit");
        applyButton.primary = true;
        button(cancel, "Cancel warp edit");
        button(listen, "Audition elastic clip",
               "Play the selected saved or edited version at the cursor. Space toggles play.");
        version.setTitle("Audition version");
        version.addItem("Edited clip", 1);
        version.addItem("Saved clip", 2);
        version.setSelectedId(1, dontSendNotification);
        button(follow, "Follow project tempo",
               "Keep source anchors on musical beats as the conductor changes. Turning this off restores the "
               "original recording speed.");
        follow.setClickingTogglesState(true);
        addAndMakeVisible(waveZoom);
        waveZoom.setTitle("Warp waveform magnification");
        waveZoom.setTooltip("Magnify both waveforms for display without changing the audio level.");
        for (int i = 0; i < 4; ++i)
            waveZoom.addItem("Wave " + String(1 << i) + "x", i + 1);
        waveZoom.setSelectedId(1, dontSendNotification);
        waveZoom.onChange = [this] {
            gain = waveZoom.getSelectedId() == 5 ? model->tracks[size_t(tr)].waveformScale
                                                 : std::exp2(waveZoom.getSelectedId() - 1);
            repaint(plotArea);
        };
        pitch.setTitle("Clip transpose in semitones");
        pitch.setName("Transpose");
        pitch.setRange(-24., 24., .01);
        pitch.setSliderStyle(Slider::IncDecButtons);
        pitch.setTextBoxStyle(Slider::TextBoxLeft, false, 62, 24);
        pitch.setTextValueSuffix(" st");
        pitch.setDoubleClickReturnValue(true, 0.);
        pitch.setTooltip("Transpose this clip independently of timing. Double-click to reset.");
        snap.setClickingTogglesState(true);
        button(snap, "Snap destination to project grid",
               "Snap beat handles to the session grid. Alt or Option temporarily moves freely.");
        snap.setToggleState(session.snapGrid > 0, dontSendNotification);
        transients.setClickingTogglesState(true);
        button(transients, "Snap source to transients",
               "Attract source handles to nearby detected attacks. Alt or Option temporarily moves freely.");
        transients.setToggleState(true, dontSendNotification);
        button(minus, "Zoom out of warp");
        button(plus, "Zoom in on warp");
        button(fit, "Fit whole clip");
        button(add, "Add warp marker", "Add a linked source/beat anchor at the cursor.");
        button(remove, "Remove warp marker",
               "Remove the selected interior marker. Delete or Backspace also removes it.");
        button(previous, "Previous warp marker");
        button(next, "Next warp marker");
        button(set, "Set exact warp marker");
        sourceTime.setTitle("Warp marker source seconds");
        sourceTime.setTooltip("Absolute seconds in the original clip's take stack.");
        targetBeat.setTitle("Warp marker musical position");
        targetBeat.setTooltip("Project bar.beat.tick, including meter changes.");
        for (auto *field : {&sourceTime, &targetBeat, &duration})
        {
            field->setSelectAllWhenFocused(true);
            field->setJustification(Justification::centredLeft);
        }
        duration.setTitle("Fit clip duration or source tempo");
        fitUnits.setTitle("Warp fit units");
        fitUnits.addItem("Quarter beats", 1);
        fitUnits.addItem("Source BPM", 2);
        fitUnits.setSelectedId(1, dontSendNotification);
        button(stretch, "Fit source to musical length",
               "Preserve the visible source span while fitting its duration to a musical length or known "
               "original tempo.");
        button(undo, "Undo draft warp edit");
        button(redo, "Redo draft warp edit");
        slipTime.setTitle("Source slip in milliseconds");
        slipTime.setTextToShowWhenEmpty(juce::String::fromUTF8(u8"± ms"), ui::dim);
        slipTime.setSelectAllWhenFocused(true);
        slipTime.setTooltip("Positive values read later in the source. Negative values reveal earlier audio.");
        button(slip, "Slip source window",
               "Shift the audio source by the entered milliseconds while keeping the clip on the same beats.");
        sourceTime.onReturnKey = targetBeat.onReturnKey = [this] { setMarker(); };
        duration.onReturnKey = [this] { fitLength(); };
        slipTime.onReturnKey = slip.onClick = [this] { slipSource(); };
        quantize.onClick = [this] {
            if (chooseGrid && !dirty())
            {
                stopPreview();
                chooseGrid();
            }
        };
        applyButton.onClick = [this] { publish(); };
        cancel.onClick = [this] {
            if (dismiss)
                dismiss();
        };
        listen.onClick = [this] { toggleListen(); };
        version.onChange = [this] {
            const bool restart = player.playing() || wantPlay;
            stopPreview();
            if (restart)
                requestPlay();
        };
        follow.onClick = [this] {
            auto proposed = draft;
            auto r = follow.getToggleState() ? elastic::enable(proposed, map) : elastic::disable(proposed, map);
            edit(std::move(proposed), r);
        };
        pitch.onDragStart = [this] { beginGesture(); };
        pitch.onDragEnd = [this] { endGesture(); };
        pitch.onValueChange = [this] {
            if (!syncing)
            {
                auto p = draft;
                auto r = elastic::setPitch(p, pitch.getValue(), map);
                edit(std::move(p), r);
            }
        };
        snap.onClick = [this] { sync(); };
        transients.onClick = [this] { sync(); };
        plus.onClick = [this] { zoom(1. / 1.6, elastic::localBeatAt(draft, cursor, map)); };
        minus.onClick = [this] { zoom(1.6, elastic::localBeatAt(draft, cursor, map)); };
        fit.onClick = [this] {
            viewStart = 0;
            span = draft.length;
            syncView();
            repaint();
        };
        add.onClick = [this] {
            double local = elastic::localBeatAt(draft, cursor, map);
            const auto near = hit(x(local, false), false);
            if (near >= 0 || local <= 1.e-8 || local >= draft.length - 1.e-8)
            {
                double previous = 0., next = draft.length;
                for (const auto &m : draft.elastic.markers)
                {
                    const auto b = m.beat - draft.elastic.viewStart;
                    if (b <= local + 1.e-8)
                        previous = jmax(previous, b);
                    else
                    {
                        next = jmin(next, b);
                        break;
                    }
                }
                if (next <= previous + 1.e-8)
                {
                    previous = 0.;
                    for (const auto &m : draft.elastic.markers)
                    {
                        auto b = m.beat - draft.elastic.viewStart;
                        if (b < local - 1.e-8)
                            previous = jmax(previous, b);
                    }
                }
                local = .5 * (previous + next);
            }
            const double snapped = snappedBeat(local, false);
            if (snapped > 0 && snapped < draft.length && hit(x(snapped, false), false) < 0)
                local = snapped;
            addAt(local, elastic::sourceAt(draft, local, map));
        };
        remove.onClick = [this] { erase(); };
        previous.onClick = [this] { selectPrevious(false); };
        next.onClick = [this] { selectPrevious(true); };
        set.onClick = [this] { setMarker(); };
        stretch.onClick = [this] { fitLength(); };
        fitUnits.onChange = [this] { sync(); };
        undo.onClick = [this] { history(false); };
        redo.onClick = [this] { history(true); };
        scroll.addListener(this);
        formats.registerBasicFormats();
        if (isPositiveAndBelow(tr, int(session.tracks.size())) &&
            isPositiveAndBelow(ci, int(session.tracks[size_t(tr)].clips.size())))
        {
            const auto &t = session.tracks[size_t(tr)];
            valid = t.type == "audio";
            trackName = t.name;
            original = draft = t.clips[size_t(ci)];
            gain = jlimit(.125f, 32.f, t.waveformScale);
            if (draft.takes.empty())
                addWave(draft.file);
            else
                for (const auto &take : draft.takes)
                    addWave(take.file);
        }
        if (gain == 1. || gain == 2. || gain == 4. || gain == 8.)
            waveZoom.setSelectedId(1 + roundToInt(std::log2(gain)), dontSendNotification);
        else
        {
            waveZoom.addItem("Wave " + number(gain, 2) + "x", 5);
            waveZoom.setSelectedId(5, dontSendNotification);
        }
        baseline.emplace(original);
        describeDestination();
        span = jmax(.001, draft.length);
        cursor = elastic::sourceAt(draft, 0, map);
        sync();
        startTimerHz(25);
        if (valid)
            scanTransients();
    }
    ~WarpPanel() override
    {
        stopTimer();
        abandonApply();
        closed = true;
        if (scan)
            scan->cancel.store(true);
        stopPreview();
        clearPrintedWave();
        scroll.removeListener(this);
        for (auto &pair : waves)
            pair.second->removeChangeListener(this);
    }
    std::function<void()> dismiss;
    bool setDraft(const Clip &c)
    {
        if (publishing || closed || !valid || c.id != original.id || c.beat != original.beat ||
            elastic::validate(c).failed())
            return false;
        auto proposal = original;
        EditState(c).put(proposal);
        auto r = elastic::validate(proposal);
        if (r.failed())
            return false;
        for (size_t i = 1; i + 1 < proposal.elastic.markers.size(); ++i)
        {
            const auto at = proposal.elastic.markers[i].beat - proposal.elastic.viewStart;
            if (at > 0 && at < proposal.length)
            {
                selected = int(i);
                cursor = proposal.elastic.markers[i].sourceSeconds;
                break;
            }
        }
        edit(std::move(proposal), r);
        return true;
    }
    void setAsync(WarpWindow::AsyncApply callback, std::function<void()> cancelWork)
    {
        asyncApply = std::move(callback);
        cancelApply = std::move(cancelWork);
        sync();
    }
    void setQuantize(std::function<void()> f)
    {
        chooseGrid = std::move(f);
        sync();
    }
    void stopPreview()
    {
        wantPlay = false;
        if (status.startsWith("Auditioning ") || status.startsWith("Preparing local audition"))
            status = {};
        if (player.playing() && loaded)
        {
            setPlaybackCursor();
            player.stop();
        }
        else
            player.stop();
        listen.setButtonText("Audition");
        listen.glyph = ui::Icon::play;
        listen.active = false;
        listen.repaint();
    }
    void close()
    {
        abandonApply();
        closed = true;
        if (scan)
            scan->cancel.store(true);
        stopPreview();
    }
    void resized() override
    {
        const bool narrow = getWidth() < 830;
        auto area = getLocalBounds().reduced(narrow ? 12 : 18, 10);
        auto head = area.removeFromTop(39);
        cancel.setBounds(head.removeFromRight(65).reduced(0, 3));
        head.removeFromRight(5);
        applyButton.setBounds(head.removeFromRight(91).reduced(0, 3));
        head.removeFromRight(7);
        quantize.setBounds(head.removeFromRight(83).reduced(0, 3));
        area.removeFromTop(7);
        auto bar = area.removeFromTop(30);
        listen.setBounds(bar.removeFromLeft(88));
        bar.removeFromLeft(4);
        version.setBounds(bar.removeFromLeft(narrow ? 95 : 115));
        bar.removeFromLeft(9);
        follow.setBounds(bar.removeFromLeft(narrow ? 112 : 126));
        bar.removeFromLeft(7);
        pitchLabel = bar.removeFromLeft(narrow ? 37 : 66);
        pitch.setBounds(bar.removeFromLeft(narrow ? 119 : 120));
        fit.setBounds(bar.removeFromRight(36));
        plus.setBounds(bar.removeFromRight(28));
        minus.setBounds(bar.removeFromRight(28));
        area.removeFromTop(10);
        auto bottom = area.removeFromBottom(narrow ? 108 : 112);
        footer = bottom.removeFromBottom(28);
        auto historyRow = footer;
        redo.setBounds(historyRow.removeFromRight(54));
        historyRow.removeFromRight(3);
        undo.setBounds(historyRow.removeFromRight(54));
        footer = historyRow.withTrimmedRight(8);
        forms = bottom.withTrimmedBottom(5);
        auto fields = forms.reduced(9, 3);
        auto sourcePanel =
            fields.removeFromLeft(narrow ? fields.getWidth() * 59 / 100 : fields.getWidth() * 57 / 100);
        fields.removeFromLeft(14);
        auto markerBar = sourcePanel.removeFromTop(24);
        remove.setBounds(markerBar.removeFromRight(28));
        markerBar.removeFromRight(3);
        add.setBounds(markerBar.removeFromRight(28));
        markerBar.removeFromRight(6);
        next.setBounds(markerBar.removeFromRight(25));
        previous.setBounds(markerBar.removeFromRight(25));
        markerTitle = markerBar;
        auto sizeHeading = fields.removeFromTop(24);
        fitHeading = sizeHeading;
        auto markerFields = sourcePanel.withTrimmedTop(17).withHeight(25);
        set.setBounds(markerFields.removeFromRight(narrow ? 42 : 49));
        markerFields.removeFromRight(5);
        const int half = markerFields.getWidth() / 2;
        sourceTime.setBounds(markerFields.removeFromLeft(half));
        markerFields.removeFromLeft(5);
        targetBeat.setBounds(markerFields);
        auto fitRow = fields.withTrimmedTop(17).withHeight(25);
        stretch.setBounds(fitRow.removeFromRight(narrow ? 40 : 47));
        fitRow.removeFromRight(4);
        fitUnits.setBounds(fitRow.removeFromRight(narrow ? 101 : 118));
        fitRow.removeFromRight(4);
        duration.setBounds(fitRow);
        area.removeFromBottom(8);
        scroll.setBounds(area.removeFromBottom(9));
        area.removeFromBottom(2);
        auto actions = area.removeFromBottom(28);
        transients.setBounds(actions.removeFromLeft(108).reduced(0, 2));
        actions.removeFromLeft(4);
        snap.setBounds(actions.removeFromLeft(87).reduced(0, 2));
        actions.removeFromLeft(6);
        waveZoom.setBounds(actions.removeFromLeft(91).reduced(0, 2));
        actions.removeFromLeft(9);
        slipTime.setBounds(actions.removeFromLeft(69).reduced(0, 2));
        actions.removeFromLeft(4);
        slip.setBounds(actions.removeFromLeft(52).reduced(0, 2));
        scaleReadout = actions.withTrimmedLeft(6);
        area.removeFromBottom(4);
        plotArea = area;
        const int link = narrow ? 21 : 28;
        const int each = (area.getHeight() - link) / 2;
        const int inset = narrow ? 88 : 97;
        sourceLane.setBounds(area.removeFromTop(each).withTrimmedLeft(inset));
        connector = area.removeFromTop(link);
        beatLane.setBounds(area.withTrimmedLeft(inset));
        syncView();
    }
    void paint(Graphics &g) override
    {
        g.fillAll(ui::bg);
        const int titleWidth = quantize.getX() - 22;
        ui::label(g, original.name.isEmpty() ? "Elastic audio" : original.name, {16, 3, titleWidth, 30}, 22.f,
                  ui::text, true);
        ui::label(g, "Elastic audio   /   " + trackName, {16, 32, titleWidth, 16}, 12.5f, ui::dim);
        ui::label(g, getWidth() < 830 ? "Pitch" : "Transpose", pitchLabel, 12.f, ui::dim, true);
        drawLanes(g);
        g.setColour(tile);
        g.fillRoundedRectangle(forms.toFloat(), 5);
        ui::label(g, selected >= 0 ? "Anchor " + String(selected + 1) : "Anchor", markerTitle, 14.f, ui::text,
                  true);
        ui::label(g, "Fit recording", fitHeading, 14.f, ui::text, true);
        auto caption = [&](String s, const Component &c) {
            ui::label(g, s, c.getBounds().translated(0, -17).withHeight(15), 11.5f, ui::dim);
        };
        caption("Source seconds", sourceTime);
        caption("Project bar.beat.tick", targetBeat);
        caption("Length / tempo", duration);
        auto count = visibleMarkers();
        auto sourceSpan = sourceRange();
        String summary = number(sourceSpan.getLength()) + " s   /   " + number(draft.length) + " quarter beats";
        if (!count.isEmpty())
            summary +=
                "   /   " + String(count.getLength()) + (count.getLength() == 1 ? " anchor" : " anchors");
        ui::label(g, summary, scaleReadout, 12.f, ui::dim, false, Justification::centredRight);
        auto report = status;
        if (report.isEmpty())
            report =
                dirty() ? "Edited clip ready to apply"
                : scan && !scanHandled
                    ? "Detecting source transients..."
                    : String(onsets.size()) + (onsets.size() == 1 ? " source transient" : " source transients");
        ui::label(g, report, footer, 12.f, ui::dim);
    }

  private:
    std::shared_ptr<const Session> model;
    ConductorMap map;
    int tr, ci;
    Clip original, draft;
    String trackName, status;
    WarpWindow::Render makePrint;
    WarpWindow::Apply commit;
    WarpWindow::Begin beginPlay;
    std::function<void()> chooseGrid;
    // The file stays alive for the renderer and for the player's underlying reader.
    std::array<std::shared_ptr<Print>, 2> cache;
    std::shared_ptr<Print> loading, loaded;
    BeatReferencePlayer player;
    ThreadPool pool{1};
    std::shared_ptr<Scan> scan;
    std::vector<double> onsets;
    bool scanHandled = false;
    AudioFormatManager formats;
    AudioThumbnailCache thumbs{16};
    std::map<String, std::unique_ptr<AudioThumbnail>> waves;
    std::shared_ptr<Print> printedSource;
    std::unique_ptr<AudioThumbnail> printedWave;
    bool showsPrint = false;
    Lane sourceLane, beatLane;
    ui::Button quantize{"Quantize..."}, applyButton{"Apply edit"}, cancel{"Cancel"},
        listen{"Audition", ui::Icon::play}, follow{"Follow tempo"}, snap{"Beat grid"}, transients{"Transients"},
        minus{"", ui::Icon::minus}, plus{"", ui::Icon::add}, fit{"Fit"}, add{"", ui::Icon::add},
        remove{"", ui::Icon::trash}, previous{"<"}, next{">"}, set{"Set"}, stretch{"Fit"}, undo{"Undo"},
        redo{"Redo"}, slip{"Slip"};
    ComboBox version, fitUnits, waveZoom;
    Slider pitch;
    TextEditor sourceTime, targetBeat, duration, slipTime;
    ScrollBar scroll{false};
    Rectangle<int> forms, footer, pitchLabel, markerTitle, fitHeading, connector, plotArea, scaleReadout;
    bool valid = false, closed = false, syncing = false, wantPlay = false, dragSource = false, dragging = false;
    double gain = 1., viewStart = 0., span = 4., cursor = 0., dragScaleLo = 0., dragScaleHi = 0.;
    int selected = -1, dragIndex = -1;
    unsigned revision = 0;
    std::optional<EditState> baseline, gesture;
    std::vector<comp::VisibleRange> compRanges;
    WarpWindow::AsyncApply asyncApply;
    std::function<void()> cancelApply;
    std::shared_ptr<ApplyTicket> publishing;
    std::vector<EditState> back, forward;
    void addWave(const String &file)
    {
        if (file.isEmpty() || waves.count(file))
            return;
        auto wave = std::make_unique<AudioThumbnail>(192, formats, thumbs);
        wave->addChangeListener(this);
        wave->setSource(new FileInputSource(model->folder.getChildFile(file)));
        waves.emplace(file, std::move(wave));
    }
    Range<double> sourceRange() const
    {
        return {elastic::sourceAt(draft, 0, map), elastic::sourceAt(draft, draft.length, map)};
    }
    Range<double> sourceView() const
    {
        return {elastic::sourceAt(draft, viewStart, map), elastic::sourceAt(draft, viewStart + span, map)};
    }
    bool dirty() const
    {
        return baseline && !baseline->matches(draft);
    }
    bool interior(int i) const
    {
        if (!draft.elastic.enabled || i <= 0 || i + 1 >= int(draft.elastic.markers.size()))
            return false;
        const auto b = draft.elastic.markers[size_t(i)].beat - draft.elastic.viewStart;
        return b > 1.e-8 && b < draft.length - 1.e-8;
    }
    Range<int> visibleMarkers() const
    {
        const auto &m = draft.elastic.markers;
        if (!draft.elastic.enabled || m.empty())
            return {};
        const auto first = std::lower_bound(m.begin(), m.end(), draft.elastic.viewStart - 1.e-8,
                                            [](const auto &mark, double beat) { return mark.beat < beat; });
        const auto end = std::upper_bound(first, m.end(), draft.elastic.viewStart + draft.length + 1.e-8,
                                          [](double beat, const auto &mark) { return beat < mark.beat; });
        return {int(first - m.begin()), int(end - m.begin())};
    }
    Rectangle<int> graph(bool raw) const
    {
        return (raw ? sourceLane : beatLane).getBounds().reduced(8, 0);
    }
    float x(double v, bool raw) const
    {
        auto box = graph(raw);
        auto r = raw ? sourceView() : Range<double>(viewStart, viewStart + span);
        return float(box.getX() + (v - r.getStart()) * box.getWidth() / jmax(1.e-10, r.getLength()));
    }
    double valueAt(float px, bool raw) const
    {
        auto r = raw ? sourceView() : Range<double>(viewStart, viewStart + span);
        auto box = graph(raw);
        return jlimit(r.getStart(), r.getEnd(),
                      r.getStart() + (px - box.getX()) * r.getLength() / jmax(1, box.getWidth()));
    }
    double localAt(float px, bool raw) const
    {
        return raw ? elastic::localBeatAt(draft, valueAt(px, true), map) : valueAt(px, false);
    }
    double snappedBeat(double beat, bool free) const
    {
        return jlimit(0., draft.length,
                      timeline::snap(*model, draft.beat + beat, free || !snap.getToggleState(), map) -
                          draft.beat);
    }
    double snappedSource(double v, bool free) const
    {
        if (free || !transients.getToggleState() || onsets.empty())
            return v;
        const double limit = sourceView().getLength() * 10. / jmax(1, graph(true).getWidth());
        double best = v, distance = limit;
        auto it = std::lower_bound(onsets.begin(), onsets.end(), v);
        auto consider = [&](double t) {
            if (std::abs(t - v) < distance)
            {
                best = t;
                distance = std::abs(t - v);
            }
        };
        if (it != onsets.end())
            consider(*it);
        if (it != onsets.begin())
            consider(*std::prev(it));
        return best;
    }
    int hit(float px, bool raw) const
    {
        auto ids = visibleMarkers();
        if (ids.isEmpty())
            return -1;
        const auto &marks = draft.elastic.markers;
        const auto coordinate = [raw](const ElasticMarker &m) { return raw ? m.sourceSeconds : m.beat; };
        const double value = valueAt(px, raw) + (raw ? 0. : draft.elastic.viewStart);
        auto first = marks.begin() + ids.getStart(), end = marks.begin() + ids.getEnd();
        auto neighbour =
            std::lower_bound(first, end, value, [&](const auto &m, double v) { return coordinate(m) < v; });
        int candidate = -1;
        float closest = 9.f;
        auto consider = [&](const auto &it) {
            const auto &m = *it;
            const float diff = std::abs(x(raw ? m.sourceSeconds : m.beat - draft.elastic.viewStart, raw) - px);
            if (diff < closest)
            {
                closest = diff;
                candidate = int(it - marks.begin());
            }
        };
        if (neighbour != end)
            consider(neighbour);
        if (neighbour != first)
            consider(std::prev(neighbour));
        return candidate;
    }
    void syncView()
    {
        const double total = jmax(.001, draft.length);
        span = jlimit(jmin(.125, total), total, span);
        viewStart = jlimit(0., total - span, viewStart);
        scroll.setRangeLimits(0., total);
        scroll.setCurrentRange(viewStart, span, dontSendNotification);
        minus.setEnabled(span < total - 1.e-6);
        plus.setEnabled(span > jmin(.125, total) + 1.e-6);
        fit.setEnabled(valid);
    }
    void zoom(double ratio, double centre)
    {
        double fraction = jlimit(0., 1., (centre - viewStart) / span);
        span = jlimit(jmin(.125, draft.length), draft.length, span * ratio);
        viewStart = centre - span * fraction;
        syncView();
        repaint();
    }
    void pan(double by)
    {
        viewStart += by;
        syncView();
        repaint();
    }
    void scrollBarMoved(ScrollBar *, double at) override
    {
        viewStart = at;
        repaint();
    }
    void sync()
    {
        ScopedValueSetter<bool> guard(syncing, true);
        compRanges = draft.takes.empty() ? std::vector<comp::VisibleRange>{} : comp::visibleRanges(draft, map);
        if (publishing)
        {
            for (auto *c : getChildren())
                c->setEnabled(c == &cancel);
            repaint();
            return;
        }
        for (auto *c : getChildren())
            c->setEnabled(true);
        follow.setToggleState(draft.elastic.enabled, dontSendNotification);
        follow.active = draft.elastic.enabled;
        pitch.setValue(draft.elastic.pitchSemitones, dontSendNotification);
        follow.repaint();
        snap.active = snap.getToggleState() && model->snapGrid > 0;
        snap.setEnabled(model->snapGrid > 0);
        snap.setButtonText(model->snapGrid > 0 ? "Beat grid" : "Grid off");
        transients.active = transients.getToggleState();
        snap.repaint();
        transients.repaint();
        const bool has = interior(selected);
        const bool exists =
            isPositiveAndBelow(selected, int(draft.elastic.markers.size())) && draft.elastic.enabled;
        auto bounds = sourceRange();
        if (exists)
        {
            const auto &m = draft.elastic.markers[size_t(selected)];
            sourceTime.setText(number(m.sourceSeconds, 6), false);
            targetBeat.setText(timeline::musicalPosition(draft.beat + m.beat - draft.elastic.viewStart, map),
                               false);
        }
        else
        {
            sourceTime.setText({}, false);
            targetBeat.setText({}, false);
        }
        sourceTime.setEnabled(has);
        targetBeat.setEnabled(has);
        set.setEnabled(has);
        remove.setEnabled(has);
        const auto ids = visibleMarkers();
        previous.setEnabled(!ids.isEmpty() && selected != ids.getStart());
        next.setEnabled(!ids.isEmpty() && selected != ids.getEnd() - 1);
        duration.setText(fitUnits.getSelectedId() == 1
                             ? number(draft.length, 6)
                             : number(60. * draft.length / jmax(.000001, bounds.getLength()), 5),
                         false);
        add.setEnabled(valid);
        follow.setEnabled(valid);
        pitch.setEnabled(valid);
        stretch.setEnabled(valid);
        slipTime.setEnabled(valid);
        slip.setEnabled(valid);
        quantize.setEnabled(chooseGrid && !dirty());
        applyButton.setEnabled(valid && dirty() && (bool(commit) || bool(asyncApply)));
        undo.setEnabled(!back.empty());
        redo.setEnabled(!forward.empty());
        listen.setEnabled(valid && bool(makePrint));
        syncView();
        repaint();
    }
    void hold(std::vector<EditState> &list, const EditState &state)
    {
        list.push_back(state);
        if (list.size() > 64)
            list.erase(list.begin());
    }
    void slipSource()
    {
        if (!valid || publishing || closed)
            return;
        auto proposal = draft;
        const auto amount = automation::quantity(slipTime.getText());
        auto result = Result::fail("Enter a source shift in milliseconds, such as 12 or -12.");
        if (amount && (amount->unit.isEmpty() || amount->unit == "ms"))
        {
            Range<double> bounds;
            result = elasticAudio::sourceBounds(*model, draft, bounds);
            if (result.wasOk())
                result = elastic::slipSource(proposal, amount->value * .001, map, bounds);
        }
        if (result.wasOk())
        {
            stopPreview();
            const auto at = elastic::localBeatAt(draft, cursor, map);
            cursor = elastic::sourceAt(proposal, at, map);
            slipTime.clear();
        }
        edit(std::move(proposal), result);
    }
    void describeDestination()
    {
        beatLane.setDescription(String(showsPrint ? "Rendered audio" : "Mapped envelope") +
                                " on the project beat grid. Double-click to add an anchor. Drag a handle to "
                                "adjust its beat. Alt or Option temporarily moves freely.");
    }
    void clearPrintedWave()
    {
        if (printedWave)
            printedWave->removeChangeListener(this);
        printedWave.reset();
        printedSource.reset();
        showsPrint = false;
        describeDestination();
    }
    void collectPrintedWave(const std::shared_ptr<Print> &print)
    {
        clearPrintedWave();
        printedSource = print;
        printedWave = std::make_unique<AudioThumbnail>(128, formats, thumbs);
        printedWave->addChangeListener(this);
        printedWave->setSource(new FileInputSource(print->path));
    }
    void invalidate()
    {
        stopPreview();
        clearPrintedWave();
        ++revision;
        cache[0].reset();
        status = {};
    }
    void edit(Clip proposal, const Result &result)
    {
        if (result.failed())
        {
            status = result.getErrorMessage();
            sync();
            return;
        }
        const EditState old(draft);
        if (old.matches(proposal))
        {
            sync();
            return;
        }
        const bool fitBefore = std::abs(span - draft.length) < 1.e-7;
        const auto previousRange = sourceRange();
        if (!gesture)
        {
            hold(back, old);
            forward.clear();
        }
        invalidate();
        draft = std::move(proposal);
        if (fitBefore)
            span = draft.length;
        auto range = sourceRange();
        cursor = range.clipValue(cursor);
        refreshTransients(previousRange, range);
        if (!draft.elastic.enabled)
            selected = -1;
        sync();
    }
    void beginGesture()
    {
        if (!gesture)
            gesture.emplace(draft);
    }
    void endGesture()
    {
        if (gesture && !gesture->matches(draft))
        {
            hold(back, *gesture);
            forward.clear();
        }
        gesture.reset();
        dragIndex = -1;
        dragging = false;
        sync();
    }
    void history(bool redoEdit)
    {
        endGesture();
        auto &from = redoEdit ? forward : back;
        auto &to = redoEdit ? back : forward;
        if (from.empty())
            return;
        hold(to, EditState(draft));
        bool fitBefore = std::abs(span - draft.length) < 1.e-7;
        const auto previousRange = sourceRange();
        invalidate();
        from.back().put(draft);
        from.pop_back();
        if (fitBefore)
            span = draft.length;
        cursor = sourceRange().clipValue(cursor);
        refreshTransients(previousRange, sourceRange());
        selected = hit(x(cursor, true), true);
        sync();
    }
    void selectPrevious(bool advancing)
    {
        const auto ids = visibleMarkers();
        if (ids.isEmpty())
            return;
        if (!ids.contains(selected))
            selected = advancing ? ids.getStart() : ids.getEnd() - 1;
        else
            selected = jlimit(ids.getStart(), ids.getEnd() - 1, selected + (advancing ? 1 : -1));
        const auto &m = draft.elastic.markers[size_t(selected)];
        seek(m.sourceSeconds);
        const auto local = m.beat - draft.elastic.viewStart;
        if (local < viewStart || local > viewStart + span)
        {
            viewStart = local - span * .5;
            syncView();
        }
        sync();
    }
    void down(const MouseEvent &e, bool raw)
    {
        if (!valid || publishing)
            return;
        const int i = hit(e.position.x, raw);
        selected = i;
        if (i >= 0)
        {
            const auto &m = draft.elastic.markers[size_t(i)];
            seek(m.sourceSeconds);
        }
        else
            seek(raw ? valueAt(e.position.x, true)
                     : elastic::sourceAt(draft, valueAt(e.position.x, false), map));
        if (e.mods.isPopupMenu())
        {
            PopupMenu menu;
            menu.addItem(1, "Add anchor at cursor", i < 0);
            menu.addItem(2, "Remove anchor", interior(i));
            menu.showMenuAsync(
                PopupMenu::Options().withTargetComponent(raw ? &sourceLane : &beatLane).withMousePosition(),
                [safe = SafePointer<WarpPanel>(this)](int id) {
                    if (safe && id == 1)
                        safe->addAt(elastic::localBeatAt(safe->draft, safe->cursor, safe->map), safe->cursor);
                    else if (safe && id == 2)
                        safe->erase();
                });
        }
        else if (interior(i) && e.getNumberOfClicks() == 1)
        {
            beginGesture();
            dragIndex = i;
            dragSource = raw;
            auto v = raw ? sourceView() : Range<double>(viewStart, viewStart + span);
            dragScaleLo = v.getStart();
            dragScaleHi = v.getEnd();
        }
        sync();
    }
    void doubleClick(const MouseEvent &e, bool raw)
    {
        if (!valid || publishing || e.mods.isPopupMenu() || hit(e.position.x, raw) >= 0)
            return;
        double s = raw ? snappedSource(valueAt(e.position.x, true), e.mods.isAltDown())
                       : elastic::sourceAt(draft, valueAt(e.position.x, false), map);
        double b = snappedBeat(elastic::localBeatAt(draft, s, map), e.mods.isAltDown());
        if (!raw)
            s = snappedSource(s, e.mods.isAltDown());
        addAt(b, s);
    }
    void addAt(double b, double s)
    {
        auto proposal = draft;
        auto r = elastic::enable(proposal, map);
        if (r.wasOk())
            r = elastic::insertMarker(proposal, b, s);
        if (r.wasOk())
        {
            auto match = std::find_if(
                proposal.elastic.markers.begin(), proposal.elastic.markers.end(),
                [&](const auto &m) { return std::abs(m.beat - proposal.elastic.viewStart - b) < 1.e-8; });
            selected = int(match - proposal.elastic.markers.begin());
            cursor = s;
        }
        edit(std::move(proposal), r);
    }
    void drag(const MouseEvent &e)
    {
        if (!gesture || !interior(dragIndex) || !e.mouseWasDraggedSinceMouseDown())
            return;
        dragging = true;
        auto proposal = draft;
        const auto &old = gesture->settings.markers[size_t(dragIndex)];
        const auto area = graph(dragSource);
        double value =
            dragScaleLo + (e.position.x - area.getX()) / jmax(1, area.getWidth()) * (dragScaleHi - dragScaleLo);
        double b = old.beat - gesture->settings.viewStart, s = old.sourceSeconds;
        const auto &previous = gesture->settings.markers[size_t(dragIndex - 1)],
                   next = gesture->settings.markers[size_t(dragIndex + 1)];
        const auto constrain = [](double v, double begin, double end) {
            const double gap = std::min(1.e-6, (end - begin) * .25);
            return jlimit(begin + gap, end - gap, v);
        };
        if (dragSource)
            s = constrain(snappedSource(value, e.mods.isAltDown()), previous.sourceSeconds, next.sourceSeconds);
        else
            b = constrain(snappedBeat(value, e.mods.isAltDown()), previous.beat - gesture->settings.viewStart,
                          next.beat - gesture->settings.viewStart);
        auto r = elastic::moveMarker(proposal, dragIndex, b, s);
        if (r.wasOk())
            cursor = s;
        edit(std::move(proposal), r);
    }
    void erase()
    {
        if (!interior(selected))
            return;
        auto p = draft;
        auto r = elastic::removeMarker(p, selected);
        if (r.wasOk())
            selected = -1;
        edit(std::move(p), r);
    }
    void setMarker()
    {
        if (!interior(selected))
            return;
        auto seconds = automation::quantity(sourceTime.getText());
        auto beat = timeline::parseMusicalPosition(targetBeat.getText(), map);
        if (!seconds || seconds->unit.isNotEmpty() || !beat)
        {
            status = "Enter source seconds and a project bar.beat.tick position.";
            repaint();
            return;
        }
        const auto &m = draft.elastic.markers[size_t(selected)];
        const double value =
            sourceTime.getText().trim() == number(m.sourceSeconds, 6) ? m.sourceSeconds : seconds->value;
        const double b = targetBeat.getText().trim() ==
                                 timeline::musicalPosition(draft.beat + m.beat - draft.elastic.viewStart, map)
                             ? m.beat - draft.elastic.viewStart
                             : *beat - draft.beat;
        auto p = draft;
        auto r = elastic::moveMarker(p, selected, b, value);
        if (r.wasOk())
            cursor = value;
        edit(std::move(p), r);
    }
    void fitLength()
    {
        auto v = automation::quantity(duration.getText());
        if (!v || v->unit.isNotEmpty() || v->value <= 0)
        {
            status = "Enter a positive length or original source tempo.";
            repaint();
            return;
        }
        auto p = draft;
        auto r = fitUnits.getSelectedId() == 1 ? elastic::fitBeats(p, v->value, map)
                                               : elastic::fitBpm(p, v->value, map);
        edit(std::move(p), r);
    }
    void publish()
    {
        if ((!commit && !asyncApply) || !dirty() || closed || publishing)
            return;
        stopPreview();
        if (asyncApply)
        {
            publishing = std::make_shared<ApplyTicket>();
            auto ticket = publishing;
            status = "Preparing edited audio...";
            sync();
            asyncApply(original, draft, [ticket](Result result) {
                ticket->error = result.getErrorMessage();
                ticket->done.store(true, std::memory_order_release);
            });
            return;
        }
        auto save = commit;
        auto safe = SafePointer<WarpPanel>(this);
        auto r = save(original, draft);
        if (!safe)
            return;
        if (r.failed())
        {
            status = r.getErrorMessage();
            repaint();
        }
        else if (dismiss)
            dismiss();
    }
    void abandonApply()
    {
        auto abandoned = std::move(publishing);
        if (abandoned && !abandoned->done.load(std::memory_order_acquire) && cancelApply)
            cancelApply();
    }
    bool keyPressed(const KeyPress &k) override
    {
        if (publishing)
            return false;
        auto key = CharacterFunctions::toLowerCase(k.getKeyCode());
        if (k.getModifiers().isCommandDown() && (key == 'z' || key == 'y'))
        {
            history(key == 'y' || k.getModifiers().isShiftDown());
            return true;
        }
        if (k.isKeyCode(KeyPress::spaceKey))
        {
            toggleListen();
            return true;
        }
        if (k.isKeyCode(KeyPress::deleteKey) || k.isKeyCode(KeyPress::backspaceKey))
        {
            erase();
            return true;
        }
        if (k.isKeyCode(KeyPress::leftKey) || k.isKeyCode(KeyPress::rightKey))
        {
            selectPrevious(k.isKeyCode(KeyPress::rightKey));
            return true;
        }
        return false;
    }
    void scanTransients()
    {
        if (scan)
            scan->cancel.store(true);
        scanHandled = false;
        onsets.clear();
        transients.setDescription({});
        scan = std::make_shared<Scan>();
        const auto task = scan;
        const auto file = model->folder;
        const auto range = sourceRange();
        auto c = draft;
        c.beat = 0;
        c.elastic = {};
        c.timeLocked = false;
        c.offset = range.getStart();
        c.length = range.getLength();
        pool.addJob([task, file, c = std::move(c)] {
            Session raw;
            raw.folder = file;
            raw.bpm = 60.;
            raw.bars = jmax(1, int(std::ceil(c.length / 4.)));
            auto t = makeTrack("audio", "Source", 0);
            t.clips = {c};
            raw.tracks = {std::move(t)};
            beatmap::Analysis a;
            auto r = beatmap::analyse(raw, 0, 0, jmax(.001, c.length / 8.), a,
                                      [task] { return task->cancel.load(); });
            if (r.wasOk())
                for (const auto &hit : a.candidates)
                    task->onsets.push_back(c.offset + hit.seconds);
            else
                task->error = r.getErrorMessage();
            task->done.store(true, std::memory_order_release);
        });
    }
    void refreshTransients(Range<double> previous, Range<double> current)
    {
        if (std::abs(previous.getStart() - current.getStart()) > 1.e-8 ||
            std::abs(previous.getEnd() - current.getEnd()) > 1.e-8)
            scanTransients();
    }
    const Clip &auditionClip() const
    {
        return version.getSelectedId() == 2 ? original : draft;
    }
    void seek(double seconds)
    {
        cursor = sourceRange().clipValue(seconds);
        if (player.playing() && loaded)
        {
            const auto &which = loaded->saved ? original : draft;
            const auto beat = jlimit(0., which.length, elastic::localBeatAt(draft, cursor, map));
            player.seek(map.secondsBetween(which.beat, which.beat + beat));
        }
        repaint(plotArea);
    }
    void setPlaybackCursor()
    {
        const auto &which = loaded->saved ? original : draft;
        const auto local =
            jlimit(0., which.length, map.beatAfterSeconds(which.beat, player.position()) - which.beat);
        cursor = elastic::sourceAt(draft, jmin(local, draft.length), map);
    }
    void toggleListen()
    {
        if (player.playing() || wantPlay)
            stopPreview();
        else
            requestPlay();
    }
    void requestPlay()
    {
        if (!makePrint || !valid || closed)
            return;
        if (beginPlay && !beginPlay())
        {
            status = "Finish recording before auditioning.";
            repaint();
            return;
        }
        wantPlay = true;
        const bool saved = version.getSelectedId() == 2;
        auto &existing = cache[saved ? 1 : 0];
        if (existing && (saved || existing->revision == revision))
        {
            playFile(existing);
            return;
        }
        listen.setButtonText("Stop");
        listen.glyph = ui::Icon::stop;
        listen.active = true;
        listen.repaint();
        status = "Preparing local audition...";
        repaint();
        if (loading)
            return;
        loading = std::make_shared<Print>();
        loading->revision = revision;
        loading->saved = saved;
        auto pending = loading;
        makePrint(auditionClip(), pending->path, [pending](String error) {
            pending->error = std::move(error);
            pending->done.store(true, std::memory_order_release);
        });
    }
    void playFile(const std::shared_ptr<Print> &print)
    {
        if (!wantPlay || closed)
            return;
        if (loaded != print)
        {
            auto r = player.load(print->path);
            if (r.failed())
            {
                stopPreview();
                status = r.getErrorMessage();
                repaint();
                return;
            }
            loaded = print;
        }
        const auto &c = print->saved ? original : draft;
        double beat = elastic::localBeatAt(draft, cursor, map);
        if (beat >= c.length - 1.e-7)
            beat = 0;
        auto r = player.play(map.secondsBetween(c.beat, c.beat + jlimit(0., c.length, beat)));
        if (r.failed())
        {
            stopPreview();
            status = r.getErrorMessage();
        }
        else
        {
            wantPlay = false;
            listen.setButtonText("Stop");
            listen.glyph = ui::Icon::stop;
            listen.active = true;
            status = print->saved ? "Auditioning saved clip" : "Auditioning edited clip";
        }
        listen.repaint();
        repaint();
    }
    void timerCallback() override
    {
        if (closed)
            return;
        if (publishing && publishing->done.load(std::memory_order_acquire))
        {
            auto completed = std::move(publishing);
            if (completed->error.isEmpty())
            {
                if (dismiss)
                    dismiss();
                return;
            }
            status = completed->error;
            sync();
        }
        if (scan && !scanHandled && scan->done.load(std::memory_order_acquire))
        {
            scanHandled = true;
            onsets = std::move(scan->onsets);
            transients.setDescription(String(onsets.size()) + " detected source transients");
            if (scan->error.isNotEmpty())
            {
                transients.setTooltip(scan->error);
                if (status.isEmpty())
                    status = scan->error;
            }
            repaint();
        }
        if (loading && loading->done.load(std::memory_order_acquire))
        {
            auto complete = std::move(loading);
            const bool current = complete->saved || complete->revision == revision;
            if (current && complete->error.isEmpty())
            {
                cache[complete->saved ? 1 : 0] = complete;
                if (!complete->saved)
                    collectPrintedWave(complete);
            }
            const bool selectedVersion = (version.getSelectedId() == 2) == complete->saved;
            if (wantPlay && current && selectedVersion && !complete->error.isEmpty())
            {
                stopPreview();
                status = complete->error;
                repaint();
            }
            else if (wantPlay)
            {
                if (current && selectedVersion)
                    playFile(complete);
                else
                    requestPlay();
            }
        }
        if (!showsPrint && printedWave && printedWave->isFullyLoaded() && printedWave->getNumChannels() > 0)
        {
            showsPrint = true;
            describeDestination();
            repaint(plotArea);
        }
        if (player.playing())
        {
            setPlaybackCursor();
            repaint(plotArea);
        }
        else if (listen.active && !wantPlay)
        {
            stopPreview();
            status = {};
            repaint();
        }
    }
    void changeListenerCallback(ChangeBroadcaster *) override
    {
        repaint(plotArea);
    }
    void drawLanes(Graphics &g);
};
void WarpPanel::drawLanes(Graphics &g)
{
    if (!valid)
        return;
    const auto rawVisible = sourceView();
    const auto beatVisible = Range<double>(viewStart, viewStart + span);
    auto labelAt = [&](const String &s, int px, int y, Rectangle<int> area, Colour ink) {
        const int w = GlyphArrangement::getStringWidthInt(brand::mono(10.8f), s) + 6;
        auto left = jlimit(area.getX(), jmax(area.getX(), area.getRight() - w), px - w / 2);
        arrangementGraphics::metric(g, s, {left, y, w, 15}, 10.8f, ink, Justification::centred);
    };
    for (bool raw : {true, false})
    {
        auto ink = raw ? sourceInk : targetInk;
        auto bounds = (raw ? sourceLane : beatLane).getBounds();
        auto row = bounds.withLeft(plotArea.getX());
        auto where = graph(raw);
        g.setColour(tile);
        g.fillRoundedRectangle(row.toFloat(), 4.f);
        auto title = row.withRight(bounds.getX()).reduced(8, 3);
        ui::label(g, raw ? "Source" : "Clip grid", title.withHeight(23), 14.5f, ink, true);
        ui::label(g,
                  raw ? (draft.takes.size() > 1 ? "Comp (s)" : "Seconds")
                      : (showsPrint ? "Rendered audio" : "Mapped envelope"),
                  title.withY(title.getY() + 22).withHeight(15), 11.5f, ui::quiet);
        g.setColour(ui::line);
        g.drawVerticalLine(bounds.getX(), float(row.getY() + 3), float(row.getBottom() - 3));
        auto audio = where.withTrimmedTop(20).withTrimmedBottom(10);
        if (raw)
        {
            const double ideal = rawVisible.getLength() * 82. / jmax(1, where.getWidth());
            const double scale = std::pow(10., std::floor(std::log10(jmax(1.e-7, ideal))));
            double step = scale;
            for (double n : {1., 2., 5., 10.})
                if (scale * n >= ideal)
                {
                    step = scale * n;
                    break;
                }
            for (double at = std::ceil(rawVisible.getStart() / step) * step; at <= rawVisible.getEnd() + 1.e-10;
                 at += step)
            {
                const int px = roundToInt(x(at, true));
                g.setColour(ui::line.withAlpha(.64f));
                g.drawVerticalLine(px, float(audio.getY()), float(bounds.getBottom() - 1));
                labelAt(number(at, 3) + " s", px, bounds.getY() + 1, where, ui::dim);
            }
        }
        else
        {
            const int first = map.barAt(draft.beat + viewStart),
                      last = map.barAt(draft.beat + viewStart + span);
            const int skip = jmax(1, int(std::ceil(double(last - first) * 56. / jmax(1, where.getWidth()))));
            for (int bar = first; bar <= last + 1; bar += skip)
            {
                const double at = map.barStart(bar) - draft.beat, end = map.barStart(bar + 1) - draft.beat;
                if (at >= beatVisible.getStart() - 1.e-9 && at <= beatVisible.getEnd() + 1.e-9)
                {
                    const int px = roundToInt(x(at, false));
                    g.setColour(ui::line.brighter(.12f));
                    g.drawVerticalLine(px, float(bounds.getY() + 17), float(bounds.getBottom() - 1));
                    labelAt(String(bar + 1) + ".1", px, bounds.getY() + 1, where, ui::text);
                }
                const auto meter = map.meterAt(map.barStart(bar));
                const double pulse = 4. / meter.denominator;
                if (skip == 1 && pulse * where.getWidth() / span > 12.)
                    for (double b = at + pulse; b < end - 1.e-8; b += pulse)
                    {
                        if (!beatVisible.contains(b))
                            continue;
                        auto px = roundToInt(x(b, false));
                        g.setColour(ui::line.withAlpha(.63f));
                        g.drawVerticalLine(px, float(audio.getY()), float(bounds.getBottom() - 1));
                        if (pulse * where.getWidth() / span > 53.)
                            labelAt(String(bar + 1) + "." + String(1 + roundToInt((b - at) / pulse)), px,
                                    bounds.getY() + 1, where, ui::quiet);
                    }
            }
        }
        if (!raw && showsPrint && printedWave)
        {
            const int channels = jmin(2, printedWave->getNumChannels());
            for (int ch = 0; ch < channels; ++ch)
            {
                auto lane = audio.withTop(audio.getY() + ch * audio.getHeight() / channels)
                                .withBottom(audio.getY() + (ch + 1) * audio.getHeight() / channels);
                g.setColour(ink.withAlpha(.18f));
                g.drawHorizontalLine(lane.getCentreY(), float(lane.getX()), float(lane.getRight()));
                g.setColour(ink.withAlpha(ch ? .75f : .92f));
                drawBeatWaveform(g, *printedWave, lane, ch, float(gain), map, draft.beat, 0.,
                                 [&](int px) { return draft.beat + valueAt(float(px), false); });
            }
        }
        auto sourcePart = [&](const String &name, double fileOffset, double low, double high,
                              int takeIndex = -1) {
            if (high <= low)
                return;
            const auto it = waves.find(name);
            if (it == waves.end() || it->second->getNumChannels() <= 0)
                return;
            auto f = [&](double b) { return raw ? elastic::sourceAt(draft, b, map) : b; };
            const int left = jlimit(where.getX(), where.getRight(), roundToInt(x(f(low), raw)));
            const int right = jlimit(where.getX(), where.getRight(), roundToInt(x(f(high), raw)));
            auto region = audio.withLeft(left).withRight(right);
            if (region.isEmpty())
                return;
            if (takeIndex >= 0)
            {
                g.setColour(takeLaneColour(size_t(takeIndex)).withAlpha(.84f));
                g.fillRect(left, audio.getBottom() + 5, right - left, 2);
            }
            if (!raw && showsPrint)
                return;
            int chans = jmin(2, it->second->getNumChannels());
            for (int ch = 0; ch < chans; ++ch)
            {
                auto l = region.withTop(audio.getY() + ch * audio.getHeight() / chans)
                             .withBottom(audio.getY() + (ch + 1) * audio.getHeight() / chans);
                g.setColour(ink.withAlpha(.18f));
                g.drawHorizontalLine(l.getCentreY(), float(left), float(right));
                g.setColour(ink.withAlpha(ch ? .75f : .92f));
                if (raw)
                {
                    double a = fileOffset + valueAt(float(left), true),
                           b = fileOffset + valueAt(float(right), true);
                    if (b > jmax(0., a))
                        it->second->drawChannel(g, l, jmax(0., a), b, ch, float(gain));
                }
                else
                    drawClipWaveform(g, *it->second, l, ch, float(gain), map, draft, fileOffset,
                                     [&](int px) { return draft.beat + valueAt(float(px), false); });
            }
        };
        if (draft.takes.empty())
            sourcePart(draft.file, 0., 0., draft.length);
        else
            for (auto &seg : compRanges)
            {
                if (seg.endBeat <= viewStart || seg.startBeat >= viewStart + span)
                    continue;
                auto it = std::find_if(draft.takes.begin(), draft.takes.end(),
                                       [&](const auto &t) { return t.id == seg.takeId; });
                if (it != draft.takes.end())
                    sourcePart(it->file, it->offset - it->start, seg.startBeat, seg.endBeat,
                               int(it - draft.takes.begin()));
            }
        if (raw && transients.getToggleState())
        {
            auto h = std::lower_bound(onsets.begin(), onsets.end(), rawVisible.getStart());
            int lastX = -20;
            for (; h != onsets.end() && *h <= rawVisible.getEnd(); ++h)
            {
                const auto px = roundToInt(x(*h, true));
                if (px < lastX + 3)
                    continue;
                lastX = px;
                g.setColour(sourceInk.withAlpha(.66f));
                g.drawVerticalLine(px, float(audio.getBottom()), float(audio.getBottom() + 4));
            }
        }
        auto cx = x(raw ? cursor : elastic::localBeatAt(draft, cursor, map), raw);
        if (cx >= where.getX() && cx <= where.getRight())
        {
            g.setColour(ui::text.withAlpha(.83f));
            g.drawVerticalLine(roundToInt(cx), float(bounds.getY() + 1), float(bounds.getBottom() - 1));
        }
    }
    if (!draft.elastic.enabled)
        return;
    auto first = std::lower_bound(draft.elastic.markers.begin(), draft.elastic.markers.end(),
                                  draft.elastic.viewStart + viewStart - 1.e-8,
                                  [](const auto &m, double b) { return m.beat < b; });
    int lastPixel = -40;
    for (auto it = first;
         it != draft.elastic.markers.end() && it->beat <= draft.elastic.viewStart + viewStart + span + 1.e-8;
         ++it)
    {
        const int i = int(it - draft.elastic.markers.begin());
        const auto beat = it->beat - draft.elastic.viewStart;
        float sx = x(it->sourceSeconds, true), bx = x(beat, false);
        if (i != selected && bx < lastPixel + 3.f)
            continue;
        lastPixel = roundToInt(bx);
        auto ink = i == selected ? accent : interior(i) ? ui::accent : ui::quiet;
        g.setColour(ink.withAlpha(i == selected ? .88f : .42f));
        g.drawLine(sx, float(connector.getY()), bx, float(connector.getBottom()), i == selected ? 2.f : 1.2f);
        g.drawVerticalLine(roundToInt(sx), float(sourceLane.getY() + 18), float(sourceLane.getBottom() - 1));
        g.drawVerticalLine(roundToInt(bx), float(beatLane.getY() + 1), float(beatLane.getBottom() - 2));
        g.setColour(ink);
        g.fillEllipse(sx - 3.6f, float(sourceLane.getBottom()) - 7.5f, 7.2f, 7.2f);
        Path flag;
        flag.startNewSubPath(bx - 4.5f, float(beatLane.getY()));
        flag.lineTo(bx + 4.5f, float(beatLane.getY()));
        flag.lineTo(bx, float(beatLane.getY() + 6));
        flag.closeSubPath();
        g.fillPath(flag);
    }
}
WarpWindow::WarpWindow(const Session &session, int tr, int ci, AudioDeviceManager &devices, Render render,
                       Apply apply, Begin begin)
    : DocumentWindow("Elastic audio", ui::bg, closeButton | maximiseButton)
{
    setUsingNativeTitleBar(true);
    auto owner = std::make_unique<WarpPanel>(session, tr, ci, devices, std::move(render), std::move(apply),
                                             std::move(begin));
    panel = owner.get();
    panel->dismiss = [this] { closeButtonPressed(); };
    setContentOwned(owner.release(), true);
    setResizable(true, false);
    setResizeLimits(650, 415, 1800, 1200);
    centreWithSize(950, 568);
    setVisible(true);
}
WarpWindow::~WarpWindow()
{
    if (panel)
        panel->close();
    clearContentComponent();
    panel = nullptr;
}
bool WarpWindow::setDraftClip(const Clip &c)
{
    return panel && panel->setDraft(c);
}
void WarpWindow::setQuantizeAction(std::function<void()> cb)
{
    if (panel)
        panel->setQuantize(std::move(cb));
}
void WarpWindow::setApplyAsync(AsyncApply cb, std::function<void()> cancel)
{
    if (panel)
        panel->setAsync(std::move(cb), std::move(cancel));
}
void WarpWindow::stopPreview()
{
    if (panel)
        panel->stopPreview();
}
void WarpWindow::closeButtonPressed()
{
    if (panel)
        panel->close();
    setVisible(false);
}
} // namespace studio
