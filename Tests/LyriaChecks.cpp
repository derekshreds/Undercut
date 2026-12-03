#include "../Source/AI/Lyria.h"
#include "../Source/AI/ScoreGuide.h"
#include "../Source/Model/Conductor.h"
#include "../Source/Model/Comp.h"
#include "../Source/Model/ClipGain.h"
#include "../Source/Model/BeatMapping.h"
#include "../Source/Model/Groove.h"
#include "../Source/Model/Elastic.h"
#include "../Source/Model/ProjectMedia.h"
#include "../Source/Model/ProjectTransfer.h"
#include "../Source/Model/SectionMarkers.h"
#include "../Source/Model/Timeline.h"
#include "../Source/Engine/ElasticAudio.h"
#include "../Source/Engine/Engine.h"
#include "../Source/Engine/MidiTakeCompare.h"
#include "../Source/Engine/ReferenceAudition.h"
#include "../Source/UI/ArrangementGuideEditor.h"
#include "../Source/UI/LyriaImageEditor.h"
#include "../Source/UI/ScoreGuideEditor.h"
#include "../Source/UI/TakeExcerptEditor.h"
#include <StudioFixtureData.h>
#include <juce_cryptography/juce_cryptography.h>
#include <filesystem>
#include <stdexcept>

namespace studio
{
using namespace juce;
namespace
{
void requireLyria(bool condition, const char *why)
{
    if (!condition)
        throw std::runtime_error(why);
}
var audioResponse(const MemoryBlock &bytes)
{
    auto response = JSON::parse(
        R"({"status":"completed","id":"fixture","steps":[{"type":"model_output","content":[{"type":"text","text":"Verse, then chorus"},{"type":"audio","mime_type":"audio/wav"}]}]})");
    auto &audio = response["steps"].getArray()->getReference(0)["content"].getArray()->getReference(1);
    audio.getDynamicObject()->setProperty("data", Base64::toBase64(bytes.getData(), bytes.getSize()));
    return response;
}

void checkSampleProvider(const File& temp, const MemoryBlock& wave)
{
    using Provider = lyria::GenerationProvider;
    using Source = lyria::InstrumentSource;
    Session song;
    song.folder = temp.getChildFile("Stable Audio sample");
    song.name = "Stable Audio sample";
    song.bpm = 125;
    song.bars = 4;
    song.loopEnd = 4.;
    requireLyria(createLayout(song.folder).wasOk() && saveSession(song).wasOk(),
                 "Could not create the local sample fixture");

    const String dummyCredential = "fixture-only-sample-credential";
    lyria::Brief brief;
    brief.provider = Provider::stableAudio;
    brief.instrumentSource = Source::oneShot;
    brief.title = "Short bass note";
    brief.direction = "Dry E1 bass note with a soft release. " + dummyCredential;
    brief.key = "E minor";
    brief.seconds = 2;
    String prompt;
    lyria::Receipt legacy;
    requireLyria(lyria::prepareSamplePrompt(brief, prompt, dummyCredential).wasOk() &&
                     prompt.contains("Dry E1 bass note") && prompt.contains("E minor") && !prompt.contains(dummyCredential) &&
                     lyria::requestBody(brief).isVoid() && lyria::beginReceipt(song.folder, brief, legacy).failed(),
                 "The sample brief used the wrong provider or leaked a credential");
    auto loop = brief;
    loop.instrumentSource = Source::loop;
    requireLyria(lyria::prepareSamplePrompt(loop, prompt, dummyCredential).failed(),
                 "A sample loop was approved without a reviewed target");
    lyria::InstrumentPartTarget target;
    requireLyria(lyria::describeInstrumentPart(song, lyria::InstrumentRole::bass, lyria::InstrumentPartScope::loop,
                                               {}, target).wasOk() &&
                     lyria::draftInstrumentPart(song, target, loop).wasOk() &&
                     lyria::prepareSamplePrompt(loop, prompt, dummyCredential).wasOk() &&
                     prompt.contains("Bass") && prompt.contains("125.000") && prompt.contains("1.9200 seconds"),
                 "The sample loop prompt omitted its exact reviewed time or role");
    lyria::Draft saved, reopened;
    requireLyria(lyria::saveDraft(song.folder, brief, saved, dummyCredential).wasOk() &&
                     lyria::readDraft(song.folder, saved.file, reopened).wasOk() &&
                     reopened.brief.provider == Provider::stableAudio && reopened.brief.instrumentSource == Source::oneShot &&
                     !saved.file.loadFileAsString().contains(dummyCredential),
                 "The sample draft did not safely preserve provider and kind");

    const String wireBytes = "fixture multipart bytes";
    const auto payloadSHA = SHA256(wireBytes.toRawUTF8(), wireBytes.getNumBytesAsUTF8()).toHexString();
    const lyria::ProviderReceiptSpec spec{
        "stable-audio-fixture", "https://audio.example.invalid/generate", "Dry E1. " + dummyCredential, payloadSHA
    };
    lyria::Receipt receipt;
    requireLyria(lyria::beginProviderReceipt(song.folder, brief, spec, receipt, dummyCredential).wasOk() &&
                     lyria::rememberProviderJob(receipt, "fixture-job").wasOk() &&
                     JSON::parse(receipt.path)["remoteJobId"].toString() == "fixture-job" &&
                     lyria::rememberProviderJob(receipt, "different-job").failed(),
                 "The submitted sample job did not retain its identity");
    lyria::Take take;
    auto conflicting = brief;
    conflicting.seconds += 1;
    MemoryBlock truncated(wave.getData(), wave.getSize() / 2);
    lyria::Receipt invalidReceipt;
    requireLyria(lyria::beginProviderReceipt(song.folder, brief, spec, invalidReceipt, dummyCredential).wasOk() &&
                     lyria::receiveProviderAudio(song.folder, brief, truncated, "audio/wav", "invalid-job", take,
                                                 invalidReceipt).failed() &&
                     lyria::finishReceipt(invalidReceipt, "failed", "Incomplete audio.").wasOk() &&
                     lyria::library(song.folder).empty(),
                 "Truncated provider audio published a sample take");
    requireLyria(lyria::receiveProviderAudio(song.folder, conflicting, wave, {}, "fixture-job", take, receipt).failed() &&
                     lyria::receiveProviderAudio(song.folder, brief, wave, {}, "different-job", take, receipt).failed() &&
                     lyria::library(song.folder).empty(),
                 "Wrong request or wrong job published a sample take");
    requireLyria(lyria::receiveProviderAudio(song.folder, brief, wave, "audio/mpeg", "fixture-job", take, receipt).wasOk() &&
                     lyria::receiveProviderAudio(song.folder, brief, wave, {}, "fixture-job", take, receipt).failed() &&
                     lyria::finishReceipt(receipt, "completed", {}, &take, "fixture-job").wasOk(),
                 "Provider audio could not be stored exactly once");
    const auto record = JSON::parse(receipt.path);
    const auto metadata = JSON::parse(take.directory.getChildFile("take.json"));
    const auto delivered = metadata["audioDelivery"];
    const auto audioSHA = SHA256(wave).toHexString();
    requireLyria(record["provider"].toString() == "stableAudio" && record["status"].toString() == "completed" &&
                     record["model"].toString() == spec.model && record["endpoint"].toString() == spec.endpoint &&
                     record["payloadSHA256"].toString() == payloadSHA && record["remoteJobId"].toString() == "fixture-job" &&
                     record["takeId"].toString() == take.directory.getFileName() &&
                     !record.hasProperty("interactionId") && !metadata.hasProperty("interaction") &&
                     !receipt.path.loadFileAsString().contains(dummyCredential) &&
                     metadata["provider"].toString() == "stableAudio" && metadata["model"].toString() == spec.model &&
                     metadata["remoteJobId"].toString() == "fixture-job" && delivered["sha256"].toString() == audioSHA &&
                     delivered["reportedMimeType"].toString() == "audio/mpeg" &&
                     delivered["actualMimeType"].toString() == "audio/wav" &&
                     int(delivered["frames"]) == 44100 && int(delivered["sampleRate"]) == 44100 &&
                     take.audio.getFileName() == "source.wav" && SHA256(take.audio).toHexString() == audioSHA,
                 "The sample receipt mislabeled native audio or lost its bytes and provenance");
    requireLyria(lyria::setRejected(song.folder, take, true).wasOk() && take.rejected &&
                     lyria::setRejected(song.folder, take, false).wasOk() && !take.rejected &&
                     lyria::setShortlisted(song.folder, take, true).wasOk() && take.shortlisted,
                 "The sample could not use routine take library controls");

    lyria::ExcerptSource source;
    int track = -1;
    requireLyria(lyria::inspectExcerptSource(song.folder, take, source).wasOk() &&
                     lyria::placeExcerptAtPlayhead(song, take, {source, {100, 22150}}, 2., track).wasOk() &&
                     track == 0 && song.tracks.size() == 1 && song.tracks.front().clips.size() == 1,
                 "The reviewed one-shot could not be placed from its original source");
    const auto& clip = song.tracks.front().clips.front();
    requireLyria(clip.beat == 2. && clip.timeLocked && !clip.elastic.enabled &&
                     std::abs(clip.offset - 100. / 44100.) < 1.e-10 &&
                     std::abs(ConductorMap(song).secondsBetween(clip.beat, clip.beat + clip.length) - .5) < 1.e-10,
                 "The one-shot placement changed natural duration or trim");
    const auto archive = temp.getChildFile("Stable Audio sample.undercutpack");
    const auto restored = temp.getChildFile("Restored Stable Audio sample");
    File manifest;
    Session reloaded;
    requireLyria(saveSession(song).wasOk() && projectTransfer::pack(song, {}, archive, false).wasOk() &&
                     projectTransfer::unpack(archive, restored, manifest).wasOk() &&
                     loadSession(manifest, reloaded).wasOk(),
                 "The sample project did not pass strict Working transfer");
    const auto takes = lyria::library(restored);
    requireLyria(takes.size() == 1 && takes.front().brief.provider == Provider::stableAudio &&
                     takes.front().brief.instrumentSource == Source::oneShot && takes.front().shortlisted &&
                     SHA256(takes.front().audio).toHexString() == audioSHA &&
                     SHA256(restored.getChildFile(receipt.path.getRelativePathFrom(song.folder))) == SHA256(receipt.path) &&
                     reloaded.tracks.size() == 1 && reloaded.tracks.front().clips.size() == 1,
                 "Working transfer lost the provider, source, placed clip or receipt");
    Clip stableComp;
    stableComp.file = "Sources/Audio/Original recording.wav";
    stableComp.takes = {{"recorded", "Recorded", stableComp.file, 0., 0., -1.},
                        {"generated", "Stable Audio", reloaded.tracks.front().clips.front().file, 0., .1, .5}};
    lyria::Take exactLane;
    requireLyria(lyria::placedTakeLaneSourcePath(stableComp, "recorded").isEmpty() &&
                     lyria::readPlacedTakeLaneSource(restored, stableComp, "generated", exactLane).wasOk() &&
                     exactLane.audio == takes.front().audio && exactLane.requestId == takes.front().requestId &&
                     exactLane.brief.provider == Provider::stableAudio,
                 "A selected Stable Audio lane did not reveal the exact saved provider take.");
}

void checkImageReferences(const File& temp, const MemoryBlock& audio)
{
    Session imageSession;
    imageSession.folder = temp.getChildFile("Image inspired song");
    imageSession.name = "Image inspired song";
    requireLyria(createLayout(imageSession.folder).wasOk() && saveSession(imageSession).wasOk(),
                 "Image fixture project could not be created");
    auto artwork = temp.getChildFile("Reference landscape.png");
    auto motif = temp.getChildFile("Reference colors.jpg");
    auto picture = [](const File& path, ImageFileFormat& format, int width, int height, Colour shade) {
        Image canvas(Image::ARGB, width, height, true);
        Graphics g(canvas);
        g.setColour(shade);
        g.fillRect(0, 0, width, height / 2);
        g.setColour(shade.brighter(.4f));
        g.fillEllipse(float(width) * .25f, float(height) * .20f, float(width) * .5f, float(height) * .7f);
        std::unique_ptr<OutputStream> destination = path.createOutputStream();
        requireLyria(destination && format.writeImageToStream(canvas, *destination), "Could not write the image fixture");
    };
    PNGImageFormat png;
    JPEGImageFormat jpeg;
    picture(artwork, png, 2100, 1050, Colour(0xff395985));
    picture(motif, jpeg, 123, 138, Colour(0xff972462));
    constexpr char privateMetadata[] = "do-not-copy-reference-trailer";
    requireLyria(artwork.appendData(privateMetadata, sizeof privateMetadata), "Could not add the private trailer fixture");
    lyria::ImageReference landscape, colours, same;
    requireLyria(lyria::collectImageReference(imageSession.folder, artwork, landscape).wasOk() &&
                     lyria::collectImageReference(imageSession.folder, motif, colours).wasOk() &&
                     lyria::collectImageReference(imageSession.folder, artwork, same).wasOk() &&
                     landscape.sha256 == same.sha256 && landscape.sha256 != colours.sha256 &&
                     landscape.width == 1600 && landscape.height == 800 && colours.width == 123,
                 "Image collection lost geometry or immutable deduplication");
    MemoryBlock landscapeBytes, colourBytes;
    requireLyria(lyria::readImageReference(imageSession.folder, landscape, landscapeBytes).wasOk() &&
                     lyria::readImageReference(imageSession.folder, colours, colourBytes).wasOk(),
                 "Could not read the collected copies");
    const auto* encodedStart = static_cast<const char*>(landscapeBytes.getData());
    const auto* encodedEnd = encodedStart + landscapeBytes.getSize();
    requireLyria(landscapeBytes.getSize() == size_t(landscape.bytes) && SHA256(landscapeBytes).toHexString() == landscape.sha256 &&
                     std::search(encodedStart, encodedEnd, privateMetadata, privateMetadata + sizeof privateMetadata - 1) == encodedEnd,
                 "A reference retained a private trailer or did not match its collected digest");

    lyria::Brief brief;
    brief.title = "Picture study";
    brief.images = {landscape, colours};
    var body;
    requireLyria(lyria::requestBody(brief).isVoid() && lyria::requestBody(imageSession.folder, brief, body).wasOk(),
                 "An image brief bypassed the project-aware request builder");
    const auto* parts = body["input"].getArray();
    requireLyria(parts && parts->size() == 3 && (*parts)[0]["type"].toString() == "text" &&
                     (*parts)[0]["text"].toString().startsWith("Compose music inspired by the attached images.") &&
                     body["response_format"]["mime_type"].toString() == "audio/wav" && !bool(body["store"]),
                 "Image-only creation did not preserve the text, WAV or stateless settings");
    for (int i = 0; i < int(brief.images.size()); ++i)
    {
        const auto& part = parts->getReference(i + 1);
        MemoryOutputStream data;
        requireLyria(part["type"].toString() == "image" && part["mime_type"].toString() == lyria::imageReferenceMime &&
                         Base64::convertFromBase64(data, part["data"].toString()) &&
                         SHA256(data.getMemoryBlock()).toHexString() == brief.images[size_t(i)].sha256,
                     "Submitted image order or verified JPEG bytes changed");
    }
    const auto payload = JSON::toString(body, true);
    const auto payloadDigest = SHA256(payload.toRawUTF8(), payload.getNumBytesAsUTF8()).toHexString();
    lyria::Receipt receipt;
    lyria::Take retained;
    requireLyria(lyria::beginReceipt(imageSession.folder, brief, receipt).wasOk() &&
                     lyria::receive(imageSession.folder, brief, audioResponse(audio), retained, &receipt).wasOk() &&
                     lyria::finishReceipt(receipt, "completed", {}, &retained).wasOk(),
                 "The image request and generated take could not be retained");
    const auto receiptText = receipt.path.loadFileAsString();
    requireLyria(JSON::parse(receiptText)["payloadSHA256"].toString() == payloadDigest &&
                     !receiptText.contains((*parts)[1]["data"].toString()) && !receiptText.contains(artwork.getFullPathName()),
                 "The request receipt changed the exact payload digest or exposed its bytes or external path");

    auto checkRecall = [&](const File& folder) {
        const auto results = lyria::library(folder);
        var recalled;
        requireLyria(results.size() == 1 && results.front().brief.images.size() == 2 &&
                         lyria::requestBody(folder, results.front().brief, recalled).wasOk() &&
                         JSON::toString(recalled, true) == payload,
                     "Image recall reconstructed a different request");
        projectMedia::Audit audit;
        auto session = imageSession;
        session.folder = folder;
        requireLyria(projectMedia::scan(session, audit).wasOk(), "Could not audit the image assets");
        const auto row = std::find_if(audit.entries.begin(), audit.entries.end(), [&](const auto& item) {
            return item.path == lyria::imageReferencePath(landscape);
        });
        requireLyria(row != audit.entries.end() && row->status == projectMedia::Status::verified &&
                         row->expectedSha256 == landscape.sha256 && row->usedBy.size() == 2 && !row->optional,
                     "The request and take no longer pin the recorded image bytes");
    };
    checkRecall(imageSession.folder);
    const auto archive = temp.getChildFile("Image inspiration.undercutpack");
    const auto reloaded = temp.getChildFile("Image study restored");
    File manifest;
    requireLyria(projectTransfer::pack(imageSession, {}, archive, false).wasOk() &&
                     artwork.deleteFile() && motif.deleteFile() &&
                     projectTransfer::unpack(archive, reloaded, manifest).wasOk() && manifest.existsAsFile(),
                 "Working project transfer lost the image assets");
    checkRecall(reloaded);

    Image validPreview = ImageFileFormat::loadFrom(landscapeBytes.getData(), landscapeBytes.getSize());
    requireLyria(validPreview.isValid() && validPreview.getWidth() == 1600 && validPreview.getHeight() == 800,
                 "The reviewed image isn't a readable copy of the submitted JPEG");
    int edits = 0;
    std::vector<lyria::ImageReference> applied;
    LyriaImageEditor editor(reloaded, brief.images, [&](auto items) { ++edits; applied = std::move(items); });
    Button *apply = nullptr, *remove = nullptr;
    for (auto* child : editor.getChildren())
        if (auto* button = dynamic_cast<Button*>(child))
        {
            if (button->getButtonText() == "Use images") apply = button;
            if (button->getButtonText() == "Remove") remove = button;
        }
    requireLyria(apply && remove, "Image editor actions are missing");
    const auto collected = reloaded.getChildFile(lyria::imageReferencePath(landscape));
    auto tampered = landscapeBytes;
    static_cast<char*>(tampered.getData())[tampered.getSize() / 2] ^= 1;
    requireLyria(collected.replaceWithData(tampered.getData(), tampered.getSize()), "Could not prepare the changed image fixture");
    var rejected;
    lyria::Receipt rejectedReceipt;
    apply->onClick();
    requireLyria(edits == 0 && lyria::requestBody(reloaded, brief, rejected).failed() && rejected.isVoid() &&
                     lyria::beginReceipt(reloaded, brief, rejectedReceipt).failed() && rejectedReceipt.path == File{},
                 "Changed reference media reached the draft or the submission receipt");
    remove->onClick();
    apply->onClick();
    requireLyria(edits == 1 && applied.size() == 1 && applied.front().sha256 == colours.sha256,
                 "Removing a damaged image did not leave the remaining reference usable");
}

void checkInstrumentPart(const File& temp, const MemoryBlock& audio)
{
    using Role = lyria::InstrumentRole;
    using Scope = lyria::InstrumentPartScope;
    Session song;
    song.folder = temp.getChildFile("Instrument part request");
    song.name = "Instrument part request";
    song.bars = 6;
    song.bpm = 127.25;
    song.tempos = {{0., 127.25, true}, {8., 131.75, false}};
    song.songStart = 0.;
    song.songEnd = 16.;
    song.loopStart = 4.5;
    song.loopEnd = 11.5;
    song.sections = {{"private-intro-id", "Intro", 0.}, {"private-drop-id", "Drop", 8.},
                     {"private-outro-id", "Outro", 16.}};
    requireLyria(createLayout(song.folder).wasOk(), "Could not collect the instrument part fixture");
    const ConductorMap clock(song);
    lyria::InstrumentPartTarget whole, loop, drop;
    requireLyria(lyria::describeInstrumentPart(song, Role::bass, Scope::song, {}, whole).wasOk() &&
                     whole.bars == 4 && whole.wholeBars && whole.variableTempo &&
                     whole.timing.startBeat == 0. && whole.timing.endBeat == 16. &&
                     whole.timing.bpm == 127.25 && whole.endBpm == 131.75 &&
                     lyria::describeInstrumentPart(song, Role::drums, Scope::loop, {}, loop).wasOk() &&
                     loop.bars == 2 && !loop.wholeBars && loop.timing.bpm == clock.tempoAt(4.5) &&
                     lyria::describeInstrumentPart(song, Role::bass, Scope::section, "private-drop-id", drop).wasOk() &&
                     drop.bars == 2 && drop.wholeBars && !drop.variableTempo && drop.timing.bpm == 131.75,
                 "Song, partial loop or named-section timing lost its exact quarter BPM and bar count");
    lyria::Brief brief;
    brief.key = "F minor";
    brief.scoreGuide = "Keep the written syncopated F and C melody in mind.";
    brief.instrumental = false;
    brief.lyrics = "Do not send old lyrics";
    requireLyria(lyria::draftInstrumentPart(song, whole, brief).wasOk() && brief.instrumentPart &&
                     *brief.instrumentPart == whole && brief.instrumental && brief.lyrics.isEmpty() &&
                     brief.title == "Bassline - Song" && brief.direction.contains("E1 to E3") &&
                     brief.bpm == 127.25 && brief.seconds == roundToInt(clock.secondsBetween(0., 16.)),
                 "Building the isolated bass brief lost editable notes or accurate project timing");
    brief.direction += "\nUse a late swung answer every fourth bar.";
    const auto body = lyria::requestBody(brief);
    const auto prompt = body["input"].toString();
    requireLyria(prompt.contains("one complete bassline in isolation") &&
                     prompt.contains("4 bars and 16.0000 quarter notes") &&
                     prompt.contains("127.250 quarter-note BPM") && prompt.contains("131.750 quarter-note BPM") &&
                     prompt.contains("E1 to E3") && prompt.contains("late swung answer") && prompt.contains("F minor") &&
                     prompt.contains(brief.scoreGuide) && !prompt.contains("Do not send old lyrics") &&
                     !prompt.contains("private-drop-id") && body.getProperty("instrumentPart", {}).isVoid(),
                 "The outbound take instructions lost its role, editable notes or selected musical context");
    for (const auto& item : std::array<std::pair<Role, const char*>, 2>{{
             {Role::chords, "C3 to C5"}, {Role::lead, "C4 to C6"}}})
    {
        auto registerTarget = whole;
        registerTarget.role = item.first;
        lyria::Brief registerBrief;
        requireLyria(lyria::draftInstrumentPart(song, registerTarget, registerBrief).wasOk() &&
                         lyria::requestBody(registerBrief)["input"].toString().contains(item.second),
                     "The outbound role notes did not preserve the intended register text");
    }
    const auto elapsed = [&](double start, double end) { return roundToInt(clock.secondsBetween(start, end) * 1000.); };
    auto guided = brief;
    requireLyria(lyria::draftInstrumentPartArrangement(song, guided).wasOk() &&
                     guided.arrangement.size() == 2 && guided.arrangement[0].startMs == 0 &&
                     guided.arrangement[0].endMs == elapsed(0., 8.) && guided.arrangement[0].startBpm == 127.25 &&
                     guided.arrangement[1].endMs == elapsed(0., 16.) && guided.arrangement[1].startBpm == 131.75,
                 "The full part guide lost exact clip-local times or section starting tempos.");
    auto loopGuide = brief;
    requireLyria(lyria::draftInstrumentPart(song, loop, loopGuide).wasOk() &&
                     lyria::draftInstrumentPartArrangement(song, loopGuide).wasOk() &&
                     loopGuide.arrangement.size() == 2 && loopGuide.arrangement[0].startMs == 0 &&
                     loopGuide.arrangement[0].startBpm == clock.tempoAt(4.5) &&
                     loopGuide.arrangement[0].endMs == elapsed(4.5, 8.) &&
                     loopGuide.arrangement[1].endMs == elapsed(4.5, 11.5),
                 "The loop guide did not clip mixed-tempo sections to its target.");
    guided.arrangement[0].direction = "Keep the low register sparse through the introduction.";
    guided.arrangement[1].direction = "Open the octave response and leave a rest before the final downbeat.";
    guided.arrangement[0].harmony = {5, lyria::PartMode::minor, "Fm7 / Dbmaj7 / Ab / Eb7"};
    guided.arrangement[1].harmony = {1, lyria::PartMode::mixolydian, "Db7 / Gb6 / Abm7 / Db7"};
    auto movedCue = song;
    movedCue.sections[1].beat = 9.;
    movedCue.sections[1].name = "Lifted drop";
    auto refreshedGuide = guided;
    requireLyria(lyria::draftInstrumentPartArrangement(movedCue, refreshedGuide).wasOk() &&
                     refreshedGuide.arrangement[1].name == "Lifted drop" &&
                     refreshedGuide.arrangement[1].startMs == elapsed(0., 9.) &&
                     refreshedGuide.arrangement[0].harmony == guided.arrangement[0].harmony &&
                     refreshedGuide.arrangement[1].harmony == guided.arrangement[1].harmony,
                 "Moving and renaming a section lost its approved modulation or chord sequence.");
    lyria::InstrumentPartTarget bassLoop;
    auto rescoped = guided;
    requireLyria(lyria::describeInstrumentPart(song, Role::bass, Scope::loop, {}, bassLoop).wasOk() &&
                     lyria::draftInstrumentPart(song, bassLoop, rescoped).wasOk() &&
                     rescoped.arrangement.size() == 2 && rescoped.arrangement[0].startMs == 0 &&
                     rescoped.arrangement[1].endMs == elapsed(4.5, 11.5) &&
                     rescoped.arrangement[1].harmony == guided.arrangement[1].harmony,
                 "Changing the same part's target dropped overlapping harmonic changes.");
    const String testCredential = "LOCAL-FIXTURE-KEY-NEVER-IN-REQUEST";
    guided.direction += "\n" + testCredential;
    lyria::RequestPreview inspection;
    lyria::Receipt wireReceipt;
    requireLyria(lyria::previewRequest(song.folder, guided, testCredential, inspection).wasOk() &&
                     lyria::beginReceipt(song.folder, guided, wireReceipt, testCredential).wasOk() &&
                     inspection.modelName == "lyria-3.5" && inspection.revision == "2026-05-20" &&
                     inspection.requestedFormat == "WAV" && inspection.images == 0 &&
                     inspection.payloadSHA256 == wireReceipt.record["payloadSHA256"].toString() &&
                     inspection.prompt.contains("Timed arrangement for this one instrument part") &&
                     inspection.prompt.contains("127.250 quarter-note BPM to 131.750") &&
                     inspection.prompt.contains("Section key: F minor") &&
                     inspection.prompt.contains("Section key: Db Mixolydian") &&
                     inspection.prompt.contains("Chord progression: Db7 / Gb6 / Abm7 / Db7") &&
                     inspection.prompt.contains("Overall tonal context: F minor") &&
                     inspection.prompt.contains(guided.arrangement[1].direction) &&
                     !inspection.prompt.contains(testCredential) && !inspection.prompt.contains("private-drop-id"),
                 "The local request inspector lost the reviewed musical form or differed from the actual request receipt.");
    auto changed = song;
    changed.loopStart += .5;
    auto invalid = brief;
    requireLyria(lyria::draftInstrumentPart(changed, loop, invalid).failed() &&
                     invalid.instrumentPart && *invalid.instrumentPart == whole,
                 "A stale range preview silently changed the pending brief");
    auto section = brief;
    requireLyria(lyria::draftInstrumentPart(song, drop, section).wasOk() && section.section &&
                     lyria::draftInstrumentPartArrangement(song, section).wasOk() && section.arrangement.size() == 1 &&
                     section.arrangement[0].startMs == 0 && section.arrangement[0].endMs == elapsed(8., 16.) &&
                     section.section->id == "private-drop-id" && !lyria::requestBody(section)["input"].toString().contains("private-drop-id"),
                 "A matched section lost its local identity or sent an internal section ID");
    section.arrangement.front().harmony = guided.arrangement[1].harmony;
    lyria::Draft saved;
    lyria::Receipt request;
    lyria::Take take;
    auto response = audioResponse(audio);
    response["steps"][0]["content"][1].getDynamicObject()->setProperty("mime_type", "audio/mpeg");
    requireLyria(lyria::saveDraft(song.folder, section, saved).wasOk() &&
                     lyria::beginReceipt(song.folder, section, request).wasOk() &&
                     lyria::receive(song.folder, section, response, take, &request).wasOk() &&
                     lyria::finishReceipt(request, "completed", {}, &take).wasOk() &&
                     take.brief.instrumentPart && *take.brief.instrumentPart == drop &&
                     take.brief.arrangement == section.arrangement,
                 "The requested role and editable placement target did not survive the returned take");
    lyria::ExcerptSource received;
    const auto delivery = request.record["audioDeliveries"][0];
    requireLyria(lyria::inspectExcerptSource(song.folder, take, received).wasOk() &&
                     request.record["requestedAudio"].toString() == "WAV" &&
                     delivery["actualMimeType"].toString() == "audio/wav" &&
                     delivery["reportedMimeType"].toString() == "audio/mpeg" &&
                     double(delivery["sampleRate"]) == received.sampleRate &&
                     int(delivery["channels"]) == received.channels && int64(delivery["frames"]) == received.frames,
                 "The request receipt trusted the reported MIME or lost measured source media details.");
    Range<double> bounds;
    changed = song;
    changed.sections[1].beat = 9.;
    changed.sections[1].name = "Renamed drop";
    requireLyria(lyria::instrumentPartBounds(changed, take.brief, bounds).wasOk() && bounds == Range<double>(9., 16.),
                 "The returned part did not follow its renamed, moved section by ID");
    requireLyria(lyria::instrumentPartBounds(changed, take.brief, bounds, &drop).failed() &&
                     bounds == Range<double>(9., 16.),
                 "A changed target silently applied an earlier reviewed fit");
    changed.sections[1].id = "unrelated";
    requireLyria(lyria::instrumentPartBounds(changed, take.brief, bounds).failed(), "A deleted section fell back to an unrelated range");
    requireLyria(lyria::instrumentPartBounds(song, take.brief, bounds).wasOk() && bounds == Range<double>(8., 16.),
                 "The returned part did not resolve its precise placement range");
    auto manual = makeTrack("midi", "Written bass sketch", 0);
    Clip notes;
    notes.length = 4.;
    manual.clips.push_back(notes);
    song.tracks.push_back(manual);
    int result = -1;
    requireLyria(lyria::fitToSection(song, take, bounds, result).wasOk() && result == 1 &&
                     song.tracks.front().id == manual.id && song.tracks.front().clips.front().id == notes.id &&
                     song.tracks.back().clips.front().beat == 8. && song.tracks.back().clips.front().length == 8. &&
                     song.tracks.back().clips.front().elastic.enabled,
                 "Fitting the returned whole part changed the manual track or lost the requested span");
    const auto archive = temp.getChildFile("Whole instrument part.undercutpack");
    const auto restore = temp.getChildFile("Whole instrument part restored");
    File manifest;
    requireLyria(projectTransfer::pack(song, {}, archive, false).wasOk() &&
                     projectTransfer::unpack(archive, restore, manifest).wasOk(),
                 "The whole instrument part did not transfer with its Working project");
    const auto records = lyria::library(restore);
    lyria::Draft reopened;
    requireLyria(records.size() == 1 && records.front().brief.instrumentPart && *records.front().brief.instrumentPart == drop &&
                     records.front().requestId == take.requestId && SHA256(records.front().audio) == SHA256(take.audio) &&
                     lyria::readDraft(restore, restore.getChildFile(saved.file.getRelativePathFrom(song.folder)), reopened).wasOk() &&
                     reopened.brief.instrumentPart && *reopened.brief.instrumentPart == drop,
                 "A relocated project lost the full-part draft, source bytes or request association");
}

void checkInstrumentPartEdges(const File& temp)
{
    Session song;
    song.folder = temp.getChildFile("Instrument part edge review");
    song.name = "Instrument part edge review";
    song.loopStart = 4.;
    song.loopEnd = 12.;
    requireLyria(createLayout(song.folder).wasOk(), "Could not create the padded instrumental fixture.");
    constexpr int rate = 48000, pickup = 14400, stop = 108000, total = 144000;
    const auto wave = temp.getChildFile("Padded part response.wav");
    {
        auto stream = std::unique_ptr<OutputStream>(wave.createOutputStream());
        auto writer = WavAudioFormat().createWriterFor(stream, AudioFormatWriterOptions()
            .withSampleRate(rate).withNumChannels(2).withBitsPerSample(24));
        AudioBuffer<float> pcm(2, total);
        pcm.clear();
        for (int frame = pickup; frame < stop; ++frame)
        {
            const auto phase = MathConstants<double>::twoPi * 47. * frame / rate;
            const auto soft = frame < pickup + 720 || frame > stop - 720;
            const auto value = float((soft ? .006 : .24) * std::sin(phase));
            pcm.setSample(0, frame, value);
            pcm.setSample(1, frame, value * .7f);
        }
        requireLyria(writer && writer->writeFromAudioSampleBuffer(pcm, 0, total),
                     "Could not write the silence, pickup and tail fixture.");
    }
    MemoryBlock audio;
    requireLyria(wave.loadFileAsData(audio), "Could not read the padded original provider fixture.");
    lyria::InstrumentPartTarget reviewed;
    lyria::Brief brief;
    requireLyria(lyria::describeInstrumentPart(song, lyria::InstrumentRole::bass, lyria::InstrumentPartScope::loop,
                                              {}, reviewed).wasOk() &&
                     lyria::draftInstrumentPart(song, reviewed, brief).wasOk(),
                 "Could not review an instrument part target.");
    lyria::Take take;
    requireLyria(lyria::receive(song.folder, brief, audioResponse(audio), take).wasOk(),
                 "Could not collect the padded saved take.");
    lyria::ExcerptSource original;
    Range<int64> suggested{4, 7};
    requireLyria(lyria::inspectExcerptSource(song.folder, take, original).wasOk() &&
                     lyria::suggestInstrumentPartRange(song.folder, take, original, suggested, [] { return true; }).failed() &&
                     suggested == Range<int64>(4, 7) &&
                     lyria::suggestInstrumentPartRange(song.folder, take, original, suggested).wasOk() &&
                     suggested == Range<int64>(pickup - 240, stop + 960),
                 "The edge scan missed clear silence, removed quiet material or ignored cancellation.");
    auto stale = original;
    ++stale.bytes;
    Range<int64> unchanged{0, total};
    requireLyria(lyria::suggestInstrumentPartRange(song.folder, take, stale, unchanged).failed() &&
                     unchanged == Range<int64>(0, total), "The edge scan used a changed original source.");
    const auto sourceHash = SHA256(take.audio);
    auto manual = makeTrack("midi", "Manual guide", 0);
    Clip score;
    score.length = 4.;
    manual.clips.push_back(score);
    song.tracks.push_back(manual);
    CueMixAudition pair;
    requireLyria(prepareInstrumentPartMixAudition(song, take, reviewed, {original, suggested}, pair).wasOk() &&
                     song.tracks.size() == 1 && pair.current.tracks.size() == 1 && pair.draft.tracks.size() == 2 &&
                     pair.current.loopStart == 4. && pair.draft.loopEnd == 12. &&
                     pair.current.exportTailSeconds == 0. && pair.draft.exportTailSeconds == 0. &&
                     pair.current.tracks.front().clips.front().id == score.id &&
                     pair.draft.tracks.front().clips.front().id == score.id &&
                     pair.sources.size() == 1 && pair.sources.front().first == take.audio,
                 "In-mix comparison modified the live arrangement or lost the reviewed range and manual track.");
    const auto& preview = pair.draft.tracks.back().clips.front();
    requireLyria(preview.beat == 4. && preview.length == 8. &&
                     std::llround(preview.elastic.markers.front().sourceSeconds * rate) == suggested.getStart() &&
                     std::llround(preview.elastic.markers.back().sourceSeconds * rate) == suggested.getEnd(),
                 "The B mix did not contain the exact displayed part and source range.");
    auto soloed = song;
    soloed.tracks.front().solo = true;
    CueMixAudition withContext;
    requireLyria(prepareInstrumentPartMixAudition(soloed, take, reviewed, {original, suggested}, withContext,
                                                  nullptr, {}, nullptr, nullptr, true).wasOk() &&
                     withContext.current.tracks.size() == 1 && withContext.current.tracks.front().solo &&
                     withContext.draft.tracks.front().solo && withContext.draft.tracks.back().solo &&
                     withContext.current.loopStart == 0. && withContext.draft.loopStart == 0. &&
                     withContext.current.loopEnd == 16. && withContext.draft.loopEnd == 16. &&
                     withContext.draft.tracks.back().clips.front().beat == 4. &&
                     withContext.draft.tracks.back().clips.front().length == 8.,
                 "Surrounding bars changed the fit or the new part went silent in the current solo mix.");
    int soloedTrack = -1;
    requireLyria(fitInstrumentPart(soloed, take, {4., 12.}, {original, suggested}, {}, soloedTrack).wasOk() &&
                     soloedTrack == 1 && soloed.tracks.front().solo && soloed.tracks.back().solo,
                 "Direct fit did not match the preview's solo routing.");
    auto routed = song;
    auto destination = makeTrack("audio", "Driven bass", 1);
    destination.gain = .57f;
    destination.pan = -.63f;
    destination.inserts.push_back({"saturator"});
    Clip earlier;
    earlier.beat = 1.;
    earlier.length = 3.; // A touching boundary is allowed.
    earlier.file = preview.file;
    destination.clips.push_back(earlier);
    routed.tracks.push_back(destination);
    CueMixAudition throughTrack;
    requireLyria(prepareInstrumentPartMixAudition(routed, take, reviewed, {original, suggested}, throughTrack,
                                                  nullptr, destination.id).wasOk() &&
                     throughTrack.draft.tracks.size() == routed.tracks.size() &&
                     throughTrack.current.tracks[1].clips.size() == 1 && throughTrack.draft.tracks[1].clips.size() == 2 &&
                     throughTrack.draft.tracks[1].clips.front().id == earlier.id &&
                     throughTrack.draft.tracks[1].clips.back().beat == 4. &&
                     sameCueMixRouting(routed, throughTrack.draft) && throughTrack.draftLabel.contains(destination.name),
                 "The comparison lost the destination's existing clip or processing, or added a parallel track.");
    auto blocked = routed;
    blocked.tracks[1].clips[0].length += .125;
    int blockedTrack = -1;
    requireLyria(fitInstrumentPart(blocked, take, {4., 12.}, {original, suggested}, destination.id, blockedTrack).failed() &&
                     blocked.tracks.size() == 2 && blocked.tracks[1].clips.size() == 1 && blockedTrack == -1,
                 "Fitting into a processed track silently overlapped its existing clip.");
    auto shifted = song;
    shifted.loopStart += .75;
    CueMixAudition refused;
    requireLyria(prepareInstrumentPartMixAudition(shifted, take, reviewed, {original, suggested}, refused).failed() &&
                     refused.draft.tracks.empty() && shifted.tracks.size() == 1,
                 "A moved project target still produced an old destination's preview.");
    auto heard = song;
    heard.tracks.front().solo = true;
    const auto firstFrames = suggested.withEnd(suggested.getEnd() - 2400);
    lyria::ReviewedInstrumentPart first{take, reviewed, {original, firstFrames}};
    CueMixAudition alternates;
    requireLyria(prepareInstrumentPartMixAudition(heard, take, reviewed, {original, suggested}, alternates, &first).wasOk() &&
                     alternates.current.tracks.size() == 2 && alternates.draft.tracks.size() == 2 &&
                     alternates.current.tracks.back().solo && alternates.draft.tracks.back().solo &&
                     alternates.current.tracks.front().id == manual.id && alternates.draft.tracks.front().id == manual.id &&
                     alternates.current.loopStart == alternates.draft.loopStart &&
                     alternates.current.loopEnd == alternates.draft.loopEnd && alternates.sources.size() == 2 &&
                     std::llround(alternates.current.tracks.back().clips.front().elastic.markers.back().sourceSeconds * rate) ==
                         firstFrames.getEnd() &&
                     std::llround(alternates.draft.tracks.back().clips.front().elastic.markers.back().sourceSeconds * rate) ==
                         suggested.getEnd() && heard.tracks.size() == 1,
                 "Part A/B lost separately reviewed ranges, original solo context or mutated the live mix.");
    first.excerpt.frames = suggested;
    requireLyria(prepareInstrumentPartMixAudition(heard, take, reviewed, {original, suggested}, refused, &first).failed() &&
                     refused.draft.tracks.empty(), "Part A/B accepted the exact same source twice.");
    first.excerpt.frames = firstFrames;
    ++first.excerpt.source.bytes;
    requireLyria(prepareInstrumentPartMixAudition(heard, take, reviewed, {original, suggested}, refused, &first).failed() &&
                     refused.draft.tracks.empty(), "Part A/B accepted a changed held source.");
    Range<double> placement;
    int added = -1;
    requireLyria(lyria::instrumentPartBounds(song, take.brief, placement, &reviewed).wasOk() &&
                     lyria::fitExcerpt(song, take, placement, {original, suggested}, added).wasOk() && added == 1,
                 "The reviewed part could not fit its verified target.");
    const auto& fitted = song.tracks.back().clips.front();
    requireLyria(fitted.beat == 4. && fitted.length == 8. &&
                     std::llround(fitted.elastic.markers.front().sourceSeconds * rate) == suggested.getStart() &&
                     std::llround(fitted.elastic.markers.back().sourceSeconds * rate) == suggested.getEnd() &&
                     song.tracks.front().clips.front().id == score.id && SHA256(take.audio) == sourceHash,
                 "Fitting edited manual music or changed the exact original frame boundaries.");
}

void checkInstrumentPartAnchors(const File& temp)
{
    Session song;
    song.name = "Instrument landmark fixture";
    song.folder = temp.getChildFile(song.name);
    song.bars = 4;
    song.bpm = 112.;
    song.tempos = {{0., 112., true}, {6., 164., false, 146.}, {8., 138., true}, {12., 119., false}};
    song.loopStart = 3.;
    song.loopEnd = 11.;
    const Range<double> span{3., 11.};
    constexpr int rate = 48000;
    const Range<int64> frames{rate / 4, int64(3.95 * rate)};
    constexpr std::array<int, 3> hits{50400, 92400, 134400};
    const auto fixture = temp.getChildFile("Landmark fixture.wav");
    requireLyria(createLayout(song.folder).wasOk(), "Could not create the landmark project.");
    {
        AudioBuffer<float> audio(2, rate * 4);
        audio.clear();
        for (int i = int(frames.getStart()); i < frames.getEnd(); ++i)
        {
            audio.setSample(0, i, .17f * float(std::sin(MathConstants<double>::twoPi * 173. * i / rate)));
            for (const auto hit : hits)
            {
                const auto distance = std::abs(i - hit);
                if (distance >= 840) continue;
                const double envelope = .5 + .5 * std::cos(MathConstants<double>::pi * distance / 840.);
                audio.setSample(1, i, .65f * float(envelope * std::sin(MathConstants<double>::twoPi * 1493. * i / rate)));
            }
        }
        std::unique_ptr<OutputStream> stream = fixture.createOutputStream();
        auto writer = WavAudioFormat().createWriterFor(stream, AudioFormatWriterOptions()
            .withSampleRate(rate).withNumChannels(2).withBitsPerSample(24));
        requireLyria(writer && writer->writeFromAudioSampleBuffer(audio, 0, audio.getNumSamples()),
                     "Could not write the deterministic landmark fixture.");
    }
    lyria::InstrumentPartTarget target;
    lyria::Brief brief;
    lyria::Take take;
    MemoryBlock bytes;
    requireLyria(lyria::describeInstrumentPart(song, lyria::InstrumentRole::bass, lyria::InstrumentPartScope::loop, {}, target).wasOk() &&
                     lyria::draftInstrumentPart(song, target, brief).wasOk() && fixture.loadFileAsData(bytes) &&
                     lyria::receive(song.folder, brief, audioResponse(bytes), take).wasOk(),
                 "Could not prepare the saved instrument landmark take.");
    const auto originalHash = SHA256(take.audio);
    lyria::ExcerptSource source;
    requireLyria(lyria::inspectExcerptSource(song.folder, take, source).wasOk(), "Could not read the native landmark frames.");
    const lyria::TakeExcerpt neutral{source, frames};
    const lyria::TakeExcerpt anchored{source, frames, {{hits.front(), 5.75}, {hits.back(), 8.75}}};
    requireLyria(lyria::validateTakeFitAnchors(song, span, anchored).wasOk(), "Valid fit anchors failed the shared validator.");
    for (const auto& invalid : std::vector<std::vector<lyria::TakeFitAnchor>>{
             {{frames.getStart(), 5.}}, {{frames.getEnd(), 5.}}, {{hits.front(), span.getEnd()}},
             {{hits.front(), 7.}, {hits.back(), 6.}}, {{hits.back(), 5.}, {hits.front(), 8.}},
             {{hits.front(), 5.}, {hits.front(), 7.}}, {{hits.front(), std::numeric_limits<double>::quiet_NaN()}},
             {{hits.front(), span.getStart() + 1.e-7}},
             std::vector<lyria::TakeFitAnchor>(lyria::maxTakeFitAnchors + 1, {hits.front(), 5.})})
    {
        const lyria::TakeExcerpt rejected{source, frames, invalid};
        int index = -1;
        requireLyria(lyria::validateTakeFitAnchors(song, span, rejected).failed() &&
                         lyria::fitExcerpt(song, take, span, rejected, index).failed() && index == -1 && song.tracks.empty(),
                     "An invalid landmark map partially edited the project.");
    }
    const ConductorMap clock(song);
    int track = -1;
    auto fitted = song;
    requireLyria(lyria::fitExcerpt(fitted, take, span, anchored, track).wasOk() && track == 0,
                 "Could not fit the reviewed landmark map.");
    const auto& clip = fitted.tracks.front().clips.front();
    const auto at = [&](double beat) { return elastic::sourceAt(clip, beat - span.getStart(), clock); };
    const auto within = [&](double beat) {
        return (hits.front() + (hits.back() - hits.front()) *
                clock.secondsBetween(5.75, beat) / clock.secondsBetween(5.75, 8.75)) / rate;
    };
    requireLyria(clip.beat == span.getStart() && clip.length == span.getLength() && clip.elastic.pitchSemitones == 0. &&
                     fitted.folder.getChildFile(clip.file) == take.audio && SHA256(take.audio) == originalHash &&
                     at(3.) == double(frames.getStart()) / rate && at(11.) == double(frames.getEnd()) / rate &&
                     at(5.75) == double(hits.front()) / rate && at(8.75) == double(hits.back()) / rate,
                 "Fit anchors did not bind to the exact source and project positions.");
    for (const auto beat : {5.85, 6., 6.5, 8., 8.375})
        requireLyria(std::abs(at(beat) - within(beat)) < 1.e-10,
                     "A project ramp or jump moved the groove between authored landmarks.");

    const auto render = [&](const Session& session, const Clip& input) {
        elasticAudio::Asset asset;
        requireLyria(elasticAudio::prepare(session, clock, input, asset).wasOk() && asset.audio &&
                         asset.audio->lengthInSamples == std::llround(clock.secondsBetween(3., 11.) * rate),
                     "The mapped PCM length differed from the reviewed destination.");
        return asset;
    };
    const auto anchoredPcm = render(fitted, clip);
    AudioBuffer<float> pcm(2, int(anchoredPcm.audio->lengthInSamples));
    requireLyria(anchoredPcm.audio->read(&pcm, 0, pcm.getNumSamples(), 0, true, true),
                 "Could not read the landmark PCM render.");
    const auto* waveform = pcm.getReadPointer(1);
    const auto middle = clock.beatAfterSeconds(5.75, clock.secondsBetween(5.75, 8.75) * .5);
    for (const double beat : {5.75, middle, 8.75})
    {
        const auto expected = int(std::llround(clock.secondsBetween(3., beat) * rate));
        float peak = 0.f;
        int strongest = 0;
        for (int i = expected - rate / 8; i < expected + rate / 8; ++i)
            if (std::abs(waveform[i]) > peak)
            {
                peak = std::abs(waveform[i]);
                strongest = i;
            }
        requireLyria(peak > .10f && std::abs(strongest - expected) < rate / 16,
                     "A rendered attack missed its mapped landmark or elapsed-time groove position.");
    }
    const auto* tone = pcm.getReadPointer(0);
    int periods = 0;
    for (int i = rate / 5; i < 4 * rate / 5; ++i)
        if (tone[i - 1] < 0.f && tone[i] >= 0.f) ++periods;
    requireLyria(std::abs(periods / .6 - 173.) < 3.,
                 "Landmark fitting retuned the underlying pitch.");

    auto ordinary = song;
    requireLyria(lyria::fitExcerpt(ordinary, take, span, neutral, track).wasOk(), "Could not render the neutral fit.");
    const auto& unchanged = ordinary.tracks.front().clips.front();
    auto prior = unchanged;
    prior.elastic = {};
    prior.offset = 0.;
    prior.file = "Sources/Audio/Separate neutral source.wav";
    requireLyria(take.audio.copyFileTo(ordinary.folder.getChildFile(prior.file)) && elastic::enable(prior, clock).wasOk(),
                 "Could not build an independent neutral baseline.");
    auto marks = prior.elastic.markers;
    const auto before = double(frames.getStart()) / rate;
    const auto after = double(frames.getEnd()) / rate;
    const auto originalLength = marks.back().sourceSeconds;
    for (auto& marker : marks)
        marker.sourceSeconds = before + (after - before) * (marker.sourceSeconds / originalLength);
    marks.back().sourceSeconds = after;
    requireLyria(elastic::setMarkers(prior, std::move(marks)).wasOk() &&
                     SHA256(render(ordinary, prior).file) == SHA256(render(ordinary, unchanged).file),
                 "Unanchored fitting changed the existing PCM output.");

    lyria::ReviewedInstrumentPart held{take, target, neutral};
    CueMixAudition comparison;
    requireLyria(prepareInstrumentPartMixAudition(song, take, target, anchored, comparison, &held).wasOk() &&
                     elastic::sourceAt(comparison.draft.tracks.back().clips.front(), 2.75, clock) == at(5.75) &&
                     std::abs(elastic::sourceAt(comparison.current.tracks.back().clips.front(), 2.75, clock) - at(5.75)) > .1 &&
                     SHA256(take.audio) == originalHash,
                 "Part A/B did not use the different fit maps of the same saved source.");
}

void checkInstrumentPartTuning(const File& temp)
{
    Session song;
    song.name = "Instrument tuning fixture";
    song.folder = temp.getChildFile(song.name);
    song.bars = 2;
    song.bpm = 120.;
    song.loopStart = 2.;
    song.loopEnd = 4.;
    constexpr int rate = 48000, midi = 42;
    constexpr double correction = .375;
    const auto note = MidiMessage::getMidiNoteInHertz(midi);
    const auto originalPitch = note * std::exp2(-correction / 12.);
    const auto fixture = temp.getChildFile("Sustained and ambiguous notes.wav");
    requireLyria(createLayout(song.folder).wasOk(), "Could not create the tuning fixture project.");
    {
        Random noise(61);
        AudioBuffer<float> audio(2, 7 * rate);
        audio.clear();
        for (int i = 0; i < audio.getNumSamples(); ++i)
        {
            const double t = double(i) / rate;
            const auto sinAt = [t](double hz) { return float(std::sin(MathConstants<double>::twoPi * hz * t)); };
            const auto bass = .26f * sinAt(originalPitch) + .07f * sinAt(2. * originalPitch) + .03f * sinAt(3. * originalPitch);
            float left = 0.f, right = 0.f;
            if (t < 1.25)
            {
                left = bass;
                right = -.8f * bass; // Stereo polarity should not erase a coherent instrument pitch.
            }
            else if (t < 2.5)
                left = right = .2f * (sinAt(113.) + sinAt(149.));
            else if (t < 3.75)
                left = right = (noise.nextFloat() - .5f) * .34f;
            else if (t >= 4.5 && t < 5.5)
                left = right = bass;
            else if (t >= 5.5 && t < 6.5)
                left = right = .22f * sinAt(157.);
            else if (t >= 6.5)
            {
                left = bass;
                right = .2f * sinAt(157.);
            }
            audio.setSample(0, i, left);
            audio.setSample(1, i, right);
        }
        std::unique_ptr<OutputStream> stream = fixture.createOutputStream();
        auto writer = WavAudioFormat().createWriterFor(stream, AudioFormatWriterOptions()
            .withSampleRate(rate).withNumChannels(2).withBitsPerSample(24));
        requireLyria(writer && writer->writeFromAudioSampleBuffer(audio, 0, audio.getNumSamples()),
                     "Could not write the deterministic tuning fixture.");
    }
    lyria::InstrumentPartTarget target;
    lyria::Brief brief;
    lyria::Take take;
    MemoryBlock bytes;
    requireLyria(lyria::describeInstrumentPart(song, lyria::InstrumentRole::bass, lyria::InstrumentPartScope::loop, {}, target).wasOk() &&
                     lyria::draftInstrumentPart(song, target, brief).wasOk() && fixture.loadFileAsData(bytes) &&
                     lyria::receive(song.folder, brief, audioResponse(bytes), take).wasOk(),
                 "Could not collect the original tuning fixture.");
    const auto originalHash = SHA256(take.audio);
    lyria::ExcerptSource source;
    requireLyria(lyria::inspectExcerptSource(song.folder, take, source).wasOk(), "Could not inspect the source for tuning.");
    const auto nativeRange = [](double from, double to) {
        return Range<int64>{std::llround(from * rate), std::llround(to * rate)};
    };
    const auto frames = nativeRange(.12, 1.12);
    lyria::PartTuningReview measured;
    const lyria::TakeExcerpt unpitchedFit{source, frames, {{std::llround(.62 * rate), 3.25}}};
    requireLyria(lyria::reviewInstrumentPartTuning(song.folder, take, unpitchedFit, measured).wasOk() &&
                     measured.frames == frames && measured.midiNote == midi &&
                     std::abs(measured.centsFromNearest + correction * 100.) < 2. &&
                     std::abs(measured.frequencyHz - originalPitch) < .15,
                 "The sustained bass tuning estimate missed its known flat note.");
    for (const auto window : {nativeRange(1.35, 2.35), nativeRange(2.6, 3.55), nativeRange(3.85, 4.35),
                              nativeRange(4.6, 6.4), nativeRange(6.55, 6.95), nativeRange(.07, .12)})
        requireLyria(lyria::reviewInstrumentPartTuning(song.folder, take, {source, window}, measured).failed() &&
                         measured.frames == frames && measured.midiNote == midi,
                     "Tuning suggested a correction for a chord, noise, silence, changing notes, or a short transient.");
    auto changed = source;
    ++changed.bytes;
    requireLyria(lyria::reviewInstrumentPartTuning(song.folder, take, {changed, frames}, measured).failed() &&
                     lyria::reviewInstrumentPartTuning(song.folder, take, unpitchedFit, measured, [] { return true; }).failed() &&
                     measured.frames == frames, "A stale or canceled tuning scan overwrote the earlier measurement.");

    const Range<double> span{2., 4.};
    int index = -1;
    auto tuned = unpitchedFit;
    for (const auto invalid : {-24.01, 24.01, std::numeric_limits<double>::infinity(),
                               std::numeric_limits<double>::quiet_NaN()})
    {
        tuned.pitchSemitones = invalid;
        requireLyria(lyria::validateTakeFitPitch(invalid).failed() &&
                         lyria::fitExcerpt(song, take, span, tuned, index).failed() && index == -1 && song.tracks.empty(),
                     "Invalid fit pitch changed the project.");
    }
    tuned.pitchSemitones = correction;
    auto fitted = song;
    requireLyria(lyria::validateTakeFitPitch(-24.).wasOk() && lyria::validateTakeFitPitch(24.).wasOk() &&
                     lyria::fitExcerpt(fitted, take, span, tuned, index).wasOk() && index == 0,
                 "A fractional reviewed pitch could not be applied to its anchored fit.");
    const auto& clip = fitted.tracks.front().clips.front();
    const ConductorMap clock(song);
    requireLyria(clip.elastic.pitchSemitones == correction && clip.beat == 2. && clip.length == 2. &&
                     elastic::sourceAt(clip, 1.25, clock) == double(tuned.fitAnchors.front().sourceFrame) / rate &&
                     fitted.folder.getChildFile(clip.file) == take.audio && SHA256(take.audio) == originalHash,
                 "Pitch fitting moved an authored anchor, changed the duration or rewrote the original take.");

    elasticAudio::Asset output;
    requireLyria(elasticAudio::prepare(fitted, clock, clip, output).wasOk() && output.audio &&
                     output.audio->lengthInSamples == rate, "The tuned part did not render to the exact fit duration.");
    AudioBuffer<float> pcm(2, rate);
    requireLyria(output.audio->read(&pcm, 0, rate, 0, true, true), "Could not read the tuned fit PCM.");
    const auto* waveform = pcm.getReadPointer(0);
    double firstCrossing = 0., lastCrossing = 0.;
    int crossings = 0;
    for (int i = rate / 7; i < rate * 9 / 10; ++i)
    {
        if (waveform[i - 1] >= 0.f || waveform[i] < 0.f) continue;
        lastCrossing = i - 1 - waveform[i - 1] / (waveform[i] - waveform[i - 1]);
        if (++crossings == 1) firstCrossing = lastCrossing;
    }
    requireLyria(crossings > 30 && std::abs((crossings - 1) * rate / (lastCrossing - firstCrossing) - note) < 1.1,
                 "Rendered tuning did not correct the synthetic bass to the requested note.");

    lyria::ReviewedInstrumentPart held{take, target, unpitchedFit};
    CueMixAudition comparison;
    requireLyria(prepareInstrumentPartMixAudition(song, take, target, tuned, comparison, &held).wasOk() &&
                     comparison.current.tracks.back().clips.front().elastic.pitchSemitones == 0. &&
                     comparison.draft.tracks.back().clips.front().elastic.pitchSemitones == correction,
                 "Part A/B did not retain different tunings of the same source and anchor map.");
    Session reopened;
    requireLyria(saveSession(fitted).wasOk() && loadSession(sessionFile(fitted), reopened).wasOk() &&
                     reopened.tracks.front().clips.front().elastic.pitchSemitones == correction && SHA256(take.audio) == originalHash,
                 "A saved project lost its reviewed fractional tuning or original audio.");

    const auto trackId = fitted.tracks.front().id, clipId = clip.id;
    lyria::PlacedInstrumentFit placed;
    const auto takeRecord = take.directory.getChildFile("take.json");
    auto legacyTakeRecord = JSON::parse(takeRecord);
    auto* legacyDelivery = legacyTakeRecord["audioDelivery"].getDynamicObject();
    requireLyria(!clip.partFit && legacyDelivery && legacyTakeRecord["audioDelivery"]["sha256"].toString() ==
                     originalHash.toHexString() && lyria::isPlacedInstrumentFitCandidate(clip) &&
                     lyria::reopenPlacedInstrumentFit(fitted, trackId, clipId, placed).wasOk() &&
                     placed.reviewed.excerpt.frames == frames && placed.reviewed.excerpt.fitAnchors == tuned.fitAnchors &&
                     placed.reviewed.excerpt.pitchSemitones == correction,
                 "A delivered source identity did not preserve the older fit's exact source range, anchor or pitch.");
    legacyDelivery->removeProperty("sha256");
    auto unverified = fitted;
    unverified.folder = temp.getChildFile("Older part before a media checkpoint");
    const auto legacyTake = unverified.folder.getChildFile(take.directory.getRelativePathFrom(fitted.folder));
    requireLyria(createLayout(unverified.folder).wasOk() && legacyTake.createDirectory().wasOk() &&
                     take.audio.copyFileTo(legacyTake.getChildFile(take.audio.getFileName())) &&
                     legacyTake.getChildFile("take.json").replaceWithText(JSON::toString(legacyTakeRecord, false, 17)) &&
                     saveSession(unverified).wasOk() && !unverified.folder.getChildFile(projectMedia::indexName).exists(),
                 "Could not create an intact take with a pre-checksum delivery record.");
    requireLyria(lyria::reopenPlacedInstrumentFit(unverified, trackId, clipId, placed).getErrorMessage()
                     .contains("no verified original audio identity"),
                 "An older fit was reinterpreted without a previously verified source identity.");
    const auto legacyArchive = temp.getChildFile("Older placed part.undercutpack");
    const auto legacyFolder = temp.getChildFile("Restored older placed part");
    File legacyManifest;
    Session legacy;
    requireLyria(projectTransfer::pack(unverified, {}, legacyArchive, false).wasOk() &&
                     projectTransfer::unpack(legacyArchive, legacyFolder, legacyManifest).wasOk() &&
                     loadSession(legacyManifest, legacy).wasOk() &&
                     lyria::reopenPlacedInstrumentFit(legacy, trackId, clipId, placed).wasOk() &&
                     placed.reviewed.excerpt.frames == frames && placed.reviewed.excerpt.fitAnchors == tuned.fitAnchors &&
                     placed.reviewed.excerpt.pitchSemitones == correction,
                 "A verified older part lost its exact source range, anchor or pitch.");
    auto boundary = legacy;
    boundary.tracks.clear();
    boundary.tempos = {{0., 120., false}, {3., 60., false}};
    const auto oldTake = placed.reviewed.take;
    auto boundaryFit = placed.reviewed.excerpt;
    boundaryFit.fitAnchors.clear();
    boundaryFit.pitchSemitones = 0.;
    requireLyria(lyria::fitExcerpt(boundary, oldTake, span, boundaryFit, index).wasOk(),
                 "Could not fixture an older fit crossing an ambiguous tempo boundary.");
    lyria::PlacedInstrumentFit ambiguous;
    auto& boundaryTrack = boundary.tracks.front();
    auto& boundaryClip = boundaryTrack.clips.front();
    requireLyria(lyria::reopenPlacedInstrumentFit(boundary, boundaryTrack.id, boundaryClip.id, ambiguous).failed(),
                 "An older tempo breakpoint on a native frame was guessed as an intentional anchor.");
    boundaryFit.fitAnchors = {{frames.getStart() + frames.getLength() / 3, 3.}};
    requireLyria(lyria::retainPlacedInstrumentFit(boundary, oldTake, boundaryFit, boundaryClip).wasOk() &&
                     lyria::reopenPlacedInstrumentFit(boundary, boundaryTrack.id, boundaryClip.id, ambiguous).wasOk() &&
                     ambiguous.reviewed.excerpt.fitAnchors == boundaryFit.fitAnchors,
                 "A new explicitly recorded anchor at a tempo event lost its intent.");

    auto& fittedClip = fitted.tracks.front().clips.front();
    requireLyria(lyria::retainPlacedInstrumentFit(fitted, take, tuned, fittedClip).wasOk(),
                 "Could not retain the authored part fit on its actual clip.");
    fittedClip.name = "Hand named bass fit";
    fittedClip.gain.trimDb = -3.f;
    fitted.tracks.front().gain = .51f;
    Clip neighbor;
    neighbor.file = fittedClip.file;
    neighbor.length = .5;
    const auto neighborId = neighbor.id;
    fitted.tracks.front().clips.push_back(std::move(neighbor));
    fitted.loopStart = 0.;
    fitted.loopEnd = 2.;
    requireLyria(saveSession(fitted).wasOk() && loadSession(sessionFile(fitted), reopened).wasOk() &&
                     lyria::reopenPlacedInstrumentFit(reopened, trackId, clipId, placed).wasOk() &&
                     placed.destination == span && placed.reviewed.target.timing.startBeat == span.getStart() &&
                     placed.reviewed.target.timing.endBeat == span.getEnd() && placed.reviewed.excerpt.fitAnchors == tuned.fitAnchors,
                 "Placed fit recall followed the current loop or lost the saved authored anchor.");
    int placedTrack = -1, placedClip = -1;
    requireLyria(lyria::revisePlacedInstrumentFit(reopened, placed, placed.reviewed.excerpt, placedTrack, placedClip)
                     .getErrorMessage().contains("no changes") && placedTrack == -1 && placedClip == -1,
                 "An identical reviewed placement created an edit.");
    auto cropped = reopened;
    cropped.tracks.front().clips.front().length -= .25;
    lyria::PlacedInstrumentFit refused;
    lyria::PlacedInstrumentFit croppedReview;
    requireLyria(lyria::validatePlacedInstrumentFit(cropped, placed, placedTrack, placedClip).failed() &&
                     lyria::reopenPlacedInstrumentFit(cropped, trackId, clipId, croppedReview).wasOk() &&
                     croppedReview.destination.getLength() == placed.destination.getLength() - .25 &&
                     croppedReview.reviewed.excerpt.frames.getEnd() < placed.reviewed.excerpt.frames.getEnd(),
                 "A shortened fit did not reject its old review or reload its visible source range.");
    auto croppedPitch = croppedReview.reviewed.excerpt;
    croppedPitch.pitchSemitones = -.5;
    const auto oldFrames = croppedReview.reviewed.excerpt.frames;
    requireLyria(lyria::revisePlacedInstrumentFit(cropped, croppedReview, croppedPitch, placedTrack, placedClip).wasOk() &&
                     lyria::reopenPlacedInstrumentFit(cropped, trackId, clipId, croppedReview).wasOk() &&
                     croppedReview.reviewed.excerpt.pitchSemitones == -.5 && croppedReview.reviewed.excerpt.frames == oldFrames,
                 "A pitch revision to a slice could not recover the same visible source window.");
    cropped = reopened;
    cropped.bpm += 1.;
    requireLyria(lyria::validatePlacedInstrumentFit(cropped, placed, placedTrack, placedClip).failed(),
                 "An open fit review authorized a changed conductor.");
    auto quieter = placed.reviewed.excerpt;
    quieter.clipTrimDb = -11.25f;
    CueMixAudition levelComparison;
    requireLyria(prepareInstrumentPartMixAudition(reopened, placed.reviewed.take, placed.reviewed.target, quieter,
                     levelComparison, nullptr, {}, &placed).wasOk() &&
                     levelComparison.current.tracks.front().clips.front().gain.trimDb == -3.f &&
                     levelComparison.draft.tracks.front().clips.front().gain.trimDb == -11.25f &&
                     levelComparison.draft.tracks.front().gain == .51f,
                 "A level-only fit revision changed the mixer or produced the wrong audition gain.");
    auto levelEdit = reopened;
    requireLyria(lyria::revisePlacedInstrumentFit(levelEdit, placed, quieter, placedTrack, placedClip).wasOk() &&
                     levelEdit.tracks.front().clips.front().gain.trimDb == -11.25f &&
                     lyria::validatePlacedInstrumentFit(levelEdit, placed, placedTrack, placedClip).failed(),
                 "The placed fit did not use its exact reviewed level or accepted a stale clip level.");
    auto revised = placed.reviewed.excerpt;
    revised.frames = revised.frames.withStart(revised.frames.getStart() + 2400);
    revised.fitAnchors.front().projectBeat = 3.5;
    revised.pitchSemitones = -.25;
    requireLyria(lyria::revisePlacedInstrumentFit(reopened, placed, revised, placedTrack, placedClip).wasOk() &&
                     placedTrack == 0 && placedClip == 0 && reopened.tracks.size() == 1 &&
                     reopened.tracks.front().gain == .51f && reopened.tracks.front().clips.size() == 2 &&
                     reopened.tracks.front().clips.back().id == neighborId,
                 "Revision changed the destination track, its mix state or another clip.");
    const auto& updated = reopened.tracks.front().clips.front();
    requireLyria(updated.id == clipId && updated.name == "Hand named bass fit" && updated.gain.trimDb == -3.f &&
                     updated.beat == 2. && updated.length == 2. && updated.elastic.pitchSemitones == -.25 &&
                     SHA256(take.audio) == originalHash &&
                     lyria::validatePlacedInstrumentFit(reopened, placed, placedTrack, placedClip).failed() &&
                     lyria::reopenPlacedInstrumentFit(reopened, trackId, clipId, placed).wasOk() &&
                     placed.reviewed.excerpt.frames == revised.frames && placed.reviewed.excerpt.fitAnchors == revised.fitAnchors &&
                     placed.reviewed.excerpt.pitchSemitones == revised.pitchSemitones,
                 "Revision changed unrelated clip settings, lost exact source settings or allowed a stale review.");
    auto changedAudio = take.audio;
    requireLyria(changedAudio.appendText(" ", false) &&
                     lyria::validatePlacedInstrumentFit(reopened, placed, placedTrack, placedClip).failed() &&
                     lyria::reopenPlacedInstrumentFit(reopened, trackId, clipId, refused).failed() &&
                     changedAudio.replaceWithData(bytes.getData(), bytes.getSize()),
                 "A changed original source still reopened as an authenticated placed part.");
}

void checkPlacedInstrumentAlternate(const File& temp)
{
    Session song;
    song.name = "Alternate placed instrument fixture";
    song.folder = temp.getChildFile(song.name);
    song.bpm = 123.;
    song.bars = 4;
    song.tempos = {{0., 123., true}, {6.5, 144., false}, {12., 120., false}};
    song.loopStart = 2.;
    song.loopEnd = 6.;
    requireLyria(createLayout(song.folder).wasOk(), "Could not create the placed alternate fixture.");
    const auto deliver = [&](Session context, const String& title, const String& jobDigit, int rate, double frequency) {
        MemoryBlock audio;
        std::unique_ptr<OutputStream> stream = std::make_unique<MemoryOutputStream>(audio, false);
        auto writer = WavAudioFormat().createWriterFor(stream, AudioFormatWriterOptions().withSampleRate(rate)
            .withNumChannels(1).withBitsPerSample(24));
        AudioBuffer<float> tone(1, rate * 2);
        for (int i = 0; i < tone.getNumSamples(); ++i)
            tone.setSample(0, i, float(.22 * std::sin(MathConstants<double>::twoPi * frequency * i / rate)));
        requireLyria(writer && writer->writeFromAudioSampleBuffer(tone, 0, tone.getNumSamples()),
                     "Could not create the retained local alternate audio.");
        writer.reset();
        lyria::Brief brief;
        brief.provider = lyria::GenerationProvider::stableAudio;
        brief.instrumentSource = lyria::InstrumentSource::loop;
        brief.title = title;
        brief.direction = "Local synthetic bass to check placed alternate provenance.";
        lyria::InstrumentPartTarget target;
        requireLyria(lyria::describeInstrumentPart(context, lyria::InstrumentRole::bass,
                                                  lyria::InstrumentPartScope::loop, {}, target).wasOk() &&
                         lyria::draftInstrumentPart(context, target, brief).wasOk(),
                     "Could not prepare a saved performance with its original musical target.");
        lyria::Receipt receipt;
        lyria::Take take;
        const auto job = String::repeatedString(jobDigit, 64);
        requireLyria(lyria::beginProviderReceipt(song.folder, brief,
                         {"stable-audio-3", "https://api.stability.ai/v2beta/audio/stable-audio/text-to-audio",
                          "TrackType: Instrument\nBass fixture", String::repeatedString(jobDigit, 64)}, receipt).wasOk() &&
                         lyria::rememberProviderJob(receipt, job).wasOk() &&
                         lyria::receiveProviderAudio(song.folder, brief, audio, "audio/wav", job, take, receipt).wasOk() &&
                         lyria::finishReceipt(receipt, "completed", {}, &take, job).wasOk(),
                     "Could not authenticate the locally retained Stable Audio take.");
        return take;
    };
    const auto first = deliver(song, "A in its original loop", "a", 48000, 71.);
    auto earlierContext = song;
    earlierContext.loopStart = 9.;
    earlierContext.loopEnd = 13.;
    auto second = deliver(earlierContext, "B from a different span", "b", 44100, 103.);
    const Range<double> fixed{2., 6.};
    lyria::ExcerptSource source;
    requireLyria(lyria::inspectExcerptSource(song.folder, first, source).wasOk(), "Could not inspect original part audio.");
    const lyria::TakeExcerpt initial{source, {700, 48000}, {{15500, 3.625}}, -.25};
    int track = -1, clip = -1;
    requireLyria(lyria::fitExcerpt(song, first, fixed, initial, track).wasOk() && track == 0,
                 "Could not create the initial placed fit.");
    auto& channel = song.tracks.front();
    channel.gain = .58f;
    channel.pan = -.6f;
    channel.inserts.push_back({"echo"});
    auto& live = channel.clips.front();
    requireLyria(lyria::retainPlacedInstrumentFit(song, first, initial, live).wasOk(),
                 "Could not record the original placed fit.");
    live.name = "Manual bass comp name";
    live.gain.trimDb = -5.25f;
    live.gain.fadeIn = {0., .375, FadeLaw::linear, true, {}};
    live.gain.fadeOut = {3.5, 4., FadeLaw::equalPower, true, {}};
    const auto id = live.id, host = channel.id;
    const auto originalGain = live.gain;
    Clip other;
    other.file = live.file;
    other.beat = .5;
    other.length = .5;
    const auto otherId = other.id;
    channel.clips.push_back(std::move(other));
    song.loopStart = 0.;
    song.loopEnd = 2.;
    lyria::PlacedInstrumentFit review;
    lyria::ComparedTake candidate;
    requireLyria(lyria::reopenPlacedInstrumentFit(song, host, id, review).wasOk() &&
                     review.destination == fixed && second.brief.instrumentPart->timing.startBeat == 9. &&
                     lyria::canTryPlacedInstrumentAlternate(review, second) &&
                     !lyria::canTryPlacedInstrumentAlternate(review, first) &&
                     lyria::capturePlacedInstrumentAlternate(song, review, second, candidate).wasOk(),
                 "A compatible saved role could not be reviewed against the fixed placed span.");
    auto wrongRole = second;
    wrongRole.brief.instrumentPart->role = lyria::InstrumentRole::drums;
    auto basedGain = song;
    auto& sourceEdited = basedGain.tracks.front().clips.front();
    const ConductorMap gainClock(basedGain);
    requireLyria(clipGain::setFade(sourceEdited, true, .125, .375, FadeLaw::equalPower, gainClock).wasOk() &&
                     clipGain::setNode(sourceEdited, -1, 2.25, -8., GainInterpolation::smooth, false, gainClock).wasOk(),
                 "Could not create source-based gain edits for the alternate.");
    lyria::ComparedTake refused;
    requireLyria(!lyria::canTryPlacedInstrumentAlternate(review, wrongRole) &&
                     lyria::capturePlacedInstrumentAlternate(song, review, wrongRole, refused).failed() &&
                     lyria::capturePlacedInstrumentAlternate(basedGain, review, second, refused).failed(),
                 "An incompatible role or stale placed review was allowed to replace the existing source.");

    const lyria::TakeExcerpt update{candidate.source, {3500, 44100}, {{19500, 4.25}}, .75};
    lyria::PlacedInstrumentFit gainReview;
    requireLyria(lyria::reopenPlacedInstrumentFit(basedGain, host, id, gainReview).wasOk() &&
                     lyria::capturePlacedInstrumentAlternate(basedGain, gainReview, second, refused).wasOk() &&
                     lyria::revisePlacedInstrumentFit(basedGain, gainReview, second, update, track, clip, &refused).wasOk(),
                 "Source gain edits prevented the alternate from updating the placed clip.");
    const auto migratedFade = clipGain::fadeRange(sourceEdited, true, gainClock);
    requireLyria(std::abs(migratedFade.getStart() - .125) < 1.e-9 &&
                     std::abs(migratedFade.getEnd() - .375) < 1.e-9 &&
                     std::abs(clipGain::nodeBeat(sourceEdited, 0, gainClock) - 2.25) < 1.e-9,
                 "The alternate lost the musical positions of the placed part's source gain edits.");
    const auto unchanged = sessionSnapshotDigest(song);
    const auto sourceA = SHA256(first.audio), sourceB = SHA256(second.audio);
    MemoryBlock alternateBytes, firstBytes;
    requireLyria(second.audio.loadFileAsData(alternateBytes) && second.audio.appendText(" ") &&
                     lyria::revisePlacedInstrumentFit(song, review, second, update, track, clip, &candidate).failed() &&
                     sessionSnapshotDigest(song) == unchanged &&
                     second.audio.replaceWithData(alternateBytes.getData(), alternateBytes.getSize()),
                 "A changed alternate media file partially revised the placed fit.");
    requireLyria(lyria::capturePlacedInstrumentAlternate(song, review, second, candidate).wasOk() &&
                     lyria::setRejected(song.folder, second, true).wasOk() &&
                     lyria::revisePlacedInstrumentFit(song, review, second, update, track, clip, &candidate).failed() &&
                     sessionSnapshotDigest(song) == unchanged &&
                     lyria::setRejected(song.folder, second, false).wasOk(),
                 "A changed alternate take record was accepted after review.");
    requireLyria(lyria::capturePlacedInstrumentAlternate(song, review, second, candidate).wasOk() &&
                     first.audio.loadFileAsData(firstBytes) && first.audio.appendText(" ") &&
                     lyria::revisePlacedInstrumentFit(song, review, second, update, track, clip, &candidate).failed() &&
                     sessionSnapshotDigest(song) == unchanged &&
                     first.audio.replaceWithData(firstBytes.getData(), firstBytes.getSize()) &&
                     lyria::reopenPlacedInstrumentFit(song, host, id, review).wasOk(),
                 "A changed original source still allowed its old reviewed fit to update.");

    auto switched = song;
    requireLyria(lyria::capturePlacedInstrumentAlternate(switched, review, second, candidate).wasOk(),
                 "Could not repin the alternate after synthetic stale checks.");
    auto reopenedUpdate = update;
    reopenedUpdate.source = candidate.source;
    requireLyria(lyria::revisePlacedInstrumentFit(switched, review, second, reopenedUpdate, track, clip, &candidate).wasOk(),
                 "The reviewed alternate could not update the placed clip.");
    const auto& changed = switched.tracks.front().clips.front();
    requireLyria(track == 0 && clip == 0 && switched.tracks.size() == 1 &&
                     switched.tracks.front().id == host && switched.tracks.front().clips.size() == 2 &&
                     switched.tracks.front().clips.back().id == otherId && sameCueMixRouting(song, switched) &&
                     changed.id == id && changed.name == "Manual bass comp name" && changed.gain == originalGain &&
                     changed.beat == 2. && changed.length == 4. && changed.elastic.pitchSemitones == .75 &&
                     switched.folder.getChildFile(changed.file) == second.audio && changed.partFit &&
                     changed.partFit->audioSHA256 == sourceB.toHexString() &&
                     changed.partFit->requestId == second.requestId &&
                     lyria::validatePlacedInstrumentFit(switched, review, track, clip).failed() &&
                     SHA256(first.audio) == sourceA && SHA256(second.audio) == sourceB,
                 "The source swap changed track processing, clip identity, timeline gain, or original media.");
    const auto archive = temp.getChildFile("Placed alternate fit.undercutpack");
    const auto restored = temp.getChildFile("Restored placed alternate");
    File manifest;
    Session recalled;
    lyria::PlacedInstrumentFit reopened;
    requireLyria(saveSession(switched).wasOk() && projectTransfer::pack(switched, {}, archive, false).wasOk() &&
                     projectTransfer::unpack(archive, restored, manifest).wasOk() && loadSession(manifest, recalled).wasOk() &&
                     lyria::reopenPlacedInstrumentFit(recalled, host, id, reopened).wasOk() &&
                     reopened.reviewed.take.requestId == second.requestId && reopened.destination == fixed &&
                     reopened.reviewed.excerpt.frames == reopenedUpdate.frames &&
                     reopened.reviewed.excerpt.fitAnchors == reopenedUpdate.fitAnchors &&
                     reopened.reviewed.excerpt.pitchSemitones == reopenedUpdate.pitchSemitones &&
                     SHA256(restored.getChildFile(first.audio.getRelativePathFrom(song.folder))) == sourceA &&
                     SHA256(restored.getChildFile(second.audio.getRelativePathFrom(song.folder))) == sourceB,
                 "Strict Working recall did not preserve the alternate's authored fit and both original takes.");
}

void checkInstrumentPartPulse(const File& temp)
{
    const auto project = temp.getChildFile("Instrument part pulse");
    requireLyria(createLayout(project).wasOk(), "Could not collect the source pulse fixture.");
    const auto file = temp.getChildFile("Source pulse fixture.wav");
    constexpr int rate = 48000, frames = 8 * rate;
    {
        std::unique_ptr<OutputStream> stream = file.createOutputStream();
        auto writer = WavAudioFormat().createWriterFor(stream, AudioFormatWriterOptions()
            .withSampleRate(rate).withNumChannels(2).withBitsPerSample(24));
        AudioBuffer<float> pcm(2, frames);
        pcm.clear();
        auto hit = [&](double seconds) {
            const int begin = roundToInt(seconds * rate);
            for (int i = 0; i < 2400 && begin + i < frames; ++i)
            {
                const double t = double(i) / rate;
                const float value = float(.42 * std::exp(-115. * t) * std::cos(MathConstants<double>::twoPi * 147. * t));
                pcm.setSample(0, begin + i, value);
                pcm.setSample(1, begin + i, value * .8f);
            }
        };
        for (int n = 0; n < 9; ++n) hit(.2 + .45 * n);
        for (int n = 0; n < 7; ++n) hit(4.2 + .57 * n);
        requireLyria(writer && writer->writeFromAudioSampleBuffer(pcm, 0, frames), "Could not write both source pulses.");
    }
    MemoryBlock bytes;
    lyria::Brief brief;
    brief.title = "Native source pulse fixture";
    lyria::Take take;
    requireLyria(file.loadFileAsData(bytes) && lyria::receive(project, brief, audioResponse(bytes), take).wasOk(),
                 "Could not collect the original source pulse.");
    lyria::ExcerptSource source;
    requireLyria(lyria::inspectExcerptSource(project, take, source).wasOk(), "Could not inspect the source pulse sample rates.");
    const auto unchanged = SHA256(take.audio);
    lyria::PartPulseReview varied, stable, sparse;
    const Range<int64> edited{4800, frames};
    requireLyria(lyria::reviewInstrumentPartPulse(project, take, {source, edited}, varied).wasOk() &&
                     varied.frames == edited && varied.detected == 16 && varied.attacks.size() == 16 && varied.changes &&
                     varied.pulsesPerMinute == 0. && std::abs(varied.earlyPulse - 133.3333) < .9 &&
                     std::abs(varied.latePulse - 105.2632) < .9 && edited.contains(varied.attacks.front()),
                 "The native measure turned a changing rhythmic response into one misleading pulse.");
    requireLyria(lyria::reviewInstrumentPartPulse(project, take, {source, {4800, 4 * rate}}, stable).wasOk() &&
                     !stable.changes && std::abs(stable.pulsesPerMinute - 133.3333) < .9 && stable.detected == 9,
                 "The detector did not measure a supported steady pulse on the selected native frames.");
    requireLyria(lyria::reviewInstrumentPartPulse(project, take, {source, {0, rate}}, sparse).wasOk() &&
                     !sparse.changes && sparse.pulsesPerMinute == 0. && sparse.detected == 2,
                 "A sparse source received an unsupported tempo claim.");
    ++source.bytes;
    requireLyria(lyria::reviewInstrumentPartPulse(project, take, {source, edited}, sparse).failed() &&
                     sparse.detected == 2 && SHA256(take.audio) == unchanged,
                 "Stale source analysis replaced a published result or edited the original audio.");
}

void checkPartScoreGuide(const File& temp)
{
    Session song;
    song.folder = temp.getChildFile("Written part score");
    song.name = "Written part score";
    song.bars = 4;
    song.bpm = 120.;
    song.tempos = {{0., 120., true}, {8., 98., false}};
    song.loopStart = 3.;
    song.loopEnd = 11.;
    requireLyria(createLayout(song.folder).wasOk(), "Could not create the scoped MIDI guide fixture.");
    auto bass = makeTrack("midi", "Written bass", 0);
    Clip first;
    first.name = "Pickup and answer";
    first.beat = 2.;
    first.length = 4.;
    first.notes = {{33, .5, 1.5, .7f}, {36, 1.75, .25, .8f}, {46, 0., .25, .7f}};
    Clip second;
    second.name = "Second phrase";
    second.beat = 7.;
    second.length = 6.;
    second.notes = {{43, .25, .75, .6f}};
    bass.clips = {first, second};
    auto backing = makeTrack("midi", "Unrelated manual harmony", 1);
    Clip chords;
    chords.length = 12.;
    chords.notes = {{76, 4., 4., .7f}};
    backing.clips.push_back(chords);
    song.tracks = {bass, backing};
    lyria::InstrumentPartTarget part;
    lyria::Brief approved;
    requireLyria(lyria::describeInstrumentPart(song, lyria::InstrumentRole::bass,
                                              lyria::InstrumentPartScope::loop, {}, part).wasOk() &&
                     lyria::draftInstrumentPart(song, part, approved).wasOk(),
                 "Could not match the true part target for the score.");
    const auto target = Range<double>(3., 11.);
    const ConductorMap clock(song);
    lyria::PartScoreDraft one, all;
    const auto pickupTime = timeline::clockText(clock.secondsBetween(3., 3.75));
    const auto laterTime = timeline::clockText(clock.secondsBetween(3., 7.25));
    requireLyria(lyria::partScoreGuide(song, target, bass.id, first.id, one).wasOk() &&
                     lyria::partScoreGuide(song, target, bass.id, {}, all).wasOk() &&
                     one.text.contains("A1/1@89 held") && one.text.contains("0.75 @ " + pickupTime) &&
                     one.text.contains("C2/0.25@102") && !one.text.contains("A#2") &&
                     !one.text.contains("G2/") && all.text.contains("4.25 @ " + laterTime) && all.text.contains("G2/0.75@76") &&
                     !all.text.contains("E5/") && one.source.sourceSHA256 != all.source.sourceSHA256,
                 "The whole-part MIDI guide did not capture the clipped pickup, actual pitch and spacing from exactly the intended clips.");
    approved.scoreGuide = all.text + "\nKeep the final response sparse and approach the cadence by step.";
    approved.partScore = all.source;
    auto changed = song;
    changed.tracks[0].clips[0].notes[2].pitch = 47;
    changed.tracks[1].clips.front().notes.front().pitch = 78;
    requireLyria(lyria::validatePartScore(changed, approved).wasOk(),
                 "Editing notes outside the scope or on another track invalidated the approved part score.");
    changed.tracks[0].clips[1].notes.front().beat += .125;
    requireLyria(lyria::validatePartScore(changed, approved).failed(), "An edited sounding note left the old score eligible.");
    auto detached = approved;
    detached.partScore.reset();
    requireLyria(lyria::validatePartScore(changed, detached).wasOk() && detached.scoreGuide == approved.scoreGuide,
                 "A deliberate text-only guide did not retain the approved musical directions.");
    lyria::RequestPreview preview;
    lyria::Receipt request;
    requireLyria(lyria::previewRequest(song.folder, approved, {}, preview).wasOk() &&
                     lyria::beginReceipt(song.folder, approved, request).wasOk() &&
                     preview.payloadSHA256 == request.record["payloadSHA256"].toString() &&
                     preview.prompt.contains("Producer-approved written part score") && preview.prompt.contains(approved.scoreGuide) &&
                     !preview.prompt.contains(all.source.sourceSHA256) && !preview.prompt.contains(bass.id),
                 "The exact payload lost edited note directions or sent private source IDs and evidence.");
    lyria::Draft saved, restored;
    const auto archive = temp.getChildFile("Written part score.undercutpack");
    const auto transfer = temp.getChildFile("Written part score exchange");
    File manifest;
    Session reread;
    requireLyria(lyria::saveDraft(song.folder, approved, saved).wasOk() &&
                     projectTransfer::pack(song, {}, archive, false).wasOk() &&
                     projectTransfer::unpack(archive, transfer, manifest).wasOk() && loadSession(manifest, reread).wasOk() &&
                     lyria::readDraft(transfer, transfer.getChildFile(saved.file.getRelativePathFrom(song.folder)), restored).wasOk() &&
                     restored.brief.partScore && restored.brief.partScore->sourceSHA256 == all.source.sourceSHA256 &&
                     restored.brief.scoreGuide == approved.scoreGuide && lyria::validatePartScore(reread, restored.brief).wasOk(),
                 "Working recall changed approved score text, source identity or its exact note timing evidence.");
}

void checkSectionAlternate(const File& temp, const MemoryBlock& audio)
{
    Session song;
    song.folder = temp.getChildFile("Section alternate study");
    song.name = "Section alternate study";
    song.bpm = 126.;
    song.bars = 8;
    song.sections = {{"intro-private", "Intro", 0.}, {"hook-private", "Original hook", 4.},
                     {"outro-private", "Outro", 16.}};
    requireLyria(createLayout(song.folder).wasOk(), "Could not create the alternate session fixture");
    lyria::Brief original;
    original.title = "Parent take private title";
    original.direction = "This was the full song prompt";
    original.scoreGuide = "Private prior score text";
    original.lyrics = "Whole-song lyric, not this phrase";
    original.key = "F minor";
    original.instrumental = false;
    original.outputFormat = lyria::OutputFormat::mp3;
    original.seconds = 1;
    original.arrangement = {{"intro-private", "Intro", "Thin air in the intro", 0, 200},
                            {"hook-private", "Original hook", "Gated dark saw with a stepped answer", 200, 1000}};
    lyria::Receipt parentReceipt;
    lyria::Take parentTake;
    requireLyria(lyria::validateArrangement(original).wasOk() && lyria::beginReceipt(song.folder, original, parentReceipt).wasOk() &&
                     lyria::receive(song.folder, original, audioResponse(audio), parentTake, &parentReceipt).wasOk() &&
                     lyria::finishReceipt(parentReceipt, "completed", {}, &parentTake).wasOk(),
                 "Could not create the parent take fixture");

    song.sections[1].beat = 8.;
    song.sections[1].name = "Lifted hook";
    song.tempos = {{0.,126.,true}, {16.,90.,false}};
    lyria::Brief variant;
    requireLyria(lyria::draftSectionAlternate(song, parentTake, "hook-private", variant).wasOk() &&
                     variant.section && variant.alternate && variant.section->name == "Lifted hook" &&
                     variant.section->startBeat == 8. && variant.section->endBeat == 16. &&
                     variant.bpm == ConductorMap(song).tempoAt(8.) &&
                     variant.seconds == roundToInt(ConductorMap(song).secondsBetween(8., 16.)) &&
                     variant.arrangement.empty() && variant.scoreGuide.isEmpty() && variant.lyrics.isEmpty() &&
                     !variant.instrumental && variant.key == original.key && variant.outputFormat == original.outputFormat,
                 "Alternate drafting carried stale song timing or lost the parent's palette");
    const auto& origin = *variant.alternate;
    requireLyria(origin.takeId == parentTake.directory.getFileName() && origin.requestId == parentTake.requestId &&
                     origin.frames == Range<int64>(8820, 44100) && origin.sampleRate == 44100. &&
                     origin.sha256 == SHA256(audio).toHexString(),
                 "Alternate draft did not pin the original request and source bounds");
    auto removed = song;
    removed.sections[1].id = "same-name-unrelated-id";
    lyria::Brief unmodified = variant;
    requireLyria(lyria::draftSectionAlternate(removed, parentTake, "hook-private", unmodified).failed() &&
                     unmodified.alternate && unmodified.alternate->sha256 == origin.sha256,
                 "A deleted section was silently replaced by one with the same name");

    variant.direction += "\n\nShift the answer up by one octave.";
    const auto payload = JSON::toString(lyria::requestBody(variant), true);
    auto withoutOrigin = variant;
    withoutOrigin.alternate.reset();
    requireLyria(payload == JSON::toString(lyria::requestBody(withoutOrigin), true) &&
                     payload.contains("Gated dark saw") && payload.contains("Shift the answer") &&
                     !payload.contains(original.title) && !payload.contains(original.direction) &&
                     !payload.contains(original.lyrics) && !payload.contains(original.scoreGuide) &&
                     !payload.contains(origin.takeId) && !payload.contains(origin.requestId) && !payload.contains(origin.sha256),
                 "The section prompt leaked local ancestry or the unrelated full song brief");
    lyria::Receipt laterReceipt;
    lyria::Take alternate;
    requireLyria(lyria::beginReceipt(song.folder, variant, laterReceipt).wasOk() &&
                     lyria::receive(song.folder, variant, audioResponse(audio), alternate, &laterReceipt).wasOk() &&
                     lyria::finishReceipt(laterReceipt, "completed", {}, &alternate).wasOk() &&
                     alternate.brief.alternate && alternate.brief.alternate->takeId == origin.takeId &&
                     JSON::parse(laterReceipt.path)["brief"]["alternateOrigin"]["requestId"].toString() == origin.requestId,
                 "Local lineage was lost from the request receipt or the retained alternate");
    lyria::Brief branch;
    requireLyria(lyria::draftSectionAlternate(song, alternate, "hook-private", branch).wasOk() && branch.alternate &&
                     branch.alternate->frames == Range<int64>(0, 44100) && branch.alternate->takeId == alternate.directory.getFileName(),
                 "A section-only alternate did not branch from its complete returned performance");

    lyria::ComparedTake compared;
    lyria::Brief excerptAlternate;
    const Range<int64> auditedFrames{11025, 35280};
    requireLyria(lyria::captureComparedTake(song, parentTake, compared).wasOk() &&
                     lyria::draftComparedExcerptAlternate(song, compared, auditedFrames, excerptAlternate).wasOk() &&
                     excerptAlternate.alternate && excerptAlternate.alternate->frames == auditedFrames &&
                     excerptAlternate.alternate->takeRecordSHA256 == compared.takeRecordSHA256 &&
                     excerptAlternate.alternate->sha256 == compared.audioSHA256 && excerptAlternate.seconds == 1 &&
                     !excerptAlternate.section && excerptAlternate.arrangement.empty() &&
                     excerptAlternate.scoreGuide.isEmpty() && excerptAlternate.lyrics.isEmpty() &&
                     excerptAlternate.direction.contains("Gated dark saw"),
                 "Compared alternate lost its exact excerpt, receipt, duration or cue scope");
    lyria::Brief crossed;
    requireLyria(lyria::draftComparedExcerptAlternate(song, compared, {4410, 35280}, crossed).wasOk() &&
                     !crossed.direction.contains("Gated dark saw") && !crossed.direction.contains("Thin air") &&
                     !crossed.direction.contains(original.direction),
                 "An excerpt crossing cues carried a mismatched song or cue prompt");
    auto promptOnly = excerptAlternate;
    promptOnly.alternate.reset();
    const auto excerptPayload = JSON::toString(lyria::requestBody(excerptAlternate), true);
    requireLyria(excerptPayload == JSON::toString(lyria::requestBody(promptOnly), true) &&
                     !excerptPayload.contains(compared.takeRecordSHA256) && !excerptPayload.contains(compared.audioSHA256),
                 "Audited source metadata was included in the provider body");
    lyria::Draft savedExcerpt;
    requireLyria(lyria::saveDraft(song.folder, excerptAlternate, savedExcerpt).wasOk(),
                 "Could not save the compared excerpt alternate");
    lyria::Receipt excerptRequest;
    lyria::Take excerptReturned;
    requireLyria(lyria::beginReceipt(song.folder, excerptAlternate, excerptRequest).wasOk() &&
                     lyria::receive(song.folder, excerptAlternate, audioResponse(audio), excerptReturned, &excerptRequest).wasOk() &&
                     lyria::finishReceipt(excerptRequest, "completed", {}, &excerptReturned).wasOk(),
                 "Could not retain an alternate returned for the audited excerpt");

    const auto archive = temp.getChildFile("Section alternate lineage.undercutpack");
    const auto restored = temp.getChildFile("Alternate lineage restored");
    File manifest;
    requireLyria(saveSession(song).wasOk() && projectTransfer::pack(song, {}, archive, false).wasOk() &&
                     projectTransfer::unpack(archive, restored, manifest).wasOk(),
                 "Working package did not include the linked alternate and parent");
    const auto library = lyria::library(restored);
    const auto found = std::find_if(library.begin(), library.end(), [&](const auto& take) {
        return take.directory.getFileName() == alternate.directory.getFileName();
    });
    requireLyria(found != library.end() && found->brief.alternate &&
                     JSON::toString(lyria::requestBody(found->brief), true) == payload,
                 "Moving the project changed the alternate request or lost the parent link");
    lyria::Take cueTake;
    lyria::TakeExcerpt cue;
    requireLyria(lyria::readAlternateParent(restored, *found->brief.alternate, cueTake, cue).wasOk() &&
                     cueTake.audio.isAChildOf(restored) && cueTake.requestId == origin.requestId && cue.frames == origin.frames,
                 "Reopening did not find the parent cue at its original bounds");
    Session sessionAfterMove;
    projectMedia::Audit audit;
    requireLyria(loadSession(manifest, sessionAfterMove).wasOk() && projectMedia::scan(sessionAfterMove, audit).wasOk(),
                 "Could not inspect the restored lineage media");
    const auto pin = std::find_if(audit.entries.begin(), audit.entries.end(), [&](const auto& item) {
        return item.path == lyria::alternateParentPath(origin) + origin.audioName;
    });
    requireLyria(pin != audit.entries.end() && pin->status == projectMedia::Status::verified &&
                     pin->expectedSha256 == origin.sha256 && pin->usedBy.size() >= 3,
                 "Receipt lineage did not verify the original parent audio hash");
    const auto excerptDrafts = lyria::drafts(restored);
    const auto moved = std::find_if(excerptDrafts.begin(), excerptDrafts.end(), [&](const auto& draft) {
        return draft.file.getFileName() == savedExcerpt.file.getFileName();
    });
    const auto pinnedReceipt = std::find_if(audit.entries.begin(), audit.entries.end(), [&](const auto& item) {
        return item.path == lyria::alternateParentPath(*excerptAlternate.alternate) + "take.json";
    });
    lyria::Take movedTake;
    lyria::TakeExcerpt movedExcerpt;
    requireLyria(moved != excerptDrafts.end() && moved->brief.alternate &&
                     moved->brief.alternate->takeRecordSHA256 == compared.takeRecordSHA256 &&
                     pinnedReceipt != audit.entries.end() && pinnedReceipt->status == projectMedia::Status::verified &&
                     pinnedReceipt->expectedSha256 == compared.takeRecordSHA256 &&
                     lyria::readAlternateParent(restored, *moved->brief.alternate, movedTake, movedExcerpt).wasOk() &&
                     movedExcerpt.frames == auditedFrames,
                 "Working transfer lost the compared alternate or its verified parent receipt");
    const auto returned = std::find_if(library.begin(), library.end(), [&](const auto& candidate) {
        return candidate.directory.getFileName() == excerptReturned.directory.getFileName();
    });
    std::array<lyria::ComparedTake, 2> pair;
    std::array<Range<int64>, 2> windows;
    requireLyria(returned != library.end() &&
                     lyria::captureAlternateParentComparison(sessionAfterMove, *returned, pair, windows).wasOk() &&
                     windows[0] == auditedFrames && windows[1] == Range<int64>(0, 44100) &&
                     pair[0].audio == movedTake.audio && pair[1].audio == returned->audio &&
                     pair[0].takeRecordSHA256 == compared.takeRecordSHA256,
                 "Returned alternate comparison lost the exact parent excerpt or the alternate's own length");
    lyria::Take reviewedTake;
    lyria::TakeExcerpt reviewed;
    requireLyria(lyria::reopenComparedTakeWindow(sessionAfterMove, pair[0], windows[0], {.12, .75}, reviewedTake, reviewed).wasOk() &&
                     reviewedTake.audio == pair[0].audio && reviewed.frames == Range<int64>(16317, 35280) &&
                     lyria::reopenComparedTakeWindow(sessionAfterMove, pair[0], windows[0], {.70, .80}, reviewedTake, reviewed).failed() &&
                     lyria::reopenComparedTakeWindow(sessionAfterMove, pair[1], windows[1], {.12, .75}, reviewedTake, reviewed).wasOk() &&
                     reviewedTake.audio == pair[1].audio && reviewed.frames == Range<int64>(5292, 33075),
                 "Compare review did not map either side to audible native frames independently");
    requireLyria(lyria::reopenComparedTakeWindow(sessionAfterMove, pair[0], windows[0], {.12, .75}, reviewedTake, reviewed).wasOk(),
                 "The parent excerpt was unavailable for direct placement");
    auto placement = sessionAfterMove;
    const double playhead = 15.75; // The raw clip crosses the tempo event at beat 16.
    const auto duration = double(reviewed.frames.getLength()) / reviewed.source.sampleRate;
    const ConductorMap clock(placement);
    auto channel = makeTrack("audio", "Manual audio", int(placement.tracks.size()));
    Clip manual;
    manual.name = "Recorded phrase";
    manual.file = "Sources/Audio/Recorded phrase.wav";
    manual.beat = 15.;
    manual.length = 2.25;
    manual.offset = .08;
    const auto manualFile = placement.folder.getChildFile(manual.file);
    requireLyria(manualFile.getParentDirectory().createDirectory().wasOk() &&
                     manualFile.replaceWithData(audio.getData(), audio.getSize()),
                 "Could not collect the manual clip for the Reference lane");
    String earlierLane;
    requireLyria(comp::addTake(manual, "Earlier take", manual.file, 0., .05, .23, clock, &earlierLane).wasOk() &&
                     comp::selectRange(manual, earlierLane, .1, .25, clock).wasOk(),
                 "Could not prepare the original comp for the Reference lane");
    channel.clips.push_back(manual);
    const auto host = placement.tracks.size();
    const auto trackId = channel.id;
    placement.tracks.push_back(std::move(channel));
    auto attach = [&](Session& target, double cursor, lyria::ExcerptLane& lane) {
        return lyria::attachExcerptAsTake(target, reviewedTake, reviewed, trackId, manual.id, cursor, lane,
                                          lyria::ExcerptLaneAnchor::playhead);
    };
    lyria::ExcerptLane lane, repeated;
    auto blocked = placement;
    auto& blockedClip = blocked.tracks[host].clips.front();
    blockedClip.elastic.pitchSemitones = 2.;
    requireLyria(attach(blocked, playhead, lane).failed() && !lane.added, "A pitched clip accepted raw attachment");
    blockedClip.elastic.pitchSemitones = 0.;
    blockedClip.elastic.enabled = true;
    requireLyria(attach(blocked, playhead, lane).failed() && !lane.added, "A warped clip accepted raw attachment");
    blocked.tracks[host].freeze.emplace();
    requireLyria(attach(blocked, playhead, lane).failed() && !lane.added &&
                     blockedClip.takes.size() == manual.takes.size(), "A frozen clip accepted or changed a lane");
    const auto before = placement;
    requireLyria(attach(placement, 14.98, lane).failed() && attach(placement, 17.2, lane).failed() && !lane.added &&
                     placement.tracks[host].clips.front().takes.size() == manual.takes.size() &&
                     attach(placement, playhead, lane).wasOk() && lane.added && lane.track == int(host) &&
                     attach(placement, playhead, repeated).wasOk() && !repeated.added && repeated.laneId == lane.laneId,
                 "Attachment ignored the clip boundaries or duplicated the exact lane");
    const auto& clipWithTake = placement.tracks[host].clips.front();
    const auto& received = clipWithTake.takes.back();
    requireLyria(clipWithTake.takes.size() == 3 && received.id == lane.laneId &&
                     received.offset == double(16317) / 44100. && received.length == duration &&
                     clock.beatAfterSeconds(playhead, received.length) > 16. &&
                     std::abs(received.start - (manual.offset + clock.secondsBetween(manual.beat, playhead))) < 1.e-10 &&
                     placement.folder.getChildFile(received.file) == reviewedTake.audio &&
                     clipWithTake.compRanges.size() == 1 && clipWithTake.compRanges[0].takeId == earlierLane &&
                     clipWithTake.compRanges[0].start == manual.compRanges[0].start &&
                     clipWithTake.compRanges[0].end == manual.compRanges[0].end,
                 "Attachment changed the source frames, its cross-tempo alignment or a previous comp choice");
    Engine engine(false);
    auto render = [&](Session snapshot, const File& output) {
        snapshot.loopStart = manual.beat;
        snapshot.loopEnd = manual.beat + manual.length;
        snapshot.renderRate = 44100;
        snapshot.renderBits = 32;
        snapshot.exportTailSeconds = 0.;
        requireLyria(engine.exportAudio(snapshot, output, int(host), true).isEmpty(),
                     "Could not render the Reference attachment for audio comparison");
        return SHA256(output);
    };
    requireLyria(render(before, temp.getChildFile("Manual before Reference.wav")) ==
                     render(placement, temp.getChildFile("Manual after Reference.wav")),
                 "Adding an unswiped Reference lane changed the audible comp");

    const auto existing = placement.tracks.size();
    int placedIndex = -1;
    requireLyria(lyria::placeExcerptAtPlayhead(placement, reviewedTake, reviewed, -1., placedIndex).failed() &&
                     placement.tracks.size() == existing && placedIndex == -1 &&
                     lyria::placeExcerptAtPlayhead(placement, reviewedTake, reviewed, playhead, placedIndex).wasOk() &&
                     placedIndex == int(existing),
                 "Direct placement did not commit one editable new track at the requested playhead");
    const auto& placed = placement.tracks.back().clips.front();
    requireLyria(placed.beat == playhead && placed.beat + placed.length > 16. && placed.timeLocked &&
                     !placed.elastic.enabled && placed.offset == double(16317) / 44100. &&
                     std::abs(ConductorMap(placement).secondsBetween(placed.beat, placed.beat + placed.length) - duration) < 1.e-10,
                 "Placement stretched the parent, included its padded tail or lost the exact source offset");
    const auto placementArchive = temp.getChildFile("Direct Reference placement.undercutpack");
    const auto placedRoot = temp.getChildFile("Restored direct Reference placement");
    File placedManifest;
    Session placedRestored;
    requireLyria(projectTransfer::pack(placement, {}, placementArchive, false).wasOk() &&
                     projectTransfer::unpack(placementArchive, placedRoot, placedManifest).wasOk() &&
                     loadSession(placedManifest, placedRestored).wasOk(),
                 "Working transfer could not reopen the placed Reference excerpt");
    const auto& reopenedClip = placedRestored.tracks.back().clips.front();
    const auto& reopenedLane = placedRestored.tracks[host].clips.front().takes.back();
    lyria::Take placedSource;
    requireLyria(reopenedClip.file == placed.file && reopenedClip.timeLocked && !reopenedClip.elastic.enabled &&
                     std::abs(reopenedClip.offset - placed.offset) < 1.e-10 &&
                     std::abs(reopenedClip.length - placed.length) < 1.e-10 &&
                     lyria::readPlacedTakeSource(placedRoot, reopenedClip, placedSource).wasOk() &&
                     placedSource.requestId == pair[0].requestId &&
                     SHA256(placedSource.audio).toHexString() == pair[0].audioSHA256 &&
                     SHA256(placedSource.directory.getChildFile("take.json")).toHexString() == pair[0].takeRecordSHA256,
                 "Working transfer lost the direct excerpt timing or its original take link");
    requireLyria(reopenedLane.id == lane.laneId && reopenedLane.file == reopenedClip.file &&
                     std::llround(reopenedLane.offset * reviewed.source.sampleRate) == reviewed.frames.getStart() &&
                     std::llround((reopenedLane.offset + reopenedLane.length) * reviewed.source.sampleRate) == reviewed.frames.getEnd() &&
                     placedRestored.tracks[host].clips.front().compRanges[0].takeId == earlierLane,
                 "Working transfer lost the exact alternate lane or the original comp choice");
    auto altered = audio;
    static_cast<unsigned char*>(altered.getData())[altered.getSize() - 1] ^= 1;
    requireLyria(cueTake.audio.replaceWithData(altered.getData(), altered.getSize()) &&
                     lyria::readAlternateParent(restored, origin, cueTake, cue).failed() &&
                     JSON::toString(lyria::requestBody(found->brief), true) == payload,
                 "Changed parent bytes remained auditionable or modified the independently saved request");
    requireLyria(cueTake.audio.replaceWithData(audio.getData(), audio.getSize()), "Could not restore parent audio");
    const auto metadata = movedTake.directory.getChildFile("take.json");
    requireLyria(metadata.appendText("\n") &&
                     lyria::readAlternateParent(restored, *moved->brief.alternate, movedTake, movedExcerpt).failed() &&
                     lyria::captureAlternateParentComparison(sessionAfterMove, *returned, pair, windows).failed(),
                 "A changed parent receipt remained usable for an audited excerpt");
}

void checkExcerptComp(Session working, const lyria::Take& take, const lyria::TakeExcerpt& excerpt,
                      const MemoryBlock& originalAudio)
{
    const String manualPath = "Sources/Audio/Recorded keys.wav";
    {
        std::unique_ptr<OutputStream> output = working.folder.getChildFile(manualPath).createOutputStream();
        auto writer = WavAudioFormat().createWriterFor(output, AudioFormatWriterOptions().withSampleRate(44100)
            .withNumChannels(2).withBitsPerSample(24));
        AudioBuffer<float> recorded(2, 44100);
        for (int frame = 0; frame < recorded.getNumSamples(); ++frame)
        {
            const auto phase = MathConstants<double>::twoPi * 311. * frame / recorded.getNumSamples();
            recorded.setSample(0, frame, float(.25 * std::sin(phase)));
            recorded.setSample(1, frame, float(.15 * std::sin(phase + .3)));
        }
        requireLyria(writer && writer->writeFromAudioSampleBuffer(recorded, 0, recorded.getNumSamples()),
                     "Could not create the collected manual recording fixture");
    }
    auto host = makeTrack("audio", "Recorded keys", 0);
    Clip recording;
    recording.name = "Recorded phrase";
    recording.file = manualPath;
    recording.beat = 4.25;
    recording.length = 1.18;
    recording.offset = .15;
    const ConductorMap clock(working);
    requireLyria(elastic::fitBeats(recording, 1.35, clock).wasOk(), "Could not retain the destination warp fixture");
    String priorLane;
    requireLyria(comp::addTake(recording, "Earlier edit", manualPath, 0., .08, .75, clock, &priorLane).wasOk() &&
                     comp::selectRange(recording, priorLane, .08, .25, clock).wasOk(), "Could not author an existing comp");
    const auto trackId = host.id, clipId = recording.id;
    host.clips.push_back(recording);
    working.tracks.push_back(std::move(host));
    const auto before = working;
    constexpr double placement = .36;

    // A modeless editor can remain open during a track reorder, an inserted clip or a rename.
    std::swap(working.tracks.front(), working.tracks.back());
    auto another = recording;
    another.id = Uuid().toString();
    another.beat += 3.;
    working.tracks.front().clips.insert(working.tracks.front().clips.begin(), another);
    working.tracks.front().clips[1].name = "Renamed phrase";
    const auto reordered = working;
    lyria::ExcerptLane lane;
    auto stale = excerpt;
    ++stale.source.bytes;
    requireLyria(lyria::attachExcerptAsTake(working, take, stale, trackId, clipId, placement, lane).failed() &&
                     !lane.added && working.tracks.front().clips[1].takes.size() == 2,
                 "An open excerpt ignored a changed source stamp");
    auto changed = reordered;
    changed.tracks.front().clips[1].length = .25;
    requireLyria(lyria::attachExcerptAsTake(changed, take, excerpt, trackId, clipId, placement, lane).failed() &&
                     !lane.added && changed.tracks.front().clips[1].takes.size() == 2,
                 "An open excerpt could place a lane beyond a shortened clip");
    changed.tracks.front().clips.erase(changed.tracks.front().clips.begin() + 1);
    changed.tracks.front().clips[0].name = "Renamed phrase";
    requireLyria(lyria::attachExcerptAsTake(changed, take, excerpt, trackId, clipId, placement, lane).failed() &&
                     !lane.added && changed.tracks.front().clips.front().takes.size() == 2,
                 "A disappeared target was replaced by another clip with the same name");

    requireLyria(lyria::attachExcerptAsTake(working, take, excerpt, trackId, clipId, placement, lane).wasOk() &&
                     lane.added && lane.track == 0 && lane.clip == 1 && lane.laneId.isNotEmpty(),
                 "Adding an excerpt did not follow the original clip by ID");
    const auto& compClip = working.tracks.front().clips[1];
    const auto& attached = compClip.takes.back();
    const auto rate = excerpt.source.sampleRate;
    requireLyria(attached.id == lane.laneId && std::llround(attached.offset * rate) == excerpt.frames.getStart() &&
                     std::llround((attached.offset + attached.length) * rate) == excerpt.frames.getEnd() &&
                     std::abs(attached.start - elastic::sourceAt(recording, placement, clock)) < 1.e-10 &&
                     working.folder.getChildFile(attached.file) == take.audio &&
                     working.tracks.front().clips[0].takes.size() == 2,
                 "The selected source frames or the beat-to-stack alignment changed on attach");
    requireLyria(compClip.compRanges.size() == 1 && compClip.compRanges[0].takeId == priorLane &&
                     compClip.compRanges[0].start == recording.compRanges[0].start &&
                     compClip.compRanges[0].end == recording.compRanges[0].end,
                 "Attaching a lane changed an existing comp choice");
    auto prepared = [&](const Session& session, const Clip& clip) {
        elasticAudio::Asset asset;
        const auto result = elasticAudio::prepare(session, clock, clip, asset);
        if (result.failed()) throw std::runtime_error(result.getErrorMessage().toStdString());
        MemoryBlock bytes;
        requireLyria(asset.file.loadFileAsData(bytes), "Could not read the prepared audio comp");
        return bytes;
    };
    const auto previousPcm = prepared(before, before.tracks.back().clips.front());
    requireLyria(prepared(working, compClip) == previousPcm, "Attaching the lane changed the audible comp");
    auto undoSnapshot = reordered;
    requireLyria(undoSnapshot.tracks.front().clips[1].takes.size() == 2 &&
                     prepared(undoSnapshot, undoSnapshot.tracks.front().clips[1]) == previousPcm,
                 "The pre-attachment checkpoint no longer restores the two original lanes");

    Session restored;
    requireLyria(saveSession(working).wasOk() && loadSession(sessionFile(working), restored).wasOk(),
                 "Could not reopen the excerpt comp");
    lyria::ExcerptLane repeat;
    requireLyria(lyria::attachExcerptAsTake(restored, take, excerpt, trackId, clipId, placement, repeat).wasOk() &&
                     !repeat.added && repeat.laneId == lane.laneId && restored.tracks.front().clips[1].takes.size() == 3,
                 "Recalling the exact attachment created a duplicate lane");
    auto& reopened = restored.tracks.front().clips[1];
    const auto& savedLane = reopened.takes.back();
    requireLyria(std::llround(savedLane.offset * rate) == excerpt.frames.getStart() &&
                     std::llround((savedLane.offset + savedLane.length) * rate) == excerpt.frames.getEnd() &&
                     restored.folder.getChildFile(savedLane.file) == take.audio,
                 "Recall lost the exact excerpt boundaries or original source path");
    requireLyria(comp::selectRange(reopened, repeat.laneId, placement, .70, clock).wasOk(),
                 "The new excerpt could not be selected for the comp");
    const auto* excerptActive = comp::activeTake(reopened, .5, clock);
    const auto* earlierActive = comp::activeTake(reopened, .15, clock);
    requireLyria(excerptActive && earlierActive && excerptActive->id == repeat.laneId && earlierActive->id == priorLane,
                 "The new excerpt is not selectable alongside the earlier comp range");
    MemoryBlock unchanged;
    requireLyria(take.audio.loadFileAsData(unchanged) && unchanged == originalAudio,
                 "Attaching or selecting an excerpt changed the retained Lyria bytes");
}

void checkSavedDrafts(const File& temp)
{
    Session song;
    song.folder = temp.getChildFile("Local generation drafts");
    song.name = "Local generation drafts";
    requireLyria(createLayout(song.folder).wasOk(), "Could not create the draft fixture project");
    const auto sourceImage = temp.getChildFile("Draft mood board.png");
    Image colours(Image::RGB, 40, 32, true);
    Graphics g(colours);
    g.fillAll(Colour(0xff59696f));
    {
        auto output = sourceImage.createOutputStream();
        requireLyria(output && PNGImageFormat().writeImageToStream(colours, *output), "Could not prepare the draft image");
    }
    lyria::ImageReference picture;
    requireLyria(lyria::collectImageReference(song.folder, sourceImage, picture).wasOk(), "Could not collect the draft image");

    lyria::Brief brief;
    brief.title = "Arrangement color study";
    brief.direction = "Make the break spare";
    const String credential = "local-test-secret-never-save";
    brief.lyrics = "Hold the note\n" + credential;
    brief.key = "F minor";
    brief.instrumental = false;
    brief.outputFormat = lyria::OutputFormat::mp3;
    brief.bpm = 109.5;
    brief.seconds = 65;
    brief.arrangement = {{"intro", "Intro", "Pass the motif", 0, 30000}, {"hook", "Hook", "Add answering keys", 30000, 65000}};
    brief.images = {picture};
    brief.scoreGuide = "Play F3 Ab3 C4 in that register.";
    brief.rhythmGuide.text = "Hold the first attack and delay the next.";
    lyria::RhythmMeasurement rhythm;
    rhythm.beats = {0., 4.};
    rhythm.groove.name = "Draft rhythm";
    rhythm.groove.bars = {{4, 4, 4.}};
    rhythm.groove.slots.resize(16);
    rhythm.groove.slots[1] = {true, .13f, .64f};
    rhythm.timingMs.resize(16);
    rhythm.timingMs[1] = 17.5;
    rhythm.sources.push_back({"sourceTrack", "sourceClip", String::repeatedString("a", 64)});
    brief.rhythmGuide.measurement = rhythm;
    brief.harmonyGuide.text = "Treat the first voicing as Fm7.";
    brief.harmonyGuide.evidence = JSON::parse(R"({"version":1,"scope":"named section","sections":[{"name":"Hook","sectionId":"hook"}],"sources":[]})");
    brief.harmonyGuide.evidence.getDynamicObject()->setProperty("sourceSHA256", String::repeatedString("b", 64));
    brief.harmonyGuide.evidence["sections"][0].getDynamicObject()->setProperty("name", credential);

    lyria::Draft first;
    if (auto result = lyria::saveDraft(song.folder, brief, first, credential, false); result.failed())
        throw std::runtime_error(result.getErrorMessage().toStdString());
    const auto original = first.file.loadFileAsString();
    const auto document = JSON::parse(first.file);
    requireLyria(document["format"].toString() == "Undercut generation draft" && !original.contains(credential) &&
                     !document.getDynamicObject()->hasProperty("payloadSHA256") &&
                     !document.getDynamicObject()->hasProperty("status") &&
                     document["brief"]["lyrics"].toString() == "Hold the note\n[redacted]" &&
                     document["brief"]["harmonyGuide"]["evidence"]["sections"][0]["name"].toString() == "[redacted]",
                 "A local draft exposed a credential or adopted a generation request's schema");
    auto partial = brief;
    partial.seconds = 0;
    partial.direction.clear();
    partial.arrangement.clear();
    partial.section = lyria::SectionTarget{"hook", "Hook", 4., 8., 2., 120.};
    lyria::Draft second;
    requireLyria(lyria::saveDraft(song.folder, partial, second, credential, true).wasOk() && first.file != second.file &&
                     first.file.loadFileAsString() == original && lyria::drafts(song.folder).size() == 2 &&
                     lyria::library(song.folder).empty() &&
                     song.folder.getChildFile("Sources/Generations/Requests").findChildFiles(File::findFiles, false).isEmpty(),
                 "Saving an incomplete revision overwrote an earlier draft or created a take or request receipt");
    lyria::Draft restored;
    requireLyria(lyria::readDraft(song.folder, first.file, restored).wasOk() && restored.brief.title == brief.title &&
                     restored.brief.bpm == brief.bpm && restored.brief.seconds == 65 && !restored.brief.instrumental &&
                     restored.brief.outputFormat == lyria::OutputFormat::mp3 && restored.brief.key == brief.key &&
                     restored.brief.arrangement[1].direction == brief.arrangement[1].direction &&
                     restored.brief.scoreGuide == brief.scoreGuide && restored.brief.rhythmGuide.measurement &&
                     restored.brief.rhythmGuide.measurement->timingMs[1] == 17.5 &&
                     restored.brief.harmonyGuide.text == brief.harmonyGuide.text &&
                     restored.brief.harmonyGuide.evidence["sourceSHA256"].toString() == String::repeatedString("b", 64) &&
                     restored.brief.images.front().sha256 == picture.sha256 && !restored.followsProjectTempo,
                 "The draft did not recall the exact attached guides or generation settings");
    requireLyria(lyria::readDraft(song.folder, second.file, restored).wasOk() && restored.brief.section &&
                     restored.brief.section->id == "hook" && restored.followsProjectTempo && restored.brief.seconds == 0,
                 "An unfinished draft lost its selected section or live tempo setting");
    requireLyria(lyria::readDraft(temp, first.file, restored).failed(), "The draft loader followed a file from another project");

    const auto package = temp.getChildFile("Local draft Working.undercutpack"), folder = temp.getChildFile("Local draft working recall");
    File manifest;
    projectMedia::Audit audit;
    requireLyria(saveSession(song).wasOk() && projectMedia::scan(song, audit).wasOk(), "Could not scan draft references");
    const auto image = std::find_if(audit.entries.begin(), audit.entries.end(), [&](const auto& entry) {
        return entry.path == lyria::imageReferencePath(picture);
    });
    requireLyria(image != audit.entries.end() && image->expectedSha256 == picture.sha256 &&
                     image->usedBy.joinIntoString("\n").contains(first.file.getFileName()) &&
                     projectTransfer::pack(song, {}, package, false).wasOk() &&
                     projectTransfer::unpack(package, folder, manifest).wasOk(), "Working transfer did not track the draft-only image");
    const auto imported = lyria::drafts(folder);
    var body;
    requireLyria(imported.size() == 2 && lyria::readDraft(folder, folder.getChildFile(first.file.getRelativePathFrom(song.folder)), restored).wasOk() &&
                     lyria::requestBody(folder, restored.brief, body).wasOk() && body["input"].size() == 2 &&
                     body["input"][0]["text"].toString().contains(brief.harmonyGuide.text) &&
                     body["input"][1]["type"].toString() == "image", "Restored drafts could not reconstruct the reviewed text and image request");

    Session other;
    other.folder = temp.getChildFile("Another generation project");
    other.sections = {{"intro", "Different opening", 0.}, {"hook", "Different hook", 4.}};
    requireLyria(createLayout(other.folder).wasOk(), "Could not create the portable draft destination");
    const auto portable = temp.getChildFile("Shared direction.undercutdraft");
    if (auto result = lyria::exportDraft(song.folder, first.file, portable); result.failed())
        throw std::runtime_error(result.getErrorMessage().toStdString());
    const auto portableIdentity = SHA256(portable);
    requireLyria(!portable.loadFileAsString().contains(credential) &&
                     lyria::exportDraft(song.folder, first.file, portable).failed() && SHA256(portable) == portableIdentity,
                 "Portable export exposed a credential or overwrote an existing file");
    lyria::Draft transferred;
    if (auto result = lyria::importDraft(other.folder, portable, transferred); result.failed())
        throw std::runtime_error(result.getErrorMessage().toStdString());
    var movedBody;
    const auto& changed = transferred.brief;
    requireLyria(changed.arrangement.size() == 2 && changed.arrangement[0].sectionId != other.sections[0].id &&
                     changed.arrangement[1].sectionId != other.sections[1].id && !changed.section &&
                     changed.arrangement[1].startMs == 30000 && changed.arrangement[1].endMs == 65000 &&
                     changed.arrangement[1].direction == brief.arrangement[1].direction &&
                     changed.rhythmGuide.measurement && changed.rhythmGuide.measurement->timingMs[1] == 17.5 &&
                     changed.harmonyGuide.evidence["sourceSHA256"].toString() == String::repeatedString("b", 64) &&
                     lyria::requestBody(other.folder, changed, movedBody).wasOk() &&
                     JSON::toString(body, true, 17) == JSON::toString(movedBody, true, 17),
                 "Portable draft changed the exact prompt/image or linked to the destination's similarly identified sections");
    const auto imageInOther = other.folder.getChildFile(lyria::imageReferencePath(picture));
    const auto imageBefore = SHA256(imageInOther);
    const auto firstImport = transferred.file;
    requireLyria(lyria::importDraft(other.folder, portable, transferred).wasOk() && transferred.file != firstImport &&
                     lyria::drafts(other.folder).size() == 2 && SHA256(imageInOther) == imageBefore &&
                     other.folder.getChildFile("Sources/Generations/Images").findChildFiles(File::findFiles, false).size() == 1,
                 "Reimport overwrote a local draft or duplicated its content-addressed image");

    auto alternate = partial;
    alternate.alternate = lyria::AlternateOrigin{"source-take", "old-request", "Original cue", "source.wav",
        String::repeatedString("d", 64), 4096, 22050, 44100., {0, 2048}};
    lyria::Draft alternateDraft;
    const auto alternateFile = temp.getChildFile("Detached section.undercutdraft");
    requireLyria(lyria::saveDraft(song.folder, alternate, alternateDraft, credential, true).wasOk() &&
                     lyria::exportDraft(song.folder, alternateDraft.file, alternateFile).wasOk() &&
                     lyria::importDraft(other.folder, alternateFile, transferred).wasOk() && transferred.followsProjectTempo &&
                     !transferred.brief.section && !transferred.brief.alternate && transferred.brief.seconds == partial.seconds,
                 "An imported standalone section carried an active origin-only target or parent link");

    const auto tampered = temp.getChildFile("Corrupt direction.undercutdraft");
    auto packageData = JSON::parse(portable);
    auto imageData = packageData["images"][0];
    const auto encoded = imageData["jpeg"].toString();
    imageData.getDynamicObject()->setProperty("jpeg", encoded.replaceSection(0, 1, encoded[0] == 'A' ? "B" : "A"));
    Session clean;
    clean.folder = temp.getChildFile("Unused portable destination");
    requireLyria(tampered.replaceWithText(JSON::toString(packageData)) && createLayout(clean.folder).wasOk() &&
                     lyria::importDraft(clean.folder, tampered, transferred).failed() && lyria::drafts(clean.folder).empty() &&
                     !clean.folder.getChildFile(lyria::imageReferencePath(picture)).exists(),
                 "A corrupted package published a draft or image before verification");
}

void checkDraftCuePlacement()
{
    Session song;
    song.bpm = 92.;
    song.bars = 12;
    song.tempos = {{0., 92., true}, {9.5, 155.}, {13., 108.}};
    song.meters = {{2, 7, 8}};
    song.songStart = 1.;
    song.songEnd = 34.;
    const ConductorMap clock(song);
    constexpr double anchor = 5.75;
    const double drop = clock.beatAfterSeconds(anchor, 1.5);
    const double finish = clock.beatAfterSeconds(anchor, 4.1);
    song.sections = {{"local intro", "Opening", 0., Colour(0xff880080)},
                     {"local drop", "Drop", drop, Colour(0xffe99aab)},
                     {"local finale", "Finale", 24.}};
    song.sectionOrders = {{"local arrangement", "Set", {"local drop", "local finale"}}};
    const auto beforePlacement = song;
    lyria::Brief draft;
    draft.direction = "Low swept bass and dry drums.";
    draft.bpm = 128.;
    draft.seconds = 4;
    draft.arrangement = {{"detached intro", "Setup", "Sparse taps", 0, 1500},
                         {"detached drop", "Drop", "Open the saw", 1500, 4100}};
    const auto originalCues = draft.arrangement;
    const auto originalPrompt = JSON::toString(lyria::requestBody(draft));
    lyria::DraftCuePlacement preview;
    requireLyria(lyria::previewDraftCuePlacement(song, draft, anchor, preview).wasOk() && preview.rows.size() == 2 &&
                     !preview.addIntro && preview.addEnd && preview.rows[0].existingId.isEmpty() && preview.rows[1].existingId == "local drop" &&
                     std::abs(clock.secondsBetween(anchor, preview.rows[0].beats.getEnd()) - 1.5) < 1.e-9 &&
                     std::abs(clock.secondsBetween(anchor, preview.beats.getEnd()) - 4.1) < 1.e-9 &&
                     song.sections.size() == 3 && draft.arrangement == originalCues,
                 "Preview changed the draft, missed the receiving conductor ramp or ignored an exact existing cue anchor");

    auto conflict = song;
    requireLyria(sectionMarkers::put(conflict, {"local fill", "Fill", drop + .15}).wasOk(), "Could not create a conflicting marker");
    int added = -1;
    requireLyria(lyria::placeDraftCues(conflict, draft, preview, added).failed() &&
                     conflict.sections.size() == 4 && conflict.sections[2].id == "local fill" && draft.arrangement == originalCues,
                 "A stale preview split or removed an existing section");
    conflict = song;
    conflict.sections[1].name = "Another drop";
    lyria::DraftCuePlacement unused;
    requireLyria(lyria::previewDraftCuePlacement(conflict, draft, anchor, unused).failed(),
                 "Preview tried to overwrite the label of an occupied boundary");
    conflict = song;
    conflict.meters[0].numerator = 5;
    requireLyria(lyria::placeDraftCues(conflict, draft, preview, added).failed() && conflict.sections.size() == 3 &&
                     draft.arrangement == originalCues, "Meter changes did not invalidate reviewed musical positions");
    requireLyria(lyria::previewDraftCuePlacement(song, draft, clock.barStart(song.bars) - .3, unused).failed() &&
                     lyria::previewDraftCuePlacement(song, draft, -1., unused).failed(), "Preview accepted a cue map outside the arrangement");

    requireLyria(lyria::placeDraftCues(song, draft, preview, added).wasOk() && added == 2 &&
                     song.sections[0].id == "local intro" && song.sections[0].colour == Colour(0xff880080) &&
                     song.sections[2].id == "local drop" && song.sections[2].colour == Colour(0xffe99aab) &&
                     song.sections[3].name == "After draft" && song.sections[4].id == "local finale" && song.sectionOrders.size() == 1 &&
                     song.sectionOrders.front().sections == std::vector<String>{"local drop", "local finale"} &&
                     song.songStart == 1. && song.songEnd == 34. &&
                     draft.arrangement[0].sectionId != "detached intro" && draft.arrangement[1].sectionId == "local drop" &&
                     sectionMarkers::range(song, draft.arrangement[0].sectionId) == Range<double>(anchor, drop) &&
                     sectionMarkers::range(song, "local drop") == Range<double>(drop, finish) &&
                     JSON::toString(lyria::requestBody(draft)) == originalPrompt,
                 "Placement changed existing marker metadata, song range or prompt, or failed to bind the receiving sections");
    requireLyria(lyria::previewDraftCuePlacement(song, draft, anchor, preview).wasOk() &&
                     lyria::placeDraftCues(song, draft, preview, added).wasOk() && added == 0 && song.sections.size() == 5,
                 "Placing the same timed guide twice duplicated the marker map");

    using LinkChange = lyria::DraftCueBindings::Change;
    lyria::DraftCueBindings links;
    links.remember(originalCues, draft.arrangement);
    draft.arrangement[1].direction = "Keep the edited filter movement";
    const auto firstPlacement = draft.arrangement;
    const auto editedPrompt = JSON::toString(lyria::requestBody(draft));
    auto later = song;
    requireLyria(lyria::previewDraftCuePlacement(later, draft, 32., preview).wasOk() &&
                     lyria::placeDraftCues(later, draft, preview, added).wasOk(), "Could not place the draft a second time");
    links.remember(firstPlacement, draft.arrangement);
    const auto secondPlacement = draft.arrangement;
    auto detached = originalCues;
    detached[1].direction = draft.arrangement[1].direction;
    requireLyria(links.refresh(song, draft.arrangement) == LinkChange::linked && draft.arrangement == firstPlacement &&
                     links.refresh(beforePlacement, draft.arrangement) == LinkChange::detached && draft.arrangement == detached &&
                     links.refresh(song, draft.arrangement) == LinkChange::linked && draft.arrangement == firstPlacement &&
                     links.refresh(later, draft.arrangement) == LinkChange::linked && draft.arrangement == secondPlacement &&
                     JSON::toString(lyria::requestBody(draft)) == editedPrompt,
                 "Cue links did not follow Undo and Redo or overwrote an edit to the timed brief");
    auto reused = firstPlacement;
    lyria::DraftCueBindings reusedLinks;
    reusedLinks.remember(reused, reused);
    requireLyria(reusedLinks.refresh(beforePlacement, reused) == LinkChange::detached && reused == firstPlacement &&
                     reusedLinks.refresh(song, reused) == LinkChange::linked,
                 "Removing pre-existing anchors did not update link status when the IDs stayed the same");

    Session blank;
    blank.bpm = 120.;
    blank.bars = 2;
    draft.seconds = 3;
    draft.arrangement = {{"one", "Lead-in", "", 0, 1000}, {"two", "Exit", "", 1000, 3000}};
    requireLyria(lyria::previewDraftCuePlacement(blank, draft, 2., preview).wasOk() && preview.addIntro && !preview.addEnd &&
                     lyria::placeDraftCues(blank, draft, preview, added).wasOk() && added == 3 && blank.sections.front().beat == 0. &&
                     blank.sections.back().beat == 4. && sectionMarkers::range(blank, draft.arrangement.back().sectionId).getEnd() == 8.,
                 "Placement did not initialize an empty section lane or respect its exact project end");
}

void checkHarmonyGuide(const File& temp, const MemoryBlock& responseAudio)
{
    Session song;
    song.folder = temp.getChildFile("Harmony guide fixture");
    song.bpm = 120.;
    song.bars = 4;
    song.songStart = 1.;
    song.songEnd = 7.;
    song.tempos = {{0., 120., true}, {7., 96., false}};
    song.meters = {{1, 3, 4}};
    song.sections = {{"opening", "Opening", 0.}, {"hook", "Hook", 4.}};
    auto keys = makeTrack("midi", "Voicing keys", 0);
    Clip material;
    material.length = 8.;
    for (int note : {64, 67, 72}) material.notes.push_back({note, .5, 1.5, .7f});
    for (int note : {57, 60, 64, 65}) material.notes.push_back({note, 2., 2.5, .7f});
    for (int note : {65, 68}) material.notes.push_back({note, 4.5, 1., .7f});
    for (int note : {60, 64, 67, 69}) material.notes.push_back({note, 5.5, 1.5, .7f});
    keys.clips.push_back(material);
    auto bass = makeTrack("midi", "Manual low E", 1);
    Clip low;
    low.notes.push_back({52, .5, 1.5, .7f});
    bass.clips.push_back(low);
    auto drums = makeTrack("midi", "Unpitched percussion", 2);
    Clip percussion;
    percussion.notes.push_back({36, 1., 6., .8f, 10});
    percussion.length = 8.;
    drums.clips.push_back(percussion);
    song.tracks = {keys, bass, drums};
    requireLyria(createLayout(song.folder).wasOk(), "Could not create draft harmony fixture");

    lyria::HarmonyGuide across, selected, section;
    if (auto result = lyria::harmonyGuide(song, {}, {}, {}, across); result.failed())
        throw std::runtime_error(result.getErrorMessage().toStdString());
    const auto clock = ConductorMap(song);
    const auto map = across.evidence["sections"];
    requireLyria(across.text.contains("C/E [C E G, bass E3]") && across.text.contains("Fmaj7/A") &&
                     across.text.contains("Notes F G#") && across.text.contains("C6 or Am7/C") &&
                     map.size() == 2 && map[0]["sectionId"].toString() == "opening" && double(map[0]["startBeat"]) == 1. &&
                     map[1]["sectionId"].toString() == "hook" && int(map[1]["meterNumerator"]) == 3 &&
                     std::abs(double(map[1]["startSeconds"]) - clock.secondsBetween(1., 4.)) < 1.e-11 &&
                     across.evidence["sources"].size() == 2,
                 "Harmony guide lost inversions, unresolved notes, cross-cue timing or the pitched MIDI sources");
    requireLyria(lyria::harmonyGuide(song, keys.id, material.id, {}, selected).wasOk() &&
                     selected.evidence["sources"].size() == 1 && selected.text.contains("bass E4") &&
                     lyria::harmonyGuide(song, {}, {}, "hook", section).wasOk() && section.evidence["sections"].size() == 1 &&
                     !section.text.contains("Opening") && section.text.contains("Fmaj7/A"),
                 "Selected MIDI and named section scopes did not use their actual notes and overlaps");

    auto reviewed = across;
    ScoreGuideEditor editor(across.text, "From song sections", false,
         [&](String text) { reviewed.text = text; }, [] {}, GuideKind::harmony);
    TextEditor* input = nullptr;
    ui::Button* attach = nullptr;
    for (auto* child : editor.getChildren())
    {
        if (child->getTitle() == "Editable Harmony guide") input = dynamic_cast<TextEditor*>(child);
        if (child->getTitle() == "Attach Harmony guide to brief") attach = dynamic_cast<ui::Button*>(child);
    }
    requireLyria(input && attach && input->getText() == across.text, "The editable harmony review was unavailable");
    const auto approved = across.text + "\nResolve the final voicing as Am7/C.";
    input->setText(approved, false);
    attach->onClick();
    lyria::Brief brief;
    brief.title = "Harmony take";
    brief.harmonyGuide = reviewed;
    lyria::Receipt receipt;
    requireLyria(lyria::beginReceipt(song.folder, brief, receipt).wasOk(), "Could not record a harmony-only brief");
    const auto prompt = lyria::requestBody(brief)["input"].toString();
    const auto hash = across.evidence["sourceSHA256"].toString();
    requireLyria(prompt.contains(approved) && !prompt.contains(hash) && !prompt.contains(material.id) &&
                     receipt.record["brief"]["harmonyGuide"]["evidence"]["sourceSHA256"].toString() == hash,
                 "The Lyria payload lost the exact reviewed harmony text or exposed local source evidence");
    lyria::Take take;
    requireLyria(lyria::receive(song.folder, brief, audioResponse(responseAudio), take, &receipt).wasOk() &&
                     lyria::finishReceipt(receipt, "completed", {}, &take).wasOk(), "Could not retain harmony with the take");
    const auto library = lyria::library(song.folder);
    requireLyria(library.size() == 1 && library.front().brief.harmonyGuide.text == approved &&
                     library.front().brief.harmonyGuide.evidence["sourceSHA256"].toString() == hash &&
                     lyria::requestBody(library.front().brief)["input"].toString() == prompt,
                 "Reusing a saved brief changed its reviewed harmony or the submitted text");
}

void checkRhythmGuide(const File &temp, const MemoryBlock &responseAudio)
{
    Session song;
    song.folder = temp.getChildFile("Rhythm guide study");
    song.bars = 4;
    song.bpm = 126.;
    song.tempos = {{0., 126., true}, {10., 96., false}};
    song.meters = {{1, 3, 4}};
    song.loopStart = .75;
    song.loopEnd = 6.5;
    requireLyria(createLayout(song.folder).wasOk(), "Could not create local rhythm fixture");
    const ConductorMap clock(song);
    constexpr int rate = 24000;
    struct Hit { double beat, offset; float gain; };
    auto source = [&](const String &title, std::initializer_list<Hit> hits, bool mute, bool sustain = false)
    {
        Clip clip;
        clip.name = title;
        clip.file = "Sources/Audio/" + title + ".wav";
        clip.length = 7.;
        auto stream = std::unique_ptr<OutputStream>(song.folder.getChildFile(clip.file).createOutputStream());
        auto writer = WavAudioFormat().createWriterFor(stream, AudioFormatWriterOptions().withSampleRate(rate)
            .withNumChannels(2).withBitsPerSample(24));
        AudioBuffer<float> samples(2, int(std::ceil(clock.beatToSeconds(7.) * rate)));
        samples.clear();
        if (sustain)
            for (int channel = 0; channel < 2; ++channel)
                std::fill_n(samples.getWritePointer(channel), samples.getNumSamples(), .2f);
        for (const auto &hit : hits)
        {
            const auto at = int(std::lround((clock.beatToSeconds(hit.beat) + hit.offset) * rate));
            for (int frame = 0; frame < 240; ++frame)
                for (int channel = 0; channel < 2; ++channel)
                    samples.addSample(channel, at + frame,
                                      hit.gain * float(std::exp(-frame / 62.)) * (frame % 2 == 0 ? 1.f : -.65f));
        }
        requireLyria(writer && writer->writeFromAudioSampleBuffer(samples, 0, samples.getNumSamples()),
                     "Could not write local transient fixture");
        auto track = makeTrack("audio", title, int(song.tracks.size()));
        track.clips.push_back(std::move(clip));
        track.mute = mute;
        song.tracks.push_back(std::move(track));
    };
    source("Local loud layer", {{0., 0., .59f}, {1., .021, .58f}, {2., -.026, .60f}, {4., 0., .61f}, {6.75, 0., .61f}}, false);
    source("Local quiet layer", {{5.5, .014, .045f}}, false);
    source("Local muted layer", {{3.25, 0., .85f}}, true);

    lyria::RhythmGuide loop, selected, rejected;
    const auto result = lyria::captureRhythmGuide(song, {}, true, 2, loop);
    if (result.failed()) throw std::runtime_error(result.getErrorMessage().toStdString());
    requireLyria(loop.measurement && loop.measurement->loop && loop.measurement->beats == Range<double>(.75, 6.5) &&
                     loop.measurement->sources.size() == 2 && loop.measurement->groove.bars.size() == 2 &&
                     loop.measurement->groove.bars[1].numerator == 3,
                 "Rhythm measurements lost the exact loop, mixed meter or dry clip sources");
    const auto &m = *loop.measurement;
    const auto &slots = m.groove.slots;
    requireLyria(slots.size() == 28 && !slots[0].active && slots[4].active && slots[8].active &&
                     !slots[13].active && slots[16].active && slots[22].active && !slots[27].active &&
                     std::abs(m.timingMs[4] - 21.) < 3. && std::abs(m.timingMs[8] + 26.) < 3. &&
                     std::abs(m.timingMs[22] - 14.) < 3. && slots[22].velocity < slots[16].velocity * .5f &&
                     loop.text.contains("ms early") && loop.text.contains("ms late") &&
                     loop.text.contains("light") && loop.text.contains("(4/4)") && loop.text.contains("(3/4)"),
                 "Rhythm directions lost actual timing, accents, edge handling or bar phrasing");
    requireLyria(lyria::captureRhythmGuide(song, {{0, 0}}, false, 1, selected).wasOk() &&
                     selected.measurement && selected.measurement->groove.slots.front().active &&
                     selected.measurement->sources.size() == 1 &&
                     lyria::captureRhythmGuide(song, {{1, 0}}, false, 1, rejected).failed() &&
                     lyria::captureRhythmGuide(song, {}, true, 2, rejected, [] { return true; }).failed(),
                 "Selected clips, an actual initial attack, silence or cancellation were mishandled");
    source("Held source through loop edge", {}, false, true);
    auto sustained = song;
    sustained.tracks = {song.tracks.back()};
    song.tracks.pop_back();
    requireLyria(lyria::captureRhythmGuide(sustained, {}, true, 1, rejected).failed(),
                 "The loop boundary was counted as an attack in a steady signal");

    const String reviewed = loop.text + "\nTurn the light late hit into a quiet closed hat.";
    ScoreGuideEditor editor(loop.text, lyria::rhythmReviewContext(loop), false,
                            [&](String value) { loop.text = value; }, [] {}, GuideKind::rhythm);
    TextEditor *field = nullptr;
    ui::Button *attach = nullptr;
    for (auto *child : editor.getChildren())
    {
        if (child->getTitle() == "Editable Rhythm guide") field = dynamic_cast<TextEditor*>(child);
        if (child->getTitle() == "Attach Rhythm guide to brief") attach = dynamic_cast<ui::Button*>(child);
    }
    requireLyria(field && attach && field->getText() == loop.text, "Could not edit the reviewable rhythm text");
    field->setText(reviewed, true);
    attach->onClick();
    lyria::Brief brief;
    brief.title = "Manual rhythm variation";
    brief.rhythmGuide = loop;
    lyria::Receipt receipt;
    requireLyria(lyria::beginReceipt(song.folder, brief, receipt).wasOk(), "Could not keep a rhythm-only request receipt");
    var body;
    requireLyria(lyria::requestBody(song.folder, brief, body).wasOk(), "Could not prepare the rhythm-guided payload");
    const auto payload = JSON::toString(body, true);
    const auto fingerprint = m.sources.front().fingerprint;
    const auto prompt = body["input"].toString();
    const auto local = receipt.record["brief"]["rhythmGuide"];
    requireLyria(body["input"].isString() && prompt.contains(reviewed) && !prompt.contains("Local loud layer") &&
                     !payload.contains(fingerprint) && !payload.contains("timingMs") &&
                     receipt.record["payloadSHA256"].toString() == SHA256(payload.toRawUTF8(), payload.getNumBytesAsUTF8()).toHexString() &&
                     local["text"].toString() == reviewed && local["sources"][0]["fingerprint"].toString() == fingerprint,
                 "Rhythm payload leaked local source provenance or changed the reviewed directions");
    lyria::Take retained;
    requireLyria(lyria::receive(song.folder, brief, audioResponse(responseAudio), retained, &receipt).wasOk() &&
                     lyria::finishReceipt(receipt, "completed", {}, &retained).wasOk() && saveSession(song).wasOk(),
                 "Could not retain a rhythm-guided response fixture");
    const auto archive = temp.getChildFile("Rhythm guide.undercutpack");
    const auto restored = temp.getChildFile("Rhythm guide restored");
    File manifest;
    requireLyria(projectTransfer::pack(song, {}, archive, false).wasOk() &&
                     projectTransfer::unpack(archive, restored, manifest).wasOk(),
                 "Could not carry the reviewed rhythm guide in a Working project package");
    const auto library = lyria::library(restored);
    requireLyria(library.size() == 1 && library.front().brief.rhythmGuide.text == reviewed &&
                     library.front().brief.rhythmGuide.measurement &&
                     library.front().brief.rhythmGuide.measurement->sources.front().fingerprint == fingerprint &&
                     lyria::requestBody(library.front().brief)["input"].toString() == prompt,
                 "Recall changed the rhythm phrase, measured source identity or sent text");
}

void checkSavedCueComparison(const File& temp)
{
    const auto project = temp.getChildFile("Saved cue comparison fixture");
    requireLyria(createLayout(project).wasOk(), "Could not create the saved comparison project");
    const String clip = "placed-cue", track = "host-track";
    const String original = "Sources/Generations/Original/source.wav", alternate = "Sources/Generations/Alternate/source.mp3";
    const auto previous = lyria::cueWarpOriginalPath(clip);
    const auto fit = project.getChildFile(previous);
    auto fitMeta = JSON::parse(R"({"format":"Undercut section cue fit","clipId":"placed-cue","source":"Sources/Generations/Original/source.wav"})");
    requireLyria(fit.getParentDirectory().createDirectory().wasOk() && fit.replaceWithText(JSON::toString(fitMeta)),
                 "Could not write the legacy parent fit identity");
    const auto archive = project.getChildFile("Comparisons/Cue fits/Legacy comparison");
    requireLyria(archive.createDirectory().wasOk(), "Could not create the cue comparison fixture");
    const auto a = archive.getChildFile("A.wav"), b = archive.getChildFile("B.wav"), manifest = archive.getChildFile("Comparison.json");
    const auto write = [](const File& path, int frames, float impulse) {
        path.deleteFile();
        std::unique_ptr<OutputStream> stream = path.createOutputStream();
        auto writer = WavAudioFormat().createWriterFor(stream, AudioFormatWriterOptions().withSampleRate(44100)
            .withNumChannels(2).withBitsPerSample(16));
        AudioBuffer<float> audio(2, frames);
        audio.clear();
        audio.setSample(0, 20, impulse);
        return writer && writer->writeFromAudioSampleBuffer(audio, 0, frames);
    };
    requireLyria(write(a, 24000, .45f) && write(b, 24000, .7f), "Could not write saved comparison sides");
    auto receipt = JSON::parse(R"({"format":"Undercut section cue comparison","version":1,"trackId":"host-track","clipId":"placed-cue","startBeat":12.5,"endBeat":13.75,"sampleRate":44100,"context":"track","cueName":"Saved chorus","A":{"file":"A.wav"},"B":{"file":"B.wav"},"draftFit":{"clipId":"placed-cue","source":"Sources/Generations/Alternate/source.mp3"}})");
    receipt.getDynamicObject()->setProperty("previousFit", previous);
    receipt["A"].getDynamicObject()->setProperty("sha256", SHA256(a).toHexString());
    receipt["B"].getDynamicObject()->setProperty("sha256", SHA256(b).toHexString());
    requireLyria(manifest.replaceWithText(JSON::toString(receipt)), "Could not publish the legacy comparison receipt fixture");
    const auto history = savedCueComparisons(project, track, clip, {});
    requireLyria(history.size() == 1 && history.front().receipt == manifest && history.front().currentSource == original &&
                     history.front().draftSource == alternate && history.front().beats == Range<double>(12.5, 13.75) &&
                     history.front().currentPitchSemitones == 0 && history.front().draftPitchSemitones == 0 &&
                     savedCueComparisons(project, {}, {}, original).size() == 1 &&
                     savedCueComparisons(project, {}, {}, alternate).size() == 1 &&
                     savedCueComparisons(project, "Other track", clip, {}).empty(),
                 "The comparison browser lost source, cue range or stable clip identity");
    File first, second;
    requireLyria(reopenCueComparison(project, manifest, first, second).wasOk() && first == a && second == b,
                 "Reopening did not return the original ordered stereo prints");
    requireLyria(write(b, 24000, -.2f) && reopenCueComparison(project, manifest, first, second).failed(),
                 "Reopen accepted changed audio with the right duration");
    requireLyria(write(b, 20000, .7f), "Could not create a misaligned comparison side");
    receipt["B"].getDynamicObject()->setProperty("sha256", SHA256(b).toHexString());
    requireLyria(manifest.replaceWithText(JSON::toString(receipt)) && reopenCueComparison(project, manifest, first, second).failed(),
                 "Reopen accepted genuinely different ranges even with matching digests");
    receipt["B"].getDynamicObject()->setProperty("file", "../B.wav");
    requireLyria(manifest.replaceWithText(JSON::toString(receipt)) && reopenCueComparison(project, manifest, first, second).failed(),
                 "Reopen followed playback paths outside the comparison folder");
}

void checkGrooveFromTake(const File& temp)
{
    Session song;
    song.folder = temp.getChildFile("Take groove study");
    song.bpm = 120.;
    song.bars = 5;
    song.meters = {{1, 3, 4}};
    song.tempos = {{0., 120., true}, {10., 96., false}};
    song.tracks.push_back(makeTrack("midi", "Manual bass", 0));
    requireLyria(createLayout(song.folder).wasOk(), "Could not create the retained groove fixture");
    const ConductorMap clock(song);
    constexpr int rate = 24000;
    constexpr int64 in = 7200;
    const auto first = clock.barStart(1), mid = clock.barStart(2), end = clock.barStart(3);
    const double offset = double(in) / rate;
    MemoryBlock bytes;
    {
        std::unique_ptr<OutputStream> stream(new MemoryOutputStream(bytes, false));
        auto writer = WavAudioFormat().createWriterFor(stream, AudioFormatWriterOptions().withSampleRate(rate)
            .withNumChannels(1).withBitsPerSample(16));
        AudioBuffer<float> signal(1, 5 * rate);
        signal.clear();
        auto kick = [&](double seconds, float strength) {
            const auto start = int(std::llround(seconds * rate));
            for (int i = 0; i < 250; ++i)
                signal.setSample(0, start + i, strength * float(std::exp(-i / 60.)) * (i % 2 == 0 ? 1.f : -.68f));
        };
        auto hit = [&](double beat, double delay, float strength) {
            kick(offset + clock.secondsBetween(first, beat) + delay, strength);
        };
        kick(.07, .8f); // Outside the retained region.
        for (int i = int(.12 * rate); i < int(.24 * rate); ++i) signal.setSample(0, i, .21f);
        hit(first, 0., .84f);
        hit(first + .5, .018, .52f);
        hit(first + 1.25, -.015, .27f);
        hit(mid, 0., .81f);
        hit(mid + .75, .017, .42f);
        kick(offset + clock.secondsBetween(first, end) + .08, .9f);
        requireLyria(writer && writer->writeFromAudioSampleBuffer(signal, 0, signal.getNumSamples()),
                     "Could not write retained groove attacks");
    }
    lyria::Brief brief;
    brief.title = "Captured drum feel";
    brief.direction = "Local review fixture";
    lyria::Take take;
    lyria::ExcerptSource source;
    requireLyria(lyria::receive(song.folder, brief, audioResponse(bytes), take).wasOk() &&
                     lyria::inspectExcerptSource(song.folder, take, source).wasOk(), "Could not read the saved groove source");
    lyria::TakeGrooveGrid grid;
    requireLyria(lyria::planTakeGrooveGrid(song, first + .5, source, grid).wasOk() && grid.firstBar == 1 && grid.bars == 2 &&
                     grid.maxFrames == int64(std::floor(clock.secondsBetween(first, end) * rate + 1.e-7)) &&
                     grid.firstBarFrames == int64(std::floor(clock.secondsBetween(first, mid) * rate + 1.e-7)),
                 "Take capture did not honor the selected project's mixed-meter bar and tempo ramp");

    AudioDeviceManager devices;
    lyria::TakeExcerpt excerpt;
    TakeExcerptEditor editor(song, take, source, devices, {}, {}, std::nullopt, std::nullopt,
        TakeExcerptEditor::GrooveTarget{grid, [&](const auto& picked, const auto& target) {
            excerpt = picked;
            return target.firstBar == 1 ? Result::ok() : Result::fail("Wrong grid");
        }});
    TextEditor *start = nullptr, *finish = nullptr;
    ui::Button* reviewButton = nullptr;
    for (auto* control : editor.getChildren())
    {
        if (control->getTitle() == "Source in seconds") start = dynamic_cast<TextEditor*>(control);
        if (control->getTitle() == "Source out seconds") finish = dynamic_cast<TextEditor*>(control);
        if (control->getTitle() == "Review source excerpt as a groove") reviewButton = dynamic_cast<ui::Button*>(control);
    }
    requireLyria(start && finish && reviewButton && std::llround(finish->getText().getDoubleValue() * rate) == grid.firstBarFrames,
                 "Groove excerpt controls did not open with one project bar");
    start->setText(String(offset, 6), false);
    finish->setText(String(double(in + grid.maxFrames) / rate, 6), false);
    reviewButton->onClick();
    requireLyria(excerpt.frames == Range<int64>(in, in + grid.maxFrames), "Groove review lost the typed native source offset");

    Session reference, rejected;
    if (auto result = lyria::prepareTakeGrooveReference(song, take, excerpt, grid, reference); result.failed())
        throw std::runtime_error(result.getErrorMessage().toStdString());
    requireLyria(reference.tracks.size() == 1 && !reference.tracks.front().clips.front().elastic.enabled &&
                     reference.songStart == first && reference.tracks.front().clips.front().offset == offset &&
                     std::abs(clock.secondsBetween(reference.songStart, reference.songEnd) - double(grid.maxFrames) / rate) < 1.e-12 &&
                     song.tracks.front().type == "midi" && song.tracks.front().clips.empty() && song.grooves.empty() &&
                     lyria::prepareTakeGrooveReference(song, take, {source, {0, source.frames}}, grid, rejected).failed(),
                 "Groove audition stretched the source, exceeded its range or placed an arrangement clip");
    beatmap::Analysis review;
    if (auto result = beatmap::analyse(reference, 0, 0, .25, 0, review, {}, true); result.failed())
        throw std::runtime_error(result.getErrorMessage().toStdString());
    GrooveTemplate measured;
    const auto initial = lyria::captureTakeGroove(song, reference, review, 1, 2, "Take groove", measured);
    if (initial.failed()) throw std::runtime_error(initial.getErrorMessage().toStdString());
    const auto playback = groove::preview(song, first, measured);
    requireLyria(measured.bars.size() == 2 && measured.bars[0].numerator == 3 && playback.cells[0].active &&
                     playback.cells[2].active && std::abs(playback.cells[2].shiftMs - 18.) < 3. &&
                     playback.cells[5].active && std::abs(playback.cells[5].shiftMs + 15.) < 3. &&
                     playback.cells[15].active && std::abs(playback.cells[15].shiftMs - 17.) < 3. &&
                     review.candidates.size() == 5,
                 "The source grid lost actual offsets, included audio outside the excerpt or misread the ramp");
    for (auto& marker : review.markers)
        if (marker.beat == first + .5) marker.enabled = false;
    GrooveTemplate edited;
    requireLyria(lyria::captureTakeGroove(song, reference, review, 1, 2, "Reviewed drums", edited).wasOk() &&
                     !groove::preview(song, first, edited).cells[2].active &&
                     lyria::captureTakeGroove(song, reference, review, 0, 1, "Invalid", edited).failed(),
                 "Capturing the groove ignored the reviewed marker choice or acquired an unrelated bar");
    auto changed = song;
    changed.tempos.back().bpm = 110.;
    requireLyria(lyria::captureTakeGroove(changed, reference, review, 1, 2, "Changed", edited).failed(),
                 "A changed conductor accepted the old review");
    constexpr int64 heldIn = 4320;
    Session throughSustain;
    beatmap::Analysis cropped;
    GrooveTemplate heldGroove;
    requireLyria(lyria::prepareTakeGrooveReference(song, take, {source, {heldIn, heldIn + grid.firstBarFrames}},
                                                  grid, throughSustain).wasOk() &&
                     beatmap::analyse(throughSustain, 0, 0, .25, 0, cropped, {}, true).wasOk() &&
                     lyria::captureTakeGroove(song, throughSustain, cropped, 1, 1, "Held source", heldGroove).wasOk() &&
                     !groove::preview(song, first, heldGroove).cells.front().active,
                 "Cropping into a sustained take fabricated a downbeat attack");
    Session triggerReference, untouchedTrigger;
    auto wrongTake = take;
    wrongTake.requestId += "-different";
    const lyria::TakeExcerpt triggerExcerpt{source, {heldIn, heldIn + grid.firstBarFrames}};
    const auto triggerStart = first + .125;
    requireLyria(lyria::prepareTakeTriggerReference(song, wrongTake, triggerExcerpt, triggerStart, untouchedTrigger).failed() &&
                     lyria::prepareTakeTriggerReference(song, take, triggerExcerpt, triggerStart, triggerReference).wasOk() &&
                     triggerReference.tracks.front().clips.front().offset == double(heldIn) / rate &&
                     triggerReference.songStart == triggerStart,
                 "Generated trigger review lost its exact retained media interval or accepted a different take.");
    beatmap::Analysis attacks;
    requireLyria(beatmap::analyseTriggers(triggerReference, 0, 0, attacks).wasOk() && !attacks.markers.empty() &&
                     attacks.markers.front().seconds > .025,
                 "Native trigger detection turned a sustained crop edge into a fake hit.");
    int explicitHit = -1;
    requireLyria(beatmap::addTriggerMarker(triggerReference, attacks, 0., explicitHit).wasOk() && explicitHit == 0,
                 "An explicit trigger could not be added at the retained selection start.");
    auto withTriggers = song;
    beatmap::TriggerOptions pad{song.tracks.front().id, "Generated take triggers", 38, 65.};
    beatmap::TriggerPlacement placed;
    requireLyria(beatmap::insertReviewedTakeTriggers(changed, triggerReference, attacks, pad, placed).failed() &&
                     beatmap::insertReviewedTakeTriggers(withTriggers, triggerReference, attacks, pad, placed).wasOk() &&
                     placed.track == 0 && placed.clip == 0 && song.tracks.front().clips.empty(),
                 "Generated MIDI triggers altered their source or used a stale conductor.");
    const auto& midi = withTriggers.tracks.front().clips.front();
    requireLyria(midi.beat == triggerStart && midi.notes.size() == attacks.markers.size() &&
                     midi.notes.front().pitch == 38 && midi.notes.front().beat == 0. &&
                     midi.notes.front().velocity == 100.f / 127.f &&
                     std::abs(clock.secondsBetween(triggerStart, triggerStart + midi.notes[1].beat) -
                              attacks.markers[1].seconds) < 1.e-9,
                 "Generated attack timing or its explicit MIDI pad changed during insertion.");
    const auto id = groove::addToPool(song, edited);
    Session recalled;
    requireLyria(saveSession(song).wasOk() && loadSession(sessionFile(song), recalled).wasOk() && recalled.grooves.size() == 1 &&
                     recalled.grooves.front().id == id && recalled.tracks.front().clips.empty(),
                 "The reusable groove did not recall in the piano-roll pool or changed the arrangement");
    const auto notes = groove::timingTargets(ConductorMap(recalled), recalled.grooves.front(), {first + .5, mid + .75});
    requireLyria(!notes[0] && notes[1] && std::abs(clock.secondsBetween(mid + .75, *notes[1]) * 1000. - 17.) < 3.,
                 "The recalled groove did not apply the reviewed timing to the MIDI grid");
    MemoryBlock retained;
    requireLyria(take.audio.loadFileAsData(retained) && retained == bytes, "Groove capture altered the generated source bytes");
}

void checkTakeLibrarySearch(const File& temp)
{
    Session song;
    song.folder = temp.getChildFile("Take library search");
    song.bars = 8;
    song.sections = {{"opening", "Chorus", 4.}, {"later", "Chorus", 12.}};
    requireLyria(createLayout(song.folder).wasOk(), "Could not create the take-library search fixture");
    std::vector<lyria::Take> takes(4);
    for (size_t i = 0; i < takes.size(); ++i)
    {
        takes[i].directory = song.folder.getChildFile("Sources/Generations/T-" + String(int(i + 1)));
        takes[i].audio = takes[i].directory.getChildFile("source.wav");
    }
    takes[0].brief.title = "Velvet pulse";
    takes[0].brief.direction = "Deep analogue line";
    takes[0].brief.section = lyria::SectionTarget{"opening", "Early hook"};
    takes[1].brief.title = "Warehouse guide";
    takes[1].brief.arrangement = {{"later", "Late lead", "Muted brass swap", 0, 500},
                                   {"retired", "Old ending", "Room tone", 500, 1500}};
    takes[1].brief.rhythmGuide.text = "Late sixteenth-note percussion";
    takes[1].rejected = true;
    takes[2].brief.title = "Legacy Bedroom";
    takes[2].brief.direction = "Loose texture";
    takes[3].brief.title = "Night 2";
    takes[3].brief.section = lyria::SectionTarget{"later", "Draft chorus"};
    const auto receipt = song.folder.getChildFile(lyria::cueWarpOriginalPath("fit-fixture"));
    requireLyria(receipt.getParentDirectory().createDirectory().wasOk() &&
                     receipt.replaceWithText(R"({"format":"Undercut section cue fit","version":1,"source":"Sources/Generations/T-2/source.wav","cueRanges":[{"sectionId":"later","name":"Twilight hook"}]})"),
                 "Could not write the saved cue name fixture");

    const auto index = lyria::indexLibrary(song, takes);
    const auto old = takes[2].directory;
    lyria::LibraryFilter query;
    auto rows = [&] (const File& selected) { return lyria::filterLibrary(song, takes, index, query, selected); };
    requireLyria(rows(old).indices == std::vector<size_t>({0, 1, 2, 3}) && rows(old).selected == 2 &&
                     rows(File{}).selected == -1,
                 "A loaded or unselected take was incorrectly resolved to a numeric row");
    query.query = "  veLVet   analogue ";
    requireLyria(rows(old).indices == std::vector<size_t>({0}) && rows(old).selected == -1 &&
                     rows(takes[0].directory).selected == 0,
                 "Case-folded word matching selected an unrelated take or discarded the right identity");
    query.query.clear();
    query.section = lyria::LibrarySection::named;
    query.sectionId = "opening";
    requireLyria(rows(takes[0].directory).indices == std::vector<size_t>({0}) &&
                     lyria::sectionAtPlayhead(song, 3.99).isEmpty() && lyria::sectionAtPlayhead(song, 4.) == "opening" &&
                     lyria::sectionAtPlayhead(song, 12.) == "later" && lyria::sectionAtPlayhead(song, 32.).isEmpty(),
                 "Section matching used a display name or assigned the playhead outside the section range");
    song.sections[1].name = "Renamed skyline";
    query.sectionId = "later";
    query.query = "skyline muted Twilight";
    query.status = lyria::LibraryStatus::rejected;
    requireLyria(rows(takes[1].directory).indices == std::vector<size_t>({1}) &&
                     rows(takes[1].directory).selected == 0 && index[1].cues.size() == 2 &&
                     index[1].cues.front().kind == lyria::CueKind::fitted && index[1].cues.back().kind == lyria::CueKind::timed,
                 "A renamed section, archived fitted cue or timed direction disappeared from the take index");
    query.status = lyria::LibraryStatus::available;
    requireLyria(rows(takes[1].directory).indices.empty() && rows(takes[1].directory).selected == -1,
                 "The status and section/query filters did not compose or clear an empty selection");
    query.query.clear();
    requireLyria(rows(takes[3].directory).indices == std::vector<size_t>({3}) && rows(takes[3].directory).selected == 0,
                 "Available take filtering lost the selected directory when its row moved");
    query.sectionId = "retired";
    query.query = "sixteenth ROOM";
    query.status = lyria::LibraryStatus::all;
    requireLyria(rows(takes[1].directory).indices == std::vector<size_t>({1}) && rows(takes[1].directory).selected == 0,
                 "A deleted song section or its reviewed rhythm and timed text became unsearchable");
    query.query.clear();
    query.section = lyria::LibrarySection::unassigned;
    requireLyria(rows(old).indices == std::vector<size_t>({2}) && rows(old).selected == 0,
                 "Legacy takes with no section assignment became inaccessible");
}

void checkTakeShortlist(const File& temp, const MemoryBlock& wave)
{
    Session project;
    project.folder = temp.getChildFile("Portable take shortlist");
    project.name = "Portable take shortlist";
    project.bars = 4;
    project.sections = {{"lift", "Lift", 0.}};
    requireLyria(createLayout(project.folder).wasOk() && saveSession(project).wasOk(),
                 "Could not create the shortlist project");

    lyria::Take chosen, other;
    lyria::Brief brief;
    brief.title = "Velvet alternate";
    brief.direction = "Rolling filter";
    requireLyria(lyria::matchNamedSection(project, "lift", brief).wasOk(), "Could not match the shortlisted cue");
    lyria::Receipt provider;
    requireLyria(lyria::beginReceipt(project.folder, brief, provider).wasOk() &&
                     lyria::receive(project.folder, brief, audioResponse(wave), chosen, &provider).wasOk() &&
                     lyria::finishReceipt(provider, "completed", {}, &chosen).wasOk(),
                 "Could not collect the shortlisted alternate");
    brief.title = "Dry alternate";
    requireLyria(lyria::receive(project.folder, brief, audioResponse(wave), other).wasOk(),
                 "Could not collect the unshortlisted alternate");
    const auto legacyMetadata = other.directory.getChildFile("take.json");
    auto legacyRecord = JSON::parse(legacyMetadata);
    legacyRecord.getDynamicObject()->setProperty("rejected", true);
    requireLyria(legacyMetadata.replaceWithText(JSON::toString(legacyRecord, false, 17)),
                 "Could not prepare a legacy inline rejection flag");
    const auto legacyDigest = SHA256(legacyMetadata);
    const auto legacyLibrary = lyria::library(project.folder);
    requireLyria(std::any_of(legacyLibrary.begin(), legacyLibrary.end(), [&](const auto& item) {
                     return item.directory == other.directory && item.rejected;
                 }) && !other.directory.getChildFile(lyria::takeRejectionFilename).exists(),
                 "The take library lost a legacy inline rejection flag");

    const auto metadata = chosen.directory.getChildFile("take.json");
    const auto shortlist = chosen.directory.getChildFile(lyria::takeShortlistFilename);
    const auto audioDigest = SHA256(chosen.audio), receiptDigest = SHA256(provider.path), metadataDigest = SHA256(metadata);
    bool saved = true;
    requireLyria(lyria::readTakeShortlist(project.folder, shortlist, saved).wasOk() && !saved &&
                     lyria::setShortlisted(project.folder, chosen, true).wasOk() && chosen.shortlisted &&
                     lyria::readTakeShortlist(project.folder, shortlist, saved).wasOk() && saved,
                 "A legacy take did not start unmarked or persist a new shortlist mark");
    auto stale = chosen;
    stale.requestId = other.requestId;
    requireLyria(lyria::setShortlisted(project.folder, stale, false).failed() &&
                     lyria::readTakeShortlist(project.folder, shortlist, saved).wasOk() && saved,
                 "A stale take identity removed a valid shortlist mark");

    projectMedia::Audit audit;
    requireLyria(projectMedia::scan(project, audit).wasOk() && projectMedia::writeIndex(project, audit).wasOk() &&
                     lyria::setShortlisted(project.folder, chosen, false).wasOk() && !chosen.shortlisted &&
                     projectMedia::scan(project, audit).wasOk(),
                 "Removing a shortlist mark failed after indexing the project");
    const auto labelPath = shortlist.getRelativePathFrom(project.folder).replaceCharacter('\\', '/');
    const auto label = std::find_if(audit.entries.begin(), audit.entries.end(),
                                    [&](const auto& item) { return item.path == labelPath; });
    requireLyria(label != audit.entries.end() && label->status == projectMedia::Status::verified && label->expectedSha256.isEmpty(),
                 "A local shortlist edit became an original media integrity conflict");
    requireLyria(lyria::setShortlisted(project.folder, chosen, true).wasOk() &&
                     SHA256(chosen.audio) == audioDigest && SHA256(metadata) == metadataDigest &&
                     SHA256(provider.path) == receiptDigest,
                 "Shortlisting altered the source audio, take identity or provider receipt");

    std::array<lyria::ComparedTake, 2> originalPair;
    const auto range = Range<double>{.013, .048};
    lyria::TakeComparisonBookmark bookmark;
    requireLyria(lyria::captureComparedTake(project, other, originalPair[0]).wasOk() &&
                     lyria::captureComparedTake(project, chosen, originalPair[1]).wasOk() &&
                     lyria::saveTakeComparison(project, originalPair, {0., 9999.}, bookmark).failed() &&
                     lyria::takeComparisons(project.folder).empty() &&
                     lyria::saveTakeComparison(project, originalPair, range, bookmark).wasOk() &&
                     bookmark.title == "Dry alternate / Velvet alternate" && project.tracks.empty(),
                 "Saving a comparison lost the named A/B order, accepted an invalid range, or edited the arrangement");
    const auto savedPath = bookmark.file.getRelativePathFrom(project.folder);
    const auto archive = temp.getChildFile("Shortlisted takes.undercutpack");
    const auto restoredFolder = temp.getChildFile("Shortlist restored");
    File manifest;
    Session restored;
    requireLyria(projectTransfer::pack(project, {}, archive, false).wasOk() &&
                     projectTransfer::unpack(archive, restoredFolder, manifest).wasOk() &&
                     loadSession(manifest, restored).wasOk(),
                 "Working transfer lost the shortlist project");
    const auto takes = lyria::library(restored.folder);
    const auto index = lyria::indexLibrary(restored, takes);
    const auto kept = std::find_if(takes.begin(), takes.end(), [](const auto& row) { return row.shortlisted; });
    requireLyria(takes.size() == 2 && kept != takes.end() && kept->brief.title == "Velvet alternate" &&
                     SHA256(restoredFolder.getChildFile(labelPath)) == SHA256(shortlist) &&
                     SHA256(kept->audio) == audioDigest && SHA256(kept->directory.getChildFile("take.json")) == metadataDigest &&
                     SHA256(restoredFolder.getChildFile(provider.path.getRelativePathFrom(project.folder))) == receiptDigest,
                 "The shortlist, original source or provider receipt changed across Working transfer");
    std::array<lyria::ComparedTake, 2> reopenedPair;
    Range<double> savedRange;
    const auto restoredBookmark = restoredFolder.getChildFile(savedPath);
    const auto savedComparisons = lyria::takeComparisons(restoredFolder);
    requireLyria(savedComparisons.size() == 1 && savedComparisons[0].file == restoredBookmark &&
                     SHA256(restoredBookmark) == SHA256(bookmark.file) &&
                     lyria::reopenTakeComparison(restored, restoredBookmark, reopenedPair, savedRange).wasOk() &&
                     savedRange == range && reopenedPair[0].requestId == other.requestId &&
                     reopenedPair[1].requestId == chosen.requestId && reopenedPair[1].audio == kept->audio &&
                     reopenedPair[0].audioSHA256 == originalPair[0].audioSHA256 &&
                     reopenedPair[1].takeRecordSHA256 == originalPair[1].takeRecordSHA256,
                 "Working transfer changed a comparison bookmark, verified source order or its exact range");

    lyria::LibraryFilter filter;
    filter.status = lyria::LibraryStatus::shortlisted;
    filter.section = lyria::LibrarySection::named;
    filter.sectionId = "lift";
    filter.query = "velvet rolling";
    const auto matching = lyria::filterLibrary(restored, takes, index, filter, kept->directory);
    requireLyria(matching.indices.size() == 1 && matching.selected == 0 &&
                     takes[matching.indices.front()].directory == kept->directory,
                 "Shortlist, named section and text did not compose around the selected take");
    filter.query = "dry";
    const auto none = lyria::filterLibrary(restored, takes, index, filter, kept->directory);
    requireLyria(none.indices.empty() && none.selected == -1, "A matching text query escaped the shortlist");

    const auto alternate = std::find_if(takes.begin(), takes.end(), [](const auto& row) { return !row.shortlisted; });
    requireLyria(alternate != takes.end(), "The transferred comparison is missing its second take");
    lyria::ComparedTake choices[2];
    requireLyria(lyria::captureComparedTake(restored, *kept, choices[0]).wasOk() &&
                     lyria::captureComparedTake(restored, *alternate, choices[1]).wasOk(),
                 "Could not bind both saved takes after Working transfer");
    lyria::Take review;
    lyria::TakeExcerpt excerpt;
    for (const auto& choice : choices)
    {
        requireLyria(lyria::reopenComparedTake(restored, choice, range, review, excerpt).wasOk() &&
                         review.audio == choice.audio && review.requestId == choice.requestId &&
                         excerpt.frames == Range<int64>{int64(std::llround(range.getStart() * excerpt.source.sampleRate)),
                                                        int64(std::llround(range.getEnd() * excerpt.source.sampleRate))} &&
                         restored.tracks.empty(),
                     "The compared take did not restore its exact frames or modified the arrangement");
        requireLyria(lyria::reopenComparedTake(restored, choice, {0., 9999.}, review, excerpt).failed(),
                     "A comparison outside the saved take was accepted");
    }
    auto unmark = *kept;
    requireLyria(lyria::setShortlisted(restored.folder, unmark, false).wasOk() &&
                     lyria::reopenComparedTake(restored, choices[0], range, review, excerpt).wasOk() &&
                     lyria::reopenTakeComparison(restored, restoredBookmark, reopenedPair, savedRange).wasOk(),
                 "A shortlist sidecar edit invalidated the unchanged original comparison");

    auto rejected = *kept, legacy = *alternate;
    requireLyria(legacy.rejected && lyria::setRejected(restored.folder, rejected, true).wasOk() && rejected.rejected &&
                     lyria::setRejected(restored.folder, legacy, false).wasOk() && !legacy.rejected &&
                     lyria::reopenComparedTake(restored, choices[0], range, review, excerpt).wasOk() && review.rejected &&
                     lyria::reopenTakeComparison(restored, restoredBookmark, reopenedPair, savedRange).wasOk() &&
                     SHA256(rejected.directory.getChildFile("take.json")) == metadataDigest &&
                     SHA256(legacy.directory.getChildFile("take.json")) == legacyDigest,
                 "Reject or Restore changed pinned take metadata or invalidated a saved comparison");
    const auto rejectedCopy = temp.getChildFile("Rejected takes repacked");
    const auto rejectedArchive = temp.getChildFile("Rejected takes repacked.undercutpack");
    const auto editableCopy = temp.getChildFile("Editable take decisions");
    File editedManifest;
    requireLyria(projectTransfer::pack(restored, {}, rejectedArchive, false).wasOk() &&
                     projectTransfer::unpack(rejectedArchive, rejectedCopy, manifest).wasOk() &&
                     projectTransfer::copyProject(restored, editableCopy, editedManifest).wasOk(),
                 "Reject or Restore prevented a strict Working repack or Save As");
    for (const auto& location : {rejectedCopy, editableCopy})
    {
        const auto recalled = lyria::library(location);
        const auto marked = std::find_if(recalled.begin(), recalled.end(), [&](const auto& item) {
            return item.requestId == chosen.requestId;
        });
        const auto unmarked = std::find_if(recalled.begin(), recalled.end(), [&](const auto& item) {
            return item.requestId == other.requestId;
        });
        requireLyria(recalled.size() == 2 && marked != recalled.end() && marked->rejected &&
                         unmarked != recalled.end() && !unmarked->rejected && SHA256(marked->audio) == audioDigest,
                     "A Working repack or Save As lost the current rejection decisions");
    }

    const auto savedRecord = kept->directory.getChildFile("take.json");
    requireLyria(savedRecord.appendText("\n", false, false) &&
                     lyria::reopenTakeComparison(restored, restoredBookmark, reopenedPair, savedRange).failed() &&
                     lyria::reopenComparedTake(restored, choices[0], range, review, excerpt).failed(),
                 "A changed take receipt remained eligible for handoff");
    MemoryBlock data;
    requireLyria(alternate->audio.loadFileAsData(data) && data.getSize() > 64, "Could not read the tamper fixture");
    const auto position = data.getSize() - 15;
    const auto flipped = uint8(static_cast<const uint8*>(data.getData())[position] ^ 1);
    {
        FileOutputStream edit(alternate->audio);
        requireLyria(edit.openedOk() && edit.setPosition(int64(position)) && edit.write(&flipped, 1),
                     "Could not simulate a same-size source edit");
        edit.flush();
    }
    requireLyria(alternate->audio.setLastModificationTime(choices[1].source.modified) &&
                     choices[1].filesMatch() &&
                     lyria::reopenComparedTake(restored, choices[1], range, review, excerpt).failed(),
                 "A source-byte edit with a preserved file identity remained eligible for handoff");
}

void checkCueAttackSuggestions(const File& temp)
{
    const auto project = temp.getChildFile("Cue attack study");
    lyria::Take take;
    take.directory = project.getChildFile("Sources/Generations/Attack fixture");
    take.audio = take.directory.getChildFile("source.wav");
    constexpr int rate = 44100, frames = 154350;
    requireLyria(take.directory.createDirectory().wasOk(), "Could not create the attack review source folder");
    AudioBuffer<float> signal(2, frames);
    signal.clear();
    const auto hit = [&](int at, float amplitude) {
        for (int i = 0; i < 160; ++i)
            signal.setSample(1, at + i, amplitude * (i % 2 == 0 ? 1.f : -.8f) * std::exp(-i / 51.f));
    };
    const auto expected = rate + 2213;
    hit(rate + 800, .00009f);
    hit(expected, .65f);
    hit(2 * rate - 2411, .65f);
    hit(2 * rate + 2411, .65f);
    for (int i = (rate * 27) / 10; i < (rate * 33) / 10; ++i)
        signal.setSample(1, i, .24f * std::sin(float(MathConstants<double>::twoPi * 433. * i / rate)));
    {
        std::unique_ptr<OutputStream> stream = take.audio.createOutputStream();
        auto writer = WavAudioFormat().createWriterFor(stream, AudioFormatWriterOptions().withSampleRate(rate)
            .withNumChannels(2).withBitsPerSample(24));
        requireLyria(writer && writer->writeFromAudioSampleBuffer(signal, 0, frames),
                     "Could not write the native-rate attack fixture");
    }
    lyria::CueWarpReview review;
    review.audio = take.audio;
    requireLyria(lyria::inspectExcerptSource(project, take, review.source).wasOk(), "Could not open collected attack audio");
    review.sections = {{"one", "One", {0., 2.}}, {"two", "Two", {2., 4.}},
                       {"three", "Three", {4., 6.}}, {"four", "Four", {6., 8.}}};
    const std::vector<int64> boundaries{0, rate, 2 * rate, 3 * rate, frames};
    review.boundaries = boundaries;
    std::vector<lyria::CueAttackSuggestion> proposed;
    const auto before = SHA256(take.audio);
    requireLyria(lyria::suggestCueAttacks(project, review, 1, proposed).wasOk() && proposed.size() == 1 &&
                     proposed.front().boundary == 1 && proposed.front().originalFrame == rate &&
                     proposed.front().attackFrame == expected && review.boundaries == boundaries,
                 "Attack review did not identify the exact right-channel onset or suppress ambiguous alternatives");
    requireLyria(SHA256(take.audio) == before, "Finding attacks changed collected source audio");
    requireLyria(lyria::suggestCueAttacks(project, review, 2, proposed).wasOk() && proposed.empty(),
                 "Cue attack finder treated sustained audio or equally near hits as a new boundary");
    auto edited = review;
    edited.boundaries[1] = expected;
    requireLyria(lyria::suggestCueAttacks(project, edited, 0, proposed).wasOk() && proposed.empty(),
                 "Cue attack finder repeatedly nudged an aligned boundary or the outer trim");
    auto shortCue = review;
    shortCue.boundaries[2] = rate + 900;
    requireLyria(lyria::suggestCueAttacks(project, shortCue, 0, proposed).wasOk() && proposed.empty(),
                 "Cue attack finder suggested an edit through a short neighbor");
    requireLyria(lyria::suggestCueAttacks(project, review, 0, proposed, [] { return true; }).failed() && proposed.empty(),
                 "Canceled cue attack scan published a suggestion");
    constexpr char trail[] = "stale crop";
    requireLyria(take.audio.appendData(trail, sizeof trail) &&
                     lyria::suggestCueAttacks(project, review, 0, proposed).failed() && proposed.empty(),
                 "Cue attack scan accepted stale source metadata");
}

void checkImportedSongSections(const File& temp)
{
    Session song;
    song.folder = temp.getChildFile("Imported song sections");
    song.name = "Imported song sections";
    song.bpm = 120.;
    song.bars = 5;
    song.songStart = 2.25;
    song.songEnd = 14.;
    song.tempos = {{0.,120.,true},{6.,106.,false}};
    song.sections = {{"intro","Intro",0.}, {"bass","Bass",6.}, {"break","Break",10.}};
    requireLyria(createLayout(song.folder).wasOk(), "Could not set up a local song review");
    const auto media = temp.getChildFile("Imported arrangement.wav");
    const auto write = [&](const File& file, int breakFrame) {
        auto stream = std::unique_ptr<OutputStream>(file.createOutputStream());
        const std::unordered_map<String,String> metadata{
            {"NumCuePoints","2"}, {"NumCueLabels","2"}, {"Cue0Identifier","1"}, {"Cue0Offset","725"},
            {"CueLabel0Identifier","1"}, {"CueLabel0Text"," INTRO "}, {"Cue1Identifier","2"},
            {"Cue1Offset",String(breakFrame)}, {"CueLabel1Identifier","2"}, {"CueLabel1Text","Break"}
        };
        auto writer = WavAudioFormat().createWriterFor(stream, AudioFormatWriterOptions()
            .withSampleRate(48000.).withNumChannels(2).withBitsPerSample(24).withMetadataValues(metadata));
        AudioBuffer<float> audio(2, 240000);
        audio.clear();
        for (int i = 0; i < audio.getNumSamples(); ++i)
        {
            const auto signal = .17f * float(std::sin(MathConstants<double>::twoPi * 55. * i / 48000.));
            audio.setSample(0,i,signal);
            audio.setSample(1,i,signal*.77f);
        }
        requireLyria(writer && writer->writeFromAudioSampleBuffer(audio,0,audio.getNumSamples()), "Could not write the marked song");
    };
    write(media, 166000);
    bool added = false;
    lyria::Take take;
    requireLyria(lyria::importAudioTake(song.folder, media, take, added).wasOk() && added,
                 "Could not collect the marked audio as a local take");
    lyria::CueWarpReview review;
    const ConductorMap clock(song);
    const auto between = clock.secondsBetween(2.25,6.) / clock.secondsBetween(2.25,10.);
    const auto inferred = 725 + int64(std::llround((166000. - 725.) * between));
    requireLyria(lyria::reviewSectionCues(song, take, review).wasOk() && review.importedSource &&
                     review.embeddedCueCount == 2 && review.boundaries == std::vector<int64>({725,inferred,166000,240000}) &&
                     review.sections.front().beats == Range<double>(2.25,6.) &&
                     review.sections.back().beats == Range<double>(10.,14.),
                 "The local cues did not match WAV names, honor Song In, or seed the missing marker in elapsed time");
    auto moved = song;
    moved.sections[1].beat = 6.5;
    lyria::CueWarpFit fit;
    requireLyria(lyria::fitSectionCues(moved, take, review, review.boundaries, fit).failed() && moved.tracks.empty(),
                 "A local song cue fit accepted moved destination sections");
    review.boundaries[1] += 331;
    auto split = review;
    split.separateClips = true;
    split.cueEdgeFades = {{5,15},{0,0},{15,5}};
    Session separate = song;
    auto blockedTrack = makeTrack("audio", "Occupied", 0);
    auto& blockingClip = blockedTrack.clips.emplace_back();
    blockingClip.beat = 12.;
    blockingClip.length = .5;
    blockingClip.file = "Sources/Audio/Unrelated.wav";
    split.cueTargetTrackId = blockedTrack.id;
    separate.tracks.push_back(std::move(blockedTrack));
    const auto blockedSnapshot = sessionSnapshotDigest(separate);
    std::vector<lyria::CueWarpFit> fits;
    requireLyria(lyria::fitSectionClips(separate,take,split,split.boundaries,fits).failed() &&
                     fits.empty() && sessionSnapshotDigest(separate) == blockedSnapshot,
                 "A late section overlap left an incomplete group of clips");
    split.cueTargetTrackId.clear();
    lyria::CueDraft splitDraft;
    lyria::Take readTake;
    lyria::CueWarpReview readReview;
    requireLyria(lyria::saveCueDraft(separate,take,split,"Separate placements",splitDraft).wasOk() &&
                     lyria::openCueDraft(separate,splitDraft.file,readTake,readReview).wasOk() &&
                     readReview.separateClips && readReview.boundaries == split.boundaries &&
                     lyria::fitSectionClips(separate,take,readReview,readReview.boundaries,fits).wasOk() &&
                     lyria::fingerprintCueWarpFits(fits).wasOk() && separate.tracks.size()==2 &&
                     separate.tracks.back().clips.size()==3 && fits.size()==3,
                 "The draft did not recall and stage all three section clips on one track");
    const auto& sectionTrack = separate.tracks.back();
    for (size_t i=0; i<fits.size(); ++i)
    {
        const auto& clip = sectionTrack.clips[i];
        const auto& section = review.sections[i];
        requireLyria(clip.beat==section.beats.getStart() && clip.length==section.beats.getLength() &&
                         lyria::publishCueWarpFit(fits[i]).wasOk() &&
                         lyria::reopenSectionCues(separate,sectionTrack.id,clip.id,readTake,readReview).wasOk() &&
                         readReview.replaceSingleCue && readReview.boundaries ==
                             std::vector<int64>({split.boundaries[i],split.boundaries[i+1]}) &&
                         readReview.cueEdgeFades[0].inMs==split.cueEdgeFades[i].inMs &&
                         readReview.cueEdgeFades[0].outMs==split.cueEdgeFades[i].outMs,
                     "A separate cue lost its independent review, trim or edge fades");
    }
    const auto placedTrack = sectionTrack.id;
    const auto bassCueId = sectionTrack.clips[1].id;
    lyria::CueWarpFit revisedCue;
    requireLyria(lyria::reopenSectionCues(separate,placedTrack,bassCueId,readTake,readReview).wasOk(),
                 "Could not open the middle cue before a move");
    readReview.clipTrimDb = -2.5f;
    readReview.cueEdgeFades = {{15,5}};
    requireLyria(lyria::fitSectionCue(separate,readTake,readReview,readReview.boundaries,0,revisedCue).wasOk() &&
                     lyria::fingerprintCueWarpFit(revisedCue).wasOk() && lyria::publishCueWarpFit(revisedCue).wasOk(),
                 "Could not retain the reviewed trim and fades before moving the cue");
    auto shifted = separate;
    shifted.tracks.back().clips[1].beat = 8.;
    requireLyria(lyria::reopenSectionCues(shifted,placedTrack,bassCueId,readTake,readReview).failed(),
                 "A clip moved away from its named section still opened the cue fit");
    shifted.sections[1].beat = 8.;
    shifted.sections[2].beat = 12.;
    requireLyria(lyria::reopenSectionCues(shifted,placedTrack,bassCueId,readTake,readReview).wasOk() &&
                     readReview.sections.front().beats == Range<double>(8.,12.) &&
                     readReview.boundaries == std::vector<int64>({split.boundaries[1],split.boundaries[2]}) &&
                     readReview.clipTrimDb == -2.5f && readReview.cueEdgeFades[0].inMs == 15 &&
                     readReview.cueEdgeFades[0].outMs == 5 && readReview.revision->receipt == revisedCue.receipt,
                 "A cue moved with its section did not retain its revised receipt and timing");
    lyria::CueDraft movedDraft;
    requireLyria(lyria::saveCueDraft(shifted,readTake,readReview,"Moved bass cue",movedDraft).wasOk() &&
                     lyria::openCueDraft(shifted,movedDraft.file,readTake,readReview).wasOk(),
                 "The moved cue could not save and reopen a revision draft");
    shifted.tempos.push_back({8.,116.,false});
    requireLyria(lyria::reopenSectionCues(shifted,placedTrack,bassCueId,readTake,readReview).failed(),
                 "A tempo change at the moved cue was accepted as a pure move");
    lyria::CueDraft draft;
    requireLyria(lyria::saveCueDraft(song,take,review,"Reviewed local score",draft).wasOk() &&
                     lyria::fitSectionCues(song,take,review,review.boundaries,fit).wasOk() &&
                     lyria::fingerprintCueWarpFit(fit).wasOk() && lyria::publishCueWarpFit(fit).wasOk(),
                 "Could not save and apply the independent section map");
    lyria::Take restored;
    lyria::CueWarpReview recalled;
    requireLyria(lyria::openCueDraft(song,draft.file,restored,recalled).wasOk() &&
                     recalled.boundaries == review.boundaries && recalled.embeddedCueCount == -1 &&
                     lyria::reopenSectionCues(song,song.tracks[0].id,song.tracks[0].clips[0].id,restored,recalled).wasOk() &&
                     recalled.boundaries == review.boundaries && restored.brief.provider == lyria::GenerationProvider::localAudio,
                 "A placed local fit or its draft lost its reviewed boundaries or provenance");
    const auto invalid = temp.getChildFile("Out of order.wav");
    write(invalid, 300);
    requireLyria(lyria::importAudioTake(song.folder,invalid,restored,added).wasOk() &&
                     lyria::reviewSectionCues(song,restored,recalled).wasOk() && recalled.embeddedCueCount == 0 &&
                     recalled.boundaries.front() == 0 && recalled.boundaries.back() == 240000,
                 "Out-of-order embedded labels produced a false alignment");
}

void checkSectionCueFit(const File& temp)
{
    Session song;
    song.folder = temp.getChildFile("Section cue fit");
    song.name = "Section cue fit";
    song.bars = 5;
    song.songStart = 2.25;
    song.songEnd = 12.;
    song.bpm = 120.;
    song.tempos = {{0., 120., true}, {4., 93., false}, {7., 144., true}, {11., 110., false}};
    song.sections = {{"intro", "Intro", 0.}, {"verse", "Verse", 5.}, {"hook", "Hook", 9.25}, {"outro", "Outro", 15.}};
    song.renderBits = 32;
    constexpr int rate = 44100;
    song.renderRate = rate;
    requireLyria(createLayout(song.folder).wasOk(), "Could not create section cue fixture");
    const auto frame = [](double seconds) { return int64(std::llround(seconds * rate)); };
    const std::vector<int64> boundaries{frame(.15), frame(.82), frame(1.55), frame(2.32)};
    const std::array<double, 3> pitches{233., 389., 617.};
    MemoryBlock original;
    {
        const auto samples = int(frame(2.55));
        auto stream = std::unique_ptr<OutputStream>(new MemoryOutputStream(original, false));
        auto writer = WavAudioFormat().createWriterFor(stream, AudioFormatWriterOptions().withSampleRate(rate)
            .withNumChannels(2).withBitsPerSample(24));
        AudioBuffer<float> signal(2, samples);
        for (int i = 0; i < samples; ++i)
        {
            const int cue = int(std::upper_bound(boundaries.begin(), boundaries.end(), i) - boundaries.begin()) - 1;
            const auto pitch = isPositiveAndBelow(cue, int(pitches.size())) ? pitches[size_t(cue)] : 6800.;
            for (int c = 0; c < 2; ++c)
                signal.setSample(c, i, float(.3 * std::sin(MathConstants<double>::twoPi * pitch * i / rate + c * .2)));
        }
        requireLyria(writer && writer->writeFromAudioSampleBuffer(signal, 0, samples), "Could not write the cue tone source");
    }
    lyria::Brief brief;
    brief.title = "Cue tones";
    brief.direction = "Local section-fit fixture";
    brief.seconds = 3;
    brief.arrangement = {{"intro", "Intro", {}, 0, 1000}, {"verse", "Verse", {}, 1000, 2000}, {"hook", "Hook", {}, 2000, 3000}};
    lyria::Receipt request;
    lyria::Take take;
    requireLyria(lyria::beginReceipt(song.folder, brief, request).wasOk() &&
                     lyria::receive(song.folder, brief, audioResponse(original), take, &request).wasOk() &&
                     lyria::finishReceipt(request, "completed", {}, &take).wasOk(), "Could not retain the cue fit original");
    const auto requestBefore = request.path.loadFileAsString();
    lyria::CueWarpReview review;
    if (auto result = lyria::reviewSectionCues(song, take, review); result.failed())
        throw std::runtime_error(result.getErrorMessage().toStdString());
    requireLyria(review.scaledSuggestions &&
                     review.boundaries == std::vector<int64>({0, frame(.85), frame(1.7), frame(2.55)}) &&
                     review.sections.front().beats == Range<double>(2.25, 5.) && review.sections.back().beats == Range<double>(9.25, 12.),
                 "Section review did not scale a short suggestion or honor the current Song In and Out");
    AudioDeviceManager devices;
    int accepted = 0;
    int auditioned = -1;
    int placedCue = -1;
    int fittedPitch = 0, auditionedPitch = 0;
    float fittedTrim = 0.f, auditionedTrim = 0.f;
    std::vector<int64> reviewed;
    std::vector<int64> auditionedFrames;
    lyria::CueDraft firstDraft;
    lyria::CueWarpFit selectedFit;
    auto selectedOnly = song;
    TakeExcerptEditor editor(song, take, review.source, devices, {}, {}, std::nullopt,
        TakeExcerptEditor::CueTarget{review, [&](const auto& draft, const auto& source) {
            ++accepted;
            fittedPitch = draft.pitchSemitones;
            fittedTrim = draft.clipTrimDb;
            reviewed = source;
            return Result::ok();
        }, {}, {}, {}, [&](const auto& draft, const auto& source, int cue) {
            auditioned = cue;
            auditionedPitch = draft.pitchSemitones;
            auditionedTrim = draft.clipTrimDb;
            auditionedFrames = source;
            return Result::ok();
        }, [&](const auto& draft, Component&) {
            const auto result = lyria::saveCueDraft(song, take, draft, "First lift", firstDraft);
            if (result.failed()) throw std::runtime_error(result.getErrorMessage().toStdString());
        }, [&](const auto& draft, const auto& source, int cue) {
            placedCue = cue;
            return lyria::fitSectionCue(selectedOnly, take, draft, source, cue, selectedFit);
        }});
    ComboBox* cues = nullptr;
    ComboBox *legacyOutput = nullptr, *defaultFadeIn = nullptr, *defaultFadeOut = nullptr;
    TextEditor *in = nullptr, *out = nullptr;
    Slider *pitch = nullptr, *trim = nullptr;
    ui::Button *fitButton = nullptr, *attackButton = nullptr, *overviewButton = nullptr, *mixButton = nullptr,
               *draftButton = nullptr, *placeCueButton = nullptr, *fullFitButton = nullptr;
    for (auto* child : editor.getChildren())
    {
        if (child->getTitle() == "Section to review") cues = dynamic_cast<ComboBox*>(child);
        if (child->getTitle() == "Source in seconds") in = dynamic_cast<TextEditor*>(child);
        if (child->getTitle() == "Source out seconds") out = dynamic_cast<TextEditor*>(child);
        if (child->getTitle() == "Transpose fitted take in semitones") pitch = dynamic_cast<Slider*>(child);
        if (child->getTitle() == "Fitted clip gain in decibels") trim = dynamic_cast<Slider*>(child);
        if (child->getTitle() == "Fit reviewed section cues") fitButton = dynamic_cast<ui::Button*>(child);
        if (child->getTitle() == "Find nearby cue attacks") attackButton = dynamic_cast<ui::Button*>(child);
        if (child->getTitle() == "Audition selected draft cue in mix") mixButton = dynamic_cast<ui::Button*>(child);
        if (child->getTitle() == "Save section cue draft") draftButton = dynamic_cast<ui::Button*>(child);
        if (child->getTitle() == "Place this reviewed cue at its selected destination") placeCueButton = dynamic_cast<ui::Button*>(child);
        if (child->getTitle() == "Audition the full reviewed fit in mix") fullFitButton = dynamic_cast<ui::Button*>(child);
        if (child->getTitle() == "Destination for the selected cue") legacyOutput = dynamic_cast<ComboBox*>(child);
        if (child->getTitle() == "Fade in for the selected cue") defaultFadeIn = dynamic_cast<ComboBox*>(child);
        if (child->getTitle() == "Fade out for the selected cue") defaultFadeOut = dynamic_cast<ComboBox*>(child);
        if (auto* button = dynamic_cast<ui::Button*>(child); button && button->getButtonText() == "Full view") overviewButton = button;
    }
    requireLyria(cues && in && out && fitButton && cues->getSelectedId() == 1, "Section-fit review controls are unavailable");
    editor.setSize(630, 340);
    requireLyria(pitch && pitch->isVisible() && pitch->getValue() == 0. && pitch->getInterval() == 1. &&
                     pitch->getMinimum() == -24. && pitch->getMaximum() == 24. &&
                     !pitch->getBounds().intersects(cues->getBounds()) && editor.getLocalBounds().contains(pitch->getBounds()),
                 "Cue transpose control has the wrong defaults, range or layout at minimum width");
    pitch->setValue(12., sendNotificationSync);
    requireLyria(trim && trim->isVisible() && std::abs(trim->getValue()) < 1.e-9 && trim->getMinimum() == clipGain::minDb &&
                     trim->getMaximum() == clipGain::maxDb && !trim->getBounds().intersects(pitch->getBounds()) &&
                     editor.getLocalBounds().contains(trim->getBounds()),
                 "Clip gain control has invalid defaults, range or compact layout");
    trim->setValue(-6., sendNotificationSync);
    requireLyria(attackButton && overviewButton && attackButton->isVisible() && attackButton->isEnabled() &&
                     !attackButton->getBounds().intersects(overviewButton->getBounds()) &&
                     editor.getLocalBounds().contains(attackButton->getBounds()),
                 "Cue attack search overlaps the waveform controls at minimum width");
    requireLyria(mixButton && mixButton->isVisible() && mixButton->isEnabled() && !mixButton->getBounds().isEmpty() &&
                     !mixButton->getBounds().intersects(attackButton->getBounds()) &&
                     !mixButton->getBounds().intersects(overviewButton->getBounds()) &&
                     editor.getLocalBounds().contains(mixButton->getBounds()),
                 "Cue mix audition was unavailable or overlapped cue controls at minimum width");
    requireLyria(draftButton && draftButton->isEnabled() && !draftButton->getBounds().isEmpty() &&
                     !draftButton->getBounds().intersects(fitButton->getBounds()) &&
                     editor.getLocalBounds().contains(draftButton->getBounds()),
                 "The cue draft save control is unavailable or overlaps the compact editor");
    requireLyria(placeCueButton && placeCueButton->isEnabled() && placeCueButton->isVisible() &&
                     !placeCueButton->getBounds().isEmpty() && !placeCueButton->getBounds().intersects(fitButton->getBounds()) &&
                     !placeCueButton->getBounds().intersects(draftButton->getBounds()) &&
                     editor.getLocalBounds().contains(placeCueButton->getBounds()),
                 "The selected-cue placement control is unavailable or overlaps the compact editor");
    requireLyria(fullFitButton && fullFitButton->isVisible() && fullFitButton->isEnabled() &&
                     !fullFitButton->getBounds().isEmpty() && !fullFitButton->getBounds().intersects(placeCueButton->getBounds()) &&
                     editor.getLocalBounds().contains(fullFitButton->getBounds()),
                 "The full-fit preview is inaccessible or overlaps selected placement");
    requireLyria(legacyOutput && legacyOutput->getSelectedId() == 1 && legacyOutput->getText() == "New track to Master",
                 "Legacy cue review did not default to Master");
    requireLyria(defaultFadeIn && defaultFadeOut && defaultFadeIn->getText() == "Off" && defaultFadeOut->getText() == "Off" &&
                     !defaultFadeIn->getBounds().intersects(defaultFadeOut->getBounds()) &&
                     !defaultFadeIn->getBounds().intersects(legacyOutput->getBounds()) &&
                     editor.getLocalBounds().contains(defaultFadeOut->getBounds()),
                 "The compact editor lost its independent default-off edge controls");
    out->setText("2.4", false);
    fitButton->onClick();
    requireLyria(accepted == 0, "Cue editor accepted overlapping adjacent source windows");
    in->setText(".15", false);
    out->setText(".82", false);
    cues->setSelectedId(2, sendNotificationSync);
    requireLyria(in->getText() == "0.82", "Adjacent cues did not share the edited source frame");
    out->setText("1.55", false);
    cues->setSelectedId(3, sendNotificationSync);
    out->setText("2.32", false);
    mixButton->onClick();
    requireLyria(auditioned == 2 && auditionedFrames == boundaries && auditionedPitch == 12 &&
                     auditionedTrim == -6.f && accepted == 0 &&
                     !fitButton->isEnabled() && !pitch->isEnabled() && !trim->isEnabled() && !draftButton->isEnabled(),
                 "In-mix audition lost the latest source frames, pitch or gain, or allowed an edit while printing");
    editor.placementFinished("Ready");
    fullFitButton->onClick();
    requireLyria(auditioned == -1 && auditionedFrames == boundaries && auditionedPitch == 12 &&
                     auditionedTrim == -6.f && !fullFitButton->isEnabled() && accepted == 0,
                 "Full-fit audition did not request its explicit whole-range preview without placement");
    editor.placementFinished("Ready");
    draftButton->onClick();
    lyria::Take draftSource;
    lyria::CueWarpReview draftReview;
    const auto savedCueDrafts = lyria::cueDrafts(song.folder);
    requireLyria(firstDraft.file.existsAsFile() && savedCueDrafts.size() == 1 &&
                     savedCueDrafts.front().file == firstDraft.file && firstDraft.name == "First lift" &&
                     firstDraft.sourceSHA256 == SHA256(original).toHexString() &&
                     lyria::openCueDraft(song, firstDraft.file, draftSource, draftReview).wasOk() &&
                     draftSource.audio == take.audio && draftReview.boundaries == boundaries &&
                     draftReview.pitchSemitones == 12 && draftReview.clipTrimDb == -6.f &&
                     draftReview.cueOutputId.isEmpty() && draftReview.cueTargetTrackId.isEmpty() &&
                     draftReview.cueEdgeFades.empty() && !draftReview.revision &&
                     song.tracks.empty() && accepted == 0 &&
                     request.path.loadFileAsString() == requestBefore,
                 "Saving or reopening a first-fit draft changed its frame/gain edits, took placement, or touched the request");
    lyria::CueDraft secondDraft;
    draftReview.clipTrimDb = -12.f;
    requireLyria(lyria::saveCueDraft(song, draftSource, draftReview, "Softer lift", secondDraft).wasOk(),
                 "Could not save the quieter first-fit comparison");
    CueMixAudition savedPair;
    std::vector<SavedCueDraftScope> initialScopes;
    requireLyria(prepareSavedCueDraftAudition(song, firstDraft.file, firstDraft.file, savedPair).failed() &&
                     savedCueDraftScopes(song, firstDraft.file, secondDraft.file, initialScopes).wasOk() &&
                     initialScopes.size() == 4 && initialScopes.front().sectionId.isEmpty() &&
                     initialScopes[2].sectionId == "verse" &&
                     prepareSavedCueDraftAudition(song, firstDraft.file, secondDraft.file, savedPair).wasOk() &&
                     savedPair.current.loopStart == 2.25 && savedPair.draft.loopStart == 2.25 &&
                     savedPair.current.loopEnd == 12. && savedPair.draft.loopEnd == 12. &&
                     savedPair.current.tracks.front().clips.front().gain.trimDb == -6.f &&
                     savedPair.draft.tracks.front().clips.front().gain.trimDb == -12.f &&
                     savedPair.current.tracks.front().clips.front().elastic.pitchSemitones == 12. &&
                     savedPair.draft.tracks.front().clips.front().elastic.pitchSemitones == 12. &&
                     savedPair.currentLabel == "First lift (+12 st, -6.0 dB)" &&
                     savedPair.draftLabel == "Softer lift (+12 st, -12.0 dB)" &&
                     song.tracks.empty() && accepted == 0,
                 "Saved first-fit A/B changed the project or lost its common range, pitch or authored levels");
    cues->setSelectedId(2, sendNotificationSync);
    placeCueButton->onClick();
    requireLyria(placedCue == 1 && accepted == 0 && selectedOnly.tracks.size() == 1 &&
                     selectedOnly.tracks.front().clips.size() == 1 && song.tracks.empty() &&
                     !placeCueButton->isEnabled() && !selectedFit.receipt.exists(),
                 "The dedicated placement did not send the selected cue or prepared a live edit before activation");
    const auto& single = selectedOnly.tracks.front().clips.front();
    const auto one = selectedFit.record["cueRanges"];
    const ConductorMap chosenClock(selectedOnly);
    requireLyria(selectedFit.clip < 0 && selectedFit.receipt.getFileName() == "Cue.json" &&
                     int(selectedFit.record["version"]) == 1 && one.size() == 1 && one[0]["sectionId"].toString() == "verse" &&
                     int64(one[0]["firstFrame"]) == boundaries[1] && int64(one[0]["endFrame"]) == boundaries[2] &&
                     single.beat == 5. && single.length == 4.25 && single.elastic.pitchSemitones == 12. &&
                     single.gain.trimDb == -6.f && single.offset == double(boundaries[1]) / rate &&
                     std::abs(elastic::sourceAt(single, single.length, chosenClock) - double(boundaries[2]) / rate) < 1.e-11 &&
                     lyria::fingerprintCueWarpFit(selectedFit).wasOk() && lyria::publishCueWarpFit(selectedFit).wasOk() &&
                     !song.folder.getChildFile(lyria::cueWarpOriginalPath(single.id)).exists() &&
                     lyria::readPlacedTakeSource(song.folder, single, draftSource).wasOk() && draftSource.audio == take.audio,
                 "The selected cue lost its exact frame span, routed warp, trim, or original source receipt");
    editor.placementFinished("Ready");
    fitButton->onClick();
    requireLyria(accepted == 1 && reviewed == boundaries && fittedPitch == auditionedPitch &&
                     fittedTrim == auditionedTrim && !fitButton->isEnabled(),
                 "The fit lost the reviewed source frames, pitch or gain, or allowed duplicate placement");
    editor.placementFinished("Ready");
    requireLyria(fitButton->isEnabled(), "The review was left locked after completion");

    {
        auto routed = song;
        auto bus = makeTrack("group", "Vocal throws", 0);
        auto parent = makeTrack("group", "Dialogue bus", 1);
        auto returns = makeTrack("return", "Plate", 2);
        bus.outputId = parent.id;
        routed.tracks = {bus, parent, returns};
        auto routeEdit = review;
        routeEdit.pitchSemitones = 12;
        routeEdit.clipTrimDb = -6.f;
        routeEdit.boundaries = boundaries;
        auto placed = routed;
        CueMixAudition preview;
        lyria::CueWarpFit model;
        lyria::CueDraft savedRoute;
        TakeExcerptEditor routingEditor(routed, take, routeEdit.source, devices, {}, {}, std::nullopt,
            TakeExcerptEditor::CueTarget{routeEdit, {}, {}, {}, {},
                [&](const auto& draft, const auto& edges, int cue) {
                    return prepareSelectedCueMixAudition(routed, take, draft, edges, cue, preview);
                }, [&](const auto& draft, Component&) {
                    const auto result = lyria::saveCueDraft(routed, take, draft, "Cue to throws", savedRoute);
                    if (result.failed()) throw std::runtime_error(result.getErrorMessage().toStdString());
                }, [&](const auto& draft, const auto& edges, int cue) {
                    return lyria::fitSectionCue(placed, take, draft, edges, cue, model);
                }});
        routingEditor.setSize(630, 340);
        ComboBox *output = nullptr, *fadeIn = nullptr, *fadeOut = nullptr, *sections = nullptr;
        ui::Button *hear = nullptr, *place = nullptr, *save = nullptr;
        for (auto* child : routingEditor.getChildren())
        {
            if (child->getTitle() == "Destination for the selected cue") output = dynamic_cast<ComboBox*>(child);
            if (child->getTitle() == "Fade in for the selected cue") fadeIn = dynamic_cast<ComboBox*>(child);
            if (child->getTitle() == "Fade out for the selected cue") fadeOut = dynamic_cast<ComboBox*>(child);
            if (child->getTitle() == "Section to review") sections = dynamic_cast<ComboBox*>(child);
            if (child->getTitle() == "Audition selected draft cue in mix") hear = dynamic_cast<ui::Button*>(child);
            if (child->getTitle() == "Place this reviewed cue at its selected destination") place = dynamic_cast<ui::Button*>(child);
            if (child->getTitle() == "Save section cue draft") save = dynamic_cast<ui::Button*>(child);
        }
        requireLyria(output && fadeIn && fadeOut && sections && hear && place && save && output->getNumItems() == 3 &&
                         output->getItemText(1) == "New track to " + bus.name &&
                         routingEditor.getLocalBounds().contains(output->getBounds()),
                     "Cue output omitted a group, exposed an FX return or was outside the compact editor");
        output->setSelectedId(2, dontSendNotification);
        fadeIn->setSelectedId(2, dontSendNotification);
        sections->setSelectedId(2, sendNotificationSync);
        requireLyria(fadeIn->getSelectedId() == 1 && fadeOut->getSelectedId() == 1,
                     "The neighboring cue inherited the prior cue's fade");
        fadeIn->setSelectedId(4, dontSendNotification);
        fadeOut->setSelectedId(5, dontSendNotification);
        sections->setSelectedId(1, sendNotificationSync);
        requireLyria(fadeIn->getText() == "5 ms" && fadeOut->getText() == "Off",
                     "Switching review cues lost their independent edge settings");
        sections->setSelectedId(2, sendNotificationSync);
        hear->onClick();
        requireLyria(!output->isEnabled() && preview.current.tracks.size() == 3 && preview.draft.tracks.size() == 4 &&
                         !fadeIn->isEnabled() && preview.draft.tracks.back().outputId == bus.id,
                     "In mix ignored the chosen group or allowed changing the route during its print");
        routingEditor.placementFinished("Ready");
        place->onClick();
        requireLyria(placed.tracks.size() == 4 && placed.tracks.back().clips.size() == 1,
                     "Placing the reviewed cue did not create one output track and clip");
        const auto& faded = placed.tracks.back().clips.front();
        const auto& sounded = preview.draft.tracks.back().clips.front();
        const ConductorMap fadeClock(routed);
        const auto fadeInRange = clipGain::fadeRange(faded, true, fadeClock);
        const auto fadeOutRange = clipGain::fadeRange(faded, false, fadeClock);
        requireLyria(placed.tracks.size() == 4 && placed.tracks.back().outputId == bus.id &&
                         model.record["cueOutputId"].toString() == bus.id &&
                         int(model.record["edgeFadesMs"][0]) == 40 && int(model.record["edgeFadesMs"][1]) == 100 &&
                         faded.gain == sounded.gain && faded.gain.fadeIn.timeline && faded.gain.fadeOut.timeline &&
                         faded.beat == 5. && faded.length == 4.25 && faded.offset == double(boundaries[1]) / rate &&
                         std::abs(fadeClock.secondsBetween(faded.beat, faded.beat + fadeInRange.getEnd()) - .04) < 1.e-10 &&
                         std::abs(fadeClock.secondsBetween(faded.beat + fadeOutRange.getStart(), faded.beat + faded.length) - .1) < 1.e-10 &&
                         preview.draft.tracks.back().outputId == placed.tracks.back().outputId &&
                         routed.tracks.size() == 3 && !model.receipt.exists(),
                     "Place this cue did not use the exact preview route");
        routingEditor.placementFinished("Ready");
        save->onClick();
        lyria::Take routeTake;
        lyria::CueWarpReview resumed;
        requireLyria(savedRoute.file.existsAsFile() &&
                         lyria::openCueDraft(routed, savedRoute.file, routeTake, resumed).wasOk() &&
                         resumed.cueOutputId == bus.id && resumed.boundaries == boundaries &&
                         resumed.cueEdgeFades.size() == 3 && resumed.cueEdgeFades[0].inMs == 5 &&
                         resumed.cueEdgeFades[1].inMs == 40 && resumed.cueEdgeFades[1].outMs == 100 &&
                         resumed.cueEdgeFades[2].inMs == 0 && resumed.cueEdgeFades[2].outMs == 0,
                     "Saved cue draft lost its group, native frames or independent edge settings");
        auto wholeFit = routed;
        requireLyria(lyria::fitSectionCues(wholeFit, routeTake, resumed, resumed.boundaries, model).wasOk() &&
                         wholeFit.tracks.back().outputId.isEmpty() &&
                         wholeFit.tracks.back().clips.front().gain.fadeIn == ClipFade{} &&
                         wholeFit.tracks.back().clips.front().gain.fadeOut == ClipFade{},
                     "Selected-cue routing or fades changed the whole fit");
        auto shortCue = routed;
        shortCue.sections[1].beat = 2.45;
        lyria::CueWarpReview shortReview;
        requireLyria(lyria::reviewSectionCues(shortCue, take, shortReview).wasOk(), "Could not review the short edge fixture");
        shortReview.cueEdgeFades.resize(3);
        shortReview.cueEdgeFades[0] = {100, 100};
        requireLyria(lyria::fitSectionCue(shortCue, take, shortReview, shortReview.boundaries, 0, model).wasOk(),
                     "Could not place a cue whose requested fades were longer than its edges");
        const auto& briefClip = shortCue.tracks.back().clips.front();
        const ConductorMap shortClock(shortCue);
        const double quarter = shortClock.secondsBetween(briefClip.beat, briefClip.beat + briefClip.length) * .25;
        requireLyria(quarter < .1 &&
                         std::abs(shortClock.secondsBetween(briefClip.beat, briefClip.beat + briefClip.gain.fadeIn.end) - quarter) < 1.e-10 &&
                         std::abs(shortClock.secondsBetween(briefClip.beat + briefClip.gain.fadeOut.start,
                                                            briefClip.beat + briefClip.length) - quarter) < 1.e-10 &&
                         briefClip.gain.fadeIn.end < briefClip.gain.fadeOut.start,
                     "Short cue fades overlapped or exceeded a quarter of the cue each");
        auto missing = routed;
        missing.tracks.erase(missing.tracks.begin());
        requireLyria(lyria::openCueDraft(missing, savedRoute.file, routeTake, resumed).wasOk() &&
                         resumed.cueOutputId == bus.id &&
                         prepareSelectedCueMixAudition(missing, routeTake, resumed, resumed.boundaries, 0, preview).failed() &&
                         lyria::fitSectionCue(missing, routeTake, resumed, resumed.boundaries, 0, model).failed() &&
                         missing.tracks.size() == 2,
                     "A deleted group silently redirected the cue or prevented recovering the saved draft");
        auto cycle = routed;
        cycle.tracks[1].outputId = bus.id;
        requireLyria(lyria::fitSectionCue(cycle, routeTake, resumed, resumed.boundaries, 0, model).failed() &&
                         cycle.tracks.size() == 3,
                     "Selected-cue routing admitted a cyclic mixer graph");
        resumed.cueOutputId = returns.id;
        requireLyria(lyria::fitSectionCue(routed, routeTake, resumed, resumed.boundaries, 0, model).failed() &&
                         routed.tracks.size() == 3,
                     "Selected-cue primary output incorrectly accepted an FX return");
    }

    {
        auto destination = song;
        auto audio = makeTrack("audio", "Vocal texture", 0);
        const auto group = makeTrack("group", "Texture bus", 1);
        audio.outputId = group.id;
        audio.inserts.push_back({"compressor"});
        audio.automation = {{0., .76f}, {9., .58f}};
        Clip existing;
        existing.name = "Existing audio";
        existing.file = take.audio.getRelativePathFrom(song.folder).replaceCharacter('\\','/');
        existing.beat = 5.;
        existing.length = 4.;
        audio.clips.push_back(existing);
        destination.tracks = {audio, group, makeTrack("midi", "Keys", 2), makeTrack("return", "Space", 3)};
        auto edits = review;
        edits.boundaries = boundaries;
        edits.pitchSemitones = 7;
        edits.clipTrimDb = -8.f;
        edits.cueEdgeFades = {{}, {15, 40}, {}};
        auto proposal = destination;
        CueMixAudition mixed;
        lyria::CueWarpFit layered;
        lyria::CueDraft saved;
        TakeExcerptEditor targetEditor(destination, take, edits.source, devices, {}, {}, std::nullopt,
            TakeExcerptEditor::CueTarget{edits, {}, {}, {}, {},
                [&](const auto& choice, const auto& edges, int cue) {
                    return prepareSelectedCueMixAudition(destination, take, choice, edges, cue, mixed);
                }, [&](const auto& choice, Component&) {
                    const auto result = lyria::saveCueDraft(destination, take, choice, "Keep the texture rack", saved);
                    if (result.failed()) throw std::runtime_error(result.getErrorMessage().toStdString());
                }, [&](const auto& choice, const auto& edges, int cue) {
                    return lyria::fitSectionCue(proposal, take, choice, edges, cue, layered);
                }});
        ComboBox *target = nullptr, *sections = nullptr;
        ui::Button *hear = nullptr, *place = nullptr, *save = nullptr;
        for (auto* child : targetEditor.getChildren())
        {
            if (child->getTitle() == "Destination for the selected cue") target = dynamic_cast<ComboBox*>(child);
            if (child->getTitle() == "Section to review") sections = dynamic_cast<ComboBox*>(child);
            if (child->getTitle() == "Audition selected draft cue in mix") hear = dynamic_cast<ui::Button*>(child);
            if (child->getTitle() == "Place this reviewed cue at its selected destination") place = dynamic_cast<ui::Button*>(child);
            if (child->getTitle() == "Save section cue draft") save = dynamic_cast<ui::Button*>(child);
        }
        requireLyria(target && sections && hear && place && save && target->getNumItems() == 3 &&
                         target->getItemText(2) == "Add to Vocal texture",
                     "Cue destination omitted its live audio strip or offered an incompatible channel");
        target->setSelectedId(3, dontSendNotification);
        sections->setSelectedId(2, sendNotificationSync);
        hear->onClick();
        requireLyria(!target->isEnabled() && mixed.current.tracks.front().clips.size() == 1 &&
                         mixed.draft.tracks.front().clips.size() == 2 &&
                         mixed.current.tracks.size() == mixed.draft.tracks.size(),
                     "Cue preview duplicated the audio strip or replaced its original clip");
        targetEditor.placementFinished("Ready");
        place->onClick();
        requireLyria(layered.appendToTrack && layered.track == 0 && layered.clip == -1 &&
                         proposal.tracks.size() == destination.tracks.size() && proposal.tracks.front().clips.size() == 2 &&
                         layered.record["trackId"].toString() == audio.id && layered.record["cueTargetTrackId"].toString() == audio.id &&
                         !layered.receipt.exists(),
                     "The selected cue did not append one new clip on the chosen strip");
        const auto& landed = proposal.tracks.front();
        const auto& added = landed.clips.back();
        requireLyria(landed.clips.front().id == existing.id && landed.clips.front().file == existing.file &&
                         landed.clips.front().beat == existing.beat && landed.clips.front().length == existing.length &&
                         added.id != existing.id && added.beat == existing.beat && added.length == 4.25 &&
                         added.offset == double(boundaries[1]) / rate && added.elastic.pitchSemitones == 7. &&
                         added.gain.trimDb == -8.f && added.gain.fadeIn.timeline && added.gain.fadeOut.timeline &&
                         added.gain == mixed.draft.tracks.front().clips.back().gain &&
                         landed.outputId == audio.outputId && landed.automation == audio.automation &&
                         landed.inserts.front().instanceId == audio.inserts.front().instanceId,
                     "Existing-track placement lost overlap, effects, automation, source timing, pitch or fade");
        targetEditor.placementFinished("Ready");
        save->onClick();
        lyria::Take resumedTake;
        lyria::CueWarpReview resumed;
        requireLyria(lyria::openCueDraft(destination, saved.file, resumedTake, resumed).wasOk() &&
                         resumed.cueTargetTrackId == audio.id && resumed.cueOutputId.isEmpty() &&
                         resumed.cueEdgeFades[1].inMs == 15,
                     "The named draft lost its existing destination or cue fades");
        auto shortGuide = brief;
        shortGuide.title = "Verse and hook";
        shortGuide.seconds = 2;
        shortGuide.arrangement = {{"verse", "Verse", {}, 0, 1000}, {"hook", "Hook", {}, 1000, 2000}};
        lyria::Take newer;
        lyria::CueWarpReview next;
        requireLyria(lyria::receive(destination.folder, shortGuide, audioResponse(original), newer).wasOk() &&
                         lyria::reviewSectionCues(destination, newer, next).wasOk(),
                     "Could not create a shorter guide with a common cue");
        next.cueTargetTrackId = audio.id;
        next.boundaries = {boundaries[1] + 127, boundaries[2] - 73, boundaries[3]};
        next.cueEdgeFades = {{100, 5}, {}};
        next.pitchSemitones = -3;
        next.clipTrimDb = -4.f;
        lyria::CueDraft second;
        requireLyria(lyria::saveCueDraft(destination, newer, next, "An earlier verse", second).wasOk(),
                     "Could not save a comparison with a second guide");
        std::vector<SavedCueDraftScope> scopes;
        requireLyria(savedCueDraftScopes(destination, saved.file, second.file, scopes).wasOk() &&
                         scopes.size() == 2 && scopes.front().sectionId == "verse" && scopes.front().name == "Verse" &&
                         scopes.back().sectionId == "hook" &&
                         prepareSavedCueDraftAudition(destination, saved.file, second.file, mixed).failed() &&
                         prepareSavedCueDraftAudition(destination, saved.file, second.file, "intro", mixed).failed() &&
                         prepareSavedCueDraftAudition(destination, saved.file, second.file, "verse", mixed).wasOk(),
                     "A/B did not offer only the common named cues of two different guides");
        const auto& layerA = mixed.current.tracks.front().clips.back();
        const auto& layerB = mixed.draft.tracks.front().clips.back();
        requireLyria(mixed.records.size() == 2 && mixed.scopeName == "Verse" &&
                         mixed.current.loopStart == 5. && mixed.draft.loopStart == 5. &&
                         mixed.current.loopEnd == 9.25 && mixed.draft.loopEnd == 9.25 &&
                         layerA.offset == double(boundaries[1]) / rate && layerA.elastic.pitchSemitones == 7. &&
                         layerB.offset == double(next.boundaries[0]) / rate && layerB.elastic.pitchSemitones == -3. &&
                         layerA.gain.trimDb == -8.f && layerB.gain.trimDb == -4.f &&
                         layerA.gain.fadeIn.timeline && layerB.gain.fadeIn.timeline &&
                         layerA.gain.fadeIn.end < layerB.gain.fadeIn.end &&
                         mixed.current.tracks.front().clips.front().id == existing.id &&
                         mixed.draft.tracks.front().clips.front().id == existing.id &&
                         mixed.current.tracks.front().inserts.front().instanceId == audio.inserts.front().instanceId &&
                         mixed.draft.tracks.front().automation == audio.automation &&
                         destination.tracks.front().clips.size() == 1,
                     "One-cue A/B lost its aligned selected spans, distinct saved treatments or common playback path");
        lyria::Take exactTake;
        lyria::CueWarpReview exactReview;
        lyria::CueDraft exactDraft;
        requireLyria(lyria::reopenComparedCueDraft(destination, second.file, mixed.draftRecordSHA256[1], "verse",
                                                  exactTake, exactReview, exactDraft).wasOk() &&
                         exactTake.audio == newer.audio && exactReview.boundaries == next.boundaries &&
                         exactReview.cueTargetTrackId == audio.id && exactReview.pitchSemitones == -3 &&
                         exactReview.clipTrimDb == -4.f && exactReview.cueEdgeFades[0].inMs == 100 &&
                         exactReview.cueEdgeFades[0].outMs == 5 && exactDraft.name == "An earlier verse",
                     "Handoff reopened different saved cue settings");
        lyria::Take aTake;
        lyria::CueWarpReview aReview;
        lyria::CueDraft aDraft;
        requireLyria(lyria::reopenComparedCueDraft(destination, saved.file, mixed.draftRecordSHA256[0], "verse",
                                                  aTake, aReview, aDraft).wasOk() && aTake.audio == take.audio &&
                         aReview.pitchSemitones == 7 && aReview.clipTrimDb == -8.f && aReview.cueEdgeFades[1].inMs == 15 &&
                         lyria::reopenComparedCueDraft(destination, second.file, mixed.draftRecordSHA256[0], "verse",
                                                     exactTake, exactReview, exactDraft).failed(),
                     "The comparison could hand off the wrong side or omit its saved settings");
        int landingCue = -1;
        lyria::CueWarpReview landingSettings;
        TakeExcerptEditor::CueTarget landing{aReview};
        landing.initialSectionId = "verse";
        landing.placeCue = [&](const auto& settings, const auto&, int index) {
            landingCue = index;
            landingSettings = settings;
            return Result::ok();
        };
        TakeExcerptEditor landedEditor(destination, aTake, aReview.source, devices, {}, {}, std::nullopt, std::move(landing));
        ComboBox *landedCue = nullptr, *landedFade = nullptr, *landedOutput = nullptr;
        ui::Button* landedPlace = nullptr;
        for (auto* child : landedEditor.getChildren())
        {
            if (child->getTitle() == "Section to review") landedCue = dynamic_cast<ComboBox*>(child);
            if (child->getTitle() == "Fade in for the selected cue") landedFade = dynamic_cast<ComboBox*>(child);
            if (child->getTitle() == "Destination for the selected cue") landedOutput = dynamic_cast<ComboBox*>(child);
            if (child->getTitle() == "Place this reviewed cue at its selected destination")
                landedPlace = dynamic_cast<ui::Button*>(child);
        }
        requireLyria(landedCue && landedCue->getSelectedId() == 2 && landedFade && landedFade->getText() == "15 ms" &&
                         landedOutput && landedOutput->getText() == "Add to Vocal texture" && landedPlace && landingCue < 0,
                     "Handoff did not open the compared cue or began placing before an explicit action");
        landedPlace->onClick();
        requireLyria(landingCue == 1 && landingSettings.boundaries == boundaries &&
                         landingSettings.cueTargetTrackId == audio.id && destination.tracks.front().clips.size() == 1,
                     "The explicit place action lost the compared native cue or changed the live fixture");
        MemoryBlock savedRecord;
        requireLyria(second.file.loadFileAsData(savedRecord) && second.file.appendText("\n ") &&
                         lyria::reopenComparedCueDraft(destination, second.file, mixed.draftRecordSHA256[1], "verse",
                                                     exactTake, exactReview, exactDraft).failed() &&
                         second.file.replaceWithData(savedRecord.getData(), savedRecord.getSize()) &&
                         lyria::reopenComparedCueDraft(destination, second.file, mixed.draftRecordSHA256[1], "verse",
                                                     exactTake, exactReview, exactDraft).wasOk(),
                     "Handoff did not require the exact rendered draft record bytes");
        next.cueTargetTrackId.clear();
        next.cueOutputId = group.id;
        lyria::CueDraft rerouted;
        requireLyria(lyria::saveCueDraft(destination, newer, next, "Verse via group", rerouted).wasOk() &&
                         savedCueDraftScopes(destination, saved.file, rerouted.file, scopes).failed() &&
                         prepareSavedCueDraftAudition(destination, saved.file, rerouted.file, "verse", mixed).failed(),
                     "One-cue A/B accepted two different output paths");
        auto otherWhole = resumed;
        otherWhole.cueTargetTrackId.clear();
        otherWhole.cueOutputId = group.id;
        lyria::CueDraft fullScope;
        requireLyria(lyria::saveCueDraft(destination, resumedTake, otherWhole, "Whole via group", fullScope).wasOk() &&
                         savedCueDraftScopes(destination, saved.file, fullScope.file, scopes).wasOk() &&
                         scopes.size() == 1 && scopes.front().sectionId.isEmpty() &&
                         prepareSavedCueDraftAudition(destination, saved.file, fullScope.file, mixed).wasOk(),
                     "Different selected-cue routes blocked the existing full-fit comparison");
        requireLyria(lyria::reopenComparedCueDraft(destination, fullScope.file, mixed.draftRecordSHA256[1], {},
                                                  exactTake, exactReview, exactDraft).wasOk() &&
                         exactReview.cueOutputId == group.id && exactReview.sections.size() == 3,
                     "Entire-fit A/B did not hand off the complete saved review");
        auto unavailable = destination;
        unavailable.tracks.front().freeze.emplace();
        requireLyria(lyria::fitSectionCue(unavailable, resumedTake, resumed, resumed.boundaries, 1, layered).failed() &&
                         prepareSelectedCueMixAudition(unavailable, resumedTake, resumed, resumed.boundaries, 1, mixed).failed() &&
                         prepareSavedCueDraftAudition(unavailable, saved.file, second.file, "verse", mixed).failed() &&
                         unavailable.tracks.front().clips.size() == 1,
                     "A frozen destination accepted live or preview cue audio");
        unavailable.tracks.erase(unavailable.tracks.begin());
        requireLyria(lyria::openCueDraft(unavailable, saved.file, resumedTake, resumed).wasOk() &&
                         lyria::fitSectionCue(unavailable, resumedTake, resumed, resumed.boundaries, 1, layered).failed() &&
                         prepareSavedCueDraftAudition(unavailable, saved.file, second.file, "verse", mixed).failed() &&
                         unavailable.tracks.size() == 3,
                     "A removed destination redirected the saved cue instead of rejecting placement");
    }

    const auto before = song;
    auto changed = song;
    changed.sections[1].beat = 5.25;
    lyria::CueWarpFit fit;
    requireLyria(lyria::openCueDraft(changed, firstDraft.file, draftSource, draftReview).failed() &&
                     lyria::fitSectionCues(changed, take, review, reviewed, fit).failed() && changed.tracks.empty(),
                 "A stale section boundary changed the arrangement");
    changed = song;
    changed.tempos[2].bpm = 133.;
    requireLyria(lyria::openCueDraft(changed, firstDraft.file, draftSource, draftReview).failed() &&
                     prepareSavedCueDraftAudition(changed, firstDraft.file, secondDraft.file, savedPair).failed() &&
                     lyria::fitSectionCues(changed, take, review, reviewed, fit).failed() && changed.tracks.empty(),
                 "A stale conductor accepted the earlier section review");
    requireLyria(lyria::fitSectionCue(changed, take, review, reviewed, 1, fit).failed() && changed.tracks.empty() &&
                     lyria::fitSectionCue(song, take, review, reviewed, 3, fit).failed() && song.tracks.empty(),
                 "Selected cue placement accepted stale timing or an invalid cue index");
    CueMixAudition localMix;
    requireLyria(prepareCueMixAudition(changed, take, review, reviewed, 1, localMix).failed() &&
                     prepareSelectedCueMixAudition(changed, take, review, reviewed, 1, localMix).failed() &&
                     prepareCueMixAudition(song, take, review, reviewed, -2, localMix).failed() &&
                     prepareSelectedCueMixAudition(song, take, review, reviewed, -1, localMix).failed() && localMix.sources.empty(),
                 "In-mix audition accepted a stale conductor or invalid cue");
    auto transposed = review;
    transposed.pitchSemitones = 25;
    requireLyria(lyria::fitSectionCues(song, take, transposed, reviewed, fit).failed() &&
                     prepareCueMixAudition(song, take, transposed, reviewed, 1, localMix).failed() &&
                     song.tracks.empty() && localMix.sources.empty(),
                 "Cue fit or audition accepted an out-of-range transpose");
    transposed.pitchSemitones = 0;
    transposed.clipTrimDb = 25.f;
    requireLyria(lyria::fitSectionCues(song, take, transposed, reviewed, fit).failed() &&
                     prepareCueMixAudition(song, take, transposed, reviewed, 1, localMix).failed() &&
                     song.tracks.empty() && localMix.sources.empty(),
                 "Cue fit or audition accepted out-of-range clip gain");
    changed = song;
    changed.sections.insert(changed.sections.begin() + 1, {"new", "New break", 3.});
    requireLyria(lyria::reviewSectionCues(changed, take, review).failed(),
                 "A new intervening destination silently reassigned a source cue");
    Engine offline(false);
    {
        auto preview = selectedOnly;
        preview.loopStart = single.beat;
        preview.loopEnd = single.beat + single.length;
        preview.exportTailSeconds = 0.;
        const auto sampleCount = chosenClock.beatToFrame(preview.loopEnd, rate) - chosenClock.beatToFrame(preview.loopStart, rate);
        const auto rendered = temp.getChildFile("Selected verse.wav");
        const auto recalledWave = temp.getChildFile("Selected verse restored.wav");
        const auto auditionedWave = temp.getChildFile("Selected verse audition.wav");
        requireLyria(offline.exportAudio(preview, rendered, -1, true).isEmpty(), "Could not print one selected cue");
        auto listening = review;
        listening.pitchSemitones = 12;
        listening.clipTrimDb = -6.f;
        CueMixAudition exactPreview, wholePreview;
        requireLyria(prepareSelectedCueMixAudition(song, take, listening, reviewed, 1, exactPreview).wasOk() &&
                         exactPreview.current.tracks.empty() && exactPreview.draft.tracks.size() == 1 &&
                         exactPreview.draft.tracks.front().clips.front().beat == single.beat &&
                         exactPreview.draft.tracks.front().clips.front().length == single.length &&
                         exactPreview.draft.tracks.front().clips.front().gain == single.gain &&
                         exactPreview.current.loopStart == 5. && exactPreview.current.loopEnd == 9.25 &&
                         exactPreview.draft.loopStart == 5. && exactPreview.draft.loopEnd == 9.25 &&
                         exactPreview.draftLabel.contains("New cue - Verse") &&
                         !song.folder.getChildFile(lyria::cueWarpSinglePath(exactPreview.draft.tracks.front().clips.front().id)).exists() &&
                         offline.exportAudio(exactPreview.draft, auditionedWave, -1, true).isEmpty() &&
                         SHA256(rendered) == SHA256(auditionedWave) &&
                         prepareCueMixAudition(song, take, listening, reviewed, -1, wholePreview).wasOk() &&
                         wholePreview.draft.tracks.front().clips.front().beat == 2.25 &&
                         wholePreview.draft.tracks.front().clips.front().length == 9.75 &&
                         wholePreview.draft.loopStart == 2.25 && wholePreview.draft.loopEnd == 12.,
                     "Exact cue preview diverged from the placement render or lost distinct full-fit audition");
        AudioFormatManager formats;
        formats.registerBasicFormats();
        std::unique_ptr<AudioFormatReader> reader(formats.createReaderFor(rendered));
        AudioBuffer<float> middle(2, 8192);
        requireLyria(reader && reader->lengthInSamples == sampleCount &&
                         reader->read(&middle, 0, middle.getNumSamples(), sampleCount / 2, true, true),
                     "A single fitted cue had the wrong destination sample count");
        int up = 0;
        for (int i = 1; i < middle.getNumSamples(); ++i)
            if (middle.getSample(0, i - 1) <= 0.f && middle.getSample(0, i) > 0.f) ++up;
        requireLyria(middle.getRMSLevel(0, 0, middle.getNumSamples()) > .035f &&
                         std::abs(double(up * rate) / middle.getNumSamples() - 2. * pitches[1]) < 20.,
                     "The standalone cue printed the wrong original phrase or lost its transpose");
        const auto archive = temp.getChildFile("Selected verse.undercutpack"), root = temp.getChildFile("Selected verse restored");
        File manifest;
        Session recovered;
        requireLyria(projectTransfer::pack(preview, {}, archive, false).wasOk() &&
                         projectTransfer::unpack(archive, root, manifest).wasOk() && loadSession(manifest, recovered).wasOk() &&
                         recovered.tracks.size() == 1 && recovered.tracks.front().clips.size() == 1 &&
                         offline.exportAudio(recovered, recalledWave, -1, true).isEmpty() && SHA256(recalledWave) == SHA256(rendered) &&
                         SHA256(root.getChildFile(lyria::cueWarpSinglePath(single.id))) == SHA256(selectedFit.receipt) &&
                         lyria::readPlacedTakeSource(root, recovered.tracks.front().clips.front(), draftSource).wasOk() &&
                         SHA256(draftSource.audio) == SHA256(take.audio),
                     "Working transfer changed an isolated cue's native source, receipt or playback");

        auto live = selectedOnly;
        auto bus = makeTrack("group", "Review group", 1);
        live.tracks.front().outputId = bus.id;
        live.tracks.front().inserts.push_back({"compressor"});
        live.tracks.front().automation = {{0., .72f}, {8., .49f}};
        auto neighbour = single;
        neighbour.id = Uuid().toString();
        neighbour.beat = 10.;
        live.tracks.front().clips.push_back(neighbour);
        live.tracks.push_back(bus);
        const auto trackId = live.tracks.front().id;
        const auto originalReceipt = SHA256(selectedFit.receipt);
        lyria::Take active;
        lyria::CueWarpReview attached;
        requireLyria(lyria::reopenSectionCues(live, trackId, single.id, active, attached).wasOk() &&
                         attached.replaceSingleCue && attached.sections.size() == 1 &&
                         attached.sections.front().id == "verse" &&
                         attached.boundaries == std::vector<int64>{boundaries[1], boundaries[2]},
                     "The placed single cue could not reopen its exact source and section");
        auto alternateBrief = brief;
        alternateBrief.title = "Another verse";
        alternateBrief.seconds = 2;
        alternateBrief.arrangement = {{"verse", "Verse", {}, 0, 1000}, {"hook", "Hook", {}, 1000, 2000}};
        lyria::Take alternate;
        lyria::CueWarpReview replacement;
        requireLyria(lyria::receive(live.folder, alternateBrief, audioResponse(original), alternate).wasOk() &&
                         lyria::matchesCueVariant(attached, alternate) &&
                         lyria::reviewCueVariant(live, attached, alternate, replacement).wasOk() &&
                         replacement.sections.size() == 1 && replacement.replaceSingleCue &&
                         replacement.boundaries == std::vector<int64>{0, rate},
                     "A take with the named cue could not be reviewed independently of its other sections");
        replacement.boundaries = {boundaries[1] + 137, boundaries[2] - 215};
        replacement.pitchSemitones = 5;
        replacement.clipTrimDb = -9.f;
        replacement.cueEdgeFades = {{15, 40}};
        CueMixAudition inMix;
        auto placed = live;
        lyria::CueWarpFit replaced;
        int replacedActions = 0;
        TakeExcerptEditor::CueTarget target{replacement, [&](const auto& draft, const auto& edges) {
            ++replacedActions;
            return lyria::fitSectionCue(placed, alternate, draft, edges, 0, replaced);
        }, {}, {}, {}, [&](const auto& draft, const auto& edges, int cue) {
            return prepareSelectedCueMixAudition(live, alternate, draft, edges, cue, inMix);
        }};
        lyria::CueDraft parkedB;
        auto parked = Result::fail("Save draft was not invoked.");
        target.saveDraft = [&](const auto& draft, Component&) {
            parked = lyria::saveCueDraft(live, alternate, draft, "Late verse with a short tail", parkedB);
        };
        TakeExcerptEditor replacementEditor(live, alternate, replacement.source, devices, {}, {}, std::nullopt, std::move(target));
        ui::Button *listen = nullptr, *replaceButton = nullptr, *saveDraftButton = nullptr;
        ComboBox *outputChoice = nullptr, *fadeChoice = nullptr;
        for (auto* child : replacementEditor.getChildren())
        {
            if (child->getTitle() == "Audition selected draft cue in mix") listen = dynamic_cast<ui::Button*>(child);
            if (child->getTitle() == "Replace the placed cue with the reviewed audio") replaceButton = dynamic_cast<ui::Button*>(child);
            if (child->getTitle() == "Save section cue draft") saveDraftButton = dynamic_cast<ui::Button*>(child);
            if (child->getTitle() == "Destination for the selected cue") outputChoice = dynamic_cast<ComboBox*>(child);
            if (child->getTitle() == "Fade in for the selected cue") fadeChoice = dynamic_cast<ComboBox*>(child);
        }
        requireLyria(listen && replaceButton && saveDraftButton && !outputChoice && fadeChoice && fadeChoice->getText() == "15 ms",
                     "Pinned single-cue review exposed a placement route or lost its authored fades");
        saveDraftButton->onClick();
        if (parked.failed()) throw std::runtime_error(("Save replacement draft: " + parked.getErrorMessage()).toStdString());
        requireLyria(replacedActions == 0 && parkedB.baselineReceipt == lyria::cueWarpSinglePath(single.id) &&
                         int(JSON::parse(parkedB.file)["version"]) == 2 && SHA256(selectedFit.receipt) == originalReceipt,
                     "Saving the replacement draft placed it or changed the original receipt");
        lyria::CueDraft parkedA;
        if (auto result = lyria::saveCueDraft(live, active, attached, "Current verse", parkedA); result.failed())
            throw std::runtime_error(("Save current cue draft: " + result.getErrorMessage()).toStdString());
        std::vector<SavedCueDraftScope> parkedScopes;
        CueMixAudition parkedPair;
        requireLyria(savedCueDraftScopes(live, parkedA.file, parkedB.file, parkedScopes).wasOk() &&
                         parkedScopes.size() == 1 && parkedScopes.front().sectionId == "verse" &&
                         prepareSavedCueDraftAudition(live, parkedA.file, parkedB.file, parkedPair).failed(),
                     "Saved replacements exposed a whole-fit scope instead of the placed cue");
        if (auto r = prepareSavedCueDraftAudition(live, parkedA.file, parkedB.file, "verse", parkedPair); r.failed())
            throw std::runtime_error(("Compare saved replacement drafts: " + r.getErrorMessage()).toStdString());
        requireLyria(parkedPair.replacementDrafts && parkedPair.current.tracks.front().clips.front().id == single.id &&
                         parkedPair.draft.tracks.front().clips.front().id == single.id &&
                         parkedPair.draft.tracks.front().automation == live.tracks.front().automation &&
                         parkedPair.draft.tracks.front().inserts.front().instanceId == live.tracks.front().inserts.front().instanceId,
                     "Saved replacement drafts rendered through a new track or lost the current channel path");
        const auto parkedArchive = temp.getChildFile("Unapplied verse options.undercutpack");
        const auto parkedRoot = temp.getChildFile("Unapplied verse options");
        CueMixAudition recoveredPair;
        File parkedManifest;
        Session parkedSession;
        requireLyria(projectTransfer::pack(live, {}, parkedArchive, false).wasOk() &&
                         projectTransfer::unpack(parkedArchive, parkedRoot, parkedManifest).wasOk() &&
                         loadSession(parkedManifest, parkedSession).wasOk(),
                     "Working transfer did not preserve the unapplied replacements");
        const auto draftAFile = parkedRoot.getChildFile(parkedA.file.getRelativePathFrom(live.folder));
        const auto draftBFile = parkedRoot.getChildFile(parkedB.file.getRelativePathFrom(live.folder));
        if (auto r = prepareSavedCueDraftAudition(parkedSession, draftAFile, draftBFile, "verse", recoveredPair); r.failed())
            throw std::runtime_error(("Compare restored replacement drafts: " + r.getErrorMessage()).toStdString());
        lyria::CueDraft recoveredDraft;
        lyria::Take recoveredTake;
        lyria::CueWarpReview recoveredReview;
        requireLyria(lyria::reopenComparedCueDraft(parkedSession, draftBFile, recoveredPair.draftRecordSHA256[1], "verse",
                                                  recoveredTake, recoveredReview, recoveredDraft).wasOk() &&
                         recoveredReview.replaceSingleCue && recoveredReview.revision->trackId == trackId &&
                         recoveredReview.revision->clipId == single.id && recoveredReview.boundaries == replacement.boundaries &&
                         recoveredReview.pitchSemitones == 5 && recoveredReview.clipTrimDb == -9.f &&
                         recoveredReview.cueEdgeFades[0].inMs == 15 && recoveredReview.cueEdgeFades[0].outMs == 40 &&
                         SHA256(recoveredTake.audio) == SHA256(alternate.audio) &&
                         SHA256(recoveredReview.revision->receipt) == originalReceipt &&
                         parkedSession.tracks.front().clips.front().file == single.file,
                     "Closing, transferring and reviewing B changed the pending edit or placed it");
        listen->onClick();
        requireLyria(replacedActions == 0 && inMix.current.tracks.size() == live.tracks.size() &&
                         inMix.draft.tracks.front().clips.size() == 2 && inMix.draftLabel.contains("Replacement - Verse") &&
                         inMix.current.tracks.front().clips.front().file == single.file &&
                         inMix.draft.tracks.front().clips.front().id == single.id && inMix.replacement,
                     "In mix committed or layered a replacement instead of comparing the existing clip");
        lyria::Take comparedTake;
        lyria::CueWarpReview comparedReview;
        requireLyria(lyria::reopenCueReplacementChoice(live, *inMix.replacement, comparedTake, comparedReview).wasOk() &&
                         comparedTake.audio == alternate.audio && comparedTake.requestId == alternate.requestId &&
                         comparedReview.replaceSingleCue && comparedReview.revision->clipId == single.id &&
                         comparedReview.revision->trackId == trackId && comparedReview.boundaries == replacement.boundaries &&
                         comparedReview.pitchSemitones == 5 && comparedReview.clipTrimDb == -9.f &&
                         comparedReview.cueEdgeFades[0].inMs == 15 && comparedReview.cueEdgeFades[0].outMs == 40 &&
                         selectedFit.receipt.getParentDirectory().findChildFiles(
                             File::findFiles, false, "Cue-Revision-*.json").isEmpty(),
                     "The B handoff did not return the exact editable replacement without committing it");
        auto rerouted = live;
        rerouted.tracks.front().outputId.clear();
        requireLyria(sameCueMixRouting(inMix.current, live) && !sameCueMixRouting(inMix.current, rerouted),
                     "The comparison failed to detect a changed route");
        rerouted = live;
        rerouted.tracks.front().inserts.front().state = "different rack state";
        requireLyria(!sameCueMixRouting(inMix.current, rerouted), "The comparison accepted a changed rack state");
        auto withSend = live;
        auto returns = makeTrack("return", "Side room", 2);
        withSend.tracks.front().sends.push_back({returns.id, .25f});
        withSend.tracks.push_back(returns);
        rerouted = withSend;
        rerouted.tracks.front().sends.front().balance = -.5f;
        requireLyria(!sameCueMixRouting(withSend, rerouted), "The comparison accepted a changed send balance");
        rerouted = withSend;
        rerouted.tracks.front().sends.front().balanceAutomation = {{0., .75f}};
        requireLyria(!sameCueMixRouting(withSend, rerouted), "The comparison accepted changed send balance automation");
        auto reopenedMix = live;
        lyria::CueWarpFit reopenedPlan;
        requireLyria(lyria::fitSectionCue(reopenedMix, comparedTake, comparedReview, comparedReview.boundaries, 0,
                                          reopenedPlan).wasOk() &&
                         reopenedMix.tracks.front().clips.front().gain == inMix.draft.tracks.front().clips.front().gain &&
                         JSON::toString(elastic::encode(reopenedMix.tracks.front().clips.front())) ==
                             JSON::toString(elastic::encode(inMix.draft.tracks.front().clips.front())) &&
                         !reopenedPlan.receipt.exists(),
                     "Reopened B did not plan the same warp and gain through the original clip");
        replacementEditor.placementFinished("Ready");
        replaceButton->onClick();
        requireLyria(replacedActions == 1 && replaced.track == 0 && replaced.clip == 0 &&
                         !replaced.appendToTrack && !replaced.receipt.exists() &&
                         lyria::isSingleCueRevisionName(replaced.receipt.getFileName()) &&
                         replaced.record["parentReceipt"].toString() == "Cue.json",
                     "Replacement did not plan an immutable in-place revision");
        const auto& result = placed.tracks.front().clips.front();
        requireLyria(result.id == single.id && result.file != single.file && result.beat == single.beat &&
                         result.length == single.length && result.elastic.pitchSemitones == 5. && result.gain.trimDb == -9.f &&
                         result.gain.fadeIn.timeline && result.gain.fadeOut.timeline &&
                         result.gain == inMix.draft.tracks.front().clips.front().gain &&
                         placed.tracks.front().clips.back().id == neighbour.id &&
                         placed.tracks.front().outputId == bus.id &&
                         placed.tracks.front().automation == live.tracks.front().automation &&
                         placed.tracks.front().inserts.front().instanceId == live.tracks.front().inserts.front().instanceId,
                     "Replacement changed clip identity, scope, track path, overlapping audio or reviewed edits");
        for (const auto& operation : {lyria::fingerprintCueWarpFit(replaced), lyria::publishCueWarpFit(replaced)})
            if (operation.failed()) throw std::runtime_error(operation.getErrorMessage().toStdString());
        requireLyria(SHA256(selectedFit.receipt) == originalReceipt, "Replacement overwrote the original cue receipt");
        if (auto r = lyria::reopenSectionCues(placed, trackId, single.id, active, attached); r.failed())
            throw std::runtime_error(("Replaced cue recall. " + r.getErrorMessage()).toStdString());
        requireLyria(attached.revision->receipt == replaced.receipt && active.audio == alternate.audio,
                     "The replaced cue recalled the wrong receipt or audio");
        if (auto r = lyria::reopenSectionCues(live, trackId, single.id, active, attached); r.failed())
            throw std::runtime_error(("Original cue recall. " + r.getErrorMessage()).toStdString());
        requireLyria(attached.revision->receipt == selectedFit.receipt && active.audio == take.audio,
                     "The original cue could not recall its immutable source");
        auto stale = live;
        stale.tracks.front().clips.front().gain.trimDb -= 1.f;
        requireLyria(lyria::fitSectionCue(stale, alternate, replacement, replacement.boundaries, 0, replaced).failed(),
                     "Replacement accepted a changed live baseline");
        stale = live;
        stale.tracks.front().freeze.emplace();
        requireLyria(prepareSelectedCueMixAudition(stale, alternate, replacement, replacement.boundaries, 0, inMix).failed(),
                     "Replacement preview accepted a frozen destination");
        placed.loopStart = single.beat;
        placed.loopEnd = single.beat + single.length;
        placed.exportTailSeconds = 0.;
        const auto placedPrint = temp.getChildFile("Replacement actually placed.wav");
        const auto comparison = temp.getChildFile("Replacement preview B.wav");
        const auto transferred = temp.getChildFile("Replacement working.undercutpack");
        const auto received = temp.getChildFile("Replacement working restored");
        if (const auto issue = offline.exportAudio(placed, placedPrint, -1, true); issue.isNotEmpty())
            throw std::runtime_error(("Print the applied cue: " + issue).toStdString());
        if (const auto issue = offline.exportAudio(inMix.draft, comparison, -1, true); issue.isNotEmpty())
            throw std::runtime_error(("Print the compared cue: " + issue).toStdString());
        requireLyria(SHA256(placedPrint) == SHA256(comparison), "The applied cue differs from comparison B");
        requireLyria(projectTransfer::pack(placed, {}, transferred, false).wasOk() &&
                         projectTransfer::unpack(transferred, received, manifest).wasOk() &&
                         loadSession(manifest, recovered).wasOk(), "Replacement failed Working transfer");
        if (auto recalled = lyria::reopenSectionCues(recovered, trackId, single.id, active, attached); recalled.failed())
            throw std::runtime_error(("Reopen the replacement after Working transfer: " + recalled.getErrorMessage()).toStdString());
        requireLyria(attached.pitchSemitones == 5 && attached.clipTrimDb == -9.f &&
                         attached.cueEdgeFades[0].inMs == 15 &&
                         SHA256(received.getChildFile(lyria::cueWarpSinglePath(single.id))) == originalReceipt,
                     "Replacement Working archive lost its edits or original receipt");

        auto candidateRecord = alternate.directory.getChildFile("take.json");
        MemoryBlock candidateBytes;
        requireLyria(candidateRecord.loadFileAsData(candidateBytes) && candidateRecord.appendText("\n") &&
                         lyria::reopenCueReplacementChoice(live, *inMix.replacement, comparedTake, comparedReview).failed() &&
                         lyria::openCueDraft(live, parkedB.file, comparedTake, comparedReview).failed() &&
                         candidateRecord.replaceWithData(candidateBytes.getData(), candidateBytes.getSize()),
                     "Changed saved take metadata was accepted after comparison");
        requireLyria(lyria::reopenCueReplacementChoice(placed, *inMix.replacement, comparedTake, comparedReview).failed(),
                     "The B handoff accepted a different live baseline");
        requireLyria(lyria::openCueDraft(placed, parkedB.file, comparedTake, comparedReview).failed(),
                     "The saved replacement opened against a different placed cue revision");
    }
    File scratch;
    {
        transposed.pitchSemitones = auditionedPitch;
        transposed.clipTrimDb = auditionedTrim;
        CueAuditionFiles files(transposed.pitchSemitones, transposed.clipTrimDb);
        if (auto result = prepareCueMixAudition(song, take, transposed, reviewed, 1, localMix); result.failed())
            throw std::runtime_error(result.getErrorMessage().toStdString());
        if (auto result = files.begin(); result.failed())
            throw std::runtime_error(result.getErrorMessage().toStdString());
        requireLyria(localMix.current.tracks.empty() && localMix.draft.tracks.size() == 1 &&
                         localMix.draft.tracks.front().clips.front().elastic.enabled && song.tracks.empty() &&
                         localMix.draft.tracks.front().clips.front().elastic.pitchSemitones == 12. &&
                         localMix.pitchSemitones == 12 && localMix.clipTrimDb == -6.f &&
                         localMix.draft.tracks.front().clips.front().gain.trimDb == -6.f &&
                         files.draft().getFileName().contains("+12 st, -6.0 dB") &&
                         localMix.current.loopStart == 5. && localMix.current.loopEnd == 9.25 &&
                         localMix.current.loopStart == localMix.draft.loopStart && localMix.current.loopEnd == localMix.draft.loopEnd &&
                         localMix.current.renderBits == 32 && localMix.draft.renderBits == 32 &&
                         localMix.current.exportTailSeconds == 0. && localMix.draft.exportTailSeconds == 0.,
                     "The first in-mix audition changed the project or lost the matching cue window");
        scratch = files.current().getParentDirectory();
        reference::Pair audition;
        lyria::CueWarpFit firstTrimmedFit;
        auto independentlyFitted = song;
        requireLyria(lyria::fitSectionCues(independentlyFitted, take, transposed, reviewed, firstTrimmedFit).wasOk() &&
                         float(firstTrimmedFit.record["clipTrimDb"]) == -6.f, "The first fit did not record its cue gain");
        independentlyFitted.loopStart = localMix.draft.loopStart;
        independentlyFitted.loopEnd = localMix.draft.loopEnd;
        independentlyFitted.renderBits = localMix.draft.renderBits;
        independentlyFitted.exportTailSeconds = 0.;
        const auto placedFirst = files.draft().getSiblingFile("First fit placed.wav");
        const auto untrimmed = files.draft().getSiblingFile("First fit at unity.wav");
        auto unity = localMix.draft;
        unity.tracks.front().clips.front().gain.trimDb = 0.f;
        reference::Pair gainCheck;
        requireLyria(offline.exportAudio(localMix.current, files.current(), -1, true).isEmpty() &&
                         offline.exportAudio(localMix.draft, files.draft(), -1, true).isEmpty() &&
                         offline.exportAudio(independentlyFitted, placedFirst, -1, true).isEmpty() &&
                         offline.exportAudio(unity, untrimmed, -1, true).isEmpty() &&
                         reference::analyse(untrimmed, files.draft(), gainCheck, {}, {}, true).wasOk() &&
                         std::abs(gainCheck.sources[1].samplePeak / gainCheck.sources[0].samplePeak -
                                  clipGain::level(-6.)) < 2.e-6 && SHA256(placedFirst) == SHA256(files.draft()) &&
                         reference::analyse(files.current(), files.draft(), audition, {}, {}, true).wasOk() &&
                         audition.sources[0].samplePeak < 1.e-5f && audition.sources[1].samplePeak > .05f &&
                         audition.sources[0].gain == audition.sources[1].gain &&
                         audition.sources[0].samples == audition.sources[1].samples && audition.keepRelativeLevels,
                     "The first cue clip gain, preview-to-fit PCM or shared mix gain was incorrect");
        String playerIssue;
        const auto player = reference::Player::open(audition, 48000., {0., audition.seconds, 0., false}, 1, -12.f, playerIssue);
        requireLyria(player != nullptr, "The Reference player rejected the silent comparison slot");
        requireLyria(reference::analyse(files.current(), files.draft(), audition).failed(),
                     "Level-matched reference comparison accepted an unmatchable silent source");
        AudioFormatManager formats;
        formats.registerBasicFormats();
        std::unique_ptr<AudioFormatReader> auditionReader(formats.createReaderFor(files.draft()));
        AudioBuffer<float> tone(2, rate / 5);
        requireLyria(auditionReader && auditionReader->read(&tone, 0, tone.getNumSamples(), rate / 2, true, true),
                     "Could not read the transposed in-mix cue print");
        int crossings = 0;
        for (int n = 1; n < tone.getNumSamples(); ++n)
            if (tone.getSample(0, n - 1) < 0.f && tone.getSample(0, n) >= 0.f) ++crossings;
        requireLyria(std::abs(5. * crossings - 2. * pitches[1]) < 20.,
                     "The actual in-mix print did not transpose the cue by an octave");
    }
    requireLyria(!scratch.exists() && !song.folder.getChildFile("Comparisons").exists() &&
                     request.path.loadFileAsString() == requestBefore &&
                     !song.folder.getChildFile(lyria::cueWarpOriginalPath(localMix.draft.tracks.front().clips.front().id)).exists(),
                 "A temporary in-mix audition left a print, comparison, or changed a source receipt");

    auto withBed = song;
    auto bed = makeTrack("audio", "Soloed fixture bed", 0);
    bed.gain = .24f;
    bed.solo = true;
    auto bedClip = localMix.draft.tracks.front().clips.front();
    bedClip.id = Uuid().toString();
    bed.clips.push_back(std::move(bedClip));
    withBed.tracks.push_back(std::move(bed));
    requireLyria(prepareCueMixAudition(withBed, take, review, reviewed, 1, localMix).wasOk() &&
                     localMix.current.tracks.size() == 1 && localMix.draft.tracks.size() == 2 &&
                     localMix.draft.tracks.front().solo && localMix.draft.tracks.back().solo &&
                     localMix.draft.tracks.front().gain == .24f && withBed.tracks.size() == 1,
                 "The cue was hidden by the soloed bed or the existing mixer selection changed");
    requireLyria(prepareSelectedCueMixAudition(withBed, take, review, reviewed, 1, localMix).wasOk() &&
                     localMix.draft.tracks.front().solo && localMix.draft.tracks.back().solo &&
                     withBed.tracks.size() == 1,
                 "The selected cue was hidden by the soloed bed");
    auto placedSoloCue = withBed;
    auto placedSoloFit = withBed;
    requireLyria(lyria::fitSectionCue(placedSoloCue, take, review, reviewed, 1, fit).wasOk() &&
                     lyria::fitSectionCues(placedSoloFit, take, review, reviewed, fit).wasOk() &&
                     placedSoloCue.tracks.front().solo && placedSoloCue.tracks.back().solo &&
                     placedSoloFit.tracks.front().solo && placedSoloFit.tracks.back().solo,
                 "Manual cue placement changed the audible solo routing used by its preview");
    song.sections[1].name = "Renamed verse";
    if (auto result = lyria::fitSectionCues(song, take, review, reviewed, fit); result.failed())
        throw std::runtime_error(result.getErrorMessage().toStdString());
    requireLyria(fit.track == 0 && song.tracks.size() == 1 && song.tracks[0].clips.size() == 1 && !fit.receipt.exists(),
                 "The cue fit duplicated media, published before placement or created more than one clip");
    const auto& clip = song.tracks.front().clips.front();
    const ConductorMap clock(song);
    requireLyria(clip.beat == 2.25 && clip.length == 9.75 && clip.elastic.enabled && clip.elastic.pitchSemitones == 0. &&
                     clip.file == take.audio.getRelativePathFrom(song.folder).replaceCharacter('\\', '/') &&
                     clip.elastic.markers.size() > boundaries.size(), "The native warp lost current destination or conductor anchors");
    for (size_t i = 0; i < review.sections.size(); ++i)
    {
        const auto span = review.sections[i].beats;
        const auto end = span.getEnd() - clip.beat, start = span.getStart() - clip.beat;
        const auto seconds = clock.secondsBetween(span.getStart(), span.getEnd());
        const auto middle = clock.beatAfterSeconds(span.getStart(), seconds / 2.) - clip.beat;
        requireLyria(std::abs(elastic::sourceAt(clip, start, clock) - double(boundaries[i]) / rate) < 1.e-11 &&
                         std::abs(elastic::sourceAt(clip, end, clock) - double(boundaries[i + 1]) / rate) < 1.e-11 &&
                         std::abs(elastic::sourceAt(clip, middle, clock) - double(boundaries[i] + boundaries[i + 1]) / (2 * rate)) < 1.e-10,
                     "Source frames did not map to the exact cue boundary or preserve elapsed feel inside its tempo ramp");
    }
    requireLyria(lyria::fingerprintCueWarpFit(fit).wasOk() && lyria::publishCueWarpFit(fit).wasOk() &&
                     lyria::publishCueWarpFit(fit).failed(), "Could not publish an immutable clip-linked cue receipt");
    const auto receipt = JSON::parse(fit.receipt);
    requireLyria(receipt["clipId"].toString() == clip.id && receipt["sourceSHA256"].toString() == SHA256(original).toHexString() &&
                     receipt["requestId"].toString() == take.requestId && receipt["cueRanges"][1]["name"].toString() == "Renamed verse",
                 "Cue receipt did not identify the exact original, request or current destination");
    auto manuallyEdited = clip;
    manuallyEdited.name = "Manual synth texture";
    lyria::Take revealed;
    const auto exactReceipt = fit.receipt.loadFileAsString();
    requireLyria(elastic::setPitch(manuallyEdited, 3.).wasOk() && lyria::hasPlacedTakeSource(manuallyEdited) &&
                     lyria::readPlacedTakeSource(song.folder, manuallyEdited, revealed).wasOk() &&
                     revealed.audio == take.audio && revealed.requestId == take.requestId &&
                     fit.receipt.loadFileAsString() == exactReceipt,
                 "Source navigation lost a manually edited cue fit or modified its receipt");
    auto tampered = receipt.clone();
    tampered.getDynamicObject()->setProperty("sourceSHA256", String::repeatedString("0", 64));
    requireLyria(fit.receipt.replaceWithText(JSON::toString(tampered, false, 17)) &&
                     lyria::readPlacedTakeSource(song.folder, manuallyEdited, revealed).failed() &&
                     fit.receipt.replaceWithText(exactReceipt),
                 "Source navigation accepted a mismatched section-fit digest");

    const auto printed = temp.getChildFile("Section cue mix.wav");
    if (auto error = offline.exportAudio(song, printed); error.isNotEmpty()) throw std::runtime_error(error.toStdString());
    {
        auto reader = std::unique_ptr<AudioFormatReader>(WavAudioFormat().createReaderFor(printed.createInputStream().release(), true));
        requireLyria(reader && reader->sampleRate == rate, "Could not decode the section fit PCM");
        const auto origin = clock.beatToFrame(song.songStart, rate);
        const int count = rate / 6;
        AudioBuffer<float> sample(2, count);
        for (size_t i = 0; i < review.sections.size(); ++i)
        {
            const auto window = review.sections[i].beats;
            const int64 start = clock.beatToFrame(window.getStart() + window.getLength() * .5, rate) - origin - count / 2;
            requireLyria(reader->read(&sample, 0, count, start, true, true), "Could not read the cue center");
            int crossings = 0;
            for (int n = 1; n < count; ++n)
                if (sample.getSample(0, n - 1) < 0.f && sample.getSample(0, n) >= 0.f) ++crossings;
            requireLyria(sample.getRMSLevel(0, 0, count) > .025f && std::abs(double(crossings * rate) / count - pitches[i]) < 18.,
                         "An independently fitted cue was silent, out of order or pitch-shifted");
        }
    }
    const auto undone = temp.getChildFile("Section cue undone.wav");
    requireLyria(before.tracks.empty() && offline.exportAudio(before, undone).isEmpty() && SHA256(undone) != SHA256(printed),
                 "The section fit changed the preceding arrangement snapshot");
    const auto package = temp.getChildFile("Section cue fit.undercutpack"), restored = temp.getChildFile("Section cue fit restored");
    File manifest;
    projectMedia::Audit audit;
    requireLyria(saveSession(song).wasOk() && projectMedia::scan(song, audit).wasOk() &&
                     projectTransfer::pack(song, {}, package, false).wasOk() && projectTransfer::unpack(package, restored, manifest).wasOk(),
                 "Could not package the section cue fit and its source");
    Session recalled;
    const auto replay = temp.getChildFile("Section cue recalled.wav");
    const auto restoredReceipt = restored.getChildFile(fit.receipt.getRelativePathFrom(song.folder));
    MemoryBlock retained;
    requireLyria(loadSession(manifest, recalled).wasOk() && offline.exportAudio(recalled, replay).isEmpty() &&
                     SHA256(replay) == SHA256(printed) && SHA256(restoredReceipt) == SHA256(fit.receipt) &&
                     lyria::openCueDraft(recalled, restored.getChildFile(firstDraft.file.getRelativePathFrom(song.folder)),
                                         draftSource, draftReview).wasOk() &&
                     draftReview.boundaries == boundaries && draftReview.pitchSemitones == 12 &&
                     draftReview.clipTrimDb == -6.f && !draftReview.revision &&
                     take.audio.loadFileAsData(retained) && retained == original && request.path.loadFileAsString() == requestBefore,
                 "Recall changed the source bytes, request, section receipt or rendered pitch/placement");

    auto &channel = recalled.tracks.front();
    channel.gain = .61f;
    channel.pan = -.18f;
    channel.inserts.push_back({"compressor"});
    channel.postFx.push_back({"limiter"});
    channel.outputId = "fixture group";
    auto group = makeTrack("group", "Cue return", 1);
    group.id = channel.outputId;
    auto& placed = channel.clips.front();
    placed.name = "Reviewed source performance";
    placed.clipGroupId = "cue grouping fixture";
    placed.gain.trimDb = -2.5f;
    const auto trackId = channel.id, clipId = placed.id;
    const auto rackId = channel.inserts.front().instanceId;
    recalled.tracks.push_back(std::move(group));
    const auto initialReceiptBytes = SHA256(restoredReceipt);
    lyria::Take recalledTake;
    lyria::CueWarpReview revision;
    if (auto result = lyria::reopenSectionCues(recalled, trackId, clipId, recalledTake, revision); result.failed())
        throw std::runtime_error(result.getErrorMessage().toStdString());
    requireLyria(revision.revision && revision.revision->receipt == restoredReceipt && revision.boundaries == reviewed &&
                     revision.pitchSemitones == 0 && revision.clipTrimDb == -2.5f,
                 "The placed clip did not reopen its exact original source review after relocation");
    auto untouched = recalled;
    auto edit = recalled;
    requireLyria(clipGain::setFade(edit.tracks.front().clips.front(), true, 0., .125, FadeLaw::smooth, clock).wasOk() &&
                     lyria::reopenSectionCues(edit, trackId, clipId, recalledTake, revision).failed(),
                 "Refit should protect an existing source-timed fade");
    edit = recalled;
    auto &editedClip = edit.tracks.front().clips.front();
    requireLyria(elastic::setPitch(editedClip, 3.).wasOk() &&
                     lyria::reopenSectionCues(edit, trackId, clipId, recalledTake, revision).failed(),
                 "Refit accepted an independently edited warp");
    edit = recalled;
    edit.songEnd -= .25;
    requireLyria(lyria::reopenSectionCues(edit, trackId, clipId, recalledTake, revision).failed(),
                 "Refit should preserve the clip's outer destination window");
    lyria::CueWarpFit revisedFit;
    auto nextFrames = reviewed;
    nextFrames[1] += 197;
    requireLyria(prepareCueMixAudition(recalled, recalledTake, revision, nextFrames, 1, localMix).wasOk() &&
                     localMix.current.tracks.size() == 2 && localMix.draft.tracks.size() == 2 &&
                     localMix.draft.tracks.front().clips.front().id == clipId &&
                     localMix.draft.tracks.front().gain == .61f && localMix.draft.tracks.front().outputId == "fixture group" &&
                     localMix.draft.tracks.front().inserts.front().instanceId == rackId &&
                     std::abs(elastic::sourceAt(localMix.current.tracks.front().clips.front(), 5. - 2.25, clock) -
                              double(reviewed[1]) / rate) < 1.e-11 &&
                     std::abs(elastic::sourceAt(localMix.draft.tracks.front().clips.front(), 5. - 2.25, clock) -
                              double(nextFrames[1]) / rate) < 1.e-11 && SHA256(restoredReceipt) == initialReceiptBytes,
                 "A temporary revision audition lost the current fit, clip identity, live rack or routing");
    CueWarpPair cuePair, mixPair;
    requireLyria(prepareCueWarpPair(recalled, recalledTake, revision, reviewed, 1, AudioCompContext::track, cuePair).failed(),
                 "Section compare accepted a draft with identical timing, source and pitch");
    {
        auto trimmed = recalled;
        auto trimOnly = revision;
        trimOnly.clipTrimDb = -9.5f;
        lyria::CueWarpFit trimFit;
        requireLyria(prepareCueMixAudition(recalled, recalledTake, trimOnly, reviewed, 1, localMix).wasOk() &&
                         lyria::fitSectionCues(trimmed, recalledTake, trimOnly, reviewed, trimFit).wasOk() &&
                         float(trimFit.record["clipTrimDb"]) == -9.5f &&
                         lyria::isCueWarpRevisionName(trimFit.receipt.getFileName()) &&
                         lyria::fingerprintCueWarpFit(trimFit).wasOk() && lyria::publishCueWarpFit(trimFit).wasOk(),
                     "A gain-only edit failed to plan, preview or publish an immutable revision");
        const auto& quieter = trimmed.tracks.front().clips.front();
        const auto& baseline = recalled.tracks.front().clips.front();
        requireLyria(quieter.beat == baseline.beat && quieter.length == baseline.length &&
                         quieter.file == baseline.file && quieter.id == baseline.id &&
                         JSON::toString(elastic::encode(quieter), true) ==
                             JSON::toString(elastic::encode(baseline), true) &&
                         quieter.gain.trimDb == -9.5f && localMix.draft.tracks.front().clips.front().gain == quieter.gain,
                     "A trim-only revision shifted the clip, pitch, cue geometry or previewed gains");
        lyria::Take trimSource;
        lyria::CueWarpReview openedTrim;
        requireLyria(lyria::reopenSectionCues(trimmed, trackId, clipId, trimSource, openedTrim).wasOk() &&
                         openedTrim.clipTrimDb == -9.5f && openedTrim.revision->receipt == trimFit.receipt,
                     "An exact gain-only revision recalled the wrong receipt");
        auto manual = trimmed;
        requireLyria(clipGain::setTrim(manual.tracks.front().clips.front(), -12.345f).wasOk() &&
                         lyria::fitSectionCues(manual, trimSource, openedTrim, reviewed, trimFit).failed() &&
                         lyria::reopenSectionCues(manual, trackId, clipId, trimSource, openedTrim).wasOk() &&
                         openedTrim.clipTrimDb == -12.345f,
                     "A stale cue revision overwrote an independent manual gain edit");
    }
    revision.pitchSemitones = -5;
    requireLyria(prepareCueMixAudition(recalled, recalledTake, revision, reviewed, 1, localMix).wasOk() &&
                     localMix.current.tracks.front().clips.front().elastic.pitchSemitones == 0. &&
                     localMix.draft.tracks.front().clips.front().elastic.pitchSemitones == -5. &&
                     std::abs(elastic::sourceAt(localMix.draft.tracks.front().clips.front(), 5. - 2.25, clock) -
                              double(reviewed[1]) / rate) < 1.e-11,
                 "Pitch-only in-mix revision was rejected or moved the native cue boundaries");
    requireLyria(prepareCueWarpPair(recalled, recalledTake, revision, nextFrames, 1, AudioCompContext::track, cuePair).wasOk() &&
                     prepareCueWarpPair(recalled, recalledTake, revision, nextFrames, -1, AudioCompContext::mix, mixPair).wasOk(),
                 "Draft comparison could not prepare the transposed fit in both listening contexts");
    const auto previewPrint = recalled.folder.getChildFile("Comparisons/Cue fits/Track - Renamed verse");
    requireLyria(cuePair.beats == Range<double>(5., 9.25) && cuePair.renderTrack == 0 &&
                     mixPair.beats == Range<double>(2.25, 12.) && mixPair.renderTrack == -1 &&
                     cuePair.first.loopStart == cuePair.second.loopStart && cuePair.first.loopEnd == cuePair.second.loopEnd &&
                     cuePair.first.tracks.front().postFx.front().identifier == "limiter" &&
                     cuePair.second.tracks.front().inserts.front().instanceId == rackId &&
                     cuePair.second.tracks.front().outputId == "fixture group" &&
                     printCueWarpPair(offline, cuePair, previewPrint).wasOk(),
                 "Draft comparison lost the exact cue range, track pre/post chain or routing");
    const auto a = previewPrint.getChildFile("A.wav"), b = previewPrint.getChildFile("B.wav");
    reference::Pair audition;
    const auto previewFrames = clock.beatToFrame(9.25, rate) - clock.beatToFrame(5., rate);
    const auto comparison = JSON::parse(previewPrint.getChildFile("Comparison.json"));
    const auto history = savedCueComparisons(recalled.folder, trackId, clipId, {});
    requireLyria(reference::analyse(a, b, audition).wasOk() && audition.sources[0].samples == previewFrames &&
                     audition.sources[1].samples == previewFrames && SHA256(a) != SHA256(b) &&
                     comparison["format"].toString() == "Undercut section cue comparison" &&
                     int(comparison["currentPitchSemitones"]) == 0 && int(comparison["draftFit"]["warp"]["pitchSemitones"]) == -5 &&
                     comparison["B"]["name"].toString() == "Draft fit (-5 st, -2.5 dB)" && history.size() == 1 &&
                     history.front().currentPitchSemitones == 0 && history.front().draftPitchSemitones == -5 &&
                     history.front().currentTrimDb == -2.5f && history.front().draftTrimDb == -2.5f &&
                     int64(comparison["draftFit"]["cueRanges"][1]["firstFrame"]) == nextFrames[1] &&
                     !cuePair.candidate.receipt.exists() && SHA256(restoredReceipt) == initialReceiptBytes &&
                     lyria::cueWarpRevisionPath(recalled.tracks.front().clips.front()) ==
                         lyria::cueWarpRevisionPath(untouched.tracks.front().clips.front()),
                 "Comparison changed the live fit, minted a revision or lost the exact audition evidence");
    if (auto result = lyria::fitSectionCues(recalled, recalledTake, revision, nextFrames, revisedFit); result.failed())
        throw std::runtime_error(result.getErrorMessage().toStdString());
    const auto &refit = recalled.tracks.front().clips.front();
    requireLyria(revisedFit.clip == 0 && refit.id == clipId && refit.file == clip.file &&
                     refit.elastic.pitchSemitones == -5. &&
                     refit.name == "Reviewed source performance" && refit.clipGroupId == "cue grouping fixture" &&
                     refit.gain.trimDb == -2.5f && recalled.tracks.size() == 2 &&
                     recalled.tracks.front().id == trackId && recalled.tracks.front().inserts.front().instanceId == rackId &&
                     recalled.tracks.front().postFx.front().identifier == "limiter" &&
                     recalled.tracks.front().outputId == "fixture group" && recalled.tracks.front().gain == .61f &&
                     recalled.tracks.front().pan == -.18f,
                 "In-place cue refit replaced a clip's identity, group, gain, track rack or routing");
    auto committedForCompare = recalled;
    committedForCompare.loopStart = 5.;
    committedForCompare.loopEnd = 9.25;
    auto committedPrint = temp.getChildFile("Cue comparison committed.wav");
    requireLyria(offline.exportAudio(committedForCompare, committedPrint, 0, true).isEmpty() &&
                     SHA256(committedPrint) == SHA256(b),
                 "The preview draft did not match the independently applied clip's exact processed audio");
    requireLyria(lyria::fingerprintCueWarpFit(revisedFit).wasOk() && lyria::publishCueWarpFit(revisedFit).wasOk() &&
                     revisedFit.receipt != restoredReceipt && SHA256(restoredReceipt) == initialReceiptBytes &&
                     JSON::parse(revisedFit.receipt)["parentReceipt"].toString() == "Fit.json",
                 "In-place cue refit did not link and retain the original receipt");
    lyria::CueWarpReview originalReview, revisedReview;
    requireLyria(lyria::reopenSectionCues(untouched, trackId, clipId, recalledTake, originalReview).wasOk() &&
                     originalReview.boundaries == reviewed && originalReview.pitchSemitones == 0 &&
                     lyria::reopenSectionCues(recalled, trackId, clipId, recalledTake, revisedReview).wasOk() &&
                     revisedReview.boundaries == nextFrames && revisedReview.pitchSemitones == -5 &&
                     revisedReview.revision->receipt == revisedFit.receipt &&
                     lyria::fitSectionCues(recalled, recalledTake, originalReview, nextFrames, revisedFit).failed(),
                 "Original and revised clip states did not reopen the correct immutable review");
    {
        auto manual = recalled;
        lyria::CueWarpReview manualReview;
        lyria::Take manualTake;
        requireLyria(clipGain::setTrim(manual.tracks.front().clips.front(), -42.345f).wasOk() &&
                         lyria::reopenSectionCues(manual, trackId, clipId, manualTake, manualReview).wasOk() &&
                         manualReview.clipTrimDb == -42.345f && manualReview.revision->receipt == revisedReview.revision->receipt &&
                         manualReview.boundaries == nextFrames && manualReview.pitchSemitones == -5 &&
                         lyria::readPlacedTakeSource(manual.folder, manual.tracks.front().clips.front(), manualTake).wasOk(),
                     "Manual trim on a previously transposed take hid its revision or lost precision");
    }
    const auto revisedArchive = temp.getChildFile("Revised cue fit.undercutpack"), revisedRoot = temp.getChildFile("Revised cue fit restored");
    requireLyria(saveSession(recalled).wasOk() && projectTransfer::pack(recalled, {}, revisedArchive, false).wasOk() &&
                     projectTransfer::unpack(revisedArchive, revisedRoot, manifest).wasOk(), "Could not transfer a revised cue fit");
    Session reopenedRevision;
    requireLyria(loadSession(manifest, reopenedRevision).wasOk() &&
                     lyria::reopenSectionCues(reopenedRevision, trackId, clipId, recalledTake, revisedReview).wasOk() &&
                     revisedReview.boundaries == nextFrames && revisedReview.pitchSemitones == -5 &&
                     SHA256(revisedRoot.getChildFile(lyria::cueWarpOriginalPath(clipId))) == initialReceiptBytes &&
                     SHA256(revisedRoot.getChildFile("Comparisons/Cue fits/Track - Renamed verse/B.wav")) == SHA256(b),
                 "Working transfer lost the exact active revision or its original receipt");

    auto alternateBrief = brief;
    alternateBrief.title = "Another cue performance";
    alternateBrief.arrangement[0].endMs = alternateBrief.arrangement[1].startMs = 600;
    alternateBrief.arrangement[1].endMs = alternateBrief.arrangement[2].startMs = 1800;
    MemoryBlock otherAudio;
    {
        auto stream = std::unique_ptr<OutputStream>(new MemoryOutputStream(otherAudio, false));
        auto writer = WavAudioFormat().createWriterFor(stream, AudioFormatWriterOptions().withSampleRate(rate / 2)
            .withNumChannels(1).withBitsPerSample(16));
        AudioBuffer<float> wave(1, rate * 6 / 5);
        for (int i = 0; i < wave.getNumSamples(); ++i)
            wave.setSample(0, i, .24f * float(std::sin(MathConstants<double>::twoPi * 321. * i / (rate / 2))));
        requireLyria(writer && writer->writeFromAudioSampleBuffer(wave, 0, wave.getNumSamples()), "Could not write alternate cue PCM");
    }
    lyria::Take alternate;
    requireLyria(lyria::receive(reopenedRevision.folder, alternateBrief, audioResponse(otherAudio), alternate).wasOk(),
                 "Could not retain a second cue performance");
    auto shuffled = alternate;
    std::swap(shuffled.brief.arrangement[0].sectionId, shuffled.brief.arrangement[1].sectionId);
    lyria::CueWarpReview candidate;
    requireLyria(!lyria::matchesCueVariant(revisedReview, shuffled) &&
                     lyria::reviewCueVariant(reopenedRevision, revisedReview, shuffled, candidate).failed() &&
                     lyria::reviewCueVariant(reopenedRevision, revisedReview, alternate, candidate).wasOk() &&
                     candidate.source.sampleRate == rate / 2 && candidate.boundaries[1] == 10584 &&
                     candidate.revision->receipt == revisedReview.revision->receipt &&
                     candidate.revision->audio != candidate.audio && candidate.scaledSuggestions,
                 "Alternate review lost its independent native cue timing or matched an incompatible guide");
    const auto parentDigest = SHA256(revisedReview.revision->receipt);
    const auto& current = reopenedRevision.tracks.front().clips.front();
    const auto oldSource = current.file;
    {
        auto detached = reopenedRevision;
        lyria::CueWarpFit standalone;
        requireLyria(lyria::fitSectionCue(detached, alternate, candidate, candidate.boundaries, 0, standalone).wasOk() &&
                         standalone.clip < 0 && standalone.previousSource &&
                         lyria::fingerprintCueWarpFit(standalone).wasOk() &&
                         detached.tracks.size() == reopenedRevision.tracks.size() + 1 &&
                         detached.tracks.front().clips.front().file == oldSource &&
                         detached.tracks.front().clips.front().gain == current.gain &&
                         detached.tracks.back().clips.front().id != clipId &&
                         SHA256(revisedReview.revision->receipt) == parentDigest,
                     "Placing a cue from an alternate replaced or altered its existing placed fit");
        CueMixAudition layered, replacement;
        requireLyria(prepareSelectedCueMixAudition(reopenedRevision, alternate, candidate, candidate.boundaries, 0, layered).wasOk() &&
                         layered.current.tracks.size() == reopenedRevision.tracks.size() &&
                         layered.draft.tracks.size() == detached.tracks.size() &&
                         layered.draft.tracks.front().clips.front().id == clipId &&
                         layered.draft.tracks.front().clips.front().file == oldSource &&
                         layered.draft.tracks.front().clips.front().gain == current.gain &&
                         layered.draft.tracks.front().outputId == reopenedRevision.tracks.front().outputId &&
                         layered.draft.tracks.back().clips.front().file == detached.tracks.back().clips.front().file &&
                         layered.draft.tracks.back().clips.front().length == detached.tracks.back().clips.front().length &&
                         layered.sources.size() == 2 &&
                         prepareCueMixAudition(reopenedRevision, alternate, candidate, candidate.boundaries, -1, replacement).wasOk() &&
                         replacement.current.tracks.size() == replacement.draft.tracks.size() &&
                         replacement.draft.tracks.front().clips.front().file != oldSource,
                     "Exact cue audition replaced the existing fit or lost the distinct full-fit audition");
        auto stale = reopenedRevision;
        stale.tracks.front().clips.front().gain.trimDb -= 1.f;
        requireLyria(lyria::fitSectionCue(stale, alternate, candidate, candidate.boundaries, 0, standalone).failed() &&
                         prepareSelectedCueMixAudition(stale, alternate, candidate, candidate.boundaries, 0, layered).failed() &&
                         stale.tracks.size() == reopenedRevision.tracks.size() && stale.tracks.front().clips.front().file == oldSource,
                     "A stale alternate review created a detached cue from a changed baseline");
    }
    lyria::CueDraft variantDraft, unchangedDraft;
    auto changedCandidate = candidate;
    changedCandidate.boundaries[1] += 137;
    changedCandidate.pitchSemitones = 7;
    changedCandidate.clipTrimDb = -8.2f;
    requireLyria(lyria::saveCueDraft(reopenedRevision, alternate, changedCandidate, "Different entrance", variantDraft).wasOk() &&
                     variantDraft.baselineReceipt.endsWith(revisedReview.revision->receipt.getFileName()) &&
                     lyria::openCueDraft(reopenedRevision, variantDraft.file, draftSource, draftReview).wasOk() &&
                     draftReview.boundaries == changedCandidate.boundaries && draftReview.pitchSemitones == 7 &&
                     draftReview.clipTrimDb == -8.2f && draftReview.alternateSourceSHA256 == SHA256(otherAudio).toHexString() &&
                     draftReview.revision->clipId == clipId && draftSource.audio == alternate.audio,
                 "An alternate cue draft lost its reviewed source, placed baseline or native-frame edits");
    requireLyria(lyria::saveCueDraft(reopenedRevision, recalledTake, revisedReview, "As placed", unchangedDraft).wasOk() &&
                     prepareSavedCueDraftAudition(reopenedRevision, unchangedDraft.file, variantDraft.file, savedPair).wasOk() &&
                     savedPair.current.tracks.size() == reopenedRevision.tracks.size() &&
                     savedPair.draft.tracks.size() == reopenedRevision.tracks.size() &&
                     savedPair.current.tracks.front().clips.front().id == clipId &&
                     savedPair.draft.tracks.front().clips.front().id == clipId &&
                     savedPair.current.tracks.front().clips.front().file == oldSource &&
                     savedPair.draft.tracks.front().clips.front().file != oldSource &&
                     savedPair.current.tracks.front().inserts.front().instanceId == rackId &&
                     savedPair.draft.tracks.front().inserts.front().instanceId == rackId &&
                     savedPair.current.tracks.front().outputId == "fixture group" &&
                     savedPair.draft.tracks.front().outputId == "fixture group" &&
                     SHA256(revisedReview.revision->receipt) == parentDigest,
                 "Saved revision A/B could not audition an unchanged baseline or lost the existing channel path");
    const auto restoredFirst = reopenedRevision.folder.getChildFile(firstDraft.file.getRelativePathFrom(song.folder));
    requireLyria(prepareSavedCueDraftAudition(reopenedRevision, restoredFirst, variantDraft.file, savedPair).failed(),
                 "Saved A/B accepted a first fit and a replacement with different playback contexts");
    auto baselineChanged = reopenedRevision;
    baselineChanged.tracks.front().clips.front().gain.trimDb -= 1.f;
    requireLyria(lyria::openCueDraft(baselineChanged, variantDraft.file, draftSource, draftReview).failed() &&
                     baselineChanged.tracks.front().clips.front().file == oldSource && current.file == oldSource &&
                     SHA256(revisedReview.revision->receipt) == parentDigest,
                 "A draft accepted a changed placed-clip baseline or mutated its arrangement");
    const auto draftArchive = temp.getChildFile("Cue draft only.undercutpack");
    const auto draftRoot = temp.getChildFile("Cue draft only restored");
    File draftManifest;
    Session draftSession;
    const auto relativeDraft = variantDraft.file.getRelativePathFrom(reopenedRevision.folder);
    const auto relativeUnchanged = unchangedDraft.file.getRelativePathFrom(reopenedRevision.folder);
    requireLyria(projectTransfer::pack(reopenedRevision, {}, draftArchive, false).wasOk() &&
                     projectTransfer::unpack(draftArchive, draftRoot, draftManifest).wasOk() &&
                     loadSession(draftManifest, draftSession).wasOk() &&
                     lyria::openCueDraft(draftSession, draftRoot.getChildFile(relativeDraft), draftSource, draftReview).wasOk() &&
                     draftReview.boundaries == changedCandidate.boundaries && draftReview.source.sampleRate == rate / 2 &&
                     draftReview.revision->audio != draftSource.audio &&
                     prepareSavedCueDraftAudition(draftSession, draftRoot.getChildFile(relativeUnchanged),
                                                  draftRoot.getChildFile(relativeDraft), savedPair).wasOk() &&
                     savedPair.current.loopStart == savedPair.draft.loopStart &&
                     savedPair.current.loopEnd == savedPair.draft.loopEnd &&
                     savedPair.draft.tracks.front().clips.front().gain.trimDb == -8.2f &&
                     draftSession.tracks.front().clips.front().file == oldSource,
                 "Working transfer could not reopen the unplaced alternate with its original baseline");
    auto tamperedAudio = otherAudio;
    static_cast<unsigned char*>(tamperedAudio.getData())[tamperedAudio.getSize() - 12] ^= 1;
    requireLyria(draftSource.audio.replaceWithData(tamperedAudio.getData(), tamperedAudio.getSize()) &&
                     lyria::openCueDraft(draftSession, draftRoot.getChildFile(relativeDraft), draftSource, draftReview).failed() &&
                     prepareSavedCueDraftAudition(draftSession, draftRoot.getChildFile(relativeUnchanged),
                                                  draftRoot.getChildFile(relativeDraft), savedPair).failed() &&
                     draftSession.tracks.front().clips.front().file == oldSource,
                 "A draft accepted modified source bytes or applied itself on failure");
    CueWarpPair variantPair;
    requireLyria(prepareCueWarpPair(reopenedRevision, alternate, candidate, candidate.boundaries, 0,
                                    AudioCompContext::track, variantPair).wasOk() &&
                     variantPair.first.tracks.front().clips.front().file == oldSource &&
                     variantPair.second.tracks.front().clips.front().file != oldSource &&
                     variantPair.first.loopStart == variantPair.second.loopStart &&
                     variantPair.first.loopEnd == variantPair.second.loopEnd && variantPair.candidate.previousSource &&
                     !variantPair.candidate.receipt.exists() && current.file == oldSource,
                 "Preview applied the alternate or changed the identical playback context");
    const auto variantPrint = reopenedRevision.folder.getChildFile("Comparisons/Cue fits/Alternate intro");
    if (auto printed = printCueWarpPair(offline, variantPair, variantPrint); printed.failed())
        throw std::runtime_error(("Whole-fit alternate preview: " + printed.getErrorMessage()).toStdString());
    requireLyria(SHA256(variantPrint.getChildFile("A.wav")) != SHA256(variantPrint.getChildFile("B.wav")) &&
                     !variantPair.candidate.receipt.exists() && SHA256(revisedReview.revision->receipt) == parentDigest,
                 "The alternate preview did not produce a separate audible comparison without applying");
    auto applied = reopenedRevision;
    lyria::CueWarpFit chosen;
    requireLyria(lyria::fitSectionCues(applied, alternate, candidate, candidate.boundaries, chosen).wasOk() &&
                     lyria::fingerprintCueWarpFit(chosen).wasOk() && lyria::publishCueWarpFit(chosen).wasOk(),
                 "Could not apply the alternate's distinct source to the existing fitted clip");
    const auto& appliedClip = applied.tracks.front().clips.front();
    const auto record = JSON::parse(chosen.receipt);
    requireLyria(appliedClip.id == clipId && appliedClip.file != oldSource && appliedClip.beat == current.beat &&
                     appliedClip.length == current.length && appliedClip.gain == current.gain &&
                     appliedClip.clipGroupId == current.clipGroupId && applied.tracks.front().outputId == "fixture group" &&
                     applied.tracks.front().inserts.front().instanceId == rackId && applied.tracks.size() == reopenedRevision.tracks.size() &&
                     record["sourceSHA256"].toString() == SHA256(otherAudio).toHexString() &&
                     record["parentReceipt"].toString() == revisedReview.revision->receipt.getFileName() &&
                     SHA256(revisedReview.revision->receipt) == parentDigest,
                 "Applying an alternate changed clip/rack identity, its target span or earlier receipt lineage");
    lyria::CueWarpReview reopenedSwap;
    lyria::Take selectedSource;
    requireLyria(saveSession(applied).wasOk() && loadSession(sessionFile(applied), applied).wasOk() &&
                     lyria::reopenSectionCues(applied, trackId, clipId, selectedSource, reopenedSwap).wasOk() &&
                     reopenedSwap.boundaries == candidate.boundaries && selectedSource.audio == alternate.audio &&
                     lyria::readPlacedTakeSource(applied.folder, applied.tracks.front().clips.front(), selectedSource).wasOk() &&
                     selectedSource.audio == alternate.audio && projectMedia::scan(applied, audit).wasOk(),
                 "Saved source reveal or cue review did not recall the newly applied alternate");
    const auto switchedPackage = temp.getChildFile("Cue variant.undercutpack"), switchedRoot = temp.getChildFile("Cue variant restored");
    const auto alternatePath = alternate.audio.getRelativePathFrom(applied.folder);
    const auto parentPath = revisedReview.revision->receipt.getRelativePathFrom(applied.folder);
    const auto currentPath = chosen.receipt.getRelativePathFrom(applied.folder);
    requireLyria(projectTransfer::pack(applied, {}, switchedPackage, false).wasOk() &&
                     projectTransfer::unpack(switchedPackage, switchedRoot, manifest).wasOk() &&
                     loadSession(manifest, applied).wasOk() &&
                     lyria::reopenSectionCues(applied, trackId, clipId, selectedSource, reopenedSwap).wasOk() &&
                     selectedSource.audio == switchedRoot.getChildFile(alternatePath) && reopenedSwap.boundaries == candidate.boundaries &&
                     SHA256(switchedRoot.getChildFile(parentPath)) == parentDigest &&
                     SHA256(switchedRoot.getChildFile(currentPath)) == SHA256(chosen.receipt),
                 "Working transfer did not preserve both performances' identities, receipt lineage or exact alternate cue frames");
    const auto relocatedComparison = switchedRoot.getChildFile("Comparisons/Cue fits/Alternate intro/Comparison.json");
    File savedA, savedB;
    requireLyria(reopenCueComparison(switchedRoot, relocatedComparison, savedA, savedB).wasOk() &&
                     SHA256(savedA) == SHA256(variantPrint.getChildFile("A.wav")) &&
                     SHA256(savedB) == SHA256(variantPrint.getChildFile("B.wav")),
                 "A previously printed comparison did not reopen the original samples after Working transfer");
}

void checkFittedComp(const File& temp)
{
    Session session;
    session.folder = temp.getChildFile("Fitted take study");
    session.name = "Fitted take study";
    session.bpm = 132.;
    session.bars = 8;
    session.tempos = {{0., 132., true}, {12., 84., false}};
    session.renderRate = 44100;
    session.renderBits = 32;
    requireLyria(createLayout(session.folder).wasOk(), "Could not create fitted-comp fixture");
    constexpr int rate = 44100;
    constexpr int firstSourceFrame = rate / 4, endSourceFrame = rate / 2;
    auto wave = [&](std::unique_ptr<OutputStream> stream, int count, const auto& oscillator) {
        auto writer = WavAudioFormat().createWriterFor(stream, AudioFormatWriterOptions().withSampleRate(rate)
            .withNumChannels(2).withBitsPerSample(24));
        AudioBuffer<float> samples(2, count);
        for (int frame = 0; frame < count; ++frame)
            for (int ch = 0; ch < 2; ++ch)
                samples.setSample(ch, frame, oscillator(frame, ch));
        requireLyria(writer && writer->writeFromAudioSampleBuffer(samples, 0, count), "Could not write fitted-comp source");
    };
    auto tone = [](int frame, int ch, double pitch, float level) {
        return level * float(std::sin(MathConstants<double>::twoPi * frame * pitch / rate + ch * .25));
    };
    MemoryBlock original;
    wave(std::make_unique<MemoryOutputStream>(original, false), rate, [&](int frame, int ch) {
        return frame >= firstSourceFrame && frame < endSourceFrame ? tone(frame, ch, 440., .22f)
                                                                  : tone(frame, ch, 7430., .84f);
    });
    const String recordedPath = "Sources/Audio/Recorded keys.wav";
    wave(session.folder.getChildFile(recordedPath).createOutputStream(), 4 * rate,
         [&](int frame, int ch) { return tone(frame, ch, 173., .16f); });
    lyria::Brief brief;
    brief.title = "Alternate cue";
    brief.direction = "Fixture phrase";
    lyria::Receipt request;
    lyria::Take take;
    requireLyria(lyria::beginReceipt(session.folder, brief, request).wasOk() &&
                     lyria::receive(session.folder, brief, audioResponse(original), take, &request).wasOk() &&
                     lyria::finishReceipt(request, "completed", {}, &take).wasOk(),
                 "Could not retain the generated fitting source and request");
    const auto originalRequest = request.path.loadFileAsString();
    lyria::ExcerptSource inspected;
    requireLyria(lyria::inspectExcerptSource(session.folder, take, inspected).wasOk(), "Could not inspect the generated fitting source");
    const lyria::TakeExcerpt excerpt{inspected, {firstSourceFrame, endSourceFrame}};

    auto host = makeTrack("audio", "Recorded keys", 0);
    Clip recording;
    recording.name = "Recorded phrase";
    recording.file = recordedPath;
    recording.beat = 4.25;
    recording.length = 4.;
    recording.offset = .12;
    recording.crossfadeMs = 5.;
    host.clips.push_back(recording);
    session.tracks.push_back(host);
    const ConductorMap clock(session);
    const Range<double> beats(.70, 3.15);
    lyria::FittedCompPlan straight;
    if (auto result = lyria::planFittedComp(session, take, excerpt, host.id, recording.id, beats, straight); result.failed())
        throw std::runtime_error(result.getErrorMessage().toStdString());
    requireLyria(std::abs(straight.stackSeconds.getLength() -
                         clock.secondsBetween(recording.beat + beats.getStart(), recording.beat + beats.getEnd())) < 1.e-12,
                 "An unwarped fit did not follow the tempo ramp");

    auto neutral = session;
    neutral.bpm = 60.;
    neutral.tempos.clear();
    lyria::FittedCompPlan crop;
    lyria::FittedCompMedia cropMedia;
    requireLyria(lyria::planFittedComp(neutral, take, excerpt, host.id, recording.id, {.5, .75}, crop).wasOk() &&
                     lyria::prepareFittedComp(crop, cropMedia).wasOk(), "Could not collect a neutral fitted crop");
    const int cropFrames = endSourceFrame - firstSourceFrame;
    AudioBuffer<float> inputCrop(2, cropFrames), printedCrop(2, cropFrames);
    std::unique_ptr<AudioFormatReader> inputWav(WavAudioFormat().createReaderFor(take.audio.createInputStream().release(), true));
    std::unique_ptr<AudioFormatReader> outputWav(WavAudioFormat().createReaderFor(cropMedia.file.createInputStream().release(), true));
    requireLyria(inputWav && outputWav && outputWav->lengthInSamples == cropFrames &&
                     inputWav->read(&inputCrop, 0, cropFrames, firstSourceFrame, true, true) &&
                     outputWav->read(&printedCrop, 0, cropFrames, 0, true, true) &&
                     std::equal(inputCrop.getReadPointer(0), inputCrop.getReadPointer(0) + cropFrames,
                                printedCrop.getReadPointer(0)) &&
                     std::equal(inputCrop.getReadPointer(1), inputCrop.getReadPointer(1) + cropFrames,
                                printedCrop.getReadPointer(1)),
                 "Equal-duration fit did not retain the exact selected PCM");

    requireLyria(elastic::fitBeats(session.tracks.front().clips.front(), 5., clock).wasOk(), "Could not author destination warp");
    const auto& warped = session.tracks.front().clips.front();
    session.loopStart = warped.beat + .10;
    session.loopEnd = warped.beat + 4.80;
    lyria::FittedCompPlan plan;
    requireLyria(lyria::planFittedComp(session, take, excerpt, host.id, recording.id, beats, plan).wasOk() &&
                     std::abs(plan.stackSeconds.getStart() - elastic::sourceAt(warped, beats.getStart(), clock)) < 1.e-12 &&
                     std::abs(plan.stackSeconds.getEnd() - elastic::sourceAt(warped, beats.getEnd(), clock)) < 1.e-12 &&
                     std::abs(plan.stackSeconds.getLength() - straight.stackSeconds.getLength()) > .10,
                 "A warped destination incorrectly used the project-time span");
    lyria::FittedCompMedia media, repeatedMedia;
    if (auto result = lyria::prepareFittedComp(plan, media); result.failed())
        throw std::runtime_error(result.getErrorMessage().toStdString());
    requireLyria(lyria::prepareFittedComp(plan, repeatedMedia).wasOk() && repeatedMedia.file == media.file,
                 "An identical fit did not reuse its collected derivative");
    const auto expectedFrames = int64(std::ceil(plan.stackSeconds.getLength() * rate - 1.e-7));
    std::unique_ptr<AudioFormatReader> fitted(WavAudioFormat().createReaderFor(media.file.createInputStream().release(), true));
    requireLyria(fitted && fitted->sampleRate == rate && fitted->lengthInSamples == expectedFrames &&
                     fitted->usesFloatingPointData && fitted->numChannels == 2,
                 "Fitted audio did not cover the destination stack with native float PCM");
    AudioBuffer<float> stretched(2, int(expectedFrames));
    requireLyria(fitted->read(&stretched, 0, stretched.getNumSamples(), 0, true, true), "Could not read fitted PCM");
    const int first = int(expectedFrames / 4), end = int(expectedFrames * 3 / 4);
    int crossings = 0;
    for (int i = first + 1; i < end; ++i)
        if (stretched.getSample(0, i - 1) < 0.f && stretched.getSample(0, i) >= 0.f) ++crossings;
    const double measured = double(crossings) * rate / (end - first);
    requireLyria(stretched.getRMSLevel(0, first, end - first) > .05f && std::abs(measured - 440.) < 12.,
                 "The fitted phrase lost pitch or included audio outside the selected frames");

    auto changed = session;
    requireLyria(elastic::fitBeats(changed.tracks.front().clips.front(), 4., ConductorMap(changed)).wasOk(),
                 "Could not author a changed-comp fixture");
    lyria::ExcerptLane rejected;
    requireLyria(lyria::attachFittedComp(changed, plan, media, rejected).failed() && !rejected.added &&
                     changed.tracks.front().clips.front().takes.empty(), "An edited warp accepted a stale fit");
    changed = session;
    changed.tracks.front().clips.front().file = "Sources/Audio/Replacement.wav";
    requireLyria(lyria::attachFittedComp(changed, plan, media, rejected).failed() && !rejected.added,
                 "A replaced recording accepted an earlier fit");

    Engine offline(false);
    auto render = [&](const Session& s, const String& name) {
        const auto file = temp.getChildFile(name + ".wav");
        if (const auto issue = offline.exportAudio(s, file, -1, true); issue.isNotEmpty())
            throw std::runtime_error(issue.toStdString());
        MemoryBlock pcm;
        requireLyria(file.loadFileAsData(pcm), "Could not read the transport-loop export");
        return pcm;
    };
    const auto undo = session;
    const auto before = render(undo, "Fitted comp before");
    lyria::ExcerptLane lane, duplicate;
    requireLyria(lyria::attachFittedComp(session, plan, media, lane).wasOk() && lane.added &&
                     lyria::attachFittedComp(session, plan, media, duplicate).wasOk() && !duplicate.added && duplicate.laneId == lane.laneId,
                 "Could not add the fitted lane once to the existing comp");
    requireLyria(render(session, "Fitted comp unselected") == before && render(undo, "Fitted comp undone") == before,
                 "Adding or undoing an unused alternative altered the working loop's PCM");

    auto comparison = session;
    auto& channel = comparison.tracks.front();
    channel.inserts.push_back({"compressor"});
    channel.postFx.push_back({"limiter"});
    channel.pan = -.24f;
    channel.automation = {{4., .45f}, {7., .86f}};
    comparison.master = .5f;
    comparison.exportTailSeconds = 1.5;
    requireLyria(clipGain::setFade(channel.clips.front(), false, 2.8, 4.5, FadeLaw::smooth, clock).wasOk(),
                 "Could not add a fade crossing a comparison boundary");
    const Range<double> phrase(1.0, beats.getEnd());
    AudioCompPair trackPair, mixPair;
    requireLyria(prepareAudioCompPair(comparison, host.id, recording.id, lane.laneId, {.5, 3.15},
                                     AudioCompContext::track, trackPair).failed() &&
                     prepareAudioCompPair(comparison, host.id, recording.id, lane.laneId, {1., 1.1},
                                          AudioCompContext::track, trackPair).failed(),
                 "Comparison accepted uncovered source beats or a range too short to level-match");
    requireLyria(prepareAudioCompPair(comparison, host.id, recording.id, lane.laneId, phrase,
                                     AudioCompContext::track, trackPair).wasOk() &&
                     prepareAudioCompPair(comparison, host.id, recording.id, lane.laneId, phrase,
                                          AudioCompContext::mix, mixPair).wasOk(),
                 "Could not prepare both comparison contexts for the fitted take");
    const auto directory = session.folder.getChildFile("Comparisons/Audio comp");
    const auto trackPrint = directory.getChildFile("Track - Alternate cue"), mixPrint = directory.getChildFile("Mix - Alternate cue");
    requireLyria(printAudioCompPair(offline, trackPair, trackPrint).wasOk() &&
                     printAudioCompPair(offline, mixPair, mixPrint).wasOk() &&
                     printAudioCompPair(offline, trackPair, trackPrint).failed(),
                 "Could not publish independent comparison pairs or protect an existing receipt");
    auto expected = comparison;
    expected.loopStart = recording.beat + phrase.getStart();
    expected.loopEnd = recording.beat + phrase.getEnd();
    expected.exportTailSeconds = 0.;
    const auto expectedFile = temp.getChildFile("Expected current channel.wav");
    requireLyria(offline.exportAudio(expected, expectedFile, 0, true).isEmpty() &&
                     SHA256(expectedFile) == SHA256(trackPrint.getChildFile("A.wav")),
                 "Current comp comparison diverged from the unedited channel render");
    auto& expectedClip = expected.tracks.front().clips.front();
    requireLyria(comp::selectRange(expectedClip, lane.laneId, phrase.getStart(), phrase.getEnd(), clock).wasOk() &&
                     offline.exportAudio(expected, expectedFile, 0, true).isEmpty() &&
                     SHA256(expectedFile) == SHA256(trackPrint.getChildFile("B.wav")),
                 "Fitted comparison did not match the committed channel render for the exact phrase");
    reference::Pair match;
    const auto aFile = trackPrint.getChildFile("A.wav"), bFile = trackPrint.getChildFile("B.wav");
    const auto expectedLength = clock.beatToFrame(expected.loopEnd, rate) - clock.beatToFrame(expected.loopStart, rate);
    requireLyria(reference::analyse(aFile, bFile, match).wasOk() && match.sources[0].samples == expectedLength &&
                     match.sources[1].samples == expectedLength && SHA256(aFile) != SHA256(bFile) &&
                     std::abs(match.sources[0].integrated + Decibels::gainToDecibels(match.sources[0].gain) -
                              match.sources[1].integrated - Decibels::gainToDecibels(match.sources[1].gain)) < .01f,
                 "The two comparison prints could not be matched at their true common length");
    const auto mixReceipt = JSON::parse(mixPrint.getChildFile("Comparison.json"));
    requireLyria(mixReceipt["context"].toString() == "mix" && mixReceipt["takeFile"].toString() == trackPair.takeFile &&
                     mixReceipt["B"]["takeId"].toString() == lane.laneId &&
                     SHA256(aFile) != SHA256(mixPrint.getChildFile("A.wav")) &&
                     comparison.tracks.front().clips.front().compRanges.empty() &&
                     comparison.exportTailSeconds == 1.5 && comparison.loopStart == session.loopStart,
                 "Comparison mixed up the render context, alternate identity or live arrangement");

    auto installed = comparison;
    bool changedComp = false;
    requireLyria(applyAudioCompPair(installed, mixPair, changedComp).wasOk() && changedComp &&
                     installed.exportTailSeconds == comparison.exportTailSeconds && installed.loopStart == comparison.loopStart &&
                     installed.loopEnd == comparison.loopEnd &&
                     installed.tracks.front().clips.front().takes.size() == channel.clips.front().takes.size(),
                 "Adopting B changed session timing, preferences or the original take lanes");
    installed.loopStart = expected.loopStart;
    installed.loopEnd = expected.loopEnd;
    installed.exportTailSeconds = 0.;
    const auto committedPrint = temp.getChildFile("Adopted B in mix.wav");
    requireLyria(offline.exportAudio(installed, committedPrint, -1, true).isEmpty() &&
                     SHA256(committedPrint) == SHA256(mixPrint.getChildFile("B.wav")),
                 "The applied comp did not reproduce exactly the B mix that was heard");
    AudioCompPair already;
    requireLyria(prepareAudioCompPair(installed, host.id, recording.id, lane.laneId, phrase,
                                     AudioCompContext::mix, already).wasOk() &&
                     applyAudioCompPair(installed, already, changedComp).wasOk() && !changedComp,
                 "A range already using B produced another comp edit");
    auto guarded = comparison;
    guarded.tracks.front().gain *= .8f;
    requireLyria(applyAudioCompPair(guarded, mixPair, changedComp).failed() && !changedComp,
                 "A changed channel mix accepted the old B");
    guarded = comparison;
    guarded.tracks.front().clips.front().crossfadeMs += 3.;
    requireLyria(applyAudioCompPair(guarded, mixPair, changedComp).failed() && !changedComp,
                 "A changed clip fade accepted the old B");
    auto preserving = comparison;
    auto& earlier = preserving.tracks.front().clips.front();
    String manualLane;
    requireLyria(comp::addTake(earlier, "Earlier manual edit", earlier.file, 0., 0., 1., clock, &manualLane).wasOk() &&
                     comp::selectRange(earlier, manualLane, .05, .12, clock).wasOk(),
                 "Could not prepare an existing earlier comp phrase");
    AudioCompPair keepEarlier;
    requireLyria(prepareAudioCompPair(preserving, host.id, recording.id, lane.laneId, phrase,
                                     AudioCompContext::mix, keepEarlier).wasOk() &&
                     applyAudioCompPair(preserving, keepEarlier, changedComp).wasOk() && changedComp &&
                     comp::activeTake(earlier, .08, clock) && comp::activeTake(earlier, .08, clock)->id == manualLane &&
                     comp::activeTake(earlier, phrase.getStart() + .10, clock) &&
                     comp::activeTake(earlier, phrase.getStart() + .10, clock)->id == lane.laneId,
                 "Applying B replaced a previously edited manual phrase outside the compared window");
    const auto comparedMedia = comparison.folder.getChildFile(mixPair.takeFile);
    MemoryBlock sourceBytes;
    guarded = comparison;
    requireLyria(comparedMedia.loadFileAsData(sourceBytes) && comparedMedia.appendText("\n") &&
                     applyAudioCompPair(guarded, mixPair, changedComp).failed() && !changedComp &&
                     comparedMedia.replaceWithData(sourceBytes.getData(), sourceBytes.getSize()),
                 "Changing the rendered candidate media did not invalidate the adoption");

    auto& clip = session.tracks.front().clips.front();
    requireLyria(comp::selectRange(clip, lane.laneId, beats.getStart(), beats.getEnd(), clock).wasOk() &&
                     comp::activeTake(clip, beats.getStart() + .10, clock) != nullptr &&
                     comp::activeTake(clip, beats.getStart() + .10, clock)->id == lane.laneId,
                 "The fitted take was not selectable throughout its planned beats");
    const auto edited = render(session, "Fitted comp selected");
    requireLyria(edited != before, "The selected fitted lane did not render through the transport loop");
    requireLyria(saveSession(session).wasOk(), "Could not save the fitted comp session");
    const auto archive = temp.getChildFile("Fitted comp.undercutpack"), restored = temp.getChildFile("Fitted comp restored");
    File manifest;
    requireLyria(projectTransfer::pack(session, {}, archive, false).wasOk() &&
                     projectTransfer::unpack(archive, restored, manifest).wasOk(), "Working transfer lost a fitted take dependency");
    Session reopened;
    MemoryBlock retained;
    requireLyria(loadSession(manifest, reopened).wasOk() && render(reopened, "Fitted comp restored output") == edited &&
                     take.audio.loadFileAsData(retained) && retained == original && request.path.loadFileAsString() == originalRequest,
                 "Recall changed the fitted mix, the retained source or its request");
    Clip collected;
    collected.file = media.file.getRelativePathFrom(session.folder).replaceCharacter('\\', '/');
    lyria::Take revealed;
    requireLyria(lyria::hasPlacedTakeSource(collected) && lyria::readPlacedTakeSource(restored, collected, revealed).wasOk() &&
                     revealed.audio == restored.getChildFile(take.audio.getRelativePathFrom(session.folder)) &&
                     revealed.requestId == take.requestId,
                 "A collected fitted source did not resolve the exact saved take after Working transfer");
    const auto& restoredClip = reopened.tracks.front().clips.front();
    const auto fittedPath = lyria::placedTakeLaneSourcePath(restoredClip, lane.laneId);
    requireLyria(!lyria::hasPlacedTakeSource(restoredClip) && fittedPath == collected.file &&
                     lyria::readPlacedTakeLaneSource(restored, restoredClip, lane.laneId, revealed).wasOk() &&
                     revealed.audio == restored.getChildFile(take.audio.getRelativePathFrom(session.folder)) &&
                     revealed.requestId == take.requestId &&
                     lyria::readPlacedTakeLaneSource(restored, restoredClip, restoredClip.takes.front().id, revealed).failed() &&
                     lyria::readPlacedTakeLaneSource(restored, restoredClip, "missing", revealed).failed(),
                 "Lane provenance overlooked a fitted alternate or fell back to its recording.");
    const auto restoredFit = restored.getChildFile(fittedPath);
    MemoryBlock fittedBytes;
    requireLyria(restoredFit.loadFileAsData(fittedBytes) && restoredFit.appendText(" ") &&
                     lyria::readPlacedTakeLaneSource(restored, restoredClip, lane.laneId, revealed).failed() &&
                     restoredFit.replaceWithData(fittedBytes.getData(), fittedBytes.getSize()),
                 "A changed fitted derivative passed the selected-lane provenance check.");
    const auto restoredPair = restored.getChildFile("Comparisons/Audio comp/Mix - Alternate cue");
    requireLyria(restoredPair.getChildFile("Comparison.json").existsAsFile() &&
                     SHA256(restoredPair.getChildFile("B.wav")) == SHA256(mixPrint.getChildFile("B.wav")) &&
                     SHA256(restoredPair.getChildFile("B.undercutversion")) == SHA256(mixPrint.getChildFile("B.undercutversion")),
                 "Working transfer lost the comparison receipt or its audible variant");
}
void checkImportedAudioTakes(const File& root, const MemoryBlock& wave)
{
    Session song;
    song.folder = root.getChildFile("Imported take project");
    song.name = "Imported take project";
    song.bpm = 120.;
    song.bars = 4;
    auto instrument = makeTrack("midi", "Manual line", 0);
    Clip midi;
    midi.beat = 1.;
    midi.length = 2.5;
    midi.notes = {{29,.375,.5,.8f}};
    instrument.clips.push_back(midi);
    song.tracks.push_back(instrument);
    requireLyria(createLayout(song.folder).wasOk() && saveSession(song).wasOk(),
                 "Could not set up an imported take project");
    const auto wavFile = root.getChildFile("Bass bounce.wav");
    const auto mp3File = root.getChildFile("Arrangement bounce.mp3");
    const MemoryBlock mp3(StudioFixtureData::shortstereotone_mp3, size_t(StudioFixtureData::shortstereotone_mp3Size));
    requireLyria(wavFile.replaceWithData(wave.getData(), wave.getSize()) &&
                     mp3File.replaceWithData(mp3.getData(), mp3.getSize()), "Could not prepare local audio fixtures");
    const auto invalid = root.getChildFile("Truncated bounce.wav");
    const auto renamed = root.getChildFile("Incorrectly renamed.mp3");
    requireLyria(invalid.replaceWithData(wave.getData(), wave.getSize() / 2) && wavFile.copyFileTo(renamed),
                 "Could not prepare invalid audio cases");
    lyria::Take bass, songBounce, repeated;
    bool added = false;
    requireLyria(lyria::importAudioTake(song.folder, invalid, repeated, added).failed() && !added &&
                     lyria::importAudioTake(song.folder, renamed, repeated, added).failed() && !added &&
                     lyria::importAudioTake(song.folder, wavFile, repeated, added, [] { return true; }).failed() &&
                     lyria::library(song.folder).empty(),
                 "Malformed, mismatched or canceled audio left a local take");
    requireLyria(lyria::importAudioTake(song.folder, wavFile, bass, added).wasOk() && added &&
                     bass.brief.provider == lyria::GenerationProvider::localAudio && bass.brief.title == "Bass bounce" &&
                     bass.duration == 1. && SHA256(bass.audio) == SHA256(wavFile) &&
                     lyria::importAudioTake(song.folder, mp3File, songBounce, added).wasOk() && added &&
                     songBounce.audio.hasFileExtension("mp3") && SHA256(songBounce.audio) == SHA256(mp3File),
                 "Audio import changed its bytes, source format or title");
    lyria::Draft rejected;
    String prompt;
    requireLyria(lyria::requestBody(bass.brief).isVoid() && lyria::prepareSamplePrompt(bass.brief, prompt).failed() &&
                     lyria::saveDraft(song.folder, bass.brief, rejected).failed() &&
                     song.folder.getChildFile("Sources/Generations/Requests").findChildFiles(File::findFiles, false).isEmpty(),
                 "Import turned a local take into a provider request or brief");
    requireLyria(lyria::setShortlisted(song.folder, bass, true).wasOk() &&
                     lyria::importAudioTake(song.folder, wavFile, repeated, added).wasOk() && !added &&
                     repeated.directory == bass.directory && repeated.shortlisted, "Reimport lost the existing take or shortlist");

    const auto transfer = root.getChildFile("Bass bounce.undercuttake");
    const auto recipient = root.getChildFile("Portable imported audio");
    requireLyria(lyria::exportPortableTake(song.folder, bass, transfer).wasOk() && createLayout(recipient).wasOk() &&
                     lyria::importPortableTake(recipient, transfer, repeated, added).wasOk() && added &&
                     repeated.brief.provider == lyria::GenerationProvider::localAudio &&
                     lyria::importAudioTake(recipient, wavFile, repeated, added).wasOk() && !added &&
                     lyria::library(recipient).size() == 1 && SHA256(repeated.audio) == SHA256(wavFile),
                 "A local audio .undercuttake lost provenance or appeared twice when reimported");

    int layer = -1;
    lyria::Take revealed;
    requireLyria(lyria::fitToSection(song, bass, {1.,3.5}, layer).wasOk() && layer == 1 &&
                     song.tracks[1].clips[0].elastic.enabled && song.tracks[1].clips[0].length == 2.5 &&
                     song.tracks[0].clips[0].notes.front().pitch == 29 &&
                     lyria::readPlacedTakeSource(song.folder, song.tracks[1].clips[0], revealed).wasOk() &&
                     revealed.directory == bass.directory, "The fitted layer lost its source link or changed the manual notes");
    lyria::InstrumentPartTarget reviewTarget;
    lyria::ExcerptSource source;
    requireLyria(lyria::reviewedFitRole(bass.brief) == lyria::InstrumentRole::importedAudio &&
                     lyria::describeInstrumentPartClipFit(song, lyria::InstrumentRole::importedAudio,
                                                          {instrument.id,midi.id}, reviewTarget).wasOk() &&
                     lyria::inspectExcerptSource(song.folder, bass, source).wasOk(),
                 "Imported audio could not review a manual MIDI clip");
    const lyria::TakeExcerpt review{source, {1000,39000}, {{23000,2.25}}, -2.5, -4.f};
    lyria::PartFitDraft saved;
    requireLyria(lyria::savePartFitDraft(song, {bass,reviewTarget,review}, {}, "Imported bass fit", saved).wasOk(),
                 "Local reviewed fit could not be saved");
    auto moved = song;
    moved.tracks.front().clips.front().beat += .25;
    lyria::ReviewedInstrumentPart loaded;
    String destination;
    requireLyria(lyria::openPartFitDraft(moved, saved.file, loaded, destination).failed(),
                 "A local fit draft accepted a moved timing reference");
    int reviewedLayer = -1;
    requireLyria(fitInstrumentPart(song, bass, {1.,3.5}, review, {}, reviewedLayer).wasOk() && reviewedLayer == 2 &&
                     lyria::retainPlacedInstrumentFit(song,bass,review,song.tracks.back().clips.front()).wasOk(),
                 "A reviewed local fit did not retain its original source and edits");
    const auto archive = root.getChildFile("Local takes working.undercutpack");
    const auto restored = root.getChildFile("Restored imported audio");
    File manifest;
    Session recalled;
    requireLyria(saveSession(song).wasOk() && projectTransfer::pack(song, {}, archive, false).wasOk() &&
                     projectTransfer::unpack(archive, restored, manifest).wasOk() &&
                     loadSession(manifest, recalled).wasOk() && lyria::library(restored).size() == 2 &&
                     lyria::readPlacedTakeSource(restored, recalled.tracks[1].clips[0], revealed).wasOk() &&
                     SHA256(revealed.audio) == SHA256(wavFile), "Working transfer lost a local take or its fitted source");
    lyria::PlacedInstrumentFit placed;
    const auto draftFile = restored.getChildFile(saved.file.getRelativePathFrom(song.folder));
    const auto alternateTakes = lyria::library(restored);
    requireLyria(lyria::openPartFitDraft(recalled, draftFile, loaded, destination).wasOk() &&
                     loaded.target == reviewTarget && loaded.excerpt.frames == review.frames &&
                     loaded.excerpt.fitAnchors == review.fitAnchors && loaded.excerpt.pitchSemitones == -2.5 &&
                     lyria::reopenPlacedInstrumentFit(recalled, recalled.tracks.back().id,
                         recalled.tracks.back().clips.front().id, placed).wasOk() &&
                     placed.reviewed.excerpt.clipTrimDb == -4.f &&
                     std::any_of(alternateTakes.begin(), alternateTakes.end(), [&](const auto& candidate) {
                         return lyria::canTryPlacedInstrumentAlternate(placed, candidate);
                     }),
                 "Reviewed timing, pitch, clip trim or external alternatives failed to recall");
    auto changed = wave;
    static_cast<char*>(changed.getData())[changed.getSize()-1] ^= 1;
    lyria::ComparedTake compared;
    requireLyria(bass.audio.replaceWithData(changed.getData(), changed.getSize()) &&
                     lyria::captureComparedTake(song, bass, compared).failed() &&
                     lyria::importAudioTake(song.folder, wavFile, repeated, added).failed() && !added,
                 "A changed collected take was accepted or silently replaced");
    requireLyria(song.folder.getChildFile("Sources/Generations").findChildFiles(File::findDirectories, false, ".undercut-take-*").isEmpty(),
                 "Audio imports left temporary take directories");
}
} // namespace
void checkLyria()
{
    auto tmp = File(String::fromUTF8(std::filesystem::temp_directory_path().u8string().c_str()))
                   .getChildFile("UndercutTake-" + Uuid().toString());
    struct Cleanup
    {
        File dir;
        ~Cleanup()
        {
            dir.deleteRecursively();
        }
    } cleanup{tmp};
    Session project;
    project.folder = tmp;
    project.name = "Take round trip";
    project.bpm = 120;
    project.bars = 1;
    requireLyria(createLayout(tmp).wasOk(), "Could not set up generation fixture");
    lyria::Brief brief;
    brief.scoreGuide="Bar 1: C4 E4 G4, followed by a held A4.";
    brief.title = "Northern Lights";
    brief.direction = "Soft electric piano with an open voicing.";
    brief.key = "F minor";
    brief.lyrics = "A lyric";
    brief.seconds = 60;
    auto body = lyria::requestBody(brief);
    requireLyria(body["input"].toString().contains(brief.scoreGuide),"Reviewed score guide missing from submitted text");
    requireLyria(body["model"].toString() == "lyria-3.5" &&
                     body["response_format"]["type"].toString() == "audio" &&
                     body["response_format"]["mime_type"].toString() == "audio/wav",
                 "Production request does not ask Google for WAV");
    auto compactBrief = brief;
    compactBrief.outputFormat = lyria::OutputFormat::mp3;
    requireLyria(!lyria::requestBody(compactBrief).getDynamicObject()->hasProperty("response_format"),
                 "MP3 choice does not use Lyria's default output format");
    requireLyria(!body["input"].toString().contains(brief.lyrics) &&
                     body["input"].toString().contains("F minor"),
                 "Instrumental brief includes unintended lyrics or omits key");
    brief.instrumental = false;
    requireLyria(lyria::requestBody(brief)["input"].toString().contains(brief.lyrics),
                 "Vocal brief omitted lyrics");
    lyria::Take take;
    requireLyria(lyria::receive(tmp, brief, JSON::parse(R"({"status":"failed"})"), take).failed(),
                 "Failed response accepted");
    MemoryBlock invalid("not real audio", 14);
    requireLyria(lyria::receive(tmp, brief, audioResponse(invalid), take).failed() &&
                     lyria::library(tmp).empty(),
                 "Invalid audio left a take in the library");
    MemoryBlock wav;
    std::unique_ptr<OutputStream> output = std::make_unique<MemoryOutputStream>(wav, false);
    auto writer = WavAudioFormat().createWriterFor(
        output, AudioFormatWriterOptions().withSampleRate(44100).withNumChannels(2).withBitsPerSample(24));
    AudioBuffer<float> sample(2, 44100);
    sample.clear();
    sample.setSample(0, 120, .5f);
    requireLyria(writer && writer->writeFromAudioSampleBuffer(sample, 0, sample.getNumSamples()),
                 "Could not create test audio");
    writer.reset();
    checkSampleProvider(tmp, wav);
    checkImageReferences(tmp, wav);
    checkSectionAlternate(tmp, wav);
    checkInstrumentPart(tmp, wav);
    checkInstrumentPartEdges(tmp);
    checkInstrumentPartAnchors(tmp);
    checkInstrumentPartTuning(tmp);
    checkPlacedInstrumentAlternate(tmp);
    checkInstrumentPartPulse(tmp);
    checkPartScoreGuide(tmp);
    checkFittedComp(tmp);
    checkRhythmGuide(tmp, wav);
    checkHarmonyGuide(tmp, wav);
    checkSavedDrafts(tmp);
    checkDraftCuePlacement();
    checkCueAttackSuggestions(tmp);
    checkSectionCueFit(tmp);
    checkImportedSongSections(tmp);
    checkTakeLibrarySearch(tmp);
    checkTakeShortlist(tmp, wav);
    checkImportedAudioTakes(tmp, wav);
    checkGrooveFromTake(tmp);
    checkSavedCueComparison(tmp);
    MemoryBlock truncated(wav.getData(), wav.getSize() / 2);
    requireLyria(lyria::receive(tmp, brief, audioResponse(truncated), take).failed() && lyria::library(tmp).empty(),
                 "Truncated WAV was accepted as a playable take");
    auto r = lyria::receive(tmp, brief, audioResponse(wav), take);
    if (r.failed())
        throw std::runtime_error(r.getErrorMessage().toStdString());
    requireLyria(std::abs(take.duration - 1.) < 1.e-5 && take.returnedText.contains("Verse"),
                 "Lost generated audio or text");
    lyria::Take variation;
    brief.direction += " More swing.";
    requireLyria(lyria::receive(tmp, brief, audioResponse(wav), variation).wasOk() &&
                     take.directory != variation.directory && take.audio.existsAsFile(),
                 "Regeneration replaced earlier source");
    MemoryBlock originalAudio;
    requireLyria(take.audio.loadFileAsData(originalAudio), "Could not read the generated source");
    requireLyria(lyria::setRejected(tmp, take, true).wasOk() && take.rejected,
                 "Could not mark the take as rejected");
    auto history = lyria::library(tmp);
    auto retained = std::find_if(history.begin(), history.end(),
                                 [&](const auto &entry) { return entry.directory == take.directory; });
    MemoryBlock afterRejection;
    requireLyria(retained != history.end() && retained->rejected &&
                     retained->brief.direction == take.brief.direction && retained->brief.scoreGuide==brief.scoreGuide &&
                     retained->brief.outputFormat == lyria::OutputFormat::wav &&
                     retained->returnedText == take.returnedText &&
                     retained->audio.loadFileAsData(afterRejection) && originalAudio == afterRejection,
                 "Rejecting a take lost its original audio, brief, or label");
    requireLyria(lyria::setRejected(tmp, take, false).wasOk() && !take.rejected,
                 "Could not restore rejected take");
    const auto originalTakePath = take.directory.getChildFile("take.json");
    const auto originalTakeJson = originalTakePath.loadFileAsString();
    auto legacyTakeJson = JSON::parse(originalTakeJson);
    legacyTakeJson["brief"].getDynamicObject()->removeProperty("outputFormat");
    requireLyria(originalTakePath.replaceWithText(JSON::toString(legacyTakeJson)), "Could not write a legacy take fixture");
    history = lyria::library(tmp);
    retained = std::find_if(history.begin(), history.end(),
                            [&](const auto& entry) { return entry.directory == take.directory; });
    requireLyria(retained != history.end() && retained->brief.outputFormat == lyria::OutputFormat::mp3 &&
                     retained->audio.getFileName() == "source.wav",
                 "Legacy brief format was confused with the delivered audio format");
    requireLyria(originalTakePath.replaceWithText(originalTakeJson), "Could not restore take fixture metadata");

    lyria::Receipt receipt;
    const String fakeKey = "test-only-credential-abcxyz";
    auto redactedBrief=brief;redactedBrief.scoreGuide+=" "+fakeKey;
    requireLyria(lyria::beginReceipt(tmp, redactedBrief, receipt, fakeKey).wasOk() && receipt.path.existsAsFile(),
                 "Request receipt was not created");
    auto errorBody =
        JSON::parse(R"({"error":{"code":400,"status":"INVALID_ARGUMENT","message":"Invalid value"}})");
    errorBody["error"].getDynamicObject()->setProperty("message", "Invalid value " + fakeKey);
    auto reason = lyria::serviceError(errorBody, 400, fakeKey);
    requireLyria(!reason.contains(fakeKey), "Provider details leaked a credential");
    requireLyria(lyria::finishReceipt(receipt, "failed", reason).wasOk(),
                 "Could not retain rejected request");
    auto receiptText = receipt.path.loadFileAsString();
    auto record = JSON::parse(receiptText);
    requireLyria(!receiptText.contains(fakeKey) && record["status"].toString() == "failed" &&
                     record["brief"]["direction"].toString() == brief.direction &&
                     record["brief"]["outputFormat"].toString() == "audio/wav",
                 "Request history lost its brief/status or persisted a credential");
    lyria::Receipt success;
    requireLyria(lyria::beginReceipt(tmp, brief, success).wasOk() &&
                     lyria::finishReceipt(success, "completed", "", &variation, "fixture").wasOk() &&
                     JSON::parse(success.path)["takeId"].toString() == variation.directory.getFileName(),
                 "Completed request does not identify its take");
    auto saved = lyria::library(tmp);
    requireLyria(saved.size() == 2, "Generated takes were lost on reload");
    int index = -1;
    requireLyria(lyria::place(project, take, 8, -1, -1, index).wasOk() && index == 0 && project.bars == 3,
                 "Take placement or bar extension failed");
    lyria::Take placedSource;
    const auto& direct = project.tracks.front().clips.front();
    Clip unrelated;
    unrelated.name = direct.name;
    unrelated.file = "Sources/Audio/source.wav";
    requireLyria(lyria::hasPlacedTakeSource(direct) && lyria::readPlacedTakeSource(tmp, direct, placedSource).wasOk() &&
                     placedSource.audio == take.audio && placedSource.requestId == take.requestId &&
                     !lyria::hasPlacedTakeSource(unrelated) && lyria::readPlacedTakeSource(tmp, unrelated, placedSource).failed(),
                 "An older direct placement could not reveal its take or accepted a same-named unrelated source");
    auto comped = direct;
    const auto alternate = variation.audio.getRelativePathFrom(tmp).replaceCharacter('\\', '/');
    comped.takes = {{"base", direct.name, direct.file, 0., 0., take.duration},
                    {"alt", variation.brief.title, alternate, 0., 0., variation.duration}};
    requireLyria(lyria::readPlacedTakeLaneSource(tmp, comped, "alt", placedSource).wasOk() &&
                     placedSource.audio == variation.audio && placedSource.requestId == variation.requestId,
                 "A generated alternate lane was incorrectly attributed to the base generated source.");
    comped.takes.back().file = unrelated.file;
    requireLyria(lyria::placedTakeLaneSourcePath(comped, "alt").isEmpty() &&
                     lyria::readPlacedTakeLaneSource(tmp, comped, "alt", placedSource).failed(),
                 "Replacing a selected lane with unrelated audio retained its previous generated source.");
    {
        auto tempoFit=project;
        tempoFit.tempos={{8,120,true},{12,84,false}};
        requireLyria(lyria::setRejected(tmp,take,true).wasOk(),"Could not retain rejected fit fixture");
        int added=-1;requireLyria(lyria::fitToSection(tempoFit,take,{8.,12.},added).wasOk(),"Fit saved take to section");
        const auto& fitted=tempoFit.tracks[size_t(added)].clips.front();
        MemoryBlock bytes;
        requireLyria(fitted.beat==8 && fitted.length==4 && fitted.elastic.enabled && fitted.elastic.pitchSemitones==0 &&
                     std::abs(fitted.elastic.markers.back().sourceSeconds-take.duration)<1.e-8 &&
                     take.rejected && take.audio.loadFileAsData(bytes) && bytes==originalAudio,"Fit changed the library take or cropped its source");
        requireLyria(lyria::setRejected(tmp,take,false).wasOk(),"Restore rejection state");
    }
    int loopTrack=-1;
    requireLyria(lyria::place(project,take,2,-1,-1,loopTrack,.5).wasOk() && loopTrack==1 &&
        project.tracks[1].clips.front().beat==2 && project.tracks[1].clips.front().length==.5 &&
        take.audio.existsAsFile(),"Placing a generated take in a loop changed its source or ignored the range");
    auto appended = project;
    const auto existing = appended.tracks[0].clips[0].id;
    int appendedTrack = -1;
    requireLyria(lyria::place(appended, variation, 0., -1, -1, appendedTrack, 0., 0).wasOk() &&
                 appendedTrack == 0 && appended.tracks.size() == 2 && appended.tracks[0].clips.size() == 2 &&
                 appended.tracks[0].clips[0].id == existing && appended.tracks[0].clips[1].beat == 0. &&
                 appended.folder.getChildFile(appended.tracks[0].clips[1].file) == variation.audio,
                 "Adding to an existing audio track replaced its clips or lost the original generated media");
    requireLyria(lyria::place(appended, take, 0., -1, -1, appendedTrack, 0., 0).failed() &&
                 appended.tracks[0].clips.size() == 2,
                 "Adding to a populated destination silently covered an existing clip");
    auto oldFile = project.tracks[0].clips[0].file;
    auto& editable = project.tracks[0].clips[0];
    editable.name = "Edited bass";
    editable.clipGroupId = Uuid().toString();
    editable.length = .75;
    editable.offset = .125;
    editable.gain.trimDb = -5.f;
    editable.gain.inverted = true;
    editable.gain.nodes = {{0., -9., GainInterpolation::smooth}, {.375, 1.}};
    editable.gain.rideNodes = {{.125, -1.}, {.25, -4.}};
    editable.gain.fadeIn = {.0625, .25, FadeLaw::equalPower};
    editable.gain.fadeOut = {.375, .5, FadeLaw::smooth};
    const auto earlier = editable;
    requireLyria(lyria::place(project, variation, 0, 0, 0, index).wasOk(),
                 "Replacing a selected clip failed");
    auto &clip = project.tracks[0].clips[0];
    requireLyria(clip.beat == 8 && clip.length == .75 && clip.file != oldFile && clip.offset == 0. &&
                     clip.id == earlier.id && clip.name == earlier.name && clip.clipGroupId == earlier.clipGroupId &&
                     tmp.getChildFile(oldFile).existsAsFile(),
                 "Replacing a clip lost timing or the original take");
    const ConductorMap replacementClock(project);
    for (int frame = 0; frame < 256; ++frame)
    {
        const auto beat = clip.length * frame / 256.;
        requireLyria(std::abs(clipGain::gainAt(earlier, beat, replacementClock) -
                              clipGain::gainAt(clip, beat, replacementClock)) < 1.e-8,
                     "Replacing a cropped clip changed its visible gain, ride, polarity or fades");
    }
    {
        auto linked = project;
        auto& edited = linked.tracks[0].clips[0];
        auto neighbour = earlier;
        neighbour.id = Uuid().toString();
        neighbour.beat = 8.5;
        const auto pair = Uuid().toString();
        edited.gain.fadeOut = {.5, .75, FadeLaw::equalPower, true, pair};
        neighbour.gain.fadeIn = {0., .25, FadeLaw::equalPower, true, pair};
        linked.tracks[0].clips.push_back(neighbour);
        requireLyria(lyria::place(linked, take, 0, 0, 0, index).wasOk() &&
                         linked.tracks[0].clips[0].gain.fadeOut.pairId == pair &&
                         linked.tracks[0].clips[1].gain.fadeIn.pairId == pair,
                     "Replacing a source lost an editable crossfade pair");
        auto shortTake = take;
        shortTake.duration = .25;
        const auto held = sessionSnapshotDigest(linked);
        requireLyria(lyria::place(linked, shortTake, 0, 0, 0, index).failed() &&
                         sessionSnapshotDigest(linked) == held,
                     "A too-short replacement left a crossfade partially edited");
        auto& guarded = linked.tracks[0].clips[0];
        requireLyria(elastic::enable(guarded, ConductorMap(linked)).wasOk(), "Could not prepare a warped replacement target");
        const auto warp = sessionSnapshotDigest(linked);
        requireLyria(lyria::place(linked, take, 0, 0, 0, index).failed() && sessionSnapshotDigest(linked) == warp,
                     "Direct source replacement silently discarded the existing warp");
    }
    requireLyria(lyria::readPlacedTakeSource(tmp, clip, placedSource).wasOk() && placedSource.audio == variation.audio,
                 "A replaced clip revealed the previous take instead of its current saved source");
    requireLyria(lyria::place(project, variation, 0, 0, 40, index).failed(),
                 "Missing target clip was accepted");
    requireLyria(saveSession(project).wasOk(), "Failed to save generated clip");
    Session reopened;
    requireLyria(loadSession(sessionFile(project), reopened).wasOk() &&
                     tmp.getChildFile(reopened.tracks[0].clips[0].file).existsAsFile(),
                 "Generated clip did not survive project reopen");
    // Preserve other delivered performances even if one audio block in the response is incomplete.
    auto multi = audioResponse(wav);
    auto *blocks = multi["steps"][0]["content"].getArray();
    auto first = blocks->getReference(1).clone();
    blocks->add(first);
    auto malformed = first.clone();
    malformed.getDynamicObject()->setProperty("data", "bad!");
    blocks->add(malformed);
    lyria::Receipt multiReceipt;
    requireLyria(lyria::beginReceipt(tmp, brief, multiReceipt).wasOk(),
                 "Could not create multi-take receipt");
    lyria::Take primary;
    requireLyria(lyria::receive(tmp, brief, multi, primary, &multiReceipt).wasOk(),
                 "One malformed output suppressed usable audio");
    requireLyria(primary.outputOrdinal == 2 && primary.outputCount == 3 &&
                     multiReceipt.record["takeIds"].size() == 2 &&
                     multiReceipt.record["outputErrors"].size() == 1,
                 "Lost a delivered version or its output index");
    requireLyria(lyria::finishReceipt(multiReceipt, "completed", {}, &primary).wasOk() &&
                     lyria::library(tmp).size() == 4,
                 "Multi-take history did not survive reload");
    MemoryBlock mp3(StudioFixtureData::shortstereotone_mp3,(size_t)StudioFixtureData::shortstereotone_mp3Size);
    auto compressed=audioResponse(mp3);
    compressed["steps"][0]["content"][1].getDynamicObject()->setProperty("mime_type","audio/mpeg");
    lyria::Take compressedTake;
    auto decoded=lyria::receive(tmp,compactBrief,compressed,compressedTake);
    requireLyria(decoded.wasOk() && compressedTake.duration>.19 && compressedTake.duration<.40 &&
                   compressedTake.audio.getFileName()=="source.mp3" &&
                   compressedTake.brief.outputFormat == lyria::OutputFormat::mp3,
                 "Failed to retain and decode an actual Google-compatible stereo MP3 and its brief");
    requireLyria(lyria::setRejected(tmp,compressedTake,true).wasOk(),"Could not reject MP3 take");
    MemoryBlock recovered;
    requireLyria(compressedTake.audio.loadFileAsData(recovered) && recovered==mp3,"Rejecting compressed audio changed the source bytes");
    // Attach a short rejected performance to a trimmed clip whose comp already contains a different take.
    auto &compClip = project.tracks[0].clips[0];
    compClip.offset = .125;
    compClip.length = 1.5;
    const auto clipId = compClip.id, sourceFile = compClip.file;
    String prior, shortLane, repeat;
    bool added = false;
    requireLyria(lyria::attachAsTake(project, take, 0, 0, prior, added).wasOk() && added &&
                     comp::selectRange(compClip, prior, .9, 1.4, project.bpm).wasOk(),
                 "Could not create existing comp");
    const auto oldRange = compClip.compRanges.front();
    const auto receiptBefore = compressedTake.directory.getChildFile("take.json").loadFileAsString();
    requireLyria(lyria::attachAsTake(project, compressedTake, 0, 0, shortLane, added).wasOk() && added &&
                     compClip.takes.size() == 3 && compClip.id == clipId && compClip.file == sourceFile &&
                     compClip.beat == 8. && compClip.offset == .125 && compClip.length == 1.5 &&
                     compClip.compRanges.size() == 1 && compClip.compRanges[0].takeId == oldRange.takeId &&
                     compClip.compRanges[0].start == oldRange.start &&
                     compClip.compRanges[0].end == oldRange.end && compClip.takes.back().start == .125 &&
                     compClip.takes.back().offset == 0 &&
                     std::abs(compClip.takes.back().length - compressedTake.duration) < 1e-8 &&
                     tmp.getChildFile(compClip.takes.back().file) == compressedTake.audio,
                 "Attaching a generated take changed the existing comp or lost its alignment");
    requireLyria(lyria::attachAsTake(project, compressedTake, 0, 0, repeat, added).wasOk() && !added &&
                     shortLane == repeat && compClip.takes.size() == 3,
                 "Adding the same aligned performance twice duplicated its lane");
    requireLyria(comp::selectWhole(compClip, shortLane, project.bpm).wasOk(),
                 "Could not comp the short alternate");
    const auto *firstPart = comp::activeTake(compClip, .1, project.bpm);
    const auto *gap = comp::activeTake(compClip, .84, project.bpm);
    const auto *ending = comp::activeTake(compClip, 1.2, project.bpm);
    requireLyria(firstPart && firstPart->id == shortLane && gap && gap->id == compClip.takes.front().id &&
                     ending && ending->id == prior,
                 "Applying a short generated take overwrote the remainder of the comp");
    requireLyria(saveSession(project).wasOk() && loadSession(sessionFile(project), reopened).wasOk(),
                 "Generated comp did not reopen");
    const auto &restoredComp = reopened.tracks[0].clips[0];
    requireLyria(restoredComp.id == clipId && restoredComp.takes.size() == 3,
                 "Reopened generated comp lost clip or lane identity");
    MemoryBlock reopenedSource;
    requireLyria(reopened.folder.getChildFile(restoredComp.takes.back().file).loadFileAsData(reopenedSource) &&
                     reopenedSource == mp3,
                 "Portable generated source bytes changed");
    bool stillRejected = false;
    requireLyria(compressedTake.directory.getChildFile("take.json").loadFileAsString() == receiptBefore &&
                     lyria::readTakeRejection(tmp, compressedTake.directory.getChildFile(lyria::takeRejectionFilename),
                                              stillRejected).wasOk() && stillRejected,
                 "Generated comp changed rejection status or metadata");
    requireLyria(lyria::attachAsTake(project, compressedTake, 0, 45, repeat, added).failed() &&
                     compClip.takes.size() == 3,
                 "Invalid generated take destination changed project");
    // Match a stable musical region and use a local completed fixture. No credentials or HTTP job are involved.
    Session named;named.folder=tmp.getChildFile("Section draft");named.name="Local song";named.bars=6;named.bpm=100.;
    named.tempos={{0,100,true},{12,190,false}};
    named.sections={{"private-intro-id","Intro",0},{"private-chorus-id","Unsent room label",4},{"private-coda-id","Coda",12}};
    named.loopStart=0;named.loopEnd=2;
    requireLyria(createLayout(named.folder).wasOk(),"named generation library");
    auto melody=makeTrack("midi","Section harp",0);Clip in;in.name="Included notes";in.beat=4.5;in.length=6;in.notes={{65,0,2,.7f}};melody.clips={in};
    auto outside=makeTrack("midi","Loop-only instrument",1);Clip pre;pre.length=2;pre.notes={{42,0,1,.6f}};outside.clips={pre};
    named.tracks={melody,outside};
    lyria::Brief matched;matched.direction="Play soft repeated chords.";
    requireLyria(lyria::matchNamedSection(named,named.sections[1].id,matched).wasOk() && matched.section &&
                 matched.section->startBeat==4 && matched.section->endBeat==12 && matched.section->bpm==matched.bpm &&
                 std::abs(matched.section->seconds-ConductorMap(named).secondsBetween(4.,12.))<1.e-10 &&
                 matched.seconds==roundToInt(matched.section->seconds),"named section snapshots mapped timing");
    const auto privateBody=JSON::toString(lyria::requestBody(matched));
    requireLyria(!privateBody.contains(matched.section->id) && !privateBody.contains(matched.section->name) &&
                 !privateBody.contains("startBeat") && !privateBody.contains("endBeat"),"section binding leaked into service payload");
    const auto guide=lyria::sectionScoreGuide(named,matched.section->id);
    requireLyria(guide.contains("Section harp") && guide.contains(matched.section->name) && !guide.contains(outside.name) &&
                 !guide.contains(matched.section->id),"named score follows selected region, not loop");
    matched.scoreGuide=guide;requireLyria(lyria::requestBody(matched)["input"].toString().contains(guide),"explicitly attached guide text");
    lyria::Receipt localReceipt;lyria::Take localTake;
    requireLyria(lyria::beginReceipt(named.folder,matched,localReceipt).wasOk() &&
                 lyria::receive(named.folder,matched,audioResponse(wav),localTake,&localReceipt).wasOk() &&
                 lyria::finishReceipt(localReceipt,"completed",{},&localTake).wasOk(),"offline named take/receipt fixture");
    auto reloaded=lyria::library(named.folder);requireLyria(reloaded.size()==1 && reloaded.front().brief.section.has_value(),"named take reload");
    const auto& target=*reloaded[0].brief.section;
    const auto fromHistory=JSON::parse(localReceipt.path)["brief"]["section"];
    requireLyria(target.id==matched.section->id && target.name==matched.section->name && target.startBeat==4 && target.endBeat==12 &&
                 fromHistory["id"].toString()==target.id && double(fromHistory["endBeat"])==12,"both local receipts preserve section provenance");
    named.sections[1].name="New section name";named.sections[1].beat=6;named.sections[2].beat=14;named.loopStart=18;named.loopEnd=20;
    Range<double> resultRange;requireLyria(lyria::matchedSectionBounds(named,reloaded[0].brief,resultRange).wasOk() &&
                  resultRange==Range<double>(6,14),"stable target follows renamed/moved section despite loop");
    int fit=-1;requireLyria(lyria::fitToSection(named,reloaded[0],resultRange,fit).wasOk() && named.tracks[size_t(fit)].clips[0].beat==6. &&
                 named.tracks[size_t(fit)].clips[0].length==8.,"complete take fitted to current named destination");
    auto lost=named;lost.sections[1].id="a-new-marker-with-the-same-name";lost.sections[1].name=target.name;
    resultRange={31,32};MemoryBlock latest;
    requireLyria(lyria::matchedSectionBounds(lost,reloaded[0].brief,resultRange).failed() && resultRange==Range<double>(31,32) &&
                 reloaded[0].audio.loadFileAsData(latest) && latest==wav,"deleted marker does not fall back to name or alter source");
    requireLyria(!take.brief.section && lyria::matchedSectionBounds(named,take.brief,resultRange).failed(),"legacy unbound takes remain usable");

    {
        auto edited = named;
        edited.bpm = 126.;
        edited.tempos = {{0., 126., true}, {10., 84., false}};
        const auto& savedTake = reloaded.front();
        lyria::ExcerptSource source;
        requireLyria(lyria::inspectExcerptSource(edited.folder, savedTake, source).wasOk() &&
                         source.frames == 44100 && source.sampleRate == 44100. && source.channels == 2,
                     "An excerpt did not use actual native source geometry");
        const lyria::ArrangementCue proposed{target.id, "Previous section name", {}, 200, 800};
        const juce::Range<int64> partial(12345, 32109);
        requireLyria(lyria::cueSourceFrames(proposed, source) == Range<int64>(8820, 35280) &&
                         lyria::cueSourceFrames({{}, {}, {}, 800, 1150}, source) == Range<int64>(35280, 44100) &&
                         lyria::cueSourceFrames({{}, {}, {}, 1100, 1150}, source).isEmpty(),
                     "Draft timing did not clamp to the returned audio's range");
        Range<double> destination;
        requireLyria(lyria::excerptDestination(edited, target.id, destination).wasOk() &&
                         destination == Range<double>(6., 14.) &&
                         lyria::excerptDestination(edited, {}, resultRange).wasOk() && resultRange == Range<double>(18., 20.) &&
                         lyria::excerptDestination(lost, target.id, resultRange).failed() && resultRange == Range<double>(18., 20.),
                     "Excerpt destination ignored the live section ID or loop");
        int excerptTrack = -1;
        const auto priorCount = edited.tracks.size();
        auto stale = source;
        ++stale.bytes;
        requireLyria(lyria::fitExcerpt(edited, savedTake, destination, {stale, partial}, excerptTrack).failed() &&
                         lyria::fitExcerpt(edited, savedTake, destination, {source, {1, 44101}}, excerptTrack).failed() &&
                         excerptTrack == -1 && edited.tracks.size() == priorCount,
                     "An invalid or changed excerpt left a partial arrangement edit");
        requireLyria(lyria::fitExcerpt(edited, savedTake, destination, {source, partial}, excerptTrack).wasOk() &&
                         excerptTrack == int(priorCount), "Could not fit the selected frames to a live section");
        const auto& clip = edited.tracks.back().clips.front();
        const ConductorMap clock(edited);
        const double first = partial.getStart() / source.sampleRate, end = partial.getEnd() / source.sampleRate;
        const double seconds = clock.secondsBetween(6., 14.);
        for (const auto beat : {6., 8., 10., 11., 14.})
        {
            const double mapped = first + (end - first) * clock.secondsBetween(6., beat) / seconds;
            requireLyria(std::abs(elastic::sourceAt(clip, beat - 6., clock) - mapped) < 1.e-10,
                         "Excerpt fit changed the source window or introduced uneven elapsed-time stretch");
        }
        requireLyria(clip.beat == 6. && clip.length == 8. && clip.elastic.enabled && clip.elastic.pitchSemitones == 0. &&
                         clip.offset == first && edited.folder.getChildFile(clip.file) == savedTake.audio,
                     "Fitted excerpt detached from its original take or lost pitch-preserving warp");
        elasticAudio::Asset rendered;
        requireLyria(elasticAudio::prepare(edited, clock, clip, rendered).wasOk() && rendered.audio &&
                         rendered.audio->lengthInSamples == std::llround(seconds * source.sampleRate),
                     "Excerpt renderer produced the wrong duration");
        AudioBuffer<float> audible(2, int(rendered.audio->lengthInSamples));
        requireLyria(rendered.audio->read(&audible, 0, audible.getNumSamples(), 0, true, true) &&
                         audible.getMagnitude(0, audible.getNumSamples()) == 0.f,
                     "Audio outside the selected source frames leaked into the fitted render");
        const reference::Source previewSource{savedTake.audio, source.sampleRate, source.frames, source.bytes,
                                              source.modified.toMilliseconds(), source.channels};
        const double shortIn = 1000. / source.sampleRate, shortOut = 1200. / source.sampleRate;
        String previewError;
        auto preview = reference::Player::openEncoded(previewSource, source.sampleRate,
                                                       {shortIn, shortOut, shortIn, false}, previewError, true);
        requireLyria(preview != nullptr, "Exact excerpt preview did not open");
        for (int i = 0; i < 250 && !preview->buffered() && !preview->failed(); ++i) Thread::sleep(2);
        requireLyria(preview->buffered(), "Exact excerpt preview did not finish reading");
        std::array<float, 512> left{}, right{};
        preview->render(left.data(), right.data(), int(left.size()));
        requireLyria(preview->ended() && std::abs(preview->position() - shortOut) < 1.e-10,
                     "Short excerpt preview played beyond its selected end");
        Session restored;
        MemoryBlock retained;
        if (auto savedSession = saveSession(edited); savedSession.failed())
            throw std::runtime_error(savedSession.getErrorMessage().toStdString());
        if (auto loadedSession = loadSession(sessionFile(edited), restored); loadedSession.failed())
            throw std::runtime_error(loadedSession.getErrorMessage().toStdString());
        const auto& restoredClip = restored.tracks.back().clips.front();
        requireLyria(std::llround(restoredClip.offset * source.sampleRate) == partial.getStart() &&
                         std::llround(restoredClip.elastic.markers.back().sourceSeconds * source.sampleRate) == partial.getEnd() &&
                         restored.folder.getChildFile(restoredClip.file) == savedTake.audio,
                     "Project recall lost excerpt frame positions or the collected path");
        requireLyria(savedTake.audio.loadFileAsData(retained) && retained == wav &&
                         JSON::parse(localReceipt.path)["takeId"].toString() == savedTake.directory.getFileName(),
                     "Fitting an excerpt modified its original audio or request provenance");

        auto draftTake = savedTake;
        draftTake.brief.section.reset();
        draftTake.brief.arrangement = {proposed};
        AudioDeviceManager devices;
        lyria::TakeExcerpt emitted;
        String emitterTarget;
        int emits = 0;
        TakeExcerptEditor editor(edited, draftTake, source, devices, {},
            [&](const lyria::TakeExcerpt& excerpt, const String& destinationId) {
                emitted = excerpt;
                emitterTarget = destinationId;
                ++emits;
                return Result::ok();
            });
        ComboBox* cue = nullptr;
        TextEditor *in = nullptr, *out = nullptr;
        Button* place = nullptr;
        for (auto* child : editor.getChildren())
        {
            if (child->getTitle() == "Source range from a submitted cue") cue = dynamic_cast<ComboBox*>(child);
            if (child->getTitle() == "Source in seconds") in = dynamic_cast<TextEditor*>(child);
            if (child->getTitle() == "Source out seconds") out = dynamic_cast<TextEditor*>(child);
            if (auto* button = dynamic_cast<Button*>(child); button && button->getButtonText() == "Fit excerpt") place = button;
        }
        requireLyria(cue && in && out && place, "Excerpt editor controls are missing");
        cue->setSelectedId(1, sendNotificationSync);
        place->onClick();
        requireLyria(emits == 1 && emitted.frames == Range<int64>(8820, 35280) && emitterTarget == target.id,
                     "Choosing a saved cue did not fill its source range and live destination");
        in->setText("0.250011", true);
        out->setText("0.76001", true);
        place->onClick();
        requireLyria(emits == 2 && emitted.frames == Range<int64>(11025, 33516) && emitterTarget == target.id,
                     "Fitting before text events were dispatched lost the user's exact range");
        out->setText("1.01", true);
        place->onClick();
        requireLyria(emits == 2, "Excerpt editor committed a range beyond the source");

        Range<int64> drafted;
        int draftCount = 0;
        TakeExcerptEditor inspected(edited, draftTake, source, devices, {}, {}, {}, {}, {}, partial,
            [&](Range<int64> frames) { drafted = frames; ++draftCount; });
        TextEditor *reviewIn = nullptr, *reviewOut = nullptr;
        Button* alternate = nullptr;
        for (auto* child : inspected.getChildren())
        {
            if (child->getTitle() == "Source in seconds") reviewIn = dynamic_cast<TextEditor*>(child);
            if (child->getTitle() == "Source out seconds") reviewOut = dynamic_cast<TextEditor*>(child);
            if (auto* button = dynamic_cast<Button*>(child); button && button->getButtonText() == "Draft alternate")
                alternate = button;
        }
        requireLyria(reviewIn && reviewOut && alternate, "The verified excerpt has no draft action or time controls");
        alternate->onClick();
        requireLyria(draftCount == 1 && drafted == partial, "The untouched excerpt lost the handoff source frames");
        reviewIn->setText("0.250011", true);
        reviewOut->setText("0.76001", true);
        alternate->onClick();
        requireLyria(draftCount == 2 && drafted == Range<int64>(11025, 33516),
                     "Drafting an alternate used the initial analysis or Reference range after editing In/Out");
        reviewOut->setText("1.01", true);
        alternate->onClick();
        requireLyria(draftCount == 2, "Drafting an alternate accepted frames outside the verified take");

        double capturedOffset = -1.;
        TakeExcerptEditor attach(edited, draftTake, source, devices, {}, {},
            TakeExcerptEditor::ClipTarget{"Pinned recording", .125,
                [&](const lyria::TakeExcerpt& range, double offset) {
                    emitted = range;
                    capturedOffset = offset;
                    ++emits;
                    return Result::ok();
                }});
        TextEditor *offset = nullptr, *takeIn = nullptr, *takeOut = nullptr;
        Button* addTake = nullptr;
        for (auto* child : attach.getChildren())
        {
            if (child->getTitle() == "Clip offset in beats") offset = dynamic_cast<TextEditor*>(child);
            if (child->getTitle() == "Source in seconds") takeIn = dynamic_cast<TextEditor*>(child);
            if (child->getTitle() == "Source out seconds") takeOut = dynamic_cast<TextEditor*>(child);
            if (auto* button = dynamic_cast<Button*>(child); button && button->getButtonText() == "Add as take") addTake = button;
        }
        requireLyria(offset && takeIn && takeOut && addTake && offset->getText() == "0.125",
                     "Take editor lost the playhead-derived alignment");
        offset->setText("0.1875", true);
        takeIn->setText("0.25", true);
        takeOut->setText("0.5", true);
        addTake->onClick();
        requireLyria(emits == 3 && capturedOffset == .1875 && emitted.frames == Range<int64>(11025, 22050),
                     "Take editor lost fresh source or alignment text on attach");
        Range<double> fittedRange;
        TakeExcerptEditor fit(edited, draftTake, source, devices, {}, {},
            TakeExcerptEditor::ClipTarget{"Fitted recording", .125, {}, 2.,
                [&](const lyria::TakeExcerpt& range, Range<double> beats) {
                    emitted = range;
                    fittedRange = beats;
                    ++emits;
                    return Result::ok();
                }});
        TextEditor *clipIn = nullptr, *clipOut = nullptr, *fittedIn = nullptr, *fittedOut = nullptr;
        Button* fitButton = nullptr;
        for (auto* child : fit.getChildren())
        {
            if (child->getTitle() == "Clip offset in beats") clipIn = dynamic_cast<TextEditor*>(child);
            if (child->getTitle() == "Clip out in beats") clipOut = dynamic_cast<TextEditor*>(child);
            if (child->getTitle() == "Source in seconds") fittedIn = dynamic_cast<TextEditor*>(child);
            if (child->getTitle() == "Source out seconds") fittedOut = dynamic_cast<TextEditor*>(child);
            if (auto* button = dynamic_cast<Button*>(child); button && button->getButtonText() == "Fit as take") fitButton = button;
        }
        requireLyria(clipIn && clipOut && fittedIn && fittedOut && fitButton && clipOut->getText() == "2",
                     "The fitted take editor could not show its target clip range");
        clipIn->setText("0.25", true);
        clipOut->setText("1.125", true);
        fittedIn->setText("0.25", true);
        fittedOut->setText("0.53", true);
        fitButton->onClick();
        requireLyria(emits == 4 && fittedRange == Range<double>(.25, 1.125) && emitted.frames == Range<int64>(11025, 23373),
                     "The fitted take editor lost just-edited source or clip boundaries");
        clipOut->setText("0.125", true);
        fitButton->onClick();
        requireLyria(emits == 4, "The fitted take editor accepted reversed clip boundaries");
        checkExcerptComp(edited, savedTake, {source, partial}, wav);
    }

    Session structure;
    structure.folder = tmp.getChildFile("Timed draft");
    structure.bars = 5;
    structure.bpm = 120.;
    structure.tempos = {{0, 120, true}, {4, 60, false}};
    structure.sections = {{"local-intro-id", "Intro", 0}, {"local-rise-id", "Montée", 4},
                          {"local-drop-id", "Drop", 8}, {"local-outro-id", "Outro", 12}};
    structure.songStart = 2.;
    structure.songEnd = 11.;
    structure.loopStart = 12.;
    structure.loopEnd = 16.;
    auto arrangement = matched;
    requireLyria(lyria::draftSongArrangement(structure, arrangement).wasOk() && !arrangement.section &&
                     arrangement.seconds == 9 && arrangement.bpm == 90.,
                 "Timed draft did not follow the cropped song range or tempo ramp");
    requireLyria(arrangement.direction == matched.direction && arrangement.scoreGuide == matched.scoreGuide &&
                     arrangement.arrangement.size() == 3 && arrangement.arrangement[0].startMs == 0 &&
                     arrangement.arrangement[0].endMs == 1622 && arrangement.arrangement[1].endMs == 5622 &&
                     arrangement.arrangement[2].endMs == 8622,
                 "Timed guide changed the authored brief or wrote incorrect relative timestamps");
    arrangement.arrangement.back().direction = "Play a syncopated bass";
    auto guideOnly = arrangement;
    guideOnly.direction.clear();
    guideOnly.scoreGuide.clear();
    requireLyria(lyria::requestBody(guideOnly)["input"].toString().startsWith(
                     "Create a musical performance following the timed arrangement."),
                 "Timed arrangement could not stand alone as the brief");
    auto timedInput = lyria::requestBody(arrangement)["input"].toString();
    requireLyria(timedInput.contains("[00:05.622 - 00:08.622] Drop: Play a syncopated bass") &&
                     !timedInput.contains("local-rise-id") && !timedInput.contains("Outro"),
                 "Edited direction was lost or out-of-range markers leaked into the brief");
    requireLyria(lyria::draftSongArrangement(structure, arrangement).wasOk() &&
                     lyria::requestBody(arrangement)["input"].toString() == timedInput,
                 "Refreshing an unchanged song duplicated or changed the timed instructions");
    lyria::Receipt structureReceipt;
    lyria::Take timedTake;
    requireLyria(lyria::beginReceipt(structure.folder, arrangement, structureReceipt).wasOk() &&
                     lyria::receive(structure.folder, arrangement, audioResponse(wav), timedTake, &structureReceipt).wasOk() &&
                     lyria::finishReceipt(structureReceipt, "completed", {}, &timedTake).wasOk() &&
                     JSON::parse(structureReceipt.path)["brief"]["direction"].toString() == arrangement.direction &&
                     JSON::parse(structureReceipt.path)["brief"]["arrangement"].isArray() &&
                     timedTake.brief.direction == arrangement.direction && !timedTake.brief.arrangement.empty(),
                 "Edited timed guide failed to survive take and receipt recall");
    const auto timedTakes = lyria::library(structure.folder);
    const auto original = std::find_if(timedTakes.begin(), timedTakes.end(),
                                       [&](const auto& take) { return take.directory == timedTake.directory; });
    requireLyria(original != timedTakes.end() && lyria::requestBody(original->brief)["input"].toString() == timedInput,
                 "Reuse brief lost the attached cue names, approved directions or exact timestamps");

    auto moved = structure;
    moved.sections[2].name = "Drop with swing";
    moved.sections[2].beat = 9.;
    auto refreshed = original->brief;
    requireLyria(lyria::draftSongArrangement(moved, refreshed).wasOk() &&
                     refreshed.arrangement.back().name == "Drop with swing" &&
                     refreshed.arrangement.back().startMs == 6622 &&
                     refreshed.arrangement.back().direction == "Play a syncopated bass" &&
                     lyria::requestBody(original->brief)["input"].toString() == timedInput,
                 "The cue direction did not follow the moved section or a retained brief changed");
    auto incompatible = refreshed;
    incompatible.seconds++;
    requireLyria(lyria::validateArrangement(incompatible).failed() &&
                     lyria::matchNamedSection(moved, "local-drop-id", refreshed).failed(),
                 "An inconsistent duration or competing section target was accepted");

    // Row changes and the commit may occur before TextEditor's queued notification.
    lyria::Brief applied;
    ArrangementGuideEditor editor(moved, refreshed, true, [&](lyria::Brief b) { applied = std::move(b); }, [] {});
    ListBox* rows = nullptr;
    TextEditor* cueDirection = nullptr;
    Button* attach = nullptr;
    Button* refresh = nullptr;
    for (auto* child : editor.getChildren())
    {
        if (auto* list = dynamic_cast<ListBox*>(child))
            rows = list;
        if (auto* text = dynamic_cast<TextEditor*>(child))
            cueDirection = text;
        if (auto* button = dynamic_cast<Button*>(child))
        {
            if (button->getButtonText() == "Attach arrangement")
                attach = button;
            if (button->getButtonText() == "Refresh from song")
                refresh = button;
        }
    }
    requireLyria(rows && cueDirection && attach && refresh, "Timed arrangement editor is missing a control");
    cueDirection->setText("Open with muted plucks", true);
    rows->selectRow(1);
    cueDirection->setText("Bring in the room", true);
    moved.sections[1].beat = 5.;
    refresh->onClick();
    attach->onClick();
    requireLyria(applied.arrangement.size() == 3 && applied.arrangement[0].endMs == 2622 &&
                     applied.arrangement[0].direction == "Open with muted plucks" &&
                     applied.arrangement[1].direction == "Bring in the room" &&
                     applied.arrangement.back().direction == "Play a syncopated bass",
                 "The editor lost recent cue edits when changing rows, refreshing or attaching");

    auto placed = moved;
    placed.songStart = 3.;
    placed.songEnd = 10.;
    Range<double> destination;
    int fittedTrack = -1;
    requireLyria(lyria::timedSongBounds(placed, original->brief, destination).wasOk() &&
                     destination == Range<double>(3., 10.) &&
                     lyria::fitToSection(placed, *original, destination, fittedTrack).wasOk(),
                 "Timed take fit used a stale or loop range");
    const auto& fitted = placed.tracks[size_t(fittedTrack)].clips.front();
    const ConductorMap fittedClock(placed);
    MemoryBlock fittedSource;
    requireLyria(fitted.beat == 3. && fitted.length == 7. && fitted.elastic.enabled &&
                     std::abs(elastic::sourceAt(fitted, 0., fittedClock)) < 1.e-8 &&
                     std::abs(elastic::sourceAt(fitted, fitted.length, fittedClock) - original->duration) < 1.e-8 &&
                     original->audio.loadFileAsData(fittedSource) && fittedSource == wav,
                 "Song-range fit did not use the complete original without modifying it");
    auto tooLong = structure;
    tooLong.bars = 100;
    tooLong.songEnd = -1.;
    auto originalDirection = arrangement.direction;
    requireLyria(lyria::draftSongArrangement(tooLong, arrangement).failed() &&
                     arrangement.direction == originalDirection && arrangement.seconds == 9 &&
                     lyria::requestBody(arrangement)["input"].toString() == timedInput,
                 "Out-of-range timestamp drafting changed the existing brief");
}
} // namespace studio
