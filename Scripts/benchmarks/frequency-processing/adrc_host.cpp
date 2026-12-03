// Independent VST3 console host. The packaged effect is the only Undercut code
// executed by this benchmark. All input/output uses 48 kHz stereo float32 LE.
#include <juce_audio_processors/juce_audio_processors.h>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <vector>

namespace
{
constexpr double rate = 48000.;
constexpr int block = 256;
void require(bool ok, const juce::String& reason)
{
    if (!ok)
        throw std::runtime_error(reason.toStdString());
}
} // namespace
int main(int argc, char** argv)
{
    try
    {
        require(argc == 5, "adrc_host bundle.vst3 input.f32 output.f32 active|neutral");
        juce::ScopedJuceInitialiser_GUI init;
        const auto bundle =
            juce::File::getCurrentWorkingDirectory().getChildFile(juce::String::fromUTF8(argv[1]));
        juce::AudioPluginFormatManager manager;
        juce::addDefaultFormatsToManager(manager);
        juce::OwnedArray<juce::PluginDescription> descriptions;
        for (auto* format : manager.getFormats())
            if (format->getName() == "VST3")
                format->findAllTypesForFile(descriptions, bundle.getFullPathName());
        require(descriptions.size() == 1, "Expected one class in supplied VST3 bundle");
        const auto& desc = *descriptions[0];
        require(desc.pluginFormatName == "VST3" && desc.name == "Spectral EQ", "Unexpected VST3 class");
        juce::String error;
        auto processor = manager.createPluginInstance(desc, rate, block, error);
        require(bool(processor), "Could not instantiate VST3 " + error);
        auto layout = processor->getBusesLayout();
        layout.inputBuses.set(0, juce::AudioChannelSet::stereo());
        layout.outputBuses.set(0, juce::AudioChannelSet::stereo());
        if (layout.inputBuses.size() > 1)
            layout.inputBuses.set(1, juce::AudioChannelSet::disabled());
        require(processor->setBusesLayout(layout), "Stereo layout failed");

        auto set = [&](juce::String name, float value, bool choice = false)
        {
            for (auto* param : processor->getParameters())
            {
                if (param->getName(256) != name)
                    continue;
                const float norm = choice ? value : param->getValueForText(juce::String(value, 5));
                param->setValueNotifyingHost(norm);
                std::cout << name << " = " << param->getText(param->getValue(), 64) << " (normalized "
                          << param->getValue() << ")\n";
                return;
            }
            throw std::runtime_error("Missing external parameter " + name.toStdString());
        };
        const bool active = juce::String(argv[4]) == "active";
        require(active || juce::String(argv[4]) == "neutral", "Unknown mode");
        for (int i = 1; i <= 24; ++i)
            set("Band " + juce::String(i) + " enabled", float(active && i == 5), true);
        set("Output trim", 0);
        set("Phase mode", 0, true);
        set("Frequency processing", 1, true);
        set("Band 5 processing", 1, true);
        set("Band 5 frequency detector", 0, true);
        set("Band 5 detector source", 0, true);
        set("Band 5 placement", 0, true);
        set("Band 5 shape", .5f, true);
        set("Band 5 gain", 0);
        set("Band 5 dynamics", 1, true);
        set("Band 5 frequency", 1830);
        set("Band 5 Q", .82f);
        set("Band 5 threshold", -33);
        set("Band 5 dynamic range", -11);
        set("Band 5 selectivity", 96);
        set("Band 5 attack", 6);
        set("Band 5 release", 145);
        processor->setNonRealtime(true);
        processor->setRateAndBufferSizeDetails(rate, block);
        processor->prepareToPlay(rate, block);
        const auto latency = processor->getLatencySamples();
        require(latency == 2560, "Unexpected VST3-reported latency " + juce::String(latency));
        std::cout << "hosted=" << desc.createIdentifierString() << "\nversion=" << desc.version
                  << "\nlatency=" << latency << "\n";

        std::ifstream src(argv[2], std::ios::binary | std::ios::ate);
        require(src.good(), "Opening source");
        const auto bytes = std::int64_t(src.tellg());
        require(bytes > 0 && bytes % 8 == 0 && bytes / 8 < 48000 * 60 * 20,
                "Expected bounded stereo float32 input");
        src.seekg(0);
        std::ofstream dest(argv[3], std::ios::binary);
        require(dest.good(), "Opening destination");
        const int frames = int(bytes / 8);
        std::array<float, block * 2> samples{};
        juce::AudioBuffer<float> buffer(2, block);
        juce::MidiBuffer midi;
        for (int at = 0; at < frames + latency; at += block)
        {
            const int count = std::min(block, frames + latency - at),
                      fromFile = std::clamp(frames - at, 0, count);
            samples.fill(0);
            if (fromFile > 0)
            {
                src.read(reinterpret_cast<char*>(samples.data()), fromFile * 8);
                require(src.good(), "Reading fixture");
            }
            for (int i = 0; i < count; ++i)
                for (int c = 0; c < 2; ++c)
                    buffer.setSample(c, i, samples[size_t(i * 2 + c)]);
            juce::AudioBuffer<float> view(buffer.getArrayOfWritePointers(), 2, count);
            processor->processBlock(view, midi);
            for (int i = 0; i < count; ++i)
                for (int c = 0; c < 2; ++c)
                    samples[size_t(i * 2 + c)] = buffer.getSample(c, i);
            dest.write(reinterpret_cast<const char*>(samples.data()), count * 8);
        }
        require(dest.good(), "Writing output");
        processor->releaseResources();
        return 0;
    }
    catch (const std::exception& e)
    {
        std::cerr << e.what() << "\n";
        return 1;
    }
}
