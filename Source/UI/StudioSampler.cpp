#include "Studio.h"
#include "SamplerSliceWindow.h"
#include "ChromaticSampleWindow.h"
#include "PadKitWindow.h"

namespace studio
{
using namespace juce;
SamplerSliceActions Studio::samplerBuildActions(std::function<void()> dismiss, String finished)
{
    const auto owner = projectOpenRevision;
    SamplerSliceActions a;
    a.canCommit=[this,owner]{return projectOpenRevision==owner && !recording && !exporting &&
        !startupAudioPreparing && !audibleConductor && !writeDirty;};
    a.beginAudition=[this]{return beginClipPreview();};
    a.revision=[this]{return editSerial;};
    a.snapshot=[this]{Session copy=session;engine.capturePluginState(copy);return copy;};
    a.install=[this,dismiss=std::move(dismiss),finished=std::move(finished)](Session next,int first){
        closeEditor();stopMidiSource();session=std::move(next);sync();arrangement.selectTrack(first);select(first);
        dismiss();
        openEditor(first,-1);
        notify(finished);
    };
    return a;
}
void Studio::showSampler(samplerConversion::Source source, bool chromatic)
{
    if(recording || exporting || startupAudioPreparing || audibleConductor || writeDirty)return;
    stopFileAudition();samplerWindow.reset();chromaticSampleWindow.reset();padKitWindow.reset();
    if (chromatic)
        chromaticSampleWindow=std::make_unique<ChromaticSampleWindow>(std::move(source),engine.devices(),*this,
            samplerBuildActions([this]{chromaticSampleWindow->setVisible(false);}, "Created a chromatic Meridian instrument"));
    else samplerWindow=std::make_unique<SamplerSliceWindow>(std::move(source),engine.devices(),*this,
        samplerBuildActions([this]{samplerWindow->setVisible(false);}, "Created Meridian performance and collected the original slice print"));
}
Result Studio::showPadKit(std::vector<samplerConversion::Source> sources)
{
    if (recording || exporting || startupAudioPreparing || audibleConductor || writeDirty)
        return Result::fail("Finish the current recording, export or edit before building a pad kit.");
    if (sources.empty() || sources.size() > samplerConversion::maxKitPads)
        return Result::fail("Choose between one and sixteen audio sources for the kit.");
    stopFileAudition(); samplerWindow.reset(); chromaticSampleWindow.reset(); padKitWindow.reset();
    padKitWindow = std::make_unique<PadKitWindow>(std::move(sources), engine.devices(), *this,
        samplerBuildActions([this]{padKitWindow->setVisible(false);}, "Created a Meridian pad kit"));
    return Result::ok();
}
void Studio::padKitFromClips()
{
    auto selected = arrangement.selectedAudioClips();
    if (selected.size() > samplerConversion::maxKitPads)
    {
        showProblem("Select up to sixteen audio clips for a kit.");
        return;
    }
    std::stable_sort(selected.begin(), selected.end(), [&](auto left, auto right) {
        const auto a = session.tracks[size_t(left.first)].clips[size_t(left.second)].beat;
        const auto b = session.tracks[size_t(right.first)].clips[size_t(right.second)].beat;
        return a == b ? left < right : a < b;
    });
    std::vector<samplerConversion::Source> sources;
    for (auto [track, clip] : selected)
    {
        samplerConversion::Source item;
        if (const auto result = samplerConversion::fromClip(session, track, clip, item); result.failed())
        {
            showProblem(result.getErrorMessage());
            return;
        }
        sources.push_back(std::move(item));
    }
    if (const auto result = showPadKit(std::move(sources)); result.failed()) showProblem(result.getErrorMessage());
}
Result Studio::padKitFromTakes(const std::vector<lyria::Take>& takes)
{
    if (takes.size() > samplerConversion::maxKitPads) return Result::fail("Shortlist up to sixteen takes for a kit.");
    std::vector<samplerConversion::Source> sources;
    for (const auto& take : takes)
    {
        samplerConversion::Source item;
        if (auto result = samplerConversion::fromTake(session, take.audio, take.brief.title, 0., item); result.failed()) return result;
        sources.push_back(std::move(item));
    }
    return showPadKit(std::move(sources));
}
void Studio::sliceSelection(bool chromatic)
{
    if(recording || exporting || startupAudioPreparing || audibleConductor || writeDirty)
    {
        notify("Finish the current recording, export or edit before making an instrument.");
        return;
    }
    samplerConversion::Source src;
    auto r=samplerConversion::fromClip(session,arrangement.selectedTrack(),arrangement.selectedClipIndex(),src);
    if(r.failed()){showProblem(r.getErrorMessage());return;}showSampler(std::move(src),chromatic);
}
Result Studio::sliceTake(const lyria::Take& take,bool chromatic)
{
    if(recording || exporting || startupAudioPreparing || audibleConductor || writeDirty)
        return Result::fail("Finish the current recording, export or edit before making an instrument.");
    samplerConversion::Source src;
    auto r=samplerConversion::fromTake(session,take.audio,take.brief.title,engine.position(),src);
    if(r.wasOk())showSampler(std::move(src),chromatic);return r;
}
}
