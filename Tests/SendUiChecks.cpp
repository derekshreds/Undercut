#include "../Source/UI/AutomationEnvelope.h"
#include "../Source/UI/GroupInputs.h"
#include "../Source/UI/SendEditor.h"
#include <filesystem>
#include <stdexcept>

namespace studio
{
namespace
{
using namespace juce;
void requireSend(bool condition, const String &detail)
{
    if (!condition)
        throw std::runtime_error(("Sends UI: " + detail).toStdString());
}
template <class T> T &sendControl(Component &parent, const String &title)
{
    for (auto *child : parent.getChildren())
        if (auto *c = dynamic_cast<T *>(child); c && c->getTitle() == title)
            return *c;
    throw std::runtime_error(("Sends UI: missing control " + title).toStdString());
}
void sendClick(Component &panel, const String &caption)
{
    for (auto *child : panel.getChildren())
    {
        auto *b = dynamic_cast<Button *>(child);
        if (!b || !b->isVisible() || b->getButtonText() != caption)
            continue;
        requireSend(b->isEnabled() && panel.getComponentAt(b->getBounds().getCentre()) == b,
                    caption + " is covered or disabled");
        auto centre = b->getLocalBounds().getCentre().toFloat();
        auto now = Time::getCurrentTime();
        auto event = [&](int mods) {
            return MouseEvent(Desktop::getInstance().getMainMouseSource(), centre, ModifierKeys(mods), 1, 0, 0,
                              0, 0, b, b, now, centre, now, 1, false);
        };
        child->mouseDown(event(ModifierKeys::leftButtonModifier));
        child->mouseUp(event(0));
        return;
    }
    throw std::runtime_error(("Sends UI: could not click " + caption).toStdString());
}
int option(const ComboBox &picker, const String &text)
{
    for (int i = 0; i < picker.getNumItems(); ++i)
        if (picker.getItemText(i) == text)
            return picker.getItemId(i);
    throw std::runtime_error(("Missing group output choice: " + text).toStdString());
}
ToggleButton *memberControl(Component &parent, const String &title)
{
    for (auto *c : parent.getChildren())
    {
        if (auto *b = dynamic_cast<ToggleButton *>(c); b && b->getTitle() == title)
            return b;
        if (auto *nested = memberControl(*c, title))
            return nested;
    }
    return nullptr;
}
void checkGroupUi(const File &folder)
{
    Session s;
    s.folder = folder;
    s.tracks.push_back(makeTrack("audio", "Kick", 0));
    s.tracks.push_back(makeTrack("audio", "Snare", 1));
    const auto kick = s.tracks[0].id, snare = s.tracks[1].id;
    const auto room = s.tracks[size_t(sendsUI::appendReturn(s, sendsUI::ReturnEffect::halo))].id;
    const auto drums = s.tracks[size_t(createGroupChannel(s, "Drums", kick))].id;
    const auto band = s.tracks[size_t(createGroupChannel(s, "Band", drums))].id;
    ChannelOutput output(s);
    int routed = 0;
    output.onRouted = [&] { ++routed; };
    output.setSource(snare);
    requireSend(output.getText() == "Master", "new source did not feed master");
    output.setSelectedId(option(output, "Drums"), sendNotificationSync);
    requireSend(routed == 1 && sendsUI::channel(s, snare)->outputId == drums,
                "output chooser did not route to group");
    output.setSource(band);
    requireSend(!output.isItemEnabled(option(output, "Drums")) && !output.isItemEnabled(option(output, "Band")),
                "self or nested group feedback was enabled");
    output.setSelectedId(option(output, "Drums"), sendNotificationSync);
    requireSend(routed == 1 && sendsUI::channel(s, band)->outputId.isEmpty(),
                "invalid route bypassed UI validation");
    output.setSource(room);
    output.setSelectedId(option(output, "Band"), sendNotificationSync);
    requireSend(sendsUI::channel(s, room)->outputId == band, "FX return could not feed a group");
    const auto sub = s.tracks[size_t(createGroupChannel(s, "Shells", snare))].id;
    requireSend(sendsUI::channel(s, snare)->outputId == sub && sendsUI::channel(s, sub)->outputId == drums,
                "inserting a group dropped the downstream bus");
    bool groupRequest = false;
    output.onNewGroup = [&](const String &id) { groupRequest = (id == room); };
    output.setSelectedId(option(output, String::fromUTF8(u8"New group for this channel…")), sendNotificationSync);
    requireSend(groupRequest && output.getText() == "Band", "create group command lost the current output");
    GroupInputs members(s, drums);
    members.setSize(350, 330);
    members.setVisible(true);
    members.refresh();
    auto *kickButton = memberControl(members, "Route Kick to Drums");
    auto *encirclingParent = memberControl(members, "Route Band to Drums");
    requireSend(kickButton && kickButton->getToggleState() && encirclingParent &&
                    !encirclingParent->isEnabled(),
                "group-input checklist did not reflect membership or block feedback");
    kickButton->onClick();
    requireSend(sendsUI::channel(s, kick)->outputId == band, "unchecking a member skipped the parent bus");
    auto *kickAgain = memberControl(members, "Route Kick to Drums");
    requireSend(kickAgain && !kickAgain->getToggleState(), "removed input stayed checked");
    kickAgain->onClick();
    requireSend(sendsUI::channel(s, kick)->outputId == drums, "group checklist could not add a source");
    sendsUI::channel(s, drums)->sends.push_back({room, .5f, false, true});
    output.setSource(room);
    requireSend(!output.isItemEnabled(option(output, "Drums")),
                "group-to-return send feedback remained selectable");
    requireSend(saveSession(s).wasOk(), "group project did not save");
    Session saved;
    requireSend(loadSession(sessionFile(s), saved).wasOk() && sendsUI::channel(saved, snare)->outputId == sub &&
                    sendsUI::channel(saved, sub)->outputId == drums &&
                    sendsUI::channel(saved, drums)->outputId == band,
                "nested group or source membership failed recall");
    disconnectSidechains(saved, drums);
    requireSend(sendsUI::channel(saved, kick)->outputId == band &&
                    sendsUI::channel(saved, sub)->outputId == band,
                "deleting intermediate group did not reconnect its members");
}
} // namespace

void checkSendUi()
{
    using namespace juce;
    Session s;
    const auto base = File(String::fromUTF8(std::filesystem::temp_directory_path().u8string().c_str()))
                          .getChildFile("UndercutSendUI-" + Uuid().toString());
    const ScopeGuard clean{[&] { base.deleteRecursively(); }};
    s.folder = base;
    checkGroupUi(base.getChildFile("Nested groups"));
    s.tracks.push_back(makeTrack("audio", "Vocal", 0));
    const auto vocal = s.tracks.front().id;
    const int hallIndex = sendsUI::appendReturn(s, sendsUI::ReturnEffect::halo);
    const auto hall = s.tracks[size_t(hallIndex)].id;
    requireSend(s.tracks.front().sends.empty() && s.tracks[size_t(hallIndex)].inserts.size() == 1 &&
                    s.tracks[size_t(hallIndex)].inserts[0].identifier == "reverb",
                "standalone return unexpectedly routed or lacked Halo");

    SendEditorPanel panel(s, vocal);
    panel.setVisible(true);
    panel.setSize(556, 280);
    int topology = 0, mixes = 0, commits = 0;
    panel.onTopology = [&] { ++topology; };
    panel.onMix = [&] { ++mixes; };
    panel.onCommit = [&] { ++commits; };
    auto &level = sendControl<Slider>(panel, "Send level");
    auto &balance = sendControl<Slider>(panel, "Send balance");
    auto &stage = sendControl<ComboBox>(panel, "Send tap");
    auto &destinations = sendControl<ComboBox>(panel, "Send destination");
    sendClick(panel, "Add send");
    auto &first = s.tracks.front().sends;
    requireSend(topology == 1 && first.size() == 1 && first[0].targetId == hall && first[0].enabled &&
                    !first[0].preFader && std::abs(Decibels::gainToDecibels(first[0].gain) + 12) < .01f,
                "add send failed");
    requireSend(destinations.getNumItems() == 0, "duplicate send was offered");
    level.setValue(-18., sendNotificationSync);
    stage.setSelectedId(1, sendNotificationSync);
    sendClick(panel, "Send enabled");
    requireSend(mixes == 3 && commits == 3 && topology == 1 && first[0].preFader && !first[0].enabled &&
                    std::abs(Decibels::gainToDecibels(first[0].gain) + 18) < .01,
                "level, tap or bypass made the wrong edit");
    balance.setValue(balance.getValueFromText("R 38%"), sendNotificationSync);
    requireSend(mixes == 4 && commits == 4 && topology == 1 && std::abs(first[0].balance - .38f) < .001f &&
                balance.getTextFromValue(balance.getValue()) == "R 38%",
                "entering send balance did not update just the send or use a readable direction");
    String opened;
    panel.onOpenReturn = [&](const String &id) { opened = id; };
    sendClick(panel, "Open return");
    requireSend(opened == hall, "wrong return selected");
    Arrangement arrangement(s);
    arrangement.setSize(880, 320);
    arrangement.setVisible(true);
    int sendCommits = 0, parameterCommits = 0;
    arrangement.onMixChange = [&] { ++sendCommits; };
    arrangement.onParameterAutomationChange = [&] { ++parameterCommits; };
    panel.onAutomate = [&](const String &src, const String &dst) {
        requireSend(src == vocal && dst == hall, "wrong automation binding");
        arrangement.setAutomationTarget(0, sendsUI::laneId(dst));
        arrangement.setAutomationVisible(true);
    };
    sendClick(panel, "Automate level");
    AutomationEnvelope *lane = nullptr;
    auto *canvas = arrangement.getChildComponent(0);
    for (auto *c : canvas->getChildren())
        if (auto *e = dynamic_cast<AutomationEnvelope *>(c))
            lane = e;
    requireSend(lane && lane->isVisible(), "send automation did not reveal the envelope");
    auto &picker = sendControl<Button>(*lane, "Choose automation target");
    const int header = picker.getX() - 6;
    const float y = (lane->getHeight() + 31.f) / 2.f;
    const juce::Point<float> pos(float(header + 2 * arrangement.pixelsPerBeat()), y);
    const auto now = Time::getCurrentTime();
    const MouseEvent edit(Desktop::getInstance().getMainMouseSource(), pos, ModifierKeys::leftButtonModifier, 1,
                          0, 0, 0, 0, lane, lane, now, pos, now, 1, false);
    lane->mouseDown(edit);
    lane->mouseUp(edit);
    requireSend(first[0].automation.size() == 1 && first[0].automation[0].beat == 2 &&
                    std::abs(first[0].automation[0].value - 1.f) < .03f &&
                    s.tracks.front().automation.empty() && s.tracks.front().parameterLanes.empty() &&
                    sendCommits == 1 && parameterCommits == 0,
                "native send envelope edited another lane or used the wrong units/commit route");
    panel.onAutomateBalance = [&](const String& src, const String& dst) {
        requireSend(src == vocal && dst == hall, "wrong send balance binding");
        arrangement.setAutomationTarget(0, sendsUI::balanceLaneId(dst));
    };
    sendClick(panel, "Balance lane");
    lane->mouseDown(edit);
    lane->mouseUp(edit);
    requireSend(first[0].balanceAutomation.size() == 1 && first[0].balanceAutomation.front().beat == 2 &&
                std::abs(first[0].balanceAutomation.front().value - .5f) < .02f &&
                first[0].automation.size() == 1 && s.tracks.front().panAutomation.empty() &&
                sendCommits == 2 && parameterCommits == 0,
                "balance envelope wrote to the wrong lane or used send gain units");
    requireSend(saveSession(s).wasOk(), "fixture save failed");
    Session reopened;
    requireSend(loadSession(sessionFile(s), reopened).wasOk(), "fixture reopen failed");
    auto &recalled = reopened.tracks.front().sends;
    requireSend(recalled.size() == 1 && recalled[0].targetId == hall && recalled[0].preFader &&
                    !recalled[0].enabled && recalled[0].automation.size() == 1 &&
                    recalled[0].balance == first[0].balance &&
                    recalled[0].balanceAutomation == first[0].balanceAutomation &&
                    std::abs(Decibels::gainToDecibels(recalled[0].gain) + 18) < .01,
                "recalled controls differ");
    sendClick(panel, "Remove send");
    requireSend(s.tracks.front().sends.empty() && topology == 2 && destinations.getNumItems() == 1,
                "remove did not free destination");

    const int dryIndex = sendsUI::appendReturn(s, sendsUI::ReturnEffect::empty, s.tracks[size_t(hallIndex)].id);
    auto dry = s.tracks[size_t(dryIndex)].id;
    requireSend(s.tracks[size_t(hallIndex)].sends.size() == 1 &&
                    !s.tracks[size_t(hallIndex)].sends[0].enabled && s.tracks[size_t(dryIndex)].inserts.empty(),
                "unprocessed new return duplicated dry signal");
    panel.setSource(dry);
    requireSend(destinations.getNumItems() == 0, "self or feedback destination was offered");
    panel.setSource(vocal);
    requireSend(destinations.getNumItems() == 2, "valid returns missing");
    s.tracks[0].sends.push_back({dry, .25f, false, true});
    disconnectSidechains(s, dry);
    s.tracks.erase(s.tracks.begin() + dryIndex);
    panel.refresh();
    requireSend(s.tracks.front().sends.empty() && s.tracks[size_t(hallIndex)].sends.empty() &&
                    destinations.getNumItems() == 1,
                "return removal left dangling routes");

    const auto expectedEcho = factorySound::patch("echo", "Quarter throw");
    const int echo = sendsUI::appendReturn(s, sendsUI::ReturnEffect::echo, vocal);
    requireSend(echo >= 0 && expectedEcho.state.isNotEmpty(), "could not create a ping-pong return");
    const auto &returnTrack = s.tracks[size_t(echo)];
    const auto *echoRoute = sendsUI::route(sendsUI::channel(s, vocal), returnTrack.id);
    requireSend(returnTrack.inserts.size() == 1 && returnTrack.inserts.front().identifier == "echo" &&
                    returnTrack.inserts.front().state == expectedEcho.state && echoRoute && echoRoute->enabled &&
                    !echoRoute->preFader && std::abs(Decibels::gainToDecibels(echoRoute->gain) + 12.f) < .01f,
                "ping-pong return did not open with a wet Echo and a post-fader send");

    const int swung = sendsUI::appendReturn(s, sendsUI::ReturnEffect::swungEcho, vocal);
    requireSend(swung >= 0, "could not create the swung echo return");
    const auto &swingReturn = s.tracks[size_t(swung)];
    const auto *swingRoute = sendsUI::route(sendsUI::channel(s, vocal), swingReturn.id);
    requireSend(swingReturn.name == "Swung ping-pong echo" && swingReturn.inserts.size() == 1 &&
                    swingReturn.inserts.front().state == grooveEcho::pocketSwing().state && swingRoute &&
                    swingRoute->enabled && !swingRoute->preFader && canSendTo(s, vocal, swingReturn.id),
                "swung return did not open with Pocket Swing and a post-fader send");

    const int plate = sendsUI::appendReturn(s, sendsUI::ReturnEffect::duckedHalo, vocal);
    requireSend(plate >= 0, "could not create the ducked Halo return");
    const auto& plateReturn = s.tracks[size_t(plate)];
    const auto* plateRoute = sendsUI::route(sendsUI::channel(s, vocal), plateReturn.id);
    requireSend(plateReturn.inserts.size() == 1 && plateReturn.inserts.front().identifier == "reverb" &&
                    plateReturn.inserts.front().state == duckedPlate::patch().state && plateRoute &&
                    plateRoute->enabled && !plateRoute->preFader, "ducked plate template did not retain the active send and wet settings");
}
} // namespace studio
