#include "../Source/UI/Studio.h"
#include <filesystem>
#include <stdexcept>

namespace studio
{
namespace
{
using namespace juce;
void checkUi(bool ok, const char *detail)
{
    if (!ok)
        throw std::runtime_error(detail);
}
template <typename T, typename Match> T *findUi(Component &root, const Match &match)
{
    if (auto *object = dynamic_cast<T *>(&root); object && match(*object))
        return object;
    for (auto *child : root.getChildren())
        if (auto *result = findUi<T>(*child, match))
            return result;
    return nullptr;
}
void click(Component &root, const String &text)
{
    auto *button =
        findUi<Button>(root, [&](const Button &b) { return b.isVisible() && b.getButtonText() == text; });
    checkUi(button && button->isEnabled() && button->onClick, "Could not operate the automation control");
    button->onClick();
}
} // namespace
void checkAutomationUI()
{
    auto tmp = File(String::fromUTF8(std::filesystem::temp_directory_path().u8string().c_str()))
                   .getChildFile("Undercut-automation-" + Uuid().toString());
    ScopeGuard cleanup{[&] { tmp.deleteRecursively(); }};
    Session fixture;
    fixture.folder = tmp;
    fixture.tracks.push_back(makeTrack("audio", "Vocal", 0));
    fixture.tracks[0].inserts.push_back({"eq", {}, false});
    checkUi(saveSession(fixture).wasOk(), "Could not prepare the automation UI session");
    Studio studio(sessionFile(fixture), tmp);
    studio.setVisible(true);
    click(studio, "Contour EQ");
    DeviceWindow *window = nullptr;
    auto &desktop = Desktop::getInstance();
    for (int i = 0; i < desktop.getNumComponents(); ++i)
    {
        auto *candidate = dynamic_cast<DeviceWindow *>(desktop.getComponent(i));
        if (candidate && candidate->getName() == "Contour EQ")
        {
            window = candidate;
            break;
        }
    }
    checkUi(window != nullptr, "The selected processor did not open in the host window");
    auto* writeMode=findUi<ComboBox>(*window,[](const ComboBox& b){return b.getTitle()=="Automation write mode";});
    checkUi(writeMode && writeMode->getText()=="Touch" && writeMode->getNumItems()==2,
            "The device window lacks an accessible Touch/Latch selector");
    auto *editor = findUi<AudioProcessorEditor>(*window, [](auto &) { return true; });
    checkUi(editor != nullptr, "The host window lost its processor editor");
    AudioProcessorParameter *trim = nullptr;
    for (auto *p : editor->processor.getParameters())
        if (p->getName(64) == "Output")
        {
            trim = p;
            break;
        }
    checkUi(trim != nullptr, "Missing EQ output control");
    click(*window, "Learn control");
    trim->beginChangeGesture();
    trim->setValueNotifyingHost(.37f);
    trim->endChangeGesture();
    click(studio, "Save");
    Session linked;
    checkUi(loadSession(sessionFile(fixture), linked).wasOk(), "Could not reopen a learned lane");
    checkUi(linked.tracks[0].parameterLanes.size() == 1,
            "Turning a knob in Learn did not create exactly one lane");
    auto &lane = linked.tracks[0].parameterLanes.front();
    checkUi(lane.instanceId == linked.tracks[0].inserts[0].instanceId && lane.parameterName == "Output" &&
                lane.points.size() == 1 && std::abs(lane.points.front().value - .37f) < .01f,
            "Learn linked the wrong control or normalized value");
    click(*window, "Write moves");
    auto *overview = findUi<SessionOverview>(studio, [](auto &) { return true; });
    checkUi(overview && bool(overview->onSeek), "Overview cannot position a write");
    overview->onSeek(6.);
    trim->beginChangeGesture();
    trim->setValueNotifyingHost(.73f);
    trim->endChangeGesture();
    click(studio, "Save");
    Session written;
    checkUi(loadSession(sessionFile(fixture), written).wasOk(), "Could not reopen the written automation");
    const auto &points = written.tracks[0].parameterLanes.front().points;
    checkUi(points.size() == 2 && std::abs(points.back().beat - 6.) < .001 &&
                std::abs(points.back().value - .73f) < .01f,
            "Writing a knob at the playhead failed or replaced its earlier point");
    click(*window, "Writing");
    trim->beginChangeGesture();
    trim->setValueNotifyingHost(.91f);
    trim->endChangeGesture();
    click(studio, "Save");
    Session readOnly;
    checkUi(loadSession(sessionFile(fixture), readOnly).wasOk(), "Could not reopen Read state");
    const auto &after = readOnly.tracks[0].parameterLanes.front().points;
    checkUi(after.size() == 2 && std::abs(after.back().value - .73f) < .01f,
            "Manual changes wrote into a disarmed lane");
}
} // namespace studio
