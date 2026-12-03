#pragma once

#include "SpectralAnalyser.h"
#include <algorithm>
#include <cmath>
#include <vector>

namespace studio::spectral
{
// Candidate shared tones are measurements at the same frequency in both signals.
// Relative and absolute gates keep the sidelobes of unrelated loud tones out.
struct SharedTone
{
    float hz, programmeDb, keyDb, priority;
};

inline std::vector<SharedTone> sharedTones(const SpectralAnalyser &spectrum)
{
    using Tap = SpectrumTap;
    std::vector<SharedTone> result;
    if (!spectrum.available(Tap::pre) || !spectrum.available(Tap::key))
        return result;

    const auto &programme = spectrum.peaks(Tap::pre);
    const auto &key = spectrum.peaks(Tap::key);
    if (programme.empty() || key.empty())
        return result;
    const float programmeMax = programme.front().db;
    const float keyMax = key.front().db;
    const auto add = [&](const SpectrumPeak &peak) {
        if (peak.hz < 20.f || peak.hz > 20000.f)
            return;
        // The levels are sampled within a narrow musical neighbourhood, not at
        // unrelated nearest peaks on two independent frequency axes.
        const double low = peak.hz / 1.022, high = peak.hz * 1.022;
        const float input = spectrum.measuredLevel(Tap::pre, low, high);
        const float sidechain = spectrum.measuredLevel(Tap::key, low, high);
        if (input < std::max(-72.f, programmeMax - 28.f) || sidechain < std::max(-72.f, keyMax - 28.f))
            return;
        result.push_back({peak.hz, input, sidechain, std::min(input - programmeMax, sidechain - keyMax)});
    };
    for (const auto &peak : programme)
        add(peak);
    for (const auto &peak : key)
        add(peak);
    std::stable_sort(result.begin(), result.end(),
                     [](const auto &a, const auto &b) { return a.priority > b.priority; });
    std::vector<SharedTone> separated;
    for (const auto &tone : result)
    {
        const bool near = std::any_of(separated.begin(), separated.end(), [&](const auto &earlier) {
            return std::abs(std::log2(tone.hz / earlier.hz)) < 1.f / 6.f;
        });
        if (!near)
            separated.push_back(tone);
        if (separated.size() == 6)
            break;
    }
    return separated;
}
} // namespace studio::spectral
