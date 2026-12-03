#include "../Source/Engine/Engine.h"
#include "../Source/Engine/ResamplingKernel.h"
#include <cmath>
#include <filesystem>
#include <juce_audio_formats/juce_audio_formats.h>
#include <stdexcept>

namespace studio
{
namespace
{
using namespace juce;
void requireSrc(bool ok, const String &s)
{
    if (!ok)
        throw std::runtime_error(("Sample-rate conversion: " + s).toStdString());
}
void checkKernel(double inRate, double outRate)
{
    const ResamplingKernel kernel(inRate, outRate);
    const int n = kernel.length(), centre = n / 2 - 1;
    std::vector<float> x((size_t)n), y((size_t)n);
    const double nyquist = .5 * std::min(inRate, outRate);
    for (double ratio : {.002, .12, .5, .8, .90, .92, 1.005, 1.1, 1.37})
    {
        const double hz = nyquist * ratio;
        if (hz >= inRate * .5)
            continue;
        const double w = MathConstants<double>::twoPi * hz / inRate;
        for (int j = 0; j < n; ++j)
        {
            x[(size_t)j] = (float)std::cos(w * (j - centre));
            y[(size_t)j] = (float)std::sin(w * (j - centre));
        }
        for (double fraction : {0., .19, .25, .502179, .9, .9999999})
        {
            const auto re = kernel.read(x.data(), n, 0, fraction), im = kernel.read(y.data(), n, 0, fraction);
            const auto mag = std::hypot(re, im);
            if (ratio <= .92)
            {
                requireSrc(std::abs(20. * std::log10(mag)) < .002, "passband at " + String(hz) + " Hz");
                requireSrc(std::hypot(re - std::cos(w * fraction), im - std::sin(w * fraction)) < .00012,
                           "fractional phase offset");
            }
            else
                requireSrc(mag < .000016, "aliased tone at " + String(hz) + " Hz");
        }
    }
}
} // namespace
void checkResampling()
{
    for (auto r : std::array<std::pair<double, double>, 5>{
             {{44100, 48000}, {48000, 44100}, {96000, 48000}, {192000, 44100}, {48000, 96000}}})
        checkKernel(r.first, r.second);

    // Test the normal file reader, not just isolated coefficients, including a fractional source offset.
    auto dir = File(String::fromUTF8(std::filesystem::temp_directory_path().u8string().c_str()))
                   .getChildFile("UndercutSrc-" + Uuid().toString());
    ScopeGuard cleanup{[&] { dir.deleteRecursively(); }};
    requireSrc(createLayout(dir).wasOk(), "project setup");
    auto f = dir.getChildFile("Sources/Audio/stereo.wav");
    std::unique_ptr<OutputStream> stream = f.createOutputStream();
    WavAudioFormat wav;
    auto writer = wav.createWriterFor(
        stream, AudioFormatWriterOptions().withSampleRate(96000.).withNumChannels(2).withBitsPerSample(24));
    AudioBuffer<float> input(2, 96000);
    for (int j = 0; j < 96000; ++j)
    {
        input.setSample(0, j, .5f * (float)std::sin(MathConstants<double>::twoPi * 20000 * j / 96000.));
        input.setSample(1, j, .5f * (float)std::sin(MathConstants<double>::twoPi * 27000 * j / 96000.));
    }
    requireSrc(writer && writer->writeFromAudioSampleBuffer(input, 0, 96000), "calibration write");
    writer.reset();
    Session s;
    s.folder = dir;
    s.bpm = 120;
    s.bars = 1;
    s.renderRate = 48000;
    s.renderBits = 32;
    s.master = 1;
    auto t = makeTrack("audio", "SRC", 0);
    t.gain = 1;
    Clip c;
    c.file = "Sources/Audio/stereo.wav";
    c.offset = .317 / 96000.;
    c.length = 1.8;
    t.clips.push_back(c);
    s.tracks = {t};
    Engine e;
    auto dest = dir.getChildFile("Mixdowns/check.wav");
    const auto err = e.exportAudio(s, dest);
    requireSrc(err.isEmpty(), err);
    std::unique_ptr<AudioFormatReader> reader(wav.createReaderFor(dest.createInputStream().release(), true));
    AudioBuffer<float> result(2, 4096);
    requireSrc(reader && reader->read(&result, 0, 4096, 12000, true, true), "output read");
    double err2 = 0, alias2 = 0;
    for (int j = 0; j < 4096; ++j)
    {
        const double want =
            .5 * std::sin(MathConstants<double>::twoPi * 20000 * ((j + 12000) / 48000. + c.offset));
        auto error = result.getSample(0, j) - want;
        err2 += error * error;
        auto v = result.getSample(1, j);
        alias2 += v * v;
    }
    requireSrc(std::sqrt(err2 / 4096) < .00004, "20 kHz source waveform mismatch");
    requireSrc(std::sqrt(alias2 / 4096) < .000006, "27 kHz energy folded into 48 kHz export");
}
} // namespace studio
