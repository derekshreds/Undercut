#include "../Source/Model/ProjectMedia.h"
#include "../Source/UI/ProjectMediaWindow.h"
#include <chrono>
#include <filesystem>
#include <juce_audio_formats/juce_audio_formats.h>
#include <stdexcept>

namespace studio
{
namespace
{
using namespace juce;
void require(bool passed, const String &why)
{
    if (!passed)
        throw std::runtime_error(("Project media desk: " + why).toStdString());
}
void success(Result r) { require(r.wasOk(), r.getErrorMessage()); }
template <class T> T &control(Component &root, const String &title)
{
    for (auto *child : root.getChildren())
        if (auto *value = dynamic_cast<T *>(child); value && child->getTitle() == title)
            return *value;
    throw std::runtime_error(("Project media desk: missing " + title).toStdString());
}
void click(Component &pane, const String &title)
{
    auto &b = control<Button>(pane, title);
    const auto *window = pane.getTopLevelComponent();
    const bool visibleOffscreen = !window->isOnDesktop() && window->isVisible() && pane.isVisible() && b.isVisible();
    require(b.isEnabled() && (b.isShowing() || visibleOffscreen) && bool(b.onClick), title + " is unavailable");
    const auto mid = pane.getLocalPoint(&b, b.getLocalBounds().getCentre());
    require(pane.getComponentAt(mid) == &b, title + " is obscured");
    b.onClick();
}
template <class Predicate> void wait(const String &stage, Predicate condition)
{
    const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(8);
    while (!condition() && std::chrono::steady_clock::now() < end)
    {
        Thread::sleep(8);
        Timer::callPendingTimersSynchronously();
    }
    require(condition(), "Timed out " + stage);
}
int row(ListBox &list, const String &prefix)
{
    for (int i = 0; i < list.getListBoxModel()->getNumRows(); ++i)
        if (list.getListBoxModel()->getNameForRow(i).startsWith(prefix + ","))
            return i;
    return -1;
}
File file(const File &project, const String &path, const String &content)
{
    auto f = project.getChildFile(path);
    success(f.getParentDirectory().createDirectory());
    require(f.replaceWithText(content), path);
    return f;
}
void layout(ProjectMediaWindow &window, int width, int height, const String &suffix)
{
    window.setContentComponentSize(width, height);
    auto &p = *window.getContentComponent();
#if JUCE_MAC
    if (!JUCEApplicationBase::isStandaloneApp() && window.isOnDesktop() &&
        (p.getWidth() != width || p.getHeight() != height))
    {
        // A headless Cocoa peer can subtract native decoration from the requested content size.
        window.removeFromDesktop();
        window.setContentComponentSize(width, height);
    }
#endif
    require(p.getWidth() == width && p.getHeight() == height,
            suffix + " content measured " + String(p.getWidth()) + " by " + String(p.getHeight()) +
                " instead of " + String(width) + " by " + String(height));
    for (auto *c : p.getChildren())
    {
        if (!c->isVisible())
            continue;
        require(p.getLocalBounds().contains(c->getBounds()) && !c->getBounds().isEmpty(),
                c->getTitle() + " outside " + suffix);
        if (!dynamic_cast<Button *>(c) && !dynamic_cast<ComboBox *>(c) && !dynamic_cast<TextEditor *>(c))
            continue;
        require(c->getHeight() >= 22 && c->getWidth() >= 42, c->getTitle() + " unusable at " + suffix);
        auto *hit = p.getComponentAt(p.getLocalPoint(c, c->getLocalBounds().getCentre()));
        require(hit && (hit == c || c->isParentOf(hit)), c->getTitle() + " overlapped at " + suffix);
    }
    auto image = p.createComponentSnapshot(p.getLocalBounds());
    require(image.isValid() && image.getWidth() == width && image.getHeight() == height, suffix + " drawing");
    const auto corner = image.getPixelAt(0, 0);
    bool paintedContent = false;
    for (int y = 12; y < height && !paintedContent; y += 13)
        for (int x = 12; x < width && !paintedContent; x += 13)
        {
            const auto colour = image.getPixelAt(x, y);
            paintedContent = colour.getAlpha() > 0 && colour != corner;
        }
    require(paintedContent, suffix + " drawing has no visible content");
    auto destination = SystemStats::getEnvironmentVariable("UNDERCUT_MEDIA_UI_CAPTURE", {});
    if (destination.isNotEmpty())
    {
        const auto target = File(destination).getChildFile("Project media - " + suffix + ".png");
        auto out = target.createOutputStream();
        require(out && out->setPosition(0) && out->truncate().wasOk() &&
                    PNGImageFormat().writeImageToStream(image, *out),
                "snapshot write");
    }
}
} // namespace
void checkProjectMediaUi()
{
    using namespace juce;
    namespace pm = projectMedia;
    const auto temp = File(String::fromUTF8(std::filesystem::temp_directory_path().u8string().c_str()))
                          .getChildFile("Undercut media UI test " + Uuid().toString());
    ScopeGuard cleanup{[&] { temp.deleteRecursively(); }};
    Session session;
    session.name = "Recovery session";
    session.folder = temp.getChildFile("Room");
    auto &track = session.tracks.emplace_back(makeTrack("audio", "Recovered percussion", 0));
    Clip hit;
    hit.name = "Lost strike";
    hit.file = "Sources/Audio/Strike.wav";
    track.clips.push_back(hit);
    Clip tail;
    tail.name = "Room tail";
    tail.file = "Sources/Recordings/Room.wav";
    track.clips.push_back(tail);
    auto source = file(session.folder, hit.file, "original content for checksum comparison");
    file(session.folder, tail.file, "retained recording");
    file(session.folder, "Stems/Previous.wav", "retained stem");
    success(saveSession(session));
    pm::Audit audit;
    success(pm::scan(session, audit));
    success(pm::writeIndex(session, audit));
    auto candidates = temp.getChildFile("Search folder");
    success(candidates.createDirectory());
    require(source.copyFileTo(candidates.getChildFile("Recovered strike.aif")), "first candidate");
    require(source.copyFileTo(candidates.getChildFile("Another copy.wav")), "second candidate");
    file(candidates, "Strike.wav", "decoy");
    require(source.deleteFile(), "fixture removal");

    AudioDeviceManager manager;
    Component owner;
    owner.setBounds(0, 0, 1050, 700);
    ProjectDevice native;
    native.name = "Vector Poly";
    native.instanceId = "poly";
    native.track = 0;
    native.availability = DeviceAvailability::native;
    native.loaded = true;
    ProjectDevice ext;
    ext.name = "Horizon Delay";
    ext.instanceId = "slot-horizon";
    ext.track = 0;
    ext.slot = 0;
    ext.manufacturer = "Fixture Audio";
    ext.classId = "ABCDABCDABCDABCDABCDABCDABCDABCD";
    ext.detail = "Missing test device";
    unsigned fetched = 0, scanned = 0, retried = 0, repaired = 0;
    std::uint64_t revision = 1;
    String chosen;
    bool installed = false;
    ProjectMediaActions actions;
    actions.revision = [&] { return revision; };
    actions.devices = [&]
    {
        ++fetched;
        auto d = ext;
        if (installed)
        {
            d.availability = DeviceAvailability::available;
            d.loaded = true;
        }
        return std::vector<ProjectDevice>{native, d};
    };
    actions.scanDevices = [&] { ++scanned; };
    actions.retryDevices = [&]
    {
        ++retried;
        installed = true;
    };
    actions.chooseDevice = [&](String id) { chosen = id; };
    actions.repaired = [&] { ++repaired; };
    ProjectMediaWindow desk(session, owner, manager, std::move(actions));
    auto &p = *desk.getContentComponent();
    auto &list = control<ListBox>(p, "Project media inventory");
    auto &details = control<TextEditor>(p, "Selected media details and usage");
    auto &state = control<ComboBox>(p, "Project media status filter");
    auto &search = control<TextEditor>(p, "Filter project inventory");
    auto &refresh = control<Button>(p, "Refresh project media");
    auto &summary = control<Label>(p, "Project media summary");
    auto ready = [&]
    { return refresh.isEnabled() && control<Button>(p, "Find project media in folder").isEnabled(); };
    wait("initial file audit", [&] { return ready() && row(list, "Strike.wav") >= 0; });
    require(summary.getText().contains("1 missing") && details.getText().contains(hit.file) &&
                details.getText().contains("Recorded SHA-256"),
            "missing media or original digest not presented");
    layout(desk, 750, 470, "Laptop");
    layout(desk, 1180, 710, "Wide");
    state.setSelectedId(3, sendNotificationSync);
    require(list.getListBoxModel()->getNumRows() == 1 && row(list, "Strike.wav") == 0, "missing filter");
    state.setSelectedId(1, sendNotificationSync);
    auto &role = control<ComboBox>(p, "Project media role filter");
    for (int i = 0; i < role.getNumItems(); ++i)
        if (role.getItemText(i) == "Stem export")
            role.setSelectedId(role.getItemId(i), sendNotificationSync);
    require(list.getListBoxModel()->getNumRows() == 1 && details.getText().contains("Stems/Previous.wav"),
            "role filter did not select the optional stem");
    role.setSelectedId(1, sendNotificationSync);
    search.setText("room retained", false);
    search.onReturnKey();
    require(list.getListBoxModel()->getNumRows() == 0, "search should require both terms");
    search.setText("Room.wav", false);
    search.onReturnKey();
    require(list.getListBoxModel()->getNumRows() == 1 && details.getText().contains(tail.file),
            "source selection after search");
    search.setText({}, false);
    search.onReturnKey();
    list.selectRow(row(list, "Strike.wav"));
    auto *drag = dynamic_cast<FileDragAndDropTarget *>(&p);
    StringArray drop{candidates.getFullPathName()};
    require(drag && drag->isInterestedInFileDrag(drop), "folder drop unavailable");
    drag->filesDropped(drop, 120, 155);
    auto &picker = control<ComboBox>(p, "Recovery candidate");
    wait("duplicate candidate search",
         [&] { return ready() && picker.isVisible() && picker.getNumItems() == 4; });
    auto &fix = control<Button>(p, "Restore selected project media");
    require(picker.getSelectedId() == 1 && !fix.isEnabled(),
            "duplicate candidates were selected automatically");
    int exact = 0, decoy = 0;
    for (int i = 1; i < picker.getNumItems(); ++i)
        if (picker.getItemText(i).startsWith("Exact"))
            exact = picker.getItemId(i);
        else
            decoy = picker.getItemId(i);
    require(exact != 0 && decoy != 0, "candidate identities missing");
    picker.setSelectedId(decoy, sendNotificationSync);
    require(!fix.isEnabled(), "wrong bytes accepted for exact restoration");
    picker.setSelectedId(exact, sendNotificationSync);
    require(fix.isEnabled(), "verified candidate unavailable");
    layout(desk, 750, 470, "Recovery");
    click(p, "Restore selected project media");
    wait("actual recovery and fresh audit",
         [&]
         {
             return repaired == 1 && ready() && source.existsAsFile() && !summary.getText().contains("missing");
         });
    require(source.hasIdenticalContentTo(candidates.getChildFile("Recovered strike.aif")),
            "UI repair changed source bytes");

    click(p, "Project devices");
    require(row(list, "Vector Poly") >= 0 && row(list, "Horizon Delay") >= 0, "device catalog");
    state.setSelectedId(2, sendNotificationSync);
    require(list.getListBoxModel()->getNumRows() == 1 && details.getText().contains(ext.classId),
            "blocked device and class identity");
    click(p, "Choose replacement VST3");
    require(chosen == ext.instanceId, "replacement used wrong instance");
    click(p, "Scan installed VST3 devices");
    require(scanned == 1, "scan callback");
    auto before = fetched;
    click(p, "Retry project devices");
    require(retried == 1 && fetched > before && list.getListBoxModel()->getNumRows() == 0,
            "device retry failed to refresh blocked results");
    state.setSelectedId(4, sendNotificationSync);
    search.setText("horizon fixture", false);
    search.onReturnKey();
    require(list.getListBoxModel()->getNumRows() == 1 && details.getText().contains(ext.classId),
            "updated loaded filter and vendor search");
    layout(desk, 1080, 610, "Devices");

    click(p, "Project media files");
    click(p, "Refresh project media");
    desk.refresh();
    Session replacement;
    replacement.name = "New session";
    replacement.folder = temp.getChildFile("New project");
    success(saveSession(replacement));
    file(replacement.folder, "Sources/MIDI/Orbit.mid", "new project source");
    session = std::move(replacement);
    ++revision;
    desk.projectChanged();
    require(!fix.isEnabled() && row(list, "Strike.wav") < 0,
            "previous project stayed actionable after replacement");
    wait("reentrant refresh on newly opened project", [&] { return ready() && row(list, "Orbit.mid") >= 0; });
    require(row(list, "Strike.wav") < 0 &&
                control<Label>(p, "Current project location").getText().contains("New project"),
            "stale worker repopulated old project");
    desk.refresh();
    desk.closeButtonPressed();
    require(!desk.isVisible(), "close ignored during refresh");
    desk.setVisible(true);
    desk.refresh();
    wait("close and reopen during worker completion", [&] { return ready() && row(list, "Orbit.mid") >= 0; });
}
} // namespace studio
