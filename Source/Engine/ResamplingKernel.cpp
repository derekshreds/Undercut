#include "ResamplingKernel.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <numeric>

namespace studio
{
namespace
{
constexpr double pi = 3.14159265358979323846;
double bessel0(double x)
{
    double term = 1., sum = 1.;
    for (int k = 1; k <= 32; ++k)
    {
        term *= x * x / (4. * k * k);
        sum += term;
        if (term < 1.e-16 * sum)
            break;
    }
    return sum;
}
// Independent accumulators allow vectorised dot products without requiring aligned file samples.
float dot(const float *x, const float *h, int n) noexcept
{
    std::array<float, 8> sums{};
    int i = 0;
    for (; i <= n - 8; i += 8)
        for (int j = 0; j < 8; ++j)
            sums[(size_t)j] += x[i + j] * h[i + j];
    float sum = (sums[0] + sums[4] + sums[2] + sums[6]) + (sums[1] + sums[5] + sums[3] + sums[7]);
    for (; i < n; ++i)
        sum += x[i] * h[i];
    return sum;
}
} // namespace
ResamplingKernel::ResamplingKernel(double source, double output)
{
    const double ratio = std::min(1., output / source);
    taps = (int)std::ceil(std::clamp(192. / ratio, 192., 2048.) / 8.) * 8;
    phases = 1024;
    if (source < 1000000. && output < 1000000. && source == std::round(source) && output == std::round(output))
    {
        const auto a = (int)source, b = (int)output;
        const int denominator = b / std::gcd(a, b);
        if (denominator <= 1024)
            phases = denominator * std::max(1, 512 / denominator);
    }
    coefficients.resize((size_t)(phases + 1) * taps);
    constexpr double beta = 11.3;
    const double normal = bessel0(beta);
    const double cutoff = .96 * ratio;
    for (int phase = 0; phase <= phases; ++phase)
    {
        auto *h = coefficients.data() + (size_t)phase * taps;
        double dc = 0;
        for (int i = 0; i < taps; ++i)
        {
            const double x = i - (taps / 2 - 1) - (double)phase / phases;
            const double unit = x * 2. / taps;
            const double window = bessel0(beta * std::sqrt(std::max(0., 1. - unit * unit))) / normal;
            const double sinc = x == 0. ? cutoff : std::sin(pi * cutoff * x) / (pi * x);
            dc += sinc * window;
            h[i] = (float)(sinc * window);
        }
        double absoluteSum = 0.;
        for (int i = 0; i < taps; ++i)
        {
            h[i] = (float)(h[i] / dc);
            absoluteSum += std::abs(double(h[i]));
        }
        maximumAbsoluteSum = std::max(maximumAbsoluteSum, absoluteSum);
    }
}
float ResamplingKernel::read(const float *x, int available, int offset, double fraction) const noexcept
{
    const int begin = std::max(0, -offset), end = std::min(taps, available - offset);
    if (end <= begin)
        return 0;
    double phase = std::clamp(fraction, 0., 1.) * phases;
    const auto nearest = (int)std::round(phase);
    const auto *source = x + (offset + begin);
    if (std::abs(phase - nearest) < 1.e-6)
        return dot(source, coefficients.data() + (size_t)nearest * taps + begin, end - begin);
    const int floor = (int)phase;
    const auto *h = coefficients.data() + (size_t)floor * taps + begin;
    const auto a = dot(source, h, end - begin), b = dot(source, h + taps, end - begin);
    return a + (float)(phase - floor) * (b - a);
}
} // namespace studio
