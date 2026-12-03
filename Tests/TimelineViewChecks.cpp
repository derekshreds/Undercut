#include "../Source/UI/Arrangement.h"
#include "../Source/UI/AutomationEnvelope.h"
#include "../Source/UI/TimelineRuler.h"
#include "../Source/Model/ClipBatch.h"
#include "../Source/Model/ClipGain.h"
#include "../Source/Model/Elastic.h"
#include "../Source/Model/MidiComp.h"
#include "../Source/Model/SectionEdit.h"
#include <juce_audio_formats/juce_audio_formats.h>
#include <filesystem>
#include <stdexcept>

namespace studio
{
namespace
{
using namespace juce;
void require(bool ok, String what)
{
    if (!ok) throw std::runtime_error(("Timeline view: " + what).toStdString());
}
bool closeTo(double a, double b, double tolerance = 1.e-5) { return std::abs(a - b) <= tolerance; }
MouseEvent event(Component& c, juce::Point<float> pos, juce::Point<float> start, int mods, bool moved)
{
    auto time = Time::getCurrentTime();
    return { Desktop::getInstance().getMainMouseSource(), pos, ModifierKeys(mods), 1, 0, 0, 0, 0, &c, &c, time, start, time, 1, moved };
}
void gesture(Component& c, float x, float y, float dx, float dy, int extra = 0)
{
    const juce::Point<float> p(x, y), to(x + dx, y + dy);
    const int mods = ModifierKeys::leftButtonModifier | extra;
    c.mouseDown(event(c, p, p, mods, false));
    if (dx != 0 || dy != 0) c.mouseDrag(event(c, to, p, mods, true));
    c.mouseUp(event(c, to, p, extra, dx != 0 || dy != 0));
}

void checkClipNudge(const Session& fixture)
{
    auto s = fixture;
    s.snapGrid = 4.;
    s.meters = {{1, 7, 8}};
    s.tracks[0].clips[0].beat = 3.6;
    s.tracks[1].clips[0].beat = 3.75;
    const auto audio = s.tracks[0].clips[0];
    const auto midi = s.tracks[1].clips[0];
    const clipBatch::Selection phrase{{s.tracks[0].id, audio.id}, {s.tracks[1].id, midi.id}};
    bool grouped = false;
    require(clipBatch::setGrouped(s, phrase, true, grouped).wasOk() && grouped,
            "could not group the mixed audio and MIDI nudge fixture");
    Arrangement view(s);
    view.setVisible(true);
    view.setSize(1000, 360);
    view.fitSong();
    auto& canvas = *view.getChildComponent(0);
    const auto ruler = std::find_if(canvas.getChildren().begin(), canvas.getChildren().end(), [](auto* child) {
        return dynamic_cast<TimelineRuler*>(child) != nullptr;
    });
    require(ruler != canvas.getChildren().end(), "missing arranger ruler");
    const auto left = KeyPress(KeyPress::leftKey);
    const auto right = KeyPress(KeyPress::rightKey);
    const auto fineRight = KeyPress(KeyPress::rightKey, ModifierKeys::altModifier, 0);
    require(!canvas.keyPressed(left) && !canvas.keyPressed(right), "empty selection consumed arrow keys");
    gesture(canvas, float((*ruler)->getX() + view.pixelsPerBeat() * 4.25),
            float((*ruler)->getBottom() + s.tracks[0].rowHeight + 18), 0, 0);
    require(closeTo(view.selectedClipSpan().getStart(), 3.6) && closeTo(view.selectedClipSpan().getEnd(), 7.75),
            "click did not focus the MIDI clip and select its audio partner");
    int commits = 0;
    String feedback;
    view.onChange = [&] { ++commits; };
    view.onClipBatchMessage = [&](const auto& message) { feedback = message; };
    auto at = [&](double beat) {
        const auto& movedAudio = s.tracks[0].clips[0];
        const auto& movedMIDI = s.tracks[1].clips[0];
        return closeTo(movedMIDI.beat, beat) && closeTo(movedAudio.beat, beat - .15) &&
               movedAudio.file == audio.file && movedAudio.length == audio.length &&
               movedMIDI.length == midi.length && movedMIDI.notes[0].beat == midi.notes[0].beat &&
               !movedAudio.clipGroupId.isEmpty() && movedAudio.clipGroupId == movedMIDI.clipGroupId;
    };
    require(canvas.keyPressed(left) && at(3.75) && commits == 0 && feedback.isNotEmpty(),
            "bound check moved part of the group before beat zero");
    require(canvas.keyPressed(right) && at(4.) && commits == 1 &&
                canvas.keyPressed(right) && at(7.5) && commits == 2 &&
                canvas.keyPressed(left) && at(4.) && commits == 3,
            "bar nudge skipped a 4/4 to 7/8 boundary or changed the phrase");
    s.snapGrid = .5;
    s.tripletGrid = true;
    require(canvas.keyPressed(left) && at(11. / 3.) &&
                canvas.keyPressed(right) && at(4.) && canvas.keyPressed(right) && at(13. / 3.),
            "triplet nudge skipped the bar line or ignored the new grid");
    require(canvas.keyPressed(fineRight) && at(13. / 3. + 1. / 96.), "Alt arrow did not use fine timing");
    s.snapGrid = 0.;
    require(canvas.keyPressed(left) && at(13. / 3.) && commits == 8,
            "Snap Off did not use the same fine timing");
    feedback.clear();
    s.tracks[0].freeze.emplace();
    require(canvas.keyPressed(right) && at(13. / 3.) && commits == 8 && feedback.contains("frozen"),
            "nudge changed a selection with a frozen group member");
}

void checkClipTrim(const Session& fixture)
{
    using clipBatch::TrimEdge;
    auto s = fixture;
    s.tempos = {{0., 120., true}, {8., 144., false}};
    const ConductorMap map(s);
    auto audio = s.tracks[0].clips[0];
    audio.beat = 1.;
    audio.offset = .14;
    AudioTake lane;
    lane.file = audio.file;
    lane.length = 2.;
    audio.takes.push_back(lane);
    audio.compRanges.push_back({lane.id, 0., 2.});
    const auto pair = Uuid().toString();
    audio.gain.fadeOut = {2., 3., FadeLaw::equalPower, true, pair};
    require(elastic::enable(audio, map).wasOk(), "could not create the warped audio trim fixture");
    auto other = fixture.tracks[0].clips[0];
    other.id = Uuid().toString();
    other.beat = 3.;
    other.gain.fadeIn = {0., 1., FadeLaw::equalPower, true, pair};
    auto before = fixture.tracks[0].clips[0];
    before.id = Uuid().toString();
    before.length = .5;
    s.tracks[0].clips = {audio, other, before};

    auto midi = s.tracks[1].clips[0];
    midi.beat = 1.375;
    midi.notes = {{60, .375, 2., .7f}, {65, 3.25, .5, .8f}};
    require(midiComp::create(midi).wasOk(), "could not create the MIDI trim stack");
    MidiTake alternative;
    alternative.name = "Second performance";
    alternative.length = 4.;
    alternative.notes = {{67, 1.75, .5, .8f}};
    const auto alt = alternative.id;
    require(midiComp::addTake(midi, std::move(alternative)).wasOk() &&
                midiComp::selectRange(midi, alt, 1.5, 2.5).wasOk(),
            "could not select the trimmed MIDI performance");
    const auto sources = JSON::toString(midiComp::encode(midi)["takes"]);
    s.tracks[1].clips[0] = midi;
    const clipBatch::Selection selected{{s.tracks[0].id, audio.id}, {s.tracks[0].id, before.id},
                                       {s.tracks[1].id, midi.id}};
    bool grouped = false;
    require(clipBatch::setGrouped(s, selected, true, grouped).wasOk() && grouped, "could not group trim clips");
    const auto groupId = s.tracks[0].clips[0].clipGroupId;

    bool needsWarp = false;
    auto blocked = s;
    blocked.tracks[1].freeze.emplace();
    require(clipBatch::trim(blocked, selected, 2.375, TrimEdge::start, map, needsWarp).failed() &&
                blocked.tracks[0].clips[0].beat == 1. && !needsWarp,
            "a frozen member allowed a partial trim");
    require(clipBatch::trim(s, selected, 2.375, TrimEdge::start, map, needsWarp).wasOk() && needsWarp,
            "start trim did not prepare the selected warped audio");
    const auto& rightAudio = s.tracks[0].clips[0];
    const auto& rightMIDI = s.tracks[1].clips[0];
    require(rightAudio.id == audio.id && rightAudio.beat == 2.375 && rightAudio.length == 2.625 &&
                rightAudio.elastic.viewStart == 1.375 && rightAudio.takes.size() == 1 &&
                rightAudio.takes[0].id == lane.id && rightAudio.compRanges.size() == 1 &&
                closeTo(rightAudio.offset, elastic::sourceAt(audio, 1.375, map), 1.e-10) &&
                rightAudio.gain.fadeOut.pairId == pair && s.tracks[0].clips[1].gain.fadeIn.pairId == pair,
            "start trim lost source, warp position, comp, or an unaffected crossfade");
    require(rightMIDI.id == midi.id && rightMIDI.beat == 2.375 && rightMIDI.length == 3. &&
                rightMIDI.midiComp.viewStart == 1. && midiComp::validate(rightMIDI).wasOk() &&
                JSON::toString(midiComp::encode(rightMIDI)["takes"]) == sources &&
                clipBatch::groupMembers(s, groupId) == selected && s.tracks[0].clips[2].length == before.length,
            "start trim lost the MIDI sources or changed a selected clip before the playhead");

    needsWarp = false;
    require(clipBatch::trim(s, selected, 3.5, TrimEdge::end, map, needsWarp).wasOk() && needsWarp &&
                s.tracks[0].clips[0].beat == 2.375 && s.tracks[0].clips[0].length == 1.125 &&
                s.tracks[1].clips[0].beat == 2.375 && s.tracks[1].clips[0].length == 1.125 &&
                s.tracks[0].clips[0].gain.fadeOut.pairId.isEmpty() && s.tracks[0].clips[1].gain.fadeIn.pairId.isEmpty() &&
                closeTo(clipGain::gainAt(s.tracks[0].clips[0], .875, map), clipGain::gainAt(audio, 2.25, map), 1.e-10) &&
                clipBatch::groupMembers(s, groupId) == selected,
            "end trim moved a clip, changed the remaining fade or kept a broken crossfade link");
    require(clipBatch::trim(s, selected, 3.5, TrimEdge::end, map, needsWarp).failed() &&
                s.tracks[0].clips[0].length == 1.125,
            "trim at an existing boundary changed the project");
}

void checkMultitrackClips(const Session &fixture)
{
    Session s = fixture;
    s.bars = 16;
    s.snapGrid = 1.;
    s.tracks[0].clips[0].beat = 1.;
    s.tracks[1].clips[0].beat = 2.5;
    auto &left = s.tracks[0].clips[0];
    Clip right = left;
    right.id = Uuid().toString();
    right.beat = 3.;
    const auto fadeId = Uuid().toString();
    left.gain.fadeOut = {2., 4., FadeLaw::equalPower, true, fadeId};
    right.gain.fadeIn = {0., 2., FadeLaw::equalPower, true, fadeId};
    clipBatch::Selection phrase{{s.tracks[0].id, left.id}, {s.tracks[0].id, right.id},
                                {s.tracks[1].id, s.tracks[1].clips[0].id}};
    s.tracks[0].clips.push_back(right);
    const auto map = ConductorMap(s);
    clipBatch::Clipboard source;
    require(clipBatch::capture(s, phrase, source).wasOk() && source.span == Range<double>(1., 7.),
            "clipboard did not collect the complete multitrack phrase");
    Session partial = s;
    const clipBatch::Selection one{{s.tracks[0].id, s.tracks[0].clips[0].id}};
    require(clipBatch::move(partial, one, 10., map).wasOk() && partial.tracks[0].clips[0].gain.fadeOut.pairId.isEmpty() &&
                partial.tracks[0].clips[1].gain.fadeIn.pairId.isEmpty(), "moving one side left a stale crossfade link");
    require(clipBatch::move(s, phrase, 2., map).wasOk() && s.tracks[0].clips[0].beat == 3. &&
                s.tracks[1].clips[0].beat == 4.5 &&
                s.tracks[0].clips[0].gain.fadeOut.pairId == fadeId,
            "group shift changed timing relationships or unlinked its crossfade");
    require(clipBatch::move(s, phrase, -7., map).failed() && s.tracks[0].clips[0].beat == 3. &&
                s.tracks[1].clips[0].beat == 4.5, "out-of-range move changed part of the arrangement");
    clipBatch::Selection pasted;
    auto stale = s;
    stale.tracks.pop_back();
    require(clipBatch::paste(stale, source, 12., map, pasted).failed() && stale.tracks[0].clips.size() == 2,
            "paste to a removed track applied only part of the phrase");
    require(clipBatch::paste(s, source, 12., map, pasted).wasOk() && pasted.size() == 3 &&
                s.tracks[0].clips[2].beat == 12. && s.tracks[1].clips[1].beat == 13.5 &&
                s.tracks[0].clips[2].file == s.tracks[0].clips[0].file &&
                s.tracks[1].clips[1].notes[0].pitch == s.tracks[1].clips[0].notes[0].pitch,
            "paste lost a track assignment, audio source, note, or beat offset");
    const auto paired = s.tracks[0].clips[2].gain.fadeOut.pairId;
    require(paired.isNotEmpty() && paired != fadeId && paired == s.tracks[0].clips[3].gain.fadeIn.pairId,
            "copied crossfade did not receive an independent link");
    require(clipBatch::erase(s, pasted).wasOk() && s.tracks[0].clips.size() == 2 && s.tracks[1].clips.size() == 1,
            "multitrack delete removed an original clip");

    Session persistent = s;
    bool changed = false;
    require(clipBatch::setGrouped(persistent, phrase, true, changed).wasOk() && changed,
            "Cross-track grouping did not change the project");
    const auto id = persistent.tracks[0].clips.front().clipGroupId;
    require(id.isNotEmpty() && clipBatch::groupMembers(persistent, id) == phrase,
            "The group did not include all selected sources");
    require(clipBatch::capture(persistent, one, source).wasOk() && source.entries[0].clip.clipGroupId.isEmpty(),
            "Copying an individual member kept an orphaned group");
    require(clipBatch::capture(persistent, phrase, source).wasOk() &&
                clipBatch::paste(persistent, source, 12., map, pasted).wasOk(), "Failed to duplicate a saved group");
    const auto copyId = persistent.tracks[0].clips[2].clipGroupId;
    require(copyId != id && clipBatch::groupMembers(persistent, copyId) == pasted,
            "A duplicate remained linked to the original group");
    require(clipBatch::erase(persistent, pasted).wasOk() && clipBatch::restoreGroups(persistent, s) &&
                persistent.tracks[0].clips.front().clipGroupId.isEmpty(), "Restoring grouping changed other clip data");
    require(clipBatch::setGrouped(persistent, phrase, true, changed).wasOk() && changed, "Could not restore group fixture");
    persistent.sections = {{"intro", "Intro", 0.}, {"out", "Out", 12.}};
    Session repeated;
    require(arrangeSections(persistent, {"intro", "intro"}, repeated).wasOk() && repeated.tracks[0].clips.size() == 4,
            "Could not repeat the section containing the clip group");
    const auto firstId = repeated.tracks[0].clips[0].clipGroupId;
    const auto secondId = repeated.tracks[0].clips[2].clipGroupId;
    require(firstId.isNotEmpty() && secondId.isNotEmpty() && firstId != secondId &&
                clipBatch::groupMembers(repeated, firstId).size() == 3 && clipBatch::groupMembers(repeated, secondId).size() == 3,
            "Repeated section groups did not stay separate across all tracks");

    auto cutGroup = persistent;
    cutGroup.tracks[1].clips[0].notes.push_back({64, 2.5, .5, .7f});
    const auto leftGroup = cutGroup.tracks[0].clips[0].clipGroupId;
    clipBatch::Split cut;
    const auto splitStatus = clipBatch::split(cutGroup, phrase, 6., map, cut);
    require(splitStatus.wasOk(), splitStatus.getErrorMessage());
    require(cut.splitClips.size() == 3 &&
                cutGroup.tracks[0].clips.size() == 4 && cutGroup.tracks[1].clips.size() == 2,
            "A split did not cut all selected tracks");
    const auto &rightAudio = cutGroup.tracks[0].clips[1];
    const auto &rightMIDI = cutGroup.tracks[1].clips[1];
    require(rightAudio.beat == 6. && rightMIDI.beat == 6. && rightMIDI.notes.size() == 1 &&
                rightMIDI.notes[0].pitch == 64 && closeTo(rightMIDI.notes[0].beat, 1.) &&
                cutGroup.tracks[0].clips[0].clipGroupId == leftGroup && rightAudio.clipGroupId != leftGroup &&
                clipBatch::groupMembers(cutGroup, rightAudio.clipGroupId) == cut.right,
            "Split did not preserve source timing and make an independent right-hand group");
    auto blockedCut = persistent;
    blockedCut.tracks[1].freeze.emplace();
    require(clipBatch::split(blockedCut, phrase, 6., map, cut).failed() && blockedCut.tracks[0].clips.size() == 2,
            "A frozen group member let an incomplete split through");

    {
        auto editable = persistent;
        auto target = makeTrack("audio", "Processing layer", 2);
        const auto targetId = target.id;
        editable.tracks.push_back(target);
        const clipBatch::Selection pair{{editable.tracks[0].id, editable.tracks[0].clips[0].id},
                                         {editable.tracks[0].id, editable.tracks[0].clips[1].id}};
        clipBatch::Clipboard material;
        require(clipBatch::capture(editable, pair, material).wasOk() && clipBatch::canPasteTo(material, target),
                "could not capture a matching destination clipboard");
        clipBatch::Selection copies;
        auto withoutSource = editable;
        withoutSource.tracks.erase(withoutSource.tracks.begin());
        require(clipBatch::paste(withoutSource, material, 14., map, copies, targetId).wasOk() && copies.size() == 2,
                "paste onto a new track depended on the original channel still existing");
        const auto &copy = withoutSource.tracks.back().clips;
        require(copy[0].beat == 14. && copy[1].beat == 16. && copy[0].file == editable.tracks[0].clips[0].file &&
                    copy[0].id != editable.tracks[0].clips[0].id && copy[0].gain.fadeOut.pairId.isNotEmpty() &&
                    copy[0].gain.fadeOut.pairId == copy[1].gain.fadeIn.pairId && copy[0].gain.fadeOut.pairId != fadeId,
                "destination paste changed source media, spacing or crossfade ownership");
        clipBatch::Selection moved;
        bool warped = false;
        require(clipBatch::moveToTrack(editable, phrase, targetId, moved, warped).failed() &&
                    editable.tracks.back().clips.empty() && editable.tracks[0].clips.size() == 2,
                "mixed instrument and audio selection moved partway");
        auto halfPair = editable;
        require(clipBatch::moveToTrack(halfPair, one, targetId, moved, warped).wasOk() &&
                    halfPair.tracks.front().clips.front().gain.fadeIn.pairId.isEmpty() &&
                    halfPair.tracks.back().clips.front().gain.fadeOut.pairId.isEmpty(),
                "moving one side left a shared fade across tracks");
        const auto moving = editable.tracks[0].clips;
        require(clipBatch::moveToTrack(editable, pair, targetId, moved, warped).wasOk() && moved.size() == 2 &&
                    editable.tracks[0].clips.empty(), "the selected pair did not move together");
        const auto &received = editable.tracks.back().clips;
        require(received[0].id == moving[0].id && received[1].id == moving[1].id &&
                    received[0].beat == moving[0].beat && received[1].beat == moving[1].beat &&
                    received[0].clipGroupId == moving[0].clipGroupId &&
                    received[0].gain.fadeOut.pairId == received[1].gain.fadeIn.pairId &&
                    received[0].gain.fadeOut.pairId.isNotEmpty(),
                "move changed identities, timing, grouping or the complete fade");
    }

    s.tracks[0].clips.pop_back();
    Arrangement view(s);
    view.setVisible(true);
    view.setSize(1000, 400);
    view.fitSong();
    auto *canvas = view.getChildComponent(0);
    TimelineRuler *ruler = nullptr;
    ScrollBar *horizontal = nullptr;
    for (auto *child : canvas->getChildren())
    {
        if (auto *r = dynamic_cast<TimelineRuler *>(child)) ruler = r;
        if (auto *bar = dynamic_cast<ScrollBar *>(child); bar && !bar->isVertical()) horizontal = bar;
    }
    require(ruler && horizontal, "selection test could not locate the timeline");
    auto x = [&](double b) { return double(ruler->getX()) + b * view.pixelsPerBeat() - horizontal->getCurrentRangeStart(); };
    const auto audioY = float(ruler->getBottom() + 19), midiY = audioY + s.tracks[0].rowHeight;
    int commits = 0;
    view.onChange = [&] { ++commits; };
    gesture(*canvas, x(4.), audioY, 0, 0);
    gesture(*canvas, x(5.), midiY, 0, 0, ModifierKeys::shiftModifier);
    require(view.selectedClipSpan() == Range<double>(3., 8.5), "Shift-click did not select across tracks");
    const juce::Point<float> from(float(x(5.5)), midiY), to(from.x + 1.35f * view.pixelsPerBeat(), from.y);
    canvas->mouseDown(event(*canvas, from, from, ModifierKeys::leftButtonModifier, false));
    canvas->mouseDrag(event(*canvas, to, from, ModifierKeys::leftButtonModifier, true));
    require(s.tracks[0].clips[0].beat == 3. && s.tracks[1].clips[0].beat == 4.5 && commits == 0,
            "drag preview changed the underlying clips before drop");
    canvas->mouseUp(event(*canvas, to, from, 0, true));
    require(closeTo(s.tracks[0].clips[0].beat, 4.5) && closeTo(s.tracks[1].clips[0].beat, 6.) && commits == 1,
            "group drag snapped individual offsets or applied more than one edit");
    auto command = [&](char key) { return canvas->keyPressed(KeyPress(key, ModifierKeys::commandModifier, 0)); };
    require(command('C'), "copy shortcut did not capture a group");
    view.setPlayhead(16.);
    require(command('V') && s.tracks[0].clips.back().beat == 16. && s.tracks[1].clips.back().beat == 17.5 && commits == 2,
            "paste shortcut did not use the playhead and original tracks");
    require(command('D') && s.tracks[0].clips.back().beat == 21.5 && s.tracks[1].clips.back().beat == 23. && commits == 3,
            "duplicate shortcut did not use the combined span");
    require(canvas->keyPressed(KeyPress(KeyPress::deleteKey)) && commits == 4 &&
                s.tracks[0].clips.size() == 2 && s.tracks[1].clips.size() == 2,
            "delete shortcut removed more than the duplicated group");
    gesture(*canvas, x(3.), audioY, float(7. * view.pixelsPerBeat()), midiY - audioY, ModifierKeys::shiftModifier);
    require(view.selectedClipSpan() == Range<double>(4.5, 10.), "marquee did not include intersected clips across rows");
    int groupsChanged = 0;
    view.onClipGroupsChanged = [&] { ++groupsChanged; };
    require(command('G') && groupsChanged == 1, "Grouping was not a single layout edit");
    canvas->keyPressed(KeyPress(KeyPress::escapeKey));
    gesture(*canvas, x(7.), midiY, 0, 0);
    require(view.selectedClipSpan() == Range<double>(4.5, 10.), "Clicking a saved group did not select its other track");
    gesture(*canvas, x(5.5), audioY, 0, 0, ModifierKeys::commandModifier);
    require(view.selectedClipSpan() == Range<double>(4.5, 8.5), "Modifier did not isolate a grouped audio clip");
    require(canvas->keyPressed(KeyPress('G', ModifierKeys::commandModifier | ModifierKeys::shiftModifier, 0)) &&
                groupsChanged == 2 && s.tracks[0].clips[0].clipGroupId.isEmpty() && s.tracks[1].clips[0].clipGroupId.isEmpty(),
            "Removing a member left the other clip in a one-member group");
    clipBatch::Selection printed;
    auto kind = clipBatch::Print::consolidate;
    view.onPrintClips = [&](auto operation, auto selection, auto done) {
        kind = operation;
        printed = selection;
        done(Result::ok(), std::move(selection));
    };
    require(canvas->keyPressed(KeyPress('J', ModifierKeys::commandModifier | ModifierKeys::shiftModifier, 0)) &&
                kind == clipBatch::Print::reverse && printed == one, "Reverse shortcut did not print the selected audio");

    require(command('C'), "copy did not capture the selected audio for another track");
    auto otherAudio = makeTrack("audio", "New processing", 2);
    const auto destination = otherAudio.id;
    s.tracks.push_back(std::move(otherAudio));
    view.refresh();
    view.selectTrack(2);
    view.setPlayhead(12.);
    require(canvas->keyPressed(KeyPress('V', ModifierKeys::commandModifier | ModifierKeys::shiftModifier, 0)) &&
                s.tracks.back().id == destination && s.tracks.back().clips.size() == 1 &&
                s.tracks.back().clips.front().beat == 12. && s.tracks[0].clips.size() == 2,
            "Paste to selected track changed the original track or used the wrong playhead");
}
}

void checkTimelineView()
{
    using namespace juce;
    const File dir = File(String::fromUTF8(std::filesystem::temp_directory_path().u8string().c_str()))
                         .getChildFile("UndercutTimeline-" + Uuid().toString());
    const ScopeGuard cleanup { [&] { dir.deleteRecursively(); } };
    Session s; s.folder = dir; s.bars = 8;
    require(createLayout(dir).wasOk(), "could not create temporary project");
    s.bpm = 120;
    auto a = makeTrack("audio", "Audio", 0); a.rowHeight = 68;
    Clip source; source.name = "Calibration"; source.file = "Sources/Audio/Calibration.wav"; source.length = 4;
    {
        std::unique_ptr<OutputStream> out = dir.getChildFile(source.file).createOutputStream();
        auto writer = WavAudioFormat().createWriterFor(out, AudioFormatWriterOptions().withSampleRate(48000).withNumChannels(2).withBitsPerSample(24));
        AudioBuffer<float> pcm(2, 96000);
        for (int i = 0; i < pcm.getNumSamples(); ++i)
        {
            const auto x = .12f * std::sin(float(MathConstants<double>::twoPi * 200. * i / 48000.));
            pcm.setSample(0, i, x); pcm.setSample(1, i, x * .5f);
        }
        require(writer && writer->writeFromAudioSampleBuffer(pcm, 0, pcm.getNumSamples()), "could not write waveform fixture");
    }
    a.clips.push_back(source);
    auto midi = makeTrack("midi", "Keys", 1); midi.rowHeight = 60;
    Clip note; note.name = "Phrase"; note.beat = 2; note.length = 4; note.notes.push_back({60, 0, 1, .7f});
    midi.clips.push_back(note); s.tracks = {a, midi};
    Arrangement view(s); view.setVisible(true); view.setSize(1000, 360);
    checkMultitrackClips(s);
    checkClipNudge(s);
    checkClipTrim(s);
    Component* canvas = view.getChildComponent(0);
    TimelineRuler* ruler = nullptr;
    AutomationEnvelope* envelope = nullptr;
    ScrollBar* horizontal = nullptr;
    for (auto* c : canvas->getChildren())
    {
        if (auto* r = dynamic_cast<TimelineRuler*>(c)) ruler = r;
        if (auto* l = dynamic_cast<AutomationEnvelope*>(c)) envelope = l;
        if (auto* bar = dynamic_cast<ScrollBar*>(c); bar && !bar->isVertical()) horizontal = bar;
    }
    require(ruler && horizontal && envelope, "missing timeline controls");
    int seeks = 0, ranges = 0, previews = 0, previewClears = 0, tracks = 0, clips = 0;
    double lastSeek = -1;
    bool previewIsLoop = false;
    std::optional<Range<double>> preview;
    view.onSeek = [&](double b) { lastSeek = b; ++seeks; };
    view.onRangeChange = [&] { ++ranges; };
    view.onRangePreview = [&](bool loop, std::optional<Range<double>> beats)
    {
        previewIsLoop = loop;
        preview = beats;
        if (beats) ++previews;
        else ++previewClears;
    };
    view.onTrackViewChange = [&] { ++tracks; };
    view.onChange = [&] { ++clips; };

    view.fitSong();
    auto rx = [&](double b) { return float(b * view.pixelsPerBeat() - horizontal->getCurrentRangeStart()); };
    double scale = view.pixelsPerBeat();
    gesture(*ruler, rx(8), 8, 0, 0);
    require(seeks == 1 && closeTo(lastSeek, 8), "plain ruler click did not seek");
    const auto anchor = rx(8);
    gesture(*ruler, anchor, 8, 1, 76);
    require(seeks == 1 && closeTo(view.pixelsPerBeat(), scale * 2, .02) && closeTo(rx(8), anchor, .02),
            "vertical zoom moved its anchor or sought playback");
    gesture(*ruler, rx(8), 9, 50, 1);
    require(seeks == 2 && closeTo(lastSeek, 8 + 50 / view.pixelsPerBeat(), .002), "horizontal scrub did not follow the mouse");

    view.fitSong(); scale = view.pixelsPerBeat();
    s.snapGrid = .5; s.tripletGrid = true;
    const float songY = TimelineRuler::barHeight + 5, loopY = songY + TimelineRuler::rangeHeight;
    const juce::Point<float> marker(1.f, songY), proposed(1.f + float(2.21 * scale), songY);
    const int held = ModifierKeys::leftButtonModifier;
    ruler->mouseDown(event(*ruler, marker, marker, held, false));
    ruler->mouseDrag(event(*ruler, proposed, marker, held, true));
    require(preview && !previewIsLoop && closeTo(preview->getStart(), 7. / 3.) &&
                preview->getEnd() == 32. && s.songStart == 0 && s.songEnd == -1 && ranges == 0,
            "held song marker did not preview independently of the session");
    require(ruler->keyPressed(KeyPress(KeyPress::escapeKey)), "Escape did not cancel the held song marker");
    ruler->mouseUp(event(*ruler, proposed, marker, 0, true));
    require(!preview && previewClears == 1 && s.songStart == 0 && s.songEnd == -1 && ranges == 0,
            "canceling a song marker left a preview or committed a range");
    gesture(*ruler, 1, songY, float(2.21 * scale), 0);
    require(closeTo(s.songStart, 7. / 3.) && s.loopStart == 0 && s.songEnd == -1, "overlapping start handles changed the wrong range");
    gesture(*ruler, 1, loopY, float(4.11 * scale), 0);
    const auto lengthBefore = timeline::bounds(s, false);
    gesture(*ruler, float(ruler->getWidth() - 1), loopY, float(-19.88 * scale), 0);
    require(closeTo(s.loopStart, 4) && closeTo(s.loopEnd, 12.) && timeline::bounds(s, false) == lengthBefore,
            "loop endpoints did not independently follow the triplet grid");
    gesture(*ruler, rx(8), loopY, float(2.65 * scale), 0);
    require(closeTo(s.loopStart, 20./3.) && closeTo(s.loopEnd - s.loopStart, 8), "moving the loop did not preserve duration and grid");
    const auto oldLoop = timeline::bounds(s, true);
    gesture(*ruler, float(ruler->getWidth() - 1), songY, float(-5.123 * scale), 0, ModifierKeys::altModifier);
    require(closeTo(s.songEnd, 26.877, .015) && timeline::bounds(s, true) == oldLoop && previews >= 5 && ranges == 5,
            "free marker movement, preview or commit failed");

    // Reset ranges for fixed coordinates and edit clips after resizing the preceding audio track.
    s.songStart = s.loopStart = 0; s.songEnd = s.loopEnd = -1; view.fitSong();
    const int rulerBottom = ruler->getBottom();
    gesture(*canvas, 12, float(rulerBottom + 67), 0, 190);
    require(s.tracks[0].rowHeight == 258 && s.tracks[1].rowHeight == 60 && tracks == 1, "dragging the track divider resized other channels");
    auto hx = [&](double b) { return float(ruler->getX()) + rx(b); };
    float midiY = float(rulerBottom + 258 + 12);
    gesture(*canvas, hx(3), midiY, float(1.45 * scale), 0);
    require(closeTo(s.tracks[1].clips[0].beat, 10./3.) && clips == 1, "mixed-height track hit test or clip move snapping failed");
    const auto clipStart = s.tracks[1].clips[0].beat;
    gesture(*canvas, hx(clipStart + 4) - 2, midiY, float(.49 * scale), 0);
    require(closeTo(clipStart + s.tracks[1].clips[0].length, 23./3.), "right edge trimming did not snap to the shared grid");
    view.zoomToSelectedClip();
    require(closeTo(rx(s.tracks[1].clips[0].beat), 0, .02) && closeTo(view.pixelsPerBeat() * s.tracks[1].clips[0].length, ruler->getWidth(), .1),
            "fit selected clip did not fill the ruler");
    view.setPixelsPerBeat(8192); require(view.pixelsPerBeat() >= 8191, "inspection zoom is unavailable");
    view.selectTrack(0); view.fitSong();
    // Count pixels of the rendered left-channel trace, excluding the clip caption and grid.
    auto tracePixels = [&]
    {
        auto image = view.createComponentSnapshot(view.getLocalBounds());
        const auto colour = s.tracks[0].colour.interpolatedWith(arrangementGraphics::text, .24f);
        int n = 0;
        for (int x = roundToInt(hx(1)); x < roundToInt(hx(3)); ++x)
            for (int y = rulerBottom + 25; y < rulerBottom + 128; ++y)
            {
                const auto px = image.getPixelAt(x, y);
                if (std::abs(int(px.getRed()) - colour.getRed()) + std::abs(int(px.getBlue()) - colour.getBlue()) < 12) ++n;
            }
        return n;
    };
    int normal = 0;
    for (int retry = 0; retry < 30 && normal < 15; ++retry)
    {
        normal = tracePixels(); if (normal < 15) Thread::sleep(10);
    }
    auto gain = s.tracks[0].gain;
    for (int i = 0; i < 3; ++i) view.getChildComponent(0)->keyPressed(KeyPress(KeyPress::upKey, ModifierKeys::altModifier, 0));
    require(s.tracks[0].waveformScale == 8 && s.tracks[1].waveformScale == 1 && s.tracks[0].gain == gain,
            "waveform magnification touched the audio gain or another channel");
    require(normal >= 15 && tracePixels() > normal * 4, "the quiet stereo waveform did not visibly magnify");

    s.tracks[0].rowHeight = 32; s.tracks[1].rowHeight = 60; view.refresh(); view.fitSong();
    view.setAutomationTarget(0, {}); view.setAutomationVisible(true);
    const auto ex = hx(4.19); const auto ey = float(envelope->getHeight() - 14);
    gesture(*envelope, ex, ey, 0, 0);
    require(s.tracks[0].automation.size() == 1 && closeTo(s.tracks[0].automation[0].beat, 13./3.),
            "automation points ignored triplet snap");
    s.snapGrid = 0;
    gesture(*envelope, hx(7.12), ey - 15, 0, 0);
    require(s.tracks[0].automation.size() == 2 && closeTo(s.tracks[0].automation[1].beat, 7.12, .002), "free automation timing quantised unexpectedly");
    s.bars = 65536; view.refresh(); view.fitSong();
    require(view.pixelsPerBeat() < 1.f && closeTo(rx(65536 * 4.), ruler->getWidth(), .1), "fit song failed for a long project");
    view.setPixelsPerBeat(8192);
    horizontal->setCurrentRangeStart(horizontal->getMaximumRangeLimit(), sendNotificationSync);
    const auto image = view.createComponentSnapshot(view.getLocalBounds());
    require(image.isValid(), "large-position painting failed");
}
}
