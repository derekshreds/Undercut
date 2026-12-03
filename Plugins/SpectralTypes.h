#pragma once
#include <array>
#include <cstdint>

namespace studio::spectral
{
constexpr int legacyBandCount = 8;
constexpr int bandCount = 24;
enum class Shape
{
    highPass,
    lowShelf,
    bell,
    highShelf,
    lowPass
};
enum class Placement
{
    stereo,
    left,
    right,
    mid,
    side
};
inline bool isCut(Shape shape) noexcept
{
    return shape == Shape::highPass || shape == Shape::lowPass;
}

struct Band
{
    bool enabled = true;
    Shape shape = Shape::bell;
    float hz = 1000, gain = 0, q = 1;
    Placement placement = Placement::stereo;
    bool dynamic = false, external = false;
    float threshold = -24, range = -6, attack = 20, release = 160;
    bool spectral = false, relative = false;
    float selectivity = 65.f; // Physical percent, independent of the band's region Q.
    bool operator==(const Band &other) const noexcept
    {
        return enabled == other.enabled && shape == other.shape && hz == other.hz && gain == other.gain &&
               q == other.q && placement == other.placement && dynamic == other.dynamic &&
               external == other.external && threshold == other.threshold && range == other.range &&
               attack == other.attack && release == other.release && spectral == other.spectral &&
               relative == other.relative && selectivity == other.selectivity;
    }
};

struct SpectralMotionFrame
{
    static constexpr int size = 192;
    std::array<float, size> gainDb{};
    float minHz = 20, maxHz = 20000;
    int band = -1;
    std::uint64_t sequence = 0;
};
} // namespace studio::spectral
