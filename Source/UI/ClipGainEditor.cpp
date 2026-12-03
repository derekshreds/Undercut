#include "ClipGainEditor.h"
#include "../Model/BeatMapping.h"
#include "../Model/Elastic.h"
#include "../Model/Timeline.h"
#include "ArrangementGraphics.h"
#include "MeterGrid.h"
#include <cmath>

namespace studio
{
using namespace juce;
namespace
{
using arrangementGraphics::label;
using arrangementGraphics::metric;
const Colour base{0xff10161b}, surface{0xff18232a}, plotInk{0xff111b20}, grid{0xff314047}, bright{0xffedf6f0},
    mutedInk{0xffadbbbf}, teal{0xff7bdec6}, amber{0xfff5b57d}, purple{0xffb5a8ee};
constexpr double eps = 1.e-8;
const String dash = String::fromUTF8("—"), minusInfinity = String::fromUTF8("−∞"),
             dot = String::fromUTF8("  ·  ");
String number(double v, int places = 2)
{
    if (!std::isfinite(v))
        return minusInfinity;
    if (std::abs(v) < .5 * std::pow(10., -places))
        v = 0.;
    auto s = String(v, places);
    return places ? s.trimCharactersAtEnd("0").trimCharactersAtEnd(".") : String(roundToInt(v));
}
String dbText(float db)
{
    return (db > 0 ? "+" : "") + number(db, 2) + " dB";
}
std::optional<double> exactNumber(String value)
{
    value = value.trim();
    if (value.startsWithChar('+') || value.startsWithChar('-'))
        value = value.substring(1);
    if (value.isEmpty() || !value.containsAnyOf("0123456789") || !value.containsOnly("0123456789.") ||
        value.indexOfChar('.') != value.lastIndexOfChar('.'))
        return {};
    const double n = value.getDoubleValue();
    return std::isfinite(n) ? std::optional<double>(n) : std::nullopt;
}
void fieldStyle(TextEditor &text, const String &title, const String &tip)
{
    text.setTitle(title);
    text.setTooltip(tip);
    text.setSelectAllWhenFocused(true);
    text.setJustification(Justification::centred);
    text.setFont(brand::mono(12));
    text.setColour(TextEditor::backgroundColourId, plotInk);
    text.setColour(TextEditor::textColourId, bright);
    text.setColour(TextEditor::outlineColourId, grid);
    text.setColour(TextEditor::focusedOutlineColourId, teal);
}
void button(ui::Button &b, const String &title, const String &tip)
{
    b.setTitle(title);
    b.setTooltip(tip);
    b.setWantsKeyboardFocus(true);
}
void state(ui::Button &b, bool v)
{
    b.active = v;
    b.setToggleState(v, dontSendNotification);
    b.repaint();
}
const auto &nodeList(const Clip &c, bool ride)
{
    return ride ? c.gain.rideNodes : c.gain.nodes;
}
Range<int> visibleNodeIndices(const Clip &c, bool ride, double from, double to, const ConductorMap &map)
{
    const auto &nodes = nodeList(c, ride);
    const double first = elastic::sourceAt(c, from, map), last = elastic::sourceAt(c, to, map);
    const auto a = std::lower_bound(nodes.begin(), nodes.end(), first - 1.e-9,
                                    [](auto &n, double s) { return n.sourceSeconds < s; });
    const auto b =
        std::upper_bound(a, nodes.end(), last + 1.e-9, [](double s, auto &n) { return s < n.sourceSeconds; });
    return {int(a - nodes.begin()), int(b - nodes.begin())};
}
const ClipFade &fade(const Clip &c, bool incoming)
{
    return incoming ? c.gain.fadeIn : c.gain.fadeOut;
}
Track *findTrack(Session &s, const String &id)
{
    for (auto &t : s.tracks)
        if (t.id == id && t.type == "audio" && !t.freeze)
            return &t;
    return nullptr;
}
Clip *findClip(Track *t, const String &id)
{
    if (t)
        for (auto &c : t->clips)
            if (c.id == id)
                return &c;
    return nullptr;
}
} // namespace
struct ClipGainEditor::Print
{
    juce::File file = juce::File::getSpecialLocation(juce::File::tempDirectory)
                          .getChildFile("Undercut-clip-level-" + juce::Uuid().toString() + ".wav");
    ~Print() { file.deleteFile(); }
};
ClipGainEditor::ClipGainEditor(Session &s, String tid, String cid)
    : session(s), project(s.folder), trackId(std::move(tid)), clipId(std::move(cid)), map(s)
{
    setTitle("Clip gain and fades");
    setWantsKeyboardFocus(true);
    setOpaque(true);
    formats.registerBasicFormats();
    for (auto *v : std::initializer_list<Component *>{
             &layer,      &scale,     &clock, &waveZoom, &curve,    &shape, &fadeTarget, &pointPosition,
             &pointValue, &fadeValue, &trim,  &bypass,   &polarity, &mute,  &ab,         &play,
             &match,      &cross,     &add,   &remove,   &snap,     &wider, &closer,     &fitButton,
             &pointMenu,  &scroll})
        addAndMakeVisible(v);
    for (auto *region : {&waveRegion, &graphRegion})
    {
        addAndMakeVisible(region);
        region->setInterceptsMouseClicks(false, false);
    }
    waveRegion.setTitle("Clip stereo waveform");
    waveRegion.setDescription("Source and edited level by channel; amber handles edit fade duration.");
    graphRegion.setTitle("Clip gain envelope graph");
    graphRegion.setDescription(
        "Double-click to add points. Drag a point, or use the exact point position and gain fields.");
    arrangementGraphics::scrollbar(scroll);
    scroll.addListener(this);
    button(ab, "Audition original clip level",
           "Compare the source with the edited clip in the mix. Closing the editor restores the authored level.");
    button(play, "Play clip in mix", "Play the arrangement from this cursor, or stop playback (Space).");
    button(match, "Match clip levels", "Measure loudness and true peak, match a target or write a level ride.");
    button(cross, "Crossfade two audio clips", "Choose a neighboring audio clip and make a linked crossfade.");
    button(bypass, "Bypass clip gain and fades", "Keep these settings and bypass the complete clip-level stage.");
    button(polarity, "Invert clip polarity", "Invert the sign of both channels before track effects.");
    button(mute, "Mute audio clip", "Silence this clip while keeping its gain, edits and effects available.");
    button(pointMenu, "Choose clip envelope point",
           "Select an envelope point by position and gain, or use [ and ] on the graph.");
    pointMenu.onClick = [this] { browsePoints(); };
    button(add, "Add clip envelope point", "Add a point at the cursor, or double-click the envelope.");
    button(remove, "Remove clip envelope point", "Remove the selected point. Delete and Backspace also work.");
    button(snap, "Snap clip gain edits", "Use the project snap grid. Hold Alt while dragging for free timing.");
    snap.setClickingTogglesState(true);
    state(snap, true);
    snap.onClick = [this] { state(snap, snap.getToggleState()); };
    button(wider, "Zoom out clip gain", "Show a longer interval.");
    button(closer, "Zoom in clip gain", "Zoom around the edit cursor.");
    button(fitButton, "Fit clip gain view", "Show the entire clip.");
    wider.onClick = [this] { zoomAround(1.7, cursor); };
    closer.onClick = [this] { zoomAround(1. / 1.7, cursor); };
    fitButton.onClick = [this]
    {
        fit = true;
        setWindow(0, viewClip.length);
    };
    auto choice = [](ComboBox &box, const String &title, StringArray items, int id)
    {
        box.setTitle(title);
        box.addItemList(items, 1);
        box.setSelectedId(id, dontSendNotification);
    };
    waveZoom.setTitle("Clip waveform magnification");
    waveZoom.setTooltip("Magnify the stereo waveform for display without changing audio level.");
    for (int m : {1, 2, 4, 8, 16, 32})
        waveZoom.addItem(String(m) + "x", m);
    const auto *channel = track();
    int display = channel ? jlimit(1, 32, roundToInt(channel->waveformScale)) : 1;
    int best = 1;
    while (best < display && best < 32)
        best *= 2;
    waveZoom.setSelectedId(best, dontSendNotification);
    waveZoom.onChange = [this] { repaint(wave); };
    choice(layer, "Clip gain envelope layer", {"Manual", "Ride"}, 1);
    choice(clock, "Clip gain ruler", {"Bars / beats", "Elapsed time"}, 1);
    choice(scale, "Clip gain display range", {"Fine", "Standard", "Full range"}, 2);
    scale.setTooltip("Fine: +6 to -12 dB. Standard: +12 to -24 dB. Full range: +24 to -96 dB.");
    choice(curve, "Clip node interpolation", {"Linear dB", "Hold", "Smooth"}, 1);
    choice(shape, "Clip fade shape", {"Linear", "Equal power", "Smooth"}, 2);
    choice(fadeTarget, "Selected clip fade", {"Fade in", "Fade out"}, 1);
    layer.onChange = [this]
    {
        if (loading)
            return;
        cancelPreview();
        ride = layer.getSelectedId() == 2;
        selectPoint(-1);
        repaint();
    };
    clock.onChange = [this]
    {
        if (!loading)
        {
            dirtyWave = true;
            updateControls();
            repaint();
        }
    };
    scale.onChange = [this]
    {
        int id = scale.getSelectedId();
        floorDb = id == 1 ? -12.f : id == 3 ? -96.f : -24.f;
        ceilDb = id == 1 ? 6.f : id == 3 ? 24.f : 12.f;
        repaint();
    };
    fadeTarget.onChange = [this]
    {
        if (!loading)
        {
            updateControls();
            repaint();
        }
    };
    curve.onChange = [this]
    {
        if (loading || selected < 0 || !clip())
            return;
        const auto n = nodeList(viewClip, ride)[size_t(selected)];
        const auto t = nodeTime(selected);
        const auto interp = GainInterpolation(curve.getSelectedId() - 1);
        changeOne([&](Clip &c)
                  { return clipGain::setNode(c, selected, t, float(n.db), interp, n.muted, map, ride); });
    };
    shape.onChange = [this]
    {
        if (loading || !editable())
            return;
        const bool in = fadeTarget.getSelectedId() == 1;
        auto law = FadeLaw(shape.getSelectedId() - 1);
        preferredLaw[in ? 0 : 1] = law;
        auto *c = clip();
        auto r = clipGain::fadeRange(*c, in, map);
        if (r.isEmpty())
            return;
        std::vector<ClipGainEdit> edits;
        if (auto result = changeClipFade(*track(), *c, in, r.getStart(), r.getEnd(), law, map, edits);
            result.wasOk())
            commit(std::move(edits));
        else
        {
            status = result.getErrorMessage();
            repaint();
        }
    };
    fieldStyle(pointPosition, "Clip envelope point position",
               "Project bar.beat.tick or elapsed seconds, matching the ruler. Enter commits both point fields.");
    fieldStyle(pointValue, "Clip envelope point gain",
               "Relative gain in dB. Enter -inf for an exact zero point.");
    fieldStyle(fadeValue, "Clip fade duration in milliseconds",
               "Length in milliseconds from the clip edge. Zero removes the fade.");
    pointPosition.onReturnKey = pointValue.onReturnKey = [this] { editTypedPoint(); };
    pointPosition.onEscapeKey = pointValue.onEscapeKey = fadeValue.onEscapeKey = [this]
    {
        updateControls();
        grabKeyboardFocus();
    };
    fadeValue.onReturnKey = [this] { editTypedFade(); };
    trim.setTitle("Clip trim in decibels");
    trim.setTooltip("Static gain before track processing. Double-click to restore 0 dB.");
    trim.setSliderStyle(Slider::LinearHorizontal);
    trim.setRange(-96., 24., .01);
    trim.setDoubleClickReturnValue(true, 0.);
    trim.setTextBoxStyle(Slider::TextBoxRight, false, 72, 23);
    trim.setColour(Slider::thumbColourId, teal);
    trim.textFromValueFunction = [](double n) { return dbText(float(n)); };
    trim.valueFromTextFunction = [](String text) { return text.getDoubleValue(); };
    trim.setSkewFactorFromMidPoint(-8.);
    trim.onDragStart = [this]
    {
        if (!loading && editable())
            beginDrag(Drag::trim);
    };
    trim.onValueChange = [this]
    {
        if (loading)
            return;
        const float value = float(trim.getValue());
        if (drag == Drag::trim)
        {
            auto *c = clip();
            if (!c)
                return;
            auto state = c->gain;
            state.trimDb = value;
            sendPreview({{clipId, c->gain, std::move(state)}});
        }
        else
            changeOne([=](Clip &c) { return clipGain::setTrim(c, value); });
    };
    trim.onDragEnd = [this]
    {
        if (drag == Drag::trim)
            finish();
    };
    bypass.onClick = [this] { changeOne([](Clip &c) { return clipGain::setBypassed(c, !c.gain.bypassed); }); };
    mute.onClick = [this] { changeOne([](Clip &c) { return clipGain::setMuted(c, !c.gain.muted); }); };
    polarity.onClick = [this] { changeOne([](Clip &c) { return clipGain::setPolarity(c, !c.gain.inverted); }); };
    ab.onClick = [this] { setOriginal(!original); };
    play.onClick = [this]
    {
        if (onPlay)
            onPlay(viewClip.beat + cursor);
    };
    match.onClick = [this]
    {
        cancelPreview();
        if (editable() && onMatch)
            onMatch();
    };
    cross.onClick = [this]
    {
        cancelPreview();
        if (editable())
            chooseClipCrossfade(cross, session, trackId, clipId, onCrossfade);
    };
    add.onClick = [this]
    {
        const auto source = elastic::sourceAt(viewClip, cursor, map);
        float v = ride ? clipGain::rideAt(viewClip.gain, source) : clipGain::laneAt(viewClip.gain.nodes, source);
        addPoint(cursor, Decibels::gainToDecibels(v, -96.f));
    };
    remove.onClick = [this] { deletePoint(); };
    setSize(944, 573);
    refresh();
}
ClipGainEditor::~ClipGainEditor()
{
    cancelPreview();
    scroll.removeListener(this);
    for (auto &s : sources)
        s.second->removeChangeListener(this);
    if (printed)
        printed->removeChangeListener(this);
}
Track *ClipGainEditor::track() const
{
    return project == session.folder ? findTrack(session, trackId) : nullptr;
}
Clip *ClipGainEditor::clip() const
{
    return findClip(track(), clipId);
}
bool ClipGainEditor::valid() const
{
    return clip() != nullptr;
}
bool ClipGainEditor::editable() const
{
    return valid() && (!canEdit || canEdit());
}
void ClipGainEditor::position(double absoluteBeat)
{
    double before = head;
    head = absoluteBeat - viewClip.beat;
    if (isPlaying && play.active != isPlaying())
    {
        state(play, isPlaying());
        play.setButtonText(play.active ? "Stop" : "Play in mix");
    }
    if (before != head)
    {
        for (double local : {before, head})
            if (local >= view && local <= view + span)
            {
                int x = roundToInt(xAt(local));
                repaint(x - 4, ruler.getY(), 9, graph.getBottom() - ruler.getY());
            }
    }
}
void ClipGainEditor::refresh()
{
    auto *c = clip();
    if (!c)
    {
        cancelPreview();
        return;
    }
    if ((original || !pending.empty()) && !(viewClip.id == c->id))
        cancelPreview();
    if (!pending.empty())
        for (const auto &edit : pending)
        {
            auto *target = findClip(track(), edit.clipId);
            if (!target || !(target->gain == edit.before))
            {
                cancelPreview();
                break;
            }
        }
    map = ConductorMap(session);
    const auto next = beatmap::sourceFingerprint(session, *c);
    bool different = stamp != next;
    if (different && stamp != 0 && (original || !pending.empty()))
        cancelPreview();
    stamp = next;
    viewClip = *c;
    if (!original && !pending.empty())
        for (const auto &e : pending)
            if (e.clipId == clipId)
                viewClip.gain = e.after;
    if (different)
    {
        fit = true;
        cursor = jlimit(0., c->length, cursor);
        prepareWave();
    }
    else if (!prepared && onRenderSource && (elastic::hasSettings(*c) || !c->takes.empty()))
        prepareWave();
    setWindow(fit ? 0 : view, fit ? viewClip.length : span);
    updateControls();
    repaint();
}
Result ClipGainEditor::send(const std::vector<ClipGainEdit> &edits, ClipGainPhase phase)
{
    return onEdit ? onEdit(trackId, edits, phase) : Result::fail("The clip is unavailable.");
}
void ClipGainEditor::sendPreview(std::vector<ClipGainEdit> edits)
{
    if (!editable() || edits.empty())
        return;
    if (!pending.empty())
    {
        for (auto &e : edits)
        {
            auto before =
                std::find_if(pending.begin(), pending.end(), [&](auto &old) { return old.clipId == e.clipId; });
            if (before != pending.end())
                e.before = before->before;
        }
    }
    if (auto r = send(edits, ClipGainPhase::preview); r.failed())
    {
        status = r.getErrorMessage();
        cancelPreview();
        return;
    }
    pending = std::move(edits);
    for (auto &e : pending)
        if (e.clipId == clipId)
            viewClip.gain = e.after;
    updateControls();
    repaint();
}
void ClipGainEditor::finish()
{
    drag = Drag::none;
    auto batch = std::move(pending);
    pending.clear();
    if (batch.empty())
        return;
    bool changed = std::any_of(batch.begin(), batch.end(), [](const auto &e) { return !(e.before == e.after); });
    const auto result = send(batch, changed ? ClipGainPhase::commit : ClipGainPhase::cancel);
    if (result.failed())
    {
        send(batch, ClipGainPhase::cancel);
        status = result.getErrorMessage();
    }
    else
        status.clear();
    refresh();
}
void ClipGainEditor::cancelPreview()
{
    drag = Drag::none;
    bool wasOriginal = original;
    original = false;
    auto batch = std::move(pending);
    pending.clear();
    if (wasOriginal && batch.empty())
        if (auto *c = clip())
            batch = {{clipId, c->gain, c->gain}};
    if (!batch.empty() && onEdit)
        send(batch, ClipGainPhase::cancel);
    if (auto *c = clip())
        viewClip.gain = c->gain;
    updateControls();
    repaint();
}
void ClipGainEditor::setOriginal(bool value)
{
    if (!value)
    {
        cancelPreview();
        return;
    }
    auto *c = clip();
    if (!c || !editable())
        return;
    cancelPreview();
    auto neutral = c->gain;
    neutral.bypassed = true;
    std::vector<ClipGainEdit> batch{{clipId, c->gain, neutral}};
    if (auto r = send(batch, ClipGainPhase::preview); r.failed())
    {
        status = r.getErrorMessage();
        return;
    }
    original = true;
    pending = std::move(batch);
    viewClip.gain = c->gain;
    updateControls();
    repaint();
}
void ClipGainEditor::commit(std::vector<ClipGainEdit> edits)
{
    if (!editable() || edits.empty())
        return;
    if (original)
        cancelPreview();
    if (!std::any_of(edits.begin(), edits.end(), [](auto &e) { return !(e.before == e.after); }))
        return;
    auto r = send(edits, ClipGainPhase::commit);
    status = r.getErrorMessage();
    refresh();
}
void ClipGainEditor::changeOne(std::function<Result(Clip &)> apply)
{
    if (!editable())
        return;
    cancelPreview();
    auto *c = clip();
    if (!c)
        return;
    auto next = *c;
    auto r = apply(next);
    if (r.failed())
    {
        status = r.getErrorMessage();
        repaint();
        return;
    }
    commit({{clipId, c->gain, next.gain}});
}
void ClipGainEditor::beginDrag(Drag op)
{
    cancelPreview();
    drag = op;
}
namespace
{
Clip stageView(const Clip &src)
{
    Clip c;
    c.id = src.id;
    c.name = src.name;
    c.file = src.file;
    c.beat = src.beat;
    c.length = src.length;
    c.offset = src.offset;
    c.compOrigin = src.compOrigin;
    c.gain = src.gain;
    c.elastic = src.elastic;
    return c;
}
} // namespace
Result changeClipFade(const Track &track, const Clip &clip, bool incoming, double first, double last, FadeLaw law,
                      const ConductorMap &map, std::vector<ClipGainEdit> &edits)
{
    edits.clear();
    auto id = fade(clip, incoming).pairId;
    if (id.isEmpty())
    {
        auto draft = stageView(clip);
        const auto previous = clipGain::fadeRange(clip, incoming, map);
        if (!previous.isEmpty() && last > first + eps &&
            (first < 0 || last > clip.length ||
             (std::abs(first - previous.getStart()) < eps && std::abs(last - previous.getEnd()) < eps)))
        {
            if ((first < 0 && std::abs(first - previous.getStart()) >= eps) ||
                (last > clip.length && std::abs(last - previous.getEnd()) >= eps))
                return Result::fail("A fade handle must stay inside the audio clip.");
            auto &value = incoming ? draft.gain.fadeIn : draft.gain.fadeOut;
            value.law = law;
            if (std::abs(first - previous.getStart()) >= eps)
                value.start =
                    value.timeline ? first + draft.gain.viewStart : elastic::sourceAt(draft, first, map);
            if (std::abs(last - previous.getEnd()) >= eps)
                value.end = value.timeline ? last + draft.gain.viewStart : elastic::sourceAt(draft, last, map);
            if (auto r = clipGain::validate(draft); r.failed())
                return r;
            edits.push_back({clip.id, clip.gain, std::move(draft.gain)});
            return Result::ok();
        }
        auto r = last <= first + eps ? clipGain::clearFade(draft, incoming)
                                     : clipGain::setFade(draft, incoming, first, last, law, map);
        if (r.wasOk())
            edits.push_back({clip.id, clip.gain, std::move(draft.gain)});
        return r;
    }
    Track linked;
    std::vector<const Clip *> sources;
    for (auto &candidate : track.clips)
        if (candidate.gain.fadeIn.pairId == id || candidate.gain.fadeOut.pairId == id)
        {
            linked.clips.push_back(stageView(candidate));
            sources.push_back(&candidate);
        }
    if (last <= first + eps)
    {
        for (auto &part : linked.clips)
        {
            if (part.gain.fadeIn.pairId == id)
                clipGain::clearFade(part, true);
            if (part.gain.fadeOut.pairId == id)
                clipGain::clearFade(part, false);
        }
    }
    else if (auto r = clipGain::setPairRange(linked, id, clip.beat + first, clip.beat + last, law); r.failed())
        return r;
    for (size_t i = 0; i < linked.clips.size(); ++i)
        edits.push_back({sources[i]->id, sources[i]->gain, linked.clips[i].gain});
    return Result::ok();
}
namespace
{
class CrossfadePanel final : public Component
{
  public:
    CrossfadePanel(Component &anchor, Session &s, String track, String clip, ClipGainCrossfadeCallback callback)
        : owner(&anchor), session(s), root(s.folder), tid(std::move(track)), cid(std::move(clip)),
          onApply(std::move(callback))
    {
        setTitle("Create linked crossfade");
        setOpaque(true);
        for (auto *c : std::initializer_list<Component *>{&partner, &law, &duration, &move, &apply})
            addAndMakeVisible(c);
        auto *t = findTrack(s, tid);
        auto *source = findClip(t, cid);
        if (source)
        {
            std::vector<const Clip *> sorted;
            for (auto &region : t->clips)
                if (region.id != cid)
                    sorted.push_back(&region);
            auto distance = [&](const Clip *other)
            {
                return jmax(0., jmax(source->beat, other->beat) -
                                    jmin(source->beat + source->length, other->beat + other->length));
            };
            std::stable_sort(sorted.begin(), sorted.end(),
                             [&](auto *a, auto *b)
                             {
                                 const auto da = distance(a), db = distance(b);
                                 if (da != db)
                                     return da < db;
                                 return std::abs(a->beat - source->beat) < std::abs(b->beat - source->beat);
                             });
            const ConductorMap clock(s);
            for (auto *region : sorted)
            {
                const double nextStart = jmax(source->beat, region->beat),
                             previousEnd = jmin(source->beat + source->length, region->beat + region->length);
                const bool eligible =
                    nextStart <= previousEnd ||
                    clock.beatToFrame(nextStart, s.renderRate) == clock.beatToFrame(previousEnd, s.renderRate);
                if (!eligible)
                    continue;
                ids.add(region->id);
                partner.addItem(region->name + "   " + timeline::musicalPosition(region->beat, clock),
                                ids.size());
            }
        }
        partner.setTitle("Other audio clip");
        partner.setSelectedId(ids.isEmpty() ? 0 : 1, dontSendNotification);
        partner.setTextWhenNothingSelected("No touching or overlapping clip");
        law.setTitle("Crossfade curve");
        law.addItemList({"Linear", "Equal power", "Smooth"}, 1);
        law.setSelectedId(2, dontSendNotification);
        fieldStyle(duration, "Crossfade duration in beats",
                   "Quarter-note beats. Existing overlap is used first. Source handles are used when available.");
        button(move, "Allow incoming clip to move",
               "Allow the incoming clip to move earlier if its recording has insufficient available handles.");
        move.setClickingTogglesState(true);
        move.onClick = [this] { state(move, move.getToggleState()); };
        button(apply, "Apply linked crossfade", "Apply both sides together. One undo restores the pair.");
        apply.primary = true;
        partner.onChange = [this] { resetDuration(); };
        apply.onClick = [this] { perform(); };
        duration.onReturnKey = [this] { perform(); };
        setSize(360, 244);
        resetDuration();
    }
    void paint(Graphics &g) override
    {
        g.fillAll(surface);
        label(g, "Linked crossfade", {14, 6, getWidth() - 28, 26}, 19, bright, true);
        label(g, pairText, {14, 34, getWidth() - 28, 20}, 12, mutedInk);
        label(g, "Other clip", {14, 60, 110, 18}, 11, mutedInk, true);
        label(g, "Duration / beats", {14, 111, 135, 18}, 11, mutedInk, true);
        label(g, "Curve", {155, 111, 110, 18}, 11, mutedInk, true);
        g.setColour(status.startsWith("Existing overlap") || status.startsWith("Source") ? mutedInk : amber);
        g.setFont(brand::font(11.5f));
        g.drawFittedText(status, {14, 203, getWidth() - 28, 35}, Justification::centredLeft, 2, .92f);
    }
    void resized() override
    {
        partner.setBounds(14, 78, getWidth() - 28, 27);
        duration.setBounds(14, 130, 128, 27);
        law.setBounds(155, 130, getWidth() - 169, 27);
        move.setBounds(14, 170, 186, 28);
        apply.setBounds(210, 170, getWidth() - 224, 28);
    }

  private:
    Component::SafePointer<Component> owner;
    Session &session;
    File root;
    String tid, cid, pairText, status;
    StringArray ids;
    ClipGainCrossfadeCallback onApply;
    ComboBox partner, law;
    TextEditor duration;
    ui::Button move{"Move incoming if needed"}, apply{"Crossfade"};
    std::pair<Clip *, Clip *> pair()
    {
        auto id = partner.getSelectedId() - 1;
        if (!owner || session.folder != root || !isPositiveAndBelow(id, ids.size()))
            return {};
        auto *t = findTrack(session, tid);
        auto *a = findClip(t, cid);
        auto *b = findClip(t, ids[id]);
        if (!a || !b)
            return {};
        if (a->beat > b->beat)
            std::swap(a, b);
        return {a, b};
    }
    void resetDuration()
    {
        auto [a, b] = pair();
        apply.setEnabled(a && b && bool(onApply));
        if (!a || !b)
        {
            status = "No other clip touches or overlaps this region.";
            repaint();
            return;
        }
        pairText = a->name + String::fromUTF8("  →  ") + b->name;
        double overlap = jmin(a->beat + a->length, b->beat + b->length) - jmax(a->beat, b->beat);
        duration.setText(number(overlap > eps ? overlap : jmin(.25, jmin(a->length, b->length) * .5), 4), false);
        status = overlap > eps ? "Existing overlap " + number(overlap, 4) + " beats."
                               : "Source handles are required to create an overlap.";
        repaint();
    }
    void perform()
    {
        auto [a, b] = pair();
        auto val = exactNumber(duration.getText());
        if (!a || !b || !onApply)
            return;
        double n = duration.getText().getDoubleValue();
        if (!val || !(n > 0))
        {
            status = "Enter a positive crossfade duration.";
            repaint();
            return;
        }
        auto r = onApply(tid, a->id, b->id, n, FadeLaw(law.getSelectedId() - 1), move.getToggleState());
        if (r.failed())
        {
            status = r.getErrorMessage();
            repaint();
            return;
        }
        if (auto *owner = findParentComponentOfClass<CallOutBox>())
            owner->dismiss();
    }
};
} // namespace
void chooseClipCrossfade(Component &anchor, Session &session, const String &tid, const String &cid,
                         const ClipGainCrossfadeCallback &callback)
{
    if (!callback || !findClip(findTrack(session, tid), cid))
        return;
    CallOutBox::launchAsynchronously(std::make_unique<CrossfadePanel>(anchor, session, tid, cid, callback),
                                     anchor.getScreenBounds(), nullptr);
}
void ClipGainEditor::browsePoints()
{
    const auto &list = nodeList(viewClip, ride);
    const auto available = visibleNodeIndices(viewClip, ride, 0, viewClip.length, map);
    if (available.isEmpty())
        return;
    const int total = int(list.size());
    int centre = selected;
    if (centre < 0)
    {
        auto t = elastic::sourceAt(viewClip, cursor, map);
        centre = int(
            std::lower_bound(list.begin(), list.end(), t, [](auto &n, double x) { return n.sourceSeconds < x; }) -
            list.begin());
    }
    centre = available.clipValue(centre);
    centre = jmin(centre, available.getEnd() - 1);
    int a = available.getLength() <= 96 ? available.getStart()
                                        : jlimit(available.getStart(), available.getEnd() - 24, centre - 12),
        b = available.getLength() <= 96 ? available.getEnd() : a + 24;
    PopupMenu menu;
    menu.addSectionHeader((ride ? String("Ride") : String("Manual")) + " points");
    menu.addItem(1, "Previous point", centre > available.getStart());
    menu.addItem(2, "Next point", centre + 1 < available.getEnd());
    menu.addSeparator();
    for (int i = a; i < b; ++i)
    {
        auto &n = list[size_t(i)];
        auto t = nodeTime(i);
        menu.addItem(i + 10,
                     String(i + 1) + "   " + timeText(t) + dot +
                         (n.muted ? minusInfinity + " dB" : dbText(float(n.db))),
                     t >= -eps && t <= viewClip.length + eps, selected == i);
    }
    const auto generation = stamp;
    const auto lane = ride;
    const auto guard = viewClip.gain;
    SafePointer<ClipGainEditor> safe(this);
    menu.showMenuAsync(PopupMenu::Options().withTargetComponent(&pointMenu),
                       [safe, generation, lane, guard, centre, total](int value)
                       {
                           if (!safe || !value || safe->stamp != generation || safe->ride != lane ||
                               safe->viewClip.gain != guard)
                               return;
                           const auto idx = value == 1   ? jmax(0, centre - 1)
                                            : value == 2 ? jmin(total - 1, centre + 1)
                                                         : value - 10;
                           if (!isPositiveAndBelow(idx, total))
                               return;
                           double t = safe->nodeTime(idx);
                           safe->cursor = t;
                           safe->selectPoint(idx);
                           if (t < safe->view || t > safe->view + safe->span)
                               safe->setWindow(t - safe->span * .5, safe->span);
                       });
}
bool ClipGainEditor::elapsed() const
{
    return clock.getSelectedId() == 2;
}
float ClipGainEditor::xAt(double b) const
{
    if (!elapsed())
        return float(graph.getX() + (b - view) * graph.getWidth() / jmax(eps, span));
    double a = map.beatToSeconds(viewClip.beat + view), z = map.beatToSeconds(viewClip.beat + view + span);
    return float(graph.getX() + (map.beatToSeconds(viewClip.beat + b) - a) * graph.getWidth() / jmax(eps, z - a));
}
double ClipGainEditor::beatAt(float x, bool snapped, bool free) const
{
    double fraction = (x - graph.getX()) / jmax(1, graph.getWidth());
    double b = view + fraction * span;
    if (elapsed())
    {
        double a = map.beatToSeconds(viewClip.beat + view), z = map.beatToSeconds(viewClip.beat + view + span);
        b = map.secondsToBeat(jmax(0., a + fraction * (z - a))) - viewClip.beat;
    }
    if (snapped && snap.getToggleState())
        b = timeline::snap(session, viewClip.beat + b, free, map) - viewClip.beat;
    return jlimit(0., jmax(eps, viewClip.length), b);
}
float ClipGainEditor::dbAt(float y) const
{
    auto r = graph.reduced(0, 6);
    return jlimit(-96.f, 24.f, ceilDb - (y - r.getY()) * (ceilDb - floorDb) / jmax(1, r.getHeight()));
}
float ClipGainEditor::yAt(float db) const
{
    auto r = graph.reduced(0, 6);
    return r.getY() + jlimit(0.f, 1.f, (ceilDb - db) / (ceilDb - floorDb)) * r.getHeight();
}
double ClipGainEditor::nodeTime(int i) const
{
    return clipGain::nodeBeat(viewClip, i, map, ride);
}
juce::Point<float> ClipGainEditor::nodeHandle(int i) const
{
    auto &n = nodeList(viewClip, ride)[size_t(i)];
    return {jlimit(float(graph.getX() + 3), float(graph.getRight() - 3), xAt(nodeTime(i))),
            yAt(n.muted ? -96.f : n.db)};
}
int ClipGainEditor::hitNode(juce::Point<float> p) const
{
    int nearest = -1;
    float distance = 10.f;
    const auto indices =
        visibleNodeIndices(viewClip, ride, beatAt(p.x - 12, false, true), beatAt(p.x + 12, false, true), map);
    for (int i = indices.getStart(); i < indices.getEnd(); ++i)
    {
        auto at = nodeHandle(i);
        auto d = p.getDistanceFrom(at);
        if (d < distance)
        {
            nearest = i;
            distance = d;
        }
    }
    return nearest;
}
juce::Point<float> ClipGainEditor::fadeHandle(bool incoming) const
{
    auto range = clipGain::fadeRange(viewClip, incoming, map);
    double t =
        range.isEmpty() ? (incoming ? 0. : viewClip.length) : (incoming ? range.getEnd() : range.getStart());
    return {jlimit(float(wave.getX() + 4), float(wave.getRight() - 4), xAt(t)), float(wave.getY() + 9)};
}
String ClipGainEditor::timeText(double b) const
{
    return elapsed() ? timeline::clockText(map.beatToSeconds(viewClip.beat + b))
                     : timeline::musicalPosition(viewClip.beat + b, map);
}
std::optional<double> ClipGainEditor::readPosition(const String &text) const
{
    auto inside = [&](double local) -> std::optional<double>
    {
        if (!std::isfinite(local) || local < -.000001 || local > viewClip.length + .000001)
            return {};
        return jlimit(0., viewClip.length, local);
    };
    const auto s = text.trim();
    if (s.startsWithChar('+'))
    {
        const auto relative = s.substring(1);
        if (relative.startsWithChar('-') || !exactNumber(relative))
            return {};
        return inside(relative.getDoubleValue());
    }
    if (!elapsed())
    {
        auto at = timeline::parseMusicalPosition(s, map);
        return at ? inside(*at - viewClip.beat) : std::optional<double>{};
    }
    auto parts = StringArray::fromTokens(s, ":", {});
    if (parts.isEmpty() || parts.size() > 3)
        return {};
    double seconds = 0;
    for (int i = 0; i < parts.size(); ++i)
    {
        auto part = parts[i];
        auto value = exactNumber(part);
        if (!value || part.startsWithChar('-') || (i + 1 < parts.size() && part.containsChar('.')) ||
            (i > 0 && *value >= 60.))
            return {};
        seconds = 60. * seconds + *value;
    }
    return inside(map.secondsToBeat(seconds) - viewClip.beat);
}
void ClipGainEditor::selectPoint(int i)
{
    selected = isPositiveAndBelow(i, int(nodeList(viewClip, ride).size())) ? i : -1;
    updateControls();
    repaint();
}
void ClipGainEditor::editTypedPoint()
{
    auto *c = clip();
    if (!c || !editable() || !isPositiveAndBelow(selected, int(nodeList(*c, ride).size())))
        return;
    const double current = nodeTime(selected);
    const auto t = pointPosition.getText().trim() == timeText(current) ? std::optional<double>(current)
                                                                       : readPosition(pointPosition.getText());
    auto text = pointValue.getText().trim().toLowerCase().upToFirstOccurrenceOf("db", false, true).trim();
    bool silence = text == "-inf" || text == "-infinity" || text == minusInfinity;
    if (!t || (!silence && !exactNumber(text)))
    {
        status = "Enter a position inside this clip and a gain in dB. Use -inf for silence.";
        repaint();
        return;
    }
    const double oldDb = nodeList(*c, ride)[size_t(selected)].db;
    float db = silence ? -96.f : text == number(oldDb) ? float(oldDb) : text.getFloatValue();
    const int idx = selected;
    auto type = GainInterpolation(curve.getSelectedId() - 1);
    changeOne([&](Clip &copy) { return clipGain::setNode(copy, idx, *t, db, type, silence, map, ride); });
}
void ClipGainEditor::editTypedFade()
{
    auto *c = clip();
    if (!c || !editable())
        return;
    auto text = fadeValue.getText().trim().upToFirstOccurrenceOf("ms", false, true).trim();
    auto numeric = exactNumber(text);
    if (!numeric || text.startsWithChar('-'))
    {
        status = "Enter a fade length in milliseconds, or zero to clear it.";
        repaint();
        return;
    }
    const bool incoming = fadeTarget.getSelectedId() == 1;
    auto current = clipGain::fadeRange(*c, incoming, map);
    const double total = map.secondsBetween(c->beat, c->beat + c->length) * 1000.;
    const bool linked = !fade(*c, incoming).pairId.isEmpty();
    const bool clipped = !current.isEmpty() && (current.getStart() < -eps || current.getEnd() > c->length + eps);
    if (*numeric > total + .01 && !linked && !clipped)
    {
        status = "Fade exceeds this clip's visible duration.";
        repaint();
        return;
    }
    double a = current.isEmpty() ? 0. : current.getStart(), b = current.isEmpty() ? c->length : current.getEnd();
    if (incoming)
        b = map.secondsToBeat(map.beatToSeconds(c->beat + a) + *numeric * .001) - c->beat;
    else
        a = map.secondsToBeat(jmax(0., map.beatToSeconds(c->beat + b) - *numeric * .001)) - c->beat;
    std::vector<ClipGainEdit> edits;
    auto r = changeClipFade(*track(), *c, incoming, a, b, FadeLaw(shape.getSelectedId() - 1), map, edits);
    if (r.failed())
    {
        status = r.getErrorMessage();
        repaint();
        return;
    }
    commit(std::move(edits));
}
void ClipGainEditor::addPoint(double beat, float db)
{
    if (!editable())
        return;
    changeOne([&](Clip &c)
              { return clipGain::setNode(c, -1, beat, db, GainInterpolation::linearDb, false, map, ride); });
    const auto &points = nodeList(viewClip, ride);
    const auto seconds = elastic::sourceAt(viewClip, beat, map);
    auto found = std::lower_bound(points.begin(), points.end(), seconds - 1.e-9,
                                  [](const auto &n, double t) { return n.sourceSeconds < t; });
    if (found != points.end() && std::abs(found->sourceSeconds - seconds) < 1.e-7)
        selectPoint(int(found - points.begin()));
}
void ClipGainEditor::deletePoint()
{
    int i = selected;
    if (i < 0)
        return;
    changeOne([&](Clip &c) { return clipGain::removeNode(c, i, ride); });
    selectPoint(-1);
}
void ClipGainEditor::updateControls()
{
    if (loading)
        return;
    ScopedValueSetter<bool> guard(loading, true);
    const auto &s = viewClip.gain;
    const bool allowed = editable();
    const auto &points = nodeList(viewClip, ride);
    auto visibleNodes = visibleNodeIndices(viewClip, ride, 0., viewClip.length, map);
    if (!visibleNodes.contains(selected))
        selected = -1;
    trim.setValue(s.trimDb, dontSendNotification);
    state(bypass, s.bypassed);
    state(polarity, s.inverted);
    state(mute, s.muted);
    state(ab, original);
    ab.setButtonText(original ? "Hearing original" : "Original A/B");
    for (Component *v :
         std::initializer_list<Component *>{&trim, &bypass, &polarity, &mute, &add, &fadeValue, &shape, &ab})
        v->setEnabled(allowed);
    match.setEnabled(allowed && bool(onMatch));
    auto *channel = track();
    cross.setEnabled(allowed && channel && channel->clips.size() > 1 && bool(onCrossfade));
    for (Component *v : std::initializer_list<Component *>{&remove, &curve, &pointPosition, &pointValue})
        v->setEnabled(allowed && selected >= 0);

    pointMenu.setEnabled(!visibleNodes.isEmpty());
    if (selected >= 0)
    {
        const auto &n = points[size_t(selected)];
        pointPosition.setText(timeText(nodeTime(selected)), false);
        pointValue.setText(n.muted ? "-inf" : number(n.db), false);
        curve.setSelectedId(int(n.curve) + 1, dontSendNotification);
    }
    else
    {
        pointPosition.setText({}, false);
        pointValue.setText({}, false);
        curve.setSelectedId(0, dontSendNotification);
    }
    const bool incoming = fadeTarget.getSelectedId() == 1;
    auto range = clipGain::fadeRange(viewClip, incoming, map);
    linkedName.clear();
    const auto pair = fade(viewClip, incoming).pairId;
    if (pair.isNotEmpty() && channel)
        for (const auto &region : channel->clips)
            if (region.id != clipId && (region.gain.fadeIn.pairId == pair || region.gain.fadeOut.pairId == pair))
            {
                linkedName = region.name;
                break;
            }
    shape.setSelectedId(int(range.isEmpty() ? preferredLaw[incoming ? 0 : 1] : fade(viewClip, incoming).law) + 1,
                        dontSendNotification);
    fadeValue.setText(range.isEmpty() ? "0"
                                      : number(1000. * map.secondsBetween(viewClip.beat + range.getStart(),
                                                                          viewClip.beat + range.getEnd()),
                                               2),
                      false);
    snap.setEnabled(timeline::step(session) > 0);
    snap.setButtonText(snap.isEnabled() ? "Snap" : "Free");
    play.setEnabled(bool(onPlay));
}
void ClipGainEditor::setWindow(double begin, double width)
{
    const double length = jmax(.00001, viewClip.length);
    span = jlimit(jmin(.0625, length), length, width);
    view = jlimit(0., jmax(0., length - span), begin);
    scroll.setRangeLimits(0., length);
    scroll.setCurrentRange(view, span, dontSendNotification);
    scroll.setSingleStepSize(span * .1);
    dirtyWave = true;
    repaint();
}
void ClipGainEditor::zoomAround(double factor, double centre)
{
    const double anchor = jlimit(view, view + span, centre),
                 next = jlimit(jmin(.0625, viewClip.length), viewClip.length, span * factor);
    fit = next >= viewClip.length - eps;
    setWindow(anchor - (anchor - view) * next / span, next);
}
void ClipGainEditor::scrollBarMoved(ScrollBar *, double value)
{
    view = value;
    dirtyWave = true;
    repaint();
}
void ClipGainEditor::prepareWave()
{
    for (auto &kv : sources)
        kv.second->removeChangeListener(this);
    sources.clear();
    if (printed)
        printed->removeChangeListener(this);
    printed.reset();
    print.reset();
    prepared = false;
    dirtyWave = true;
    channels = 0;
    takeRanges = comp::visibleRanges(viewClip, map);
    auto addSource = [&](const String &file)
    {
        if (file.isEmpty() || sources.count(file))
            return;
        auto f = project.getChildFile(file);
        if (!f.existsAsFile())
            return;
        auto wave = std::make_unique<AudioThumbnail>(64, formats, cache);
        wave->addChangeListener(this);
        wave->setSource(new FileInputSource(f));
        sources.emplace(file, std::move(wave));
    };
    addSource(viewClip.file);
    for (auto &take : viewClip.takes)
        addSource(take.file);
    if (onRenderSource && (elastic::hasSettings(viewClip) || !viewClip.takes.empty()))
    {
        prepared = true;
        print = std::make_shared<Print>();
        auto job = print;
        SafePointer<ClipGainEditor> safe(this);
        onRenderSource(trackId, clipId, job->file,
                       [safe, job](String error)
                       {
                           auto install = [safe, job, error = std::move(error)]
                           {
                               if (!safe || safe->print != job)
                                   return;
                               if (error.isNotEmpty() || !job->file.existsAsFile())
                               {
                                   safe->status =
                                       error.isNotEmpty() ? error : "Prepared source waveform is unavailable.";
                                   safe->repaint();
                                   return;
                               }
                               auto thumb = std::make_unique<AudioThumbnail>(64, safe->formats, safe->cache);
                               thumb->addChangeListener(safe.getComponent());
                               thumb->setSource(new FileInputSource(job->file));
                               safe->printed = std::move(thumb);
                               safe->dirtyWave = true;
                               safe->repaint();
                           };
                           if (auto *manager = MessageManager::getInstanceWithoutCreating())
                           {
                               if (manager->isThisTheMessageThread())
                                   install();
                               else
                                   MessageManager::callAsync(std::move(install));
                           }
                       });
    }
}
void ClipGainEditor::changeListenerCallback(ChangeBroadcaster *)
{
    dirtyWave = true;
    repaint(wave.expanded(7));
    repaint(0, 0, getWidth(), 53);
}
void ClipGainEditor::buildColumns()
{
    dirtyWave = false;
    channels = 0;
    columns.assign(size_t(jmax(0, wave.getWidth())), {});
    auto *raw = printed && printed->isFullyLoaded() && printed->getNumChannels() > 0 ? printed.get() : nullptr;
    if (raw)
        channels = jmin(2, raw->getNumChannels());
    else
        for (auto &item : sources)
            channels = jmax(channels, jmin(2, item.second->getNumChannels()));
    auto mode =
        raw ? String("Prepared clip waveform")
            : (elastic::hasSettings(viewClip) || !viewClip.takes.empty() ? String("Mapped source waveform")
                                                                         : String("Recorded source waveform"));
    waveRegion.setDescription(mode + " with " + String(channels) + (channels == 1 ? " channel." : " channels.") +
                              " Gray is source level; green includes clip gain, fades and polarity.");
    if (!channels)
        return;
    const double anchor = map.beatToSeconds(viewClip.beat);
    size_t section = 0;
    for (size_t i = 0; i < columns.size(); ++i)
    {
        const double a = beatAt(float(wave.getX() + int(i)), false, true),
                     b = beatAt(float(wave.getX() + int(i) + 1), false, true);
        if (!(b > a))
            continue;
        AudioThumbnail *thumb = raw;
        double begin = 0, finish = 0;
        if (thumb)
        {
            begin = map.beatToSeconds(viewClip.beat + a) - anchor;
            finish = map.beatToSeconds(viewClip.beat + b) - anchor;
        }
        else
        {
            String file = viewClip.file;
            double fileMinusStack = 0;
            if (!viewClip.takes.empty())
            {
                const double centre = .5 * (a + b);
                while (section < takeRanges.size() && takeRanges[section].endBeat <= centre)
                    ++section;
                if (section == takeRanges.size() || centre < takeRanges[section].startBeat)
                    continue;
                auto take = std::find_if(viewClip.takes.begin(), viewClip.takes.end(),
                                         [&](auto &t) { return t.id == takeRanges[section].takeId; });
                if (take == viewClip.takes.end())
                    continue;
                file = take->file;
                fileMinusStack = take->offset - take->start;
            }
            auto found = sources.find(file);
            if (found == sources.end())
                continue;
            thumb = found->second.get();
            begin = fileMinusStack + elastic::sourceAt(viewClip, a, map);
            finish = fileMinusStack + elastic::sourceAt(viewClip, b, map);
        }
        begin = jmax(0., begin);
        finish = jmin(thumb->getTotalLength(), finish);
        if (finish <= begin)
            continue;
        for (int ch = 0; ch < jmin(channels, thumb->getNumChannels()); ++ch)
            thumb->getApproximateMinMax(begin, finish, ch, columns[i].low[size_t(ch)],
                                        columns[i].high[size_t(ch)]);
    }
}
void ClipGainEditor::resized()
{
    const int w = getWidth(), h = getHeight(), pad = w < 760 ? 10 : 16;
    match.setBounds(w - pad - 111, 12, 111, 29);
    play.setBounds(match.getX() - 104, 12, 98, 29);
    ab.setBounds(play.getX() - 112, 12, 106, 29);
    const int row = 58;
    trim.setBounds(pad + 31, row, jlimit(128, 216, w / 4), 25);
    int x = trim.getRight() + 8;
    for (auto *b : {&polarity, &mute, &bypass})
    {
        int width = b == &polarity ? 60 : b == &mute ? 49 : 60;
        b->setBounds(x, row, width, 25);
        x += width + 4;
    }
    cross.setBounds(x + 1, row, 98, 25);
    clock.setBounds(w - pad - 113, row, 113, 25);
    const int bottom = h - 18;
    footer = {pad, bottom - 59, w - pad * 2, 59};
    scroll.setBounds(48, footer.getY() - 11, w - 64, 9);
    ruler = {48, 91, w - 64, 24};
    const int area = scroll.getY() - ruler.getBottom() - 40;
    const int waveH = jlimit(75, jmax(76, area - 80), roundToInt(area * .52));
    wave = {48, ruler.getBottom(), w - 64, waveH};
    toolbar = {pad, wave.getBottom() + 2, w - pad * 2, 33};
    graph = {48, toolbar.getBottom() + 1, w - 64, jmax(35, scroll.getY() - toolbar.getBottom() - 3)};
    const int top = toolbar.getY() + 4;
    pointMenu.setBounds(pad, top, w < 750 ? 73 : 94, 24);
    int gx = pad + (w < 750 ? 77 : 103);
    layer.setBounds(gx, top, 83, 24);
    gx += 88;
    scale.setBounds(gx, top, 88, 24);
    gx += 93;
    snap.setBounds(gx, top, 46, 24);
    gx += 51;
    add.setBounds(gx, top, 73, 24);
    gx += 77;
    remove.setBounds(gx, top, 67, 24);
    fitButton.setBounds(w - pad - 34, top, 34, 24);
    closer.setBounds(fitButton.getX() - 28, top, 25, 24);
    wider.setBounds(closer.getX() - 28, top, 25, 24);
    waveZoom.setBounds(w - pad - 60, ruler.getY() + 1, 60, 21);
    waveRegion.setBounds(wave);
    graphRegion.setBounds(graph);
    const int gap = w < 760 ? 4 : 7;
    const int fy = footer.getY() + 20;
    const int usable = footer.getWidth() - 5 * gap;
    const std::array<float, 6> widths{.20f, .13f, .18f, .16f, .18f, .15f};
    std::array<Component *, 6> fields{&pointPosition, &pointValue, &curve, &fadeTarget, &shape, &fadeValue};
    int left = pad;
    for (size_t i = 0; i < fields.size(); ++i)
    {
        int width = (i + 1 == fields.size() ? w - pad - left : roundToInt(usable * widths[i]));
        fields[i]->setBounds(left, fy, width, 25);
        left += width + gap;
    }
    dirtyWave = true;
}
void ClipGainEditor::drawWave(Graphics &g)
{
    g.setColour(plotInk);
    g.fillRect(wave);
    auto damage = g.getClipBounds().getIntersection(wave);
    if (channels > 0 && !damage.isEmpty())
    {
        Graphics::ScopedSaveState clip(g);
        g.reduceClipRegion(wave);
        const float display = float(jmax(1, waveZoom.getSelectedId()));
        for (int ch = 0; ch < channels; ++ch)
        {
            auto band = wave.withTop(wave.getY() + wave.getHeight() * ch / channels)
                            .withBottom(wave.getY() + wave.getHeight() * (ch + 1) / channels);
            auto mid = float(band.getCentreY()), scale = float(band.getHeight()) * .45f * display;
            g.setColour(grid);
            g.drawHorizontalLine(roundToInt(mid), float(wave.getX()), float(wave.getRight()));
            Path source, edited;
            const int lo = damage.getX(), end = damage.getRight();
            for (int x = lo; x < end; ++x)
            {
                const auto &c = columns[size_t(x - wave.getX())];
                float a = c.low[size_t(ch)], b = c.high[size_t(ch)];
                auto y = [&](double sample)
                {
                    return jlimit(float(band.getY() + 1), float(band.getBottom() - 1),
                                  float(mid - sample * scale));
                };
                source.startNewSubPath(x + .5f, y(a));
                source.lineTo(x + .5f, y(b));
                const double gain = original ? 1. : clipGain::gainAt(viewClip, beatAt(x + .5f, false, true), map);
                edited.startNewSubPath(x + .5f, y(a * gain));
                edited.lineTo(x + .5f, y(b * gain));
            }
            g.setColour(Colour(0xff51636d).withAlpha(.83f));
            g.strokePath(source, PathStrokeType(1));
            g.setColour((ch ? Colour(0xff69bea8) : teal).withAlpha(original ? .7f : .95f));
            g.strokePath(edited, PathStrokeType(1));
        }
    }
    else if (channels == 0)
    {
        label(g, sources.empty() ? "Source audio unavailable" : "Reading source waveform...", wave, 13, mutedInk,
              false, Justification::centred);
    }
    Graphics::ScopedSaveState clipped(g);
    g.reduceClipRegion(wave);
    for (bool inFade : {true, false})
    {
        const auto r = clipGain::fadeRange(viewClip, inFade, map);
        auto handle = fadeHandle(inFade);
        const double anchor =
            inFade ? (r.isEmpty() ? 0. : r.getEnd()) : (r.isEmpty() ? viewClip.length : r.getStart());
        if (!r.isEmpty())
        {
            const float left = jmax(float(wave.getX()), xAt(r.getStart())),
                        right = jmin(float(wave.getRight()), xAt(r.getEnd()));
            if (right > left)
            {
                Path path, shade;
                const auto &f = fade(viewClip, inFade);
                for (int n = 0; n <= 48; ++n)
                {
                    float x = left + (right - left) * n / 48.f;
                    double b = beatAt(x, false, true);
                    double value = clipGain::fadeAt(f, inFade, elastic::sourceAt(viewClip, b, map),
                                                    b + viewClip.gain.viewStart);
                    float y = float(wave.getBottom() - 6) - float(value) * (wave.getHeight() - 15);
                    if (n == 0)
                        path.startNewSubPath(x, y);
                    else
                        path.lineTo(x, y);
                }
                shade = path;
                shade.lineTo(right, float(wave.getY()));
                shade.lineTo(left, float(wave.getY()));
                shade.closeSubPath();
                g.setColour(amber.withAlpha(.09f));
                g.fillPath(shade);
                g.setColour(amber.withAlpha(.9f));
                g.strokePath(path, PathStrokeType(1.45f));
            }
        }
        if (anchor >= view - eps && anchor <= view + span + eps)
        {
            g.setColour(amber);
            Path mark;
            mark.addTriangle(handle.x - 4.8f, handle.y - 4.2f, handle.x + 4.8f, handle.y - 4.2f, handle.x,
                             handle.y + 3.5f);
            g.fillPath(mark);
        }
    }
}
void ClipGainEditor::drawCurve(Graphics &g)
{
    auto field = graph;
    g.setColour(plotInk);
    g.fillRect(field);
    g.setFont(brand::mono(10));
    for (int db : {24, 12, 6, 0, -6, -12, -24, -48, -72, -96})
    {
        if (db < floorDb || db > ceilDb)
            continue;
        if ((ceilDb - floorDb) > 40 && (db == 6 || db == -6 || db == -12))
            continue;
        const auto y = roundToInt(yAt(float(db)));
        g.setColour(db == 0 ? grid.brighter(.3f) : grid.withAlpha(.63f));
        g.drawHorizontalLine(y, float(field.getX()), float(field.getRight()));
        metric(g, (db > 0 ? "+" : "") + String(db), {3, y - 7, 37, 14}, 10.5f, db == 0 ? bright : mutedInk,
               Justification::centredRight);
    }
    Graphics::ScopedSaveState clipped(g);
    g.reduceClipRegion(field);
    auto region = g.getClipBounds().getIntersection(field);
    if (region.isEmpty())
        return;
    const auto tint = ride ? purple : teal;
    auto lineFor = [&](bool rideLane, Colour colour, float thickness)
    {
        Path line;
        for (int x = region.getX(); x <= region.getRight(); x += 2)
        {
            const auto src = elastic::sourceAt(viewClip, beatAt(float(x), false, true), map);
            const auto v =
                rideLane ? clipGain::rideAt(viewClip.gain, src) : clipGain::laneAt(viewClip.gain.nodes, src);
            auto y = yAt(v > 0 ? float(20. * std::log10(v)) : -96.f);
            if (x == region.getX())
                line.startNewSubPath(float(x), y);
            else
                line.lineTo(float(x), y);
        }
        g.setColour(colour);
        g.strokePath(line, PathStrokeType(thickness, PathStrokeType::curved, PathStrokeType::rounded));
    };
    if (!nodeList(viewClip, !ride).empty())
        lineFor(!ride, (ride ? teal : purple).withAlpha(.35f), 1.25f);
    lineFor(ride, tint.withAlpha(viewClip.gain.bypassed || original ? .58f : 1.f), 2.f);
    const auto &points = nodeList(viewClip, ride);
    auto indices = visibleNodeIndices(viewClip, ride, beatAt(float(region.getX() - 8), false, true),
                                      beatAt(float(region.getRight() + 8), false, true), map);
    int lastPixel = -1000;
    for (int i = indices.getStart(); i < indices.getEnd(); ++i)
    {
        auto p = nodeHandle(i);
        int pixel = roundToInt(p.x);
        if (pixel <= lastPixel + 2 && i != selected)
            continue;
        lastPixel = pixel;
        g.setColour(base);
        g.fillEllipse(p.x - 4.5f, p.y - 4.5f, 9, 9);
        g.setColour(i == selected ? bright : tint);
        if (i == selected)
            g.drawEllipse(p.x - 6.3f, p.y - 6.3f, 12.6f, 12.6f, 1.6f);
        g.fillEllipse(p.x - 3.f, p.y - 3.f, 6.f, 6.f);
        if (i == selected)
        {
            auto caption = points[size_t(i)].muted ? minusInfinity + " dB" : dbText(points[size_t(i)].db);
            int badge = GlyphArrangement::getStringWidthInt(brand::mono(10.6f), caption) + 12;
            int x = jlimit(field.getX() + 3, field.getRight() - badge - 2, roundToInt(p.x) + 9),
                y = jlimit(field.getY() + 2, field.getBottom() - 21, roundToInt(p.y) - 23);
            auto box = Rectangle<int>(x, y, badge, 18);
            g.setColour(surface);
            g.fillRoundedRectangle(box.toFloat(), 3);
            metric(g, caption, box.reduced(5, 0), 10.6f, bright);
        }
    }
}
void ClipGainEditor::paint(Graphics &g)
{
    g.fillAll(base);
    if (dirtyWave)
        buildColumns();
    const int w = getWidth(), pad = w < 760 ? 10 : 16;
    label(g, viewClip.name, {pad, 4, jmax(40, ab.getX() - pad - 5), 29}, 21, bright, true);
    auto *t = track();
    String subtitle = t ? t->name : String();
    if (!viewClip.takes.empty())
        subtitle += dot + "Take comp";
    if (elastic::hasSettings(viewClip))
        subtitle += dot + "Elastic";
    if (!viewClip.takes.empty() || elastic::hasSettings(viewClip))
        subtitle += dot + (printed && printed->isFullyLoaded() ? "Prepared waveform" : "Mapped source");
    else
        subtitle += dot + (channels == 1 ? "Mono source" : channels == 2 ? "Stereo source" : "Audio source");
    label(g, subtitle, {pad + 1, 31, jmax(40, ab.getX() - pad - 5), 19}, 12, mutedInk);
    g.setColour(grid);
    g.drawHorizontalLine(53, 0, float(w));
    label(g, "Trim", {pad, 58, 33, 25}, 12, mutedInk, true);
    drawWave(g);
    drawCurve(g);
    const int legendRight = waveZoom.getX() - 7, legendStart = legendRight - 115;
    g.setColour(Colour(0xff73838b));
    g.fillRoundedRectangle(float(legendStart), float(ruler.getCentreY() - 1), 10.f, 3.f, 1.5f);
    label(g, "Source", {legendStart + 14, ruler.getY(), 43, ruler.getHeight()}, 11, mutedInk);
    g.setColour(teal);
    g.fillRoundedRectangle(float(legendStart + 62), float(ruler.getCentreY() - 1), 10.f, 3.f, 1.5f);
    label(g, original ? "Original" : "Edited", {legendStart + 76, ruler.getY(), 43, ruler.getHeight()}, 11, teal);
    const auto gridLine = [&](float x, bool bar)
    {
        if (x < wave.getX() || x > wave.getRight())
            return;
        g.setColour(grid.withAlpha(bar ? .45f : .22f));
        g.drawVerticalLine(roundToInt(x), float(wave.getY()), float(wave.getBottom()));
        g.drawVerticalLine(roundToInt(x), float(graph.getY()), float(graph.getBottom()));
    };
    if (elapsed())
    {
        double a = map.beatToSeconds(viewClip.beat + view), b = map.beatToSeconds(viewClip.beat + view + span);
        double desired = (b - a) * 85. / jmax(1, ruler.getWidth()),
               pow10 = std::pow(10., std::floor(std::log10(jmax(.00001, desired))));
        double step = pow10 * (desired / pow10 > 5 ? 10 : desired / pow10 > 2 ? 5 : desired / pow10 > 1 ? 2 : 1);
        for (double s = std::ceil(a / step - 1.e-9) * step; s <= b + eps; s += step)
        {
            auto x = xAt(map.secondsToBeat(s) - viewClip.beat);
            gridLine(x, true);
            if (x + 60 < legendStart - 4)
                metric(g, timeline::clockText(s), {roundToInt(x) + 4, ruler.getY(), 74, ruler.getHeight()}, 10.3f,
                       mutedInk);
        }
    }
    else
        meterGrid::pulses(map, viewClip.beat + view, viewClip.beat + view + span, ruler.getWidth() / span,
                          [&](double beat, int bar, int pulse, double, double length)
                          {
                              auto x = xAt(beat - viewClip.beat);
                              gridLine(x, pulse == 0);
                              if (!pulse && x + 22 < legendStart - 4 &&
                                  (length * ruler.getWidth() / span > 27 || bar % 4 == 0))
                                  metric(g, String(bar + 1),
                                         {roundToInt(x) + 3, ruler.getY(), 43, ruler.getHeight()}, 11.2f, bright);
                          });
    metric(g, elapsed() ? "TIME" : "BAR", {4, ruler.getY(), 36, ruler.getHeight()}, 10, mutedInk,
           Justification::centredRight);
    for (int ch = 0; ch < channels; ++ch)
        metric(g,
               channels == 1 ? "M"
               : ch          ? "R"
                             : "L",
               {4, wave.getY() + wave.getHeight() * ch / channels, 35, wave.getHeight() / channels}, 11, teal,
               Justification::centredRight);

    if (!nodeList(viewClip, !ride).empty() && wider.getX() - remove.getRight() > 105)
    {
        const int x = remove.getRight() + 12;
        g.setColour((ride ? teal : purple).withAlpha(.7f));
        g.fillRoundedRectangle(float(x), float(toolbar.getCentreY() - 1), 11.f, 2.f, 1.f);
        label(g, ride ? "Manual overlay" : "Ride overlay", {x + 15, toolbar.getY(), 90, toolbar.getHeight()}, 11,
              mutedInk);
    }
    for (auto f : std::initializer_list<std::pair<Component *, String>>{{&pointPosition, "Point position"},
                                                                        {&pointValue, "Gain / dB"},
                                                                        {&curve, "Segment"},
                                                                        {&fadeTarget, "Fade"},
                                                                        {&shape, "Law"},
                                                                        {&fadeValue, "Length / ms"}})
        label(g, f.second, f.first->getBounds().translated(1, -20).withHeight(18), 11, mutedInk, true);
    auto marker = [&](double b, Colour colour)
    {
        if (b < view || b > view + span)
            return;
        float x = xAt(b);
        g.setColour(colour);
        g.drawVerticalLine(roundToInt(x), float(ruler.getY()), float(wave.getBottom()));
        g.drawVerticalLine(roundToInt(x), float(graph.getY()), float(graph.getBottom()));
    };
    marker(cursor, mutedInk.withAlpha(.5f));
    if (isPlaying && isPlaying())
        marker(head, bright);
    label(g,
          status.isNotEmpty()       ? status
          : linkedName.isNotEmpty() ? "Linked fade with " + linkedName + ". Length and curve apply to both clips."
                                    : "Double-click to add a gain point. Drag an amber handle to fade.",
          {pad, getHeight() - 24, w - 2 * pad, 20}, 11.3f, status.isEmpty() ? mutedInk : amber);
}
void ClipGainEditor::mouseDown(const MouseEvent &e)
{
    grabKeyboardFocus();
    if (!valid())
        return;
    if (ruler.contains(e.getPosition()) || (wave.contains(e.getPosition()) && !editable()))
    {
        cursor = beatAt(e.x, false, true);
        if (onSeek)
            onSeek(viewClip.beat + cursor);
        repaint();
        return;
    }
    if (wave.contains(e.getPosition()))
    {
        if (e.mods.isPopupMenu())
        {
            PopupMenu m;
            m.addItem(1, "Refresh source waveform");
            SafePointer<ClipGainEditor> safe(this);
            m.showMenuAsync(PopupMenu::Options().withTargetComponent(this).withMousePosition(),
                            [safe](int action)
                            {
                                if (safe && action == 1 && safe->valid())
                                {
                                    safe->prepareWave();
                                    safe->repaint();
                                }
                            });
            return;
        }
        if (!editable())
            return;
        for (bool in : {true, false})
        {
            const auto r = clipGain::fadeRange(viewClip, in, map);
            const double b = r.isEmpty() ? (in ? 0. : viewClip.length) : (in ? r.getEnd() : r.getStart());
            if (b >= view - eps && b <= view + span + eps && fadeHandle(in).getDistanceFrom(e.position) < 11.f)
            {
                beginDrag(in ? Drag::fadeIn : Drag::fadeOut);
                startBeat = beatAt(e.x, false, true);
                fadeTarget.setSelectedId(in ? 1 : 2, dontSendNotification);
                updateControls();
                return;
            }
        }
        cursor = beatAt(e.x, false, true);
        repaint();
        return;
    }
    if (!graph.expanded(0, 3).contains(e.getPosition()))
        return;
    int hit = hitNode(e.position);
    cursor = beatAt(e.x, false, true);
    selectPoint(hit);
    if (e.mods.isPopupMenu() && editable() && hit >= 0)
    {
        PopupMenu menu;
        menu.addItem(1, "Remove point");
        menu.addItem(2,
                     nodeList(viewClip, ride)[size_t(hit)].muted ? "Restore point gain" : "Set point to silence");
        menu.addItem(3, "Set point to 0 dB");
        const auto guard = viewClip.gain;
        const bool lane = ride;
        SafePointer<ClipGainEditor> safe(this);
        menu.showMenuAsync(PopupMenu::Options().withTargetComponent(this).withMousePosition(),
                           [safe, hit, lane, guard](int id)
                           {
                               if (!safe || !safe->editable() || !id || safe->ride != lane ||
                                   safe->clip()->gain != guard)
                                   return;
                               safe->selectPoint(hit);
                               if (id == 1)
                               {
                                   safe->deletePoint();
                                   return;
                               }
                               auto node = nodeList(safe->viewClip, lane)[size_t(hit)];
                               const auto b = safe->nodeTime(hit);
                               safe->changeOne(
                                   [&](Clip &c)
                                   {
                                       return clipGain::setNode(c, hit, b, id == 3 ? 0.f : node.db, node.curve,
                                                                id == 2 && !node.muted, safe->map, lane);
                                   });
                           });
    }
    else if (hit >= 0 && editable())
    {
        beginDrag(Drag::node);
        const auto &n = nodeList(viewClip, ride)[size_t(hit)];
        startBeat = nodeTime(hit);
        startDb = n.muted ? floorDb : n.db;
    }
}
void ClipGainEditor::mouseDrag(const MouseEvent &e)
{
    if (drag == Drag::none || drag == Drag::trim || !e.mouseWasDraggedSinceMouseDown() || !editable())
        return;
    auto *source = clip();
    if (!source)
        return;
    const auto local = beatAt(e.x, true, e.mods.isAltDown());
    if (drag == Drag::node && isPositiveAndBelow(selected, int(nodeList(*source, ride).size())))
    {
        auto v = stageView(*source);
        const auto &nodes = nodeList(*source, ride);
        const auto originalNode = nodes[size_t(selected)];
        double b = startBeat + beatAt(e.x, false, true) - beatAt(e.getMouseDownX(), false, true);
        if (snap.getToggleState())
            b = timeline::snap(session, viewClip.beat + b, e.mods.isAltDown(), map) - viewClip.beat;
        const double lo = selected == 0 ? 0.
                                        : jmax(0., clipGain::nodeBeat(*source, selected - 1, map, ride) + 1.e-6),
                     hi =
                         selected + 1 == int(nodes.size())
                             ? source->length
                             : jmin(source->length, clipGain::nodeBeat(*source, selected + 1, map, ride) - 1.e-6);
        if (hi < lo)
            return;
        b = jlimit(lo, hi, b);
        const float db =
            jlimit(-96.f, 24.f,
                   float(startDb - (ceilDb - floorDb) * e.getDistanceFromDragStartY() /
                                       (graph.getHeight() - 12.) * (e.mods.isShiftDown() ? .12 : 1.)));
        auto result = clipGain::setNode(v, selected, b, db, originalNode.curve,
                                        originalNode.muted && e.getDistanceFromDragStartY() == 0, map, ride);
        if (result.wasOk())
        {
            cursor = b;
            sendPreview({{clipId, source->gain, std::move(v.gain)}});
        }
        else
        {
            status = result.getErrorMessage();
            repaint();
        }
    }
    else if (drag == Drag::fadeIn || drag == Drag::fadeOut)
    {
        const bool incoming = drag == Drag::fadeIn;
        const auto &f = fade(*source, incoming);
        auto range = clipGain::fadeRange(*source, incoming, map);
        double a = range.isEmpty() ? 0. : range.getStart(), b = range.isEmpty() ? source->length : range.getEnd();
        if (e.mods.isShiftDown() && f.pairId.isNotEmpty())
        {
            a += local - startBeat;
            b += local - startBeat;
        }
        else if (incoming)
            b = jmax(a, local);
        else
            a = jmin(b, local);
        std::vector<ClipGainEdit> edits;
        auto r = changeClipFade(*track(), *source, incoming, a, b,
                                range.isEmpty() ? preferredLaw[incoming ? 0 : 1] : f.law, map, edits);
        if (r.wasOk())
        {
            cursor = local;
            sendPreview(std::move(edits));
        }
        else
        {
            status = r.getErrorMessage();
            repaint();
        }
    }
}
void ClipGainEditor::mouseUp(const MouseEvent &)
{
    if (drag != Drag::none && drag != Drag::trim)
        finish();
}
void ClipGainEditor::mouseDoubleClick(const MouseEvent &e)
{
    if (!editable() || !graph.contains(e.getPosition()))
        return;
    const auto hit = hitNode(e.position);
    if (hit >= 0)
    {
        selectPoint(hit);
        if (e.mods.isShiftDown())
            deletePoint();
        return;
    }
    cursor = beatAt(e.x, true, e.mods.isAltDown());
    addPoint(cursor, dbAt(e.position.y));
}
void ClipGainEditor::mouseMove(const MouseEvent &e)
{
    if (!editable())
    {
        setMouseCursor(MouseCursor::NormalCursor);
        return;
    }
    if (graph.contains(e.getPosition()))
        setMouseCursor(hitNode(e.position) >= 0 ? MouseCursor::DraggingHandCursor : MouseCursor::CrosshairCursor);
    else if (wave.contains(e.getPosition()) && (fadeHandle(true).getDistanceFrom(e.position) < 11.f ||
                                                fadeHandle(false).getDistanceFrom(e.position) < 11.f))
        setMouseCursor(MouseCursor::LeftRightResizeCursor);
    else
        setMouseCursor(MouseCursor::NormalCursor);
}
void ClipGainEditor::mouseMagnify(const MouseEvent &e, float factor)
{
    if (std::isfinite(factor) && factor > 0)
        zoomAround(1. / factor, beatAt(e.x, false, true));
}
void ClipGainEditor::mouseWheelMove(const MouseEvent &e, const MouseWheelDetails &d)
{
    if (e.mods.isCommandDown() || e.mods.isCtrlDown())
    {
        zoomAround(d.deltaY > 0 ? .78 : 1.28, beatAt(e.x, false, true));
        return;
    }
    const auto delta = std::abs(d.deltaX) > std::abs(d.deltaY) ? d.deltaX : d.deltaY;
    setWindow(view - delta * span * .45, span);
}
bool ClipGainEditor::keyPressed(const KeyPress &key)
{
    auto code = key.getKeyCode();
    if (code == KeyPress::escapeKey)
    {
        cancelPreview();
        return true;
    }
    if (key.getModifiers().isCommandDown() && (code == 'z' || code == 'Z'))
    {
        cancelPreview();
        if (onUndo)
            onUndo(key.getModifiers().isShiftDown());
        return true;
    }
    if (key.getModifiers().isCommandDown() && (code == 'y' || code == 'Y'))
    {
        cancelPreview();
        if (onUndo)
            onUndo(true);
        return true;
    }
    if (code == KeyPress::spaceKey && onPlay)
    {
        onPlay(viewClip.beat + cursor);
        return true;
    }
    if (!editable())
        return false;
    if (code == KeyPress::deleteKey || code == KeyPress::backspaceKey)
    {
        deletePoint();
        return true;
    }
    if (code == 'A' || code == 'a')
    {
        if (!key.getModifiers().isCommandDown())
        {
            setOriginal(!original);
            return true;
        }
    }
    if (code == '[' || code == ']')
    {
        const auto indices = visibleNodeIndices(viewClip, ride, 0, viewClip.length, map);
        if (indices.isEmpty())
            return false;
        int idx = jlimit(indices.getStart(), indices.getEnd() - 1, selected + (code == ']' ? 1 : -1));
        cursor = nodeTime(idx);
        selectPoint(idx);
        if (cursor < view || cursor > view + span)
            setWindow(cursor - span * .5, span);
        return true;
    }
    if (selected < 0)
        return false;
    if (code == KeyPress::leftKey || code == KeyPress::rightKey || code == KeyPress::upKey ||
        code == KeyPress::downKey)
    {
        auto node = nodeList(viewClip, ride)[size_t(selected)];
        auto b = nodeTime(selected);
        auto step = key.getModifiers().isAltDown() ? 1. / 960. : timeline::step(session, viewClip.beat + b, map);
        if (step <= 0)
            step = 1. / 960.;
        if (code == KeyPress::leftKey || code == KeyPress::rightKey)
            b = jlimit(0., viewClip.length, b + (code == KeyPress::leftKey ? -step : step));
        else
        {
            node.muted = false;
            node.db = jlimit(-96., 24.,
                             node.db + (code == KeyPress::upKey ? 1.f : -1.f) *
                                           (key.getModifiers().isShiftDown() ? .1f : 1.f));
        }
        changeOne([&](Clip &c)
                  { return clipGain::setNode(c, selected, b, node.db, node.curve, node.muted, map, ride); });
        return true;
    }
    return false;
}
String ClipGainEditor::getTooltip()
{
    auto p = getMouseXYRelative();
    if (graph.contains(p))
    {
        int i = hitNode(p.toFloat());
        if (i >= 0)
        {
            auto &n = nodeList(viewClip, ride)[size_t(i)];
            return timeText(nodeTime(i)) + dot + (n.muted ? minusInfinity + " dB" : dbText(n.db)) +
                   ". Drag to move; Shift for fine gain, Alt for free time.";
        }
        return "Double-click to add a point. " + timeText(beatAt(p.x, false, true)) + dot +
               dbText(dbAt(float(p.y)));
    }
    if (footer.contains(p) && status.isNotEmpty())
        return status;
    if (wave.contains(p))
    {
        for (bool incoming : {true, false})
            if (fadeHandle(incoming).getDistanceFrom(p.toFloat()) < 11.f)
                return "Drag the fade handle. Hold Alt for free timing, or Shift to slide a linked crossfade.";
        return "Click to position the cursor.";
    }
    return {};
}
} // namespace studio
