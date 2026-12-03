#pragma once

#include "../Source/Engine/MonitorBands.h"
#include <numeric>
#include <stdexcept>
#include <vector>

namespace studio::testing
{
inline void checkMonitorBandFilters()
{
    const auto expect = [](bool okay, const char *text) {
        if (!okay) throw std::runtime_error(text);
    };
    const auto level = [&](double rate, MonitorBand band, double hz) {
        const int count = int(rate * .28);
        std::vector<float> l(count), r(count);
        for (int i = 0; i < count; ++i)
            l[i] = float(.5 * std::sin(6.2831853071795864769 * hz * i / rate));
        r = l;
        MonitorBands filter;
        filter.set(band);
        filter.prepare(rate);
        filter.process(l.data(), r.data(), count);
        expect(l == r, "The listening band has different left and right responses");
        return std::sqrt(std::inner_product(l.begin() + count / 2, l.end(), l.begin() + count / 2, 0.) /
                         std::max(1.e-20, double(count - count / 2) * .125));
    };
    for (double rate : {44100., 48000., 96000., 192000.})
    {
        expect(level(rate, MonitorBand::sub, 65.) > .31 && level(rate, MonitorBand::sub, 12.) < .055 &&
               level(rate, MonitorBand::sub, 600.) < .019, "The sub check passed the wrong frequencies");
        expect(level(rate, MonitorBand::bassBody, 330.) > .36 && level(rate, MonitorBand::bassBody, 40.) < .056 &&
               level(rate, MonitorBand::bassBody, 3500.) < .035, "The bass body check passed the wrong frequencies");
        expect(level(rate, MonitorBand::smallSpeaker, 1000.) > .37 &&
               level(rate, MonitorBand::smallSpeaker, 45.) < .03 &&
               level(rate, MonitorBand::smallSpeaker, 16000.) < .07, "The small-speaker check passed the wrong frequencies");
        for (auto band : {MonitorBand::sub, MonitorBand::bassBody, MonitorBand::smallSpeaker})
        {
            MonitorBands filter;
            filter.set(band);
            filter.prepare(rate);
            std::vector<float> l(int(rate / 2.)), r(l.size());
            l[0] = 1.f;
            filter.process(l.data(), r.data(), int(l.size()));
            const auto bound = std::accumulate(l.begin(), l.end(), 0.,
                [](double sum, float sample) { return sum + std::abs(sample); });
            expect(bound < .97 && std::all_of(r.begin(), r.end(), [](float x) { return x == 0.f; }),
                   "The listening filter exceeded its peak safety bound or leaked between speakers");
        }
    }

    auto sweep = [](int block) {
        constexpr std::array<std::pair<int, MonitorBand>, 5> changes{{
            {0, MonitorBand::full}, {111, MonitorBand::sub}, {519, MonitorBand::bassBody},
            {1477, MonitorBand::smallSpeaker}, {2317, MonitorBand::full}
        }};
        std::array<float, 4200> l, r;
        l.fill(.42f);
        r.fill(-.23f);
        MonitorBands filter;
        filter.prepare(48000.);
        for (size_t i = 0; i < changes.size(); ++i)
        {
            filter.set(changes[i].second);
            const auto end = i + 1 < changes.size() ? changes[i + 1].first : int(l.size());
            for (int at = changes[i].first; at < end;)
            {
                const auto n = std::min(block, end - at);
                filter.process(l.data() + at, r.data() + at, n);
                at += n;
            }
        }
        return l;
    };
    const auto a = sweep(1), b = sweep(177);
    expect(a == b, "Listening-band transitions changed with device callback size");
    for (size_t i = 1; i < a.size(); ++i)
        expect(std::abs(a[i] - a[i - 1]) < .0035f, "A listening-band transition made a discontinuity");
    expect(a.back() == .42f, "Full range did not resume the original samples");
}
} // namespace studio::testing
