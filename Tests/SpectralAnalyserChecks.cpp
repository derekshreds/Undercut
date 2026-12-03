#include "../Plugins/ParametricEQ.h"
#include <algorithm>
#include <cmath>
#include <stdexcept>
#include <thread>

namespace studio
{
namespace
{
using namespace spectral;
using namespace juce;
void requireSpectrum(bool condition, const String &message)
{
    if (!condition)
        throw std::runtime_error(("Spectral analyser: " + message).toStdString());
}
void setControl(Processor &p, const String &id, float physical)
{
    auto *control = p.parameters.getParameter(id);
    requireSpectrum(control != nullptr, id);
    control->setValueNotifyingHost(control->convertTo0to1(physical));
}
void setup(Processor &p, int main, int key, double rate, int tier)
{
    auto b = p.getBusesLayout();
    const auto channels = [](int count) {
        return count == 2   ? AudioChannelSet::stereo()
               : count == 1 ? AudioChannelSet::mono()
                            : AudioChannelSet::disabled();
    };
    b.inputBuses.set(0, channels(main));
    b.outputBuses.set(0, channels(main));
    b.inputBuses.set(1, channels(key));
    requireSpectrum(p.setBusesLayout(b), "test bus layout");
    for (int i = 0; i < bandCount; ++i)
        setControl(p, parameterID(i, "enabled"), 0.f);
    setControl(p, "output", 0);
    setControl(p, "linearResolution", float(std::max(0, tier)));
    setControl(p, "phaseMode", tier >= 0 ? 1.f : 0.f);
    p.setNonRealtime(true);
    p.enableAnalyser(true);
    p.setRateAndBufferSizeDetails(rate, 511);
    p.prepareToPlay(rate, 511);
}
float sampleAt(std::int64_t frame, int channel)
{
    auto u = uint32_t(frame) * 0x85ebca6bu + uint32_t(channel + 1) * 0x9e3779b9u;
    u ^= u >> 16;
    u *= 0x85ebca6bu;
    u ^= u >> 13;
    return float(u >> 8) / 16777216.f - .5f;
}
void aligned(double rate, int tier, int main, int key)
{
    Processor p;
    setup(p, main, key, rate, tier);
    constexpr int blocks[]{1, 37, 257, 509, 31, 131, 511, 2, 283};
    const int nWindow = rate >= 144000 ? 32768 : rate >= 72000 ? 16384 : 8192;
    const int latency = p.getLatencySamples(), duration = latency + 2 * nWindow + nWindow / 4 + 13;
    AudioBuffer<float> space(main + key, 511);
    MidiBuffer midi;
    SpectrumFrame f;
    requireSpectrum(!p.takeSpectrum(f), "published an unprimed frame");
    int at = 0, t = 0;
    while (at < duration)
    {
        const int n = std::min(blocks[size_t(t++) % std::size(blocks)], duration - at);
        AudioBuffer<float> a(space.getArrayOfWritePointers(), main + key, n);
        for (int c = 0; c < main + key; ++c)
            for (int j = 0; j < n; ++j)
                a.setSample(c, j, sampleAt(at + j, c));
        p.processBlock(a, midi);
        at += n;
    }
    requireSpectrum(p.takeSpectrum(f) && !p.takeSpectrum(f), "single-consumer frame exchange");
    const auto alignedEnd = duration - duration % (nWindow / 4);
    requireSpectrum(f.numSamples == nWindow && f.rate == rate && f.sourceStart == alignedEnd - nWindow - latency &&
                        f.mainChannels == main && f.keyChannels == key && f.latencySamples == latency,
                    "incorrect scope or latency epoch");
    for (int i = 0; i < nWindow; ++i)
    {
        const auto s = f.sourceStart + i;
        const auto k = size_t(i);
        requireSpectrum(f.preLeft[k] == sampleAt(s, 0) && f.preRight[k] == sampleAt(s, main == 2 ? 1 : 0),
                        "input window alignment");
        requireSpectrum(std::abs(f.left[k] - f.preLeft[k]) < 1.e-6f &&
                            std::abs(f.right[k] - f.preRight[k]) < 1.e-6f,
                        "post program misaligned to input");
        if (key)
            requireSpectrum(f.keyLeft[k] == sampleAt(s, main) && f.keyRight[k] == sampleAt(s, main + (key == 2)),
                            "auxiliary timeline mismatch");
    }
    if (!key)
        requireSpectrum(f.keyLeft.empty() && f.keyRight.empty(), "disabled key appears connected");
    p.reset();
    requireSpectrum(!p.takeSpectrum(f), "stale reset frame");
    p.enableAnalyser(false);
    requireSpectrum(!p.takeSpectrum(f), "closed analyser published data");
}
SpectrumPeak nearPeak(const SpectralAnalyser &a, SpectrumTap tap, double frequency)
{
    const auto &peaks = a.peaks(tap);
    auto i =
        std::find_if(peaks.begin(), peaks.end(), [&](const auto &p) { return std::abs(p.hz - frequency) < .5; });
    requireSpectrum(i != peaks.end(), "missing " + String(frequency, 2) + " Hz peak");
    return *i;
}
void projectionsAndNoise()
{
    SpectrumFrame f;
    f.numSamples = 8192;
    f.rate = 48000;
    f.mainChannels = 2;
    f.keyChannels = 0;
    f.left.resize(8192);
    f.right.resize(8192);
    constexpr double hz = 997.37;
    for (int i = 0; i < f.numSamples; ++i)
    {
        f.left[size_t(i)] = float(.25 * std::sin(MathConstants<double>::twoPi * i * hz / f.rate));
        f.right[size_t(i)] = -.5f * f.left[size_t(i)];
    }
    f.preLeft = f.left;
    f.preRight = f.right;
    SpectralAnalyser analyser;
    for (auto [mode, amplitude] : std::array<std::pair<SpectrumChannel, double>, 5>{
             {{SpectrumChannel::left, .25},
              {SpectrumChannel::right, .125},
              {SpectrumChannel::mid, .0625},
              {SpectrumChannel::side, .1875},
              {SpectrumChannel::stereo, std::sqrt((.25 * .25 + .125 * .125) / 2.)}}})
    {
        analyser.update(f, mode);
        const auto p = nearPeak(analyser, SpectrumTap::post, hz);
        requireSpectrum(std::abs(p.hz - hz) < .04 && std::abs(p.db - 20 * std::log10(amplitude)) < .025,
                        "off-bin peak calibration");
        requireSpectrum(analyser.peaks(SpectrumTap::post).size() == 1, "window sidelobes became peaks");
        requireSpectrum(!analyser.available(SpectrumTap::key) && analyser.peaks(SpectrumTap::key).empty(),
                        "missing sidechain trace");
    }
    f.mainChannels = 1;
    f.right = f.left;
    f.preRight = f.preLeft;
    analyser.update(f, SpectrumChannel::side);
    requireSpectrum(analyser.peaks(SpectrumTap::post).empty() &&
                        analyser.level(SpectrumTap::post, 100, 10000) < -110,
                    "mono side signal");
    for (int seed = 0; seed < 5; ++seed)
    {
        for (int i = 0; i < f.numSamples; ++i)
            f.left[size_t(i)] = sampleAt(i + seed * 8192, 0) * .25f;
        f.right = f.left;
        f.preLeft = f.left;
        f.preRight = f.left;
        analyser.update(f, SpectrumChannel::left);
        requireSpectrum(analyser.peaks(SpectrumTap::post).empty(), "broadband noise generated a tonal marker");
    }
    std::fill(f.left.begin(), f.left.end(), .45f);
    f.right = f.left;
    f.preLeft = f.left;
    f.preRight = f.left;
    analyser.update(f, SpectrumChannel::stereo);
    requireSpectrum(analyser.peaks(SpectrumTap::post).empty(), "DC generated a tonal marker");
}
void programmeAndKey()
{
    Processor p;
    setup(p, 2, 2, 48000, -1);
    setControl(p, parameterID(0, "enabled"), 1);
    setControl(p, parameterID(0, "shape"), float(int(Shape::bell)));
    setControl(p, parameterID(0, "hz"), 366.74f);
    setControl(p, parameterID(0, "q"), 2.f);
    setControl(p, parameterID(0, "gain"), 6.f);
    p.reset();
    AudioBuffer<float> b(4, 257);
    MidiBuffer midi;
    SpectrumFrame f;
    for (int at = 0; at < 48000; at += 257)
    {
        for (int i = 0; i < 257; ++i)
        {
            auto tone = [&](double hz) { return std::sin(MathConstants<double>::twoPi * (at + i) * hz / 48000.); };
            float program =
                float(.22 * tone(183.37) + .085 * tone(366.74) + .045 * tone(550.11) + .032 * tone(2900.43));
            float key = float(.63 * tone(59.61) + .098 * tone(366.74) + .046 * tone(2900.43));
            b.setSample(0, i, program);
            b.setSample(1, i, program);
            b.setSample(2, i, key);
            b.setSample(3, i, key);
        }
        p.processBlock(b, midi);
    }
    requireSpectrum(p.takeSpectrum(f), "missing simultaneous program/key frame");
    SpectralAnalyser a;
    a.update(f, SpectrumChannel::stereo);
    const auto &key = a.peaks(SpectrumTap::key);
    requireSpectrum(key.size() == 3 && std::abs(key.front().hz - 59.61) < .1 &&
                        a.peaks(SpectrumTap::pre).size() == 4,
                    "tonal source separation");
    for (double hz : {366.74, 2900.43})
    {
        nearPeak(a, SpectrumTap::pre, hz);
        nearPeak(a, SpectrumTap::key, hz);
    }
    const auto pre = nearPeak(a, SpectrumTap::pre, 366.74), post = nearPeak(a, SpectrumTap::post, 366.74);
    requireSpectrum(std::abs(post.db - pre.db - 6) < .07, "pre/post bell readout");
    const auto held = nearPeak(a, SpectrumTap::key, 2900.43);
    p.enableAnalyser(false);
    p.processBlock(b, midi);
    requireSpectrum(nearPeak(a, SpectrumTap::key, 2900.43).db == held.db,
                    "frozen analysis mutated during playback");
    a.update(f, SpectrumChannel::side);
    requireSpectrum(a.peaks(SpectrumTap::key).empty(), "frozen frame could not change projection");
}
void releaseAndMonitor()
{
    analysisDetail::SpectrumCapture capture;
    requireSpectrum(capture.retainedBytes() == 0, "idle processor allocated analysis storage");
    capture.enable(true);
    const auto bytes = capture.retainedBytes();
    requireSpectrum(bytes > 0 && bytes < 8u * 1024u * 1024u, "unexpected capture capacity");
    std::vector<float> block(58003);
    for (size_t i = 0; i < block.size(); ++i)
        block[i] = sampleAt(std::int64_t(i), 0);
    requireSpectrum(capture.begin(block.data(), nullptr, nullptr, nullptr, int(block.size()), 48000, 0),
                    "capture acquisition");
    capture.enable(false);
    requireSpectrum(capture.retainedBytes() == bytes, "freed storage before in-flight writer finished");
    capture.end(block.data(), nullptr, int(block.size()));
    SpectrumFrame after;
    requireSpectrum(!capture.take(after), "closed reader received a retired frame");
    for (int retry = 0; retry < 20 && capture.retainedBytes() != 0; ++retry)
    {
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
        Timer::callPendingTimersSynchronously();
    }
    requireSpectrum(capture.retainedBytes() == 0, "UI timer retained storage after the writer finished");
    capture.enable(true);
    requireSpectrum(capture.begin(block.data(), nullptr, nullptr, nullptr, int(block.size()), 48000, 0), "reopen");
    capture.end(block.data(), nullptr, int(block.size()));
    requireSpectrum(capture.take(after) && after.numSamples == 8192 && after.sourceStart == 49152,
                    "oversized offline block or reopened epoch");
    for (int i = 0; i < after.numSamples; ++i)
        requireSpectrum(after.left[size_t(i)] == block[size_t(after.sourceStart + i)],
                        "oversized block wrapped incorrectly");
    capture.enable(false);
    requireSpectrum(capture.retainedBytes() == 0, "idle release");

    Processor p;
    setup(p, 2, 2, 48000, -1);
    p.setNonRealtime(false);
    setControl(p, parameterID(0, "enabled"), 1);
    setControl(p, parameterID(0, "shape"), float(int(Shape::bell)));
    setControl(p, parameterID(0, "hz"), 1000);
    setControl(p, parameterID(0, "gain"), 0);
    p.reset();
    p.setMonitor(MonitorMode::band, 0);
    AudioBuffer<float> b(4, 257);
    MidiBuffer midi;
    double outputDifference = 0;
    for (int pos = 0; pos < 24000; pos += 257)
    {
        for (int i = 0; i < 257; ++i)
        {
            const float input = .25f * float(std::sin(MathConstants<double>::twoPi * 130 * (pos + i) / 48000.));
            b.setSample(0, i, input);
            b.setSample(1, i, input);
            b.setSample(2, i, .13f);
            b.setSample(3, i, -.13f);
        }
        p.processBlock(b, midi);
        for (int i = 0; i < 257; ++i)
            if (pos > 12000)
                outputDifference += std::abs(
                    .25 * std::sin(MathConstants<double>::twoPi * 130 * (pos + i) / 48000.) - b.getSample(0, i));
    }
    requireSpectrum(outputDifference > 10. && p.takeSpectrum(after), "monitor fixture did not audition");
    for (size_t i = 0; i < after.left.size(); ++i)
        requireSpectrum(std::abs(after.left[i] - after.preLeft[i]) < 2.e-6f,
                        "analyser captured the monitor instead of the program");
}
void instantaneousFloor()
{
    SpectrumFrame f;
    f.rate = 48000;
    f.numSamples = 8192;
    f.mainChannels = 2;
    f.epoch = 1;
    std::vector<float> tone(8192);
    for (int i = 0; i < 8192; ++i)
        tone[size_t(i)] = .3f * float(std::sin(MathConstants<double>::twoPi * 1083.2 * i / 48000.));
    f.left = f.right = f.preLeft = f.preRight = tone;
    SpectralAnalyser a;
    a.update(f);
    f.sourceStart += 2048;
    std::fill(f.left.begin(), f.left.end(), 0.f);
    f.right = f.preLeft = f.preRight = f.left;
    a.update(f);
    requireSpectrum(a.level(SpectrumTap::post, 1070, 1090) > -60 &&
                        a.measuredLevel(SpectrumTap::post, 1070, 1090) < -119 &&
                        a.peaks(SpectrumTap::post).empty(),
                    "display release leaked into current-frame measurement");
}
void partialWindows()
{
    // Cross hop boundaries by one sample, by a fraction of a hop and by multiple
    // windows. Delay is deliberately not an integer number of hops.
    analysisDetail::SpectrumCapture capture;
    capture.enable(true);
    constexpr int window = 8192, hop = window / 4, delay = 1027;
    constexpr int sizes[]{17, 2046, 1, 511, 13467, 23, 32781, 1025, 199, 2051};
    std::array<std::vector<float>, 6> block;
    for (auto &plane : block)
        plane.resize(32781);
    SpectrumFrame f;
    std::int64_t cursor = 0, lastEnd = 0;
    int frames = 0;
    for (int pass = 0; pass < 50; ++pass)
    {
        const int count = sizes[pass % int(std::size(sizes))];
        for (int j = 0; j < count; ++j)
            for (int c = 0; c < 6; ++c)
                block[size_t(c)][size_t(j)] = sampleAt(cursor + j, c);
        requireSpectrum(
            capture.begin(block[0].data(), block[1].data(), block[2].data(), block[3].data(), count, 48000, delay),
            "partial-window acquisition");
        capture.end(block[4].data(), block[5].data(), count);
        cursor += count;
        if (pass % 3 == 1)
            continue; // UI skipped a delivery.
        const auto end = cursor - cursor % hop;
        const bool expected = end >= delay + window && end != lastEnd;
        requireSpectrum(capture.take(f) == expected, "publication cadence changed on a partial callback");
        if (!expected)
            continue;
        lastEnd = end;
        ++frames;
        requireSpectrum(f.sourceStart == end - window - delay, "partial-window timestamp");
        for (int i = 0; i < window; ++i)
        {
            const auto t = f.sourceStart + i;
            const auto k = size_t(i);
            requireSpectrum(f.preLeft[k] == sampleAt(t, 0) && f.preRight[k] == sampleAt(t, 1) &&
                                f.keyLeft[k] == sampleAt(t, 2) && f.keyRight[k] == sampleAt(t, 3) &&
                                f.left[k] == sampleAt(t + delay, 4) && f.right[k] == sampleAt(t + delay, 5),
                            "staggered publication lost sample order or tap alignment");
        }
    }
    requireSpectrum(frames >= 10, "partial-window fixture did not publish enough frames");
}
void exchange()
{
    analysisDetail::SpectrumCapture capture;
    requireSpectrum(!capture.begin(nullptr, nullptr, nullptr, nullptr, 1, 48000, 0),
                    "closed capture touched input");
    capture.enable(true);
    std::atomic<bool> done{false};
    SpectrumFrame f;
    std::thread writer([&] {
        std::array<float, 512> l{}, r{}, key{};
        for (int pass = 0; pass < 1000; ++pass)
        {
            for (size_t i = 0; i < l.size(); ++i)
            {
                l[i] = sampleAt(pass * 512 + int(i), 0);
                r[i] = -l[i];
                key[i] = l[i] * .25f;
            }
            if (capture.begin(l.data(), r.data(), key.data(), nullptr, 512, 48000, 0))
                capture.end(l.data(), r.data(), 512);
        }
        done.store(true, std::memory_order_release);
    });
    int received = 0;
    bool coherent = true;
    do
    {
        if (capture.take(f))
        {
            ++received;
            for (size_t i = 0; i < f.left.size(); i += 37)
                coherent &= f.preLeft[i] == sampleAt(f.sourceStart + std::int64_t(i), 0) &&
                            f.left[i] == f.preLeft[i] && f.right[i] == -f.left[i] &&
                            f.keyLeft[i] == .25f * f.left[i] && f.keyRight[i] == f.keyLeft[i];
        }
    } while (!done.load(std::memory_order_acquire));
    writer.join();
    if (!received && capture.take(f))
        ++received;
    requireSpectrum(received > 0 && coherent, "reader observed a torn tap or timestamp");
}
} // namespace
void checkSpectralAnalyser()
{
    projectionsAndNoise();
    programmeAndKey();
    exchange();
    partialWindows();
    releaseAndMonitor();
    instantaneousFloor();
    aligned(44100, -1, 1, 0);
    aligned(48000, -1, 2, 1);
    aligned(48000, 0, 2, 2);
    aligned(48000, 1, 2, 2);
    aligned(96000, 2, 2, 1);
    aligned(192000, 2, 2, 2);
}
} // namespace studio
