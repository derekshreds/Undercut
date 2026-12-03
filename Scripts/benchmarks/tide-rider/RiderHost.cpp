// Independent audio host: all programme, sidechain, transport and parameter access goes through VST3.
#include <juce_audio_processors/juce_audio_processors.h>
#include <chrono>
#include <cmath>
#include <fstream>
#include <iostream>
#include <map>
#include <stdexcept>
#include <thread>
#if JUCE_MAC
#include <dlfcn.h>
#endif
namespace
{
using namespace juce;
void check(bool v, const String &message)
{
    if (!v)
        throw std::runtime_error(message.toStdString());
}
struct Host
{
    AudioPluginFormatManager formats;
    std::unique_ptr<AudioPluginInstance> p;
    std::map<String, AudioProcessorParameter *> params;
    Host(const File &f)
    {
        addDefaultFormatsToManager(formats);
        OwnedArray<PluginDescription> found;
        for (auto *fmt : formats.getFormats())
            if (fmt->getName() == "VST3")
                fmt->findAllTypesForFile(found, f.getFullPathName());
        check(found.size() == 1 && found[0]->name == "Tide Rider", "Tide Rider VST3 scan failed");
        String error;
        p = formats.createPluginInstance(*found[0], 48000, 256, error);
        check(bool(p), error);
        for (auto *a : p->getParameters())
            params[a->getName(100)] = a;
        std::cout << "# " << found[0]->name << " " << found[0]->version
                  << " class=" << found[0]->createIdentifierString() << "\n";
    }
    void value(const String &name, double physical)
    {
        auto it = params.find(name);
        check(it != params.end(), "Missing " + name);
        auto &a = *it->second;
        const float n = name == "Target source" ? float(physical) : a.getValueForText(String(physical, 6));
        a.setValueNotifyingHost(n);
        if (name != "Target source")
            check(std::abs(double(a.getText(n, 64).getDoubleValue()) - physical) < .51,
                  "Physical control readback for " + name);
    }
    void settings(const var &v)
    {
        if (auto *o = v.getDynamicObject())
            for (const auto &pair : o->getProperties())
                value(pair.name.toString(), double(pair.value));
    }
    void start(int rate, int block, int main, int bed)
    {
        p->releaseResources();
        auto l = p->getBusesLayout();
        check(l.inputBuses.size() == 2, "Expected separate Music bed bus");
        auto config = [](int n)
        {
            return n == 0   ? AudioChannelSet::disabled()
                   : n == 1 ? AudioChannelSet::mono()
                            : AudioChannelSet::stereo();
        };
        l.inputBuses.set(0, config(main));
        l.inputBuses.set(1, config(bed));
        l.outputBuses.set(0, config(main));
        check(p->setBusesLayout(l), "Plugin rejected bus configuration");
        p->setRateAndBufferSizeDetails(rate, block);
        p->prepareToPlay(rate, block);
        AudioBuffer<float> silent(main + bed, block);
        MidiBuffer m;
        silent.clear();
        p->processBlock(silent, m);
        p->reset();
        check(p->getLatencySamples() == 0, "Expected zero latency");
    }
};
void render(Host &host, const File &specFile, const File &source, const File &dest)
{
    auto spec = JSON::parse(specFile);
    check(spec.isObject(), "Cannot read specification");
    int rate = spec["rate"], main = spec["main"], bed = spec["bed"], program = spec.getProperty("program", 0);
    check(main >= 1 && main <= 2 && bed >= 0 && bed <= 2, "Channel count");
    std::vector<int> blocks;
    for (auto v : *spec["blocks"].getArray())
    {
        int n = v;
        check(n > 0 && n <= 8192, "Block size");
        blocks.push_back(n);
    }
    int block = *std::max_element(blocks.begin(), blocks.end());
    auto &p = *host.p;
    p.setCurrentProgram(program);
    host.settings(spec["settings"]);
    host.start(rate, block, main, bed);
    if (bool(spec.getProperty("recall", false)))
    {
        MemoryBlock opaque;
        p.getStateInformation(opaque);
        check(opaque.getSize() > 128, "Missing VST3 state");
        p.setCurrentProgram((program + 3) % p.getNumPrograms());
        host.start(rate, block, main, bed);
        p.setStateInformation(opaque.getData(), int(opaque.getSize()));
        host.start(rate, block, main, bed);
        std::cout << "stateBytes=" << opaque.getSize() << "\n";
    }
    std::ifstream in(source.getFullPathName().toStdString(), std::ios::binary | std::ios::ate);
    check(bool(in), "No input");
    auto size = in.tellg();
    int stride = main + bed;
    check(size > 0 && size % (stride * 4) == 0 && size < 4LL * stride * rate * 600, "Malformed input");
    in.seekg(0);
    std::ofstream out(dest.getFullPathName().toStdString(), std::ios::binary);
    check(bool(out), "Output");
    int frames = int(size / (stride * 4));
    std::vector<float> read(size_t(block) * stride), write(size_t(block) * main);
    AudioBuffer<float> buffer(stride, block);
    MidiBuffer m;
    auto *events = spec["events"].getArray();
    for (int at = 0, idx = 0, e = 0; at < frames; ++idx)
    {
        while (events && e < events->size() && int((*events)[e]["frame"]) == at)
            host.settings((*events)[e++]["settings"]);
        const int end = events && e < events->size() ? int((*events)[e]["frame"]) : frames;
        const int n = std::min({blocks[size_t(idx) % blocks.size()], frames - at, end - at});
        check(n > 0, "Unordered events");
        in.read(reinterpret_cast<char *>(read.data()), n * stride * 4);
        check(in.good(), "Truncated input");
        for (int i = 0; i < n; ++i)
            for (int c = 0; c < stride; ++c)
                buffer.setSample(c, i, read[size_t(i) * stride + c]);
        AudioBuffer<float> b(buffer.getArrayOfWritePointers(), stride, n);
        if (bool(spec.getProperty("bypass", false)))
            p.processBlockBypassed(b, m);
        else
            p.processBlock(b, m);
        for (int i = 0; i < n; ++i)
            for (int c = 0; c < main; ++c)
            {
                auto sample = b.getSample(c, i);
                check(std::isfinite(sample), "Nonfinite output");
                write[size_t(i) * main + c] = sample;
            }
        out.write(reinterpret_cast<char *>(write.data()), n * main * 4);
        check(out.good(), "Cannot write output");
        at += n;
    }
    std::cout << "programmeChannels=" << p.getChannelCountOfBus(true, 0)
              << " bedChannels=" << p.getChannelCountOfBus(true, 1)
              << " outputChannels=" << p.getChannelCountOfBus(false, 0) << " frames=" << frames
              << " latency=" << p.getLatencySamples()
              << " program=" << p.getProgramName(p.getCurrentProgram()) << "\n";
    p.releaseResources();
}
struct Paced : Thread
{
    Host &host;
    int rate, n, bed;
    AudioBuffer<float> audio;
    MidiBuffer midi;
    std::vector<double> wall, cpu;
    using Watch = void (*)(int);
    using Clear = void (*)();
    using Count = size_t (*)();
    Watch watch = nullptr;
    Clear clear = nullptr;
    Count count = nullptr;
    long long allocations = -1;
    bool calibrated = false;
    Paced(Host &h, int hz, int block, int key)
        : Thread("Tide Rider callback"), host(h), rate(hz), n(block), bed(key), audio(2 + key, block),
          wall(size_t(hz) / block), cpu(wall.size())
    {
        h.p->setCurrentProgram(key ? 3 : 1);
        h.start(hz, n, 2, key);
#if JUCE_MAC
        watch = reinterpret_cast<Watch>(dlsym(RTLD_DEFAULT, "tide_heap_watch"));
        clear = reinterpret_cast<Clear>(dlsym(RTLD_DEFAULT, "tide_heap_clear"));
        count = reinterpret_cast<Count>(dlsym(RTLD_DEFAULT, "tide_heap_count"));
#endif
    }
    static double clockCpu()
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
        constexpr int warm = 160;
        using Clock = std::chrono::steady_clock;
        if (watch && clear && count)
        {
            clear();
            watch(1);
            volatile char *v = static_cast<char *>(std::malloc(467));
            v[0] = 3;
            std::free((void *)v);
            watch(0);
            calibrated = count() > 0;
            clear();
        }
        auto origin = Clock::now();
        double budget = 1.e6 * n / rate;
        uint32_t noise = 183;
        for (int i = -warm; i < int(wall.size()); ++i)
        {
            for (int j = 0; j < n; ++j)
            {
                noise = noise * 1664525u + 1013904223u;
                float v = float(double(noise) / 4294967296. - .5) * .28f;
                audio.setSample(0, j, v);
                audio.setSample(1, j, -v * .76f);
                if (bed)
                {
                    audio.setSample(2, j, .7f * v);
                    audio.setSample(3, j, .45f * v);
                }
            }
            if (watch && calibrated && i >= 0)
                watch(1);
            auto begin = Clock::now();
            double a = clockCpu();
            host.p->processBlock(audio, midi);
            double b = clockCpu();
            auto end = Clock::now();
            if (watch && calibrated && i >= 0)
                watch(0);
            if (i >= 0)
            {
                wall[size_t(i)] = std::chrono::duration<double, std::micro>(end - begin).count();
                cpu[size_t(i)] = a < 0 ? -1. : b - a;
            }
            std::this_thread::sleep_until(origin +
                                          std::chrono::microseconds(std::int64_t((i + warm + 1) * budget)));
        }
        if (calibrated)
            allocations = static_cast<long long>(count());
    }
    void go()
    {
        const double ms = 1000. * n / rate, request = std::max(1., ms);
        if (!startRealtimeThread(RealtimeOptions()
                                     .withPeriodMs(request)
                                     .withProcessingTimeMs(request * .2)
                                     .withMaximumProcessingTimeMs(request * .85)))
        {
            std::cerr << "Scheduler request refused\n";
            std::_Exit(91);
        }
        if (!waitForThreadToExit(6000))
        {
            std::cerr << "Timing host exceeded bound\n";
            std::_Exit(92);
        }
        std::sort(wall.begin(), wall.end());
        std::sort(cpu.begin(), cpu.end());
        const auto i = size_t(.99 * (wall.size() - 1));
        std::cout << rate << "," << n << "," << bed << "," << wall.size() << "," << ms * 1000 << ","
                  << request << "," << wall[i] << "," << wall.back() << "," << cpu[i] << "," << cpu.back()
                  << "," << std::count_if(wall.begin(), wall.end(), [&](double d) { return d > ms * 1000; })
                  << "," << allocations << "\n";
    }
};
} // namespace
int main(int argc, char **argv)
{
    ScopedJuceInitialiser_GUI gui;
    try
    {
        check(argc == 3 || argc == 5, "RiderHost module config.json source.f32 output.f32, or module timing");
        auto f = [&](int i)
        { return File::getCurrentWorkingDirectory().getChildFile(String::fromUTF8(argv[i])); };
        Host h(f(1));
        if (argc == 5)
            render(h, f(2), f(3), f(4));
        else
        {
            check(String(argv[2]) == "timing", "Unknown mode");
            std::cout << "rate,frames,bedChannels,callbacks,periodUs,schedulerMs,p99WallUs,maxWallUs,"
                         "p99CpuUs,maxCpuUs,wallOverruns,heapCalls\n";
            for (auto hz : {48000, 96000, 192000})
                for (auto keys : {0, 2})
                {
                    Paced run(h, hz, hz == 192000 ? 32 : 64, keys);
                    run.go();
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
