#include "../Source/Engine/ReferenceAudition.h"
#include "../Source/Engine/ReferenceToneMatch.h"
#include "../Source/Engine/PresetInterchange.h"
#include "../Plugins/ParametricEQ.h"
#include "../Source/Engine/ResamplingKernel.h"
#include "../Source/Engine/Engine.h"
#include "../Source/UI/ReferenceWindow.h"
#include "../Source/UI/Theme.h"
#include <cmath>
#include <filesystem>
#include <numeric>
#include <stdexcept>
#include <thread>

namespace studio
{
namespace
{
using namespace juce;
void checkReference(bool ok, const String &message)
{
    if (!ok)
        throw std::runtime_error(("Reference A/B: " + message).toStdString());
}
float referenceWave(double t)
{
    return float(.75 * std::sin(MathConstants<double>::twoPi * 613. * t) +
                 .25 * std::sin(MathConstants<double>::twoPi * 1433. * t + .18));
}
void writeRender(const File &file, int rate, int channels, float amplitude, double duration, bool loudTail)
{
    std::unique_ptr<OutputStream> stream = file.createOutputStream();
    auto writer = WavAudioFormat().createWriterFor(
        stream,
        AudioFormatWriterOptions().withSampleRate(rate).withNumChannels(channels).withBitsPerSample(24));
    checkReference(writer != nullptr, "could not create calibration render");
    const auto total = roundToInt(rate * duration);
    AudioBuffer<float> buffer(channels, 1024);
    for (int start = 0; start < total; start += 1024)
    {
        const int n = std::min(1024, total - start);
        for (int j = 0; j < n; ++j)
        {
            const auto time = double(start + j) / rate;
            const auto x = referenceWave(time) * (loudTail && time >= 2.5 ? .99f : amplitude);
            for (int c = 0; c < channels; ++c)
                buffer.setSample(c, j, x);
        }
        checkReference(writer->writeFromAudioSampleBuffer(buffer, 0, n), "writing calibration WAV");
    }
}

void checkDraftReviewButtons(const File& a, const File& b)
{
    if (Desktop::getInstance().getDisplays().getPrimaryDisplay() == nullptr)
        return; // The model and audio checks also run in displayless hosts.
    Engine engine(false);
    ReferenceWindow window(engine);
    window.setContentComponentSize(650, 395);
    auto& panel = *window.getContentComponent();
    ui::Button *reviewA = nullptr, *reviewB = nullptr, *loadA = nullptr, *listenA = nullptr;
    for (auto* component : panel.getChildren())
        if (auto* button = dynamic_cast<ui::Button*>(component))
        {
            const auto label = button->getButtonText();
            if (label == "Review draft A") reviewA = button;
            if (label == "Review draft B") reviewB = button;
            if (label == "Load A...") loadA = button;
            if (label == "Listen A") listenA = button;
        }
    checkReference(reviewA && reviewB && loadA && listenA, "comparison controls are missing");
    auto loaded = [&] {
        const auto limit = Time::getMillisecondCounterHiRes() + 6000.;
        while (!listenA->isEnabled() && Time::getMillisecondCounterHiRes() < limit)
        {
            Timer::callPendingTimersSynchronously();
            Thread::sleep(2);
        }
        checkReference(listenA->isEnabled(), "reference measurement did not finish");
    };
    window.setSources(a, b);
    loaded();
    checkReference(!reviewA->isVisible() && !reviewB->isVisible() && loadA->isVisible(),
                   "ordinary Reference exposed the cue draft handoff");

    std::vector<int> picked;
    std::function<bool()> stillCurrent;
    std::function<void(String)> reject;
    window.setSources(a, b, std::make_shared<int>(1), true,
        [&](int side, std::function<bool()> current, std::function<void(String)> failed) {
            picked.push_back(side);
            stillCurrent = std::move(current);
            reject = std::move(failed);
            return Result::ok();
        });
    loaded();
    checkReference(reviewA->isVisible() && reviewB->isVisible() && reviewA->isEnabled() && reviewB->isEnabled() &&
                       !loadA->isVisible() && panel.getLocalBounds().contains(reviewA->getBounds()) &&
                       panel.getLocalBounds().contains(reviewB->getBounds()) &&
                       !reviewA->getBounds().intersects(reviewB->getBounds()),
                   "cue handoff buttons are unavailable or collide at compact size");
    reviewA->onClick();
    checkReference(picked == std::vector<int>{0} && stillCurrent && stillCurrent() && reject &&
                       !reviewA->isEnabled() && !reviewB->isEnabled(),
                   "review A sent a different side or left a duplicate handoff enabled");
    const auto earlier = stillCurrent;
    reject("The saved draft changed.");
    checkReference(reviewA->isEnabled() && reviewB->isEnabled() && !stillCurrent(),
                   "a stale handoff locked the other saved draft");
    reviewB->onClick();
    checkReference(picked == std::vector<int>{0, 1} && stillCurrent() && !earlier(),
                   "review B sent a different side or reactivated an earlier handoff");
    window.setSources(a, b);
    checkReference(!reviewA->isVisible() && !reviewB->isVisible() && !stillCurrent(),
                   "a pending handoff survived replacement by an ordinary Reference");

    picked.clear();
    window.setSources(a, b, std::make_shared<int>(1), true,
        [&](int side, std::function<bool()> current, std::function<void(String)> failed) {
            picked.push_back(side);
            stillCurrent = std::move(current);
            reject = std::move(failed);
            return Result::ok();
        }, ReferenceWindow::CueReview::replacement);
    loaded();
    checkReference(!reviewA->isVisible() && !reviewA->isEnabled() && reviewB->isVisible() &&
                       reviewB->getButtonText() == "Review replacement" && reviewB->isEnabled() &&
                       !loadA->isVisible() && panel.getLocalBounds().contains(reviewB->getBounds()),
                   "the compared replacement did not get a B-only review action at compact size");
    reviewA->onClick();
    reviewB->onClick();
    reviewB->onClick();
    checkReference(picked == std::vector<int>{1} && stillCurrent() && !reviewB->isEnabled(),
                   "replacement review sent the wrong side or accepted a duplicate handoff");
    const auto pendingReplacement = stillCurrent;
    reject("Compare the current mix again.");
    checkReference(!pendingReplacement() && reviewB->isEnabled(), "replacement rejection left the B action locked");
    reviewB->onClick();
    window.closeButtonPressed();
    checkReference(!stillCurrent() && !reviewB->isVisible() && reviewB->getButtonText() == "Review draft B",
                   "a pending replacement survived closing the compared pair");

    auto findButton = [&](const String& name) -> ui::Button* {
        for (auto* component : panel.getChildren())
            if (auto* button = dynamic_cast<ui::Button*>(component); button && button->getButtonText() == name)
                return button;
        return nullptr;
    };
    Slider* cursor = nullptr;
    for (auto* component : panel.getChildren())
        if (auto* slider = dynamic_cast<Slider*>(component); slider && slider->getTitle() == "Shared playhead")
            cursor = slider;
    auto* setIn = findButton("Set in");
    auto* setOut = findButton("Set out");
    auto* full = findButton("Full length");
    auto* blind = findButton("Start blind trial");
    auto* named = findButton("Named view");
    auto* saveComparison = findButton("Save comparison");
    checkReference(cursor && setIn && setOut && full && blind && named && saveComparison,
                   "take comparison transport is missing");
    window.setVisible(true);
    Range<double> chosen;
    Range<double> bookmarked;
    std::function<void(String)> bookmarkDone;
    int saves = 0;
    picked.clear();
    window.setSources(a, b, std::make_shared<int>(1), false, {}, ReferenceWindow::CueReview::savedDrafts, {
        [&](int side, Range<double> seconds, std::function<bool()> current, std::function<void(String)> failed) {
            picked.push_back(side);
            chosen = seconds;
            stillCurrent = std::move(current);
            reject = std::move(failed);
            return Result::ok();
        }, {"Velvet alternate", "Dry alternate"},
        [&](Range<double> seconds, std::function<void(String)> done) {
            ++saves;
            bookmarked = seconds;
            bookmarkDone = std::move(done);
            return Result::ok();
        }});
    loaded();
    checkReference(reviewA->getButtonText() == "Review take A" && reviewB->getButtonText() == "Review take B" &&
                       reviewA->isVisible() && reviewB->isVisible() && !loadA->isVisible() && blind->isVisible(),
                   "compared take review did not keep the level-matched Reference tools");
    cursor->setValue(.375, sendNotificationSync);
    setIn->onClick();
    cursor->setValue(1.127, sendNotificationSync);
    setOut->onClick();
    checkReference(saveComparison->isVisible() && saveComparison->isEnabled() &&
                       panel.getLocalBounds().contains(saveComparison->getBounds()),
                   "the compact named comparison has no reachable save action");
    saveComparison->onClick();
    saveComparison->onClick();
    checkReference(saves == 1 && !saveComparison->isEnabled(), "duplicate bookmark write was accepted");
    bookmarkDone({});
    checkReference(saveComparison->isEnabled(), "completed bookmark left the save action locked");
    reviewB->onClick();
    checkReference(picked == std::vector<int>{1} && std::abs(chosen.getStart() - .375) < .0001 &&
                       std::abs(chosen.getEnd() - 1.127) < .0001 && chosen == bookmarked && stillCurrent(),
                   "review B did not receive the shared Reference In and Out");
    const auto earlierTake = stillCurrent;
    full->onClick();
    checkReference(!earlierTake() && reviewA->isEnabled() && reviewB->isEnabled(),
                   "changing the preview span did not cancel a pending take handoff");
    reviewA->onClick();
    blind->onClick();
    saveComparison->onClick();
    checkReference(picked == std::vector<int>({1, 0}) && !stillCurrent() &&
                       !reviewA->isVisible() && !reviewB->isVisible() && !saveComparison->isVisible() && saves == 1,
                   "blind mode exposed or kept a pending take handoff");
    named->onClick();
    checkReference(reviewA->isVisible() && reviewB->isVisible() && saveComparison->isVisible(),
                   "named view did not restore the take review actions");
    window.setSources(a, b, std::make_shared<int>(1), false, {}, ReferenceWindow::CueReview::savedDrafts, {
        [&](int side, Range<double> seconds, std::function<bool()>, std::function<void(String)>) {
            picked.push_back(side);
            chosen = seconds;
            return Result::ok();
        }, {"Velvet alternate", "Dry alternate"}, {}, bookmarked});
    loaded();
    reviewA->onClick();
    checkReference(picked == std::vector<int>({1, 0, 0}) && chosen == bookmarked,
                   "reopened comparison did not route its saved In/Out to the original side");

    ReferenceWindow::TakeReview effectPrints;
    effectPrints.labels = {"Stored A - Press", "Captured B - Press"};
    effectPrints.savedRange = bookmarked;
    effectPrints.saveComparison = [&](Range<double> span, std::function<void(String)> done) {
        ++saves;
        chosen = span;
        done({});
        return Result::ok();
    };
    window.setSources(a, b, std::make_shared<int>(1), false, {}, ReferenceWindow::CueReview::savedDrafts,
                      std::move(effectPrints));
    loaded();
    checkReference(saveComparison->isVisible() && !reviewA->isVisible() && !reviewB->isVisible(),
                   "An effect pair needs Save without take review buttons");
    saveComparison->onClick();
    checkReference(saves == 2 && chosen == bookmarked && saveComparison->isEnabled(),
                   "Saving an effect pair sent a different range or left the action locked");
    blind->onClick();
    saveComparison->onClick();
    checkReference(saves == 2 && !saveComparison->isVisible(), "An effect pair could be saved during a blind trial");

    std::vector<int> applied;
    ReferenceWindow::TakeReview captured;
    captured.labels = {"Stored A - Press", "Captured B - Press"};
    captured.savedRange = bookmarked;
    captured.applyEffect = [&](int side) {
        applied.push_back(side);
        return Result::ok();
    };
    window.setSources(a, b, std::make_shared<int>(1), false, {}, ReferenceWindow::CueReview::savedDrafts,
                      std::move(captured));
    loaded();
    checkReference(reviewA->getButtonText() == "Apply settings A" && reviewB->getButtonText() == "Apply settings B" &&
                   reviewA->isVisible() && reviewB->isVisible() && applied.empty(),
                   "Opening an effect comparison must show both apply actions without applying");
    reviewB->onClick();
    checkReference(applied == std::vector<int>{1}, "Apply settings B selected the wrong captured side");
    blind->onClick();
    reviewA->onClick();
    checkReference(applied == std::vector<int>{1} && !reviewA->isVisible() && !reviewB->isVisible(),
                   "A blind effect comparison could apply or reveal captured settings");

    picked.clear();
    window.setSources(a, b, std::make_shared<int>(1), false,
        [&](int side, std::function<bool()> current, std::function<void(String)> failed) {
            picked.push_back(side);
            stillCurrent = std::move(current);
            reject = std::move(failed);
            return Result::ok();
        }, ReferenceWindow::CueReview::version);
    loaded();
    checkReference(!reviewA->isVisible() && reviewB->isVisible() && reviewB->getButtonText() == "Open B as a new mix" &&
                   picked.empty(), "The saved version should expose an explicit B-only open action");
    reviewA->onClick();
    reviewB->onClick();
    checkReference(picked == std::vector<int>{1} && stillCurrent() && !reviewB->isEnabled(),
                   "Opening the saved mix did not use the compared B side");
    reject("Opening the saved mix was canceled.");
    checkReference(!stillCurrent() && reviewB->isEnabled(), "Cancel left the earlier mix action unavailable");
    blind->onClick();
    reviewB->onClick();
    checkReference(picked == std::vector<int>{1} && !reviewB->isVisible(), "Blind listening exposed the earlier mix action");

    picked.clear();
    window.setSources(a, b, std::make_shared<int>(1), false,
        [&](int side, std::function<bool()> current, std::function<void(String)> complete) {
            picked.push_back(side);
            stillCurrent = std::move(current);
            reject = std::move(complete);
            return Result::ok();
        }, ReferenceWindow::CueReview::audioComp);
    loaded();
    checkReference(!reviewA->isVisible() && reviewB->isVisible() && reviewB->getButtonText() == "Use B in comp" &&
                   picked.empty(), "Audio comp comparison did not expose exactly one named apply action");
    blind->onClick();
    reviewB->onClick();
    checkReference(picked.empty() && !reviewB->isVisible(), "Blind comparison exposed audio comp adoption");
    named->onClick();
    reviewA->onClick();
    reviewB->onClick();
    reviewB->onClick();
    checkReference(picked == std::vector<int>{1} && stillCurrent() && !reviewB->isEnabled(),
                   "Audio comp adoption did not use B or admitted duplicate pending clicks");
    reject("The selected comp changed.");
    checkReference(reviewB->isEnabled() && !stillCurrent(), "A stale apply left the comp action disabled");
    reviewB->onClick();
    reject({});
    checkReference(picked == std::vector<int>({1, 1}) && !reviewB->isVisible() && !stillCurrent(),
                   "Applying the exact B range left the same edit available again");

    picked.clear();
    ReferenceWindow::TakeReview delivery;
    delivery.labels = {"Captured master", "Delivery WAV"};
    delivery.readySummary = "-11.40 LUFS / -1.10 dBTP";
    window.setSources(a, b, std::make_shared<int>(1), false,
        [&](int side, std::function<bool()> current, std::function<void(String)> complete) {
            picked.push_back(side);
            stillCurrent = std::move(current);
            reject = std::move(complete);
            return Result::ok();
        }, ReferenceWindow::CueReview::masterDelivery, std::move(delivery));
    loaded();
    checkReference(reviewA->getButtonText() == "Adjust target" && reviewB->getButtonText() == "Save this WAV" &&
                   reviewA->isVisible() && reviewB->isVisible(),
                   "A delivery audition did not expose both of its named actions.");
    reviewA->onClick();
    checkReference(picked == std::vector<int>{0} && stillCurrent() && !reviewB->isEnabled(),
                   "Adjusting the target did not hold the existing audition.");
    reject("Delivery settings unchanged.");
    reviewB->onClick();
    checkReference(picked == std::vector<int>({0, 1}) && stillCurrent(),
                   "Saving the audition did not target B.");
    reject("Saved delivery.wav in Mixdowns.");
    blind->onClick();
    reviewB->onClick();
    checkReference(picked == std::vector<int>({0, 1}) && !reviewA->isVisible() && !reviewB->isVisible(),
                   "A blind delivery comparison exposed the save or adjustment actions.");

    ReferenceWindow::TakeReview placement;
    placement.savedRange = bookmarked;
    std::vector<int> placed, attached;
    std::function<void(Result)> placementDone;
    placement.place = [&](int side, Range<double> span, std::function<bool()> current,
                          std::function<void(Result)> done) {
        placed.push_back(side);
        chosen = span;
        stillCurrent = std::move(current);
        placementDone = std::move(done);
        return Result::ok();
    };
    placement.attach = [&](int side, Range<double> span, std::function<bool()> current,
                           std::function<void(Result)> done) {
        attached.push_back(side);
        chosen = span;
        stillCurrent = std::move(current);
        placementDone = std::move(done);
        return Result::ok();
    };
    window.setSources(a, b, std::make_shared<int>(1), false, {}, ReferenceWindow::CueReview::savedDrafts,
                      std::move(placement));
    loaded();
    auto* place = findButton("Place A at playhead");
    auto* attach = findButton("Add A as clip take");
    auto* listenB = findButton("Listen B");
    auto* fullRange = findButton("Full length");
    auto* savePair = findButton("Save comparison");
    checkReference(place && attach && listenB && fullRange && savePair && place->isVisible() && place->isEnabled() &&
                   attach->isVisible() && attach->isEnabled() && placed.empty() && attached.empty() &&
                   panel.getLocalBounds().contains(place->getBounds()) && panel.getLocalBounds().contains(attach->getBounds()) &&
                   !attach->getBounds().intersects(fullRange->getBounds()) &&
                   !attach->getBounds().intersects(savePair->getBounds()),
                   "Named take comparison did not expose compact explicit placement for both destinations");
    listenB->onClick();
    checkReference(place->getButtonText() == "Place B at playhead" && attach->getButtonText() == "Add B as clip take" &&
                   !place->getBounds().intersects(listenB->getBounds()),
                   "Placement did not follow the selected audition side");
    place->onClick();
    place->onClick();
    attach->onClick();
    checkReference(placed == std::vector<int>{1} && attached.empty() && chosen == bookmarked &&
                   stillCurrent() && !place->isEnabled() && !attach->isEnabled(),
                   "A pending Reference placement did not lock both destinations");
    const auto stale = stillCurrent;
    listenA->onClick();
    placementDone(Result::fail("This request was canceled."));
    checkReference(!stale() && place->isEnabled() && place->getButtonText() == "Place A at playhead",
                   "Choosing another side left a stale excerpt eligible for placement");
    place->onClick();
    placementDone(Result::ok());
    checkReference(placed == std::vector<int>({1, 0}) && place->isEnabled() && !stillCurrent(),
                   "The completed placement did not unlock its explicit action");
    listenB->onClick();
    attach->onClick();
    const auto staleAttachment = stillCurrent;
    checkReference(attached == std::vector<int>{1} && chosen == bookmarked && staleAttachment(),
                   "The clip take did not receive the selected side and exact In/Out");
    listenA->onClick();
    placementDone(Result::fail("The selected side changed."));
    checkReference(!staleAttachment() && attach->isEnabled(), "A change of side left the earlier attachment pending");
    attach->onClick();
    placementDone(Result::ok());
    checkReference(attached == std::vector<int>({1, 0}) && !stillCurrent() && attach->isEnabled(),
                   "Completing a clip take did not release both placement destinations");
    blind->onClick();
    place->onClick();
    attach->onClick();
    checkReference(placed.size() == 2 && attached.size() == 2 && !place->isVisible() && !attach->isVisible(),
                   "Blind reference exposed a direct placement destination");
}

constexpr std::array<double,9> toneCentres{55.,110.,220.,440.,880.,1760.,3520.,7040.,14080.};
void writeToneFixture(const File &path, int rate, int channels, double gain, double tilt, bool muted = false)
{
    std::unique_ptr<OutputStream> stream = path.createOutputStream();
    auto writer = WavAudioFormat().createWriterFor(stream,AudioFormatWriterOptions()
        .withSampleRate(rate).withNumChannels(channels).withBitsPerSample(24));
    checkReference(writer != nullptr, "creating tone match fixture");
    AudioBuffer<float> block(channels,512);
    const auto total = roundToInt(rate*2.7);
    for (int first = 0; first < total; first += block.getNumSamples())
    {
        const auto n = std::min(block.getNumSamples(),total-first);
        for (int i = 0; i < n; ++i)
        {
            const auto time = double(first+i)/rate;
            const auto selected = time >= .5 && time < 2.3;
            double sample = 0.;
            if (!muted || !selected)
                for (size_t k = 0; k < toneCentres.size(); ++k)
                {
                    const auto octave = double(k)-4.;
                    const auto db = (selected ? tilt : -1.6*tilt)*octave;
                    sample += gain*std::pow(10., db/20.)*
                              std::sin(MathConstants<double>::twoPi*toneCentres[k]*time+.29*double(k));
                }
            block.setSample(0,i,float(sample));
            if (channels == 2) block.setSample(1,i,-float(sample));
        }
        checkReference(writer->writeFromAudioSampleBuffer(block,0,n), "writing tone match fixture");
    }
}

std::array<double,toneCentres.size()> readOctaves(const AudioBuffer<float>& audio, int rate)
{
    // Project an exact second onto the known calibration carriers. This uses
    // neither the tone match FFT nor its response estimate.
    std::array<double,toneCentres.size()> db{};
    for (size_t k = 0; k < toneCentres.size(); ++k)
    {
        double real = 0., imaginary = 0.;
        for (int i = 0; i < rate; ++i)
        {
            auto theta = MathConstants<double>::twoPi*toneCentres[k]*i/rate;
            auto sample = audio.getSample(0,rate+i);
            real += sample*std::cos(theta);
            imaginary += sample*std::sin(theta);
        }
        db[k] = 20.*std::log10(std::hypot(real,imaginary)/rate);
    }
    return db;
}

double octaveError(const std::array<double,toneCentres.size()> &a,
                   const std::array<double,toneCentres.size()> &b)
{
    std::array<double,toneCentres.size()> diff{};
    for (size_t i = 0; i < diff.size(); ++i) diff[i] = b[i]-a[i];
    const auto mean = std::accumulate(diff.begin(),diff.end(),0.)/diff.size();
    double sq = 0.;
    for (auto v : diff) sq += (v-mean)*(v-mean);
    return std::sqrt(sq/diff.size());
}

void checkReferenceToneMatch(const File &folder)
{
    using namespace reference;
    const auto input = folder.getChildFile("Tone A.wav"), target = folder.getChildFile("Tone B.wav"),
               level = folder.getChildFile("Tone level only.wav"), quiet = folder.getChildFile("Tone section silence.wav");
    writeToneFixture(input,48000,2,.037,0.);
    writeToneFixture(target,44100,1,.023,.95);
    writeToneFixture(level,48000,1,.015,0.);
    writeToneFixture(quiet,48000,1,.021,0.,true);
    const Section span{.57,2.23,1.5,true};
    Pair pair;
    checkReference(analyse(input,target,pair).wasOk(), "reference tone pair");
    const auto originalPair = pair;
    ToneMatch match;
    auto analysed = measureToneMatch(pair,span,match);
    checkReference(analysed.wasOk(),analysed.getErrorMessage());
    checkReference(match.hasCorrection() && match.measuredBands == 9 && match.beforeDb > 2.f &&
                       match.estimatedAfterDb < match.beforeDb*.75f &&
                       match.bands.front().gainDb < -.4f && match.bands.back().gainDb > .4f,
                   "tone match missed the selected span or positive tilt");
    ToneMatch previous = match;
    checkReference(measureToneMatch(pair,{.8,1.5},match).failed() &&
                       measureToneMatch(pair,span,match,[] { return true; }).failed() &&
                       match.beforeDb == previous.beforeDb,
                   "invalid or canceled analysis replaced the last fit");
    const auto preset = folder.getChildFile("Test tone match.vstpreset");
    checkReference(saveToneMatchPreset(preset,match).wasOk(), "could not save the proposed correction");
    MemoryBlock state;
    checkReference(preset.loadFileAsData(state) && saveToneMatchPreset(preset,match).failed(),
                   "tone match overwrote an existing preset");
    MemoryBlock same;
    checkReference(preset.loadFileAsData(same) && state == same,"the exported preset changed on a second save");
    spectral::Processor eq;
    checkReference(presets::apply(eq,"spectral-eq",state).wasOk(), "Spectral EQ could not reload the exported correction");
    checkReference(!eq.linearPhaseEnabled() && !eq.frequencyProcessingEnabled(), "tone match enabled an unrelated EQ mode");
    for (int i = 0; i < int(ToneMatch::bandCount); ++i)
    {
        const auto band = eq.band(i);
        checkReference(!band.dynamic && !band.external && band.placement == spectral::Placement::stereo &&
                           std::abs(band.gain-match.bands[size_t(i)].gainDb) < .002f,
                       "exported EQ band lost its settings");
    }
    for (int j = 0; j <= 160; ++j)
    {
        const auto hz = 20. * std::pow(1000.,double(j)/160.);
        auto gain = eq.trimDb();
        for (int i = 0; i < spectral::bandCount; ++i) gain += spectral::responseDb(eq.band(i),hz,48000.);
        checkReference(std::abs(gain) <= 3.01f,"combined fitted EQ exceeded the conservative cap");
    }
    const auto get = [](const File &source)
    {
        std::unique_ptr<AudioFormatReader> r(WavAudioFormat().createReaderFor(source.createInputStream().release(),true));
        AudioBuffer<float> audio(int(r->numChannels),int(r->lengthInSamples));
        checkReference(r->read(&audio,0,audio.getNumSamples(),0,true,r->numChannels==2),"tone fixture decode");
        return audio;
    };
    auto source = get(input);
    const auto reference = readOctaves(get(target),44100);
    const auto before = octaveError(readOctaves(source,48000),reference);
    eq.prepareToPlay(48000,256);
    MidiBuffer midi;
    for (int i = 0; i < source.getNumSamples(); i += 256)
    {
        AudioBuffer<float> block(source.getArrayOfWritePointers(),2,i,std::min(256,source.getNumSamples()-i));
        eq.processBlock(block,midi);
    }
    const auto after = octaveError(readOctaves(source,48000),reference);
    checkReference(before > 2.3 && after < before*.72, "the recalled EQ failed to reduce the independently measured error");
    checkReference(analyse(input,level,pair).wasOk() && measureToneMatch(pair,span,match).wasOk() &&
                       !match.hasCorrection() && match.beforeDb < .05f,
                   "level-only difference generated a tonal correction");
    checkReference(analyse(input,quiet,pair).wasOk() && measureToneMatch(pair,span,match).failed(),
                   "silence in the selected span generated a correction");
    checkReference(target.deleteFile() && measureToneMatch(originalPair,span,match).failed(),
                   "unavailable reference yielded a correction");
}
} // namespace

void checkReferenceAudition()
{
    using namespace juce;
    using namespace reference;
    checkReference(timeText(61.9996) == "1:02.000" && timeText(-1) == "0:00.000", "timecode rounding");
    Trial trial;
    trial.start(true);
    trial.preference = 0;
    checkReference(trial.concealed() && trial.sourceFor(0) == 1 && trial.sourceFor(1) == 0, "blind mapping");
    trial.revealed = true;
    checkReference(!trial.concealed() && trial.sourceFor(trial.preference) == 1, "preference reveal");
    trial.start(false);
    checkReference(trial.preference == -1 && !trial.revealed && trial.sourceFor(0) == 0,
                   "fresh trial leaked older results");
    trial.reset();
    checkReference(!trial.blind && trial.preference == -1, "named mode did not reset trial");

    const auto temp = File(String::fromUTF8(std::filesystem::temp_directory_path().u8string().c_str()))
                          .getChildFile("UndercutReference-" + Uuid().toString());
    checkReference(temp.createDirectory().wasOk(), "test directory");
    const ScopeGuard cleanup{[&] { temp.deleteRecursively(); }};
    checkReferenceToneMatch(temp);
    auto a = temp.getChildFile("A.wav"), b = temp.getChildFile("B.wav"),
         silence = temp.getChildFile("Silence.wav");
    writeRender(a, 48000, 1, .9f, 3.5, true);
    writeRender(b, 48000, 2, .6f, 2.5, false);
    writeRender(silence, 48000, 1, 0.f, 1., false);
    checkDraftReviewButtons(a, b);
    MemoryBlock originalA, originalB;
    checkReference(a.loadFileAsData(originalA) && b.loadFileAsData(originalB), "source read");
    Pair pair;
    auto result = analyse(a, b, pair);
    checkReference(result.wasOk(), result.getErrorMessage());
    checkReference(pair.seconds == 2.5 && pair.sources[0].channels == 1 && pair.sources[1].channels == 2,
                   "shared timeline or mono metadata");
    checkReference(
        std::abs((pair.sources[0].integrated - pair.sources[1].integrated) - 20.f * std::log10(1.5f)) < .02f,
        "match did not analyze the stereo presentation of the shared interval");
    checkReference(pair.sources[0].gain < pair.sources[1].gain && pair.sources[1].gain <= 1.f &&
                       pair.commonHeadroomDb < -1 &&
                       std::abs(.9f * pair.sources[0].gain - .6f * pair.sources[1].gain) < .001,
                   "downward matching or common headroom");
    checkReference(analyse(a, silence, pair).failed() && pair.sources[1].file == b,
                   "silent scan replaced valid pair");
    checkReference(analyse(a, b, pair, [] { return true; }).failed(), "scan cancellation");

    String error;
    {
        FrameWindows windows{Range<int64>{1231, 1231 + 36000}, Range<int64>{0, 72000}};
        Pair excerpts;
        auto inspected = analyse(a, b, excerpts, {}, {}, false, windows);
        checkReference(inspected.wasOk(), inspected.getErrorMessage());
        checkReference(excerpts.seconds == 1.5 && excerpts.windows == windows && excerpts.sources[0].samples == 168000,
                       "comparison clipped the longer take or discarded the source identity");
        auto windowed = Player::open(excerpts, 48000., {0, excerpts.seconds, 0, false}, 0, 0, error);
        checkReference(windowed != nullptr, error);
        auto frame = [&] {
            const auto limit = Time::getMillisecondCounterHiRes() + 3000.;
            for (;;)
            {
                float l = 0.f, r = 0.f;
                const auto before = windowed->position();
                windowed->render(&l, &r, 1);
                if (windowed->position() != before)
                    return l;
                checkReference(!windowed->failed() && Time::getMillisecondCounterHiRes() < limit,
                               "excerpt playback stalled");
                Thread::sleep(1);
            }
        };
        for (int i = 0; i < 1800; ++i)
        {
            const auto actual = frame();
            if (i > 1200)
                checkReference(std::abs(actual - .9f * excerpts.sources[0].gain *
                                              referenceWave(double(1231 + i) / 48000.)) < .001,
                               "parent excerpt did not begin at its native start frame");
        }
        windowed->setSection({.9, 1.2, 1., false});
        for (int i = 0; i < 1500; ++i)
            checkReference(frame() == 0.f, "the shorter side leaked audio after its excerpt");
        windowed->select(1);
        float tailPeak = 0.f;
        for (int i = 0; i < 1500; ++i)
            tailPeak = std::max(tailPeak, std::abs(frame()));
        checkReference(tailPeak > .05f, "the longer alternate was truncated to the parent duration");
    }
    auto deck = Player::open(pair, 48000., {0, pair.seconds, 0, false}, 0, 0, error);
    checkReference(deck != nullptr, error);
    // Pull one presentation frame at a time in the offline harness. Disk
    // underruns leave time stationary; hardware normally requests whole blocks.
    auto next = [&]()
    {
        const auto deadline = Time::getMillisecondCounterHiRes() + 3000.;
        for (;;)
        {
            float l = 0, r = 0;
            const auto before = deck->position();
            deck->render(&l, &r, 1);
            if (deck->position() != before || deck->ended())
            {
                checkReference(std::abs(l - r) < .00002f, "mono/stereo alignment diverged");
                return l;
            }
            checkReference(!deck->failed() && Time::getMillisecondCounterHiRes() < deadline,
                           "read-ahead stalled");
            Thread::sleep(1);
        }
    };
    const auto expected = .9f * pair.sources[0].gain;
    float peak = 0;
    for (int i = 0; i < 9500; ++i)
    {
        if (i == 3401)
            deck->select(1);
        if (i == 3913)
            deck->select(0); // reverse during the active crossfade
        if (i == 6501)
            deck->select(1);
        const auto x = next();
        peak = std::max(peak, std::abs(x));
        if (i > 1200)
            checkReference(std::abs(x - expected * referenceWave(double(i) / 48000.)) < .001,
                           "A/B switch changed playhead position or produced a correlated level bump");
    }
    checkReference(peak <= Decibels::decibelsToGain(-6.f) + .0001f, "crossfade exceeded common peak headroom");
    deck->setSection({.3, .4, .39, true});
    bool wrapped = false;
    for (int j = 0; j < 2100; ++j)
    {
        const auto before = deck->position();
        next();
        wrapped = wrapped || deck->position() < before;
        checkReference(deck->position() >= .3 && deck->position() <= .4,
                       "seek or loop escaped its selected interval");
    }
    checkReference(wrapped && !deck->ended(), "shared section did not loop");
    deck->setSection({.3, .4, .395, false});
    for (int k = 0; k < 1000 && !deck->ended(); ++k)
        next();
    checkReference(deck->ended() && std::abs(deck->position() - .4) < 1.e-7,
                   "one-shot did not stop at out point");
    Trial receiptTrial;
    receiptTrial.start(true);
    TrialDecision decision;
    decision.chosenAt = Time::getCurrentTime();
    decision.section = {.3, .4, .395, false};
    decision.monitorDb = 0;
    decision.conversionHeadroomDb = deck->conversionHeadroomDb();
    decision.outputRate = deck->sampleRate();
    decision.speakerMode = "Side";
    decision.speakerDim = true;
    decision.speakerBand = "Bass body";
    decision.listenedSeconds = deck->listenedSeconds();
    checkReference(decision.listenedSeconds[0] > 0 && decision.listenedSeconds[1] > 0,
                   "presentation durations missing");
    const auto receiptFile = temp.getChildFile("Test receipt.json");
    checkReference(saveTrialReceipt(receiptFile, pair, receiptTrial, decision).failed() &&
                       !receiptFile.exists(),
                   "unrevealed trial wrote a receipt");
    receiptTrial.preference = 0;
    receiptTrial.revealed = true;
    checkReference(saveTrialReceipt(receiptFile, pair, receiptTrial, decision).wasOk(),
                   "could not save requested fixture receipt");
    const auto text = receiptFile.loadFileAsString();
    const auto json = JSON::parse(text);
    checkReference(json["mapping"]["X"].toString() == "B" && json["preference"]["source"].toString() == "B" &&
                       json["sources"][0]["file"].toString() == a.getFullPathName() &&
                       double(json["auditionAtChoice"]["sectionStartSeconds"]) == .3 &&
                       json["auditionAtChoice"]["speakerMode"].toString() == "Side" &&
                       json["auditionAtChoice"]["speakerBand"].toString() == "Bass body" &&
                       bool(json["auditionAtChoice"]["speakerDim"]) &&
                       json["matchingMethod"].toString().isNotEmpty(),
                   "receipt lost source mapping or comparison conditions");
    receiptTrial.preference = 1;
    checkReference(saveTrialReceipt(receiptFile, pair, receiptTrial, decision).failed() &&
                       receiptFile.loadFileAsString() == text,
                   "second save overwrote the original receipt");
    const auto contested = temp.getChildFile("Concurrent fixture.json");
    bool first = false, second = false;
    std::thread writerA([&] { first = saveTrialReceipt(contested, pair, receiptTrial, decision).wasOk(); });
    std::thread writerB([&] { second = saveTrialReceipt(contested, pair, receiptTrial, decision).wasOk(); });
    writerA.join();
    writerB.join();
    checkReference(first != second &&
                       JSON::parse(contested)["format"].toString() == "Undercut blind reference trial",
                   "simultaneous receipts did not publish exactly one complete file");
    deck.reset();

    auto oppositeFile = temp.getChildFile("Opposite polarity.wav");
    writeRender(oppositeFile, 48000, 2, -.6f, 2.5, false);
    Pair opposite;
    checkReference(analyse(a, oppositeFile, opposite).wasOk(), "polarity-pair analysis");
    deck = Player::open(opposite, 48000., {0, 2.5, 0, false}, 0, 0, error);
    checkReference(deck != nullptr, error);
    for (int i = 0; i < 5000; ++i)
    {
        if (i == 2000) deck->select(1);
        const auto value = next();
        if (i < 1000) continue;
        const auto fade = std::clamp(double(i - 2000 + 1) / 576., 0., 1.);
        const auto source = (1. - fade) * .9 * opposite.sources[0].gain - fade * .6 * opposite.sources[1].gain;
        checkReference(std::abs(value - referenceWave(double(i) / 48000.) * source) < 2.e-5,
                       "A/B selection failed to switch the physical source at its matching frame");
    }
    const auto individualListening = deck->listenedSeconds();
    const auto residualMultiplier = .9 * opposite.sources[0].gain + .6 * opposite.sources[1].gain;
    const auto guard = Decibels::decibelsToGain(deck->conversionHeadroomDb());
    deck->setDifference(true);
    double referencePeak = 0.;
    for (int i = 5000; i < 7500; ++i)
    {
        const auto value = next();
        if (i < 5575) continue; // At exactly 576 frames the 12 ms mode ramp reaches its target.
        const auto expected = referenceWave(double(i) / 48000.) * residualMultiplier;
        referencePeak = std::max(referencePeak, std::abs(expected));
        checkReference(std::abs(value - .5 * guard * expected) < 2.e-5,
                       "difference audition changed sample alignment, gain match, or safety trim");
    }
    checkReference(std::abs(deck->differencePeak() - referencePeak) < 2.e-5 &&
                       deck->listenedSeconds() == individualListening,
                   "difference meter included monitor gain or the audition contaminated individual listening time");
    deck->setDifference(false);
    for (int i = 7500; i < 8500; ++i)
    {
        const auto value = next();
        if (i >= 8075)
            checkReference(std::abs(value + guard * referenceWave(double(i)/48000.) * .6 * opposite.sources[1].gain) < 2.e-5,
                           "returning from difference changed the selected source or playhead");
    }
    deck.reset();

    Pair identical;
    checkReference(analyse(a, a, identical).wasOk(), "identical source analysis");
    deck = Player::open(identical, 48000., {0, identical.seconds, 0, false}, 0, -12, error);
    checkReference(deck != nullptr, error);
    deck->setDifference(true);
    for (int i = 0; i < 1500; ++i)
    {
        const auto value = next();
        checkReference(value == 0.f, "identical renders did not null digitally from the first frame");
    }
    checkReference(deck->differencePeak() == 0.f, "the digital null was not reported");
    deck.reset();

    auto c = temp.getChildFile("Other rate.wav");
    writeRender(c, 44100, 2, .6f, 2.5, false);
    checkReference(analyse(a, c, pair).wasOk(), "mixed-rate analysis");
    auto verifyConversion = [&](int slot, int outputRate, double start)
    {
        const auto &src = pair.sources[size_t(slot)];
        deck = Player::open(pair, outputRate, {0, pair.seconds, start, false}, slot, -12, error);
        checkReference(deck != nullptr, error);
        const auto deadline = Time::getMillisecondCounterHiRes() + 4000.;
        while (!deck->buffered() && !deck->failed() && Time::getMillisecondCounterHiRes() < deadline)
            Thread::sleep(1);
        checkReference(deck->buffered(), "rate-conversion preroll failed");
        const auto multiplier = src.gain * Decibels::decibelsToGain(-12.f + deck->conversionHeadroomDb());
        std::unique_ptr<AudioFormatReader> reader(
            WavAudioFormat().createReaderFor(src.file.createInputStream().release(), true));
        checkReference(reader != nullptr, "could not reopen source for comparison");
        AudioBuffer<float> original(int(reader->numChannels), int(reader->lengthInSamples));
        checkReference(reader->read(original.getArrayOfWritePointers(), original.getNumChannels(), 0,
                                    original.getNumSamples()),
                       "comparison source decode");
        ResamplingKernel kernel(src.sampleRate, outputRate);
        const int64 first = std::llround(start * outputRate);
        for (int j = 0; j < 6300; ++j)
        {
            const auto actual = next();
            if (j <= 1200)
                continue;
            const auto native = (first + j) * (src.sampleRate / outputRate);
            const auto centre = int(std::floor(native));
            const float reference = kernel.read(original.getReadPointer(0), original.getNumSamples(),
                                                centre - (kernel.length() / 2 - 1), native - centre);
            checkReference(std::abs(actual - multiplier * reference) < 1.5e-6f,
                           "audition and DAW kernels disagree at the shared source frame");
        }
        deck.reset();
    };
    verifyConversion(1, 48000, .51137); // 44.1 -> 48, selected B
    verifyConversion(0, 44100, .73385); // 48 -> 44.1, selected A
    checkReference(!Player::open(pair, 1.e15, {0, 2.5, 0, false}, 0, 0, error),
                   "unsupported device rate accepted");
    auto invalid = pair;
    invalid.seconds = 1.e90;
    checkReference(!Player::open(invalid, 48000., {0, 2.5, 0, false}, 0, 0, error),
                   "invalid duration accepted");
    MemoryBlock finalA, finalB;
    checkReference(a.loadFileAsData(finalA) && b.loadFileAsData(finalB) && originalA == finalA &&
                       originalB == finalB,
                   "audition modified original media");
    checkReference(c.deleteFile(), "fixture removal");
    checkReference(!Player::open(pair, 48000., {0, 2.5, 0, false}, 0, -12, error),
                   "missing source enabled audition");
}
} // namespace studio
