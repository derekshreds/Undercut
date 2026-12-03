#include "SendThrows.h"
#include "Conductor.h"
#include "AutomationCurve.h"
#include "SectionAutomation.h"
#include <cmath>
#include <map>

namespace studio::sendThrows
{
using namespace juce;

bool destinationSupportsThrows(const Track &track)
{
    const auto active = [](const PluginSlot &slot) { return !slot.bypass && slot.identifier.isNotEmpty(); };
    return track.type == "return" && (std::any_of(track.inserts.begin(), track.inserts.end(), active) ||
                                      std::any_of(track.postFx.begin(), track.postFx.end(), active));
}

Result write(Session &session, const std::vector<Window> &selection, const String &destination,
             double endingBeats, float gain, bool &addedRoutes, std::optional<float> firstBalance)
{
    const auto bus = std::find_if(session.tracks.begin(), session.tracks.end(),
                                  [&](const Track &track) { return track.id == destination; });
    if (bus == session.tracks.end() || !destinationSupportsThrows(*bus))
        return Result::fail("Choose a return with an active effect.");
    if (selection.empty() || !std::isfinite(endingBeats) || endingBeats < 0.)
        return Result::fail("Select clips before writing a send throw.");
    if (firstBalance && !(std::abs(*firstBalance) <= 1.f))
        return Result::fail("Send balance must be between hard left and hard right.");

    std::map<String, std::vector<Range<double>>> channels;
    const auto end = ConductorMap(session).barStart(session.bars);
    for (const auto &window : selection)
    {
        auto span = window.beats;
        if (span.getStart() < 0. || span.getEnd() > end + 1.e-10 || span.isEmpty())
            return Result::fail("A selected clip falls outside the project.");
        if (endingBeats > 0.) span.setStart(std::max(span.getStart(), span.getEnd() - endingBeats));
        channels[window.track].push_back(span);
    }

    struct Edit { Track *track; size_t index; Send send; };
    std::vector<Edit> edits;
    bool adds = false;
    for (auto &channel : channels)
    {
        const auto &source = channel.first;
        auto &windows = channel.second;
        const auto track = std::find_if(session.tracks.begin(), session.tracks.end(),
                                        [&](const Track &candidate) { return candidate.id == source; });
        if (track == session.tracks.end() || !canSendTo(session, source, destination))
            return Result::fail("A selected channel cannot send to that return.");
        const auto existing = std::find_if(track->sends.begin(), track->sends.end(),
                                           [&](const Send &send) { return send.targetId == destination; });
        const bool present = existing != track->sends.end();
        if (present && !existing->enabled)
            return Result::fail("Enable the send from " + track->name + " before writing its throw.");
        auto send = present ? *existing : Send{destination, 0.f, false, true};
        if (firstBalance)
            if (auto status = sectionAutomation::writeSendBalanceWindows(
                    send.balanceAutomation, automation::panToUnit(send.balance),
                    windows, automation::panToUnit(*firstBalance)); status.failed())
                return status;
        if (auto status = sectionAutomation::writeSendWindows(send.automation, send.gain, std::move(windows), gain);
            status.failed()) return status;
        adds = adds || !present;
        edits.push_back({&*track, size_t(existing - track->sends.begin()), std::move(send)});
    }
    for (auto &edit : edits)
        if (edit.index == edit.track->sends.size()) edit.track->sends.push_back(std::move(edit.send));
        else edit.track->sends[edit.index] = std::move(edit.send);
    addedRoutes = adds;
    return Result::ok();
}
}
