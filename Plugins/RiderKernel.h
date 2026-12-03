#pragma once
#include "KWeighting.h"
#include <algorithm>
#include <array>
#include <cmath>

namespace studio::rider
{
struct Settings
{
    double target = -20., offset = 3., boost = 6., cut = 9., speedMs = 700., gate = -50., holdMs = 400.,
           depth = 75., trim = 0.;
    bool relative = false;
};
struct Reading
{
    float input = -120, bed = -120, target = -20, gain = 0, out = -120;
    bool active = false, followingBed = false;
};
class Kernel
{
    struct Filter
    {
        double b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0;
        double z1[2]{}, z2[2]{};
        double step(double x, int ch) noexcept
        {
            const double y = b0 * x + z1[ch];
            z1[ch] = b1 * x - a1 * y + z2[ch];
            z2[ch] = b2 * x - a2 * y;
            return y;
        }
        void reset() noexcept
        {
            z1[0] = z1[1] = z2[0] = z2[1] = 0;
        }
    };
    struct Window
    {
        Filter shelf, high;
        std::array<double, 40> bins{};
        double partial = 0, total = 0, shortTotal = 0, level = -120, shortLevel = -120;
        int count = 0, index = 0;
        double energy(double x, int ch) noexcept
        {
            const auto y = high.step(shelf.step(x, ch), ch);
            return y * y;
        }
        void push(float l, float r, int channels) noexcept
        {
            if (channels > 0)
                partial += energy(l, 0);
            if (channels > 1)
                partial += energy(r, 1);
        }
        static double loudness(double e) noexcept
        {
            return e > 1e-13 ? -.691 + 10. * std::log10(e) : -120.;
        }
        void finish(int n) noexcept
        {
            shortTotal += partial - (count >= 5 ? bins[size_t((index + 35) % 40)] : 0.);
            total += partial - bins[size_t(index)];
            bins[size_t(index)] = partial;
            partial = 0;
            index = (index + 1) % 40;
            count = std::min(40, count + 1);
            level = loudness(std::max(0., total) / (n * count));
            shortLevel = loudness(std::max(0., shortTotal) / (n * std::min(5, count)));
        }
        void reset() noexcept
        {
            shelf.reset();
            high.reset();
            bins.fill(0);
            partial = total = shortTotal = 0;
            level = shortLevel = -120;
            count = index = 0;
        }
    };

  public:
    void prepare(double sr) noexcept
    {
        rate = std::clamp(sr, 4000., 768000.);
        hop = std::max(1, int(std::lround(rate * .010)));
        for (auto *w : {&main, &key, &output})
            metering::designKWeighting(w->shelf, w->high, rate);
        reset();
    }
    void reset(double initialTrimDb = 0) noexcept
    {
        main.reset();
        key.reset();
        output.reset();
        progress = silent = 0;
        active = false;
        gain = std::pow(10., initialTrimDb * .05);
        step = 1.;
        rideDb = endRide = 0;
        reading = {};
    }
    int interval() const noexcept
    {
        return hop;
    }
    bool completedInterval() const noexcept
    {
        return progress == 0;
    }
    const Reading &meters() const noexcept
    {
        return reading;
    }
    double currentRideDb() const noexcept
    {
        return rideDb;
    }
    // Call once per frame; the same scalar is applied to both programme channels.
    float process(float l, float r, int channels, float kl, float kr, int keyChannels,
                  const Settings &s) noexcept
    {
        const float applied = float(gain);
        main.push(l, r, channels);
        key.push(kl, kr, keyChannels);
        output.push(l * applied, r * applied, channels);
        gain *= step;
        if (++progress == hop)
        {
            progress = 0;
            main.finish(hop);
            key.finish(hop);
            output.finish(hop);
            rideDb = endRide;
            const double gate = s.gate - (active ? 3. : 0.);
            active = main.count >= 5 && main.shortLevel >= gate && main.level >= s.gate;
            if (active)
                silent = 0;
            else
                silent = std::min(1000000, silent + 1);
            const bool bed = s.relative && keyChannels > 0 && key.shortLevel >= s.gate && key.count >= 5;
            const double target = bed ? std::clamp(key.level + s.offset, -60., 0.) : s.target;
            double desired = rideDb;
            if (active)
                desired = std::clamp((target - main.level) * s.depth * .01, -s.cut, s.boost);
            else if (silent * hop * 1000. / rate >= s.holdMs || s.depth == 0.)
                desired = 0;
            desired = std::clamp(desired, -s.cut, s.boost);
            const double time = s.speedMs * (desired < rideDb ? .6 : 1.);
            const double movement = -std::expm1(-1000. * hop / (rate * std::max(20., time)));
            endRide = rideDb + (desired - rideDb) * movement;
            if (std::abs(endRide) < 1e-7 && desired == 0)
                endRide = 0;
            // Interpolate in dB, including any host-automated output trim.
            const double endGain = std::pow(10., (endRide + s.trim) * .05);
            step = std::exp(std::log(endGain / gain) / hop);
            reading = {float(main.level),
                       float(key.level),
                       float(target),
                       float(rideDb),
                       float(output.level),
                       active,
                       bed};
        }
        return applied;
    }

  private:
    Window main, key, output;
    Reading reading;
    double rate = 48000., gain = 1., step = 1., rideDb = 0, endRide = 0;
    int hop = 480, progress = 0, silent = 0;
    bool active = false;
};
} // namespace studio::rider
