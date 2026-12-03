#include "ClipLevelsWindow.h"
#include "Theme.h"
#include "../Model/Conductor.h"
#include "ReportPlayback.h"
#include <array>
namespace studio
{
using namespace juce;
namespace
{
String level(float n)
{
    return std::isfinite(n) ? String(n, 2) : String::fromUTF8("—");
}
} // namespace
class ClipLevelsWindow::Body final : public Component, private Timer
{
  public:
    Body(const Session &s, int tr, int ci, AudioDeviceManager &devices, std::function<bool()> begin,
         std::function<Result(const ClipGain &)> apply)
        : snapshot(std::make_shared<Session>(s)), t(tr), c(ci), deck(devices), onBegin(std::move(begin)),
          onApply(std::move(apply))
    {
        auto &channel = s.tracks[size_t(t)];
        title = channel.clips[size_t(c)].name;
        if (title.isEmpty())
            title = channel.name;
        const auto& selectedClip=channel.clips[size_t(c)];
        const double seconds=ConductorMap(s).secondsBetween(selectedClip.beat,selectedClip.beat+selectedClip.length);
        timeInfo=String(seconds,2)+" s   /   "+String(s.renderRate*.001,1)+" kHz";
        targetDir = s.folder.getChildFile("Comparisons/Clip levels");
        method.setTitle("Clip level method");
        method.addItemList({"Match loudness", "Match true peak", "Write gain ride"}, 1);
        method.setSelectedId(1, dontSendNotification);
        reference.setTitle("Reference clip");
        reference.addItem("Entered target", 1);
        reference.setSelectedId(1, dontSendNotification);
        for (const auto &track : s.tracks)
            if (track.type == "audio" && !track.freeze)
                for (const auto &clip : track.clips)
                {
                    if (clip.id == channel.clips[size_t(c)].id)
                        continue;
                    references.emplace_back(track.id, clip.id);
                    const auto n =
                        clip.name.isEmpty() ? clip.file.fromLastOccurrenceOf("/", false, false) : clip.name;
                    reference.addItem(track.name + " / " + n + "  (" + String(clip.beat, 2) + " beats)",
                                      int(references.size()) + 1);
                }
        for (auto *b : {&method, &reference})
        {
            addAndMakeVisible(*b);
            b->onChange = [this] { invalidate(); };
        }
        const char *labels[]{"Target (LUFS)",       "Peak ceiling (dBTP)", "Upward range (dB)",
                             "Downward range (dB)", "Response (ms)",       "Activity gate (LUFS)",
                             "Ride amount (%)",     "Pause hold (ms)"};
        const double lo[]{-48, -24, 0, 0, 80, -80, 0, 0}, hi[]{-6, 0, 24, 30, 5000, -24, 100, 4000},
            initial[]{-20, -1, 6, 9, 700, -50, 85, 400};
        for (size_t i = 0; i < 8; ++i)
        {
            auto &control = sliders[i];
            control.setTitle(labels[i]);
            control.setRange(lo[i], hi[i], i == 4 || i == 7 ? 1 : .1);
            control.setSliderStyle(Slider::LinearHorizontal);
            control.setTextBoxStyle(Slider::TextBoxRight, false, 55, 23);
            control.setColour(Slider::thumbColourId,i<2?ui::mint:ui::accent);
            control.setColour(Slider::trackColourId, i < 2 ? ui::mint : ui::accent);
            control.setValue(initial[i], dontSendNotification);
            control.onValueChange = [this] { invalidate(); };
            addAndMakeVisible(control);
        }
        for (auto *b : {&preview, &applyButton, &before, &after, &history})
            addAndMakeVisible(*b);
        preview.setTitle("Measure level proposal");
        applyButton.setTitle("Apply measured clip levels");
        before.setTitle("Audition original clip levels");
        after.setTitle("Audition proposed clip levels");
        history.setTitle("Open a retained level proposal");
        preview.onClick = [this] { start({}); };
        applyButton.onClick = [this]
        {
            if (!data)
                return;
            auto r = onApply(data->proposed);
            status = r.wasOk() ? "Applied as one clip edit." : r.getErrorMessage();
            stopPlayback();
            data.reset();
            refresh();
            if (r.wasOk())
                if (auto *window = getTopLevelComponent())
                    window->setVisible(false);
        };
        before.onClick = [this] { listen(false); };
        after.onClick = [this] { listen(true); };
        history.onClick=[this]{showHistory();};
        applyButton.primary = true;
        refresh();
        setSize(640, method.getSelectedId()==3?470:350);
    }
    ~Body() override
    {
        if (cancel)
            cancel->store(true);
        worker.removeAllJobs(true, -1);
        stopPlayback();
    }
    void stopPlayback()
    {
        deck.stop();
        before.active = after.active = false;
        before.repaint();
        after.repaint();
        stopTimer();
    }
    void close()
    {
        invalidate();
        stopPlayback();
    }
    void resized() override
    {
        auto a = getLocalBounds().reduced(18, 12);
        header = a.removeFromTop(35);
        a.removeFromTop(6);
        auto modeRow = a.removeFromTop(29);
        method.setBounds(modeRow.removeFromLeft(163));
        modeRow.removeFromLeft(8);
        reference.setBounds(modeRow);
        a.removeFromTop(13);
        metrics = a.removeFromTop(85);
        a.removeFromTop(7);
        inputs = a.removeFromTop(method.getSelectedId()==3?174:45);
        const int columns=2;
        const int step=43;
        for (int i = 0; i < 8; ++i)
        {
            const auto w = inputs.getWidth() / columns;
            sliders[size_t(i)].setBounds(inputs.getX() + (i % 2) * w + 3, inputs.getY() + (i / 2) * step + 17,
                                         w - 8, step - 17);
        }
        auto action = a.removeFromBottom(32);
        applyButton.setBounds(action.removeFromRight(94));
        action.removeFromRight(6);
        preview.setBounds(action.removeFromRight(105));
        history.setBounds(action.removeFromLeft(127));
        a.removeFromBottom(5);
        note = a.removeFromBottom(32);
        auto play = a.removeFromTop(28);
        before.setBounds(play.removeFromLeft(95));
        play.removeFromLeft(6);
        after.setBounds(play.removeFromLeft(95));
    }
    void paint(Graphics &g) override
    {
        g.fillAll(ui::bg);
        ui::label(g,title,header.withTrimmedRight(160),22,ui::text,true);
        ui::label(g,timeInfo,header,12,ui::dim,false,Justification::centredRight);
        auto area = metrics;
        for (int i = 0; i < 2; ++i)
        {
            auto card = i ? area : area.removeFromLeft((metrics.getWidth() - 8) / 2);
            if (!i)
                area.removeFromLeft(8);
            g.setColour(ui::panel);
            g.fillRoundedRectangle(card.toFloat(), 7);
            card.reduce(12, 6);
            ui::label(g, i ? "Proposed" : retainedReview?"Saved before":"Current clip", card.removeFromTop(20), 13, ui::dim, true);
            const RenderReport *r = data ? (i ? &data->after : &data->before) : nullptr;
            ui::label(g, (r ? level(r->loudness.integrated) : String::fromUTF8("—")) + " LUFS",
                      card.removeFromTop(28), 20, i ? ui::mint : ui::text, true);
            ui::label(g,
                      (r ? level(jmax(r->truePeakDbTP[0], r->truePeakDbTP[1])) : String::fromUTF8("—")) +
                          " dBTP",
                      card, 12, ui::dim);
        }
        if (reference.getSelectedId() > 1)
        {
            const auto cell = sliders[0].getBounds();
            ui::label(g,
                      method.getSelectedId() == 2 ? "Reference true peak" : "Reference integrated loudness",
                      cell.translated(0, -17).withHeight(16), 12, ui::dim);
            const auto value =
                data && data->referenceTarget
                    ? String(*data->referenceTarget, 2) + (method.getSelectedId() == 2 ? " dBTP" : " LUFS")
                    : String::fromUTF8("—");
            ui::label(g, value, cell, 15, ui::mint, true);
        }
        for (auto &slider : sliders)
            if (slider.isVisible())
                ui::label(g, slider.getTitle(), slider.getBounds().translated(0, -17).withHeight(16), 12,
                          ui::dim);
        ui::label(g, status, note, 12.5f, ui::dim);
    }

  private:
    void showHistory()
    {
        const auto id=snapshot->tracks[size_t(t)].clips[size_t(c)].id,track=snapshot->tracks[size_t(t)].id;
        const auto ticket=generation;history.setEnabled(false);
        worker.addJob([safe=SafePointer<Body>(this),dir=targetDir,id,track,ticket]{
            std::vector<std::pair<File,String>> matches;
            auto folders=dir.findChildFiles(File::findDirectories,false);
            for(const auto& folder:folders)
            {
                const auto f=folder.getChildFile("Levels.json");
                if(folder.isSymbolicLink() || f.isSymbolicLink() || !f.existsAsFile())continue;
                auto doc=JSON::parse(f);if(doc["clipId"].toString()!=id || doc["trackId"].toString()!=track)continue;
                const auto desc=doc["method"].toString()+"   "+String(double(doc["effectiveTarget"]),1)+(doc["method"].toString()=="peak"?" dBTP":" LUFS");
                matches.emplace_back(f,desc+"    "+f.getLastModificationTime().toString(true,true,false,true));
            }
            std::sort(matches.begin(),matches.end(),[](const auto& a,const auto& b){return a.first.getLastModificationTime()>b.first.getLastModificationTime();});
            MessageManager::callAsync([safe,ticket,matches=std::move(matches)]{
                if(!safe || safe->generation!=ticket)return;
                safe->history.setEnabled(!safe->busy);PopupMenu menu;
                for(size_t i=0;i<matches.size();++i)menu.addItem(int(i)+1,matches[i].second);
                menu.addSeparator();menu.addItem(int(matches.size())+1,"Open a receipt...");
                menu.showMenuAsync(PopupMenu::Options().withTargetComponent(&safe->history),[safe,matches](int i){
                    if(!safe || i<=0)return;
                    if(i<=int(matches.size())){safe->start(matches[size_t(i-1)].first);return;}
                    safe->chooser=std::make_unique<FileChooser>("Open a retained Levels.json",safe->targetDir,"*.json");
                    safe->chooser->launchAsync(FileBrowserComponent::openMode|FileBrowserComponent::canSelectFiles,[safe](const FileChooser& f){
                        if(safe && f.getResult().existsAsFile())safe->start(f.getResult());});
                });
            });
        });
    }
    void invalidate()
    {
        ++generation;
        if (cancel)
            cancel->store(true);
        busy = false;
        stopPlayback();
        data.reset();
        status = "Preview to measure and audition this setting.";
        refresh();
    }
    void refresh()
    {
        const bool riding = method.getSelectedId() == 3;
        sliders[0].setRange(riding?-48.:-70.,riding?-6.:0.,.1);

        const int preferred=riding?470:350;if(getWidth()>0 && getHeight()!=preferred)setSize(getWidth(),preferred);
        sliders[1].setTitle(method.getSelectedId()==2 && reference.getSelectedId()==1?"Peak target (dBTP)":"Peak ceiling (dBTP)");
        for (size_t i = 2; i < 8; ++i)
            sliders[i].setVisible(riding);
        sliders[0].setVisible(reference.getSelectedId() == 1);
        sliders[0].setEnabled(method.getSelectedId() != 2);
        history.setEnabled(!busy);preview.setEnabled(!busy);
        applyButton.setEnabled(bool(data) && !busy);
        before.setEnabled(bool(data));
        after.setEnabled(bool(data));
        repaint();
    }
    void start(File saved)
    {
        invalidate();
        busy = true;
        status = "Measuring the isolated clip...";
        refresh();
        clipLevels::Options o;
        o.method = static_cast<clipLevels::Method>(method.getSelectedId() - 1);
        o.target = sliders[0].getValue();
        o.ceiling = sliders[1].getValue();
        o.ride.boost = sliders[2].getValue();
        o.ride.cut = sliders[3].getValue();
        o.ride.speedMs = sliders[4].getValue();
        o.ride.gate = sliders[5].getValue();
        o.ride.depth = sliders[6].getValue();
        o.ride.holdMs = sliders[7].getValue();
        int ref = reference.getSelectedId() - 2;
        if (isPositiveAndBelow(ref, int(references.size())))
        {
            o.referenceTrack = references[size_t(ref)].first;
            o.referenceClip = references[size_t(ref)].second;
        }
        const auto dest = targetDir.getChildFile(File::createLegalFileName(title).substring(0, 55) + " - " +
                                                 Uuid().toString());
        cancel = std::make_shared<std::atomic<bool>>(false);
        worker.addJob(
            [safe = SafePointer<Body>(this), origin = snapshot, t = t, c = c, o, dest, saved, token = cancel,
             ticket = generation]
            {
                auto result = std::make_shared<clipLevels::ResultData>();
                auto stop = [token] { return token->load(); };
                Result issue = Result::ok();
                if (saved == File{})
                    issue = clipLevels::plan(*origin, t, c, o, dest, *result, stop);
                else
                {
                    issue = clipLevels::restore(*origin, t, c, saved, result->proposed, stop);
                    result->folder = saved.getParentDirectory();
                    if (issue.wasOk())
                        issue =
                            analyseRender(result->folder.getChildFile("Before.wav"), result->before, stop);
                    if (issue.wasOk())
                        issue = analyseRender(result->folder.getChildFile("After.wav"), result->after, stop);
                    if (issue.wasOk())
                    {
                        const auto doc = JSON::parse(saved);
                        result->effectiveTarget = double(doc["effectiveTarget"]);
                        if (doc.hasProperty("reference"))
                            result->referenceTarget = double(
                                doc["reference"]
                                   [doc["method"].toString() == "peak" ? "truePeakDBTP" : "integratedLUFS"]);
                        result->ridePoints = int(doc["ridePoints"]);
                        result->peakConstrained = bool(doc["peakConstrained"]);
                        result->trimConstrained = bool(doc["trimConstrained"]);
                    }
                }
                MessageManager::callAsync(
                    [safe, ticket, result, issue, saved]
                    {
                        if (!safe || safe->generation != ticket)
                            return;
                        safe->busy = false;
                        if (issue.failed())
                        {
                            safe->status = issue.getErrorMessage();
                            safe->refresh();
                            return;
                        }
                        if (saved != File{})
                        {
                            auto doc = JSON::parse(saved);
                            auto method = doc["method"].toString();
                            safe->method.setSelectedId(method == "ride"   ? 3
                                                       : method == "peak" ? 2
                                                                          : 1,
                                                       dontSendNotification);
                            int r = 1;
                            for (size_t n = 0; n < safe->references.size(); ++n)
                                if (safe->references[n] == std::make_pair(doc["referenceTrack"].toString(),
                                                                          doc["referenceClip"].toString()))
                                    r = int(n) + 2;
                            safe->reference.setSelectedId(r, dontSendNotification);
                            safe->sliders[0].setValue(double(doc["targetLUFS"]), dontSendNotification);
                            safe->sliders[1].setValue(double(doc["ceilingDBTP"]), dontSendNotification);
                            if (method == "ride")
                            {
                                const char *keys[]{"boost",    "cut",    "responseMs",
                                                   "gateLUFS", "amount", "holdMs"};
                                for (int n = 0; n < 6; ++n)
                                    safe->sliders[size_t(n + 2)].setValue(double(doc["rider"][keys[n]]),
                                                                          dontSendNotification);
                            }
                        }
                        safe->retainedReview=saved!=File{};safe->data = result;
                        safe->status =
                            result->peakConstrained   ? "True-peak ceiling sets the achievable level."
                            : result->trimConstrained ? "Clip trim reached its limit."
                            : result->ridePoints ? "Editable ride: " + String(result->ridePoints) + " points."
                                                 : "Preview retained with the project.";
                        safe->refresh();
                    });
            });
    }
    void listen(bool changed)
    {
        if (!data)
            return;
        if (deck.playing())
        {
            if (changed ? after.active : before.active)
            {
                stopPlayback();
                return;
            }
            deck.select(changed ? 1 : 0);
        }
        else
        {
            stopPlayback();
            if (!onBegin())
                return;
            if (auto v = deck.startPair(data->before, data->after, changed ? 1 : 0); v.failed())
            {
                status = v.getErrorMessage();
                repaint();
                return;
            }
        }
        before.active = !changed;
        after.active = changed;
        before.repaint();
        after.repaint();
        startTimerHz(20);
    }
    void timerCallback() override
    {
        if (!deck.playing())
            stopPlayback();
    }
    std::shared_ptr<Session> snapshot;
    int t, c;
    ReportPlayback deck;
    std::function<bool()> onBegin;
    std::function<Result(const ClipGain &)> onApply;
    std::shared_ptr<clipLevels::ResultData> data;
    std::unique_ptr<FileChooser> chooser;
    std::shared_ptr<std::atomic<bool>> cancel;
    ThreadPool worker{1};
    String title,timeInfo, status = "Preview to measure and audition this setting.";
    File targetDir;
    std::vector<std::pair<String, String>> references;
    std::array<Slider, 8> sliders;
    ComboBox method, reference;
    ui::Button preview{"Preview", ui::Icon::wave}, applyButton{"Apply"}, before{"Before", ui::Icon::play},
        after{"After", ui::Icon::play}, history{"Saved previews", ui::Icon::folder};
    Rectangle<int> header, metrics, inputs, note;
    int generation = 0;
    bool busy = false,retainedReview=false;
};
ClipLevelsWindow::ClipLevelsWindow(const Session &s, int t, int c, AudioDeviceManager &d, Component &owner,
                                   std::function<bool()> begin, std::function<Result(const ClipGain &)> apply)
    : DocumentWindow("Clip levels", ui::panel, closeButton)
{
    setUsingNativeTitleBar(true);
    panel = new Body(s, t, c, d, std::move(begin), std::move(apply));
    setContentOwned(panel, true);
    centreAroundComponent(&owner,getWidth(),getHeight());
    setVisible(true);
}
void ClipLevelsWindow::stopAudition()
{
    if (panel)
        panel->stopPlayback();
}
void ClipLevelsWindow::closeButtonPressed()
{
    if (panel)
        panel->close();
    setVisible(false);
}
} // namespace studio
