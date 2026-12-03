#include "PadKitWindow.h"
#include "ProjectMediaWork.h"
#include "SampleWaveform.h"
#include "../Model/AutomationText.h"
#include <cmath>

namespace studio
{
namespace
{
using namespace juce;
using samplerUI::SampleWaveform;
using Frames = Range<int64>;

struct KitRow
{
    samplerConversion::PadInput input;
    std::shared_ptr<TemporaryFile> scratch;
    String error;
};
}

class PadKitWindow::Panel final : public Component, private ListBoxModel, private Timer
{
  public:
    Panel(std::vector<samplerConversion::Source> sources, AudioDeviceManager& output, SamplerSliceActions callbacks)
        : devices(output), actions(std::move(callbacks)), deck(devices), thumbnail(128, formats, cache), waveform(thumbnail)
    {
        formats.registerBasicFormats();
        for (Component* child : std::initializer_list<Component*>{&list, &kitName, &padName, &in, &out, &waveform,
            &up, &down, &remove, &listen, &viewAll, &create, &status})
            addAndMakeVisible(child);
        list.setTitle("Pad kit sources");
        list.setModel(this);
        list.setRowHeight(32);
        list.setColour(ListBox::backgroundColourId, Colour(0xff10171e));
        kitName.setTitle("Kit name");
        kitName.setText("Pad kit", false);
        padName.setTitle("Pad name");
        in.setTitle("Pad source in seconds");
        out.setTitle("Pad source out seconds");
        waveform.setTitle("Pad source waveform");
        waveform.setTooltip("Drag the waveform to select a range. Scroll to zoom, or hold Shift and scroll to pan.");
        in.onReturnKey = out.onReturnKey = padName.onReturnKey = [this] { applyFields(); };
        waveform.onSelect = [this](Frames region) {
            if (auto* row = active(); row && !busy && row->error.isEmpty())
            {
                stopAudition();
                row->input.frames = region;
                showRange(*row);
                note(String(region.getLength() / row->input.plan.rate, 3) + " seconds selected.");
            }
        };
        up.onClick = [this] { reorder(-1); };
        down.onClick = [this] { reorder(1); };
        remove.onClick = [this] { removePad(); };
        viewAll.onClick = [this] { waveform.showAll(); };
        listen.onClick = [this] { audition(); };
        create.primary = true;
        create.onClick = [this] { build(); };
        status.setFont(brand::font(13));
        status.setColour(Label::textColourId, ui::dim);
        setSize(940, 480);
        prepare(std::move(sources));
        startTimerHz(18);
    }

    ~Panel() override
    {
        stopTimer();
        list.setModel(nullptr);
        closeWork();
    }
    void stopAudition()
    {
        ++auditionId;
        deck.stop();
        waveform.setCursor(-1);
        listen.setButtonText("Hear pad");
    }
    void closeWork()
    {
        ++workId;
        if (cancel) cancel->store(true);
        stopAudition();
    }
    void paint(Graphics& g) override
    {
        g.fillAll(ui::panel);
        const auto label = [&](const Component& field, const String& name) {
            ui::eyebrow(g, name, field.getBounds().translated(0, -18).withHeight(17));
        };
        label(kitName, "KIT NAME");
        label(list, "PADS");
        label(padName, "PAD NAME");
        label(in, "IN (S)");
        label(out, "OUT (S)");
    }
    void resized() override
    {
        auto area = getLocalBounds().reduced(18, 12);
        area.removeFromTop(17);
        kitName.setBounds(area.removeFromTop(30).removeFromLeft(310));
        area.removeFromTop(27);
        auto footer = area.removeFromBottom(34);
        create.setBounds(footer.removeFromRight(162));
        status.setBounds(footer.withTrimmedRight(12));
        area.removeFromBottom(13);
        auto sidebar = area.removeFromLeft(226);
        auto order = sidebar.removeFromBottom(30);
        up.setBounds(order.removeFromLeft(63)); order.removeFromLeft(5);
        down.setBounds(order.removeFromLeft(68)); order.removeFromLeft(5);
        remove.setBounds(order);
        sidebar.removeFromBottom(7);
        list.setBounds(sidebar);
        area.removeFromLeft(15);
        auto setup = area.removeFromTop(30);
        const int nameWidth = jmax(123, setup.getWidth() - 205);
        padName.setBounds(setup.removeFromLeft(nameWidth)); setup.removeFromLeft(7);
        in.setBounds(setup.removeFromLeft(95)); setup.removeFromLeft(7);
        out.setBounds(setup);
        area.removeFromTop(8);
        auto tools = area.removeFromBottom(30);
        listen.setBounds(tools.removeFromLeft(108)); tools.removeFromLeft(6);
        viewAll.setBounds(tools.removeFromLeft(85));
        area.removeFromBottom(7);
        waveform.setBounds(area);
    }

  private:
    int getNumRows() override { return int(rows.size()); }
    void paintListBoxItem(int index, Graphics& g, int width, int height, bool activeRow) override
    {
        if (!isPositiveAndBelow(index, int(rows.size()))) return;
        const auto& row = rows[size_t(index)];
        if (activeRow) g.fillAll(Colour(0xff243c44));
        ui::label(g, String(samplerConversion::firstKitNote + index), {7, 0, 30, height}, 12.5f, ui::mint, true);
        ui::label(g, row.input.name, {40, 0, jmax(0, width - 46), height}, 13.f,
                  row.error.isEmpty() ? ui::text : ui::pink, false);
    }
    void selectedRowsChanged(int row) override
    {
        if (changingList || busy || row == selected) return;
        if (!applyFields())
        {
            changingList = true;
            list.selectRow(selected);
            changingList = false;
            return;
        }
        focusRow(row);
    }
    void timerCallback() override
    {
        if (deck.ended()) stopAudition();
        else if (const auto* row = active(); row && deck.active())
            waveform.setCursor(int64(std::llround(deck.position() * row->input.plan.rate)));
    }
    KitRow* active() { return isPositiveAndBelow(selected, int(rows.size())) ? &rows[size_t(selected)] : nullptr; }
    void note(const String& text)
    {
        status.setText(text, dontSendNotification);
        status.setTooltip(text);
    }
    void refresh()
    {
        const auto* row = active();
        const bool available = !busy && row && row->error.isEmpty();
        for (Component* child : std::initializer_list<Component*>{&padName, &in, &out, &listen, &viewAll, &waveform})
            child->setEnabled(available);
        list.setEnabled(!busy);
        kitName.setEnabled(!busy);
        up.setEnabled(!busy && selected > 0);
        down.setEnabled(!busy && row && selected + 1 < int(rows.size()));
        remove.setEnabled(!busy && row != nullptr);
        create.setEnabled(!busy && !rows.empty() &&
            std::all_of(rows.begin(), rows.end(), [](const auto& item) { return item.error.isEmpty(); }) &&
            (!actions.canCommit || actions.canCommit()));
    }
    void focusRow(int row)
    {
        stopAudition();
        selected = row;
        changingList = true;
        list.updateContent();
        if (selected >= 0) list.selectRow(selected);
        else list.deselectAllRows();
        changingList = false;
        thumbnail.clear();
        if (const auto* item = active())
        {
            padName.setText(item->input.name, false);
            waveform.setSource(item->input.plan.frames, item->input.plan.rate);
            if (item->error.isEmpty())
            {
                thumbnail.setSource(new FileInputSource(item->input.printed));
                showRange(*item);
                note(String((item->input.frames.getLength() / item->input.plan.rate), 3) + " seconds selected.");
            }
            else
            {
                in.clear();
                out.clear();
                note(item->error);
            }
        }
        else
        {
            waveform.setSource(0, 0.);
            padName.clear(); in.clear(); out.clear();
            note("There are no sounds in this kit.");
        }
        refresh();
    }
    void showRange(const KitRow& row)
    {
        const auto text = [&](int64 frame) {
            return String(frame / row.input.plan.rate, 7).trimCharactersAtEnd("0").trimCharactersAtEnd(".");
        };
        waveform.select(row.input.frames);
        in.setText(text(row.input.frames.getStart()), false);
        out.setText(text(row.input.frames.getEnd()), false);
    }
    bool applyFields()
    {
        auto* row = active();
        if (!row || row->error.isNotEmpty()) return true;
        const auto readFrame = [&](const TextEditor& input) -> std::optional<int64> {
            const auto time = automation::quantity(input.getText());
            if (!time || time->unit.isNotEmpty() || time->value < 0. ||
                time->value * row->input.plan.rate > double(row->input.plan.frames) + .499)
                return {};
            return int64(std::llround(time->value * row->input.plan.rate));
        };
        const auto first = readFrame(in), last = readFrame(out);
        const auto name = padName.getText().trim();
        if (!first || !last || *last <= *first)
        {
            note("Enter an In and a later Out inside this pad's source audio.");
            return false;
        }
        if (name.isEmpty()) { note("Enter a name for the pad."); return false; }
        row->input.name = name;
        row->input.frames = {*first, *last};
        showRange(*row);
        list.repaintRow(selected);
        return true;
    }
    void removePad()
    {
        if (busy || !active()) return;
        stopAudition();
        thumbnail.clear();
        rows.erase(rows.begin() + selected);
        focusRow(jmin(selected, int(rows.size()) - 1));
    }
    void reorder(int direction)
    {
        const int next = selected + direction;
        if (busy || !active() || !isPositiveAndBelow(next, int(rows.size())) || !applyFields()) return;
        std::swap(rows[size_t(selected)], rows[size_t(next)]);
        focusRow(next);
    }
    std::uint64_t startWork(const String& message)
    {
        cancel = std::make_shared<std::atomic<bool>>(false);
        busy = true;
        refresh();
        note(message);
        return ++workId;
    }
    void prepare(std::vector<samplerConversion::Source> sources)
    {
        const auto ticket = startWork("Preparing the selected sounds...");
        mediaWork::queue().addJob([safe = SafePointer<Panel>(this), sources = std::move(sources), flag = cancel, ticket]() mutable {
            const auto stopped = [flag] { return flag->load(); };
            std::vector<KitRow> loaded;
            for (auto& source : sources)
            {
                if (stopped()) return;
                KitRow row;
                row.input.name = source.name;
                row.input.source = std::move(source);
                auto& input = row.input;
                auto result = Result::ok();
                try
                {
                    if (input.source.trackId.isEmpty())
                        result = projectMedia::resolvePath(input.source.clock.folder, input.source.clip.file, input.printed);
                    else
                    {
                        row.scratch = std::make_shared<TemporaryFile>(".wav");
                        input.printed = row.scratch->getFile();
                        result = samplerConversion::print(input.source, input.printed, stopped);
                    }
                    const auto& clip = input.source.clip;
                    if (result.wasOk() && !stopped())
                        result = samplerSlices::inspectPrinted(input.printed, ConductorMap(input.source.clock),
                            clip.beat, clip.beat + clip.length, input.plan, stopped);
                }
                catch (const std::exception&) { result = Result::fail("Could not prepare this source audio."); }
                if (result.failed()) row.error = result.getErrorMessage();
                else input.frames = {0, input.plan.frames};
                loaded.push_back(std::move(row));
            }
            MessageManager::callAsync([safe, loaded = std::move(loaded), ticket]() mutable {
                if (!safe || safe->workId != ticket) return;
                safe->rows = std::move(loaded);
                safe->busy = false;
                safe->focusRow(safe->rows.empty() ? -1 : 0);
            });
        });
    }
    void audition()
    {
        if (deck.active()) { stopAudition(); return; }
        if (busy || !applyFields()) return;
        const auto* row = active();
        auto* device = devices.getCurrentAudioDevice();
        if (!row || row->error.isNotEmpty() || !device) { note("Select a prepared pad and an audio output."); return; }
        stopAudition();
        const auto id = auditionId;
        reference::Source info;
        info.file = row->input.printed;
        info.sampleRate = row->input.plan.rate;
        info.samples = row->input.plan.frames;
        info.channels = row->input.plan.channels;
        info.bytes = info.file.getSize();
        info.modified = info.file.getLastModificationTime().toMilliseconds();
        const auto start = row->input.frames.getStart() / info.sampleRate, end = row->input.frames.getEnd() / info.sampleRate;
        auto player = std::make_shared<std::unique_ptr<reference::Player>>();
        mediaWork::queue().addJob([safe = SafePointer<Panel>(this), keep = row->scratch, info, player,
                                   rate = device->getCurrentSampleRate(), start, end, id] {
            String error;
            *player = reference::Player::openEncoded(info, rate, {start, end, start, false}, error);
            MessageManager::callAsync([safe, player, error, id] {
                if (!safe || safe->auditionId != id) return;
                if (!*player) { safe->note(error); return; }
                if (safe->actions.beginAudition && !safe->actions.beginAudition()) return;
                (*player)->setMonitor(-5.f);
                if (safe->deck.start(std::move(*player))) safe->listen.setButtonText("Stop");
                else safe->note("The audio output changed.");
            });
        });
    }
    void build()
    {
        if (busy || !applyFields() || rows.empty() || !actions.snapshot || !actions.install || !actions.revision) return;
        if (actions.canCommit && !actions.canCommit()) { note("Finish the current recording, export or edit first."); return; }
        const auto name = kitName.getText().trim();
        if (name.isEmpty()) { note("Enter a name for the kit."); return; }
        stopAudition();
        auto next = std::make_shared<Session>(actions.snapshot());
        const auto revision = actions.revision();
        const auto ticket = startWork("Collecting the selected audio and building the kit...");
        mediaWork::queue().addJob([safe = SafePointer<Panel>(this), next, prepared = rows, name, ticket, revision, flag = cancel] {
            int first = -1;
            File collection;
            auto result = Result::ok();
            try
            {
                std::vector<samplerConversion::PadInput> inputs;
                for (const auto& row : prepared) inputs.push_back(row.input);
                result = samplerConversion::insertPadKit(*next, name, inputs, first, collection, [flag] { return flag->load(); });
            }
            catch (const std::exception&) { result = Result::fail("Could not build the pad kit."); }
            MessageManager::callAsync([safe, next, first, revision, ticket, result] {
                if (!safe || safe->workId != ticket) return;
                safe->busy = false;
                safe->refresh();
                if (result.failed()) { safe->note(result.getErrorMessage()); return; }
                if (safe->actions.revision() != revision || (safe->actions.canCommit && !safe->actions.canCommit()))
                {
                    safe->note("The project changed. Review the sources again before applying the kit.");
                    return;
                }
                safe->actions.install(std::move(*next), first);
            });
        });
    }

    AudioDeviceManager& devices;
    SamplerSliceActions actions;
    mediaWork::Audition deck;
    std::vector<KitRow> rows;
    std::shared_ptr<std::atomic<bool>> cancel;
    AudioFormatManager formats;
    AudioThumbnailCache cache{4};
    AudioThumbnail thumbnail;
    SampleWaveform waveform;
    ListBox list;
    TextEditor kitName, padName, in, out;
    ui::Button up{"Move up"}, down{"Move down"}, remove{"Remove"}, listen{"Hear pad"}, viewAll{"Full view"};
    ui::Button create{"Create pad kit", ui::Icon::add};
    Label status;
    bool changingList = false, busy = false;
    int selected = -1;
    std::uint64_t workId = 0, auditionId = 0;
};

PadKitWindow::PadKitWindow(std::vector<samplerConversion::Source> sources, juce::AudioDeviceManager& devices,
                           juce::Component& owner, SamplerSliceActions actions)
    : DocumentWindow("Build Meridian pad kit", ui::panel, closeButton | maximiseButton)
{
    setUsingNativeTitleBar(true);
    panel = new Panel(std::move(sources), devices, std::move(actions));
    setContentOwned(panel, true);
    setResizable(true, false);
    setResizeLimits(780, 348, 1800, 1100);
    centreAroundComponent(&owner, 940, 480);
    setVisible(true);
}
PadKitWindow::~PadKitWindow() { panel->closeWork(); }
void PadKitWindow::stopAudition() { panel->stopAudition(); }
void PadKitWindow::closeButtonPressed()
{
    panel->closeWork();
    setVisible(false);
}
} // namespace studio
