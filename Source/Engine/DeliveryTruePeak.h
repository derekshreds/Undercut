#pragma once

#include "TruePeak8x.h"
#include <array>
#include <cmath>

namespace studio::masterDelivery
{
// Offline reconstruction. The first 2x stage retains the original samples and uses
// a wider Kaiser sinc window for the new half-samples. Later stages operate well
// below their input Nyquist frequency and can use much shorter reconstruction.
class DeliveryTruePeak
{
    using Stereo = std::array<float, 2>;

    template<int radius>
    class HalfPhase
    {
        static_assert(radius % 4 == 0);

        static double besselI0(double x)
        {
            double sum = 1., term = 1.;
            for (int order = 1; order <= 12; ++order)
            {
                term *= x * x / (4. * order * order);
                sum += term;
            }
            return sum;
        }

        static std::array<float, radius> prepare()
        {
            constexpr double beta = radius >= 128 ? 2. : 5.5;
            std::array<double, radius> weights{};
            double sum = 0.;
            for (int tap = 0; tap < radius; ++tap)
            {
                const double distance = tap + .5;
                const double r = distance / radius;
                const double window = besselI0(beta * std::sqrt(1. - r*r));
                const double sinc = (tap % 2 ? -1. : 1.) / (juce::MathConstants<double>::pi * distance);
                weights[size_t(tap)] = sinc * window;
                sum += 2. * weights[size_t(tap)];
            }
            std::array<float, radius> result{};
            for (int tap = 0; tap < radius; ++tap)
                result[size_t(tap)] = float(weights[size_t(tap)] / sum);
            return result;
        }

      public:
        template<typename Next>
        void push(const Stereo& frame, Next&& next)
        {
            Stereo sample{}, midpoint{};
            for (size_t channel = 0; channel < history.size(); ++channel)
            {
                const auto* x = history[channel].push(frame[channel], pos);
                sample[channel] = x[radius-1];
                // Symmetric tap pairs and split accumulators keep the offline pass fast enough
                // to run over every decoded frame, including fades and file edges.
                std::array<float,4> sums{};
                for (int tap = 0; tap < radius; tap += 4)
                    for (int lane = 0; lane < 4; ++lane)
                    {
                        const auto at = tap + lane;
                        sums[size_t(lane)] += coefficients[size_t(at)] * (x[radius-1-at] + x[radius+at]);
                    }
                midpoint[channel] = (sums[0]+sums[1]) + (sums[2]+sums[3]);
            }
            if (++pos == 2 * radius) pos = 0;
            next(sample);
            next(midpoint);
        }

      private:
        inline static const auto coefficients = prepare();
        std::array<metering::detail::History<2 * radius>, 2> history{};
        int pos = 0;
    };

  public:
    void push(const float* left, const float* right, int samples)
    {
        for (int i = 0; i < samples; ++i) frame({left[i], right[i]});
    }

    float finish()
    {
        // Include the complete support of the interpolators after the last PCM sample.
        for (int i = 0; i < 544; ++i) frame({});
        return peak;
    }

  private:
    void frame(const Stereo& sample)
    {
        x2.push(sample, [this](const Stereo& at2) {
            x4.push(at2, [this](const Stereo& at4) {
                x8.push(at4, [this](const Stereo& at8) {
                    x16.push(at8, [this](const Stereo& at16) {
                        x32.push(at16, [this](const Stereo& at32) {
                            peak = std::max({peak, std::abs(at32[0]), std::abs(at32[1])});
                        });
                    });
                });
            });
        });
    }

    HalfPhase<256> x2;
    HalfPhase<16> x4;
    HalfPhase<8> x8, x16;
    HalfPhase<4> x32;
    float peak = 0.f;
};
}
