#include "Plugins/SpectralDynamics.h"
#include "Plugins/FrequencyFft.h"
#include <algorithm>
#include <cmath>
#include <complex>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

namespace studio
{
void checkSpectralDynamics();
}
namespace
{
using namespace studio::spectral;
constexpr double tau = 6.283185307179586476925286766559;
void verify(bool p, const char *why)
{
    if (!p)
        throw std::runtime_error(why);
}
void fftNormalization()
{
    for (int order : {10, 11, 12, 13})
    {
        const int n = 1 << order;
        FrequencyFft fft(order);
        std::vector<std::complex<float>> input(n), bins(n), out(n);
        for (int i = 0; i < n; ++i)
            input[size_t(i)] =
                std::polar(.25f, float(tau * i * 91 / n)) + std::polar(.035f, float(-tau * i * 183 / n));
        fft.perform(input.data(), bins.data(), false);
        fft.perform(bins.data(), out.data(), true);
        verify(std::abs(bins[91] / float(n) - std::complex<float>(.25f, 0)) < 5.e-6f,
               "positive FFT component");
        verify(std::abs(bins[size_t(n - 183)] / float(n) - std::complex<float>(.035f, 0)) < 5.e-6f,
               "negative FFT component");
        float peak = 0;
        for (int i = 0; i < n; ++i)
            peak = std::max(peak, std::abs(input[size_t(i)] - out[size_t(i)]));
        verify(peak < 1.e-6f, "FFT round trip");
        std::cout << "FFT " << n << " peak round-trip error " << peak << "\n";
    }
}
void render(const char *path, const char *output)
{
    std::ifstream in(path, std::ios::binary | std::ios::ate);
    verify(in.good(), "fixture input missing");
    const auto bytes = in.tellg();
    constexpr int frames = 65536;
    verify(bytes == std::streamoff(frames * 16), "expected 65536 four-channel float frames");
    std::vector<float> input(size_t(frames) * 4);
    in.seekg(0);
    in.read(reinterpret_cast<char *>(input.data()), bytes);
    verify(in.good(), "fixture read");
    std::ofstream out(output, std::ios::binary);
    verify(out.good(), "output open");
    constexpr int blocks[]{37, 256, 91, 511, 64, 32, 1024, 17};
    for (double sr : {44100., 48000., 96000., 192000.})
    {
        SpectralDynamics dyn;
        dyn.prepare(sr);
        SpectralDynamicsConfig cfg;
        for (auto &b : cfg.bands)
            b.enabled = false;
        for (int i : {0, 7, 15, 23})
        {
            auto &b = cfg.bands[size_t(i)];
            b.enabled = b.dynamic = b.spectral = true;
            b.hz = 900.f + float(i) * 42.f;
            b.q = .8f + float(i) * .03f;
            b.threshold = -41.f;
            b.range = i == 15 ? 3.f : -9.f;
            b.attack = 5;
            b.release = 117;
            b.selectivity = 89;
            b.external = i == 7 || i == 15;
            b.placement = i == 7    ? Placement::side
                          : i == 15 ? Placement::mid
                          : i == 23 ? Placement::left
                                    : Placement::stereo;
            cfg.relative[size_t(i)] = i == 23;
        }
        std::vector<float> l(1024), r(1024), kl(1024), kr(1024), printed;
        printed.reserve(size_t(frames) * 2);
        for (int at = 0, j = 0; at < frames; ++j)
        {
            const int n = std::min(blocks[j % 8], frames - at);
            for (int i = 0; i < n; ++i)
            {
                const float *src = &input[size_t(at + i) * 4];
                l[size_t(i)] = src[0];
                r[size_t(i)] = src[1];
                kl[size_t(i)] = src[2];
                kr[size_t(i)] = src[3];
            }
            if (at > frames / 2)
            {
                cfg.bands[0].range = -5.f;
                cfg.bands[15].hz = 1225.f;
            }
            dyn.process(l.data(), r.data(), n, kl.data(), kr.data(), cfg);
            for (int i = 0; i < n; ++i)
            {
                verify(std::isfinite(l[size_t(i)]) && std::isfinite(r[size_t(i)]), "invalid output");
                printed.push_back(l[size_t(i)]);
                printed.push_back(r[size_t(i)]);
            }
            at += n;
        }
        double energy = 0.;
        for (float v : printed)
            energy += double(v) * v;
        verify(energy > 1., "silent export");
        out.write(reinterpret_cast<const char *>(printed.data()),
                  std::streamsize(printed.size() * sizeof(float)));
        std::cout << "Rate " << sr << ", latency " << dyn.latency() << ", stereo frames " << frames
                  << ", energy " << energy << "\n";
    }
    verify(out.good(), "write audio fixture");
}
} // namespace
int main(int argc, char **argv)
{
    try
    {
        if (argc != 3)
            throw std::runtime_error("Expected input.f32 and a new output.f32");
        if (std::ifstream(argv[2], std::ios::binary).good())
            throw std::runtime_error("Output already exists");
        fftNormalization();
        studio::checkSpectralDynamics();
        render(argv[1], argv[2]);
        std::cout << "All frequency kernel checks passed.\n";
        return 0;
    }
    catch (const std::exception &e)
    {
        std::cerr << e.what() << "\n";
        return 1;
    }
}
