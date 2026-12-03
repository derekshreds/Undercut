#include "../Source/Engine/Engine.h"
#include "../Source/Model/AutomationCurve.h"
#include "../Source/Model/ClipBatch.h"
#include <stdexcept>

namespace studio
{
namespace
{
using namespace juce;
using namespace clipBatch;

void requireCopy(bool condition, const char *message)
{
    if (!condition) throw std::runtime_error(message);
}

float sample(const std::vector<Point> &points, float initial, Interpolation firstShape, double beat)
{
    const auto next = std::upper_bound(points.begin(), points.end(), beat,
        [](double at, const Point &point) { return at < point.beat; });
    const auto previous = next == points.begin() ? Point{0., initial, firstShape} : *(next - 1);
    if (next == points.end()) return previous.value;
    return automation::value(previous, automation::arrival(*next), (beat - previous.beat) / (next->beat - previous.beat));
}
}

void checkClipAutomationCopy()
{
    Session source;
    source.bars = 8;
    source.loopEnabled = false;
    auto lead = makeTrack("midi", "Saw swells", 0);
    lead.instrument = "vector";
    lead.instrumentPlugin.identifier = "vector";
    lead.automation = {{0., .7f, Interpolation::bezier, .1f, .9f}, {5., 1.2f}, {12., .83f}};
    lead.panAutomation = {{1., .55f, Interpolation::hold}, {3., .18f}, {13., .8f}};
    auto room = makeTrack("return", "Room throws", 1);
    Send send;
    send.targetId = room.id;
    send.automation = {{1., .11f}, {5., .6f}, {13., .1f}};
    send.balanceAutomation = {{2., .09f, Interpolation::hold}, {4., .77f}, {12., .2f}};
    lead.sends.push_back(send);
    ParameterLane cutoff;
    cutoff.instanceId = lead.instrumentPlugin.instanceId;
    cutoff.parameterId = "cutoff";
    cutoff.parameterName = "Cutoff";
    cutoff.initialValue = .17f;
    cutoff.points = {{1., .91f, Interpolation::bezier, .13f, .83f}, {4., .64f}, {8., .16f}, {13., .28f}};
    lead.parameterLanes.push_back(cutoff);
    Clip open;
    open.beat = 2.;
    open.length = 2.;
    open.notes = {{46, 0., 2., .77f}};
    Clip reply;
    reply.beat = 6.;
    reply.length = 1.;
    reply.notes = {{49, 0., .8, .72f}};
    lead.clips = {open, reply};
    source.tracks = {lead, room};
    ParameterLane master;
    master.points = {{0., .4f}, {12., .8f}};
    source.masterParameterLanes.push_back(master);

    const Selection material{{lead.id, open.id}, {lead.id, reply.id}};
    Clipboard copied, clipsOnly;
    requireCopy(capture(source, material, copied, true).wasOk() && copied.automation.size() == 5,
                "The clipboard omitted a fader, pan, send balance or plug-in envelope.");
    requireCopy(capture(source, material, clipsOnly).wasOk() && clipsOnly.automation.empty(),
                "Ordinary copy unexpectedly captured track automation.");
    for (const auto &lane : copied.automation)
        requireCopy(lane.fragments.size() == 2 && lane.fragments.front().relativeBeats == Range<double>(0., 2.) &&
                    lane.fragments.back().relativeBeats == Range<double>(4., 5.),
                    "A gap between selected clips was included in the copied automation.");

    constexpr double destination = 8.;
    auto edited = source;
    Selection created;
    requireCopy(paste(edited, copied, destination, ConductorMap(edited), created).wasOk() && created.size() == 2 &&
                edited.tracks[0].clips.size() == 4 && edited.tracks[0].clips[2].beat == 8. &&
                edited.tracks[0].clips[3].beat == 12., "The automated phrase did not paste on its original channel.");
    const auto compare = [&](const auto &old, const auto &changed, float initial, Interpolation firstShape) {
        for (int frame = 0; frame < 1000; ++frame)
        {
            const double beat = frame * .016;
            const double expected = ((beat >= 8. && beat < 10.) || (beat >= 12. && beat < 13.)) ? beat - 6. : beat;
            requireCopy(std::abs(sample(old, initial, firstShape, expected) -
                                 sample(changed, initial, firstShape, beat)) < 3.e-6f,
                        "A pasted automation curve changed shape or touched an uncovered beat.");
        }
        for (const double beat : {8., 10., 12., 13.})
        {
            const auto expected = beat == 8. || beat == 12. ? beat - 6. : beat;
            requireCopy(std::abs(sample(old, initial, firstShape, expected) -
                                 sample(changed, initial, firstShape, beat)) < 3.e-6f,
                        "An automation boundary did not resume on its exact beat.");
        }
    };
    const auto &newLead = edited.tracks[0];
    compare(lead.automation, newLead.automation, lead.automation.front().value, Interpolation::hold);
    compare(lead.panAutomation, newLead.panAutomation, automation::panToUnit(lead.pan), Interpolation::linear);
    compare(send.automation, newLead.sends[0].automation, send.gain, Interpolation::linear);
    compare(send.balanceAutomation, newLead.sends[0].balanceAutomation, automation::panToUnit(send.balance), Interpolation::linear);
    compare(cutoff.points, newLead.parameterLanes[0].points, cutoff.initialValue, Interpolation::linear);
    requireCopy(edited.masterParameterLanes[0].points == master.points,
                "A clip-only track selection unexpectedly changed the master lanes.");

    auto stale = source;
    stale.tracks[0].parameterLanes.clear();
    const auto former = created;
    requireCopy(paste(stale, copied, destination, ConductorMap(stale), created).failed() &&
                created == former && stale.tracks[0].clips.size() == 2 &&
                stale.tracks[0].automation == lead.automation && stale.tracks[0].sends[0].automation == send.automation,
                "A stale destination partially wrote an automation batch.");

    Engine live(false);
    requireCopy(live.setSession(source).isEmpty(), "Could not load the automated instrument.");
    live.seek(destination);
    const auto value = [&] {
        const auto parameters = live.parameters(0, -1);
        const auto target = std::find_if(parameters.begin(), parameters.end(),
                                         [](const auto &p) { return p.id == "cutoff"; });
        return target == parameters.end() ? -1.f : target->value;
    };
    const auto prior = value();
    requireCopy(prior >= 0.f && live.setConductor(edited, true) &&
                std::abs(value() - sample(cutoff.points, cutoff.initialValue, Interpolation::linear, 2.)) < .002f &&
                std::abs(value() - prior) > .3f,
                "The live render graph did not install pasted device automation in its edit boundary.");

    auto toMove = source;
    auto& original = toMove.tracks[0];
    original.automation = {{0., .6f, Interpolation::hold}, {2., 1.4f, Interpolation::bezier, .1f, .9f, .6f},
                           {3., .4f}, {4., .9f, Interpolation::hold, 0.f, 1.f, .87f}, {14., 1.1f}};
    auto modes = cutoff;
    modes.id = Uuid().toString();
    modes.parameterId = "waveform";
    modes.discrete = true;
    modes.points = {{0., .2f, Interpolation::hold}, {2., .55f, Interpolation::hold},
                    {3., .85f, Interpolation::hold}, {4., .1f, Interpolation::hold}};
    original.parameterLanes.push_back(modes);

    auto moved = toMove;
    bool movedAutomation = false;
    requireCopy(moveWithAutomation(moved, material, destination, ConductorMap(moved), movedAutomation).wasOk() &&
                movedAutomation && moved.tracks[0].clips.size() == 2 && moved.tracks[0].clips[0].id == open.id &&
                moved.tracks[0].clips[1].id == reply.id && moved.tracks[0].clips[0].beat == 8. &&
                moved.tracks[0].clips[1].beat == 12., "Move with automation replaced the phrase or its clip identities.");
    const auto& movedLead = moved.tracks[0];
    const auto compareMove = [&](const auto& old, const auto& changed, float initial, Interpolation firstShape) {
        for (int frame = 0; frame < 1000; ++frame)
        {
            const auto beat = frame * .016;
            if ((beat >= 2. && beat < 4.) || (beat >= 6. && beat < 7.)) continue;
            const auto target = ((beat >= 8. && beat < 10.) || (beat >= 12. && beat < 13.)) ? beat - 6. : beat;
            requireCopy(std::abs(sample(old, initial, firstShape, target) -
                                 sample(changed, initial, firstShape, beat)) < 5.e-6f,
                        "An automation move changed the destination shape or a beat outside the moved windows.");
        }
    };
    compareMove(original.automation, movedLead.automation, .6f, Interpolation::hold);
    compareMove(lead.panAutomation, movedLead.panAutomation, automation::panToUnit(lead.pan), Interpolation::linear);
    compareMove(send.automation, movedLead.sends[0].automation, send.gain, Interpolation::linear);
    compareMove(send.balanceAutomation, movedLead.sends[0].balanceAutomation, automation::panToUnit(send.balance), Interpolation::linear);
    compareMove(cutoff.points, movedLead.parameterLanes[0].points, cutoff.initialValue, Interpolation::linear);
    compareMove(modes.points, movedLead.parameterLanes[1].points, modes.initialValue, Interpolation::hold);
    requireCopy(std::abs(sample(movedLead.automation, .6f, Interpolation::hold, 3.) - .75f) < 1.e-6f &&
                sample(movedLead.automation, .6f, Interpolation::hold, 4.) == .9f &&
                sample(movedLead.parameterLanes[1].points, modes.initialValue, Interpolation::hold, 3.) == .2f &&
                sample(movedLead.parameterLanes[1].points, modes.initialValue, Interpolation::hold, 4.) == .1f &&
                moved.masterParameterLanes[0].points == master.points,
                "The vacated windows did not join the previous and next values or touched master automation.");
    requireCopy(live.setSession(toMove).isEmpty(), "Could not open the automation move before state.");
    live.seek(destination);
    requireCopy(live.setConductor(moved, true) &&
                std::abs(value() - sample(cutoff.points, cutoff.initialValue, Interpolation::linear, 2.)) < .002f,
                "The live graph did not pick up the moved device automation.");

    auto overlapping = toMove;
    requireCopy(moveWithAutomation(overlapping, material, 3., ConductorMap(overlapping), movedAutomation).wasOk() &&
                sample(overlapping.tracks[0].automation, .6f, Interpolation::hold, 3.) == 1.4f &&
                sample(overlapping.tracks[0].automation, .6f, Interpolation::hold, 4.) == .4f &&
                sample(overlapping.tracks[0].automation, .6f, Interpolation::hold, 5.) == .9f,
                "A move overlapping its own source did not use the original curve for the destination.");
    for (const auto inTheWay : {2.5, 8.5})
    {
        auto blocked = toMove;
        Clip neighbor;
        neighbor.beat = inTheWay;
        neighbor.length = .17;
        blocked.tracks[0].clips.push_back(neighbor);
        const auto before = sessionSnapshotDigest(blocked);
        requireCopy(moveWithAutomation(blocked, material, destination, ConductorMap(blocked), movedAutomation).failed() &&
                    sessionSnapshotDigest(blocked) == before,
                    "A move touched an unselected clip or partially mutated the project after refusal.");
    }
    const auto atRest = sessionSnapshotDigest(toMove);
    requireCopy(moveWithAutomation(toMove, material, 2., ConductorMap(toMove), movedAutomation).wasOk() &&
                !movedAutomation && sessionSnapshotDigest(toMove) == atRest,
                "Leaving the phrase at its original time wrote an edit.");
    auto distant = toMove;
    distant.bars = 32;
    for (auto& clip : distant.tracks[0].clips) clip.beat += 100.;
    const auto earlyTick = 79. / 960.;
    requireCopy(moveWithAutomation(distant, material, earlyTick, ConductorMap(distant), movedAutomation).wasOk() &&
                distant.tracks[0].clips[0].beat == earlyTick && distant.tracks[0].clips[1].beat == earlyTick + 4.,
                "A distant move rounded the exact destination tick.");
}
} // namespace studio
