// This host reaches Parallax only through the installed VST3 and its public automation parameters.
#include <juce_audio_processors/juce_audio_processors.h>
#include <chrono>
#include <fstream>
#include <iostream>
#include <iomanip>
#include <map>
#include <stdexcept>
#include <thread>
namespace
{
using namespace juce;
void check(bool ok, const String &error)
{
    if (!ok)
        throw std::runtime_error(error.toStdString());
}
struct Host
{
    AudioPluginFormatManager formats;
    std::unique_ptr<AudioPluginInstance> p;
    std::map<String, AudioProcessorParameter *> parameters;
    Host(const File &f)
    {
        addDefaultFormatsToManager(formats);
        OwnedArray<PluginDescription> descriptions;
        for (auto *plugin : formats.getFormats())
            if (plugin->getName() == "VST3")
                plugin->findAllTypesForFile(descriptions, f.getFullPathName());
        check(descriptions.size() == 1 && descriptions[0]->name == "Parallax", "VST3 scan failed");
        String why;
        p = formats.createPluginInstance(*descriptions[0], 48000., 256, why);
        check(bool(p), why);
        for (auto *param : p->getParameters())
            parameters[param->getName(128)] = param;
        std::cout << "# " << descriptions[0]->name << " " << descriptions[0]->version
                  << " class=" << descriptions[0]->createIdentifierString() << std::endl;
    }
    void value(const String &name, float physical)
    {
        auto found = parameters.find(name);
        check(found != parameters.end(), "Cannot find parameter " + name);
        auto &par = *found->second;
        const float v = par.isBoolean()     ? physical
                        : name == "Monitor" ? physical / 3.f
                                            : par.getValueForText(String(physical, 5));
        par.setValueNotifyingHost(std::clamp(v, 0.f, 1.f));
        if (name != "Monitor" && !par.isBoolean())
        {
            auto displayed = par.getText(par.getValue(), 80).getFloatValue();
            check(std::abs(displayed - physical) < 1.1f, "Failed physical readback for " + name);
        }
    }
    void set(const var &settings)
    {
        if (auto *ob = settings.getDynamicObject())
            for (auto &entry : ob->getProperties())
                value(entry.name.toString(), float(entry.value));
    }
    void start(int hz, int block, bool mono)
    {
        p->releaseResources();
        auto layout = p->getBusesLayout();
        layout.inputBuses.set(0, mono ? AudioChannelSet::mono() : AudioChannelSet::stereo());
        layout.outputBuses.set(0, AudioChannelSet::stereo());
        check(p->setBusesLayout(layout), "Bus layout rejected");
        p->setRateAndBufferSizeDetails(hz, block);
        p->prepareToPlay(hz, block);
        AudioBuffer<float> b(2, block);
        MidiBuffer m;
        for (int i = 0; i < 2; ++i)
        {
            b.clear();
            p->processBlock(b, m);
        }
        p->reset();
    }
};
void render(Host &h, const File &config, const File &input, const File &output)
{
    auto spec = JSON::parse(config);
    check(spec.isObject(), "Malformed configuration");
    const int hz = spec["rate"], programme = spec.getProperty("program", 0);
    check(isPositiveAndBelow(programme, h.p->getNumPrograms()), "Invalid program");
    h.p->setCurrentProgram(programme);
    h.set(spec["settings"]);
    std::vector<int> blocks;
    if (auto *sizes = spec["blocks"].getArray())
        for (auto n : *sizes)
        {
            int s = n;
            check(s > 0 && s <= 16384, "Bad block");
            blocks.push_back(s);
        }
    if (blocks.empty())
        blocks = {128};
    int maximum = *std::max_element(blocks.begin(), blocks.end());
    bool mono = spec.getProperty("monoInput", false), bypass = spec.getProperty("bypass", false);
    h.start(hz, maximum, mono);
    if (bool(spec.getProperty("recall", false)))
    {
        MemoryBlock bank;
        h.p->getStateInformation(bank);
        h.p->setCurrentProgram(7);
        h.start(hz, maximum, mono);
        h.p->setStateInformation(bank.getData(), int(bank.getSize()));
        h.start(hz, maximum, mono);
    }
    std::ifstream in(input.getFullPathName().toStdString(), std::ios::binary | std::ios::ate);
    check(bool(in), "Input open");
    const auto bytes = in.tellg();
    check(bytes > 0 && bytes % 8 == 0 && bytes <= std::streamoff(hz) * 600 * 8, "Invalid raw stereo file");
    in.seekg(0);
    std::ofstream out(output.getFullPathName().toStdString(), std::ios::binary);
    check(bool(out), "Output open");
    const int frames = int(bytes / 8), delay = h.p->getLatencySamples(), total = frames + delay;
    std::vector<float> data(size_t(maximum) * 2);
    AudioBuffer<float> buffer(2, maximum);
    MidiBuffer midi;
    auto *events = spec["events"].getArray();
    for (int at = 0, index = 0, e = 0; at < total; ++index)
    {
        while (events && e < events->size() && int((*events)[e]["frame"]) == at)
            h.set((*events)[e++]["settings"]);
        const int edge = events && e < events->size() ? int((*events)[e]["frame"]) : total;
        const int n = std::min({blocks[size_t(index) % blocks.size()], edge - at, total - at});
        check(n > 0, "Unordered automation events");
        const int active = std::clamp(frames - at, 0, n);
        std::fill(data.begin(), data.end(), 0.f);
        if (active)
        {
            in.read(reinterpret_cast<char *>(data.data()), active * 8);
            check(bool(in), "Input truncated");
        }
        for (int i = 0; i < n; ++i)
            for (int c = 0; c < 2; ++c)
                buffer.setSample(c, i, data[size_t(i) * 2 + c]);
        AudioBuffer<float> b(buffer.getArrayOfWritePointers(), 2, n);
        if (bypass)
            h.p->processBlockBypassed(b, midi);
        else
            h.p->processBlock(b, midi);
        for (int i = 0; i < n; ++i)
            for (int c = 0; c < 2; ++c)
            {
                auto sample = b.getSample(c, i);
                check(std::isfinite(sample), "Non-finite output");
                data[size_t(i) * 2 + c] = sample;
            }
        out.write(reinterpret_cast<const char *>(data.data()), n * 8);
        check(bool(out), "Cannot write output");
        at += n;
    }
    std::cout << "input=" << frames << " latency=" << delay << " output=" << total
              << " preset=" << h.p->getProgramName(h.p->getCurrentProgram()) << "\n";
    h.p->releaseResources();
}
struct Paced : Thread
{
    Host &host;
    int rate, block;
    String scenario;
    AudioBuffer<float> b;
    MidiBuffer midi;
    std::vector<double> wall, cpu;
    AudioProcessorParameter *automation;
    Paced(Host &h, int hz, int n, String s)
        : Thread("Parallax timing"), host(h), rate(hz), block(n), scenario(s), b(2, n), wall(size_t(hz) / n),
          cpu(wall.size())
    {
        h.p->setCurrentProgram(s == "neutral" ? 0 : 5);
        h.start(hz, n, false);
        automation = h.parameters.at("Crossover 2");
    }
    static double threadCpu()
    {
#if JUCE_MAC || JUCE_LINUX
        timespec t{};
        clock_gettime(CLOCK_THREAD_CPUTIME_ID, &t);
        return 1.e6 * t.tv_sec + .001 * t.tv_nsec;
#else
        return -1;
#endif
    }
    void run() override
    {
        using Clock = std::chrono::steady_clock;
        auto start = Clock::now();
        uint32_t rng = 7123;
        const auto period = 1.e6 * block / rate;
        constexpr int warm = 192;
        for (int k = -warm; k < int(wall.size()); ++k)
        {
            if (scenario == "automated")
                automation->setValueNotifyingHost(.1f + .8f * float((k + warm) % 100) / 100);
            for (int n = 0; n < block; ++n)
            {
                rng = rng * 1664525u + 1013904223u;
                float a = float(double(rng) / 4294967296. - .5) * .3f;
                b.setSample(0, n, a);
                b.setSample(1, n, .45f * a + .08f * std::sin(.02 * (n + (k + warm) * block)));
            }
            const auto before = Clock::now();
            double a = threadCpu();
            host.p->processBlock(b, midi);
            double c = threadCpu();
            double use = std::chrono::duration<double, std::micro>(Clock::now() - before).count();
            if (k >= 0)
            {
                wall[size_t(k)] = use;
                cpu[size_t(k)] = a < 0 ? -1. : c - a;
            }
            std::this_thread::sleep_until(start +
                                          std::chrono::microseconds(std::int64_t((k + warm + 1) * period)));
        }
    }
    void go()
    {
        double ms = 1000. * block / rate;
        std::cerr << "Starting " << scenario << " " << rate << "/" << block << std::endl;
        const double scheduleMs = std::max(1., ms);
        bool rt = startRealtimeThread(RealtimeOptions()
                                          .withPeriodMs(scheduleMs)
                                          .withProcessingTimeMs(scheduleMs * .25)
                                          .withMaximumProcessingTimeMs(scheduleMs * .95));
        if (!rt)
        {
            std::cerr << "Host OS refused the requested realtime policy before any render callback."
                      << std::endl;
            std::_Exit(91);
        }
        if (!waitForThreadToExit(6000))
        {
            std::cerr << "Timing host join exceeded 6 s at " << scenario << " " << rate << std::endl;
            std::_Exit(92);
        }
        auto period = ms * 1000.;
        std::sort(wall.begin(), wall.end());
        std::sort(cpu.begin(), cpu.end());
        size_t index = size_t(.99 * (wall.size() - 1));
        std::cout << scenario << "," << rate << "," << block << "," << rt << "," << scheduleMs << ","
                  << wall.size() << "," << period << "," << wall[index] << "," << wall.back() << ","
                  << cpu[index] << "," << cpu.back() << ","
                  << std::count_if(wall.begin(), wall.end(), [&](double x) { return x > period; }) << "\n";
    }
};
} // namespace
int main(int argc, char **argv)
{
    std::cout.setf(std::ios::unitbuf);
    ScopedJuceInitialiser_GUI init;
    try
    {
        check(argc == 5 || argc == 3,
              "ImageHost module.vst3 config.json input.f32 output.f32, or module.vst3 timing");
        auto file = [&](int i)
        { return File::getCurrentWorkingDirectory().getChildFile(String::fromUTF8(argv[i])); };
        Host host(file(1));
        if (argc == 5)
            render(host, file(2), file(3), file(4));
        else
        {
            const bool tight = String(argv[2]) == "tight";
            check(tight || String(argv[2]) == "timing", "Unknown operation");
            std::cout << "scenario,rate,block,realtime,schedulerPeriodMs,callbacks,periodUs,wallP99Us,"
                         "wallMaxUs,cpuP99Us,"
                         "cpuMaxUs,wallOverruns\n";
            for (auto hz : {48000, 96000, 192000})
                for (auto s : {"neutral", "processing", "automated"})
                {
                    if (tight && (hz != 192000 || String(s) == "neutral"))
                        continue;
                    Paced p(host, hz, hz > 96000 ? 32 : 64, s);
                    try
                    {
                        p.go();
                    }
                    catch (const std::exception &err)
                    {
                        std::cerr << "Timing host error: " << err.what() << std::endl;
                        std::_Exit(93);
                    }
                }
        }
        return 0;
    }
    catch (const std::exception &e)
    {
        std::cerr << e.what() << "\n";
        return 1;
    }
}
