#include "TakeLaneEditor.h"
#include "../AI/Lyria.h"
#include "../Engine/CompCut.h"
#include "../Engine/MidiTakeCompare.h"
#include "../Engine/StereoMonitor.h"
#include "MeterGrid.h"
#include "BeatWaveform.h"
#include "../Model/PublishFile.h"
#include "../Model/Timeline.h"
#include "ArrangementGraphics.h"
#include <set>

namespace studio
{
using namespace juce;
namespace
{
Clip *findClip(Session &s, const String &trackId, const String &clipId)
{
    for (auto &track : s.tracks)
        if (track.id == trackId && track.type == "audio")
            for (auto &c : track.clips)
                if (c.id == clipId)
                    return &c;
    return nullptr;
}
struct PreparedTake
{
    File target;
    String name;
    double duration = 0;
    std::shared_ptr<TemporaryFile> staged;
};
Result prepareTake(const File &project, const File &file, AudioFormatManager &formats, PreparedTake &result)
{
    std::unique_ptr<AudioFormatReader> source(formats.createReaderFor(file));
    if (!source || source->sampleRate <= 0 || source->lengthInSamples <= 0 || source->numChannels == 0)
        return Result::fail("Could not read " + file.getFileName());
    result.name = file.getFileNameWithoutExtension();
    result.duration = double(source->lengthInSamples) / source->sampleRate;
    source.reset();
    const auto sources = project.getChildFile("Sources");
    if (file.isAChildOf(sources))
    {
        result.target = file;
        return Result::ok();
    }
    auto destination = sources.getChildFile("Takes");
    if (auto r = destination.createDirectory(); r.failed())
        return r;
    result.target = destination.getNonexistentChildFile(result.name, file.getFileExtension());
    result.staged = std::make_shared<TemporaryFile>(result.target);
    if (!file.copyFileTo(result.staged->getFile()))
        return Result::fail("Could not copy " + file.getFileName());
    return Result::ok();
}
Result attachPrepared(Session &s, const String &trackId, const String &clipId, PreparedTake &prepared,
                      String *added)
{
    auto *c = findClip(s, trackId, clipId);
    if (!c)
        return Result::fail("The original clip is unavailable.");
    auto target = prepared.target;
    if (prepared.staged)
        target = target.getParentDirectory().getNonexistentChildFile(prepared.name, target.getFileExtension());
    const auto relative = target.getRelativePathFrom(s.folder).replaceCharacter('\\', '/');
    Clip copy = *c;
    String id;
    if (auto r = comp::addTake(copy, prepared.name, relative, 0., 0., prepared.duration, ConductorMap(s), &id);
        r.failed())
        return r;
    if (prepared.staged && !publishNewFile(prepared.staged->getFile(), target))
        return Result::fail("Could not publish " + target.getFileName());
    *c = std::move(copy);
    if (added)
        *added = id;
    return Result::ok();
}
const std::array<Colour, 8> palette{Colour(0xff79b8db), Colour(0xff65cfad), Colour(0xffe9a265),
                                    Colour(0xffb39aee), Colour(0xffdd85ae), Colour(0xff7bd2d9),
                                    Colour(0xffe6c676), Colour(0xff95b9eb)};
// Keep the recorded pass identifiable in a narrow lane while retaining the stored source name.
String laneDisplayName(const String& name)
{
    const auto separator = String::fromUTF8(" · Pass ");
    const int marker = name.lastIndexOf(separator);
    if (marker <= 0) return name;
    const auto number = name.substring(marker + separator.length());
    if (number.isEmpty() || !number.containsOnly("0123456789")) return name;
    return "Pass " + number + " / " + name.substring(0, marker);
}
bool same(const std::vector<comp::VisibleRange> &a, const std::vector<comp::VisibleRange> &b)
{
    if (a.size() != b.size())
        return false;
    for (size_t i = 0; i < a.size(); ++i)
        if (a[i].takeId != b[i].takeId || std::abs(a[i].startBeat - b[i].startBeat) > 1.e-8 ||
            std::abs(a[i].endBeat - b[i].endBeat) > 1.e-8)
            return false;
    return true;
}
} // namespace
juce::Colour takeLaneColour(size_t index)
{
    return palette[index % palette.size()];
}
Result importAlignedTake(Session &s, const String &trackId, const String &clipId, const File &file,
                         String *added)
{
    AudioFormatManager formats;
    formats.registerBasicFormats();
    PreparedTake take;
    if (auto r = prepareTake(s.folder, file, formats, take); r.failed())
        return r;
    return attachPrepared(s, trackId, clipId, take, added);
}
TakeLaneEditor::TakeLaneEditor(Session &s, String track, String region)
    : session(s), project(s.folder), trackId(std::move(track)), clipId(std::move(region))
{
    setTitle("Take lanes");
    setOpaque(true);
    setWantsKeyboardFocus(true);
    formats.registerBasicFormats();
    for (auto *c :
         std::initializer_list<Component *>{&take, &magnification, &import, &use, &audition, &play, &closer, &farther, &fit,
                                            &fade, &rangeStart, &rangeEnd, &applyRange, &compareRange, &horizontal, &vertical})
        addAndMakeVisible(c);
    for (auto *bar : {&horizontal, &vertical})
    {
        arrangementGraphics::scrollbar(*bar);
        bar->addListener(this);
    }
    magnification.setTitle("Waveform magnification");
    magnification.setTooltip("Set a shared display scale for the comp and every take.");
    magnification.setWantsKeyboardFocus(true);
    for (int id : {125,250,500,1000,2000,4000,8000,16000,32000})
        magnification.addItem("Wave "+String(id / 1000.)+String::fromUTF8("×"), id);
    magnification.onChange = [this]
    {
        const auto id=magnification.getSelectedId();
        if(id<=0)return;
        for(auto& t:session.tracks)
            if(t.id==trackId)
            {
                waveScale=t.waveformScale=id/1000.f;
                repaint();
                if(onDisplayChange) onDisplayChange();
                break;
            }
    };
    take.setTitle("Selected take");
    take.setTooltip("Choose a take to audition or use in the comp.");
    take.onChange = [this] { selectRow(take.getSelectedId() - 1); };
    import.setTitle("Import aligned takes");
    import.setTooltip(
        "Attach local performances aligned to the clip start. You can also drop audio files here.");
    import.onClick = [this] {
        if (!editable() || loading)
            return;
        chooser = std::make_unique<FileChooser>("Import aligned takes", File(),
                                                "*.wav;*.wave;*.aif;*.aiff;*.flac;*.mp3;*.ogg;*.m4a;*.caf");
        chooser->launchAsync(FileBrowserComponent::openMode | FileBrowserComponent::canSelectFiles |
                                 FileBrowserComponent::canSelectMultipleItems,
                             [safe = SafePointer<TakeLaneEditor>(this)](const FileChooser &f) {
                                 if (safe)
                                     safe->importFiles(f.getResults());
                             });
    };
    use.setTitle("Use selected take");
    use.setTooltip("Use the selected take across its available range in this clip.");
    use.onClick = [this] { chooseWhole(); };
    audition.setTitle("Audition selected take");
    audition.setTooltip("Listen to the selected source on its own without editing the comp.");
    audition.onClick = [this] {
        if (attached)
            stopAudition();
        else
            startAudition();
    };
    play.setTitle("Play comp in session");
    play.setTooltip("Play the comp in the arrangement from the cursor. Space controls the session transport.");
    play.onClick = [this] {
        stopAudition();
        if (auto *c = clip(); c && onPlayComp)
            onPlayComp(c->beat + cursor);
    };
    closer.setTitle("Zoom out");
    farther.setTitle("Zoom in");
    fit.setTitle("Fit clip");
    closer.onClick = [this] { setView(span * 1.6, viewStart + span * .5, .5); };
    farther.onClick = [this] { setView(span / 1.6, viewStart + span * .5, .5); };
    fit.onClick = [this] {
        if (auto *c = clip())
            setView(c->length, c->length * .5, .5);
    };
    rangeStart.setTitle("Comp range start in clip beats");
    rangeEnd.setTitle("Comp range end in clip beats");
    for (auto *field : {&rangeStart, &rangeEnd})
    {
        field->setInputRestrictions(18, "0123456789.");
        field->setSelectAllWhenFocused(true);
        field->setJustification(Justification::centred);
        field->setTooltip("Quarter-note beats from the start of this clip. Enter to apply the selected take.");
        field->onReturnKey = [this] { applyTypedRange(); };
    }
    applyRange.setTitle("Use selected take for beat range");
    applyRange.setTooltip("Use the selected take between these clip-relative beat positions.");
    applyRange.onClick = [this] { applyTypedRange(); };
    compareRange.setTitle("Compare current comp with selected take for beat range");
    compareRange.setTooltip("Hear the current comp and selected take at matched loudness over these clip beats.");
    compareRange.onClick = [this] { compareMenu(); };
    fade.setTitle("Comp crossfade in milliseconds");
    fade.setTooltip("Crossfade length at take changes in this clip.");
    fade.setSliderStyle(Slider::LinearHorizontal);
    fade.setTextBoxStyle(Slider::TextBoxRight, false, 49, 22);
    fade.setRange(0, 100, .1);
    fade.setTextValueSuffix(" ms");
    fade.setChangeNotificationOnlyOnRelease(true);
    fade.onValueChange = [this] {
        if (auto *c = clip(); c && editable() && std::abs(c->crossfadeMs - fade.getValue()) > .0001)
        {
            c->crossfadeMs = fade.getValue();
            changed();
        }
    };
    player.setGain(.7f);
    setSize(908, 490);
    refresh();
    startTimerHz(20);
}
TakeLaneEditor::~TakeLaneEditor()
{
    stopTimer();
    stopAudition();
    horizontal.removeListener(this);
    vertical.removeListener(this);
    for (auto &w : waves)
        w.second->removeChangeListener(this);
}
Clip *TakeLaneEditor::clip() const
{
    return session.folder == project ? findClip(session, trackId, clipId) : nullptr;
}
bool TakeLaneEditor::valid() const
{
    return clip() != nullptr;
}
bool TakeLaneEditor::editable() const
{
    return valid() && (!canEdit || canEdit());
}
void TakeLaneEditor::refresh()
{
    map=ConductorMap(session);
    for(const auto& t:session.tracks)
        if(t.id==trackId)
        {
            waveScale=jlimit(.125f,32.f,t.waveformScale);
            const int id=roundToInt(waveScale*1000.f);
            if(magnification.indexOfItemId(id)<0)
                magnification.addItem("Wave "+String(waveScale,2)+String::fromUTF8("×"),id);
            magnification.setSelectedId(id,dontSendNotification);
            break;
        }
    auto *c = clip();
    if (!c)
    {
        stopAudition();
        compareRange.setEnabled(false);
        return;
    }
    lanes.clear();
    ranges = comp::visibleRanges(*c,map);
    if (std::none_of(ranges.begin() + std::min<size_t>(1, ranges.size()), ranges.end(), [&](const auto& r) {
            return std::abs(r.startBeat - selectedBoundary) < 1.e-8;
        }))
        selectedBoundary = -1.;
    if (c->takes.empty())
        lanes.push_back({{}, c->name, c->file, 0, 0, -1, palette[0]});
    else
        for (const auto &t : c->takes)
            lanes.push_back(
                {t.id, t.name, t.file, t.start, t.offset, t.length, palette[lanes.size() % palette.size()]});
    if (ranges.empty())
        ranges.push_back({lanes[0].id, 0., c->length});
    std::set<String> paths;
    take.clear(dontSendNotification);
    selectedRow = 0;
    for (size_t i = 0; i < lanes.size(); ++i)
    {
        auto &lane = lanes[i];
        lane.displayName = laneDisplayName(lane.name);
        paths.insert(lane.file);
        take.addItem(String(int(i + 1)).paddedLeft('0', 2) + "   " + lane.displayName, int(i + 1));
        if (lane.id == selectedId)
            selectedRow = int(i);
        if (!waves.count(lane.file))
        {
            auto file = project.getChildFile(lane.file);
            if (file.existsAsFile())
            {
                auto thumb = std::make_unique<AudioThumbnail>(128, formats, cache);
                thumb->addChangeListener(this);
                thumb->setSource(new FileInputSource(file));
                waves.emplace(lane.file, std::move(thumb));
            }
        }
    }
    for (auto it = waves.begin(); it != waves.end();)
        if (!paths.count(it->first))
        {
            it->second->removeChangeListener(this);
            it = waves.erase(it);
        }
        else
            ++it;
    updateTakeSelection();
    if (rangeStart.getText().isEmpty() || enteredRangeEnd() > c->length)
        setRangeFields(0., c->length);
    applyRange.setEnabled(editable() && lanes.size() > 1);
    compareRange.setEnabled(applyRange.isEnabled());
    fade.setValue(c->crossfadeMs, dontSendNotification);
    use.setEnabled(editable() && lanes.size() > 1);
    fade.setEnabled(use.isEnabled());
    import.setEnabled(editable() && !loading);
    if (selectedBoundary > c->length)
        selectedBoundary = -1;
    if (fitted)
        span = c->length;
    span = jlimit(jmin(c->length, 1. / 64.), c->length, span);
    viewStart = jlimit(0., jmax(0., c->length - span), viewStart);
    cursor = jlimit(0., c->length, cursor);
    resized();
    repaint();
}
void TakeLaneEditor::resized()
{
    auto area = getLocalBounds();
    const bool compact = getHeight() < 370;
    const auto previousListHeight = list.getHeight();
    rowHeight = compact ? 42 : 62;
    heading = area.removeFromTop(compact ? 41 : 53);
    auto top = heading.reduced(13, compact ? 6 : 10);
    import.setBounds(top.removeFromRight(117));
    top.removeFromRight(6);
    play.setBounds(top.removeFromRight(108));
    toolsArea = area.removeFromTop(compact ? 33 : 39);
    auto tools = toolsArea.reduced(12, compact ? 3 : 5);
    take.setBounds(tools.removeFromLeft(jlimit(118, 228, getWidth() / 4)));
    tools.removeFromLeft(6);
    audition.setBounds(tools.removeFromLeft(99));
    tools.removeFromLeft(5);
    use.setBounds(tools.removeFromLeft(80));
    fit.setBounds(tools.removeFromRight(37));
    tools.removeFromRight(4);
    farther.setBounds(tools.removeFromRight(28));
    closer.setBounds(tools.removeFromRight(28));
    tools.removeFromRight(7);
    magnification.setBounds(tools.removeFromRight(jmin(104,tools.getWidth())));
    labelWidth = jlimit(120, 174, getWidth() / 5);
    ruler = area.removeFromTop(compact ? 21 : 25);
    compRow = area.removeFromTop(compact ? 45 : 60);
    area.removeFromTop(compact ? 2 : 5);
    footer = area.removeFromBottom(compact ? 53 : 63);
    auto controls = footer.withHeight(31).reduced(12, 3);
    controls.removeFromLeft(61);
    rangeStart.setBounds(controls.removeFromLeft(55));
    controls.removeFromLeft(14);
    rangeEnd.setBounds(controls.removeFromLeft(55));
    controls.removeFromLeft(5);
    applyRange.setBounds(controls.removeFromLeft(80));
    controls.removeFromLeft(5);
    compareRange.setBounds(controls.removeFromLeft(114));
    fade.setBounds(controls.removeFromRight(std::min({153, getWidth() / 4, std::max(0, controls.getWidth() - 75)})));
    auto bottom = area.removeFromBottom(9);
    horizontal.setBounds(bottom.withTrimmedLeft(labelWidth).withTrimmedRight(9));
    vertical.setBounds(area.removeFromRight(9));
    list = area;
    auto *c = clip();
    if (!c)
        return;
    horizontal.setRangeLimits(0., jmax(.001, c->length));
    horizontal.setCurrentRange(viewStart, span, dontSendNotification);
    horizontal.setSingleStepSize(span * .12);
    vertical.setRangeLimits(0., jmax(double(list.getHeight()), double(rowHeight * lanes.size())));
    vertical.setCurrentRange(vertical.getCurrentRangeStart(), list.getHeight(), dontSendNotification);
    vertical.setSingleStepSize(rowHeight * .55);
    if (previousListHeight != list.getHeight())
    {
        const int y = selectedRow * rowHeight;
        if (y < vertical.getCurrentRangeStart())
            vertical.setCurrentRangeStart(y, dontSendNotification);
        else if (y + rowHeight > vertical.getCurrentRange().getEnd())
            vertical.setCurrentRangeStart(y + rowHeight - list.getHeight(), dontSendNotification);
    }
}
Rectangle<int> TakeLaneEditor::graph(Rectangle<int> a) const
{
    return a.withLeft(labelWidth).withRight(getWidth() - 9);
}
Rectangle<int> TakeLaneEditor::row(int n) const
{
    return {0, list.getY() + n * rowHeight - roundToInt(vertical.getCurrentRangeStart()), list.getWidth(),
            rowHeight};
}
int TakeLaneEditor::laneAt(int y) const
{
    return list.contains(10, y) ? int((y - list.getY() + vertical.getCurrentRangeStart()) / rowHeight) : -1;
}
float TakeLaneEditor::xAt(double beat) const
{
    return float(labelWidth + (beat - viewStart) * graph(ruler).getWidth() / jmax(.00001, span));
}
double TakeLaneEditor::beatAt(float x, bool snap, bool free) const
{
    auto *c = clip();
    if (!c)
        return 0;
    double b = viewStart + span * (x - labelWidth) / jmax(1, graph(ruler).getWidth());
    if (snap)
        b = timeline::snap(session, c->beat + b, free,map) - c->beat;
    return jlimit(0., c->length, b);
}
Range<double> TakeLaneEditor::coverage(const Lane &lane) const
{
    auto *c = clip();
    if (!c)
        return {};
    const double first=elastic::localBeatAt(*c,lane.start,map);
    auto len = lane.length;
    if (auto it = waves.find(lane.file); it != waves.end() && it->second->getTotalLength() > 0.)
    {
        const auto real = jmax(0., it->second->getTotalLength() - lane.offset);
        len = len >= 0 ? jmin(len, real) : real;
    }
    return Range<double>(0., c->length)
        .getIntersectionWith({first, len >= 0 ? elastic::localBeatAt(*c,lane.start+len,map) : jmax(first, c->length)});
}
void TakeLaneEditor::setView(double width, double centre, double proportion)
{
    auto *c = clip();
    if (!c)
        return;
    span = jlimit(jmin(c->length, 1. / 64.), c->length, width);
    fitted = span >= c->length;
    viewStart = jlimit(0., jmax(0., c->length - span), centre - span * proportion);
    resized();
    repaint();
}
void TakeLaneEditor::selectTake(const String& id)
{
    const auto found = std::find_if(lanes.begin(), lanes.end(), [&](const auto& lane) { return lane.id == id; });
    if (found == lanes.end())
        return;
    selectRow(int(found - lanes.begin()));
    if (const auto available = coverage(*found); !available.isEmpty())
        setRangeFields(available.getStart(), available.getEnd());
}
void TakeLaneEditor::updateTakeSelection()
{
    const auto& lane = lanes[size_t(selectedRow)];
    selectedId = lane.id;
    take.setSelectedId(selectedRow + 1, dontSendNotification);
    take.setTooltip("Selected take: " + lane.name);
}
void TakeLaneEditor::selectRow(int n)
{
    if (!isPositiveAndBelow(n, int(lanes.size())))
        return;
    if (n != selectedRow)
        stopAudition();
    selectedRow = n;
    updateTakeSelection();
    const int y = n * rowHeight;
    if (y < vertical.getCurrentRangeStart())
        vertical.setCurrentRangeStart(y);
    else if (y + rowHeight > vertical.getCurrentRange().getEnd())
        vertical.setCurrentRangeStart(y + rowHeight - list.getHeight());
    repaint();
}
int TakeLaneEditor::segmentAt(double b) const
{
    for (size_t i = 0; i < ranges.size(); ++i)
        if (b >= ranges[i].startBeat && (b < ranges[i].endBeat || i + 1 == ranges.size()))
            return int(i);
    return -1;
}
int TakeLaneEditor::boundaryAt(float x) const
{
    int result = -1;
    float closest = 7.f;
    for (size_t i = 1; i < ranges.size(); ++i)
    {
        const auto d = std::abs(xAt(ranges[i].startBeat) - x);
        if (d < closest)
        {
            result = int(i);
            closest = d;
        }
    }
    return result;
}
void TakeLaneEditor::showCutMenu(size_t index)
{
    const auto* c = clip();
    if (!c) return;
    selectedBoundary = ranges[index].startBeat;
    repaint();
    const auto bothTakes = ranges[index - 1].takeId.isNotEmpty() && ranges[index].takeId.isNotEmpty();
    const auto canMatch = editable() && bothTakes && compCut::supports(*c);
    PopupMenu menu;
    if (bothTakes && !compCut::supports(*c))
        menu.addSectionHeader("Turn off Warp and clip pitch to match the cut.");
    menu.addItem(1, "Find smooth cut", canMatch);
    menu.addItem(2, "Play across cut", onPlayComp && (!sessionPlaying || !sessionPlaying()));
    menu.showMenuAsync(PopupMenu::Options().withTargetComponent(this).withMousePosition(),
        [safe = SafePointer<TakeLaneEditor>(this), cut = selectedBoundary](int choice) {
            if (!safe) return;
            if (choice == 1) safe->matchCut(cut);
            if (choice == 2) safe->playCut(cut);
        });
}
void TakeLaneEditor::matchCut(double at)
{
    auto* c = clip();
    if (!c || !editable()) return;
    const auto visible = comp::visibleRanges(*c, map);
    const auto right = std::find_if(visible.begin() + std::min<size_t>(1, visible.size()), visible.end(),
        [at](const auto& range) { return std::abs(range.startBeat - at) < 1.e-8; });
    if (right == visible.end())
    {
        setMessage("This take cut changed. Select the cut again.");
        return;
    }
    double matched = at;
    if (auto result = compCut::find(*c, map, session.folder, formats, *std::prev(right), *right, matched);
        result.failed())
    {
        setMessage(result.getErrorMessage());
        return;
    }
    const auto changeMs = map.secondsBetween(c->beat + at, c->beat + matched) * 1000.;
    const auto result = comp::moveBoundary(*c, at, matched, map);
    if (result.failed())
    {
        commit(result);
        return;
    }
    stopAudition();
    selectedBoundary = matched;
    cursor = juce::jmax(0., map.beatAfterSeconds(c->beat + matched, -.2) - c->beat);
    auto safe = SafePointer<TakeLaneEditor>(this);
    commit(result);
    if (safe)
        safe->setMessage("Moved the cut " + String(std::abs(changeMs), 2) + " ms " +
                         (changeMs < 0. ? "earlier." : "later."));
}
void TakeLaneEditor::playCut(double at)
{
    const auto* c = clip();
    if (!c || !onPlayComp || (sessionPlaying && sessionPlaying())) return;
    stopAudition();
    cursor = juce::jmax(0., map.beatAfterSeconds(c->beat + at, -.2) - c->beat);
    onPlayComp(c->beat + cursor);
    repaint();
}
void TakeLaneEditor::changed()
{
    refresh();
    if (onChange)
        onChange();
}
void TakeLaneEditor::commit(const Result &r)
{
    if (r.failed())
    {
        setMessage(r.getErrorMessage());
        return;
    }
    if (auto *c = clip(); c && !same(ranges, comp::visibleRanges(*c,map)))
    {
        status.clear();
        changed();
    }
    else
        repaint();
}
void TakeLaneEditor::setRangeFields(double a, double b)
{
    auto textFor = [](double beat)
    {
        return String(beat, beat < 100. ? 4 : 2).trimCharactersAtEnd("0").trimCharactersAtEnd(".");
    };
    shownRange = {a, b};
    shownStart = textFor(a);
    shownEnd = textFor(b);
    rangeStart.setText(shownStart, false);
    rangeEnd.setText(shownEnd, false);
}
double TakeLaneEditor::enteredRangeEnd() const
{
    const auto text = rangeEnd.getText();
    return text == shownEnd ? shownRange.getEnd() : text.getDoubleValue();
}
std::optional<Range<double>> TakeLaneEditor::readRangeFields()
{
    const auto a = rangeStart.getText(), b = rangeEnd.getText();
    const auto from = a == shownStart ? shownRange.getStart() : a.getDoubleValue();
    const auto to = enteredRangeEnd();
    const auto *c = clip();
    if (!a.containsAnyOf("0123456789") || !b.containsAnyOf("0123456789") ||
        a.indexOfChar('.') != a.lastIndexOfChar('.') || b.indexOfChar('.') != b.lastIndexOfChar('.') ||
        !c || from < 0 || from >= to || to > c->length + 1.e-11)
    {
        setMessage("Enter increasing start and end beats inside this clip.");
        return {};
    }
    return Range<double>(from, std::min(to, c->length));
}
void TakeLaneEditor::applyTypedRange()
{
    if (!editable() || lanes.size() < 2)
        return;
    const auto beats = readRangeFields();
    if (!beats)
        return;
    stopAudition();
    commit(comp::selectRange(*clip(), selectedId, beats->getStart(), beats->getEnd(), map));
}
void TakeLaneEditor::compareMenu()
{
    if (!onCompare || !editable() || lanes.size() < 2)
        return;
    const auto beats = readRangeFields();
    if (!beats)
        return;
    PopupMenu menu;
    menu.addSectionHeader("A Current comp  /  B " + lanes[size_t(selectedRow)].name);
    menu.addItem(1, "Track with effects");
    menu.addItem(2, "Full mix");
    menu.showMenuAsync(PopupMenu::Options().withTargetComponent(&compareRange),
                       [safe = SafePointer<TakeLaneEditor>(this), id = selectedId, beats = *beats](int mode)
    {
        if (mode == 0 || !safe || !safe->editable() || !safe->onCompare)
            return;
        safe->stopAudition();
        safe->onCompare(id, beats, mode == 1 ? AudioCompContext::track : AudioCompContext::mix);
    });
}
void TakeLaneEditor::chooseWhole()
{
    if (!editable() || lanes.size() < 2)
        return;
    stopAudition();
    commit(comp::selectWhole(*clip(), selectedId,map));
}
void TakeLaneEditor::setMessage(const String &message)
{
    status = message;
    repaint(footer);
}
void TakeLaneEditor::drawWave(Graphics &g, const Lane &lane, Range<double> wanted, Rectangle<int> box,
                              Colour tint)
{
    const auto *c = clip();
    const auto it = waves.find(lane.file);
    if (!c || it == waves.end() || !g.clipRegionIntersects(box))
        return;
    auto area = wanted.getIntersectionWith(coverage(lane)).getIntersectionWith({viewStart, viewStart + span});
    if (area.isEmpty())
        return;
    const int left = jmax(box.getX(), roundToInt(xAt(area.getStart()))),
              right = jmin(box.getRight(), roundToInt(xAt(area.getEnd())));
    if (right <= left)
        return;
    box = box.withLeft(left).withRight(right);
    const int channels = jmin(2, it->second->getNumChannels());
    for (int ch = 0; ch < channels; ++ch)
    {
        auto trace = box.withTop(box.getY() + box.getHeight() * ch / channels)
                         .withBottom(box.getY() + box.getHeight() * (ch + 1) / channels);
        g.setColour(tint.withMultipliedAlpha(.3f));
        g.drawHorizontalLine(trace.getCentreY(), float(left), float(right));
        g.setColour(tint);
        drawClipWaveform(g,*it->second,trace,ch,waveScale,map,*c,lane.offset-lane.start,[&](int x){return c->beat+beatAt(float(x));});
    }
}
void TakeLaneEditor::paint(Graphics &g)
{
    using namespace arrangementGraphics;
    g.fillAll(ink);
    const auto *c = clip();
    if (!c)
        return;
    g.setColour(Colour(0xff1b1d25));
    g.fillRect(heading);
    const bool compact = rowHeight < 50;
    auto top = heading.withTrimmedLeft(14).withTrimmedRight(268);
    label(g, c->name, top.withHeight(compact ? 23 : 32), compact ? 19.f : 22.f, text, true);
    String trackName;
    for (const auto &t : session.tracks)
        if (t.id == trackId)
        {
            trackName = t.name;
            break;
        }
    label(g, trackName + "   /   " + String(int(lanes.size())) + (lanes.size() == 1 ? " take" : " takes"),
          top.withTrimmedTop(compact ? 20 : 29), compact ? 11.5f : 12.5f, dim);
    g.setColour(panel);
    g.fillRect(toolsArea);
    g.fillRect(ruler);
    g.fillRect(footer);
    g.setColour(line);
    g.drawHorizontalLine(toolsArea.getBottom() - 1, 0.f, float(getWidth()));
    g.drawHorizontalLine(ruler.getBottom() - 1, 0.f, float(getWidth()));
    metric(g, "Bars / beats", ruler.reduced(13, 0), 11.7f, dim);
    const auto view = Range<double>(viewStart, viewStart + span);
    const auto pixels = double(graph(ruler).getWidth()) / span;
    auto grid = [&](Rectangle<int> zone,bool values){Graphics::ScopedSaveState save(g);g.reduceClipRegion(graph(zone));int last=-100;
        meterGrid::pulses(map,c->beat+viewStart,c->beat+view.getEnd(),pixels,[&](double beat,int bar,int pulse,double unit,double){int x=roundToInt(xAt(beat-c->beat));g.setColour(pulse?Colour(0xff2a2d37):Colour(0xff393c48));g.drawVerticalLine(x,float(zone.getY()+(values?13:0)),float(zone.getBottom()));
            if(values&&(!pulse||unit*pixels>42)&&x>=last+38){metric(g,String(bar+1)+"."+String(pulse+1),{x+4,zone.getY(),60,zone.getHeight()},11.2f,pulse?dim:text);last=x;}});};
    auto spanBox = [&](Range<double> interval, Rectangle<int> source) {
        const auto visible = interval.getIntersectionWith(view);
        if (visible.isEmpty())
            return Rectangle<int>{};
        return source.withLeft(jmax(labelWidth, roundToInt(xAt(visible.getStart()))))
            .withRight(jmin(graph(source).getRight(), roundToInt(xAt(visible.getEnd()))));
    };
    grid(ruler, true);
    g.setColour(Colour(0xff25242f));
    g.fillRect(compRow);
    label(g, "Comp", compRow.withWidth(labelWidth).reduced(13, 0).withTrimmedBottom(17), 17, text, true);
    label(g, "Playback", compRow.withWidth(labelWidth).reduced(13, 0).withTrimmedTop(22), 12, dim);
    g.setColour(line);
    g.drawHorizontalLine(compRow.getBottom() - 1, 0, float(getWidth()));
    for (size_t i = 0; i < ranges.size(); ++i)
    {
        const auto &segment = ranges[i];
        auto area = spanBox({segment.startBeat, segment.endBeat}, graph(compRow)).reduced(0, 3);
        if (area.isEmpty())
            continue;
        auto it =
            std::find_if(lanes.begin(), lanes.end(), [&](const Lane &l) { return l.id == segment.takeId; });
        if (it == lanes.end())
        {
            if (area.getWidth() >= 45)
                label(g, "Silence", area.reduced(6, 0), 12.f, dim);
            continue;
        }
        const auto colour = it->colour;
        g.setColour(ink.interpolatedWith(colour, .22f));
        g.fillRect(area);
        g.setColour(colour);
        g.fillRect(area.withHeight(3));
        const auto segmentName = it->displayName != it->name ? it->displayName
                                    : String(int(it - lanes.begin()) + 1).paddedLeft('0', 2) + "   " + it->name;
        label(g, segmentName,
              area.withHeight(20).reduced(6, 0), 12.5f, text, true);
        drawWave(g, *it, {segment.startBeat, segment.endBeat}, area.withTrimmedTop(18).reduced(0, 2), colour);
    }
    for (size_t i = 1; i < ranges.size(); ++i)
    {
        auto at = ranges[i].startBeat;
        if (!view.contains(at))
            continue;
        const int x = roundToInt(xAt(at));
        bool chosen = std::abs(selectedBoundary - at) < 1.e-7;
        g.setColour(chosen ? Colours::white : Colour(0xffc3c2cf));
        g.fillRect(x - 1, compRow.getY() + 5, 2, compRow.getHeight() - 10);
        Path marker;
        marker.startNewSubPath(float(x - 5), float(compRow.getY() + 2));
        marker.lineTo(float(x + 5), float(compRow.getY() + 2));
        marker.lineTo(float(x), float(compRow.getY() + 9));
        marker.closeSubPath();
        g.fillPath(marker);
    }
    {
        Graphics::ScopedSaveState clipped(g);
        g.reduceClipRegion(list);
        for (int n = 0; n < int(lanes.size()); ++n)
        {
            auto r = row(n);
            if (!list.intersects(r))
                continue;
            const auto &lane = lanes[size_t(n)];
            const bool chosen = n == selectedRow;
            const auto colour = lane.colour;
            g.setColour(chosen ? Colour(0xff20232d) : n % 2 ? Colour(0xff17191e) : Colour(0xff14171c));
            g.fillRect(r);
            auto avail = spanBox(coverage(lane), graph(r)).reduced(0, 4);
            g.setColour(chosen ? Colour(0xff242833) : Colour(0xff1b1e25));
            g.fillRect(avail);
            for (const auto &part : ranges)
                if (part.takeId == lane.id)
                {
                    auto active = spanBox({part.startBeat, part.endBeat}, graph(r)).reduced(0, 4);
                    if (!active.isEmpty())
                    {
                        g.setColour(ink.interpolatedWith(colour, .24f));
                        g.fillRect(active);
                        g.setColour(colour.withAlpha(.8f));
                        g.fillRect(active.withHeight(2));
                    }
                }
            grid(r, false);
            drawWave(g, lane, view, graph(r).reduced(0, 8), colour.withAlpha(chosen ? .98f : .79f));
            if (!waves.count(lane.file))
                label(g, "Missing source", graph(r).reduced(7, 0), 12, dim);
            if (chosen)
            {
                g.setColour(colour);
                g.fillRect(0, r.getY() + 5, 3, r.getHeight() - 10);
            }
            auto header = r.withWidth(labelWidth).reduced(12, 0);
            metric(g, "TAKE " + String(n + 1).paddedLeft('0', 2), header.withHeight(compact ? 18 : 29), 10.8f,
                   colour);
            label(g, lane.displayName, header.withTrimmedTop(compact ? 15 : 22).withHeight(compact ? 22 : 29), 14.4f,
                  chosen ? text : dim, true);
            g.setColour(line);
            g.drawHorizontalLine(r.getBottom() - 1, 0, float(getWidth()));
        }
        if (gesture == Gesture::swipe && gestureRow < lanes.size())
        {
            auto box = spanBox(Range<double>::between(anchor, edge), row(int(gestureRow))).reduced(0, 2);
            if (!box.isEmpty())
            {
                g.setColour(lanes[gestureRow].colour.withAlpha(.32f));
                g.fillRect(box);
                g.setColour(text);
                g.drawRect(box, 1);
            }
        }
    }
    g.setColour(line);
    g.drawVerticalLine(labelWidth - 1, float(ruler.getY()), float(list.getBottom()));
    const auto showLine = [&](double b, int topY, int endY, Colour colour) {
        if (b >= view.getStart() && b <= view.getEnd())
        {
            g.setColour(colour);
            g.drawVerticalLine(roundToInt(xAt(b)), float(topY), float(endY));
        }
    };
    showLine(cursor, ruler.getY(), list.getBottom(), accent.withAlpha(.66f));
    if (head >= 0.)
        showLine(head, compRow.getY(), list.getBottom(), text.withAlpha(.82f));
    if (gesture == Gesture::boundary)
        showLine(edge, ruler.getBottom(), list.getBottom(), Colours::white);
    g.setColour(line);
    g.drawHorizontalLine(footer.getY(), 0, float(getWidth()));
    auto hint = status.isNotEmpty()
                    ? status
                    : String("Drag a phrase on a take to use it. Drag a comp boundary to move the cut.");
    if (gesture == Gesture::swipe)
        hint = "Take " + String(int(gestureRow + 1)) + "    " +
               timeline::musical(c->beat+jmin(anchor,edge),map) + " to " +
               timeline::musical(c->beat+jmax(anchor,edge),map);
    if (gesture == Gesture::boundary)
        hint = "Comp boundary    " + timeline::musical(c->beat+edge,map) + "   /   " +
               timeline::elapsed(c->beat+edge,map);
    label(g, "Clip beats", {12, footer.getY(), 60, 31}, 12.2f, dim);
    label(g, "-", {rangeStart.getRight(), footer.getY(), 14, 31}, 12.f, dim, false, Justification::centred);
    label(g, hint, footer.withTrimmedTop(30).reduced(13, 0), 12.4f, dim);
    label(g, "Crossfade", footer.withHeight(31).withLeft(fade.getX() - 69).withRight(fade.getX() - 2), 12.2f,
          dim);
}
void TakeLaneEditor::mouseDown(const MouseEvent &e)
{
    grabKeyboardFocus();
    auto *c = clip();
    if (!c)
        return;
    const auto p = e.getPosition();
    const auto b = beatAt(e.position.x);
    if (ruler.contains(p) && p.x >= labelWidth)
    {
        cursor = b;
        repaint();
        return;
    }
    if (compRow.contains(p) && p.x >= labelWidth)
    {
        auto i = boundaryAt(e.position.x);
        if (i > 0 && e.mods.isPopupMenu())
        {
            showCutMenu(size_t(i));
            return;
        }
        if (i > 0 && editable())
        {
            gesture = Gesture::boundary;
            anchor = edge = selectedBoundary = ranges[size_t(i)].startBeat;
            boundaryLimits = {ranges[size_t(i - 1)].startBeat, ranges[size_t(i)].endBeat};
            repaint();
            return;
        }
        cursor = b;
        selectedBoundary = -1;
        if (int seg = segmentAt(b); seg >= 0)
        {
            auto match = std::find_if(lanes.begin(), lanes.end(),
                                      [&](const Lane &l) { return l.id == ranges[size_t(seg)].takeId; });
            if (match != lanes.end())
                selectRow(int(match - lanes.begin()));
        }
        repaint();
        return;
    }
    const int n = laneAt(e.y);
    if (!isPositiveAndBelow(n, int(lanes.size())))
        return;
    selectRow(n);
    selectedBoundary = -1;
    if (e.mods.isPopupMenu())
    {
        PopupMenu m;
        m.addItem(1, "Audition this take");
        m.addItem(2, "Use this take in comp", editable() && lanes.size() > 1);
        const auto id = selectedId;
        const auto source = lyria::placedTakeLaneSourcePath(*c, id);
        if (onRevealTakeSource && source.isNotEmpty())
            m.addItem(3, "Reveal this take in Generate");
        m.showMenuAsync(PopupMenu::Options().withTargetComponent(this).withMousePosition(),
                        [safe = SafePointer<TakeLaneEditor>(this), id, source](int item) {
                            if (!safe || safe->selectedId != id)
                                return;
                            if (item == 1)
                                safe->startAudition();
                            if (item == 2)
                                safe->chooseWhole();
                            if (item == 3 && safe->onRevealTakeSource)
                            {
                                const auto* current = safe->clip();
                                if (!current || source != lyria::placedTakeLaneSourcePath(*current, id))
                                {
                                    safe->setMessage("The take lane changed. Choose its source again.");
                                    return;
                                }
                                safe->stopAudition();
                                safe->onRevealTakeSource(id);
                            }
                        });
        return;
    }
    if (p.x < labelWidth || !editable())
        return;
    cursor = b;
    if (lanes.size() > 1)
    {
        gesture = Gesture::swipe;
        gestureRow = size_t(n);
        anchor = edge = beatAt(e.position.x, true, e.mods.isAltDown());
    }
    repaint();
}
void TakeLaneEditor::mouseDrag(const MouseEvent &e)
{
    if (gesture == Gesture::none)
        return;
    edge = beatAt(e.position.x, true, e.mods.isAltDown());
    if (gesture == Gesture::boundary)
    {
        const auto margin = jmin(1. / 960., boundaryLimits.getLength() / 3.);
        edge = jlimit(boundaryLimits.getStart() + margin, boundaryLimits.getEnd() - margin, edge);
    }
    repaint();
}
void TakeLaneEditor::mouseUp(const MouseEvent &e)
{
    auto *c = clip();
    const auto action = gesture;
    if (action == Gesture::none)
        return;
    if (e.mouseWasDraggedSinceMouseDown())
        mouseDrag(e);
    gesture = Gesture::none;
    if (!c || !editable())
    {
        repaint();
        return;
    }
    if (action == Gesture::boundary && std::abs(edge - anchor) > 1e-8)
    {
        auto r = comp::moveBoundary(*c, anchor,edge,map);
        if (r.wasOk())
            selectedBoundary = edge;
        commit(r);
    }
    if (action == Gesture::swipe && e.getDistanceFromDragStart() >= 3 && std::abs(edge - anchor) > 1e-8 &&
        gestureRow < lanes.size())
    {
        setRangeFields(jmin(anchor, edge), jmax(anchor, edge));
        commit(
            comp::selectRange(*c, lanes[gestureRow].id, jmin(anchor, edge), jmax(anchor,edge),map));
    }
    repaint();
}
void TakeLaneEditor::mouseDoubleClick(const MouseEvent &e)
{
    if (e.mods.isPopupMenu() || !list.contains(e.getPosition()))
        return;
    gesture = Gesture::none;
    const int n = laneAt(e.y);
    if (isPositiveAndBelow(n, int(lanes.size())))
    {
        selectRow(n);
        chooseWhole();
    }
}
void TakeLaneEditor::mouseMove(const MouseEvent &e)
{
    setMouseCursor(compRow.contains(e.getPosition()) && boundaryAt(e.position.x) > 0
                       ? MouseCursor::LeftRightResizeCursor
                   : list.contains(e.getPosition()) && e.x >= labelWidth ? MouseCursor::CrosshairCursor
                                                                         : MouseCursor::NormalCursor);
}
void TakeLaneEditor::mouseWheelMove(const MouseEvent &e, const MouseWheelDetails &w)
{
    if (e.mods.isCommandDown() || e.mods.isCtrlDown())
    {
        double fraction = jlimit(0., 1., (e.x - labelWidth) / double(jmax(1, graph(ruler).getWidth())));
        setView(span * std::exp(-w.deltaY * 1.25), beatAt(e.position.x), fraction);
    }
    else if (e.mods.isShiftDown() || std::abs(w.deltaX) > std::abs(w.deltaY))
        horizontal.setCurrentRangeStart(
            viewStart - (std::abs(w.deltaX) > std::abs(w.deltaY) ? w.deltaX : w.deltaY) * span * .45);
    else
        vertical.setCurrentRangeStart(vertical.getCurrentRangeStart() - w.deltaY * rowHeight * 2.5);
}
String TakeLaneEditor::getTooltip()
{
    auto p = getMouseXYRelative();
    if (compRow.contains(p))
        return "Drag a cut to move it. Right-click a cut to match waveforms or play across the splice. "
               "Use Shift+Enter to match a selected cut.";
    const int lane = laneAt(p.y);
    if (isPositiveAndBelow(lane, int(lanes.size())))
    {
        const auto& fullName = lanes[size_t(lane)].name;
        if (p.x < labelWidth) return fullName;
        return fullName + "\nDrag across a phrase to use this take. Option / Alt bypasses snap. Double-click to use the whole take.";
    }
    return {};
}
void TakeLaneEditor::scrollBarMoved(ScrollBar *s, double x)
{
    if (s == &horizontal)
        viewStart = x;
    repaint();
}
void TakeLaneEditor::moveHead(double next)
{
    if (next == head)
        return;
    const auto updateLine = [&](double value) {
        if (value >= viewStart && value <= viewStart + span)
            repaint(roundToInt(xAt(value)) - 2, compRow.getY(), 5, list.getBottom() - compRow.getY());
    };
    updateLine(head);
    head = next;
    updateLine(head);
}
void TakeLaneEditor::position(double b)
{
    if (auto *c = clip())
    {
        projectHead = b - c->beat;
        if (!attached)
            moveHead(projectHead);
    }
}
bool TakeLaneEditor::keyPressed(const KeyPress &k)
{
    auto mods = k.getModifiers();
    auto *c = clip();
    if (!c)
        return false;
    if (mods.isCommandDown() && (k.isKeyCode('Z') || k.isKeyCode('Y')))
    {
        gesture = Gesture::none;
        stopAudition();
        if (onUndoRedo)
            onUndoRedo(mods.isShiftDown() || k.isKeyCode('Y'));
        return true;
    }
    if (k.isKeyCode(KeyPress::escapeKey))
    {
        gesture = Gesture::none;
        selectedBoundary = -1;
        stopAudition();
        repaint();
        return true;
    }
    if (k.isKeyCode(KeyPress::upKey) || k.isKeyCode(KeyPress::downKey))
    {
        selectRow(jlimit(0, int(lanes.size() - 1), selectedRow + (k.isKeyCode(KeyPress::upKey) ? -1 : 1)));
        return true;
    }
    if (k.isKeyCode(KeyPress::spaceKey))
    {
        if (play.onClick)
            play.onClick();
        return true;
    }
    if (k.isKeyCode(KeyPress::returnKey))
    {
        if (mods.isShiftDown())
        {
            if (selectedBoundary >= 0.) matchCut(selectedBoundary);
            else setMessage("Select a take cut first.");
        }
        else chooseWhole();
        return true;
    }
    if ((k.isKeyCode(KeyPress::leftKey) || k.isKeyCode(KeyPress::rightKey)) && selectedBoundary >= 0. &&
        editable())
    {
        const double direction = k.isKeyCode(KeyPress::leftKey) ? -1. : 1.;
        double step=timeline::step(session,c->beat+selectedBoundary,map);
        if (mods.isAltDown() || step <= 0)
            step = 1. / 96.;
        const auto b = selectedBoundary + direction * step;
        auto r = comp::moveBoundary(*c, selectedBoundary,b,map);
        if (r.wasOk())
            selectedBoundary = b;
        commit(r);
        return true;
    }
    return false;
}
bool TakeLaneEditor::isInterestedInFileDrag(const StringArray &files)
{
    return editable() && !loading && !files.isEmpty();
}
void TakeLaneEditor::filesDropped(const StringArray &paths, int, int)
{
    Array<File> files;
    for (const auto &path : paths)
        files.add(File(path));
    importFiles(std::move(files));
}
void TakeLaneEditor::importFiles(Array<File> files)
{
    if (files.isEmpty() || loading || !editable())
        return;
    loading = true;
    import.setEnabled(false);
    setMessage("Importing aligned takes...");
    const auto folder = project;
    if (!Thread::launch([safe = SafePointer<TakeLaneEditor>(this), folder, files = std::move(files)] {
            AudioFormatManager readers;
            readers.registerBasicFormats();
            auto prepared = std::make_shared<std::vector<PreparedTake>>();
            StringArray errors;
            for (const auto &f : files)
            {
                PreparedTake source;
                auto r = prepareTake(folder, f, readers, source);
                if (r.failed())
                    errors.add(r.getErrorMessage());
                else
                    prepared->push_back(std::move(source));
            }
            MessageManager::callAsync([safe, prepared, errors = std::move(errors)]() mutable {
                if (!safe)
                    return;
                safe->loading = false;
                if (!safe->editable())
                {
                    safe->setMessage("Import canceled because the clip is unavailable for editing.");
                    safe->refresh();
                    return;
                }
                int imported = 0;
                String last;
                for (auto &source : *prepared)
                {
                    auto r = attachPrepared(safe->session, safe->trackId, safe->clipId, source, &last);
                    if (r.wasOk())
                        ++imported;
                    else
                        errors.add(r.getErrorMessage());
                }
                if (imported > 0)
                {
                    safe->selectedId = last;
                    safe->changed();
                }
                else
                    safe->refresh();
                safe->setMessage(errors.isEmpty() ? String(imported) +
                                                        (imported == 1 ? " take imported." : " takes imported.")
                                                  : errors.joinIntoString("  "));
            });
        }))
    {
        loading = false;
        refresh();
        setMessage("Could not start the take importer.");
    }
}
void TakeLaneEditor::startAudition()
{
    stopAudition();
    auto *c = clip();
    if (!c || !isPositiveAndBelow(selectedRow, int(lanes.size())) || !editable())
        return;
    const auto &lane = lanes[size_t(selectedRow)];
    std::unique_ptr<AudioFormatReader> reader(formats.createReaderFor(project.getChildFile(lane.file)));
    if (!reader)
    {
        setMessage("Could not read the selected source.");
        return;
    }
    const auto rate = reader->sampleRate;
    auto available = coverage(lane);
    if (available.isEmpty())
    {
        setMessage("The selected take has no audio in this clip.");
        return;
    }
    auditionStart =
        (available.contains(cursor) && available.getEnd() - cursor > 1.e-5) ? cursor : available.getStart();
    const auto from =
        jlimit<int64>(0, reader->lengthInSamples,
                      std::llround((lane.offset+elastic::sourceAt(*c,auditionStart,map)-lane.start) * rate));
    const auto count = jmin<int64>(reader->lengthInSamples - from,
                                   std::llround((elastic::sourceAt(*c,available.getEnd(),map)-elastic::sourceAt(*c,auditionStart,map))*rate));
    if (count <= 0)
    {
        setMessage("The selected take has no audio at the cursor.");
        return;
    }
    auto *manager = beginAudition ? beginAudition() : nullptr;
    if (!manager || !manager->getCurrentAudioDevice())
    {
        setMessage("Choose an audio output and finish recording before auditioning.");
        return;
    }
    if (!readerThread.isThreadRunning() && !readerThread.startThread())
    {
        setMessage("Could not start the audition reader.");
        return;
    }
    auto subsection = std::make_unique<AudioSubsectionReader>(reader.release(), from, count, true);
    audio = std::make_unique<AudioFormatReaderSource>(subsection.release(), true);
    transport.setSource(audio.get(), 32768, &readerThread, rate);
    player.setSource(&transport);
    attached = manager;
    attachMonitorSource(*attached, &player);
    transport.setPosition(0.);
    transport.start();
    audition.setButtonText("Stop");
    audition.glyph = ui::Icon::stop;
    audition.repaint();
    setMessage("Auditioning original take " + lane.name);
}
void TakeLaneEditor::stopAudition()
{
    if (attached)
    {
        if (auto *device = attached->getCurrentAudioDevice(); device && device->isPlaying())
            transport.stop();
        detachMonitorSource(*attached, &player);
        attached = nullptr;
    }
    player.setSource(nullptr);
    transport.setSource(nullptr);
    audio.reset();
    moveHead(projectHead);
    audition.setButtonText("Audition");
    audition.glyph = ui::Icon::headphones;
    audition.repaint();
    if (status.startsWith("Auditioning "))
        status.clear();
    repaint();
}
void TakeLaneEditor::timerCallback()
{
    if (isShowing() && sessionPlaying)
    {
        const bool running = sessionPlaying();
        if (running != play.active)
        {
            play.active = running;
            play.glyph = running ? ui::Icon::stop : ui::Icon::play;
            play.setButtonText(running ? "Stop comp" : "Play comp");
            play.repaint();
        }
    }
    if (attached)
    {
        if (!transport.isPlaying() || !isShowing())
            stopAudition();
        else
        {
            if(auto* c=clip())moveHead(elastic::localBeatAt(*c,elastic::sourceAt(*c,auditionStart,map)+transport.getCurrentPosition(),map));
        }
    }
}
} // namespace studio
