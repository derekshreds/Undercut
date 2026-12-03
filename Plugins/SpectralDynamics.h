#pragma once

#include "SpectralTypes.h"
#include <memory>

namespace studio::spectral
{
// The caller sets dynamic only on the bands assigned to the frequency-domain
// stage. Static filter gain and output trim belong to the following EQ stage.
struct SpectralDynamicsConfig
{
    std::array<Band, bandCount> bands{};
    std::array<bool, bandCount> relative{};
    bool bypass = false;
};

class SpectralDynamics
{
  public:
    SpectralDynamics();
    ~SpectralDynamics();
    SpectralDynamics(const SpectralDynamics&) = delete;
    SpectralDynamics& operator=(const SpectralDynamics&) = delete;

    void prepare(double sampleRate);
    void reset() noexcept;
    static int latencyForRate(double sampleRate) noexcept;
    int latency() const noexcept;
    int fftSize() const noexcept;
    int hopSize() const noexcept;

    // All optional output arrays must be distinct from each other and from
    // the programme. A null right pointer denotes mono; no key denotes silence.
    // Negative range attenuates above threshold, positive range lifts. Relative
    // mode also gates the response by prominence above the local spectral bed.
    void process(float* left, float* right, int frames, const float* keyLeft, const float* keyRight,
                 const SpectralDynamicsConfig&, float* alignedDryLeft = nullptr, float* alignedDryRight = nullptr,
                 float* alignedKeyLeft = nullptr, float* alignedKeyRight = nullptr) noexcept;

    float bandMotion(int band) const noexcept;
    float bandDetectorDb(int band) const noexcept;
    void requestMotionBand(int band) noexcept;
    bool readMotionFrame(SpectralMotionFrame&) const noexcept;

  private:
    struct Impl;
    std::unique_ptr<Impl> impl;
};
} // namespace studio::spectral
