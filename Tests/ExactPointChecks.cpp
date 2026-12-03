#include "../Source/UI/Studio.h"
#include "../Source/UI/AutomationEnvelope.h"
#include "../Source/UI/PanAutomation.h"
#include "../Source/UI/SendTargets.h"
#include "../Source/Model/AutomationCurve.h"
#include <filesystem>
#include <stdexcept>

namespace studio
{
namespace
{
using namespace juce;
void check(bool ok, const String &why)
{
    if (!ok)
        throw std::runtime_error(("Exact automation point: " + why).toStdString());
}
float curveAt(const std::vector<Point>& points, double beat, float initial, Interpolation firstShape)
{
    const auto right = std::upper_bound(points.begin(), points.end(), beat,
                                        [](double at, const Point& p) { return at < p.beat; });
    const Point left = right == points.begin() ? Point{0., initial, firstShape} : *std::prev(right);
    if (right == points.end()) return left.value;
    return automation::value(left, automation::arrival(*right), (beat - left.beat) / (right->beat - left.beat));
}
template <class T> T *component(Component &root)
{
    if (auto *result = dynamic_cast<T *>(&root))
        return result;
    for (auto *child : root.getChildren())
        if (auto *result = component<T>(*child))
            return result;
    return nullptr;
}
struct Form
{
    Component::SafePointer<CallOutBox> box;
    TextEditor *position, *value;
    Label *error;
    Form()
    {
        box = dynamic_cast<CallOutBox *>(Component::getCurrentlyModalComponent());
        check(box != nullptr, "Point inspector did not open");
        auto *content = box->getChildComponent(0);
        position = dynamic_cast<TextEditor *>(content->findChildWithID("exactBeat"));
        value = dynamic_cast<TextEditor *>(content->findChildWithID("exactValue"));
        error = dynamic_cast<Label *>(content->findChildWithID("exactError"));
        check(position && value && error && bool(value->onReturnKey), "Accessible point fields are missing");
    }
    ~Form()
    {
        if (box)
        {
            box->exitModalState(0);
            box->setVisible(false);
        }
    }
    void enter()
    {
        value->onReturnKey();
    }
};
} // namespace
void checkExactPoints(const File &vstFolder)
{
    const auto dir = File(String::fromUTF8(std::filesystem::temp_directory_path().u8string().c_str()))
                         .getChildFile("UndercutExact-" + Uuid().toString());
    ScopeGuard cleanup{[&] { dir.deleteRecursively(); }};
    Session fixture;
    fixture.folder = dir;
    fixture.bars = 2;
    fixture.bpm = 120;
    fixture.snapGrid = .25;
    auto audio = makeTrack("audio", "Source", 0), room = makeTrack("return", "Room", 1);
    audio.inserts = {{"spectral-eq"}};
    const std::vector<Point> curve{
        {0, .245f}, {1., .53647381f, Interpolation::bezier, .84f, .14f}, {3., .765f, Interpolation::hold}};
    audio.automation = curve;
    audio.panAutomation = curve;
    audio.sends = {{room.id, .4f, false, true, curve}};
    fixture.tracks = {audio, room};
    check(saveSession(fixture).wasOk(), "Cannot save inspector fixture");
    auto run = [&](bool external)
    {
        Studio studio(sessionFile(fixture), dir);
        studio.setSize(1240, 760);
        studio.setVisible(true);
        if (external)
        {
            String id;
            for (const auto &d :
                 studio.engine.scanPlugins(FileSearchPath(vstFolder.getFullPathName()), false))
                if (d.name == "Spectral EQ" && File(d.fileOrIdentifier).isAChildOf(vstFolder))
                    id = d.createIdentifierString();
            check(id.isNotEmpty(), "Supplied Spectral EQ VST3 is missing");
            studio.session.tracks[0].inserts[0].identifier = id;
            check(studio.engine.setSession(studio.session).isEmpty(),
                  "Could not load external parameter editor");
        }
        auto descriptor = [&](String name)
        {
            for (auto p : studio.engine.parameters(0, 0))
                if (p.name == name)
                    return p;
            throw std::runtime_error(("Missing inspector parameter " + name).toStdString());
        };
        auto trim = descriptor("Output trim"), shape = descriptor("Band 1 shape"),
             hz = descriptor("Band 1 frequency");
        auto &t = studio.session.tracks[0];
        for (auto p : {trim, shape, hz})
        {
            ParameterLane lane;
            lane.instanceId = t.inserts[0].instanceId;
            lane.parameterId = p.id;
            lane.parameterName = p.name;
            lane.parameterIndex = p.index;
            lane.deviceName = "Spectral EQ";
            lane.initialValue = p.value;
            lane.discrete = p.discrete;
            lane.points = curve;
            t.parameterLanes.push_back(lane);
        }
        studio.lastEdit = studio.session;
        studio.engine.setParameterLanes(studio.session);
        const auto trimLane = t.parameterLanes[0].id, shapeLane = t.parameterLanes[1].id,
                   frequencyLane = t.parameterLanes[2].id;
        auto open = [&](const String &id, const Point &node, float max, bool keyboard)
        {
            studio.selectLane(0, id, true);
            auto *env = component<AutomationEnvelope>(studio.arrangement);
            check(env != nullptr, "The arrangement automation editor is missing");
            env->setSize(880, 150);
            env->setTimeline(120, 875, 100, 0, 8);
            const juce::Point<float> pt(float(120 + node.beat * 100), float(141. - 101. * node.value / max));
            const auto now = Time::getCurrentTime();
            auto mouse = [&](bool down)
            {
                return MouseEvent(Desktop::getInstance().getMainMouseSource(), pt,
                                  ModifierKeys(down ? ModifierKeys::leftButtonModifier : 0), 1, 0, 0, 0, 0,
                                  env, env, now, pt, now, 1, false);
            };
            env->mouseDown(mouse(true));
            env->mouseUp(mouse(false));
            if (keyboard)
                check(env->keyPressed(KeyPress(KeyPress::returnKey)),
                      "Enter did not open the selected point");
            else
            {
                auto *edit = dynamic_cast<Button *>(env->findChildWithID("editAutomationPoint"));
                check(edit && edit->isEnabled() && bool(edit->onClick),
                      "Edit point toolbar control is unavailable");
                edit->onClick();
            }
        };
        {
            auto &points = t.parameterLanes[0].points;
            const auto before = points[1];
            const auto undo = studio.undoStack.size();
            open(trimLane, before, 1, true);
            Form form;
            check(form.value->getText().containsIgnoreCase("dB"),
                  "Point editor did not show the native unit");
            form.position->setText("2.123456789123", false);
            form.enter();
            check(std::abs(points[1].beat - 2.123456789123) < 1.e-13 && points[1].value == before.value &&
                      points[1].interpolation == before.interpolation &&
                      points[1].handle1 == before.handle1 && points[1].handle2 == before.handle2,
                  "Timing-only edit rounded the stored value or lost its outgoing shape");
            check(studio.undoStack.size() == undo + 1, "Numeric edit produced multiple undo transactions");
        }
        {
            auto &points = t.parameterLanes[0].points;
            const auto before = points;
            const auto undo = studio.undoStack.size();
            open(trimLane, points[1], 1, false);
            Form form;
            for (auto bad : {"garbage", "-9 milliseconds", "NaN", "-999 dB", "-4.3??"})
            {
                form.value->setText(bad, false);
                form.enter();
                check(points == before && form.error->getText().isNotEmpty(),
                      "Invalid native text modified the envelope");
            }
            form.value->setText("-9.25 dB", false);
            for (auto bad : {"-1", "800", "1beat", "1..5", "3"})
            {
                form.position->setText(bad, false);
                form.enter();
                check(points == before, "Invalid or occupied time changed the lane");
            }
            check(studio.undoStack.size() == undo, "Rejected inputs added undo entries");
            form.position->setText("4.625", false);
            form.enter();
            check(points.back().beat == 4.625 && points.back().handle1 == before[1].handle1 &&
                      std::abs(points.back().value - (14.75f / 42.f)) < .0003f &&
                      studio.undoStack.size() == undo + 1,
                  "Native dB or a move past another knot failed");
        }
        {
            auto &points = t.parameterLanes[1].points;
            const auto before = points;
            open(shapeLane, points[1], 1, true);
            Form form;
            form.value->setText("unavailable shape", false);
            form.enter();
            check(points == before, "Unknown enum mapped to index zero");
            form.value->setText("high shelf", false);
            form.enter();
            check(points[1].value == .75f && points[1].interpolation == before[1].interpolation,
                  "Named choice failed or reset an explicit curve shape");
        }
        {
            auto &points = t.parameterLanes[2].points;
            open(frequencyLane, points[1], 1, false);
            Form form;
            form.value->setText("1.25 kHz", false);
            form.enter();
            const double want = std::log(1250. / 20.) / std::log(20000. / 20.);
            check(std::abs(points[1].value - want) < .0001,
                  "Logarithmic parameter did not accept its physical frequency");
        }
        {
            auto &points = t.automation;
            open({}, points[1], 1.25f, true);
            Form form;
            form.value->setText("-6.020599913279624 dB", false);
            form.enter();
            check(points[1].value == .5f, "Native volume dB conversion failed");
        }
        {
            auto &points = t.sends[0].automation;
            const auto send = sendsUI::laneId(t.sends[0].targetId);
            open(send, points[1], 2, false);
            Form form;
            auto before = points;
            form.value->setText("+10 dB", false);
            form.enter();
            check(points == before, "Out-of-range send gain was clamped");
            form.value->setText("-inf dB", false);
            form.enter();
            check(points[1].value == 0, "Send silence was not representable");
        }
        {
            auto &points = t.panAutomation;
            const auto before = points;
            const auto undo = studio.undoStack.size();
            open(panAutomationUI::laneId, points[1], 1, true);
            Form form;
            check(form.value->getText().startsWith("R "), "Pan point omitted the stereo direction");
            form.value->setText("L 101%", false);
            form.enter();
            check(points == before && studio.undoStack.size() == undo, "Out-of-range pan changed the stereo curve");
            form.value->setText("L 80%", false);
            form.enter();
            check(std::abs(points[1].value - .1f) < 1.e-6f && points[1].handle1 == before[1].handle1 &&
                      studio.undoStack.size() == undo + 1 && panAutomationUI::parse("Center") == .5f &&
                      std::abs(*panAutomationUI::parse("+27.5%") - .6375f) < 1.e-6f,
                  "Pan direction, normalization or one-step edit failed");
        }
        {
            auto &lane = t.parameterLanes[0];
            auto before = lane.points;
            const auto undo = studio.undoStack.size();
            open(trimLane, lane.points[0], 1, true);
            Form form;
            form.position->setText(".15", false);
            studio.selectLane(0, shapeLane, true);
            form.enter();
            check(lane.points == before && studio.undoStack.size() == undo &&
                      form.error->getText().isNotEmpty(),
                  "A stale editor wrote into another lane");
        }
        // Verify the normal undo entry through the production command, without retaining any array
        // references.
        studio.undo();
        check(studio.session.tracks[0].panAutomation == curve, "Undo failed to restore the pan point");
        studio.undo();
        check(studio.session.tracks[0].sends[0].automation[1].value == curve[1].value,
              "Undo failed to restore the previous exact value");
        if (!external)
        {
            const auto before = studio.session.tracks[0].automation;
            const auto undo = studio.undoStack.size();
            studio.selectLane(0, shapeLane, true);
            auto *env = component<AutomationEnvelope>(studio.arrangement);
            auto *trim = dynamic_cast<Button *>(env->findChildWithID("trimAutomationRange"));
            check(trim && !trim->isEnabled(), "A discrete automation lane allowed continuous trimming");
            studio.selectLane(0, {}, true);
            env->setSize(880, 150);
            env->setTimeline(120, 875, 100, 0, 8);
            check(trim->isEnabled() && trim->isVisible() && bool(trim->onClick),
                  "Trim range was not available for volume automation");
            const juce::Point<float> in(234.f, 70.f), out(381.f, 78.f);
            const int flags = ModifierKeys::leftButtonModifier | ModifierKeys::shiftModifier | ModifierKeys::altModifier;
            const auto now = Time::getCurrentTime();
            auto gesture = [&](juce::Point<float> p, int modifiers, bool moved) {
                return MouseEvent(Desktop::getInstance().getMainMouseSource(), p, ModifierKeys(modifiers),
                                  1, 0, 0, 0, 0, env, env, now, in, now, 1, moved);
            };
            env->mouseDown(gesture(in, flags, false));
            env->mouseDrag(gesture(out, flags, true));
            env->mouseUp(gesture(out, 0, true));
            check(studio.session.tracks[0].automation == before && studio.undoStack.size() == undo,
                  "Selecting a range wrote points before Apply");
            trim->onClick();
            const Component::SafePointer<CallOutBox> box(
                dynamic_cast<CallOutBox *>(Component::getCurrentlyModalComponent()));
            check(box != nullptr, "Toolbar did not open the range inspector");
            ScopeGuard dismiss{[&] {
                if (box) { box->exitModalState(0); box->setVisible(false); }
            }};
            auto *fields = box->getChildComponent(0);
            auto *start = dynamic_cast<TextEditor *>(fields->findChildWithID("rangeStart"));
            auto *end = dynamic_cast<TextEditor *>(fields->findChildWithID("rangeEnd"));
            auto *amount = dynamic_cast<TextEditor *>(fields->findChildWithID("rangeAmount"));
            auto *error = dynamic_cast<Label *>(fields->findChildWithID("rangeError"));
            check(start && end && amount && error && amount->onReturnKey &&
                      start->getText().getDoubleValue() == 1.25 && end->getText().getDoubleValue() == 2.5,
                  "The selected snapped range did not reach the exact fields");
            amount->setText("+40 dB", false);
            amount->onReturnKey();
            check(error->getText().isNotEmpty() && studio.session.tracks[0].automation == before &&
                      studio.undoStack.size() == undo,
                  "An invalid range trim wrote a partial edit");
            start->setText("1.1875", false);
            amount->setText("-6.020599913279624 dB", false);
            amount->onReturnKey();
            const auto edited = studio.session.tracks[0].automation;
            const auto edge = std::find_if(edited.begin(), edited.end(), [](const auto& point) {
                return point.beat == 1.1875 && point.incomingValue > 0.f;
            });
            check(edge != edited.end() && std::abs(edge->value * 2.f - edge->incomingValue) < 1.e-6f &&
                      studio.undoStack.size() == undo + 1,
                  "Apply rounded the boundary or failed to make one gain edit");
            studio.save();
            Session reopened;
            check(loadSession(sessionFile(fixture), reopened).wasOk() && reopened.tracks[0].automation == edited,
                  "The exact range boundaries did not survive a project save");
            studio.undo();
            check(studio.session.tracks[0].automation == before, "One undo did not restore the complete envelope");

            auto verifyPaste = [&](const std::vector<Point>& original, const std::vector<Point>& pasted,
                                   Range<double> source, double at, float seed, Interpolation shape) {
                const Range<double> destination{at, at + source.getLength()};
                auto verify = [&](double beat) {
                    const auto from = destination.contains(beat) ? source.getStart() + (beat - at) : beat;
                    check(std::abs(curveAt(pasted, beat, seed, shape) - curveAt(original, from, seed, shape)) < 2.e-6f,
                          "range paste shifted a curve or changed the wrong boundary at " + String(beat, 10));
                };
                for (int i = 0; i <= 1024; ++i) verify(i / 128.);
                for (const auto beat : {at - 1.e-6, at, destination.getEnd() - 1.e-6, destination.getEnd()})
                    verify(beat);
            };
            const auto copy = KeyPress('C', ModifierKeys::commandModifier, 0);
            const auto paste = KeyPress('V', ModifierKeys::commandModifier, 0);
            const auto beforeCopy = studio.undoStack.size();
            const auto& volume = studio.session.tracks[0].automation;
            studio.session.loopStart = .375;
            studio.session.loopEnd = 2.125;
            env->keyPressed(KeyPress(KeyPress::escapeKey));
            check(env->keyPressed(copy) && volume == before && studio.undoStack.size() == beforeCopy,
                  "copying the loop created an automation edit");
            env->setPlayhead(7.25);
            check(env->keyPressed(paste) && volume == before && studio.undoStack.size() == beforeCopy,
                  "an automation paste beyond the arrangement wrote a partial range");
            studio.selectLane(0, panAutomationUI::laneId, true);
            env->setPlayhead(4.1875);
            check(env->keyPressed(paste) && studio.session.tracks[0].panAutomation == curve &&
                      studio.undoStack.size() == beforeCopy, "volume range pasted into a different lane");
            studio.selectLane(0, {}, true);
            env->setPlayhead(4.1875);
            check(env->keyPressed(paste) && studio.undoStack.size() == beforeCopy + 1,
                  "the copied range did not apply to its original lane as one edit");
            verifyPaste(before, volume, {.375, 2.125}, 4.1875, before.front().value, Interpolation::hold);
            const auto repeated = volume;
            studio.save();
            check(loadSession(sessionFile(fixture), reopened).wasOk() && reopened.tracks[0].automation == repeated,
                  "pasted automation did not survive reopening");
            studio.undo();
            check(studio.session.tracks[0].automation == before, "Undo did not restore the pasted envelope");

            studio.selectLane(0, shapeLane, true);
            const auto shapeIndex = size_t(1);
            const std::vector<Point> held{{.25, .25f, Interpolation::hold}, {1.75, .75f, Interpolation::hold},
                                          {2.375, .5f, Interpolation::hold}, {7., .25f, Interpolation::hold}};
            studio.session.tracks[0].parameterLanes[shapeIndex].points = held;
            studio.lastEdit = studio.session;
            studio.engine.setParameterLanes(studio.session);
            env->setSize(880, 150);
            env->setTimeline(120, 875, 100, 0, 8);
            env->mouseDown(gesture(in, flags, false));
            env->mouseDrag(gesture(out, flags, true));
            env->mouseUp(gesture(out, 0, true));
            const auto beforeSteps = studio.undoStack.size();
            env->setPlayhead(5.125);
            check(!trim->isEnabled() && env->keyPressed(copy) && env->keyPressed(paste) &&
                      studio.undoStack.size() == beforeSteps + 1,
                  "an explicitly selected discrete range could not be copied and pasted");
            const auto& discrete = studio.session.tracks[0].parameterLanes[shapeIndex];
            verifyPaste(held, discrete.points, {1.25, 2.5}, 5.125, discrete.initialValue, Interpolation::hold);
            studio.undo();
            check(studio.session.tracks[0].parameterLanes[shapeIndex].points == held,
                  "Undo did not restore the discrete envelope");
            check(saveSession(fixture).wasOk(), "Could not restore the synthetic fixture for hosted testing");
        }
    };
    run(false);
    if (vstFolder != File{})
        run(true);
}
} // namespace studio
