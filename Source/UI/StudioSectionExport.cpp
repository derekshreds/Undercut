#include "Studio.h"
#include "../Engine/MasterDelivery.h"
#include "../Engine/SectionPrint.h"
#include "../Model/MidiFiles.h"
#include "../Model/PublishFile.h"
#include "../Model/SectionMarkers.h"
#include "../Model/Timeline.h"

namespace studio
{
using namespace juce;

namespace
{
std::array<Rectangle<int>, 7> deliveryColumns(Rectangle<int> inner)
{
    auto remove = inner.removeFromRight(34);
    auto dither = inner.removeFromRight(78);
    auto depth = inner.removeFromRight(122);
    auto reduction = inner.removeFromRight(104);
    auto ceiling = inner.removeFromRight(96);
    auto target = inner.removeFromRight(96);
    return {inner, target, ceiling, reduction, depth, dither, remove};
}

class MasterVariantRow final : public Component
{
public:
    MasterVariantRow(const String &label, int bits, double lufs)
    {
        for (auto *item : std::initializer_list<Component *>{&name, &target, &ceiling, &reduction, &depth, &dither, &remove})
            addAndMakeVisible(item);
        name.setTitle("Master variant name");
        name.setText(label);
        target.setTitle("Integrated loudness target in LUFS");
        target.setText(String(lufs));
        ceiling.setTitle("True-peak ceiling in dBTP");
        ceiling.setText("-1");
        reduction.setTitle("Maximum Beacon peak reduction in dB");
        reduction.setText("0");
        reduction.setTooltip("0 preserves dynamics. Allow up to 6 dB of peak reduction when the ceiling limits loudness.");
        depth.setTitle("Master variant bit depth");
        depth.addItem("16-bit PCM", 16);
        depth.addItem("24-bit PCM", 24);
        depth.addItem("32-bit float", 32);
        depth.setSelectedId(bits);
        dither.setTitle("Dither master variant");
        dither.setToggleState(true, dontSendNotification);
        dither.setEnabled(bits != 32);
        depth.onChange = [this] { dither.setEnabled(depth.getSelectedId() != 32); };
        remove.setTitle("Remove master variant");
        remove.setTooltip("Remove this variant from the export.");
    }
    Result read(masterDelivery::Variant &variant) const
    {
        variant.name = name.getText().trim();
        return masterDelivery::readSettings(target.getText(), ceiling.getText(), depth.getSelectedId(),
                                             dither.getToggleState(), variant.settings, reduction.getText());
    }
    void resized() override
    {
        const auto boxes = deliveryColumns(getLocalBounds());
        std::array<Component *, 7> fields{&name, &target, &ceiling, &reduction, &depth, &dither, &remove};
        for (size_t i = 0; i < fields.size(); ++i)
            fields[i]->setBounds(boxes[i].reduced(3, 4));
    }
    ui::Button remove{"", ui::Icon::trash};

private:
    TextEditor name, target, ceiling, reduction;
    ComboBox depth;
    ToggleButton dither{"TPDF"};
};

class MasterVariantsPanel final : public Component
{
public:
    using Write = std::function<Result(std::vector<masterDelivery::Variant>)>;
    MasterVariantsPanel(int rate, int bits, Write handler) : defaultDepth(bits), write(std::move(handler))
    {
        setOpaque(true);
        setTitle("Master variants");
        viewport.setViewedComponent(&list, false);
        viewport.setScrollBarsShown(true, false);
        for (auto *item : std::initializer_list<Component *>{&viewport, &status, &add, &render, &cancel}) addAndMakeVisible(item);
        status.setColour(Label::textColourId, ui::dim);
        status.setFont(brand::font(12.5f));
        rateText = String(rate / 1000., 1) + " kHz   /   One source render";
        add.onClick = [this] { append("Variant " + String(++lastNumber), -14.); };
        cancel.onClick = [this] { close(); };
        render.primary = true;
        render.onClick = [this]
        {
            std::vector<masterDelivery::Variant> profiles;
            for (const auto &row : rows)
            {
                masterDelivery::Variant entry;
                if (auto result = row->read(entry); result.failed())
                {
                    status.setText(result.getErrorMessage(), dontSendNotification);
                    return;
                }
                profiles.push_back(std::move(entry));
            }
            if (auto result = masterDelivery::validateVariants(profiles); result.failed())
            {
                status.setText(result.getErrorMessage(), dontSendNotification);
                return;
            }
            if (auto result = write(std::move(profiles)); result.failed())
                status.setText(result.getErrorMessage(), dontSendNotification);
            else close();
        };
        append("Listening", -14.);
        append("Full dynamics", -18.);
        append("Reference", -12.);
        setSize(770, 275);
    }
    void resized() override
    {
        viewport.setBounds(16, 65, getWidth() - 32, getHeight() - 123);
        auto footer = getLocalBounds().reduced(16, 12).removeFromBottom(33);
        render.setBounds(footer.removeFromRight(122));
        footer.removeFromRight(6);
        cancel.setBounds(footer.removeFromRight(72));
        add.setBounds(footer.removeFromLeft(103));
        status.setBounds(footer.reduced(7, 0));
        resizeRows();
    }
    void paint(Graphics &g) override
    {
        g.fillAll(ui::bg);
        ui::label(g, rateText, {17, 10, getWidth() - 34, 23}, 14, ui::text, true);
        constexpr const char *captions[]{"File name", "Target LUFS", "Ceiling dBTP", "Max cut dB", "WAV depth", "Dither"};
        const auto columns = deliveryColumns({viewport.getX(), 42, list.getWidth(), 21});
        for (size_t i = 0; i < std::size(captions); ++i)
            ui::label(g, captions[i], columns[i].reduced(4, 0), 12, ui::dim, true);
    }

private:
    void append(const String &name, double lufs)
    {
        if (rows.size() >= 8) return;
        auto row = std::make_unique<MasterVariantRow>(name, defaultDepth, lufs);
        row->remove.onClick = [this, item = row.get()]
        {
            MessageManager::callAsync([safe = SafePointer<MasterVariantsPanel>(this), item]
            {
                if (!safe || safe->rows.size() <= 1) return;
                const auto match = std::find_if(safe->rows.begin(), safe->rows.end(), [&](const auto &row) { return row.get() == item; });
                if (match != safe->rows.end()) safe->rows.erase(match);
                safe->resizeRows();
            });
        };
        list.addAndMakeVisible(*row);
        rows.push_back(std::move(row));
        resizeRows();
    }
    void resizeRows()
    {
        const int height = int(rows.size()) * 35;
        list.setSize(std::max(0, viewport.getWidth() - viewport.getScrollBarThickness()), height);
        for (int i = 0; i < int(rows.size()); ++i)
        {
            rows[size_t(i)]->setBounds(0, i * 35, list.getWidth(), 35);
            rows[size_t(i)]->remove.setEnabled(rows.size() > 1);
        }
        add.setEnabled(rows.size() < 8);
        repaint();
    }
    void close()
    {
        if (auto *dialog = findParentComponentOfClass<DialogWindow>()) dialog->exitModalState(0);
    }
    int defaultDepth, lastNumber = 3;
    Write write;
    String rateText;
    Component list;
    Viewport viewport;
    std::vector<std::unique_ptr<MasterVariantRow>> rows;
    Label status;
    ui::Button add{"Add variant", ui::Icon::add}, render{"Export set"}, cancel{"Cancel"};
};
}

void Studio::exportArrangementMidi(bool loopRange)
{
    if(recording || exporting)return;
    const auto dir=session.folder.getChildFile("Stems");
    if(auto r=dir.createDirectory();r.failed()){showProblem(r.getErrorMessage());return;}
    const auto path=dir.getNonexistentChildFile(sectionMarkers::fileStem(session.name)+(loopRange?" loop score":" score"),".mid");
    if(auto r=exportMidiArrangement(session,path,timeline::bounds(session,loopRange));r.failed())showProblem(r.getErrorMessage());
    else {notify("Exported "+path.getFileName());path.revealToUser();}
}
void Studio::exportSections()
{
    if (recording || exporting) return;
    const auto parent=session.folder.getChildFile("Mixdowns");
    const auto destination=parent.getNonexistentChildFile(sectionMarkers::fileStem(session.name)+" sections",{});
    auto batch=std::make_shared<sectionPrint::Batch>();
    if (auto r=batch->begin(session,false,destination);r.failed()) {showProblem(r.getErrorMessage());return;}
    Session source=session;
    engine.capturePluginState(source);
    exporting=true;
    exportButton.setEnabled(false);
    notify(String::fromUTF8("Rendering continuous master for section prints…"));
    auto complete=[safe=SafePointer<Studio>(this),destination](const String& error){
        if(!safe)return;
        safe->exporting=false;
        safe->exportButton.setEnabled(true);
        if(error.isNotEmpty())safe->showProblem(error);
        else {safe->notify("Exported "+destination.getFileName());destination.revealToUser();}
    };
    engine.exportAsync(std::move(source),batch->masterFile(),-1,[safe=SafePointer<Studio>(this),batch,complete](String error){
        if(!safe)return;
        if(error.isNotEmpty()){complete(error);return;}
        safe->notify(String::fromUTF8("Writing named section files…"));
        const bool launched=Thread::launch([batch,complete]{
            auto result=batch->finish();
            MessageManager::callAsync([complete,result]{complete(result.getErrorMessage());});
        });
        if (!launched) complete("Could not start writing the section files.");
    });
}

struct Studio::DeliveryAuditionContext
{
    std::shared_ptr<masterDelivery::AuditionSource> source;
    std::uint64_t project, edit;
    double sampleRate;
};

bool Studio::deliveryAuditionCurrent(const DeliveryAuditionContext &context) const
{
    return context.project == projectOpenRevision && context.edit == editSerial &&
           !recording && !writeDirty && !audibleConductor && !startupAudioPreparing;
}

void Studio::exportDelivery(bool loop)
{
    masterDelivery::Settings defaults;
    defaults.bits = session.renderBits;
    showDeliveryTargets(loop, defaults);
}

void Studio::showDeliveryTargets(bool loop, const masterDelivery::Settings &settings,
                                 std::shared_ptr<DeliveryAuditionContext> context,
                                 std::function<bool()> current, std::function<void(String)> completed)
{
    if (recording || exporting) return;
    const auto bits = settings.bits;
    const auto revision = projectOpenRevision;
    auto* dialog = new AlertWindow(loop ? "Loop master delivery" : "Song master delivery",
        String((context ? context->sampleRate : session.renderRate) / 1000., 1) + " kHz / " + String(bits) +
        (bits == 32 ? "-bit float" : "-bit PCM") +
        (context ? "\nAudition again from the same captured mix."
                 : "\nAudition the encoded delivery against the current master, or export it directly."),
        MessageBoxIconType::NoIcon, this);
    dialog->addTextEditor("target", String(settings.targetLufs, 2), "Integrated LUFS");
    dialog->addTextEditor("ceiling", String(settings.ceilingDbtp, 2), "True peak ceiling (dBTP)");
    dialog->addTextEditor("reduction", String(settings.maxPeakReductionDb, 2), "Max Beacon peak reduction (dB)");
    if (bits != 32)
    {
        dialog->addComboBox("dither", {"TPDF", "Off"}, "PCM dither");
        dialog->getComboBoxComponent("dither")->setSelectedId(settings.dither ? 1 : 2, dontSendNotification);
    }
    if (context) dialog->addButton("Audition", 2, KeyPress(KeyPress::returnKey));
    else
    {
        dialog->addButton("Audition", 2);
        dialog->addButton("Export", 1, KeyPress(KeyPress::returnKey));
    }
    dialog->addButton("Cancel", 0, KeyPress(KeyPress::escapeKey));
    dialog->enterModalState(true, ModalCallbackFunction::create(
        [safe = SafePointer<Studio>(this), form = SafePointer<AlertWindow>(dialog), loop, bits, revision,
         context = std::move(context), current = std::move(current), completed = std::move(completed)](int choice)
        {
            if (current && !current()) return;
            if (!choice)
            {
                if (completed) completed("Delivery settings unchanged.");
                return;
            }
            if (!safe || !form || safe->recording || safe->exporting || safe->projectOpenRevision != revision ||
                (context && !safe->deliveryAuditionCurrent(*context)))
            {
                if (completed) completed("The project changed. Start a new mastering audition.");
                return;
            }
            const auto* dither = form->getComboBoxComponent("dither");
            masterDelivery::Settings settings;
            auto parsed = masterDelivery::readSettings(form->getTextEditorContents("target"),
                form->getTextEditorContents("ceiling"), bits, dither && dither->getSelectedId() == 1, settings,
                form->getTextEditorContents("reduction"));
            if (parsed.failed())
            {
                if (completed) completed(parsed.getErrorMessage());
                else safe->showProblem(parsed.getErrorMessage());
                return;
            }
            if (choice == 2)
            {
                safe->auditionDelivery(loop, settings, context, current, completed);
                return;
            }

            auto source = safe->session;
            safe->engine.capturePluginState(source);
            const auto name = sectionMarkers::fileStem(source.name) + (loop ? " loop delivery" : " delivery");
            const auto file = source.folder.getChildFile("Mixdowns").getNonexistentChildFile(name, ".wav");
            safe->exporting = true;
            safe->exportButton.setEnabled(false);
            safe->notify("Rendering and measuring the delivery master...");
            safe->engine.exportDeliveryAsync(std::move(source), file, loop, settings,
                [safe, file, revision](String error, const masterDelivery::Receipt& receipt)
                {
                    if (!safe) return;
                    safe->exporting = false;
                    safe->exportButton.setEnabled(true);
                    if (safe->projectOpenRevision != revision) return;
                    if (error.isNotEmpty()) { safe->showProblem(error); return; }
                    safe->notify("Exported " + file.getFileName());
                    AlertWindow::showOkCancelBox(MessageBoxIconType::InfoIcon, file.getFileName(), receipt.summary(),
                        "Show audio", "Close", safe.getComponent(),
                        ModalCallbackFunction::create([file](int reveal) { if (reveal) file.revealToUser(); }));
                });
        }), true);
}

void Studio::auditionDelivery(bool loop, const masterDelivery::Settings &settings,
                              std::shared_ptr<DeliveryAuditionContext> context, std::function<bool()> current,
                              std::function<void(String)> completed)
{
    std::optional<Session> snapshot;
    if (!context)
    {
        snapshot = session;
        engine.capturePluginState(*snapshot);
        auto source = std::make_shared<masterDelivery::AuditionSource>(sectionPrint::waveCues(*snapshot, loop));
        if (auto result = source->begin(); result.failed()) { showProblem(result.getErrorMessage()); return; }
        context = std::make_shared<DeliveryAuditionContext>(
            DeliveryAuditionContext{std::move(source), projectOpenRevision, editSerial, double(snapshot->renderRate)});
        snapshot->renderBits = 32;
    }
    if (!deliveryAuditionCurrent(*context))
    {
        const String issue = "The project changed. Start a new mastering audition.";
        if (completed) completed(issue);
        else showProblem(issue);
        return;
    }
    const auto referenceRequest = savedTakeCompareRevision;
    auto audition = std::make_shared<masterDelivery::Audition>(context->source);
    auto finished = [safe = SafePointer<Studio>(this), context, audition, settings, loop, referenceRequest,
                     current, completed](String issue) {
        if (!safe) return;
        safe->exporting = false;
        safe->exportButton.setEnabled(true);
        if ((current && !current()) || safe->savedTakeCompareRevision != referenceRequest) return;
        if (!safe->deliveryAuditionCurrent(*context))
            issue = "The project changed. Start a new mastering audition.";
        if (issue.isNotEmpty())
        {
            if (completed) completed(issue);
            else safe->showProblem(issue);
            return;
        }
        const auto &receipt = audition->measurements();
        ReferenceWindow::TakeReview reference;
        reference.labels = {"Captured master", "Delivery WAV"};
        reference.readySummary = String(receipt.output.loudness.integrated, 2) + " LUFS  /  " +
            String(receipt.verifiedOutputDbtp, 2) + " dBTP  /  " + String(receipt.peakReductionDb, 2) +
            " dB peak reduction" + (receipt.peakConstrained ? "  /  Peak constrained" : "");
        ReferenceWindow::ReviewDraft action = [safe, context, audition, settings, loop](
            int side, std::function<bool()> active, std::function<void(String)> done) -> Result {
            if (!safe || !safe->deliveryAuditionCurrent(*context) || safe->exporting)
                return Result::fail("The mix changed or is busy. Start a new mastering audition.");
            if (side == 0)
            {
                safe->showDeliveryTargets(loop, settings, context, std::move(active), std::move(done));
                return Result::ok();
            }
            const auto folder = safe->session.folder.getChildFile("Mixdowns");
            if (auto result = folder.createDirectory(); result.failed()) return result;
            const auto file = folder.getNonexistentChildFile(
                sectionMarkers::fileStem(safe->session.name) + (loop ? " loop delivery" : " delivery"), ".wav");
            auto pending = std::make_shared<TemporaryFile>(file, TemporaryFile::useHiddenFile);
            if (!Thread::launch([safe, context, audition, file, pending, active = std::move(active), done = std::move(done)] {
                const auto staged = audition->stageVerifiedCopy(pending->getFile());
                MessageManager::callAsync([safe, context, file, pending, staged, active, done] {
                    if (!safe || !active()) return;
                    if (!safe->deliveryAuditionCurrent(*context))
                    { done("The project changed. Start a new mastering audition."); return; }
                    if (staged.failed()) { done(staged.getErrorMessage()); return; }
                    if (!publishNewFile(pending->getFile(), file))
                    { done("The export destination is no longer available as a new file."); return; }
                    safe->notify("Exported " + file.getFileName());
                    done("Saved " + file.getFileName() + " in Mixdowns.");
                });
            })) return Result::fail("Could not start saving the auditioned WAV.");
            return Result::ok();
        };
        if (completed) completed({});
        safe->openReference(context->source->audio(), audition->audio(), audition, false, std::move(action),
                            ReferenceWindow::CueReview::masterDelivery, std::move(reference));
        safe->notify("Delivery audition ready");
    };
    const auto encode = [context, settings, audition, finished, newSource = snapshot.has_value()](String error) {
        if (error.isNotEmpty()) { finished(error); return; }
        if (!Thread::launch([context, settings, audition, finished, newSource] {
                auto result = newSource ? context->source->seal() : Result::ok();
                if (result.wasOk()) result = audition->encode(settings);
                MessageManager::callAsync([finished, result] { finished(result.getErrorMessage()); });
            })) finished("Could not start encoding the delivery audition.");
    };
    exporting = true;
    exportButton.setEnabled(false);
    notify(snapshot ? juce::String::fromUTF8(u8"Capturing the master for delivery audition…") : juce::String::fromUTF8(u8"Encoding another delivery target…"));
    if (snapshot) engine.exportAsync(std::move(*snapshot), context->source->audio(), -1, encode, loop);
    else encode({});
}

void Studio::exportMasterVariants(bool loop)
{
    if (recording || exporting) return;
    const auto revision = projectOpenRevision;
    auto submit = [safe = SafePointer<Studio>(this), loop, revision](std::vector<masterDelivery::Variant> variants) {
        if (!safe || safe->recording || safe->exporting || safe->projectOpenRevision != revision)
            return Result::fail("Return to the original arrangement before exporting.");
        auto snapshot = safe->session;
        safe->engine.capturePluginState(snapshot);
        const auto destination = snapshot.folder.getChildFile("Mixdowns").getNonexistentChildFile(
            sectionMarkers::fileStem(snapshot.name) + (loop ? " loop masters" : " masters"), {});
        safe->exporting = true;
        safe->exportButton.setEnabled(false);
        safe->notify(juce::String::fromUTF8(u8"Rendering and checking master variants…"));
        safe->engine.exportMasterVariantsAsync(std::move(snapshot), destination, loop, std::move(variants),
            [safe, destination, revision](String error, const masterDelivery::BatchReceipt &receipt) {
                if (!safe) return;
                safe->exporting = false;
                safe->exportButton.setEnabled(true);
                if (safe->projectOpenRevision != revision) return;
                if (error.isNotEmpty()) { safe->showProblem(error); return; }
                safe->notify("Exported " + destination.getFileName());
                AlertWindow::showOkCancelBox(MessageBoxIconType::InfoIcon, destination.getFileName(), receipt.summary(),
                    "Show folder", "Close", safe.getComponent(),
                    ModalCallbackFunction::create([destination](int reveal) { if (reveal) destination.revealToUser(); }));
            });
        return Result::ok();
    };
    DialogWindow::LaunchOptions form;
    form.dialogTitle = loop ? "Loop master variants" : "Song master variants";
    form.dialogBackgroundColour = ui::bg;
    form.componentToCentreAround = this;
    form.useNativeTitleBar = true;
    form.resizable = false;
    form.content.setOwned(new MasterVariantsPanel(session.renderRate, session.renderBits, std::move(submit)));
    form.launchAsync();
}

void Studio::compareMastering(bool loop)
{
    if (recording || exporting || audibleConductor || startupAudioPreparing)
        return;
    const auto span = timeline::bounds(session, loop);
    if (conductorMap.secondsBetween(span.getStart(), span.getEnd()) + session.exportTailSeconds < .4)
    {
        showProblem("Choose at least 0.4 seconds for a mastering comparison.");
        return;
    }
    struct Preview
    {
        TemporaryFile holder{".master-comparison"};
        File folder = holder.getFile();
        bool owned = false;
        ~Preview() { if (owned) folder.deleteRecursively(); }
    };
    auto preview = std::make_shared<Preview>();
    if (auto r = preview->folder.createDirectory(); r.failed())
    {
        showProblem(r.getErrorMessage());
        return;
    }
    preview->owned = true;
    const auto pair = preview->folder.getChildFile("Master comparison");
    auto snapshot = session;
    engine.capturePluginState(snapshot);
    const auto revision = projectOpenRevision;
    exporting = true;
    exportButton.setEnabled(false);
    notify(juce::String::fromUTF8(u8"Printing pre-master and master together…"));
    engine.exportMasterComparisonAsync(std::move(snapshot), pair, loop,
        [safe = SafePointer<Studio>(this), revision, preview, pair](String error) {
            if (!safe)
                return;
            safe->exporting = false;
            safe->exportButton.setEnabled(true);
            if (safe->projectOpenRevision != revision)
                return;
            if (error.isNotEmpty())
            {
                safe->showProblem(error);
                return;
            }
            safe->openReference(pair.getChildFile("Pre-master.wav"), pair.getChildFile("Master.wav"), preview);
            safe->notify("A is the pre-master. B is the master. Compare at matched loudness.");
        });
}
}
