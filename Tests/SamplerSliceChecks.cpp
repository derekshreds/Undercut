#include "../Plugins/Meridian.h"
#include "../Source/AI/Lyria.h"
#include "../Source/Engine/Render.h"
#include "../Source/Model/ProjectTransfer.h"
#include "../Source/Model/SamplerConversion.h"
#include "../Source/Model/SamplerSlices.h"
#include "../Source/Model/SamplerStateFiles.h"
#include <StudioFixtureData.h>
#include <juce_cryptography/juce_cryptography.h>
#include <filesystem>
#include <stdexcept>

namespace studio
{
namespace
{
using namespace juce;
namespace slices = samplerSlices;
void require(bool yes, const String &why)
{
    if (!yes)
        throw std::runtime_error(("Sampler slices: " + why).toStdString());
}
void ok(Result r) { require(r.wasOk(), r.getErrorMessage()); }
void wave(const File &f, const AudioBuffer<float> &data, int rate)
{
    std::unique_ptr<OutputStream> os = f.createOutputStream();
    WavAudioFormat wav;
    auto writer =
        wav.createWriterFor(os, AudioFormatWriterOptions()
                                    .withNumChannels(data.getNumChannels())
                                    .withSampleRate(rate)
                                    .withBitsPerSample(32)
                                    .withSampleFormat(AudioFormatWriterOptions::SampleFormat::floatingPoint));
    require(writer && writer->writeFromAudioSampleBuffer(data, 0, data.getNumSamples()),
            "failed to write calibration program");
}
AudioBuffer<float> renderSlices(Session &session, int rate, int length, int64 start)
{
    AudioFormatManager formats;
    formats.registerBasicFormats();
    AudioPluginFormatManager plugins;
    KnownPluginList known;
    RenderGraph graph(session, formats, plugins, known, rate, 256, true);
    require(graph.errors.isEmpty(), graph.errors);
    AudioBuffer<float> captured(2, length), block(2, 256);
    const int quantum[]{11, 147, 32, 256, 81};
    for (int offset = 0, k = 0; offset < length; ++k)
    {
        const int n = std::min(quantum[k % 5], length - offset);
        block.clear();
        graph.render(block, start + offset, n, true, nullptr, offset == 0);
        for (int c = 0; c < 2; ++c)
            captured.copyFrom(c, offset, block, c, 0, n);
        offset += n;
    }
    return captured;
}

void checkChromaticInstrument(const File& root)
{
    Session song;
    song.name = "Chromatic conversion fixture";
    song.folder = root.getChildFile(song.name);
    song.bpm = 120.;
    constexpr int rate = 48000, rootNote = 42, correction = 24;
    const auto frequency = MidiMessage::getMidiNoteInHertz(rootNote);
    const auto originalFrequency = frequency * std::exp2(-correction / 1200.);
    ok(createLayout(song.folder));
    AudioBuffer<float> original(2, rate);
    for (int frame = 0; frame < rate; ++frame)
    {
        const auto value = float(.36 * std::sin(MathConstants<double>::twoPi * originalFrequency * frame / rate));
        original.setSample(0, frame, value);
        original.setSample(1, frame, value * -.75f);
    }
    Clip clip;
    clip.name = "Manual bass excerpt";
    clip.file = "Sources/Audio/Recorded bass.wav";
    clip.beat = 2.;
    clip.length = 2.;
    clip.gain.trimDb = -6.f;
    const auto recorded = song.folder.getChildFile(clip.file);
    wave(recorded, original, rate);
    const auto originalHash = SHA256(recorded);
    auto channel = makeTrack("audio", "Recorded bass track", 0);
    channel.clips.push_back(clip);
    channel.gain = .11f;
    channel.pan = -.76f;
    channel.inserts.push_back({"echo"});
    song.tracks.push_back(channel);
    samplerConversion::Source source;
    ok(samplerConversion::fromClip(song, 0, 0, source));
    const auto printed = root.getChildFile("Chromatic print.wav");
    ok(samplerConversion::print(source, printed));
    slices::Plan print;
    ok(slices::inspectPrinted(printed, ConductorMap(song), 2., 4., print));
    require(print.frames == rate && print.boundaries == std::vector<std::int64_t>{0, rate} && print.transients.empty(),
            "instrument preparation did not preserve native frames or skipped directly into slicing");
    const Range<int64> frames{rate / 4, rate * 3 / 4};
    lyria::PartTuningReview tuning;
    ok(samplerConversion::estimateChromaticPitch(printed, print, frames, tuning));
    require(tuning.frames == frames && tuning.midiNote == rootNote &&
                std::abs(tuning.centsFromNearest + correction) < 1.5,
            "the printed manual clip did not use the shared conservative tuning estimate");
    slices::ChromaticSettings settings{frames, rootNote, double(correction)};
    int index = -1;
    File collection;
    auto invalid = settings;
    invalid.rootMidi = 128;
    auto stale = song;
    stale.tracks.front().clips.front().gain.trimDb -= 1.f;
    require(samplerConversion::insertChromatic(song, source, printed, print, invalid, index, collection).failed() &&
                samplerConversion::insertChromatic(stale, source, printed, print, settings, index, collection).failed() &&
                samplerConversion::insertChromatic(song, source, printed, print, settings, index, collection,
                                                   [] { return true; }).failed() &&
                index == -1 && collection == File{} && song.tracks.size() == 1,
            "invalid, stale or canceled conversion left an instrument edit");
    ok(samplerConversion::insertChromatic(song, source, printed, print, settings, index, collection));
    require(index == 1 && song.tracks.size() == 2 && SHA256(recorded) == originalHash &&
                song.tracks.front().id == channel.id && song.tracks.front().clips.front().gain == clip.gain &&
                song.tracks.front().gain == .11f && song.tracks.front().inserts.size() == 1,
            "instrument creation edited or muted the original clip or channel");
    const auto& instrument = song.tracks.back();
    require(instrument.type == "midi" && instrument.instrument == "meridian" && instrument.clips.empty() &&
                instrument.inserts.empty() && instrument.instrumentPlugin.samplerState && !instrument.mute &&
                collection.findChildFiles(File::findFiles, false).size() == 1,
            "instrument creation added a phrase, copied mixer FX or duplicated the source print");
    const auto printReceipt = JSON::parse(collection.getChildFile(samplerConversion::chromaticReceiptFile));
    require(printReceipt["printSHA256"].toString() == SHA256(printed).toHexString() &&
                int64(printReceipt["firstFrame"]) == frames.getStart() && int64(printReceipt["endFrame"]) == frames.getEnd() &&
                int(printReceipt["rootMidi"]) == rootNote && int(printReceipt["fineCents"]) == correction &&
                printReceipt["originalSource"].toString() == clip.file,
            "chromatic collection lost source identity, frames or tuning");

    MemoryBlock state;
    ok(samplerFiles::read(song.folder, *instrument.instrumentPlugin.samplerState, state));
    meridian::Processor midi;
    midi.setStateInformation(state.getData(), int(state.getSize()));
    const auto kit = midi.snapshot();
    const auto& pad = kit->pads.front();
    require(pad.layers.size() == 1 &&
                std::all_of(kit->pads.begin() + 1, kit->pads.end(), [](const auto& other) { return other.layers.empty(); }) &&
                midi.state.getRawParameterValue("keyboardMode")->load() == 1.f &&
                midi.state.getRawParameterValue("rootNote")->load() == float(rootNote) &&
                std::abs(midi.state.getRawParameterValue(meridian::padID(0, "tune"))->load() - .24f) < 1.e-4f,
            "Meridian did not load one playable chromatic zone with the requested root and cents");
    AudioFormatManager formats;
    formats.registerBasicFormats();
    std::unique_ptr<AudioFormatReader> reader(formats.createReaderFor(printed));
    const auto& layer = pad.layers.front();
    AudioBuffer<float> exact(2, int(frames.getLength()));
    require(reader && reader->read(&exact, 0, exact.getNumSamples(), frames.getStart(), true, true) &&
                layer.startFrame == 0 && layer.endFrame == exact.getNumSamples() && !layer.clock && !layer.loop,
            "Chromatic layer added source material or a slicer timing lock");
    for (int channel = 0; channel < 2; ++channel)
    {
        require(std::equal(exact.getReadPointer(channel), exact.getReadPointer(channel) + exact.getNumSamples(),
                           layer.sample->pcm.getReadPointer(channel)),
                "a frame of the playable sample differed from the chosen print");
        const auto expected = original.getSample(channel, 12042) * Decibels::decibelsToGain(-6.f);
        require(std::abs(exact.getSample(channel, 42) - expected) < 1.e-6f,
                "the source print did not retain pre-mixer clip gain");
    }
    midi.prepareToPlay(rate, 12000);
    for (int semitones : {0, 12})
    {
        midi.reset();
        AudioBuffer<float> played(2, 12000);
        played.clear();
        MidiBuffer notes;
        notes.addEvent(MidiMessage::noteOn(1, rootNote + semitones, 1.f), 0);
        midi.processBlock(played, notes);
        const auto* values = played.getReadPointer(0);
        int cycles = 0;
        double first = 0., last = 0.;
        for (int i = 512; i < 10000; ++i)
            if (values[i - 1] < 0.f && values[i] >= 0.f)
            {
                last = i - 1. - values[i - 1] / (values[i] - values[i - 1]);
                if (++cycles == 1) first = last;
            }
        require(cycles > 10 && std::abs((cycles - 1) * rate / (last - first) -
                    MidiMessage::getMidiNoteInHertz(rootNote + semitones)) < 1.,
                "a live MIDI note did not play the tuned root or its octave");
    }
    ok(saveSession(song));
    const auto archive = root.getChildFile("Chromatic instrument.undercutpack");
    const auto restored = root.getChildFile("Restored chromatic instrument");
    File manifest;
    ok(projectTransfer::pack(song, {}, archive, false));
    ok(projectTransfer::unpack(archive, restored, manifest));
    Session recalled;
    ok(loadSession(manifest, recalled));
    require(recalled.tracks.size() == 2 && recalled.tracks.back().clips.empty() &&
                recalled.tracks.back().instrumentPlugin.state == instrument.instrumentPlugin.state &&
                SHA256(restored.getChildFile(clip.file)) == originalHash,
            "Working transfer lost the chromatic instrument state or original recorded clip");
    const auto firstPart = samplerFiles::pathFor(recalled.tracks.back().instrumentPlugin.samplerState->parts.front());
    recalled.tracks.pop_back(); // The receipt still authenticates the retained instrument after undo.
    projectMedia::Audit audit;
    ok(projectMedia::scan(recalled, audit));
    require(std::any_of(audit.entries.begin(), audit.entries.end(), [&](const auto& entry) {
                return entry.path == firstPart && entry.status == projectMedia::Status::verified &&
                       entry.usedBy.joinIntoString(" ").contains(samplerConversion::chromaticReceiptFile);
            }),
            "the instrument receipt failed to pin its exact collected PCM");

    AudioBuffer<float> hit(1, 4000);
    hit.clear();
    hit.setSample(0, 5, .71f);
    const auto retained = song.folder.getChildFile("Sources/Audio/Retained hit.wav");
    wave(retained, hit, rate);
    const auto hitHash = SHA256(retained);
    samplerConversion::Source oneShot;
    ok(samplerConversion::fromTake(song, retained, "Retained hit", 4., oneShot));
    const auto printedHit = root.getChildFile("Chromatic hit print.wav");
    ok(samplerConversion::print(oneShot, printedHit));
    slices::Plan hitPlan;
    ok(slices::inspectPrinted(printedHit, ConductorMap(song), oneShot.clip.beat,
                              oneShot.clip.beat + oneShot.clip.length, hitPlan));
    require(samplerConversion::estimateChromaticPitch(printedHit, hitPlan, {0, hitPlan.frames}, tuning).failed(),
            "a short one-shot offered a guessed tuning");
    ok(samplerConversion::insertChromatic(song, oneShot, printedHit, hitPlan, {{0, hitPlan.frames}, 61, -7.},
                                           index, collection));
    require(index == 2 && song.tracks.back().clips.empty() && SHA256(retained) == hitHash &&
                JSON::parse(collection.getChildFile(samplerConversion::chromaticReceiptFile))["inlineState"].isString(),
            "a retained one-shot could not use a manual root with its original audio intact");
}

void checkMixedPadKit(const File& root)
{
    Session song;
    song.name = "Reviewed mixed pad kit";
    song.folder = root.getChildFile(song.name);
    song.bpm = 120.;
    constexpr int nativeRate = 48000, takeRate = 44100;
    ok(createLayout(song.folder));
    Clip clip;
    clip.name = "Recorded low";
    clip.file = "Sources/Audio/Recorded low.wav";
    clip.beat = 1.;
    clip.length = 2.;
    clip.gain.trimDb = -6.f;
    const auto original = song.folder.getChildFile(clip.file);
    AudioBuffer<float> low(2, nativeRate);
    for (int i = 0; i < nativeRate; ++i)
    {
        const auto phase = MathConstants<double>::twoPi * 69. * i / nativeRate;
        const auto value = float(.25 * std::sin(phase) + .04 * std::sin(3. * phase));
        low.setSample(0, i, value);
        low.setSample(1, i, -.8f * value);
    }
    wave(original, low, nativeRate);
    auto host = makeTrack("audio", "Original recording", 0);
    host.clips.push_back(clip);
    host.inserts.push_back({"echo"});
    host.gain = .32f;
    song.tracks.push_back(host);
    samplerConversion::PadInput manual;
    ok(samplerConversion::fromClip(song, 0, 0, manual.source));
    manual.printed = root.getChildFile("Edited pad print.wav");
    ok(samplerConversion::print(manual.source, manual.printed));
    ok(slices::inspectPrinted(manual.printed, ConductorMap(song), 1., 3., manual.plan));
    manual.frames = {9721, 40220};
    manual.name = "Low from timeline";

    AudioBuffer<float> texture(1, takeRate / 2);
    for (int i = 0; i < texture.getNumSamples(); ++i)
        texture.setSample(0, i, float(.35 * std::sin(MathConstants<double>::twoPi * 137. * i / takeRate)));
    const auto wav = root.getChildFile("Retained synth response.wav");
    wave(wav, texture, takeRate);
    MemoryBlock wavBytes;
    require(wav.loadFileAsData(wavBytes), "could not read the retained WAV fixture");
    const MemoryBlock mp3(StudioFixtureData::shortstereotone_mp3, size_t(StudioFixtureData::shortstereotone_mp3Size));
    const auto take = [&](const String& name, const MemoryBlock& bytes, const char* mime) {
        auto response = JSON::parse(
            R"({"status":"completed","id":"local-meridian-kit","steps":[{"type":"model_output","content":[{"type":"audio"}]}]})");
        auto& payload = response["steps"].getArray()->getReference(0)["content"].getArray()->getReference(0);
        payload.getDynamicObject()->setProperty("mime_type", mime);
        payload.getDynamicObject()->setProperty("data", Base64::toBase64(bytes.getData(), bytes.getSize()));
        lyria::Brief brief;
        brief.title = name;
        lyria::Take saved;
        ok(lyria::receive(song.folder, brief, response, saved));
        samplerConversion::PadInput pad;
        ok(samplerConversion::fromTake(song, saved.audio, name, 0., pad.source));
        pad.printed = saved.audio;
        ok(slices::inspectPrinted(pad.printed, ConductorMap(song), pad.source.clip.beat,
                                  pad.source.clip.beat + pad.source.clip.length, pad.plan));
        pad.frames = {191, pad.plan.frames - 79};
        pad.name = name;
        return pad;
    };
    const auto brighter = take("High with native rate", wavBytes, "audio/wav");
    const auto compressed = take("Direct retained MP3", mp3, "audio/mpeg");
    require(brighter.plan.rate == takeRate && brighter.plan.channels == 1 && manual.plan.rate == nativeRate &&
                manual.plan.channels == 2 && compressed.printed.hasFileExtension("mp3"),
            "the kit fixture did not exercise original mixed rates, mono/stereo and direct MP3");
    auto renamed = manual;
    renamed.name = "Low duplicate on another key";
    const std::vector<samplerConversion::PadInput> ordered{brighter, compressed, manual, renamed};
    const std::array originalHashes{SHA256(original), SHA256(brighter.printed), SHA256(compressed.printed)};

    int index = -1;
    File collection;
    auto invalid = ordered;
    invalid.front().plan.sourceSHA256 = "changed";
    require(samplerConversion::insertPadKit(song, "Invalid", invalid, index, collection).failed(),
            "a replaced printed identity was accepted");
    invalid = ordered;
    invalid[2].printed = original;
    require(samplerConversion::insertPadKit(song, "Not printed", invalid, index, collection).failed(),
            "an edited arrangement clip bypassed its pre-mixer print");
    invalid = ordered;
    invalid.front().frames = {-1, 500};
    require(samplerConversion::insertPadKit(song, "Invalid range", invalid, index, collection).failed(),
            "the kit copied frames outside the reviewed source");
    auto stale = song;
    stale.tracks.front().clips.front().gain.trimDb = -7.f;
    int checks = 0;
    require(samplerConversion::insertPadKit(stale, "Stale", ordered, index, collection).failed() &&
                samplerConversion::insertPadKit(song, "Too many",
                    std::vector<samplerConversion::PadInput>(samplerConversion::maxKitPads + 1, brighter), index, collection).failed() &&
                samplerConversion::insertPadKit(song, "Canceled", ordered, index, collection,
                    [&] { return ++checks >= 9; }).failed() && checks >= 9 &&
                index == -1 && collection == File{} && song.tracks.size() == 1 &&
                song.folder.getChildFile("Sources/Sampler").findChildFiles(File::findDirectories, false).isEmpty(),
            "a stale, invalid or canceled kit partially published an instrument");

    ok(samplerConversion::insertPadKit(song, "After Hours Kit", ordered, index, collection));
    const auto& added = song.tracks.back();
    require(index == 1 && song.tracks.size() == 2 && song.tracks.front().id == host.id &&
                song.tracks.front().clips.front().gain == clip.gain && song.tracks.front().gain == .32f &&
                SHA256(original) == originalHashes[0] && SHA256(brighter.printed) == originalHashes[1] &&
                SHA256(compressed.printed) == originalHashes[2] && added.instrument == "meridian" &&
                added.clips.empty() && added.inserts.empty() && added.instrumentPlugin.samplerState &&
                collection.findChildFiles(File::findFiles, false).size() == 1,
            "one mixed kit changed original audio, copied a phrase/track FX, or stored an extra source WAV");

    const auto receipt = JSON::parse(collection.getChildFile(samplerConversion::kitReceiptFile));
    require(receipt["pads"].isArray() && receipt["pads"].size() == int(ordered.size()) &&
                receipt["format"].toString() == samplerConversion::kitReceiptFormat,
            "the mixed kit receipt lost its pad order");
    MemoryBlock state;
    ok(samplerFiles::read(song.folder, *added.instrumentPlugin.samplerState, state));
    meridian::Processor player;
    player.setStateInformation(state.getData(), int(state.getSize()));
    const auto kit = player.snapshot();
    require(kit->name == "After Hours Kit" && player.state.getRawParameterValue("keyboardMode")->load() == 0.f,
            "Meridian was not opened as an editable pad kit");
    AudioFormatManager formats;
    formats.registerBasicFormats();
    for (size_t pad = 0; pad < ordered.size(); ++pad)
    {
        const auto& input = ordered[pad];
        const auto& saved = kit->pads[pad];
        const auto info = receipt["pads"][int(pad)];
        require(saved.name == input.name && saved.layers.size() == 1 &&
                    int(info["midiNote"]) == meridian::firstNote + int(pad) &&
                    int64(info["firstFrame"]) == input.frames.getStart() && int64(info["endFrame"]) == input.frames.getEnd() &&
                    info["printSHA256"].toString() == SHA256(input.printed).toHexString(),
                "a pad did not retain its exact source identity, trim or keyboard order");
        const auto& layer = saved.layers.front();
        AudioBuffer<float> trimmed(input.plan.channels, int(input.frames.getLength()));
        std::unique_ptr<AudioFormatReader> reader(formats.createReaderFor(input.printed));
        require(reader && reader->read(&trimmed, 0, trimmed.getNumSamples(), input.frames.getStart(), true, true) &&
                    layer.startFrame == 0 && layer.endFrame == trimmed.getNumSamples() && !layer.clock && !layer.loop &&
                    layer.sample->sampleRate == input.plan.rate && layer.sample->pcm.getNumChannels() == trimmed.getNumChannels(),
                "a sample's editable zone, native rate or non-sliced playback changed");
        for (int side = 0; side < trimmed.getNumChannels(); ++side)
            require(std::equal(trimmed.getReadPointer(side), trimmed.getReadPointer(side) + trimmed.getNumSamples(),
                               layer.sample->pcm.getReadPointer(side)),
                    "a pad's PCM differs from the exact reviewed source window");
    }
    require(kit->pads[2].layers.front().sample == kit->pads[3].layers.front().sample &&
                kit->pads[4].layers.empty(), "identical pad selections did not share sample storage");
    player.prepareToPlay(nativeRate, 12000);
    for (const auto& played : std::array<std::pair<int, double>, 2>{{{36, 137.}, {38, 69.}}})
    {
        player.reset();
        AudioBuffer<float> signal(2, 12000);
        signal.clear();
        MidiBuffer messages;
        messages.addEvent(MidiMessage::noteOn(1, played.first, 1.f), 0);
        player.processBlock(signal, messages);
        const auto* values = signal.getReadPointer(0);
        int cycles = 0;
        double first = 0., last = 0.;
        for (int i = 512; i < 10000; ++i)
            if (values[i - 1] < 0.f && values[i] >= 0.f)
            {
                last = i - 1. - values[i - 1] / (values[i] - values[i - 1]);
                if (++cycles == 1) first = last;
            }
        require(cycles > 10 && std::abs((cycles - 1) * nativeRate / (last - first) - played.second) < 1.,
                "a MIDI note failed to play its assigned native-rate sample");
    }

    ok(saveSession(song));
    const auto archive = root.getChildFile("Reviewed pad kit.undercutpack");
    const auto restored = root.getChildFile("Restored pad kit");
    File manifest;
    ok(projectTransfer::pack(song, {}, archive, false));
    ok(projectTransfer::unpack(archive, restored, manifest));
    Session recalled;
    ok(loadSession(manifest, recalled));
    require(recalled.tracks.size() == 2 && recalled.tracks.back().instrumentPlugin.state == added.instrumentPlugin.state &&
                recalled.tracks.back().clips.empty() &&
                SHA256(restored.getChildFile(clip.file)) == originalHashes[0] &&
                SHA256(restored.getChildFile(brighter.source.clip.file)) == originalHashes[1] &&
                SHA256(restored.getChildFile(compressed.source.clip.file)) == originalHashes[2],
            "Working recall did not retain original sources, exact kit state and an empty MIDI track");
    const auto part = samplerFiles::pathFor(recalled.tracks.back().instrumentPlugin.samplerState->parts.front());
    recalled.tracks.pop_back();
    projectMedia::Audit audit;
    ok(projectMedia::scan(recalled, audit));
    require(std::any_of(audit.entries.begin(), audit.entries.end(), [&](const auto& entry) {
                return entry.path == part && entry.status == projectMedia::Status::verified &&
                       entry.usedBy.joinIntoString(" ").contains(samplerConversion::kitReceiptFile);
            }),
            "the portable Kit receipt failed to retain its sampler state independently of the track");
}
} // namespace
void checkSamplerSlices()
{
    using namespace juce;
    auto root = File(String::fromUTF8(std::filesystem::temp_directory_path().u8string().c_str()))
                    .getChildFile("Meridian slices " + Uuid().toString());
    ScopeGuard cleanup{[&] { root.deleteRecursively(); }};
    ok(root.createDirectory());
    Session s;
    s.folder = root;
    s.bpm = 127;
    s.master = 1;
    s.tempos = {{0, 127, true}, {3.73, 174, false}, {8.5, 111, false}};
    const ConductorMap map(s);
    const double from = .375, to = 5.125;
    for (int rate : {44100, 48000, 96000})
    {
        const auto origin = map.beatToFrame(from, rate), end = map.beatToFrame(to, rate);
        int frames = int(end - origin);
        AudioBuffer<float> original(2, frames);
        for (int c = 0; c < 2; ++c)
            for (int i = 0; i < frames; ++i)
                original.setSample(
                    c, i, float(.24 * std::sin((i + 7 * c) * .1135) + .13 * std::cos((i + 18 * c) * .271)));
        const auto file = root.getChildFile("Stereo " + String(rate) + ".wav");
        wave(file, original, rate);
        slices::Options opt;
        opt.mode = slices::Mode::even;
        opt.divisions = 19;
        slices::Plan plan;
        ok(slices::analyse(file, map, from, to, opt, plan));
        require(plan.boundaries.size() == 20 && plan.boundaries.front() == 0 &&
                    plan.boundaries.back() == frames,
                "even boundaries");
        auto markers = plan.boundaries;
        markers[5] += 23;
        ok(slices::setBoundaries(plan, markers));
        auto invalid = markers;
        invalid[5] = invalid[4];
        require(slices::setBoundaries(plan, invalid).failed() && plan.boundaries == markers,
                "invalid drag changed a marker");
        slices::Layout size;
        ok(slices::layout(plan, size));
        require(size.pads == 19 && size.tracks == 2, "16-pad page count");
        std::vector<Track> tracks;
        ok(slices::buildTracks(file, map, plan, "Cuts", tracks));
        require(tracks.size() == 2 && tracks[0].clips[0].notes.size() == 16 &&
                    tracks[1].clips[0].notes.size() == 3,
                "wrong page performances");
        for (auto &t : tracks)
        {
            require(t.type == "midi" && t.instrument == "meridian", "editable instrument");
            MemoryBlock bytes;
            require(bytes.fromBase64Encoding(t.instrumentPlugin.state), "opaque sampler state");
            meridian::Processor player;
            player.setStateInformation(bytes.getData(), int(bytes.getSize()));
            auto kit = player.snapshot();
            const auto &notes = t.clips[0].notes;
            for (int pad = 0; pad < int(notes.size()); ++pad)
            {
                require(notes[size_t(pad)].pitch == meridian::firstNote + pad &&
                            kit->pads[size_t(pad)].layers.size() == 1,
                        "pad assignment");
                require(kit->pads[size_t(pad)].layers[0].sample == kit->pads[0].layers[0].sample,
                        "page duplicated same source");
            }
        }
        auto performance = s;
        performance.tracks = tracks;
        auto heard = renderSlices(performance, rate, frames, origin);
        double worst = 0;
        for (int c = 0; c < 2; ++c)
            for (int i = 0; i < frames; ++i)
                worst = std::max(worst, std::abs(double(original.getSample(c, i)) - heard.getSample(c, i)));
        require(worst == 0., "tempo-ramped native-rate joins at " + String(rate) + " Hz, maximum error " +
                                 String(worst, 10));
        if (rate == 48000)
            for (int alternate : {44100, 96000})
            {
                const auto start = map.beatToFrame(from, alternate);
                const int length = int(map.beatToFrame(to, alternate) - start);
                Session raw = s;
                auto dry = makeTrack("audio", "Continuous source", 0);
                dry.gain = 1.f;
                Clip clip;
                clip.file = file.getFileName();
                clip.beat = from;
                clip.length = to - from;
                dry.clips = {clip};
                raw.tracks = {dry};
                auto reference = renderSlices(raw, alternate, length, start),
                     reopened = renderSlices(performance, alternate, length, start);
                double delta = 0;
                for (int c = 0; c < 2; ++c)
                    for (int i = 0; i < length; ++i)
                        delta = std::max(
                            delta, std::abs(double(reference.getSample(c, i)) - reopened.getSample(c, i)));
                require(delta < 2.e-6, "cross-rate frame phase at " + String(alternate) +
                                           " Hz, maximum error " + String(delta, 9));
            }
        opt.mode = slices::Mode::grid;
        opt.gridBeats = .25;
        ok(slices::analyse(file, map, from, to, opt, plan));
        for (size_t i = 1; i + 1 < plan.boundaries.size(); ++i)
            require(plan.boundaries[i] == map.beatToFrame(from + .25 * i, rate) - origin, "tempo-aware grid");
        if (rate == 48000)
        {
            auto unchanged = tracks.front().id;
            require(slices::buildTracks(file, map, plan, "Aborted", tracks, [] { return true; }).failed() &&
                        tracks.front().id == unchanged,
                    "cancel mutated tracks");
            plan.sourceSHA256 = "replaced";
            require(slices::buildTracks(file, map, plan, "Changed", tracks).failed() &&
                        tracks.front().id == unchanged,
                    "changed source accepted");
        }
        require(file.existsAsFile(), "source removed by slicing");
    }
    AudioBuffer<float> hits(2, 96000);
    hits.clear();
    std::vector<int> impulses{7501, 28013, 51117, 77327};
    for (int start : impulses)
        for (int i = 0; i < 1200; ++i)
        {
            float x = float(.85 * std::exp(-i / 230.) * std::cos(i * .45));
            hits.setSample(0, start + i, x);
            hits.setSample(1, start + i, -x);
        }
    auto f = root.getChildFile("Opposite polarity drums.wav");
    wave(f, hits, 48000);
    Session fixed;
    fixed.bpm = 120;
    ConductorMap clock(fixed);
    slices::Plan detected;
    ok(slices::analyse(f, clock, 0, 4, {}, detected));
    require(detected.transients.size() == impulses.size() && detected.boundaries.size() == impulses.size() + 2,
            "did not distinguish isolated stereo transients");
    for (size_t i = 0; i < impulses.size(); ++i)
        require(std::abs(detected.transients[i] - impulses[i]) <= 1, "transient frame");
    auto large = detected;
    large.frames = std::int64_t(meridian::maxPcmBytes / 8) + 71;
    large.boundaries = {0, large.frames};
    slices::Layout pages;
    ok(slices::layout(large, pages));
    require(pages.tracks == 2 && pages.pads == 2, "single long region did not split on actual float budget");
    checkChromaticInstrument(root);
    checkMixedPadKit(root);
}
} // namespace studio
