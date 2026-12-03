#include "../Plugins/Meridian.h"
#include "../Source/Engine/PresetInterchange.h"
#include "../Source/Engine/Render.h"
#include "../Source/Model/ChannelRack.h"
#include "../Source/Model/ProjectTransfer.h"
#include "../Source/Model/SamplerConversion.h"
#include "../Source/Model/SamplerStateFiles.h"
#include <filesystem>
#include <juce_cryptography/juce_cryptography.h>
#include <set>
#include <stdexcept>

namespace studio
{
namespace
{
using namespace juce;
void expect(bool yes, const String &why)
{
    if (!yes)
        throw std::runtime_error(("Meridian project media: " + why).toStdString());
}
void good(Result r) { expect(r.wasOk(), r.getErrorMessage()); }
File scratch()
{
    return File(String::fromUTF8(std::filesystem::temp_directory_path().u8string().c_str()))
        .getChildFile("Undercut sampler storage " + Uuid().toString());
}
MemoryBlock binary(const PluginSlot &p)
{
    MemoryBlock result;
    expect(result.fromBase64Encoding(p.state), "bad test slot state");
    return result;
}
AudioBuffer<float> programme(int count)
{
    AudioBuffer<float> b(2, count);
    uint32_t noise = 42961;
    for (int i = 0; i < count; ++i)
    {
        noise = noise * 1664525u + 1013904223u;
        float pulse = (float(int32_t(noise)) / 2147483648.f) * .007f;
        b.setSample(0, i, float(.21 * std::sin(i * .1012) + .13 * std::cos(i * .173)) + pulse);
        b.setSample(1, i, float(.17 * std::cos(i * .0632) - .10 * std::sin(i * .237)) + pulse);
    }
    return b;
}
void writeFloat(const File &f, const AudioBuffer<float> &a)
{
    good(f.getParentDirectory().createDirectory());
    auto out = openWav(f, 48000, a.getNumChannels(), 32);
    expect(out && out->writeFromAudioSampleBuffer(a, 0, a.getNumSamples()), "write fixture");
}
AudioBuffer<float> mix(const Session &s, int count, String *problem = nullptr)
{
    AudioFormatManager fm;
    fm.registerBasicFormats();
    AudioPluginFormatManager pm;
    KnownPluginList known;
    RenderGraph graph(s, fm, pm, known, 48000, 256, true);
    if (problem)
        *problem = graph.errors;
    else
        expect(graph.errors.isEmpty(), graph.errors);
    AudioBuffer<float> out(2, count), b(2, 256);
    for (int t = 0; t < count; t += 256)
    {
        int n = std::min(count - t, 256);
        b.clear();
        graph.render(b, t, n, true, nullptr, t == 0);
        for (int c = 0; c < 2; ++c)
            out.copyFrom(c, t, b, c, 0, n);
    }
    return out;
}
double diff(const AudioBuffer<float> &a, const AudioBuffer<float> &b)
{
    if (a.getNumChannels() != b.getNumChannels() || a.getNumSamples() != b.getNumSamples())
        return 2;
    double m = 0;
    for (int c = 0; c < a.getNumChannels(); ++c)
        for (int i = 0; i < a.getNumSamples(); ++i)
            m = std::max(m, std::abs(double(a.getSample(c, i)) - b.getSample(c, i)));
    return m;
}
void configure(meridian::Processor &p)
{
    auto sample = std::make_shared<meridian::Sample>();
    sample->name = "Copper room pair";
    sample->sampleRate = 48000;
    sample->pcm = programme(140000);
    meridian::Kit kit;
    kit.name = "Retained handoff";
    kit.pads[3].name = "Radio";
    kit.pads[3].layers = {{sample, 1, 127, 105, 140000}};
    good(p.setKit(std::move(kit)));
    meridian::PadSettings settings;
    settings.velocity = 0;
    settings.pan = 13;
    settings.tune = -3.75f;
    p.setPadSettings(3, settings);
}
AudioBuffer<float> strike(AudioProcessor &p)
{
    p.prepareToPlay(48000, 128);
    AudioBuffer<float> output(2, 32000), block(2, 128);
    for (int at = 0; at < 32000; at += 128)
    {
        MidiBuffer m;
        int n = std::min(128, 32000 - at);
        block.clear();
        if (!at)
            m.addEvent(MidiMessage::noteOn(4, 39, uint8_t(103)), 25);
        p.processBlock(block, m);
        for (int c = 0; c < 2; ++c)
            output.copyFrom(c, at, block, c, 0, n);
    }
    p.releaseResources();
    return output;
}
} // namespace
void checkSamplerStateFiles()
{
    using namespace juce;
    namespace ss = samplerSlices;
    namespace cv = samplerConversion;
    const auto work = scratch();
    ScopeGuard cleanup{[&] { work.deleteRecursively(); }};
    Session s;
    s.folder = work.getChildFile("Project");
    s.bpm = 120;
    s.bars = 2;
    s.renderRate = 48000;
    s.master = 1;
    good(createLayout(s.folder));
    const auto audioFile = s.folder.getChildFile("Sources/Audio/Room.wav");
    auto raw = programme(200000);
    writeFloat(audioFile, raw);
    const auto rawSHA = SHA256(audioFile);
    auto original = makeTrack("audio", "Print source", 0);
    original.gain = 1;
    Clip lead;
    lead.name = "Motor";
    lead.file = "Sources/Audio/Room.wav";
    lead.beat = .25;
    lead.offset = .08;
    lead.length = 3.5;
    lead.gain.trimDb = -2.f;
    Clip other;
    other.name = "Audible neighbor";
    other.file = lead.file;
    other.beat = 4.25;
    other.length = .75;
    other.offset = .21;
    original.clips = {lead, other};
    s.tracks.push_back(original);
    good(saveSession(s));
    auto reference = mix(s, 126000);
    expect(reference.getMagnitude(0, 0, 126000) > .1, "fixture silence");
    cv::Source captured;
    good(cv::fromClip(s, 0, 0, captured));
    auto printed = work.getChildFile("Printed.wav");
    good(cv::print(captured, printed));
    auto clock = ConductorMap(s);
    ss::Options choice;
    choice.mode = ss::Mode::even;
    choice.divisions = 19;
    ss::Plan plan;
    good(ss::analyse(printed, clock, lead.beat, lead.beat + lead.length, choice, plan));
    std::vector<Track> pages;
    good(ss::buildTracks(printed, clock, plan, "Converted phrase", pages));
    int first = -1;
    File collection;
    good(cv::insert(s, captured, printed, plan, std::move(pages), true, first, collection));
    expect(first >= 0 && s.tracks.size() == 4 && s.tracks.back().type == "group" &&
               s.tracks[0].clips[0].gain.muted && !s.tracks[0].clips[1].gain.muted && !s.tracks[0].mute,
           "non-destructive clip-only substitution");
    expect(SHA256(audioFile) == rawSHA && collection.isDirectory() && printed.existsAsFile(),
           "lost the original source or print");
    expect(diff(reference, mix(s, 126000)) < 2.e-7,
           "converted whole mix overrides another region or changes the gain");
    good(saveSession(s));
    Session current;
    good(loadSession(sessionFile(s), current));
    const auto slotIndex = size_t(first);
    const auto &slot = current.tracks[slotIndex].instrumentPlugin;
    expect(slot.samplerState && slot.samplerState->parts.size() >= 2 && slot.state.isNotEmpty(),
           "large PCM did not hydrate from pages");
    auto initialRef = *slot.samplerState;
    auto state = binary(slot);
    meridian::Processor tweaked;
    tweaked.setStateInformation(state.getData(), int(state.getSize()));
    auto *gain = tweaked.state.getParameter(meridian::padID(0, "gain"));
    gain->setValueNotifyingHost(gain->convertTo0to1(-2.5f));
    MemoryBlock updated;
    tweaked.getStateInformation(updated);
    auto revised = current;
    revised.tracks[slotIndex].instrumentPlugin.state = updated.toBase64Encoding();
    good(samplerFiles::collect(revised, current.folder));
    const auto &after = *revised.tracks[slotIndex].instrumentPlugin.samplerState;
    expect(after.sha256 != initialRef.sha256 && after.parts.size() == initialRef.parts.size(),
           "gain change did not produce an independent version");
    for (size_t i = 0; i + 1 < after.parts.size(); ++i)
        expect(after.parts[i] == initialRef.parts[i], "gain edit duplicated immutable PCM pages");
    // Both old and new immutable states must still reconstruct in full after the change.
    MemoryBlock previous, inspection;
    good(samplerFiles::read(s.folder, initialRef, previous));
    good(samplerFiles::read(s.folder, after, inspection));
    expect(previous == state && inspection == updated, "page provenance changed");
    auto broken = current;
    auto invalid = updated;
    static_cast<uint8_t *>(invalid.getData())[53] ^= 8;
    broken.tracks[slotIndex].instrumentPlugin.state = invalid.toBase64Encoding();
    auto oldSlot = broken.tracks[slotIndex].instrumentPlugin.state;
    expect(samplerFiles::collect(broken, s.folder).failed() &&
               oldSlot == broken.tracks[slotIndex].instrumentPlugin.state,
           "invalid device content enrolled");
    auto archive = work.getChildFile("Handoff.undercutpack");
    good(projectTransfer::pack(current, {}, archive, false, false));
    good(projectTransfer::verify(archive));
    File restoredManifest;
    auto relocated = work.getChildFile("Different room");
    good(projectTransfer::unpack(archive, relocated, restoredManifest));
    Session reopened;
    good(loadSession(restoredManifest, reopened));
    expect(diff(reference, mix(reopened, 126000)) < 2.e-7,
           "relocated kit failed to reproduce converted project");
    // Source pages are required when the project is reopened. Preserve an altered candidate and restore only
    // the exact vacant path.
    auto victim = relocated.getChildFile(samplerFiles::pathFor(initialRef.parts.front()));
    auto backup = work.getChildFile("User retained sample");
    expect(victim.moveFileTo(backup), "prepare missing media fixture");
    Session missing;
    good(loadSession(restoredManifest, missing));
    expect(missing.tracks[slotIndex].instrumentPlugin.state.isEmpty() &&
               missing.tracks[slotIndex].instrumentPlugin.samplerState,
           "missing recorded state silently replaced on open");
    String error;
    auto unplayed = mix(missing, 128, &error);
    ignoreUnused(unplayed);
    expect(error.containsIgnoreCase("sampler") || error.containsIgnoreCase("Meridian"),
           "missing page silently played default kit");
    auto strict = work.getChildFile("Incomplete strict.undercutpack");
    expect(projectTransfer::pack(missing, {}, strict, false, false).failed() && !strict.exists(),
           "strict archive accepted missing PCM");
    auto memoryRescue = work.getChildFile("Open-instance Working copy.undercutpack");
    good(projectTransfer::pack(reopened, {}, memoryRescue, false, false));
    projectTransfer::OpeningReview memoryReview;
    good(projectTransfer::reviewOpening(memoryRescue, {}, memoryReview));
    expect(!memoryReview.incomplete && memoryReview.recoveryEntries.isEmpty(),
           "strict Working export reported a missing page after recovering its exact bytes");
    File restoredFromMemory;
    good(projectTransfer::unpack(memoryRescue, work.getChildFile("Recovered from RAM"), restoredFromMemory));
    Session audibleRecovery;
    good(loadSession(restoredFromMemory, audibleRecovery));
    expect(diff(reference, mix(audibleRecovery, 126000)) < 2.e-7 && !victim.exists(),
           "lost recoverable in-memory PCM or overwrote original project");
    auto rescue = work.getChildFile("Recovery.undercutpack");
    good(projectTransfer::pack(missing, {}, rescue, false, true));
    File rescuedManifest;
    good(projectTransfer::unpack(rescue, work.getChildFile("Rescue"), rescuedManifest));
    Session rescued;
    good(loadSession(rescuedManifest, rescued));
    expect(rescued.tracks[slotIndex].instrumentPlugin.state.isEmpty() &&
               rescued.tracks[slotIndex].instrumentPlugin.samplerState,
           "rescue removed unresolved source identity");
    expect(victim.replaceWithText("different user file"), "prepare altered-candidate fixture");
    Session corrupt;
    good(loadSession(restoredManifest, corrupt));
    expect(corrupt.tracks[slotIndex].instrumentPlugin.state.isEmpty(), "changed page hydrated");
    expect(victim.moveFileTo(work.getChildFile("Untrusted candidate")) && backup.copyFileTo(victim),
           "restore fixture");
    good(loadSession(restoredManifest, reopened));
    expect(diff(reference, mix(reopened, 126000)) < 2.e-7, "restored exact source failed");
    channelRack::Preset rack;
    good(channelRack::capture(reopened, first, "Recovered sampler", rack));
    File rackFile;
    good(channelRack::store(relocated, rack, rackFile));
    channelRack::Preset restoredRack;
    good(channelRack::read(rackFile, restoredRack));
    expect(restoredRack.instrument && restoredRack.instrument->state == slot.state,
           "portable rack omitted inlined custom samples");
    auto envelope = JSON::parse(rackFile), rackBody = envelope["rack"],
         portableInstrument = rackBody["instrument"];
    portableInstrument.getDynamicObject()->setProperty("samplerMedia", samplerFiles::encodeRef(initialRef));
    portableInstrument.getDynamicObject()->setProperty("state", "");
    auto text = JSON::toString(rackBody, true, 17);
    envelope.getDynamicObject()->setProperty("sha256",
                                             SHA256(text.toRawUTF8(), text.getNumBytesAsUTF8()).toHexString());
    auto unsafeRack = work.getChildFile("Project-only.undercutrack");
    expect(unsafeRack.replaceWithText(JSON::toString(envelope, false, 17)) &&
               channelRack::read(unsafeRack, restoredRack).failed(),
           "portable rack accepted project-local sampler references");
    meridian::Processor native;
    configure(native);
    auto expected = strike(native);
    MemoryBlock preset;
    good(presets::capture(native, "meridian", preset));
    meridian::Processor newInstance;
    good(presets::apply(newInstance, "meridian", preset));
    expect(diff(expected, strike(newInstance)) == 0, "native .vstpreset did not restore exact custom PCM");
}
void checkMeridianPresetRoundTrip(const juce::File &folder)
{
    using namespace juce;
    auto path = folder.hasFileExtension("vst3") ? folder : folder.getChildFile("Meridian.vst3");
    if(!path.exists())
    {
        const auto modules=folder.findChildFiles(File::findFilesAndDirectories,true,"Meridian.vst3");
        expect(modules.size()==1,"Choose a build or install directory containing one external Meridian module");
        path=modules.getFirst();
    }
    AudioPluginFormatManager formats;
    addDefaultFormatsToManager(formats);
    OwnedArray<PluginDescription> descriptions;
    for (auto *format : formats.getFormats())
        if (format->getName() == "VST3")
            format->findAllTypesForFile(descriptions, path.getFullPathName());
    expect(descriptions.size() == 1 && descriptions[0]->name == "Meridian", "qualified class unavailable");
    String reason;
    auto external = formats.createPluginInstance(*descriptions[0], 48000, 128, reason);
    expect(external != nullptr, reason);
    meridian::Processor native;
    configure(native);
    const auto expected = strike(native);
    auto owned = scratch();
    good(owned.createDirectory());
    ScopeGuard remove{[&] { owned.deleteRecursively(); }};
    auto roundtripFile = [&](const String &title, const MemoryBlock &encoded)
    {
        auto file = owned.getChildFile(title + ".vstpreset");
        MemoryBlock loaded;
        expect(file.replaceWithData(encoded.getData(), encoded.getSize()) && file.loadFileAsData(loaded) &&
                   encoded == loaded,
               "archive preset round-trip");
        return loaded;
    };
    MemoryBlock archived;
    good(presets::capture(native, "meridian", archived));
    good(presets::apply(*external, {}, roundtripFile("From Undercut", archived)));
    expect(diff(expected, strike(*external)) < 1.e-6, "native preset sounds different in the real VST3");
    MemoryBlock back;
    good(presets::capture(*external, {}, back));
    meridian::Processor reimported;
    good(presets::apply(reimported, "meridian", roundtripFile("From external", back)));
    expect(diff(expected, strike(reimported)) < 1.e-6,
           "external .vstpreset did not restore in independent native instrument");
    auto directory = SystemStats::getEnvironmentVariable("UNDERCUT_MERIDIAN_PRESET_PROOF", {});
    if (directory.isNotEmpty())
    {
        File save(directory);
        good(save.createDirectory());
        auto a = save.getChildFile("Copper room - Native.vstpreset"),
             b = save.getChildFile("Copper room - VST3.vstpreset");
        expect(a.replaceWithData(archived.getData(), archived.getSize()) &&
                   b.replaceWithData(back.getData(), back.getSize()),
               "store checked preset artifacts");
        writeFloat(save.getChildFile("Native recall.wav"), expected);
        writeFloat(save.getChildFile("External recall.wav"), strike(*external));
    }
}
} // namespace studio
