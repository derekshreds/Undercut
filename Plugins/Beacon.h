#pragma once

#include "Builtins.h"
#include <array>

namespace studio::devices
{
struct BeaconReleaseDivision
{
    const char* name;
    double beats;
};
inline constexpr std::array<BeaconReleaseDivision, 9> beaconReleaseDivisions{{
    {"Off", 0.}, {"1/64", .0625}, {"1/32", .125}, {"1/16 T", 1. / 6.},
    {"1/16", .25}, {"1/8 T", 1. / 3.}, {"1/16 D", .375}, {"1/8", .5}, {"1/4", 1.}
}};

struct BeaconMeters
{
    std::array<float, 2> sampleDb{}, truePeakDb{}, heldTruePeakDb{};
    float reductionDb = 0.f;
    unsigned sequence = 0;
    bool auditioningDifference = false;
};

enum class BeaconMonitor { output, input, limited };
enum class BeaconMatchStatus { idle, waiting, measuring, ready, weak, changed };
struct BeaconMatch
{
    BeaconMatchStatus status = BeaconMatchStatus::idle;
    BeaconMonitor monitor = BeaconMonitor::output;
    float inputTrimDb = 0.f, limitedTrimDb = 0.f;
};

std::unique_ptr<juce::AudioProcessor> makeBeacon();
bool readBeaconMeters(const juce::AudioProcessor &, BeaconMeters &) noexcept;
bool setBeaconDifference(juce::AudioProcessor &, bool enabled) noexcept;
bool captureBeaconMatch(juce::AudioProcessor &) noexcept;
bool setBeaconMonitor(juce::AudioProcessor &, BeaconMonitor) noexcept;
bool readBeaconMatch(const juce::AudioProcessor &, BeaconMatch &) noexcept;
} // namespace studio::devices
