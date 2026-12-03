#include "ProjectMediaWindow.h"
#include "ProjectMediaWork.h"
#include "Theme.h"
#include <map>
#include <set>

namespace studio
{
using namespace juce;
namespace pm = projectMedia;
namespace
{
const Colour base{0xff11171c}, surface{0xff182128}, well{0xff10181d}, edge{0xff34434a};
const Colour ink{0xfff0f3f0}, dim{0xffa7b5bb}, mint{0xff7edcc1}, amber{0xffefbc80}, rose{0xfff08b93},
    lilac{0xffb3a6ed};
const String dot = String::fromUTF8("  ·  ");
String title(pm::Status st)
{
    switch (st)
    {
    case pm::Status::verified:
        return "Verified";
    case pm::Status::missing:
        return "Missing";
    case pm::Status::changed:
        return "Changed";
    case pm::Status::unsafe:
        return "Unsafe path";
    case pm::Status::unindexed:
        return "Unverified";
    }
    return {};
}
Colour statusColour(pm::Status st)
{
    switch (st)
    {
    case pm::Status::verified:
        return mint;
    case pm::Status::missing:
        return rose;
    case pm::Status::unsafe:
        return rose;
    case pm::Status::changed:
        return amber;
    case pm::Status::unindexed:
        return lilac;
    }
    return dim;
}
bool issue(pm::Status st)
{
    return st == pm::Status::missing || st == pm::Status::changed || st == pm::Status::unsafe;
}
String deviceStatus(const ProjectDevice &d)
{
    switch (d.availability)
    {
    case DeviceAvailability::native:
        return "Built-in";
    case DeviceAvailability::available:
        return d.loaded ? "Loaded" : "Available";
    case DeviceAvailability::missing:
        return "Missing";
    case DeviceAvailability::mismatch:
        return "Class mismatch";
    case DeviceAvailability::ambiguous:
        return "Ambiguous";
    case DeviceAvailability::failed:
        return "Load failed";
    }
    return {};
}
bool deviceIssue(const ProjectDevice &d)
{
    return d.availability != DeviceAvailability::native && d.availability != DeviceAvailability::available;
}
Colour deviceColour(const ProjectDevice &d)
{
    return d.blocksRender()                               ? rose
           : deviceIssue(d)                               ? amber
           : d.availability == DeviceAvailability::native ? lilac
                                                          : mint;
}
String bytes(std::int64_t n)
{
    return n < 0 ? String() : File::descriptionOfSizeInBytes(n);
}
String basename(const String &path)
{
    return path.fromLastOccurrenceOf("/", false, false);
}
String parentPath(const String &path)
{
    return path.containsChar('/') ? path.upToLastOccurrenceOf("/", false, false) : String();
}
void draw(Graphics &g, const String &what, Rectangle<int> where, float size, Colour colour, bool bold = false,
          Justification align = Justification::centredLeft)
{
    g.setFont(brand::font(size, bold));
    g.setColour(colour);
    g.drawText(what, where, align, true);
}
void mono(Graphics &g, const String &what, Rectangle<int> where, float size, Colour colour,
          Justification align = Justification::centredLeft)
{
    g.setFont(brand::mono(size));
    g.setColour(colour);
    g.drawText(what, where, align, true);
}
void configure(ui::Button &b, const String &a, const String &tip)
{
    b.setName(a);
    b.setTitle(a);
    b.setTooltip(tip);
    b.setWantsKeyboardFocus(true);
}
void active(ui::Button &b, bool on)
{
    b.active = on;
    b.setToggleState(on, dontSendNotification);
    b.repaint();
}
void style(ComboBox &c, const String &a)
{
    c.setName(a);
    c.setTitle(a);
    c.setColour(ComboBox::backgroundColourId, well);
    c.setColour(ComboBox::textColourId, ink);
    c.setColour(ComboBox::outlineColourId, edge);
}
void style(TextEditor &c, const String &a)
{
    c.setName(a);
    c.setTitle(a);
    c.setColour(TextEditor::backgroundColourId, well);
    c.setColour(TextEditor::outlineColourId, edge);
    c.setColour(TextEditor::focusedOutlineColourId, mint);
    c.setColour(TextEditor::textColourId, ink);
    c.setFont(brand::font(13));
}
std::shared_ptr<Session> mediaSnapshot(const Session &s)
{
    return std::make_shared<Session>(s);
}
String stageName(int slot)
{
    return slot == -1         ? "Instrument"
           : isPostSlot(slot) ? "Post insert " + String(postSlotIndex(slot) + 1)
                              : "Insert " + String(slot + 1);
}
String slotLabel(const Session &s, const ProjectDevice &d)
{
    const String channel = d.track < 0                                         ? "Master"
                           : isPositiveAndBelow(d.track, int(s.tracks.size())) ? s.tracks[size_t(d.track)].name
                                                                               : d.trackId;
    return channel + " / " + stageName(d.slot);
}
String taskText(mediaWork::Task k)
{
    switch (k)
    {
    case mediaWork::Task::audit:
        return "Checking project files";
    case mediaWork::Task::search:
        return "Searching selected folders";
    case mediaWork::Task::restore:
        return "Restoring original files";
    case mediaWork::Task::legacy:
        return "Creating recovered version";
    case mediaWork::Task::index:
        return "Recording file checksums";
    case mediaWork::Task::report:
        return "Saving media report";
    case mediaWork::Task::audio:
        return "Opening audio for audition";
    case mediaWork::Task::reveal:
        return "Locating file";
    }
    return {};
}
var object()
{
    return var(new DynamicObject());
}
void put(var &v, const Identifier &name, const var &item)
{
    v.getDynamicObject()->setProperty(name, item);
}
Result writeReport(const pm::Audit &a, const std::vector<ProjectDevice> &devices, const StringArray &locations,
                   const String &project, const File &target, mediaWork::Job &job)
{
    auto result = object();
    put(result, "format", "Undercut project media report");
    put(result, "version", 1);
    put(result, "created", Time::getCurrentTime().toISO8601(true));
    put(result, "project", project);
    put(result, "manifest", a.manifestName);
    put(result, "indexed", a.indexed);
    put(result, "warnings", a.warnings);
    Array<var> files, plugins;
    for (size_t i = 0; i < a.entries.size(); ++i)
    {
        if (job.stopped())
            return Result::fail("Report canceled.");
        const auto &e = a.entries[i];
        auto row = object();
        put(row, "path", e.path);
        put(row, "role", e.role);
        put(row, "status", pm::statusName(e.status));
        put(row, "recordedBytes", int64(e.expectedBytes));
        put(row, "currentBytes", int64(e.bytes));
        put(row, "recordedSHA256", e.expectedSha256);
        put(row, "currentSHA256", e.actualSha256);
        put(row, "currentSession", e.current);
        put(row, "playback", e.playback);
        put(row, "optional", e.optional);
        put(row, "usedBy", e.usedBy);
        put(row, "detail", e.detail);
        files.add(row);
        job.update(e.path, int64(i + 1), int64(a.entries.size()));
    }
    for (size_t i = 0; i < devices.size(); ++i)
    {
        const auto &d = devices[i];
        auto row = object();
        put(row, "name", d.name);
        put(row, "manufacturer", d.manufacturer);
        put(row, "classId", d.classId);
        put(row, "instanceId", d.instanceId);
        put(row, "slot", locations[int(i)]);
        put(row, "status", deviceStatus(d));
        put(row, "bypassed", d.bypassed);
        put(row, "printed", d.baked);
        put(row, "blocksRender", d.blocksRender());
        plugins.add(row);
    }
    put(result, "files", files);
    put(result, "devices", plugins);
    if (target.exists())
        return Result::fail("A report already exists at that path. Choose another name.");
    TemporaryFile staged(target);
    if (!staged.getFile().replaceWithText(JSON::toString(result, false)))
        return Result::fail("The media report could not be written.");
    if (job.stopped())
        return Result::fail("Report canceled.");
    return publishNewFile(staged.getFile(), target)
               ? Result::ok()
               : Result::fail("The report could not be saved at the chosen path.");
}
} // namespace

class ProjectMediaWindow::Panel final : public Component,
                                        public FileDragAndDropTarget,
                                        private ListBoxModel,
                                        private Timer
{
  public:
    Panel(Session &current, AudioDeviceManager &manager, ProjectMediaActions options)
        : session(current), hardware(manager), actions(std::move(options)), audition(manager),
          list("Project inventory", this)
    {
        setTitle("Project media workspace");
        setOpaque(true);
        setWantsKeyboardFocus(true);
        for (auto *c : std::initializer_list<Component *>{
                 &mediaTab, &deviceTab, &projectMenu, &scan,    &search, &role,       &filter,
                 &locate,   &list,      &details,     &listen,  &show,   &candidates, &matchMenu,
                 &fix,      &cancel,    &bulk,        &summary, &footer, &pathLabel})
            addAndMakeVisible(c);
        configure(mediaTab, "Project media files",
                  "Inspect collected project files, checksums and recovery candidates.");
        configure(deviceTab, "Project devices", "Review instruments, effects and their saved VST3 identities.");
        configure(projectMenu, "Project media actions",
                  "Record checksums, save a report or snapshot, or transfer a project.");
        configure(scan, "Refresh project media", "Read the current session and verify its files again.");
        configure(locate, "Find project media in folder",
                  "Search a folder you choose for files needed by this project. You can also drop folders here.");
        configure(listen, "Audition selected project media",
                  "Play the current mono or stereo audio file through the monitor output.");
        configure(show, "Reveal selected project media", "Show the selected project file in its folder.");
        configure(fix, "Restore selected project media",
                  "Restore the chosen matching file to its missing project-relative path.");
        configure(matchMenu, "Recovery candidate actions", "Audition or show the chosen recovery candidate.");
        configure(cancel, "Cancel media operation", "Stop the current verification, search, report or recovery.");
        configure(bulk, "Restore chosen exact matches",
                  "Restore missing sources with a chosen exact match. Existing media is preserved.");
        projectMenu.onClick = [this] { projectActions(); };
        scan.onClick = [this] { requestScan(); };
        mediaTab.onClick = [this] { switchTab(false); };
        deviceTab.onClick = [this] { switchTab(true); };
        locate.onClick = [this]
        {
            if (onDevices)
            {
                if (actions.scanDevices)
                    actions.scanDevices();
            }
            else
                chooseFolders();
        };
        listen.onClick = [this]
        {
            if (onDevices)
            {
                if (auto *d = selectedDevice(); d && actions.chooseDevice)
                    actions.chooseDevice(d->instanceId);
            }
            else if (audition.active())
                stopAudition();
            else
                openFile(false, true);
        };
        show.onClick = [this]
        {
            if (onDevices)
            {
                if (actions.retryDevices)
                    actions.retryDevices();
                reloadDevices();
                applyFilters();
            }
            else
                openFile(false, false);
        };
        matchMenu.onClick = [this] { candidateActions(); };
        fix.onClick = [this]
        {
            auto *e = selectedEntry();
            if (!e)
                return;
            if (e->status == pm::Status::unindexed)
                recordIndex();
            else if (e->status == pm::Status::missing && e->expectedSha256.isEmpty())
            {
                if (choice(e->path))
                    recoverVersion();
                else
                    chooseSubstitute();
            }
            else
                restore(false);
        };
        bulk.onClick = [this] { restore(true); };
        cancel.onClick = [this]
        {
            if (job)
            {
                job->cancel = true;
                message("Canceling " + taskText(job->task).toLowerCase() + "...");
                updateButtons();
            }
        };
        style(search, "Filter project inventory");
        search.setTextToShowWhenEmpty("Search path, track or take", dim);
        search.setSelectAllWhenFocused(true);
        search.onTextChange = [this] { filterAt = Time::getMillisecondCounter() + 90; };
        search.onReturnKey = [this]
        {
            filterAt = 0;
            applyFilters();
            list.grabKeyboardFocus();
        };
        style(role, "Project media role filter");
        style(filter, "Project media status filter");
        style(candidates, "Recovery candidate");
        role.onChange = filter.onChange = [this]
        {
            if (!updating)
                applyFilters();
        };
        candidates.onChange = [this]
        {
            if (updating)
                return;
            if (auto *e = selectedEntry())
            {
                auto i = candidates.getSelectedId() - 2;
                auto it = found.find(e->path);
                String path;
                if (it != found.end() && isPositiveAndBelow(i, int(it->second.size())))
                    path = it->second[size_t(i)].file.getFullPathName();
                choices[e->path] = path;
                updateDetail();
                list.repaint();
            }
        };
        list.setTitle("Project media inventory");
        list.setRowHeight(48);
        list.setOutlineThickness(0);
        list.setColour(ListBox::backgroundColourId, base);
        list.setMultipleSelectionEnabled(false);
        list.setWantsKeyboardFocus(true);
        style(details, "Selected media details and usage");
        details.setMultiLine(true, true);
        details.setReadOnly(true);
        details.setScrollbarsShown(true);
        details.setCaretVisible(false);
        details.setColour(TextEditor::backgroundColourId, surface);
        details.setColour(TextEditor::outlineColourId, Colours::transparentBlack);
        details.setColour(TextEditor::focusedOutlineColourId, edge);
        details.setIndents(3, 2);
        for (auto *l : {&pathLabel, &summary, &footer})
        {
            l->setFont(brand::font(12));
            l->setColour(Label::textColourId, dim);
            l->setBorderSize({});
        }
        pathLabel.setTitle("Current project location");
        summary.setTitle("Project media summary");
        summary.setJustificationType(Justification::centredRight);
        footer.setTitle("Project media status");
        setupFilters();
        setSize(986, 604);
        startTimerHz(18);
        requestScan();
    }
    ~Panel() override
    {
        stopTimer();
        if (job)
            job->cancel = true;
        chooser.reset();
        audition.stop();
        list.setModel(nullptr);
    }
    void requestScan()
    {
        suspended = false;
        fresh = false;
        refreshAt = 0;
        stopAudition();
        if (job)
        {
            job->cancel = true;
            scanAgain = true;
            updateButtons();
            return;
        }
        scanAgain = false;
        const auto snapshot = mediaSnapshot(session);
        const auto key = sessionFile(session);
        if (key != viewManifest)
        {
            audit.reset();
            mediaRows.clear();
            found.clear();
            choices.clear();
            roots.clear();
            explicitFiles.clear();
            selection.clear();
            filtered.clear();
            list.updateContent();
            viewManifest = key;
        }
        viewName = session.name;
        pathLabel.setText(key.getFullPathName(), dontSendNotification);
        pathLabel.setTooltip(key.getFullPathName());
        observed = revision();
        reloadDevices();
        applyFilters();
        auto j = start(mediaWork::Task::audit);
        auto display = std::make_shared<std::vector<Row>>();
        pendingRows = display;
        mediaWork::submit(j,
                          [snapshot, display](auto &work)
                          {
                              work.inventory = std::make_shared<pm::Audit>();
                              work.result = pm::scan(*snapshot, *work.inventory, mediaWork::stop(work),
                                                     mediaWork::meter(work));
                              if (work.result.wasOk() && !work.stopped())
                                  prepareRows(*work.inventory, *display, work);
                          });
    }
    void invalidate()
    {
        ++epoch;
        fresh = false;
        stopAudition();
        if (job)
            job->cancel = true;
        scanAgain = !suspended;
        observed = revision();
        refreshAt = Time::getMillisecondCounter() + 180;
        if (sessionFile(session) != viewManifest)
        {
            audit.reset();
            mediaRows.clear();
            found.clear();
            choices.clear();
            roots.clear();
            explicitFiles.clear();
            selection.clear();
            devices.clear();
            deviceRows.clear();
            filtered.clear();
            list.updateContent();
            updateDetail();
        }
        updateButtons();
    }
    void dismiss()
    {
        suspended = true;
        refreshAt = 0;
        scanAgain = false;
        if (job)
            job->cancel = true;
        chooser.reset();
        stopAudition();
    }
    void stopAudition()
    {
        if (job && job->task == mediaWork::Task::audio)
            job->cancel = true;
        audition.stop();
        playingName.clear();
        updateButtons();
    }
    bool isInterestedInFileDrag(const StringArray &files) override
    {
        return !onDevices && available() && !files.isEmpty() && files.size() <= 16;
    }
    void fileDragEnter(const StringArray &, int, int) override
    {
        dropping = !onDevices;
        repaint();
    }
    void fileDragExit(const StringArray &) override
    {
        dropping = false;
        repaint();
    }
    void filesDropped(const StringArray &paths, int, int) override
    {
        dropping = false;
        repaint();
        std::vector<File> dirs;
        for (auto &p : paths)
        {
            File f(p);
            if (f.isDirectory())
                dirs.push_back(f);
        }
        if (dirs.empty())
        {
            message("Drop a folder containing the original project files.");
            return;
        }
        startSearch(std::move(dirs));
    }
    bool keyPressed(const KeyPress &k) override
    {
        if (k.getKeyCode() == KeyPress::escapeKey)
        {
            if (audition.active())
                stopAudition();
            else if (job)
                job->cancel = true;
            else
                search.setText({});
            return true;
        }
        if (k.getModifiers().isCommandDown() && (k.getKeyCode() == 'F' || k.getKeyCode() == 'f'))
        {
            search.grabKeyboardFocus();
            search.selectAll();
            return true;
        }
        if (k.getModifiers().isCommandDown() && (k.getKeyCode() == 'R' || k.getKeyCode() == 'r'))
        {
            requestScan();
            return true;
        }
        return false;
    }

  private:
    struct Row
    {
        int index = -1;
        String key, name, subtitle, badge, query, category;
        Colour colour;
        ui::Icon icon = ui::Icon::folder;
    };
    Session &session;
    AudioDeviceManager &hardware;
    ProjectMediaActions actions;
    mediaWork::Audition audition;
    std::shared_ptr<const pm::Audit> audit;
    std::vector<ProjectDevice> devices;
    std::vector<Row> mediaRows, deviceRows;
    std::shared_ptr<std::vector<Row>> pendingRows;
    std::vector<int> filtered;
    std::map<String, std::vector<pm::Match>> found;
    std::map<String, String> choices;
    std::vector<File> roots;
    std::shared_ptr<mediaWork::Job> job;
    std::unique_ptr<FileChooser> chooser;
    bool onDevices = false, updating = false, suspended = false, scanAgain = false, dropping = false;
    std::uint64_t observed = 0, epoch = 0, jobEpoch = 0;
    std::uint32_t refreshAt = 0, filterAt = 0;
    File viewManifest;
    String viewName, selection, mediaSelection, deviceSelection, playingName, status, detailName, detailStatus;
    Colour detailColour = dim;
    double progress = -1;
    ListBox list;
    TextEditor search, details;
    ComboBox role, filter, candidates;
    Label pathLabel, summary, footer;
    ui::Button mediaTab{"Media"}, deviceTab{"Devices"}, projectMenu{"Project actions", ui::Icon::caret},
        scan{"Rescan"}, locate{"Find folder...", ui::Icon::folder}, listen{"Listen", ui::Icon::play},
        show{"Show file", ui::Icon::folder}, fix{"Restore file"}, matchMenu{"Match actions", ui::Icon::caret},
        cancel{"Cancel"}, bulk{"Restore matches"};
    Rectangle<int> body, left, right, detailHead, matchHeading, bottom, tableHead;
    std::uint64_t revision() const { return actions.revision ? actions.revision() : 0; }
    std::vector<Row> &rows() { return onDevices ? deviceRows : mediaRows; }
    const std::vector<Row> &rows() const { return onDevices ? deviceRows : mediaRows; }
    const Row *selectedRow() const
    {
        int n = list.getSelectedRow();
        if (!isPositiveAndBelow(n, int(filtered.size())))
            return nullptr;
        int i = filtered[size_t(n)];
        return isPositiveAndBelow(i, int(rows().size())) ? &rows()[size_t(i)] : nullptr;
    }
    const pm::Entry *selectedEntry() const
    {
        auto *r = selectedRow();
        return !onDevices && audit && r && isPositiveAndBelow(r->index, int(audit->entries.size()))
                   ? &audit->entries[size_t(r->index)]
                   : nullptr;
    }
    const ProjectDevice *selectedDevice() const
    {
        auto *r = selectedRow();
        return onDevices && r && isPositiveAndBelow(r->index, int(devices.size())) ? &devices[size_t(r->index)]
                                                                                   : nullptr;
    }
    const pm::Match *choice(const String &path) const
    {
        auto it = choices.find(path);
        auto hits = found.find(path);
        if (it == choices.end() || hits == found.end() || it->second.isEmpty())
            return nullptr;
        for (auto &m : hits->second)
            if (m.file.getFullPathName() == it->second)
                return &m;
        return nullptr;
    }
    bool auditCurrent() const
    {
        return fresh && audit && viewManifest == sessionFile(session) && observed == revision() && !refreshAt &&
               !scanAgain;
    }
    bool available() const { return !job && auditCurrent() && !suspended; }
    void message(String text)
    {
        status = std::move(text);
        footer.setText(status, dontSendNotification);
        footer.setTooltip(status);
        repaint(bottom);
    }
    std::shared_ptr<mediaWork::Job> start(mediaWork::Task type)
    {
        job = std::make_shared<mediaWork::Job>(type);
        job->manifest = sessionFile(session);
        job->project = session.folder;
        job->revision = revision();
        jobEpoch = epoch;
        progress = -1;
        message(taskText(type) + "...");
        updateButtons();
        return job;
    }
    void reloadDevices()
    {
        devices = actions.devices ? actions.devices() : std::vector<ProjectDevice>{};
        deviceRows.clear();
        int i = 0;
        for (const auto &d : devices)
        {
            Row r;
            r.index = i++;
            r.key = d.instanceId;
            r.name = d.name.isNotEmpty() ? d.name : d.identifier;
            r.subtitle = slotLabel(session, d);
            r.badge = deviceStatus(d);
            r.category = d.availability == DeviceAvailability::native ? "Built-in" : "VST3";
            r.colour = deviceColour(d);
            r.icon = ui::Icon::plug;
            r.query = (r.name + " " + r.subtitle + " " + d.identifier + " " + d.manufacturer + " " + d.classId +
                       " " + r.badge + " " + r.category)
                          .toLowerCase();
            deviceRows.push_back(std::move(r));
        }
    }
    static void prepareRows(const pm::Audit &input, std::vector<Row> &output, mediaWork::Job &job)
    {
        output.clear();
        output.reserve(input.entries.size());
        int i = 0;
        for (const auto &e : input.entries)
        {
            if (job.stopped())
                return;
            Row r;
            r.index = i++;
            r.key = e.path;
            r.name = basename(e.path);
            r.subtitle = parentPath(e.path);
            r.badge = title(e.status);
            r.colour = statusColour(e.status);
            r.category = e.role;
            r.icon = mediaWork::audioFile(e.path)                                              ? ui::Icon::wave
                     : e.path.endsWithIgnoreCase(".mid") || e.path.endsWithIgnoreCase(".midi") ? ui::Icon::piano
                     : e.role.containsIgnoreCase("art")                                        ? ui::Icon::artwork
                                                                                               : ui::Icon::folder;
            r.query = (e.path + " " + e.role + " " + e.usedBy.joinIntoString(" ") + " " + r.badge).toLowerCase();
            output.push_back(std::move(r));
        }
        auto priority = [](const pm::Entry &e)
        {
            if (e.status == pm::Status::unsafe)
                return 2;
            if (e.status == pm::Status::missing)
                return e.playback ? 0 : 3;
            if (e.status == pm::Status::changed)
                return e.playback ? 1 : 4;
            return e.status == pm::Status::unindexed ? 5 : 6;
        };
        std::stable_sort(output.begin(), output.end(),
                         [&](const Row &a, const Row &b)
                         {
                             auto x = priority(input.entries[size_t(a.index)]),
                                  y = priority(input.entries[size_t(b.index)]);
                             return x != y ? x < y : a.key.compareNatural(b.key) < 0;
                         });
    }
    void setupFilters()
    {
        ScopedValueSetter<bool> guard(updating, true);
        auto currentRole = role.getText();
        int currentStatus = filter.getSelectedId();
        role.clear(dontSendNotification);
        role.addItem(onDevices ? "All types" : "All roles", 1);
        StringArray roles;
        for (auto &r : rows())
            if (r.category.isNotEmpty())
                roles.addIfNotAlreadyThere(r.category);
        roles.sortNatural();
        int next = 2, restore = 1;
        for (auto &s : roles)
        {
            role.addItem(s, next);
            if (s == currentRole)
                restore = next;
            ++next;
        }
        role.setSelectedId(restore, dontSendNotification);
        filter.clear(dontSendNotification);
        if (onDevices)
            filter.addItemList(
                {"All states", "Render blocked", "Unavailable", "Loaded", "Built-in", "Bypassed", "Printed"}, 1);
        else
            filter.addItemList(
                {"All states", "Needs attention", "Missing", "Changed", "Unverified", "Verified", "Unsafe paths"},
                1);
        filter.setSelectedId(isPositiveAndBelow(currentStatus - 1, filter.getNumItems()) ? currentStatus : 1,
                             dontSendNotification);
    }
    void switchTab(bool devicesTab)
    {
        if (devicesTab == onDevices)
            return;
        stopAudition();
        if (onDevices)
            deviceSelection = selection;
        else
            mediaSelection = selection;
        onDevices = devicesTab;
        selection = devicesTab ? deviceSelection : mediaSelection;
        role.setSelectedId(0, dontSendNotification);
        filter.setSelectedId(1, dontSendNotification);
        search.setText({}, false);
        search.setTextToShowWhenEmpty(
            onDevices ? "Search device, channel or vendor" : "Search path, track or take", dim);
        setupFilters();
        applyFilters();
    }
    bool passes(const Row &row, int state) const
    {
        if (state <= 1)
            return true;
        if (onDevices)
        {
            auto &d = devices[size_t(row.index)];
            switch (state)
            {
            case 2:
                return d.blocksRender();
            case 3:
                return deviceIssue(d);
            case 4:
                return d.loaded;
            case 5:
                return d.availability == DeviceAvailability::native;
            case 6:
                return d.bypassed;
            case 7:
                return d.baked;
            }
            return true;
        }
        const auto s = audit->entries[size_t(row.index)].status;
        switch (state)
        {
        case 2:
            return issue(s);
        case 3:
            return s == pm::Status::missing;
        case 4:
            return s == pm::Status::changed;
        case 5:
            return s == pm::Status::unindexed;
        case 6:
            return s == pm::Status::verified;
        case 7:
            return s == pm::Status::unsafe;
        }
        return true;
    }
    void applyFilters()
    {
        const auto query = search.getText().trim().toLowerCase(),
                   category = role.getSelectedId() > 1 ? role.getText() : String();
        const auto terms = StringArray::fromTokens(query, " \t", {});
        int selectedIndex = -1, firstIssue = -1;
        filtered.clear();
        for (int i = 0; i < int(rows().size()); ++i)
        {
            auto &r = rows()[size_t(i)];
            if (!category.isEmpty() && r.category != category)
                continue;
            if (!passes(r, filter.getSelectedId()))
                continue;
            if (std::any_of(terms.begin(), terms.end(), [&](auto &term) { return !r.query.contains(term); }))
                continue;
            int at = int(filtered.size());
            if (r.key == selection)
                selectedIndex = at;
            if (firstIssue < 0 && (onDevices ? deviceIssue(devices[size_t(r.index)])
                                             : issue(audit->entries[size_t(r.index)].status)))
                firstIssue = at;
            filtered.push_back(i);
        }
        {
            ScopedValueSetter<bool> guard(updating, true);
            list.updateContent();
            if (filtered.empty())
                list.deselectAllRows();
            else
                list.selectRow(selectedIndex >= 0 ? selectedIndex : firstIssue >= 0 ? firstIssue : 0);
        }
        if (auto *r = selectedRow())
            selection = r->key;
        active(mediaTab, !onDevices);
        active(deviceTab, onDevices);
        mediaTab.setButtonText("Media  " + String(audit ? int(audit->entries.size()) : 0));
        deviceTab.setButtonText("Devices  " + String(int(devices.size())));
        summary.setText(summaryText(), dontSendNotification);
        summary.setTooltip(summary.getText());
        updateDetail();
        repaint();
    }
    String summaryText() const
    {
        const auto countText = [](int n, String name) { return String(n) + " " + name; };
        StringArray parts;
        if (onDevices)
        {
            int blocked = 0, printed = 0, external = 0;
            for (auto &d : devices)
            {
                blocked += d.blocksRender();
                printed += d.baked && deviceIssue(d);
                external += d.availability != DeviceAvailability::native;
            }
            if (blocked)
                parts.add(countText(blocked, "blocking render"));
            if (printed)
                parts.add(countText(printed, "protected by freeze"));
            parts.add(countText(external, "VST3"));
            parts.add(countText(int(devices.size()) - external, "built-in"));
        }
        else if (audit)
        {
            int verified = 0, missing = 0, changed = 0, unknown = 0, unsafe = 0;
            for (auto &e : audit->entries)
                switch (e.status)
                {
                case pm::Status::verified:
                    ++verified;
                    break;
                case pm::Status::missing:
                    ++missing;
                    break;
                case pm::Status::changed:
                    ++changed;
                    break;
                case pm::Status::unindexed:
                    ++unknown;
                    break;
                case pm::Status::unsafe:
                    ++unsafe;
                    break;
                }
            if (missing)
                parts.add(countText(missing, "missing"));
            if (changed)
                parts.add(countText(changed, "changed"));
            if (unsafe)
                parts.add(countText(unsafe, "unsafe"));
            if (unknown)
                parts.add(countText(unknown, "unverified"));
            if (verified || parts.isEmpty())
                parts.add(countText(verified, "verified"));
        }
        return parts.joinIntoString(dot);
    }
    void updateDetail()
    {
        ScopedValueSetter<bool> guard(updating, true);
        String text;
        bool hasCandidates = false;
        detailName = "Selection";
        detailStatus = {};
        detailColour = dim;
        candidates.clear(dontSendNotification);
        if (auto *e = selectedEntry())
        {
            detailName = basename(e->path);
            detailStatus = title(e->status);
            detailColour = statusColour(e->status);
            text = e->path + "\n\n" + e->role;
            if (e->bytes >= 0)
                text += dot + bytes(e->bytes);
            else if (e->expectedBytes >= 0)
                text += dot + bytes(e->expectedBytes) + " recorded";
            if (e->current)
                text += dot + "Current session";
            else if (e->optional)
                text += dot + "Optional";
            if (e->detail.isNotEmpty())
                text += "\n" + e->detail;
            if (e->status == pm::Status::missing && e->expectedSha256.isEmpty())
                text +=
                    "\nNo recorded checksum. A chosen substitute can be saved in a separate recovered version.";
            else if (e->status == pm::Status::unindexed)
                text += "\nRecord a checksum to verify this file on the next transfer.";
            else if (e->status == pm::Status::changed)
                text += "\nThe file at this path differs from its recorded checksum.";
            const int count = e->usedBy.size();
            if (count)
            {
                text += "\n\nUsed by" + String(count > 1 ? "  (" + String(count) + ")" : "");
                for (int i = 0; i < jmin(count, 100); ++i)
                    text += "\n" + e->usedBy[i];
                if (count > 100)
                    text += "\nSee the media report for all " + String(count) + " uses.";
            }
            if (e->expectedSha256.isNotEmpty())
            {
                text += "\n\nRecorded SHA-256\n" + e->expectedSha256;
            }
            if (e->actualSha256.isNotEmpty() && e->actualSha256 != e->expectedSha256)
                text += "\n\nCurrent SHA-256\n" + e->actualSha256;
            auto hits = found.find(e->path);
            if (hits != found.end() && !hits->second.empty())
            {
                hasCandidates = true;
                candidates.addItem("Leave unresolved", 1);
                int selectedId = 1;
                for (int n = 0; n < int(hits->second.size()); ++n)
                {
                    auto &m = hits->second[size_t(n)];
                    candidates.addItem((m.exact ? "Exact" : "Name only") + dot +
                                           m.file.getParentDirectory().getFileName() + "/" + m.file.getFileName(),
                                       n + 2);
                    if (auto pick = choices.find(e->path);
                        pick != choices.end() && pick->second == m.file.getFullPathName())
                        selectedId = n + 2;
                }
                candidates.setSelectedId(selectedId, dontSendNotification);
                if (auto *m = choice(e->path))
                {
                    candidates.setTooltip(m->file.getFullPathName());
                    text += "\n\nSelected candidate\n" + m->file.getFullPathName();
                    if (!m->exact)
                        text +=
                            "\nFilename match only. Listen or inspect it before choosing a recovered version.";
                }
            }
        }
        else if (auto *d = selectedDevice())
        {
            detailName = d->name.isEmpty() ? d->identifier : d->name;
            detailStatus = deviceStatus(*d);
            detailColour = deviceColour(*d);
            text = slotLabel(session, *d);
            if (d->manufacturer.isNotEmpty())
                text += "\n" + d->manufacturer;
            if (d->baked)
                text += "\n\nFrozen stage: the printed audio is used for playback.";
            if (d->bypassed)
                text += "\nBypassed in this session.";
            if (d->blocksRender())
                text += "\n\nRendering needs this device. Rescan installed VST3s, retry the rack, or choose a "
                        "compatible class.";
            else if (d->availability == DeviceAvailability::native)
                text += "\n\nIncluded with Undercut.";
            else if (d->loaded)
                text += "\n\nLoaded in the current audio graph.";
            if (d->detail.isNotEmpty())
                text += "\n\n" + d->detail;
            if (d->classId.isNotEmpty())
                text += "\n\nVST3 class ID\n" + d->classId;
            if (d->location.isNotEmpty())
                text += "\n\nDevice location\n" + d->location;
        }
        else
            text = onDevices ? "No device matches these filters."
                   : audit   ? "No file matches these filters."
                             : "Checking this project...";
        details.setText(text, false);
        details.setCaretPosition(0);
        candidates.setVisible(hasCandidates);
        matchMenu.setVisible(hasCandidates);
        const auto *file = selectedEntry();
        fix.setVisible(hasCandidates || (file && (file->status == pm::Status::unindexed ||
                                                  (file->current && file->status == pm::Status::missing &&
                                                   file->expectedSha256.isEmpty()))));
        updateButtons();
        resized();
        repaint(right);
    }
    void updateButtons()
    {
        auto *e = selectedEntry();
        auto *d = selectedDevice();
        const auto *match = e ? choice(e->path) : nullptr;
        int selectedExact = 0;
        if (audit)
            for (auto &x : audit->entries)
                if (x.status == pm::Status::missing)
                {
                    auto *c = choice(x.path);
                    if (c && c->exact)
                        ++selectedExact;
                }
        const bool idle = !job && !suspended, live = available();
        locate.setButtonText(onDevices ? "Scan VST3s..." : "Find folder...");
        locate.setTitle(onDevices ? "Scan installed VST3 devices" : "Find project media in folder");
        locate.setEnabled(onDevices ? bool(actions.scanDevices) && idle
                                    : live && audit && !audit->entries.empty());
        scan.setEnabled(idle);
        cancel.setVisible(bool(job));
        cancel.setEnabled(job && !job->stopped());
        bulk.setVisible(!onDevices && selectedExact > 1 && !job);
        bulk.setEnabled(live);
        bulk.setButtonText("Restore " + String(selectedExact) + " files");
        if (onDevices)
        {
            const bool external = d && d->availability != DeviceAvailability::native;
            listen.setButtonText("Choose VST3...");
            listen.glyph = ui::Icon::plug;
            listen.setTitle("Choose replacement VST3");
            listen.setTooltip("Review compatible VST3 classes for this saved device slot.");
            listen.setEnabled(idle && external && actions.chooseDevice);
            show.setButtonText("Retry devices");
            show.glyph = ui::Icon::none;
            show.setTitle("Retry project devices");
            show.setTooltip("Retry unavailable devices in the current project.");
            show.setEnabled(idle && bool(actions.retryDevices) &&
                            std::any_of(devices.begin(), devices.end(), [](auto &x) { return deviceIssue(x); }));
        }
        else
        {
            const bool present = e && e->status != pm::Status::unsafe && e->status != pm::Status::missing;
            listen.setButtonText(audition.active() ? "Stop" : "Listen");
            listen.glyph = audition.active() ? ui::Icon::stop : ui::Icon::play;
            listen.setTitle("Audition selected project media");
            listen.setTooltip("Audition this file through the monitor output.");
            listen.setEnabled(audition.active() ||
                              (live && present && mediaWork::audioFile(e->path) && bool(actions.beginAudition)));
            show.setButtonText("Show file");
            show.glyph = ui::Icon::folder;
            show.setTitle("Reveal selected project media");
            show.setTooltip("Show the currently collected file in its folder.");
            show.setEnabled(live && present);
        }
        show.repaint();
        listen.repaint();
        candidates.setEnabled(live);
        bool verified = match && match->exact;
        bool legacy = e && e->status == pm::Status::missing && e->expectedSha256.isEmpty() && e->current;
        bool enroll = e && e->status == pm::Status::unindexed;
        const auto text = enroll   ? "Record checksums"
                          : legacy ? (match ? "Recover version" : "Choose substitute...")
                                   : "Restore file";
        fix.setButtonText(text);
        fix.setTitle(enroll   ? "Record project file checksums"
                     : legacy ? (match ? "Save recovered media version" : "Choose legacy media substitute")
                              : "Restore selected project media");
        fix.primary = true;
        fix.setEnabled(live && e && (enroll || legacy || (e->status == pm::Status::missing && verified)));
        fix.setTooltip(enroll   ? "Record checksums for eligible files in this project."
                       : legacy ? "Save the selected substitute in a separate working version."
                                : "Copy this verified file into its missing original project path.");
        matchMenu.setEnabled(live && match);
        projectMenu.setEnabled(idle);
        active(listen, !onDevices && audition.active());
        repaint(bottom);
    }
    int getNumRows() override { return int(filtered.size()); }
    const Row *rowAt(int n) const
    {
        return isPositiveAndBelow(n, int(filtered.size())) ? &rows()[size_t(filtered[size_t(n)])] : nullptr;
    }
    String getNameForRow(int n) override
    {
        if (auto *r = rowAt(n))
            return r->name + ", " + r->badge + ", " + r->subtitle;
        return {};
    }
    String getTooltipForRow(int n) override
    {
        if (auto *r = rowAt(n))
            return r->key + dot + r->badge;
        return {};
    }
    void paintListBoxItem(int n, Graphics &g, int w, int h, bool chosen) override
    {
        auto *r = rowAt(n);
        if (!r)
            return;
        g.fillAll(chosen ? Colour(0xff24343b) : (n % 2 ? Colour(0xff151e25) : base));
        if (chosen)
        {
            g.setColour(r->colour);
            g.fillRect(0, 0, 3, h);
        }
        auto badgeWidth =
            jmin(w / 3, jmax(62, GlyphArrangement::getStringWidthInt(brand::font(11.5f, true), r->badge) + 15));
        ui::icon(g, r->icon, {9.f, float(h / 2 - 9), 18.f, 18.f}, chosen ? mint : dim);
        draw(g, r->name, {35, 4, w - 43 - badgeWidth, 21}, 14.f, ink, true);
        draw(g, r->subtitle.isEmpty() ? r->category : r->subtitle, {35, 24, w - 43 - badgeWidth, 17}, 11.3f, dim);
        g.setColour(r->colour);
        g.fillEllipse(float(w - badgeWidth), float(h / 2 - 2), 4.f, 4.f);
        draw(g, r->badge, {w - badgeWidth + 9, 2, badgeWidth - 10, h - 4}, 11.6f, r->colour, true);
        g.setColour(edge.withAlpha(.5f));
        g.drawHorizontalLine(h - 1, 0.f, float(w));
    }
    void selectedRowsChanged(int) override
    {
        if (updating)
            return;
        stopAudition();
        if (auto *r = selectedRow())
            selection = r->key;
        updateDetail();
    }
    void listBoxItemDoubleClicked(int, const MouseEvent &) override
    {
        if (onDevices)
        {
            if (listen.isEnabled())
                listen.onClick();
        }
        else if (listen.isEnabled())
            listen.onClick();
    }
    void returnKeyPressed(int row) override
    {
        if (row >= 0 && listen.isEnabled())
            listen.onClick();
    }
    void chooseFolders()
    {
        if (!available())
            return;
        chooser = std::make_unique<FileChooser>("Find project media in selected folders", session.folder);
        const auto project = sessionFile(session);
        auto safe = SafePointer<Panel>(this);
        chooser->launchAsync(FileBrowserComponent::openMode | FileBrowserComponent::canSelectDirectories |
                                 FileBrowserComponent::canSelectMultipleItems,
                             [safe, project](const FileChooser &dialog)
                             {
                                 if (!safe || safe->suspended || sessionFile(safe->session) != project)
                                     return;
                                 std::vector<File> chosen;
                                 for (auto &f : dialog.getResults())
                                     if (f.isDirectory())
                                         chosen.push_back(f);
                                 if (!chosen.empty())
                                     safe->startSearch(std::move(chosen));
                             });
    }
    void startSearch(std::vector<File> dirs)
    {
        if (!available() || dirs.empty())
            return;
        const bool any =
            std::any_of(audit->entries.begin(), audit->entries.end(), [](auto &e)
                        { return e.status == pm::Status::missing || e.status == pm::Status::changed; });
        if (!any)
        {
            message("There are no missing or changed files in this scan.");
            return;
        }
        stopAudition();
        auto saved = audit;
        auto j = start(mediaWork::Task::search);
        j->searchRoots = std::move(dirs);
        mediaWork::submit(j,
                          [saved](auto &work)
                          {
                              work.result = pm::search(*saved, work.searchRoots, work.matches,
                                                       mediaWork::stop(work), mediaWork::meter(work));
                          });
    }
    void acceptMatches(std::vector<pm::Match> items)
    {
        found.clear();
        choices.clear();
        for (auto &m : items)
            found[m.path].push_back(std::move(m));
        for (auto &group : found)
        {
            std::stable_sort(group.second.begin(), group.second.end(),
                             [](const auto &a, const auto &b)
                             {
                                 if (a.exact != b.exact)
                                     return a.exact;
                                 return a.file.getFullPathName().compareNatural(b.file.getFullPathName()) < 0;
                             });
            auto n = std::count_if(group.second.begin(), group.second.end(), [](auto &m) { return m.exact; });
            if (n == 1)
                choices[group.first] = group.second.front().file.getFullPathName();
        }
    }
    void pruneMatches()
    {
        if (!audit)
            return;
        std::map<String, const pm::Entry *> missing;
        for (auto &e : audit->entries)
            if (e.status == pm::Status::missing || e.status == pm::Status::changed)
                missing.emplace(e.path, &e);
        for (auto it = found.begin(); it != found.end();)
        {
            auto e = missing.find(it->first);
            if (e == missing.end())
            {
                choices.erase(it->first);
                it = found.erase(it);
                continue;
            }
            auto &options = it->second;
            options.erase(std::remove_if(options.begin(), options.end(), [&](auto &m)
                                         { return m.exact && m.sha256 != e->second->expectedSha256; }),
                          options.end());
            if (options.empty())
            {
                choices.erase(it->first);
                it = found.erase(it);
            }
            else
                ++it;
        }
    }
    void restore(bool all)
    {
        if (!available())
            return;
        std::vector<pm::Match> chosen;
        for (auto &e : audit->entries)
            if (e.status == pm::Status::missing && (all || e.path == selection))
                if (auto *m = choice(e.path); m && m->exact)
                    chosen.push_back(*m);
        if (chosen.empty())
            return;
        stopAudition();
        auto saved = audit;
        auto j = start(mediaWork::Task::restore);
        mediaWork::submit(j,
                          [saved, chosen = std::move(chosen)](auto &work)
                          {
                              work.result = pm::restoreExact(*saved, chosen, work.restored, mediaWork::stop(work),
                                                             mediaWork::meter(work));
                          });
    }
    void recoverVersion()
    {
        auto *e = selectedEntry();
        if (!available() || !e || e->status != pm::Status::missing || !e->expectedSha256.isEmpty() || !e->current)
            return;
        auto *m = choice(e->path);
        if (!m)
            return;
        startLegacy(*e, m->file);
    }
    void startLegacy(pm::Entry entry, File file)
    {
        if (!available())
            return;
        stopAudition();
        auto s = mediaSnapshot(session);
        auto j = start(mediaWork::Task::legacy);
        mediaWork::submit(j,
                          [s, entry = std::move(entry), file](auto &work)
                          {
                              Session newVersion;
                              work.result = pm::recoverLegacy(*s, entry, file, newVersion, mediaWork::stop(work),
                                                              mediaWork::meter(work));
                              if (work.result.wasOk())
                                  work.file = sessionFile(newVersion);
                          });
    }
    void chooseSubstitute()
    {
        auto *e = selectedEntry();
        if (!available() || !e || !e->current || e->expectedSha256.isNotEmpty() ||
            e->status != pm::Status::missing)
            return;
        auto saved = *e;
        auto project = sessionFile(session);
        auto rev = revision();
        auto safe = SafePointer<Panel>(this);
        chooser =
            std::make_unique<FileChooser>("Choose a substitute for a new recovered version", session.folder);
        chooser->launchAsync(
            FileBrowserComponent::openMode | FileBrowserComponent::canSelectFiles,
            [safe, saved, project, rev](const FileChooser &fc)
            {
                if (!safe || !safe->available() || sessionFile(safe->session) != project ||
                    safe->revision() != rev || fc.getResult() == File{})
                    return;
                // An unverified substitution is deliberately reviewed before publishing any file or manifest.
                auto chosen = fc.getResult();
                auto &options = safe->found[saved.path];
                if (std::none_of(options.begin(), options.end(), [&](auto &m) { return m.file == chosen; }))
                    options.push_back({saved.path, chosen, {}, -1, false});
                safe->explicitFiles.insert(chosen.getFullPathName());
                safe->choices[saved.path] = chosen.getFullPathName();
                safe->selection = saved.path;
                safe->applyFilters();
                safe->message("Review the substitute, then choose Recover version to create a separate session.");
            });
    }
    void recordIndex()
    {
        if (!available())
            return;
        auto snap = mediaSnapshot(session);
        auto a = audit;
        auto j = start(mediaWork::Task::index);
        mediaWork::submit(j, [snap, a](auto &w)
                          { w.result = pm::writeIndex(*snap, *a, mediaWork::stop(w), mediaWork::meter(w)); });
    }
    void report()
    {
        if (!available())
            return;
        auto a = audit;
        const auto actual = devices;
        StringArray where;
        for (auto &d : actual)
            where.add(slotLabel(session, d));
        auto project = sessionFile(session);
        auto name = session.name;
        auto rev = revision();
        auto suggested = session.folder.getNonexistentChildFile("Project media report", ".json");
        chooser = std::make_unique<FileChooser>("Save project media report", suggested, "*.json");
        auto safe = SafePointer<Panel>(this);
        chooser->launchAsync(FileBrowserComponent::saveMode | FileBrowserComponent::canSelectFiles,
                             [safe, a, actual, where, project, name, rev](const FileChooser &f)
                             {
                                 if (!safe || !safe->available() || sessionFile(safe->session) != project ||
                                     safe->revision() != rev || f.getResult() == File{})
                                     return;
                                 auto target = f.getResult().withFileExtension("json");
                                 auto j = safe->start(mediaWork::Task::report);
                                 j->file = target;
                                 mediaWork::submit(
                                     j, [a, actual, where, name, target](auto &work)
                                     { work.result = writeReport(*a, actual, where, name, target, work); });
                             });
    }
    void openFile(bool selectedMatch, bool play)
    {
        auto *e = selectedEntry();
        if (!available() || !e)
            return;
        File file;
        std::vector<File> allowed;
        if (selectedMatch)
        {
            auto *m = choice(e->path);
            if (!m)
                return;
            file = m->file;
            allowed = roots;
            if (explicitFiles.count(file.getFullPathName()))
                allowed.push_back(file.getParentDirectory());
        }
        else
        {
            if (e->status == pm::Status::unsafe || e->status == pm::Status::missing || !pm::portablePath(e->path))
                return;
            file = session.folder.getChildFile(e->path);
            allowed.push_back(session.folder);
        }
        if (play && !mediaWork::audioFile(file.getFileName()))
            return;
        double rate = 0.;
        if (play)
        {
            auto *d = hardware.getCurrentAudioDevice();
            if (!d || d->getActiveOutputChannels().isZero())
            {
                message("Choose an audio output in Settings to audition this file.");
                return;
            }
            rate = d->getCurrentSampleRate();
        }
        stopAudition();
        auto j = start(play ? mediaWork::Task::audio : mediaWork::Task::reveal);
        j->targetPath = e->path;
        j->candidate = selectedMatch;
        mediaWork::submit(j,
                          [allowed = std::move(allowed), file, play, rate](auto &work)
                          {
                              for (auto &root : allowed)
                              {
                                  work.file = mediaWork::containedFile(root, file);
                                  if (work.file != File{})
                                      break;
                              }
                              if (work.file == File{})
                              {
                                  work.result = Result::fail(
                                      "The file is unavailable in the selected folder. Refresh the scan.");
                                  return;
                              }
                              if (play)
                                  work.result = mediaWork::prepareAudio(work, work.file, rate);
                          });
    }
    void candidateActions()
    {
        const auto *e = selectedEntry();
        if (!available() || !e)
            return;
        auto *m = choice(e->path);
        if (!m)
            return;
        PopupMenu menu;
        menu.addSectionHeader(m->file.getFileName());
        menu.addItem(1, "Audition candidate",
                     mediaWork::audioFile(m->file.getFileName()) && bool(actions.beginAudition));
        menu.addItem(2, "Show candidate in folder");
        const auto id = e->path, file = m->file.getFullPathName();
        auto safe = SafePointer<Panel>(this);
        menu.showMenuAsync(PopupMenu::Options().withTargetComponent(&matchMenu),
                           [safe, id, file](int n)
                           {
                               if (!safe || !safe->available() || safe->selection != id || !n)
                                   return;
                               auto *hit = safe->choice(id);
                               if (hit && hit->file.getFullPathName() == file)
                                   safe->openFile(true, n == 1);
                           });
    }
    void projectActions()
    {
        PopupMenu menu;
        menu.addItem(1, "Record file checksums", available() && audit && !audit->entries.empty());
        menu.addItem(2, "Save media report...", available());
        menu.addItem(3, "View scan notes...", audit && !audit->warnings.isEmpty());
        if (auto *e = selectedEntry();
            e && e->status == pm::Status::missing && e->expectedSha256.isEmpty() && e->current)
            menu.addItem(4, "Choose substitute for recovered version...", available());
        menu.addSeparator();
        menu.addItem(5, "Save project snapshot...", bool(actions.createSnapshot));
        menu.addItem(6, "Create portable archive...", bool(actions.createArchive));
        menu.addItem(7, "Restore portable archive...", bool(actions.restoreArchive));
        auto safe = SafePointer<Panel>(this);
        auto project = sessionFile(session);
        const auto selected = selection;
        menu.showMenuAsync(PopupMenu::Options().withTargetComponent(&projectMenu),
                           [safe, project, selected](int id)
                           {
                               if (!safe || safe->suspended || safe->job || sessionFile(safe->session) != project)
                                   return;
                               switch (id)
                               {
                               case 1:
                                   safe->recordIndex();
                                   break;
                               case 2:
                                   safe->report();
                                   break;
                               case 3:
                                   if (safe->audit)
                                       AlertWindow::showMessageBoxAsync(
                                           MessageBoxIconType::InfoIcon, "Media scan notes",
                                           safe->audit->warnings.joinIntoString("\n"));
                                   break;
                               case 4:
                                   if (safe->selection == selected)
                                       safe->chooseSubstitute();
                                   break;
                               case 5:
                                   if (safe->actions.createSnapshot)
                                       safe->actions.createSnapshot();
                                   break;
                               case 6:
                                   if (safe->actions.createArchive)
                                       safe->actions.createArchive();
                                   break;
                               case 7:
                                   if (safe->actions.restoreArchive)
                                       safe->actions.restoreArchive();
                                   break;
                               }
                           });
    }
    void finish()
    {
        auto completed = std::move(job);
        job.reset();
        progress = -1;
        const bool same = completed->manifest == sessionFile(session);
        const bool current = same && jobEpoch == epoch && completed->revision == revision();
        const bool cancelled = completed->stopped();
        const bool ok = completed->result.wasOk() && !cancelled && current;
        String outcome;
        if (ok)
            switch (completed->task)
            {
            case mediaWork::Task::audit:
            {
                audit = std::move(completed->inventory);
                fresh = true;
                if (pendingRows)
                    mediaRows = std::move(*pendingRows);
                pruneMatches();
                setupFilters();
                applyFilters();
                outcome = nextStatus.isNotEmpty()
                              ? nextStatus
                              : "Checked " + String(int(audit->entries.size())) + " project files.";
                if (!audit->warnings.isEmpty())
                    outcome += "   " + String(audit->warnings.size()) + " scan " +
                               (audit->warnings.size() == 1 ? "note" : "notes") + " in Project actions.";
                nextStatus.clear();
                break;
            }
            case mediaWork::Task::search:
            {
                roots = std::move(completed->searchRoots);
                explicitFiles.clear();
                const int n = int(completed->matches.size());
                acceptMatches(std::move(completed->matches));
                outcome = n ? String(n) + (n == 1 ? " candidate" : " candidates") +
                                  " found. Select a file to review its matches."
                            : "No matching files found in the selected folders.";
                applyFilters();
                break;
            }
            case mediaWork::Task::index:
                nextStatus = "File checksums recorded.";
                scanAgain = true;
                break;
            case mediaWork::Task::legacy:
            {
                auto file = completed->file;
                outcome = "Recovered version saved as " + file.getFileName() + ".";
                if (!suspended && actions.openRecovered)
                {
                    auto open = actions.openRecovered;
                    message(outcome);
                    updateButtons();
                    resized();
                    open(file);
                    return;
                }
                break;
            }
            case mediaWork::Task::report:
                outcome = "Report saved as " + completed->file.getFileName() + ".";
                break;
            case mediaWork::Task::audio:
            {
                if (!suspended && selection == completed->targetPath && actions.beginAudition)
                {
                    // The host can stop all old audio previews during beginAudition().
                    // The newly prepared deck still belongs to this completed job.
                    if (actions.beginAudition() && audition.start(std::move(completed->deck)))
                    {
                        playingName = completed->file.getFileName();
                        outcome = "Listening to " + playingName;
                    }
                    else
                        outcome = "The audition could not start on the current output.";
                }
                break;
            }
            case mediaWork::Task::reveal:
                if (!suspended && selection == completed->targetPath)
                    completed->file.revealToUser();
                break;
            case mediaWork::Task::restore:
                break;
            }
        if (!ok && current)
            outcome = cancelled ? "Media operation canceled." : completed->result.getErrorMessage();
        if (completed->task == mediaWork::Task::restore && same && !completed->restored.isEmpty())
        {
            auto n = completed->restored.size();
            nextStatus = "Restored " + String(n) + (n == 1 ? " original file." : " original files.");
            if (!ok && outcome.isNotEmpty())
                nextStatus += " " + outcome;
            scanAgain = !suspended;
            auto safe = SafePointer<Panel>(this);
            if (actions.repaired)
                actions.repaired();
            if (!safe)
                return;
        }
        else if (completed->task == mediaWork::Task::restore && ok)
            outcome = "No files were restored.";
        if (!outcome.isEmpty() && !suspended)
            message(outcome);
        if (!current && !suspended)
            scanAgain = true;
        mediaWork::retire(std::move(completed->deck));
        if (scanAgain && !suspended && (!refreshAt || int32(Time::getMillisecondCounter() - refreshAt) >= 0))
        {
            scanAgain = false;
            refreshAt = 0;
            requestScan();
            return;
        }
        updateButtons();
        resized();
        repaint();
    }
    void timerCallback() override
    {
        auto now = Time::getMillisecondCounter();
        if (!suspended &&
            (revision() != observed || (sessionFile(session) != viewManifest && !refreshAt && !scanAgain)))
            invalidate();
        if (job && job->done.load(std::memory_order_acquire))
        {
            finish();
            return;
        }
        if (job)
        {
            auto p = job->readProgress();
            progress = p.total > 0 ? jlimit(0., 1., double(p.completed) / double(p.total)) : -1.;
            if (!job->stopped() && !suspended)
            {
                auto text = taskText(job->task);
                if (p.total > 0)
                    text += "   " + String(roundToInt(progress * 100)) + "%";
                if (p.text.isNotEmpty())
                    text += dot + p.text;
                if (text != status)
                    message(text);
            }
            repaint(bottom);
        }
        if (refreshAt && !job && !suspended && int32(now - refreshAt) >= 0)
        {
            refreshAt = 0;
            scanAgain = false;
            requestScan();
            return;
        }
        if (filterAt && int32(now - filterAt) >= 0)
        {
            filterAt = 0;
            applyFilters();
        }
        if (audition.ended())
        {
            stopAudition();
            message("Audition finished.");
        }
        else if (audition.active())
        {
            auto text = "Listening to " + playingName + dot + String(audition.position(), 1) + " s";
            if (text != status)
                message(text);
        }
    }
    void resized() override
    {
        const int w = getWidth(), h = getHeight(), pad = w < 810 ? 12 : 18;
        projectMenu.setBounds(w - pad - 143, 15, 143, 29);
        scan.setBounds(projectMenu.getX() - 77, 15, 71, 29);
        pathLabel.setBounds(pad + 35, 36, jmax(10, scan.getX() - pad - 44), 18);
        mediaTab.setBounds(pad, 68, 94, 27);
        deviceTab.setBounds(pad + 100, 68, 103, 27);
        summary.setBounds(deviceTab.getRight() + 8, 68, w - pad - deviceTab.getRight() - 8, 27);
        auto tool = Rectangle<int>(pad, 106, w - 2 * pad, 28);
        locate.setBounds(tool.removeFromRight(w < 800 ? 102 : 123));
        tool.removeFromRight(6);
        filter.setBounds(tool.removeFromRight(w < 800 ? 122 : 152));
        tool.removeFromRight(6);
        role.setBounds(tool.removeFromRight(w < 800 ? 113 : 155));
        tool.removeFromRight(6);
        search.setBounds(tool);
        bottom = {pad, h - 39, w - 2 * pad, 36};
        cancel.setBounds(bottom.getRight() - 68, bottom.getY() + 5, 68, 26);
        bulk.setBounds(bottom.getRight() - 144, bottom.getY() + 5, 144, 26);
        int trailing = cancel.isVisible() ? 75 : bulk.isVisible() ? 149 : 0;
        footer.setBounds(bottom.getX(), bottom.getY() + 3, bottom.getWidth() - trailing, 29);
        body = {pad, 145, w - 2 * pad, jmax(75, bottom.getY() - 153)};
        const int split = jlimit(295, 520, roundToInt(body.getWidth() * .51));
        left = body.withWidth(split);
        right = body.withLeft(left.getRight() + 10);
        tableHead = left.withHeight(27);
        list.setBounds(left.withTrimmedTop(28).reduced(1, 0).withTrimmedBottom(1));
        detailHead = right.reduced(12, 0).withHeight(56);
        auto inner = right.reduced(12, 10);
        inner.removeFromTop(50);
        auto &area = inner;
        const bool pick = candidates.isVisible();
        if (pick)
        {
            auto actionsRow = area.removeFromBottom(27);
            int width = actionsRow.getWidth() / 2;
            fix.setBounds(actionsRow.removeFromRight(width));
            actionsRow.removeFromRight(5);
            matchMenu.setBounds(actionsRow);
            area.removeFromBottom(5);
            candidates.setBounds(area.removeFromBottom(25));
            matchHeading = area.removeFromBottom(18);
            area.removeFromBottom(5);
        }
        if (fix.isVisible() && !pick)
        {
            fix.setBounds(area.removeFromBottom(27));
            area.removeFromBottom(5);
        }
        auto normal = area.removeFromBottom(27);
        listen.setBounds(normal.removeFromLeft(jmin(normal.getWidth() / 2, 122)));
        normal.removeFromLeft(5);
        show.setBounds(normal.removeFromLeft(jmin(normal.getWidth(), 135)));
        area.removeFromBottom(6);
        details.setBounds(area);
    }
    void paint(Graphics &g) override
    {
        g.fillAll(base);
        const int w = getWidth(), pad = w < 810 ? 12 : 18;
        ui::icon(g, ui::Icon::folder, {float(pad), 16.f, 23.f, 23.f}, mint);
        draw(g, viewName.isNotEmpty() ? viewName : session.name,
             {pad + 35, 6, jmax(45, scan.getX() - pad - 43), 30}, 22, ink, true);
        g.setColour(edge);
        g.drawHorizontalLine(58, 0, float(w));
        g.setColour(surface);
        g.fillRoundedRectangle(left.toFloat(), 6);
        g.fillRoundedRectangle(right.toFloat(), 6);
        g.setColour(edge);
        g.drawRoundedRectangle(left.toFloat().reduced(.5f), 6, 1);
        g.drawRoundedRectangle(right.toFloat().reduced(.5f), 6, 1);
        draw(g, onDevices ? "Rack devices" : "Project files", tableHead.reduced(10, 0), 12.5f, dim, true);
        mono(g, String(int(filtered.size())), tableHead.reduced(10, 0), 11.5f, dim, Justification::centredRight);
        if (filtered.empty())
            draw(g, job && job->task == mediaWork::Task::audit ? "Checking files..." : "No matching items",
                 left.reduced(9, 30), 13, dim, false, Justification::centred);
        draw(g, detailName, detailHead.withTrimmedTop(3).withHeight(27), 17.5f, ink, true);
        g.setColour(detailColour);
        g.fillEllipse(float(detailHead.getX()), float(detailHead.getY() + 38), 6, 6);
        draw(g, detailStatus, detailHead.withTrimmedLeft(12).withTrimmedTop(27).withHeight(26), 12.3f,
             detailColour, true);
        if (candidates.isVisible())
            draw(g, "Recovery candidate", matchHeading, 11, dim, true);
        g.setColour(edge);
        g.drawHorizontalLine(bottom.getY() - 1, float(pad), float(w - pad));
        if (job && progress >= 0)
        {
            g.setColour(mint);
            g.fillRect(
                Rectangle<float>(float(pad), float(bottom.getY() - 2), float(bottom.getWidth() * progress), 2.f));
        }
        if (dropping)
        {
            g.setColour(mint.withAlpha(.14f));
            g.fillRoundedRectangle(body.toFloat(), 6);
            g.setColour(mint);
            g.drawRoundedRectangle(body.toFloat().reduced(1), 6, 2);
        }
    }
    std::set<String> explicitFiles;
    String nextStatus;
    bool fresh = false;
};
ProjectMediaWindow::ProjectMediaWindow(Session &session, Component &owner, AudioDeviceManager &devices,
                                       ProjectMediaActions actions)
    : DocumentWindow("Project media", base, closeButton | maximiseButton)
{
    setUsingNativeTitleBar(true);
    panel = new Panel(session, devices, std::move(actions));
    setContentOwned(panel, true);
    setResizable(true, false);
    setResizeLimits(694, 456, 1800, 1200);
    centreAroundComponent(&owner, 986, 604);
    setVisible(true);
}
ProjectMediaWindow::~ProjectMediaWindow()
{
    if (panel)
        panel->dismiss();
}
void ProjectMediaWindow::refresh()
{
    if (panel)
        panel->requestScan();
}
void ProjectMediaWindow::projectChanged()
{
    if (panel)
        panel->invalidate();
}
void ProjectMediaWindow::stopAudition()
{
    if (panel)
        panel->stopAudition();
}
void ProjectMediaWindow::closeButtonPressed()
{
    if (panel)
        panel->dismiss();
    setVisible(false);
}
} // namespace studio
