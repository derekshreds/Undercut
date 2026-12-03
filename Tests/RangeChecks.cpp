#include "../Source/Engine/Engine.h"
#include "../Source/Model/Conductor.h"
#include "../Source/Model/CycleRecording.h"
#include "../Source/Model/Elastic.h"
#include "../Source/Model/StemBatch.h"
#include "../Source/Model/StemImport.h"
#include "AudioPerformanceChecks.h"
#include <array>
#include <cmath>
#include <filesystem>
#include <juce_audio_formats/juce_audio_formats.h>
#include <stdexcept>

namespace studio
{
namespace
{
using namespace juce;
constexpr int rate = 48000, samplesPerBeat = 12000, blockSize = 256;
double beat(double frame) { return frame / samplesPerBeat; }
void requireRange(bool condition, const String &message)
{
    if (!condition)
        throw std::runtime_error(("Timeline ranges: " + message).toStdString());
}
void requireOk(const String &error) { requireRange(error.isEmpty(), error); }
struct TemporaryProject
{
    File folder = File(String::fromUTF8(std::filesystem::temp_directory_path().u8string().c_str()))
                      .getChildFile("UndercutRange-" + Uuid().toString());
    TemporaryProject()
    {
        auto r = createLayout(folder);
        requireRange(r.wasOk(), r.getErrorMessage());
    }
    ~TemporaryProject() { folder.deleteRecursively(); }
};
float referenceSample(int channel, int frame)
{
    return (channel == 0 ? (frame % 251) - 125 : (frame % 193) - 96) / 256.f;
}
Session fixture(const File &folder)
{
    Session s;
    s.folder = folder;
    s.bpm = 240.;
    s.bars = 1;
    s.master = 1.f;
    auto audio = makeTrack("audio", "Index signal", 0);
    audio.gain = 1.f;
    audio.inserts.push_back({"eq"});
    Clip c;
    c.name = "Calibration";
    c.file = "Sources/Audio/Cal.wav";
    c.length = 4.;
    audio.clips.push_back(c);
    s.tracks.push_back(std::move(audio));
    AudioBuffer<float> source(2, rate);
    for (int ch = 0; ch < 2; ++ch)
        for (int i = 0; i < rate; ++i)
            source.setSample(ch, i, referenceSample(ch, i));
    std::unique_ptr<OutputStream> stream = folder.getChildFile(c.file).createOutputStream();
    auto options = AudioFormatWriterOptions().withSampleRate(rate).withNumChannels(2).withBitsPerSample(24);
    auto writer = stream ? WavAudioFormat().createWriterFor(stream, options) : nullptr;
    requireRange(writer && writer->writeFromAudioSampleBuffer(source, 0, rate), "Cannot write reference signal");
    return s;
}

// Only this synchronous device type is registered with the test manager. A block runs when the
// harness requests it, without opening hardware, consulting saved devices, or saving preferences.
class SyntheticDevice final : public AudioIODevice
{
  public:
    SyntheticDevice() : AudioIODevice("Generated stereo", "Range test driver") {}
    StringArray getInputChannelNames() override { return {"L", "R", "Input 3", "Input 4", "Input 5", "Input 6"}; }
    StringArray getOutputChannelNames() override { return {"L", "R"}; }
    Array<double> getAvailableSampleRates() override { return {(double)rate}; }
    Array<int> getAvailableBufferSizes() override { return {blockSize}; }
    int getDefaultBufferSize() override { return blockSize; }
    int getCurrentBufferSizeSamples() override { return blockSize; }
    double getCurrentSampleRate() override { return (double)rate; }
    int getCurrentBitDepth() override { return 24; }
    int getOutputLatencyInSamples() override { return outputLatency; }
    int getInputLatencyInSamples() override { return inputLatency; }
    int getXRunCount() const noexcept override { return driverXRuns; }
    String getLastError() override { return {}; }
    BigInteger getActiveOutputChannels() const override { return outputs; }
    BigInteger getActiveInputChannels() const override { return inputs; }
    String open(const BigInteger &in, const BigInteger &out, double, int) override
    {
        inputs = in;
        outputs = out;
        opened = true;
        return {};
    }
    bool isOpen() override { return opened; }
    void close() override { opened = false; }
    void start(AudioIODeviceCallback *c) override
    {
        callback = c;
        c->audioDeviceAboutToStart(this);
    }
    void stop() override
    {
        if (callback)
            callback->audioDeviceStopped();
        callback = nullptr;
    }
    bool isPlaying() override { return callback != nullptr; }
    int inputLatency=0,outputLatency=0;
    int driverXRuns=-1;
    std::int64_t inputClock=0;
    static float captureSample(std::int64_t frame,int channel)
    {
        return float((frame * (7 + 4 * channel) + 34) % 493 - 246) / 512.f;
    }
    AudioBuffer<float> process(int frames = blockSize)
    {
        requireRange(callback != nullptr, "Synthetic device callback is missing");
        AudioBuffer<float> out(2, frames), in(6, frames);
        std::array<const float*, 6> pointers{};
        int packed = 0;
        for (int channel = 0; channel < in.getNumChannels(); ++channel)
            if (inputs[channel])
            {
                for (int i = 0; i < frames; ++i) in.setSample(channel, i, captureSample(inputClock + i, channel));
                pointers[size_t(packed++)] = in.getReadPointer(channel);
            }
        inputClock += frames;
        callback->audioDeviceIOCallbackWithContext(pointers.data(), packed,
                                                   out.getArrayOfWritePointers(), 2, frames, {});
        return out;
    }

  private:
    AudioIODeviceCallback *callback = nullptr;
    BigInteger inputs, outputs;
    bool opened = false;
};
class SyntheticDriver final : public AudioIODeviceType
{
  public:
    SyntheticDriver() : AudioIODeviceType("Range test driver") {}
    void scanForDevices() override {}
    StringArray getDeviceNames(bool) const override { return {"Generated stereo"}; }
    int getDefaultDeviceIndex(bool) const override { return 0; }
    int getIndexOfDevice(AudioIODevice *, bool) const override { return 0; }
    bool hasSeparateInputsAndOutputs() const override { return true; }
    AudioIODevice *createDevice(const String &, const String &) override { return new SyntheticDevice(); }
};

void liveTransport(Session s)
{
    Engine engine;
    engine.devices().addAudioDeviceType(std::make_unique<SyntheticDriver>());
    requireOk(engine.startDevice(false));
    auto process = [&]
    {
        auto *device = dynamic_cast<SyntheticDevice *>(engine.devices().getCurrentAudioDevice());
        requireRange(device != nullptr, "Unexpected device selected");
        return device->process();
    };
    s.renderRate = 96000;
    s.renderBits = 32;
    s.songStart = beat(1507);
    s.songEnd = beat(13005);
    s.loopStart = beat(137);
    s.loopEnd = beat(349);
    s.loopEnabled = true;
    requireOk(engine.setSession(s));
    auto editor = engine.createEditor(0, 0);
    requireRange(editor != nullptr, "Test insert editor missing");
    const ScopeGuard closing{[&] { editor->processor.editorBeingDeleted(editor.get()); }};
    auto position = [&] { return (int)std::llround(engine.position() * samplesPerBeat); };
    engine.seek(0);
    engine.play();
    requireRange(position() == 137, "Play outside the loop did not start on its left locator");
    int cursor = 137;
    for (int pass = 0; pass < 5; ++pass)
    {
        const auto out = process();
        for (int i = 0; i < blockSize; ++i)
        {
            for (int ch = 0; ch < 2; ++ch)
                if (std::abs(out.getSample(ch, i) - referenceSample(ch, cursor)) > 0.000001f)
                    throw std::runtime_error(("Loop callback frame " + String(i) + " expected source frame " +
                                              String(cursor) + ", channel " + String(ch) + ", expected " +
                                              String(referenceSample(ch, cursor), 7) + ", received " +
                                              String(out.getSample(ch, i), 7))
                                                 .toStdString());
            if (++cursor == 349)
                cursor = 137;
        }
        requireRange(position() == cursor && engine.playing(), "Loop cursor escaped the half-open range");
    }
    auto hostPosition = editor->processor.getPlayHead()->getPosition();
    requireRange(hostPosition && hostPosition->getIsLooping() && hostPosition->getLoopPoints() &&
                     std::abs(hostPosition->getLoopPoints()->ppqStart - s.loopStart) < 1.e-8 &&
                     std::abs(hostPosition->getLoopPoints()->ppqEnd - s.loopEnd) < 1.e-8,
                 "Plug-in playhead did not receive the locators");
    s.loopStart = beat(1000);
    s.loopEnd = beat(1217);
    engine.setRanges(s);
    requireRange(position() == 1000, "Changing the loop during playback left the cursor outside it");
    requireRange(std::abs(process().getSample(1, 217) - referenceSample(1, 1000)) < .000001f,
                 "Edited loop did not wrap inside the callback");
    s.loopEnabled = false;
    engine.setRanges(s);
    engine.seek(beat(rate - 100));
    const auto tail = process();
    requireRange(std::abs(tail.getSample(0, 99) - referenceSample(0, rate - 1)) < .000001f &&
                     tail.getMagnitude(100, blockSize - 100) == 0.f,
                 "Non-loop playback stopped at an export locator or ran beyond the arrangement");
    requireRange(!engine.playing() && position() == rate, "Transport did not stop at the arrangement end");
    engine.play();
    requireRange(position() == 1507, "Play at the end did not restart at the song locator");
    engine.stop();
    s.loopEnabled = true;
    engine.setRanges(s);
    engine.seek(s.loopStart);
    const auto take = s.folder.getChildFile("Sources/Recordings/Long take.wav");
    requireOk(engine.beginRecording(take));
    for (int pass = 0; pass < 5; ++pass)
        process();
    requireRange(position() == 1000 + 5 * blockSize, "Loop playback interrupted a continuous recording");
    requireRange(std::abs(engine.endRecording() * rate - 5 * blockSize) < .001,
                 "Recorded WAV contains an incomplete take");
    WavAudioFormat wav;
    std::unique_ptr<AudioFormatReader> recorded(wav.createReaderFor(take.createInputStream().release(), true));
    requireRange(recorded && recorded->sampleRate == rate && recorded->bitsPerSample == 24 &&
                     !recorded->usesFloatingPointData,
                 "The export format altered a recorded source file");
    // Start late in the cycle and wrap more than once inside a device callback. The raw input clock
    // must stay monotonic while the backing track and the reported transport position loop.
    auto* device=dynamic_cast<SyntheticDevice*>(engine.devices().getCurrentAudioDevice());
    requireRange(device!=nullptr,"No capture device");
    device->inputLatency=37;device->outputLatency=58;device->inputClock=0;
    constexpr int loopIn=1000,loopOut=1217,start=1159,period=loopOut-loopIn,correction=102;
    engine.seek(beat(start));
    const auto raw=s.folder.getChildFile("Sources/Recordings/Five passes.wav");
    requireOk(engine.beginRecording(raw,{true,true,7}));
    requireRange(captureReceipt(raw).existsAsFile() && !bool(JSON::parse(captureReceipt(raw)).getProperty("finished",true)),
                 "Cycle recovery clock was not saved when capture began");
    int backing=start;
    for(int b=0;b<4;++b)
    {
        auto block=process();
        for(int n=0;n<blockSize;++n)
        {
            requireRange(std::abs(block.getSample(0,n)-referenceSample(0,backing))<1.e-6,"Backing track did not wrap at the recorded sample");
            if(++backing==loopOut)backing=loopIn;
        }
        requireRange(position()==backing && engine.recordingProgress().frames==(b+1)*blockSize,"Loop cursor or capture clock drifted");
    }
    const auto capture=engine.finishAudioCapture();
    requireRange(capture.frames==1024 && capture.cycle && capture.compensation==correction && capture.startFrame==start &&
                  capture.samplesPerBeat==samplesPerBeat && capture.loopIn==loopIn && capture.loopOut==loopOut,"Cycle capture clock");
    const auto passes=capture.passes();
    requireRange(passes.size()==5 && passes[0].loopOffset==159 && passes[0].length==58 &&
                 passes[1].length==period && passes.back().length==213,"Partial cycle pass boundaries");
    std::unique_ptr<AudioFormatReader> source(wav.createReaderFor(raw.createInputStream().release(),true));
    requireRange(source && source->lengthInSamples==1024,"Cycle recording did not retain the complete raw input");
    AudioBuffer<float> recordedSignal(2,1024);source->read(&recordedSignal,0,1024,0,true,true);
    for(int n=0;n<1024;++n)
        requireRange(std::abs(recordedSignal.getSample(0,n)-SyntheticDevice::captureSample(n,0))<2.e-7f,"Raw recording was trimmed, repeated or dropped");
    int consumed=correction;
    for(const auto& p:passes)
    {
        requireRange(p.fileStart==consumed && p.loopOffset+ p.length<=period,"Cycle source crosses a pass boundary");
        consumed+=int(p.length);
    }
    requireRange(consumed==1024,"Final partial take missing");
    AudioCapture recovered;
    requireRange(readCaptureReceipt(raw,recovered).wasOk() && recovered.frames==capture.frames &&
                 recovered.compensation==correction && recovered.passes().size()==passes.size(),"Capture receipt recovery");
    auto partial=JSON::parse(captureReceipt(raw));partial.getDynamicObject()->setProperty("finished",false);
    partial.getDynamicObject()->setProperty("frames",0);
    requireRange(captureReceipt(raw).replaceWithText(JSON::toString(partial)) &&
                 readCaptureReceipt(raw,recovered).wasOk() && recovered.frames==1024,"Interrupted receipt must use readable WAV frames");
    engine.seek(beat(loopOut+50));const auto next=s.folder.getChildFile("Sources/Recordings/Fresh loop.wav");
    requireOk(engine.beginRecording(next,{true,false,0}));process();
    auto noLatency=engine.finishAudioCapture();
    requireRange(noLatency.startFrame==loopIn && noLatency.compensation==0 && noLatency.passes().size()==2 &&
                 noLatency.passes()[0].length==period,"Loop-in capture or compensation bypass");

}

AudioBuffer<float> bounce(Engine &engine, const Session &s, int stem, bool loop, const File &file)
{
    requireOk(engine.exportAudio(s, file, stem, loop));
    WavAudioFormat format;
    std::unique_ptr<AudioFormatReader> reader(format.createReaderFor(file.createInputStream().release(), true));
    requireRange(reader && reader->numChannels == 2 && reader->bitsPerSample == (unsigned)s.renderBits &&
                     reader->sampleRate == s.renderRate && reader->usesFloatingPointData == (s.renderBits == 32),
                 "Invalid ranged WAV");
    AudioBuffer<float> result(2, (int)reader->lengthInSamples);
    requireRange(reader->read(&result, 0, result.getNumSamples(), 0, true, true), "Cannot read ranged WAV");
    return result;
}
void exportTails(Session s)
{
    Engine e;
    const auto dest = s.folder.getChildFile("Mixdowns/Tail check.wav");
    s.renderBits = 32;
    s.loopStart = .25;
    s.loopEnd = 1.5;
    s.songEnd = 1.5;
    s.exportTailSeconds = .625;
    auto &source = s.tracks.front();
    auto room = makeTrack("return", "Shared room", 1);
    room.gain = 1;
    room.inserts.push_back({"reverb"});
    source.sends.push_back({room.id, .4f, false, true});
    auto keys = makeTrack("midi", "Lingering note", 2);
    keys.instrument = "synth";
    Clip notes;
    notes.length = 4;
    notes.notes = {{60, .28, 3.2, .6f}, {79, 1.56, 1., 1.f}};
    keys.clips.push_back(notes);
    keys.sends.push_back({room.id, .25f, false, true, {{.5, .25f}, {2.5, 1.25f}}});
    room.automation = {{.5, 1.f}, {2.5, .5f}};
    s.tracks.push_back(room);
    s.tracks.push_back(keys);
    auto clipped = s;
    clipped.bars = 3;
    clipped.tracks[0].clips[0].length = 1.5;
    clipped.tracks[2].clips[0].length = 1.5;
    clipped.tracks[2].sends[0].automation = {{.5, .25f}, {1.5, .75f}};
    clipped.tracks[1].automation = {{.5, 1.f}, {1.5, .75f}};
    clipped.exportTailSeconds = 0;
    clipped.songStart = s.loopStart;
    clipped.songEnd = s.loopEnd + s.exportTailSeconds * s.bpm / 60.;
    for (int target : {-1, 0, 1, 2})
    {
        auto trial = bounce(e, s, target, true, dest);
        auto ref = bounce(e, clipped, target, false, dest);
        requireRange(trial.getNumSamples() == ref.getNumSamples(), "Extra WAV tail duration");
        double error = 0;
        for (int c = 0; c < 2; ++c)
            for (int i = 0; i < trial.getNumSamples(); ++i)
                error = std::max(error, std::abs(double(trial.getSample(c, i)) - ref.getSample(c, i)));
        requireRange(error < 2.e-6,
                     "The WAV tail includes later clips, new MIDI notes or a truncated release");
        int end = roundToInt((s.loopEnd - s.loopStart) * 60. / s.bpm * s.renderRate);
        if (target == 0)
            requireRange(trial.getMagnitude(end, trial.getNumSamples() - end) < 1.e-5f,
                         "Dry clip bled into tail");
        if (target == 1 || target == 2)
            requireRange(trial.getRMSLevel(0, end, 4096) > 1.e-6f, "Expected FX or note tail is silent");
    }
    requireRange(saveSession(s).wasOk(), "Cannot save WAV tail");
    Session copy;
    requireRange(loadSession(sessionFile(s), copy).wasOk() && copy.exportTailSeconds == s.exportTailSeconds,
                 "WAV tail recall");
}

void batchPublication(Session s)
{
    const File target = s.folder.getChildFile("Stems/Production delivery");
    juce::File scratch;
    {
        StemBatch batch;
        requireRange(batch.begin(s, target, false, false).wasOk() && batch.size() == 1,
                     "Cannot open fresh stem batch");
        scratch = batch.wav(0).getParentDirectory();
        requireRange(!target.exists() && batch.publish().failed(), "Incomplete batch was published");
        Engine e;
        requireOk(e.exportAudio(s, batch.wav(0), 0));
        requireRange(batch.publish([] { return true; }).failed() && !target.exists(),
                     "Canceling checksum publication exposed a stem batch");
        requireRange(target.createDirectory().wasOk(), "Cannot simulate concurrent delivery");
        auto sentinel = target.getChildFile("Approved notes.txt");
        requireRange(sentinel.replaceWithText("retained") && batch.publish().failed() &&
                         sentinel.loadFileAsString() == "retained" &&
                         !target.getChildFile("Stems.json").exists(),
                     "Stem batch replaced a concurrent delivery");
    }
    requireRange(!scratch.exists(), "Failed stem staging was not retired");
    StemBatch next;
    requireRange(next.begin(s, target, false, false).failed(), "Existing delivered directory was accepted");
}

void stemSetImport(Session producer)
{
    producer.name = "Producer mix";
    producer.renderBits = 32;
    producer.loopStart = .25;
    producer.loopEnd = 2.5;
    producer.exportTailSeconds = .125;
    auto room = makeTrack("audio", "Room print", 1);
    room.gain = .5f;
    room.clips = producer.tracks.front().clips;
    room.clips.front().id = Uuid().toString();
    producer.tracks.push_back(std::move(room));
    const auto delivery = producer.folder.getChildFile("Stems/Producer delivery");
    StemBatch batch;
    Engine engine(false);
    requireRange(batch.begin(producer, delivery, true, true).wasOk(), "Start handoff export");
    requireOk(engine.exportMasterFeeds(producer, batch, true));
    requireRange(batch.publish().wasOk(), "Publish handoff export");
    const auto map = delivery.getChildFile("Stems.json");
    const auto originalMap = map.loadFileAsString();

    Session received;
    received.name = "Receiver mix";
    received.folder = producer.folder.getChildFile("Receiver");
    received.bpm = 100.;
    received.master = 1.f;
    received.renderBits = 32;
    constexpr double at = 2.75;
    stemImport::Prepared import;
    auto prepared = stemImport::prepare(received, map, at, import);
    requireRange(prepared.wasOk() && import.stemCount == 2 && import.firstTrack == 1 && import.masterInputs,
                 prepared.getErrorMessage());
    auto& tracks = import.arrangement.tracks;
    requireRange(tracks.size() == 4 && tracks[0].type == "group" && tracks[0].gain == 1.f &&
                     tracks[1].name == "Index signal" && tracks[2].name == "Room print" &&
                     tracks[1].outputId == tracks[0].id && tracks[2].outputId == tracks[0].id &&
                     tracks[3].mute && tracks[3].outputId.isEmpty(), "Handoff lost alignment mixer, stem names or muted reference");
    for (size_t index = 1; index < tracks.size(); ++index)
    {
        const auto& clip = tracks[index].clips.front();
        const auto length = ConductorMap(import.arrangement).secondsBetween(clip.beat, clip.beat + clip.length);
        requireRange(clip.beat == at && clip.timeLocked && tracks[index].gain == 1.f &&
                      std::abs(length - .6875) < 1.e-9, "Handoff did not place sample-aligned native audio");
        requireRange(!received.folder.getChildFile(clip.file).exists(), "A prepared stem appeared before publication");
    }
    requireRange(import.publish().wasOk(), "Publish handoff media");
    import.keep();
    auto finished = import.arrangement;
    finished.loopStart = at;
    finished.loopEnd = at + tracks[1].clips[0].length;
    const auto bounced = received.folder.getChildFile("Received pre-master.wav");
    requireOk(engine.exportAudio(finished, bounced, -1, true, true));
    WavAudioFormat wav;
    const auto read = [&](const File& file) {
        std::unique_ptr<AudioFormatReader> reader(wav.createReaderFor(file.createInputStream().release(), true));
        requireRange(reader && reader->numChannels == 2 && reader->lengthInSamples == 33000, "Bad recalled stem length");
        AudioBuffer<float> samples(2, int(reader->lengthInSamples));
        requireRange(reader->read(&samples, 0, samples.getNumSamples(), 0, true, true), "Cannot read recalled stem");
        return samples;
    };
    const auto reference = read(delivery.getChildFile("Reference/Pre-master.wav"));
    const auto mix = read(bounced);
    for (int ch = 0; ch < 2; ++ch)
        for (int frame = 0; frame < reference.getNumSamples(); ++frame)
            requireRange(std::abs(mix.getSample(ch, frame) - reference.getSample(ch, frame)) < 3.e-7f,
                         "Unity handoff group did not reconstruct its pre-master reference");

    const auto sources = received.folder.getChildFile("Sources/Audio");
    {
        stemImport::Prepared denied;
        bool stop = false;
        auto cancelled = stemImport::prepare(received, map, at, denied, [&] { return stop; },
            [&](const String&, int64, int64) { stop = true; });
        requireRange(cancelled.getErrorMessage() == "Stem set import canceled.", "Canceled collection was accepted");
    }
    requireRange(sources.findChildFiles(File::findDirectories, false).size() == 1, "Canceled collection left stem copies");
    const auto metadata = JSON::parse(map);
    auto entries = metadata.getProperty("tracks", {});
    (*entries.getArray())[1].getDynamicObject()->setProperty("file", "../Other.wav");
    requireRange(map.replaceWithText(JSON::toString(metadata, false)), "Prepare path test");
    auto bad = stemImport::Prepared{};
    requireRange(stemImport::prepare(received, map, at, bad).failed() &&
                 sources.findChildFiles(File::findDirectories, false).size() == 1,
                 "An invalid stem path created an arrangement or collected files");
    requireRange(map.replaceWithText(originalMap), "Restore track map");

    const auto missing = delivery.getChildFile("02 Room print.wav");
    {
        MemoryBlock originalBytes;
        requireRange(missing.loadFileAsData(originalBytes), "Read the original handoff WAV");
        auto changed = originalBytes;
        auto* bytes = static_cast<juce::uint8*>(changed.getData());
        bytes[changed.getSize() - 1] ^= 1;
        requireRange(missing.replaceWithData(changed.getData(), changed.getSize()), "Edit PCM without changing its size");
        {
            stemImport::Prepared refused;
            requireRange(stemImport::prepare(received, map, at, refused).getErrorMessage().contains("checksum"),
                         "Same-length edited stem audio kept its original identity");
        }
        requireRange(sources.findChildFiles(File::findDirectories, false).size() == 1 &&
                         missing.replaceWithData(originalBytes.getData(), originalBytes.getSize()),
                     "Checksum refusal left copies or could not restore the fixture");
    }
    const auto renamed = missing.getSiblingFile("Temporarily moved.wav");
    requireRange(missing.moveFileTo(renamed), "Prepare missing stem test");
    auto incomplete = stemImport::Prepared{};
    requireRange(stemImport::prepare(received, map, at, incomplete).failed() &&
                 sources.findChildFiles(File::findDirectories, false).size() == 1,
                 "A missing stem left a partially collected set");
    requireRange(renamed.moveFileTo(missing), "Restore renamed stem");

    producer.renderBits = 24;
    const auto prints = producer.folder.getChildFile("Stems/Channel prints");
    StemBatch channelBatch;
    requireRange(channelBatch.begin(producer, prints, false, true).wasOk(), "Start overlapping print export");
    for (int i = 0; i < channelBatch.size(); ++i)
        requireOk(engine.exportAudio(producer, channelBatch.wav(i), channelBatch.track(i), true));
    requireRange(channelBatch.publish().wasOk(), "Publish overlapping print export");
    const auto channelMap = prints.getChildFile("Stems.json");
    {
        stemImport::Prepared channels;
        requireRange(stemImport::prepare(received, channelMap, at, channels).wasOk() && !channels.masterInputs &&
                     channels.arrangement.tracks.size() == 3 && channels.arrangement.tracks[1].mute &&
                     channels.arrangement.tracks[2].mute, "Overlapping channel prints were not recalled as muted audio tracks");
    }
    const auto wrong = prints.getChildFile("02 Room print.wav");
    requireRange(wrong.deleteFile() && producer.folder.getChildFile(producer.tracks.front().clips.front().file).copyFileTo(wrong),
                 "Prepare mismatched WAV duration test");
    stemImport::Prepared misaligned;
    requireRange(stemImport::prepare(received, channelMap, at, misaligned).getErrorMessage().contains("frame count") &&
                 sources.findChildFiles(File::findDirectories, false).size() == 1,
                 "A WAV outside the set's common frame range was imported");

    const auto shared = delivery.getChildFile("Reference/Pre-master.wav");
    const auto bass = delivery.getChildFile("01 Index signal.wav");
    const auto original = producer.folder.getChildFile(producer.tracks.front().clips.front().file);
    stemImport::ExternalReview invalidShape;
    requireRange(stemImport::inspectExternal({bass, original}, invalidShape).getErrorMessage().contains("frame count"),
                 "External WAV stems with different native lengths passed review");
    stemImport::ExternalReview equal;
    requireRange(stemImport::inspectExternal({bass, missing, shared}, equal).wasOk() &&
                     equal.frames == 33000 && equal.sampleRate == rate, "Equal external WAVs did not pass frame-clock review");
    auto timed = received;
    timed.folder = producer.folder.getChildFile("New arrangement");
    timed.tempos = {{0.,100.,true},{4.,142.,false}};
    stemImport::Prepared external;
    const auto placed = stemImport::prepareExternal(timed, equal, 2, "Layered bass", at, external);
    requireRange(placed.wasOk() && external.stemCount == 2 && external.referenceTrack == 3 &&
                     external.arrangement.tracks[0].name == "Layered bass", placed.getErrorMessage());
    const auto& imported = external.arrangement.tracks;
    auto elapsed = ConductorMap(external.arrangement);
    for (size_t i = 1; i < imported.size(); ++i)
    {
        const auto& item = imported[i].clips.front();
        requireRange(item.beat == at && item.timeLocked && imported[i].mute == (i == 3) &&
                         std::abs(elapsed.secondsBetween(item.beat, item.beat+item.length) - .6875) < 1.e-10,
                     "External stems or reference lost common alignment over a changing tempo");
    }
    requireRange(external.publish().wasOk(), "Could not commit the aligned external WAVs");
    external.keep();
    auto rendered = external.arrangement;
    rendered.loopStart = at;
    rendered.loopEnd = at + imported[1].clips.front().length;
    const auto folded = timed.folder.getChildFile("External sum.wav");
    requireOk(engine.exportAudio(rendered, folded, -1, true, true));
    const auto sum = read(folded);
    for (int channel = 0; channel < sum.getNumChannels(); ++channel)
        for (int frame = 0; frame < sum.getNumSamples(); ++frame)
            requireRange(std::abs(sum.getSample(channel, frame) - reference.getSample(channel, frame)) < 3.e-7f,
                         "External stems no longer re-sum at the same sample frame");
    const auto moved = missing.getSiblingFile("Moved after review.wav");
    requireRange(missing.moveFileTo(moved), "Could not change source identity after external WAV review");
    {
        stemImport::Prepared stale;
        requireRange(stemImport::prepareExternal(timed, equal, 2, "Refused", at, stale).failed(),
                     "An external WAV changed after review and was still imported");
    }
    requireRange(timed.folder.getChildFile("Sources/Audio").findChildFiles(File::findDirectories, false).size() == 1,
                 "A stale external stem set left a partial media directory");
}

void simultaneousStems(Session s)
{
    s.renderBits = 32;
    s.loopStart = .25;
    s.loopEnd = 2.7;
    s.exportTailSeconds = .25;
    s.master = .3f;
    s.masterPostFx.push_back({"limiter"});
    auto &source = s.tracks.front();
    source.gain = 1.8f;
    auto bus = makeTrack("group", "Drums", 1);
    bus.gain = .9f;
    bus.inserts.push_back({"compressor"});
    auto aux = makeTrack("return", "Room", 2);
    aux.gain = 1.f;
    aux.inserts.push_back({"reverb"});
    source.outputId = bus.id;
    source.sends.push_back({aux.id, .6f, false, true});
    s.tracks.push_back(bus);
    s.tracks.push_back(aux);
    auto dir = s.folder.getChildFile("Stems/Single pass");
    StemBatch batch;
    Engine e;
    requireRange(batch.begin(s, dir, true, true).wasOk(), "Cannot start simultaneous stem print");
    requireOk(e.exportMasterFeeds(s, batch, true));
    requireRange(batch.publish().wasOk(), "Cannot publish simultaneous stems");
    auto metadata = JSON::parse(dir.getChildFile("Stems.json"));
    auto map = metadata.getProperty("tracks", {});
    auto *entries = map.getArray();
    requireRange(bool(metadata.getProperty("sameRenderPass", false)) && entries && entries->size() == 2,
                 "Incorrect simultaneous track map");
    auto read = [&](File file) {
        WavAudioFormat wav;
        std::unique_ptr<AudioFormatReader> r(wav.createReaderFor(file.createInputStream().release(), true));
        requireRange(r && r->sampleRate == s.renderRate && r->numChannels == 2 && r->usesFloatingPointData,
                     "Bad float stem delivery");
        AudioBuffer<float> b(2, int(r->lengthInSamples));
        requireRange(r->read(&b, 0, b.getNumSamples(), 0, true, true), "Cannot read simultaneous track");
        return b;
    };
    auto printed = read(dir.getChildFile(metadata.getProperty("preMasterReference", {}).toString()));
    auto independent = s;
    independent.master = 1.f;
    independent.masterPostFx.clear();
    auto baseline =
        bounce(e, independent, -1, true, s.folder.getChildFile("Mixdowns/Independent pre-master.wav"));
    requireRange(printed.getNumSamples() == baseline.getNumSamples(), "Shared stem clock failed");
    auto sum = AudioBuffer<float>(2, printed.getNumSamples());
    sum.clear();
    for (const auto &entry : *entries)
    {
        auto stem = read(dir.getChildFile(entry.getProperty("file", {}).toString()));
        requireRange(stem.getNumSamples() == sum.getNumSamples() &&
                         double(entry.getProperty("samplePeakLinear", 0)) > 0.00001,
                     "Missing or misaligned audible feed");
        for (int c = 0; c < 2; ++c)
            sum.addFrom(c, 0, stem, c, 0, sum.getNumSamples());
    }
    for (int c = 0; c < 2; ++c)
        for (int n = 0; n < printed.getNumSamples(); ++n)
            requireRange(std::abs(printed.getSample(c, n) - sum.getSample(c, n)) < 3.e-7f &&
                             std::abs(printed.getSample(c, n) - baseline.getSample(c, n)) < 3.e-7f,
                         "Simultaneous master inputs do not reconstruct their pre-master reference");

    s.tracks.front().inserts.push_back({"saturator"});
    s.bpm = 120.;
    s.tempos = {{0., 120., true}, {3., 108., false}};
    const auto pair = s.folder.getChildFile("Mixdowns/Master comparison");
    LatencySnapshot latency;
    requireRange(e.renderLatencyReport(s, latency).wasOk() && latency && latency->channels.back().input > 0 &&
                     latency->total > latency->channels.back().input,
                 "Master comparison needs independent input and output clocks");
    requireOk(e.exportMasterComparison(s, pair, true));
    auto before = read(pair.getChildFile("Pre-master.wav"));
    auto after = read(pair.getChildFile("Master.wav"));
    const auto originallyMastered = bounce(e, s, -1, true, s.folder.getChildFile("Mixdowns/Regular master.wav"));
    const auto raw = s.folder.getChildFile("Mixdowns/Regular pre-master.wav");
    requireOk(e.exportAudio(s, raw, -1, true, true));
    const auto dry = read(raw);
    requireRange(before.getNumSamples() == after.getNumSamples() && before.getNumSamples() == dry.getNumSamples() &&
                     after.getNumSamples() == originallyMastered.getNumSamples() &&
                     before.getMagnitude(0, before.getNumSamples()) > after.getMagnitude(0, after.getNumSamples()),
                 "The cropped mastering pair lost its tail, alignment or audible change");
    for (int c = 0; c < 2; ++c)
        for (int n = 0; n < before.getNumSamples(); ++n)
            requireRange(before.getSample(c, n) == dry.getSample(c, n) &&
                             after.getSample(c, n) == originallyMastered.getSample(c, n),
                         "Single-pass mastering comparison moved compensated samples");
    requireRange(e.exportMasterComparison(s, pair, true).isNotEmpty() &&
                     pair.getChildFile("Master.wav").existsAsFile(),
                 "Master comparison replaced the first print");
}

void exportCrops(Session s)
{
    // A note that starts before the crop, its release tail and a changing insert require running the
    // full history. Seeking directly to a locator/retriggering a synth cannot reproduce these samples.
    auto keys = makeTrack("midi", "Held note", 1);
    keys.instrument = "vector";
    keys.gain = .4f;
    keys.pan = -.2f;
    Clip notes;
    notes.length = 4.;
    notes.notes = {{53, .03, 1.67, .78f}, {60, 1.18, 1.6, .58f}, {65, 2.12, .31, .7f}};
    keys.clips.push_back(notes);
    s.tracks.push_back(keys);
    s.master = .67f;
    s.masterInserts.push_back({"compressor"});
    ParameterLane lane;
    lane.instanceId = s.tracks[0].inserts[0].instanceId;
    lane.parameterId = "trim";
    lane.parameterName = "Output";
    lane.initialValue = .5f;
    lane.points = {{1.03, .8f}, {2.07, .37f}, {3.81, .72f}};
    s.tracks[0].parameterLanes.push_back(lane);
    s.songStart = beat(12413.3);
    s.songEnd = beat(36651.4);
    s.loopStart = beat(17777.7);
    s.loopEnd = beat(29377.7);
    auto full = s;
    full.songStart = 0;
    full.songEnd = -1;
    Engine engine;
    const auto file = s.folder.getChildFile("Mixdowns/Range check.wav");
    for (int stem : {-1, 0, 1})
    {
        auto whole = bounce(engine, full, stem, false, file);
        requireRange(whole.getNumSamples() == rate && whole.getMagnitude(0, rate) > .001f,
                     "Full comparison render is empty");
        for (bool loop : {false, true})
        {
            const int first = loop ? 17778 : 12413, end = loop ? 29378 : 36651;
            auto excerpt = bounce(engine, s, stem, loop, file);
            requireRange(excerpt.getNumSamples() == end - first, "Incorrect range duration");
            for (int ch = 0; ch < 2; ++ch)
                requireRange(std::equal(excerpt.getReadPointer(ch),
                                        excerpt.getReadPointer(ch) + excerpt.getNumSamples(),
                                        whole.getReadPointer(ch, first)),
                             "Ranged mix or stem differs from the 24-bit crop of its full render");
        }
    }
}

void exportFormats(Session s)
{
    auto &track = s.tracks[0];
    track.gain = 2.f;
    track.clips[0].file = "Sources/Audio/Headroom.wav";
    {
        std::unique_ptr<OutputStream> stream = s.folder.getChildFile(track.clips[0].file).createOutputStream();
        const auto options =
            AudioFormatWriterOptions().withSampleRate(rate).withNumChannels(2).withBitsPerSample(24);
        auto writer = stream ? WavAudioFormat().createWriterFor(stream, options) : nullptr;
        AudioBuffer<float> source(2, rate);
        std::fill_n(source.getWritePointer(0), rate, .75f);
        std::fill_n(source.getWritePointer(1), rate, -.6875f);
        requireRange(writer && writer->writeFromAudioSampleBuffer(source, 0, rate),
                     "Could not write headroom fixture");
    }
    s.songStart = .1373;
    s.songEnd = .6791;
    s.loopStart = .2019;
    s.loopEnd = .7607;
    Engine engine;
    const auto file = s.folder.getChildFile("Mixdowns/Format.wav");
    for (int hz : {44100, 48000, 88200, 96000})
        for (int bits : {16, 24, 32})
        {
            s.renderRate = hz;
            s.renderBits = bits;
            for (int stem : {-1, 0})
            {
                const bool useLoop = stem == 0;
                const auto first = useLoop ? s.loopStart : s.songStart, end = useLoop ? s.loopEnd : s.songEnd;
                const double framesPerBeat = hz * 60. / s.bpm;
                auto out = bounce(engine, s, stem, useLoop, file);
                requireRange(out.getNumSamples() ==
                                 std::llround(end * framesPerBeat) - std::llround(first * framesPerBeat),
                             "Locator samples were computed at the wrong export rate");
                // PCM saturates at full scale. IEEE float retains both signs of over-unity gain.
                const float positive = bits == 32 ? 1.5f : 1.f, negative = bits == 32 ? -1.375f : -1.f;
                requireRange(std::abs(out.getSample(0, 128) - positive) < .00005f &&
                                 std::abs(out.getSample(1, 128) - negative) < .00005f,
                             "Incorrect PCM clipping or floating-point WAV headroom");
            }
        }
    requireRange(saveSession(s).wasOk(), "Cannot save export settings");
    Session reopened;
    requireRange(loadSession(sessionFile(s), reopened).wasOk() && reopened.renderRate == s.renderRate &&
                     reopened.renderBits == s.renderBits,
                 "Export format did not survive reopening the project");
}
} // namespace

// Shared synchronous device harness for MIDI recording checks. No system audio or MIDI port is opened.
void withGeneratedAudioOutput(Engine& engine,const std::function<void(const std::function<juce::AudioBuffer<float>()>&)>& test)
{
    engine.devices().addAudioDeviceType(std::make_unique<SyntheticDriver>());
    requireOk(engine.startDevice(false));
    auto* output=dynamic_cast<SyntheticDevice*>(engine.devices().getCurrentAudioDevice());
    requireRange(output!=nullptr,"Synthetic output unavailable");
    test([&]{
        auto* current=dynamic_cast<SyntheticDevice*>(engine.devices().getCurrentAudioDevice());
        requireRange(current!=nullptr,"Synthetic output unavailable");
        return current->process();
    });
}
void withGeneratedMidiOutput(Engine& engine, const std::function<void(const std::function<void()>&)>& test)
{
    withGeneratedAudioOutput(engine,[&](const auto& audio){test([&]{audio();});});
}

void checkRangeRendering()
{
    TemporaryProject project;
    auto s = fixture(project.folder);
    liveTransport(s);
    exportCrops(s);
    exportFormats(s);
    exportTails(s);
    batchPublication(s);
    stemSetImport(s);
    simultaneousStems(s);
}

void checkAudioPerformanceCapture()
{
    testing::checkAudioPerformanceTiming();
    Engine engine(false);
    withGeneratedAudioOutput(engine, [&](const auto& audio) {
        auto *device = dynamic_cast<SyntheticDevice *>(engine.devices().getCurrentAudioDevice());
        requireRange(device != nullptr, "No synthetic device for performance capture");
        requireRange(engine.audioPerformanceReading().report()["driverSessionXRuns"].isVoid(),
                     "An unavailable driver xrun count was shown as zero");
        device->driverXRuns = 7;
        device->inputLatency = 24;
        device->outputLatency = 72;
        const auto idle = audio();
        engine.setAudioPerformanceCapture(true);
        const auto measured = audio();
        device->process(128);
        auto reading = engine.audioPerformanceReading();
        requireRange(reading.timing.active && reading.timing.callbacks == 2 && reading.timing.latestFrames == 128 &&
                     std::abs(reading.timing.latestDeadlineMs - 128000. / rate) < 1.e-8 &&
                     reading.bufferFrames == blockSize && reading.sampleRate == rate &&
                     reading.driverXRuns == 7 && reading.inputLatencyFrames == 24 && reading.outputLatencyFrames == 72 &&
                     measured.getMagnitude(0, measured.getNumSamples()) == idle.getMagnitude(0, idle.getNumSamples()),
                     "Performance capture measured the wrong block, driver or latency");
        const auto report = reading.report();
        requireRange(int(report["driverSessionXRuns"]) == 7 && int(report["callbacks"]) == 2 &&
                     int(report["lastCallbackFrames"]) == 128 && report["driver"].toString() == "Range test driver",
                     "Performance report changed the measurement");
        engine.resetAudioPerformanceCapture();
        reading = engine.audioPerformanceReading();
        requireRange(reading.timing.callbacks == 0 && reading.driverXRuns == 7,
                     "Reset changed a driver xrun count or retained old callbacks");
        audio();
        engine.setAudioPerformanceCapture(false);
        audio();
        requireRange(!engine.audioPerformanceReading().timing.active &&
                     engine.audioPerformanceReading().timing.callbacks == 1,
                     "Pausing the panel did not retain one completed callback");
        engine.devices().closeAudioDevice();
        requireRange(engine.audioPerformanceReading().deviceName.isEmpty() &&
                     engine.audioPerformanceReading().timing.callbacks == 0,
                     "A disconnected device left its timing visible");
    });
}

void checkAudioInputMonitoring()
{
    using Mode = AudioInputMonitorMode;
    TemporaryProject project;
    auto session = fixture(project.folder);
    session.renderBits = 32;
    auto group = makeTrack("group", "Tracking bus", 1);
    group.gain = .5f;
    auto mixReturn = makeTrack("return", "Tracking send", 2);
    mixReturn.gain = 1.f;
    auto& source = session.tracks.front();
    source.armed = true;
    source.gain = .5f;
    source.outputId = group.id;
    source.sends.push_back({mixReturn.id, .25f});
    session.tracks.push_back(std::move(group));
    session.tracks.push_back(std::move(mixReturn));
    session.loopStart = beat(27);
    session.loopEnd = beat(400);

    Engine engine(false);
    requireOk(engine.setSession(session));
    requireRange(engine.audioInputMonitorMode() == Mode::off && !engine.setAudioInputMonitorMode(Mode::input),
                 "no-device input monitor should start off");
    constexpr float mixGain = .375f; // .5 track through a .5 group, plus a .25 post-fader send.
    auto compare = [&](float actual, float expected, const String& detail) {
        requireRange(std::abs(actual - expected) < .000002f,
                     detail + " expected " + String(expected, 6) + " measured " + String(actual, 6));
    };
    withGeneratedAudioOutput(engine, [&](const auto& pull)
    {
        auto device = [&]() -> SyntheticDevice&
        {
            auto* current = dynamic_cast<SyntheticDevice*>(engine.devices().getCurrentAudioDevice());
            requireRange(current != nullptr, "synthetic input unavailable");
            return *current;
        };
        auto setup = engine.devices().getAudioDeviceSetup();
        setup.inputDeviceName = setup.outputDeviceName;
        setup.useDefaultInputChannels = false;
        setup.inputChannels.setRange(0, 2, true);
        requireOk(engine.devices().setAudioDeviceSetup(setup, false));
        requireRange(pull().getMagnitude(0, blockSize) == 0.f, "disabled input reached the monitor");

        requireRange(engine.setAudioInputMonitorMode(Mode::automatic), "could not enable input monitoring");
        const auto autoStart = device().inputClock;
        const auto armed = pull();
        compare(armed.getSample(0, 0), mixGain * SyntheticDevice::captureSample(autoStart, 0) / 240.f,
                "monitor input fade-in");
        compare(armed.getSample(1, 249), mixGain * SyntheticDevice::captureSample(autoStart + 249, 1),
                "stereo input through track and bus while stopped");

        engine.seek(0.);
        engine.play();
        const auto playback = pull();
        for (int c = 0; c < 2; ++c)
            compare(playback.getSample(c, 99), mixGain * referenceSample(c, 99), "Auto plays recorded clips");

        requireRange(engine.setAudioInputMonitorMode(Mode::input), "could not select always-on input");
        engine.setLoop(true);
        pull();
        for (int b = 0; b < 3; ++b)
        {
            const auto start = device().inputClock;
            const auto rolling = pull();
            for (int c = 0; c < 2; ++c)
                for (int i = 0; i < blockSize; ++i)
                    compare(rolling.getSample(c, i), mixGain * SyntheticDevice::captureSample(start + i, c),
                            "live input replaced audio clips across a transport wrap");
        }
        engine.stop();
        engine.setLoop(false);
        engine.seek(0.);

        requireRange(engine.setAudioInputMonitorMode(Mode::automatic), "could not restore Auto");
        const auto raw = project.folder.getChildFile("Sources/Audio/Recorded while monitoring.wav");
        requireOk(engine.beginRecording(raw));
        const auto captureStart = device().inputClock;
        pull();
        const auto duringRecord = pull();
        compare(duringRecord.getSample(1, 93), mixGain * SyntheticDevice::captureSample(captureStart + blockSize + 93, 1),
                "Auto monitors the source while recording");
        const auto captured = engine.finishAudioCapture();
        requireRange(captured.frames == 2 * blockSize, "dry take extent changed by monitoring");
        AudioFormatManager formats;
        formats.registerBasicFormats();
        std::unique_ptr<AudioFormatReader> reader(formats.createReaderFor(raw));
        AudioBuffer<float> recorded(2, 2 * blockSize);
        requireRange(reader && reader->numChannels == 2 &&
                     reader->read(&recorded, 0, recorded.getNumSamples(), 0, true, true), "could not decode dry take");
        for (int c = 0; c < 2; ++c)
            for (int i = 0; i < recorded.getNumSamples(); ++i)
                compare(recorded.getSample(c, i), SyntheticDevice::captureSample(captureStart + i, c), "input mix leaked into the recording");

        session.tracks[0].mute = true;
        engine.setMix(session);
        requireRange(pull().getMagnitude(0, blockSize) == 0.f, "muted channel leaked to monitors");
        session.tracks[0].mute = false;
        engine.setMix(session);
        setup.inputChannels.clear();
        setup.inputChannels.setBit(0);
        requireOk(engine.devices().setAudioDeviceSetup(setup, false));
        requireRange(engine.audioInputMonitorMode() == Mode::off && pull().getMagnitude(0, blockSize) == 0.f,
                     "device reconfiguration should disarm input monitoring");
        requireRange(engine.setAudioInputMonitorMode(Mode::input), "could not monitor mono input");
        const auto monoStart = device().inputClock;
        const auto mono = pull();
        for (int c = 0; c < 2; ++c)
            compare(mono.getSample(c, 249), mixGain * SyntheticDevice::captureSample(monoStart + 249, 0),
                    "mono input duplicated after recording tap");
        session.tracks[0].armed = false;
        engine.setMix(session);
        pull();
        requireRange(pull().getMagnitude(0, blockSize) == 0.f, "input continued after track disarm");
        session.tracks[0].armed = true;
        engine.setMix(session);

        const auto offline = project.folder.getChildFile("Mixdowns/Monitor on.wav");
        const auto reference = project.folder.getChildFile("Mixdowns/Monitor off.wav");
        requireOk(engine.exportAudio(session, offline));
        requireRange(engine.setAudioInputMonitorMode(Mode::off), "could not turn monitor off");
        requireOk(engine.exportAudio(session, reference));
        MemoryBlock a, b;
        requireRange(offline.loadFileAsData(a) && reference.loadFileAsData(b) && a == b,
                     "input monitor changed offline PCM");
    });
}

void checkRoutedAudioInputs()
{
    TemporaryProject project;
    auto s = fixture(project.folder);
    s.tracks.front().armed = true;
    const AudioInputRoute stereo{5, 1}, mono{3, -1};
    s.tracks.front().audioInput = stereo;
    s.loopStart = 0;
    s.loopEnd = beat(2000);
    s.loopEnabled = true;
    const auto saved = saveSession(s);
    requireRange(saved.wasOk(), saved.getErrorMessage());
    const auto manifest = sessionFile(s);
    auto data = JSON::parse(manifest);
    requireRange(int(data["version"]) == 18, "explicit inputs did not select the correct session schema");
    Session reopened;
    const auto loaded = loadSession(manifest, reopened);
    requireRange(loaded.wasOk() && reopened.tracks.front().audioInput == stereo, "ordered stereo route did not reopen");
    const auto bad = project.folder.getChildFile("Invalid input.undercut");
    auto row = data["tracks"].getArray()->getReference(0);
    row.getDynamicObject()->setProperty("audioInputChannels", Array<var>{6, 6});
    requireRange(bad.replaceWithText(JSON::toString(data)) && loadSession(bad, reopened).failed() &&
                 reopened.tracks.front().audioInput == stereo, "duplicate physical ports were accepted or altered the open session");

    Engine engine(false);
    requireOk(engine.setSession(reopened));
    auto compare = [](float actual, float expected, const String& context)
    {
        requireRange(std::abs(actual - expected) < 2.e-6f,
                     context + " expected " + String(expected, 6) + " measured " + String(actual, 6));
    };
    withGeneratedAudioOutput(engine, [&](const auto& pull)
    {
        auto setup = engine.devices().getAudioDeviceSetup();
        setup.inputDeviceName = setup.outputDeviceName;
        setup.useDefaultInputChannels = false;
        setup.inputChannels.clear();
        for (int port : {1, 3, 5}) setup.inputChannels.setBit(port);
        requireOk(engine.devices().setAudioDeviceSetup(setup, false));
        auto device = [&]() -> SyntheticDevice&
        {
            auto* result = dynamic_cast<SyntheticDevice*>(engine.devices().getCurrentAudioDevice());
            requireRange(result != nullptr, "synthetic input device missing");
            return *result;
        };
        requireRange(engine.setAudioInputMonitorMode(AudioInputMonitorMode::input), "cannot monitor a routed track");
        auto start = device().inputClock;
        const auto packed = pull();
        compare(packed.getSample(0, 252), SyntheticDevice::captureSample(start + 252, 5), "packed left from physical 6");
        compare(packed.getSample(1, 252), SyntheticDevice::captureSample(start + 252, 1), "packed right from physical 2");

        engine.setLoop(true);
        const auto stereoFile = project.folder.getChildFile("Sources/Audio/Ordered inputs.wav");
        requireOk(engine.beginRecording(stereoFile, {true, false, 0, stereo}));
        const auto recordStart = device().inputClock;
        for (int i = 0; i < 4; ++i) pull();
        const auto captured = engine.finishAudioCapture();
        AudioCapture receipt;
        const auto readReceipt = readCaptureReceipt(stereoFile, receipt);
        requireRange(captured.frames == 4 * blockSize && readReceipt.wasOk() && receipt.audioInput == stereo,
                     "cycle recording did not preserve explicit hardware routing");
        auto verifyPcm = [&](const File& file, AudioInputRoute route, int64 from, int length)
        {
            AudioFormatManager formats;
            formats.registerBasicFormats();
            std::unique_ptr<AudioFormatReader> reader(formats.createReaderFor(file));
            const int width = route.stereo() ? 2 : 1;
            requireRange(reader && int(reader->numChannels) == width && reader->lengthInSamples == length,
                         "routed capture encoding changed channel count or duration");
            AudioBuffer<float> pcm(width, length);
            requireRange(reader->read(pcm.getArrayOfWritePointers(), width, 0, length), "cannot decode routed capture");
            for (int ch = 0; ch < width; ++ch)
                for (int i = 0; i < length; ++i)
                    compare(pcm.getSample(ch, i), SyntheticDevice::captureSample(from + i, ch == 0 ? route.left : route.right),
                            "dry routed capture physical port");
        };
        verifyPcm(stereoFile, stereo, recordStart, 4 * blockSize);
        engine.setLoop(false);
        pull(); // settle after the stop reset before changing a sounding route

        reopened.tracks.front().audioInput = mono;
        engine.setMix(reopened);
        start = device().inputClock;
        const auto switched = pull();
        const auto old = SyntheticDevice::captureSample(start, 5);
        const auto replacement = SyntheticDevice::captureSample(start, 3);
        compare(switched.getSample(0, 0), old + (replacement - old) / 240.f, "route change crossfade");
        for (int ch = 0; ch < 2; ++ch)
            compare(switched.getSample(ch, 252), SyntheticDevice::captureSample(start + 252, 3), "routed mono monitor duplication");

        const auto monoFile = project.folder.getChildFile("Sources/Audio/Explicit mono.wav");
        requireOk(engine.beginRecording(monoFile, {false, false, 0, mono}));
        const auto monoStart = device().inputClock;
        pull();
        engine.finishAudioCapture();
        verifyPcm(monoFile, mono, monoStart, blockSize);

        const auto failed = project.folder.getChildFile("Sources/Audio/Missing input.wav");
        requireRange(engine.beginRecording(failed, {false, false, 0, {2, 3}}).contains("unavailable") && !failed.exists(),
                     "an unavailable explicit physical port silently used a different input");
        pull();
        reopened.tracks.front().audioInput = {2, 3};
        engine.setMix(reopened);
        const auto fadeStart = device().inputClock;
        device().process(64);
        const auto following = device().process(64);
        compare(following.getSample(0, 0), SyntheticDevice::captureSample(fadeStart + 64, 3) * (1.f - 65.f / 240.f),
                "missing route fades smoothly over short callback blocks");
        pull();
        requireRange(pull().getMagnitude(0, blockSize) == 0.f, "missing physical route left a live input audible");
    });
}

void checkSimultaneousAudioCapture()
{
    TemporaryProject project;
    auto session = fixture(project.folder);
    auto& stereo = session.tracks.front();
    stereo.armed = true;
    stereo.audioInput = {5, 1};
    auto mono = makeTrack("audio", "Mono mic", 1);
    mono.armed = true;
    mono.gain = 1.f;
    mono.audioInput = {3, -1};
    session.tracks.push_back(mono);
    session.loopStart = beat(27);
    session.loopEnd = beat(470);
    session.loopEnabled = true;

    Engine engine(false);
    requireOk(engine.setSession(session));
    withGeneratedAudioOutput(engine, [&](const auto& pull)
    {
        auto setup = engine.devices().getAudioDeviceSetup();
        setup.inputDeviceName = setup.outputDeviceName;
        setup.useDefaultInputChannels = false;
        setup.inputChannels.clear();
        for (int port : {1, 3, 5}) setup.inputChannels.setBit(port);
        requireOk(engine.devices().setAudioDeviceSetup(setup, false));
        auto* device = dynamic_cast<SyntheticDevice*>(engine.devices().getCurrentAudioDevice());
        requireRange(device != nullptr, "synthetic multitrack device missing");
        device->inputLatency = 11;
        device->outputLatency = 23;
        const auto folder = project.folder.getChildFile("Sources/Recordings");
        const auto target = [&](int index, const String& name)
        {
            const auto& t = session.tracks[size_t(index)];
            return AudioCaptureTarget{t.id, folder.getChildFile(name + ".wav"), t.audioInput};
        };

        const auto valid = target(0, "Reserved first");
        auto missing = target(1, "Unavailable second");
        missing.audioInput = {2, -1};
        requireRange(engine.beginAudioCaptures({valid, missing}).contains("unavailable") &&
                     !valid.file.exists() && !missing.file.exists(), "input preflight left a partial batch");
        const auto blocker = folder.getChildFile("Existing file");
        requireRange(blocker.replaceWithText("existing contents"), "cannot create rollback fixture");
        const AudioCaptureTarget unwritable{mono.id, blocker.getChildFile("Unwritable.wav"), mono.audioInput};
        requireRange(engine.beginAudioCaptures({valid, unwritable}).isNotEmpty() && !valid.file.exists() &&
                     blocker.loadFileAsString() == "existing contents", "writer setup did not roll back its own reservation");

        auto verify = [&](const RecordedAudioTake& take, int64 rawStart, int total)
        {
            AudioFormatManager formats;
            formats.registerBasicFormats();
            std::unique_ptr<AudioFormatReader> reader(formats.createReaderFor(take.file));
            const auto route = take.capture.audioInput;
            const int channels = route.stereo() ? 2 : 1;
            requireRange(reader && int(reader->numChannels) == channels && reader->lengthInSamples == total,
                         "a batch WAV changed its routed width or clock length");
            AudioBuffer<float> pcm(channels, total);
            requireRange(reader->read(pcm.getArrayOfWritePointers(), channels, 0, total), "cannot decode recorded batch file");
            for (int ch = 0; ch < channels; ++ch)
                for (int i = 0; i < total; ++i)
                    requireRange(std::abs(pcm.getSample(ch, i) - SyntheticDevice::captureSample(rawStart + i,
                        ch == 0 ? route.left : route.right)) < 2.e-7f, "batch writing crossed ports or dropped frames");
        };

        engine.setLoop(false);
        engine.seek(beat(103));
        requireOk(engine.beginAudioCaptures({target(0, "Stereo"), target(1, "Mono")}, {false, true, 5}));
        const auto started = device->inputClock;
        constexpr int frames = 449;
        device->process(193);
        pull();
        requireRange(engine.recordingProgress().frames == frames, "batch progress is not a shared clock");
        const auto continuous = engine.finishAudioCaptures();
        requireRange(continuous.size() == 2, "continuous stop did not produce both takes");
        for (size_t n = 0; n < continuous.size(); ++n)
        {
            const auto& take = continuous[n];
            requireRange(take.trackId == session.tracks[n].id && take.capture.frames == frames &&
                         take.capture.startFrame == 103 && take.capture.compensation == 39 &&
                         take.capture.audioInput == session.tracks[n].audioInput, "take did not retain the shared origin and its track route");
            verify(take, started, frames);
        }

        engine.setLoop(true);
        engine.seek(beat(123));
        requireOk(engine.beginAudioCaptures({target(0, "Cycle Stereo"), target(1, "Cycle Mono")}, {true, false, 0}));
        const auto cycleStart = device->inputClock;
        for (int block = 0; block < 4; ++block) pull();
        engine.devices().closeAudioDevice();
        const auto cycles = engine.finishAudioCaptures();
        requireRange(cycles.size() == 2 && engine.recordingError().contains("disconnected"), "disconnect did not retain the two completed inputs");
        auto edit = session;
        for (size_t n = 0; n < cycles.size(); ++n)
        {
            const auto& take = cycles[n];
            AudioCapture receipt;
            const auto result = readCaptureReceipt(take.file, receipt);
            requireRange(result.wasOk() && receipt.startFrame == 123 && receipt.loopIn == 27 && receipt.loopOut == 470 &&
                         receipt.frames == 4 * blockSize && receipt.audioInput == session.tracks[n].audioInput && receipt.passCount() == 3,
                         "cycle receipt lost partial passes, shared clock or input identity");
            verify(take, cycleStart, 4 * blockSize);
            int clip = -1;
            const auto placed = placeCycleRecording(edit, int(n), take.file, receipt, clip, false);
            requireRange(placed.wasOk() && clip >= 0, placed.getErrorMessage());
            const auto& region = edit.tracks[n].clips[size_t(clip)];
            const double local = elastic::sourceAt(region, beat(27) - region.beat, ConductorMap(edit));
            const auto path = take.file.getRelativePathFrom(edit.folder).replaceCharacter('\\', '/');
            const auto complete = std::find_if(region.takes.begin(), region.takes.end(), [&](const auto& lane) {
                return lane.file == path && std::llround(lane.offset * rate) == 347 &&
                       std::llround(lane.length * rate) == 443 && std::abs(lane.start - local) < 1.e-9;
            });
            requireRange(complete != region.takes.end() && std::any_of(region.compRanges.begin(), region.compRanges.end(),
                [&](const auto& range) { return range.takeId == complete->id; }), "complete pass did not align to the loop marker");
        }
        auto shortened = cycles.front().capture;
        shortened.alignedFrames = shortened.frames - 17;
        shortened.frames = *shortened.alignedFrames;
        const auto written = writeCaptureReceipt(cycles.front().file, shortened, false);
        AudioCapture aligned;
        requireRange(written.wasOk() && readCaptureReceipt(cycles.front().file, aligned).wasOk() &&
                     aligned.frames == shortened.frames, "recovery used samples outside the shared recording span");
        verify(cycles.front(), cycleStart, 4 * blockSize);
    });
}

static void checkRecordingCountIn()
{
    TemporaryProject project;
    auto session = fixture(project.folder);
    session.bpm = 180.;
    session.bars = 6;
    session.initialNumerator = 7;
    session.initialDenominator = 8;
    auto midi = makeTrack("midi", "Count-in keys", 1);
    midi.armed = true;
    session.tracks.push_back(midi);
    requireRange(!session.recordCountIn && saveSession(session).wasOk() &&
                     !JSON::parse(sessionFile(session)).hasProperty("recordCountIn"),
                 "older recording preferences did not default to Off");
    session.recordCountIn = true;
    Session reopened;
    requireRange(saveSession(session).wasOk() && loadSession(sessionFile(session), reopened).wasOk() &&
                     reopened.recordCountIn, "the project's count-in did not survive Save and Open");
    Engine engine(false);
    requireOk(engine.setSession(session));
    const auto folder = project.folder.getChildFile("Sources/Recordings");
    withGeneratedAudioOutput(engine, [&](const auto&)
    {
        auto setup = engine.devices().getAudioDeviceSetup();
        setup.inputDeviceName = setup.outputDeviceName;
        setup.useDefaultInputChannels = false;
        setup.inputChannels.setBit(0);
        setup.inputChannels.setBit(1);
        requireOk(engine.devices().setAudioDeviceSetup(setup, false));
        auto* device = dynamic_cast<SyntheticDevice*>(engine.devices().getCurrentAudioDevice());
        requireRange(device != nullptr, "count-in device missing");
        constexpr int pulseFrames = 8000, countFrames = 7 * pulseFrames, suffix = 19;
        const auto file = folder.getChildFile("Counted audio.wav");
        engine.setMetronome(false);
        engine.seek(0.);
        RecordingOptions options;
        options.countIn = true;
        options.audioInput = {0, 1};
        const auto rawStart = device->inputClock;
        requireOk(engine.beginRecording(file, options));
        requireRange(engine.recordCountInActive() && !engine.playing(), "the count-in started the arrangement");
        int done = 0;
        std::array<float, 7> clicks{};
        while (done < countFrames - 13)
        {
            const int n = std::min(countFrames - 13 - done, done % 2 ? 257 : 73);
            const auto output = device->process(n);
            for (int j = 0; j < n; ++j)
            {
                const int when = done + j;
                if (when % pulseFrames < 35)
                    clicks[size_t(when / pulseFrames)] = std::max(clicks[size_t(when / pulseFrames)],
                                                                 std::abs(output.getSample(0, j)));
            }
            done += n;
        }
        requireRange(engine.position() == 0. && engine.recordingProgress().frames == 0 &&
                         engine.recordCountInActive() &&
                         std::all_of(clicks.begin(), clicks.end(), [](float x) { return x > .04f; }) &&
                         clicks[0] > clicks[1] * 1.1f,
                     "the parked 7/8 count-in lost a click, its accent or its zero-write prefix");
        const auto crossing = device->process(13 + suffix);
        requireRange(!engine.recordCountInActive() && engine.playing() &&
                         engine.recordingProgress().frames == suffix &&
                         std::abs(engine.position() - suffix / 16000.) < 1.e-12,
                     "the first recording callback did not split at the exact sample");
        requireRange(std::abs(crossing.getSample(0, 13 + 9) - referenceSample(0, 9)) < 2.e-6f,
                     "the countdown forced the normal metronome on after the boundary");
        const auto record = engine.finishAudioCapture();
        AudioFormatManager formats;
        formats.registerBasicFormats();
        std::unique_ptr<AudioFormatReader> reader(formats.createReaderFor(file));
        AudioBuffer<float> pcm(2, suffix);
        requireRange(record.startFrame == 0 && record.frames == suffix && reader &&
                         reader->read(pcm.getArrayOfWritePointers(), 2, 0, suffix),
                     "the counted recording did not retain its exact first captured frames");
        for (int ch = 0; ch < 2; ++ch)
            for (int j = 0; j < suffix; ++j)
                requireRange(std::abs(pcm.getSample(ch, j) - SyntheticDevice::captureSample(rawStart + countFrames + j, ch)) < 2.e-7f,
                             "a count-in sample leaked into the audio take or the first sample was lost");

        const auto cancelled = folder.getChildFile("Canceled count-in.wav");
        engine.seek(0.);
        requireOk(engine.beginRecording(cancelled, options));
        engine.play();
        device->process(73);
        requireRange(!engine.playing() && engine.position() == 0. &&
                         engine.finishAudioCaptures().empty() && !cancelled.exists() && !engine.recordCountInActive(),
                     "stopping the audio count-in published an empty take");
        const auto rolling = folder.getChildFile("Rolling count-in preference.wav");
        engine.play();
        requireOk(engine.beginRecording(rolling, options));
        device->process(73);
        requireRange(!engine.recordCountInActive() && engine.finishAudioCapture().frames == 73,
                     "the count-in interrupted recording on rolling transport");

        engine.seek(0.);
        requireOk(engine.beginMidiRecording(true));
        for (int remaining = countFrames - 23; remaining > 0;)
        {
            const int n = std::min(remaining, 209);
            device->process(n);
            remaining -= n;
        }
        auto early = MidiMessage::noteOn(3, 44, uint8(110));
        auto atBoundary = MidiMessage::noteOn(7, 62, uint8(97));
        const auto now = Time::getMillisecondCounterHiRes() * .001;
        early.setTimeStamp(now - .2);
        atBoundary.setTimeStamp(now + .2); // The JUCE collector clamps it to the block's final sample.
        engine.sendMidiInput(early);
        engine.sendMidiInput(atBoundary);
        device->process(24); // Only its final sample belongs to the take.
        device->process(73);
        const auto performance = engine.endMidiPerformance();
        requireRange(performance.startBeat == 0. && performance.notes.size() == 1 &&
                         performance.notes.front().channel == 7 && performance.notes.front().pitch == 62 &&
                         performance.notes.front().beat == 0. &&
                         std::abs(performance.length - 74. / 16000.) < 1.e-12,
                     "the MIDI collector lost the boundary event or kept a pre-count note");

        auto loop = session;
        loop.loopEnabled = true;
        loop.initialNumerator = loop.initialDenominator = 4;
        loop.meters = {{1, 7, 8}};
        loop.tempos = {{4., 137., false}};
        loop.loopStart = 4.;
        loop.loopEnd = 5.;
        requireOk(engine.setSession(loop));
        engine.setLoop(true);
        engine.seek(0.);
        const auto cycleFile = folder.getChildFile("Canceled MIDI count-in.mid");
        requireOk(engine.beginMidiCycleRecording(loop, midi.id, cycleFile, true));
        device->process(93);
        MidiCycleCapture cycle;
        requireRange(engine.position() == loop.loopStart && engine.recordCountInActive() && engine.midiCyclePass() == 0 &&
                         engine.finishMidiCycleRecording(cycle).wasOk() && cycle.midiFile == File{} &&
                         !cycleFile.exists() && !midiCycleReceipt(cycleFile).exists() &&
                         !engine.recordCountInActive(),
                     "MIDI loop count-in missed Loop In or left an empty performance");

        const auto keptCycle = folder.getChildFile("Counted MIDI pass.mid");
        requireOk(engine.beginMidiCycleRecording(loop, midi.id, keptCycle, true));
        const auto loopCountFrames = int(std::llround(rate * 60. / 137. * 3.5));
        for (int remaining = loopCountFrames - 23; remaining > 0;)
        {
            const int n = std::min(remaining, 183);
            device->process(n);
            remaining -= n;
        }
        atBoundary.setTimeStamp(Time::getMillisecondCounterHiRes() * .001 + .2);
        engine.sendMidiInput(atBoundary);
        device->process(24);
        device->process(83);
        requireRange(engine.midiCyclePass() == 1 && engine.finishMidiCycleRecording(cycle).wasOk() &&
                         cycle.frames == 84 && cycle.startBeat == loop.loopStart && cycle.takes.size() == 1 &&
                         cycle.takes.front().notes.size() == 1 && cycle.takes.front().notes.front().beat == 0. &&
                         cycle.takes.front().notes.front().channel == 7 && midiCycleReceipt(keptCycle).existsAsFile(),
                     "MIDI cycle capture included count-in time or omitted the boundary note");
    });
}

void checkAudioPunch()
{
    checkRecordingCountIn();
    TemporaryProject project;
    auto session = fixture(project.folder);
    session.tracks.front().armed = true;
    session.tracks.front().audioInput = {5, 1};
    auto mono = makeTrack("audio", "Punch microphone", 1);
    mono.armed = true;
    mono.gain = 1.f;
    mono.audioInput = {3, -1};
    session.tracks.push_back(mono);
    constexpr int in = 513, out = 1519, sourceStart = 397, delay = 39;
    session.loopStart = beat(in);
    session.loopEnd = beat(out);
    session.loopEnabled = true; // Punch must ignore the repeating transport setting.
    session.renderBits = 32;
    Engine engine(false);
    requireOk(engine.setSession(session));
    withGeneratedAudioOutput(engine, [&](const auto&)
    {
        auto setup = engine.devices().getAudioDeviceSetup();
        setup.inputDeviceName = setup.outputDeviceName;
        setup.useDefaultInputChannels = false;
        for (int port : {1, 3, 5}) setup.inputChannels.setBit(port);
        requireOk(engine.devices().setAudioDeviceSetup(setup, false));
        auto* device = dynamic_cast<SyntheticDevice*>(engine.devices().getCurrentAudioDevice());
        requireRange(device != nullptr, "punch device missing");
        device->inputLatency = 15;
        device->outputLatency = 19;
        const auto folder = project.folder.getChildFile("Sources/Recordings");
        const auto stereo = folder.getChildFile("Stereo punch.wav");
        const auto single = folder.getChildFile("Mono punch.wav");
        engine.setLoop(true);
        engine.seek(beat(sourceStart));
        requireRange(engine.setAudioInputMonitorMode(AudioInputMonitorMode::automatic), "cannot enable Auto input mode");
        requireOk(engine.beginAudioCaptures({{session.tracks.front().id, stereo, {5, 1}}, {mono.id, single, {3, -1}}},
                                            {false, true, 5, {}, true, true}));
        const auto first = device->inputClock;
        const auto before = device->process(73);
        requireRange(engine.recordingProgress().frames == 0 && !engine.audioPunchComplete(), "punch captured preroll");
        requireRange(std::abs(before.getSample(0, 33) - referenceSample(0, sourceStart + 33)) < 2.e-6f,
                     "Auto monitoring replaced arrangement audio during punch preroll");
        device->process(77);
        requireRange(engine.recordingProgress().frames == 34, "punch in did not split the raw device block");
        for (int block = 0; block < 12 && !engine.audioPunchComplete(); ++block)
            device->process(block % 2 == 0 ? 173 : 241);
        requireRange(engine.audioPunchComplete() && !engine.playing() &&
                     std::abs(engine.position() - beat(out + delay)) < 1.e-9,
                     "punch did not stop after its alignment tail");
        requireRange(engine.recordingProgress().frames == out - in + delay, "punch out wrote past the alignment tail");
        const auto clockAtIn = first + in - sourceStart;
        const auto takes = engine.finishAudioCaptures();
        requireRange(takes.size() == 2 && engine.recordingError().isEmpty(), "could not finalize both punch WAVs");
        AudioFormatManager formats;
        formats.registerBasicFormats();
        auto edited = session;
        for (size_t i = 0; i < takes.size(); ++i)
        {
            const auto& take = takes[i];
            AudioCapture receipt;
            const auto decoded = readCaptureReceipt(take.file, receipt);
            requireRange(decoded.wasOk() && receipt.punch && receipt.loopIn == in && receipt.loopOut == out &&
                receipt.startFrame == in && receipt.compensation == delay && receipt.usableFrames() == out - in &&
                receipt.passCount() == 1 && take.trackId == session.tracks[i].id, "punch receipt did not retain one aligned range");
            std::unique_ptr<AudioFormatReader> reader(formats.createReaderFor(take.file));
            const int channels = receipt.audioInput.stereo() ? 2 : 1;
            requireRange(reader && int(reader->numChannels) == channels && reader->lengthInSamples == out - in + delay,
                         "punch WAV frame count or channel count changed");
            AudioBuffer<float> buffer(channels, out - in + delay);
            requireRange(reader->read(buffer.getArrayOfWritePointers(), channels, 0, buffer.getNumSamples()), "cannot read punch WAV");
            for (int ch = 0; ch < channels; ++ch)
                for (int j = 0; j < buffer.getNumSamples(); ++j)
                    requireRange(std::abs(buffer.getSample(ch, j) - SyntheticDevice::captureSample(clockAtIn + j,
                        ch == 0 ? receipt.audioInput.left : receipt.audioInput.right)) < 2.e-7f,
                        "punch source offset or selected hardware channel changed");

            int clip = -1;
            const auto placed = placeCycleRecording(edited, int(i), take.file, receipt, clip, false);
            requireRange(placed.wasOk() && clip >= 0, placed.getErrorMessage());
            const auto& placedClip = edited.tracks[i].clips[size_t(clip)];
            const auto path = take.file.getRelativePathFrom(edited.folder).replaceCharacter('\\', '/');
            const double local = elastic::sourceAt(placedClip, beat(in) - placedClip.beat, ConductorMap(edited));
            const auto lane = std::find_if(placedClip.takes.begin(), placedClip.takes.end(), [&](const auto& t) { return t.file == path; });
            requireRange(lane != placedClip.takes.end() && std::llround(lane->offset * rate) == delay &&
                         std::llround(lane->length * rate) == out - in && std::abs(lane->start - local) < 1.e-9,
                         "punch lane did not remove the alignment tail and trim its start");
        }

        const auto bounce = folder.getChildFile("Punch verification.wav");
        requireOk(engine.exportAudio(edited, bounce, 0));
        std::unique_ptr<AudioFormatReader> reader(formats.createReaderFor(bounce));
        AudioBuffer<float> check(2, 2200);
        requireRange(reader && reader->read(check.getArrayOfWritePointers(), 2, 0, check.getNumSamples()),
                     "cannot read the edited punch arrangement");
        for (int ch = 0; ch < 2; ++ch)
        {
            for (int outside : {200, 1999})
                requireRange(std::abs(check.getSample(ch, outside) - referenceSample(ch, outside)) < 2.e-6f,
                             "punch altered the surrounding arrangement");
            constexpr int middle = (in + out) / 2;
            const auto expected = SyntheticDevice::captureSample(clockAtIn + delay + middle - in, ch == 0 ? 5 : 1);
            requireRange(std::abs(check.getSample(ch, middle) - expected) < 2.e-6f, "comped punch is not aligned in the arrangement");
        }

        engine.seek(beat(700));
        const auto cancelled = folder.getChildFile("Canceled preroll.wav");
        requireOk(engine.beginRecording(cancelled, {false, false, 0, {5, 1}, true}));
        requireRange(engine.position() == 0. && engine.recordingProgress().frames == 0,
                     "punch initiated inside the range did not return to preroll");
        device->process(181);
        requireRange(engine.finishAudioCapture().frames == 0, "stopping during preroll kept unrelated audio");
    });
}
} // namespace studio
