#include "../Plugins/Builtins.h"
#include "../Source/Engine/PresetInterchange.h"
#include <cmath>
#include <complex>
#include <iostream>
#include <stdexcept>

namespace studio
{
namespace
{
using namespace juce;
struct Target
{
    const char *id;
    const char *testParameter;
    const char *classID;
};
constexpr Target targets[]{{"tide-rider","target","ABCDEF019182FAEB5367487354696431"},
                          {"parallax","band1Width","ABCDEF019182FAEB5367487350617231"},
                           {"synth", "detune", "ABCDEF019182FAEB53674873456D6231"},
                           {"pad", "detune", "ABCDEF019182FAEB5367487344726631"},
                           {"eq", "trim", "ABCDEF019182FAEB53674873436E7131"},
                           {"compressor", "makeup", "ABCDEF019182FAEB5367487350727331"},
                           {"limiter", "ceiling", "ABCDEF019182FAEB5367487342636E31"},
                           {"multiband", "output", "ABCDEF019182FAEB53674873506D6231"},
                           {"spectral-eq", "output", "ABCDEF019182FAEB5367487353706531"},
                           {"reverb", "decay", "ABCDEF019182FAEB5367487348616C31"},
                           {"echo", "feedback", "ABCDEF019182FAEB5367487345636831"},
                           {"chorus", "mix", "ABCDEF019182FAEB536748734F726231"},
                           {"flanger", "feedback", "ABCDEF019182FAEB53674873466C6731"},
                           {"crusher", "mix", "ABCDEF019182FAEB5367487347726E31"},
                           {"saturator", "drive", "ABCDEF019182FAEB53674873416C6F31"},
                           {"pulse-duck", "depth", "ABCDEF019182FAEB53674873506C7331"},
                           {"transient", "attack", "ABCDEF019182FAEB5367487343727331"},
                           {"pendulum", "depth", "ABCDEF019182FAEB5367487350656E31"},
                           {"vector", "cutoff", "ABCDEF019182FAEB5367487356656331"}};
void ensure(bool predicate, const String &reason)
{
    if (!predicate)
        throw std::runtime_error(("VST3 preset interchange: " + reason).toStdString());
}
void accepted(const Result &result) { ensure(result.wasOk(), result.getErrorMessage()); }
AudioProcessorParameter *byId(AudioProcessor &p, const String &id)
{
    for (auto *x : p.getParameters())
        if (auto *h = dynamic_cast<HostedAudioProcessorParameter *>(x); h && h->getParameterID() == id)
            return x;
    throw std::runtime_error("Test parameter ID unavailable");
}
AudioProcessorParameter *byName(AudioProcessor &p, const String &name)
{
    for (auto *x : p.getParameters())
        if (x->getName(256) == name)
            return x;
    throw std::runtime_error(("Missing hosted parameter " + name).toStdString());
}
void equalValue(AudioProcessorParameter &p, float expected, const String &step)
{
    ensure(std::abs(p.getValue() - expected) < .003f,
           step + " expected " + String(expected, 4) + ", got " + String(p.getValue(), 4));
}
void edit(AudioProcessorParameter &p, float v)
{
    p.beginChangeGesture();
    p.setValueNotifyingHost(v);
    p.endChangeGesture();
}
void process(AudioProcessor &p)
{
    AudioBuffer<float> b(jmax(2, jmax(p.getTotalNumInputChannels(), p.getTotalNumOutputChannels())), 128);
    MidiBuffer m;
    b.clear();
    p.processBlock(b, m);
}

// Independently build the smallest standard preset using a Comp chunk only. Old JUCE processors
// produced just the processor state, without the wrapper's bypass trailer or separate controller chunk.
MemoryBlock fixture(const char *cid, const MemoryBlock &component)
{
    MemoryOutputStream s;
    s.write("VST3", 4);
    s.writeInt(1);
    s.write(cid, 32);
    s.writeInt64((int64)(48 + component.getSize()));
    s.write(component.getData(), component.getSize());
    s.write("List", 4);
    s.writeInt(1);
    s.write("Comp", 4);
    s.writeInt64(48);
    s.writeInt64((int64)component.getSize());
    return {s.getData(), s.getDataSize()};
}
struct RawPreset final : ExtensionsVisitor
{
    explicit RawPreset(const MemoryBlock *incoming = nullptr) : in(incoming) {}
    const MemoryBlock *in;
    MemoryBlock out;
    bool ok = false;
    void visitVST3Client(const VST3Client &client) override
    {
        if (in)
            ok = client.setPreset(*in);
        else
        {
            out = client.getPreset();
            ok = !out.isEmpty();
        }
    }
};
std::unique_ptr<AudioPluginInstance> openPlugin(AudioPluginFormatManager &fm, const File &folder,
                                                const String &name)
{
    const auto found = folder.findChildFiles(File::findFilesAndDirectories, true, name + ".vst3");
    ensure(!found.isEmpty(), "Missing external bundle " + name);
    OwnedArray<PluginDescription> descriptions;
    for (auto *f : fm.getFormats())
        if (f->getName() == "VST3")
            f->findAllTypesForFile(descriptions, found[0].getFullPathName());
    ensure(descriptions.size() == 1 && descriptions[0]->name == name, "External bundle identity mismatch");
    String error;
    auto p = fm.createPluginInstance(*descriptions[0], 48000, 128, error);
    ensure(p != nullptr, error);
    p->disableNonMainBuses();
    p->prepareToPlay(48000, 128);
    return p;
}
void malformedChecks(const MemoryBlock &valid, const Target &target)
{
    auto receiver = createBuiltin(target.id);
    auto *param = byId(*receiver, target.testParameter);
    edit(*param, .41f);
    const auto expected = param->getValue();
    auto reject = [&](const MemoryBlock &bytes)
    {
        ensure(presets::apply(*receiver, target.id, bytes).failed(), "Malformed preset accepted");
        equalValue(*param, expected, "Invalid preset changed target");
    };
    MemoryBlock raw;
    receiver->getStateInformation(raw);
    reject(raw);
    auto copy = valid;
    auto *d = (unsigned char *)copy.getData();
    d[0] = 'X';
    reject(copy);
    copy = valid;
    d = (unsigned char *)copy.getData();
    d[8] = 'Z';
    reject(copy);
    copy = valid;
    d = (unsigned char *)copy.getData();
    std::memset(d + 40, 0xff, 8);
    reject(copy);
    copy = valid;
    d = (unsigned char *)copy.getData();
    std::memset(d + copy.getSize() - 8, 0xff, 8);
    reject(copy);
    copy = valid;
    copy.setSize(copy.getSize() - 1);
    reject(copy);
    auto wrong = createBuiltin("eq");
    MemoryBlock wrongState;
    wrong->getStateInformation(wrongState);
    reject(fixture(target.classID, wrongState));
    auto original = AudioProcessor::getXmlFromBinary(raw.getData(), (int)raw.getSize());
    ensure(original && original->getFirstChildElement(), "No native parameter fixture");
    for (const char *invalidValue : {"1e", "1..5", "1e200"})
    {
        original->getFirstChildElement()->setAttribute("value", invalidValue);
        MemoryBlock broken;
        AudioProcessor::copyXmlToBinary(*original, broken);
        reject(fixture(target.classID, broken));
    }
    const auto directory = ByteOrder::littleEndianInt64(static_cast<const char *>(valid.getData()) + 40);
    const char *bytes = (const char *)valid.getData();
    MemoryBlock overlap(valid.getData(), (size_t)directory + 8);
    auto *count = (unsigned char *)overlap.getData() + directory + 4;
    count[0] = 2;
    overlap.append(bytes + directory + 8, 20);
    overlap.append("Cont", 4);
    overlap.append(bytes + directory + 12, 16);
    reject(overlap);
    copy = valid;
    d = (unsigned char *)copy.getData();
    const int markerLength = (int)std::strlen("JUCEPrivateData");
    ensure(!std::memcmp(d + directory - markerLength, "JUCEPrivateData", (size_t)markerLength),
           "Missing wrapper fixture");
    std::memset(d + directory - markerLength - 8, 0xff, 8);
    reject(copy);
}
void hostedSubBass(AudioPluginInstance &plugin)
{
    auto native = createBuiltin("spectral-eq");
    auto set = [&](const String &id, float physical) {
        auto *p = dynamic_cast<RangedAudioParameter *>(byId(*native, id));
        ensure(p != nullptr, "Missing physical Spectral parameter " + id);
        p->setValueNotifyingHost(p->convertTo0to1(physical));
    };
    for (int i = 1; i <= 8; ++i)
        set("band" + String(i) + "_enabled", i == 1 ? 1.f : 0.f);
    set("band1_shape", 2);
    set("band1_hz", 20);
    set("band1_q", 12);
    set("band1_gain", -12);
    set("band1_dynamic", 0);
    set("phaseMode", 1);
    plugin.setNonRealtime(true);
    constexpr int block = 257;
    AudioBuffer<float> work(2, block);
    MidiBuffer midi;
    // Compare the external VST3 against the independently rendered native impulse for this rate.
    // A finite Standard kernel has a different bin grid at 44.1 kHz than it does at 48 kHz.
    struct Reference { double rate; int standardDelay; std::array<double,3> gain; };
    constexpr Reference references[]{{44100.,8192,{-4.59894,-11.49453,-11.95804}},
        {48000.,8192,{-7.05348,-11.33513,-11.93884}}, {88200.,16384,{-4.59895,-11.49453,-11.95904}},
        {96000.,16384,{-7.05348,-11.33513,-11.94025}}, {192000.,32768,{-7.05348,-11.34653,-11.94092}}};
    for (const auto& ref : references)
        for (int tier = 0; tier < 3; ++tier)
        {
            const double rate=ref.rate;
            plugin.releaseResources();
            set("linearResolution", float(tier));
            MemoryBlock preset;
            accepted(presets::capture(*native, "spectral-eq", preset));
            accepted(presets::apply(plugin, {}, preset));
            plugin.setRateAndBufferSizeDetails(rate, block);
            plugin.prepareToPlay(rate, block);
            const int delay = plugin.getLatencySamples();
            const int expected = ref.standardDelay*(tier==0 ? 1 : tier==1 ? 4 : 8);
            ensure(delay == expected,
                   "Hosted EQ reported " + String(delay) + " frames, expected " + String(expected));
            std::complex<double> response{};
            const auto w = MathConstants<double>::twoPi * 20. / rate;
            const auto step = std::polar(1., -w);
            const int end = 2 * delay + 3 * block;
            for (int start = 0; start < end; start += block)
            {
                const int n = std::min(block, end - start);
                AudioBuffer<float> portion(work.getArrayOfWritePointers(), 2, n);
                portion.clear();
                if (!start)
                    portion.setSample(0, 0, 1.f);
                plugin.processBlock(portion, midi);
                auto phase = std::polar(1., -w * (start - delay));
                for (int i = 0; i < n; ++i, phase *= step)
                    response += double(portion.getSample(0, i)) * phase;
            }
            const double gain = 20 * std::log10(std::abs(response));
            const double error = std::abs(gain + 12.);
            ensure(std::abs(std::arg(response)) < .001, "Sub-bass phase alignment changed through VST3");
            ensure(std::isfinite(gain) && std::abs(gain-ref.gain[size_t(tier)])<.02 && (tier!=2 || error<.15),
                   "Hosted 20 Hz Q12 response was " + String(gain, 5) + " dB at " + String(rate, 0) + " Hz");
            std::cout << "Spectral VST3 20 Hz Q12 at " << rate << " Hz, resolution " << tier << ", delay "
                      << delay << " frames, measured " << gain << " dB\n";
        }
}
void deviceChecks(const Target &target, AudioPluginFormatManager &formats, const File &folder)
{
    auto source = createBuiltin(target.id);
    auto receiver = createBuiltin(target.id);
    auto *sourceParam = byId(*source, target.testParameter);
    const int program = source->getNumPrograms() - 1;
    source->setCurrentProgram(program);
    edit(*sourceParam, .317f);
    const auto edited = sourceParam->getValue();
    MemoryBlock portable;
    accepted(presets::capture(*source, target.id, portable));
    ensure(portable.getSize() > 76 && !std::memcmp((const char *)portable.getData() + 8, target.classID, 32),
           "Incorrect native class " + source->getName());
    accepted(presets::apply(*receiver, "builtin:" + String(target.id), portable));
    equalValue(*byId(*receiver, target.testParameter), edited, "Native edit recall");
    ensure(receiver->getCurrentProgram() == program, "Lost native program " + source->getName());
    MemoryBlock raw;
    source->getStateInformation(raw);
    auto older = fixture(target.classID, raw);
    edit(*byId(*receiver, target.testParameter), .91f);
    accepted(presets::apply(*receiver, target.id, older));
    equalValue(*byId(*receiver, target.testParameter), edited, "Earlier unwrapped component");
    // Some JUCE wrappers append their magic trailer with zero private bytes.
    MemoryOutputStream emptyTrailer;
    emptyTrailer.writeInt64(0);
    emptyTrailer.writeInt64(0);
    emptyTrailer.write("JUCEPrivateData", 15);
    MemoryBlock wrapped = raw;
    wrapped.append(emptyTrailer.getData(), emptyTrailer.getDataSize());
    edit(*byId(*receiver, target.testParameter), .87f);
    accepted(presets::apply(*receiver, target.id, fixture(target.classID, wrapped)));
    equalValue(*byId(*receiver, target.testParameter), edited, "Zero-length wrapper trailer");
    if (String(target.id) == "vector")
    {
        malformedChecks(portable, target);
        auto unrelated = createBuiltin("synth");
        auto *unchanged = byId(*unrelated, "tone");
        float before = unchanged->getValue();
        ensure(presets::apply(*unrelated, "synth", portable).failed(), "Wrong-class preset loaded");
        equalValue(*unchanged, before, "Wrong-class import");
    }
    if (folder == File{})
        return;
    auto external = openPlugin(formats, folder, source->getName());
    auto *externalParam = byName(*external, sourceParam->getName(256));
    // Read the native file through Steinberg's actual preset loader, without using our importer.
    RawPreset directLoad(&portable);
    external->getExtensions(directLoad);
    ensure(directLoad.ok, "Independent host rejected native preset: " + source->getName());
    MemoryBlock sync;
    external->getStateInformation(sync);
    external->setStateInformation(sync.getData(), (int)sync.getSize());
    equalValue(*externalParam, edited, "Native to external " + source->getName());
    const bool tempoPreset = StringArray{"chorus", "flanger"}.contains(target.id);
    if (tempoPreset)
    {
        ensure(program == 4 && external->getNumPrograms() == 4 && external->getCurrentProgram() == 0,
               "VST3's four original Program automation positions changed for " + source->getName());
        RawPreset extra;
        external->getExtensions(extra);
        ensure(extra.ok, "Failed to capture the hosted tempo preset");
        accepted(presets::apply(*receiver, target.id, extra.out));
        ensure(receiver->getCurrentProgram() == program, "Hosted state lost the fifth factory program");
        equalValue(*byId(*receiver, "syncDivision"), byId(*source, "syncDivision")->getValue(), "Hosted tempo preset recall");
    }
    else if (String(target.id) == "vector")
    {
        constexpr int originalVstPrograms = 41;
        ensure(program == originalVstPrograms + 1 && external->getNumPrograms() == originalVstPrograms &&
                   external->getCurrentProgram() == 0,
               "Vector's original VST3 Program automation positions changed");

        constexpr std::array<const char*, 2> additional{"Motion / Saw Current", "Bass / Low Ripple"};
        for (size_t extra = 0; extra < additional.size(); ++extra)
        {
            const int index = originalVstPrograms + int(extra);
            source->setCurrentProgram(index);
            MemoryBlock preset;
            accepted(presets::capture(*source, target.id, preset));
            RawPreset loadExtra(&preset);
            external->getExtensions(loadExtra);
            ensure(loadExtra.ok, "Could not load the appended Vector preset in the host");
            MemoryBlock syncExtra;
            external->getStateInformation(syncExtra);
            external->setStateInformation(syncExtra.getData(), int(syncExtra.getSize()));
            const auto blend = byId(*source, "oscCSawBlend")->getValue();
            equalValue(*byName(*external, "Osc C saw blend"), blend, "Appended Vector waveform blend in the host");
            RawPreset savedExtra;
            external->getExtensions(savedExtra);
            ensure(savedExtra.ok, "Failed to capture the appended Vector preset from the host");
            receiver->setCurrentProgram(0);
            accepted(presets::apply(*receiver, target.id, savedExtra.out));
            ensure(receiver->getCurrentProgram() == index && receiver->getProgramName(index) == additional[extra],
                   "Hosted state lost an appended Vector factory preset");
            equalValue(*byId(*receiver, "oscCSawBlend"), blend, "Appended Vector waveform blend from the hosted file");
        }

        external->setCurrentProgram(originalVstPrograms - 1);
        process(*external);
        ensure(external->getCurrentProgram() == originalVstPrograms - 1 &&
                   external->getProgramName(originalVstPrograms - 1) == "Motion / Accent Wings",
               "Vector's last original hosted Program slot moved");
    }
    else if (external->getNumPrograms() > 1)
        ensure(external->getCurrentProgram() == program, "External program recall " + source->getName());
    if (StringArray{"echo", "chorus", "flanger", "crusher", "saturator", "pulse-duck", "transient", "pendulum"}.contains(target.id))
    {
        source->setRateAndBufferSizeDetails(48000, 128);
        source->prepareToPlay(48000, 128);
        ensure(source->getLatencySamples() == external->getLatencySamples(), "Hosted latency changed for " + source->getName());
        MidiBuffer midi;
        AudioBuffer<float> native(2, 128), hosted(2, 128);
        float residual = 0.f;
        for (int frame = 0; frame < 53000; frame += 128)
        {
            for (int i = 0; i < 128; ++i)
                for (int ch = 0; ch < 2; ++ch)
                    native.setSample(ch, i, frame == 0 && i == 0 ? .7f : float(.35 * std::sin((frame + i) * (.016 + .01 * ch))));
            hosted.makeCopyOf(native);
            source->processBlock(native, midi);
            external->processBlock(hosted, midi);
            for (int ch = 0; ch < 2; ++ch)
                for (int i = 0; i < 128; ++i)
                    residual = std::max(residual, std::abs(hosted.getSample(ch, i) - native.getSample(ch, i)));
        }
        ensure(residual < .000002f, "Hosted DSP changed for " + source->getName() + " / peak error " + String(residual, 9));
        source->releaseResources();
    }
    auto otherProgram = external->getNumPrograms() > 1 ? 1 : 0;
    external->setCurrentProgram(otherProgram);
    process(*external);
    edit(*externalParam, .741f);
    process(*external);
    const float second = externalParam->getValue();
    // Generate a second file through the raw VST3 extension, independently of our capture path.
    RawPreset directSave;
    external->getExtensions(directSave);
    ensure(directSave.ok, "Independent host capture failed");
    accepted(presets::apply(*receiver, target.id, directSave.out));
    equalValue(*byId(*receiver, target.testParameter), second, "External to native " + source->getName());
    ensure(receiver->getCurrentProgram() == otherProgram,
           "External program did not transfer to native " + source->getName());
    MemoryBlock hosted;
    accepted(presets::capture(*external, {}, hosted));
    auto fresh = openPlugin(formats, folder, source->getName());
    accepted(presets::apply(*fresh, {}, hosted));
    equalValue(*byName(*fresh, sourceParam->getName(256)), second,
               "Hosted transfer to fresh instance " + source->getName());
    if (String(target.id) == "eq")
    {
        auto wrong = createBuiltin("pad");
        MemoryBlock other;
        accepted(presets::capture(*wrong, "pad", other));
        ensure(presets::apply(*fresh, {}, other).failed(), "Wrong class accepted by hosted importer");
        equalValue(*byName(*fresh, sourceParam->getName(256)), second, "Hosted wrong-class rejection");
    }
    if(String(target.id)=="spectral-eq")hostedSubBass(*fresh);
    fresh->releaseResources();
    external->releaseResources();
}
} // namespace
void checkPresetInterchange(const juce::File &vstFolder)
{
    juce::AudioPluginFormatManager formats;
    juce::addDefaultFormatsToManager(formats);
    for (const auto &device : targets)
        deviceChecks(device, formats, vstFolder);
}
} // namespace studio
