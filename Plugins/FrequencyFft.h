#pragma once
#if defined(_WIN32) || defined(UNDERCUT_PORTABLE_FREQUENCY_FFT)
#include "third_party/pffft/include/pffft.h"
#include <complex>
#include <cstdint>
#include <cstring>
#include <memory>
#include <new>

namespace studio::spectral
{
// PFFFT is unscaled in both directions; expose the same unit-gain inverse
// contract as the FFT used by the Apple signal path.
class FrequencyFft
{
  public:
    explicit FrequencyFft(int order)
        : size(1 << order), plan(pffft_new_setup(size, PFFFT_COMPLEX), pffft_destroy_setup),
          storage(static_cast<float *>(pffft_aligned_malloc(6 * size * sizeof(float))), pffft_aligned_free)
    {
        if (!plan || !storage)
            throw std::bad_alloc();
    }
    void perform(const std::complex<float> *input, std::complex<float> *output, bool inverse) noexcept
    {
        static_assert(sizeof(std::complex<float>) == 2 * sizeof(float));
        auto *work = storage.get();
        const auto *src = reinterpret_cast<const float *>(input);
        auto *destination = reinterpret_cast<float *>(output);
        if (!aligned(src))
        {
            std::memcpy(work + 2 * size, src, 2 * size * sizeof(float));
            src = work + 2 * size;
        }
        auto *target = aligned(destination) ? destination : work + 4 * size;
        pffft_transform_ordered(plan.get(), src, target, work, inverse ? PFFFT_BACKWARD : PFFFT_FORWARD);
        if (inverse)
        {
            const float scale = 1.f / size;
            for (int i = 0; i < 2 * size; ++i)
                destination[i] = scale * target[i];
        }
        else if (target != destination)
            std::memcpy(destination, target, 2 * size * sizeof(float));
    }

  private:
    static bool aligned(const void *p) noexcept
    {
        return (reinterpret_cast<std::uintptr_t>(p) & 15u) == 0;
    }
    int size;
    std::unique_ptr<PFFFT_Setup, decltype(&pffft_destroy_setup)> plan;
    std::unique_ptr<float, decltype(&pffft_aligned_free)> storage;
};
} // namespace studio::spectral
#else
#include <juce_dsp/juce_dsp.h>
namespace studio::spectral
{
using FrequencyFft = juce::dsp::FFT;
}
#endif
