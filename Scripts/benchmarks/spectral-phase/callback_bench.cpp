#include "Plugins/ParametricEQ.h"
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <ctime>
#include <iomanip>
#include <iostream>
#include <numeric>
#include <thread>
#include <vector>
#if JUCE_WINDOWS
#include <windows.h>
#endif

namespace studio
{
void measureSpectralResolution(std::ostream &);
void measureSpectralTones(std::ostream &);
} // namespace studio

using namespace juce;
using P = studio::spectral::Processor;
double cpuUs()
{
#if JUCE_WINDOWS
    FILETIME creation{}, end{}, kernel{}, user{};
    if (!GetThreadTimes(GetCurrentThread(), &creation, &end, &kernel, &user))
        return 0;
    auto ticks = [](FILETIME t) { return (std::uint64_t(t.dwHighDateTime) << 32) | t.dwLowDateTime; };
    return .1 * double(ticks(kernel) + ticks(user));
#else
    timespec t{};
    clock_gettime(CLOCK_THREAD_CPUTIME_ID, &t);
    return 1.e6 * t.tv_sec + t.tv_nsec * .001;
#endif
}

class Timing final : public Thread
{
  public:
    Timing(int sr, int block, bool varying, int level)
        : Thread("Spectral callback timing"), rate(sr), size(block), resolution(level), automated(varying),
          buffer(2, block), wall(size_t(sr * 2 / block)), cpu(wall.size()), hopWall(wall.size()),
          hopCpu(wall.size())
    {
        for (int band = 0; band < 8; ++band)
        {
            auto param = [&](const char *id) {
                return p.parameters.getParameter(studio::spectral::parameterID(band, id));
            };
            auto value = [&](const char *id, float x) {
                auto *a = param(id);
                a->setValueNotifyingHost(a->convertTo0to1(x));
            };
            value("enabled", 1);
            value("shape", 2);
            value("hz", float(50 << band));
            value("gain", band % 2 ? 9.f : -8.f);
            value("placement", float(band % 5));
            value("q", 2);
            gains[size_t(band)] = param("gain");
            hz[size_t(band)] = param("hz");
            q[size_t(band)] = param("q");
        }
        auto *quality = p.parameters.getParameter("linearResolution");
        quality->setValueNotifyingHost(quality->convertTo0to1(float(level)));
        auto *phase = p.parameters.getParameter("phaseMode");
        phase->setValueNotifyingHost(1.f);
        p.setNonRealtime(false);
        p.setRateAndBufferSizeDetails(sr, block);
        p.prepareToPlay(sr, block);
    }
    void run() override
    {
        using Clock = std::chrono::steady_clock;
        auto start = Clock::now();
        // Prime both the complete impulse history and the automated kernel pipeline.
        const auto preroll = size_t((2 * p.getLatencySamples() + p.linearAutomationHop() + size - 1) / size);
        for (size_t j = 0; j < preroll + wall.size(); ++j)
        {
            if (automated)
                for (int b = 0; b < 8; ++b)
                {
                    auto set = [&](RangedAudioParameter *x, float v) {
                        x->setValueNotifyingHost(x->convertTo0to1(v));
                    };
                    set(gains[b], float(14. * std::sin(.051 * j + b)));
                    set(hz[b], float((50 << b) * std::exp2(.6 * std::sin(.014 * j + b))));
                    set(q[b], float(1.6 + 1.3 * std::cos(j * .023 + b)));
                }
            for (int i = 0; i < size; ++i)
            {
                auto n = j * size + i;
                buffer.setSample(0, i, .2f * std::sin(.013 * n));
                buffer.setSample(1, i, .14f * std::cos(.017 * n));
            }
            auto begin = Clock::now();
            double c = cpuUs();
            p.processBlock(buffer, midi);
            auto cElapsed = cpuUs() - c;
            auto elapsed = std::chrono::duration<double, std::micro>(Clock::now() - begin).count();
            if (j >= preroll)
            {
                wall[j - preroll] = elapsed;
                cpu[j - preroll] = cElapsed;
            }
            if (j >= preroll && ((j + 1) * size) % size_t(p.linearPhaseHop()) == 0)
            {
                hopWall[hopCount] = elapsed;
                hopCpu[hopCount++] = cElapsed;
            }
            std::this_thread::sleep_until(start +
                                          std::chrono::microseconds(int64_t(1.e6 * (j + 1) * size / rate)));
        }
    }
    void report(bool rt)
    {
        hopWall.resize(hopCount);
        hopCpu.resize(hopCount);
        auto sort = [](auto &a) { std::sort(a.begin(), a.end()); };
        sort(wall);
        sort(cpu);
        sort(hopWall);
        sort(hopCpu);
        auto pct = [](const auto &a) { return a[size_t(.99 * (a.size() - 1))]; };
        auto deadline = 1.e6 * size / rate;
        auto misses = [&](const auto &a) {
            return std::distance(std::upper_bound(a.begin(), a.end(), deadline), a.end());
        };
        std::cout << resolution << "," << p.getLatencySamples() << "," << p.linearPhaseTaps() << ","
                  << p.linearPhaseHop() << "," << p.linearAutomationHop() << ","
                  << double(p.linearActiveBytes()) / 1048576. << "," << rate << "," << size << "," << automated
                  << "," << rt << "," << wall.size() << "," << deadline << "," << pct(wall) << ","
                  << wall.back() << "," << pct(hopWall) << "," << hopWall.back() << "," << pct(cpu) << ","
                  << cpu.back() << "," << pct(hopCpu) << "," << hopCpu.back() << "," << misses(wall) << ","
                  << misses(cpu) << "," << p.lateLinearKernels() << "\n"
                  << std::flush;
    }
    P p;
    int rate, size, resolution;
    bool automated;
    AudioBuffer<float> buffer;
    MidiBuffer midi;
    std::array<RangedAudioParameter *, 8> gains{}, hz{}, q{};
    std::vector<double> wall, cpu, hopWall, hopCpu;
    size_t hopCount = 0;
};
int main(int argc, char **argv)
{
    ScopedJuceInitialiser_GUI gui;
    if (argc > 1 && String(argv[1]) == "--response")
    {
        studio::measureSpectralResolution(std::cout);
        return 0;
    }
    if (argc > 1 && String(argv[1]) == "--tone")
    {
        studio::measureSpectralTones(std::cout);
        return 0;
    }
    if (argc > 1 && !String(argv[1]).containsOnly("012"))
        return 1;
    std::cout
        << std::fixed << std::setprecision(3)
        << "resolution,latency,taps,partition,control,active_MiB,rate,block,automated,rt_thread,callbacks,"
           "deadline_us,wall_p99_us,wall_max_us,hop_wall_p99_us,"
           "hop_wall_max_us,cpu_p99_us,cpu_max_us,hop_cpu_p99_us,hop_cpu_max_us,wall_overruns,cpu_overruns,"
           "late_kernels\n";
    const int selected = argc > 1 ? String(argv[1]).getIntValue() : -1;
    if (selected < -1 || selected > 2)
        return 1;
    for (int tier : {0, 1, 2})
        if (selected < 0 || tier == selected)
            for (int rate : {48000, 96000})
                for (int size : {32, 64, 128})
                    for (bool automation : {false, true})
                    {
                        Timing h(rate, size, automation, tier);
                        double ms = 1000. * size / rate;
                        bool rt = h.startRealtimeThread(Thread::RealtimeOptions()
                                                            .withPeriodMs(ms)
                                                            .withProcessingTimeMs(ms * .25)
                                                            .withMaximumProcessingTimeMs(ms * .9));
                        if (!rt && !h.startThread(Thread::Priority::highest))
                            return 2;
                        h.waitForThreadToExit(-1);
                        h.report(rt);
                    }
}
