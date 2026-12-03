#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <vector>
#if defined(__ARM_NEON) || defined(__aarch64__) || defined(_M_ARM64)
#include <arm_neon.h>
#elif defined(__SSE2__) || defined(_M_X64)
#include <emmintrin.h>
#endif
namespace studio::meridian::detail
{
// A downsampling voice selects the next narrower anti-alias filter. Tap count scales with
// decimation, including the extreme combination of short device rates and transposed 384 kHz media.
class SincBank
{
  public:
    struct Table
    {
        int taps = 0;
        double maximumStep = 1.;
        std::vector<float> h;
    };
    static const SincBank &instance()
    {
        static const SincBank b;
        return b;
    }
    int index(double step) const noexcept
    {
        if (step <= 1.)
            return 0;
        auto it = std::lower_bound(tables.begin(), tables.end(), step,
                                   [](const Table &t, double v) { return t.maximumStep < v; });
        return int(std::min<std::ptrdiff_t>(it - tables.begin(), int(tables.size()) - 1));
    }
    const Table &table(int n) const noexcept { return tables[size_t(n)]; }
    static float read(const Table &q, const float *data, int start, int end, double position) noexcept
    {
        const int base = int(std::floor(position));
        const double phase = (position - base) * phases;
        const int row = std::min(phases - 1, int(phase)), head = base - q.taps / 2 + 1;
        const int first = std::max(0, start - head), last = std::min(q.taps, end - head);
        if (first >= last)
            return 0;
        const auto *x = data + (head + first);
        const auto *h = q.h.data() + size_t(row) * q.taps + first;
        float a = 0, b = 0;
        int k = 0, count = last - first;
#if defined(__ARM_NEON) || defined(__aarch64__) || defined(_M_ARM64)
        float32x4_t u = vdupq_n_f32(0), v = u;
        for (; k + 4 <= count; k += 4)
        {
            const auto z = vld1q_f32(x + k);
            u = vmlaq_f32(u, z, vld1q_f32(h + k));
            v = vmlaq_f32(v, z, vld1q_f32(h + q.taps + k));
        }
        a = vaddvq_f32(u);
        b = vaddvq_f32(v);
#elif defined(__SSE2__) || defined(_M_X64)
        __m128 u = _mm_setzero_ps(), v = u;
        for (; k + 4 <= count; k += 4)
        {
            auto z = _mm_loadu_ps(x + k);
            u = _mm_add_ps(u, _mm_mul_ps(z, _mm_loadu_ps(h + k)));
            v = _mm_add_ps(v, _mm_mul_ps(z, _mm_loadu_ps(h + q.taps + k)));
        }
        float aa[4], bb[4];
        _mm_storeu_ps(aa, u);
        _mm_storeu_ps(bb, v);
        a = aa[0] + aa[1] + aa[2] + aa[3];
        b = bb[0] + bb[1] + bb[2] + bb[3];
#endif
        for (; k < count; ++k)
        {
            a += x[k] * h[k];
            b += x[k] * h[q.taps + k];
        }
        return a + float(phase - row) * (b - a);
    }

  private:
    static constexpr int phases = 128;
    std::array<Table, 64> tables;
    SincBank()
    {
        constexpr double pi = 3.14159265358979323846;
        for (int i = 0; i < int(tables.size()); ++i)
        {
            auto &t = tables[size_t(i)];
            t.maximumStep = std::exp2(i / 8.);
            t.taps = std::min(2048, 4 * int(std::ceil(10 * t.maximumStep)));
            t.h.resize(size_t(phases + 1) * t.taps);
            const double radius = t.taps * .5, cut = .932 / t.maximumStep;
            for (int p = 0; p <= phases; ++p)
            {
                auto *row = t.h.data() + size_t(p) * t.taps;
                double sum = 0;
                for (int j = 0; j < t.taps; ++j)
                {
                    const double x = j - radius + 1. - double(p) / phases;
                    const double phi = pi * x / radius;
                    const double win = .35875 + .48829 * std::cos(phi) + .14128 * std::cos(2 * phi) +
                                       .01168 * std::cos(3 * phi);
                    const double c = (std::abs(x) < 1.e-12 ? cut : std::sin(pi * cut * x) / (pi * x)) * win;
                    row[j] = float(c);
                    sum += c;
                }
                for (int j = 0; j < t.taps; ++j)
                    row[j] = float(row[j] / sum);
            }
        }
    }
};
} // namespace studio::meridian::detail
