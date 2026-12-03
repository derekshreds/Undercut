#include <juce_audio_processors/juce_audio_processors.h>
#include <chrono>
#include <cmath>
#include <iomanip>
#include <iostream>
#include <stdexcept>
#include <thread>
#include <ctime>
#if JUCE_WINDOWS
#include <windows.h>
#endif

namespace
{
using namespace juce;
using Clock = std::chrono::steady_clock;
void check(bool ok, const String &s)
{
    if (!ok)
        throw std::runtime_error(s.toStdString());
}
std::unique_ptr<AudioPluginInstance> load(const File &bundle)
{
    AudioPluginFormatManager formats;
    addDefaultFormatsToManager(formats);
    OwnedArray<PluginDescription> types;
    for (auto *f : formats.getFormats())
        if (f->getName() == "VST3")
            f->findAllTypesForFile(types, bundle.getFullPathName());
    check(types.size() == 1 && types[0]->name == "Vector Poly", "VST3 scan");
    String error;
    auto p = formats.createPluginInstance(*types[0], 48000, 128, error);
    check(bool(p), error);
    return p;
}
AudioProcessorParameter *parameter(AudioProcessor &p, const String &name)
{
    for (auto *a : p.getParameters())
        if (a->getName(128) == name)
            return a;
    throw std::runtime_error(("Missing parameter " + name).toStdString());
}
void set(AudioProcessor &p, const String &name, float normalized)
{
    parameter(p, name)->setValueNotifyingHost(normalized);
}
void start(AudioProcessor &p, int rate, int size)
{
    p.releaseResources();
    p.setRateAndBufferSizeDetails(rate, size);
    p.prepareToPlay(rate, size);
    p.reset();
}
void legacy(AudioProcessor &p, const File &dir, bool reference)
{
    std::cout << "program,frames,worst_difference_fs\n";
    for (int program = 0; program < 18; ++program)
    {
        const auto state = dir.getChildFile("program-" + String(program) + ".state");
        if (reference)
        {
            p.setCurrentProgram(program);
            MemoryBlock block;
            p.getStateInformation(block);
            check(block.getSize() && state.replaceWithData(block.getData(), block.getSize()),
                  "write preset state");
        }
        else
        {
            MemoryBlock block;
            check(state.loadFileAsData(block), "load archived state");
            p.setStateInformation(block.getData(), int(block.getSize()));
        }
        constexpr int frames = 65536, block = 128;
        start(p, 48000, block);
        MidiBuffer events;
        for (int n = 0; n < 5; ++n)
            events.addEvent(MidiMessage::noteOn(1 + n % 3, 44 + 5 * n, float(.55 + .07 * n)), 73 + 3 * n);
        events.addEvent(MidiMessage::controllerEvent(2, 1, 92), 10112);
        events.addEvent(MidiMessage::pitchWheel(3, 9842), 16241);
        for (int n = 0; n < 5; ++n)
            events.addEvent(MidiMessage::noteOff(1 + n % 3, 44 + 5 * n), 26873 + 91 * n);
        AudioBuffer<float> audio(2, block);
        std::vector<float> signal(size_t(frames) * 2);
        for (int at = 0; at < frames; at += block)
        {
            audio.clear();
            MidiBuffer midi;
            midi.addEvents(events, at, block, -at);
            p.processBlock(audio, midi);
            for (int ch = 0; ch < 2; ++ch)
                std::copy_n(audio.getReadPointer(ch), block, signal.data() + ch * frames + at);
        }
        const auto path = dir.getChildFile("program-" + String(program) + ".f32");
        float worst = 0;
        if (reference)
            check(path.replaceWithData(signal.data(), signal.size() * sizeof(float)), "write reference");
        else
        {
            MemoryBlock blob;
            check(path.loadFileAsData(blob) && blob.getSize() == signal.size() * 4, "read reference");
            const auto *ref = static_cast<const float *>(blob.getData());
            for (size_t i = 0; i < signal.size(); ++i)
                worst = std::max(worst, std::abs(signal[i] - ref[i]));
        }
        std::cout << program << ',' << frames << ',' << std::setprecision(10) << worst << "\n";
        check(worst < 1.e-6f, "0.7 VST3 state/audio migration at " + String(program));
    }
}
double cpuTime()
{
#if JUCE_WINDOWS
    FILETIME created{}, ended{}, kernel{}, user{};
    if (!GetThreadTimes(GetCurrentThread(), &created, &ended, &kernel, &user))
        return 0;
    auto ticks = [](FILETIME t) { return double((uint64_t(t.dwHighDateTime) << 32) | t.dwLowDateTime); };
    return .1 * (ticks(kernel) + ticks(user));
#else
    timespec t{};
    clock_gettime(CLOCK_THREAD_CPUTIME_ID, &t);
    return 1.e6 * t.tv_sec + t.tv_nsec * .001;
#endif
}
void expression(AudioProcessor &p)
{
    p.setCurrentProgram(0);
    for (auto name : {"Osc A voices", "Osc B level", "Layer B level", "LFO pitch depth", "LFO filter depth",
                      "Delay mix", "Wheel vibrato depth", "Amplitude attack"})
        set(p, name, 0);
    for (auto name : {"Osc A wave", "Osc A level", "Layer A filter bypass", "Amplitude sustain"})
        set(p, name, 1);
    set(p, "Output gain", .5f);
    for (int source : {2, 3, 4})
    {
        set(p, "Route 1 source", source / 14.f);
        set(p, "Route 1 destination", 1.f / 13.f);
        set(p, "Route 1 depth", 1);
        start(p, 48000, 128);
        MidiBuffer events;
        events.addEvent(MidiMessage::noteOn(2, 69, .8f), 0);
        auto event = [&](int channel) {
            return source == 2   ? MidiMessage::channelPressureChange(channel, 127)
                   : source == 3 ? MidiMessage::aftertouchChange(channel, 69, 127)
                                 : MidiMessage::controllerEvent(channel, 74, 127);
        };
        events.addEvent(event(3), 512);
        events.addEvent(event(2), 16384);
        AudioBuffer<float> audio(2, 32768);
        MidiBuffer midi;
        for (int pos = 0; pos < 32768; pos += 128)
        {
            AudioBuffer<float> block(audio.getArrayOfWritePointers(), 2, pos, 128);
            block.clear();
            midi.clear();
            midi.addEvents(events, pos, 128, -pos);
            p.processBlock(block, midi);
        }
        auto hz = [&](int begin) {
            int crossings = 0;
            const auto *x = audio.getReadPointer(0, begin);
            for (int i = 1; i < 11520; ++i)
                crossings += x[i - 1] <= 0 && x[i] > 0;
            return crossings * 48000. / 11520.;
        };
        std::cout << source << "," << hz(4096) << "," << hz(20480) << "\n";
        check(std::abs(hz(4096) - 440) < 6 && std::abs(hz(20480) - 880) < 6,
              "VST3 expression source " + String(source));
    }
}
struct Timing final : Thread
{
    Timing(AudioProcessor &plugin, int sr, int block, bool matrix)
        : Thread("Vector matrix timing"), p(plugin), rate(sr), size(block), routed(matrix), buffer(2, block)
    {
        p.setCurrentProgram(15);
        for (auto id : {"Osc A voices", "Osc B voices", "Osc C voices", "Osc D voices",
                        "Osc A additional unison voices", "Osc B additional unison voices"})
            set(p, id, 1);
        for (auto id :
             {"Osc A level", "Osc B level", "Osc C level", "Osc D level", "Layer A level", "Layer B level"})
            set(p, id, .65f);
        if (matrix)
        {
            const int sources[]{1, 2, 3, 4, 5, 10, 12, 13}, targets[]{0, 11, 2, 6, 10, 5, 7, 12};
            for (int i = 0; i < 8; ++i)
            {
                const auto prefix = "Route " + String(i + 1) + " ";
                set(p, prefix + "source", sources[i] / 14.f);
                set(p, prefix + "destination", targets[i] / 13.f);
                set(p, prefix + "depth", i % 2 ? .2f : .8f);
            }
        }
        p.setNonRealtime(false);
        start(p, rate, size);
        times.resize(size_t((2 * rate) / size));
        cpu.resize(times.size());
        midi.ensureSize(2048);
        for (int n = 0; n < 16; ++n)
            midi.addEvent(MidiMessage::noteOn(n + 1, 36 + n * 3, .85f), 0);
    }
    void run() override
    {
        const int warmup = 128;
        auto origin = Clock::now();
        for (int i = -warmup; i < int(times.size()); ++i)
        {
            int channel = (i + warmup) % 16 + 1, value = (i + warmup) % 128;
            midi.addEvent(MidiMessage::controllerEvent(channel, 1, value), 0);
            midi.addEvent(MidiMessage::channelPressureChange(channel, 127 - value), size / 2);
            midi.addEvent(MidiMessage::aftertouchChange(channel, 36 + (channel - 1) * 3, value), size / 2);
            midi.addEvent(MidiMessage::controllerEvent(channel, 74, value), size - 1);
            buffer.clear();
            const auto begin = Clock::now();
            const auto cpuStart = cpuTime();
            p.processBlock(buffer, midi);
            const double used = cpuTime() - cpuStart;
            const auto elapsed = std::chrono::duration<double, std::micro>(Clock::now() - begin).count();
            if (i >= 0)
            {
                times[size_t(i)] = elapsed;
                cpu[size_t(i)] = used;
            }
            midi.clear();
            std::this_thread::sleep_until(
                origin + std::chrono::microseconds(int64_t(1.e6 * (i + warmup + 1) * size / rate)));
        }
    }
    void report(bool rt)
    {
        std::sort(cpu.begin(), cpu.end());
        double cpuSum = 0;
        for (auto t : cpu)
            cpuSum += t;
        std::sort(times.begin(), times.end());
        double sum = 0;
        for (auto t : times)
            sum += t;
        const double period = 1.e6 * size / rate;
        auto late = std::count_if(times.begin(), times.end(), [&](double x) { return x > period; });
        std::cout << rate << ',' << size << ',' << routed << ',' << rt << ',' << times.size() << ',' << period
                  << ',' << sum / times.size() << ',' << times[size_t(.95 * (times.size() - 1))] << ','
                  << times[size_t(.99 * (times.size() - 1))] << ',' << times.back() << ',' << late << ','
                  << cpuSum / cpu.size() << ',' << cpu[size_t(.99 * (cpu.size() - 1))] << ',' << cpu.back()
                  << "\n";
    }
    AudioProcessor &p;
    int rate, size;
    bool routed;
    AudioBuffer<float> buffer;
    MidiBuffer midi;
    std::vector<double> times, cpu;
};
} // namespace
int main(int argc, char **argv)
{
    using namespace juce;
    ScopedJuceInitialiser_GUI gui;
    try
    {
        if (argc != 4)
            throw std::runtime_error(
                "Usage: VectorHost <VST3> <reference-directory> <capture|compare|plain|routed|expression>");
        const File file = File::getCurrentWorkingDirectory().getChildFile(String::fromUTF8(argv[1]));
        const auto dir = File::getCurrentWorkingDirectory().getChildFile(String::fromUTF8(argv[2]));
        const String operation(argv[3]);
        auto p = load(file);
        if (operation == "capture" || operation == "compare")
        {
            check(dir.createDirectory().wasOk(), "reference directory");
            legacy(*p, dir, operation == "capture");
        }
        else if (operation == "expression")
            expression(*p);
        else
        {
            check(operation == "plain" || operation == "routed", "operation");
            std::cout << "rate,block,routed,rt_thread,callbacks,period_us,mean_us,p95_us,p99_us,max_us,overruns,"
                         "mean_cpu_us,p99_cpu_us,max_cpu_us\n"
                      << std::fixed << std::setprecision(3);
            for (int rate : {48000, 96000})
                for (int block : {64, 128})
                {
                    Timing t(*p, rate, block, operation == "routed");
                    auto period = 1000. * block / rate;
                    const bool rt = t.startRealtimeThread(Thread::RealtimeOptions()
                                                              .withPeriodMs(period)
                                                              .withProcessingTimeMs(period * .25)
                                                              .withMaximumProcessingTimeMs(period * .9));
                    if (!rt)
                        check(t.startThread(Thread::Priority::highest), "start timing thread");
                    t.waitForThreadToExit(-1);
                    t.report(rt);
                }
        }
    }
    catch (const std::exception &e)
    {
        std::cerr << e.what() << "\n";
        return 1;
    }
}
