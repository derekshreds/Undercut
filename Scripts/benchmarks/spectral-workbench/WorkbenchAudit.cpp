#include "Plugins/ParametricEQ.h"
#include "Plugins/SpectralWorkbench.h"
#include "Source/Engine/PresetInterchange.h"
#include <juce_audio_formats/juce_audio_formats.h>
#include <iomanip>
#include <iostream>
#include <map>

using namespace juce;
using namespace studio;
using namespace studio::spectral;
namespace
{
void require(bool value, const String &detail)
{
    if (!value)
        throw std::runtime_error(detail.toStdString());
}

AudioBuffer<float> readStereo(const File &file)
{
    WavAudioFormat format;
    auto input = file.createInputStream();
    require(input != nullptr, "Cannot open " + file.getFullPathName());
    std::unique_ptr<AudioFormatReader> r(format.createReaderFor(input.release(), true));
    require(r && r->sampleRate == 48000 && r->numChannels == 2 && r->lengthInSamples >= 8192 &&
                r->lengthInSamples <= 48000 * 180,
            "Use a stereo 48 kHz WAV between one complete window and three minutes");
    AudioBuffer<float> out(2, int(r->lengthInSamples));
    require(r->read(&out, 0, out.getNumSamples(), 0, true, true), "WAV decode failed");
    return out;
}

void writeStereo(const File &file, const AudioBuffer<float> &signal)
{
    require(!file.exists(), "Output already exists");
    WavAudioFormat format;
    std::unique_ptr<OutputStream> stream = file.createOutputStream();
    auto writer = format.createWriterFor(
        stream, AudioFormatWriterOptions().withNumChannels(2).withSampleRate(48000).withBitsPerSample(24));
    require(writer && writer->writeFromAudioSampleBuffer(signal, 0, signal.getNumSamples()),
            "Cannot write " + file.getFileName());
}
struct Candidate
{
    double hz = 0, seconds = 0;
    float input = -100.f, key = -100.f, priority = -100.f;
    int count = 0;
};
std::vector<Candidate> scan(const AudioBuffer<float> &main, const AudioBuffer<float> &key)
{
    SpectralAnalyser display;
    SpectrumFrame frame;
    frame.numSamples = 8192;
    frame.rate = 48000;
    frame.mainChannels = frame.keyChannels = 2;
    frame.epoch = 1;
    std::map<int, Candidate> notes;
    for (int start = 0; start + frame.numSamples <= main.getNumSamples(); start += 4096)
    {
        auto copy = [&](const AudioBuffer<float> &signal, int channel, std::vector<float> &dest) {
            auto *x = signal.getReadPointer(channel, start);
            dest.assign(x, x + frame.numSamples);
        };
        frame.sourceStart = start;
        copy(main, 0, frame.preLeft);
        copy(main, 1, frame.preRight);
        frame.left = frame.preLeft;
        frame.right = frame.preRight;
        copy(key, 0, frame.keyLeft);
        copy(key, 1, frame.keyRight);
        display.update(frame, SpectrumChannel::stereo);
        const auto shared = sharedTones(display);
        for (const auto &tone : shared)
        {
            if (tone.programmeDb < -55 || tone.keyDb < -50)
                continue;
            const int midi = roundToInt(69. + 12. * std::log2(tone.hz / 440.));
            auto &note = notes[midi];
            ++note.count;
            const float strength = std::min(tone.programmeDb, tone.keyDb);
            if (strength > note.priority)
            {
                note.hz = tone.hz;
                note.seconds = (start + frame.numSamples / 2) / 48000.;
                note.input = tone.programmeDb;
                note.key = tone.keyDb;
                note.priority = strength;
            }
        }
    }
    std::vector<Candidate> ranked;
    for (const auto &[index, c] : notes)
        ranked.push_back(c);
    std::stable_sort(ranked.begin(), ranked.end(),
                     [](const auto &a, const auto &b) { return a.count > b.count; });
    return ranked;
}

struct VstHost
{
    AudioPluginFormatManager formats;
    VstHost() { addDefaultFormatsToManager(formats); }
    std::unique_ptr<AudioPluginInstance> load(File file)
    {
        OwnedArray<PluginDescription> descriptions;
        for (auto *format : formats.getFormats())
            if (format->getName() == "VST3")
                format->findAllTypesForFile(descriptions, file.getFullPathName());
        require(descriptions.size() == 1 && descriptions[0]->name == "Spectral EQ",
                "Could not scan " + file.getFullPathName());
        String error;
        auto result = formats.createPluginInstance(*descriptions[0], 48000, 256, error);
        require(result != nullptr, error);
        return result;
    }
};

void set(Processor &processor, int slot, const char *field, float physical)
{
    auto *p = processor.parameters.getParameter(parameterID(slot, field));
    require(p != nullptr, field);
    p->setValueNotifyingHost(p->convertTo0to1(physical));
}

void transfer(AudioProcessor &from, AudioProcessor &to)
{
    MemoryBlock data;
    auto a = presets::capture(from, "spectral-eq", data);
    require(a.wasOk(), a.getErrorMessage());
    auto b = presets::apply(to, {}, data);
    require(b.wasOk(), b.getErrorMessage());
}

AudioBuffer<float> render(AudioProcessor &p, const AudioBuffer<float> &in, const AudioBuffer<float> &key)
{
    constexpr int block = 256;
    auto layout = p.getBusesLayout();
    require(layout.inputBuses.size() == 2, "missing sidechain");
    layout.inputBuses.set(1, AudioChannelSet::stereo());
    require(p.setBusesLayout(layout), "could not activate key input");
    p.setNonRealtime(true);
    p.setRateAndBufferSizeDetails(48000, block);
    p.prepareToPlay(48000, block);
    AudioBuffer<float> out(2, in.getNumSamples()), scratch(4, block);
    MidiBuffer midi;
    for (int offset = 0; offset < out.getNumSamples(); offset += block)
    {
        const int n = std::min(block, out.getNumSamples() - offset);
        for (int c = 0; c < 2; ++c)
        {
            scratch.copyFrom(c, 0, in, c, offset, n);
            scratch.copyFrom(c + 2, 0, key, c, offset, n);
        }
        AudioBuffer<float> data(scratch.getArrayOfWritePointers(), 4, n);
        p.processBlock(data, midi);
        for (int c = 0; c < 2; ++c)
            out.copyFrom(c, offset, data, c, 0, n);
    }
    p.releaseResources();
    return out;
}
struct Difference
{
    double maximum = 0., rms = 0.;
};
Difference compare(const AudioBuffer<float> &a, const AudioBuffer<float> &b)
{
    Difference result;
    for (int c = 0; c < 2; ++c)
        for (int i = 0; i < a.getNumSamples(); ++i)
        {
            const double difference = double(a.getSample(c, i)) - b.getSample(c, i);
            result.maximum = std::max(result.maximum, std::abs(difference));
            result.rms += difference * difference;
        }
    result.rms = std::sqrt(result.rms / (2. * a.getNumSamples()));
    return result;
}
} // namespace
int main(int argc, char **argv)
{
    ScopedJuceInitialiser_GUI gui;
    try
    {
        if (argc == 5 && String(argv[1]) == "--host-state")
        {
            const auto file = [&](int i) {
                return File::getCurrentWorkingDirectory().getChildFile(String::fromUTF8(argv[i]));
            };
            require(!file(4).exists(), "Use a fresh output path");
            MemoryBlock state;
            require(state.fromBase64Encoding(file(3).loadFileAsString().trim()),
                    "Invalid base64 native state");
            Processor native;
            native.setStateInformation(state.getData(), int(state.getSize()));
            VstHost host;
            auto external = host.load(file(2));
            transfer(native, *external);
            external->getStateInformation(state);
            DynamicObject::Ptr descriptor = new DynamicObject;
            descriptor->setProperty("identifier", external->getPluginDescription().createIdentifierString());
            descriptor->setProperty("state", state.toBase64Encoding());
            DynamicObject::Ptr mapping=new DynamicObject;
            std::map<String,RangedAudioParameter*> byName;
            for(auto* parameter:native.getParameters())
                if(auto* actual=dynamic_cast<RangedAudioParameter*>(parameter))byName.emplace(actual->getName(128),actual);
            for(auto* target:external->getParameters())
            {
                auto* hosted=dynamic_cast<HostedAudioProcessorParameter*>(target);
                auto original=byName.find(target->getName(128));
                if(!hosted || original==byName.end())continue;
                DynamicObject::Ptr detail=new DynamicObject;
                detail->setProperty("parameterId",hosted->getParameterID());
                detail->setProperty("parameterIndex",target->getParameterIndex());
                detail->setProperty("parameterName",target->getName(128));
                const auto id=original->second->getParameterID();
                mapping->setProperty(Identifier(id),var(detail.get()));
                if(id=="band9_range")
                    for(const auto& field:detail->getProperties())descriptor->setProperty(field.name,field.value);
            }
            descriptor->setProperty("parameters",var(mapping.get()));
            require(descriptor->hasProperty("parameterId"), "Missing native-to-hosted automation target");
            require(file(4).replaceWithText(JSON::toString(var(descriptor.get()))),
                    "Cannot write converted state");
            return 0;
        }
        require(argc == 3 || argc == 6, "Usage: SpectralWorkbenchAudit program.wav key.wav [candidate.vst3 "
                                        "previous.vst3 new-output-dir]");
        auto file = [&](int i) {
            return File::getCurrentWorkingDirectory().getChildFile(String::fromUTF8(argv[i]));
        };
        const auto programme = readStereo(file(1)), key = readStereo(file(2));
        require(programme.getNumSamples() == key.getNumSamples(), "Aligned files must have equal lengths");
        const auto candidates = scan(programme, key);
        std::cout << std::setprecision(10) << "window_count,hz,strongest_seconds,programme_dbfs,key_dbfs\n";
        for (const auto &c : candidates)
            std::cout << c.count << "," << c.hz << "," << c.seconds << "," << c.input << "," << c.key << "\n";
        if (argc == 3)
            return 0;
        require(!candidates.empty(), "No common measured tones");
        const auto destination = file(5);
        require(!destination.exists() && destination.createDirectory().wasOk(), "Choose a new output folder");
        VstHost host;
        const int oldProgrammes=host.load(file(4))->getNumPrograms();
        require(oldProgrammes>0,"Archived plug-in has no programs");
        for (int i = 0; i < oldProgrammes; ++i)
        {
            auto old = host.load(file(4)), fresh = host.load(file(3));
            old->setCurrentProgram(i);
            MemoryBlock state;
            old->getStateInformation(state);
            fresh->setStateInformation(state.getData(), int(state.getSize()));
            const auto reference = render(*old, programme, key), candidate = render(*fresh, programme, key);
            const auto error = compare(reference, candidate);
            std::cout << "archived preset " << i << " peak=" << error.maximum << " rms=" << error.rms << "\n";
            require(error.maximum <= 0.000002, "Migrated VST3 program changed audibly");
        }
        Processor p;
        const auto &target = candidates.front();
        set(p, 8, "enabled", 1);
        set(p, 8, "shape", 2);
        set(p, 8, "hz", float(target.hz));
        set(p, 8, "q", 1.4f);
        set(p, 8, "range", -4);
        set(p, 8, "threshold", std::clamp(target.key - 10.f, -72.f, 0.f));
        set(p, 8, "key", 1);
        set(p, 8, "dynamic", 1);
        auto fresh = host.load(file(3));
        transfer(p, *fresh);
        const auto wet = render(p, programme, key), external = render(*fresh, programme, key);
        const auto remap = compare(wet, external), action = compare(wet, programme);
        std::cout << "band 9: " << target.hz << " Hz, threshold " << p.band(8).threshold
                  << " dBFS; native versus VST peak " << remap.maximum << ", keyed versus dry peak "
                  << action.maximum << " rms " << action.rms << "\n";
        require(remap.maximum < 2e-6 && action.maximum > 1e-4,
                "Expected an active, matching external-key cut");
        AudioBuffer<float> noKey(2, key.getNumSamples());
        noKey.clear();
        const auto idle = render(*fresh, programme, noKey);
        const auto idleDifference = compare(programme, idle);
        std::cout << "unkeyed peak=" << idleDifference.maximum << "\n";
        require(idleDifference.maximum < 2e-6, "Silent key altered the sound");
        writeStereo(destination.getChildFile("Original.wav"), programme);
        writeStereo(destination.getChildFile("Keyed.wav"), wet);
        MemoryBlock state;
        p.getStateInformation(state);
        require(destination.getChildFile("Native state.txt").replaceWithText(state.toBase64Encoding()),
                "Cannot save example patch");
        return 0;
    }
    catch (const std::exception &e)
    {
        std::cerr << e.what() << "\n";
        return 1;
    }
}
