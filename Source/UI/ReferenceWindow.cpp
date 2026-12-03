#include "ReferenceWindow.h"
#include "ControlRoom.h"
#include "../Engine/StereoMonitor.h"
#include "Theme.h"
#include "../Engine/ReferenceAudition.h"
#include "../Engine/ReferenceToneMatch.h"
#include <cmath>

namespace studio
{
namespace
{
using namespace juce;
const Colour surface(0xff10131a), raised(0xff1c2029), rule(0xff363d49), paper(0xffeeeff5), muted(0xffaeb5c2),
    iris(0xffc0b4ff), mint(0xff7bdcc4);

void line(Graphics &g, const String &s, Rectangle<int> r, Font font, Colour colour,
          Justification align = Justification::centredLeft)
{
    g.setColour(colour);
    g.setFont(font);
    g.drawText(s, r, align, true);
}
String gainText(float v)
{
    return String(std::abs(v) < .05f ? 0.f : v, 1) + " dB";
}

struct Scan final : juce::Thread
{
    Scan(std::array<File, 2> sources, unsigned id, std::shared_ptr<void> temporary, bool preserveRelativeLevels,
         reference::FrameWindows frames)
        : Thread("Undercut reference measurement"), files(std::move(sources)), generation(id), lease(std::move(temporary)),
          relativeLevels(preserveRelativeLevels), windows(std::move(frames))
    {
    }
    ~Scan() override
    {
        signalThreadShouldExit();
        stopThread(-1);
    }
    void run() override
    {
        result = reference::analyse(
            files[0], files[1], pair, [this] { return threadShouldExit(); },
            [this](double x) { progress.store(float(x), std::memory_order_relaxed); }, relativeLevels, windows);
        completed.store(true, std::memory_order_release);
    }
    std::array<File, 2> files;
    unsigned generation;
    std::shared_ptr<void> lease;
    bool relativeLevels;
    reference::FrameWindows windows;
    std::atomic<float> progress{0};
    std::atomic<bool> completed{false};
    Result result = Result::ok();
    reference::Pair pair;
};

struct ToneScan final : juce::Thread
{
    ToneScan(reference::Pair sources, reference::Section span, unsigned id)
        : Thread("Undercut reference tone match"), pair(std::move(sources)), section(span), generation(id)
    {
    }
    ~ToneScan() override
    {
        signalThreadShouldExit();
        stopThread(-1);
    }
    void run() override
    {
        result = reference::measureToneMatch(
            pair, section, match, [this] { return threadShouldExit(); },
            [this](double x) { progress.store(float(x), std::memory_order_relaxed); });
        completed.store(true, std::memory_order_release);
    }
    reference::Pair pair;
    reference::Section section;
    unsigned generation;
    std::atomic<float> progress{0};
    std::atomic<bool> completed{false};
    Result result = Result::ok();
    reference::ToneMatch match;
};
} // namespace

class ReferencePanel final : public Component, private Timer, private AudioIODeviceCallback
{
  public:
    ReferencePanel(Engine &e, std::function<bool()> onStart, File receiptFolder,
                   std::function<void()> monitorChanged)
        : engine(e), devices(e.devices()), beginAudition(std::move(onStart)), onMonitorChanged(std::move(monitorChanged)),
          receiptDirectory(std::move(receiptFolder))
    {
        setOpaque(true);
        setWantsKeyboardFocus(true);
        for (auto *c : std::initializer_list<Component *>{
                 &loadA, &loadB, &switchA, &switchB, &play, &replay, &loop, &setIn, &setOut, &full, &blind,
                 &choose, &reveal, &named, &saveTrial, &saveComparison, &differenceButton, &toneButton, &position, &monitor, &status,
                 &speaker, &reviewA, &reviewB, &placeTake, &attachTake, &placeOnTrack, &compareExcerpt, &backToTakes})
            addAndMakeVisible(c);
        speaker.setTitle("Reference playback speaker mode");
        speaker.setTooltip("Choose the Control Room speaker mode for both sources while keeping the shared playhead.");
        speaker.onClick = [this] {
            showMonitorOptions(speaker, engine, [safe = SafePointer<ReferencePanel>(this)] {
                if (!safe)
                    return;
                safe->refreshSpeaker();
                if (safe->onMonitorChanged)
                    safe->onMonitorChanged();
            }, false);
        };
        refreshSpeaker();
        loadA.onClick = [this] { browse(0); };
        loadB.onClick = [this] { browse(1); };
        switchA.onClick = [this] { listenTo(0, true); };
        switchB.onClick = [this] { listenTo(1, true); };
        reviewA.setTooltip("Reopen the saved draft used for A in Generate.");
        reviewB.setTooltip("Reopen the saved draft used for B in Generate.");
        reviewA.onClick = [this] { requestDraftReview(0); };
        reviewB.onClick = [this] { requestDraftReview(1); };
        placeTake.setTitle("Place selected take excerpt at the arrangement playhead");
        placeTake.setTooltip("Add the selected side's audible In/Out on a new track at its source speed.");
        placeTake.onClick = [this] { requestTakePlacement(reviewTake.place, TakePlacement::newTrack); };
        attachTake.setTitle("Add selected excerpt to the selected clip's takes");
        attachTake.setTooltip("Add the audible In/Out as an alternate lane at the arrangement playhead inside the selected clip. The current comp stays audible.");
        attachTake.onClick = [this] { requestTakePlacement(reviewTake.attach, TakePlacement::clipTake); };
        placeOnTrack.setTitle("Place the selected excerpt on an existing audio track");
        placeOnTrack.setTooltip("Choose an editable audio track. The excerpt uses the arrangement playhead and the track's mix settings.");
        placeOnTrack.onClick = [this] { chooseTakeTrack(TakePlacement::existingTrack); };
        compareExcerpt.setTooltip("Hear the selected In/Out in the current song before placing it at the arrangement playhead.");
        compareExcerpt.onClick = [this] { chooseTakeTrack(TakePlacement::mixPreview); };
        backToTakes.setTooltip("Return to the same source takes, selected side, and listening range.");
        backToTakes.onClick = [this] {
            if (auto resume = returnToTakes)
                if (auto result = resume(); result.failed())
                    message(result.getErrorMessage());
        };
        differenceButton.setTitle("Listen to matched difference A minus B");
        differenceButton.setTooltip("Hear the matched A minus B at the shared playhead, with a fixed 6 dB monitor trim.");
        differenceButton.onClick = [this] { toggleDifference(); };
        toneButton.onClick = [this] { startToneMatch(); };
        play.primary = true;
        play.onClick = [this] { togglePlay(); };
        replay.setTooltip("Replay both renders from the section start");
        replay.onClick = [this]
        {
            cursor = in;
            if (deck)
                updateSection();
            else
                start();
        };
        loop.onClick = [this]
        {
            looping = !looping;
            loop.active = looping;
            if (deck)
                updateSection();
            refresh();
        };
        setIn.onClick = [this]
        {
            if (ready && cursor < out - .05)
            {
                if (in != cursor) cancelTakeReview();
                in = cursor;
                updateSection();
            }
            else
                message("Move the cursor before the section end.");
        };
        setOut.onClick = [this]
        {
            if (ready && cursor > in + .05)
            {
                if (out != cursor) cancelTakeReview();
                out = cursor;
                updateSection();
            }
            else
                message("Move the cursor after the section start.");
        };
        full.onClick = [this]
        {
            if (ready)
            {
                if (in != 0 || out != pair.seconds) cancelTakeReview();
                in = 0;
                out = pair.seconds;
                updateSection();
            }
        };
        blind.onClick = [this] { startTrial(); };
        choose.onClick = [this]
        {
            const auto listened = listenedSeconds();
            if (!trial.concealed() || listened[0] <= 0 || listened[1] <= 0)
                return;
            trial.preference = selected;
            decision.chosenAt = Time::getCurrentTime();
            decision.section = {in, out, deck ? deck->position() : cursor, looping};
            decision.listenedSeconds = listened;
            decision.monitorDb = float(monitor.getValue());
            decision.conversionHeadroomDb = deck ? deck->conversionHeadroomDb() : lastGuard;
            decision.outputRate = deck ? deck->sampleRate() : lastRate;
            decision.speakerMode = monitorName(engine.monitorMode());
            decision.speakerDim = engine.monitorDim();
            decision.speakerBand = monitorBandName(engine.monitorBand());
            message("Preference " + slotName(selected) + " selected. Reveal when ready.");
            refresh();
        };
        reveal.onClick = [this]
        {
            trial.revealed = true;
            message(trial.preference >= 0 ? "Preferred " + slotName(trial.preference) + "  /  " +
                                                displayName(trial.sourceFor(trial.preference))
                                          : "Mapping revealed.");
            refresh();
        };
        saveTrial.onClick = [this] { chooseReceipt(); };
        saveTrial.setTooltip(
            "Save the revealed mapping and your recorded preference as a new local JSON file.");
        saveComparison.onClick = [this] { saveTakeComparison(); };
        saveComparison.setTooltip("Keep this comparison and its In/Out for later.");
        named.onClick = [this]
        {
            stopAudition();
            trial.reset();
            ++trialToken;
            heard = {};
            decision = {};
            listenTo(0);
            message("Named comparison.");
            refresh();
        };
        position.setSliderStyle(Slider::LinearHorizontal);
        position.setTextBoxStyle(Slider::NoTextBox, false, 0, 0);
        position.setTitle("Shared playhead");
        position.setTooltip(
            "Seek both renders from their first decoded sample. Use exports with a shared time origin.");
        position.setColour(Slider::trackColourId, iris);
        position.setRange(0, 1, .001);
        position.onValueChange = [this]
        {
            if (!syncing && ready)
            {
                cursor = position.getValue();
                if (deck)
                    updateSection();
                repaint(transportArea);
            }
        };
        monitor.setTitle("Audition monitor attenuation");
        monitor.setTooltip("Additional gain applied equally to A and B. Starts at -12 dB.");
        monitor.setSliderStyle(Slider::LinearHorizontal);
        monitor.setTextBoxStyle(Slider::TextBoxRight, false, 64, 22);
        monitor.setRange(-60., 0., .5);
        monitor.setValue(-12, dontSendNotification);
        monitor.setTextValueSuffix(" dB");
        monitor.setColour(Slider::trackColourId, mint);
        monitor.onValueChange = [this]
        {
            if (deck)
                deck->setMonitor(float(monitor.getValue()));
        };
        status.setColour(Label::textColourId, muted);
        status.setFont(brand::font(13));
        status.setJustificationType(Justification::centredLeft);
        message("Choose two local renders. Undercut measures their shared duration before enabling playback.");
        refresh();
        setSize(820, 450);
        startTimerHz(24);
    }
    ~ReferencePanel() override
    {
        stopTimer();
        stopAudition();
        if (scan)
            scan->signalThreadShouldExit();
        scan.reset();
        toneScan.reset();
    }

    void stopAudition()
    {
        if (attached)
        {
            detachMonitorSource(devices, this);
            attached = false;
        }
        if (deck)
        {
            cursor = deck->position();
            if (trial.blind)
                heard = listenedSeconds();
            lastGuard = deck->conversionHeadroomDb();
            lastRate = deck->sampleRate();
            deck.reset();
            message("Reference playback paused.");
            syncPosition();
        }
        deviceChanged.store(false);
        refresh();
    }
    void resized() override
    {
        auto r = getLocalBounds().reduced(18, 0);
        header = r.removeFromTop(55);
        auto top = header.reduced(0, 12);
        if (trial.blind)
        {
            named.setBounds(top.removeFromRight(105));
            top.removeFromRight(7);
        }
        blind.setBounds(top.removeFromRight(121));
        if (compareExcerpt.isVisible() || backToTakes.isVisible())
            top.removeFromRight(8);
        compareExcerpt.setBounds(top.removeFromRight(compareExcerpt.isVisible() ? 175 : 0));
        backToTakes.setBounds(top.removeFromRight(backToTakes.isVisible() ? 153 : 0));
        r.removeFromTop(8);
        auto cards = r.removeFromTop(jlimit(96, 142, getHeight() / 4) + (placeTake.isVisible() ? 25 : 0));
        int half = (cards.getWidth() - 10) / 2;
        card[0] = cards.removeFromLeft(half);
        cards.removeFromLeft(10);
        card[1] = cards;
        for (int i = 0; i < 2; ++i)
        {
            auto box = card[size_t(i)].reduced(10, 7);
            const auto top = box.removeFromTop(24);
            (i ? loadB : loadA).setBounds(top.withTrimmedLeft(top.getWidth() - 86));
            const bool wideAction = cueReview == ReferenceWindow::CueReview::replacement ||
                                    cueReview == ReferenceWindow::CueReview::instrumentPart ||
                                    cueReview == ReferenceWindow::CueReview::timelineExcerpt ||
                                    cueReview == ReferenceWindow::CueReview::sectionPlacement ||
                                    cueReview == ReferenceWindow::CueReview::partRevision;
            const int reviewWidth = (i && wideAction) || cueReview == ReferenceWindow::CueReview::partAlternates ? 148 : 122;
            (i ? reviewB : reviewA).setBounds(top.withTrimmedLeft(top.getWidth() - reviewWidth));
            auto actions = box.removeFromBottom(26);
            (i ? switchB : switchA).setBounds(actions.removeFromRight(92));
            if (i == placementSide() && placeTake.isVisible())
                placeTake.setBounds(actions.removeFromLeft(162));
        }
        r.removeFromTop(10);
        transportArea = r.removeFromTop(102);
        auto t = transportArea.reduced(12, 5);
        auto first = t.removeFromTop(32);
        play.setBounds(first.removeFromLeft(75));
        first.removeFromLeft(5);
        replay.setBounds(first.removeFromLeft(70));
        first.removeFromLeft(5);
        loop.setBounds(first.removeFromLeft(66));
        first.removeFromLeft(8);
        speaker.setBounds(first.removeFromLeft(140));
        placeOnTrack.setBounds(first.removeFromRight(164));
        auto slider = t.removeFromTop(27);
        position.setBounds(slider);
        auto keys = t.removeFromTop(27);
        saveComparison.setBounds(keys.removeFromRight(139));
        setIn.setBounds(keys.removeFromLeft(60));
        keys.removeFromLeft(4);
        setOut.setBounds(keys.removeFromLeft(60));
        keys.removeFromLeft(4);
        full.setBounds(keys.removeFromLeft(80));
        keys.removeFromLeft(9);
        attachTake.setBounds(keys.removeFromLeft(164));
        r.removeFromTop(10);
        auto controls = r.removeFromTop(41);
        meterLabel = controls.removeFromLeft(92);
        monitor.setBounds(controls.removeFromLeft(jmin(232, controls.getWidth() / 2)));
        auto namedTools = controls;
        differenceButton.setBounds(namedTools.removeFromRight(132).reduced(0, 5));
        namedTools.removeFromRight(7);
        toneButton.setBounds(namedTools.removeFromRight(141).reduced(0, 5));
        saveTrial.setBounds(controls.getX() + std::max(0, controls.getWidth() - 110), controls.getY() + 5, 110,
                            controls.getHeight() - 10);
        reveal.setBounds(controls.removeFromRight(78).reduced(0, 5));
        controls.removeFromRight(6);
        choose.setBounds(controls.removeFromRight(110).reduced(0, 5));
        r.removeFromTop(4);
        status.setBounds(r.removeFromTop(jmin(42, r.getHeight())));
        footer = r;
    }
    void paint(Graphics &g) override
    {
        g.fillAll(surface);
        line(g, "Reference A/B", header.withTrimmedRight(245), brand::font(24, true), paper);
        for (int i = 0; i < 2; ++i)
        {
            auto area = card[size_t(i)];
            const auto c = i ? mint : iris;
            g.setColour(raised);
            g.fillRoundedRectangle(area.toFloat(), 5);
            g.setColour(selected == i && ready && !differenceOn ? c.withAlpha(.85f) : rule);
            g.drawRoundedRectangle(area.toFloat().reduced(.6f), 5, 1.2f);
            auto body = area.reduced(12, 7);
            line(g, slotName(i), body.removeFromTop(23), brand::mono(15), c);
            const auto physical = trial.sourceFor(i);
            const auto name = trial.concealed() ? String("Hidden source") : displayName(physical);
            line(g, name, body.removeFromTop(24), brand::font(17, true), paper);
            if (ready && !trial.concealed())
            {
                const auto &file = pair.sources[size_t(physical)];
                const auto loudness = std::isfinite(file.integrated) ? String(file.integrated, 1) + " LUFS" : "Below loudness gate";
                auto info = loudness + "    " + String(file.sampleRate / 1000., 1) +
                            " kHz    " + (file.channels == 1 ? "Mono" : "Stereo");
                line(g, info, body.removeFromTop(17), brand::mono(11.4f), muted);
                if (placeTake.isVisible() && placementSide() == i)
                    body.removeFromBottom(27);
                if (body.getHeight() >= 16)
                    line(g, "Trim " + gainText(Decibels::gainToDecibels(file.gain)), body.withTrimmedRight(97),
                         brand::mono(11.2f), muted);
            }
            else if (trial.concealed())
                line(g, "Matched", body.withTrimmedRight(98), brand::font(12.5f), muted);
        }
        g.setColour(raised);
        g.fillRoundedRectangle(transportArea.toFloat(), 5);
        auto t = transportArea.reduced(13, 6);
        line(g, reference::timeText(cursor) + "  /  " + reference::timeText(ready ? pair.seconds : 0),
             t.removeFromTop(31).withTrimmedLeft(235), brand::mono(15), paper, Justification::centredRight);
        t.removeFromTop(27);
        line(g, "In " + reference::timeText(in) + "    Out " + reference::timeText(out), t.withTrimmedLeft(209),
             brand::mono(11.5f), muted, Justification::centredRight);
        line(g, "Monitor trim", meterLabel, brand::font(13, true), paper);
        if (ready && footer.getHeight() > 16)
        {
            auto summary = pair.keepRelativeLevels ? String("Project balance  /  Shared output trim")
                : "Shared match  " + String(pair.matchedLufs, 1) + " LUFS   /   " + reference::timeText(pair.seconds) +
                    (pair.windows[0] || pair.windows[1] ? " timeline" : " measured");
            if (differenceOn && deck)
            {
                const auto residual = deck->differencePeak();
                if (residual == 0.f)
                    summary += "   /   Residual peak  Digital null";
                else if (residual > 0.f)
                    summary += "   /   Residual peak " + String(20.f * std::log10(residual), 1) + " dBFS";
            }
            else if (deck && deck->conversionHeadroomDb() < -.05f)
                summary += "   /   Rate-conversion headroom " + gainText(deck->conversionHeadroomDb());
            line(g, summary, footer.withHeight(20), brand::mono(11.1f), muted);
        }
    }

    bool keyPressed(const KeyPress &k) override
    {
        if (!ready || k.getModifiers().isAnyModifierKeyDown())
            return false;
        if (k.getKeyCode() == KeyPress::spaceKey)
        {
            togglePlay();
            return true;
        }
        const auto key = CharacterFunctions::toLowerCase(k.getTextCharacter());
        if (key == (trial.blind ? 'x' : 'a'))
        {
            listenTo(0, true);
            return true;
        }
        if (key == (trial.blind ? 'y' : 'b'))
        {
            listenTo(1, true);
            return true;
        }
        if (!trial.blind && !relativeLevels && key == 'd')
        {
            toggleDifference();
            return true;
        }
        return false;
    }

    void setSources(const File &a, const File &b, std::shared_ptr<void> temporary = {},
                    bool preserveRelativeLevels = false, ReferenceWindow::ReviewDraft review = {},
                    ReferenceWindow::CueReview kind = ReferenceWindow::CueReview::savedDrafts,
                    ReferenceWindow::TakeReview takeReview = {})
    {
        stopAudition();
        sourceLease = std::move(temporary);
        reviewDraft = std::move(review);
        reviewTake = std::move(takeReview);
        takeTrackChoices = {};
        returnToTakes = {};
        cueReview = kind;
        reviewingDraft = placingTake = false;
        savingTakeComparison = false;
        relativeLevels = preserveRelativeLevels;
        trial.reset();
        heard = {};
        decision = {};
        ++trialToken;
        selected = relativeLevels && sourceLease ? 1 : 0;
        differenceOn = false;
        ready = false;
        cursor = in = out = 0;
        files = {a, b};
        ++generation;
        if (scan)
            scan->signalThreadShouldExit();
        if (toneScan)
            toneScan->signalThreadShouldExit();
        pending = a != File() && b != File();
        const bool replacement = cueReview == ReferenceWindow::CueReview::replacement;
        const bool version = cueReview == ReferenceWindow::CueReview::version;
        const bool comp = cueReview == ReferenceWindow::CueReview::audioComp;
        const bool placingCue = cueReview == ReferenceWindow::CueReview::sectionPlacement;
        const bool mastering = cueReview == ReferenceWindow::CueReview::masterDelivery;
        const bool part = cueReview == ReferenceWindow::CueReview::instrumentPart;
        const bool excerpt = cueReview == ReferenceWindow::CueReview::timelineExcerpt;
        const bool alternates = cueReview == ReferenceWindow::CueReview::partAlternates;
        const bool revisingPart = cueReview == ReferenceWindow::CueReview::partRevision;
        const bool savedFit = cueReview == ReferenceWindow::CueReview::savedFitAudition;
        const bool onExistingTrack = reviewTake.partDestination.isNotEmpty();
        const bool savedCuePair = cueReview == ReferenceWindow::CueReview::savedCuePlacement;
        placeTake.setTitle(replacement ? "Update the placed cue from B" : savedCuePair ? "Apply the selected saved cue draft"
                                         : "Place selected take excerpt at the arrangement playhead");
        placeTake.setTooltip(replacement ? "Apply the exact replacement heard in B to the placed cue. In and Out only change listening."
                            : savedCuePair ? "Apply the exact editable cue fit heard on the selected side. In and Out only change listening."
                                           : "Add the selected side's audible In/Out on a new track at its source speed.");
        reviewA.setButtonText(savedFit ? "Review fit A" : alternates ? (onExistingTrack ? "Place A on track" : "Place A on new track") : mastering ? "Adjust target" :
                              reviewTake.applyEffect ? "Apply settings A" : reviewTake ? "Review take A" : "Review draft A");
        reviewB.setButtonText(savedFit ? "Review fit B" : reviewTake.applyEffect ? "Apply settings B" :
                              reviewTake ? "Review take B" : version ? "Open B as a new mix" :
                              comp ? "Use B in comp" :
                              mastering ? "Save this WAV" :
                              revisingPart ? "Update clip from B" :
                              excerpt ? "Place excerpt from B" :
                              placingCue ? "Place fit from B" :
                              part || alternates ? (onExistingTrack ? "Place B on track" : "Place B on new track") :
                              replacement ? "Review replacement" : "Review draft B");
        reviewA.setTooltip(alternates ? "Place the exact reviewed instrument part heard in A into the arrangement."
                                      : mastering ? "Try another delivery target using the captured source render."
                                      : reviewTake.applyEffect ? "Use the captured settings heard in A on the original effect."
                                      : reviewTake ? "Open the take and this In/Out range in the excerpt editor."
                                      : "Reopen the saved draft used for A in Generate.");
        reviewB.setTooltip(reviewTake.applyEffect ? "Use the captured settings heard in B on the original effect."
                                      : reviewTake ? "Open the take and this In/Out range in the excerpt editor."
                                      : version ? "Create and open a separate editable mix from the version heard in B."
                                      : comp ? "Apply B across the full compared beat range. In/Out only changes listening."
                                      : mastering ? "Save the exact encoded WAV heard in B."
                                      : revisingPart ? "Update the placed clip with the timing and pitch heard in B."
                                      : excerpt ? "Place the excerpt heard in B at its original speed. In and Out only change listening."
                                      : placingCue ? "Place the editable section fit heard in B. In and Out only change listening."
                                      : part || alternates ? "Place the exact reviewed instrument part heard in B into the arrangement."
                                      : replacement ? "Open the alternate heard in B for editing and explicit replacement."
                                                    : "Reopen the saved draft used for B in Generate.");
        message(!pending ? "Choose the second render to measure the pair."
                         : relativeLevels ? juce::String::fromUTF8(u8"Checking peaks at the project’s levels…")
                                       : "Measuring loudness over the common timeline...");
        startScan();
        resized();
        refresh();
    }
    void load(int slot, const File &f)
    {
        if (sourceLease) return;
        if (slot == 0)
            setSources(f, files[1]);
        else if (slot == 1)
            setSources(files[0], f);
    }

    void close()
    {
        if (sourceLease) setSources({}, {});
        else stopAudition();
    }

    void setTakeTrackChoices(ReferenceWindow::TakeTrackChoices choices)
    {
        takeTrackChoices = std::move(choices);
        refresh();
    }

    std::function<void()> captureTakeComparisonForReturn()
    {
        if (!ready || !sourceLease || !takeTrackChoices || trial.blind) return {};
        auto saved = reviewTake;
        saved.savedRange = Range<double>{in, out};
        saved.readySummary = "Source comparison restored at its previous In/Out.";
        return [safe = SafePointer<ReferencePanel>(this), files = files, lease = sourceLease,
                saved = std::move(saved), choices = takeTrackChoices, side = selected] {
            if (!safe) return;
            safe->setSources(files[0], files[1], lease, false, {}, ReferenceWindow::CueReview::savedDrafts, saved);
            safe->selected = side;
            safe->setTakeTrackChoices(choices);
        };
    }
    void setTakeComparisonReturn(std::function<Result()> resume)
    {
        returnToTakes = std::move(resume);
        refresh();
    }

  private:
    Engine &engine;
    AudioDeviceManager &devices;
    std::function<bool()> beginAudition;
    std::function<void()> onMonitorChanged;
    File receiptDirectory;
    std::array<double, 2> heard{};
    reference::TrialDecision decision;
    double lastRate = 0;
    float lastGuard = 0;
    unsigned trialToken = 0;
    std::array<File, 2> files;
    std::shared_ptr<void> sourceLease;
    ReferenceWindow::ReviewDraft reviewDraft;
    ReferenceWindow::TakeReview reviewTake;
    ReferenceWindow::TakeTrackChoices takeTrackChoices;
    std::function<Result()> returnToTakes;
    ReferenceWindow::CueReview cueReview = ReferenceWindow::CueReview::savedDrafts;
    bool reviewingDraft = false, placingTake = false, savingTakeComparison = false;
    unsigned reviewToken = 0;
    bool relativeLevels = false;
    reference::Pair pair;
    reference::Trial trial;
    std::unique_ptr<Scan> scan;
    std::unique_ptr<ToneScan> toneScan;
    std::unique_ptr<reference::Player> deck;
    std::unique_ptr<FileChooser> chooser;
    std::atomic<bool> deviceChanged{false};
    unsigned generation = 0;
    int selected = 0;
    bool ready = false, pending = false, attached = false, looping = false, syncing = false, differenceOn = false;
    double cursor = 0, in = 0, out = 0;
    ui::Button loadA{"Load A...", ui::Icon::folder}, loadB{"Load B...", ui::Icon::folder}, switchA{"Listen A"},
        switchB{"Listen B"}, differenceButton{String::fromUTF8("Listen A−B")},
        toneButton{"Match A to B...", ui::Icon::save};
    ui::Button reviewA{"Review draft A"}, reviewB{"Review draft B"};
    ui::Button placeTake{"Place A at playhead", ui::Icon::add};
    ui::Button placeOnTrack{"Place A on track", ui::Icon::add};
    ui::Button compareExcerpt{String::fromUTF8(u8"Compare excerpt in mix…")};
    ui::Button backToTakes{"Back to take A/B"};
    ui::Button attachTake{"Add A as clip take", ui::Icon::add};
    ui::Button saveComparison{"Save comparison", ui::Icon::save};
    ui::Button play{"Play", ui::Icon::play}, replay{"Replay", ui::Icon::rewind}, loop{"Loop", ui::Icon::loop},
        setIn{"Set in"}, setOut{"Set out"}, full{"Full length"}, blind{"Start blind trial"},
        named{"Named view"}, choose{"Prefer X"}, reveal{"Reveal"}, saveTrial{"Save trial...", ui::Icon::save};
    ui::Button speaker{"Stereo"};
    Slider position, monitor;
    Label status;
    Rectangle<int> header, transportArea, meterLabel, footer;
    std::array<Rectangle<int>, 2> card;
    void refreshSpeaker()
    {
        const auto mode = engine.monitorMode();
        const auto dim = engine.monitorDim();
        const auto band = engine.monitorBand();
        const auto flag = band == MonitorBand::full ? String{} : String::fromUTF8(" · ") + monitorBandName(band);
        const auto label = (mode == MonitorMode::stereo && band != MonitorBand::full ? monitorBandName(band)
                                : monitorName(mode) + flag) + (dim ? String::fromUTF8(" · Dim") : String{});
        if (speaker.getButtonText() == label)
            return;
        speaker.active = mode != MonitorMode::stereo || band != MonitorBand::full || dim;
        speaker.setButtonText(label);
        speaker.repaint();
    }
    String slotName(int slot) const
    {
        return trial.blind ? (slot ? "Y" : "X") : (slot ? "B" : "A");
    }
    void message(const String &s)
    {
        status.setText(s, dontSendNotification);
        status.setTooltip(s);
    }
    String displayName(int physical) const
    {
        const auto& label = reviewTake.labels[size_t(physical)];
        if (label.isNotEmpty()) return label;
        auto file = files[size_t(physical)];
        auto other = files[size_t(1 - physical)];
        if (file == File())
            return "Choose a render";
        auto name = file.getFileName();
        auto otherName = other.getFileName();
        while (file != other && name.equalsIgnoreCase(otherName))
        {
            auto next = file.getParentDirectory(), otherNext = other.getParentDirectory();
            if (next == file || otherNext == other)
                break;
            file = next;
            other = otherNext;
            name = file.getFileName() + "/" + name;
            otherName = other.getFileName() + "/" + otherName;
        }
        return name;
    }
    void listenTo(int slot, bool playIfStopped = false)
    {
        if (placingTake && slot != selected) cancelTakeReview();
        const auto wasDifference = differenceOn;
        differenceOn = false;
        selected = slot;
        if (deck)
        {
            deck->setDifference(false);
            deck->select(trial.sourceFor(slot));
            if (wasDifference)
                message("Auditioning the matched renders.");
        }
        else if (playIfStopped)
            start();
        refresh();
    }
    void toggleDifference()
    {
        if (!ready || trial.blind)
            return;
        differenceOn = !differenceOn;
        if (deck)
        {
            deck->setDifference(differenceOn);
            message(differenceOn ? "Auditioning the level-matched difference." : "Auditioning the matched renders.");
        }
        else if (differenceOn)
            start();
        refresh();
    }
    void requestDraftReview(int side)
    {
        const bool replacement = cueReview == ReferenceWindow::CueReview::replacement;
        const bool version = cueReview == ReferenceWindow::CueReview::version;
        const bool comp = cueReview == ReferenceWindow::CueReview::audioComp;
        const bool mastering = cueReview == ReferenceWindow::CueReview::masterDelivery;
        const bool part = cueReview == ReferenceWindow::CueReview::instrumentPart;
        const bool excerpt = cueReview == ReferenceWindow::CueReview::timelineExcerpt;
        const bool placingCue = cueReview == ReferenceWindow::CueReview::sectionPlacement;
        const bool revisingPart = cueReview == ReferenceWindow::CueReview::partRevision;
        const bool savedFit = cueReview == ReferenceWindow::CueReview::savedFitAudition;
        const bool placingPart = part || excerpt || placingCue || revisingPart || cueReview == ReferenceWindow::CueReview::partAlternates;
        if (!isPositiveAndBelow(side, 2) || (reviewTake.reviewSides && !(*reviewTake.reviewSides)[size_t(side)]) ||
            !ready || !sourceLease ||
            (!reviewTake.applyEffect && !reviewTake &&
             (!reviewDraft || !(relativeLevels || version || comp || mastering || placingPart))) ||
            trial.blind || reviewingDraft || ((replacement || version || comp || part || excerpt || placingCue || revisingPart) && side != 1)) return;
        stopAudition();
        if (auto apply = reviewTake.applyEffect)
        {
            const auto result = apply(side);
            message(result.wasOk() ? "Applied the captured settings from " + slotName(side) + "." : result.getErrorMessage());
            refresh();
            return;
        }
        reviewingDraft = true;
        message(savedFit ? "Opening the saved fit from " + slotName(side) + "..."
                           : reviewTake ? "Opening take " + slotName(side) + juce::String::fromUTF8(u8" for excerpt review…")
                           : version ? juce::String::fromUTF8(u8"Opening the saved mix as an editable copy…")
                           : comp ? juce::String::fromUTF8(u8"Applying B across the compared range…")
                           : mastering ? (side == 0 ? "Opening the delivery settings..." : "Saving the auditioned WAV...")
                           : revisingPart ? "Updating the fitted clip..."
                           : excerpt ? "Placing the excerpt heard in B..."
                           : placingCue ? "Placing the section fit heard in B..."
                           : placingPart ? "Placing the reviewed instrument part..."
                           : replacement ? juce::String::fromUTF8(u8"Reopening the alternate heard in B…")
                                         : "Reopening saved draft " + slotName(side) + juce::String::fromUTF8(u8"…"));
        refresh();
        auto safe = SafePointer<ReferencePanel>(this);
        auto current = [safe, expected = generation, request = ++reviewToken] {
            return safe && safe->isShowing() && safe->generation == expected &&
                   safe->reviewToken == request && safe->reviewingDraft;
        };
        auto complete = [safe, current, comp, placingPart, revisingPart, excerpt, placingCue, savedFit, side](String issue) {
            if (!current()) return;
            safe->reviewingDraft = false;
            if ((comp || placingPart) && issue.isEmpty())
            {
                safe->reviewDraft = {};
                safe->message(revisingPart ? "Updated the fitted clip from B." :
                              excerpt ? "Placed the excerpt heard in B." :
                              placingCue ? "Placed the section fit heard in B." :
                              placingPart ? (side == 0 ? "Placed the instrument part heard in A."
                                                       : "Placed the instrument part heard in B.")
                                          : "Applied B across the compared comp range.");
            }
            else safe->message(savedFit && issue.isEmpty() ? String("Saved fit opened for editing.") : issue);
            safe->refresh();
        };
        const auto takeReview = reviewTake.open;
        const auto draftReview = reviewDraft;
        const auto result = takeReview ? takeReview(side, {in, out}, current, complete)
                                       : draftReview(side, current, complete);
        if (result.failed()) complete(result.getErrorMessage());
    }
    void saveTakeComparison()
    {
        if (!ready || !sourceLease || !reviewTake.saveComparison || savingTakeComparison || trial.blind) return;
        savingTakeComparison = true;
        message(juce::String::fromUTF8(u8"Checking the source files and saving this comparison…"));
        refresh();
        auto safe = SafePointer<ReferencePanel>(this);
        auto done = [safe, expected = generation](String issue) {
            if (!safe || safe->generation != expected) return;
            safe->savingTakeComparison = false;
            const auto kind = safe->cueReview;
            const bool fitted = kind == ReferenceWindow::CueReview::instrumentPart || kind == ReferenceWindow::CueReview::partAlternates ||
                                kind == ReferenceWindow::CueReview::partRevision;
            const auto saved = fitted ? juce::String("Audition saved. Open it from Generate > Take actions > Saved fit auditions.")
                : safe->reviewTake ? juce::String::fromUTF8(u8"Comparison saved. Reopen it from Generate’s Take actions.")
                                   : "Comparison saved. Right-click Compare in the main window to reopen it.";
            safe->message(issue.isEmpty() ? saved : issue);
            safe->refresh();
        };
        if (auto result = reviewTake.saveComparison({in, out}, done); result.failed()) done(result.getErrorMessage());
    }
    int placementSide() const
    {
        return cueReview == ReferenceWindow::CueReview::replacement ? 1 : selected;
    }
    bool canPlaceTake(const ReferenceWindow::PlaceTake& action) const
    {
        if (!ready || !sourceLease || !action || reviewingDraft || trial.blind) return false;
        if (cueReview == ReferenceWindow::CueReview::savedCuePlacement ||
            cueReview == ReferenceWindow::CueReview::replacement) return true;
        const auto index = size_t(selected);
        const auto& source = pair.sources[index];
        const auto frames = pair.windows[index] ? pair.windows[index]->getLength() : source.samples;
        return source.sampleRate > 0. && in < std::min(out, double(frames) / source.sampleRate);
    }
    enum class TakePlacement { newTrack, existingTrack, clipTake, mixPreview };

    void chooseTakeTrack(TakePlacement destination)
    {
        if (!takeTrackChoices || !canPlaceTake(reviewTake.place)) return;
        const auto comparing = destination == TakePlacement::mixPreview;
        auto tracks = takeTrackChoices(comparing);
        if (tracks.empty())
        {
            message("Choose Place at playhead to create a track, or add an editable audio track.");
            return;
        }
        PopupMenu destinations;
        for (int i = 0; i < int(tracks.size()); ++i)
            destinations.addItem(i + 1, tracks[size_t(i)].label);
        destinations.showMenuAsync(PopupMenu::Options().withTargetComponent(comparing ? &compareExcerpt : &placeOnTrack),
            [safe = SafePointer<ReferencePanel>(this), tracks = std::move(tracks), destination, source = generation,
             slot = selected, range = Range<double>{in, out}](int choice) {
                if (!safe || !safe->isShowing() || safe->generation != source ||
                    !isPositiveAndBelow(choice - 1, int(tracks.size()))) return;
                if (safe->selected != slot || Range<double>{safe->in, safe->out} != range)
                {
                    safe->message("The Reference side or range changed. Choose the track again.");
                    return;
                }
                safe->requestTakePlacement(std::move(tracks[size_t(choice - 1)].place), destination);
            });
    }

    void requestTakePlacement(ReferenceWindow::PlaceTake action, TakePlacement destination)
    {
        if (!canPlaceTake(action)) return;
        stopAudition();
        reviewingDraft = placingTake = true;
        const bool cue = cueReview == ReferenceWindow::CueReview::savedCuePlacement;
        const bool replacement = cueReview == ReferenceWindow::CueReview::replacement;
        const bool comparing = destination == TakePlacement::mixPreview;
        message(replacement ? "Updating the cue from B..." : cue ? "Applying the auditioned cue draft..."
                    : comparing ? "Preparing the excerpt in the mix..."
                    : juce::String::fromUTF8(u8"Checking the take before placing its excerpt…"));
        refresh();
        auto safe = SafePointer<ReferencePanel>(this);
        const auto side = placementSide();
        auto current = [safe, expected = generation, request = ++reviewToken, slot = selected] {
            return safe && safe->isShowing() && safe->generation == expected &&
                   safe->reviewToken == request && safe->placingTake && safe->selected == slot;
        };
        auto done = [safe, current, destination, cue, replacement, side](Result result) {
            if (!current()) return;
            safe->reviewingDraft = safe->placingTake = false;
            if (result.wasOk())
            {
                if (cue || replacement) safe->reviewTake.place = {};
                if (replacement) safe->reviewDraft = {};
            }
            safe->message(result.failed() ? result.getErrorMessage()
                          : replacement ? "Updated the cue from B. Undo restores the previous cue."
                          : cue ? "Applied the saved cue fit heard in " + safe->slotName(side) + "."
                          : destination == TakePlacement::mixPreview ? "The excerpt is ready in the mix."
                          : destination == TakePlacement::clipTake ? "The excerpt is available in the selected clip's takes."
                          : destination == TakePlacement::existingTrack ? "Placed the excerpt on the chosen audio track."
                                   : "Placed the excerpt at the arrangement playhead.");
            safe->refresh();
        };
        if (auto result = action(side, {in, out}, current, done); result.failed()) done(result);
    }
    void refresh()
    {
        for (int i = 0; i < 2; ++i)
        {
            auto &button = i ? switchB : switchA;
            button.setButtonText("Listen " + slotName(i));
            auto tip = trial.concealed() ? "Switch to " + slotName(i) + " at the shared playhead"
                                         : files[size_t(trial.sourceFor(i))].getFullPathName();
            if (ready && !trial.concealed())
            {
                const auto &source = pair.sources[size_t(trial.sourceFor(i))];
                tip += "\nSample peak " + String(Decibels::gainToDecibels(source.samplePeak), 2) +
                       " dBFS    /    True peak " + String(Decibels::gainToDecibels(source.truePeak), 2) +
                       " dBTP (8x)";
            }
            button.setTooltip(tip);
            button.active = ready && selected == i && !differenceOn;
            button.setEnabled(ready);
            button.repaint();
        }
        loadA.setVisible(!trial.blind && !sourceLease);
        loadB.setVisible(!trial.blind && !sourceLease);
        const bool mastering = cueReview == ReferenceWindow::CueReview::masterDelivery;
        const bool alternates = cueReview == ReferenceWindow::CueReview::partAlternates;
        const bool savedCuePair = cueReview == ReferenceWindow::CueReview::savedCuePlacement;
        for (auto* button : {&reviewA, &reviewB})
        {
            const bool allowed = (!reviewTake.reviewSides || (*reviewTake.reviewSides)[button == &reviewA ? 0 : 1]) &&
                (button == &reviewB || cueReview == ReferenceWindow::CueReview::savedDrafts || mastering || alternates ||
                 cueReview == ReferenceWindow::CueReview::savedFitAudition || savedCuePair);
            button->setVisible(sourceLease && (reviewTake.applyEffect || reviewTake ||
                               (reviewDraft && (relativeLevels || cueReview == ReferenceWindow::CueReview::version ||
                                                cueReview == ReferenceWindow::CueReview::audioComp || mastering ||
                                                cueReview == ReferenceWindow::CueReview::instrumentPart ||
                                                cueReview == ReferenceWindow::CueReview::timelineExcerpt ||
                                                cueReview == ReferenceWindow::CueReview::sectionPlacement ||
                                                cueReview == ReferenceWindow::CueReview::partRevision || alternates))) &&
                               !trial.blind && allowed);
            button->setEnabled(ready && !reviewingDraft && !trial.blind && allowed);
        }
        differenceButton.setVisible(!trial.blind && !relativeLevels);
        differenceButton.setEnabled(ready && !trial.blind);
        differenceButton.active = ready && differenceOn;
        differenceButton.repaint();
        refreshToneButton();
        named.setVisible(trial.blind);
        blind.setVisible(!relativeLevels);
        blind.setEnabled(ready && !relativeLevels);
        blind.setButtonText(trial.blind ? "New blind trial" : "Start blind trial");
        choose.setVisible(trial.concealed());
        choose.setEnabled(canChoose());
        choose.setTooltip("Audition both slots, then record the one you prefer.");
        saveTrial.setVisible(!sourceLease && trial.blind && trial.revealed && trial.preference >= 0);
        saveComparison.setVisible(sourceLease && bool(reviewTake.saveComparison) && !trial.blind);
        saveComparison.setEnabled(ready && !savingTakeComparison);
        placeTake.setVisible(sourceLease && bool(reviewTake.place) && !trial.blind);
        placeTake.setEnabled(canPlaceTake(reviewTake.place));
        placeTake.setButtonText(cueReview == ReferenceWindow::CueReview::replacement ? "Update cue from B"
                               : savedCuePair ? "Apply draft " + slotName(selected)
                                           : "Place " + slotName(selected) + " at playhead");
        attachTake.setVisible(sourceLease && bool(reviewTake.attach) && !trial.blind);
        attachTake.setEnabled(canPlaceTake(reviewTake.attach));
        attachTake.setButtonText("Add " + slotName(selected) + " as clip take");
        placeOnTrack.setVisible(sourceLease && bool(takeTrackChoices) && !trial.blind);
        placeOnTrack.setEnabled(canPlaceTake(reviewTake.place));
        placeOnTrack.setButtonText("Place " + slotName(selected) + juce::String::fromUTF8(u8" on track…"));
        compareExcerpt.setVisible(placeOnTrack.isVisible());
        compareExcerpt.setEnabled(canPlaceTake(reviewTake.place));
        backToTakes.setVisible(sourceLease && bool(returnToTakes));
        backToTakes.setEnabled(!reviewingDraft);
        choose.setButtonText("Prefer " + slotName(selected));
        reveal.setVisible(trial.concealed());
        reveal.setEnabled(trial.preference >= 0);
        for (auto *b : {&play, &replay, &loop, &setIn, &setOut, &full})
            b->setEnabled(ready);
        play.setButtonText(deck ? "Pause" : "Play");
        play.glyph = deck ? ui::Icon::pause : ui::Icon::play;
        loop.active = looping;
        loop.repaint();
        position.setEnabled(ready);
        resized();
        repaint();
    }
    std::array<double, 2> listenedSeconds() const
    {
        auto total = heard;
        if (deck && trial.blind)
        {
            const auto live = deck->listenedSeconds();
            for (int i = 0; i < 2; ++i)
                total[size_t(i)] += live[size_t(i)];
        }
        return total;
    }
    bool canChoose() const
    {
        const auto time = listenedSeconds();
        return trial.concealed() && time[0] > 0 && time[1] > 0;
    }
    void refreshToneButton()
    {
        const bool enough = out-in >= reference::ToneMatch::minimumSeconds;
        toneButton.setVisible(!trial.blind && !relativeLevels);
        toneButton.setEnabled(ready && !trial.blind && enough && !toneScan);
        toneButton.setButtonText(toneScan ? "Measuring tone..." : "Match A to B...");
        toneButton.setTooltip(enough ? "Estimate broad tonal changes to A using B over the In/Out span, "
                                       "then save editable bands as a Spectral EQ preset."
                                     : "Select at least one second to compare tone.");
    }
    bool toneIsCurrent(unsigned id, reference::Section section) const
    {
        return ready && !trial.blind && id == generation && section.start == in && section.end == out;
    }
    void startToneMatch()
    {
        if (!ready || trial.blind || toneScan || out-in < reference::ToneMatch::minimumSeconds)
            return;
        toneScan = std::make_unique<ToneScan>(pair, reference::Section{in,out,cursor,looping}, generation);
        if (toneScan->startThread())
            message("Measuring tone over the selected span...");
        else
        {
            toneScan.reset();
            message("Could not start the tone measurement worker.");
        }
        refreshToneButton();
    }
    void chooseTonePreset(const reference::ToneMatch &match, unsigned id, reference::Section section)
    {
        auto folder = pair.sources[0].file.getParentDirectory();
        chooser = std::make_unique<FileChooser>("Save Spectral EQ tone match",
                                                folder.getNonexistentChildFile("Tone match A to B", ".vstpreset", false),
                                                "*.vstpreset");
        const auto estimate = "Estimated tone difference " + String(match.beforeDb,1) + " to " +
                              String(match.estimatedAfterDb,1) + " dB across " + String(match.measuredBands) + " bands.";
        message(estimate);
        chooser->launchAsync(
            FileBrowserComponent::saveMode | FileBrowserComponent::canSelectFiles,
            [safe = SafePointer<ReferencePanel>(this), id, section, match, estimate](const FileChooser &f)
            {
                if (!safe || f.getResult() == File())
                    return;
                if (!safe->toneIsCurrent(id,section))
                {
                    safe->message("The reference span changed. Measure the tone match again.");
                    return;
                }
                auto destination = f.getResult();
                if (!destination.hasFileExtension("vstpreset"))
                    destination = destination.withFileExtension(".vstpreset");
                const auto saved = reference::saveToneMatchPreset(destination,match);
                safe->message(saved.wasOk() ? "Saved " + destination.getFileName() + "  /  " + estimate
                                            : saved.getErrorMessage());
            });
    }
    void chooseReceipt()
    {
        if (!trial.blind || !trial.revealed || trial.preference < 0)
            return;
        auto folder = receiptDirectory == File() ? File::getSpecialLocation(File::userDocumentsDirectory)
                                                 : receiptDirectory;
        if (auto made = folder.createDirectory(); made.failed())
        {
            message(made.getErrorMessage());
            return;
        }
        auto stem = "Reference trial " + Time::getCurrentTime().formatted("%Y-%m-%d %H%M%S");
        chooser = std::make_unique<FileChooser>("Save blind trial receipt",
                                                folder.getNonexistentChildFile(stem, ".json", false), "*.json");
        const auto token = trialToken;
        chooser->launchAsync(
            FileBrowserComponent::saveMode | FileBrowserComponent::canSelectFiles,
            [safe = SafePointer<ReferencePanel>(this), token](const FileChooser &f)
            {
                if (!safe || token != safe->trialToken || f.getResult() == File())
                    return;
                auto dest = f.getResult();
                if (!dest.hasFileExtension("json"))
                    dest = dest.withFileExtension(".json");
                auto result = reference::saveTrialReceipt(dest, safe->pair, safe->trial, safe->decision);
                safe->message(result.wasOk() ? "Saved " + dest.getFileName() : result.getErrorMessage());
            });
    }
    void browse(int physical)
    {
        auto initial = files[size_t(physical)];
        if (initial == File{} && files[size_t(1-physical)].existsAsFile())
            initial = files[size_t(1-physical)].getParentDirectory();
        if (initial == File{} && receiptDirectory != File{})
        {
            auto prints = receiptDirectory.getParentDirectory().getChildFile("Mixdowns");
            if (prints.isDirectory()) initial = prints;
        }
        chooser = std::make_unique<FileChooser>("Choose a local reference render", initial,
                                                "*.wav;*.aif;*.aiff;*.flac;*.mp3;*.ogg");
        chooser->launchAsync(FileBrowserComponent::openMode | FileBrowserComponent::canSelectFiles,
                             [safe = SafePointer<ReferencePanel>(this), physical](const FileChooser &f)
                             {
                                 if (safe && f.getResult().existsAsFile())
                                     safe->load(physical, f.getResult());
                             });
    }
    void startScan()
    {
        if (scan || !pending)
            return;
        pending = false;
        scan = std::make_unique<Scan>(files, generation, sourceLease, relativeLevels, reviewTake.windows);
        if (!scan->startThread())
        {
            scan.reset();
            message("Could not start the measurement worker.");
        }
    }
    void startTrial()
    {
        if (!ready)
            return;
        stopAudition();
        cancelTakeReview();
        if (toneScan)
            toneScan->signalThreadShouldExit();
        trial.start(Random::getSystemRandom().nextBool());
        ++trialToken;
        heard = {};
        decision = {};
        selected = 0;
        differenceOn = false;
        cursor = in;
        message("Blind trial. Listen to X and Y, choose a preference, then reveal the sources.");
        refresh();
    }
    void updateSection()
    {
        if (!ready)
            return;
        cursor = jlimit(in, out, cursor);
        if (deck)
            deck->setSection({in, out, cursor, looping});
        if (toneScan && !toneIsCurrent(toneScan->generation,toneScan->section))
            toneScan->signalThreadShouldExit();
        refreshToneButton();
        syncPosition();
        repaint(transportArea);
    }
    void cancelTakeReview()
    {
        if ((!reviewTake && !placingTake) || !reviewingDraft) return;
        reviewingDraft = placingTake = false;
        ++reviewToken;
        refresh();
    }
    void syncPosition()
    {
        ScopedValueSetter<bool> guard(syncing, true);
        position.setValue(cursor, dontSendNotification);
    }
    void togglePlay()
    {
        if (deck)
        {
            stopAudition();
            syncPosition();
        }
        else
            start();
    }
    void start()
    {
        if (!ready)
            return;
        auto *device = devices.getCurrentAudioDevice();
        if (!device || device->getActiveOutputChannels().isZero())
        {
            message("Choose an output device in Audio and MIDI settings.");
            return;
        }
        if (beginAudition && !beginAudition())
        {
            message("Finish recording before starting a reference audition.");
            return;
        }
        if (cursor < in || cursor >= out - .00001)
            cursor = in;
        String err;
        deck = reference::Player::open(pair, device->getCurrentSampleRate(), {in, out, cursor, looping},
                                       trial.sourceFor(selected), float(monitor.getValue()), err);
        if (!deck)
        {
            message(trial.concealed()
                        ? "A source changed or could not be opened. Return to Named view to reload."
                        : err);
            return;
        }
        deviceChanged.store(false);
        deck->setDifference(differenceOn && !trial.blind);
        attachMonitorSource(devices, this);
        attached = true;
        message(trial.concealed() ? "Blind audition running."
                                 : differenceOn ? "Auditioning the level-matched difference."
                                 : relativeLevels ? "Auditioning at the relative project levels."
                                               : "Auditioning the matched renders.");
        refresh();
    }
    void audioDeviceAboutToStart(AudioIODevice *device) override
    {
        if (deck && std::abs(device->getCurrentSampleRate() - deck->sampleRate()) > .01)
            deviceChanged.store(true);
    }
    void audioDeviceStopped() override
    {
        deviceChanged.store(true);
    }
    void audioDeviceIOCallbackWithContext(const float *const *, int, float *const *output, int outs, int count,
                                          const AudioIODeviceCallbackContext &) override
    {
        float *l = nullptr;
        float *r = nullptr;
        for (int c = 0; c < outs; ++c)
            if (output[c])
            {
                std::fill_n(output[c], count, 0.f);
                if (!l)
                    l = output[c];
                else if (!r)
                    r = output[c];
            }
        if (deck && !deviceChanged.load(std::memory_order_relaxed) && l)
            deck->render(l, r, count);
    }
    void timerCallback() override
    {
        refreshSpeaker();
        if (scan && scan->completed.load(std::memory_order_acquire))
        {
            if (scan->generation == generation)
            {
                if (scan->result.wasOk())
                {
                    pair = scan->pair;
                    ready = true;
                    in = cursor = 0;
                    out = pair.seconds;
                    if (const auto span = reviewTake.savedRange)
                    {
                        ready = span->getStart() >= 0. && span->getEnd() <= pair.seconds + 1.e-9 &&
                                span->getEnd() > span->getStart();
                        if (ready)
                        {
                            in = cursor = span->getStart();
                            out = std::min(span->getEnd(), pair.seconds);
                        }
                    }
                    position.setRange(0, pair.seconds, .001);
                    message(!ready ? "The saved In/Out is outside the common duration."
                            : reviewTake.readySummary.isNotEmpty() ? reviewTake.readySummary
                            : reviewTake.savedRange ? "Saved comparison reopened at its original In/Out."
                            : pair.windows[0] || pair.windows[1] ? "Matched at the source starts. The shorter excerpt ends in silence."
                            : pair.keepRelativeLevels ? "A is the current mix. B is the draft in context."
                                                      : "Matched to the quieter render over their shared duration.");
                    syncPosition();
                }
                else
                    message(scan->result.getErrorMessage());
            }
            scan.reset();
            startScan();
            refresh();
        }
        else if (scan && scan->generation == generation)
            message("Measuring loudness  " + String(roundToInt(scan->progress.load() * 100)) + "%");
        if (toneScan && toneScan->completed.load(std::memory_order_acquire))
        {
            auto measured = std::move(toneScan);
            refreshToneButton();
            if (isShowing() && toneIsCurrent(measured->generation,measured->section))
            {
                if (measured->result.failed())
                    message(measured->result.getErrorMessage());
                else if (!measured->match.hasCorrection())
                    message("The selected span needs no broad EQ correction.");
                else
                    chooseTonePreset(measured->match,measured->generation,measured->section);
            }
        }
        else if (toneScan && toneIsCurrent(toneScan->generation,toneScan->section))
            message("Measuring tone  " + String(roundToInt(toneScan->progress.load() * 100)) + "%");
        if (deck)
        {
            if (deviceChanged.load() || deck->failed() || deck->ended())
            {
                const auto info = deviceChanged.load() ? "Output device changed. Press Play to resume."
                                  : deck->failed()     ? "A reference file could not be read."
                                                       : "Section complete.";
                stopAudition();
                message(info);
            }
            else
                cursor = deck->position();
        }
        if (trial.concealed())
            choose.setEnabled(canChoose());
        if (!position.isMouseButtonDown())
            syncPosition();
        repaint(transportArea);
        if (differenceOn)
            repaint(footer);
    }
};

ReferenceWindow::ReferenceWindow(Engine &engine, std::function<bool()> start, File receiptDirectory,
                                 std::function<void()> monitorChanged)
    : DocumentWindow("Reference A/B", surface, closeButton)
{
    setUsingNativeTitleBar(true);
    panel = new ReferencePanel(engine, std::move(start), std::move(receiptDirectory), std::move(monitorChanged));
    setContentOwned(panel, true);
    setResizable(true, false);
    setResizeLimits(650, 395, 1250, 720);
    centreWithSize(820, 450);
    setVisible(true);
}
ReferenceWindow::~ReferenceWindow()
{
    clearContentComponent();
}
void ReferenceWindow::setSources(const File &a, const File &b, std::shared_ptr<void> temporary,
                                 bool preserveRelativeLevels, ReviewDraft review, CueReview kind, TakeReview takeReview)
{
    panel->setSources(a, b, std::move(temporary), preserveRelativeLevels, std::move(review), kind, std::move(takeReview));
}
void ReferenceWindow::setTakeTrackChoices(TakeTrackChoices choices)
{
    panel->setTakeTrackChoices(std::move(choices));
}
std::function<void()> ReferenceWindow::captureTakeComparisonForReturn()
{
    return panel->captureTakeComparisonForReturn();
}
void ReferenceWindow::setTakeComparisonReturn(std::function<Result()> resume)
{
    panel->setTakeComparisonReturn(std::move(resume));
}
void ReferenceWindow::stopAudition()
{
    panel->stopAudition();
}
void ReferenceWindow::closeButtonPressed()
{
    panel->close();
    setVisible(false);
}
} // namespace studio
