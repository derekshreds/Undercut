#include "../Source/AI/StableAudio.h"
#include "../Source/Engine/ClipLevels.h"
#include "../Source/Model/Comp.h"
#include "../Source/Model/Conductor.h"
#include "../Source/Model/Elastic.h"
#include "../Source/Model/ProjectTransfer.h"
#include "../Source/Model/SamplerStateFiles.h"
#include "../Plugins/Meridian.h"
#include <StudioFixtureData.h>
#include <juce_audio_formats/juce_audio_formats.h>
#include <juce_cryptography/juce_cryptography.h>
#include <stdexcept>

namespace studio
{
namespace
{
using namespace juce;
using namespace stableAudio;
using Clock = std::chrono::steady_clock;
constexpr auto testKey = "STABILITY-FIXTURE-CREDENTIAL";

void check(bool valid, const char* message)
{
    if (!valid) throw std::runtime_error(message);
}

void await(const std::function<bool()>& predicate, const char* message)
{
    const auto deadline = Clock::now() + std::chrono::seconds(10);
    while (!predicate() && Clock::now() < deadline)
        Thread::sleep(2);
    check(predicate(), message);
}

void json(HttpResponse& response, int status, const String& text)
{
    response.status = status;
    response.headers.set("Content-Type", "application/json");
    response.body = MemoryBlock(text.toRawUTF8(), text.getNumBytesAsUTF8());
}

File project(const File& root, const String& name)
{
    const auto folder = root.getChildFile(name);
    check(createLayout(folder).wasOk(), "Could not create Stable Audio fixture project");
    return folder;
}

var readRecord(const File& folder)
{
    const auto records = folder.getChildFile("Sources/Generations/Requests").findChildFiles(File::findFiles, false, "*.json");
    check(records.size() == 1, "Stable Audio worker must leave exactly one request record");
    const auto text = records.getReference(0).loadFileAsString();
    check(!text.contains(testKey), "Stable Audio persisted its credential");
    const auto receipt = JSON::parse(text);
    check(receipt.isObject(), "Stable Audio request record was invalid");
    return receipt;
}

MemoryBlock localWave(int frames = 44100)
{
    MemoryBlock bytes;
    std::unique_ptr<OutputStream> stream = std::make_unique<MemoryOutputStream>(bytes, false);
    auto writer = WavAudioFormat().createWriterFor(stream, AudioFormatWriterOptions()
        .withSampleRate(44100).withNumChannels(2).withBitsPerSample(24));
    AudioBuffer<float> samples(2, frames);
    for (int i = 0; i < samples.getNumSamples(); ++i)
    {
        const auto value = .18f * std::sin(float(2. * MathConstants<double>::pi * 58. * i / 44100.));
        samples.setSample(0, i, value);
        samples.setSample(1, i, value * .82f);
    }
    check(writer && writer->writeFromAudioSampleBuffer(samples, 0, samples.getNumSamples()),
          "Could not create a local WAV delivery");
    writer.reset();
    return bytes;
}

lyria::Brief oneShot()
{
    lyria::Brief brief;
    brief.provider = lyria::GenerationProvider::stableAudio;
    brief.instrumentSource = lyria::InstrumentSource::oneShot;
    brief.title = "Dry Room Hit";
    brief.direction = String::fromUTF8("One tuned F\u266f hit,\nwith a dry room tail.");
    brief.seconds = 1;
    brief.outputFormat = lyria::OutputFormat::mp3;
    return brief;
}

void conditionedAudioChecks(const File& scratch, const MemoryBlock& resultWave, const String& remoteId)
{
    Session original;
    original.folder = project(scratch, "Reviewed source variation");
    original.name = "Reviewed source variation";
    const auto referenceWave = localWave(44100 * 6 + 7);
    const auto staged = scratch.getChildFile("Short approved bass.wav");
    lyria::AudioReference reference;
    check(staged.replaceWithData(referenceWave.getData(), referenceWave.getSize()) &&
              lyria::collectAudioReference(original.folder, staged, reference).wasOk() &&
              reference.strength == 0.5 && reference.seconds == (44100 * 6 + 7) / 44100. &&
              reference.bytes == int64(referenceWave.getSize()) && reference.sha256 == SHA256(referenceWave).toHexString() &&
              reference.relativePath == "Sources/Generations/Conditioning/" + reference.sha256 + ".wav",
          "Reviewed WAV collection did not preserve native duration, bytes, default strength or content identity");
    const auto reread = [&] (const File& folder, const lyria::AudioReference& saved) {
        File audio;
        MemoryBlock bytes;
        return lyria::resolveAudioReference(folder, saved, audio).wasOk() &&
               audio == folder.getChildFile(saved.relativePath) && audio.loadFileAsData(bytes) && bytes == referenceWave;
    };
    check(reread(original.folder, reference), "The reference audition path did not resolve the exact WAV");
    auto unmodified = reference;
    check(lyria::collectAudioReference(original.folder, staged, unmodified, -0.25).failed() &&
              unmodified == reference && staged.replaceWithData(resultWave.getData(), resultWave.getSize()) &&
              lyria::collectAudioReference(original.folder, staged, unmodified).failed() &&
              unmodified == reference && staged.replaceWithData(referenceWave.getData(), referenceWave.getSize() - 1) &&
              lyria::collectAudioReference(original.folder, staged, unmodified).failed() && unmodified == reference,
          "Collection accepted out-of-range strength, short audio, or a truncated WAV");
    {
        FileOutputStream tooLarge(staged, 4096);
        check(tooLarge.openedOk() && tooLarge.setPosition(int64(maxRequestBytes)) && tooLarge.writeByte(0),
              "Could not prepare oversized audio fixture");
        tooLarge.flush();
    }
    check(lyria::collectAudioReference(original.folder, staged, unmodified).failed() && staged.deleteFile(),
          "An oversized reference passed collection or fixture cleanup failed");

    auto brief = oneShot();
    brief.title = "Approved bass variation";
    brief.direction = "Use a sparse bass wobble on the offbeats.";
    brief.instrumentSource = lyria::InstrumentSource::loop;
    brief.seconds = 8;
    brief.bpm = 126.5;
    brief.outputFormat = lyria::OutputFormat::wav;
    reference.label = "User bass crop";
    reference.strength = 0.375;
    brief.audioReference = reference;
    Preview approved;
    check(preview(original.folder, brief, approved, testKey).wasOk() && approved.usesAudioReference &&
              approved.endpointUrl == audioEndpoint && approved.seconds == 8. &&
              approved.prompt.contains("reference for this variation") && approved.prompt.contains("126.500"),
          "Conditioned preview did not expose the exact model route, duration or conditioning mode");
    Preview unused;
    auto badBrief = brief;
    badBrief.audioReference->seconds = 7.5;
    check(preview(brief, unused).failed() && preview(original.folder, badBrief, unused, testKey).failed(),
          "Conditioned preview fell back to text or trusted changed reference duration");
    badBrief = brief;
    badBrief.audioReference->relativePath = "Sources/Generations/Conditioning/../other.wav";
    check(preview(original.folder, badBrief, unused, testKey).failed(), "Conditioned preview accepted path substitution");
    badBrief.provider = lyria::GenerationProvider::lyria;
    badBrief.instrumentSource = lyria::InstrumentSource::part;
    var google;
    check(lyria::requestBody(original.folder, badBrief, google).failed(), "Google accepted a Stable Audio reference");

    lyria::Draft saved, opened, imported;
    const auto draftPackage = scratch.getChildFile("Variation.undercutdraft");
    const auto otherProject = project(scratch, "Imported conditioned draft");
    check(lyria::saveDraft(original.folder, brief, saved, testKey).wasOk() &&
              lyria::readDraft(original.folder, saved.file, opened).wasOk() && opened.brief.audioReference == brief.audioReference &&
              lyria::exportDraft(original.folder, saved.file, draftPackage, testKey).wasOk() &&
              lyria::importDraft(otherProject, draftPackage, imported, testKey).wasOk() &&
              imported.brief.audioReference == brief.audioReference && reread(otherProject, *imported.brief.audioReference) &&
              preview(otherProject, imported.brief, unused, testKey).wasOk() && unused.payloadSHA256 == approved.payloadSHA256,
          "Saved or portable draft recall changed the file, label, strength or exact wire payload");
    auto missingFileDraft = JSON::parse(draftPackage);
    missingFileDraft.getDynamicObject()->removeProperty("referenceWav");
    check(draftPackage.replaceWithText(JSON::toString(missingFileDraft, false, 17)) &&
              lyria::importDraft(otherProject, draftPackage, imported, testKey).failed(),
          "A portable audio draft without its WAV was accepted");

    std::atomic<int> posts{0}, polls{0};
    Job interrupted([&](const HttpRequest& request, const String& key, HttpResponse& response, const std::function<bool()>& stop) {
        if (request.method == HttpMethod::post)
        {
            ++posts;
            const auto boundary = request.contentType.fromFirstOccurrenceOf("boundary=", false, false);
            const String marker = "Content-Disposition: form-data; name=\"audio\"; filename=\"reference.wav\"\r\n"
                                  "Content-Type: audio/wav\r\n\r\n";
            const auto* start = static_cast<const char*>(request.body.getData());
            const auto* end = start + request.body.getSize();
            const auto* found = std::search(start, end, marker.toRawUTF8(), marker.toRawUTF8() + marker.getNumBytesAsUTF8());
            check(key == testKey && request.url == audioEndpoint && request.body.getSize() <= maxRequestBytes &&
                      SHA256(request.body).toHexString() == approved.payloadSHA256 && boundary.isNotEmpty() && found != end,
                  "Conditioned POST did not match its fixed route, approved digest, size or binary part");
            const auto header = String::fromUTF8(start, int(found - start));
            const auto* payload = found + marker.getNumBytesAsUTF8();
            const auto close = "\r\n--" + boundary + "--\r\n";
            check(size_t(end - payload) == referenceWave.getSize() + close.getNumBytesAsUTF8() &&
                      std::memcmp(payload, referenceWave.getData(), referenceWave.getSize()) == 0 &&
                      std::memcmp(payload + referenceWave.getSize(), close.toRawUTF8(), close.getNumBytesAsUTF8()) == 0 &&
                      header.contains("name=\"model\"\r\n\r\nstable-audio-3\r\n") &&
                      header.contains("name=\"strength\"\r\n\r\n0.375\r\n") &&
                      header.contains("name=\"duration\"\r\n\r\n8\r\n") &&
                      header.contains("name=\"prompt\"\r\n\r\n" + approved.prompt + "\r\n") &&
                      header.contains("name=\"output_format\"\r\n\r\nwav\r\n") && !header.contains(reference.label),
                  "Conditioned POST changed reviewed WAV bytes or submitted wrong multipart parameters");
            json(response, 202, "{\"id\":\"" + remoteId + "\"}");
        }
        else
        {
            ++polls;
            await(stop, "Conditioned poll did not observe cancellation");
        }
        return Result::ok();
    }, std::chrono::milliseconds(0));
    check(interrupted.start(original.folder, brief, testKey, [](Result, lyria::Take) {}),
          "Could not start injected conditioned generation");
    await([&] { return polls != 0 || !interrupted.busy(); }, "Conditioned job did not reach initial poll");
    interrupted.cancelRequest();
    await([&] { return !interrupted.busy(); }, "Conditioned job did not stop");
    const auto accepted = readRecord(original.folder);
    check(posts == 1 && polls == 1 && accepted["status"].toString() == "cancelled" &&
              accepted["endpoint"].toString() == audioEndpoint && accepted["remoteJobId"].toString() == remoteId &&
              accepted["payloadSHA256"].toString() == approved.payloadSHA256 && lyria::library(original.folder).empty(),
          "Conditioned request cancellation lost its identity, saved a take or resubmitted");

    const auto pending = scratch.getChildFile("Conditioned pending.undercutpack");
    const auto restored = scratch.getChildFile("Restored conditioned job");
    File restoredManifest;
    check(saveSession(original).wasOk() &&
              projectTransfer::pack(original, {}, pending, false).wasOk() &&
              projectTransfer::unpack(pending, restored, restoredManifest).wasOk() && reread(restored, reference),
          "Strict Working archive lost the original audio reference");
    const auto jobs = recoverableJobs(restored);
    const auto requestId = accepted["id"].toString();
    check(jobs.size() == 1 && jobs.front().requestId == requestId, "Known conditioned job was not recoverable after Working restore");
    const auto recordPath = restored.getChildFile("Sources/Generations/Requests/" + requestId + ".json");
    MemoryBlock originalRecord;
    check(recordPath.loadFileAsData(originalRecord), "Could not read the archived conditioned receipt bytes");
    auto altered = JSON::parse(recordPath);
    altered.getDynamicObject()->setProperty("endpoint", endpoint);
    check(recordPath.replaceWithText(JSON::toString(altered, false, 17)) && recoverableJobs(restored).empty(),
          "Conditioned recovery accepted a text-endpoint substitution");
    altered = JSON::parse(originalRecord.toString());
    altered["brief"]["audioReference"].getDynamicObject()->setProperty("strength", 0.9);
    check(recordPath.replaceWithText(JSON::toString(altered, false, 17)) && recoverableJobs(restored).empty() &&
              recordPath.replaceWithData(originalRecord.getData(), originalRecord.getSize()),
          "Conditioned recovery trusted edited conditioning metadata or failed to restore fixture receipt");

    std::atomic<int> resumed{0};
    Job resume([&](const HttpRequest& request, const String&, HttpResponse& response, const std::function<bool()>&) {
        ++resumed;
        check(request.method == HttpMethod::get && request.body.isEmpty() &&
                  request.url == "https://api.stability.ai/v2beta/audio/results/" + remoteId,
              "Conditioned recovery uploaded again or changed the fixed GET endpoint");
        response.status = 200;
        response.headers.set("content-type", "audio/wav");
        response.body = resultWave;
        return Result::ok();
    });
    check(resume.resume(restored, requestId, testKey, [](Result, lyria::Take) {}), "Conditioned resume did not start");
    await([&] { return !resume.busy(); }, "Conditioned resume did not finish");
    const auto completed = readRecord(restored);
    const auto takes = lyria::library(restored);
    check(resumed == 1 && completed["status"].toString() == "completed" && takes.size() == 1 &&
              takes.front().brief.audioReference == brief.audioReference && recoverableJobs(restored).empty() &&
              resume.resume(restored, requestId, {}, [](Result, lyria::Take) {}),
          "Exact conditioned receipt was not recovered into a single ordinary take");
    await([&] { return !resume.busy(); }, "Repeated conditioned recovery did not finish");
    check(resumed == 1 && lyria::library(restored).size() == 1, "Repeated recovery called the provider or duplicated a take");

    Session reopened;
    const auto completedPack = scratch.getChildFile("Conditioned completed.undercutpack");
    const auto checked = scratch.getChildFile("Reopened completed condition");
    File checkedManifest;
    check(loadSession(restoredManifest, reopened).wasOk(), "Could not load the recovered conditioned project");
    if (auto packed = projectTransfer::pack(reopened, {}, completedPack, false); packed.failed())
        throw std::runtime_error(packed.getErrorMessage().toStdString());
    check(projectTransfer::unpack(completedPack, checked, checkedManifest).wasOk() && reread(checked, reference) &&
              lyria::library(checked).size() == 1,
          "Strict Working repack failed to retain completed conditioned provenance after legitimate receipt update");

    auto damaged = referenceWave;
    static_cast<char*>(damaged.getData())[damaged.getSize() - 1] ^= 1;
    const auto changedWav = restored.getChildFile(reference.relativePath);
    const auto invalidPack = scratch.getChildFile("Changed conditioning should not pack.undercutpack");
    check(changedWav.replaceWithData(damaged.getData(), damaged.getSize()) &&
              preview(restored, brief, unused, testKey).failed() &&
              projectTransfer::pack(reopened, {}, invalidPack, false).failed() && !invalidPack.exists(),
          "Changed reference PCM was approved, or strict Working did not catch the changed WAV fingerprint");
    check(resume.start(restored, brief, testKey, [](Result, lyria::Take) {}), "Could not start changed-reference negative fixture");
    await([&] { return !resume.busy(); }, "Changed-reference negative fixture did not finish");
    check(resumed == 1 && lyria::library(restored).size() == 1 && readRecord(restored)["status"].toString() == "completed",
          "A changed reference left the process or displaced the completed request");
}

void audioVariationReturnChecks(const File& scratch, const MemoryBlock& resultWave, const String& remoteId)
{
    Session song;
    song.name = "Variation destination";
    song.folder = project(scratch, song.name);
    song.bpm = 120.;
    song.bars = 16;
    song.renderRate = 44100;
    const auto raw = song.folder.getChildFile("Sources/Audio/Copper bass.wav");
    const auto originalBytes = localWave(44100 * 9);
    check(raw.replaceWithData(originalBytes.getData(), originalBytes.getSize()), "Could not collect the variation origin audio");
    auto track = makeTrack("audio", "Copper bass", 0);
    Clip clip;
    clip.name = "Copper bass phrase";
    clip.file = raw.getRelativePathFrom(song.folder).replaceCharacter('\\', '/');
    clip.beat = 3.1;
    clip.length = 15.13;
    clip.offset = .158;
    clip.gain.trimDb = -3.f;
    track.clips.push_back(clip);
    auto later = clip;
    later.id = Uuid().toString();
    later.beat = clip.beat + clip.length;
    later.length = 12.;
    track.clips.push_back(later);
    song.tracks.push_back(track);
    const Range<double> clipBeats{clip.beat, clip.beat + clip.length};
    const Range<double> loopBeats{14.5, 27.5};

    const auto collect = [&](const Session& scene, const String& clipId, Range<double> beats,
                             const std::vector<Clip>& contributors, const String& name) {
        const auto staged = scratch.getChildFile(name + ".wav");
        lyria::AudioReference reference;
        lyria::AudioReferenceOrigin origin;
        check(lyria::captureAudioReferenceOrigin(scene, track.id, clipId, beats, origin).wasOk() &&
                  clipLevels::print(scene, contributors, beats, staged, {}, 16).wasOk() &&
                  lyria::collectAudioReference(scene.folder, staged, reference).wasOk(),
              "Could not capture a reviewed variation range using the pre-mixer clip print");
        reference.origin = origin;
        return reference;
    };
    const auto clipReference = collect(song, clip.id, clipBeats, {clip}, "Captured clip");
    const auto loopReference = collect(song, {}, loopBeats, {clip, later}, "Captured track loop");
    check(clipReference.origin->trackId == track.id && clipReference.origin->clipId == clip.id &&
              clipReference.origin->beats == clipBeats && loopReference.origin->clipId.isEmpty() &&
              clipReference.origin->sourceSHA256 != loopReference.origin->sourceSHA256,
          "Live clip and track-loop capture lost stable IDs or distinct original range identities");

    const auto delivery = [&](const lyria::AudioReference& reference, const String& title) {
        lyria::Brief brief = oneShot();
        brief.title = title;
        brief.instrumentSource = lyria::InstrumentSource::loop;
        brief.seconds = int(std::round(reference.seconds));
        brief.outputFormat = lyria::OutputFormat::wav;
        brief.audioReference = reference;
        Preview previewed, noOrigin;
        auto detached = brief;
        detached.audioReference->origin.reset();
        check(preview(song.folder, brief, previewed, testKey).wasOk() &&
                  preview(song.folder, detached, noOrigin, testKey).wasOk() && previewed.payloadSHA256 == noOrigin.payloadSHA256,
              "Local arrangement identity changed the provider payload");
        lyria::Receipt receipt;
        lyria::Take result;
        check(lyria::beginProviderReceipt(song.folder, brief, {model, audioEndpoint, previewed.prompt, previewed.payloadSHA256},
                                          receipt, testKey).wasOk() &&
                  lyria::rememberProviderJob(receipt, remoteId).wasOk() &&
                  lyria::receiveProviderAudio(song.folder, brief, resultWave, "audio/wav", remoteId, result, receipt).wasOk() &&
                  lyria::finishReceipt(receipt, "completed", {}, &result, remoteId).wasOk() &&
                  result.brief.audioReference == brief.audioReference,
              "Could not publish an authenticated offline variation with its exact arrangement source");
        return result;
    };
    const auto forClip = delivery(clipReference, "Clip return candidate");
    const auto forLoop = delivery(loopReference, "Loop return candidate");
    lyria::AudioVariationTarget clipTarget, loopTarget;
    check(lyria::resolveAudioVariationTarget(song, forClip, clipTarget).wasOk() &&
              lyria::resolveAudioVariationTarget(song, forLoop, loopTarget).wasOk() &&
              clipTarget.track == 0 && clipTarget.clip == 0 && clipTarget.origin.beats == clipBeats &&
              loopTarget.track == 0 && loopTarget.clip == -1 && loopTarget.origin.beats == loopBeats,
          "Completed clip or loop variation did not resolve its reviewed fixed destination");

    auto fake = forClip;
    fake.brief.audioReference->origin = loopReference.origin;
    lyria::AudioVariationTarget rejected;
    check(lyria::resolveAudioVariationTarget(song, fake, rejected).failed(),
          "The in-memory take could silently substitute a different origin");
    auto reopenedBrief = forClip.brief;
    lyria::Draft saved, imported;
    const auto portable = scratch.getChildFile("Detached origin.undercutdraft");
    const auto receiving = project(scratch, "Portable detached origin");
    check(lyria::saveDraft(song.folder, reopenedBrief, saved).wasOk() && saved.brief.audioReference == reopenedBrief.audioReference &&
              lyria::exportDraft(song.folder, saved.file, portable).wasOk() &&
              !JSON::parse(portable)["brief"]["audioReference"].hasProperty("origin") &&
              lyria::importDraft(receiving, portable, imported).wasOk() && imported.brief.audioReference &&
              !imported.brief.audioReference->origin && imported.brief.audioReference->sha256 == clipReference.sha256,
          "Portable draft either leaked its old native arrangement target or dropped the exact reviewed WAV");

    const lyria::TakeExcerpt selected{clipTarget.source.source, {4410, 22050}};
    lyria::FittedCompPlan plan;
    lyria::FittedCompMedia media;
    check(lyria::planAudioVariationComp(song, forClip, selected, clipTarget, plan).wasOk() &&
              plan.beats == Range<double>(0., clip.length), "Could not plan the native excerpt as a fitted clip return lane");
    const auto library = song.folder.getChildFile("Sources/Generations");
    const auto published = [&] { return library.getChildFile("Fitted").findChildFiles(File::findFiles, true, "Fit.json"); };
    const auto temporary = [&] { return library.findChildFiles(File::findDirectories, false, ".variation-*"); };
    const auto nativeCache = song.folder.getChildFile("Cache/Elastic/v1");
    const auto beforeCache = nativeCache.findChildFiles(File::findFiles, false, "*.wav").size();
    const auto unchanged = sessionSnapshotDigest(song);
    std::shared_ptr<const lyria::StagedFittedComp> trial;
    int cancellationChecks = 0;
    check(lyria::stageFittedComp(plan, trial, [&] { return ++cancellationChecks >= 3; }).failed() && !trial &&
              temporary().isEmpty() && published().isEmpty(),
          "Canceling a prepared audition left a temp lane or published fit");
    check(lyria::stageFittedComp(plan, trial).wasOk() && trial && trial->filesMatch() && published().isEmpty() &&
              temporary().size() == 1 && nativeCache.findChildFiles(File::findFiles, false, "*.wav").size() == beforeCache,
          "Audition staging published a take or grew the project's normal elastic cache");
    const auto stagedWav = trial->media().file;
    check(stagedWav.isAChildOf(temporary().getReference(0)), "The audition WAV did not use its own hidden staged directory");
    Session audition;
    lyria::ExcerptLane virtualLane;
    check(lyria::prepareStagedFittedCompScene(song, *trial, audition, virtualLane).wasOk() && virtualLane.added &&
              audition.tracks.front().clips.front().takes.size() == 2 &&
              audition.tracks.front().clips.front().takes.back().file == stagedWav.getRelativePathFrom(song.folder).replaceCharacter('\\', '/') &&
              comp::selectRange(audition.tracks.front().clips.front(), virtualLane.laneId, 0., clip.length,
                                ConductorMap(audition)).wasOk() && sessionSnapshotDigest(song) == unchanged &&
              lyria::prepareStagedFittedCompScene(song, *trial, song, virtualLane).failed() &&
              lyria::attachFittedComp(song, plan, trial->media(), virtualLane).failed() &&
              sessionSnapshotDigest(song) == unchanged,
          "The virtual variation lane escaped its audition snapshot or could not be selected in B");
    check(saveSession(song).wasOk(), "Could not save the source fixture before audition");
    const auto beforePublish = scratch.getChildFile("While variation audition is open.undercutpack");
    const auto beforeRestored = scratch.getChildFile("Restored without virtual variation");
    File beforeManifest;
    check(projectTransfer::pack(song, {}, beforePublish, false).wasOk() &&
              projectTransfer::unpack(beforePublish, beforeRestored, beforeManifest).wasOk() &&
              beforeRestored.getChildFile("Sources/Generations").findChildFiles(File::findDirectories, false, ".variation-*").isEmpty() &&
              !beforeRestored.getChildFile("Sources/Generations/Fitted").exists(),
          "Strict Working transfer collected a non-published audition artifact");
    trial.reset();
    check(!stagedWav.exists() && temporary().isEmpty() && published().isEmpty(),
          "Closing an unaccepted staged audition left its PCM behind");

    check(lyria::stageFittedComp(plan, trial).wasOk(), "Could not stage a changed-audition fixture");
    MemoryBlock corrupted;
    check(trial->media().file.loadFileAsData(corrupted) && !corrupted.isEmpty(), "Could not read staged audition PCM");
    static_cast<char*>(corrupted.getData())[corrupted.getSize() - 1] ^= 1;
    check(trial->media().file.replaceWithData(corrupted.getData(), corrupted.getSize()) &&
              !trial->filesMatch() && lyria::publishFittedComp(*trial, media).failed() && published().isEmpty(),
          "Same-size staged PCM changes were published as the heard fit");
    trial.reset();

    std::shared_ptr<const lyria::StagedFittedComp> secondTrial;
    check(lyria::stageFittedComp(plan, trial).wasOk() && lyria::stageFittedComp(plan, secondTrial).wasOk() &&
              temporary().size() == 2 && published().isEmpty(), "Independent audition leases shared transient storage");
    const auto auditionBytes = SHA256(trial->media().file).toHexString();
    const auto auditionReceipt = SHA256(trial->media().file.getSiblingFile("Fit.json")).toHexString();
    lyria::FittedCompMedia repeated;
    check(lyria::publishFittedComp(*trial, media).wasOk() && lyria::publishFittedComp(*secondTrial, repeated).wasOk() &&
              trial->filesMatch() && media.file == repeated.file && published().size() == 1 &&
              SHA256(media.file).toHexString() == auditionBytes &&
              SHA256(media.file.getSiblingFile("Fit.json")).toHexString() == auditionReceipt &&
              sessionSnapshotDigest(song) == unchanged,
          "Accepting the prepared audition rendered again, changed heard bytes or published duplicate media");
    trial.reset();
    secondTrial.reset();
    check(temporary().isEmpty() && media.file.existsAsFile(), "Audition cleanup deleted collected media or left temp audio");
    auto changed = song;
    changed.tracks.front().clips.front().gain.trimDb = -5.f;
    lyria::ExcerptLane lane;
    check(lyria::attachFittedComp(changed, plan, media, lane).failed() && changed.tracks.front().clips.front().takes.empty() &&
              lyria::resolveAudioVariationTarget(changed, forClip, rejected).failed(),
          "A clip gain change during preparation was allowed to add the variation lane");
    changed = song;
    changed.tempos.push_back({4., 126., false});
    int channel = -1, region = -1;
    check(lyria::validateAudioVariationTarget(changed, clipTarget, channel, region).failed() &&
              lyria::validateAudioVariationTarget(changed, loopTarget, channel, region).failed(),
          "A tempo change through the captured audio span did not invalidate return review");
    changed = song;
    changed.tracks.front().clips.front().beat += .25;
    check(lyria::validateAudioVariationTarget(changed, clipTarget, channel, region).failed(),
          "Moving the clip silently moved its reviewed variation target");
    changed = song;
    changed.tracks.front().clips.back().offset += .25;
    check(lyria::validateAudioVariationTarget(changed, loopTarget, channel, region).failed() &&
              lyria::validateAudioVariationTarget(changed, clipTarget, channel, region).wasOk(),
          "A changed track-loop contributor did not invalidate only the dependent origin");

    song.tracks.front().gain = .25f;
    song.tracks.front().pan = -.7f;
    song.tracks.front().name = "Renamed and rebalanced";
    song.tracks.front().clips.front().name = "Renamed phrase";
    song.loopStart = 28.;
    song.loopEnd = 32.;
    song.tempos.push_back({38., 132., false});
    check(lyria::attachFittedComp(song, plan, media, lane).wasOk() && lane.added && lane.clip == 0 &&
              song.tracks.front().clips.front().takes.size() == 2 &&
              song.tracks.front().clips.front().compRanges.empty() && song.tracks.size() == 1 &&
              lyria::validateAudioVariationTarget(song, clipTarget, channel, region).wasOk() &&
              lyria::validateAudioVariationTarget(song, loopTarget, channel, region).wasOk() &&
              lyria::attachFittedComp(song, plan, media, lane).wasOk() && !lane.added,
          "Renaming, remixing or adding an inactive lane moved the origin, changed comp or duplicated the return");
    auto active = song;
    auto& compClip = active.tracks.front().clips.front();
    check(comp::selectWhole(compClip, lane.laneId, ConductorMap(active)).wasOk() &&
              lyria::validateAudioVariationTarget(active, clipTarget, channel, region).failed() &&
              lyria::validateAudioVariationTarget(active, loopTarget, channel, region).failed(),
          "An active comp change was accepted as the still-reviewed performance");

    const lyria::TakeExcerpt loopSource{loopTarget.source.source, {5513, 25357}};
    int layer = -1;
    check(lyria::fitAudioVariationLayer(song, forClip, selected, clipTarget, layer).failed() &&
              lyria::fitAudioVariationLayer(song, forLoop, loopSource, loopTarget, layer).wasOk() && layer == 1 &&
              song.tracks[size_t(layer)].clips.front().beat == loopBeats.getStart() &&
              song.tracks[size_t(layer)].clips.front().length == loopBeats.getLength() &&
              song.tracks.front().clips.front().compRanges.empty() && song.tracks.front().clips.back().file == later.file,
          "Track-loop return failed to honor the original range or changed an existing performance");

    const auto packaged = scratch.getChildFile("Returned variations.undercutpack");
    const auto restored = scratch.getChildFile("Reopened variation returns");
    File manifest;
    Session recalled;
    check(saveSession(song).wasOk() && projectTransfer::pack(song, {}, packaged, false).wasOk() &&
              projectTransfer::unpack(packaged, restored, manifest).wasOk() && loadSession(manifest, recalled).wasOk(),
          "Strict Working transfer could not recall the original and both placed variations");
    const auto reopenedTakes = lyria::library(restored);
    check(reopenedTakes.size() == 2 && recalled.tracks.size() == 2 && recalled.tracks.front().clips.front().takes.size() == 2,
          "Strict Working transfer lost returned lane, layer or source library");
    for (const auto& candidate : reopenedTakes)
        check(lyria::resolveAudioVariationTarget(recalled, candidate, rejected).wasOk(),
              "Relocating a Working project invalidated its exact arrangement variation origin");

    auto partial = song;
    partial.tempos.insert(partial.tempos.begin(), {{4., 124., true}, {18., 117., false}});
    const ConductorMap partialClock(partial);
    auto& original = partial.tracks.front().clips.front();
    String previousLane;
    check(comp::addTake(original, "Previous comp choice", original.file, 0., .333, 8.5, partialClock, &previousLane).wasOk() &&
              comp::selectRange(original, previousLane, 1., 14., partialClock).wasOk(),
          "Could not set up a previous comp on both sides of the requested passage");
    const auto previousRange = original.compRanges.front();
    const auto partialReference = collect(partial, original.id, clipBeats, {original}, "Captured clip for partial comp");
    const auto partialTake = delivery(partialReference, "Partial destination variation");
    lyria::AudioVariationTarget partialTarget;
    check(lyria::resolveAudioVariationTarget(partial, partialTake, partialTarget).wasOk(),
          "Could not recover the protected variation for a partial comp");
    const lyria::TakeExcerpt review{partialTarget.source.source, {4410, 22050}};
    const Range<double> passage{4.25, 10.75};
    const Range<double> stack{elastic::sourceAt(original, passage.getStart(), partialClock),
                              elastic::sourceAt(original, passage.getEnd(), partialClock)};
    lyria::FittedCompPlan partialPlan;
    auto pitched = review;
    pitched.pitchSemitones = .5;
    auto anchored = review;
    anchored.fitAnchors = {{10000, original.beat + passage.getStart() + passage.getLength() * .5}};
    check(lyria::planAudioVariationComp(partial, partialTake, review, partialTarget, {-.25, 5.}, partialPlan).failed() &&
              lyria::planAudioVariationComp(partial, partialTake, review, partialTarget, {5., 5.}, partialPlan).failed() &&
              lyria::planAudioVariationComp(partial, partialTake, review, partialTarget, {9., clip.length + .1}, partialPlan).failed() &&
              lyria::planAudioVariationComp(partial, partialTake, pitched, partialTarget, passage, partialPlan).failed() &&
              lyria::planAudioVariationComp(partial, partialTake, anchored, partialTarget, passage, partialPlan).failed() &&
              lyria::planAudioVariationComp(partial, partialTake, review, partialTarget, passage, partialPlan).wasOk() &&
              partialPlan.beats == passage && partialPlan.stackSeconds == stack &&
              std::abs(stack.getLength() - (passage.getLength() * .5)) > .01,
          "Partial comp accepted invalid bounds or controls, or ignored the captured tempo ramp");
    auto stalePassage = partial;
    stalePassage.tracks.front().clips.front().length -= .25;
    check(lyria::planAudioVariationComp(stalePassage, partialTake, review, partialTarget, passage, partialPlan).failed(),
          "Cropping the original clip allowed a previously captured partial return");
    std::shared_ptr<const lyria::StagedFittedComp> partialTrial;
    Session partialB;
    lyria::ExcerptLane partialLane;
    const auto liveBefore = sessionSnapshotDigest(partial);
    check(lyria::stageFittedComp(partialPlan, partialTrial).wasOk() &&
              lyria::prepareStagedFittedCompScene(partial, *partialTrial, partialB, partialLane).wasOk() && partialLane.added &&
              comp::selectRange(partialB.tracks.front().clips.front(), partialLane.laneId, passage.getStart(),
                                passage.getEnd(), partialClock).wasOk() && sessionSnapshotDigest(partial) == liveBefore,
          "Staging the partial variation changed the live comp or failed to create B");
    const auto clipCompMatches = [&](const Clip& placed, const String& variation) {
        const auto& ranges = placed.compRanges;
        const auto sameTime = [](double a, double b) { return std::abs(a - b) < 1.e-12; };
        return ranges.size() == 3 && ranges[0].takeId == previousLane && sameTime(ranges[0].start, previousRange.start) &&
               sameTime(ranges[0].end, stack.getStart()) && ranges[1].takeId == variation &&
               sameTime(ranges[1].start, stack.getStart()) && sameTime(ranges[1].end, stack.getEnd()) &&
               ranges[2].takeId == previousLane && sameTime(ranges[2].start, stack.getEnd()) &&
               sameTime(ranges[2].end, previousRange.end);
    };
    check(clipCompMatches(partialB.tracks.front().clips.front(), partialLane.laneId),
          "Temporary partial B replaced an existing comp choice outside the reviewed passage");

    lyria::FittedCompMedia partialMedia;
    const auto stagedHash = SHA256(partialTrial->media().file).toHexString();
    const auto baselineClip = partial.tracks.front().clips.front();
    check(lyria::publishFittedComp(*partialTrial, partialMedia).wasOk() && SHA256(partialMedia.file).toHexString() == stagedHash &&
              lyria::attachFittedComp(stalePassage, partialPlan, partialMedia, partialLane).failed() &&
              lyria::attachFittedComp(partial, partialPlan, partialMedia, partialLane).wasOk() && partialLane.added &&
              comp::selectRange(original, partialLane.laneId, passage.getStart(), passage.getEnd(), partialClock).wasOk() &&
              clipCompMatches(original, partialLane.laneId),
          "Accepting the partial variation changed its audition PCM, stale-clip policy, or surrounding comp");
    partialTrial.reset();
    const auto partialPackage = scratch.getChildFile("Accepted partial variation.undercutpack");
    const auto partialFolder = scratch.getChildFile("Restored partial comp");
    File partialManifest;
    Session restoredPartial;
    check(saveSession(partial).wasOk() && projectTransfer::pack(partial, {}, partialPackage, false).wasOk() &&
              projectTransfer::unpack(partialPackage, partialFolder, partialManifest).wasOk() &&
              loadSession(partialManifest, restoredPartial).wasOk() &&
              clipCompMatches(restoredPartial.tracks.front().clips.front(), partialLane.laneId),
          "Strict Working transfer did not retain the exact partial comp and its surrounding choices");
    const auto partialRelative = partialMedia.file.getRelativePathFrom(partial.folder);
    const auto restoredPcm = partialFolder.getChildFile(partialRelative);
    const auto recipe = JSON::parse(restoredPcm.getSiblingFile("Fit.json"))["recipe"];
    lyria::Take recalledSource;
    check(SHA256(restoredPcm).toHexString() == stagedHash && double(recipe["clipInBeat"]) == passage.getStart() &&
              double(recipe["clipOutBeat"]) == passage.getEnd() &&
              lyria::readPlacedTakeLaneSource(partialFolder, restoredPartial.tracks.front().clips.front(),
                                             partialLane.laneId, recalledSource).wasOk() &&
              recalledSource.requestId == partialTake.requestId,
          "Working recall lost the exact partial fitted media range or original provider take link");

    const auto beforeWave = scratch.getChildFile("Original comp before partial.wav");
    const auto afterWave = scratch.getChildFile("Accepted partial comp.wav");
    check(clipLevels::print(partial, {baselineClip}, clipBeats, beforeWave, {}, 16).wasOk() &&
              clipLevels::print(restoredPartial, {restoredPartial.tracks.front().clips.front()}, clipBeats, afterWave, {}, 16).wasOk(),
          "Could not render the original and restored partial comps");
    const auto readPCM = [](const File& file, AudioBuffer<float>& pcm) {
        std::unique_ptr<AudioFormatReader> reader(WavAudioFormat().createReaderFor(file.createInputStream().release(), true));
        if (!reader || reader->sampleRate != 44100. || reader->numChannels != 2) return false;
        pcm.setSize(2, int(reader->lengthInSamples));
        return reader->read(&pcm, 0, pcm.getNumSamples(), 0, true, true);
    };
    AudioBuffer<float> beforePcm, afterPcm;
    check(readPCM(beforeWave, beforePcm) && readPCM(afterWave, afterPcm) && beforePcm.getNumSamples() == afterPcm.getNumSamples(),
          "Could not compare the exact PCM geometry after partial comp recall");
    const auto toFrame = [&](double localBeat) {
        return int(partialClock.beatToFrame(clip.beat + localBeat, 44100.) - partialClock.beatToFrame(clip.beat, 44100.));
    };
    const auto begin = toFrame(passage.getStart()), end = toFrame(passage.getEnd());
    const auto guard = 2048; // Permit the clip's existing splice crossfade around the cut.
    for (int side = 0; side < 2; ++side)
    {
        const auto* before = beforePcm.getReadPointer(side);
        const auto* after = afterPcm.getReadPointer(side);
        check(std::equal(before, before + begin - guard, after) &&
                  std::equal(before + end + guard, before + beforePcm.getNumSamples(), after + end + guard) &&
                  !std::equal(before + begin + guard, before + end - guard, after + begin + guard),
              "Partial returned comp changed audible material beyond its reviewed passage and existing splice fade");
    }

    auto changedBytes = originalBytes;
    static_cast<char*>(changedBytes.getData())[changedBytes.getSize() - 1] ^= 1;
    check(raw.replaceWithData(changedBytes.getData(), changedBytes.getSize()) &&
              lyria::validateAudioVariationTarget(song, clipTarget, channel, region).failed() &&
              lyria::resolveAudioVariationTarget(song, forLoop, rejected).failed(),
          "Changed original audio bytes with the same size passed live and reopened provenance guards");
}

void instrumentReferenceChecks(const File& scratch, const MemoryBlock& resultWave, const String& remoteId)
{
    using Kind = lyria::AudioReferenceOriginKind;
    Session song;
    song.folder = project(scratch, "Editable instrument variation");
    song.name = "Editable instrument variation";
    song.bpm = 120.;
    song.bars = 10;
    auto owner = makeTrack("midi", "Sampler phrase", 0);
    owner.instrument = "meridian";
    owner.instrumentPlugin.identifier = "meridian";
    auto sample = std::make_shared<meridian::Sample>();
    sample->sampleRate = 44100.;
    sample->name = "Managed synthetic note";
    sample->pcm.setSize(2, 21000);
    for (int frame = 0; frame < sample->pcm.getNumSamples(); ++frame)
    {
        sample->pcm.setSample(0, frame, .2f * std::sin(.013f * frame));
        sample->pcm.setSample(1, frame, .17f * std::sin(.018f * frame));
    }
    meridian::Kit kit;
    kit.name = "Fixture instrument";
    kit.pads[0].name = "Tone";
    kit.pads[0].layers.push_back({sample});
    meridian::Processor sampler;
    check(sampler.setKit(std::move(kit)).wasOk(), "Could not build the managed instrument fixture");
    MemoryBlock state;
    sampler.getStateInformation(state);
    owner.instrumentPlugin.state = state.toBase64Encoding();
    ParameterLane automation;
    automation.instanceId = owner.instrumentPlugin.instanceId;
    automation.parameterId = "pad0.tune";
    automation.points = {{1., .25f}, {10., .62f}};
    owner.parameterLanes.push_back(automation);
    auto legacy = automation;
    legacy.id = Uuid().toString();
    legacy.parameterId = "legacy-index:0";
    legacy.parameterIndex = 0;
    legacy.parameterName = "Legacy instrument parameter";
    owner.parameterLanes.push_back(std::move(legacy));

    Clip early, clip, future;
    early.name = "Controller pre-roll";
    early.beat = 1.;
    early.length = 2.;
    early.controls = {{MidiControlType::cc, 1, 64, 91, .25}};
    clip.name = "Editable MIDI source";
    clip.beat = 4.;
    clip.length = 16.;
    clip.notes = {{36, .375, .5, .42f, 1, .21f}, {36, 4.25, .75, .78f, 2}, {36, 12.25, 1., .65f}};
    clip.controls = {{MidiControlType::pitchBend, 2, 0, 8400, 4.5},
                     {MidiControlType::channelPressure, 2, 0, 71, 4.75}, {MidiControlType::cc, 1, 64, 0, 12.}};
    future.name = "Future take";
    future.beat = 26.;
    future.length = 2.;
    future.notes = {{36, .25, .5, .66f}};
    owner.clips = {early, clip, future};
    auto aux = makeTrack("instrumentOutput", "Mapped aux", 1);
    aux.instrumentSourceId = owner.id;
    aux.instrumentBus = 1;
    song.tracks = {owner, aux};
    const auto staged = scratch.getChildFile("Printed MIDI source reference.wav");
    const auto print = localWave(44100 * 8);
    check(staged.replaceWithData(print.getData(), print.getSize()), "Could not write a synthetic instrument reference");
    const Range<double> clipSpan{4., 20.}, loopSpan{6., 18.};
    const auto collect = [&](const String& clipId, Range<double> beats) {
        lyria::AudioReference ref;
        lyria::AudioReferenceOrigin origin;
        check(lyria::collectAudioReference(song.folder, staged, ref).wasOk() &&
                  lyria::captureAudioReferenceOrigin(song, owner.id, clipId, beats, origin).wasOk(),
              "Could not bind the instrument WAV to its reviewed MIDI range");
        check(origin.kind == Kind::instrument && origin.trackId == owner.id && origin.clipId == clipId &&
                  origin.beats == beats && !origin.canReturnToComp(),
              "A MIDI origin was confused with a comp-capable audio clip");
        ref.origin = origin;
        return ref;
    };
    const auto clipRef = collect(clip.id, clipSpan);
    const auto loopRef = collect({}, loopSpan);
    check(clipRef.origin->sourceSHA256 != loopRef.origin->sourceSHA256,
          "MIDI clip and track loop shared an incorrect source fingerprint");
    lyria::AudioReferenceOrigin clipPassage;
    check(lyria::captureAudioReferenceOrigin(song, owner.id, clip.id, loopSpan, clipPassage).wasOk() &&
              clipPassage.kind == Kind::instrument && clipPassage.clipId == clip.id && clipPassage.beats == loopSpan &&
              !clipPassage.canReturnToComp() && clipPassage.sourceSHA256 != clipRef.origin->sourceSHA256 &&
              clipPassage.sourceSHA256 != loopRef.origin->sourceSHA256,
          "The shorter MIDI reference lost its clip identity, its passage or its layer destination.");

    const auto collectResult = [&](const lyria::AudioReference& reference, const String& title, const String& jobId) {
        auto brief = oneShot();
        brief.title = title;
        brief.direction = "A new consonant layer for this MIDI performance.";
        brief.instrumentSource = lyria::InstrumentSource::loop;
        brief.seconds = 8;
        brief.audioReference = reference;
        Preview request;
        lyria::Receipt receipt;
        lyria::Take take;
        check(preview(song.folder, brief, request).wasOk() && request.usesAudioReference &&
                  lyria::beginProviderReceipt(song.folder, brief, {model, audioEndpoint, request.prompt, request.payloadSHA256}, receipt).wasOk() &&
                  lyria::rememberProviderJob(receipt, jobId).wasOk() &&
                  lyria::receiveProviderAudio(song.folder, brief, resultWave, "audio/wav", jobId, take, receipt).wasOk() &&
                  lyria::finishReceipt(receipt, "completed", {}, &take, jobId).wasOk() &&
                  take.brief.audioReference->origin == reference.origin &&
                  receipt.record["brief"]["audioReference"]["origin"]["kind"].toString() == "instrument",
              "An offline returned take lost the exact typed instrument origin");
        return take;
    };
    const auto fromClip = collectResult(clipRef, "MIDI clip result", remoteId);
    const auto fromLoop = collectResult(loopRef, "MIDI loop result", String::repeatedString("4e", 32));
    lyria::AudioVariationTarget clipTarget, loopTarget;
    check(lyria::resolveAudioVariationTarget(song, fromClip, clipTarget).wasOk() &&
              lyria::resolveAudioVariationTarget(song, fromLoop, loopTarget).wasOk() &&
              clipTarget.track == 0 && clipTarget.clip == 1 && loopTarget.track == 0 && loopTarget.clip == -1,
          "The saved MIDI clip or loop did not resolve the original playable origin");

    int channel = -1, region = -1;
    const auto valid = [&](const Session& scene, const lyria::AudioVariationTarget& target) {
        return lyria::validateAudioVariationTarget(scene, target, channel, region).wasOk();
    };
    auto edit = song;
    edit.tracks[0].clips[1].notes[0].velocity += .1f;
    check(!valid(edit, clipTarget) && !valid(edit, loopTarget), "A changed MIDI note did not revoke the variation review");
    edit = song;
    edit.tracks[0].clips[1].controls[0].value += 2;
    check(!valid(edit, clipTarget) && !valid(edit, loopTarget), "An edited pitch bend did not revoke the MIDI reference");
    edit = song;
    edit.tracks[0].clips[0].controls[0].value = 40;
    check(valid(edit, clipTarget) && !valid(edit, loopTarget), "MIDI loop lost pre-roll controller provenance or changed a separate clip");
    edit = song;
    edit.tracks[0].parameterLanes[0].points[1].value = .41f;
    check(!valid(edit, clipTarget) && !valid(edit, loopTarget), "Changed instrument automation passed review");
    edit = song;
    edit.tracks[0].parameterLanes[1].parameterName = "Different legacy parameter";
    check(!valid(edit, clipTarget) && !valid(edit, loopTarget), "A changed legacy automation binding name passed review");
    edit = song;
    edit.tracks[0].parameterLanes[0].parameterName = "Stable ID display name";
    check(valid(edit, clipTarget) && valid(edit, loopTarget), "Renaming a stable-ID automation parameter invalidated the binding");
    edit = song;
    edit.tempos = {{.5, 60., false}, {1., 240., false}, {2., 120., false}};
    check(ConductorMap(edit).beatToSeconds(clip.beat) == ConductorMap(song).beatToSeconds(clip.beat) &&
              !valid(edit, clipTarget) && !valid(edit, loopTarget),
          "Equal net elapsed time concealed changed host tempo during beat-zero pre-roll");
    edit = song;
    edit.meters = {{1, 3, 4, 3.5}};
    check(!valid(edit, clipTarget) && !valid(edit, loopTarget), "A changed pickup and host bar meter passed review");
    lyria::AudioReferenceOrigin meterBefore, meterAfter;
    check(lyria::captureAudioReferenceOrigin(edit, owner.id, clip.id, clipSpan, meterBefore).wasOk(),
          "Could not capture the changed host meter fixture");
    edit.meters.push_back({20, 7, 8});
    check(lyria::captureAudioReferenceOrigin(edit, owner.id, clip.id, clipSpan, meterAfter).wasOk() && meterAfter == meterBefore,
          "An unrelated future meter changed the established render clock identity");
    edit = song;
    auto pad = meridian::PadSettings{};
    pad.tune = 3.5f;
    sampler.setPadSettings(0, pad);
    sampler.getStateInformation(state);
    edit.tracks[0].instrumentPlugin.state = state.toBase64Encoding();
    check(!valid(edit, clipTarget), "Changed Meridian state passed an already reviewed MIDI target");
    edit = song;
    edit.tracks[1].instrumentBus = 2;
    check(!valid(edit, clipTarget) && !valid(edit, loopTarget), "A mapped auxiliary instrument output change was ignored");

    edit = song;
    edit.tracks[0].instrumentPlugin = {"fixture VST3 instrument", "opaque-state"};
    edit.tracks[0].instrumentPlugin.classId = String::repeatedString("a9", 16);
    lyria::AudioReferenceOrigin pluginBefore, pluginAfter;
    check(lyria::captureAudioReferenceOrigin(edit, owner.id, clip.id, clipSpan, pluginBefore).wasOk(),
          "Hosted instrument state could not be captured without opening external libraries");
    edit.tracks[0].instrumentPlugin.classId = String::repeatedString("de", 16);
    check(lyria::captureAudioReferenceOrigin(edit, owner.id, clip.id, clipSpan, pluginAfter).wasOk() &&
              pluginAfter.sourceSHA256 != pluginBefore.sourceSHA256, "Hosted plugin class identity was omitted");

    auto paged = song;
    check(samplerFiles::collect(paged, paged.folder).wasOk() && paged.tracks[0].instrumentPlugin.state.isEmpty() &&
              paged.tracks[0].instrumentPlugin.samplerState && !paged.tracks[0].instrumentPlugin.samplerState->parts.empty(),
          "Could not externalize the MIDI instrument's managed sample state");
    lyria::AudioVariationTarget pageTarget;
    check(lyria::resolveAudioVariationTarget(paged, fromClip, pageTarget).wasOk(),
          "Moving unchanged inline instrument PCM into managed pages invalidated its source identity");

    song.tracks[0].name = "Renamed original MIDI";
    song.tracks[0].gain = .18f;
    song.tracks[0].pan = .82f;
    song.tracks[0].clips[2].notes[0].pitch = 51;
    song.loopStart = 32.;
    song.loopEnd = 36.;
    lyria::FittedCompPlan rejected;
    const lyria::TakeExcerpt clipSelection{clipTarget.source.source, {3500, 29000}};
    const lyria::TakeExcerpt loopSelection{loopTarget.source.source, {3500, 29000}};
    int clipLayer = -1, loopLayer = -1;
    const auto originalState = song.tracks[0].instrumentPlugin.state;
    check(lyria::planAudioVariationComp(song, fromClip, clipSelection, clipTarget, rejected).failed() &&
              lyria::fitAudioVariationLayer(song, fromClip, clipSelection, clipTarget, clipLayer).wasOk() && clipLayer == 2 &&
              lyria::fitAudioVariationLayer(song, fromLoop, loopSelection, loopTarget, loopLayer).wasOk() && loopLayer == 3 &&
              song.tracks[0].type == "midi" && song.tracks[0].instrumentPlugin.state == originalState &&
              song.tracks[0].clips[1].notes.size() == clip.notes.size() && song.tracks[0].clips[1].controls.size() == clip.controls.size(),
          "Fitting a MIDI-derived variant modified its editable instrument or followed the moved current loop");
    check(song.tracks[2].clips.front().beat == clipSpan.getStart() && song.tracks[2].clips.front().length == clipSpan.getLength() &&
              song.tracks[3].clips.front().beat == loopSpan.getStart() && song.tracks[3].clips.front().length == loopSpan.getLength(),
          "The fitted child layers did not retain the original reviewed MIDI ranges");

    const auto archive = scratch.getChildFile("MIDI reference returns.undercutpack");
    const auto restored = scratch.getChildFile("Portable MIDI reference returns");
    File manifest;
    Session recalled;
    check(saveSession(song).wasOk() && projectTransfer::pack(song, {}, archive, false).wasOk() &&
              projectTransfer::unpack(archive, restored, manifest).wasOk() && loadSession(manifest, recalled).wasOk() &&
              recalled.tracks.size() == 4 && recalled.tracks[0].instrumentPlugin.samplerState &&
              recalled.tracks[0].clips[1].notes.size() == 3 && recalled.tracks[0].clips[1].controls.size() == 3,
          "Working restore lost the editable instrument, managed PCM or either fitted layer");
    const auto recovered = lyria::library(restored);
    check(recovered.size() == 2, "Working restore lost its two linked Stable Audio takes");
    for (const auto& take : recovered)
        check(lyria::resolveAudioVariationTarget(recalled, take, pageTarget).wasOk() && pageTarget.origin.kind == Kind::instrument,
              "Reopened managed MIDI source did not authenticate the exact saved origin");
    const auto part = paged.tracks[0].instrumentPlugin.samplerState->parts.front();
    const auto page = paged.folder.getChildFile(samplerFiles::pathFor(part));
    MemoryBlock pageBytes;
    check(lyria::resolveAudioVariationTarget(paged, fromClip, pageTarget).wasOk() && page.loadFileAsData(pageBytes) && !pageBytes.isEmpty(),
          "Could not prepare a managed sampler page stale guard test");
    static_cast<char*>(pageBytes.getData())[pageBytes.getSize() - 1] ^= 1;
    check(page.replaceWithData(pageBytes.getData(), pageBytes.getSize()) && !valid(paged, pageTarget) &&
              lyria::resolveAudioVariationTarget(paged, fromClip, pageTarget).failed(),
          "Changed managed instrument PCM passed live and reopened source guards");
}
} // namespace

void stableAudioRetrievalRetryChecks()
{
    using namespace std::chrono;
    const auto scratch = File::getSpecialLocation(File::tempDirectory).getNonexistentChildFile("Undercut Stable retrieval QA", {});
    const ScopeGuard cleanup{[&] { scratch.deleteRecursively(); }};
    const auto id = String::repeatedString("ad", 32);
    const auto accepted = "{\"id\":\"" + id + "\"}";
    const auto source = localWave();
    const auto brief = oneShot();
    const auto verifyPoll = [&](const HttpRequest& request, const String& key) {
        check(request.method == HttpMethod::get && request.url == "https://api.stability.ai/v2beta/audio/results/" + id &&
                  request.body.getSize() == 0 && key == testKey,
              "A retrieval retry changed the accepted job, reuploaded, or switched credentials.");
    };
    const auto wait = [&](Job& worker) { await([&] { return !worker.busy(); }, "The mock retrieval did not finish."); };
    const auto complete = [](Result, lyria::Take) {};

    const auto restored = project(scratch, "Temporary retrieval failures");
    int submits = 0, polls = 0;
    Clock::time_point retryIssued;
    Job retrieval([&](const HttpRequest& request, const String& key, HttpResponse& response, const std::function<bool()>&) {
        if (request.method == HttpMethod::post)
        {
            ++submits;
            json(response, 202, accepted);
            return Result::ok();
        }
        verifyPoll(request, key);
        check(readRecord(restored)["remoteJobId"].toString() == id, "The accepted ID was not committed before polling.");
        switch (++polls)
        {
            case 1: return Result::fail("Mock connection lost.");
            case 2:
                json(response, 503, "{}");
                response.headers.set("retry-after", "1");
                retryIssued = Clock::now();
                return Result::ok();
            case 3:
                check(Clock::now() - retryIssued >= milliseconds(995), "The GET ignored Retry-After.");
                json(response, 429, "{}");
                response.headers.set("Retry-After", "0");
                return Result::ok();
            case 4:
                json(response, 202, "{}");
                return Result::ok();
            case 5:
                response.status = 200;
                response.headers.set("Content-Type", "audio/wav");
                response.body = MemoryBlock(source.getData(), 128);
                return Result::fail("Mock incomplete audio download.");
            default:
                response.status = 200;
                response.headers.set("Content-Type", "audio/wav");
                response.body = source;
                return Result::ok();
        }
    }, milliseconds(0));
    check(retrieval.start(restored, brief, testKey, complete), "Could not start the intermittent retrieval fixture.");
    wait(retrieval);
    const auto delivered = lyria::library(restored);
    const auto receipt = readRecord(restored);
    check(submits == 1 && polls == 6 && delivered.size() == 1 &&
              receipt["status"].toString() == "completed" && !receipt.hasProperty("reason") &&
              receipt["remoteJobId"].toString() == id && SHA256(delivered.front().audio) == SHA256(source),
          "An intermittent GET resubmitted, lost the job, or published a partial/duplicate take.");

    for (const int status : {0, 401, 404, 503})
    {
        const auto failed = project(scratch, "GET failure " + String(status));
        int posts = 0, gets = 0;
        Job worker([&](const HttpRequest& request, const String& key, HttpResponse& response, const std::function<bool()>&) {
            if (request.method == HttpMethod::post)
            {
                ++posts;
                json(response, 202, accepted);
                return Result::ok();
            }
            verifyPoll(request, key);
            ++gets;
            if (status == 0) return Result::fail("Mock disconnected.");
            json(response, status, "{}");
            // A response over the supported size is permanent, even if the HTTP code is transient.
            if (status == 503) response.body.setSize(65 * 1024);
            return Result::ok();
        }, milliseconds(0));
        check(worker.start(failed, brief, testKey, complete), "Could not start the bounded retrieval fixture.");
        wait(worker);
        const auto record = readRecord(failed);
        check(posts == 1 && gets == (status == 0 ? 4 : 1) &&
                  record["status"].toString() == "failed" && record["remoteJobId"].toString() == id &&
                  recoverableJobs(failed).size() == 1 && lyria::library(failed).empty() &&
                  (status != 0 || record["reason"].toString().contains("Recover take")),
              "The retrieval did not stop at its retry bound, retried a permanent failure, or lost the receipt.");
    }

    for (const auto& retryHeader : {String{}, String("Thu, 31 Dec 2099 23:59:59 GMT")})
    {
        const auto limited = project(scratch, retryHeader.isEmpty() ? "Default rate limit" : "Dated rate limit");
        std::atomic<int> gets{0};
        Job throttled([&](const HttpRequest& request, const String& key, HttpResponse& response, const std::function<bool()>&) {
            if (request.method == HttpMethod::post) json(response, 202, accepted);
            else
            {
                verifyPoll(request, key);
                json(response, retryHeader.isEmpty() ? 429 : 503, "{}");
                if (retryHeader.isNotEmpty()) response.headers.set("Retry-After", retryHeader);
                ++gets;
            }
            return Result::ok();
        }, milliseconds(0));
        check(throttled.start(limited, brief, testKey, complete), "Could not start the cancellation fixture.");
        await([&] { return gets != 0; }, "The mock never applied its rate limit.");
        Thread::sleep(60);
        check(gets == 1 && throttled.busy(), "A long provider wait sent a premature GET.");
        throttled.cancelRequest();
        wait(throttled);
        const auto record = readRecord(limited);
        check(gets == 1 && record["status"].toString() == "cancelled" && record["remoteJobId"].toString() == id &&
                  recoverableJobs(limited).size() == 1, "Cancellation did not wake the retry wait and preserve retrieval.");
    }

    const auto uncertain = project(scratch, "Unconfirmed POST");
    int exchanges = 0;
    Job noResubmit([&](const HttpRequest& request, const String&, HttpResponse& response, const std::function<bool()>&) {
        check(request.method == HttpMethod::post, "An unacknowledged submission sent a GET.");
        ++exchanges;
        json(response, 503, "{}");
        response.headers.set("Retry-After", "0");
        return Result::ok();
    }, milliseconds(0));
    check(noResubmit.start(uncertain, brief, testKey, complete), "Could not start the unconfirmed submission fixture.");
    wait(noResubmit);
    check(exchanges == 1 && readRecord(uncertain)["status"].toString() == "failed" &&
              recoverableJobs(uncertain).empty() && lyria::library(uncertain).empty(),
          "The worker retried a POST or treated an unconfirmed submission as an accepted job.");
}

void stableAudioChecks()
{
    stableAudioRetrievalRetryChecks();
    const auto scratch = File::getSpecialLocation(File::tempDirectory).getNonexistentChildFile("Undercut Stable Audio QA", {});
    const ScopeGuard cleanup{[&] { scratch.deleteRecursively(); }};
    const auto generationId = String::repeatedString("ad", 32);
    const auto accepted = "{\"id\":\"" + generationId + "\"}";
    const auto wave = localWave();
    conditionedAudioChecks(scratch, wave, generationId);
    audioVariationReturnChecks(scratch, wave, generationId);
    instrumentReferenceChecks(scratch, wave, generationId);
    const MemoryBlock mp3(StudioFixtureData::shortstereotone_mp3, size_t(StudioFixtureData::shortstereotone_mp3Size));
    auto hit = oneShot();
    Preview shot;
    check(preview(hit, shot).wasOk() && shot.seconds == 1. && shot.requestedFormat == "MP3" &&
              shot.prompt.startsWith("TrackType: SFX") && shot.prompt.contains(hit.direction),
          "One-shot preview lost the mode, format, duration or UTF-8 text");
    auto badHit = hit;
    badHit.seconds = 16;
    check(preview(badHit, shot).failed(), "Stable Audio accepted a one-shot beyond sampler bounds");
    badHit = hit;
    badHit.direction = String::repeatedString("Long sample direction. ", 500);
    badHit.scoreGuide = String::repeatedString("Lengthy guide text. ", 500);
    badHit.rhythmGuide.text = String::repeatedString("Lengthy rhythm instructions. ", 500);
    check(preview(badHit, shot).failed(), "Stable Audio accepted an oversized prompt");
    auto noLyria = hit;
    noLyria.provider = lyria::GenerationProvider::lyria;
    check(preview(noLyria, shot).failed() && lyria::requestBody(hit).isVoid(),
          "Provider preview allowed crossover between Google and Stability");

    Session song;
    song.folder = project(scratch, "Pocket");
    song.bpm = 126.25;
    song.bars = 4;
    song.loopStart = 1.;
    song.loopEnd = 9.;
    lyria::InstrumentPartTarget target;
    check(lyria::describeInstrumentPart(song, lyria::InstrumentRole::bass, lyria::InstrumentPartScope::loop, {}, target).wasOk(),
          "Could not describe the Stable Audio loop target");
    lyria::Brief loop;
    check(lyria::draftInstrumentPart(song, target, loop).wasOk(), "Could not draft the Stable Audio loop target");
    loop.provider = lyria::GenerationProvider::stableAudio;
    loop.instrumentSource = lyria::InstrumentSource::loop;
    loop.direction = String::fromUTF8("Short analog bass with F\u266f stabs and breathing room.\nAnswer the kick. ") + testKey;
    loop.key = "F# Dorian";
    loop.scoreGuide = "Producer-approved 0.75-quarter rest before the answer.";
    Preview reviewed;
    check(preview(loop, reviewed, testKey).wasOk() && reviewed.seconds == target.timing.seconds &&
              reviewed.prompt.startsWith("TrackType: Instrument") && reviewed.prompt.contains("126.250") &&
              reviewed.prompt.contains(loop.scoreGuide) && !reviewed.prompt.contains(testKey),
          "Stable Audio loop preview changed the conductor range or exposed unapproved data");

    const auto deliver = [&](const File& folder, const lyria::Brief& brief, const Preview& expected,
                             const MemoryBlock& media, const String& mime, const char* extension)
    {
        std::atomic<int> posts{0}, polls{0};
        Job job([&](const HttpRequest& request, const String& key, HttpResponse& response, const std::function<bool()>&) {
            check(key == testKey && request.accept == "audio/*", "Stable Audio worker lost authentication scope or Accept");
            if (request.method == HttpMethod::post)
            {
                ++posts;
                const auto body = request.body.toString();
                const auto boundary = request.contentType.fromFirstOccurrenceOf("boundary=", false, false);
                const auto duration = body.fromFirstOccurrenceOf("name=\"duration\"\r\n\r\n", false, false)
                                          .upToFirstOccurrenceOf("\r\n", false, false);
                check(request.url == stableAudio::endpoint && boundary.isNotEmpty() &&
                          body.startsWith("--" + boundary + "\r\n") && body.endsWith("--" + boundary + "--\r\n") &&
                          body.contains("name=\"model\"\r\n\r\nstable-audio-3\r\n") &&
                          body.contains("name=\"prompt\"\r\n\r\n" + expected.prompt + "\r\n") &&
                          body.contains("name=\"output_format\"\r\n\r\n" + expected.requestedFormat.toLowerCase() + "\r\n") &&
                          std::abs(duration.getDoubleValue() - expected.seconds) < 1e-8 &&
                          SHA256(request.body).toHexString() == expected.payloadSHA256 && !body.contains(testKey),
                      "Stable Audio multipart request did not match its exact reviewed fields");
                json(response, 202, accepted);
            }
            else
            {
                check(request.url == "https://api.stability.ai/v2beta/audio/results/" + generationId &&
                          request.body.getSize() == 0 && request.contentType.isEmpty() &&
                          readRecord(folder)["remoteJobId"].toString() == generationId,
                      "Stable Audio polled before retaining a valid fixed-host job");
                if (++polls == 1) json(response, 202, "{\"status\":\"in-progress\"}");
                else
                {
                    response.status = 200;
                    response.headers.set("Content-Type", mime);
                    response.headers.set("Seed", "12345");
                    response.headers.set("Finish-Reason", "SUCCESS");
                    response.body = media;
                }
            }
            return Result::ok();
        }, std::chrono::milliseconds(0));
        check(job.start(folder, brief, testKey, [](Result, lyria::Take) {}), "Stable Audio worker did not start");
        await([&] { return !job.busy(); }, "Stable Audio worker did not finish a local request");
        const auto history = readRecord(folder);
        check(posts == 1 && polls == 2 && history["status"].toString() == "completed" &&
                  history["remoteJobId"].toString() == generationId &&
                  history["payloadSHA256"].toString() == expected.payloadSHA256 &&
                  int64(history["serviceSeed"]) == 12345 && history["serviceFinishReason"].toString() == "SUCCESS",
              "Stable Audio did not complete one submitted job with verified provenance");
        const auto takes = lyria::library(folder);
        MemoryBlock landed;
        check(takes.size() == 1 && takes.front().brief.provider == lyria::GenerationProvider::stableAudio &&
                  takes.front().brief.instrumentSource == brief.instrumentSource &&
                  takes.front().audio.hasFileExtension(extension) &&
                  takes.front().audio.loadFileAsData(landed) && landed == media,
              "Stable Audio did not keep the exact WAV or MP3 in the ordinary take library");
    };
    deliver(song.folder, loop, reviewed, wave, "audio/mpeg", ".wav");

    Session phrase = song;
    phrase.folder = project(scratch, "Selected MIDI phrase");
    phrase.tempos = {{0., 126.25, true}, {8., 119.5, false}};
    auto bass = makeTrack("midi", "Written bass", 0);
    Clip midi;
    midi.name = "Bass pickup";
    midi.beat = 5.25;
    midi.length = 5.5;
    midi.notes = {{30, .125, .625, .9f}, {33, 1.75, .25, .68f}, {28, 4.25, .75, .81f}};
    bass.clips.push_back(midi);
    phrase.tracks.push_back(bass);
    const lyria::PartFitClipRange address{bass.id, midi.id};
    const Range<double> phraseBeats{midi.beat, midi.beat + midi.length};
    const ConductorMap phraseClock(phrase);
    auto phraseBrief = loop;
    lyria::InstrumentPartTarget clipRange;
    lyria::PartScoreDraft written;
    check(lyria::describeInstrumentPartClipFit(phrase, lyria::InstrumentRole::bass, address, clipRange).wasOk() &&
              lyria::draftInstrumentPart(phrase, clipRange, phraseBrief).wasOk() &&
              lyria::partScoreGuide(phrase, phraseBeats, bass.id, midi.id, written).wasOk(),
          "Could not draft Stable Audio from the selected MIDI clip");
    phraseBrief.scoreGuide = written.text + "\nKeep the offbeat answer short.";
    phraseBrief.partScore = written.source;
    Preview phraseRequest;
    check(lyria::validatePartScore(phrase, phraseBrief).wasOk() &&
              preview(phraseBrief, phraseRequest, testKey).wasOk() &&
              phraseRequest.seconds == phraseClock.secondsBetween(phraseBeats.getStart(), phraseBeats.getEnd()) &&
              phraseRequest.prompt.contains("5.5000 quarter notes") && phraseRequest.prompt.contains("119.500") &&
              phraseRequest.prompt.contains("F#1/0.625") && phraseRequest.prompt.contains(phraseBrief.scoreGuide) &&
              !phraseRequest.prompt.contains(bass.id) && !phraseRequest.prompt.contains(midi.id) &&
              !phraseRequest.prompt.contains(written.source.sourceSHA256),
          "Clip-targeted preview lost exact tempo, approved MIDI notes, or private source boundaries");
    auto changed = phrase;
    changed.tracks.front().clips.front().notes.front().beat += .125;
    check(lyria::validatePartScore(changed, phraseBrief).failed(), "A changed note left its stale clip score eligible");
    changed = phrase;
    changed.tracks.front().clips.front().beat += .25;
    Range<double> fitBeats;
    check(lyria::instrumentPartBounds(changed, phraseBrief, fitBeats, &clipRange).failed(),
          "A moved clip left its stale request range eligible");
    deliver(phrase.folder, phraseBrief, phraseRequest, wave, "audio/wav", ".wav");
    const auto takes = lyria::library(phrase.folder);
    check(takes.front().brief.instrumentPart == std::optional{clipRange} &&
              lyria::instrumentPartBounds(phrase, takes.front().brief, fitBeats).wasOk() && fitBeats == phraseBeats,
          "The returned take did not keep the reviewed clip's timing");

    lyria::Draft savedPhrase, recalledPhrase;
    const auto phraseArchive = scratch.getChildFile("Clip brief.undercutpack");
    const auto phraseRestore = scratch.getChildFile("Restored clip brief");
    File phraseManifest;
    Session recalled;
    check(lyria::saveDraft(phrase.folder, phraseBrief, savedPhrase, testKey).wasOk() &&
              projectTransfer::pack(phrase, {}, phraseArchive, false).wasOk() &&
              projectTransfer::unpack(phraseArchive, phraseRestore, phraseManifest).wasOk() &&
              loadSession(phraseManifest, recalled).wasOk() &&
              lyria::readDraft(phraseRestore, phraseRestore.getChildFile(savedPhrase.file.getRelativePathFrom(phrase.folder)),
                               recalledPhrase).wasOk() && recalledPhrase.brief.instrumentPart == std::optional{clipRange} &&
              lyria::validatePartScore(recalled, recalledPhrase.brief).wasOk(),
          "Working transfer lost the clip-targeted draft or its approved score link");
    auto package = scratch.getChildFile("Clip brief.undercutdraft");
    lyria::Draft imported;
    check(lyria::exportDraft(phrase.folder, savedPhrase.file, package, testKey).wasOk() &&
              !package.loadFileAsString().contains(midi.id) &&
              lyria::importDraft(song.folder, package, imported).wasOk() && imported.brief.instrumentPart &&
              !imported.brief.instrumentPart->fitClip && !imported.brief.partScore &&
              imported.brief.scoreGuide == phraseBrief.scoreGuide,
          "Standalone draft transfer lost the approved text or retained another project's clip link");

    check(preview(hit, shot).wasOk(), "Could not preview the local sampler hit");
    deliver(project(scratch, "Sampler hit"), hit, shot, mp3, "audio/mpeg", ".mp3");

    const auto reject = [&](const File& folder, int status, const String& document, const String& expected)
    {
        std::atomic<int> exchanges{0};
        Job job([&](const HttpRequest& request, const String&, HttpResponse& response, const std::function<bool()>&) {
            ++exchanges;
            check(request.method == HttpMethod::post, "Stable Audio unexpectedly reused a rejected submission");
            json(response, status, document);
            return Result::ok();
        }, std::chrono::milliseconds(0));
        check(job.start(folder, hit, testKey, [](Result, lyria::Take) {}), "Could not start the negative fixture");
        await([&] { return !job.busy(); }, "Negative fixture stalled");
        const auto history = readRecord(folder);
        check(exchanges == 1 && history["status"].toString() == "failed" &&
                  history["reason"].toString().contains(expected) && lyria::library(folder).empty() &&
                  recoverableJobs(folder).empty(),
              "Stable Audio did not reject an unsafe ID or known provider error");
    };
    reject(project(scratch, "Unsafe ID"), 202, "{\"id\":\"https://another.invalid/file\"}", "usable generation ID");
    reject(project(scratch, "No credits"), 402, "{\"errors\":[\"" + String(testKey) + "\"]}", "insufficient credits");

    const auto stopped = project(scratch, "Stopped work");
    std::atomic<int> posts{0}, polls{0};
    Job cancelJob([&](const HttpRequest& request, const String&, HttpResponse& response, const std::function<bool()>& stop) {
        if (request.method == HttpMethod::post)
        {
            ++posts;
            json(response, 202, accepted);
        }
        else
        {
            ++polls;
            await(stop, "Cancellation did not reach the Stable Audio transport");
            return Result::fail("Local cancellation test");
        }
        return Result::ok();
    });
    check(cancelJob.start(stopped, hit, testKey, [](Result, lyria::Take) {}), "Could not start cancellable stable fixture");
    await([&] { return polls != 0; }, "Stable Audio job never reached its pending request");
    cancelJob.cancelRequest();
    await([&] { return !cancelJob.busy(); }, "Canceling did not finish the local Stable Audio job");
    const auto history = readRecord(stopped);
    check(posts == 1 && polls == 1 && history["status"].toString() == "cancelled" &&
              history["remoteJobId"].toString() == generationId && lyria::library(stopped).empty(),
          "Stable Audio cancellation resubmitted, lost the accepted ID, or saved a take");

    const auto interrupted = project(scratch, "Canceled during acknowledgement");
    std::atomic<bool> acknowledged{false};
    std::atomic<int> requests{0};
    Job cancelOnAccept([&](const HttpRequest& request, const String&, HttpResponse& response,
                           const std::function<bool()>& stop) {
        ++requests;
        check(request.method == HttpMethod::post, "Cancellation during acknowledgement sent a poll");
        json(response, 202, accepted);
        acknowledged = true;
        await(stop, "Cancellation did not reach the Stable Audio submission");
        return Result::ok();
    });
    check(cancelOnAccept.start(interrupted, hit, testKey, [](Result, lyria::Take) {}),
          "Could not start canceled acknowledgement fixture");
    await([&] { return acknowledged.load(); }, "Submission acknowledgement was never observed");
    cancelOnAccept.cancelRequest();
    await([&] { return !cancelOnAccept.busy(); }, "Canceling an acknowledgement did not stop the worker");
    const auto cancelledAcceptance = readRecord(interrupted);
    check(requests == 1 && cancelledAcceptance["status"].toString() == "cancelled" &&
              cancelledAcceptance["remoteJobId"].toString() == generationId && lyria::library(interrupted).empty(),
          "Canceling during a completed submission lost the acknowledged ID or polled again");

    std::atomic<int> interruptedPolls{0};
    Job disconnected([&](const HttpRequest& request, const String&, HttpResponse&, const std::function<bool()>&) {
        check(request.method == HttpMethod::get, "Recovering an interrupted job submitted a new request");
        ++interruptedPolls;
        return Result::fail("Fixture connection lost.");
    }, std::chrono::milliseconds(0));
    check(disconnected.resume(interrupted, cancelledAcceptance["id"].toString(), testKey, [](Result, lyria::Take) {}),
          "Could not simulate losing the recovery connection");
    await([&] { return !disconnected.busy(); }, "Disconnected recovery did not stop");
    check(interruptedPolls == 4 && readRecord(interrupted)["status"].toString() == "failed" &&
              readRecord(interrupted)["remoteJobId"].toString() == generationId &&
              recoverableJobs(interrupted).size() == 1 && lyria::library(interrupted).empty(),
          "A failed GET made the paid request unrecoverable");

    Session pendingProject;
    pendingProject.folder = interrupted;
    pendingProject.name = "Portable accepted job";
    const auto pendingArchive = scratch.getChildFile("Pending job.undercutpack");
    const auto restoredProject = scratch.getChildFile("Restored pending job");
    File restoredManifest;
    check(saveSession(pendingProject).wasOk() &&
              projectTransfer::pack(pendingProject, {}, pendingArchive, false).wasOk() &&
              projectTransfer::unpack(pendingArchive, restoredProject, restoredManifest).wasOk(),
          "Could not create a strict Working copy of an accepted request");
    const auto portablePending = recoverableJobs(restoredProject);
    check(portablePending.size() == 1 && portablePending.front().requestId == cancelledAcceptance["id"].toString(),
          "Strict Working restore lost the accepted job");
    std::atomic<int> portableGets{0};
    Job portableRecovery([&](const HttpRequest& request, const String&, HttpResponse& response, const std::function<bool()>&) {
        check(request.method == HttpMethod::get && request.url.endsWith("/" + generationId),
              "The restored project resubmitted or polled a different provider job");
        ++portableGets;
        response.status = 200;
        response.headers.set("Content-Type", "audio/wav");
        response.body = wave;
        return Result::ok();
    }, std::chrono::milliseconds(0));
    check(portableRecovery.resume(restoredProject, portablePending.front().requestId, testKey, [](Result, lyria::Take) {}),
          "Could not start recovery in a restored Working project");
    await([&] { return !portableRecovery.busy(); }, "Portable project recovery timed out");
    check(portableGets == 1 && readRecord(restoredProject)["status"].toString() == "completed",
          "The restored project did not finish its accepted request");
    Session restoredSession;
    const auto completedArchive = scratch.getChildFile("Completed recovered job.undercutpack");
    check(loadSession(restoredManifest, restoredSession).wasOk(), "Could not reopen the arrangement after job recovery");
    const auto updatedPath = restoredProject.getChildFile("Sources/Generations/Requests/" + portablePending.front().requestId + ".json");
    MemoryBlock receiptBytes;
    auto editedReceipt = readRecord(restoredProject);
    const auto extraPrompt = editedReceipt["prompt"].toString() + " Edited after recovery.";
    editedReceipt.getDynamicObject()->setProperty("prompt", extraPrompt);
    const auto alteredArchive = scratch.getChildFile("Do not package edited recovered request.undercutpack");
    check(updatedPath.loadFileAsData(receiptBytes) &&
              updatedPath.replaceWithText(JSON::toString(editedReceipt, false, 17)) &&
              projectTransfer::pack(restoredSession, {}, alteredArchive, false).failed() && !alteredArchive.exists() &&
              updatedPath.replaceWithData(receiptBytes.getData(), receiptBytes.getSize()),
          "An edited canonical receipt bypassed the snapshotted request hash by keeping the revision history");
    check(projectTransfer::pack(restoredSession, {}, completedArchive, false).wasOk(),
          "Strict Working repack rejected the recovered request's legitimate receipt update");
    File checkedManifest;
    Session checkedCopy;
    const auto checkedFolder = scratch.getChildFile("Reopened recovered job");
    check(projectTransfer::unpack(completedArchive, checkedFolder, checkedManifest).wasOk() &&
              loadSession(checkedManifest, checkedCopy).wasOk(),
          "A repack after recovery lost the completed project");
    const auto checkedTakes = lyria::library(checkedFolder);
    check(checkedTakes.size() == 1 && SHA256(checkedTakes.front().audio) == SHA256(wave) &&
              JSON::toString(readRecord(checkedFolder), true) == JSON::toString(readRecord(restoredProject), true),
          "The repacked project lost the exact recovered audio or updated request");
    const auto rejectedArchive = scratch.getChildFile("Reject altered pinned media.undercutpack");
    for (const auto& file : {checkedTakes.front().audio, checkedTakes.front().directory.getChildFile("take.json"),
                            checkedFolder.getChildFile("Sources/Generations/Requests/" + portablePending.front().requestId + ".json")})
    {
        MemoryBlock previous;
        check(file.loadFileAsData(previous) && file.appendText(" \n", false) &&
                  projectTransfer::pack(checkedCopy, {}, rejectedArchive, false).failed() && !rejectedArchive.exists() &&
                  file.replaceWithData(previous.getData(), previous.getSize()),
              "Strict Working repack ignored altered take, audio or an unrecorded receipt edit");
    }

    const auto pending = recoverableJobs(stopped);
    check(pending.size() == 1 && pending.front().requestId == history["id"].toString() &&
              pending.front().title == hit.title && pending.front().status == "cancelled",
          "The stopped Stable Audio job did not reappear in the project's recovery list");
    const auto id = pending.front().requestId;
    std::atomic<int> recoveryPolls{0}, repeatRequests{0};
    std::atomic<bool> allowDelivery{false};
    Job recovery([&](const HttpRequest& request, const String& key, HttpResponse& response, const std::function<bool()>& stop) {
        check(request.method == HttpMethod::get && key == testKey && request.body.getSize() == 0 &&
                  request.url == "https://api.stability.ai/v2beta/audio/results/" + generationId,
              "Recovering a saved job submitted again or polled a different URL");
        if (++recoveryPolls == 1) json(response, 202, "{\"status\":\"in-progress\"}");
        else
        {
            await([&] { return allowDelivery.load() || stop(); }, "Could not finish the shared recovery fixture");
            response.status = 200;
            response.headers.set("Content-Type", "application/wav");
            response.body = wave;
        }
        return Result::ok();
    }, std::chrono::milliseconds(0));
    Job repeat([&](const HttpRequest&, const String&, HttpResponse&, const std::function<bool()>&) {
        ++repeatRequests;
        return Result::fail("This request should be recovered from local records.");
    });
    check(recovery.resume(stopped, id, testKey, [](Result, lyria::Take) {}), "Could not resume a canceled job");
    await([&] { return recoveryPolls == 2; }, "Recovery did not poll the accepted job");
    check(repeat.resume(stopped, id, testKey, [](Result, lyria::Take) {}), "Could not exercise concurrent recovery");
    await([&] { return !repeat.busy(); }, "Concurrent recovery did not release its worker");
    check(repeatRequests == 0 && readRecord(stopped)["status"].toString() == "cancelled",
          "Concurrent recovery sent a second GET or changed the active receipt");
    allowDelivery = true;
    await([&] { return !recovery.busy(); }, "Recovered audio did not finish");
    const auto resumed = readRecord(stopped);
    const auto saved = lyria::library(stopped);
    check(saved.size() == 1 && saved.front().directory.getFileName() == "stable-" + id &&
              resumed["status"].toString() == "completed" && !resumed.hasProperty("reason") &&
              resumed["audioDeliveries"][0]["reportedMimeType"].toString() == "application/wav" &&
              SHA256(saved.front().audio) == SHA256(wave) && recoverableJobs(stopped).empty(),
          "GET-only recovery did not finish the original receipt and save the exact audio once");
    check(repeat.resume(stopped, id, {}, [](Result, lyria::Take) {}), "Could not revisit an already completed job");
    await([&] { return !repeat.busy(); }, "Completed recovery did not finish locally");
    check(repeatRequests == 0 && lyria::library(stopped).size() == 1 &&
              JSON::toString(resumed, true) == JSON::toString(readRecord(stopped), true),
          "Revisiting a completed job sent a request or changed its receipt");

    const auto damaged = project(scratch, "Saved before receipt commit");
    lyria::Receipt beforeExit;
    lyria::Take kept;
    check(lyria::beginProviderReceipt(damaged, hit, {stableAudio::model, stableAudio::endpoint, shot.prompt, shot.payloadSHA256},
                                       beforeExit, testKey).wasOk() &&
              lyria::rememberProviderJob(beforeExit, generationId).wasOk() &&
              lyria::receiveProviderAudio(damaged, hit, mp3, "audio/mpeg", generationId, kept, beforeExit).wasOk(),
          "Could not fixture a crash between source and receipt commits");
    const auto oldDirectory = kept.directory.getSiblingFile(Uuid().toString());
    check(kept.directory.moveFileTo(oldDirectory), "Could not fixture an older existing random take directory");
    const auto incomplete = readRecord(damaged);
    check(incomplete["status"].toString() == "submitted" && !incomplete.hasProperty("takeIds"),
          "The crash fixture already finalized its request");
    check(repeat.resume(damaged, incomplete["id"].toString(), {}, [](Result, lyria::Take) {}),
          "Could not reconcile the already committed local source");
    await([&] { return !repeat.busy(); }, "Reconciliation did not finish");
    const auto reconciled = readRecord(damaged);
    check(repeatRequests == 0 && lyria::library(damaged).size() == 1 &&
              reconciled["status"].toString() == "completed" &&
              reconciled["takeId"].toString() == oldDirectory.getFileName() &&
              reconciled["audioDeliveries"][0]["sha256"].toString() == SHA256(mp3).toHexString(),
          "Reconciliation did not reuse the existing legacy take and reconstruct its receipt locally");
}
} // namespace studio
