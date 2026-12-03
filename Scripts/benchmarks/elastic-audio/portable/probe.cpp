// External test driver for the production, JUCE-independent finite-audio adapter.
#include "ElasticStretch.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <complex>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

namespace
{
namespace fs = std::filesystem;
using Frame = std::int64_t;
using Samples = std::vector<float>;
constexpr double tau = 6.283185307179586476925286766559;
constexpr std::array<double, 5> sourceSeconds{0., .39073, .95519, 1.45283, 2.};
constexpr std::array<double, 5> targetSeconds{0., .54731, 1.07543, 1.63617, 2.28473};

void require(bool ok, const std::string& message)
{
    if (!ok)
        throw std::runtime_error(message);
}

struct Score
{
    std::array<Frame, 5> src{}, dst{};
    explicit Score(int rate)
    {
        for (size_t i = 0; i < src.size(); ++i)
        {
            src[i] = std::llround(sourceSeconds[i] * rate);
            dst[i] = std::llround(targetSeconds[i] * rate);
        }
    }
    double sourceAt(double frame) const
    {
        const auto upper = std::upper_bound(dst.begin(), dst.end(), frame);
        const size_t right = size_t(std::clamp<std::ptrdiff_t>(upper - dst.begin(), 1, dst.size() - 1));
        const size_t left = right - 1;
        return src[left] + (frame - dst[left]) * double(src[right] - src[left]) / (dst[right] - dst[left]);
    }
};

double db(double v)
{
    return 20. * std::log10(std::max(v, 1.e-15));
}

struct Spectrum
{
    std::vector<double> windowed;
    double rate;
    Spectrum(const Samples& audio, int sr, double from, double to) : rate(sr)
    {
        const auto first = int(std::round(from * sr)), last = int(std::round(to * sr));
        for (int i = first; i < last; ++i)
        {
            const double hann = .5 - .5 * std::cos(tau * (i - first) / (last - first));
            windowed.push_back(hann * audio[size_t(i)]);
        }
    }
    double amplitude(double frequency) const
    {
        std::complex<double> phase = 1., sum{};
        const auto step = std::polar(1., -tau * frequency / rate);
        for (double sample : windowed)
        {
            sum += sample * phase;
            phase *= step;
        }
        return 4. * std::abs(sum) / windowed.size();
    }
    double mainFrequency(double expected) const
    {
        const auto lo = expected * std::exp2(-45. / 1200.), hi = expected * std::exp2(45. / 1200.);
        const int samples = std::max(16, int(std::ceil((hi - lo) * 2)));
        double best = -1.;
        int index = 0;
        for (int i = 0; i <= samples; ++i)
        {
            const double magnitude = amplitude(lo + (hi - lo) * i / samples);
            if (magnitude > best)
            {
                best = magnitude;
                index = i;
            }
        }
        double a = lo + (hi - lo) * std::max(index - 1, 0) / samples;
        double b = lo + (hi - lo) * std::min(index + 1, samples) / samples;
        for (int iteration = 0; iteration < 24; ++iteration)
        {
            const auto p = a + (b - a) / 3., q = b - (b - a) / 3.;
            if (amplitude(p) > amplitude(q))
                b = q;
            else
                a = p;
        }
        return .5 * (a + b);
    }
};

double markerPeakMs(const Samples& audio, int rate, Frame expected, double frequency)
{
    // Coherent demodulation in a 5 ms Hann window excludes the sustained melody.
    const int half = std::max(4, int(.0025 * rate));
    std::vector<std::complex<double>> weights;
    for (int i = -half; i <= half; ++i)
        weights.push_back((.5 + .5 * std::cos(tau * i / (2. * half))) * std::polar(1., -tau * frequency * i / rate));
    const int radius = int(.075 * rate), stride = std::max(1, rate / 8000);
    double maximum = -1.;
    Frame peak = expected;
    for (Frame pos = expected - radius; pos <= expected + radius; pos += stride)
    {
        std::complex<double> sum{};
        for (int i = -half; i <= half; ++i)
            sum += double(audio[size_t(pos + i)]) * weights[size_t(i + half)];
        if (std::norm(sum) > maximum)
        {
            maximum = std::norm(sum);
            peak = pos;
        }
    }
    return 1000. * (peak - expected) / rate;
}

void run(const fs::path& input, const fs::path& result, int rate, int semitones, std::ostream& log)
{
    Score score(rate);
    Samples raw(size_t(score.src.back() * 2));
    const auto file = input / (std::to_string(rate) + ".f32");
    require(fs::file_size(file) == raw.size() * sizeof(float), "Unexpected input length");
    std::ifstream reader(file, std::ios::binary);
    reader.read(reinterpret_cast<char*>(raw.data()), std::streamsize(raw.size() * sizeof(float)));
    require(reader.good(), "Input read failed");
    const auto count = score.dst.back();
    std::array<Samples, 2> output{Samples(size_t(count), 0.f), Samples(size_t(count), 0.f)};
    Frame written = 0;
    const auto error = studio::stretch::render(
        rate, 2, score.src.back(), count, semitones, [&](double f) { return score.sourceAt(f); },
        [&](Frame at, int n, float* const* dest) {
            require(at >= 0 && n >= 0 && at + n <= score.src.back(), "Input read outside finite bounds");
            for (int i = 0; i < n; ++i)
                for (int c = 0; c < 2; ++c)
                    dest[c][i] = raw[size_t((at + i) * 2 + c)];
            return true;
        },
        [&](const float* const* data, int n) {
            require(written + n <= count, "Excess output frames");
            for (int c = 0; c < 2; ++c)
                std::copy_n(data[c], n, output[size_t(c)].data() + written);
            written += n;
            return true;
        },
        [] { return false; }, std::vector<Frame>(score.dst.begin(), score.dst.end()));
    require(error.empty() && written == count, "Render failed or length mismatch: " + error);

    const double shift = std::exp2(semitones / 12.);
    Spectrum l(output[0], rate, .77, 1.47), r(output[1], rate, .77, 1.47);
    const double a = l.mainFrequency(440. * shift), b = r.mainFrequency(659.255 * shift);
    const double leftCents = 1200. * std::log2(a / (440. * shift));
    const double rightCents = 1200. * std::log2(b / (659.255 * shift));
    const double commonBalance = db(r.amplitude(220 * shift) / l.amplitude(220 * shift)) - db(.6);
    double rms = 0;
    const int first = int(.16 * rate), last = int(.37 * rate);
    for (int i = first; i < last; ++i)
        rms += std::pow(output[1][size_t(i)], 2);
    const double isolated = db(std::sqrt(rms / (last - first)));
    std::array<double, 3> residual{};
    for (size_t i = 0; i < residual.size(); ++i)
        residual[i] = markerPeakMs(output[0], rate, score.dst[i + 1], 5600. * shift);

    Samples interleaved(size_t(count * 2), 0);
    for (Frame i = 0; i < count; ++i)
        for (int c = 0; c < 2; ++c)
        {
            const auto v = output[size_t(c)][size_t(i)];
            require(std::isfinite(v), "Non-finite output");
            interleaved[size_t(i * 2 + c)] = v;
        }
    std::ofstream wave(result / (std::to_string(rate) + "_" + std::to_string(semitones) + ".f32"),
                       std::ios::binary);
    wave.write(reinterpret_cast<const char*>(interleaved.data()), std::streamsize(interleaved.size() * 4));
    require(wave.good(), "Output write failed");
    log << rate << ',' << semitones << ',' << written << ',' << a << ',' << b << ',' << leftCents << ','
        << rightCents << ',' << commonBalance << ',' << isolated;
    for (auto ms : residual) log << ',' << ms;
    log << '\n';
    // Limits account for polyphonic estimation and a 120 ms phase-vocoder window.
    require(std::abs(leftCents) < 5. && std::abs(rightCents) < 5., "Note pitch outside tolerance");
    require(std::abs(commonBalance) < .5 && isolated < -100., "Stereo positioning outside tolerance");
    for (auto ms : residual) require(std::abs(ms) < 20., "Markered attack outside 20 ms tolerance");
}
}

int main(int argc, char** argv)
{
    try
    {
        require(argc == 3, "elastic_probe input_directory output_directory");
        const fs::path source(argv[1]), output(argv[2]);
        require(fs::is_directory(source) && fs::is_directory(output), "Missing folder");
        std::ofstream log(output / "measurements.csv", std::ios::binary);
        log << std::setprecision(12) << "rate,shift,frames,left_hz,right_hz,left_cents,right_cents,"
            "common_stereo_error_db,silent_right_dbfs,marker1_ms,marker2_ms,marker3_ms\n";
        for (int rate : {44100, 48000, 96000, 192000})
            for (int shift : {0, 7, -5}) run(source, output, rate, shift, log);
        require(log.good(), "Measurement write failed");
        std::cout << "All twelve finite stereo warp and pitch renders passed.\n";
        return 0;
    }
    catch (const std::exception& e)
    {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
