#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <limits>
#include <vector>

namespace studio::stereo
{
struct Energy
{
    double left = 0, right = 0, cross = 0, mid = 0;
    std::int64_t frames = 0;
    void add(double l, double r) noexcept
    {
        left += l * l;
        right += r * r;
        cross += l * r;
        const auto m = (l + r) * .5;
        mid += m * m;
        ++frames;
    }
    void append(const Energy &other) noexcept
    {
        left += other.left;
        right += other.right;
        cross += other.cross;
        mid += other.mid;
        frames += other.frames;
    }
    double foldLossDb() const noexcept
    {
        if (left + right == 0)
            return std::numeric_limits<double>::quiet_NaN();
        return mid > 0 ? std::max(0., 10. * std::log10((left + right) / (2. * mid)))
                       : std::numeric_limits<double>::infinity();
    }
    double correlation() const noexcept
    {
        if (left == 0 || right == 0)
            return std::numeric_limits<double>::quiet_NaN();
        return std::clamp(cross / (std::sqrt(left) * std::sqrt(right)), -1., 1.);
    }
    bool audible() const noexcept
    {
        return frames > 0 && (left + right) >= 2. * frames * 1.e-6;
    }
};
struct Passage
{
    std::int64_t start = 0, end = 0;
    bool bass = false;
    Energy energy;
};
struct Report
{
    std::array<Energy, 2> total;
    std::vector<Passage> passages;
    std::size_t count = 0;
    std::int64_t binFrames = 0;
    std::vector<std::array<float, 2>> peakLoss;
};

class Accumulator
{
  public:
    explicit Accumulator(double sampleRate, std::int64_t totalFrames = 0)
    {
        window = std::max(1, int(std::lround(.1 * sampleRate)));
        if (totalFrames > 0)
        {
            constexpr std::int64_t maxBins = 320;
            const auto windows = 1 + (totalFrames - 1) / window;
            report.binFrames = (1 + (windows - 1) / maxBins) * window;
            report.peakLoss.resize(size_t(1 + (totalFrames - 1) / report.binFrames), {-1.f, -1.f});
        }
        const double k = std::tan(3.14159265358979323846 * 120. / sampleRate);
        const double norm = 1. / (1. + std::sqrt(2.) * k + k * k);
        b = k * k * norm;
        a1 = 2. * (k * k - 1.) * norm;
        a2 = (1. - std::sqrt(2.) * k + k * k) * norm;
    }
    void push(const float *left, const float *right, int frames)
    {
        for (int i = 0; i < frames; ++i)
        {
            double l = left[i], r = right[i];
            segment[0].add(l, r);
            for (int stage = 0; stage < 2; ++stage)
            {
                l = lowpass(filter[0][stage], l);
                r = lowpass(filter[1][stage], r);
            }
            segment[1].add(l, r);
            ++position;
            if (segment[0].frames == window)
                closeWindow();
        }
    }
    Report finish()
    {
        if (segment[0].frames > 0)
            closeWindow();
        for (int band = 0; band < 2; ++band)
            closePassage(band);
        std::sort(report.passages.begin(), report.passages.end(), [](const auto &a, const auto &b)
                  { return a.start == b.start ? a.bass < b.bass : a.start < b.start; });
        return std::move(report);
    }

  private:
    using Delay = std::array<double, 2>;
    double lowpass(Delay &d, double x) const noexcept
    {
        const double out = b * x + d[0];
        d[0] = 2. * b * x - a1 * out + d[1];
        d[1] = b * x - a2 * out;
        return out;
    }
    // Order the retained passages by mean loss, then duration, keeping earlier ties.
    static bool stronger(const Passage &a, const Passage &b)
    {
        const double x = a.energy.foldLossDb(), y = b.energy.foldLossDb();
        if (x != y)
            return x > y;
        if (a.end - a.start != b.end - b.start)
            return a.end - a.start > b.end - b.start;
        return a.start < b.start;
    }
    void closePassage(int band)
    {
        auto &p = open[band];
        if (p.end - p.start >= window)
        {
            ++report.count;
            report.passages.push_back(p);
            if (report.passages.size() > 16)
                report.passages.erase(
                    std::max_element(report.passages.begin(), report.passages.end(), stronger));
        }
        p = {};
    }
    void closeWindow()
    {
        for (int band = 0; band < 2; ++band)
        {
            auto &e = segment[band];
            report.total[band].append(e);
            const double loss = e.audible() ? e.foldLossDb() : -1.;
            if (report.binFrames > 0)
            {
                const auto i = size_t((position - 1) / report.binFrames);
                if (i < report.peakLoss.size())
                    report.peakLoss[i][band] = std::max(report.peakLoss[i][band], float(loss));
            }
            if (loss >= 6.)
            {
                auto &p = open[band];
                if (p.end == p.start)
                {
                    p.start = position - e.frames;
                    p.bass = band != 0;
                }
                p.end = position;
                p.energy.append(e);
            }
            else
                closePassage(band);
            e = {};
        }
    }
    Report report;
    std::array<Energy, 2> segment{};
    std::array<Passage, 2> open{};
    Delay filter[2][2]{};
    int window = 1;
    std::int64_t position = 0;
    double b = 0, a1 = 0, a2 = 0;
};
} // namespace studio::stereo
