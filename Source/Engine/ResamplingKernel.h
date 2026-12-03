#pragma once
#include <vector>

namespace studio
{
// A centred, random-access filter for file playback. Latency is absorbed by reading
// ahead in the source file, so a seek and an offline bounce use identical phases.
class ResamplingKernel
{
  public:
    ResamplingKernel(double sourceRate, double outputRate);
    int length() const noexcept
    {
        return taps;
    }
    // L1 norm of the largest normalised phase; linear interpolation of two
    // phases cannot exceed this bound for a sample-peak-limited source.
    double peakBound() const noexcept
    {
        return maximumAbsoluteSum;
    }
    float read(const float *samples, int available, int firstTapOffset, double fraction) const noexcept;

  private:
    int taps = 0, phases = 0;
    double maximumAbsoluteSum = 1.;
    std::vector<float> coefficients;
};
} // namespace studio
